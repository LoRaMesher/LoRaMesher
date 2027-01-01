/**
 * @file distance_vector_routing_table.cpp
 * @brief Implementation of distance-vector routing table
 */

#include "distance_vector_routing_table.hpp"
#include <cstdio>
#include <numeric>
#include <string>

#include "protocols/lora_mesh/routing/broadcast_slice_layout.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {

DistanceVectorRoutingTable::DistanceVectorRoutingTable(AddressType node_address,
                                                       size_t max_nodes)
    : node_address_(node_address),
      max_nodes_(max_nodes),
      lookup_count_(0),
      update_count_(0),
      last_cleanup_time_(0) {

    // Reserve space for efficient vector operations
    nodes_.reserve(max_nodes_ > 0 ? max_nodes_ : 50);

    LOG_DEBUG(
        "Created distance-vector routing table for node 0x%04X (max_nodes: "
        "%zu)",
        node_address_, max_nodes_);
}

AddressType DistanceVectorRoutingTable::FindNextHop(
    AddressType destination) const {
    std::lock_guard<std::mutex> lock(table_mutex_);
    lookup_count_++;

    // Self-addressed
    if (destination == node_address_) {
        return node_address_;
    }

    // Find best active route using ETX cost (consistent with IsBetterRouteThan)
    AddressType best_next_hop = 0;
    uint16_t best_cost = UINT16_MAX;
    uint8_t best_hop_count = UINT8_MAX;

    for (const auto& node : nodes_) {
        if (node.routing_entry.destination == destination && node.is_active) {
            uint16_t cost = types::protocols::lora_mesh::NetworkNodeRoute::
                CalculateRouteCost(node.routing_entry.hop_count,
                                   node.routing_entry.link_quality);
            if (cost < best_cost ||
                (cost == best_cost &&
                 node.routing_entry.hop_count < best_hop_count)) {
                best_cost = cost;
                best_hop_count = node.routing_entry.hop_count;
                best_next_hop = node.next_hop;
            }
        }
    }

    return best_next_hop;
}

bool DistanceVectorRoutingTable::UpdateRoute(
    AddressType source, AddressType destination, uint8_t hop_count,
    uint8_t link_quality, uint8_t allocated_data_slots, uint8_t capabilities,
    uint32_t current_time) {
    std::lock_guard<std::mutex> lock(table_mutex_);
    update_count_++;

    // Get source link quality
    uint8_t source_link_quality = CalculateComprehensiveLinkQuality(source);

    if (hop_count > max_hops_) {
        return false;
    }

    const RouteAdvertisement advertisement{
        destination,
        source,
        hop_count,
        std::min(link_quality, source_link_quality),
        allocated_data_slots,
        capabilities,
        current_time,
        /*from_routing_message=*/false,
        /*first_hand=*/false};

    auto node_it = GetNode(destination);
    if (node_it != nodes_.end()) {
        bool route_changed =
            ApplyAdvertisementToKnownRoute(*node_it, advertisement);
        node_it->last_seen = current_time;
        return route_changed;
    }
    NoteHeldHops(destination, hop_count);

    // Add new node
    if (!MakeRoomForNode()) {
        LOG_WARNING("Cannot add node 0x%04X: routing table full", destination);
        return false;
    }

    NodeRoute new_node(destination, source, hop_count,
                       advertisement.link_quality, current_time);
    new_node.routing_entry.allocated_data_slots = allocated_data_slots;
    // Source becomes the next_hop, so future updates will only be accepted from this source
    new_node.routing_entry.capabilities = CapabilitiesForNewNode(advertisement);

    nodes_.push_back(new_node);

    LOG_INFO("Added node 0x%04X with route via 0x%04X, hop count %d",
             destination, source, hop_count);

    NotifyRouteUpdate(true, destination, source, hop_count);
    LogRouteEntry(nodes_.back());

    return true;
}

bool DistanceVectorRoutingTable::ApplyAdvertisementToKnownRoute(
    NodeRoute& node, const RouteAdvertisement& advertisement) {
    bool changed = false;

    const Feasibility feasibility = IsFeasible(&node, advertisement);
    const bool feasible = feasibility != Feasibility::kNo;
    const bool replaces =
        feasible && AdvertisementReplacesRoute(node, advertisement);
    if (!node.is_active && !replaces) {
        changed =
            CountAdvertisementForInactiveRoute(node, advertisement, feasible);
    } else if (replaces) {
        changed = ReplaceRoute(node, advertisement);
    }
    if (node.is_active) {
        const bool took_longer_path =
            feasibility == Feasibility::kAfterHold && changed &&
            node.next_hop == advertisement.via &&
            node.routing_entry.hop_count == advertisement.hop_count;
        if (took_longer_path) {
            RaiseHeldHops(advertisement.destination, advertisement.hop_count);
        } else {
            NoteHeldHops(advertisement.destination,
                         node.routing_entry.hop_count);
        }
    }

    // Capability propagation: update even when route cost hasn't
    // changed, so a late-arriving GATEWAY flag isn't lost
    if (node.is_active && TrustsAdvertisedCapabilities(node, advertisement)) {
        AdoptAdvertisedCapabilities(node, advertisement);
        changed = true;
    }

    return changed;
}

bool DistanceVectorRoutingTable::AdvertisementReplacesRoute(
    const NodeRoute& node, const RouteAdvertisement& advertisement) const {
    if (!node.is_active) {
        // For inactive routes: only accept if not degrading hop count.
        // IsBetterRoute has active-beats-inactive semantics so it always
        // returns true here — use hop count directly instead.
        return advertisement.hop_count <= node.routing_entry.hop_count;
    }

    const NodeRoute potential_route(
        advertisement.destination, advertisement.via, advertisement.hop_count,
        advertisement.link_quality, advertisement.timestamp);
    return IsBetterRoute(node, potential_route);
}

bool DistanceVectorRoutingTable::CountAdvertisementForInactiveRoute(
    NodeRoute& node, const RouteAdvertisement& advertisement, bool feasible) {
    // An inactive route stays inactive on the word of a neighbour whose own
    // path may run through this node
    if (!feasible) {
        return false;
    }

    // Hysteresis: require multiple consecutive receptions before re-activation
    node.link_stats.recovery_counter++;
    if (node.link_stats.recovery_counter < reactivation_threshold_) {
        return false;
    }

    // A feasible entry of a routing message replaces the stored path. For a
    // route given by the join path, check if the old next_hop is still
    // active. If not, accept the new (worse-hops) route since the old one
    // is broken.
    auto old_hop_it = GetNode(node.next_hop);
    bool old_hop_alive = old_hop_it != nodes_.end() && old_hop_it->is_active;
    const bool from_next_hop = advertisement.via == node.next_hop;
    const bool adopt_advertised_path = advertisement.from_routing_message ||
                                       (!old_hop_alive && !from_next_hop);
    if (adopt_advertised_path) {
        if (advertisement.from_routing_message) {
            LOG_DEBUG(
                "Demote 0x%04X hop=%d via 0x%04X -> hop=%d via 0x%04X "
                "(feasible)",
                advertisement.destination, node.routing_entry.hop_count,
                node.next_hop, advertisement.hop_count, advertisement.via);
        }
        node.UpdateRouteInfo(advertisement.via, advertisement.hop_count,
                             advertisement.link_quality,
                             advertisement.timestamp);
    } else {
        node.is_active = true;
    }
    node.link_stats.recovery_counter = 0;
    node.link_stats.inactive_probe_count = 0;
    NotifyRouteUpdate(true, advertisement.destination, node.next_hop,
                      node.routing_entry.hop_count);
    LogRouteEntry(node);
    return true;
}

void DistanceVectorRoutingTable::FollowManager(AddressType manager) {
    std::lock_guard<std::mutex> lock(table_mutex_);
    if (manager == followed_manager_) {
        return;
    }
    const AddressType previous = followed_manager_;
    followed_manager_ = manager;
    if (previous == 0 || previous == node_address_) {
        return;
    }

    // The manager this node stopped following is no next hop any more. The
    // routes through it end here, and so does what this node advertised of
    // them.
    for (auto& node : nodes_) {
        if (node.next_hop != previous || node.routing_entry.hop_count <= 1) {
            continue;
        }
        const AddressType destination = node.routing_entry.destination;
        feasible_.erase(
            std::remove_if(feasible_.begin(), feasible_.end(),
                           [destination](const FeasibleDistance& held) {
                               return held.address == destination;
                           }),
            feasible_.end());
        if (node.is_active) {
            node.is_active = false;
            node.link_stats.recovery_counter = 0;
            NotifyRouteUpdate(false, destination, 0, 0);
            LogRouteEntry(node);
        }
    }
}

