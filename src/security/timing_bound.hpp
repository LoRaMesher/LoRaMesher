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
 * node's own oscillator, counted from the last timing proof. A timing
 * proof is a join answer under a new challenge. It carries where in its
 * slot the sponsor heard the request and how long ago, so the node knows
 * the sponsor's schedule on its own clock (timing_proof.hpp). The node
 * keeps the sum of all corrections its schedule took since the proof. A
 * beacon is followed while that sum stays within the guard time plus the
 * honest drift of the oscillator since the proof.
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

/// Fewest superframes of the largest superframe a clock must give between
/// two renewals of the budget
inline constexpr uint32_t kMinSuperframesPerRenewal = 16;

/// Shortest guard time the authenticated mode accepts, in ms
///
/// The timing proof of a join puts the node earlier than its sponsor by
/// the latency of one frame: the time from the seal to the first symbol on
/// the air plus the time from the last symbol to the receive tick. A
/// beacon puts it later by the same latency. So the first beacon after a
/// join looks late by about twice that latency, and a beacon is followed
/// only while it is late by no more than one guard time (plus the drift
/// since the proof, which is small then). The guard time has to be twice
/// the latency of one frame that is not compensated. 50 ms, the default,
/// leaves room for 25 ms. 10 ms, the shortest guard time without the mode,
/// would leave 5 ms, which one task switch can use up.
inline constexpr uint32_t kMinGuardTimeMs = 50;

/// Beacons of the followed manager in a row that are too late before the
/// node asks for a new timing proof
inline constexpr uint8_t kLateBeaconsBeforeProof = 2;

/// Where a beacon puts its superframe and what error is honest for it
struct BeaconTiming {
    /// Tick at which the superframe of the beacon started, by the beacon
    uint32_t start_ms = 0;
    /// Superframe duration the beacon announces
    uint32_t duration_ms = 0;
    uint32_t slot_ms = 0;   ///< Slot duration of the node's schedule
    uint32_t guard_ms = 0;  ///< Time from a slot start to a transmission
    /// Honest clock error since the last beacon the node followed, in
    /// microseconds
    uint32_t drift_us = 0;
};

