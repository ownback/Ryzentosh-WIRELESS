// SPDX-License-Identifier: GPL-3.0-only
// Decides when the Wi-Fi subsystem is started, reset, retried or given up. Pure logic:
// the caller serialises all calls, runs the returned action and reports its end. Every
// time is the same monotonic clock in milliseconds. A bring-up that never ends can't be
// handled here; ChipAccess bounds every call so that it does.
// A chip-wide reset would take Bluetooth down too, so there is none: after the limits
// below Wi-Fi stays down and Bluetooth isn't touched.
#ifndef RZW_RESET_COORDINATOR_HPP
#define RZW_RESET_COORDINATOR_HPP

#include <stddef.h>
#include <stdint.h>

namespace rzw {
namespace chip {

enum class ChipState : uint8_t {
    Stopped,
    Working, // a start or reset runs
    Running,
    Waiting,  // a failed attempt is retried at retryAt()
    Stopping, // a start or reset runs and has been told to give up
    Failed,   // given up until stop() and start()
};

enum class BringupEnd : uint8_t {
    Ok,
    Failed,  // worth another attempt
    GivenUp, // device gone, wrong chip or cancelled
};

enum class ChipAction : uint8_t {
    None,
    Start,  // run bringUp(First)
    Reset,  // run bringUp(Reset)
    Cancel, // make ChipAccess::cancelled() true for this generation
    Halt,   // stop the running chip: ChipAccess::quiesce and halt
};

class ResetCoordinator {
public:
    static constexpr uint32_t kMaxAttempts = 3;       // in a row
    static constexpr uint32_t kMaxResets = 5;         // asked for while running,
    static constexpr uint64_t kResetWindowMs = 60000; // within this time
    static constexpr uint64_t kRetryMs = 1000;        // times the attempts so far

    // While a stopped bring-up still winds down, start() is remembered and finished() returns
    // the action; stop() forgets it again.
    ChipAction start();
    ChipAction stop();

    // The bringUp of this generation ended.
    ChipAction finished(uint32_t generation, BringupEnd end, uint64_t nowMs);

    // Something is wrong with the firmware that this generation started. During a bring-up
    // report only what its own result can't show, such as a firmware assert: if the bring-up
    // ends well, it is reset at once. Reports about an older generation are only counted.
    ChipAction requestReset(uint32_t generation, uint64_t nowMs);

    // Call at or after retryAt(). If it is early, it does nothing and state() stays Waiting.
    ChipAction retry(uint64_t nowMs);

    // Goes up with every start, reset and retry. A reporter latches it when that generation's
    // interrupts go on (prepareDma) or its command is sent, never when it reports: a late
    // report of the old firmware must not look like one of the new.
    uint32_t generation() const { return generation_; }
    ChipState state() const { return state_; }
    uint64_t retryAt() const { return retryAt_; }
    uint64_t resets() const { return resets_; }
    uint64_t staleRequests() const { return stale_; }

private:
    ChipAction begin(ChipAction action);
    ChipAction resetNow(uint64_t nowMs);
    void forget();

    ChipState state_ = ChipState::Stopped;
    ChipAction last_ = ChipAction::None; // what a retry repeats
    bool startAgain_ = false; // start() came while Stopping
    bool faultSeen_ = false;  // a report came while Working
    uint32_t generation_ = 0;
    uint32_t attempts_ = 0;
    uint64_t retryAt_ = 0;
    uint64_t resets_ = 0;
    uint64_t stale_ = 0;
    uint64_t recent_[kMaxResets] = {}; // times of the last resets, a ring
    uint32_t recentCount_ = 0;
    uint32_t recentNext_ = 0;
};

} // namespace chip
} // namespace rzw

#endif