DistanceVectorRoutingTable::Feasibility DistanceVectorRoutingTable::IsFeasible(
    const NodeRoute* node, const RouteAdvertisement& advertisement) const {
    if (!advertisement.from_routing_message || advertisement.first_hand) {
        return Feasibility::kYes;
    }
    if (node != nullptr && node->is_active &&
        node->next_hop == advertisement.via &&
        advertisement.hop_count <= node->routing_entry.hop_count) {
        return Feasibility::kYes;
    }
    for (const auto& held : feasible_) {
        if (held.address != advertisement.destination) {
            continue;
        }
        if (advertisement.hop_count <= held.hops) {
            return Feasibility::kYes;
        }
        // A longer path may run through a node whose next hop is this
        // node. Such a route is kept fresh by what this node advertises
        // and nothing else, so it has expired once this node has had no
        // route, and advertised none, for the hold time.
        const bool waited =
            held.routeless && hold_level_ms_ != 0 &&
            advertisement.timestamp - held.routeless_since >= hold_level_ms_;
        if (waited) {
            return Feasibility::kAfterHold;
        }
        if (node == nullptr || !node->is_active) {
            LogRefusedRoute(advertisement, held);
        }
        return Feasibility::kNo;
    }
    return Feasibility::kYes;
}

void DistanceVectorRoutingTable::LogRefusedRoute(
    const RouteAdvertisement& advertisement,
    const FeasibleDistance& held) const {
    if (refusal_logged_ &&
        advertisement.timestamp - last_refusal_log_ms_ < kRefusalLogPeriodMs) {
        return;
    }
    refusal_logged_ = true;
    last_refusal_log_ms_ = advertisement.timestamp;
    const uint32_t waited_ms =
        held.routeless ? advertisement.timestamp - held.routeless_since : 0;
    LOG_INFO(
        "No route to 0x%04X: %u hops offered by 0x%04X, %u held, waited "
        "%" PRIu32 " of %" PRIu32 " s",
        advertisement.destination, advertisement.hop_count, advertisement.via,
        held.hops, waited_ms / 1000, hold_level_ms_ / 1000);
}

void DistanceVectorRoutingTable::RaiseHeldHops(AddressType destination,
                                               uint8_t hop_count) {
    for (auto& held : feasible_) {
        if (held.address == destination) {
            held.hops = hop_count;
            held.routeless = false;
            return;
        }
    }
}

void DistanceVectorRoutingTable::NoteHeldHops(AddressType destination,
                                              uint8_t hop_count) {
    for (auto& held : feasible_) {
        if (held.address == destination) {
            held.hops = std::min(held.hops, hop_count);
            held.routeless = false;
            return;
        }
    }
    if (feasible_.size() >= kMaxFeasibleDistances) {
        // Make room, with a destination that has no route if there is one
        auto victim = std::find_if(
            feasible_.begin(), feasible_.end(),
            [](const FeasibleDistance& held) { return held.routeless; });
        feasible_.erase(victim != feasible_.end() ? victim : feasible_.begin());
    }
    feasible_.push_back({destination, hop_count, false, 0});
}

void DistanceVectorRoutingTable::ReleaseFeasibleDistances(
    uint32_t current_time, uint32_t route_timeout_ms) {
    const uint32_t level_ms = route_timeout_ms + route_timeout_ms / 2;
    hold_level_ms_ = level_ms;
    feasible_.erase(
        std::remove_if(feasible_.begin(), feasible_.end(),
                       [this, current_time, level_ms](FeasibleDistance& held) {
                           auto node_it = GetNode(held.address);
                           if (node_it != nodes_.end() && node_it->is_active) {
                               held.routeless = false;
                               return false;
                           }
                           if (!held.routeless) {
                               held.routeless = true;
                               held.routeless_since = current_time;
                               return false;
                           }
                           return current_time - held.routeless_since >=
                                  level_ms;
                       }),
        feasible_.end());
}

bool DistanceVectorRoutingTable::ReplaceRoute(
    NodeRoute& node, const RouteAdvertisement& advertisement) {
    bool changed = node.UpdateRouteInfo(
        advertisement.via, advertisement.hop_count, advertisement.link_quality,
        advertisement.timestamp);

    if (advertisement.allocated_data_slots !=
        node.routing_entry.allocated_data_slots) {
        node.routing_entry.allocated_data_slots =
            advertisement.allocated_data_slots;
        changed = true;
    }

    if (TrustsAdvertisedCapabilities(node, advertisement)) {
        LOG_DEBUG(
            "Updating capabilities for 0x%04X: 0x%02X → 0x%02X "
            "(via next hop 0x%04X)",
            advertisement.destination, node.routing_entry.capabilities,
            advertisement.capabilities, advertisement.via);
        AdoptAdvertisedCapabilities(node, advertisement);
        changed = true;
    }

    if (changed) {
        NotifyRouteUpdate(true, advertisement.destination, advertisement.via,
                          advertisement.hop_count);
        LogRouteEntry(node);
    }
    return changed;
}

bool DistanceVectorRoutingTable::TrustsAdvertisedCapabilities(
    const NodeRoute& node, const RouteAdvertisement& advertisement) {
    // Unknown capabilities (0x00) are learned from any source. Known ones
    // change only on the word of the next hop to the destination, and an
    // advertisement without capabilities never clears them.
    return advertisement.capabilities != 0 &&
           advertisement.capabilities != node.routing_entry.capabilities &&
           (node.routing_entry.capabilities == 0 ||
            node.next_hop == advertisement.via);
}

void DistanceVectorRoutingTable::AdoptAdvertisedCapabilities(
    NodeRoute& node, const RouteAdvertisement& advertisement) {
    node.routing_entry.capabilities = advertisement.capabilities;
    RememberCapabilities(advertisement.destination, advertisement.capabilities,
                         advertisement.hop_count);
}

uint8_t DistanceVectorRoutingTable::CapabilitiesForNewNode(
    const RouteAdvertisement& advertisement) {
    // Store capabilities only if non-zero, otherwise restore the last-known
    // value so an aged-out node does not revert to unknown.
    if (advertisement.capabilities == 0) {
        LOG_DEBUG("New node 0x%04X via 0x%04X: capabilities unknown",
                  advertisement.destination, advertisement.via);
        return RecallCapabilities(advertisement.destination);
    }

    RememberCapabilities(advertisement.destination, advertisement.capabilities,
                         advertisement.hop_count);
    LOG_DEBUG("New node 0x%04X via 0x%04X: caps=0x%02X",
              advertisement.destination, advertisement.via,
              advertisement.capabilities);
    return advertisement.capabilities;
}

bool DistanceVectorRoutingTable::AddNode(
    const types::protocols::lora_mesh::NetworkNodeRoute& node) {

    std::lock_guard<std::mutex> lock(table_mutex_);

    // Allow adding local node for network manager or when it's needed for tests
    // We do track our own node in specific cases like when we're network manager
    if (node.routing_entry.destination == node_address_) {
        LOG_DEBUG(
            "Adding local node 0x%04X to routing table (network manager: %s)",
            node_address_, node.is_network_manager ? "yes" : "no");
    }

    auto node_it = GetNode(node.routing_entry.destination);
    if (node_it != nodes_.end()) {
        // Update existing node
        *node_it = node;
        LOG_DEBUG("Updated existing node 0x%04X in routing table",
                  node.routing_entry.destination);
        return true;
    } else {
        // Add new node
        if (!MakeRoomForNode()) {
            LOG_WARNING("Cannot add node 0x%04X: routing table full",
                        node.routing_entry.destination);
            return false;
        }

        nodes_.push_back(node);
        nodes_.back().link_stats.ewma_alpha = ewma_alpha_fixed_;
        NoteHeldHops(node.routing_entry.destination,
                     node.routing_entry.hop_count);
        LOG_INFO("Added new node 0x%04X to routing table",
                 node.routing_entry.destination);
        return true;
    }
}

bool DistanceVectorRoutingTable::UpdateNode(AddressType node_address,
                                            bool is_network_manager,
                                            uint8_t allocated_data_slots,
                                            uint8_t capabilities,
                                            uint32_t current_time) {
    std::lock_guard<std::mutex> lock(table_mutex_);

    // Don't add self-entries via this method
    if (node_address == node_address_) {
        return false;
    }

    auto node_it = GetNode(node_address);
    if (node_it != nodes_.end()) {
        // Update existing node
        bool changed =
            node_it->UpdateNodeInfo(is_network_manager, capabilities,
                                    allocated_data_slots, current_time);

        LOG_DEBUG("Updated node 0x%04X in routing table (caps=0x%02X)",
                  node_address, capabilities);
        return changed;
    } else {
        // Add new node if it doesn't exist
        if (!MakeRoomForNode()) {
            LOG_WARNING("Cannot add node 0x%04X: routing table full",
                        node_address);
            return false;
        }

        // Create new node with NetworkNodeRoute
        types::protocols::lora_mesh::NetworkNodeRoute new_node(
            node_address, current_time, is_network_manager, capabilities,
            allocated_data_slots);

        // For new nodes, assume they're direct neighbors initially
        new_node.next_hop = node_address;
        new_node.routing_entry.hop_count = 1;
        new_node.is_active = true;

        nodes_.push_back(new_node);
        NoteHeldHops(node_address, 1);
        LOG_INFO("Added new node 0x%04X to routing table", node_address);
        return true;
    }
}

bool DistanceVectorRoutingTable::RemoveNode(AddressType address) {
    std::lock_guard<std::mutex> lock(table_mutex_);

    auto node_it = GetNode(address);
    if (node_it != nodes_.end()) {
        LOG_INFO("Removing node 0x%04X from routing table", address);

        // Notify of route removal
        NotifyRouteUpdate(false, address, 0, 0);

        nodes_.erase(node_it);
        return true;
    }

    return false;
}

