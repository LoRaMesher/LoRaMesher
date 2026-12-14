/**
 * @file superframe_timeline.cpp
 * @brief Superframe schedule arithmetic, independent of any clock or task
 */

#include "superframe_timeline.hpp"

#include <algorithm>

#include "utils/time_utils.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {

bool SuperframeTimeline::Start(uint32_t now) {
    if (!update_start_on_new_superframe_) {
        return false;
    }
    superframe_start_time_ = now;
    last_slot_ = kNoSlot;
    return true;
}

bool SuperframeTimeline::ResumeAt(uint32_t now, uint32_t last_known_start,
                                  uint16_t total_slots,
                                  uint32_t slot_duration_ms,
                                  uint32_t superframes_completed) {
    if (total_slots == 0 || slot_duration_ms == 0 ||
        !utils::TimeReached(now, last_known_start)) {
        return false;
    }

    const uint32_t superframe_ms = total_slots * slot_duration_ms;
    const uint32_t elapsed_superframes =
        (now - last_known_start) / superframe_ms;

    total_slots_ = total_slots;
    slot_duration_ms_ = slot_duration_ms;
    superframe_start_time_ =
        last_known_start + elapsed_superframes * superframe_ms;
    superframes_completed_ = superframes_completed + elapsed_superframes;
    update_start_on_new_superframe_ = false;
    last_slot_ = static_cast<uint16_t>((now - superframe_start_time_) /
                                       slot_duration_ms);
    return true;
}

bool SuperframeTimeline::BeginNewSuperframe(uint32_t now) {
    superframes_completed_++;

    bool start_moved = true;
    if (update_start_on_new_superframe_) {
        superframe_start_time_ = now;
    } else if (now >= EndTime()) {
        superframe_start_time_ =
            superframe_start_time_ + SuperframeDurationMs();
    } else {
        start_moved = false;
    }

    last_slot_ = 0;
    return start_moved;
}

void SuperframeTimeline::Reset() {
    update_start_on_new_superframe_ = true;
    superframe_start_time_ = 0;
    last_slot_ = kNoSlot;
    superframes_completed_ = 0;
}

uint16_t SuperframeTimeline::CurrentSlot(uint32_t now) const {
    if (now < superframe_start_time_) {
        return 0;
    }

    const uint32_t elapsed = now - superframe_start_time_;
    if (auto_advance_) {
        return static_cast<uint16_t>((elapsed / slot_duration_ms_) %
                                     total_slots_);
    }

    if (elapsed >= SuperframeDurationMs()) {
        return total_slots_ - 1;
    }
    return static_cast<uint16_t>(elapsed / slot_duration_ms_);
}

uint32_t SuperframeTimeline::TimeInSlot(uint32_t now) const {
    const uint32_t slot_start = SlotStartTime(CurrentSlot(now));
    if (now < slot_start) {
        return 0;
    }
    return now - slot_start;
}

uint32_t SuperframeTimeline::TimeRemainingInSlot(uint32_t now) const {
    const uint32_t slot_end = SlotEndTime(CurrentSlot(now));
    if (now >= slot_end) {
        return 0;
    }
    return slot_end - now;
}

uint32_t SuperframeTimeline::TimeSinceStart(uint32_t now) const {
    if (now < superframe_start_time_) {
        return 0;
    }
    return now - superframe_start_time_;
}

bool SuperframeTimeline::IsSuperframeOver(uint32_t now) const {
    return now - superframe_start_time_ >= SuperframeDurationMs();
}

bool SuperframeTimeline::IsUnhandledSlot(uint32_t now, uint16_t current_slot,
                                         bool& new_superframe) const {
    new_superframe = false;
    const uint16_t last_slot = last_slot_;
    if (last_slot == kNoSlot || current_slot > last_slot) {
        return true;
    }
    if (current_slot == last_slot) {
        return false;
    }
    // Wrap-around, also when a large time jump skips slot 0 entirely
    new_superframe = now >= EndTime();
    return new_superframe;
}

SuperframeTimeline::SyncOutcome SuperframeTimeline::SynchronizeWith(
    uint32_t now, uint32_t external_slot_start_time, uint16_t external_slot) {
    const uint32_t slot_duration = slot_duration_ms_;
    const uint32_t elapsed_time = external_slot * slot_duration;
    const uint32_t superframe_duration = slot_duration * total_slots_;
    SyncOutcome outcome{SyncKind::ADJUSTED, superframe_start_time_, 0};

    if (elapsed_time > external_slot_start_time) {
        outcome.kind = SyncKind::EXTERNAL_START;
        superframe_start_time_ = external_slot_start_time;
    } else if (external_slot_start_time > now + superframe_duration) {
        outcome.kind = SyncKind::CURRENT_TIME;
        superframe_start_time_ = now;
    } else {
        superframe_start_time_ = external_slot_start_time;
        outcome.drift_ms = utils::WrapToPeriod(
            static_cast<int32_t>(external_slot_start_time - outcome.old_start),
            superframe_duration);
    }

    last_slot_ = (external_slot > 0) ? (external_slot - 1) : 0;
    return outcome;
}

uint32_t SuperframeTimeline::NextEventTimeout(uint32_t now) const {
    const uint16_t current_slot = CurrentSlot(now);

    // A slot boundary passed after the last state update, e.g. while the
    // slot callback ran or a higher-priority task held the CPU right after a
    // wake-up notice. Handle that slot now: waiting for the boundary after
    // the current slot would skip it, and leave the caller a slot behind.
    bool new_superframe = false;
    if (last_slot_ != kNoSlot &&
        IsUnhandledSlot(now, current_slot, new_superframe)) {
        return kMinEventTimeoutMs;
    }

    const uint32_t next_slot_time = SlotEndTime(current_slot);
    const uint32_t next_event_time = std::min(next_slot_time, EndTime());
    if (now >= next_event_time) {
        return kMinEventTimeoutMs;
    }

    // A wait that ends just before a boundary (a notification, or the RTOS
    // tick running slightly ahead of the clock) re-waits only until the
    // boundary, not past it.
    const uint32_t timeout = next_event_time - now;
    return std::max(std::min(timeout, kMaxEventTimeoutMs), kMinEventTimeoutMs);
}

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
