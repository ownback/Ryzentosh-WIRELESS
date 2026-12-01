// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/chip/bringup/Bringup.hpp"
#include "../../src/chip/bringup/ResetCoordinator.hpp"
#include "../../src/chip/regs/RegisterMap.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace rzw::chip;
using Bytes = std::vector<uint8_t>;

static int failures;
#define CHECK(x) \
    do { \
        if (!(x)) { \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); \
            ++failures; \
        } \
    } while (0)

static void testMap()
{
    const auto direct = [](uint32_t address, uint32_t offset) {
        const Mapping m = mapRegister(address);
        return m.kind == MapKind::Direct && m.offset == offset;
    };
    CHECK(direct(0, 0) && direct(0xd4208, 0xd4208) && direct(0xfffff, 0xfffff));
    CHECK(direct(0x7c060010, 0xe0010) && direct(0x7c0600f0, 0xe00f0) && direct(0x54000120, 0x2120));
    CHECK(direct(0x7c026004, 0xd6004) && direct(0x74030194, 0x10194) && direct(0x820fd7ff, 0xa4fff));
    const auto window = [](uint32_t address, uint16_t base, uint32_t offset) {
        const Mapping m = mapRegister(address);
        return m.kind == MapKind::Window && m.windowBase == base && m.offset == offset;
    };
    CHECK(window(0x18060010, 0x1806, 0x40010) && window(0x18000140, 0x1800, 0x40140));
    CHECK(window(0x70010200, 0x7001, 0x40200) && window(0x7c010000, 0x7c01, 0x40000)); // just past a fixed range
    CHECK(window(0x18bfffff, 0x18bf, 0x4ffff));
    for (uint32_t address : {0x00100000u, 0x18c00000u, 0x17ffffffu, 0x7c400000u, 0x78000000u, 0x820fd800u, 0xffffffffu})
        CHECK(mapRegister(address).kind == MapKind::Unsupported);
    std::mt19937 random(5);
    for (int i = 0; i < 200000; ++i) {
        const Mapping m = mapRegister(static_cast<uint32_t>(random()) >> (random() % 8));
        CHECK(m.offset < 0x100000 && (m.kind == MapKind::Window || m.windowBase == 0));
    }
}

// A chip with the registers and the boot ROM's command protocol that the sequence uses.
struct SimChip final : ChipAccess {
    // What can go wrong.
    uint32_t chipId = 0x7922;
    bool gone = false, ownStuck = false, firmwareOwnStuck = false, resetStuck = false, hostStuck = false;
    bool neverReady = false, dmaFails = false, patchPresent = false, semaphoreBusy = false, semaphoreKept = false;
    long failAt = -1; // this transport operation fails, counted from 0
    McuOutcome failHow = McuOutcome::Timeout;
    bool releaseHangs = false, cancelInFinish = false;
    uint32_t rejectId = 0x100;
    // How long things take after the request, in slept milliseconds.
    uint64_t ownMs = 0, initMs = 0, hostMs = 0, readyMs = 0;
    int ownIgnored = 0; // ownership requests that do nothing
    long cancelAfter = -1, goneAfter = -1; // after this many operations of any kind

    // What the sequence did.
    long operations = 0, transport = 0;
    uint64_t slept = 0, commandMs = 0;
    uint64_t ownAt = 0, initAt = 0, hostAt = 0, readyAt = 0, resetAt = 0; // when they take effect
    bool ownWanted = true;
    bool firmwareOwns = true, hostOwned = false, inReset = false, initDone = true, ready = false;
    bool semaphore = false, dma = false, interrupts = false, started = false;
    int ownRequests = 0, quiesced = 0, halted = 0, resets = 0, semaphoreTakes = 0, semaphoreReleases = 0;
    uint32_t pciePower = 0x12, startOption = 99, startAddress = 99;
    uint32_t pendingAddress = 0, pendingSize = 0, pendingMode = 0, gotten = 0;
    bool patched = false, receiving = false, patchCommand = false;
    std::map<uint32_t, Bytes> memory;
    std::vector<std::string> trace;

