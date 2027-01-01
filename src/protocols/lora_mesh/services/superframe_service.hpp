/**
 * @file superframe_service.hpp
 * @brief Superframe management service with automatic update task
 */

#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>
#include "os/rtos.hpp"
#include "os/task_progress.hpp"
#include "os/task_run_gate.hpp"
#include "protocols/lora_mesh/interfaces/i_superframe_service.hpp"
#include "types/protocols/lora_mesh/slot_allocation.hpp"
#include "types/protocols/lora_mesh/superframe.hpp"
#include "utils/logger.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {

/**
 * @brief Notification types for superframe update queue
 */
enum class SuperframeNotificationType : uint8_t {
    STARTED = 1,     ///< Superframe started, begin timer calculations
    NEW_FRAME,       ///< New frame cycle started, recalculate timeout
    CONFIG_CHANGED,  ///< Configuration changed, recalculate timeout
    SYNC_UPDATED,    ///< External sync updated, immediate recalculation
    SYNC_COMPLETE,  ///< Complete sync operation finished (consolidated notification)
    STOP_REQUESTED,  ///< Stop requested, task should exit immediately
    WOKE_UP  ///< MCU woke from sleep, recalculate timeout from the current time
};

/**
  * @brief Callback type for superframe events
  */
using SuperframeCallback =
    std::function<void(uint16_t current_slot, bool new_superframe)>;

/**
  * @brief Implementation of superframe management service with automatic updates
  * 
  * Manages superframe timing, slot transitions, synchronization and provides
  * automatic updates via an integrated RTOS task.
  */
class SuperframeService : public ISuperframeService {
   public:
    /**
      * @brief Constructor
      * 
      * @param total_slots Total number of slots in the superframe
      * @param slot_duration_ms Duration of each slot in milliseconds
      */
    explicit SuperframeService(
        uint16_t total_slots = DEFAULT_DISCOVERY_SLOT_COUNT,
        uint32_t slot_duration_ms = DEFAULT_SLOT_DURATION_MS);

    /**
      * @brief Virtual destructor
      * 
      * Cleans up task resources if active
      */
    virtual ~SuperframeService();

    // ISuperframeService interface implementation
    Result StartSuperframe() override;
    Result StopSuperframe() override;
    Result HandleNewSuperframe() override;

    /**
     * @brief Prevent updating the start time on a new superframe
     * It is used when synchronizing with an external time source and
     * still we want to execute a new superframe without resetting the start time.
     * 
     * @return Result Success if the operation completed successfully
     */
    Result DoNotUpdateStartTimeOnNewSuperframe() override;

    /**
     * @brief Reset the timing reference so the next StartSuperframe() begins a
     *        fresh epoch.
     *
     * Clears the synchronized state and the "do not update start time" flag set
     * during a previous synchronization, so a service that is stopped and later
     * restarted re-establishes its own superframe start time instead of reusing
     * a stale one. Must be called while the service is stopped.
     *
     * @return Result Success if the operation completed successfully
     */
    Result ResetForRestart();

    bool IsSynchronized() const override;

    bool IsRunning() const { return is_running_; }

    /**
     * @brief Count of the times the superframe was put at slot 0 on request
     *
     * Changes when StartSuperframe() begins a superframe on this node's own
     * time base and when UpdateSuperframeConfig() restarts the superframe. A
     * slot reported under an earlier value belongs to a superframe that no
     * longer runs.
     *
     * @return uint32_t Current schedule epoch
     */
    uint32_t GetScheduleEpoch() const { return schedule_epoch_; }

    /**
     * @brief Loop counter and task watchdog subscription of the update task
     */
    os::TaskProgress& GetTaskProgress() { return update_progress_; }

    /**
     * @brief Time since the service last handled the start of a slot
     *
     * A running schedule handles a slot start once per slot, so the value
     * stays below one slot. It grows when the schedule stops firing, for
     * example when the superframe start lies far ahead of the clock. The
     * value comes from the 32-bit millisecond clock and wraps with it.
     *
     * @return Milliseconds since the last handled slot start, 0 when the
     *         service is not running
     */
    uint32_t GetTimeSinceLastSlotMs() const;

    /**
     * @brief Make the update task run a loop pass now
     *
     * The task leaves its wait for the next slot boundary, comes round its
     * loop and computes the wait again. The superframe state is not touched.
     */
    void WakeUpdateTask();

    /**
     * @brief Tell the update task that the MCU woke from sleep
     *
     * While the MCU slept, the update task's wait did not progress; it
     * recomputes the time to the next slot boundary from the current time.
     */
    void NotifyWokeUp();

