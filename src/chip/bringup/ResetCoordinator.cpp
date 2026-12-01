// SPDX-License-Identifier: GPL-3.0-only
#include "ResetCoordinator.hpp"

namespace rzw {
namespace chip {

ChipAction ResetCoordinator::begin(ChipAction action)
{
    state_ = ChipState::Working;
    ++generation_;
    ++attempts_;
    ranBefore_ = true;
    return action;
}

ChipAction ResetCoordinator::start()
{
    if (state_ != ChipState::Stopped)
        return ChipAction::None;
    attempts_ = 0;
    recentCount_ = recentNext_ = 0;
    ranBefore_ = false;
    return begin(ChipAction::Start);
}

ChipAction ResetCoordinator::stop()
{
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
        return ChipAction::None; // a failed bringUp has already quiesced the chip
    case ChipState::Stopped:
    case ChipState::Stopping:
        break;
    }
    return ChipAction::None;
}

ChipAction ResetCoordinator::finished(uint32_t generation, bool ok, uint64_t nowMs)
{
    if (generation != generation_)
        return ChipAction::None;
    if (state_ == ChipState::Stopping) {
        state_ = ChipState::Stopped;
        return ok ? ChipAction::Halt : ChipAction::None; // it may have won the race with the cancel
    }
    if (state_ != ChipState::Working)
        return ChipAction::None;
    if (ok) {
        state_ = ChipState::Running;
        attempts_ = 0;
    } else if (attempts_ >= kMaxAttempts) {
        state_ = ChipState::Failed;
    } else {
        state_ = ChipState::Waiting;
        retryAt_ = nowMs + kRetryMs * attempts_;
    }
    return ChipAction::None;
}

ChipAction ResetCoordinator::requestReset(uint32_t generation, uint64_t nowMs)
{
    if (state_ != ChipState::Running || generation != generation_) {
        ++stale_;
        return ChipAction::None;
    }
    if (recentCount_ == kMaxResets && nowMs - recent_[recentNext_] < kResetWindowMs) {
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

ChipAction ResetCoordinator::retry(uint64_t nowMs)
{
    if (state_ != ChipState::Waiting || nowMs < retryAt_)
        return ChipAction::None;
    return begin(ranBefore_ && resets_ ? ChipAction::Reset : ChipAction::Start);
}

} // namespace chip
} // namespace rzw