    bool step()
    {
        ++operations;
        if (goneAfter >= 0 && operations > goneAfter)
            gone = true;
        return gone;
    }
    uint32_t read(uint32_t address) override
    {
        if (step())
            return 0xffffffff;
        switch (address) {
        case reg::kOwn:
            if (slept >= ownAt)
                firmwareOwns = ownWanted;
            return firmwareOwns ? reg::kOwnByFirmware : 0;
        case reg::kMisc:
            return ready && slept >= readyAt ? 3 : 1;
        case reg::kHostOwn:
            return hostOwned && slept >= hostAt ? 0 : reg::kHostOwnFirmware;
        case reg::kChipId:
            return chipId;
        case reg::kRevision:
            return 0x8a10; // only the low byte is the revision
        case reg::kWifiReset:
            return (inReset ? 0 : reg::kWifiResetRelease) | (initDone && slept >= initAt ? reg::kWifiInitDone : 0) | 0x100;
        case reg::kPciePower:
            return pciePower;
        default:
            CHECK(false && "unexpected read");
            return 0;
        }
    }
    void write(uint32_t address, uint32_t value) override
    {
        if (step())
            return;
        switch (address) {
        case reg::kOwn:
            ++ownRequests;
            if (ownRequests > ownIgnored && !(value == reg::kOwnSet ? firmwareOwnStuck : ownStuck)) {
                ownWanted = value == reg::kOwnSet;
                ownAt = slept + ownMs; // a repeated request starts over
            }
            CHECK(value == reg::kOwnSet || value == reg::kOwnClear);
            break;
        case reg::kWifiReset:
            CHECK(value & 0x100); // other bits kept
            if (!(value & reg::kWifiResetRelease)) {
                CHECK(!interrupts); // nobody may touch the subsystem now
                inReset = true;
                patched = false;
                resetAt = slept;
                initDone = ready = hostOwned = semaphore = receiving = false;
                ++resets;
                trace.push_back("reset");
            } else {
                CHECK(inReset && slept - resetAt == 50);
                inReset = false;
                initDone = !resetStuck;
                initAt = slept + initMs;
            }
            break;
        case reg::kHostOwn:
            CHECK(value == reg::kHostOwnDriver && dma && initDone);
            hostOwned = !hostStuck;
            hostAt = slept + hostMs;
            trace.push_back("host");
            break;
        case reg::kPciePower:
            CHECK(value == 0x112 || value == pciePower);
            pciePower = value;
            break;
        default:
            CHECK(false && "unexpected write");
        }
    }
    void sleepMs(uint32_t ms) override { slept += ms; }
    bool cancelled() override { return cancelAfter >= 0 && operations > cancelAfter; }

