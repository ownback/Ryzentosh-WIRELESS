// SPDX-License-Identifier: GPL-3.0-only
// Decides when the Wi-Fi subsystem is started, reset, retried or given up. Pure logic:
// the caller serialises all calls, runs the returned action and reports its end.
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

enum class ChipAction : uint8_t {
    None,
    Start,  // run bringUp(First)
    Reset,  // run bringUp(Reset)
    Cancel, // make the running bringUp return
    Halt,   // stop the running chip: ChipAccess::quiesce and halt
};

class ResetCoordinator {
public:
    static constexpr uint32_t kMaxAttempts = 3;       // in a row
    static constexpr uint32_t kMaxResets = 5;         // asked for while running,
    static constexpr uint64_t kResetWindowMs = 60000; // within this time
    static constexpr uint64_t kRetryMs = 1000;        // times the attempts so far

    ChipAction start();
    ChipAction stop();

    // The bringUp of this generation ended.
    ChipAction finished(uint32_t generation, bool ok, uint64_t nowMs);

    // Something is wrong with the firmware that this generation started. Reports about an
    // older one, or while a reset is under way, are stale and only counted.
    ChipAction requestReset(uint32_t generation, uint64_t nowMs);

    // Call at or after retryAt().
    ChipAction retry(uint64_t nowMs);

    // Goes up with every start, reset and retry. Tag MCU waits and interrupts with it.
    uint32_t generation() const { return generation_; }
    ChipState state() const { return state_; }
    uint64_t retryAt() const { return retryAt_; }
    uint64_t resets() const { return resets_; }
    uint64_t staleRequests() const { return stale_; }

private:
    ChipAction begin(ChipAction action);

    ChipState state_ = ChipState::Stopped;
    ChipAction last_ = ChipAction::None; // what a retry repeats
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
