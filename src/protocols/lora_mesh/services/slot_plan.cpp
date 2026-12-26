/**
 * @file slot_plan.cpp
 * @brief Implementation of the superframe band sizing
 */

#include "slot_plan.hpp"
#include "protocols/lora_mesh/services/slot_tx_budget.hpp"

#include <algorithm>
#include <cmath>

#include "security/tag_context.hpp"
#include "security/timing_proof.hpp"
#include "types/messages/base_header.hpp"
#include "types/messages/base_message.hpp"
#include "types/messages/loramesher/join_response_header.hpp"
#include "types/messages/loramesher/routing_table_entry.hpp"
#include "types/messages/loramesher/routing_table_header.hpp"
#include "types/messages/loramesher/sync_beacon_header.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {

namespace {

/// Round @p slots up and limit it to @p ceiling
SlotCount CeilToSlots(float slots, SlotCount ceiling) {
    if (!(slots > 0.0f)) {
        return 0;
    }
    return static_cast<SlotCount>(
        std::min(std::ceil(slots), static_cast<float>(ceiling)));
}

}  // namespace

SlotCount SyncBandSlots(uint8_t network_depth, uint8_t sync_slots_per_layer) {
    return static_cast<SlotCount>(
        1 + static_cast<uint32_t>(network_depth) *
                std::max<uint8_t>(sync_slots_per_layer, 1));
}

SlotPlan ComputeSlotPlan(const SlotPlanInput& input) {
    const SlotConfig& config = input.config;
    const SlotCount ceiling =
        std::min<SlotCount>(config.max_superframe_slots,
                            static_cast<SlotCount>(kMaxSuperframeSlots));
    const SlotCount floor_slots =
        std::min<SlotCount>(config.min_superframe_slots, ceiling);
    const uint32_t hop_layers = static_cast<uint32_t>(input.network_depth) + 1;

    SlotPlan plan;
    plan.control_slots = input.control_slots;

    // Every control index owns default_data_slots data slots
    plan.total_data_slots = static_cast<SlotCount>(std::min<uint32_t>(
        static_cast<uint32_t>(plan.control_slots) * config.default_data_slots,
        config.max_data_slots));

    // One sync beacon slot for the manager, and for every hop layer after
    // it as many as its forwarders need to stay apart
    plan.sync_beacon_slots =
        SyncBandSlots(input.network_depth, input.sync_slots_per_layer);
    plan.discovery_slots =
        static_cast<SlotCount>(hop_layers * config.discovery_slots_per_hop);

    plan.total_active_slots =
        static_cast<SlotCount>(plan.sync_beacon_slots + plan.control_slots +
                               plan.discovery_slots + plan.total_data_slots);

    // A node follows the superframe size the Network Manager announced. Its
    // own smallest size applies until it has heard one, and to the creator
    plan.total_superframe_slots =
        input.announced_slots != 0 ? input.announced_slots : floor_slots;

    if (input.network_creator) {
        plan.tx_time_ms = input.nm_tx_time_ms;
        const uint32_t slot_duration_ms =
            input.slot_duration_ms > 0 ? input.slot_duration_ms : 1000;

        // The duty cycle bounds the TX time only, so the superframe must be
        // long enough for the manager's transmissions to stay under it
        SlotCount duty_slots = 0;
        if (config.target_duty_cycle > 0.0f) {
            // The reserved share is not available to the frames of the
            // superframe. A reserve as large as the target leaves nothing:
            // the superframe is then as long as it may be.
            const float share_left =
                config.target_duty_cycle - input.reserved_duty_cycle;
            if (share_left > 0.0f) {
                const float required_superframe_ms =
                    static_cast<float>(plan.tx_time_ms) / share_left;
                duty_slots =
                    CeilToSlots(required_superframe_ms /
                                    static_cast<float>(slot_duration_ms),
                                ceiling);
            } else {
                duty_slots = ceiling;
            }
        }

        SlotCount sleep_floor_slots =
            std::min<SlotCount>(plan.total_active_slots, ceiling);
        if (config.min_sleep_fraction > 0.0f &&
            config.min_sleep_fraction < 1.0f) {
            sleep_floor_slots =
                CeilToSlots(static_cast<float>(plan.total_active_slots) /
                                (1.0f - config.min_sleep_fraction),
                            ceiling);
        }

        const SlotCount margin_slots = static_cast<SlotCount>(
            std::min<uint32_t>(static_cast<uint32_t>(plan.total_active_slots) +
                                   config.churn_margin_slots,
                               ceiling));

        plan.total_superframe_slots = std::max<SlotCount>(
            {duty_slots, floor_slots, sleep_floor_slots, margin_slots});
    }

    plan.total_superframe_slots =
        std::min<SlotCount>(plan.total_superframe_slots, ceiling);

    // Never shrink below the announced superframe: an incomplete local routing
    // table can compute fewer slots than the rest of the network uses
    plan.slot_count =
        std::max(plan.total_superframe_slots, input.announced_slots);
    plan.slot_count = std::min<SlotCount>(
        plan.slot_count, static_cast<SlotCount>(kMaxSuperframeSlots));

    plan.active_band_truncated = plan.total_active_slots > plan.slot_count;
    plan.sleep_slots =
        (plan.total_superframe_slots > plan.total_active_slots)
            ? static_cast<SlotCount>(plan.total_superframe_slots -
                                     plan.total_active_slots)
            : 0;

    if (input.slot_duration_ms > 0 && plan.tx_time_ms > 0 &&
        plan.total_superframe_slots > 0) {
        plan.actual_tx_duty_cycle =
            static_cast<float>(plan.tx_time_ms) /
            (static_cast<float>(plan.total_superframe_slots) *
             static_cast<float>(input.slot_duration_ms));
    }
    if (input.network_creator) {
        plan.reserved_duty_cycle = input.reserved_duty_cycle;
        plan.actual_tx_duty_cycle += input.reserved_duty_cycle;
    }

    return plan;
}