    bool transportFails()
    {
        const bool fails = transport++ == failAt;
        return step() || fails;
    }
    static uint32_t word(const void *p, size_t at)
    {
        uint32_t v;
        std::memcpy(&v, static_cast<const uint8_t *>(p) + at, 4);
        return v;
    }
    McuOutcome command(McuCommand c, const void *payload, size_t size, uint32_t timeoutMs, uint32_t *status) override
    {
        // Every command gets 3 s, except a release that follows an error or a cancel.
        const bool release = c.id == 0x10 && word(payload, 0) == 0;
        CHECK(timeoutMs == (release && (!patched || cancelled()) ? 500 : 3000));
        if (transportFails()) {
            commandMs += gone || failHow == McuOutcome::Timeout ? timeoutMs : 0;
            return gone ? McuOutcome::Timeout : failHow;
        }
        if (releaseHangs && release) {
            commandMs += timeoutMs;
            return McuOutcome::Timeout;
        }
        CHECK(hostOwned && dma && !inReset && c.kind == McuKind::Init);
        *status = 0;
        if (c.id == rejectId) {
            *status = 0x77;
            return McuOutcome::Answered;
        }
        switch (c.id) {
        case 0x10:
            CHECK(size == 4);
            if (word(payload, 0) == 1) {
                CHECK(!semaphore);
                ++semaphoreTakes;
                semaphore = !patchPresent && !semaphoreBusy;
                *status = patchPresent ? 1 : semaphoreBusy ? 0 : 2;
            } else {
                CHECK(semaphore);
                ++semaphoreReleases;
                semaphore = false;
                *status = semaphoreKept ? 0 : 3;
            }
            trace.push_back(semaphore ? "take" : "release");
            break;
        case 0x01:
        case 0x05:
            CHECK(size == 12 && (!receiving || gotten == pendingSize));
            CHECK((c.id == 0x05) == semaphore); // the patch goes under the semaphore
            pendingAddress = word(payload, 0);
            pendingSize = word(payload, 4);
            pendingMode = word(payload, 8);
            gotten = 0;
            receiving = true;
            memory[pendingAddress].clear();
            break;
        case 0x07:
            CHECK(semaphore && size == 4 && gotten == pendingSize);
            patched = true;
            if (cancelInFinish)
                cancelAfter = operations - 1;
            trace.push_back("patched");
            break;
        case 0x02:
            CHECK(!semaphore && size == 8 && gotten == pendingSize);
            startOption = word(payload, 0);
            startAddress = word(payload, 4);
            ready = !neverReady;
            readyAt = slept + readyMs;
            trace.push_back("start");
            break;
        default:
            CHECK(false && "unexpected command");
        }
        return McuOutcome::Answered;
    }
    bool scatter(const uint8_t *data, size_t size) override
    {
        if (transportFails())
            return false;
        CHECK(receiving && size && size <= 4096 && gotten + size <= pendingSize);
        gotten += static_cast<uint32_t>(size);
        memory[pendingAddress].insert(memory[pendingAddress].end(), data, data + size);
        return true;
    }
    void quiesce() override
    {
        ++quiesced;
        interrupts = false;
    }
    bool prepareDma() override
    {
        CHECK(!inReset && initDone && !interrupts);
        trace.push_back("dma");
        if (dmaFails || gone)
            return false;
        dma = interrupts = true;
        return true;
    }
    void halt() override
    {
        CHECK(!interrupts);
        ++halted;
        dma = false;
    }
};

struct Images {
    Bytes patchData = Bytes(90000), ramData = Bytes(5000);
    FirmwarePlan patch = {}, ram = {};
    Images()
    {
        for (size_t i = 0; i < patchData.size(); ++i)
            patchData[i] = static_cast<uint8_t>(i * 7);
        for (size_t i = 0; i < ramData.size(); ++i)
            ramData[i] = static_cast<uint8_t>(i * 13);
        patch.count = 1;
        patch.chunks[0] = {patchData.data(), 90000, 0x900000, 0x80000009, true};
        ram.count = 3;
        ram.chunks[0] = {ramData.data(), 4096, 0x91b000, 0x80000009, true};
        ram.chunks[1] = {ramData.data() + 4096, 100, 0, 0x80000000, false};
        ram.chunks[2] = {ramData.data() + 4196, 804, 0x2015c00, 0x80000000, true};
        ram.startAddress = 0x2015c00;
        ram.startOption = 1;
    }
};

// A chip with a finished bring-up: DMA and interrupts run. Counters start over.
static SimChip started(const Images &images)
{
    SimChip chip;
    CHECK(bringUp(chip, BringupMode::First, images.patch, images.ram).error == BringupError::None);
    CHECK(chip.dma && chip.interrupts && chip.ready);
    chip.operations = chip.transport = 0;
    chip.quiesced = chip.halted = chip.resets = chip.semaphoreTakes = chip.semaphoreReleases = 0;
    chip.trace.clear();
    return chip;
}