bool DistanceVectorRoutingTable::RefreshRoute(AddressType destination,
                                              uint32_t current_time) {
    std::lock_guard<std::mutex> lock(table_mutex_);

    auto node_it = GetNode(destination);
    if (node_it == nodes_.end() || !node_it->is_active) {
        return false;
    }
    node_it->last_seen = current_time;
    return true;
}

size_t DistanceVectorRoutingTable::RemoveInactiveNodes(
    uint32_t current_time, uint32_t route_timeout_ms,
    uint32_t node_timeout_ms) {
    std::lock_guard<std::mutex> lock(table_mutex_);

    size_t initial_size = nodes_.size();
    bool topology_changed = false;

    // First, mark routes as inactive if they've timed out. A direct
    // neighbour that times out takes the multi-hop routes through it along.
    for (auto& node : nodes_) {
        if (node.IsExpired(current_time, route_timeout_ms) && node.is_active) {
            node.is_active = false;

            // Notify of route removal
            NotifyRouteUpdate(false, node.routing_entry.destination, 0, 0);
            LogRouteEntry(node);
            topology_changed = true;

            if (node.routing_entry.hop_count != 1) {
                continue;
            }
            AddressType lost_hop = node.routing_entry.destination;
            for (auto& other : nodes_) {
                if (other.next_hop == lost_hop && other.is_active &&
                    other.routing_entry.hop_count > 1) {
                    other.is_active = false;
                    other.link_stats.recovery_counter = 0;
                    NotifyRouteUpdate(false, other.routing_entry.destination, 0,
                                      0);
                    LogRouteEntry(other);
                }
            }
        }
    }

    // Remove nodes that have been inactive for too long
    auto new_end = std::remove_if(
        nodes_.begin(), nodes_.end(),
        [current_time, node_timeout_ms](
            const types::protocols::lora_mesh::NetworkNodeRoute& node) {
            return node.IsExpired(current_time, node_timeout_ms);
        });

    size_t nodes_to_remove = std::distance(new_end, nodes_.end());

    if (nodes_to_remove > 0) {
        nodes_.erase(new_end, nodes_.end());
        topology_changed = true;
        LOG_INFO("Removed %zu inactive nodes from routing table",
                 nodes_to_remove);
    }

    if (topology_changed) {
        last_cleanup_time_ = current_time;
    }

    const size_t removed = initial_size - nodes_.size();
    ReleaseFeasibleDistances(current_time, route_timeout_ms);
    return removed;
}

bool DistanceVectorRoutingTable::IsNodePresent(AddressType address) const {
    std::lock_guard<std::mutex> lock(table_mutex_);
    return GetNode(address) != nodes_.end();
}

std::optional<types::protocols::lora_mesh::NetworkNodeRoute>
DistanceVectorRoutingTable::FindNode(AddressType node_address) const {
    std::lock_guard<std::mutex> lock(table_mutex_);
    auto it = GetNode(node_address);
    if (it == nodes_.end()) {
        return std::nullopt;
    }
    return *it;
}

void DistanceVectorRoutingTable::ForEachNode(const NodeVisitor& visitor) const {
    std::lock_guard<std::mutex> lock(table_mutex_);
    for (const auto& node : nodes_) {
        visitor(node);
    }
}

std::vector<types::protocols::lora_mesh::NetworkNodeRoute>
DistanceVectorRoutingTable::GetNodesCopy() const {
    std::lock_guard<std::mutex> lock(table_mutex_);
    return nodes_;
}

void DistanceVectorRoutingTable::CopyNodesInto(
    std::vector<types::protocols::lora_mesh::NetworkNodeRoute>& out) const {
    std::lock_guard<std::mutex> lock(table_mutex_);
    // Room for a full table from the first copy on, so that a later copy of
    // a larger table reuses it
    out.reserve(nodes_.capacity());
    out.assign(nodes_.begin(), nodes_.end());
}

size_t DistanceVectorRoutingTable::GetSize() const {
    std::lock_guard<std::mutex> lock(table_mutex_);
    return nodes_.size();
}

std::vector<RoutingTableEntry> DistanceVectorRoutingTable::GetRoutingEntries(
    AddressType exclude_address) const {

    std::lock_guard<std::mutex> lock(table_mutex_);

    std::vector<RoutingTableEntry> entries;
    entries.reserve(nodes_.size());

    for (const auto& node : nodes_) {
        // Exclude self-entries AND the specified exclude_address
        if (node.is_active &&
            node.routing_entry.destination != exclude_address &&
            node.routing_entry.destination != node_address_) {
            entries.push_back(node.ToRoutingTableEntry());
        }
    }

    return entries;
}

std::vector<RoutingTableEntry>
DistanceVectorRoutingTable::GetNextBroadcastSlice(AddressType exclude_address,
                                                  size_t max_entries) {
    std::vector<RoutingTableEntry> slice;
    FillNextBroadcastSlice(exclude_address, max_entries, slice);
    return slice;
}

void DistanceVectorRoutingTable::FillNextBroadcastSlice(
    AddressType exclude_address, size_t max_entries,
    std::vector<RoutingTableEntry>& slice) {
    std::lock_guard<std::mutex> lock(table_mutex_);
    pending_advertisements_.clear();
    FillSliceLocked(exclude_address, max_entries, slice);
}

bool DistanceVectorRoutingTable::CanSendAsRefresh(
    const NodeRoute& node, const RoutingTableEntry& entry) {
    if (!node.advertised_in_full || !node.has_sequence ||
        node.refresh_streak >= kRefreshEntriesPerFullEntry) {
        return false;
    }
    const RoutingTableEntry& sent = node.advertised_entry;
    const auto close = [](uint8_t a, uint8_t b) {
        return (a > b ? a - b : b - a) <= kRefreshQualityTolerance;
    };
    return sent.next_hop == entry.next_hop &&
           sent.allocated_data_slots == entry.allocated_data_slots &&
           sent.capabilities == entry.capabilities &&
           sent.control_slot_index == entry.control_slot_index &&
           close(sent.link_quality, entry.link_quality) &&
           (sent.reception_quality == 0) == (entry.reception_quality == 0) &&
           close(sent.reception_quality, entry.reception_quality);
}

IRoutingTable::BroadcastFrame DistanceVectorRoutingTable::GetNextBroadcastFrame(
    AddressType exclude_address, size_t max_entries, size_t entry_bytes) {
    BroadcastFrame frame;
    FillNextBroadcastFrame(exclude_address, max_entries, entry_bytes, frame);
    return frame;
}

void DistanceVectorRoutingTable::FillNextBroadcastFrame(
    AddressType exclude_address, size_t max_entries, size_t entry_bytes,
    BroadcastFrame& frame) {
    std::lock_guard<std::mutex> lock(table_mutex_);
    pending_advertisements_.clear();
    frame.entries.clear();
    frame.refresh.clear();

    // The slice, and in slice_normal_scratch_ the normal rotation it was
    // taken from
    std::vector<RoutingTableEntry>& slice = frame_slice_scratch_;
    FillSliceLocked(exclude_address, max_entries, slice);
    if (max_entries == 0) {
        return;
    }
    const std::vector<RoutingTableEntry>& normal = slice_normal_scratch_;

    size_t bytes_left = entry_bytes;
    // Puts one destination in the frame, as a refresh entry when it can go
    // as one. False when the frame has no room for it.
    const auto add = [&](const RoutingTableEntry& entry) {
        const auto node = GetNode(entry.destination);
        const bool as_refresh =
            node != nodes_.end() && CanSendAsRefresh(*node, entry);
        const size_t size = as_refresh ? RoutingRefreshEntry::Size()
                                       : RoutingTableEntry::Size();
        if (size > bytes_left) {
            return false;
        }
        bytes_left -= size;
        if (as_refresh) {
            RoutingRefreshEntry refresh;
            refresh.destination = entry.destination;
            refresh.sequence = entry.sequence;
            refresh.hop_count = entry.hop_count;
            frame.refresh.push_back(refresh);
        } else {
            frame.entries.push_back(entry);
        }
        pending_advertisements_.push_back({entry, !as_refresh});
        return true;
    };

    for (const auto& entry : slice) {
        if (!add(entry)) {
            break;
        }
    }

    // The bytes that refresh entries saved carry the destinations that
    // follow in the normal rotation
    const auto in_frame = [this](AddressType destination) {
        return std::any_of(pending_advertisements_.begin(),
                           pending_advertisements_.end(),
                           [destination](const PendingAdvertisement& sent) {
                               return sent.entry.destination == destination;
                           });
    };
    size_t next = pending_broadcast_cursor_.normal;
    for (size_t tried = 0; tried < normal.size(); ++tried) {
        if (next >= normal.size()) {
            next = 0;
        }
        if (in_frame(normal[next].destination) || !add(normal[next])) {
            break;
        }
        ++next;
    }
    if (!normal.empty()) {
        pending_broadcast_cursor_.normal = next >= normal.size() ? 0 : next;
    }

    // Bytes that carry no further destination turn refresh entries back
    // into full ones, the destination whose full entry is oldest first. A
    // table that fits a frame in full is sent in full, as a neighbour can
    // only move a route to this node on a full entry.
    constexpr size_t kUpgradeBytes =
        RoutingTableEntry::Size() - RoutingRefreshEntry::Size();
    while (bytes_left >= kUpgradeBytes && !frame.refresh.empty()) {
        PendingAdvertisement* oldest = nullptr;
        uint8_t oldest_streak = 0;
        for (auto& sent : pending_advertisements_) {
            if (sent.full) {
                continue;
            }
            const auto node = GetNode(sent.entry.destination);
            const uint8_t streak =
                node != nodes_.end() ? node->refresh_streak : 0;
            if (oldest == nullptr || streak > oldest_streak) {
                oldest = &sent;
                oldest_streak = streak;
            }
        }
        if (oldest == nullptr) {
            break;
        }
        const AddressType destination = oldest->entry.destination;
        frame.refresh.erase(
            std::remove_if(frame.refresh.begin(), frame.refresh.end(),
                           [destination](const RoutingRefreshEntry& entry) {
                               return entry.destination == destination;
                           }),
            frame.refresh.end());
        frame.entries.push_back(oldest->entry);
        oldest->full = true;
        bytes_left -= kUpgradeBytes;
    }
}

