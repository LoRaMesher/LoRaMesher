/**
 * @file superframe_timeline.hpp
 * @brief Superframe schedule arithmetic, independent of any clock or task
 */

#pragma once

#include <atomic>
#include <cstdint>

namespace loramesher {
namespace protocols {
namespace lora_mesh {

/**
 * @brief Schedule of the superframe: its start time, slot arithmetic,
 *        synchronization and resume
 *
 * Every query that depends on time takes the current time as a parameter, so
 * the schedule can be driven by any clock. The fields are atomic: the update
 * task and the protocol task read them while another task may change them.
 */
class SuperframeTimeline {
   public:
    /// Last handled slot value meaning that no slot was handled yet
    static constexpr uint16_t kNoSlot = 0xFFFF;
    /// Longest wait returned by NextEventTimeout()
    static constexpr uint32_t kMaxEventTimeoutMs = 5000;
    /// Shortest wait returned by NextEventTimeout()
    static constexpr uint32_t kMinEventTimeoutMs = 1;

    /**
     * @brief Which reference SynchronizeWith() took as the superframe start
     */
    enum class SyncKind : uint8_t {
        ADJUSTED,        ///< The external slot start time
        EXTERNAL_START,  ///< External slot start earlier than its slot offset
        CURRENT_TIME,    ///< External start too far ahead, the current time
    };

    /**
     * @brief Result of SynchronizeWith()
     */
    struct SyncOutcome {
        SyncKind kind;
        uint32_t old_start;  ///< Superframe start before synchronizing
        int32_t drift_ms;    ///< Offset to the old start, wrapped to a period
    };

    /**
     * @brief Constructor
     *
     * @param total_slots Number of slots in the superframe
     * @param slot_duration_ms Duration of each slot in milliseconds
     */
    SuperframeTimeline(uint16_t total_slots, uint32_t slot_duration_ms)
        : total_slots_(total_slots), slot_duration_ms_(slot_duration_ms) {}

    uint16_t TotalSlots() const { return total_slots_; }

    void SetTotalSlots(uint16_t total_slots) { total_slots_ = total_slots; }

    uint32_t SlotDurationMs() const { return slot_duration_ms_; }

    void SetSlotDurationMs(uint32_t slot_duration_ms) {
        slot_duration_ms_ = slot_duration_ms;
    }

    /**
     * @brief Duration of the whole superframe in milliseconds
     */
    uint32_t SuperframeDurationMs() const {
        return total_slots_ * slot_duration_ms_;
    }

    /**
     * @brief Start time of the current superframe (ms)
     */
    uint32_t StartTime() const { return superframe_start_time_; }

    void SetStartTime(uint32_t start_time) {
        superframe_start_time_ = start_time;
    }

    /**
     * @brief End time of the current superframe (ms)
     */
    uint32_t EndTime() const {
        return superframe_start_time_ + SuperframeDurationMs();
    }

    /**
     * @brief Whether the slot count wraps into the next superframe
     *
     * When disabled, the current slot stays at the last slot once the
     * superframe's time is over.
     */
    bool AutoAdvance() const { return auto_advance_; }

    void SetAutoAdvance(bool enable) { auto_advance_ = enable; }

    /**
     * @brief Whether a new superframe starts at the time it is handled
     *
     * When disabled, a new superframe starts one superframe duration after
     * the previous one, keeping a phase taken from synchronization.
     */
    bool UpdatesStartOnNewSuperframe() const {
        return update_start_on_new_superframe_;
    }

    void SetUpdateStartOnNewSuperframe(bool update) {
        update_start_on_new_superframe_ = update;
    }

    /**
     * @brief Last slot handled, or kNoSlot
     */
    uint16_t LastSlot() const { return last_slot_; }

    void SetLastSlot(uint16_t slot) { last_slot_ = slot; }

    uint32_t SuperframesCompleted() const { return superframes_completed_; }