// What has to hold after any end of a bring-up.
static void checkEnd(const SimChip &chip, const BringupResult &result, bool reset = false)
{
    if (result.error == BringupError::None) {
        CHECK(chip.ready && chip.dma && chip.interrupts && !chip.semaphore && chip.halted == 0);
    } else if (chip.resets || reset) {
        CHECK(!chip.dma && !chip.interrupts && chip.halted == 1);
    } else {
        CHECK(!chip.dma && chip.halted <= 1 && chip.halted == chip.quiesced); // before or just at the reset
    }
    CHECK(chip.semaphoreReleases <= chip.semaphoreTakes);
    CHECK(chip.slept + chip.commandMs < 5000); // nothing adds up: at most one full command timeout
}

static void testGood(const Images &images)
{
    SimChip chip;
    const BringupResult result = bringUp(chip, BringupMode::First, images.patch, images.ram);
    CHECK(result.error == BringupError::None && result.chipId == 0x7922 && result.revision == 0x10);
    checkEnd(chip, result);
    CHECK((chip.trace == std::vector<std::string>{"reset", "dma", "host", "take", "patched", "release", "start"}));
    CHECK(chip.memory[0x900000] == images.patchData && !result.patchWasLoaded && chip.memory.size() == 3);
    CHECK(chip.memory[0x91b000] == Bytes(images.ramData.begin(), images.ramData.begin() + 4096));
    CHECK(chip.memory[0x2015c00] == Bytes(images.ramData.begin() + 4196, images.ramData.end()));
    CHECK(chip.startOption == 1 && chip.startAddress == 0x2015c00 && chip.pciePower == 0x112);

    SimChip high;
    high.chipId = 0xabcd7922; // only 16 bits are the id
    const BringupResult masked = bringUp(high, BringupMode::First, images.patch, images.ram);
    CHECK(masked.error == BringupError::None && masked.chipId == 0x7922 && !masked.ownershipForced);

    SimChip loaded;
    loaded.patchPresent = true;
    const BringupResult again = bringUp(loaded, BringupMode::First, images.patch, images.ram);
    CHECK(again.error == BringupError::None && again.patchWasLoaded && loaded.memory.size() == 2);
    CHECK(loaded.semaphoreReleases == 0); // nothing taken

    chip.slept = 0; // reset of the running chip
    chip.quiesced = 0;
    const BringupResult reset = bringUp(chip, BringupMode::Reset, images.patch, images.ram);
    CHECK(reset.error == BringupError::None && chip.quiesced == 1 && chip.resets == 2);
    CHECK(!reset.ownershipForced);
    chip.ownStuck = true; // hung firmware grants nothing; the reset still works
    chip.ownWanted = chip.firmwareOwns = true;
    const uint64_t before = chip.slept;
    const BringupResult forced = bringUp(chip, BringupMode::Reset, images.patch, images.ram);
    CHECK(forced.error == BringupError::None && forced.ownershipForced && chip.resets == 3);
    CHECK(chip.slept - before == 10 * 52 + 50);
}