void DistanceVectorRoutingTable::FillSliceLocked(
    AddressType exclude_address, size_t max_entries,
    std::vector<RoutingTableEntry>& slice) {
    slice.clear();
    slice_normal_scratch_.clear();

    // Partition advertisable routes into capability-bearing ("priority") and
    // normal sets, preserving table order. Priority entries take up to half
    // of every broadcast, so capability information travels ahead of the
    // rest of the table; normal entries rotate through the remaining
    // per-slice budget.
    std::vector<RoutingTableEntry>& priority = slice_priority_scratch_;
    std::vector<RoutingTableEntry>& normal = slice_normal_scratch_;
    priority.clear();
    normal.clear();
    priority.reserve(nodes_.capacity());
    normal.reserve(nodes_.capacity());
    for (const auto& node : nodes_) {
        if (!node.is_active ||
            node.routing_entry.destination == exclude_address ||
            node.routing_entry.destination == node_address_) {
            continue;
        }
        if (node.routing_entry.capabilities != 0) {
            priority.push_back(node.ToRoutingTableEntry());
        } else {
            normal.push_back(node.ToRoutingTableEntry());
        }
    }

    if ((priority.empty() && normal.empty()) || max_entries == 0) {
        broadcast_cursor_ = {};
        pending_broadcast_cursor_ = {};
        return;
    }
    BroadcastCursor cursor = broadcast_cursor_;

    // A budget of one entry cannot hold a priority entry next to the normal
    // rotation, so both sets share a single rotation.
    if (max_entries == 1 && !priority.empty() && !normal.empty()) {
        normal.insert(normal.begin(), priority.begin(), priority.end());
        priority.clear();
    }

    // Priority entries share the slice with the normal rotation, see
    // CapabilityPlacesPerSlice().
    const size_t priority_budget =
        CapabilityPlacesPerSlice(priority.size(), normal.size(), max_entries);

    slice.reserve(max_entries);

    // Emit priority entries, rotating only when they exceed the per-slice budget.
    if (priority_budget > 0) {
        if (priority.size() <= priority_budget) {
            slice.insert(slice.end(), priority.begin(), priority.end());
            cursor.priority = 0;
        } else {
            if (cursor.priority >= priority.size()) {
                cursor.priority = 0;
            }
            for (size_t i = 0; i < priority_budget; ++i) {
                slice.push_back(
                    priority[(cursor.priority + i) % priority.size()]);
            }
            cursor.priority =
                (cursor.priority + priority_budget) % priority.size();
        }
    }

    // Fill the remaining budget from the rotating normal window.
    const size_t normal_budget = max_entries - slice.size();
    if (!normal.empty() && normal_budget > 0) {
        if (cursor.normal >= normal.size()) {
            cursor.normal = 0;
        }
        const size_t start = cursor.normal;
        const size_t end = std::min(start + normal_budget, normal.size());
        slice.insert(slice.end(), normal.begin() + start, normal.begin() + end);
        cursor.normal = (end >= normal.size()) ? 0 : end;
    }

    pending_broadcast_cursor_ = cursor;
}

uint8_t DistanceVectorRoutingTable::GetLinkQuality(
    AddressType node_address) const {
    std::lock_guard<std::mutex> lock(table_mutex_);

    auto node_it = GetNode(node_address);
    if (node_it != nodes_.end()) {
        return node_it->GetLinkQuality();
    }
    return 0;
}

uint8_t DistanceVectorRoutingTable::GetDirectLinkQuality(
    AddressType node_address) const {
    std::lock_guard<std::mutex> lock(table_mutex_);

    auto node_it = GetNode(node_address);
    if (node_it != nodes_.end() && node_it->link_stats.messages_received > 0) {
        // Return at least 1 when we have measured data, reserving 0 for
        // "truly unknown node". This prevents callers from treating a
        // measured-but-terrible link as "no data available".
        return std::max(static_cast<uint8_t>(1),
                        node_it->link_stats.CalculateQuality());
    }
    return 0;
}

bool DistanceVectorRoutingTable::HasUnidirectionalRisk(
    AddressType node_address) const {
    std::lock_guard<std::mutex> lock(table_mutex_);
    for (const auto& node : nodes_) {
        if (node.routing_entry.destination == node_address &&
            node.routing_entry.hop_count == 1 && node.is_active) {
            return node.link_stats.messages_received >= 2 &&
                   node.link_stats.remote_link_quality == 0;
        }
    }
    return false;
}

void DistanceVectorRoutingTable::DegradeRouteQuality(AddressType destination,
                                                     uint8_t quality) {
    std::lock_guard<std::mutex> lock(table_mutex_);
    auto node_it = GetNode(destination);
    if (node_it != nodes_.end() &&
        node_it->routing_entry.link_quality > quality) {
        node_it->routing_entry.link_quality = quality;
    }
}

void DistanceVectorRoutingTable::SetRouteUpdateCallback(
    RouteUpdateCallback callback) {
    std::lock_guard<std::mutex> lock(table_mutex_);
    route_callback_ = callback;
}

void DistanceVectorRoutingTable::SetMaxHops(uint8_t max_hops) {
    std::lock_guard<std::mutex> lock(table_mutex_);
    max_hops_ = max_hops;
}

void DistanceVectorRoutingTable::SetNetworkManagerFlag(
    AddressType manager_address, uint32_t current_time) {
    std::lock_guard<std::mutex> lock(table_mutex_);
    for (auto& node : nodes_) {
        const AddressType address = node.routing_entry.destination;
        if (address == node_address_) {
            continue;
        }
        node.UpdateNodeInfo(address == manager_address,
                            node.routing_entry.capabilities,
                            node.GetAllocatedDataSlots(), current_time);
        LOG_DEBUG("Updated node 0x%04X in routing table (caps=0x%02X)", address,
                  node.routing_entry.capabilities);
    }
}

void DistanceVectorRoutingTable::ReserveWorkingMemory() {
    std::lock_guard<std::mutex> lock(table_mutex_);
    slice_priority_scratch_.reserve(nodes_.capacity());
    slice_normal_scratch_.reserve(nodes_.capacity());
    frame_slice_scratch_.reserve(nodes_.capacity());
    pending_advertisements_.reserve(nodes_.capacity());
    feasible_.reserve(kMaxFeasibleDistances);
}

void DistanceVectorRoutingTable::SetMaxNodes(size_t max_nodes) {
    std::lock_guard<std::mutex> lock(table_mutex_);
    max_nodes_ = max_nodes;
    if (max_nodes_ > 0) {
        nodes_.reserve(max_nodes_);
    }

    // If we now exceed the limit, remove oldest nodes
    while (max_nodes_ > 0 && nodes_.size() > max_nodes_) {
        if (!RemoveOldestNode()) {
            break;  // Safety break if we can't remove any more nodes
        }
    }
}

std::optional<types::protocols::lora_mesh::PathRtt>
DistanceVectorRoutingTable::GetPathRtt(AddressType destination) const {
    std::lock_guard<std::mutex> lock(table_mutex_);
    auto it = GetNode(destination);
    if (it == nodes_.end()) {
        return std::nullopt;
    }
    return it->path_rtt;
}

bool DistanceVectorRoutingTable::SetPathRtt(
    AddressType destination, const types::protocols::lora_mesh::PathRtt& rtt) {
    std::lock_guard<std::mutex> lock(table_mutex_);
    auto it = GetNode(destination);
    if (it == nodes_.end()) {
        return false;
    }
    it->path_rtt = rtt;
    return true;
}

bool DistanceVectorRoutingTable::SetControlSlotIndex(
    AddressType node_address, uint8_t control_slot_index) {
    std::lock_guard<std::mutex> lock(table_mutex_);
    // Reject out-of-range indices (0xFF is the valid "unassigned" sentinel) so a
    // corrupted value can never inflate the control band of the TDMA schedule.
    if (control_slot_index != 0xFF && max_nodes_ > 0 &&
        control_slot_index >= max_nodes_) {
        return false;
    }
    auto it = GetNode(node_address);
    if (it == nodes_.end() || it->control_slot_index == control_slot_index) {
        return false;
    }
    it->control_slot_index = control_slot_index;
    return true;
}

