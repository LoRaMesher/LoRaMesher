/**
 * @file sync_beacon_position.hpp
 * @brief Where in its sync band layer a node forwards the sync beacon
 *
 * All forwarders of a hop layer share the beacon positions of that layer: the
 * subslots of its sync slots. The positions are split into groups. A
 * forwarder takes its group from its control slot index and the superframe
 * counter of the beacon, which is the same for every node of the network,
 * and a position inside the group from a hash of its address.
 *
 * The group follows a maximal linear recurring sequence whose degree depends
 * on the node limit of the network, so two nodes with different control slot
 * indices share a group in at most MaxSharedGroupRun() consecutive
 * superframes.
 */

#pragma once

#include <cstdint>

namespace loramesher {
namespace protocols {
namespace lora_mesh {

/// Control slot index of a node that holds none
inline constexpr uint8_t kNoControlSlotIndex = 0xFF;

/// Largest node limit served by 3 groups and the degree 3 sequence
inline constexpr uint8_t kShortSequenceNodes = 27;

/// Largest node limit served by 3 groups
inline constexpr uint8_t kThreeGroupNodes = 81;

/**
 * @brief Number of position groups for a network of up to @p max_nodes nodes
 *
 * 3 groups tell 81 control slot indices apart, 4 groups 256.
 *
 * @param max_nodes Largest number of nodes of the network
 * @return uint8_t 3 or 4
 */
uint8_t SyncPositionGroups(uint8_t max_nodes);

/**
 * @brief Value at which the superframe counter of the sync beacon returns
 *        to 0
 *
 * A multiple of the period of the group sequence in use, so the sequence
 * goes on unbroken across the return: 234 for the period of 26, and 240 for
 * the periods of 80 and of 15.
 *
 * @param max_nodes Largest number of nodes of the network
 * @return uint8_t Number of counter values
 */
uint8_t SuperframeCounterModulus(uint8_t max_nodes);

/**
 * @brief Most consecutive superframes in which two nodes with different
 *        control slot indices take the same group
 *
 * @param max_nodes Largest number of nodes of the network
 * @return uint8_t 2 up to kShortSequenceNodes nodes, 3 above
 */
uint8_t MaxSharedGroupRun(uint8_t max_nodes);

/**
 * @brief Sync slots a hop layer after the manager needs
 *
 * Every group needs a position of its own, so a layer has as many slots as
 * it takes for @p subslots subslots per slot to reach @p groups positions.
 *
 * @param groups Number of position groups
 * @param subslots Sync beacon subslots that fit in one slot (at least 1)
 * @return uint8_t Slots per layer, at least 1
 */
uint8_t SyncSlotsPerLayer(uint8_t groups, uint8_t subslots);

/**
 * @brief Group of a node in one superframe
 *
 * @param max_nodes Largest number of nodes of the network
 * @param control_slot_index Control slot index of the node
 * @param superframe_counter Counter of the sync beacon being forwarded
 * @return uint8_t Group, below SyncPositionGroups(max_nodes)
 */
uint8_t SyncPositionGroup(uint8_t max_nodes, uint8_t control_slot_index,
                          uint8_t superframe_counter);

/// A beacon position of a layer
struct SyncBeaconPosition {
    uint8_t slot = 0;     ///< Slot of the layer, below the slots per layer
    uint8_t subslot = 0;  ///< Subslot of that slot
};

/**
 * @brief Position in which a node forwards the beacon in one superframe
 *
 * The positions of a layer are numbered slot by slot. Group g owns the
 * positions p with p * groups / positions == g.
 *
 * @param max_nodes Largest number of nodes of the network
 * @param slots_per_layer Sync slots of the layer
 * @param subslots Subslots per slot (at least 1)
 * @param control_slot_index Control slot index of the node, or
 *        kNoControlSlotIndex: the low byte of the address then stands in
 * @param address Address of the node
 * @param superframe_counter Counter of the sync beacon being forwarded
 * @param fixed_in_group true takes the position inside the group from the
 *        address alone (the ADDRESS_MODULO strategy), false from a hash of
 *        the address and the counter
 * @return SyncBeaconPosition Slot of the layer and subslot
 */
SyncBeaconPosition PickSyncBeaconPosition(
    uint8_t max_nodes, uint8_t slots_per_layer, uint8_t subslots,
    uint8_t control_slot_index, uint16_t address, uint8_t superframe_counter,
    bool fixed_in_group = false);

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