    /**
     * @brief Start the superframe on a schedule known from before a sleep
     *
     * Projects the schedule forward from a superframe start seen earlier,
     * keeping the network's phase. Slot callbacks resume at the next slot
     * boundary; the slot in progress is not reported.
     *
     * @param last_known_start Start time of a past superframe (tick ms)
     * @param total_slots Number of slots in the superframe
     * @param slot_duration_ms Duration of each slot in milliseconds
     * @param superframes_completed Superframes completed at last_known_start
     * @return Result Success, or an error if the service is running or the
     *         schedule is invalid
     */
    Result ResumeAt(uint32_t last_known_start, uint16_t total_slots,
                    uint32_t slot_duration_ms, uint32_t superframes_completed);

    void SetSynchronized(bool synchronized) override;

    /**
     * @brief Get the total number of slots in the superframe
     * 
     * @return uint16_t Total number of slots
     */
    uint16_t GetTotalSlots() const { return total_slots_; }

    /**
     * @brief Update superframe configuration
     * 
     * @param total_slots Total number of slots in the superframe
     * @param slot_duration_ms Duration of each slot in milliseconds, if 0 it won't be updated
     * @param update_superframe Whether to update the superframe immediately
     * @return Result Success if configuration updated successfully
     */
    Result UpdateSuperframeConfig(uint16_t total_slots,
                                  uint32_t slot_duration_ms = 0,
                                  bool update_superframe = true) override;

    /**
     * @brief Get the slot duration in ms
     * 
     * @return uint32_t Slot duration ms
     */
    uint32_t GetSlotDuration() const override { return slot_duration_ms_; }

    /**
     * @brief Update superframe configuration with new slot duration
     * @param slot_duration_ms New duration for each slot in milliseconds, if 0 it won't be updated
     * @param update_superframe Whether to update the superframe immediately
     * @return Result Success if configuration updated successfully
     */
    Result UpdateSlotDuration(uint32_t slot_duration_ms,
                              bool update_superframe = true) {
        return UpdateSuperframeConfig(total_slots_, slot_duration_ms,
                                      update_superframe);
    }

    /**
     * @brief Start superframe discovery process
     * @return Result Success if discovery started successfully
     */
    Result StartSuperframeDiscovery();

    /**
      * @brief Get current superframe duration
      * 
      * @return uint32_t Duration of the superframe in milliseconds
      */
    uint32_t GetSuperframeDuration() const override;

    /**
     * @brief Get time since superframe started
     * 
     * @return uint32_t Time since superframe start in milliseconds
     */
    uint32_t GetTimeSinceSuperframeStart() override;

    /**
     * @brief Get Superframe Discovery timeout
     * 
     * @return uint32_t Discovery timeout in milliseconds
     */
    uint32_t GetDiscoveryTimeout();

    /**
      * @brief Get current slot number
      * 
      * @return uint16_t Current slot number
      */
    uint16_t GetCurrentSlot() const;

    /**
      * @brief Update superframe state and check for transitions
      * 
      * This method checks for slot transitions and new superframes,
      * and triggers the appropriate callbacks. It's called automatically
      * by the update task when enabled, but can also be called manually.
      * 
      * @return Result Success if update completed successfully
      */
    Result UpdateSuperframeState();

    /**
      * @brief Get current slot type based on current time
      * 
      * @param slot_table Slot allocation table
      * @return SlotAllocation::SlotType Current slot type
      */
    types::protocols::lora_mesh::SlotAllocation::SlotType GetCurrentSlotType(
        const std::vector<types::protocols::lora_mesh::SlotAllocation>&
            slot_table) const;

    /**
      * @brief Check if we're in a specific slot type
      * 
      * @param slot_type Slot type to check
      * @param slot_table Slot allocation table
      * @return bool True if currently in specified slot type
      */
    bool IsInSlotType(
        types::protocols::lora_mesh::SlotAllocation::SlotType slot_type,
        const std::vector<types::protocols::lora_mesh::SlotAllocation>&
            slot_table) const;

    /**
      * @brief Get time remaining in current slot
      * 
      * @return uint32_t Time remaining in milliseconds
      */
    uint32_t GetTimeRemainingInSlot();

    /**
      * @brief Get time since slot started
      * 
      * @return uint32_t Time elapsed in current slot in milliseconds
      */
    uint32_t GetTimeInSlot() const;