void DistanceVectorRoutingTable::Clear() {
    std::lock_guard<std::mutex> lock(table_mutex_);

    // Notify of all route removals
    for (const auto& node : nodes_) {
        NotifyRouteUpdate(false, node.routing_entry.destination, 0, 0);
    }

    nodes_.clear();
    feasible_.clear();
    remembered_capabilities_.fill(RememberedCapability{});
    lookup_count_ = 0;
    update_count_ = 0;
    last_cleanup_time_ = 0;
    broadcast_cursor_ = {};
    pending_broadcast_cursor_ = {};

    LOG_INFO("Cleared routing table for node 0x%04X", node_address_);
}

std::string DistanceVectorRoutingTable::GetStatistics() const {
    std::lock_guard<std::mutex> lock(table_mutex_);

    size_t active_routes = 0;
    for (const auto& node : nodes_) {
        if (node.is_active)
            active_routes++;
    }

    // 89 bytes of literal text, one 32-bit value in hex (<= 8 chars) and four 32-bit decimal
    // counts (<= 10 chars each) come to at most 147 characters plus the terminator, so this
    // cannot truncate. Widened to unsigned long so the format specifiers hold on any target.
    char buf[192];
    snprintf(buf, sizeof(buf),
             "Routing Table Statistics (Node 0x%lx):\n"
             "  Nodes: %lu/%lu\n"
             "  Lookups: %lu\n"
             "  Updates: %lu\n"
             "  Active routes: %lu\n",
             static_cast<unsigned long>(node_address_),
             static_cast<unsigned long>(nodes_.size()),
             static_cast<unsigned long>(max_nodes_),
             static_cast<unsigned long>(lookup_count_),
             static_cast<unsigned long>(update_count_),
             static_cast<unsigned long>(active_routes));

    return std::string(buf);
}

void DistanceVectorRoutingTable::SetLinkQualityParams(
    uint8_t ewma_alpha_fixed, uint8_t inactivation_threshold,
    uint8_t reactivation_threshold) {
    std::lock_guard<std::mutex> lock(table_mutex_);
    ewma_alpha_fixed_ = ewma_alpha_fixed;
    inactivation_threshold_ = inactivation_threshold;
    reactivation_threshold_ = reactivation_threshold;

    // Propagate alpha to all existing nodes
    for (auto& node : nodes_) {
        node.link_stats.ewma_alpha = ewma_alpha_fixed;
    }
}

void DistanceVectorRoutingTable::UpdateLinkStatistics() {
    std::lock_guard<std::mutex> lock(table_mutex_);

    for (auto& node : nodes_) {
        // Determine if this is an inactivated direct neighbor still being
        // probed for recovery
        bool is_probing =
            !node.is_active && node.routing_entry.hop_count == 1 &&
            node.link_stats.inactive_probe_count > 0 &&
            node.link_stats.inactive_probe_count < kMaxInactiveProbes;

        if (node.routing_entry.hop_count == 1 &&
            (node.is_active || is_probing)) {
            // Step 1: Read EWMA quality (updated by ReceivedMessage/ExpectMessage)
            constexpr uint32_t kMinExpectedForDegradation = 5;
            if (node.link_stats.messages_expected >=
                    kMinExpectedForDegradation &&
                node.link_stats.messages_received >=
                    kMinMessagesBeforeInvalidation) {
                uint8_t old_quality = node.routing_entry.link_quality;
                node.routing_entry.link_quality =
                    node.link_stats.CalculateQuality();
                if (node.routing_entry.link_quality != old_quality) {
                    LOG_DEBUG(
                        "LinkStats 0x%04X: quality %d -> %d "
                        "(ewma=%d remote=%d exp=%" PRIu32 " recv=%" PRIu32
                        " missed=%d%s)",
                        node.routing_entry.destination, old_quality,
                        node.routing_entry.link_quality,
                        node.link_stats.ewma_quality,
                        node.link_stats.remote_link_quality,
                        node.link_stats.messages_expected,
                        node.link_stats.messages_received,
                        node.link_stats.consecutive_missed,
                        is_probing ? " PROBING" : "");
                }
                LogRouteEntry(node);

                // Re-activate probing neighbor if quality recovered
                if (is_probing && node.routing_entry.link_quality >=
                                      kReactivationQualityThreshold) {
                    node.is_active = true;
                    node.link_stats.recovery_counter = 0;
                    node.link_stats.inactive_probe_count = 0;
                    NotifyRouteUpdate(true, node.routing_entry.destination,
                                      node.routing_entry.destination, 1);
                    LogRouteEntry(node);
                    LOG_DEBUG(
                        "Re-activated probing neighbor 0x%04X (quality=%d)",
                        node.routing_entry.destination,
                        node.routing_entry.link_quality);
                }

                // Cascade: cap multi-hop routes through this neighbor
                if (node.is_active) {
                    AddressType via = node.routing_entry.destination;
                    for (auto& other : nodes_) {
                        if (other.next_hop == via && other.is_active &&
                            other.routing_entry.hop_count > 1) {
                            if (other.routing_entry.link_quality >
                                node.routing_entry.link_quality) {
                                other.routing_entry.link_quality =
                                    node.routing_entry.link_quality;
                                LogRouteEntry(other);
                            }
                        }
                    }
                }
            }

            // Step 2: Hard invalidation — only for active nodes
            if (node.is_active &&
                node.link_stats.consecutive_missed >= inactivation_threshold_) {
                node.is_active = false;
                node.link_stats.recovery_counter = 0;
                NotifyRouteUpdate(false, node.routing_entry.destination, 0, 0);
                LogRouteEntry(node);

                AddressType lost_hop = node.routing_entry.destination;
                for (auto& other : nodes_) {
                    if (other.next_hop == lost_hop && other.is_active &&
                        other.routing_entry.hop_count > 1) {
                        other.is_active = false;
                        other.link_stats.recovery_counter = 0;
                        NotifyRouteUpdate(
                            false, other.routing_entry.destination, 0, 0);
                        LogRouteEntry(other);
                    }
                }
            }
        }

        // Step 3: Track expected messages for direct neighbors AND for
        // nodes we've received from.
        if (node.routing_entry.hop_count == 1) {
            if (node.is_active) {
                node.link_stats.inactive_probe_count = 0;
                node.ExpectRoutingMessage();
            } else if (node.link_stats.inactive_probe_count <
                       kMaxInactiveProbes) {
                node.link_stats.inactive_probe_count++;
                node.ExpectRoutingMessage();
            }
        } else if (node.is_active && node.link_stats.messages_received > 0) {
            node.ExpectRoutingMessage();
        }
    }
}

void DistanceVectorRoutingTable::NotifyLocalRoutingBroadcast() {
    std::lock_guard<std::mutex> lock(table_mutex_);
    broadcast_cursor_ = pending_broadcast_cursor_;
    for (auto& node : nodes_) {
        node.link_stats.RecordLocalBroadcast();
    }
    for (const auto& sent : pending_advertisements_) {
        auto node = GetNode(sent.entry.destination);
        if (node == nodes_.end()) {
            continue;
        }
        if (sent.full) {
            node->advertised_entry = sent.entry;
            node->advertised_in_full = true;
            node->refresh_streak = 0;
        } else {
            node->refresh_streak++;
        }
    }
    pending_advertisements_.clear();
}

bool DistanceVectorRoutingTable::ProcessRoutingTableMessage(
    AddressType source_address, std::span<const RoutingTableEntry> entries,
    uint32_t reception_timestamp, uint8_t local_link_quality, uint8_t max_hops,
    uint8_t source_capabilities, uint8_t source_allocated_data_slots,
    float rssi, float snr, uint8_t remote_absent_threshold,
    std::span<const RoutingRefreshEntry> refresh, int source_sequence,
    std::span<utils::RouteVerdict> verdicts) {
    std::lock_guard<std::mutex> lock(table_mutex_);
    update_count_++;

    std::fill(verdicts.begin(), verdicts.end(),
              utils::RouteVerdict::kNotEvaluated);

    const bool listed_by_refresh =
        std::any_of(refresh.begin(), refresh.end(),
                    [this](const RoutingRefreshEntry& entry) {
                        return entry.destination == node_address_;
                    });
    const SourceReport report{source_address,
                              reception_timestamp,
                              local_link_quality,
                              source_capabilities,
                              source_allocated_data_slots,
                              rssi,
                              snr,
                              remote_absent_threshold,
                              listed_by_refresh,
                              source_sequence};
    const bool sequenced = source_sequence != kNoSourceSequence;

    bool routing_changed = false;

    // First, handle the source node as a direct neighbor. The pointer stays
    // valid until the table grows or shrinks, so it is not used once the
    // advertised entries are processed.
    NodeRoute* source_node = nullptr;
    auto source_node_it = GetNode(source_address);
    if (source_node_it != nodes_.end()) {
        source_node = &*source_node_it;
        routing_changed = UpdateSourceNeighbor(*source_node, report);
    } else if (AddSourceNeighbor(report)) {
        source_node = &nodes_.back();
        if (sequenced) {
            source_node->routing_entry.sequence =
                static_cast<uint8_t>(source_sequence);
            source_node->has_sequence = true;
        }
        routing_changed = true;
    }

    // Get source node's current link quality for route calculations
    const uint8_t source_link_quality = source_node != nullptr
                                            ? MeasuredLinkQuality(*source_node)
                                            : kUnknownNodeLinkQuality;

    if (CapRouteQualityThroughNeighbor(source_address, source_link_quality)) {
        routing_changed = true;
    }
    if (source_node != nullptr && IsDirectRoute(*source_node)) {
        NoteHeldHops(source_address, 1);
    }

    // Advertised routes are usable only through a source that is an active
    // direct neighbour.
    if (source_node == nullptr || !IsDirectRoute(*source_node)) {
        LOG_DEBUG(
            "Ignoring %zu advertised routes from 0x%04X: not an active direct "
            "neighbour",
            entries.size(), source_address);
        return routing_changed;
    }

    // Process each routing entry from the message
    // The verdicts of the refresh entries follow those of the full entries
    for (size_t i = 0; i < entries.size() + refresh.size(); ++i) {
        utils::RouteVerdict verdict = utils::RouteVerdict::kNotEvaluated;
        const bool entry_changed =
            i < entries.size()
                ? ApplyAdvertisedEntry(entries[i], source_address,
                                       source_link_quality, max_hops,
                                       reception_timestamp, sequenced, verdict)
                : ApplyRefreshEntry(refresh[i - entries.size()], source_address,
                                    source_link_quality, max_hops,
                                    reception_timestamp, verdict);
        if (entry_changed) {
            routing_changed = true;
        }
        if (i < verdicts.size()) {
            verdicts[i] = verdict;
        }
    }

    return routing_changed;
}

