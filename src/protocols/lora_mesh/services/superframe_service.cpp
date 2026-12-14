/**
 * @file superframe_service.cpp
 * @brief Implementation of superframe management service with automatic update task
 */

#include "superframe_service.hpp"
#include <algorithm>
#include <cstdlib>
#include <random>

#include "config/task_config.hpp"
#include "os/os_port.hpp"
#include "utils/task_monitor.hpp"

namespace {
using namespace loramesher::types::protocols::lora_mesh;
}  // namespace

namespace loramesher {
namespace protocols {
namespace lora_mesh {

SuperframeService::SuperframeService(uint16_t total_slots,
                                     uint32_t slot_duration_ms,
                                     std::shared_ptr<os::IClock> clock)
    : clock_(clock ? std::move(clock) : std::make_shared<os::RtosClock>()),
      timeline_(total_slots, slot_duration_ms),
      is_running_(false),
      is_synchronized_(false),
      service_start_time_(0),
      update_interval_ms_(DEFAULT_UPDATE_INTERVAL_MS),
      update_task_handle_(nullptr),
      notification_queue_(nullptr),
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

    // After a synchronization the timeline keeps the synchronized start time
    uint32_t current_time = clock_->NowMs();
    if (timeline_.Start(current_time)) {
        is_synchronized_ = true;  // Consider synchronized when starting
    }

    service_start_time_ = current_time;
    last_sync_time_ = current_time;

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

    LOG_INFO("Superframe service started - %d slots, %dms per slot",
             timeline_.TotalSlots(), timeline_.SlotDurationMs());

    // Notify update task that superframe has started
    // NotifyUpdateTask(SuperframeNotificationType::STARTED);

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
    if (!timeline_.ResumeAt(clock_->NowMs(), last_known_start, total_slots,
                            slot_duration_ms, superframes_completed)) {
        return Result(LoraMesherErrorCode::kInvalidArgument,
                      "Invalid superframe schedule to resume");
    }
    is_synchronized_ = true;

    LOG_INFO("Resuming superframe #%u at slot %u (start %u ms)",
             timeline_.SuperframesCompleted(), timeline_.LastSlot(),
             timeline_.StartTime());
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
        LOG_WARNING("Superframe update task did not park within %u ms",
                    kUpdateTaskStopTimeoutMs);
    }

    LOG_INFO("Superframe service stopped after %d completed superframes",
             timeline_.SuperframesCompleted());

