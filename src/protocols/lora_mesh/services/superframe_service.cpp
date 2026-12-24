/**
 * @file superframe_service.cpp
 * @brief Implementation of superframe management service with automatic update task
 */

#include "superframe_service.hpp"
#include <algorithm>
#include <cstdlib>

#include "config/task_config.hpp"
#include "os/os_port.hpp"
#include "utils/task_monitor.hpp"
#include "utils/time_utils.hpp"

namespace {
using namespace loramesher::types::protocols::lora_mesh;
}  // namespace

namespace loramesher {
namespace protocols {
namespace lora_mesh {

SuperframeService::SuperframeService(uint16_t total_slots,
                                     uint32_t slot_duration_ms)
    : total_slots_(total_slots),
      slot_duration_ms_(slot_duration_ms),
      is_running_(false),
      is_synchronized_(false),
      auto_advance_(true),
      last_slot_(0),
      service_start_time_(0),
      update_interval_ms_(DEFAULT_UPDATE_INTERVAL_MS),
      update_task_handle_(nullptr),
      notification_queue_(nullptr),
      superframes_completed_(0),
      total_timing_error_ms_(0),
      timing_samples_(0),
      last_sync_time_(0),
      sync_drift_accumulator_(0) {
    // Create notification queue for update task
    notification_queue_ = GetRTOS().CreateQueue(
        NOTIFICATION_QUEUE_SIZE, sizeof(SuperframeNotificationType));
    if (!notification_queue_) {
        LOG_ERROR("Failed to create superframe notification queue");
    }
}

SuperframeService::~SuperframeService() {
    LOG_DEBUG("SuperframeService destructor called");

    if (is_running_) {
        StopSuperframe();
    }
    DeleteUpdateTask();

    // Clean up notification queue after task is safely deleted
    if (notification_queue_) {
        GetRTOS().DeleteQueue(notification_queue_);
        notification_queue_ = nullptr;
    }

    LOG_DEBUG("SuperframeService destructor completed");
}

Result SuperframeService::StartSuperframe() {
    if (is_running_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Superframe already running");
    }

    LOG_DEBUG("Starting superframe service...");

    // Initialize timing
    uint32_t current_time = GetRTOS().getTickCount();
    // We cannot update this superframe since after the syncronization,
    // we are setting this to start, and we do not want to update our
    // superframe_start_time_.
    const bool starts_at_slot_zero = update_start_time_in_new_superframe;
    if (starts_at_slot_zero) {
        superframe_start_time_ = current_time;
        is_synchronized_ = true;  // Consider synchronized when starting
        last_slot_ = 0;
        ++schedule_epoch_;
    }

    service_start_time_ = current_time;
    last_sync_time_ = current_time;
    last_slot_handled_ms_ = current_time;

    is_running_ = true;

    // Drain stale notifications from previous Stop/Start cycle
    if (notification_queue_) {
        SuperframeNotificationType stale;
        while (GetRTOS().ReceiveFromQueue(notification_queue_, &stale, 0) ==
               os::QueueResult::kOk) {
            // Discard
        }
    }

    // Release the parked update task, or create it on the first start
    update_gate_.RequestRun();
    if (update_task_handle_ == nullptr) {
        bool task_created = CreateUpdateTask();
        if (!task_created) {
            LOG_ERROR("Failed to create superframe update task");
            return Result(LoraMesherErrorCode::kMemoryError,
                          "Failed to create superframe update task");
        }
    }

    LOG_INFO("Superframe service started - %d slots, %" PRIu32 "ms per slot",
             total_slots_.load(), slot_duration_ms_.load());

    // Notify update task that superframe has started
    // NotifyUpdateTask(SuperframeNotificationType::STARTED);

    // A superframe on this node's own time base begins now, in slot 0. The
    // update task reports slots from the next boundary on, so slot 0 is
    // reported here.
    if (starts_at_slot_zero) {
        SuperframeCallback callback = GetSuperframeCallback();
        if (callback) {
            callback(0, true);
        }
    }

    return Result::Success();
}

Result SuperframeService::ResumeAt(uint32_t last_known_start,
                                   uint16_t total_slots,
                                   uint32_t slot_duration_ms,
                                   uint32_t superframes_completed) {
    if (is_running_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Superframe already running");
    }
    const uint32_t now = GetRTOS().getTickCount();
    if (total_slots == 0 || slot_duration_ms == 0 ||
        !utils::TimeReached(now, last_known_start)) {
        return Result(LoraMesherErrorCode::kInvalidArgument,
                      "Invalid superframe schedule to resume");
    }

    const uint32_t superframe_ms = total_slots * slot_duration_ms;
    const uint32_t elapsed_superframes =
        (now - last_known_start) / superframe_ms;

    total_slots_ = total_slots;
    slot_duration_ms_ = slot_duration_ms;
    superframe_start_time_ =
        last_known_start + elapsed_superframes * superframe_ms;
    superframes_completed_ = superframes_completed + elapsed_superframes;
    update_start_time_in_new_superframe = false;
    is_synchronized_ = true;
    last_slot_ = static_cast<uint16_t>((now - superframe_start_time_) /
                                       slot_duration_ms);

    LOG_INFO("Resuming superframe #%" PRIu32 " at slot %u (start %" PRIu32
             " ms)",
             superframes_completed_.load(), last_slot_.load(),
             superframe_start_time_.load());
    return StartSuperframe();
}

Result SuperframeService::StopSuperframe() {
    if (!is_running_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Superframe not running");
    }

    is_running_ = false;
    is_synchronized_ = false;

    // Park the update task; wake it if it is blocked in ReceiveFromQueue
    update_gate_.RequestPark();
    if (notification_queue_) {
        SuperframeNotificationType stop_notification =
            SuperframeNotificationType::STOP_REQUESTED;
        GetRTOS().SendToQueue(notification_queue_, &stop_notification, 0);
    }

    // Called from the update task itself, it parks at its next iteration
    if (update_task_handle_ && !update_gate_.IsCurrentTask() &&
        !update_gate_.WaitParked(kUpdateTaskStopTimeoutMs)) {
        LOG_WARNING("Superframe update task did not park within %" PRIu32 " ms",
                    kUpdateTaskStopTimeoutMs);
    }

    LOG_INFO("Superframe service stopped after %" PRIu32
             " completed superframes",
             superframes_completed_.load());

    return Result::Success();
}

Result SuperframeService::HandleNewSuperframe() {
    if (!is_running_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Superframe not running");
    }

    superframes_completed_++;

    // Update superframe start time
    // We need this because, if it is not a manager this node should not update the superframe_start_time_ unless
    // is from a syncronization node.
    uint32_t current_time = GetRTOS().getTickCount();
    if (update_start_time_in_new_superframe) {
        superframe_start_time_ = current_time;
    } else {
        uint32_t superframe_end_time = GetSuperframeEndTime();
        if (utils::TimeReached(current_time, superframe_end_time)) {
            superframe_start_time_ =
                superframe_start_time_ + GetSuperframeDuration();
        } else {
            LOG_WARNING(
                "New superframe requested before current one ended, "
                "keeping previous start time");
        }
    }

    last_slot_ = 0;

    // Update timing statistics
    UpdateTimingStats();

    LOG_DEBUG("Started superframe #%" PRIu32, superframes_completed_.load());

    // Notify callback if set
    SuperframeCallback callback = GetSuperframeCallback();
    if (callback) {
        callback(0, true);  // Slot 0, new superframe
    }

    // Notify update task that a new frame has started
    NotifyUpdateTask(SuperframeNotificationType::NEW_FRAME);

    return Result::Success();
}

Result SuperframeService::DoNotUpdateStartTimeOnNewSuperframe() {
    update_start_time_in_new_superframe = false;
    return Result::Success();
}

Result SuperframeService::ResetForRestart() {
    if (is_running_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Cannot reset timing while superframe is running");
    }

    update_start_time_in_new_superframe = true;
    superframe_start_time_ = 0;
    is_synchronized_ = false;
    last_slot_ = 0xFFFF;
    superframes_completed_ = 0;

    return Result::Success();
}

bool SuperframeService::IsSynchronized() const {
    if (!is_running_) {
        return false;
    }

    // Check if we haven't lost sync due to timing drift
    // uint32_t current_time = GetRTOS().getTickCount();
    // uint32_t time_since_sync = current_time - last_sync_time_;

    // Consider synchronized if within reasonable drift limits
    // TODO: Make this configurable
    // const uint32_t MAX_SYNC_DRIFT_MS = 5000;  // 5 seconds
    // TODO: This works, however, we need to set the time_since_sync in other places.
    return is_synchronized_;  //&& (time_since_sync < MAX_SYNC_DRIFT_MS);
}

void SuperframeService::SetSynchronized(bool synchronized) {
    is_synchronized_ = synchronized;
    if (synchronized) {
        // Reset drift accumulator when synchronized
        sync_drift_accumulator_ = 0;
        last_sync_time_ = GetRTOS().getTickCount();
    }
    LOG_INFO("Superframe synchronization state set to %s",
             synchronized ? "true" : "false");
}

Result SuperframeService::UpdateSuperframeConfig(uint16_t total_slots,
                                                 uint32_t slot_duration_ms,
                                                 bool update_superframe) {
    // Create new superframe with updated parameters
    if (total_slots == 0) {
        return Result(LoraMesherErrorCode::kInvalidArgument,
                      "Total slots must be greater than 0");
    }

    total_slots_ = total_slots;

    if (slot_duration_ms != 0) {
        slot_duration_ms_ = slot_duration_ms;
    }

    // Notify update task of configuration changes (timing recalculation needed)
    NotifyUpdateTask(SuperframeNotificationType::CONFIG_CHANGED);

    if (update_superframe) {
        // The superframe restarts at slot 0 with the new configuration
        ++schedule_epoch_;
        Result result = HandleNewSuperframe();
        if (!result.IsSuccess()) {
            LOG_ERROR("Failed to handle new superframe: %s",
                      result.GetErrorMessage().c_str());
            return result;
        }
    }

    return Result::Success();
}

Result SuperframeService::StartSuperframeDiscovery() {
    if (!is_running_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Superframe not running");
    }

    LOG_DEBUG("Starting superframe discovery");

    // One draw per discovery start: the timeout stays the same for every
    // caller until the next start
    discovery_jitter_draw_ = GetRTOS().GetRandom();

    return UpdateSuperframeConfig(DEFAULT_DISCOVERY_SLOT_COUNT,
                                  DEFAULT_SLOT_DURATION_MS);
}

uint32_t SuperframeService::GetSuperframeDuration() const {
    return total_slots_ * slot_duration_ms_;
}

uint32_t SuperframeService::GetSuperframeEndTime() const {
    // Calculate end time based on start time and duration
    return superframe_start_time_ + GetSuperframeDuration();
}

bool SuperframeService::IsUnhandledSlot(uint16_t current_slot,
                                        bool& new_superframe) const {
    new_superframe = false;
    const uint16_t last_slot = last_slot_;
    if (last_slot == 0xFFFF || current_slot > last_slot) {
        return true;
    }
    if (current_slot == last_slot) {
        return false;
    }
    // Wrap-around, also when a large time jump skips slot 0 entirely
    new_superframe =
        utils::TimeReached(GetRTOS().getTickCount(), GetSuperframeEndTime());
    return new_superframe;
}

uint32_t SuperframeService::GetDiscoveryTimeout() {
    if (!is_running_) {
        return 0;
    }

    // Base discovery timeout: 3 superframes worth of time
    uint32_t base_timeout = total_slots_ * slot_duration_ms_ * 3;

    // Add jitter to prevent simultaneous network creation when multiple
    // nodes start at nearly the same time. The jitter is the random value
    // drawn at the discovery start, reduced to [0, max jitter].
    if (discovery_jitter_max_ms_ > 0) {
        const uint64_t jitter_range =
            static_cast<uint64_t>(discovery_jitter_max_ms_) + 1;
        return base_timeout +
               static_cast<uint32_t>(discovery_jitter_draw_ % jitter_range);
    }

    return base_timeout;
}

uint16_t SuperframeService::GetCurrentSlot() const {
    if (!is_running_) {
        return 0;
    }

    uint32_t current_time = GetRTOS().getTickCount();

    if (auto_advance_) {
        if (!utils::TimeReached(current_time, superframe_start_time_)) {
            // LOG_DEBUG(
            //     "[TIMING_SLOT] Node 0x%04X: current_time (%u) < "
            //     "superframe_start_time_ (%u), returning slot 0",
            //     node_address_, current_time, superframe_start_time_);
            return 0;  // Before superframe started
        }

        uint32_t elapsed = current_time - superframe_start_time_;
        uint32_t slot_index = (elapsed / slot_duration_ms_) % total_slots_;

        // Log detailed slot calculation periodically (every 10th call to avoid spam)
        // static uint32_t call_counter = 0;
        // call_counter++;
        // if (call_counter % 100000 == 0) {
        //     LOG_DEBUG(
        //         "[TIMING_SLOT] Node 0x%04X slot calculation: current_time=%u, "
        //         "start_time=%u, elapsed=%u, slot_duration=%u, slot_index=%u",
        //         node_address_, current_time, superframe_start_time_, elapsed,
        //         slot_duration_ms_, slot_index);
        // }

        return static_cast<uint16_t>(slot_index);
    } else {
        // Calculate slot without wrapping around to new superframe
        if (!utils::TimeReached(current_time, superframe_start_time_)) {
            return 0;
        }

        uint32_t elapsed_time = current_time - superframe_start_time_;
        uint32_t total_superframe_time = total_slots_ * slot_duration_ms_;

        if (elapsed_time >= total_superframe_time) {
            // Instead of wrapping, stay at the highest slot
            return total_slots_ - 1;
        }

        // Normal calculation within the superframe
        return (elapsed_time / slot_duration_ms_);
    }
}

SlotAllocation::SlotType SuperframeService::GetCurrentSlotType(
    const std::vector<SlotAllocation>& slot_table) const {

    uint16_t current_slot = GetCurrentSlot();

    // Find the slot type in the allocation table
    for (const auto& allocation : slot_table) {
        if (allocation.slot_number == current_slot) {
            return allocation.type;
        }
    }

    // Default to sleep if not found
    return SlotAllocation::SlotType::SLEEP;
}

bool SuperframeService::IsInSlotType(
    SlotAllocation::SlotType slot_type,
    const std::vector<SlotAllocation>& slot_table) const {
    return GetCurrentSlotType(slot_table) == slot_type;
}

uint32_t SuperframeService::GetTimeRemainingInSlot() {
    if (!is_running_) {
        return 0;
    }

    uint32_t current_time = GetRTOS().getTickCount();
    uint16_t current_slot = GetCurrentSlot();
    uint32_t current_slot_end_time = GetSlotEndTime(current_slot);

    if (utils::TimeReached(current_time, current_slot_end_time)) {
        return 0;
    }

    return current_slot_end_time - current_time;
}

uint32_t SuperframeService::GetTimeInSlot() const {
    if (!is_running_) {
        return 0;
    }

    uint32_t current_time = GetRTOS().getTickCount();
    uint16_t current_slot = GetCurrentSlot();
    uint32_t slot_start_time =
        superframe_start_time_ + (current_slot * slot_duration_ms_);

    if (!utils::TimeReached(current_time, slot_start_time)) {
        return 0;
    }

    return current_time - slot_start_time;
}

Result SuperframeService::SynchronizeWith(uint32_t external_slot_start_time,
                                          uint16_t external_slot) {
    // Check if synchronization is already in progress to prevent cascading
    if (sync_in_progress_) {
        LOG_DEBUG(
            "Synchronization already in progress, skipping redundant sync");
        return Result::Success();
    }

    // Validate external_slot parameter
    if (external_slot >= total_slots_) {
        return Result(LoraMesherErrorCode::kInvalidArgument,
                      "External slot index exceeds total slots");
    }

    // Set sync in progress flag and suppress individual notifications
    sync_in_progress_ = true;
    suppress_notifications_ = true;

    // Calculate when the external superframe started
    uint32_t slot_duration = slot_duration_ms_;
    uint32_t elapsed_time = external_slot * slot_duration;
    uint32_t current_time = GetRTOS().getTickCount();

    // Enhanced diagnostic logging for timing analysis
    LOG_INFO("[TIMING_SYNC] Node 0x%04X synchronization START:", node_address_);
    LOG_INFO("[TIMING_SYNC]   external_slot_start_time: %" PRIu32 " ms",
             external_slot_start_time);
    LOG_INFO("[TIMING_SYNC]   external_slot: %u", external_slot);
    LOG_DEBUG("[TIMING_SYNC]   slot_duration: %" PRIu32 " ms", slot_duration);
    LOG_DEBUG("[TIMING_SYNC]   elapsed_time: %" PRIu32 " ms", elapsed_time);
    LOG_DEBUG("[TIMING_SYNC]   current_time: %" PRIu32 " ms", current_time);
    LOG_DEBUG("[TIMING_SYNC]   old_superframe_start: %" PRIu32 " ms",
              superframe_start_time_.load());

    // Check for potential underflow
    if (elapsed_time > external_slot_start_time) {
        LOG_ERROR("[TIMING_SYNC] Underflow detected: elapsed_time (%" PRIu32
                  ") > "
                  "external_slot_start_time (%" PRIu32 ")",
                  elapsed_time, external_slot_start_time);
        // Instead of failing, use the external slot start time as reference
        // This handles cases where slot calculation produces invalid timing
        LOG_INFO(
            "[TIMING_SYNC] Using external_slot_start_time as superframe "
            "reference");
        superframe_start_time_ = external_slot_start_time;
        is_synchronized_ = true;
        last_sync_time_ = current_time;
        last_slot_ = (external_slot > 0) ? (external_slot - 1) : 0;
        suppress_notifications_ = false;
        sync_in_progress_ = false;
        return Result::Success();
    }

    uint32_t superframe_duration = slot_duration * total_slots_;

    // Additional validation: ensure calculated time is reasonable
    // Superframe start should be in the past but not too far in the future.
    // The signed distance on the wrapping tick counter decides which side of
    // the current time a start lies on.
    if (!utils::TimeReached(current_time + superframe_duration,
                            external_slot_start_time)) {
        LOG_ERROR("[TIMING_SYNC] Invalid calculated_superframe_start (%" PRIu32
                  ") > "
                  "reasonable future time (%" PRIu32 ")",
                  external_slot_start_time, current_time + superframe_duration);
        // Fall back to using current time as base
        LOG_INFO(
            "[TIMING_SYNC] Using current_time as superframe reference "
            "fallback");
        superframe_start_time_ = current_time;
        is_synchronized_ = true;
        last_sync_time_ = current_time;
        last_slot_ = (external_slot > 0) ? (external_slot - 1) : 0;
        suppress_notifications_ = false;
        sync_in_progress_ = false;
        return Result::Success();
    }

    // Adjust our superframe to match
    uint32_t old_start = superframe_start_time_;
    superframe_start_time_ = external_slot_start_time;

    LOG_INFO("[TIMING_SYNC]   calculated_superframe_start: %" PRIu32 " ms",
             external_slot_start_time);
    LOG_INFO("[TIMING_SYNC] Previous superframe start time: %" PRIu32
             "ms, new start "
             "time: "
             "%" PRIu32 "ms",
             old_start, external_slot_start_time);

    // TODO: Old_start should be stored and used here. This won't work now because
    // Other nodes that are not network manager, would update this after the superframe_start_time_ has been updated
    // After a full superframe has compleated.
    // Calculate drift
    int32_t drift = utils::WrapToPeriod(
        static_cast<int32_t>(external_slot_start_time - old_start),
        superframe_duration);
    sync_drift_accumulator_ += static_cast<uint32_t>(std::abs(drift));

    last_slot_ = (external_slot > 0) ? (external_slot - 1) : 0;

    is_synchronized_ = true;
    last_sync_time_ = current_time;

    LOG_INFO("Synchronized superframe with external timing (drift: %" PRId32
             "ms)",
             drift);

    // Send consolidated sync complete notification
    suppress_notifications_ = false;
    NotifyUpdateTask(SuperframeNotificationType::SYNC_COMPLETE);

    // Clear sync in progress flag
    sync_in_progress_ = false;

    return Result::Success();
}

void SuperframeService::SetSuperframeCallback(SuperframeCallback callback) {
    std::lock_guard<std::mutex> lock(callback_mutex_);
    superframe_callback_ = std::move(callback);
}

SuperframeCallback SuperframeService::GetSuperframeCallback() const {
    std::lock_guard<std::mutex> lock(callback_mutex_);
    return superframe_callback_;
}

SuperframeService::SuperframeStats SuperframeService::GetSuperframeStats()
    const {
    SuperframeStats stats = {};

    stats.superframes_completed = superframes_completed_;
    stats.current_slot = GetCurrentSlot();
    stats.time_in_current_slot_ms = GetTimeInSlot();

    if (is_running_) {
        uint32_t current_time = GetRTOS().getTickCount();
        stats.total_runtime_ms = current_time - service_start_time_;
        stats.sync_drift_ms =
            sync_drift_accumulator_ /
            std::max((uint32_t)1u, superframes_completed_.load());
    }

    if (timing_samples_ > 0) {
        stats.avg_slot_accuracy_ms = total_timing_error_ms_ / timing_samples_;
    }

    return stats;
}

bool SuperframeService::NeedsResynchronization(
    uint32_t drift_threshold_ms) const {
    if (!is_running_ || !is_synchronized_) {
        return true;
    }

    // Check accumulated drift
    uint32_t avg_drift =
        (superframes_completed_ > 0)
            ? (sync_drift_accumulator_ / superframes_completed_)
            : 0;

    return avg_drift > drift_threshold_ms;
}

uint32_t SuperframeService::GetSlotStartTime(uint16_t slot_number) {
    return superframe_start_time_ + (slot_number * slot_duration_ms_);
}

uint32_t SuperframeService::GetSlotEndTime(uint16_t slot_number) {
    return GetSlotStartTime(slot_number) + slot_duration_ms_;
}

Result SuperframeService::UpdateSuperframeState() {
    if (!is_running_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Superframe not running");
    }

    uint16_t current_slot = GetCurrentSlot();

    // Check for slot transition
    bool new_superframe = false;
    if (IsUnhandledSlot(current_slot, new_superframe)) {
        if (new_superframe) {
            // Only handle new superframe if auto-advance is enabled
            if (auto_advance_) {
                HandleNewSuperframe();
            } else {
                // TODO: Stop until set to advance.
            }
        }

        // Call callback for slot transition
        if (!new_superframe) {
            SuperframeCallback callback = GetSuperframeCallback();
            if (callback) {
                callback(current_slot, new_superframe);
            }
        }

        last_slot_ = current_slot;
        last_slot_handled_ms_ = GetRTOS().getTickCount();
    }

    // Update synchronization status
    UpdateSynchronizationStatus();

    return Result::Success();
}

void SuperframeService::SetUpdateInterval(uint32_t interval_ms) {
    // Ensure reasonable interval
    if (interval_ms < 10) {
        interval_ms = 10;  // Minimum 10ms to avoid excessive CPU usage
    } else if (interval_ms > 1000) {
        interval_ms = 1000;  // Maximum 1s to ensure reasonable responsiveness
    }

    update_interval_ms_ = interval_ms;
}

bool SuperframeService::CreateUpdateTask() {
    if (update_task_handle_) {
        return true;  // Already running
    }

    if (!update_gate_.IsValid()) {
        LOG_ERROR("Superframe update task synchronization not available");
        return false;
    }

    bool task_created =
        GetRTOS().CreateTask(UpdateTaskFunction, "SuperframeUpdate",
                             config::TaskConfig::kSuperframeStackSize, this,
                             TASK_PRIORITY, &update_task_handle_);

    if (task_created) {
        LOG_DEBUG("Superframe update task created");
    } else {
        LOG_ERROR("Failed to create superframe update task");
    }

    return task_created;
}

void SuperframeService::DeleteUpdateTask() {
    if (update_task_handle_ == nullptr) {
        return;
    }

    // Ask the task to leave its loop, waking it if it waits on its queue
    update_gate_.RequestExit();
    if (notification_queue_) {
        SuperframeNotificationType stop_notification =
            SuperframeNotificationType::STOP_REQUESTED;
        GetRTOS().SendToQueue(notification_queue_, &stop_notification, 0);
    }
    if (!update_gate_.WaitExited(kUpdateTaskStopTimeoutMs)) {
        LOG_ERROR("Superframe update task did not exit within %" PRIu32 " ms",
                  kUpdateTaskStopTimeoutMs);
    }

    GetRTOS().DeleteTask(update_task_handle_);
    update_task_handle_ = nullptr;
    LOG_DEBUG("Superframe update task deleted");
}

void SuperframeService::UpdateTaskFunction(void* param) {
    // Get service instance
    SuperframeService* service = static_cast<SuperframeService*>(param);

    if (!service) {
        return;
    }

    // RTOS instance
    auto& rtos = GetRTOS();

    // Set node address for this task's logging context
    if (service->node_address_ != 0) {
        char address_str[8];
        snprintf(address_str, sizeof(address_str), "0x%04X",
                 service->node_address_);
        rtos.SetCurrentTaskNodeAddress(address_str);
    }

    utils::TaskMonitor::RegisterCurrentTask(
        "SuperframeUpdate", config::TaskConfig::kSuperframeStackSize);

    os::TaskRunGate& gate = service->update_gate_;
    gate.BindCurrentTask();
    os::ScopedExitSignal exit_signal(gate);

    // Task loop with queue-based efficient waiting
    SuperframeNotificationType notification;
    os::TaskProgress& progress = service->update_progress_;
    while (!gate.ShouldExit()) {
        if (!gate.IsRunRequested()) {
            progress.Leave();
            gate.Park();
            continue;
        }
        progress.LoopPass();

        // Double-check that the notification queue is still valid
        if (!service->notification_queue_) {
            LOG_DEBUG("UpdateTask: notification queue deleted, exiting");
            break;
        }

        // Calculate timeout until next meaningful event (slot transition or superframe end)
        uint32_t timeout_ms = service->CalculateNextEventTimeout();

        // Wait for notification or timeout
        auto queue_result = rtos.ReceiveFromQueue(service->notification_queue_,
                                                  &notification, timeout_ms);

        if (queue_result == os::QueueResult::kOk) {
            // Received notification - handle based on notification type
            // LOG_DEBUG("UpdateTask received notification: %d",
            //           static_cast<int>(notification));

            switch (notification) {
                case SuperframeNotificationType::WOKE_UP:
                    // A slot that began while the MCU slept is handled now,
                    // late, instead of being skipped
                    service->UpdateSuperframeState();
                    break;

                case SuperframeNotificationType::CONFIG_CHANGED:
                case SuperframeNotificationType::SYNC_UPDATED:
                case SuperframeNotificationType::SYNC_COMPLETE:
                    // These notifications only require timeout recalculation, not state updates
                    // LOG_DEBUG(
                    //     "Notification requires timeout recalculation only");
                    // Timeout will be recalculated in next loop iteration
                    break;

                case SuperframeNotificationType::STARTED:
                case SuperframeNotificationType::NEW_FRAME:
                    // New frame may require state update to handle slot transitions
                    // LOG_DEBUG(
                    //     "New frame notification - checking state transitions");
                    // service->UpdateSuperframeState();
                    break;

                case SuperframeNotificationType::STOP_REQUESTED:
                    LOG_DEBUG("Stop notification received, parking");
                    break;
            }
        } else if (queue_result == os::QueueResult::kTimeout) {
            // Natural timeout - time for next slot/superframe transition
            // Always update state on natural timeout (slot/frame boundary reached)
            service->UpdateSuperframeState();
        }
        // For other queue results (error, empty), continue with normal processing

        rtos.YieldTask();
    }

    progress.Leave();
    utils::TaskMonitor::UnregisterCurrentTask();
    LOG_DEBUG("SuperframeService UpdateTaskFunction exiting");
    gate.SignalExited();
    gate.WaitForDeletion();
}

bool SuperframeService::CheckForNewSuperframe() {
    if (!is_running_) {
        return false;
    }

    uint32_t current_time = GetRTOS().getTickCount();
    uint32_t elapsed_time = current_time - superframe_start_time_;
    uint32_t superframe_duration = GetSuperframeDuration();
    if (elapsed_time >= superframe_duration) {
        return true;
    }

    return false;
}

void SuperframeService::UpdateSynchronizationStatus() {
    // TODO: This could be enhanced to check timing accuracy
    // and automatically adjust synchronization status
}

void SuperframeService::UpdateTimingStats() {
    // Track timing accuracy for statistics
    if (!is_running_) {
        return;
    }

    uint32_t current_time = GetRTOS().getTickCount();
    uint32_t expected_time = superframe_start_time_;

    // Calculate timing error
    uint32_t timing_error =
        abs(static_cast<int32_t>(current_time - expected_time));

    total_timing_error_ms_ += timing_error;
    timing_samples_++;
}

uint32_t SuperframeService::CalculateNextEventTimeout() const {
    if (!is_running_) {
        return 1;  // 1s bounded wait instead of indefinite sleep
    }

    uint32_t current_time = GetRTOS().getTickCount();

    // Calculate time until next slot boundary
    uint16_t current_slot = GetCurrentSlot();

    // A slot boundary passed after the last state update, e.g. while the
    // slot callback ran or a higher-priority task held the CPU right after a
    // wake-up notice. Handle that slot now: waiting for the boundary after
    // the current slot would skip it, and leave this task a slot behind.
    bool new_superframe = false;
    if (last_slot_ != 0xFFFF && IsUnhandledSlot(current_slot, new_superframe)) {
        return 1;
    }

    uint32_t next_slot_offset = (current_slot + 1) * slot_duration_ms_;

    // Calculate time until superframe end
    uint32_t superframe_end_time = GetSuperframeEndTime();

    // Choose the earlier of next slot or superframe end, compared as offsets
    // from the superframe start so the choice holds across a tick wrap
    uint32_t next_event_time =
        superframe_start_time_ +
        std::min(next_slot_offset, GetSuperframeDuration());

    // Log all this data
    // LOG_DEBUG("Current time: %d ms", current_time);
    // LOG_DEBUG("Current slot: %d", current_slot);
    // LOG_DEBUG("Current slot start time: %d ms", current_slot_start);
    // LOG_DEBUG("Next slot time: %d ms", next_slot_time);
    // LOG_DEBUG("Next event time: %d ms", next_event_time);
    // LOG_DEBUG("Superframe end time: %d ms", superframe_end_time);

    // If we're past the event time, handle differently based on synchronization state
    if (utils::TimeReached(current_time, next_event_time)) {
        // If we're past the superframe end and not updating start time in new superframe
        // (non-manager nodes), fall through to UpdateSuperframeState() immediately.
        // HandleNewSuperframe() will advance superframe_start_time_ correctly.
        if (utils::TimeReached(current_time, superframe_end_time) &&
            !update_start_time_in_new_superframe) {
            return 1;
        }
        return 1;  // 1ms minimum to avoid busy waiting for other cases
    }

    uint32_t timeout = next_event_time - current_time;

    // Cap timeout to reasonable maximum and minimum to ensure periodic updates.
    // A wait that ends just before a boundary (a notification, or the RTOS
    // tick running slightly ahead of the clock) re-waits only until the
    // boundary, not past it.
    const uint32_t MAX_TIMEOUT_MS = 5000;  // 5 seconds maximum sleep
    const uint32_t MIN_TIMEOUT_MS = 1;
    return std::max(std::min(timeout, MAX_TIMEOUT_MS), MIN_TIMEOUT_MS);
}

uint32_t SuperframeService::GetTimeSinceLastSlotMs() const {
    if (!is_running_) {
        return 0;
    }
    return GetRTOS().getTickCount() - last_slot_handled_ms_.load();
}

void SuperframeService::WakeUpdateTask() {
    if (!notification_queue_) {
        return;
    }
    // Sent straight to the queue: the task only has to come round its loop
    SuperframeNotificationType notification =
        SuperframeNotificationType::CONFIG_CHANGED;
    GetRTOS().SendToQueue(notification_queue_, &notification, 0);
}

void SuperframeService::NotifyWokeUp() {
    NotifyUpdateTask(SuperframeNotificationType::WOKE_UP);
}

void SuperframeService::NotifyUpdateTask(
    SuperframeNotificationType notification_type) {
    if (!notification_queue_) {
        LOG_DEBUG("Notification queue not initialized, skipping notification");
        return;
    }

    // Suppress notifications if requested (during batch operations)
    if (suppress_notifications_ &&
        notification_type != SuperframeNotificationType::SYNC_COMPLETE) {
        LOG_DEBUG("Suppressing notification during batch operation (type: %d)",
                  static_cast<int>(notification_type));
        return;
    }

    // Deduplication: Skip if same notification type was just sent
    if (last_notification_ == notification_type &&
        (notification_type == SuperframeNotificationType::CONFIG_CHANGED ||
         notification_type == SuperframeNotificationType::SYNC_UPDATED)) {
        LOG_DEBUG("Skipping duplicate notification (type: %d)",
                  static_cast<int>(notification_type));
        return;
    }

    auto& rtos = GetRTOS();

    // Check queue capacity before sending to avoid blocking operations
    uint32_t messages_waiting =
        rtos.getQueueMessagesWaiting(notification_queue_);
    if (messages_waiting >= (NOTIFICATION_QUEUE_SIZE - 2)) {
        LOG_WARNING("Notification queue near full (%" PRIu32 "/%" PRIu32
                    "), dropping notification "
                    "(type: %d)",
                    messages_waiting, NOTIFICATION_QUEUE_SIZE,
                    static_cast<int>(notification_type));
        return;
    }

    // Non-blocking send with immediate timeout
    auto result = rtos.SendToQueue(notification_queue_, &notification_type, 0);

    if (result != os::QueueResult::kOk) {
        LOG_WARNING(
            "Failed to send notification to update task queue (type: %d), "
            "queue status: %d",
            static_cast<int>(notification_type), static_cast<int>(result));
    } else {
        LOG_DEBUG("Sent notification to update task (type: %d)",
                  static_cast<int>(notification_type));
        last_notification_ = notification_type;
    }
}

uint32_t SuperframeService::GetTimeSinceSuperframeStart() {
    if (!is_running_) {
        return 0;
    }

    uint32_t current_time = GetRTOS().getTickCount();

    if (!utils::TimeReached(current_time, superframe_start_time_)) {
        return 0;  // Before superframe started
    }

    return current_time - superframe_start_time_;
}

}  // namespace lora_mesh
}  // namespace protocols

}  // namespace loramesher