bool DistanceVectorRoutingTable::UpdateSourceNeighbor(
    NodeRoute& source, const SourceReport& report) {
    const uint8_t direct_quality = RecordSourceReception(source, report);

    bool changed = UpdateSourceAttributes(source, report);

    if (UpdateRouteToSource(source, direct_quality)) {
        changed = true;
    }

    // Re-activate if was inactive (hearing from node = proof of liveness)
    if (!source.is_active) {
        source.is_active = true;
        source.link_stats.recovery_counter = 0;
        source.link_stats.inactive_probe_count = 0;
        changed = true;
    }

    // The frame itself gives the sequence of its sender
    if (report.sequence != kNoSourceSequence) {
        source.routing_entry.sequence = static_cast<uint8_t>(report.sequence);
        source.has_sequence = true;
        source.sequence_repeats = 0;
    }

    return changed;
}

uint8_t DistanceVectorRoutingTable::RecordSourceReception(
    NodeRoute& source, const SourceReport& report) {
    // Update direct link statistics (always tracks the physical link)
    source.link_stats.ReceivedMessage(report.timestamp, report.rssi,
                                      report.snr);
    // A refresh entry for this node stands for the reception quality the
    // sender last reported in full
    const uint8_t reported_quality =
        report.local_link_quality == 0 && report.listed_by_refresh
            ? source.link_stats.remote_link_quality
            : report.local_link_quality;
    source.link_stats.UpdateRemoteQuality(reported_quality,
                                          report.remote_absent_threshold);
    source.last_seen = report.timestamp;
    const uint8_t direct_quality = source.link_stats.CalculateQuality();

    LOG_DEBUG(
        "Source 0x%04X: remote_quality=%d ewma=%d link_quality=%d "
        "expected=%" PRIu32 " received=%" PRIu32 "%s%s",
        report.address, report.local_link_quality,
        source.link_stats.ewma_quality, direct_quality,
        source.link_stats.messages_expected,
        source.link_stats.messages_received,
        source.link_stats.IsUnidirectional() ? " [UNIDIRECTIONAL]" : "",
        (source.link_stats.messages_received <
         NodeRoute::LinkQualityStats::kMinSamplesForQuality)
            ? " [PROVISIONAL]"
            : "");

    return direct_quality;
}

bool DistanceVectorRoutingTable::UpdateSourceAttributes(
    NodeRoute& source, const SourceReport& report) {
    bool changed = false;

    // Always update capabilities for direct neighbor (source of the message)
    if (source.routing_entry.capabilities != report.capabilities) {
        source.routing_entry.capabilities = report.capabilities;
        RememberCapabilities(report.address, report.capabilities, 1);
        changed = true;
        LOG_DEBUG("Updated capabilities for direct neighbor 0x%04X: 0x%02X",
                  report.address, report.capabilities);
    }

    // Update allocated data slots for source node
    if (source.routing_entry.allocated_data_slots !=
        report.allocated_data_slots) {
        source.routing_entry.allocated_data_slots = report.allocated_data_slots;
        changed = true;
        LOG_DEBUG("Updated allocated data slots for direct neighbor 0x%04X: %d",
                  report.address, report.allocated_data_slots);
    }

    return changed;
}

bool DistanceVectorRoutingTable::UpdateRouteToSource(NodeRoute& source,
                                                     uint8_t direct_quality) {
    const AddressType source_address = source.routing_entry.destination;

    // Only force direct route (hop_count=1) when it has a lower ETX cost
    // than the current route. An indirect route via a relay can be better
    // when the direct link is unidirectional or very weak.
    const uint16_t direct_cost =
        NodeRoute::CalculateRouteCost(1, direct_quality);
    const uint16_t current_cost = NodeRoute::CalculateRouteCost(
        source.routing_entry.hop_count, source.routing_entry.link_quality);

    // A confirmed-unidirectional direct link should not replace an
    // existing indirect route: the indirect path may still deliver
    // packets while the direct one never will.
    const bool direct_confirmed_unidirectional =
        source.link_stats.IsUnidirectional();

    // Don't displace a working indirect route on provisional quality
    // alone. A route with unusable cost, or whose next hop is not an
    // active direct neighbour, is not working.
    const bool direct_quality_trusted =
        source.link_stats.messages_received >=
        NodeRoute::LinkQualityStats::kMinSamplesForQuality;
    const bool current_route_usable =
        current_cost < UINT16_MAX && IsActiveDirectNeighbor(source.next_hop);

    const bool use_direct =
        !source.is_active || source.next_hop == source_address ||
        (!direct_confirmed_unidirectional &&
         (!current_route_usable ||
          (direct_cost <= current_cost && direct_quality_trusted)));

    if (!use_direct) {
        LOG_DEBUG(
            "Kept relay route to 0x%04X via 0x%04X (direct_cost=%u "
            "current_cost=%u uni=%d remote_q=%d exp=%" PRIu32
            " miss=%d recv=%" PRIu32 ")",
            source_address, source.next_hop, direct_cost, current_cost,
            direct_confirmed_unidirectional ? 1 : 0,
            source.link_stats.remote_link_quality,
            source.link_stats.messages_expected,
            source.link_stats.consecutive_missed,
            source.link_stats.messages_received);
        return false;
    }

    source.routing_entry.link_quality = direct_quality;
    if (source.routing_entry.hop_count == 1 &&
        source.next_hop == source_address) {
        return false;
    }

    source.next_hop = source_address;
    source.routing_entry.hop_count = 1;
    source.path_rtt = {};

    NotifyRouteUpdate(true, source_address, source_address, 1);
    LogRouteEntry(source);
    return true;
}

bool DistanceVectorRoutingTable::AddSourceNeighbor(const SourceReport& report) {
    if (!MakeRoomForNode()) {
        // Can't make space, but continue processing other entries
        LOG_WARNING("Cannot add source node 0x%04X: routing table full",
                    report.address);
    }

    if (WouldExceedLimit()) {  // Check again after potential removal
        return false;
    }

    NodeRoute new_node(report.address, report.timestamp);
    new_node.next_hop = report.address;
    new_node.routing_entry.hop_count = 1;
    new_node.routing_entry.link_quality = report.local_link_quality;
    new_node.routing_entry.capabilities = report.capabilities;
    new_node.routing_entry.allocated_data_slots = report.allocated_data_slots;
    new_node.is_active = true;
    new_node.link_stats.ewma_alpha = ewma_alpha_fixed_;

    // Register the received message for link quality tracking
    new_node.ReceivedRoutingMessage(report.local_link_quality, report.timestamp,
                                    report.rssi, report.snr);

    nodes_.push_back(new_node);

    NotifyRouteUpdate(true, report.address, report.address, 1);
    LogRouteEntry(nodes_.back());
    LOG_INFO("Added new direct neighbor node 0x%04X (data_slots: %d)",
             report.address, report.allocated_data_slots);
    return true;
}

bool DistanceVectorRoutingTable::CapRouteQualityThroughNeighbor(
    AddressType neighbor, uint8_t link_quality) {
    bool changed = false;

    // Cascade: degrade routes through this neighbor when physical link
    // quality has dropped. Prevents stale high-quality entries from
    // persisting after a neighbor becomes unidirectional or degrades.
    for (auto& node : nodes_) {
        if (node.next_hop == neighbor && node.is_active &&
            node.routing_entry.hop_count > 1 &&
            node.routing_entry.link_quality > link_quality) {
            node.routing_entry.link_quality = link_quality;
            changed = true;
        }
    }

    return changed;
}

