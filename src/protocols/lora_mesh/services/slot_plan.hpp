/**
 * @file slot_plan.hpp
 * @brief Band sizes and length of a superframe, computed from its inputs alone
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

#include "security/timing_bound.hpp"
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
    /// Share of time on air kept for frames the manager sends at a rate
    /// that does not follow the superframe, see RenewalDutyShare()
    float reserved_duty_cycle = 0.0f;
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
    /// Slots of the slot table: the announced superframe on a node that
    /// follows one, never fewer than it on the creator
    SlotCount slot_count = 0;
    uint32_t tx_time_ms = 0;
    /// Planned share of time on air of the manager, the reserved share
    /// (SlotPlanInput::reserved_duty_cycle) included
    float actual_tx_duty_cycle = 0.0f;
    /// The reserved share the plan was made with
    float reserved_duty_cycle = 0.0f;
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
 * size as it is, also when it is below its own min_superframe_slots. No
 * result exceeds kMaxSuperframeSlots.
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
 * @brief Bytes a routing table frame has for its entries
 *
 * What the largest packet leaves after the headers and the bytes added to
 * every frame, cut down to what ends inside the slot when the node starts
 * kTxStartLatencyBudgetMs late and waits the guard time (at least one full
 * entry). The node that builds a routing table frame and the plan of the
 * manager's time on air both take the size from here.
 *
 * @param max_packet_size Largest packet (bytes)
 * @param frame_overhead Bytes added to every frame
 * @param guard_time_ms Guard time waited before a transmission (ms)
 * @param slot_duration_ms Slot duration (ms), 0 to leave the slot out
 * @param time_on_air Time on air (ms) of a packet of the given size
 * @return Bytes for entries, 0 when the headers do not fit the packet
 */
size_t RoutingFrameEntryBytes(
    uint8_t max_packet_size, size_t frame_overhead, uint32_t guard_time_ms,
    uint32_t slot_duration_ms,
    const std::function<uint32_t(uint8_t)>& time_on_air);

/**
 * @brief Largest routing table frame of a node, in bytes on the air
 *
 * The headers, the bytes added to every frame and the entries: a full
 * entry for every other node, and no more than RoutingFrameEntryBytes().
 * A frame names a destination once, in a full entry or in a shorter
 * refresh entry, so no frame of a network of @p node_count nodes is
 * larger.
 *
 * @param node_count Nodes of the network, the sender included
 */
uint8_t LargestRoutingFrameSize(
    uint8_t node_count, uint8_t max_packet_size, size_t frame_overhead,
    uint32_t guard_time_ms, uint32_t slot_duration_ms,
    const std::function<uint32_t(uint8_t)>& time_on_air);

/**
 * @brief Time on air the Network Manager plans for itself per superframe
 *
 * One sync beacon, the largest routing table frame it can send
 * (LargestRoutingFrameSize()) and one largest packet per data slot it
 * owns. Frames it sends in discovery slots are not part of this figure.
 * The answers to members that renew their timing proof come at a steady
 * rate and have their own share, RenewalDutyShare(). The answers to nodes
 * that join are not planned: a node counts what it sends and holds them
 * back when they would take it past its duty cycle limit.
 *
 * @param node_count Nodes of the network, the manager included
 * @param data_slots Data slots the manager owns
 * @param max_packet_size Largest packet (bytes)
 * @param guard_time_ms Guard time waited before a transmission (ms)
 * @param slot_duration_ms Slot duration (ms), 0 to leave the slot out
 * @param time_on_air Time on air (ms) of a packet of the given size
 * @param beacon_extra Bytes a sync beacon carries beyond the plain layout
 * @param frame_overhead Bytes added to every frame (the routing table frame
 *        grows by it, a largest packet already contains it)
 * @return uint32_t Planned time on air (ms)
 */
uint32_t ComputeManagerTxTimeMs(
    uint8_t node_count, uint8_t data_slots, uint8_t max_packet_size,
    uint32_t guard_time_ms, uint32_t slot_duration_ms,
    const std::function<uint32_t(uint8_t)>& time_on_air,
    size_t beacon_extra = 0, size_t frame_overhead = 0);

/// Shortest time between two renewals of a member that stays awake, in
/// slot times: half of the 500,000 / ppm slot times its timing budget
/// lasts (security::SuperframesPerRenewal), at the awake clock tolerance.
/// A member asks between half and three quarters of the budget.
inline constexpr uint32_t kRenewalPeriodSlots =
    250000 / security::kAwakeClockTolerancePpm;

/**
 * @brief Share of time on air the manager's renewal answers take
 *
 * In authenticated mode every member asks for a new timing proof, at most
 * once per kRenewalPeriodSlots slot times, and the node it follows answers
 * with one frame in a discovery slot. The figure takes the manager as the
 * node every member follows, which is the most it can have to answer. The
 * share is the time on air of those answers over the time in which they
 * are sent. It does not depend on the superframe length.
 *
 * A member that sleeps on a clock with a larger error renews more often.
 * That is not part of this figure.
 *
 * @param node_count Nodes of the network, the manager included
 * @param slot_duration_ms Slot duration (ms)
 * @param time_on_air Time on air (ms) of a packet of the given size
 * @return float Share of time on air, 0.01 for 1 %
 */
float RenewalDutyShare(uint8_t node_count, uint32_t slot_duration_ms,
                       const std::function<uint32_t(uint8_t)>& time_on_air);

/// Time between two renewals of a member that gets no turn, in slot
/// times: three quarters of its timing budget
inline constexpr uint32_t kRenewalLatePeriodSlots =
    375000 / security::kAwakeClockTolerancePpm;

/// Longest superframe in which members renew in turns. A round of
/// security::kRenewalTurns turns must fit twice in half of the budget
/// (security::RenewalTurnsFit). In a longer superframe every member asks
/// at three quarters of its budget, kRenewalLatePeriodSlots.
inline constexpr SlotCount kRenewalTurnsMaxSuperframeSlots =
    kRenewalPeriodSlots / (2 * security::kRenewalTurns);

/**
 * @brief ComputeSlotPlan() with a share kept for the renewal answers
 *
 * The share depends on the superframe it helps to size: members of a
 * superframe of at most kRenewalTurnsMaxSuperframeSlots slots renew from
 * half of their budget on, members of a longer one at three quarters. The
 * plan is made for the longer period first and, when its superframe is
 * short enough for turns, again for the shorter one.
 *
 * @param input As for ComputeSlotPlan(). Its reserved_duty_cycle is set
 *        here.
 * @param renewal_duty_share RenewalDutyShare() of the network, 0 without
 *        a network key
 */
SlotPlan ComputeSlotPlanWithRenewals(SlotPlanInput input,
                                     float renewal_duty_share);

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
