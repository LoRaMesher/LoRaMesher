/**
 * @file timing_bound.hpp
 * @brief How late a beacon may put the superframe of a joined node
 *
 * A beacon that is sent again can only arrive later than the original,
 * never earlier. A joined node therefore follows a beacon that puts the
 * superframe earlier than its own clock at any distance, and limits how
 * late a beacon may put it.
 *
 * The limit is a budget against a reference that no beacon moves: the
 * node's own oscillator, counted from the last join answer under a new
 * challenge. The node keeps the sum of all corrections its schedule took
 * since that join. A beacon is followed while that sum stays within the
 * timing error of the join plus the honest drift of the oscillator since
 * the join.
 *
 * Lean: safe_budget_lag_bounded, safe_budget_true_beacon_followed,
 * fixed_earlier_beacon_resets
 */
#pragma once

#include <cstdint>

namespace loramesher {
namespace security {

/// Largest rate at which the clocks of two awake nodes drift apart, parts
/// per million: two crystals of 20 ppm each
inline constexpr uint32_t kAwakeClockTolerancePpm = 40;

/// Missed beacons over which a change of the superframe length is resolved
inline constexpr uint32_t kTimingLengthChangeSteps = 16;

/// Fewest superframes of the largest superframe a clock must give between
/// two renewals of the budget
inline constexpr uint32_t kMinSuperframesPerRenewal = 16;

/// Where a beacon puts its superframe and what error is honest for it
struct BeaconTiming {
    /// Tick at which the superframe of the beacon started, by the beacon
    uint32_t start_ms = 0;
    /// Superframe duration the beacon announces
    uint32_t duration_ms = 0;
    uint32_t slot_ms = 0;   ///< Slot duration of the node's schedule
    uint32_t guard_ms = 0;  ///< Time from a slot start to a transmission
    /// Honest clock error since the last beacon the node followed
    uint32_t drift_ms = 0;
    /// The node lost its manager and looks for one
    bool manager_lost = false;
};

/// What the node keeps between beacons
struct TimingState {
    /// Sum of the corrections the schedule took since the last join: the
    /// schedule against the node's never corrected clock, positive is late
    int64_t shift_ms = 0;
    /// Honest clock error since the last join
    uint64_t drift_ms = 0;
    /// The budget is used up: the next beacon makes the node join again
    bool spent = false;
};

/**
 * @brief Honest error of a clock over a time awake and a time asleep
 *
 * The error is counted against the clock of the manager, which runs on a
 * crystal of half the awake tolerance. So the time asleep counts with the
 * error of the sleep clock plus that half.
 *
 * @param awake_ms Time the node was awake
 * @param slept_ms Time the node spent in light or deep sleep
 * @param sleep_ppm Error bound of the sleep clock, parts per million
 * @param awake_ppm Error bound of two awake clocks against each other
 * @return Error in ms, rounded up
 */
constexpr uint32_t ClockDriftMs(uint32_t awake_ms, uint32_t slept_ms,
                                uint32_t sleep_ppm,
                                uint32_t awake_ppm = kAwakeClockTolerancePpm) {
    const uint64_t awake =
        (static_cast<uint64_t>(awake_ms) * awake_ppm + 999999u) / 1000000u;
    const uint64_t slept =
        (static_cast<uint64_t>(slept_ms) *
             (static_cast<uint64_t>(sleep_ppm) + awake_ppm / 2) +
         999999u) /
        1000000u;
    const uint64_t sum = awake + slept;
    return sum > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(sum);
}

/**
 * @brief Timing error a join leaves, E0
 *
 * The stamp of a frame names a slot. A join request is accepted while it
 * starts inside the slot of its stamp, and it is sent one guard time after
 * the slot start. So a node whose join was answered is less than a slot
 * minus the guard time late.
 */
constexpr uint32_t JoinTimingErrorMs(uint32_t slot_ms, uint32_t guard_ms) {
    return slot_ms > guard_ms ? slot_ms - guard_ms : 0;
}

/**
 * @brief Largest lateness a node accepts before it joins again, Bmax
 *
 * One slot above the error of the join.
 */
constexpr uint32_t TimingBudgetMaxMs(uint32_t slot_ms, uint32_t guard_ms) {
    return JoinTimingErrorMs(slot_ms, guard_ms) + slot_ms;
}

/**
 * @brief How late the schedule of a node can be, B = E0 + 2 * drift
 *
 * The schedule is at most E0 + drift late against the reference, and the
 * reference is at most drift late against the network.
 */
constexpr uint64_t LatenessBoundMs(const TimingState& state, uint32_t slot_ms,
                                   uint32_t guard_ms) {
    return JoinTimingErrorMs(slot_ms, guard_ms) + 2 * state.drift_ms;
}

/// The bound with the drift of one more step would pass the maximum
constexpr bool TimingBudgetSpent(const TimingState& state, uint32_t step_drift,
                                 uint32_t slot_ms) {
    return state.spent || 2 * (state.drift_ms + step_drift) > slot_ms;
}

/// Three quarters of the budget are used: the node asks for a renewal
/// while it still follows its beacons
constexpr bool TimingRenewalDue(const TimingState& state, uint32_t slot_ms) {
    return !state.spent &&
           8 * state.drift_ms > 3 * static_cast<uint64_t>(slot_ms);
}

/**
 * @brief Whether a beacon's timing is inside the budget
 *
 * @param state What the node kept
 * @param offset_ms Offset of the beacon from the node's own clock, positive
 * when the beacon puts the superframe later
 * @param timing Slot, guard and drift of this beacon
 * @return true for every beacon that puts the superframe earlier than the
 * node's clock, and for a later one while the sum of corrections stays
 * within E0 plus the drift since the join
 */
constexpr bool TimingInBudget(const TimingState& state, int64_t offset_ms,
                              const BeaconTiming& timing) {
    if (offset_ms <= 0) {
        return true;
    }
    const int64_t allowance = static_cast<int64_t>(JoinTimingErrorMs(
                                  timing.slot_ms, timing.guard_ms)) +
                              static_cast<int64_t>(state.drift_ms) +
                              timing.drift_ms;
    return state.shift_ms + offset_ms <= allowance;
}

/**
 * @brief Distance between a beacon's superframe start and the node's own
 *
 * The node's clock puts the start of the beacon's superframe @p steps
 * superframes after its anchor. When the beacon announces another
 * superframe length than the node runs, each of those superframes had one
 * of the two lengths, and the nearest of the possible starts counts.
 *
 * @param elapsed_ms Beacon's start minus the anchor's start, on the tick
 * counter
 * @param steps Network time of the beacon minus the anchor's
 * @param own_duration_ms Superframe duration of the node's schedule
 * @param beacon_duration_ms Superframe duration the beacon announces
 * @return Offset in ms, positive when the beacon is late
 */
constexpr int64_t TimingOffsetMs(int64_t elapsed_ms, int64_t steps,
                                 uint32_t own_duration_ms,
                                 uint32_t beacon_duration_ms) {
    const int64_t own = own_duration_ms;
    const int64_t announced = beacon_duration_ms;
    int64_t best = elapsed_ms - steps * own;
    if (announced == own || announced == 0 || steps <= 0) {
        return best;
    }
    const int64_t limit = steps < static_cast<int64_t>(kTimingLengthChangeSteps)
                              ? steps
                              : static_cast<int64_t>(kTimingLengthChangeSteps);
    for (int64_t changed = 1; changed <= limit; ++changed) {
        // The last `changed` superframes had the announced length
        const int64_t offset =
            elapsed_ms - (steps - changed) * own - changed * announced;
        const int64_t distance = offset < 0 ? -offset : offset;
        const int64_t best_distance = best < 0 ? -best : best;
        if (distance < best_distance) {
            best = offset;
        }
    }
    return best;
}

/// Error of a sleeping node against the manager's clock: the sleep clock
/// plus the manager's crystal
constexpr uint32_t SleepClockErrorPpm(uint32_t sleep_ppm) {
    return sleep_ppm + kAwakeClockTolerancePpm / 2;
}

/**
 * @brief Superframes a clock gives between two renewals of the budget
 *
 * The budget lasts until twice the drift reaches one slot. With a clock
 * error of @p ppm that is 500,000 / ppm slot times, whatever the slot
 * duration is.
 *
 * @param ppm Error bound of the clock, parts per million
 * @param superframe_slots Slots of one superframe
 */
constexpr uint32_t SuperframesPerRenewal(uint32_t ppm,
                                         uint32_t superframe_slots) {
    if (ppm == 0 || superframe_slots == 0) {
        return UINT32_MAX;
    }
    return static_cast<uint32_t>(
        500000u / (static_cast<uint64_t>(ppm) * superframe_slots));
}

}  // namespace security
}  // namespace loramesher
