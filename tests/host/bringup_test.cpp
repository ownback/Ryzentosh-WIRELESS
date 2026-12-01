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
    uint32_t rejectId = 0x100;
    long cancelAfter = -1, goneAfter = -1; // after this many operations of any kind

    // What the sequence did.
    long operations = 0, transport = 0;
    uint64_t slept = 0;
    bool firmwareOwns = true, hostOwned = false, inReset = false, initDone = true, ready = false;
    bool semaphore = false, dma = false, interrupts = false, started = false;
    int quiesced = 0, halted = 0, resets = 0, semaphoreTakes = 0, semaphoreReleases = 0;
    uint32_t pciePower = 0x12, startOption = 99, startAddress = 99;
    uint32_t pendingAddress = 0, pendingSize = 0, pendingMode = 0, gotten = 0;
    bool receiving = false, patchCommand = false;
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
            return firmwareOwns ? reg::kOwnByFirmware : 0;
        case reg::kMisc:
            return ready ? 3 : 1;
        case reg::kHostOwn:
            return hostOwned ? 0 : reg::kHostOwnFirmware;
        case reg::kChipId:
            return chipId;
        case reg::kRevision:
            return 0x8a10;
        case reg::kWifiReset:
            return (inReset ? 0 : reg::kWifiResetRelease) | (initDone ? reg::kWifiInitDone : 0) | 0x100;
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
            if (value == reg::kOwnSet && !firmwareOwnStuck)
                firmwareOwns = true;
            else if (value == reg::kOwnClear && !ownStuck)
                firmwareOwns = false;
            CHECK(value == reg::kOwnSet || value == reg::kOwnClear);
            break;
        case reg::kWifiReset:
            CHECK(value & 0x100); // other bits kept
            if (!(value & reg::kWifiResetRelease)) {
                CHECK(!interrupts); // nobody may touch the subsystem now
                inReset = true;
                initDone = ready = hostOwned = semaphore = receiving = false;
                ++resets;
                trace.push_back("reset");
            } else {
                CHECK(inReset && slept >= 50);
                inReset = false;
                initDone = !resetStuck;
            }
            break;
        case reg::kHostOwn:
            CHECK(value == reg::kHostOwnDriver && dma && initDone);
            hostOwned = !hostStuck;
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
    McuOutcome command(McuCommand c, const void *payload, size_t size, uint32_t *status) override
    {
        if (transportFails())
            return gone ? McuOutcome::Timeout : failHow;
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
            trace.push_back("patched");
            break;
        case 0x02:
            CHECK(!semaphore && size == 8 && gotten == pendingSize);
            startOption = word(payload, 0);
            startAddress = word(payload, 4);
            ready = !neverReady;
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
    CHECK(chip.slept < 5000);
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

    SimChip loaded;
    loaded.patchPresent = true;
    const BringupResult again = bringUp(loaded, BringupMode::First, images.patch, images.ram);
    CHECK(again.error == BringupError::None && again.patchWasLoaded && loaded.memory.size() == 2);
    CHECK(loaded.semaphoreReleases == 0); // nothing taken

    chip.slept = 0; // reset of the running chip
    chip.quiesced = 0;
    const BringupResult reset = bringUp(chip, BringupMode::Reset, images.patch, images.ram);
    CHECK(reset.error == BringupError::None && chip.quiesced == 1 && chip.resets == 2);
    chip.ownStuck = true; // hung firmware grants nothing; the reset still works
    chip.firmwareOwns = true;
    chip.slept = 0;
    CHECK(bringUp(chip, BringupMode::Reset, images.patch, images.ram).error == BringupError::None);
    CHECK(chip.resets == 3);
}

