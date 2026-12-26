/**
 * @file slot_plan.hpp
 * @brief Band sizes and length of a superframe, computed from its inputs alone
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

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
    /// Sync slots of every hop layer after the manager (at least 1)
    uint8_t sync_slots_per_layer = 1;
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
 * @brief Slots of the sync band
 *
 * Slot 0 is the manager's. Every hop layer after it has
 * @p sync_slots_per_layer slots: layer h owns the slots from
 * 1 + (h - 1) * sync_slots_per_layer.
 *
 * @param network_depth Hops from the Network Manager to the farthest node
 * @param sync_slots_per_layer Sync slots of a hop layer (at least 1)
 * @return SlotCount Slots of the sync band
 */
SlotCount SyncBandSlots(uint8_t network_depth, uint8_t sync_slots_per_layer);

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

/**
 * @brief Slot duration that holds the largest packet
 *
 * Time on air of the largest packet plus the guard time and a processing
 * margin, rounded up to a multiple of 50 ms.
 *
 * @param max_packet_toa_ms Time on air of a packet of max_packet_size (ms)
 * @param guard_time_ms Guard time waited before every transmission (ms)
 * @return uint32_t Slot duration (ms)
 */
uint32_t ComputeSlotDurationMs(uint32_t max_packet_toa_ms,
                               uint32_t guard_time_ms);

/**
 * @brief Largest packet size of a node in authenticated mode
 *
 * The slot follows from the largest packet. In authenticated mode it must
 * hold the sync beacon with its network time and tag, and a routing table
 * frame with one entry and its tag. A configured size that is too small for
 * that is raised to the smallest one that is enough, up to @p size_cap.
 *
 * @param configured_size Configured max_packet_size
 * @param size_cap Largest packet the radio settings allow
 * @param guard_time_ms Guard time waited before every transmission (ms)
 * @param time_on_air_ms Time on air of a frame of a given size (ms)
 * @return The size to use, @p configured_size when it is enough
 */
uint8_t AuthenticatedMaxPacketSize(
    uint8_t configured_size, uint8_t size_cap, uint32_t guard_time_ms,
    const std::function<uint32_t(uint8_t)>& time_on_air_ms);

/**
 * @brief Time on air the Network Manager plans for itself per superframe
 *
 * One sync beacon, one routing table frame with an entry for every other
 * node (limited to 255 bytes) and one largest packet per data slot it owns.
 *
 * @param node_count Nodes of the network, the manager included
 * @param data_slots Data slots the manager owns
 * @param max_packet_size Largest packet (bytes)
 * @param time_on_air Time on air (ms) of a packet of the given size
 * @param beacon_extra Bytes a sync beacon carries beyond the plain layout
 * @param frame_overhead Bytes added to every frame (the routing table frame
 *        grows by it, a largest packet already contains it)
 * @return uint32_t Planned time on air (ms)
 */
uint32_t ComputeManagerTxTimeMs(
    uint8_t node_count, uint8_t data_slots, uint8_t max_packet_size,
    const std::function<uint32_t(uint8_t)>& time_on_air,
    size_t beacon_extra = 0, size_t frame_overhead = 0);

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