// Each limit: just inside works, just outside fails with the right error after the right time.
static void testTimes(const Images &images)
{
    const struct {
        uint64_t SimChip::*delay;
        uint64_t limit;
        BringupError error;
        uint64_t failsAfter; // slept milliseconds in total
    } limits[] = {
        {&SimChip::initMs, 500, BringupError::ResetTimeout, 2 + 50 + 500},
        {&SimChip::hostMs, 500, BringupError::HostOwnTimeout, 2 + 50 + 500},
        {&SimChip::readyMs, 1500, BringupError::ReadyTimeout, 2 + 50 + 1500},
    };
    for (const auto &limit : limits) {
        SimChip in, out;
        in.*limit.delay = limit.limit;
        out.*limit.delay = limit.limit + 1;
        CHECK(bringUp(in, BringupMode::First, images.patch, images.ram).error == BringupError::None);
        CHECK(in.slept == limit.failsAfter);
        CHECK(bringUp(out, BringupMode::First, images.patch, images.ram).error == limit.error);
        CHECK(out.slept == limit.failsAfter);
    }
    // Giving it back to the firmware: 50 ms. Taking it: 2 ms more, for the link to wake up.
    for (uint64_t ms : {50u, 51u, 52u, 53u}) {
        SimChip chip;
        chip.ownWanted = chip.firmwareOwns = false;
        chip.ownMs = ms;
        const BringupError error = bringUp(chip, BringupMode::First, images.patch, images.ram).error;
        CHECK(error == (ms <= 50 ? BringupError::None : BringupError::FirmwareOwnTimeout));
        CHECK(ms <= 50 || (chip.slept == 10 * 50 && chip.ownRequests == 10));
        SimChip running; // firmware owns it already: only the second request has to wait
        running.ownMs = ms;
        const BringupError taking = bringUp(running, BringupMode::Reset, images.patch, images.ram).error;
        CHECK(taking == BringupError::None);
        CHECK(running.ownRequests == (ms <= 52 ? 1 : 10));
    }
    for (int ignored : {9, 10}) { // the tenth request counts, an eleventh isn't made
        SimChip chip;
        chip.ownWanted = chip.firmwareOwns = false;
        chip.ownIgnored = ignored;
        const BringupError error = bringUp(chip, BringupMode::First, images.patch, images.ram).error;
        CHECK(error == (ignored == 9 ? BringupError::None : BringupError::FirmwareOwnTimeout));
    }
    // A hung firmware delays a stop by one short release, not by a second full timeout.
    SimChip hung;
    hung.failAt = 2; // the first piece, then the release
    hung.releaseHangs = true;
    CHECK(bringUp(hung, BringupMode::First, images.patch, images.ram).error == BringupError::ScatterFailed);
    CHECK(hung.commandMs == 500);
    // The cancel lands while a finish is answered: the release after it is short as well.
    SimChip straddled;
    straddled.cancelInFinish = straddled.releaseHangs = true;
    CHECK(bringUp(straddled, BringupMode::First, images.patch, images.ram).error == BringupError::SemaphoreNotReleased);
    CHECK(straddled.commandMs == 500 && straddled.halted == 1);
    SimChip answered;
    answered.cancelInFinish = true;
    CHECK(bringUp(answered, BringupMode::First, images.patch, images.ram).error == BringupError::Cancelled);
    CHECK(answered.semaphoreReleases == 1 && answered.halted == 1);
}