    /**
     * @brief Start the schedule at @p now unless it keeps a synchronized
     *        start time
     *
     * @param now Current time (ms)
     * @return true if the start time was set to @p now
     */
    bool Start(uint32_t now);

    /**
     * @brief Project a schedule seen before a sleep forward to @p now
     *
     * @param now Current time (ms)
     * @param last_known_start Start time of a past superframe (ms)
     * @param total_slots Number of slots in the superframe
     * @param slot_duration_ms Duration of each slot in milliseconds
     * @param superframes_completed Superframes completed at last_known_start
     * @return false, leaving the schedule unchanged, if the schedule is
     *         invalid or @p last_known_start lies in the future
     */
    bool ResumeAt(uint32_t now, uint32_t last_known_start, uint16_t total_slots,
                  uint32_t slot_duration_ms, uint32_t superframes_completed);

    /**
     * @brief Begin the next superframe and count the completed one
     *
     * @param now Current time (ms)
     * @return false if the start time was kept because the current
     *         superframe has not ended yet
     */
    bool BeginNewSuperframe(uint32_t now);

    /**
     * @brief Forget the start time so the next Start() begins a fresh epoch
     */
    void Reset();

    /**
     * @brief Slot the schedule is in at @p now
     */
    uint16_t CurrentSlot(uint32_t now) const;

    uint32_t SlotStartTime(uint16_t slot) const {
        return superframe_start_time_ + (slot * slot_duration_ms_);
    }

    uint32_t SlotEndTime(uint16_t slot) const {
        return SlotStartTime(slot) + slot_duration_ms_;
    }

    /**
     * @brief Time elapsed in the current slot at @p now (ms)
     */
    uint32_t TimeInSlot(uint32_t now) const;

    /**
     * @brief Time left in the current slot at @p now (ms)
     */
    uint32_t TimeRemainingInSlot(uint32_t now) const;

    /**
     * @brief Time since the superframe started, 0 before its start (ms)
     */
    uint32_t TimeSinceStart(uint32_t now) const;

    /**
     * @brief Whether the superframe's time is over at @p now
     */
    bool IsSuperframeOver(uint32_t now) const;

    /**
     * @brief Whether @p current_slot has not been handled yet
     *
     * A slot lower than the last one handled starts a new superframe only
     * once the superframe's time is over. Before that, the clock was stepped
     * back (a clock correction after a sleep) into a slot already handled.
     *
     * @param now Current time (ms)
     * @param current_slot Slot the clock is in now
     * @param[out] new_superframe Set when the slot starts a new superframe
     * @return true if the slot has not been handled yet
     */
    bool IsUnhandledSlot(uint32_t now, uint16_t current_slot,
                         bool& new_superframe) const;

    /**
     * @brief Align the schedule with the slot start time of another node
     *
     * The caller checks that @p external_slot is below TotalSlots().
     *
     * @param now Current time (ms)
     * @param external_slot_start_time Start time of the external superframe (ms)
     * @param external_slot Slot of the external superframe
     * @return Which reference was taken and the drift from the old start
     */
    SyncOutcome SynchronizeWith(uint32_t now, uint32_t external_slot_start_time,
                                uint16_t external_slot);

    /**
     * @brief Milliseconds from @p now until the next slot boundary or the
     *        superframe end, whichever comes first
     *
     * Returns the minimum wait when a slot boundary already passed without
     * being handled.
     *
     * @param now Current time (ms)
     * @return Wait in [kMinEventTimeoutMs, kMaxEventTimeoutMs]
     */
    uint32_t NextEventTimeout(uint32_t now) const;

   private:
    std::atomic<uint16_t> total_slots_;
    std::atomic<uint32_t> slot_duration_ms_;
    std::atomic<uint32_t> superframe_start_time_{0};
    std::atomic<uint16_t> last_slot_{0};
    std::atomic<uint32_t> superframes_completed_{0};
    std::atomic<bool> auto_advance_{true};
    std::atomic<bool> update_start_on_new_superframe_{true};
};

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
