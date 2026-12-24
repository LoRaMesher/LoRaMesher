/**
 * @file network_node_route.cpp
 * @brief Implementation of combined network node and routing information
 */

#include "network_node_route.hpp"
#include <algorithm>

namespace loramesher {
namespace types {
namespace protocols {
namespace lora_mesh {

// LinkQualityStats implementation
uint8_t NetworkNodeRoute::LinkQualityStats::CalculateQuality() const {
    if (messages_received < kMinSamplesForQuality) {
        uint8_t cap =
            remote_link_quality > 0
                ? std::min<uint8_t>(remote_link_quality, kProvisionalQuality)
                : kProvisionalQuality;
        if (messages_expected > messages_received + 1) {
            return std::min<uint8_t>(cap, ewma_quality);
        }
        return cap;
    }

    // Use sliding window PDR when ready, otherwise fall back to EWMA
    uint8_t local_quality = window.IsReady() ? window.GetPDR() : ewma_quality;

    // Bidirectional: weighted bottleneck — 70% min + 30% average.
    // Pure min() causes premature abandonment of marginal direct links
    // (death spiral: route switch → EWMA decay → inactivation →
    // false UNIDIRECTIONAL → /4 penalty → no recovery).
    if (remote_link_quality > 0) {
        uint16_t bottleneck = std::min(local_quality, remote_link_quality);
        uint16_t average =
            (static_cast<uint16_t>(local_quality) + remote_link_quality) / 2;
        return static_cast<uint8_t>((bottleneck * 7 + average * 3) / 10);
    }

    // Unidirectional link: return 1 (minimum quality) so a link we cannot
    // transmit on has maximum ETX cost (65535) and the entries loop can find
    // an indirect route via a relay. 1 instead of 0 avoids the
    // "unknown/unset" semantics of quality=0.
    if (IsUnidirectional()) {
        return 1;
    }

    return local_quality;
}

bool NetworkNodeRoute::LinkQualityStats::IsUnidirectional() const {
    return remote_link_quality == 0 && remote_absent_streak > 0 &&
           messages_expected >= kMinSamplesForQuality;
}

void NetworkNodeRoute::LinkQualityStats::RecordLocalBroadcast() {
    if (messages_received > 0 && local_broadcasts < UINT8_MAX) {
        local_broadcasts++;
    }
}

void NetworkNodeRoute::LinkQualityStats::Reset() {
    messages_expected = 0;
    messages_received = 0;
    ewma_quality = kProvisionalQuality;
    recovery_counter = 0;
    inactive_probe_count = 0;
    last_rssi = 0.0f;
    last_snr = 0.0f;
    window.Reset();
    remote_absent_streak = 0;
    local_broadcasts = 0;
    // Don't reset last_message_time or remote_link_quality
}

void NetworkNodeRoute::LinkQualityStats::ExpectMessage() {
    // Deferred decay: only apply EWMA decay if the previous expected
    // message was actually missed (consecutive_missed > 0 means no
    // ReceivedMessage() call since the last ExpectMessage())
    if (consecutive_missed > 0) {
        ewma_quality = static_cast<uint8_t>(
            (static_cast<uint16_t>(256u - ewma_alpha) * ewma_quality) / 256u);
    }
    messages_expected++;
    consecutive_missed++;
    window.Expect();
}

void NetworkNodeRoute::LinkQualityStats::ReceivedMessage(uint32_t current_time,
                                                         float rssi,
                                                         float snr) {
    // Align counters: first-ever reception happens before UpdateLinkStatistics
    // can Expect() this neighbor.
    if (messages_received == 0 && messages_expected == 0) {
        messages_expected++;
        window.Expect();
    }
    messages_received++;
    last_message_time = current_time;
    consecutive_missed = 0;
    last_rssi = rssi;
    last_snr = snr;
    // EWMA update: sample = 255 (successful reception)
    // ewma = alpha * 255 + (1 - alpha) * ewma
    ewma_quality = static_cast<uint8_t>(
        (static_cast<uint16_t>(ewma_alpha) * 255u +
         static_cast<uint16_t>(256u - ewma_alpha) * ewma_quality) /
        256u);
    window.Received();
}

void NetworkNodeRoute::LinkQualityStats::UpdateRemoteQuality(
    uint8_t quality, uint8_t absent_threshold) {
    if (quality > 0) {
        // Peer's current slice lists us as a reception. Smooth the value with
        // an asymmetric EWMA: rise slowly so a single optimistic slice cannot
        // spike the cost across a route-selection boundary (flap source); fall
        // quickly so genuine degradation still reroutes promptly.
        if (remote_link_quality == 0) {
            remote_link_quality = quality;
        } else {
            uint16_t alpha = (quality >= remote_link_quality)
                                 ? kRemoteUpAlpha
                                 : kRemoteDownAlpha;
            uint32_t blended =
                (static_cast<uint32_t>(alpha) * quality +
                 static_cast<uint32_t>(256 - alpha) * remote_link_quality) /
                256;
            remote_link_quality = static_cast<uint8_t>(blended);
        }
        remote_absent_streak = 0;
        return;
    }

    // Our entry was absent from this slice. A peer that has not yet had the
    // chance to receive enough of our tables cannot list us, so its omission
    // is not evidence.
    if (local_broadcasts < kUnidirectionalGraceBroadcasts) {
        return;
    }

    // Hold the last known value until the peer's table has had a full
    // rotation cycle (plus margin) to broadcast it; only then treat the link
    // as unidirectional/degraded.
    if (remote_absent_streak < 255) {
        remote_absent_streak++;
    }
    if (remote_absent_streak >= absent_threshold) {
        remote_link_quality = 0;
    }
}

// NetworkNodeRoute implementation
NetworkNodeRoute::NetworkNodeRoute(AddressType addr, uint32_t time)
    : last_seen(time), last_updated(time), routing_entry(addr, 0, 0, 0, 0) {}

NetworkNodeRoute::NetworkNodeRoute(AddressType addr, uint32_t time,
                                   bool is_manager, uint8_t caps, uint8_t slots)
    : last_seen(time),
      last_updated(time),
      routing_entry(addr, 0, 0, slots, caps),
      next_hop(0),
      is_network_manager(is_manager),
      is_active(true) {
    // LOG_DEBUG(
    //     "New routing entry created with address 0x%04X, "
    //     "manager %s, slots %d",
    //     addr, is_manager ? "yes" : "no", slots);
}

NetworkNodeRoute::NetworkNodeRoute(AddressType addr, uint32_t time,
                                   bool is_manager, uint8_t caps, uint8_t slots,
                                   uint8_t hops)
    : last_seen(time),
      last_updated(time),
      routing_entry(addr, hops, LinkQualityStats::kProvisionalQuality, slots,
                    caps),
      next_hop(addr),  // Simple default: next hop is the node itself
      is_network_manager(is_manager),
      is_active(true) {
    // LOG_DEBUG(
    //     "New routing entry created with address 0x%04X, "
    //     "manager %s, slots %d, hops %d",
    //     addr, is_manager ? "yes" : "no", slots, hops);
}

NetworkNodeRoute::NetworkNodeRoute(AddressType dest, AddressType next,
                                   uint8_t hops, uint8_t quality, uint32_t time)
    : last_seen(time),
      last_updated(time),
      routing_entry(dest, hops, quality, 0, 0),
      next_hop(next),
      is_active(true) {}

bool NetworkNodeRoute::IsExpired(uint32_t current_time,
                                 uint32_t timeout_ms) const {
    return (current_time - last_seen) > timeout_ms;
}

bool NetworkNodeRoute::IsDirectNeighbor() const {
    return routing_entry.hop_count == 1 && is_active;
}

bool NetworkNodeRoute::HeardDirectlyWithin(uint32_t current_time,
                                           uint32_t window_ms) const {
    return link_stats.messages_received > 0 &&
           current_time - link_stats.last_message_time <= window_ms;
}

uint16_t NetworkNodeRoute::CalculateRouteCost(uint8_t hop_count,
                                              uint8_t link_quality) {
    // ETX-inspired metric: cost = hop_count * (256 / quality), scaled by 256.
    // Approximates Expected Transmission Count path cost (RFC 6551).
    // Each hop adds at least 256 to the cost (for a perfect link),
    // naturally penalizing longer paths without a tunable weight.
    if (link_quality == 0)
        return 65535;
    return static_cast<uint16_t>(
        std::min(static_cast<uint32_t>(hop_count) * 65536u / link_quality,
                 static_cast<uint32_t>(65535)));
}

bool NetworkNodeRoute::IsBetterRouteThan(const NetworkNodeRoute& other) const {
    // Active routes always preferred
    if (is_active && !other.is_active) {
        return true;
    }
    if (!is_active && other.is_active) {
        return false;
    }

    // Compare by composite cost (lower is better)
    uint16_t this_cost =
        CalculateRouteCost(routing_entry.hop_count, routing_entry.link_quality);
    uint16_t other_cost = CalculateRouteCost(other.routing_entry.hop_count,
                                             other.routing_entry.link_quality);

    if (this_cost != other_cost) {
        return this_cost < other_cost;
    }

    // Tiebreaker: prefer fewer hops
    return routing_entry.hop_count < other.routing_entry.hop_count;
}

void NetworkNodeRoute::UpdateLastSeen(uint32_t current_time) {
    last_seen = current_time;
}

bool NetworkNodeRoute::UpdateNodeInfo(bool is_manager, uint8_t caps,
                                      uint8_t data_slots,
                                      uint32_t current_time) {
    bool changed = false;

    // Update network manager status
    if (is_network_manager != is_manager) {
        is_network_manager = is_manager;
        changed = true;
    }

    // Update capabilities (allows setting to NONE/0x00)
    if (routing_entry.capabilities != caps) {
        routing_entry.capabilities = caps;
        changed = true;
    }

    // Update allocated slots if provided
    if (data_slots != 0 && routing_entry.allocated_data_slots != data_slots) {
        routing_entry.allocated_data_slots = data_slots;
        changed = true;
    }

    // Always update last seen time
    last_seen = current_time;

    return changed;
}

bool NetworkNodeRoute::UpdateRouteInfo(AddressType new_next_hop,
                                       uint8_t new_hop_count,
                                       uint8_t new_link_quality,
                                       uint32_t current_time) {
    bool changed = false;

    if (next_hop != new_next_hop || routing_entry.hop_count != new_hop_count) {
        // Round-trip samples describe the previous path.
        path_rtt = PathRtt{};
    }

    if (next_hop != new_next_hop) {
        next_hop = new_next_hop;
        changed = true;
    }

    if (routing_entry.hop_count != new_hop_count) {
        routing_entry.hop_count = new_hop_count;
        changed = true;
    }

    // Update link quality based on parameter
    if (routing_entry.link_quality != new_link_quality) {
        routing_entry.link_quality = new_link_quality;
        changed = true;
    }

    last_seen = current_time;
    last_updated = current_time;
    is_active = true;

    return changed;
}

bool NetworkNodeRoute::UpdateFromRoutingTableEntry(
    const RoutingTableEntry& entry, AddressType next_hop_addr,
    uint32_t current_time) {
    bool changed = false;

    // Update routing information
    if (next_hop != next_hop_addr) {
        next_hop = next_hop_addr;
        changed = true;
    }

    if (routing_entry.hop_count != entry.hop_count) {
        routing_entry.hop_count = entry.hop_count;
        changed = true;
    }

    if (routing_entry.link_quality != entry.link_quality) {
        routing_entry.link_quality = entry.link_quality;
        changed = true;
    }

    if (routing_entry.allocated_data_slots != entry.allocated_data_slots) {
        routing_entry.allocated_data_slots = entry.allocated_data_slots;
        changed = true;
    }

    if (routing_entry.capabilities != entry.capabilities) {
        routing_entry.capabilities = entry.capabilities;
        changed = true;
    }

    // Update timestamps and status
    last_seen = current_time;
    last_updated = current_time;
    is_active = true;

    return changed;
}

bool NetworkNodeRoute::UpdateAllocatedSlots(uint8_t new_slots,
                                            uint32_t current_time) {
    if (routing_entry.allocated_data_slots != new_slots) {
        routing_entry.allocated_data_slots = new_slots;
        last_seen = current_time;  // Update last seen time on slots change
        return true;               // Slots changed
    }
    return false;  // No change
}

bool NetworkNodeRoute::UpdateCapabilities(uint8_t new_capabilities,
                                          uint32_t current_time) {
    if (routing_entry.capabilities != new_capabilities) {
        routing_entry.capabilities = new_capabilities;
        last_seen =
            current_time;  // Update last seen time on capabilities change
        return true;       // Capabilities changed
    }
    return false;  // No change
}

RoutingTableEntry NetworkNodeRoute::ToRoutingTableEntry() const {
    RoutingTableEntry entry = routing_entry;
    entry.control_slot_index = control_slot_index;
    entry.next_hop = next_hop;
    // Reception quality is this node's own measurement of the destination:
    // 0 until enough frames have been received directly from it.
    entry.reception_quality = 0;
    if (link_stats.messages_received >=
        LinkQualityStats::kMinSamplesForQuality) {
        entry.reception_quality = link_stats.window.IsReady()
                                      ? link_stats.window.GetPDR()
                                      : link_stats.ewma_quality;
    }
    return entry;
}

void NetworkNodeRoute::ExpectRoutingMessage() {
    link_stats.ExpectMessage();
}

void NetworkNodeRoute::ReceivedRoutingMessage(uint8_t remote_quality,
                                              uint32_t current_time, float rssi,
                                              float snr) {
    link_stats.ReceivedMessage(current_time, rssi, snr);
    link_stats.UpdateRemoteQuality(remote_quality);

    // Update link quality from EWMA statistics
    routing_entry.link_quality = link_stats.CalculateQuality();

    // Update last seen time
    last_seen = current_time;
}

uint8_t NetworkNodeRoute::GetLinkQuality() const {
    return routing_entry.link_quality;
}

uint8_t NetworkNodeRoute::GetRemoteLinkQuality() const {
    return link_stats.remote_link_quality;
}

void NetworkNodeRoute::ResetLinkStats() {
    link_stats.Reset();
}

Result NetworkNodeRoute::Serialize(utils::ByteSerializer& serializer) const {
    // Node identity and status information
    serializer.WriteUint16(routing_entry.destination);
    serializer.WriteUint32(last_seen);
    serializer.WriteUint8(is_network_manager ? 1 : 0);

    // Routing information
    serializer.WriteUint16(next_hop);
    serializer.WriteUint32(last_updated);
    serializer.WriteUint8(is_active ? 1 : 0);

    return Result::Success();
}

std::optional<NetworkNodeRoute> NetworkNodeRoute::Deserialize(
    utils::ByteDeserializer& deserializer) {

    // Read node identity and status information
    auto address = deserializer.ReadUint16();
    auto last_seen = deserializer.ReadUint32();
    auto is_manager_raw = deserializer.ReadUint8();

    // Read routing information
    auto next_hop = deserializer.ReadUint16();
    auto last_updated = deserializer.ReadUint32();
    auto is_active_raw = deserializer.ReadUint8();

    // Check if all reads were successful
    if (!address || !last_seen || !is_manager_raw || !next_hop ||
        !last_updated || !is_active_raw) {
        return std::nullopt;
    }

    // Create and populate NetworkNodeRoute
    NetworkNodeRoute node_route;

    // Set node identity and status
    node_route.routing_entry = RoutingTableEntry(*address, 0, 0, 0, 0);
    node_route.last_seen = *last_seen;
    node_route.is_network_manager = (*is_manager_raw != 0);

    // Set routing information
    node_route.next_hop = *next_hop;
    node_route.last_updated = *last_updated;
    node_route.is_active = (*is_active_raw != 0);

    return node_route;
}

bool NetworkNodeRoute::operator==(const NetworkNodeRoute& other) const {
    return routing_entry.destination == other.routing_entry.destination;
}

bool NetworkNodeRoute::operator!=(const NetworkNodeRoute& other) const {
    return !(*this == other);
}

bool NetworkNodeRoute::operator<(const NetworkNodeRoute& other) const {
    return routing_entry.destination < other.routing_entry.destination;
}

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace types
}  // namespace loramesher