/**
 * @file slot_plan.hpp
 * @brief Band sizes and length of a superframe, computed from its inputs alone
 */
#pragma once

#include <cstdint>

#include "types/configurations/slot_config.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {

/**
 * @brief Everything the superframe layout depends on
 */
struct SlotPlanInput {
    /// Layout parameters; used as given, see SlotConfig::Sanitized()
    SlotConfig config;
    /// True on the node that created the network and sizes its superframe
    bool network_creator = false;
    /// Control slots of the network: one per node
    uint8_t control_slots = 0;
    /// Hops from the Network Manager to the farthest node
    uint8_t network_depth = 0;
    /// Superframe size the Network Manager announced (0: none yet)
    SlotCount announced_slots = 0;
    /// Time on air of the Network Manager per superframe (ms), creator only
    uint32_t nm_tx_time_ms = 0;
    /// Slot duration (ms)
    uint32_t slot_duration_ms = 0;
};

/**
 * @brief Size of each band of a superframe
 */
struct SlotPlan {
    uint8_t control_slots = 0;
    SlotCount sync_beacon_slots = 0;
    SlotCount total_data_slots = 0;
    SlotCount discovery_slots = 0;
    /// Sync, control, data and discovery slots together
    SlotCount total_active_slots = 0;
    /// Superframe size the layout asks for
    SlotCount total_superframe_slots = 0;
    SlotCount sleep_slots = 0;
    /// Slots of the slot table: never fewer than the announced superframe
    SlotCount slot_count = 0;
    uint32_t tx_time_ms = 0;
    float actual_tx_duty_cycle = 0.0f;
    /// True when the active bands do not fit and the tail is cut off
    bool active_band_truncated = false;
};

/**
 * @brief Compute the band sizes and the length of the superframe
 *
 * The creator of the network sizes the superframe from its duty cycle, the
 * sleep fraction and the churn margin. Every other node takes the announced
 * size. No result exceeds kMaxSuperframeSlots.
 *
 * @param input Layout parameters and network state
 * @return SlotPlan Band sizes and superframe length
 */
SlotPlan ComputeSlotPlan(const SlotPlanInput& input);

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