uint32_t ComputeSlotDurationMs(uint32_t max_packet_toa_ms,
                               uint32_t guard_time_ms) {
    // Covers the superframe detection latency and the task scheduling
    static constexpr uint32_t kProcessingMarginMs = 50;
    static constexpr uint32_t kRoundMs = 50;
    const uint32_t raw =
        max_packet_toa_ms + guard_time_ms + kProcessingMarginMs;
    return ((raw + kRoundMs - 1) / kRoundMs) * kRoundMs;
}

uint8_t AuthenticatedMaxPacketSize(
    uint8_t configured_size, uint8_t size_cap, uint32_t guard_time_ms,
    const std::function<uint32_t(uint8_t)>& time_on_air_ms) {
    // Sync beacon with its network time and tag, and a routing table frame
    // with one entry and its tag
    static constexpr uint8_t kBeaconSize = 36;
    static constexpr uint8_t kRoutingFrameSize = 28;
    uint8_t size = configured_size;
    while (size < size_cap &&
           (size < kBeaconSize ||
            !FitsInSlot(
                kTxStartLatencyBudgetMs, guard_time_ms,
                time_on_air_ms(kRoutingFrameSize),
                ComputeSlotDurationMs(time_on_air_ms(size), guard_time_ms)))) {
        ++size;
    }
    return size;
}

size_t RoutingFrameEntryBytes(
    uint8_t max_packet_size, size_t frame_overhead, uint32_t guard_time_ms,
    uint32_t slot_duration_ms,
    const std::function<uint32_t(uint8_t)>& time_on_air) {
    constexpr size_t header_overhead =
        BaseHeader::Size() + RoutingTableHeader::RoutingTableFieldsSize();
    if (max_packet_size <= frame_overhead + header_overhead) {
        return 0;
    }
    size_t bytes =
        std::min<size_t>(max_packet_size - frame_overhead - header_overhead,
                         BaseMessage::kMaxPayloadSize -
                             RoutingTableHeader::RoutingTableFieldsSize());
    if (slot_duration_ms == 0) {
        return bytes;
    }
    // The frame must also fit the control slot's airtime when the node gets
    // to transmit late in the slot; a frame that does not is skipped
    while (bytes > RoutingTableEntry::Size() &&
           !FitsInSlot(kTxStartLatencyBudgetMs, guard_time_ms,
                       time_on_air(static_cast<uint8_t>(
                           header_overhead + bytes + frame_overhead)),
                       slot_duration_ms)) {
        --bytes;
    }
    return bytes;
}

uint8_t LargestRoutingFrameSize(
    uint8_t node_count, uint8_t max_packet_size, size_t frame_overhead,
    uint32_t guard_time_ms, uint32_t slot_duration_ms,
    const std::function<uint32_t(uint8_t)>& time_on_air) {
    const size_t other_nodes = node_count > 0 ? node_count - 1 : 0;
    const size_t entry_bytes = std::min(
        other_nodes * RoutingTableEntry::Size(),
        RoutingFrameEntryBytes(max_packet_size, frame_overhead, guard_time_ms,
                               slot_duration_ms, time_on_air));
    return static_cast<uint8_t>(std::min<size_t>(
        BaseHeader::Size() + RoutingTableHeader::RoutingTableFieldsSize() +
            entry_bytes + frame_overhead,
        255));
}

uint32_t ComputeManagerTxTimeMs(
    uint8_t node_count, uint8_t data_slots, uint8_t max_packet_size,
    uint32_t guard_time_ms, uint32_t slot_duration_ms,
    const std::function<uint32_t(uint8_t)>& time_on_air, size_t beacon_extra,
    size_t frame_overhead) {
    const uint8_t sync_size = static_cast<uint8_t>(
        BaseHeader::Size() + SyncBeaconHeader::SyncBeaconFieldsSize() +
        beacon_extra);
    const uint8_t rt_size =
        LargestRoutingFrameSize(node_count, max_packet_size, frame_overhead,
                                guard_time_ms, slot_duration_ms, time_on_air);
    return time_on_air(sync_size) + time_on_air(rt_size) +
           data_slots * time_on_air(max_packet_size);
}

SlotPlan ComputeSlotPlanWithRenewals(SlotPlanInput input,
                                     float renewal_duty_share) {
    input.reserved_duty_cycle = renewal_duty_share *
                                static_cast<float>(kRenewalPeriodSlots) /
                                static_cast<float>(kRenewalLatePeriodSlots);
    const SlotPlan late = ComputeSlotPlan(input);
    if (renewal_duty_share <= 0.0f || !input.network_creator ||
        late.total_superframe_slots > kRenewalTurnsMaxSuperframeSlots) {
        return late;
    }
    input.reserved_duty_cycle = renewal_duty_share;
    return ComputeSlotPlan(input);
}

float RenewalDutyShare(uint8_t node_count, uint32_t slot_duration_ms,
                       const std::function<uint32_t(uint8_t)>& time_on_air) {
    if (node_count <= 1 || slot_duration_ms == 0) {
        return 0.0f;
    }
    // The last hop of a join answer, with its timing proof and its tag
    const uint8_t answer_size = static_cast<uint8_t>(
        BaseHeader::Size() + JoinResponseHeader::JoinResponseFieldsSize() +
        security::kTimingEchoSize + security::kTagSize);
    const float members = static_cast<float>(node_count - 1);
    return members * static_cast<float>(time_on_air(answer_size)) /
           (static_cast<float>(kRenewalPeriodSlots) *
            static_cast<float>(slot_duration_ms));
}

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
