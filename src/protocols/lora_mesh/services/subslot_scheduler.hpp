/**
 * @file subslot_scheduler.hpp
 * @brief Deterministic subslot-based collision mitigation for TDMA slots
 *
 * Provides timing calculations to divide a single TDMA slot into subslots,
 * allowing nodes that share a slot to transmit at non-overlapping times.
 * The caller derives the node identifier from the configured
 * SubslotAssignment strategy.
 *
 * See PROTOCOL_SPEC.md Section 10.1.3: Collision Mitigation for Same-Hop
 * Forwarders.
 */

#pragma once

#include <cstdint>

#include "types/error_codes/result.hpp"
#include "types/protocols/lora_mesh/slot_allocation.hpp"
#include "types/protocols/lora_mesh/subslot_config.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {

// Subslot value types live in the types layer; re-export them here so existing
// protocols::lora_mesh::Subslot* references keep resolving.
using types::protocols::lora_mesh::SubslotAssignment;
using types::protocols::lora_mesh::SubslotConfig;
using types::protocols::lora_mesh::SubslotTiming;

/**
 * @brief Stateless utility for deterministic subslot timing calculations
 *
 * Divides a TDMA slot into subslots so that nodes transmit at different
 * offsets, avoiding collisions. The subslot index is
 * node_identifier % num_subslots; the identifier is chosen by the caller
 * according to the configured SubslotAssignment strategy.
 *
 * Slot layout:
 * |Guard|Subslot0_TX|Guard|Subslot1_TX|...|Guard|SubslotN-1_TX|RX_Tail|
 */
class SubslotScheduler {
   public:
    /**
     * @brief Trailing guard margin reserved at the end of the last subslot's TX window.
     *
     * Ensures the last-subslot TX completes before the slot boundary, leaving
     * the superframe task enough time to re-schedule the next slot without
     * missing it.
     */
    static constexpr uint32_t kTrailingGuardMs = 30;
    /**
     * @brief Compute timing for a node's subslot within a slot
     *
     * @param slot_duration_ms Total slot duration in milliseconds
     * @param config Subslot configuration (num_subslots, guard_time)
     * @param node_identifier Node-specific value used for subslot assignment
     *        (node address, random value or address/superframe hash,
     *        depending on the strategy)
     * @param toa_ms Time-on-air the slot is laid out for. All senders of a
     *        slot pass the same value so that they divide it the same way.
     *        When > 0, the number of subslots is reduced so each subslot can
     *        hold one transmission (guard + ToA); at high spreading factors,
     *        where one message fills most of the slot, this collapses to a
     *        single subslot (transmit at slot start). When 0, the configured
     *        num_subslots is used (ToA unknown).
     * @param message_toa_ms Time-on-air of the message to transmit, when it
     *        differs from toa_ms (0 = same as toa_ms). A message longer than
     *        the TX window is assigned only to the leading subslots in which
     *        it ends, with the receiver's processing margin, inside the slot.
     * @return SubslotTiming Computed timing (check is_valid before use)
     */
    static SubslotTiming ComputeTiming(uint32_t slot_duration_ms,
                                       const SubslotConfig& config,
                                       uint16_t node_identifier,
                                       uint32_t toa_ms = 0,
                                       uint32_t message_toa_ms = 0);

    /**
     * @brief Validate that a subslot configuration is feasible for a slot
     *
     * Checks that subslots fit within the slot duration and that each
     * subslot has enough time for the estimated time-on-air.
     *
     * @param slot_duration_ms Total slot duration in milliseconds
     * @param config Subslot configuration to validate
     * @param estimated_toa_ms Estimated time-on-air for a single transmission
     * @return Result Success if valid, error with explanation if not
     */
    static Result ValidateConfig(uint32_t slot_duration_ms,
                                 const SubslotConfig& config,
                                 uint32_t estimated_toa_ms);

    /**
     * @brief Check if a slot type should use subslot scheduling
     *
     * Only SYNC_BEACON_TX and DISCOVERY_RX (which also transmits) use
     * subslot-based collision mitigation.
     *
     * @param slot_type The slot type to check
     * @return bool True if this slot type uses subslot scheduling
     */
    static bool IsSubslottedSlotType(
        types::protocols::lora_mesh::SlotAllocation::SlotType slot_type);

    /**
     * @brief Number of subslots a slot is divided into for a frame
     *
     * @param slot_duration_ms Total slot duration in ms
     * @param config Subslot configuration
     * @param toa_ms Time on air of the frame in ms (0: unknown, the
     *        configured count is returned)
     * @return uint8_t Subslot count, at least 1
     */
    static uint8_t SubslotsThatFit(uint32_t slot_duration_ms,
                                   const SubslotConfig& config,
                                   uint32_t toa_ms);

    /**
     * @brief Mix a node address with a superframe counter into a subslot
     *        identifier for the ADDRESS_HASH strategy.
     *
     * Uses a nonlinear avalanche mix so that the result depends on the full
     * address rather than only its residue modulo the subslot count. A linear
     * combination would keep two addresses congruent modulo n congruent in the
     * output as well, so they would still share a subslot every superframe; the
     * avalanche mix makes congruent addresses diverge across superframes while
     * remaining fully deterministic.
     *
     * @param address Node address
     * @param frame Superframe counter
     * @return Identifier to reduce modulo the subslot count
     */
    static uint16_t MixAddressFrame(uint16_t address, uint32_t frame);
};

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