bool DistanceVectorRoutingTable::ApplyAdvertisedEntry(
    const RoutingTableEntry& entry, AddressType source_address,
    uint8_t source_link_quality, uint8_t max_hops, uint32_t reception_timestamp,
    bool sequenced, utils::RouteVerdict& verdict) {
    // Skip entries for ourselves or invalid addresses
    if (entry.destination == node_address_ || entry.destination == 0) {
        verdict = entry.destination == 0 ? utils::RouteVerdict::kInvalid
                                         : utils::RouteVerdict::kSelf;
        return false;
    }

    // Receiver-side split horizon: skip entries where the sender
    // routes through us. Accepting would create a loop:
    // us → source → us → ... The wire format carries next_hop
    // so we can detect this deterministically.
    if (entry.next_hop == node_address_) {
        verdict = utils::RouteVerdict::kSplitHorizon;
        return false;
    }

    if (entry.hop_count >= 255) {
        verdict = utils::RouteVerdict::kInvalid;
        return false;
    }

    // Calculate actual metrics through source
    const RouteAdvertisement advertisement{
        entry.destination,
        source_address,
        static_cast<uint8_t>(entry.hop_count + 1),
        std::min(entry.link_quality, source_link_quality),
        entry.allocated_data_slots,
        entry.capabilities,
        reception_timestamp,
        /*from_routing_message=*/true,
        /*first_hand=*/entry.hop_count == 1 &&
            entry.next_hop == entry.destination};

    // Don't consider routes that exceed max hops
    if (advertisement.hop_count > max_hops) {
        verdict = utils::RouteVerdict::kHopLimit;
        return false;
    }

    // Check if this node already exists
    auto node_it = GetNode(advertisement.destination);
    if (node_it == nodes_.end()) {
        const Feasibility feasibility = IsFeasible(nullptr, advertisement);
        if (feasibility == Feasibility::kNo) {
            // The node waits before it takes a path longer than it held
            verdict = utils::RouteVerdict::kWaiting;
            return false;
        }
        if (!AddAdvertisedNode(entry, advertisement)) {
            verdict = utils::RouteVerdict::kTableFull;
            return false;
        }
        nodes_.back().has_sequence = sequenced;
        if (feasibility == Feasibility::kAfterHold) {
            RaiseHeldHops(advertisement.destination, advertisement.hop_count);
        } else {
            NoteHeldHops(advertisement.destination, advertisement.hop_count);
        }
        verdict = utils::RouteVerdict::kAdded;
        return true;
    }

    // With sequences, what a neighbour says about a destination counts by
    // how new it is. A route that timed out comes back only on news. A
    // route in use can move to a neighbour whose news is older, which is
    // what a longer path brings, but that does not make the route younger.
    const bool news =
        !sequenced || IsSequenceNews(*node_it, source_address, entry.sequence);
    if (!news && !node_it->is_active) {
        verdict = utils::RouteVerdict::kWaiting;
        return false;
    }
    const bool older_news_of_another_path =
        sequenced && node_it->has_sequence &&
        node_it->next_hop != source_address &&
        !IsSequenceCurrent(*node_it, entry.sequence);

    const uint32_t last_seen_before = node_it->last_seen;
    const bool changed =
        ApplyAdvertisementToKnownRoute(*node_it, advertisement);
    if (older_news_of_another_path) {
        if (node_it->next_hop == source_address) {
            // The route now stands for this path and for its news
            node_it->routing_entry.sequence = entry.sequence;
        }
        node_it->last_seen = last_seen_before;
        verdict = changed ? utils::RouteVerdict::kUpdated
                          : utils::RouteVerdict::kKept;
        return changed;
    }

    // A route stays fresh only while its own next hop keeps advertising the
    // destination with a path no longer than the stored one. A mention by any
    // other neighbour may repeat a route learned through that same next hop,
    // and a longer path from the next hop is not the path this route stands
    // for.
    const bool stands_for_route =
        node_it->next_hop == advertisement.via &&
        advertisement.hop_count <= node_it->routing_entry.hop_count;

    // With sequences the same news again refreshes the route
    // kSequenceRepeatsAllowed times. After that the route ages as if
    // nothing had been heard, also when the entry moved it to another next
    // hop.
    bool refreshed = false;
    if (stands_for_route) {
        if (!sequenced) {
            refreshed = true;
        } else if (news) {
            node_it->routing_entry.sequence = entry.sequence;
            node_it->has_sequence = true;
            node_it->sequence_repeats = 0;
            refreshed = true;
        } else if (node_it->sequence_repeats < kSequenceRepeatsAllowed) {
            node_it->sequence_repeats++;
            refreshed = true;
        }
    }
    if (refreshed) {
        node_it->UpdateLastSeen(advertisement.timestamp);
    } else if (sequenced) {
        node_it->last_seen = last_seen_before;
    }

    if (changed) {
        verdict = utils::RouteVerdict::kUpdated;
    } else if (!node_it->is_active) {
        verdict = utils::RouteVerdict::kWaiting;
    } else {
        verdict = refreshed ? utils::RouteVerdict::kRefreshed
                            : utils::RouteVerdict::kKept;
    }
    return changed;
}

bool DistanceVectorRoutingTable::IsSequenceNews(const NodeRoute& node,
                                                AddressType via,
                                                uint8_t sequence) {
    if (!node.has_sequence) {
        return true;
    }
    if (node.next_hop == via) {
        return sequence != node.routing_entry.sequence;
    }
    return sequence != node.routing_entry.sequence &&
           IsSequenceCurrent(node, sequence);
}

bool DistanceVectorRoutingTable::IsSequenceCurrent(const NodeRoute& node,
                                                   uint8_t sequence) {
    // Serial number arithmetic on one byte: up to 127 steps ahead
    return !node.has_sequence ||
           static_cast<uint8_t>(sequence - node.routing_entry.sequence) < 128;
}

bool DistanceVectorRoutingTable::ApplyRefreshEntry(
    const RoutingRefreshEntry& refresh, AddressType source_address,
    uint8_t source_link_quality, uint8_t max_hops, uint32_t reception_timestamp,
    utils::RouteVerdict& verdict) {
    if (refresh.destination == node_address_ || refresh.destination == 0) {
        verdict = refresh.destination == 0 ? utils::RouteVerdict::kInvalid
                                           : utils::RouteVerdict::kSelf;
        return false;
    }
    const auto node = GetNode(refresh.destination);
    if (node == nodes_.end() || node->next_hop != source_address) {
        // The fields a refresh entry leaves out are not known here
        verdict = utils::RouteVerdict::kKept;
        return false;
    }

    // The entry the sender stands by: the stored route, one hop nearer
    RoutingTableEntry entry = node->routing_entry;
    entry.hop_count = refresh.hop_count;
    entry.sequence = refresh.sequence;
    entry.control_slot_index = node->control_slot_index;
    entry.reception_quality = 0;
    entry.next_hop = refresh.hop_count == 1 ? refresh.destination : 0;
    return ApplyAdvertisedEntry(entry, source_address, source_link_quality,
                                max_hops, reception_timestamp,
                                /*sequenced=*/true, verdict);
}

bool DistanceVectorRoutingTable::AddAdvertisedNode(
    const RoutingTableEntry& entry, const RouteAdvertisement& advertisement) {
    if (!MakeRoomForNode(advertisement.via)) {
        return false;  // Skip this entry if we can't make space
    }

    NodeRoute new_node;
    new_node.routing_entry = entry;
    new_node.next_hop = advertisement.via;
    new_node.routing_entry.hop_count = advertisement.hop_count;
    new_node.routing_entry.link_quality = advertisement.link_quality;
    // The advertised reception quality is the sender's measurement, not this
    // node's.
    new_node.routing_entry.reception_quality = 0;
    new_node.last_updated = advertisement.timestamp;
    new_node.last_seen = advertisement.timestamp;
    new_node.is_active = true;

    // For new nodes, we learn capabilities from whoever told us about them
    // Since the advertising neighbour is the next_hop, this is consistent with our rule
    new_node.routing_entry.capabilities = CapabilitiesForNewNode(advertisement);

    nodes_.push_back(new_node);

    NotifyRouteUpdate(true, advertisement.destination, advertisement.via,
                      advertisement.hop_count);
    LogRouteEntry(nodes_.back());
    LOG_DEBUG("Added route to 0x%04X via 0x%04X (hops: %d)",
              advertisement.destination, advertisement.via,
              advertisement.hop_count);
    return true;
}

// Private helper methods

std::vector<types::protocols::lora_mesh::NetworkNodeRoute>::iterator
DistanceVectorRoutingTable::GetNode(AddressType node_address) {
    return std::find_if(
        nodes_.begin(), nodes_.end(),
        [node_address](
            const types::protocols::lora_mesh::NetworkNodeRoute& node) {
            return node.routing_entry.destination == node_address;
        });
}

std::vector<types::protocols::lora_mesh::NetworkNodeRoute>::const_iterator
DistanceVectorRoutingTable::GetNode(AddressType node_address) const {
    return std::find_if(
        nodes_.begin(), nodes_.end(),
        [node_address](
            const types::protocols::lora_mesh::NetworkNodeRoute& node) {
            return node.routing_entry.destination == node_address;
        });
}

