// SPDX-License-Identifier: GPL-3.0-only
#include "ResetCoordinator.hpp"

namespace rzw {
namespace chip {

ChipAction ResetCoordinator::begin(ChipAction action)
{
    state_ = ChipState::Working;
    faultSeen_ = startAgain_ = false;
    ++generation_;
    ++attempts_;
    last_ = action;
    return action;
}

void ResetCoordinator::forget()
{
    attempts_ = 0;
    recentCount_ = recentNext_ = 0;
}

ChipAction ResetCoordinator::start()
{
    if (state_ == ChipState::Stopping)
        startAgain_ = true;
    if (state_ != ChipState::Stopped)
        return ChipAction::None;
    forget();
    return begin(ChipAction::Start);
}

ChipAction ResetCoordinator::stop()
{
    startAgain_ = false;
    switch (state_) {
    case ChipState::Working:
        state_ = ChipState::Stopping;
        return ChipAction::Cancel;
    case ChipState::Running:
        state_ = ChipState::Stopped;
        return ChipAction::Halt;
    case ChipState::Waiting:
    case ChipState::Failed:
        state_ = ChipState::Stopped;
        return ChipAction::None; // a failed bringUp has already halted the chip
    case ChipState::Stopped:
    case ChipState::Stopping:
        break;
    }
    return ChipAction::None;
}

ChipAction ResetCoordinator::finished(uint32_t generation, BringupEnd end, uint64_t nowMs)
{
    if (generation != generation_)
        return ChipAction::None;
    const bool ok = end == BringupEnd::Ok; // it may have won the race with a cancel
    if (state_ == ChipState::Stopping) {
        if (startAgain_) {
            forget();
            return begin(ok ? ChipAction::Reset : ChipAction::Start); // a running chip is reset
        }
        state_ = ChipState::Stopped;
        return ok ? ChipAction::Halt : ChipAction::None;
    }
    if (state_ != ChipState::Working)
        return ChipAction::None;
    if (ok) {
        state_ = ChipState::Running;
        attempts_ = 0;
        if (faultSeen_)
            return resetNow(nowMs);
    } else if (end == BringupEnd::GivenUp || attempts_ >= kMaxAttempts) {
        state_ = ChipState::Failed;
    } else {
        state_ = ChipState::Waiting;
        retryAt_ = nowMs + kRetryMs * attempts_;
    }
    return ChipAction::None;
}

ChipAction ResetCoordinator::resetNow(uint64_t nowMs)
{
    const uint64_t oldest = recent_[recentNext_]; // of the last kMaxResets
    if (recentCount_ == kMaxResets && (nowMs < oldest || nowMs - oldest < kResetWindowMs)) {
        state_ = ChipState::Failed; // a storm: resetting doesn't help
        return ChipAction::Halt;
    }
    recent_[recentNext_] = nowMs;
    recentNext_ = (recentNext_ + 1) % kMaxResets;
    if (recentCount_ < kMaxResets)
        ++recentCount_;
    ++resets_;
    return begin(ChipAction::Reset);
}

ChipAction ResetCoordinator::requestReset(uint32_t generation, uint64_t nowMs)
{
    if (generation == generation_ && state_ == ChipState::Running)
        return resetNow(nowMs);
    if (generation == generation_ && state_ == ChipState::Working)
        faultSeen_ = true;
    else
        ++stale_;
    return ChipAction::None;
}

ChipAction ResetCoordinator::retry(uint64_t nowMs)
{
    if (state_ != ChipState::Waiting || nowMs < retryAt_)
        return ChipAction::None;
    return begin(last_);
}

} // namespace chip
} // namespace rzw