static void testFaults(const Images &images)
{
    const struct {
        std::function<void(SimChip &)> set;
        BringupError error;
        uint32_t detail;
    } cases[] = {
        {[](SimChip &c) { c.gone = true; }, BringupError::DeviceGone, reg::kOwn},
        {[](SimChip &c) { c.firmwareOwnStuck = true, c.firmwareOwns = false; }, BringupError::FirmwareOwnTimeout, 0},
        {[](SimChip &c) { c.ownStuck = true; }, BringupError::DriverOwnTimeout, reg::kOwnByFirmware},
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
    for (const auto &fault : cases) {
        SimChip chip;
        fault.set(chip);
        const BringupResult result = bringUp(chip, BringupMode::First, images.patch, images.ram);
        CHECK(result.error == fault.error && result.detail == fault.detail);
        checkEnd(chip, result);
        CHECK(chip.halted == (chip.resets ? 1 : 0)); // not ours yet, or the wrong chip: left alone
        CHECK(chip.semaphoreReleases == (chip.semaphoreTakes && !chip.semaphoreBusy ? 1 : 0));
        CHECK(std::strcmp(bringupErrorName(result.error), "unknown"));
    }
    SimChip good;
    bringUp(good, BringupMode::First, images.patch, images.ram);
    CHECK(good.transport == 1 + 1 + 22 + 1 + 1 + 1 + 1 + 1 + 1 + 1); // 90000 bytes are 22 pieces
    for (long at = 0; at < good.transport; ++at) { // every command and piece fails once
        for (McuOutcome how : {McuOutcome::Timeout, McuOutcome::Failed}) {
            SimChip chip;
            chip.failAt = at;
            chip.failHow = how;
            const BringupResult result = bringUp(chip, BringupMode::First, images.patch, images.ram);
            CHECK(result.error != BringupError::None);
            checkEnd(chip, result);
            if (at != 25) // the release itself is the one that failed
                CHECK(!chip.semaphore);
        }
    }
    for (BringupMode mode : {BringupMode::First, BringupMode::Reset}) { // removal or cancel at every point
        for (long at = 0; at < good.operations; ++at) {
            SimChip gone, cancelled;
            gone.goneAfter = cancelled.cancelAfter = at;
            BringupResult result = bringUp(gone, mode, images.patch, images.ram);
            CHECK(result.error != BringupError::None || at >= gone.operations);
            checkEnd(gone, result, mode == BringupMode::Reset);
            result = bringUp(cancelled, mode, images.patch, images.ram);
            CHECK(result.error == BringupError::Cancelled || at >= cancelled.operations - 1); // else: it won
            checkEnd(cancelled, result, mode == BringupMode::Reset);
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
    CHECK(c.requestReset(1, 0) == ChipAction::None); // the bring-up's own result decides
    CHECK(c.finished(0, true, 0) == ChipAction::None && c.state() == ChipState::Working); // not this one
    CHECK(c.finished(1, true, 0) == ChipAction::None && c.state() == ChipState::Running);
    CHECK(c.finished(1, false, 0) == ChipAction::None && c.state() == ChipState::Running); // only once
    CHECK(c.requestReset(1, 10) == ChipAction::Reset && c.generation() == 2);
    CHECK(c.requestReset(1, 10) == ChipAction::None); // two reports of one hang: one reset
    c.finished(2, true, 20);
    CHECK(c.requestReset(1, 30) == ChipAction::None && c.state() == ChipState::Running); // a late report
    CHECK(c.resets() == 1 && c.staleRequests() == 4);

    CHECK(c.requestReset(2, 40) == ChipAction::Reset); // fails three times: given up
    c.finished(3, false, 50);
    CHECK(c.state() == ChipState::Waiting && c.retryAt() == 1050 && c.retry(1049) == ChipAction::None);
    CHECK(c.retry(1050) == ChipAction::Reset && c.generation() == 4); // the same kind again
    c.finished(4, false, 1060);
    CHECK(c.retryAt() == 3060 && c.retry(3060) == ChipAction::Reset);
    c.finished(5, false, 3070);
    CHECK(c.state() == ChipState::Failed && c.retry(1 << 30) == ChipAction::None);
    CHECK(c.start() == ChipAction::None && c.stop() == ChipAction::None && c.state() == ChipState::Stopped);

    CHECK(c.start() == ChipAction::Start);
    c.finished(6, false, 0);
    CHECK(c.retry(1000) == ChipAction::Start); // a first start is retried as one, whatever came before
    c.finished(7, true, 1000);
    uint64_t now = 2000;
    for (uint32_t i = 0; i < ResetCoordinator::kMaxResets; ++i) {
        CHECK(c.requestReset(c.generation(), now += 100) == ChipAction::Reset);
        c.finished(c.generation(), true, now);
    }
    CHECK(c.requestReset(c.generation(), now) == ChipAction::Halt && c.state() == ChipState::Failed); // a storm
    c.stop();
    c.start();
    c.finished(c.generation(), true, 0);
    for (int i = 0; i < 50; ++i) { // the same number of resets, spread out, is fine
        CHECK(c.requestReset(c.generation(), now += 12000) == ChipAction::Reset);
        c.finished(c.generation(), true, now);
    }
    CHECK(c.stop() == ChipAction::Halt && c.state() == ChipState::Stopped);

    c.start();
    CHECK(c.stop() == ChipAction::Cancel && c.state() == ChipState::Stopping && c.stop() == ChipAction::None);
    CHECK(c.start() == ChipAction::None); // not before it has ended
    CHECK(c.finished(c.generation(), true, 0) == ChipAction::Halt && c.state() == ChipState::Stopped); // won the race
    c.start();
    c.stop();
    CHECK(c.finished(c.generation(), false, 0) == ChipAction::None && c.state() == ChipState::Stopped);
    c.start();
    c.finished(c.generation(), false, 0);
    CHECK(c.state() == ChipState::Waiting && c.stop() == ChipAction::None && c.retry(1 << 30) == ChipAction::None);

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
                    up = random() % 3 != 0;
                    action = r.finished(r.generation(), up, t);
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
    testFaults(images);
    testCoordinator();
    std::printf("bringup: %s\n", failures ? "FAILED" : "ok");
    return failures != 0;
}