void DistanceVectorRoutingTable::RememberCapabilities(AddressType destination,
                                                      uint8_t capabilities,
                                                      uint8_t hop_count) {
    if (capabilities == 0) {
        return;
    }

    // Update the slot if this address is already remembered.
    for (auto& slot : remembered_capabilities_) {
        if (slot.valid && slot.address == destination) {
            slot.capabilities = capabilities;
            slot.hop_count = hop_count;
            return;
        }
    }

    // Otherwise claim a free slot.
    for (auto& slot : remembered_capabilities_) {
        if (!slot.valid) {
            slot = {destination, capabilities, hop_count, true};
            return;
        }
    }

    // Full: evict the farthest remembered node only if the newcomer is closer,
    // keeping the closest capability-bearing nodes.
    auto farthest = remembered_capabilities_.begin();
    for (auto it = remembered_capabilities_.begin();
         it != remembered_capabilities_.end(); ++it) {
        if (it->hop_count > farthest->hop_count) {
            farthest = it;
        }
    }
    if (hop_count < farthest->hop_count) {
        *farthest = {destination, capabilities, hop_count, true};
    }
}

uint8_t DistanceVectorRoutingTable::RecallCapabilities(
    AddressType destination) const {
    for (const auto& slot : remembered_capabilities_) {
        if (slot.valid && slot.address == destination) {
            return slot.capabilities;
        }
    }
    return 0;
}

bool DistanceVectorRoutingTable::WouldExceedLimit() const {
    return max_nodes_ > 0 && nodes_.size() >= max_nodes_;
}

bool DistanceVectorRoutingTable::MakeRoomForNode(AddressType keep_address) {
    return !WouldExceedLimit() || RemoveOldestNode(keep_address);
}

bool DistanceVectorRoutingTable::RemoveOldestNode(AddressType keep_address) {
    if (nodes_.empty()) {
        return false;
    }

    // Find the non-manager node seen longest ago. Timestamps are compared by
    // their signed difference, which orders them across the wrap of the
    // millisecond counter.
    auto oldest_it = nodes_.end();

    for (auto it = nodes_.begin(); it != nodes_.end(); ++it) {
        if (it->is_network_manager ||
            (keep_address != 0 &&
             it->routing_entry.destination == keep_address)) {
            continue;
        }
        if (oldest_it == nodes_.end() ||
            static_cast<int32_t>(it->last_seen - oldest_it->last_seen) < 0) {
            oldest_it = it;
        }
    }

    if (oldest_it != nodes_.end()) {
        LOG_INFO("Removing oldest node 0x%04X to make space",
                 oldest_it->routing_entry.destination);

        // Notify of route removal
        NotifyRouteUpdate(false, oldest_it->routing_entry.destination, 0, 0);

        nodes_.erase(oldest_it);
        return true;
    }

    return false;
}

uint8_t DistanceVectorRoutingTable::CalculateComprehensiveLinkQuality(
    AddressType node_address) const {
    auto node_it = GetNode(node_address);
    if (node_it != nodes_.end()) {
        return MeasuredLinkQuality(*node_it);
    }
    return kUnknownNodeLinkQuality;
}

uint8_t DistanceVectorRoutingTable::MeasuredLinkQuality(const NodeRoute& node) {
    // Use measured physical link quality when we have direct
    // observations. This prevents a stale routing_entry.link_quality
    // (from an indirect route) from inflating source quality in the
    // entries loop, which would create phantom routes through
    // unidirectional neighbors.
    if (node.link_stats.messages_received > 0) {
        return node.link_stats.CalculateQuality();
    }
    return node.GetLinkQuality();
}

bool DistanceVectorRoutingTable::IsDirectRoute(const NodeRoute& node) {
    return node.IsDirectNeighbor() &&
           node.next_hop == node.routing_entry.destination;
}

bool DistanceVectorRoutingTable::IsActiveDirectNeighbor(
    AddressType node_address) const {
    auto node_it = GetNode(node_address);
    return node_it != nodes_.end() && IsDirectRoute(*node_it);
}

bool DistanceVectorRoutingTable::IsBetterRoute(
    const types::protocols::lora_mesh::NetworkNodeRoute& current,
    const types::protocols::lora_mesh::NetworkNodeRoute& potential) const {

    return potential.IsBetterRouteThan(current);
}

void DistanceVectorRoutingTable::NotifyRouteUpdate(bool route_added,
                                                   AddressType destination,
                                                   AddressType next_hop,
                                                   uint8_t hop_count) {
    if (route_callback_) {
        route_callback_(route_added, destination, next_hop, hop_count);
    }
}

void DistanceVectorRoutingTable::SetLogRoutingCapabilities(bool enable) {
    log_capabilities_ = enable;
}

std::string DistanceVectorRoutingTable::FormatRouteEntry(
    const types::protocols::lora_mesh::NetworkNodeRoute& node,
    bool include_caps) {
    char buf[kRouteEntryLineSize];
    FormatRouteEntry(node, include_caps, buf, sizeof(buf));
    return std::string(buf);
}

void DistanceVectorRoutingTable::FormatRouteEntry(
    const types::protocols::lora_mesh::NetworkNodeRoute& node,
    bool include_caps, char* buf, size_t buf_size) {
    if (include_caps) {
        std::snprintf(
            buf, buf_size,
            "RTENTRY dest=0x%04X via=0x%04X hops=%d quality=%d active=%d nm=%d "
            "cap=0x%02X slots=%d",
            node.routing_entry.destination, node.next_hop,
            node.routing_entry.hop_count, node.routing_entry.link_quality,
            node.is_active ? 1 : 0, node.is_network_manager ? 1 : 0,
            node.routing_entry.capabilities,
            node.routing_entry.allocated_data_slots);
    } else {
        std::snprintf(
            buf, buf_size,
            "RTENTRY dest=0x%04X via=0x%04X hops=%d quality=%d active=%d nm=%d",
            node.routing_entry.destination, node.next_hop,
            node.routing_entry.hop_count, node.routing_entry.link_quality,
            node.is_active ? 1 : 0, node.is_network_manager ? 1 : 0);
    }
}

uint32_t DistanceVectorRoutingTable::RouteSignatureLocked() const {
    // FNV-1a over the fields a dump is triggered by
    uint32_t hash = 2166136261u;
    auto mix = [&hash](uint32_t value) {
        for (int i = 0; i < 4; ++i) {
            hash ^= (value >> (8 * i)) & 0xFFu;
            hash *= 16777619u;
        }
    };
    for (const auto& node : nodes_) {
        mix((static_cast<uint32_t>(node.routing_entry.destination) << 16) |
            node.next_hop);
        mix((static_cast<uint32_t>(node.routing_entry.hop_count) << 8) |
            (node.is_active ? 1u : 0u));
    }
    return hash;
}

size_t DistanceVectorRoutingTable::LogTableIfDue(uint32_t now_ms,
                                                 uint32_t interval_ms) {
    if (!utils::RoutingLogCompiledAndVisible()) {
        return 0;
    }

    size_t total = 0;
    bool periodic = false;
    {
        std::lock_guard<std::mutex> lock(table_mutex_);
        const uint32_t signature = RouteSignatureLocked();
        const bool changed =
            !table_logged_ || signature != table_log_signature_;
        periodic = !changed && interval_ms > 0 &&
                   (now_ms - table_log_time_ms_) >= interval_ms;
        if (!changed && !periodic) {
            return 0;
        }
        table_log_signature_ = signature;
        table_log_time_ms_ = now_ms;
        table_logged_ = true;
        total = nodes_.size();
    }

    // The rows of each line are copied under the lock and written without
    // it, so a slow log output does not hold the table.
    const size_t parts = utils::RoutingLogParts(total);
    size_t written = 0;
    for (size_t part = 0; part < parts; ++part) {
        utils::RoutingTableLogRow rows[utils::kRoutingLogEntriesPerLine];
        size_t row_count = 0;
        {
            std::lock_guard<std::mutex> lock(table_mutex_);
            const size_t first = part * utils::kRoutingLogEntriesPerLine;
            const size_t last =
                std::min({nodes_.size(), total,
                          first + utils::kRoutingLogEntriesPerLine});
            for (size_t i = first; i < last; ++i) {
                const NodeRoute& node = nodes_[i];
                utils::RoutingTableLogRow& row = rows[row_count++];
                row.destination = node.routing_entry.destination;
                row.next_hop = node.next_hop;
                row.hop_count = node.routing_entry.hop_count;
                row.active = node.is_active;
                row.link_quality = node.routing_entry.link_quality;
                row.control_slot_index = node.control_slot_index;
                row.capabilities = node.routing_entry.capabilities;
                row.age_s = (now_ms - node.last_seen) / 1000u;
            }
        }
        char line[utils::kRoutingLogLineSize];
        if (utils::FormatRoutingTableLine(rows, row_count, total, part,
                                          periodic, line, sizeof(line)) > 0) {
            LOG.LogRaw(LogLevel::kInfo, line);
            ++written;
        }
    }
    return written;
}

void DistanceVectorRoutingTable::LogRouteEntry(
    const types::protocols::lora_mesh::NetworkNodeRoute& node) {
#if LORAMESHER_LOG_LEVEL > 0
    (void)node;
#else
    if (!LOG.IsEnabled(LogLevel::kDebug)) {
        return;
    }
    char line[kRouteEntryLineSize];
    FormatRouteEntry(node, log_capabilities_, line, sizeof(line));
    LOG.LogRaw(LogLevel::kDebug, line);
#endif
}

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher