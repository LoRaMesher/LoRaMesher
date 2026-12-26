/**
 * @file sync_beacon_position.cpp
 * @brief Implementation of the sync beacon position choice
 */

#include "sync_beacon_position.hpp"

#include <algorithm>

#include "subslot_scheduler.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {

namespace {

/// One group sequence: x^degree = high * x + low over the integers modulo
/// modulus
struct Sequence {
    uint8_t modulus;
    uint8_t degree;
    uint8_t low;
    uint8_t high;
    uint8_t period;
};

/// x^3 = x + 2 modulo 3: tells 27 indices apart, at most 2 equal digits in
/// a row
constexpr Sequence kTernaryDegree3{3, 3, 2, 1, 26};
/// x^4 = 2x + 1 modulo 3: tells 81 indices apart, at most 3 in a row
constexpr Sequence kTernaryDegree4{3, 4, 1, 2, 80};
/// x^4 = x + 1 modulo 2: tells 16 indices apart, at most 3 in a row
constexpr Sequence kBinaryDegree4{2, 4, 1, 1, 15};

/// Most digits of a state and of an index
constexpr uint8_t kMaxDegree = 4;

/**
 * @brief Sum over the digits of @p index times the digits of the state of
 *        @p sequence at step @p step, modulo the modulus of the sequence
 *
 * The state starts at (1, 0, 0, 0) and is multiplied by x once per step.
 */
uint8_t SequenceDigit(const Sequence& sequence, uint8_t index, uint8_t step) {
    uint8_t state[kMaxDegree] = {1, 0, 0, 0};
    for (uint8_t i = 0; i < step % sequence.period; i++) {
        // Multiply by x: the digit that leaves the top comes back through
        // the reduction polynomial
        const uint8_t top = state[sequence.degree - 1];
        for (uint8_t digit = sequence.degree - 1; digit > 0; digit--) {
            state[digit] = state[digit - 1];
        }
        state[1] = static_cast<uint8_t>((state[1] + top * sequence.high) %
                                        sequence.modulus);
        state[0] =
            static_cast<uint8_t>((top * sequence.low) % sequence.modulus);
    }
    uint16_t sum = 0;
    uint8_t rest = index;
    for (uint8_t digit = 0; digit < sequence.degree; digit++) {
        sum = static_cast<uint16_t>(sum +
                                    (rest % sequence.modulus) * state[digit]);
        rest = static_cast<uint8_t>(rest / sequence.modulus);
    }
    return static_cast<uint8_t>(sum % sequence.modulus);
}

}  // namespace

uint8_t SyncPositionGroups(uint8_t max_nodes) {
    return max_nodes <= kThreeGroupNodes ? 3 : 4;
}

uint8_t SuperframeCounterModulus(uint8_t max_nodes) {
    return max_nodes <= kShortSequenceNodes ? 234 : 240;
}

uint8_t MaxSharedGroupRun(uint8_t max_nodes) {
    return max_nodes <= kShortSequenceNodes ? 2 : 3;
}

uint8_t SyncSlotsPerLayer(uint8_t groups, uint8_t subslots) {
    const uint8_t per_slot = std::max<uint8_t>(subslots, 1);
    return static_cast<uint8_t>((groups + per_slot - 1) / per_slot);
}

uint8_t SyncPositionGroup(uint8_t max_nodes, uint8_t control_slot_index,
                          uint8_t superframe_counter) {
    if (max_nodes <= kShortSequenceNodes) {
        return SequenceDigit(kTernaryDegree3, control_slot_index % 27,
                             superframe_counter);
    }
    if (max_nodes <= kThreeGroupNodes) {
        return SequenceDigit(kTernaryDegree4, control_slot_index % 81,
                             superframe_counter);
    }
    // One binary sequence per half of the index
    return static_cast<uint8_t>(
        2 * SequenceDigit(kBinaryDegree4, control_slot_index >> 4,
                          superframe_counter) +
        SequenceDigit(kBinaryDegree4, control_slot_index & 0x0F,
                      superframe_counter));
}

SyncBeaconPosition PickSyncBeaconPosition(
    uint8_t max_nodes, uint8_t slots_per_layer, uint8_t subslots,
    uint8_t control_slot_index, uint16_t address, uint8_t superframe_counter,
    bool fixed_in_group) {
    const uint8_t groups = SyncPositionGroups(max_nodes);
    const uint8_t per_slot = std::max<uint8_t>(subslots, 1);
    const uint16_t positions =
        static_cast<uint16_t>(std::max<uint8_t>(slots_per_layer, 1) * per_slot);
    const uint8_t used_groups = static_cast<uint8_t>(
        std::min<uint16_t>(std::max<uint8_t>(groups, 1), positions));
    const uint8_t index = control_slot_index == kNoControlSlotIndex
                              ? static_cast<uint8_t>(address & 0xFF)
                              : control_slot_index;
    const uint8_t group = static_cast<uint8_t>(
        SyncPositionGroup(max_nodes, index, superframe_counter) % used_groups);

    // Positions of the group: first and count
    uint16_t first = 0;
    uint16_t count = 0;
    for (uint16_t p = 0; p < positions; p++) {
        if (p * used_groups / positions == group) {
            if (count == 0) {
                first = p;
            }
            count++;
        }
    }
    const uint16_t hash = fixed_in_group ? address
                                         : SubslotScheduler::MixAddressFrame(
                                               address, superframe_counter);
    const uint16_t position =
        static_cast<uint16_t>(first + (count > 0 ? hash % count : 0));

    SyncBeaconPosition result;
    result.slot = static_cast<uint8_t>(position / per_slot);
    result.subslot = static_cast<uint8_t>(position % per_slot);
    return result;
}

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