static void testFaults(const Images &images)
{
    const struct {
        std::function<void(SimChip &)> set;
        BringupError error;
        uint32_t detail;
    } cases[] = {
        {[](SimChip &c) { c.gone = true; }, BringupError::DeviceGone, reg::kOwn},
        {[](SimChip &c) { c.firmwareOwnStuck = true, c.ownWanted = c.firmwareOwns = false; }, BringupError::FirmwareOwnTimeout, 0},
        {[](SimChip &c) { c.ownStuck = true, c.ownWanted = c.firmwareOwns = true; }, BringupError::DriverOwnTimeout, reg::kOwnByFirmware},
        {[](SimChip &c) { c.chipId = 0x7961; }, BringupError::WrongChip, 0x7961},
        {[](SimChip &c) { c.resetStuck = true; }, BringupError::ResetTimeout, 0x101},
        {[](SimChip &c) { c.dmaFails = true; }, BringupError::DmaFailed, 0},
        {[](SimChip &c) { c.hostStuck = true; }, BringupError::HostOwnTimeout, reg::kHostOwnFirmware},
        {[](SimChip &c) { c.semaphoreBusy = true; }, BringupError::SemaphoreRefused, 0},
        {[](SimChip &c) { c.semaphoreKept = true; }, BringupError::SemaphoreNotReleased, 0},
        {[](SimChip &c) { c.rejectId = 0x05; }, BringupError::CommandRejected, 0x77},
        {[](SimChip &c) { c.rejectId = 0x07; }, BringupError::CommandRejected, 0x77},
        {[](SimChip &c) { c.rejectId = 0x02; }, BringupError::CommandRejected, 0x77},
        {[](SimChip &c) { c.neverReady = true; }, BringupError::ReadyTimeout, 1},
    };
    for (BringupMode mode : {BringupMode::First, BringupMode::Reset}) {
        for (const auto &fault : cases) {
            const bool reset = mode == BringupMode::Reset;
            SimChip chip = reset ? started(images) : SimChip();
            fault.set(chip);
            const BringupResult result = bringUp(chip, mode, images.patch, images.ram);
            if (reset && (fault.error == BringupError::FirmwareOwnTimeout || fault.error == BringupError::WrongChip)) {
                CHECK(result.error == BringupError::None); // not part of a reset
            } else if (reset && fault.error == BringupError::DriverOwnTimeout) {
                CHECK(result.error == BringupError::None && result.ownershipForced);
            } else {
                CHECK(result.error == fault.error && result.detail == fault.detail);
                CHECK(chip.halted == (chip.resets || reset ? 1 : 0)); // not ours yet, or the wrong chip: left alone
            }
            checkEnd(chip, result, reset);
            CHECK(chip.semaphoreReleases == (chip.semaphoreTakes && !chip.semaphoreBusy ? 1 : 0));
            CHECK(std::strcmp(bringupErrorName(result.error), "unknown"));
            const bool hopeless = result.error == BringupError::DeviceGone || result.error == BringupError::WrongChip;
            CHECK(bringupEnd(result.error) == (result.error == BringupError::None ? BringupEnd::Ok
                                               : hopeless                         ? BringupEnd::GivenUp
                                                                                  : BringupEnd::Failed));
        }
    }
    CHECK(bringupEnd(BringupError::Cancelled) == BringupEnd::GivenUp);
    CHECK(bringupEnd(static_cast<BringupError>(200)) == BringupEnd::GivenUp);
    SimChip good;
    bringUp(good, BringupMode::First, images.patch, images.ram);
    CHECK(good.transport == 1 + 1 + 22 + 1 + 1 + 1 + 1 + 1 + 1 + 1); // 90000 bytes are 22 pieces
    for (long at = 0; at < good.transport; ++at) { // every command and piece fails once
        for (McuOutcome how : {McuOutcome::Timeout, McuOutcome::Failed}) {
            for (BringupMode mode : {BringupMode::First, BringupMode::Reset}) {
                const bool reset = mode == BringupMode::Reset;
                SimChip chip = reset ? started(images) : SimChip();
                chip.failAt = at;
                chip.failHow = how;
                const BringupResult result = bringUp(chip, mode, images.patch, images.ram);
                CHECK(result.error != BringupError::None);
                checkEnd(chip, result, reset);
                if (at != 25) // the release itself is the one that failed
                    CHECK(!chip.semaphore);
            }
        }
    }
    for (BringupMode mode : {BringupMode::First, BringupMode::Reset}) { // removal or cancel at every point
        for (long at = 0; at < good.operations; ++at) {
            const bool reset = mode == BringupMode::Reset;
            SimChip gone = reset ? started(images) : SimChip(), cancelled = gone;
            gone.goneAfter = cancelled.cancelAfter = at;
            BringupResult result = bringUp(gone, mode, images.patch, images.ram);
            CHECK(result.error != BringupError::None || at >= gone.operations);
            checkEnd(gone, result, reset);
            result = bringUp(cancelled, mode, images.patch, images.ram);
            CHECK(result.error == BringupError::Cancelled || at >= cancelled.operations - 1); // else: it won
            checkEnd(cancelled, result, reset);
            CHECK(!cancelled.semaphore); // released also after a cancel
            CHECK(cancelled.operations <= at + 8); // noticed soon
        }
    }
}

static void testCoordinator()
{
    ResetCoordinator c;
    CHECK(c.stop() == ChipAction::None && c.requestReset(0, 0) == ChipAction::None && c.retry(0) == ChipAction::None);
    CHECK(c.start() == ChipAction::Start && c.start() == ChipAction::None && c.generation() == 1);
    CHECK(c.finished(0, BringupEnd::Ok, 0) == ChipAction::None && c.state() == ChipState::Working); // not this one
    CHECK(c.finished(1, BringupEnd::Ok, 0) == ChipAction::None && c.state() == ChipState::Running);
    CHECK(c.finished(1, BringupEnd::Failed, 0) == ChipAction::None && c.state() == ChipState::Running); // only once
    CHECK(c.requestReset(1, 10) == ChipAction::Reset && c.generation() == 2);
    CHECK(c.requestReset(1, 10) == ChipAction::None); // two reports of one hang: one reset
    c.finished(2, BringupEnd::Ok, 20);
    CHECK(c.requestReset(1, 30) == ChipAction::None && c.state() == ChipState::Running); // a late report
    CHECK(c.resets() == 1 && c.staleRequests() == 3);

    CHECK(c.requestReset(2, 40) == ChipAction::Reset); // fails three times: given up
    c.finished(3, BringupEnd::Failed, 50);
    CHECK(c.state() == ChipState::Waiting && c.retryAt() == 1050 && c.retry(1049) == ChipAction::None);
    CHECK(c.retry(1050) == ChipAction::Reset && c.generation() == 4); // the same kind again
    c.finished(4, BringupEnd::Failed, 1060);
    CHECK(c.retryAt() == 3060 && c.retry(3060) == ChipAction::Reset);
    c.finished(5, BringupEnd::Failed, 3070);
    CHECK(c.state() == ChipState::Failed && c.retry(1 << 30) == ChipAction::None);
    CHECK(c.start() == ChipAction::None && c.stop() == ChipAction::None && c.state() == ChipState::Stopped);

    CHECK(c.start() == ChipAction::Start);
    c.finished(6, BringupEnd::Failed, 0);
    CHECK(c.retry(1000) == ChipAction::Start); // a first start is retried as one, whatever came before
    c.finished(7, BringupEnd::Ok, 1000);
    uint64_t now = 2000;
    for (uint32_t i = 0; i < ResetCoordinator::kMaxResets; ++i) {
        CHECK(c.requestReset(c.generation(), now += 100) == ChipAction::Reset);
        c.finished(c.generation(), BringupEnd::Ok, now);
    }
    CHECK(c.requestReset(c.generation(), now) == ChipAction::Halt && c.state() == ChipState::Failed); // a storm
    c.stop();
    c.start();
    c.finished(c.generation(), BringupEnd::Ok, 0);
    for (int i = 0; i < 50; ++i) { // the same number of resets, spread out, is fine
        CHECK(c.requestReset(c.generation(), now += 12000) == ChipAction::Reset);
        c.finished(c.generation(), BringupEnd::Ok, now);
    }
    CHECK(c.stop() == ChipAction::Halt && c.state() == ChipState::Stopped);

    c.start();
    CHECK(c.stop() == ChipAction::Cancel && c.state() == ChipState::Stopping && c.stop() == ChipAction::None);
    CHECK(c.finished(c.generation(), BringupEnd::Ok, 0) == ChipAction::Halt && c.state() == ChipState::Stopped); // won the race
    c.start();
    c.stop();
    CHECK(c.finished(c.generation(), BringupEnd::Failed, 0) == ChipAction::None && c.state() == ChipState::Stopped);
    c.start();
    c.finished(c.generation(), BringupEnd::Failed, 0);
    CHECK(c.state() == ChipState::Waiting && c.stop() == ChipAction::None && c.retry(1 << 30) == ChipAction::None);

    // Off and on while a bring-up winds down: it comes back. Off again: it doesn't.
    for (BringupEnd end : {BringupEnd::Ok, BringupEnd::Failed, BringupEnd::GivenUp}) {
        c.start();
        c.stop();
        CHECK(c.start() == ChipAction::None && c.state() == ChipState::Stopping);
        const ChipAction again = end == BringupEnd::Ok ? ChipAction::Reset : ChipAction::Start;
        CHECK(c.finished(c.generation(), end, 0) == again && c.state() == ChipState::Working);
        c.stop();
        c.start();
        CHECK(c.stop() == ChipAction::None); // forgotten
        c.finished(c.generation(), end, 0);
        CHECK(c.state() == ChipState::Stopped);
    }
    c.start();
    CHECK(c.finished(c.generation(), BringupEnd::GivenUp, 0) == ChipAction::None && c.state() == ChipState::Failed);
    c.stop();
    c.start(); // the last of three attempts is stopped and wanted again: attempts count from one
    c.finished(c.generation(), BringupEnd::Failed, 0);
    c.retry(1000);
    c.finished(c.generation(), BringupEnd::Failed, 1000);
    CHECK(c.retry(3000) == ChipAction::Start && c.stop() == ChipAction::Cancel);
    c.start();
    c.finished(c.generation(), BringupEnd::Failed, 3000);
    c.finished(c.generation(), BringupEnd::Failed, 3000);
    CHECK(c.state() == ChipState::Waiting && c.retryAt() == 4000);
    c.stop();
    c.start(); // a fault seen before stop and start belongs to the old bring-up
    c.requestReset(c.generation(), 0);
    c.stop();
    c.start();
    CHECK(c.finished(c.generation(), BringupEnd::Failed, 0) == ChipAction::Start);
    CHECK(c.finished(c.generation(), BringupEnd::Ok, 0) == ChipAction::None && c.state() == ChipState::Running);
    c.stop();
    c.start(); // a firmware assert between ready and the end of the bring-up isn't lost
    CHECK(c.requestReset(c.generation(), 5) == ChipAction::None && c.requestReset(c.generation() - 1, 5) == ChipAction::None);
    CHECK(c.finished(c.generation(), BringupEnd::Ok, 6) == ChipAction::Reset && c.state() == ChipState::Working);
    CHECK(c.finished(c.generation(), BringupEnd::Ok, 7) == ChipAction::None && c.state() == ChipState::Running);
    for (uint32_t i = 1; i < ResetCoordinator::kMaxResets; ++i) {
        c.requestReset(c.generation(), 1000);
        c.finished(c.generation(), BringupEnd::Ok, 1000);
    }
    CHECK(c.requestReset(c.generation(), 3) == ChipAction::Halt); // a clock that jumps back doesn't open the limit

    std::mt19937 random(7); // any order of events: never two bring-ups, never one running after Stopped
    for (int round = 0; round < 200; ++round) {
        ResetCoordinator r;
        bool working = false, up = false;
        uint64_t t = 0;
        for (int i = 0; i < 2000; ++i) {
            t += random() % 3000;
            ChipAction action = ChipAction::None;
            switch (random() % 6) {
            case 0:
                action = r.start();
                break;
            case 1:
                if (random() % 8 == 0)
                    action = r.stop();
                break;
            case 2:
                action = r.requestReset(r.generation() - random() % 2, t);
                break;
            case 3:
                action = r.retry(t);
                break;
            default:
                if (working && random() % 2) {
                    working = false;
                    const uint32_t pick = random() % 5;
                    up = pick < 3;
                    action = r.finished(r.generation(), up ? BringupEnd::Ok : pick == 3 ? BringupEnd::Failed : BringupEnd::GivenUp, t);
                }
            }
            if (action == ChipAction::Start || action == ChipAction::Reset) {
                CHECK(!working);
                CHECK(action == ChipAction::Start ? !up : true);
                working = true;
                up = false;
            } else if (action == ChipAction::Halt) {
                CHECK(up);
                up = false;
            } else if (action == ChipAction::Cancel) {
                CHECK(working);
            }
            CHECK(working == (r.state() == ChipState::Working || r.state() == ChipState::Stopping));
            CHECK(up == (r.state() == ChipState::Running));
        }
    }
}

int main()
{
    const Images images;
    testMap();
    testGood(images);
    testTimes(images);
    testFaults(images);
    testCoordinator();
    std::printf("bringup: %s\n", failures ? "FAILED" : "ok");
    return failures != 0;
}