    /**
      * @brief Synchronize with external superframe timing
      * 
      * @param external_start_time Start time of the slot of the external superframe
      * @param external_slot Current slot of external superframe
      * @return Result Success if synchronized successfully
      */
    Result SynchronizeWith(uint32_t external_slot_start_time,
                           uint16_t external_slot) override;

    /**
      * @brief Set superframe callback
      * 
      * @param callback Function to call on superframe events
      */
    void SetSuperframeCallback(SuperframeCallback callback);

    /**
      * @brief Get superframe statistics
      * 
      * @return SuperframeStats Structure with timing statistics
      */
    struct SuperframeStats {
        uint32_t superframes_completed;
        uint32_t total_runtime_ms;
        uint32_t avg_slot_accuracy_ms;
        uint32_t sync_drift_ms;
        uint16_t current_slot;
        uint32_t time_in_current_slot_ms;
    };

    SuperframeStats GetSuperframeStats() const;

    /**
      * @brief Check if superframe needs resynchronization
      * 
      * @param drift_threshold_ms Maximum allowed drift in milliseconds
      * @return bool True if resync is needed
      */
    bool NeedsResynchronization(uint32_t drift_threshold_ms = 100) const;

    /**
      * @brief Get slot start time
      * 
      * @param slot_number Slot number to get start time for
      * @return uint32_t Start time of the slot
      */
    uint32_t GetSlotStartTime(uint16_t slot_number);

    /**
      * @brief Get slot end time
      * 
      * @param slot_number Slot number to get end time for
      * @return uint32_t End time of the slot
      */
    uint32_t GetSlotEndTime(uint16_t slot_number);

    /**
      * @brief Set update interval for task
      * 
      * @param interval_ms Interval in milliseconds between updates
      */
    void SetUpdateInterval(uint32_t interval_ms);

    /**
      * @brief Get current update interval
      * 
      * @return uint32_t Current update interval in milliseconds
      */
    uint32_t GetUpdateInterval() const { return update_interval_ms_; }

    /**
      * @brief Enable/disable automatic superframe advancement
      * 
      * @param enable True to enable automatic advancement
      */
    void SetAutoAdvance(bool enable) { auto_advance_ = enable; }

    /**
      * @brief Check if auto-advance is enabled
      * 
      * @return bool True if auto-advance is enabled
      */
    bool IsAutoAdvanceEnabled() const { return auto_advance_; }

    /**
      * @brief Set the node address for logging context
      *
      * This ensures that the SuperframeService update task has the correct
      * node address for logging purposes.
      *
      * @param node_address The node address to set
      */
    void SetNodeAddress(uint16_t node_address) { node_address_ = node_address; }

    /**
     * @brief Set the maximum discovery jitter
     *
     * Random jitter is added to the discovery timeout to prevent multiple
     * nodes starting simultaneously from all timing out at once and each
     * creating separate networks.
     *
     * @param max_jitter_ms Maximum jitter in milliseconds (0 to disable)
     */
    void SetDiscoveryJitter(uint32_t max_jitter_ms) {
        discovery_jitter_max_ms_ = max_jitter_ms;
    }

    /**
     * @brief Get the maximum discovery jitter
     *
     * @return uint32_t Maximum jitter in milliseconds
     */
    uint32_t GetDiscoveryJitter() const { return discovery_jitter_max_ms_; }

#ifdef LORAMESHER_BUILD_NATIVE
    // Test-only helpers — available only in native (desktop) builds
    bool TestCheckForNewSuperframe() { return CheckForNewSuperframe(); }

    void TestSetSuperframeStartTime(uint32_t t) { superframe_start_time_ = t; }

    void TestSetAutoAdvance(bool v) { auto_advance_ = v; }

    void TestSetSyncInProgress(bool v) { sync_in_progress_ = v; }

    os::TaskHandle_t TestGetUpdateTask() const { return update_task_handle_; }
#endif  // LORAMESHER_BUILD_NATIVE

   private:
    /**
      * @brief Create RTOS task for automatic updates
      * 
      * @return bool True if task created successfully
      */
    bool CreateUpdateTask();

    /**
      * @brief Stop the update task cooperatively and delete it
      */
    void DeleteUpdateTask();

    /**
     * @brief Copy of the superframe callback, taken under callback_mutex_
     *
     * Callers invoke the copy without holding the mutex, so
     * SetSuperframeCallback() never waits for a running callback.
     */
    SuperframeCallback GetSuperframeCallback() const;

    /**
      * @brief Static task function for update task
      * 
      * @param param Parameter pointing to service instance
      */
    static void UpdateTaskFunction(void* param);