/// What the node keeps between beacons
struct TimingState {
    /// Sum of the corrections the schedule took since the last proof: the
    /// schedule against the node's never corrected clock, positive is late
    int64_t shift_ms = 0;
    /// Honest clock error since the last proof, in microseconds
    uint64_t drift_us = 0;
    /// The budget is used up: the next beacon makes the node join again
    bool spent = false;
    /// Network times in a row whose beacon of the followed manager was
    /// too late
    uint8_t late_in_a_row = 0;
    /// A late beacon was counted, and late_net_time is its network time
    bool late_counted = false;
    uint32_t late_net_time = 0;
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
 * @return Error in microseconds, rounded up to a whole one
 */
constexpr uint32_t ClockDriftUs(uint32_t awake_ms, uint32_t slept_ms,
                                uint32_t sleep_ppm,
                                uint32_t awake_ppm = kAwakeClockTolerancePpm) {
    // 1 ppm of 1 ms is 1 ns
    const uint64_t nanoseconds =
        static_cast<uint64_t>(awake_ms) * awake_ppm +
        static_cast<uint64_t>(slept_ms) *
            (static_cast<uint64_t>(sleep_ppm) + awake_ppm / 2);
    const uint64_t microseconds = (nanoseconds + 999u) / 1000u;
    return microseconds > UINT32_MAX ? UINT32_MAX
                                     : static_cast<uint32_t>(microseconds);
}

/// Whole milliseconds that hold a drift in microseconds
constexpr uint64_t DriftCeilMs(uint64_t drift_us) {
    return (drift_us + 999u) / 1000u;
}

/**
 * @brief How much later than its proof beacons may put a node, A
 *
 * The guard time: the timing error the slot layout is made for. It covers
 * the error of the proof itself and the jitter of honest beacons.
 */
constexpr uint32_t TimingAllowanceMs(uint32_t guard_ms) {
    return guard_ms;
}

/**
 * @brief Largest lateness a node accepts before it joins again, Bmax
 *
 * One slot above the allowance.
 */
constexpr uint32_t TimingBudgetMaxMs(uint32_t slot_ms, uint32_t guard_ms) {
    return TimingAllowanceMs(guard_ms) + slot_ms;
}

/**
 * @brief How late the schedule of a node can be, B = A + 2 * drift
 *
 * The schedule is at most A + drift late against the reference, and the
 * reference is at most drift late against the sponsor of the proof.
 */
constexpr uint64_t LatenessBoundMs(const TimingState& state,
                                   uint32_t guard_ms) {
    return TimingAllowanceMs(guard_ms) + DriftCeilMs(2 * state.drift_us);
}

/// The bound with the drift of one more step would pass the maximum
constexpr bool TimingBudgetSpent(const TimingState& state,
                                 uint32_t step_drift_us, uint32_t slot_ms) {
    return state.spent || 2 * (state.drift_us + step_drift_us) >
                              static_cast<uint64_t>(slot_ms) * 1000u;
}

/// Three quarters of the budget are used: the node asks for a renewal
/// while it still follows its beacons
constexpr bool TimingRenewalDue(const TimingState& state, uint32_t slot_ms) {
    return !state.spent &&
           8 * state.drift_us > 3000u * static_cast<uint64_t>(slot_ms);
}

/// Superframes in one round of renewal turns
inline constexpr uint32_t kRenewalTurns = 16;

/// Half of the budget is used: the node asks for a renewal in the next
/// superframe that is its turn
constexpr bool TimingRenewalWanted(const TimingState& state, uint32_t slot_ms) {
    return !state.spent &&
           8 * state.drift_us > 2000u * static_cast<uint64_t>(slot_ms);
}

/**
 * @brief Whether the superframe of a network time is the renewal turn of a
 * node
 *
 * Every superframe is the turn of one number out of kRenewalTurns. Members
 * whose numbers differ never have the same turn, so their first requests
 * go out in different superframes however close together they joined.
 *
 * @param net_time Network time of the beacon that started the superframe
 * @param turn_of_node The node's number: its control slot index
 */
constexpr bool IsRenewalTurn(uint32_t net_time, uint32_t turn_of_node) {
    return net_time % kRenewalTurns == turn_of_node % kRenewalTurns;
}

/**
 * @brief Whether the budget lasts long enough for turns
 *
 * Turns keep requests apart only when every node has one between half and
 * three quarters of the budget. That quarter is one eighth of a slot of
 * drift. It holds a round of turns when the drift so far, spread over the
 * superframes it took, gives kRenewalTurns superframes for that eighth.
 *
 * @param superframes_since_proof Superframes the node counted since its
 *        last timing proof. A node that lost the count in a deep sleep
 *        gives a small number and gets no turns.
 */
constexpr bool RenewalTurnsFit(const TimingState& state, uint32_t slot_ms,
                               uint32_t superframes_since_proof) {
    return static_cast<uint64_t>(superframes_since_proof) * slot_ms * 1000u >=
           8u * kRenewalTurns * state.drift_us;
}

/**
 * @brief Whether a node sends the first request of a renewal now
 *
 * From half of the budget on the node asks in its turn, when the budget
 * lasts long enough for turns. From three quarters on it asks at once: a
 * short budget, a sleep clock, or a turn it missed.
 */
constexpr bool TimingRenewalAskNow(const TimingState& state, uint32_t slot_ms,
                                   uint32_t net_time, uint32_t turn_of_node,
                                   uint32_t superframes_since_proof) {
    return TimingRenewalDue(state, slot_ms) ||
           (TimingRenewalWanted(state, slot_ms) &&
            RenewalTurnsFit(state, slot_ms, superframes_since_proof) &&
            IsRenewalTurn(net_time, turn_of_node));
}

/// What a superframe is for a request that repeats one of a renewal
enum class RenewalTurn : uint8_t {
    kNoTurns,  ///< The node asks without turns
    kOwn,      ///< The turn of the node
    kOther,    ///< The turn of another node
};

/**
 * @brief Superframes in one round of turns for repeated requests
 *
 * Control slot indices lie below the node count. The round is the node
 * count rounded up to a whole number of rounds of first requests, so every
 * index has a superframe of the round to itself, and that superframe is
 * one of the turns the node has for its first request.
 *
 * @param node_count Nodes of the network, the manager included
 */
constexpr uint32_t RenewalRepeatRound(uint32_t node_count) {
    return node_count <= kRenewalTurns ? kRenewalTurns
                                       : (node_count + kRenewalTurns - 1) /
                                             kRenewalTurns * kRenewalTurns;
}

/**
 * @brief The turn a repeated request of a renewal has to respect
 *
 * Between half and three quarters of the budget a node whose budget lasts
 * long enough for turns repeats a request only in the superframe of the
 * round that is its own (RenewalRepeatRound). No other member sends a
 * repetition there, and the members that send a first request there are
 * the ones whose control slot index differs by a multiple of
 * kRenewalTurns. Up to kRenewalTurns nodes there is none. From three
 * quarters on, and with a budget too short for turns, there are no turns.
 *
 * @param net_time Network time of the beacon that started the superframe
 * @param turn_of_node The node's number: its control slot index
 * @param node_count Nodes of the network, the manager included
 */
constexpr RenewalTurn TimingRenewalTurn(const TimingState& state,
                                        uint32_t slot_ms, uint32_t net_time,
                                        uint32_t turn_of_node,
                                        uint32_t node_count,
                                        uint32_t superframes_since_proof) {
    if (TimingRenewalDue(state, slot_ms) ||
        !RenewalTurnsFit(state, slot_ms, superframes_since_proof)) {
        return RenewalTurn::kNoTurns;
    }
    const uint32_t round = RenewalRepeatRound(node_count);
    return net_time % round == turn_of_node % round ? RenewalTurn::kOwn
                                                    : RenewalTurn::kOther;
}

/**
 * @brief Whether a beacon's timing is inside the budget
 *
 * @param state What the node kept
 * @param offset_ms Offset of the beacon from the node's own clock, positive
 * when the beacon puts the superframe later
 * @param timing Guard and drift of this beacon
 * @return true for every beacon that puts the superframe earlier than the
 * node's clock, and for a later one while the sum of corrections stays
 * within the allowance plus the drift since the proof
 */
constexpr bool TimingInBudget(const TimingState& state, int64_t offset_ms,
                              const BeaconTiming& timing) {
    if (offset_ms <= 0) {
        return true;
    }
    const int64_t allowance_us =
        static_cast<int64_t>(TimingAllowanceMs(timing.guard_ms)) * 1000 +
        static_cast<int64_t>(state.drift_us) + timing.drift_us;
    return (state.shift_ms + offset_ms) * 1000 <= allowance_us;
}

/// Half of the budget is used: the node gets ready for the renewal
constexpr bool TimingRenewalNear(const TimingState& state, uint32_t slot_ms) {
    return !state.spent &&
           8 * state.drift_us > 2000u * static_cast<uint64_t>(slot_ms);
}

/// Offset of a beacon and whether it is known exactly
struct TimingOffset {
    /// Positive when the beacon puts the superframe later than the node's
    /// own clock. Never below the true offset.
    int64_t offset_ms = 0;
    /// The node followed the beacon just before this one, so the length of
    /// the superframe between the two is the node's own
    bool exact = false;
};

/**
 * @brief Distance between a beacon's superframe start and the node's own
 *
 * The node's clock puts the start of the beacon's superframe @p steps
 * superframes after its anchor. The length of a superframe changes only at
 * its start, with the beacon that announces it. So the superframe after
 * the anchor had the node's own length. Superframes whose beacon the node
 * missed had the node's length or another one. When the beacon announces
 * a shorter length, the offset counts every missed superframe with the
 * shorter one: the largest offset the beacon can have.
 *
 * @param elapsed_ms Beacon's start minus the anchor's start, on the tick
 * counter
 * @param steps Network time of the beacon minus the anchor's
 * @param own_duration_ms Superframe duration of the node's schedule
 * @param beacon_duration_ms Superframe duration the beacon announces
 */
constexpr TimingOffset TimingOffsetMs(int64_t elapsed_ms, int64_t steps,
                                      uint32_t own_duration_ms,
                                      uint32_t beacon_duration_ms) {
    const int64_t own = own_duration_ms;
    const int64_t announced = beacon_duration_ms;
    TimingOffset result;
    result.offset_ms = elapsed_ms - steps * own;
    result.exact = steps == 1;
    if (steps > 1 && announced != 0 && announced < own) {
        result.offset_ms += (steps - 1) * (own - announced);
    }
    return result;
}

/**
 * @brief What a followed beacon adds to the sum of corrections
 *
 * A correction to an earlier start lowers the sum only when the offset is
 * exact. After missed beacons the superframe lengths in between are not
 * known, and a beacon that only looks early must not buy lateness.
 */
constexpr int64_t TimingBooked(const TimingOffset& offset) {
    return offset.exact || offset.offset_ms > 0 ? offset.offset_ms : 0;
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