    return Result::Success();
}

Result SuperframeService::HandleNewSuperframe() {
    if (!is_running_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Superframe not running");
    }

    // A manager starts the new superframe now; a synchronized node keeps the
    // phase it took from its network manager
    if (!timeline_.BeginNewSuperframe(clock_->NowMs())) {
        LOG_WARNING(
            "New superframe requested before current one ended, "
            "keeping previous start time");
    }

    // Update timing statistics
    UpdateTimingStats();

    LOG_DEBUG("Started superframe #%d", timeline_.SuperframesCompleted());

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
    timeline_.SetUpdateStartOnNewSuperframe(false);
    return Result::Success();
}

Result SuperframeService::ResetForRestart() {
    if (is_running_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Cannot reset timing while superframe is running");
    }

    timeline_.Reset();
    is_synchronized_ = false;

    return Result::Success();
}

bool SuperframeService::IsSynchronized() const {
    if (!is_running_) {
        return false;
    }

    // Check if we haven't lost sync due to timing drift
    // uint32_t current_time = clock_->NowMs();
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
        last_sync_time_ = clock_->NowMs();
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

    timeline_.SetTotalSlots(total_slots);

    if (slot_duration_ms != 0) {
        timeline_.SetSlotDurationMs(slot_duration_ms);
    }

    // Notify update task of configuration changes (timing recalculation needed)
    NotifyUpdateTask(SuperframeNotificationType::CONFIG_CHANGED);

    if (update_superframe) {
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

    return UpdateSuperframeConfig(DEFAULT_DISCOVERY_SLOT_COUNT,
                                  DEFAULT_SLOT_DURATION_MS);
}

uint32_t SuperframeService::GetSuperframeDuration() const {
    return timeline_.SuperframeDurationMs();
}

uint32_t SuperframeService::GetDiscoveryTimeout() {
    if (!is_running_) {
        return 0;
    }

    // Base discovery timeout: 3 superframes worth of time
    uint32_t base_timeout = timeline_.SuperframeDurationMs() * 3;

    // Add per-node jitter to prevent simultaneous network creation when
    // multiple nodes start at nearly the same time. Seeded with the node
    // address so each node deterministically picks a different offset.
    if (discovery_jitter_max_ms_ > 0) {
        std::minstd_rand rng(node_address_);
        std::uniform_int_distribution<uint32_t> dist(0,
                                                     discovery_jitter_max_ms_);
        return base_timeout + dist(rng);
    }

    return base_timeout;
}

uint16_t SuperframeService::GetCurrentSlot() const {
    if (!is_running_) {
        return 0;
    }
    return timeline_.CurrentSlot(clock_->NowMs());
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
    return timeline_.TimeRemainingInSlot(clock_->NowMs());
}

uint32_t SuperframeService::GetTimeInSlot() const {
    if (!is_running_) {
        return 0;
    }
    return timeline_.TimeInSlot(clock_->NowMs());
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
    if (external_slot >= timeline_.TotalSlots()) {
        return Result(LoraMesherErrorCode::kInvalidArgument,
                      "External slot index exceeds total slots");
    }

    // Set sync in progress flag and suppress individual notifications
    sync_in_progress_ = true;
    suppress_notifications_ = true;

    const uint32_t current_time = clock_->NowMs();
    const uint32_t slot_duration = timeline_.SlotDurationMs();
    const uint32_t elapsed_time = external_slot * slot_duration;

    // Enhanced diagnostic logging for timing analysis
    LOG_INFO("[TIMING_SYNC] Node 0x%04X synchronization START:", node_address_);
    LOG_INFO("[TIMING_SYNC]   external_slot_start_time: %u ms",
             external_slot_start_time);
    LOG_INFO("[TIMING_SYNC]   external_slot: %u", external_slot);
    LOG_DEBUG("[TIMING_SYNC]   slot_duration: %u ms", slot_duration);
    LOG_DEBUG("[TIMING_SYNC]   elapsed_time: %u ms", elapsed_time);
    LOG_DEBUG("[TIMING_SYNC]   current_time: %u ms", current_time);
    LOG_DEBUG("[TIMING_SYNC]   old_superframe_start: %u ms",
              timeline_.StartTime());

    const SuperframeTimeline::SyncOutcome outcome = timeline_.SynchronizeWith(
        current_time, external_slot_start_time, external_slot);
    is_synchronized_ = true;
    last_sync_time_ = current_time;

    switch (outcome.kind) {
        case SuperframeTimeline::SyncKind::EXTERNAL_START:
            LOG_ERROR(
                "[TIMING_SYNC] Underflow detected: elapsed_time (%u) > "
                "external_slot_start_time (%u)",
                elapsed_time, external_slot_start_time);
            LOG_INFO(
                "[TIMING_SYNC] Using external_slot_start_time as superframe "
                "reference");
            suppress_notifications_ = false;
            sync_in_progress_ = false;
            return Result::Success();

        case SuperframeTimeline::SyncKind::CURRENT_TIME:
            LOG_ERROR(
                "[TIMING_SYNC] Invalid calculated_superframe_start (%u) > "
                "reasonable future time (%u)",
                external_slot_start_time,
                current_time + timeline_.SuperframeDurationMs());
            LOG_INFO(
                "[TIMING_SYNC] Using current_time as superframe reference "
                "fallback");
            suppress_notifications_ = false;
            sync_in_progress_ = false;
            return Result::Success();

        case SuperframeTimeline::SyncKind::ADJUSTED:
            break;
    }

    LOG_INFO("[TIMING_SYNC]   calculated_superframe_start: %u ms",
             external_slot_start_time);
    LOG_INFO(
        "[TIMING_SYNC] Previous superframe start time: %dms, new start "
        "time: "
        "%dms",
        outcome.old_start, external_slot_start_time);

    sync_drift_accumulator_ +=
        static_cast<uint32_t>(std::abs(outcome.drift_ms));

    LOG_INFO("Synchronized superframe with external timing (drift: %dms)",
             outcome.drift_ms);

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

    stats.superframes_completed = timeline_.SuperframesCompleted();
    stats.current_slot = GetCurrentSlot();
    stats.time_in_current_slot_ms = GetTimeInSlot();

    if (is_running_) {
        uint32_t current_time = clock_->NowMs();
        stats.total_runtime_ms = current_time - service_start_time_;
        stats.sync_drift_ms =
            sync_drift_accumulator_ /
            std::max((uint32_t)1u, timeline_.SuperframesCompleted());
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
    const uint32_t superframes_completed = timeline_.SuperframesCompleted();
    uint32_t avg_drift = (superframes_completed > 0)
                             ? (sync_drift_accumulator_ / superframes_completed)
                             : 0;

    return avg_drift > drift_threshold_ms;
}

uint32_t SuperframeService::GetSlotStartTime(uint16_t slot_number) {
    return timeline_.SlotStartTime(slot_number);
}

uint32_t SuperframeService::GetSlotEndTime(uint16_t slot_number) {
    return timeline_.SlotEndTime(slot_number);
}

Result SuperframeService::UpdateSuperframeState() {
    if (!is_running_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Superframe not running");
    }

    const uint32_t now = clock_->NowMs();
    uint16_t current_slot = timeline_.CurrentSlot(now);

    // Check for slot transition
    bool new_superframe = false;
    if (timeline_.IsUnhandledSlot(now, current_slot, new_superframe)) {
        if (new_superframe) {
            // Only handle new superframe if auto-advance is enabled
            if (timeline_.AutoAdvance()) {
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

        timeline_.SetLastSlot(current_slot);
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
        LOG_ERROR("Superframe update task did not exit within %u ms",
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
    while (!gate.ShouldExit()) {
        if (!gate.IsRunRequested()) {
            gate.Park();
            continue;
        }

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

    utils::TaskMonitor::UnregisterCurrentTask();
    LOG_DEBUG("SuperframeService UpdateTaskFunction exiting");
    gate.SignalExited();
    gate.WaitForDeletion();
}

bool SuperframeService::CheckForNewSuperframe() {
    if (!is_running_) {
        return false;
    }

    return timeline_.IsSuperframeOver(clock_->NowMs());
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

    uint32_t current_time = clock_->NowMs();
    uint32_t expected_time = timeline_.StartTime();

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

    return timeline_.NextEventTimeout(clock_->NowMs());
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
        LOG_WARNING(
            "Notification queue near full (%u/%u), dropping notification "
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

    return timeline_.TimeSinceStart(clock_->NowMs());
}

}  // namespace lora_mesh
}  // namespace protocols

}  // namespace loramesher