    /**
      * @brief Check if we've entered a new superframe
      * 
      * @return bool True if new superframe detected
      */
    bool CheckForNewSuperframe();

    /**
      * @brief Update synchronization status
      */
    void UpdateSynchronizationStatus();

    /**
      * @brief Calculate timing accuracy
      */
    void UpdateTimingStats();

    /**
     * @brief Get the end time of the superframe
     * 
     * @return uint32_t End time of the superframe in milliseconds
     */
    uint32_t GetSuperframeEndTime() const;

    /**
     * @brief Whether the clock is in a slot the update task has not handled
     *
     * A slot lower than the last one handled starts a new superframe only
     * once the superframe's time is over. Before that, the clock was stepped
     * back (a clock correction after a sleep) into a slot already handled.
     *
     * @param current_slot Slot the clock is in now
     * @param[out] new_superframe Set when the slot starts a new superframe
     * @return true if the slot has not been handled yet
     */
    bool IsUnhandledSlot(uint16_t current_slot, bool& new_superframe) const;

    /**
     * @brief Calculate timeout until next significant event
     * 
     * Calculates milliseconds until next slot transition or superframe end,
     * whichever comes first. Used by UpdateTaskFunction for efficient sleeping.
     * 
     * @return uint32_t Milliseconds to next event, or MAX_DELAY if not running
     */
    uint32_t CalculateNextEventTimeout() const;

    /**
     * @brief Notify update task of immediate processing requirement
     * 
     * Sends notification to update task queue to wake it up immediately
     * for configuration changes or external events.
     * 
     * @param notification_type Type of notification to send
     */
    void NotifyUpdateTask(SuperframeNotificationType notification_type);

    std::atomic<uint16_t> total_slots_ =
        16;  ///< Total number of slots in the superframe
    std::atomic<uint32_t> slot_duration_ms_ =
        1000;  ///< Duration of each slot in milliseconds
    std::atomic<uint32_t> superframe_start_time_ =
        0;                       ///< Start time of current superframe cycle
    uint16_t node_address_ = 0;  ///< Node address for logging context

    /// Maximum random jitter added to discovery timeout (ms).
    /// Prevents simultaneous network creation when multiple nodes start together.
    /// Default 5000ms provides sufficient spread for nodes starting within 1-10s.
    uint32_t discovery_jitter_max_ms_ = 5000;

    /// Random value drawn at every discovery start. The discovery jitter is
    /// this value reduced to [0, discovery_jitter_max_ms_].
    std::atomic<uint32_t> discovery_jitter_draw_ = 0;

    std::atomic<bool> is_running_;
    bool is_synchronized_;
    std::atomic<bool> auto_advance_ = true;
    bool update_start_time_in_new_superframe =
        true;  ///< Flag to control start time updates
    std::atomic<bool> sync_in_progress_{
        false};  ///< Flag to prevent cascading sync operations
    std::atomic<bool> suppress_notifications_{
        false};  ///< Flag to temporarily suppress notifications
    std::atomic<SuperframeNotificationType> last_notification_{
        SuperframeNotificationType::STARTED};  ///< Last notification sent
    std::atomic<uint16_t> last_slot_;
    /// Clock value when the start of a slot was last handled
    std::atomic<uint32_t> last_slot_handled_ms_{0};
    std::atomic<uint32_t> schedule_epoch_{0};  ///< See GetScheduleEpoch()
    uint32_t service_start_time_;
    SuperframeCallback superframe_callback_;
    mutable std::mutex callback_mutex_;

    // Task management
    uint32_t update_interval_ms_;
    os::TaskHandle_t update_task_handle_;
    os::QueueHandle_t notification_queue_;
    os::TaskRunGate update_gate_;       ///< Parks and stops the update task
    os::TaskProgress update_progress_;  ///< Loop counter of the update task

    // Statistics
    std::atomic<uint32_t> superframes_completed_;
    std::atomic<uint32_t> total_timing_error_ms_;
    std::atomic<uint32_t> timing_samples_;
    uint32_t last_sync_time_;
    std::atomic<uint32_t> sync_drift_accumulator_;

    // Constants
    static constexpr uint32_t DEFAULT_UPDATE_INTERVAL_MS = 20;
    static constexpr uint32_t TASK_PRIORITY = 14;
    static constexpr uint32_t NOTIFICATION_QUEUE_SIZE = 32;
    /// Bound on waiting for the update task to park or exit
    static constexpr uint32_t kUpdateTaskStopTimeoutMs = 2000;
};

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher