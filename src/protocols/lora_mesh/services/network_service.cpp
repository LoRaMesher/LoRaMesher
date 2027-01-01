/**
 * @file network_service.cpp
 * @brief Implementation of unified network service combining node management, routing, and discovery
 */

#include "network_service.hpp"
#include <algorithm>
#include <bitset>
#include <cmath>
#include <cstdarg>
#include <numeric>
#include <utility>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/interfaces/i_routing_table.hpp"
#include "protocols/lora_mesh/routing/broadcast_slice_layout.hpp"
#include "protocols/lora_mesh/routing/distance_vector_routing_table.hpp"
#include "protocols/lora_mesh/services/slot_tx_budget.hpp"
#include "protocols/lora_mesh/services/subslot_scheduler.hpp"
#include "types/configurations/protocol_configuration.hpp"
#include "types/storage/resume_snapshot_codec.hpp"
#include "utils/time_utils.hpp"

namespace {
using namespace loramesher::types::protocols::lora_mesh;
using JoinResponseStatus = loramesher::JoinResponseHeader::ResponseStatus;
}  // namespace

namespace loramesher {
namespace protocols {
namespace lora_mesh {

NetworkService::NetworkService(
    AddressType node_address,
    std::shared_ptr<IMessageQueueService> message_queue_service,
    std::shared_ptr<ISuperframeService> superframe_service,
    std::shared_ptr<hardware::IHardwareManager> hardware_manager,
    std::unique_ptr<IRoutingTable> routing_table)
    : node_address_(node_address),
      message_queue_service_(message_queue_service),
      superframe_service_(superframe_service),
      hardware_manager_(hardware_manager),
      routing_table_(std::move(routing_table)),
      state_(ProtocolState::INITIALIZING),
      network_manager_(0),
      network_found_(false),
      network_creator_(false),
      is_synchronized_(false),
      last_sync_time_(0),
      table_version_(0),
      discovery_start_time_(0),
      joining_start_time_(0) {

    delivery_buffer_.reserve(BaseMessage::kMaxPayloadSize);

    if (!message_queue_service_) {
        LOG_ERROR("Message queue service is required");
    }

    // Create default routing table if none provided
    if (!routing_table_) {
        routing_table_ = CreateDistanceVectorRoutingTable(node_address_);
        LOG_DEBUG(
            "Created default distance-vector routing table for node 0x%04X",
            node_address_);
    }

    // Set up routing table callback
    routing_table_->SetRouteUpdateCallback(
        [this](bool updated, AddressType dest, AddressType next_hop,
               uint8_t hops) {
            if (route_update_callback_) {
                route_update_callback_(updated, dest, next_hop, hops);
            }
        });

    // Initialize configuration with defaults
    config_.node_address = node_address;
    node_address_ = node_address;

    // A cold start numbers its packets from a random value: nodes that still
    // cache the packets of the previous run would drop a restarted count as
    // duplicates. A warm restart replaces this from its snapshot.
    const uint32_t start_draw = GetRTOS().GetRandom();
    message_cache_.RestoreLastSeq(static_cast<uint8_t>(start_draw));

    reliable_messaging_ = std::make_unique<ReliableMessaging>(
        message_cache_, MakeReliableMessagingHost());
    reliable_messaging_->SetStreamEpoch(ColdStartStreamEpoch(start_draw));
    slot_scheduler_ = std::make_unique<SlotScheduler>(MakeSlotSchedulerHost());
    sync_beacon_service_ = std::make_unique<SyncBeaconService>(
        superframe_service_, message_queue_service_, MakeSyncBeaconHost());
}

uint8_t NetworkService::ColdStartStreamEpoch(uint32_t random_draw) {
    // The second byte of the draw (the first one starts the link sequence),
    // mixed with the persistent clock: after a reset that keeps this clock
    // running, the epoch differs even when the random source repeats itself
    const uint64_t clock_us = GetRTOS().GetPersistentTimeUs();
    uint8_t epoch = static_cast<uint8_t>(random_draw >> 8);
    for (int shift = 0; shift < 64; shift += 8) {
        epoch ^= static_cast<uint8_t>(clock_us >> shift);
    }
    return epoch;
}

ReliableMessaging::Host NetworkService::MakeReliableMessagingHost() {
    ReliableMessaging::Host host;
    host.node_address = node_address_;
    host.now_ms = []() {
        return GetRTOS().getTickCount();
    };
    host.enqueue =
        [this](types::protocols::lora_mesh::SlotAllocation::SlotType slot,
               MessagePtr msg) {
            return message_queue_service_->AddMessageToQueue(slot,
                                                             std::move(msg));
        };
    host.new_message = [this](BaseMessage&& message) {
        return message_queue_service_->NewMessage(std::move(message));
    };
    host.find_next_hop = [this](AddressType dest) {
        return FindNextHop(dest);
    };
    host.forward_data_frame = [this](const BaseMessage& received) {
        return ForwardDataFrame(received);
    };
    host.deliver_to_app = [this](AddressType src, uint8_t seq, AddressType dest,
                                 uint8_t ttl,
                                 std::span<const uint8_t> payload) {
        DeliverToApp(src, seq, dest, HopsFromTtl(ttl), payload);
    };
    host.in_operational_state = [this]() {
        return state_ == ProtocolState::NORMAL_OPERATION ||
               state_ == ProtocolState::NETWORK_MANAGER;
    };
    host.max_hops = [this]() {
        std::lock_guard<std::mutex> lock(network_mutex_);
        return config_.max_hops;
    };
    host.max_packet_size = [this]() -> uint16_t {
        std::lock_guard<std::mutex> lock(network_mutex_);
        return static_cast<uint16_t>(config_.max_packet_size -
                                     config_.frame_overhead);
    };
    host.hops_to_dest = [this](AddressType dest) -> uint8_t {
        if (routing_table_) {
            auto node = routing_table_->FindNode(dest);
            if (node && node->routing_entry.hop_count > 0) {
                return node->routing_entry.hop_count;
            }
        }
        return 1;
    };
    host.superframe_duration = [this]() -> uint32_t {
        return superframe_service_
                   ? superframe_service_->GetSuperframeDuration()
                   : 0;
    };
    host.network_depth = [this]() -> uint8_t {
        return current_network_depth_;
    };
    host.get_path_rtt = [this](AddressType dest) {
        return routing_table_->GetPathRtt(dest);
    };
    host.random = []() {
        return GetRTOS().GetRandom();
    };
    host.set_path_rtt = [this](
                            AddressType dest,
                            const types::protocols::lora_mesh::PathRtt& rtt) {
        return routing_table_->SetPathRtt(dest, rtt);
    };
    return host;
}

SlotScheduler::Host NetworkService::MakeSlotSchedulerHost() {
    SlotScheduler::Host host;
    host.get_routing_nodes = [this]() {
        return routing_table_->GetNodesCopy();
    };
    host.copy_routing_nodes = [this](std::vector<NetworkNodeRoute>& out) {
        routing_table_->CopyNodesInto(out);
    };
    host.get_hop_distance_to_nm = [this]() {
        return GetHopDistanceToNM();
    };
    host.get_slot_duration = [this]() -> uint32_t {
        return superframe_service_ ? superframe_service_->GetSlotDuration()
                                   : 1000;
    };
    host.calculate_nm_tx_time = [this](uint8_t control_slots,
                                       uint8_t data_slots) {
        return CalculateNMTxTimeMs(control_slots, data_slots);
    };
    host.renewal_duty_share = [this](uint8_t control_slots) {
        // Only members of a network with a key renew a timing proof
        return config_.frame_overhead != 0
                   ? RenewalDutyShare(
                         control_slots,
                         superframe_service_
                             ? superframe_service_->GetSlotDuration()
                             : 0,
                         [this](uint8_t size) {
                             return CalculateTimeOnAir(size);
                         })
                   : 0.0f;
    };
    host.notify_superframe = [this](uint16_t total_slots) -> Result {
        if (!superframe_service_) {
            return Result(LoraMesherErrorCode::kInvalidState,
                          "Superframe service not available");
        }
        return superframe_service_->UpdateSuperframeConfig(total_slots, 0,
                                                           false);
    };
    return host;
}

SyncBeaconService::Host NetworkService::MakeSyncBeaconHost() {
    SyncBeaconService::Host host;
    host.restore_tx_slot = [this]() {
        RestoreSyncBeaconTxSlot();
    };
    return host;
}

SlotScheduler::Context NetworkService::MakeSlotContext() const {
    SlotScheduler::Context ctx;
    ctx.node_address = node_address_;
    ctx.network_manager = network_manager_;
    ctx.in_network_manager_state = (state_ == ProtocolState::NETWORK_MANAGER);
    ctx.network_creator = network_creator_;
    ctx.current_network_depth = current_network_depth_;
    ctx.number_of_slots_per_superframe = number_of_slots_per_superframe_;
    ctx.beacon_node_count = beacon_node_count_;
    ctx.my_control_slot_index = my_control_slot_index_;
    ctx.reserved_control_slot_max = GetHighestReservedControlSlot();
    ctx.no_received_sync_beacon_count = no_received_sync_beacon_count_;
    ctx.sync_slots_per_layer = GetSyncSlotsPerLayer();
    ctx.slots = config_.slots;
    ctx.slots.data_band_order = data_band_order_in_use_;
    ctx.now_ms = GetRTOS().getTickCount();
    ctx.direct_reception_window_ms =
        superframe_service_ ? kDirectReceptionWindowSuperframes *
                                  superframe_service_->GetSuperframeDuration()
                            : 0;
    return ctx;
}

SyncBeaconService::Context NetworkService::MakeSyncContext() const {
    SyncBeaconService::Context ctx;
    ctx.node_address = node_address_;
    ctx.network_manager = network_manager_;
    ctx.network_id = network_id_;
    ctx.in_network_manager_state = (state_ == ProtocolState::NETWORK_MANAGER);
    ctx.in_normal_operation = (state_ == ProtocolState::NORMAL_OPERATION);
    ctx.current_network_depth = current_network_depth_;
    ctx.max_hops = config_.max_hops;
    ctx.guard_time_ms = config_.guard_time_ms;
    ctx.slot_count = GetSlotCount();
    ctx.allocated_control_slots = GetAllocatedControlSlots();
    ctx.layout_flags = AnnouncedLayoutFlags();
    ctx.config_hash = config_.slots.ConfigHash();
    ctx.superframe_counter = superframe_counter_;
    ctx.manager_priority = election_priority_;
    if (security_engine_) {
        ctx.has_net_time = true;
        ctx.net_time = security_engine_->SeenNetTime();
    }
    return ctx;
}

bool NetworkService::UpdateNetworkNode(AddressType node_address,
                                       bool is_network_manager,
                                       uint8_t allocated_data_slots,
                                       uint8_t capabilities) {
    // Allow updating local node properties (especially capabilities) at any time
    // The local node won't be advertised to others (GetRoutingEntries excludes it)
    // This ensures SetNodeCapabilities() works regardless of network state

    std::lock_guard<std::mutex> lock(network_mutex_);

    uint32_t current_time = GetRTOS().getTickCount();

    // Try to update existing node first
    bool changed = routing_table_->UpdateNode(node_address, is_network_manager,
                                              allocated_data_slots,
                                              capabilities, current_time);

    if (changed) {
        LOG_INFO(
            "Node 0x%04X updated: manager=%d, "
            "capabilities=0x%02X, data_slots=%d",
            node_address, is_network_manager, capabilities,
            allocated_data_slots);

        MarkSlotTableDirty();

        // If node became network manager, update network manager
        if (is_network_manager) {
            network_manager_ = node_address;
            LOG_INFO("Updated network manager to 0x%04X", node_address);
        }

        // Trigger superframe update if needed
        if (superframe_service_ &&
            (is_network_manager || allocated_data_slots > 0)) {
            NotifySuperframeOfNetworkChanges();
        }
    }

    return changed;
}

bool NetworkService::UpdateNetwork(uint8_t allocated_control_slots,
                                   uint8_t allocated_discovery_slots) {
    std::lock_guard<std::mutex> lock(network_mutex_);
    bool updated = false;
    if (allocated_control_slots > 0) {
        config_.default_control_slots = allocated_control_slots;
        updated = true;
    }
    if (allocated_discovery_slots > 0) {
        config_.default_discovery_slots = allocated_discovery_slots;
        updated = true;
    }

    return updated;
}

bool NetworkService::IsNodeInNetwork(AddressType node_address) const {
    std::lock_guard<std::mutex> lock(network_mutex_);
    return routing_table_->IsNodePresent(node_address);
}

std::vector<NetworkNodeRoute> NetworkService::GetNetworkNodes() const {
    return routing_table_->GetNodesCopy();
}

size_t NetworkService::GetNetworkSize() const {
    std::lock_guard<std::mutex> lock(network_mutex_);
    return routing_table_->GetSize();
}

size_t NetworkService::RemoveInactiveNodes() {
    std::lock_guard<std::mutex> lock(network_mutex_);

    uint32_t current_time = GetRTOS().getTickCount();

    // Scale aging timeouts to the rotation period so a node whose
    // route appears in a sliced broadcast every ceil(N/k) superframes
    // is not pruned by a single missed cycle, however late in its
    // superframe the cleanup runs.
    const size_t rotation_steps = ComputeRotationSteps();
    const uint32_t superframe_ms =
        superframe_service_ ? superframe_service_->GetSuperframeDuration()
                            : 1000;
    const uint32_t rotation_period_ms =
        static_cast<uint32_t>(rotation_steps) * superframe_ms;

    const uint32_t scaled_route_timeout = std::max<uint32_t>(
        config_.route_timeout_ms, kRouteAgingRotations * rotation_period_ms);
    const uint32_t node_grace_ms =
        (config_.node_timeout_ms > config_.route_timeout_ms)
            ? (config_.node_timeout_ms - config_.route_timeout_ms)
            : 0u;
    const uint32_t scaled_node_timeout = std::max<uint32_t>(
        config_.node_timeout_ms, scaled_route_timeout + node_grace_ms);

    // The manager derives the control band from the indices in its routing
    // table: note them, so the index of a node that is removed stays held
    // The list is a member with reserved room and the visitor is passed by
    // reference, so this step takes no memory from the heap.
    std::vector<ControlSlotReservation>& indexed_nodes = indexed_nodes_scratch_;
    indexed_nodes.clear();
    if (state_ == ProtocolState::NETWORK_MANAGER) {
        const auto note_index = [&](const NetworkNodeRoute& node) {
            if (node.control_slot_index != 0xFF) {
                indexed_nodes.push_back({node.GetAddress(),
                                         node.control_slot_index,
                                         current_time + scaled_node_timeout});
            }
        };
        routing_table_->ForEachNode(std::cref(note_index));
    }

    size_t nodes_removed = routing_table_->RemoveInactiveNodes(
        current_time, scaled_route_timeout, scaled_node_timeout);

    if (nodes_removed > 0) {
        HoldControlSlotsOfRemovedNodes(indexed_nodes);
    }

    // Update topology if any nodes were removed
    if (nodes_removed > 0) {
        LOG_INFO("Removed %zu inactive nodes from routing table",
                 nodes_removed);
        MarkSlotTableDirty();
        UpdateNetworkTopology();
    }

    return nodes_removed;
}

bool NetworkService::IsRoutingTableOfAnotherNetwork(
    AddressType sender_network_manager) const {
    const ProtocolState state = state_;
    const bool in_network = state == ProtocolState::NORMAL_OPERATION ||
                            state == ProtocolState::NETWORK_MANAGER ||
                            state == ProtocolState::JOINING;
    const AddressType own_network_manager = network_manager_;
    return in_network && own_network_manager != 0 &&
           sender_network_manager != 0 &&
           sender_network_manager != own_network_manager;
}

Result NetworkService::ProcessRoutingTableMessage(const BaseMessage& message,
                                                  uint32_t reception_timestamp,
                                                  float rssi, float snr) {
    // Deserialize routing table message
    auto routing_msg_opt = RoutingTableMessage::CreateFromBaseMessage(message);
    if (!routing_msg_opt.has_value()) {
        LOG_ERROR("Failed to deserialize routing table from 0x%04X",
                  message.GetSource());
        if (RoutingLogEnabled()) {
            utils::RoutingFrameLogInfo info;
            info.received = true;
            info.peer = message.GetSource();
            info.result = utils::RoutingFrameResult::kUndecodable;
            utils::LogRoutingFrame(info, nullptr, nullptr, 0);
        }
        return Result::Error(LoraMesherErrorCode::kSerializationError);
    }
    const auto& routing_msg = *routing_msg_opt;

    auto source = message.GetSource();
    auto network_manager = routing_msg.GetNetworkManager();

    // A node that belongs to a network takes routing tables only from senders
    // that follow the same network manager
    if (IsRoutingTableOfAnotherNetwork(network_manager)) {
        LOG_DEBUG(
            "Ignoring routing table from 0x%04X: it follows manager 0x%04X "
            "(ours: 0x%04X)",
            source, network_manager, network_manager_.load());
        LogRoutingFrameReceived(
            routing_msg, source,
            routing_msg.GetReceptionQualityFor(node_address_),
            utils::RoutingFrameResult::kOtherNetwork, nullptr);
        // It may be the other half of this network: listen for its beacon
        RequestOpenSuperframe();
        return Result::Success();
    }

    auto table_version = routing_msg.GetTableVersion();
    auto entries = routing_msg.GetEntries();
    uint8_t source_capabilities = routing_msg.GetSourceCapabilities();
    uint8_t source_allocated_data_slots =
        routing_msg.GetSourceAllocatedDataSlots();
    uint8_t source_control_slot_index = routing_msg.GetSourceControlSlotIndex();

    LOG_DEBUG(
        "Received routing table update from 0x%04X: version %d, %zu entries at "
        "timestamp %" PRIu32 " (caps: 0x%02X, data_slots: %d)",
        source, table_version, entries.size(), reception_timestamp,
        source_capabilities, source_allocated_data_slots);

    bool routing_changed = false;

    // Update network manager from routing message only when this node has no
    // NM yet (network_manager_ == 0).  Once any non-zero value is set — either
    // from a SYNC_BEACON or from a previous routing table — SYNC_BEACON is the
    // authoritative source for all subsequent updates.  Accepting routing-table
    // NM updates in NORMAL_OPERATION, JOINING, or FAULT_RECOVERY would allow
    // cross-network tables (delivered after bridging two networks) to silently
    // corrupt network_manager_, causing JOIN_REQUEST to go to the wrong NM or
    // SYNC_BEACON_TX to flip to SYNC_BEACON_RX.
    if (network_manager_ == 0 && network_manager != 0) {
        std::lock_guard<std::mutex> lock(network_mutex_);
        network_manager_ = network_manager;
        LOG_INFO("Updated network manager to 0x%04X", network_manager);
        routing_changed = true;
    }

    // Update time synchronization if message is from network manager
    if (source == network_manager_) {
        is_synchronized_ = true;
        last_sync_time_ = reception_timestamp;
    }

    // Get local link quality to the source (0 = peer doesn't list us as direct)
    uint8_t local_link_quality =
        routing_msg.GetReceptionQualityFor(node_address_);
    LOG_DEBUG("Remote link quality from 0x%04X for us (0x%04X): %d", source,
              node_address_, local_link_quality);

    // When the table fits in a single broadcast (no slicing), every broadcast
    // lists all the peer's receptions, so a single absence is definitive and
    // the link is judged unidirectional immediately. When the table is sliced,
    // our entry only appears once per rotation, so tolerate its absence for two
    // full rotations before judging — mirroring the 2x rotation margin used for
    // route aging in RemoveInactiveNodes() and keeping the timescales aligned.
    const size_t rotation_steps = ComputeRotationSteps();
    const uint8_t remote_absent_threshold = static_cast<uint8_t>(
        rotation_steps <= 1 ? 1u : std::min<size_t>(255u, 2u * rotation_steps));

    // Delegate routing table processing to the routing table implementation
    routing_table_->FollowManager(network_manager_);
    // One per full entry and then one per refresh entry
    std::array<utils::RouteVerdict, RoutingTableMessage::kMaxRoutingEntries +
                                        RoutingTableMessage::kMaxRefreshEntries>
        verdicts;
    const bool log_frame = RoutingLogEnabled();
    bool routes_updated = routing_table_->ProcessRoutingTableMessage(
        source, entries, reception_timestamp, local_link_quality,
        config_.max_hops, source_capabilities, source_allocated_data_slots,
        rssi, snr, remote_absent_threshold, routing_msg.GetRefreshEntries(),
        table_version,
        log_frame ? std::span<utils::RouteVerdict>(verdicts)
                  : std::span<utils::RouteVerdict>());

    routing_changed |= routes_updated;

    if (log_frame) {
        // The table leaves every verdict unset when it does not take routes
        // from this sender
        const bool evaluated =
            (entries.empty() && routing_msg.GetRefreshEntries().empty()) ||
            verdicts[0] != utils::RouteVerdict::kNotEvaluated;
        LogRoutingFrameReceived(
            routing_msg, source, local_link_quality,
            evaluated ? utils::RoutingFrameResult::kApplied
                      : utils::RoutingFrameResult::kSourceNotDirect,
            verdicts.data());
    }

    // A neighbour's own report of its control slot index is authoritative;
    // the data band assigns its slots by that index.
    if (source_control_slot_index != 0xFF) {
        if (source_control_slot_index < config_.slots.max_network_nodes) {
            routing_changed |= routing_table_->SetControlSlotIndex(
                source, source_control_slot_index);
        } else {
            LOG_WARNING(
                "Ignoring out-of-range own control slot index %d from "
                "0x%04X",
                source_control_slot_index, source);
        }
    }

    // Propagate control_slot_index from each received entry into the routing
    // table.  This lets any node reconstruct the full TDMA schedule if it
    // wins an election.  Active direct neighbours report their own index,
    // which relayed entries must not override.
    auto is_active_neighbour = [this](AddressType address) {
        auto node = routing_table_->FindNode(address);
        return node && node->IsDirectNeighbor();
    };
    // A control slot at or beyond the announced control band means the
    // band has grown since the sync beacon this member follows
    if (state_ == ProtocolState::NORMAL_OPERATION) {
        const uint8_t announced = beacon_node_count_;
        bool beyond_band = source_control_slot_index != 0xFF &&
                           source_control_slot_index >= announced;
        for (const auto& entry : entries) {
            beyond_band |= entry.control_slot_index != 0xFF &&
                           entry.control_slot_index >= announced;
        }
        if (beyond_band) {
            NoteLayoutInMotion();
        }
    }
    for (const auto& entry : entries) {
        if (entry.control_slot_index != 0xFF &&
            !is_active_neighbour(entry.destination)) {
            if (entry.control_slot_index >= config_.slots.max_network_nodes) {
                LOG_WARNING(
                    "Ignoring out-of-range control slot index %d for 0x%04X "
                    "from 0x%04X",
                    entry.control_slot_index, entry.destination, source);
                continue;
            }
            routing_changed |= routing_table_->SetControlSlotIndex(
                entry.destination, entry.control_slot_index);
        }
    }

    // Update network topology if needed
    if (routing_changed) {
        MarkSlotTableDirty();
        UpdateNetworkTopology();
    }

    return Result::Success();
}

bool NetworkService::RoutingLogEnabled() const {
    return config_.routing_log && utils::RoutingLogCompiledAndVisible();
}

void NetworkService::LogRoutingFrameReceived(
    const RoutingTableMessage& message, AddressType source,
    uint8_t reception_quality, utils::RoutingFrameResult result,
    const utils::RouteVerdict* verdicts) {
    if (!RoutingLogEnabled()) {
        return;
    }
    const auto& entries = message.GetEntries();
    utils::RoutingFrameLogInfo info;
    info.received = true;
    info.peer = source;
    info.network_manager = message.GetNetworkManager();
    info.table_version = message.GetTableVersion();
    info.control_slot_index = message.GetSourceControlSlotIndex();
    info.capabilities = message.GetSourceCapabilities();
    info.data_slots = message.GetSourceAllocatedDataSlots();
    info.reception_quality = reception_quality;
    info.result = result;
    info.refresh = message.GetRefreshEntries().data();
    info.refresh_count =
        static_cast<uint8_t>(message.GetRefreshEntries().size());
    const size_t count = std::min<size_t>(
        entries.size(), RoutingTableMessage::kMaxRoutingEntries);
    utils::LogRoutingFrame(info, entries.data(), verdicts, count);
}

void NetworkService::WriteDeferredRoutingLog(bool radio_accepted) {
    if (!RoutingLogEnabled()) {
        return;
    }

    utils::ManagerCounts previous;
    utils::ManagerCounts current;
    bool first = false;
    const bool counts_changed =
        sync_beacon_service_ && sync_beacon_service_->TakeAnnouncedCountsChange(
                                    previous, current, first);

    RoutingTxLog sent_frame;
    const bool frame_sent = routing_tx_sent_.exchange(false);
    if (frame_sent) {
        std::lock_guard<std::mutex> lock(network_mutex_);
        sent_frame = routing_tx_log_;
        routing_tx_version_ = kNoRoutingTxLog;
    }

    if (counts_changed) {
        utils::LogManagerCounts(previous, current, first);
    }
    if (frame_sent && radio_accepted) {
        sent_frame.info.refresh = sent_frame.refresh.data();
        utils::LogRoutingFrame(sent_frame.info, sent_frame.entries.data(),
                               nullptr, sent_frame.count);
    }
    routing_table_->LogTableIfDue(GetRTOS().getTickCount(),
                                  config_.routing_log_table_interval_ms);
}

Result NetworkService::SendRoutingTableUpdate() {
    // Create routing table message
    auto message = CreateRoutingTableMessage();
    if (!message) {
        return Result(LoraMesherErrorCode::kMemoryError,
                      "Failed to create routing table message");
    }

    Result queue_result = message_queue_service_->AddMessageToQueue(
        SlotAllocation::SlotType::CONTROL_TX, std::move(message));
    if (!queue_result) {
        LOG_ERROR("Failed to queue routing table update: %s",
                  queue_result.GetErrorMessage().c_str());
        return queue_result;
    }

    LOG_DEBUG("Routing table update message queued for transmission");
    return Result::Success();
}

AddressType NetworkService::FindNextHop(AddressType destination) const {
    std::lock_guard<std::mutex> lock(network_mutex_);

    AddressType best = routing_table_->FindNextHop(destination);

    // No slot table yet (discovery phase) — use routing table as-is
    if (slot_scheduler_->GetSlotCount() == 0 || best == 0) {
        return best;
    }

    const bool best_is_tdma = slot_scheduler_->IsTDMANeighbor(best);
    const bool best_uni = routing_table_->HasUnidirectionalRisk(best);

    // Fast path: best next_hop is directly usable.
    if (best_is_tdma && !best_uni) {
        return best;
    }

    // Scan nodes once to collect:
    //   - the cost of the route that `best` represents (so we can
    //     apply a unidirectional penalty to it)
    //   - the best fallback candidate with TDMA reachability and no
    //     unidirectional risk.
    // The table holds one entry per destination. The entries of this
    // destination are copied out, a few at most, because the checks below
    // call back into the routing table.
    struct Matches {
        AddressType destination = 0;
        size_t count = 0;
        std::array<NetworkNodeRoute, 4> nodes;
    } matches;

    matches.destination = destination;
    routing_table_->ForEachNode([&matches](const NetworkNodeRoute& node) {
        if (node.routing_entry.destination == matches.destination &&
            node.is_active && matches.count < matches.nodes.size()) {
            matches.nodes[matches.count++] = node;
        }
    });
    const std::span<const NetworkNodeRoute> nodes(matches.nodes.data(),
                                                  matches.count);
    uint16_t best_cost = UINT16_MAX;
    AddressType fallback = 0;
    uint16_t fallback_cost = UINT16_MAX;
    uint8_t fallback_hops = UINT8_MAX;

    for (const auto& node : nodes) {
        if (node.routing_entry.destination != destination || !node.is_active) {
            continue;
        }
        const uint16_t cost =
            types::protocols::lora_mesh::NetworkNodeRoute::CalculateRouteCost(
                node.routing_entry.hop_count, node.routing_entry.link_quality);
        if (node.next_hop == best && cost < best_cost) {
            best_cost = cost;
        }
        if (slot_scheduler_->IsTDMANeighbor(node.next_hop) &&
            !routing_table_->HasUnidirectionalRisk(node.next_hop)) {
            if (cost < fallback_cost ||
                (cost == fallback_cost &&
                 node.routing_entry.hop_count < fallback_hops)) {
                fallback_cost = cost;
                fallback_hops = node.routing_entry.hop_count;
                fallback = node.next_hop;
            }
        }
    }

    // A next_hop that isn't a TDMA neighbour at all has no slot to
    // transmit on — it must be replaced unconditionally if an
    // alternative exists.
    if (!best_is_tdma) {
        if (fallback != 0) {
            LOG_WARNING(
                "Next hop 0x%04X for dest 0x%04X is unreachable "
                "(non-TDMA), using 0x%04X instead",
                best, destination, fallback);
            return fallback;
        }
        LOG_WARNING(
            "Next hop 0x%04X for dest 0x%04X is unreachable "
            "(non-TDMA) and no valid alternative found, using as last resort",
            best, destination);
        return best;
    }

    // `best` is a TDMA neighbour with unidirectional risk. Instead of
    // excluding it outright, penalise its ETX cost by a factor and
    // compare against the best fallback. This prevents a transient
    // false-positive unidirectional flag from steering traffic into a
    // multi-hop detour when the direct link is still the best option.
    const uint32_t kUnidirectionalCostPenalty = 4;
    const uint16_t best_effective = static_cast<uint16_t>(
        std::min(static_cast<uint32_t>(best_cost) * kUnidirectionalCostPenalty,
                 static_cast<uint32_t>(UINT16_MAX)));

    if (fallback != 0 && fallback_cost < best_effective) {
        LOG_WARNING(
            "Next hop 0x%04X for dest 0x%04X penalised "
            "(uni=1 cost=%u penalised=%u) vs fallback 0x%04X cost=%u",
            best, destination, best_cost, best_effective, fallback,
            fallback_cost);
        return fallback;
    }

    LOG_DEBUG(
        "Next hop 0x%04X for dest 0x%04X kept despite unidirectional risk "
        "(cost=%u penalised=%u fallback_cost=%u)",
        best, destination, best_cost, best_effective, fallback_cost);
    return best;
}

bool NetworkService::UpdateRouteEntry(AddressType source,
                                      AddressType destination,
                                      uint8_t hop_count, uint8_t link_quality,
                                      uint8_t allocated_data_slots,
                                      uint8_t capabilities) {
    // Add 1 to hop count to account for the hop through this node
    uint8_t actual_hop_count = hop_count + 1;

    // Check hop limit
    if (actual_hop_count > config_.max_hops) {
        return false;
    }

    std::lock_guard<std::mutex> lock(network_mutex_);

    uint32_t current_time = GetRTOS().getTickCount();

    // Delegate to routing table implementation
    bool route_changed = routing_table_->UpdateRoute(
        source, destination, actual_hop_count, link_quality,
        allocated_data_slots, capabilities, current_time);

    if (route_changed) {
        UpdateNetworkTopology();
    }

    return route_changed;
}

void NetworkService::SetRouteUpdateCallback(RouteUpdateCallback callback) {
    route_update_callback_ = callback;
}

void NetworkService::SetDataReceivedCallback(DataReceivedCallback callback) {
    data_received_callback_ = callback;
}

void NetworkService::SetLocalNodeCapabilities(uint8_t capabilities) {
    std::lock_guard<std::mutex> lock(network_mutex_);

    // Check if capabilities actually changed
    if (local_capabilities_ == capabilities) {
        return;  // No change
    }

    // Store local capabilities in dedicated field
    local_capabilities_ = capabilities;

    LOG_INFO("Updated local node capabilities to 0x%02X", capabilities);
}

uint8_t NetworkService::GetLocalNodeCapabilities() const {
    std::lock_guard<std::mutex> lock(network_mutex_);
    // Return from dedicated field, not routing table
    return local_capabilities_;
}

void NetworkService::SetLocalAllocatedDataSlots(uint8_t data_slots) {
    std::lock_guard<std::mutex> lock(network_mutex_);

    // Check if data slots actually changed
    if (local_allocated_data_slots_ == data_slots) {
        return;  // No change
    }

    local_allocated_data_slots_ = data_slots;
    MarkSlotTableDirty();
    LOG_INFO("Updated local node data slots to %d", data_slots);
}

uint8_t NetworkService::GetNodeCapabilities(AddressType node_address) const {
    std::lock_guard<std::mutex> lock(network_mutex_);

    // Check if requesting local node capabilities
    if (node_address == node_address_) {
        return local_capabilities_;
    }

    auto node = routing_table_->FindNode(node_address);
    return node ? node->routing_entry.capabilities : 0;
}

Result NetworkService::StartDiscovery(uint32_t discovery_timeout_ms) {
    // Reset discovery state
    network_found_ = false;
    network_creator_ = false;

    // Clear any previous sponsor selection for fresh discovery
    if (selected_sponsor_ != 0) {
        LOG_INFO("Clearing previous sponsor 0x%04X for fresh discovery",
                 selected_sponsor_);
        selected_sponsor_ = 0;
    }

    const bool resume_as_manager = std::exchange(resume_as_manager_, false);
    if (resume_as_manager && manager_resume_listen_ms_ == 0) {
        return ResumeNetworkAsManager();
    }

    // Handle NETWORK_MANAGER role - skip discovery, create network immediately
    if (node_role_ == NodeRole::NETWORK_MANAGER && !resume_as_manager) {
        LOG_INFO("Node role is NETWORK_MANAGER, creating network immediately");
        return CreateNetwork();
    }

    // Set protocol state
    SetState(ProtocolState::DISCOVERY);
    if (security_engine_) {
        // The boot number of the first join request is written now, while
        // the node follows no schedule
        security_engine_->PrepareChallenge();
    }

    // Set the slot allocation for discovery
    SetDiscoverySlots();

    // Record discovery start time
    discovery_start_time_ = GetRTOS().getTickCount();
    nm_election_start_ms_.reset();

    // A warm-restarted manager first listens for its network: if another
    // manager took it over meanwhile, the node joins it instead of resuming
    if (resume_as_manager) {
        manager_resume_deadline_ms_ =
            discovery_start_time_ + manager_resume_listen_ms_;
        LOG_INFO("Warm restart: listening %" PRIu32
                 " ms for network 0x%04X before resuming "
                 "it as manager",
                 manager_resume_listen_ms_, network_id_.load());
    }

    LOG_INFO("Starting network discovery, timeout: %" PRIu32
             " ms, current time: %" PRIu32 " ms",
             discovery_timeout_ms, discovery_start_time_);

    // Start discovery process
    // return PerformDiscovery(discovery_timeout_ms);
    return Result::Success();
}

storage::NetworkSnapshot NetworkService::CaptureSnapshot() const {
    storage::NetworkSnapshot snapshot;
    snapshot.node_address = node_address_;
    snapshot.was_network_manager = (state_ == ProtocolState::NETWORK_MANAGER);
    snapshot.network_id = network_id_.load();
    snapshot.last_sequence = message_cache_.LastSeq();
    snapshot.stream_epoch = reliable_messaging_->GetStreamEpoch();
    snapshot.network_depth = current_network_depth_;
    snapshot.superframe_duration_ms =
        superframe_service_ ? superframe_service_->GetSuperframeDuration() : 0;
    snapshot.interleaved_data_band =
        data_band_order_in_use_ == DataBandOrder::INTERLEAVED;
    if (!snapshot.was_network_manager) {
        return snapshot;
    }

    // One slot per member and one member per slot; the manager owns slot 0
    std::bitset<256> used_indices;
    used_indices.set(0);
    auto add_member = [&](AddressType address, uint8_t index) {
        if (address == node_address_ || !IsUnicastAddress(address) ||
            index >= config_.slots.max_network_nodes ||
            used_indices.test(index)) {
            return;
        }
        for (const auto& reservation : snapshot.reservations) {
            if (reservation.address == address) {
                return;
            }
        }
        used_indices.set(index);
        snapshot.reservations.push_back({address, index});
    };

    routing_table_->ForEachNode([&](const NetworkNodeRoute& node) {
        add_member(node.GetAddress(), node.control_slot_index);
    });
    std::lock_guard<std::mutex> lock(reservations_mutex_);
    for (const auto& reservation : control_slot_reservations_) {
        add_member(reservation.address, reservation.control_slot_index);
    }
    return snapshot;
}

Result NetworkService::ApplySnapshot(const storage::NetworkSnapshot& snapshot) {
    if (snapshot.node_address != node_address_) {
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "Snapshot was taken by another node");
    }

    // Skip past every number neighbours may still cache, including numbers
    // used after the snapshot was taken
    message_cache_.RestoreLastSeq(
        static_cast<uint8_t>(snapshot.last_sequence + MessageCache::kCapacity));

    // The sequence streams start anew: the epoch after the stored one tells
    // their messages from those of the previous run
    reliable_messaging_->SetStreamEpoch(
        static_cast<uint8_t>(snapshot.stream_epoch + 1));

    const uint64_t superframe_ms = snapshot.superframe_duration_ms;
    if (snapshot.was_network_manager && snapshot.network_id != 0 &&
        node_role_ != NodeRole::NODE_ONLY) {
        network_id_ = snapshot.network_id;
        resume_as_manager_ = true;
        manager_resume_listen_ms_ = static_cast<uint32_t>(std::min<uint64_t>(
            superframe_ms * kManagerResumeListenPercent / 100, UINT32_MAX));

        const uint32_t expires_at_ms =
            GetRTOS().getTickCount() + config_.node_timeout_ms;
        std::lock_guard<std::mutex> lock(reservations_mutex_);
        control_slot_reservations_.clear();
        for (const auto& reservation : snapshot.reservations) {
            if (reservation.control_slot_index <
                config_.slots.max_network_nodes) {
                control_slot_reservations_.push_back(
                    {reservation.address, reservation.control_slot_index,
                     expires_at_ms});
            }
        }
        LOG_INFO(
            "Warm restart: resuming network 0x%04X as manager, holding %zu "
            "member control slots",
            snapshot.network_id, control_slot_reservations_.size());
    } else if (!snapshot.was_network_manager && superframe_ms > 0) {
        // A member keeps the order its manager announced. A manager lays
        // the band out in its configured order.
        data_band_order_in_use_ = snapshot.interleaved_data_band
                                      ? DataBandOrder::INTERLEAVED
                                      : DataBandOrder::ASCENDING;
        // The network comes back hop by hop: each relay must rejoin before
        // the nodes behind it hear a beacon again
        const uint64_t hops = static_cast<uint64_t>(snapshot.network_depth) + 2;
        warm_discovery_extension_ms_ = static_cast<uint32_t>(std::min<uint64_t>(
            hops * kWarmDiscoverySuperframesPerHop * superframe_ms,
            UINT32_MAX));
        LOG_INFO("Warm restart: waiting up to %" PRIu32
                 " extra ms for network 0x%04X before "
                 "forming a new one",
                 warm_discovery_extension_ms_, snapshot.network_id);
    }
    return Result::Success();
}

std::optional<storage::ResumeSnapshot> NetworkService::CaptureResumeSnapshot()
    const {
    const AddressType manager = network_manager_;
    if (state_ != ProtocolState::NORMAL_OPERATION || manager == 0 ||
        manager == node_address_) {
        return std::nullopt;
    }

    storage::ResumeSnapshot snapshot;
    snapshot.network = CaptureSnapshot();

    storage::MemberState& member = snapshot.member;
    member.network_manager = manager;
    member.slots_per_superframe = number_of_slots_per_superframe_;
    member.beacon_node_count = beacon_node_count_;
    member.control_slot_index = my_control_slot_index_;
    member.allocated_data_slots = local_allocated_data_slots_;
    member.table_version = table_version_;
    member.last_sync_time_ms = last_sync_time_;
    member.last_sync_beacon_ms = last_sync_beacon_received_.value_or(0);
    member.last_route_cleanup_ms = last_cleanup_time_;
    member.light_sleep_clock = light_sleep_clock_;
    member.deep_sleep_clock = deep_sleep_clock_;
    member.schedule_offset_ms = static_cast<int16_t>(
        std::clamp<int32_t>(schedule_offset_ms_, INT16_MIN, INT16_MAX));

    snapshot.schedule = slot_scheduler_->GetSchedule();
    routing_table_->ForEachNode(
        [&](const NetworkNodeRoute& node) { snapshot.routes.push_back(node); });
    reliable_messaging_->CaptureResumeState(snapshot);
    snapshot.seen_messages =
        message_cache_.GetSeenMessages(GetRTOS().getTickCount());
    return snapshot;
}

Result NetworkService::ApplyResumeSnapshot(
    const storage::ResumeSnapshot& snapshot) {
    if (snapshot.network.node_address != node_address_) {
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "Snapshot was taken by another node");
    }
    if (node_role_ == NodeRole::NETWORK_MANAGER) {
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "A network manager does not resume as a member");
    }
    if (!IsResumeSnapshotUsable(snapshot)) {
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "Invalid resume snapshot");
    }
    Result result = reliable_messaging_->ApplyResumeState(snapshot);
    if (!result) {
        return result;
    }
    message_cache_.RestoreSeenMessages(snapshot.seen_messages);
    message_cache_.RestoreLastSeq(snapshot.network.last_sequence);

    const storage::MemberState& member = snapshot.member;
    {
        std::lock_guard<std::mutex> lock(network_mutex_);
        network_id_ = snapshot.network.network_id;
        network_manager_ = member.network_manager;
        network_found_ = true;
        network_creator_ = false;
        is_synchronized_ = true;
        selected_sponsor_ = 0;
        current_network_depth_ = snapshot.network.network_depth;
        data_band_order_in_use_ = snapshot.network.interleaved_data_band
                                      ? DataBandOrder::INTERLEAVED
                                      : DataBandOrder::ASCENDING;
        number_of_slots_per_superframe_ = member.slots_per_superframe;
        beacon_node_count_ = member.beacon_node_count;
        my_control_slot_index_ = member.control_slot_index;
        local_allocated_data_slots_ = member.allocated_data_slots;
        table_version_ = member.table_version;
        last_sync_time_ = member.last_sync_time_ms;
        // A snapshot stores 0 for a member that holds no beacon time
        if (member.last_sync_beacon_ms != 0) {
            last_sync_beacon_received_ = member.last_sync_beacon_ms;
        } else {
            last_sync_beacon_received_.reset();
        }
        last_cleanup_time_ = member.last_route_cleanup_ms;
        light_sleep_clock_ = member.light_sleep_clock;
        deep_sleep_clock_ = member.deep_sleep_clock;
        schedule_offset_ms_ = member.schedule_offset_ms;
        no_received_sync_beacon_count_ = 0;
        sync_beacon_outstanding_ = false;
        pending_slot_table_rebuild_ = false;

        routing_table_->Clear();
        for (const auto& route : snapshot.routes) {
            routing_table_->AddNode(route);
        }
    }
    ResetJoinRetryState();

    result = superframe_service_->UpdateSuperframeConfig(
        snapshot.timing.total_slots, snapshot.timing.slot_duration_ms, false);
    if (!result) {
        return result;
    }
    // The node follows the schedule it slept with; a change it was waiting
    // for is applied at the next rebuild, as if it had not slept
    slot_scheduler_->RestoreSchedule(snapshot.schedule);
    awaiting_resync_ = true;
    // Only a settled member deep-sleeps
    settled_superframes_ = kSettleSuperframes;
    beacons_since_join_ = kJoinAnnounceBeacons;
    SetState(ProtocolState::NORMAL_OPERATION);
    LOG_INFO(
        "Resumed membership of network 0x%04X: manager 0x%04X, control slot "
        "%u, %zu routes",
        snapshot.network.network_id, member.network_manager,
        member.control_slot_index, snapshot.routes.size());
    return Result::Success();
}

bool NetworkService::IsMemberControlSlotIndex(uint8_t index,
                                              uint8_t network_depth) const {
    if (index == 0 || index == 0xFF) {
        return false;
    }
    if (index >= config_.slots.max_network_nodes) {
        return false;
    }
    // One sync slot per hop layer precedes the control band
    return static_cast<size_t>(network_depth) + 1 + index < kMaxSuperframeSlots;
}

bool NetworkService::IsResumeSnapshotUsable(
    const storage::ResumeSnapshot& snapshot) const {
    const bool usable =
        storage::ResumeSnapshotCodec::IsValid(snapshot) &&
        snapshot.routes.size() <= config_.slots.max_network_nodes &&
        IsMemberControlSlotIndex(snapshot.member.control_slot_index,
                                 snapshot.network.network_depth);
    if (!usable) {
        CountRangeCheckFailure(RangeCheckFailure::kResumeSnapshot);
    }
    return usable;
}

const char* NetworkService::GetDeepSleepBlocker() const {
    if (state_ != ProtocolState::NORMAL_OPERATION) {
        return "not in normal operation";
    }
    const AddressType manager = network_manager_;
    if (manager == 0 || manager == node_address_) {
        return "not a member";
    }
    if (const char* hold = GetSleepHold()) {
        return hold;
    }
    if (no_received_sync_beacon_count_ != 0) {
        return "missed sync beacons";
    }
    if (!HeardSyncBeaconThisSuperframe()) {
        return "no sync beacon in this superframe";
    }
    return nullptr;
}

void NetworkService::ResumeOpenReliableMessages(
    const storage::ResumeSnapshot& snapshot) {
    reliable_messaging_->ResumeOpenMessages(snapshot);
}

void NetworkService::AbandonOpenReliableMessages(
    const storage::ResumeSnapshot& snapshot) {
    reliable_messaging_->AbandonOpenMessages(snapshot);
}

void NetworkService::RecordSleepForCalibration(power::SleepKind kind,
                                               uint32_t slept_ms) {
    if (kind == power::SleepKind::LIGHT) {
        sleep_tally_.light_ms += slept_ms;
    } else {
        sleep_tally_.deep_ms += slept_ms;
    }
    sleep_tally_.woke_at_ms = GetRTOS().getTickCount();
    if (kind == power::SleepKind::LIGHT) {
        timing_light_slept_ms_ += slept_ms;
        if (security_engine_) {
            // A join request that waits for its answer is timed by this
            // clock too
            security_engine_->AddProofWaitDrift(security::ClockDriftUs(
                0, slept_ms, SleepClockPpm(power::SleepKind::LIGHT)));
        }
    } else {
        // The tick counter of a node that woke from deep sleep starts
        // again, so the sleep is booked on its own
        const uint64_t booked =
            static_cast<uint64_t>(timing_deep_drift_us_) +
            security::ClockDriftUs(0, slept_ms,
                                   SleepClockPpm(power::SleepKind::DEEP));
        timing_deep_drift_us_ =
            static_cast<uint32_t>(std::min<uint64_t>(booked, UINT32_MAX));
        timing_mark_ms_ = GetRTOS().getTickCount();
        timing_light_slept_ms_ = 0;
    }
}

uint32_t NetworkService::SleepClockPpm(power::SleepKind kind) const {
    const bool calibrated = GetSleepClockCalibration(kind).IsCalibrated();
    return calibrated ? config_.sleep_clock_calibrated_ppm
                      : config_.sleep_clock_ppm;
}

security::BeaconTiming NetworkService::MakeBeaconTiming(
    const SyncBeaconMessage& sync_beacon, uint32_t reception_timestamp) const {
    security::BeaconTiming timing;
    const uint32_t time_on_air_ms = CalculateTimeOnAir(
        static_cast<uint8_t>(sync_beacon.GetTotalSize() + BeaconTagSize()));
    timing.start_ms = sync_beacon.CalculateOriginalTiming(reception_timestamp) -
                      time_on_air_ms;
    timing.duration_ms = sync_beacon.GetSuperframeDuration();
    timing.slot_ms =
        superframe_service_ ? superframe_service_->GetSlotDuration() : 0;
    timing.guard_ms = config_.guard_time_ms;
    // Honest error of this node's clock since the last beacon it followed
    const uint32_t elapsed_ms = GetRTOS().getTickCount() - timing_mark_ms_;
    const uint32_t slept_ms = std::min(timing_light_slept_ms_, elapsed_ms);
    const uint64_t drift_us =
        static_cast<uint64_t>(security::ClockDriftUs(
            elapsed_ms - slept_ms, slept_ms,
            SleepClockPpm(power::SleepKind::LIGHT), awake_clock_ppm_)) +
        timing_deep_drift_us_;
    timing.drift_us =
        static_cast<uint32_t>(std::min<uint64_t>(drift_us, UINT32_MAX));
    return timing;
}

void NetworkService::BookTimingDriftBeforeSleep() {
    if (!security_engine_ || !superframe_service_) {
        return;
    }
    const uint32_t elapsed_ms = GetRTOS().getTickCount() - timing_mark_ms_;
    const uint32_t slept_ms = std::min(timing_light_slept_ms_, elapsed_ms);
    security_engine_->AddTimingDrift(
        security::ClockDriftUs(elapsed_ms - slept_ms, slept_ms,
                               SleepClockPpm(power::SleepKind::LIGHT),
                               awake_clock_ppm_) +
        timing_deep_drift_us_);
    RestartTimingStep();
}

void NetworkService::RenewTimingBudgetIfDue() {
    if (!security_engine_ || !superframe_service_ ||
        state_ != ProtocolState::NORMAL_OPERATION) {
        timing_renewal_.Reset();
        superframes_since_timing_proof_ = 0;
        return;
    }
    if (superframes_since_timing_proof_ < UINT32_MAX) {
        ++superframes_since_timing_proof_;
    }
    const uint32_t slot_ms = superframe_service_->GetSlotDuration();
    if (!security_engine_->TimingRenewalWanted(slot_ms)) {
        timing_renewal_.Reset();
        return;
    }
    // The first request waits for the superframe that is this node's turn.
    // Its repetitions wait for that turn too while turns are in use, and
    // follow the retry schedule otherwise.
    if (!timing_renewal_.pending() &&
        !security_engine_->TimingRenewalAskNow(
            slot_ms, my_control_slot_index_, superframes_since_timing_proof_)) {
        return;
    }
    if (!timing_renewal_.RequestNow(security_engine_->TimingRenewalTurn(
            slot_ms, my_control_slot_index_, beacon_node_count_,
            superframes_since_timing_proof_))) {
        return;
    }
    const std::optional<uint32_t> challenge =
        security_engine_->NewJoinChallenge();
    if (!challenge) {
        return;
    }
    const auto bytes = security::EncodeChallenge(*challenge);
    const std::vector<uint8_t> additional_info(bytes.begin(), bytes.end());
    // The node whose beacon this node follows hears the request on its
    // first hop: it is nearer to the manager by one beacon hop, which the
    // answer must show. The next hop of the route can be a node at the
    // same distance.
    AddressType sponsor = followed_beacon_source_;
    if (sponsor == 0 || sponsor == node_address_) {
        sponsor = routing_table_->FindNextHop(network_manager_);
    }
    if (sponsor == 0) {
        sponsor = network_manager_;
    }
    auto join_request = JoinRequestMessage::Create(
        network_manager_, node_address_, config_.slots.default_data_slots,
        additional_info, sponsor, sponsor);
    if (!join_request ||
        !EnqueueForTransmission(SlotAllocation::SlotType::DISCOVERY_TX,
                                *join_request)) {
        return;
    }
    security_engine_->CountRenewalAsked();
    timing_renewal_.RequestSent(node_address_);
    LOG_INFO("Timing budget: renewal requested through 0x%04X", sponsor);
}

void NetworkService::RestartTimingStep() {
    timing_mark_ms_ = GetRTOS().getTickCount();
    timing_light_slept_ms_ = 0;
    timing_deep_drift_us_ = 0;
}

void NetworkService::ApplyTimingProof() {
    if (!security_engine_ || !superframe_service_) {
        return;
    }
    const std::optional<security::ProvenTiming> proof =
        security_engine_->TakeTimingProof();
    if (!proof) {
        return;
    }
    RestartTimingStep();
    const int64_t signed_lateness_ms = proof->lateness_ms;
    const uint32_t lateness_ms = static_cast<uint32_t>(
        signed_lateness_ms < 0 ? -signed_lateness_ms : signed_lateness_ms);
    if (lateness_ms < config_.guard_time_ms / 2) {
        // Near enough: the schedule stays, as after a beacon with a small
        // correction
        security_engine_->KeepScheduleAfterProof(GetSecuritySchedule(),
                                                 proof->lateness_ms);
        LOG_INFO("Timing proof: schedule was %" PRId32 " ms late, kept",
                 proof->lateness_ms);
        return;
    }
    // The schedule moves to the sponsor's: the superframe that holds this
    // moment and the slot inside it
    const uint32_t duration_ms = superframe_service_->GetSuperframeDuration();
    const uint32_t slot_ms = superframe_service_->GetSlotDuration();
    if (duration_ms == 0 || slot_ms == 0) {
        return;
    }
    const uint32_t now = GetRTOS().getTickCount();
    int64_t inside = static_cast<int64_t>(static_cast<int32_t>(
                         now - proof->superframe_start_ms)) %
                     static_cast<int64_t>(duration_ms);
    if (inside < 0) {
        inside += duration_ms;
    }
    const uint32_t start_ms = now - static_cast<uint32_t>(inside);
    LOG_INFO("Timing proof: schedule was %" PRId32 " ms late, moved",
             proof->lateness_ms);
    superframe_service_->StopSuperframe();
    Result sync_result = superframe_service_->SynchronizeWith(
        start_ms, static_cast<uint16_t>(inside / slot_ms));
    if (!sync_result) {
        LOG_WARNING("Timing proof: schedule not moved: %s",
                    sync_result.GetErrorMessage().c_str());
    } else {
        superframe_service_->DoNotUpdateStartTimeOnNewSuperframe();
    }
    Result start_result = superframe_service_->StartSuperframe();
    if (!start_result) {
        LOG_ERROR("Timing proof: superframe not started: %s",
                  start_result.GetErrorMessage().c_str());
    }
    if (!sync_result) {
        security_engine_->KeepScheduleAfterProof(GetSecuritySchedule(),
                                                 proof->lateness_ms);
    }
}

void NetworkService::RecordSleepClockDrift(int32_t drift_ms) {
    const SleepTally tally = std::exchange(sleep_tally_, {});
    const uint32_t slept_ms = tally.light_ms + tally.deep_ms;
    if (slept_ms == 0) {
        return;
    }
    // A missed beacon, or a long time awake, puts the network's own drift
    // into what the schedule moved
    if (no_received_sync_beacon_count_ > 0) {
        LOG_DEBUG(
            "Sleep clock: no sample, a beacon was missed since the sleep");
        return;
    }
    const uint32_t awake_ms = GetRTOS().getTickCount() - tally.woke_at_ms;
    if (superframe_service_ &&
        awake_ms > superframe_service_->GetSuperframeDuration() / 2) {
        LOG_DEBUG("Sleep clock: no sample, awake %" PRIu32
                  " ms since the sleep",
                  awake_ms);
        return;
    }
    // The kind that slept longer takes the sample; the other one is taken as
    // corrected by its own estimate
    const bool light = tally.light_ms >= tally.deep_ms;
    power::SleepClockCalibration& clock =
        light ? light_sleep_clock_ : deep_sleep_clock_;
    const uint32_t sampled_ms = light ? tally.light_ms : tally.deep_ms;
    // Only what the schedule moved since the last beacon is the clock's error
    const int32_t sleep_error_ms = drift_ms - schedule_offset_ms_;
    clock.AddSample(sleep_error_ms, sampled_ms);
    LOG_INFO("Sleep clock: %" PRId32 " ms off after %" PRIu32
             " ms of %s sleep, error now %" PRId32
             " ppm (%u "
             "samples)",
             sleep_error_ms, sampled_ms, light ? "light" : "deep",
             clock.GetPpm(), clock.GetSamples());
}

const char* NetworkService::GetSleepHold() const {
    const ProtocolState state = state_;
    if (state == ProtocolState::NETWORK_MANAGER) {
        if (!pending_joins_.empty() ||
            message_queue_service_->HasMessage(MessageType::JOIN_RESPONSE)) {
            return "answering a join";
        }
        return nullptr;
    }
    if (state != ProtocolState::NORMAL_OPERATION) {
        return "not joined";
    }
    if (settled_superframes_ < kSettleSuperframes) {
        return "settling after joining";
    }
    if (timing_renewal_.StayAwake()) {
        // The answer to a timing renewal is timed on the tick counter, so
        // the node stays awake for it
        return "renewing the timing proof";
    }
    if (relayed_joiner_ != 0 &&
        !utils::TimeReached(GetRTOS().getTickCount(), relay_hold_until_ms_)) {
        const auto joiner = routing_table_->FindNode(relayed_joiner_);
        if (!joiner || !joiner->is_active) {
            return "relaying a join";
        }
    }
    return nullptr;
}

void NetworkService::HoldSleepForRelayedJoin(AddressType joiner) {
    // The rest of this superframe and the next one: the response and one
    // retry of the joiner
    const uint32_t superframe_ms =
        superframe_service_ ? superframe_service_->GetSuperframeDuration() : 0;
    const uint32_t superframe_start =
        GetRTOS().getTickCount() -
        (superframe_service_
             ? superframe_service_->GetTimeSinceSuperframeStart()
             : 0);
    relayed_joiner_ = joiner;
    relay_hold_until_ms_ = superframe_start + 2 * superframe_ms;
}

void NetworkService::RetireExpiredHolds() {
    const uint32_t now = GetRTOS().getTickCount();
    if (relayed_joiner_ != 0 && utils::TimeReached(now, relay_hold_until_ms_)) {
        relayed_joiner_ = 0;
    }
    // The pause is followed by the superframes in which a node between two
    // join rounds keeps discovering
    if (join_holdoff_until_ms_ &&
        utils::TimeReached(
            now, *join_holdoff_until_ms_ + kJoinResumeGraceSuperframes *
                                               join_refused_superframe_ms_)) {
        join_holdoff_until_ms_.reset();
    }
}

bool NetworkService::HeardSyncBeaconThisSuperframe() const {
    if (!superframe_service_) {
        return false;
    }
    return ReceivedSyncBeaconWithin(
        superframe_service_->GetTimeSinceSuperframeStart() +
        superframe_service_->GetSuperframeDuration() / 2);
}

bool NetworkService::MayTransmitInDataSlots() const {
    if (state_ != ProtocolState::NORMAL_OPERATION) {
        return true;
    }
    return layout_unsettled_beacons_ == 0 || HeardSyncBeaconThisSuperframe();
}

bool NetworkService::ReceivedSyncBeaconWithin(uint32_t window_ms) const {
    if (!last_sync_beacon_received_) {
        return false;
    }
    return GetRTOS().getTickCount() - *last_sync_beacon_received_ <= window_ms;
}

std::optional<uint32_t> NetworkService::GetConfirmedScheduleAgeMs() const {
    if (open_superframe_) {
        // The slots this node sleeps in are listened to for frames of
        // senders that keep another time
        return std::nullopt;
    }
    if (state_ == ProtocolState::NETWORK_MANAGER) {
        if (!superframe_service_) {
            return std::nullopt;
        }
        return superframe_service_->GetTimeSinceSuperframeStart();
    }
    if (state_ != ProtocolState::NORMAL_OPERATION || awaiting_resync_ ||
        listening_widened_ || no_received_sync_beacon_count_ > 0 ||
        beacons_since_join_ == 0 || !last_sync_beacon_received_) {
        return std::nullopt;
    }
    return GetRTOS().getTickCount() - *last_sync_beacon_received_;
}

uint32_t NetworkService::GetManagerResumeDelayRemaining() const {
    if (!manager_resume_deadline_ms_) {
        return 0;
    }
    const uint32_t now = GetRTOS().getTickCount();
    if (utils::TimeReached(now, *manager_resume_deadline_ms_)) {
        return 1;
    }
    return *manager_resume_deadline_ms_ - now;
}

Result NetworkService::ResumeNetworkAsManager() {
    LOG_INFO("Warm restart: resuming network 0x%04X as manager",
             network_id_.load());
    return CreateNetwork();
}

void NetworkService::HoldControlSlotsOfRemovedNodes(
    const std::vector<ControlSlotReservation>& indexed_nodes) {
    std::lock_guard<std::mutex> lock(reservations_mutex_);
    for (const auto& held : indexed_nodes) {
        if (routing_table_->FindNode(held.address)) {
            continue;
        }
        const bool known =
            std::any_of(control_slot_reservations_.begin(),
                        control_slot_reservations_.end(),
                        [&](const ControlSlotReservation& reservation) {
                            return reservation.address == held.address;
                        });
        if (!known) {
            LOG_INFO(
                "Holding control slot %d for 0x%04X, whose routing entry "
                "timed out",
                held.control_slot_index, held.address);
            control_slot_reservations_.push_back(held);
        }
    }
}

bool NetworkService::PruneControlSlotReservations() {
    const uint32_t now = GetRTOS().getTickCount();
    std::lock_guard<std::mutex> lock(reservations_mutex_);
    const size_t before = control_slot_reservations_.size();
    control_slot_reservations_.erase(
        std::remove_if(
            control_slot_reservations_.begin(),
            control_slot_reservations_.end(),
            [&](const ControlSlotReservation& reservation) {
                if (utils::TimeReached(now, reservation.expires_at_ms)) {
                    LOG_INFO(
                        "Released control slot %d held for 0x%04X: not heard "
                        "for the hold time",
                        reservation.control_slot_index, reservation.address);
                    return true;
                }
                auto node = routing_table_->FindNode(reservation.address);
                return node && node->control_slot_index != 0xFF;
            }),
        control_slot_reservations_.end());
    return control_slot_reservations_.size() != before;
}

uint8_t NetworkService::FindReservedControlSlot(AddressType address) const {
    std::lock_guard<std::mutex> lock(reservations_mutex_);
    for (const auto& reservation : control_slot_reservations_) {
        if (reservation.address == address) {
            return reservation.control_slot_index;
        }
    }
    return 0xFF;
}

uint8_t NetworkService::GetHighestReservedControlSlot() const {
    std::lock_guard<std::mutex> lock(reservations_mutex_);
    uint8_t highest = 0;
    for (const auto& reservation : control_slot_reservations_) {
        highest = std::max(highest, reservation.control_slot_index);
    }
    return highest;
}

Result NetworkService::StartJoining(AddressType /* manager_address */,
                                    uint32_t /* join_timeout_ms */) {
    // Check if already successfully joined a network (in normal operation)
    if (GetState() == ProtocolState::NORMAL_OPERATION) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Already in a network, cannot join");
    }
    // Set protocol state to JOINING
    SetState(ProtocolState::JOINING);
    network_found_ = true;
    network_creator_ = false;
    warm_discovery_extension_ms_ = 0;

    // The retry count is kept across rejoins, so joiners that timed out
    // together come back after different backoffs.
    join_attempt_ = JoinAttempt::kIdle;
    join_backoff_remaining_ = (join_retry_count_ > 0) ? DrawJoinBackoff() : 0;
    join_backoff_remaining_ += rejoin_spread_superframes_;
    rejoin_spread_superframes_ = 0;

    // Record discovery start time
    joining_start_time_ = GetRTOS().getTickCount();

    LOG_INFO("Starting network joining, timeout: %" PRIu32
             " superframes of the network, current time: %" PRIu32 " ms",
             kJoinTimeoutSuperframes, joining_start_time_);

    // Set power-efficient slot allocation for joining
    Result slot_result = SetJoiningSlots();
    if (!slot_result) {
        LOG_ERROR("Failed to set joining slots: %s",
                  slot_result.GetErrorMessage().c_str());
        return slot_result;
    }

    if (join_backoff_remaining_ == 0) {
        ScheduleJoinAttempt();
    }
    return Result::Success();
}

void NetworkService::ScheduleJoinAttempt() {
    uint16_t pairs = IsSponsoredJoin()
                         ? 1
                         : static_cast<uint16_t>(current_network_depth_) + 1;
    join_request_disc_index_ =
        (pairs > 1) ? static_cast<uint8_t>(2 * (GetRTOS().GetRandom() % pairs))
                    : 0;
    join_attempt_ = JoinAttempt::kScheduled;
    LOG_DEBUG("Join request scheduled in discovery slot %d",
              join_request_disc_index_);
}

uint8_t NetworkService::DrawJoinBackoff() const {
    uint8_t exponent =
        std::clamp<uint8_t>(join_retry_count_, 1, kMaxJoinBackoffExponent);
    return static_cast<uint8_t>(GetRTOS().GetRandom() % (1u << exponent));
}

bool NetworkService::HearsManagerDirectly() const {
    const auto manager = routing_table_->FindNode(network_manager_);
    return manager && manager->IsDirectNeighbor();
}

bool NetworkService::IsSponsoredJoin() const {
    return selected_sponsor_ != 0 && selected_sponsor_ != network_manager_;
}

void NetworkService::ResetJoinRetryState() {
    join_retry_count_ = 0;
    join_backoff_remaining_ = 0;
    join_attempt_ = JoinAttempt::kIdle;
}

bool NetworkService::IsNetworkFound() const {
    return network_found_;
}

bool NetworkService::IsNetworkCreator() const {
    return network_creator_;
}

uint32_t NetworkService::DuplicateLifetimeMs() const {
    const uint64_t superframe_ms =
        superframe_service_ ? superframe_service_->GetSuperframeDuration() : 0;
    const uint64_t queue_depth =
        message_queue_service_ ? message_queue_service_->GetMaxQueueSize() : 0;
    const uint64_t initial_ttl = (config_.max_hops > 0)
                                     ? std::min(2u * config_.max_hops, 255u)
                                     : kDefaultTTL;
    // A copy is sent at most initial_ttl times, and before each of them it
    // waits behind at most a full queue that sends one packet per superframe
    return static_cast<uint32_t>(std::min<uint64_t>(
        initial_ttl * queue_depth * superframe_ms, kMaxDuplicateLifetimeMs));
}

Result NetworkService::ProcessReceivedMessage(const BaseMessage& message,
                                              uint32_t reception_timestamp,
                                              float rssi, float snr) {
    LOG_INFO(
        "*** RECEIVED MESSAGE: type 0x%02X from 0x%04X to 0x%04X (my state: "
        "%d, "
        "timestamp: %" PRIu32 ") ***",
        static_cast<unsigned>(message.GetType()), message.GetSource(),
        message.GetDestination(), static_cast<int>(state_.load()),
        reception_timestamp);

    // Only a unicast address identifies a node: a frame from any other
    // source leaves no trace in the routing, delivery or duplicate state
    if (!IsUnicastAddress(message.GetSource())) {
        LOG_WARNING("Dropping frame type 0x%02X from non-unicast source 0x%04X",
                    static_cast<unsigned>(message.GetType()),
                    message.GetSource());
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "Frame source is not a unicast address");
    }

    // The superframe may have changed since the last frame
    message_cache_.SetMaxAgeMs(DuplicateLifetimeMs());

    // Route message to appropriate handler based on type
    switch (message.GetType()) {
        case MessageType::ROUTE_TABLE:
            return ProcessRoutingTableMessage(message, reception_timestamp,
                                              rssi, snr);

        case MessageType::JOIN_REQUEST:
            return ProcessJoinRequest(message, reception_timestamp);

        case MessageType::JOIN_RESPONSE:
            return ProcessJoinResponse(message, reception_timestamp);

        case MessageType::SLOT_REQUEST:
            return ProcessSlotRequest(message, reception_timestamp);

        case MessageType::SLOT_ALLOCATION:
            return ProcessSlotAllocation(message, reception_timestamp);

        case MessageType::SYNC_BEACON:
        case MessageType::SYNC_BEACON_LEGACY:
            return ProcessSyncBeacon(message, reception_timestamp);

        case MessageType::NM_CLAIM:
            return ProcessNMClaim(message);

        case MessageType::DATA:
            return ProcessDataMessage(message, reception_timestamp,
                                      /*reliable=*/false);

        case MessageType::DATA_RELIABLE:
            return ProcessDataMessage(message, reception_timestamp,
                                      /*reliable=*/true);

        case MessageType::ACK:
            return ProcessAckMessage(message);

        case MessageType::DATA_BROADCAST:
            return ProcessBroadcastMessage(message, reception_timestamp);

        case MessageType::DATA_GROUP:
            return reliable_messaging_->ProcessGroupMessage(
                message, reception_timestamp);

        default:
            LOG_WARNING("Unknown message type: %d",
                        static_cast<int>(message.GetType()));
            return Result(LoraMesherErrorCode::kInvalidParameter,
                          "Unknown message type");
    }

    return Result::Success();
}

Result NetworkService::NotifySuperframeOfNetworkChanges() {
    if (!superframe_service_) {
        return Result::Success();  // No superframe service
    }

    // Generate the current
    LOG_DEBUG("Notifying superframe service of network changes");
    return Result::Success();
}

INetworkService::ProtocolState NetworkService::GetState() const {
    return state_;
}

void NetworkService::SetState(ProtocolState state) {
    if (security_engine_ && state == ProtocolState::DISCOVERY) {
        // A node that looks for a network is a member of none
        security_engine_->LeaveNetwork();
    }
    state_ = state;
    LOG_INFO("Network service state changed to %d", static_cast<int>(state));
    if (state_change_callback_) {
        state_change_callback_(state);
    }
}

AddressType NetworkService::GetNetworkManagerAddress() const {
    return network_manager_;
}

void NetworkService::SetNetworkManager(AddressType manager_address) {
    std::lock_guard<std::mutex> lock(network_mutex_);

    if (network_manager_ != manager_address) {
        network_manager_ = manager_address;
        LOG_INFO("Network manager set to 0x%04X", manager_address);

        // Update network manager status for nodes
        uint32_t current_time = GetRTOS().getTickCount();
        routing_table_->SetNetworkManagerFlag(manager_address, current_time);
    }
}

Result NetworkService::Configure(const NetworkConfig& config) {
    // Validate configuration
    if (config.max_hops == 0) {
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "Invalid max_hops");
    }

    if (config.node_address == 0) {
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "Invalid node address");
    }

    // Apply configuration
    {
        std::lock_guard<std::mutex> lock(network_mutex_);
        config_ = config;
        config_.slots = config.slots.Sanitized();
        data_band_order_in_use_ = config_.slots.data_band_order;
    }
    node_address_ = config.node_address;
    node_role_ = config.node_role;
    if (routing_table_) {
        routing_table_->SetLogRoutingCapabilities(
            config.log_routing_capabilities);
        routing_table_->SetMaxNodes(config.slots.max_network_nodes);
        routing_table_->SetMaxHops(config.max_hops);
    }
    ewma_alpha_fixed_ = static_cast<uint8_t>(
        std::clamp(config.link_quality_ewma_alpha, 0.05f, 0.95f) * 256.0f);
    consecutive_missed_for_inactivation_ =
        config.consecutive_missed_for_inactivation;
    min_consecutive_for_reactivation_ = config.min_consecutive_for_reactivation;

    routing_table_->SetLinkQualityParams(ewma_alpha_fixed_,
                                         consecutive_missed_for_inactivation_,
                                         min_consecutive_for_reactivation_);

    LOG_INFO("Network service configured with node address 0x%04X, role: %d",
             node_address_, static_cast<int>(node_role_.load()));

    return Result::Success();
}

const INetworkService::NetworkConfig& NetworkService::GetConfig() const {
    return config_;
}

uint8_t NetworkService::CalculateLinkQuality(AddressType node_address) const {
    return routing_table_->GetLinkQuality(node_address);
}

size_t NetworkService::ComputeBroadcastEntryBytes() const {
    constexpr size_t header_overhead =
        BaseHeader::Size() + RoutingTableHeader::RoutingTableFieldsSize();
    static_assert(LoRaMeshProtocolConfig::kMinPacketSize ==
                      header_overhead + RoutingTableEntry::Size(),
                  "kMinPacketSize must hold a routing frame with one entry");
    return RoutingFrameEntryBytes(
        config_.max_packet_size, config_.frame_overhead, config_.guard_time_ms,
        superframe_service_ ? superframe_service_->GetSlotDuration() : 0,
        [this](uint8_t size) { return CalculateTimeOnAir(size); });
}

size_t NetworkService::ComputeBroadcastSliceCapacity() const {
    return std::min<size_t>(
        ComputeBroadcastEntryBytes() / RoutingTableEntry::Size(),
        RoutingTableMessage::kMaxRoutingEntries);
}

size_t NetworkService::ComputeRotationSteps() const {
    const size_t k = ComputeBroadcastSliceCapacity();
    // Entries with a capability and the others each rotate through their
    // share of a frame, as GetNextBroadcastSlice() lays out a frame
    size_t with_capability = 0;
    size_t without = 0;
    routing_table_->ForEachNode([&](const NetworkNodeRoute& node) {
        if (node.routing_entry.capabilities != 0) {
            with_capability++;
        } else {
            without++;
        }
    });
    if (k == 0 || with_capability + without == 0) {
        return 1;
    }
    if (k == 1) {
        // One entry per frame: both kinds share one rotation
        return with_capability + without;
    }
    const size_t capability_places =
        CapabilityPlacesPerSlice(with_capability, without, k);
    const size_t other_places = k - capability_places;
    const size_t capability_steps =
        capability_places == 0
            ? 0
            : (with_capability + capability_places - 1) / capability_places;
    const size_t other_steps =
        without == 0 ? 0 : (without + other_places - 1) / other_places;
    return std::max<size_t>({1, capability_steps, other_steps});
}

MessagePtr NetworkService::CreateRoutingTableMessage(AddressType destination) {
    std::lock_guard<std::mutex> lock(network_mutex_);

    // Slice the routing table to fit within the current per-frame entry
    // budget. The routing table owns the rotation cursor.
    const size_t slice_capacity = ComputeBroadcastSliceCapacity();
    if (slice_capacity == 0) {
        LOG_ERROR(
            "max_packet_size %u cannot carry a routing fragment "
            "(header overhead exceeds frame)",
            config_.max_packet_size);
        return nullptr;
    }
    // A destination whose entry was sent in full and has not changed goes
    // as a refresh entry, and the bytes that saves carry more destinations
    IRoutingTable::BroadcastFrame& frame = routing_frame_scratch_;
    routing_table_->FillNextBroadcastFrame(node_address_, slice_capacity,
                                           ComputeBroadcastEntryBytes(), frame);
    const std::vector<RoutingTableEntry>& entries = frame.entries;

    // The table version is the sequence of this node: other nodes pass it
    // on with their route to it
    table_version_ = (table_version_ + 1) % 256;

    // Get local capabilities and data slots directly
    uint8_t local_capabilities = local_capabilities_;
    uint8_t local_data_slots = local_allocated_data_slots_;

    auto routing_msg_opt = RoutingTableMessage::Create(
        destination, node_address_, network_manager_, table_version_, entries,
        local_capabilities, local_data_slots, my_control_slot_index_,
        frame.refresh);
    if (!routing_msg_opt) {
        LOG_ERROR("Failed to create routing table message");
        return nullptr;
    }

    RoutingTableMessage routing_msg = std::move(*routing_msg_opt);

    // Keep what the frame says for its RT_TX line, which is written after
    // the frame is handed to the radio
    routing_tx_sent_ = false;
    routing_tx_version_ = kNoRoutingTxLog;
    if (RoutingLogEnabled()) {
        utils::RoutingFrameLogInfo& info = routing_tx_log_.info;
        info.received = false;
        info.peer = destination;
        info.network_manager = network_manager_;
        info.table_version = table_version_;
        info.control_slot_index = my_control_slot_index_;
        info.capabilities = local_capabilities;
        info.data_slots = local_data_slots;
        const size_t count =
            std::min(entries.size(), routing_tx_log_.entries.size());
        std::copy_n(entries.begin(), count, routing_tx_log_.entries.begin());
        routing_tx_log_.count = static_cast<uint8_t>(count);
        const size_t refresh_count =
            std::min(frame.refresh.size(), routing_tx_log_.refresh.size());
        std::copy_n(frame.refresh.begin(), refresh_count,
                    routing_tx_log_.refresh.begin());
        info.refresh = nullptr;
        info.refresh_count = static_cast<uint8_t>(refresh_count);
        routing_tx_version_ = table_version_;
    }

    auto message =
        message_queue_service_->NewMessage(routing_msg.ToBaseMessage());
    if (!message) {
        return nullptr;
    }
    const uint8_t version = table_version_;
    message->SetPreSendCallback([this, version](BaseMessage&) {
        routing_table_->NotifyLocalRoutingBroadcast();
        // Only the frame built last has its entries kept
        if (routing_tx_version_ == version) {
            routing_tx_sent_ = true;
        }
    });
    return message;
}

Result NetworkService::JoinNetwork(AddressType manager_address) {
    // Set network manager
    SetNetworkManager(manager_address);

    // Update state
    SetState(ProtocolState::JOINING);
    network_found_ = true;
    network_creator_ = false;

    // Mark as synchronized
    is_synchronized_ = true;
    last_sync_time_ = GetRTOS().getTickCount();

    LOG_INFO("Joining network with manager 0x%04X", manager_address);

    // Send join request
    return SendJoinRequest(manager_address, config_.slots.default_data_slots);
}

Result NetworkService::SlotTableToSuperframe() {
    if (!superframe_service_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Superframe service not available");
    }

    // TODO: IMPLEMENT THISSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSS
    // auto new_superframe = superframe_service_->CreateSuperframe();
    // if (!new_superframe) {
    //     return Result(LoraMesherErrorCode::kMemoryError,
    //                   "Failed to create superframe");
    // }

    // // Notify superframe service
    // return superframe_service_->UpdateSlotTable(std::move(slot_table));
    return Result(LoraMesherErrorCode::kNotImplemented,
                  "Slot table to superframe conversion not implemented yet");
}

Result NetworkService::CreateNetwork() {
    if (!superframe_service_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Superframe service not available");
    }

    // The manager lays the data band out in its own configured order
    data_band_order_in_use_ = config_.slots.data_band_order;
    if (security_engine_) {
        // The network id is part of what the term is stored for
        if (network_id_ == 0) {
            network_id_ = static_cast<uint16_t>(
                node_address_ ^ (GetRTOS().GetRandom() & 0xFFFF));
            if (network_id_ == 0)
                network_id_ = node_address_;  // never 0
        }
        // The term of the new manager is stored before anything is sent.
        // Without a term the node does not take the role.
        Result term_result = security_engine_->StartTerm(
            network_id_, security::SecurityEngine::Schedule{},
            GetRTOS().getTickCount());
        if (!term_result) {
            LOG_ERROR("Cannot act as network manager: %s",
                      term_result.GetErrorMessage().c_str());
            return term_result;
        }
        // A claim that could not be sealed in its election window belongs
        // to the term that ended
        if (message_queue_service_ &&
            message_queue_service_->HasMessage(MessageType::NM_CLAIM)) {
            message_queue_service_->RemoveMessage(MessageType::NM_CLAIM);
        }
    }

    Result result = superframe_service_->StopSuperframe();
    if (!result.IsSuccess()) {
        LOG_ERROR("Failed to stop superframe: %s",
                  result.GetErrorMessage().c_str());
        return result;
    }

    LOG_INFO("Created new network as manager 0x%04X", node_address_);

    // Ensure election_priority_ is always set so cross-network NM_CLAIM
    // comparisons work correctly even when the node was configured as
    // NETWORK_MANAGER from boot (never went through StartElectionBackoff).
    election_priority_ = ComputeElectionPriority();
    surrendered_in_election_ = false;
    surrender_discovery_retries_ = 0;
    ResetJoinRetryState();

    // A node that was not admitted by the network it heard does not take that
    // network's id: its own network is another one
    if (failed_join_rounds_ > 0) {
        network_id_ = 0;
    }
    ResetJoinRounds();

    // Generate stable network_id_ if not already set (e.g. from a prior beacon)
    if (network_id_ == 0) {
        network_id_ = static_cast<uint16_t>(node_address_ ^
                                            (GetRTOS().GetRandom() & 0xFFFF));
        if (network_id_ == 0)
            network_id_ = node_address_;  // never 0
    }

    // Set ourselves as network manager
    SetNetworkManager(node_address_);

    // Update states
    is_synchronized_ = true;
    last_sync_time_ = GetRTOS().getTickCount();
    network_found_ = true;
    network_creator_ = true;

    // Initialize control slot assignment for NM
    my_control_slot_index_ = 0;  // NM always has slot index 0
    depth_records_.clear();
    shallower_superframes_ = 0;
    shallower_peak_ = 0;

    // Initialize local data slots for network creator
    SetLocalAllocatedDataSlots(config_.slots.default_data_slots);

    superframe_service_->SetSynchronized(true);

    // Update state
    SetState(ProtocolState::NETWORK_MANAGER);

    // Add the network manager node
    // uint8_t current_capabilities = GetLocalNodeCapabilities();
    // NetworkNodeRoute manager_node(node_address_, 100, last_sync_time_, true,
    //                               current_capabilities,
    //                               config_.slots.default_data_slots);
    // if (!routing_table_->AddNode(manager_node)) {
    //     LOG_ERROR("Failed to add network manager node 0x%04X to routing table",
    //               node_address_);
    //     return Result(LoraMesherErrorCode::kInvalidState,
    //                   "Failed to add network manager to routing table");
    // }
    // LOG_INFO("Added network manager node 0x%04X", node_address_);

    // Auto-calculate slot duration from radio ToA parameters
    uint32_t min_slot_duration = CalculateMinSlotDuration();
    if (superframe_service_) {
        LOG_INFO("Auto-calculated slot duration: %" PRIu32
                 " ms "
                 "(ToA(%u)=%" PRIu32 " ms + guard=%" PRIu32 " ms + margin)",
                 min_slot_duration, config_.max_packet_size,
                 CalculateTimeOnAir(config_.max_packet_size),
                 config_.guard_time_ms);
        uint16_t current_slots =
            static_cast<uint16_t>(superframe_service_->GetSuperframeDuration() /
                                  superframe_service_->GetSlotDuration());
        if (current_slots == 0)
            current_slots = ISuperframeService::DEFAULT_DISCOVERY_SLOT_COUNT;
        superframe_service_->UpdateSuperframeConfig(current_slots,
                                                    min_slot_duration, false);
    }

    // Initialize slot table as network manager
    result = UpdateSlotTable();
    if (!result) {
        LOG_ERROR("Failed to update slot table");
        return result;
    }

    result = superframe_service_->StartSuperframe();
    if (!result.IsSuccess()) {
        LOG_ERROR("Failed to start superframe: %s",
                  result.GetErrorMessage().c_str());
        return result;
    }

    if (security_engine_) {
        // The first superframe of the term starts now
        security_engine_->ManagerSuperframeStart(GetSecuritySchedule(),
                                                 GetRTOS().getTickCount());
    }

    return Result::Success();
}

void NetworkService::SetSecurityEngine(security::SecurityEngineHandle engine) {
    security_engine_ = std::move(engine);
    if (security_engine_) {
        security_engine_->SetConfigHash(config_.slots.ConfigHash());
        security_engine_->SetJoinTimeoutSuperframes(kJoinTimeoutSuperframes);
    }
}

security::SecurityEngine::Schedule NetworkService::GetSecuritySchedule() const {
    security::SecurityEngine::Schedule schedule;
    if (!superframe_service_) {
        return schedule;
    }
    schedule.slot_duration_ms = superframe_service_->GetSlotDuration();
    if (schedule.slot_duration_ms != 0) {
        schedule.total_slots =
            static_cast<uint16_t>(superframe_service_->GetSuperframeDuration() /
                                  schedule.slot_duration_ms);
    }
    schedule.superframe_start_ms =
        GetRTOS().getTickCount() -
        superframe_service_->GetTimeSinceSuperframeStart();
    return schedule;
}

Result NetworkService::PerformTimingSynchronization(
    const SyncBeaconMessage& sync_beacon, uint32_t reception_timestamp,
    const std::string& context_name, std::function<void()> pre_start_action) {

    if (!superframe_service_) {
        return Result(
            LoraMesherErrorCode::kInvalidState,
            "Superframe service not available for timing synchronization");
    }

    // The receive tick comes from the protocol with the report latency of
    // the radio taken off (kRxReportLatencyCompMs)
    uint32_t corrected_reception_timestamp = reception_timestamp;

    // Calculate original timing for synchronization using corrected reception timestamp
    uint32_t propagation_delay = sync_beacon.GetPropagationDelay();
    uint32_t time_on_air_ms = CalculateTimeOnAir(
        static_cast<uint8_t>(sync_beacon.GetTotalSize() + BeaconTagSize()));
    uint32_t original_timing =
        sync_beacon.CalculateOriginalTiming(corrected_reception_timestamp);
    uint32_t estimated_nm_time = original_timing - time_on_air_ms;

    LOG_DEBUG(
        "%s sync beacon timing calculation: "
        "reception_time=%" PRIu32 " ms, corrected_reception=%" PRIu32
        " ms, propagation_delay=%" PRIu32
        " "
        "ms, ToA=%" PRIu32
        " ms, "
        "original_timing=%" PRIu32 " ms, estimated_nm_time=%" PRIu32 " ms",
        context_name.c_str(), reception_timestamp,
        corrected_reception_timestamp, propagation_delay, time_on_air_ms,
        original_timing, estimated_nm_time);

    // Update superframe configuration to match network manager
    uint32_t superframe_duration = sync_beacon.GetSuperframeDuration();
    SlotCount total_slots = sync_beacon.GetTotalSlots();
    uint16_t slot_duration = sync_beacon.GetSlotDuration();

    LOG_DEBUG("%s sync beacon timing: duration %" PRIu32
              " ms, slots %d, slot_duration %d ms",
              context_name.c_str(), superframe_duration, total_slots,
              slot_duration);

    // Skip the disruptive stop/sync/start cycle when drift is small and the
    // config is unchanged: the stop/start truncates the active slot. Normal
    // crystal drift (~0.3ms/superframe) is well within the guard_time/2
    // threshold.
    bool config_unchanged =
        (total_slots == number_of_slots_per_superframe_) &&
        (slot_duration == superframe_service_->GetSlotDuration());

    // Offset of the network's superframe from this node's, wrapped to the
    // nearest superframe (positive: this node is ahead)
    std::optional<int32_t> drift;
    if (superframe_service_->IsSynchronized()) {
        const uint32_t current_sf_start =
            GetRTOS().getTickCount() -
            superframe_service_->GetTimeSinceSuperframeStart();
        drift = utils::WrapToPeriod(
            static_cast<int32_t>(estimated_nm_time - current_sf_start),
            superframe_service_->GetSuperframeDuration());
        RecordSleepClockDrift(*drift);
    }

    if (drift && config_unchanged) {
        uint32_t abs_drift = static_cast<uint32_t>(std::abs(*drift));
        uint32_t drift_threshold = config_.guard_time_ms / 2;

        if (abs_drift < drift_threshold) {
            LOG_DEBUG("%s: drift %" PRId32 "ms < threshold %" PRIu32
                      "ms (guard_time/2), skipping "
                      "resync",
                      context_name.c_str(), *drift, drift_threshold);

            schedule_offset_ms_ = *drift;
            schedule_moved_by_beacon_ = false;
            if (pre_start_action) {
                pre_start_action();
            }
            return Result::Success();
        }
    }
    schedule_offset_ms_ = 0;
    schedule_moved_by_beacon_ = true;

    // Stop the superframe now that all radio-dependent computations are done.
    superframe_service_->StopSuperframe();

    // Update superframe configuration
    Result config_result = superframe_service_->UpdateSuperframeConfig(
        total_slots, slot_duration, false);
    if (!config_result.IsSuccess()) {
        LOG_WARNING(
            "Failed to update superframe config from sync beacon in %s: %s",
            context_name.c_str(), config_result.GetErrorMessage().c_str());
    }

    // Calculate current slot at the Network Manager when the beacon was sent
    // Use corrected reception timestamp for consistency with timing calculations
    uint32_t nm_superframe_elapsed =
        corrected_reception_timestamp - estimated_nm_time;
    uint16_t nm_current_slot =
        static_cast<uint16_t>(nm_superframe_elapsed / slot_duration);

    // Synchronize our superframe timing with the Network Manager's timing
    Result sync_result = superframe_service_->SynchronizeWith(estimated_nm_time,
                                                              nm_current_slot);
    if (!sync_result.IsSuccess()) {
        LOG_WARNING("Failed to synchronize superframe timing in %s: %s",
                    context_name.c_str(),
                    sync_result.GetErrorMessage().c_str());
        if (pre_start_action)
            pre_start_action();
        Result sup_start_res = superframe_service_->StartSuperframe();
        if (!sup_start_res.IsSuccess()) {
            LOG_ERROR("Failed to start superframe in %s: %s",
                      context_name.c_str(),
                      sup_start_res.GetErrorMessage().c_str());
            return sup_start_res;
        }

        return sync_result;
    } else {
        LOG_DEBUG(
            "%s: Synchronized superframe with Network Manager timing (slot %d)",
            context_name.c_str(), nm_current_slot);
    }

    superframe_service_->DoNotUpdateStartTimeOnNewSuperframe();

    if (pre_start_action) {
        pre_start_action();
    }

    Result sup_start_res = superframe_service_->StartSuperframe();
    if (!sup_start_res.IsSuccess()) {
        LOG_ERROR("Failed to start superframe in %s: %s", context_name.c_str(),
                  sup_start_res.GetErrorMessage().c_str());
        return sup_start_res;
    }

    return Result::Success();
}

void NetworkService::ReserveWorkingMemory() {
    if (routing_table_) {
        routing_table_->ReserveWorkingMemory();
        routing_table_->CopyNodesInto(expectation_nodes_scratch_);
    }
    routing_slice_scratch_.reserve(RoutingTableMessage::kMaxRoutingEntries);
    routing_frame_scratch_.entries.reserve(
        RoutingTableMessage::kMaxRoutingEntries +
        RoutingTableMessage::kMaxRefreshEntries);
    routing_frame_scratch_.refresh.reserve(
        RoutingTableMessage::kMaxRoutingEntries +
        RoutingTableMessage::kMaxRefreshEntries);
    pending_joins_.reserve(kMaxPendingJoins);
    // One entry for each node the routing table has room for
    const size_t node_capacity = expectation_nodes_scratch_.capacity();
    indexed_nodes_scratch_.reserve(node_capacity);
    depth_records_.reserve(node_capacity);
    {
        std::lock_guard<std::mutex> lock(reservations_mutex_);
        control_slot_reservations_.reserve(node_capacity);
    }
    if (slot_scheduler_) {
        slot_scheduler_->ReserveWorkingMemory();
    }
}

void NetworkService::ScheduleRoutingMessageExpectations() {
    // Delegate to routing table to update link statistics
    routing_table_->UpdateLinkStatistics();

    // Degrade routes through next_hops that are not TDMA-reachable.
    std::vector<NetworkNodeRoute>& nodes = expectation_nodes_scratch_;
    routing_table_->CopyNodesInto(nodes);
    for (const auto& node : nodes) {
        if (node.is_active && node.routing_entry.hop_count > 1 &&
            (!slot_scheduler_->IsTDMANeighbor(node.next_hop) ||
             routing_table_->HasUnidirectionalRisk(node.next_hop))) {
            routing_table_->DegradeRouteQuality(node.routing_entry.destination,
                                                1);
        }
    }
}

void NetworkService::ResetLinkQualityStats() {
    // Reset link quality statistics - delegate to routing table
    // Note: Current routing table interface doesn't provide reset functionality
    // This is now handled internally by the routing table implementation
    LOG_DEBUG(
        "Link quality statistics reset requested - handled by routing table");
}

bool NetworkService::UpdateNetworkTopology(bool /* notify_superframe */) {
    //TODO: Could implement additional topology analysis here
    // std::lock_guard<std::mutex> lock(network_mutex_);
    // Check if we have any nodes

    // Remove inactive nodes
    // size_t removed_count = RemoveInactiveNodes();
    // if (removed_count > 0) {
    //     LOG_INFO("Removed %zu inactive nodes from network", removed_count);
    // }

    // // Update routing entries
    // for (auto& node : network_nodes_) {
    //     node.UpdateRoutingEntries();
    // }

    // Update slot table
    // if (!slot_table_service_) {
    //     LOG_ERROR("Slot table service not available");
    //     return false;
    // }

    // // Notify superframe if requested
    // if (notify_superframe && superframe_service_) {
    //     NotifySuperframeOfNetworkChanges();
    // }

    // TODO: IMPLEMENT THISSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSS

    return true;
}

uint32_t NetworkService::CalculateTimeOnAir(uint8_t message_size) const {
    if (!hardware_manager_) {
        // Fallback to rough estimate: 10ms per byte
        return message_size * 10;
    }
    // getTimeOnAir() is already an O(1), SPI-free lookup in the hardware layer.
    return hardware_manager_->getTimeOnAir(message_size);
}

size_t NetworkService::BeaconTagSize() const {
    return config_.frame_overhead != 0 ? wire::kBeaconTagSize : 0;
}

uint32_t NetworkService::CalculateNMTxTimeMs(uint8_t rt_node_count,
                                             uint8_t nm_data_slots) const {
    // In authenticated mode a beacon carries a network time, and every
    // frame a tag
    const size_t beacon_extra =
        config_.frame_overhead != 0 ? wire::kAuthenticatedBeaconExtra : 0;
    return ComputeManagerTxTimeMs(
        rt_node_count, nm_data_slots, config_.max_packet_size,
        config_.guard_time_ms,
        superframe_service_ ? superframe_service_->GetSlotDuration() : 0,
        [this](uint8_t size) { return CalculateTimeOnAir(size); }, beacon_extra,
        config_.frame_overhead);
}

uint32_t NetworkService::CalculateMinSlotDuration() const {
    uint32_t max_toa = CalculateTimeOnAir(config_.max_packet_size);
    if (max_toa == 0) {
        return ISuperframeService::DEFAULT_SLOT_DURATION_MS;
    }
    return ComputeSlotDurationMs(max_toa, config_.guard_time_ms);
}

uint8_t NetworkService::CalculateLinkStability(const NetworkNodeRoute& node) {
    uint32_t current_time = GetRTOS().getTickCount();

    // Time-based stability
    uint32_t node_age_ms = current_time - node.last_updated;
    uint8_t age_factor =
        std::min(static_cast<uint32_t>(255),
                 node_age_ms / (60 * 1000));  // Max after 1 minute

    // Message consistency
    uint8_t consistency_factor = 0;
    if (node.link_stats.messages_expected > 0) {
        uint32_t expected = node.link_stats.messages_expected;
        uint32_t received = node.link_stats.messages_received;

        if (expected >= received) {
            consistency_factor = (255 * received) / expected;
        } else {
            consistency_factor = 255;
        }
    }

    // Average of factors
    return (age_factor + consistency_factor) / 2;
}

// Join management implementations

Result NetworkService::SendJoinRequest(AddressType manager_address,
                                       uint8_t requested_slots) {
    if (state_ != ProtocolState::JOINING) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Cannot send join request when not in JOINING state");
    }

    if (message_queue_service_->HasMessage(MessageType::JOIN_REQUEST)) {
        LOG_WARNING("Join request already in progress");
        // Remove the previous one to avoid duplicates
        bool has_removed =
            message_queue_service_->RemoveMessage(MessageType::JOIN_REQUEST);
        if (!has_removed) {
            LOG_ERROR("Failed to remove existing join request from queue");
            return Result(LoraMesherErrorCode::kInvalidState,
                          "Failed to remove existing join request from queue");
        }
    }

    // A sponsor relays the request of a joiner the manager cannot hear. A
    // joiner that hears the manager itself asks it without one, unless the
    // manager left the round before this one without an answer: it may not
    // hear this node.
    if (IsSponsoredJoin() && HearsManagerDirectly() &&
        unanswered_sponsor_ != network_manager_) {
        LOG_INFO(
            "Manager 0x%04X is in direct range: asking it without sponsor "
            "0x%04X",
            manager_address, selected_sponsor_);
        selected_sponsor_ = network_manager_;
    }

    // In authenticated mode the request carries a challenge that the final
    // answer must match
    std::vector<uint8_t> additional_info;
    if (security_engine_) {
        const std::optional<uint32_t> challenge =
            security_engine_->NewJoinChallenge();
        if (!challenge) {
            return Result(LoraMesherErrorCode::kInvalidState,
                          "No join challenge: the security store failed");
        }
        const auto bytes = security::EncodeChallenge(*challenge);
        additional_info.assign(bytes.begin(), bytes.end());
    }

    // Create join request message with selected sponsor
    auto join_request = JoinRequestMessage::Create(
        manager_address, node_address_, requested_slots, additional_info,
        selected_sponsor_, selected_sponsor_);

    if (!join_request) {
        return Result(LoraMesherErrorCode::kMemoryError,
                      "Failed to create join request message");
    }

    Result queue_result = EnqueueForTransmission(
        SlotAllocation::SlotType::DISCOVERY_TX, *join_request);
    if (!queue_result) {
        LOG_ERROR("Failed to queue join request: %s",
                  queue_result.GetErrorMessage().c_str());
        return queue_result;
    }

    LOG_INFO("Join request queued for manager 0x%04X, requesting %d slots",
             manager_address, requested_slots);

    // Debug: Log current slot information for timing verification
    LOG_DEBUG(
        "Join request - Current state: %d, Network manager: 0x%04X, Message "
        "type: %d",
        static_cast<int>(state_.load()), network_manager_.load(),
        static_cast<int>(join_request->ToBaseMessage().GetType()));

    return Result::Success();
}

Result NetworkService::ProcessJoinRequest(const BaseMessage& message,
                                          uint32_t /* reception_timestamp */) {
    LOG_INFO(
        "*** PROCESSING JOIN_REQUEST from 0x%04X (state: %d, network_manager: "
        "0x%04X) ***",
        message.GetSource(), static_cast<int>(state_.load()),
        network_manager_.load());
    LOG_DEBUG("Processing JOIN_REQUEST from 0x%04X", message.GetSource());

    auto join_request_opt = JoinRequestMessage::CreateFromBaseMessage(message);
    if (!join_request_opt) {
        return Result(LoraMesherErrorCode::kSerializationError,
                      "Failed to deserialize join request");
    }

    auto source = message.GetSource();
    auto next_hop = join_request_opt->GetHeader().GetNextHop();
    auto sponsor_address = join_request_opt->GetHeader().GetSponsorAddress();

    // Handle sponsor-based join request forwarding. A node that gave up the
    // manager role still holds its own address as manager until it hears the
    // beacon of another one, so the state decides as well.
    if (state_ != ProtocolState::NETWORK_MANAGER ||
        network_manager_ != node_address_) {
        // A join to this node's network adds a control slot at one of the
        // next superframe starts
        if (state_ == ProtocolState::NORMAL_OPERATION &&
            join_request_opt->GetDestination() == network_manager_) {
            NoteLayoutInMotion();
        }
        // If we are the designated sponsor, forward to network manager via routing table
        if (sponsor_address != 0 && sponsor_address == node_address_ &&
            next_hop == node_address_) {
            if (state_ != ProtocolState::NORMAL_OPERATION) {
                LOG_INFO(
                    "Not relaying join request from 0x%04X: this node is "
                    "not in the network (state %d)",
                    source, static_cast<int>(state_.load()));
                return Result::Success();
            }
            LOG_INFO("Acting as sponsor for join request from 0x%04X", source);
            return ForwardJoinRequest(*join_request_opt);
        }
        // If there's a sponsor but it's not us, and the next hop is us, check if we're on the path to NM
        else if (sponsor_address != 0 && next_hop == node_address_) {
            // We are on the routing path, forward it
            LOG_DEBUG(
                "Forwarding join request from 0x%04X (on path to NM, sponsor: "
                "0x%04X)",
                source, sponsor_address);
            return ForwardJoinRequest(*join_request_opt);
        }
        // If we're not the network manager and not involved, ignore
        else {
            LOG_DEBUG("Ignoring join request - not for us");
            return Result::Success();
        }
    }

    // A manager only answers the requests addressed to it; a request for
    // the manager of another network in range is left to that manager
    if (message.GetDestination() != node_address_) {
        LOG_DEBUG("Ignoring join request addressed to manager 0x%04X",
                  message.GetDestination());
        return Result::Success();
    }

    // A request that names another node as its next hop is on its way to
    // that node, which sends it on. The manager answers the copy that is
    // handed to it, so its answer leaves after the sponsor has transmitted
    // and finds the sponsor listening.
    if (next_hop != 0 && next_hop != node_address_) {
        LOG_DEBUG(
            "Join request from 0x%04X heard on its way to 0x%04X, left to "
            "that node",
            source, next_hop);
        return Result::Success();
    }

    // Now we're the network manager, process the join request
    auto requested_slots = join_request_opt->GetRequestedSlots();
    auto hop_count = join_request_opt->GetHopCount();

    LOG_INFO("Join request from 0x%04X: slots=%d, hops=%d", source,
             requested_slots, hop_count);

    // Check for duplicate from same source
    for (const auto& pending : pending_joins_) {
        if (pending.GetSource() == source) {
            LOG_INFO(
                "Duplicate join request from 0x%04X - already pending, "
                "ignoring",
                source);
            return Result::Success();
        }
    }

    // If queue is full, tell the node to retry next superframe
    if (pending_joins_.size() >= kMaxPendingJoins) {
        LOG_INFO("Join queue full (%zu/%zu), sending RETRY_LATER to 0x%04X",
                 pending_joins_.size(), kMaxPendingJoins, source);
        return SendJoinResponse(source, JoinResponseHeader::RETRY_LATER, 0,
                                sponsor_address);
    }

    uint8_t routing_hop_count = hop_count + 1;

    // A pending join is stored in the routing table when it is accepted, so
    // only one that is missing there adds to the committed nodes and slots
    size_t pending_node_count = 0;
    uint8_t pending_slot_count = 0;
    for (const auto& p : pending_joins_) {
        auto pending_node = routing_table_->FindNode(p.GetSource());
        if (!pending_node) {
            pending_node_count++;
        }
        if (!pending_node || !pending_node->is_active) {
            pending_slot_count += p.GetRequestedSlots();
        }
    }

    // Determine if node should be accepted
    auto [accepted, allocated_slots] =
        ShouldAcceptJoin(source, requested_slots, routing_hop_count,
                         pending_node_count, pending_slot_count);

    if (!accepted) {
        LOG_INFO("Join request from 0x%04X rejected - network constraints",
                 source);
        return SendJoinResponse(source, JoinResponseHeader::REJECTED, 0,
                                sponsor_address);
    }

    // Buffer the join request for next superframe boundary. The buffered
    // copy carries the granted slot count, which the boundary stores
    Result setReqSlotsResult =
        (*join_request_opt).SetRequestedSlots(allocated_slots);
    if (!setReqSlotsResult) {
        LOG_ERROR("Failed to set granted slots for join request");
        return setReqSlotsResult;
    }

    pending_joins_.push_back(*join_request_opt);

    LOG_INFO(
        "Join request from 0x%04X buffered (%zu/%zu) for next superframe, "
        "allocated %d slots",
        source, pending_joins_.size(), kMaxPendingJoins, allocated_slots);

    // Compute control slot index for ACCEPTED joins
    uint8_t control_slot_index = 0xFF;
    {
        // Check if this node already has a control slot (re-join case)
        auto existing = routing_table_->FindNode(source);
        if (existing && existing->control_slot_index != 0xFF) {
            control_slot_index = existing->control_slot_index;
            LOG_INFO("Reusing control slot index %d for re-joining node 0x%04X",
                     control_slot_index, source);
        } else {
            control_slot_index = FindReservedControlSlot(source);
            if (control_slot_index != 0xFF) {
                LOG_INFO(
                    "Returning reserved control slot index %d to node 0x%04X",
                    control_slot_index, source);
            }
        }

        // Verify no other node already holds this index (stale propagation
        // can cause a previously-removed node to re-appear with an index
        // that was already reassigned to another node)
        if (control_slot_index != 0xFF) {
            // The manager's own index (a former manager rejoining an elected
            // successor still has it recorded) belongs to the manager
            AddressType holder = control_slot_index == my_control_slot_index_
                                     ? node_address_
                                     : 0;
            routing_table_->ForEachNode([&](const NetworkNodeRoute& node) {
                if (holder == 0 && node.GetAddress() != source &&
                    node.control_slot_index == control_slot_index) {
                    holder = node.GetAddress();
                }
            });
            if (holder != 0) {
                LOG_WARNING(
                    "Control slot index %d conflict: already assigned to "
                    "0x%04X, reassigning for 0x%04X",
                    control_slot_index, holder, source);
                control_slot_index = 0xFF;
            }
        }

        if (control_slot_index == 0xFF) {
            // New node: find lowest available control slot index
            control_slot_index = FindLowestAvailableControlSlot();
            LOG_INFO(
                "Assigned new control slot index %d to joining node 0x%04X",
                control_slot_index, source);
        }
    }

    // The manager and its members share max_network_nodes control slot
    // indices; a node without one of them cannot be scheduled
    if (control_slot_index >= config_.slots.max_network_nodes) {
        LOG_WARNING(
            "No control slot index left for 0x%04X (%d nodes max), rejecting",
            source, config_.slots.max_network_nodes);
        pending_joins_.pop_back();
        return SendJoinResponse(source, JoinResponseHeader::REJECTED, 0,
                                sponsor_address);
    }

    // Send immediate acceptance response
    Result result =
        SendJoinResponse(source, JoinResponseHeader::ACCEPTED, allocated_slots,
                         sponsor_address, control_slot_index);
    if (!result) {
        // Remove the just-pushed pending join if response fails
        if (!pending_joins_.empty()) {
            pending_joins_.pop_back();
        }
        return result;
    }

    // Update routing information with hop_count from join request
    // hop_count in message = number of forwards, actual routing hop_count = hop_count + 1
    // next_hop should be the first hop towards the joining node, NOT the sponsor directly
    AddressType route_next_hop;
    if (sponsor_address != 0 && sponsor_address != node_address_) {
        // Use routing table to find next hop towards the sponsor
        route_next_hop = routing_table_->FindNextHop(sponsor_address);
        if (route_next_hop == 0) {
            // No route to sponsor yet, use sponsor directly (edge case)
            LOG_WARNING("No route to sponsor 0x%04X, using sponsor directly",
                        sponsor_address);
            route_next_hop = sponsor_address;
        }
    } else {
        route_next_hop = source;
    }

    uint32_t current_time = GetRTOS().getTickCount();
    bool route_updated = routing_table_->UpdateRoute(
        route_next_hop,  // source of the route (next hop towards joining node)
        source,          // destination (the joining node)
        routing_hop_count,  // hop count to reach the joining node
        255,                // link quality (max for new join)
        allocated_slots,    // allocated data slots
        0,  // capabilities (will be updated from routing table later)
        current_time);

    if (route_updated) {
        LOG_INFO(
            "Route to joining node 0x%04X updated: hop_count=%d, "
            "next_hop=0x%04X",
            source, routing_hop_count, route_next_hop);
    }

    // Add the joining node to the network immediately so it appears in network views
    // The full slot allocation will be handled at the superframe boundary
    bool node_updated =
        UpdateNetworkNode(source, false, allocated_slots,
                          0);  // capabilities will be set from routing table
    if (node_updated) {
        LOG_INFO("Joining node 0x%04X updated to network manager's node list",
                 source);
    }

    // Store the assigned control slot index in the routing table
    routing_table_->SetControlSlotIndex(source, control_slot_index);

    return Result::Success();
}

Result NetworkService::ProcessJoinResponse(const BaseMessage& message,
                                           uint32_t /* reception_timestamp */) {
    // Deserialize to get sponsor information for forwarding logic
    auto join_response_opt =
        JoinResponseMessage::CreateFromBaseMessage(message);
    if (!join_response_opt) {
        return Result(
            LoraMesherErrorCode::kSerializationError,
            "Failed to deserialize join response for forwarding check");
    }

    auto target_address = join_response_opt->GetHeader().GetTargetAddress();
    auto dest = message.GetDestination();

    // The manager admitted a node: its control slot is added at the
    // manager's next superframe start
    if (state_ == ProtocolState::NORMAL_OPERATION &&
        message.GetSource() == network_manager_ &&
        join_response_opt->GetStatus() == JoinResponseStatus::ACCEPTED) {
        NoteLayoutInMotion();
    }

    // Print debug info
    LOG_DEBUG("Processing JOIN_RESPONSE from 0x%04X to 0x%04X (target: 0x%04X)",
              message.GetSource(), dest, target_address);

    // Handle sponsor-based join response forwarding
    if (dest == node_address_ && target_address != 0) {
        // We are the sponsor and need to forward to the target (joining node)
        LOG_INFO("Forwarding join response to target node 0x%04X",
                 target_address);
        return ForwardJoinResponseToSponsoredNode(*join_response_opt);
    }

    // Check if we should forward this response (we're on the multi-hop path to sponsor)
    auto next_hop = join_response_opt->GetHeader().GetNextHop();
    if (dest != node_address_ && next_hop == node_address_) {
        // We are on the routing path, forward to next hop toward destination (sponsor)
        LOG_DEBUG("Forwarding join response to 0x%04X (on path to sponsor)",
                  dest);
        return ForwardJoinResponse(*join_response_opt);
    }

    // The answer to a sponsored request is addressed to the sponsor and
    // names the joiner as target. A joiner that hears it takes it as it is.
    const bool answers_this_node =
        dest == node_address_ || target_address == node_address_;
    if (!answers_this_node) {
        // This response is not for us and we're not on the path
        LOG_DEBUG(
            "Ignoring join response - not intended for us (dest: 0x%04X, "
            "next_hop: 0x%04X)",
            dest, next_hop);
        return Result::Success();
    }

    // An answer that the engine accepted proves where the sponsor's
    // schedule lies
    ApplyTimingProof();

    // The answer to a request that renewed the timing budget: the node
    // never left, so only a changed control slot is taken from it
    if (state_ == ProtocolState::NORMAL_OPERATION &&
        timing_renewal_.pending() && message.GetSource() == network_manager_) {
        if (join_response_opt->GetStatus() == JoinResponseStatus::ACCEPTED) {
            timing_renewal_.Reset();
            RestartTimingStep();
            superframes_since_timing_proof_ = 0;
            const uint8_t control_slot =
                join_response_opt->GetControlSlotIndex();
            if (control_slot != my_control_slot_index_) {
                my_control_slot_index_ = control_slot;
                MarkSlotTableDirty();
            }
            LOG_INFO("Timing budget renewed");
        }
        return Result::Success();
    }

    // Only process in joining state if the response is for us
    if (state_ != ProtocolState::JOINING) {
        LOG_DEBUG("Ignoring join response - not in joining state");
        DropUnusedJoin();
        return Result::Success();
    }

    auto status = join_response_opt->GetStatus();
    auto network_id = join_response_opt->GetNetworkId();
    auto allocated_slots = join_response_opt->GetAllocatedSlots();
    auto source = message.GetSource();

    LOG_INFO("Join response from 0x%04X: status=%d, network=0x%04X, slots=%d",
             source, static_cast<int>(status), network_id, allocated_slots);

    // Only the manager this node asked can answer; a sponsor relays the
    // response with the manager as source
    if (source != network_manager_) {
        LOG_DEBUG("Ignoring join response - not from manager 0x%04X",
                  network_manager_.load());
        DropUnusedJoin();
        return Result::Success();
    }

    // The response answers the request for the network whose beacon this
    // node heard; one that names another network is dropped as a whole
    if (network_id_ != 0 && network_id != network_id_) {
        CountRangeCheckFailure(RangeCheckFailure::kJoinResponse);
        LOG_DEBUG(
            "Dropping join response - network 0x%04X is not the one asked "
            "(0x%04X)",
            network_id, network_id_.load());
        return Result::Error(LoraMesherErrorCode::kInvalidParameter);
    }

    if (status == JoinResponseStatus::ACCEPTED) {
        // A member needs a control slot index it can hold; without one it
        // could never transmit, so the response is dropped as a whole
        const uint8_t control_slot_index =
            join_response_opt->GetControlSlotIndex();
        if (!IsMemberControlSlotIndex(control_slot_index,
                                      current_network_depth_)) {
            CountRangeCheckFailure(RangeCheckFailure::kJoinResponse);
            LOG_DEBUG(
                "Dropping join response - control slot index %u is not one "
                "a member can hold",
                control_slot_index);
            return Result::Error(LoraMesherErrorCode::kInvalidParameter);
        }

        // Store the assigned control slot index
        my_control_slot_index_ = control_slot_index;
        ResetJoinRounds();
        NoteLayoutInMotion();
        settled_superframes_ = 0;
        beacons_since_join_ = 0;
        RestartTimingStep();
        MarkSlotTableDirty();
        LOG_INFO("Received control slot index %d from NM",
                 my_control_slot_index_);

        // Update network state
        SetNetworkManager(source);
        is_synchronized_ = true;
        last_sync_time_ = GetRTOS().getTickCount();
        network_found_ = true;
        superframe_service_->SetSynchronized(true);

        // Move to normal operation first so UpdateNetworkNode allows adding local node
        SetState(ProtocolState::NORMAL_OPERATION);
        if (security_engine_ && message_queue_service_ &&
            message_queue_service_->HasMessage(MessageType::JOIN_REQUEST)) {
            // A request of this node that is still queued carries a
            // challenge that has been answered
            message_queue_service_->RemoveMessage(MessageType::JOIN_REQUEST);
        }
        ResetJoinRetryState();

        // Joining a network completes any pending surrender.
        surrendered_in_election_ = false;
        surrender_discovery_retries_ = 0;

        // Add ourselves to the network nodes so we get TX and CONTROL_TX slots
        UpdateNetworkNode(node_address_, false, allocated_slots);
        LOG_INFO("Added local node 0x%04X to network for slot allocation",
                 node_address_);

        SetLocalAllocatedDataSlots(allocated_slots);

        LOG_INFO("Successfully joined network 0x%04X", network_id);

        // Clear sponsor information - we're now part of the network
        if (selected_sponsor_ != 0) {
            LOG_INFO("Clearing sponsor 0x%04X - successfully joined network",
                     selected_sponsor_);
            selected_sponsor_ = 0;
        }
    } else if (status == JoinResponseStatus::RETRY_LATER) {
        LOG_INFO("Join request deferred (NM busy), will retry later");
        // Delivered, so not counted as unanswered; deferred joiners spread
        // their retries over the backoff window.
        join_attempt_ = JoinAttempt::kIdle;
        join_backoff_remaining_ = DrawJoinBackoff();
    } else {
        LOG_WARNING("Join rejected with status %d", static_cast<int>(status));

        // Clear sponsor information - join was rejected, need fresh discovery
        if (selected_sponsor_ != 0) {
            LOG_INFO("Clearing sponsor 0x%04X - join was rejected",
                     selected_sponsor_);
            selected_sponsor_ = 0;
        }

        // The round ends here; the next one waits for its pause
        NoteJoinRoundFailed(true);
        SetState(ProtocolState::FAULT_RECOVERY);
    }

    return Result::Success();
}

void NetworkService::DropTentativeNetwork() {
    if (security_engine_ && state_ == ProtocolState::DISCOVERY &&
        !security_engine_->IsJoined()) {
        security_engine_->LeaveNetwork();
    }
}

void NetworkService::DropUnusedJoin() {
    if (!security_engine_ || state_ == ProtocolState::NORMAL_OPERATION ||
        state_ == ProtocolState::NETWORK_MANAGER ||
        !security_engine_->IsJoined()) {
        return;
    }
    // The engine took a join answer that this service does not act on. A
    // node that is a member of no network holds no joined engine.
    LOG_WARNING("Join answer accepted in state %d and not used: left again",
                static_cast<int>(state_.load()));
    security_engine_->LeaveNetwork();
}

Result NetworkService::SendJoinResponse(AddressType dest,
                                        JoinResponseStatus status,
                                        uint8_t allocated_slots,
                                        AddressType sponsor_address,
                                        uint8_t control_slot_index) {
    // Only network manager sends join responses
    if (network_manager_ != node_address_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Only network manager can send join responses");
    }

    // Determine routing: if there's an external sponsor, route via sponsor; otherwise direct
    // Special case: if sponsor_address == node_address_, we ARE the sponsor, so route directly
    AddressType response_destination;
    AddressType target_address;
    AddressType next_hop = 0;

    if (sponsor_address != 0 && sponsor_address != node_address_) {
        // External sponsor case: route via sponsor with target for final delivery
        response_destination = sponsor_address;
        target_address = dest;

        // Calculate next hop toward sponsor for multi-hop routing
        next_hop = routing_table_->FindNextHop(sponsor_address);
        if (next_hop == 0) {
            next_hop = sponsor_address;  // Direct if no route found
        }
    } else {
        // Direct case: no external sponsor OR we are the sponsor
        response_destination = dest;
        target_address = 0;
    }

    // Create join response with corrected addressing and next_hop for multi-hop forwarding
    auto join_response = JoinResponseMessage::Create(
        response_destination, node_address_, network_id_, allocated_slots,
        status, {}, next_hop, target_address, control_slot_index);

    if (!join_response) {
        return Result(LoraMesherErrorCode::kMemoryError,
                      "Failed to create join response");
    }

    Result queue_result = EnqueueForTransmission(
        SlotAllocation::SlotType::DISCOVERY_TX, *join_response);
    if (!queue_result) {
        LOG_ERROR("Failed to queue join response: %s",
                  queue_result.GetErrorMessage().c_str());
        return queue_result;
    }

    if (sponsor_address != 0 && sponsor_address != node_address_) {
        LOG_INFO(
            "Join response queued for 0x%04X via external sponsor 0x%04X: "
            "status=%d, slots=%d, ctrl_idx=%d",
            dest, sponsor_address, static_cast<int>(status), allocated_slots,
            control_slot_index);
    } else if (sponsor_address == node_address_) {
        LOG_INFO(
            "Join response queued for 0x%04X (we are the sponsor): status=%d, "
            "slots=%d, ctrl_idx=%d",
            dest, static_cast<int>(status), allocated_slots,
            control_slot_index);
    } else {
        LOG_INFO(
            "Join response queued for 0x%04X (direct, no sponsor): status=%d, "
            "slots=%d, ctrl_idx=%d",
            dest, static_cast<int>(status), allocated_slots,
            control_slot_index);
    }

    return Result::Success();
}

// Data message implementations

Result NetworkService::ProcessDataMessage(const BaseMessage& message,
                                          uint32_t /* reception_timestamp */,
                                          bool reliable) {
    // Deserialize the data message
    auto data_msg_opt = DataMessage::Parse(message);
    if (!data_msg_opt) {
        LOG_ERROR("Failed to deserialize DATA message");
        return Result(LoraMesherErrorCode::kSerializationError,
                      "Failed to deserialize data message");
    }

    const DataMessage::View& data_msg = *data_msg_opt;
    AddressType next_hop = data_msg.next_hop;
    AddressType final_dest = data_msg.destination;
    AddressType original_src = data_msg.source;
    uint8_t seq_num = data_msg.seq_num;
    uint8_t ttl = data_msg.ttl;

    LOG_DEBUG(
        "DATA message: src=0x%04X, dest=0x%04X, next_hop=0x%04X, "
        "my_addr=0x%04X, ttl=%u, seq=%u, payload_size=%zu, reliable=%d",
        original_src, final_dest, next_hop, node_address_, ttl, seq_num,
        data_msg.payload.size(), reliable);

    // Ignore our own messages heard back
    if (original_src == node_address_) {
        LOG_DEBUG("Ignoring own data message (seq=%u)", seq_num);
        return Result::Success();
    }

    // Link-layer filter: only act on packets for which we are the next hop.
    // Overheard packets must not poison the dedup table.
    if (next_hop != node_address_) {
        LOG_DEBUG("DATA not for this node (next_hop=0x%04X), ignoring",
                  next_hop);
        return Result::Success();
    }

    if (final_dest == node_address_) {
        std::span<const uint8_t> payload = data_msg.payload;
        // Best-effort data is de-duplicated on its link-layer sequence;
        // reliable data on the message sequence of the sender's stream, since
        // each attempt travels with its own link-layer sequence.
        uint8_t message_seq = seq_num;
        bool is_new = true;
        if (reliable) {
            auto prefix = reliability::ReliablePrefix::Read(payload);
            if (!prefix) {
                LOG_ERROR(
                    "Reliable DATA from 0x%04X seq=%u lacks framing prefix, "
                    "dropping",
                    original_src, seq_num);
                return Result(LoraMesherErrorCode::kSerializationError,
                              "Malformed reliable data payload");
            }
            message_seq = prefix->msg_seq;
            payload = payload.subspan(reliability::ReliablePrefix::kSize);
            // ACK every reception: if an earlier ACK was lost, the
            // retransmission must be acknowledged again even though it is
            // delivered to the app only once.
            reliable_messaging_->EnqueueAck(original_src, message_seq,
                                            /*was_group=*/false,
                                            prefix->send_ts);
            is_new = reliable_messaging_->AcceptReliable(
                original_src, reliability::StreamKind::kUnicast, *prefix);
        } else {
            is_new = message_cache_.RecordIfNew(original_src, seq_num,
                                                GetRTOS().getTickCount());
        }

        if (!is_new) {
            LOG_DEBUG("Duplicate DATA from 0x%04X seq=%u already delivered",
                      original_src, message_seq);
            return Result::Success();
        }

        LOG_INFO(
            "DATA reached final destination: src=0x%04X, dest=0x%04X, seq=%u, "
            "payload_size=%zu",
            original_src, final_dest, message_seq, payload.size());

        DeliverToApp(original_src, message_seq, node_address_, HopsFromTtl(ttl),
                     payload);
        return Result::Success();
    }

    // Not the final destination: forward toward it.
    if (message_cache_.Contains(original_src, seq_num,
                                GetRTOS().getTickCount())) {
        LOG_DEBUG("Dropping duplicate DATA from 0x%04X seq=%u", original_src,
                  seq_num);
        return Result::Success();
    }

    if (ttl <= 1) {
        message_cache_.Record(original_src, seq_num, GetRTOS().getTickCount());
        LOG_WARNING(
            "DATA TTL expired: src=0x%04X, dest=0x%04X, seq=%u, dropping",
            original_src, final_dest, seq_num);
        return Result::Success();
    }
    LOG_INFO("Forwarding DATA: src=0x%04X, dest=0x%04X, seq=%u, ttl=%u",
             original_src, final_dest, seq_num, ttl);
    Result forwarded = ForwardDataFrame(message);
    // Only a packet that was actually queued counts as seen, so a copy that
    // could not be forwarded does not block a later copy of the same packet.
    if (forwarded.IsSuccess()) {
        message_cache_.Record(original_src, seq_num, GetRTOS().getTickCount());
    }
    return forwarded;
}

Result NetworkService::ForwardDataFrame(const BaseMessage& received) {
    // Find the next hop toward the final destination
    const AddressType destination = received.GetDestination();
    const AddressType source = received.GetSource();
    AddressType new_next_hop = FindNextHop(destination);

    auto view = DataMessage::Parse(received);
    if (!view) {
        return Result(LoraMesherErrorCode::kSerializationError,
                      "Failed to deserialize data message");
    }

    if (new_next_hop == 0) {
        LOG_ERROR("No route to dest=0x%04X for forwarding: src=0x%04X, seq=%u",
                  destination, source, view->seq_num);
        return Result(LoraMesherErrorCode::kNoRoute,
                      "No route to destination for forwarding");
    } else if (new_next_hop == source) {
        LOG_ERROR(
            "Next hop for forwarding is the original sender (0x%04X) - "
            "potential routing loop, dropping message: src=0x%04X, "
            "dest=0x%04X, seq=%u",
            new_next_hop, source, destination, view->seq_num);
        return Result(
            LoraMesherErrorCode::kNoRoute,
            "Next hop is the original sender, potential routing loop");
    }

    auto forwarded_msg = DataMessage::BuildForwarded(received, new_next_hop);
    if (!forwarded_msg) {
        LOG_WARNING("DATA TTL expired during forwarding, dropping");
        return Result::Success();
    }

    LOG_DEBUG(
        "Forwarding DATA: dest=0x%04X, src=0x%04X, next_hop=0x%04X, ttl=%u",
        destination, source, new_next_hop, view->ttl - 1);

    Result queue_result = EnqueueForTransmission(SlotAllocation::SlotType::TX,
                                                 std::move(*forwarded_msg));
    if (!queue_result) {
        LOG_ERROR("Failed to queue forwarded DATA: %s",
                  queue_result.GetErrorMessage().c_str());
        return queue_result;
    }

    return Result::Success();
}

Result NetworkService::SendData(AddressType destination,
                                const std::vector<uint8_t>& data) {
    // Check if destination is self
    if (destination == node_address_) {
        LOG_WARNING("Cannot send data to self");
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "Cannot send data to self");
    }

    if (state_ != ProtocolState::NORMAL_OPERATION &&
        state_ != ProtocolState::NETWORK_MANAGER) {
        LOG_WARNING("Cannot send data in state %d, not in normal operation",
                    static_cast<int>(state_.load()));
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Cannot send data outside normal operation");
    }

    // Enforce the per-packet MTU for the active radio settings. The slot is
    // sized to ToA(max_packet_size); a larger packet could never be
    // transmitted and would otherwise be re-queued every superframe forever.
    constexpr size_t kDataHeaderSize =
        BaseHeader::Size() + DataHeader::DataFieldsSize();
    if (data.size() + kDataHeaderSize + config_.frame_overhead >
        config_.max_packet_size) {
        LOG_WARNING(
            "DATA payload %zu B + %zu B header exceeds max_packet_size %u; "
            "rejected",
            data.size(), kDataHeaderSize,
            static_cast<unsigned>(config_.max_packet_size));
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "Payload exceeds max packet size for current SF");
    }

    // Find the next hop to the destination
    AddressType next_hop = FindNextHop(destination);

    // Without a route no neighbour listens for this node's frame to the
    // destination, so nothing is transmitted and the caller is told
    if (next_hop == 0) {
        LOG_WARNING("No route to 0x%04X, DATA not sent", destination);
        return Result(LoraMesherErrorCode::kNoRoute, "No route to destination");
    }

    // Assign TTL and sequence number
    const uint8_t seq = message_cache_.NextSeq();
    uint8_t ttl =
        (config_.max_hops > 0)
            ? static_cast<uint8_t>(std::min(2u * config_.max_hops, 255u))
            : kDefaultTTL;

    auto data_msg = DataMessage::Build(destination, node_address_, next_hop,
                                       data, ttl, seq);
    if (!data_msg) {
        LOG_ERROR("Failed to create DATA message for 0x%04X", destination);
        return Result(LoraMesherErrorCode::kMemoryError,
                      "Failed to create data message");
    }

    // Prevent self-receive if we hear our own message
    message_cache_.Record(node_address_, seq, GetRTOS().getTickCount());

    LOG_INFO(
        "Sending DATA to 0x%04X via 0x%04X (ttl=%u, seq=%u), payload_size=%zu",
        destination, next_hop, ttl, seq, data.size());

    Result queue_result = EnqueueForTransmission(SlotAllocation::SlotType::TX,
                                                 std::move(*data_msg));
    if (!queue_result) {
        LOG_ERROR("Failed to queue DATA for 0x%04X: %s", destination,
                  queue_result.GetErrorMessage().c_str());
        return queue_result;
    }

    return Result::Success();
}

// Reliable delivery implementations

// Reliable delivery implementations (delegated to ReliableMessaging)

reliability::MessageId NetworkService::SendReliable(
    AddressType destination, const std::vector<uint8_t>& data,
    uint8_t max_retries, uint32_t timeout_override_ms) {
    return reliable_messaging_->SendReliable(destination, data, max_retries,
                                             timeout_override_ms);
}

void NetworkService::SetDeliveryCallback(
    reliability::DeliveryCallback callback) {
    reliable_messaging_->SetDeliveryCallback(std::move(callback));
}

void NetworkService::SetDataReceivedExCallback(
    DataReceivedExCallback callback) {
    data_received_ex_callback_ = std::move(callback);
}

uint8_t NetworkService::HopsFromTtl(uint8_t remaining_ttl) const {
    uint8_t initial_ttl =
        (config_.max_hops > 0)
            ? static_cast<uint8_t>(std::min(2u * config_.max_hops, 255u))
            : kDefaultTTL;
    // hops travelled = forwards + 1; forwards = initial - remaining.
    if (initial_ttl >= remaining_ttl) {
        return static_cast<uint8_t>(initial_ttl - remaining_ttl + 1);
    }
    return 1;
}

void NetworkService::DeliverToApp(AddressType source, uint8_t seq,
                                  AddressType dest, uint8_t hops,
                                  std::span<const uint8_t> payload) {
    if (data_received_callback_) {
        // The buffer holds the largest payload from the start, so filling
        // it allocates nothing
        delivery_buffer_.assign(payload.begin(), payload.end());
        data_received_callback_(source, delivery_buffer_);
    }
    if (data_received_ex_callback_) {
        data_received_ex_callback_(
            ReceivedData{source, dest, seq, hops, payload});
    }
}

void NetworkService::ProcessReliableTimers() {
    reliable_messaging_->ProcessReliableTimers();
}

Result NetworkService::ProcessAckMessage(const BaseMessage& message) {
    return reliable_messaging_->ProcessAckMessage(message);
}

// Group (multicast) implementations

Result NetworkService::JoinGroup(AddressType group) {
    return reliable_messaging_->JoinGroup(group);
}

Result NetworkService::LeaveGroup(AddressType group) {
    return reliable_messaging_->LeaveGroup(group);
}

bool NetworkService::IsMemberOfGroup(AddressType group) const {
    return reliable_messaging_->IsMemberOfGroup(group);
}

std::vector<AddressType> NetworkService::GetGroups() const {
    return reliable_messaging_->GetGroups();
}

Result NetworkService::SendGroup(AddressType group,
                                 std::span<const uint8_t> data) {
    return reliable_messaging_->SendGroup(group, data);
}

reliability::MessageId NetworkService::SendGroupReliable(
    AddressType group, std::span<const uint8_t> data, uint8_t max_retries,
    uint32_t window_ms) {
    return reliable_messaging_->SendGroupReliable(group, data, max_retries,
                                                  window_ms);
}

// Broadcast message implementations

Result NetworkService::ProcessBroadcastMessage(
    const BaseMessage& message, uint32_t /* reception_timestamp */) {
    auto bcast_opt = BroadcastMessage::Parse(message);
    if (!bcast_opt) {
        LOG_ERROR("Failed to deserialize broadcast message");
        return Result(LoraMesherErrorCode::kSerializationError,
                      "Failed to deserialize broadcast message");
    }

    const BroadcastMessage::View& bcast = *bcast_opt;
    AddressType source = bcast.source;
    uint8_t seq_num = bcast.seq_num;
    uint8_t ttl = bcast.ttl;

    // Ignore our own broadcasts heard back
    if (source == node_address_) {
        LOG_DEBUG("Ignoring own broadcast (seq=%u)", seq_num);
        return Result::Success();
    }

    if (!message_cache_.RecordIfNew(source, seq_num,
                                    GetRTOS().getTickCount())) {
        LOG_DEBUG("Dropping duplicate broadcast from 0x%04X seq=%u", source,
                  seq_num);
        return Result::Success();
    }

    // Deliver to application layer
    LOG_INFO("BROADCAST from 0x%04X (ttl=%u, seq=%u), payload_size=%zu", source,
             ttl, seq_num, bcast.payload.size());

    DeliverToApp(source, seq_num, kBroadcastAddress, HopsFromTtl(ttl),
                 bcast.payload);

    // Forward if TTL allows
    if (ttl > 1) {
        return ForwardBroadcastFrame(message);
    }

    return Result::Success();
}

Result NetworkService::SendBroadcast(std::span<const uint8_t> data) {
    if (state_ != ProtocolState::NORMAL_OPERATION &&
        state_ != ProtocolState::NETWORK_MANAGER) {
        LOG_WARNING("Cannot broadcast in state %d, not in normal operation",
                    static_cast<int>(state_.load()));
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Cannot broadcast outside normal operation");
    }

    // Enforce the per-packet MTU for the active radio settings, as SendData
    // does: the slot is sized to ToA(max_packet_size).
    constexpr size_t kBroadcastHeaderSize =
        BaseHeader::Size() + BroadcastMessage::kBroadcastFieldsSize;
    if (data.size() + kBroadcastHeaderSize + config_.frame_overhead >
        config_.max_packet_size) {
        LOG_WARNING(
            "BROADCAST payload %zu B + %zu B header exceeds max_packet_size "
            "%u; rejected",
            data.size(), kBroadcastHeaderSize,
            static_cast<unsigned>(config_.max_packet_size));
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "Payload exceeds max packet size for current SF");
    }

    const uint8_t seq = message_cache_.NextSeq();

    uint8_t ttl =
        (config_.max_hops > 0)
            ? static_cast<uint8_t>(std::min(2u * config_.max_hops, 255u))
            : kDefaultTTL;

    auto bcast = BroadcastMessage::Build(node_address_, ttl, seq, data);
    if (!bcast) {
        LOG_ERROR("Failed to create broadcast message");
        return Result(LoraMesherErrorCode::kMemoryError,
                      "Failed to create broadcast message");
    }

    // Prevent self-receive if we hear our own broadcast
    message_cache_.Record(node_address_, seq, GetRTOS().getTickCount());

    LOG_INFO("Sending BROADCAST (ttl=%u, seq=%u), payload_size=%zu", ttl, seq,
             data.size());

    Result queue_result =
        EnqueueForTransmission(SlotAllocation::SlotType::TX, std::move(*bcast));
    if (!queue_result) {
        LOG_ERROR("Failed to queue BROADCAST: %s",
                  queue_result.GetErrorMessage().c_str());
        return queue_result;
    }

    return Result::Success();
}

Result NetworkService::ForwardBroadcastFrame(const BaseMessage& received) {
    auto forwarded = BroadcastMessage::BuildForwarded(received);
    if (!forwarded) {
        LOG_DEBUG("Broadcast TTL expired, not forwarding");
        return Result::Success();
    }

    if (auto view = BroadcastMessage::Parse(received)) {
        LOG_DEBUG("Forwarding broadcast from 0x%04X (ttl=%u->%u, seq=%u)",
                  view->source, view->ttl, view->ttl - 1, view->seq_num);
    }

    Result queue_result = EnqueueForTransmission(SlotAllocation::SlotType::TX,
                                                 std::move(*forwarded));
    if (!queue_result) {
        LOG_ERROR("Failed to queue forwarded BROADCAST: %s",
                  queue_result.GetErrorMessage().c_str());
        return queue_result;
    }

    return Result::Success();
}

// Slot management implementations

Result NetworkService::ProcessSlotRequest(const BaseMessage& message,
                                          uint32_t /* reception_timestamp */) {
    // Only network manager processes slot requests
    if (network_manager_ != node_address_) {
        LOG_DEBUG("Ignoring slot request - not network manager");
        return Result::Success();
    }

    auto slot_request_opt = SlotRequestMessage::CreateFromBaseMessage(message);
    if (!slot_request_opt) {
        return Result(LoraMesherErrorCode::kSerializationError,
                      "Failed to deserialize slot request");
    }

    auto source = message.GetSource();
    auto requested_slots = slot_request_opt->GetRequestedSlots();

    LOG_INFO("Slot request from 0x%04X: %d slots", source, requested_slots);

    // Check if node is known
    bool node_exists = routing_table_->IsNodePresent(source);

    if (!node_exists) {
        LOG_WARNING("Slot request from unknown node 0x%04X", source);
        return Result::Success();
    }

    // Determine allocation
    uint8_t available_slots =
        config_.slots.max_data_slots - GetAllocatedDataSlots();
    uint8_t allocated_slots = std::min(requested_slots, available_slots);

    if (allocated_slots > 0) {
        // Update the node's data-slot allocation, carrying its existing
        // capabilities through unchanged.
        uint8_t existing_capabilities = GetNodeCapabilities(source);
        UpdateNetworkNode(source, false, allocated_slots,
                          existing_capabilities);

        // Defer slot table rebuild to next superframe boundary.
        // Non-NM nodes learn the new table only via the next SyncBeacon anyway,
        // so rebuilding mid-superframe would cause TX slot collisions.
        pending_slot_table_rebuild_ = true;

        LOG_INFO(
            "Allocated %d slots to node 0x%04X, slot reallocation deferred to "
            "next superframe",
            allocated_slots, source);
    } else {
        LOG_WARNING("No slots available for node 0x%04X", source);
    }

    return Result::Success();
}

Result NetworkService::ProcessSlotAllocation(
    const BaseMessage& /* message */, uint32_t /* reception_timestamp */) {
    // Only accept from network manager
    // if (message.GetSource() != network_manager_) {
    //     LOG_WARNING("Ignoring slot allocation from non-manager 0x%04X",
    //                 message.GetSource());
    //     return Result::Success();
    // }

    // auto slot_alloc_opt =
    //     SlotAllocationMessage::CreateFromSerialized(*message.Serialize());

    // if (!slot_alloc_opt) {
    //     return Result(LoraMesherErrorCode::kSerializationError,
    //                   "Failed to deserialize slot allocation");
    // }

    // auto network_id = slot_alloc_opt->GetNetworkId();
    // auto allocated_slots = slot_alloc_opt->GetAllocatedSlots();
    // auto total_nodes = slot_alloc_opt->GetTotalNodes();

    // LOG_INFO("Slot allocation: network=0x%04X, slots=%d, nodes=%d", network_id,
    //          allocated_slots, total_nodes);

    // // Reinitialize slot table
    // Result result = UpdateSlotTable();
    // if (!result) {
    //     return result;
    // }

    // // Update synchronization
    // is_synchronized_ = true;
    // last_sync_time_ = GetRTOS().getTickCount();

    return Result::Success();
}

Result NetworkService::SendSlotRequest(uint8_t num_slots) {
    // Create slot request
    auto slot_request =
        SlotRequestMessage::Create(network_manager_, node_address_, num_slots);

    if (!slot_request) {
        return Result(LoraMesherErrorCode::kMemoryError,
                      "Failed to create slot request");
    }

    Result queue_result = EnqueueForTransmission(
        SlotAllocation::SlotType::CONTROL_TX, *slot_request);
    if (!queue_result) {
        LOG_ERROR("Failed to queue slot request: %s",
                  queue_result.GetErrorMessage().c_str());
        return queue_result;
    }

    LOG_INFO("Slot request queued for %d slots", num_slots);

    return Result::Success();
}

Result NetworkService::UpdateSlotTable() {
    return UpdateSlotTableIfDirty(true);
}

Result NetworkService::UpdateSlotTableIfDirty(bool force) {
    Result result =
        slot_scheduler_->UpdateSlotTableIfDirty(MakeSlotContext(), force);
    if (result && open_superframe_) {
        // A table rebuilt inside an open superframe stays open
        slot_scheduler_->ListenInSleepSlots();
    }
    return result;
}

void NetworkService::RequestOpenSuperframe() {
    const ProtocolState state = state_;
    if (state != ProtocolState::NORMAL_OPERATION &&
        state != ProtocolState::NETWORK_MANAGER) {
        return;
    }
    // The request is for the next superframe start, which takes one off
    // the pause
    if (open_superframe_due_ || open_superframe_pause_ > 1) {
        return;
    }
    open_superframe_due_ = true;
}

void NetworkService::TurnOpenSuperframe() {
    const ProtocolState state = state_;
    const bool in_network = state == ProtocolState::NORMAL_OPERATION ||
                            state == ProtocolState::NETWORK_MANAGER;
    if (open_superframe_) {
        open_superframe_ = false;
        if (in_network) {
            // The table with its SLEEP slots comes back
            UpdateSlotTable();
        }
    }
    if (open_superframe_pause_ > 0) {
        open_superframe_pause_--;
    }
    if (!in_network) {
        open_superframe_due_ = false;
        return;
    }
    // A manager without members may be the cut-off part of a network that
    // still runs next to it: it has an open superframe of its own every
    // kOpenSuperframePause superframes
    if (state == ProtocolState::NETWORK_MANAGER &&
        network_manager_ == node_address_ && GetAllocatedControlSlots() <= 1) {
        if (++superframes_without_members_ >= kOpenSuperframePause) {
            superframes_without_members_ = 0;
            RequestOpenSuperframe();
        }
    } else {
        superframes_without_members_ = 0;
    }
    if (!open_superframe_due_) {
        return;
    }
    open_superframe_due_ = false;
    open_superframe_ = true;
    open_superframe_pause_ = kOpenSuperframePause;
    open_superframes_++;
    const uint16_t opened = slot_scheduler_->ListenInSleepSlots();
    LOG_INFO("Open superframe: listening in %d slots this node sleeps in",
             opened);
}

Result NetworkService::SetDiscoverySlots() {
    return slot_scheduler_->SetDiscoverySlots();
}

Result NetworkService::SetJoiningSlots() {
    return slot_scheduler_->SetJoiningSlots(MakeSlotContext());
}

void NetworkService::ExpandSyncBeaconListening() {
    slot_scheduler_->ExpandSyncBeaconListening(MakeSlotContext());
    listening_widened_ = true;
}

void NetworkService::ListenInEverySlot() {
    slot_scheduler_->ListenInEverySlot(MakeSlotContext());
    listening_widened_ = true;
}

void NetworkService::RestoreSyncBeaconTxSlot() {
    slot_scheduler_->RestoreSyncBeaconTxSlot(MakeSlotContext());
}

Result NetworkService::BroadcastSlotAllocation() {
    // TODO: IMPLEMENT THISSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSS
    // Only network manager broadcasts
    // if (network_manager_ != node_address_) {
    //     return Result(LoraMesherErrorCode::kInvalidState,
    //                   "Only network manager can broadcast allocation");
    // }

    // std::lock_guard<std::mutex> lock(network_mutex_);

    // // Get total active nodes
    // uint8_t total_nodes = static_cast<uint8_t>(network_nodes_.size() + 1);

    // // Send allocation to each node
    // for (const auto& node : network_nodes_) {
    //     if (!node.is_active)
    //         continue;

    //     // Create slot allocation message
    //     auto slot_alloc = SlotAllocationMessage::Create(
    //         node.routing_entry.destination, node_address_, network_manager_,
    //         node.routing_entry.allocated_slots, total_nodes);

    //     if (!slot_alloc) {
    //         LOG_ERROR("Failed to create slot allocation for 0x%04X",
    //                   node.routing_entry.destination);
    //         continue;
    //     }

    //     // Queue for transmission
    //     auto base_msg =
    //         message_queue_service_->NewMessage(slot_alloc->ToBaseMessage());
    //     message_queue_service_->AddMessageToQueue(
    //         SlotAllocation::SlotType::CONTROL_TX, std::move(base_msg));
    // }

    // LOG_INFO("Broadcast slot allocation to %d nodes", total_nodes - 1);

    // return Result::Success();
    return Result(LoraMesherErrorCode::kNotImplemented,
                  "Broadcast slot allocation not implemented yet");
}

// Discovery implementation

Result NetworkService::PerformDiscovery(uint32_t timeout_ms) {
    uint32_t current_time = GetRTOS().getTickCount();

    if (manager_resume_deadline_ms_) {
        if (!utils::TimeReached(current_time, *manager_resume_deadline_ms_)) {
            return Result::Success();
        }
        manager_resume_deadline_ms_.reset();
        return ResumeNetworkAsManager();
    }

    uint32_t end_time =
        discovery_start_time_ + timeout_ms + warm_discovery_extension_ms_;

    // NODE_ONLY nodes never create a network.
    if (node_role_ == NodeRole::NODE_ONLY) {
        if (security_engine_ && state_ == ProtocolState::DISCOVERY &&
            utils::TimeReached(current_time, end_time)) {
            // A discovery time without a join: the node holds on to no
            // network it heard, so any network may start the next round
            discovery_start_time_ = current_time;
            warm_discovery_extension_ms_ = 0;
            DropTentativeNetwork();
        }
        return Result::Success();
    }

    // Still discovering - this will be called again
    if (!utils::TimeReached(current_time, end_time)) {
        return Result::Success();
    }
    warm_discovery_extension_ms_ = 0;

    // Between two join rounds the network the node asked is still there: the
    // node keeps discovering through the pause and the superframes it then
    // needs to hear that network again
    if (failed_join_rounds_ > 0 && failed_join_rounds_ < kMaxJoinRounds &&
        join_holdoff_until_ms_ &&
        !utils::TimeReached(
            current_time,
            *join_holdoff_until_ms_ +
                kJoinResumeGraceSuperframes * join_refused_superframe_ms_)) {
        discovery_start_time_ = current_time;
        return Result::Success();
    }

    // A node that surrendered to a higher-priority NM stays committed to
    // merging: it keeps listening for the winner across several discovery
    // windows instead of re-forming its own network on the first timeout.
    // Cross-network detection and the join handshake can take several
    // superframes to phase-align, so a single timeout is not proof the winner
    // is gone. Only after the winner stays silent through the whole window do
    // we abandon the surrender and let the node re-elect / re-create.
    if (surrendered_in_election_) {
        if (surrender_discovery_retries_ < kMaxSurrenderDiscoveryRetries) {
            surrender_discovery_retries_++;
            LOG_INFO(
                "Surrendered to a higher-priority NM — re-arming discovery to "
                "keep merging (window %d/%d)",
                surrender_discovery_retries_, kMaxSurrenderDiscoveryRetries);
            discovery_start_time_ = current_time;
            SetDiscoverySlots();
            return Result::Success();
        }

        LOG_INFO(
            "Winner silent through the full merge window — abandoning "
            "surrender");
        surrendered_in_election_ = false;
        surrender_discovery_retries_ = 0;
        if (node_role_ == NodeRole::NETWORK_MANAGER) {
            SetState(ProtocolState::FAULT_RECOVERY);
            StartElectionBackoff();
            return Result::Success();
        }
        return CreateNetwork();
    }

    if (!CanBecomeManager()) {
        // Without a term the node goes on listening for a network, and
        // holds on to none it heard
        discovery_start_time_ = current_time;
        DropTentativeNetwork();
        SetDiscoverySlots();
        return Result::Success();
    }

    // Not surrendered: discovery timed out with no network to join — create one.
    LOG_INFO("Discovery timeout - creating new network");
    Result created = CreateNetwork();
    if (!created && security_engine_ &&
        state_ != ProtocolState::NETWORK_MANAGER) {
        // The term could not be stored. The next try comes after another
        // discovery time, not at every call.
        discovery_start_time_ = current_time;
    }
    return created;
}

void NetworkService::NoteJoinRoundFailed(bool answered) {
    // A round does not count towards giving up while a beacon of another
    // network verified during it: that network has not been asked yet.
    // At most kMaxJoinRounds rounds are left out this way.
    bool other_network_heard =
        security_engine_ && security_engine_->TakeOtherNetworkHeard();
    const bool another_network_waits = other_network_heard;
    if (other_network_heard && uncounted_join_rounds_ >= kMaxJoinRounds) {
        other_network_heard = false;
    }
    if (other_network_heard) {
        ++uncounted_join_rounds_;
    }
    // A round that got no answer may have named a sponsor that does not
    // hear this node, as when the beacon it sent was a copy sent on by
    // someone else. The next round looks for another sender first.
    avoid_sponsor_ = security_engine_ && !answered ? round_sponsor_ : 0;
    avoid_sponsor_until_ms_.reset();
    round_sponsor_ = 0;
    if (security_engine_) {
        // The node holds on to no network between two rounds, so the next
        // beacon that verifies, of any network that is not paused, starts
        // the next round
        security_engine_->LeaveNetwork();
    }
    if (!other_network_heard && failed_join_rounds_ < UINT8_MAX) {
        ++failed_join_rounds_;
    }
    const uint8_t rounds = failed_join_rounds_;
    join_refused_network_id_ = network_id_;
    join_refused_superframe_ms_ =
        superframe_service_ ? superframe_service_->GetSuperframeDuration() : 0;
    const bool given_up = rounds >= kMaxJoinRounds;
    const uint32_t pause_superframes =
        given_up ? kJoinSuspendedSuperframes : (1u << rounds);
    const uint64_t pause_ms =
        static_cast<uint64_t>(pause_superframes) * join_refused_superframe_ms_;
    join_holdoff_until_ms_ =
        GetRTOS().getTickCount() +
        static_cast<uint32_t>(std::min<uint64_t>(pause_ms, UINT32_MAX / 4));
    if (another_network_waits) {
        // The networks that were heard and not asked come first: this one
        // starts no round for as many rounds as the list holds networks
        const uint64_t round_ms = static_cast<uint64_t>(GetJoinTimeout()) +
                                  join_refused_superframe_ms_;
        PauseNetwork(network_id_,
                     GetRTOS().getTickCount() +
                         static_cast<uint32_t>(std::min<uint64_t>(
                             kPausedNetworks * round_ms, UINT32_MAX / 4)));
    }
    if (!given_up) {
        LOG_INFO(
            "Join round %u with network 0x%04X failed: next round in %" PRIu32
            " superframes",
            rounds, join_refused_network_id_, pause_superframes);
    } else if (node_role_ == NodeRole::NODE_ONLY) {
        LOG_WARNING(
            "Join suspended: network 0x%04X did not admit this node in %u "
            "rounds. Asking again every %" PRIu32 " superframes",
            join_refused_network_id_, rounds, pause_superframes);
    } else {
        LOG_WARNING(
            "Join given up: network 0x%04X did not admit this node in %u "
            "rounds. Creating a network at the next discovery timeout",
            join_refused_network_id_, rounds);
    }
}

void NetworkService::PauseNetwork(uint16_t network_id, uint32_t until_ms) {
    if (network_id == 0) {
        return;
    }
    const uint32_t now = GetRTOS().getTickCount();
    PausedNetwork* target = nullptr;
    for (PausedNetwork& entry : paused_networks_) {
        if (entry.network_id == network_id) {
            target = &entry;
            break;
        }
    }
    if (!target) {
        // A free entry or one whose pause is over, else the one that ends
        // first
        for (PausedNetwork& entry : paused_networks_) {
            if (entry.network_id == 0 ||
                utils::TimeReached(now, entry.until_ms)) {
                target = &entry;
                break;
            }
            if (!target ||
                static_cast<int32_t>(entry.until_ms - target->until_ms) < 0) {
                target = &entry;
            }
        }
    }
    target->network_id = network_id;
    target->until_ms = until_ms;
}

bool NetworkService::IsJoinHeldOff(uint16_t network_id) const {
    if (network_id == 0) {
        return false;
    }
    const uint32_t now = GetRTOS().getTickCount();
    for (const PausedNetwork& entry : paused_networks_) {
        if (entry.network_id == network_id &&
            !utils::TimeReached(now, entry.until_ms)) {
            return true;
        }
    }
    if (!join_holdoff_until_ms_ || network_id != join_refused_network_id_) {
        return false;
    }
    return !utils::TimeReached(now, *join_holdoff_until_ms_);
}

void NetworkService::ResetJoinRounds() {
    failed_join_rounds_ = 0;
    uncounted_join_rounds_ = 0;
    avoid_sponsor_ = 0;
    unanswered_sponsor_ = 0;
    avoid_sponsor_until_ms_.reset();
    round_sponsor_ = 0;
    join_refused_network_id_ = 0;
    join_refused_superframe_ms_ = 0;
    join_holdoff_until_ms_.reset();
    paused_networks_ = {};
}

Result NetworkService::PerformJoining(uint32_t timeout_ms) {
    uint32_t current_time = GetRTOS().getTickCount();
    uint32_t end_time = joining_start_time_ + timeout_ms;

    // If we're already in JOINING state, just wait for join response or timeout
    if (GetState() == ProtocolState::JOINING) {
        // Check if join timeout has elapsed
        if (utils::TimeReached(current_time, end_time)) {
            LOG_INFO("Join timeout - Fault recovery state");
            NoteJoinRoundFailed(false);
            SetState(ProtocolState::FAULT_RECOVERY);
            return Result::Success();
        }
    }

    // Still waiting for join response - do nothing, let the protocol continue
    return Result::Success();
}

uint32_t NetworkService::GetNMElectionTimeout() const {
    uint32_t window_ms =
        superframe_service_ ? 2 * superframe_service_->GetSlotDuration() : 2000;
    if (!nm_election_start_ms_) {
        return window_ms;
    }
    const uint32_t end_time = *nm_election_start_ms_ + window_ms;
    const uint32_t now = GetRTOS().getTickCount();
    return utils::TimeReached(now, end_time) ? 0 : end_time - now;
}

Result NetworkService::PerformNMElection() {
    if (state_ != ProtocolState::NM_ELECTION) {
        return Result::Success();
    }
    if (GetNMElectionTimeout() == 0) {
        // A node that surrendered to a higher-priority claimant must not
        // re-create a network — the winner is still out there. Enter
        // DISCOVERY to keep listening for the winner's sync beacon.
        if (surrendered_in_election_) {
            LOG_INFO(
                "NM_ELECTION deadline reached but previously surrendered — "
                "entering DISCOVERY instead of creating network");
            network_found_ = false;
            network_creator_ = false;
            selected_sponsor_ = 0;
            discovery_start_time_ = GetRTOS().getTickCount();
            SetDiscoverySlots();
            SetState(ProtocolState::DISCOVERY);
            return Result::Success();
        }
        LOG_INFO("NM_ELECTION deadline reached, creating network");
        Result created = CreateNetwork();
        if (!created && security_engine_ &&
            state_ == ProtocolState::NM_ELECTION) {
            // No term could be started: the node listens for a network
            // and does not try again in every slot
            network_found_ = false;
            network_creator_ = false;
            selected_sponsor_ = 0;
            discovery_start_time_ = GetRTOS().getTickCount();
            SetDiscoverySlots();
            SetState(ProtocolState::DISCOVERY);
        }
        if (created && state_ == ProtocolState::NETWORK_MANAGER) {
            // Another member may have been elected at the same instant
            superframes_since_election_ = 0;
            last_announced_layout_ = 0;
            listens_after_election_ = true;
        }
        return created;
    }
    return Result::Success();
}

void NetworkService::SetNumberOfSlotsPerSuperframe(SlotCount slots) {
    number_of_slots_per_superframe_ = slots;
}

void NetworkService::SetMaxHopCount(uint8_t max_hops) {
    current_network_depth_ = max_hops;
}

uint8_t NetworkService::GetHopDistanceToNM() const {
    if (network_manager_ == node_address_) {
        return 0;  // We are the Network Manager
    }

    auto nm_node = routing_table_->FindNode(network_manager_);
    if (nm_node && nm_node->is_active) {
        return nm_node->routing_entry.hop_count;
    }

    // Without an active route the sync beacon this node follows tells the
    // distance: one hop more than the node that sent it
    const uint8_t beacon_hops = beacon_hops_to_nm_;
    if (beacon_hops != 0) {
        return beacon_hops;
    }
    if (nm_node) {
        return nm_node->routing_entry.hop_count;
    }

    // If we don't know our distance, default to 1
    return 1;
}

// Helper method implementations

std::pair<bool, uint8_t> NetworkService::ShouldAcceptJoin(
    AddressType node_address, uint8_t requested_slots, uint8_t hops,
    size_t pending_node_count, uint8_t pending_slot_count) {

    // The requesting node's own entry (a repeated request or a re-join) is
    // not counted against it
    const auto existing = routing_table_->FindNode(node_address);
    const size_t other_nodes = routing_table_->GetSize() - (existing ? 1 : 0);

    // Check network capacity including already-pending joins
    if (other_nodes + pending_node_count >= config_.slots.max_network_nodes) {
        LOG_WARNING("Network at capacity, rejecting node 0x%04X", node_address);
        return {false, 0};
    }

    if (hops > config_.max_hops) {
        LOG_WARNING("Node 0x%04X is too far (hops %d), rejecting", node_address,
                    hops);
        return {false, 0};
    }

    // Check available slots accounting for pending joins
    uint8_t allocated_data_slots = GetAllocatedDataSlots();
    if (existing && existing->is_active) {
        allocated_data_slots -= std::min<uint8_t>(
            allocated_data_slots, existing->GetAllocatedDataSlots());
    }
    uint8_t total_committed = (allocated_data_slots + pending_slot_count >
                               config_.slots.max_data_slots)
                                  ? config_.slots.max_data_slots
                                  : allocated_data_slots + pending_slot_count;
    uint8_t available_slots = config_.slots.max_data_slots - total_committed;
    if (available_slots == 0) {
        LOG_WARNING("No slots available, rejecting node 0x%04X", node_address);
        return {false, 0};
    }

    // Allocate requested slots or maximum available
    uint8_t allocated_slots = std::min(requested_slots, available_slots);

    LOG_INFO("Accepting node 0x%04X with %d slots (requested %d)", node_address,
             allocated_slots, requested_slots);

    return {true, allocated_slots};
}

uint8_t NetworkService::GetAllocatedDataSlots() const {
    // Accumulate in a wider type and clamp to the configured budget so a single
    // out-of-range (e.g. corrupted) per-node count can never overflow uint8_t
    // and produce a bogus superframe size.
    // One pointer is captured, so that the visitor needs no heap
    struct Sum {
        uint16_t total_allocated = 0;
        bool is_self_active = false;
        AddressType self = 0;
    } sum;

    sum.self = node_address_;
    routing_table_->ForEachNode([&sum](const NetworkNodeRoute& node) {
        if (!node.is_active) {
            return;
        }
        sum.total_allocated += node.GetAllocatedDataSlots();
        if (node.GetAddress() == sum.self) {
            sum.is_self_active = true;
        }
    });
    uint16_t total_allocated = sum.total_allocated;
    if (!sum.is_self_active) {
        total_allocated += local_allocated_data_slots_;
    }

    return static_cast<uint8_t>(std::min<uint16_t>(
        total_allocated, static_cast<uint16_t>(config_.slots.max_data_slots)));
}

uint32_t NetworkService::GetJoinTimeout() {
    if (!superframe_service_) {
        return 60000;
    }

    return superframe_service_->GetSuperframeDuration() *
           kJoinTimeoutSuperframes;
}

namespace {

/// Offset of the manager address in the payload of the 2.0.0 sync beacon,
/// after network id, slot count and slot duration
constexpr size_t kLegacyBeaconManagerOffset = 6;

/**
 * @brief Whether a sync beacon's schedule parameters are internally consistent
 *
 * Every node lays out its superframe from the beacon, so a beacon is discarded
 * as a whole when it announces a depth beyond the protocol limit, a hop count
 * above its own depth, a superframe larger than this node can schedule, a
 * superframe that cannot hold the sync band and the control band the beacon
 * announces, slots of no duration, or a manager that is no node (address 0
 * or the broadcast address). Every bound comes from the beacon or from a
 * fixed size, none from the slot configuration of this node.
 */
bool IsPlausibleSyncBeacon(const SyncBeaconMessage& beacon) {
    if (beacon.GetSlotDuration() == 0) {
        return false;
    }
    const AddressType manager = beacon.GetNetworkManager();
    if (manager == 0 || manager == kBroadcastAddress) {
        return false;
    }
    const uint8_t depth = beacon.GetMaxHops();
    if (depth > LoRaMeshProtocolConfig::kMaxHopsLimit ||
        beacon.GetHopCount() > depth) {
        return false;
    }
    const SlotCount total_slots = beacon.GetTotalSlots();
    if (total_slots > kMaxSuperframeSlots) {
        return false;
    }
    // One sync slot per hop layer, then one control slot per node
    const uint32_t announced_bands =
        static_cast<uint32_t>(depth) + 1 + beacon.GetNodeCount();
    return total_slots == 0 || announced_bands <= total_slots;
}

}  // namespace

wire::IncompatibleNetwork NetworkService::CheckBeaconCompatibility(
    const BaseMessage& message) const {
    wire::IncompatibleNetwork info;
    if (message.GetType() == MessageType::SYNC_BEACON_LEGACY) {
        // Only the network and its manager are read from a beacon of
        // release 2.0.0, never its timing
        const auto payload = message.GetPayload();
        if (payload.size() >= kLegacyBeaconManagerOffset + 2) {
            info.network_id = static_cast<uint16_t>(
                payload[0] | (static_cast<uint16_t>(payload[1]) << 8));
            info.network_manager = static_cast<AddressType>(
                payload[kLegacyBeaconManagerOffset] |
                (static_cast<uint16_t>(payload[kLegacyBeaconManagerOffset + 1])
                 << 8));
        }
        info.reason = wire::BeaconRefusal::kLegacyFormat;
        info.seen = 0;
        info.expected = wire::kWireVersion;
        return info;
    }

    // In authenticated mode every beacon carries a network time and sets
    // the flag that announces it
    const uint8_t required_flags =
        security_engine_ ? wire::kAuthenticatedLayoutFlags : 0;
    const uint8_t supported_flags =
        wire::kSupportedLayoutFlags | required_flags;
    const size_t expected_size =
        SyncBeaconHeader::SyncBeaconFieldsSize() +
        (security_engine_ ? wire::kBeaconNetTimeSize : 0);
    if (message.GetPayload().size() != expected_size) {
        info.reason = wire::BeaconRefusal::kSize;
        info.seen = static_cast<uint8_t>(message.GetPayload().size());
        info.expected = static_cast<uint8_t>(expected_size);
        return info;
    }

    auto beacon = SyncBeaconMessage::CreateFromBaseMessage(message);
    if (!beacon) {
        return info;
    }
    info.network_id = beacon->GetNetworkId();
    info.network_manager = beacon->GetNetworkManager();

    const SyncBeaconHeader& header = beacon->GetHeader();
    if (header.GetWireVersion() != wire::kWireVersion) {
        info.reason = wire::BeaconRefusal::kOtherWireVersion;
        info.seen = header.GetWireVersion();
        info.expected = wire::kWireVersion;
    } else if ((header.GetLayoutFlags() & ~supported_flags) != 0 ||
               (header.GetLayoutFlags() & required_flags) != required_flags) {
        // A flag this firmware does not implement, or a beacon of the other
        // protection
        info.reason = wire::BeaconRefusal::kLayoutFlags;
        info.seen = header.GetLayoutFlags();
        info.expected = supported_flags;
    } else if (header.GetConfigHash() != wire::kConfigHashUnchecked &&
               header.GetConfigHash() != config_.slots.ConfigHash()) {
        info.reason = wire::BeaconRefusal::kConfigHash;
        info.seen = header.GetConfigHash();
        info.expected = config_.slots.ConfigHash();
    }
    return info;
}

uint8_t NetworkService::AnnouncedLayoutFlags() const {
    return data_band_order_in_use_ == DataBandOrder::INTERLEAVED
               ? wire::kLayoutFlagDataBandOrder
               : uint8_t{0};
}

void NetworkService::ReportIncompatibleNetwork(
    const wire::IncompatibleNetwork& info) {
    if (incompatible_beacon_count_ < UINT32_MAX) {
        ++incompatible_beacon_count_;
    }
    for (const auto& reported : reported_incompatible_) {
        if (reported.reason == info.reason &&
            reported.network_id == info.network_id) {
            return;
        }
    }
    reported_incompatible_[next_reported_incompatible_] = info;
    next_reported_incompatible_ =
        (next_reported_incompatible_ + 1) % reported_incompatible_.size();

    LOG_WARNING(
        "Incompatible network 0x%04X (manager 0x%04X): reason %d, beacon "
        "value %u, expected %u",
        info.network_id, info.network_manager, static_cast<int>(info.reason),
        static_cast<unsigned>(info.seen), static_cast<unsigned>(info.expected));
    if (incompatible_network_callback_) {
        incompatible_network_callback_(info);
    }
}

void NetworkService::SetIncompatibleNetworkCallback(
    IncompatibleNetworkCallback callback) {
    incompatible_network_callback_ = std::move(callback);
}

uint32_t NetworkService::GetIncompatibleBeaconCount() const {
    return incompatible_beacon_count_;
}

Result NetworkService::ProcessSyncBeacon(const BaseMessage& message,
                                         uint32_t reception_timestamp) {
    // A beacon of another format, version, layout or configuration changes
    // no state
    const wire::IncompatibleNetwork incompatible =
        CheckBeaconCompatibility(message);
    if (incompatible.reason != wire::BeaconRefusal::kNone) {
        ReportIncompatibleNetwork(incompatible);
        return Result::Success();
    }

    // A manager never synchronizes to another node's superframe. It ignores
    // the beacon of another network and reacts to its own network announced
    // under another manager.
    if (state_ == ProtocolState::NETWORK_MANAGER) {
        auto nm_beacon_opt = SyncBeaconMessage::CreateFromBaseMessage(message);
        if (!nm_beacon_opt.has_value()) {
            return Result::Success();
        }
        const auto& sb = *nm_beacon_opt;
        uint16_t bid = sb.GetNetworkId();
        if (network_id_ != 0 && bid != 0 && bid != network_id_) {
            LOG_DEBUG(
                "Ignoring SYNC_BEACON of network 0x%04X (ours: 0x%04X): "
                "separate networks stay separate",
                bid, network_id_.load());
            return Result::Success();
        }
        // In authenticated mode the network time of the beacon is part of
        // the decision
        const bool yields = security_engine_ ? YieldsToManagerByNetworkTime(sb)
                                             : YieldsToManagerOfSameNetwork(sb);
        if (!yields) {
            return Result::Success();
        }
        // The beacon that made this node yield is processed below like any
        // beacon heard in DISCOVERY, so the join starts with it
        YieldNetworkToManager(sb.GetNetworkManager());
    }

    // Process sync beacons in discovery, joining, normal operation, fault
    // recovery, and NM election states.
    if (state_ != ProtocolState::DISCOVERY &&
        state_ != ProtocolState::JOINING &&
        state_ != ProtocolState::NORMAL_OPERATION &&
        state_ != ProtocolState::FAULT_RECOVERY &&
        state_ != ProtocolState::NM_ELECTION) {
        LOG_DEBUG("Ignoring sync beacon in state %d",
                  static_cast<int>(state_.load()));
        return Result::Success();
    }

    // Deserialize sync beacon message
    auto sync_beacon_opt = SyncBeaconMessage::CreateFromBaseMessage(message);
    if (!sync_beacon_opt.has_value()) {
        LOG_ERROR("Failed to deserialize sync beacon message");
        return Result::Error(LoraMesherErrorCode::kSerializationError);
    }

    const auto& sync_beacon = *sync_beacon_opt;

    LOG_DEBUG(
        "Received sync beacon from 0x%04X, hop count %d at timestamp %" PRIu32,
        sync_beacon.GetSource(), sync_beacon.GetHopCount(),
        reception_timestamp);

    if (!IsPlausibleSyncBeacon(sync_beacon)) {
        CountRangeCheckFailure(RangeCheckFailure::kSyncBeacon);
        LOG_DEBUG(
            "Discarding sync beacon from 0x%04X: manager 0x%04X, hop %u of "
            "depth %u, %u nodes, %u total slots, slot duration %u ms",
            sync_beacon.GetSource(), sync_beacon.GetNetworkManager(),
            sync_beacon.GetHopCount(), sync_beacon.GetMaxHops(),
            sync_beacon.GetNodeCount(), sync_beacon.GetTotalSlots(),
            sync_beacon.GetSlotDuration());
        return Result::Error(LoraMesherErrorCode::kInvalidParameter);
    }

    // A network that refused this node, or did not answer it, starts no new
    // join round until the pause after the failed round is over
    if ((state_ == ProtocolState::DISCOVERY ||
         state_ == ProtocolState::FAULT_RECOVERY) &&
        IsJoinHeldOff(sync_beacon.GetNetworkId())) {
        LOG_DEBUG("Ignoring sync beacon of network 0x%04X: join paused",
                  sync_beacon.GetNetworkId());
        return Result::Success();
    }

    if (TakeEarlierCopy(sync_beacon, reception_timestamp)) {
        return Result::Success();
    }

    if (IsAvoidedSponsor(sync_beacon)) {
        LOG_DEBUG(
            "Sync beacon from 0x%04X starts no join round yet: the last "
            "round through it got no answer",
            sync_beacon.GetSource());
        return Result::Success();
    }

    uint32_t current_time = GetRTOS().getTickCount();
    if (last_sync_beacon_received_ &&
        current_time - *last_sync_beacon_received_ <
            superframe_service_->GetSuperframeDuration() / 2) {
        LOG_DEBUG("Received sync beacon too soon after previous one, ignoring");
        if (security_engine_) {
            // The beacon verified. A node that waits for the answer of one
            // network notes that another one is on the air.
            security_engine_->NoteOtherNetwork(sync_beacon.GetNetworkId());
        }
        return Result::Success();
    }

    // In authenticated mode the network time of the beacon decides what
    // it may change
    if (security_engine_) {
        if (!sync_beacon.GetHeader().HasNetTime()) {
            return Result::Success();
        }
        if (IsBeaconOutOfStep(sync_beacon, reception_timestamp)) {
            LOG_DEBUG(
                "Sync beacon from 0x%04X outside the node's sync slots "
                "or of the time it already follows, ignoring",
                sync_beacon.GetSource());
            return Result::Success();
        }
        const security::BeaconTiming timing =
            MakeBeaconTiming(sync_beacon, reception_timestamp);
        const security::BeaconVerdict verdict = security_engine_->OnBeacon(
            sync_beacon.GetNetworkId(), sync_beacon.GetNetworkManager(),
            sync_beacon.GetHeader().GetNetTime(), current_time, &timing);
        switch (verdict) {
            case security::BeaconVerdict::kForeign:
            case security::BeaconVerdict::kRefuse:
            case security::BeaconVerdict::kEarlier:
                LOG_DEBUG(
                    "Sync beacon from 0x%04X changes nothing (verdict %d)",
                    sync_beacon.GetSource(), static_cast<int>(verdict));
                return Result::Success();
            case security::BeaconVerdict::kHold:
                HoldSyncBeacon(sync_beacon, current_time);
                return Result::Success();
            case security::BeaconVerdict::kChallenge:
                // Too far ahead to follow, or the timing budget is used
                // up: the node joins again, with this beacon as its
                // tentative context
                LOG_WARNING(
                    "Sync beacon needs a join under a new challenge: "
                    "joining again");
                election_deadline_ms_.reset();
                selected_sponsor_ = 0;
                SetState(ProtocolState::DISCOVERY);
                security_engine_->AdoptTentative(
                    sync_beacon.GetNetworkId(), sync_beacon.GetNetworkManager(),
                    sync_beacon.GetHeader().GetNetTime());
                break;
            case security::BeaconVerdict::kFollow:
            case security::BeaconVerdict::kConfirm:
            default:
                break;
        }
    }

    // Foreign-beacon guard for stable operating states: don't silently adopt a
    // different network's identity.  DISCOVERY / FAULT_RECOVERY / NM_ELECTION
    // may join any live network, so they fall through.
    {
        uint16_t bid = sync_beacon.GetNetworkId();
        if (network_id_ != 0 && bid != 0 && bid != network_id_) {
            if (state_ == ProtocolState::NORMAL_OPERATION ||
                state_ == ProtocolState::JOINING) {
                LOG_DEBUG(
                    "Ignoring foreign SYNC_BEACON (net 0x%04X vs ours "
                    "0x%04X)",
                    bid, network_id_.load());
                return Result::Success();
            }
            // DISCOVERY, FAULT_RECOVERY, NM_ELECTION: fall through and join
            // whichever live network we detected.
        }

        // A warm-restarted manager listening for its network only reacts to
        // that network: another manager runs it now, so the node joins it
        // instead of resuming it and creating a second manager.
        if (manager_resume_deadline_ms_) {
            if (bid == 0 || bid != network_id_) {
                LOG_DEBUG(
                    "Ignoring SYNC_BEACON of network 0x%04X while listening "
                    "for network 0x%04X",
                    bid, network_id_.load());
                return Result::Success();
            }
            LOG_INFO(
                "Network 0x%04X is managed by 0x%04X: joining it instead of "
                "resuming it",
                bid, sync_beacon.GetNetworkManager());
            manager_resume_deadline_ms_.reset();
            std::lock_guard<std::mutex> lock(reservations_mutex_);
            control_slot_reservations_.clear();
        }
    }

    // A control slot index is valid under the manager that granted it. A
    // member that hears its network under another manager gives the index
    // back and asks the manager of the beacon for one, like a node that
    // hears the beacon in DISCOVERY.
    if (state_ == ProtocolState::NORMAL_OPERATION &&
        NamesAnotherManager(sync_beacon)) {
        if (KeepsManagerAgainst(sync_beacon)) {
            LOG_DEBUG(
                "Ignoring SYNC_BEACON of manager 0x%04X: this node's manager "
                "0x%04X outranks it and is still heard",
                sync_beacon.GetNetworkManager(), network_manager_.load());
            return Result::Success();
        }
        LeaveManagerFor(sync_beacon);
    }

    // Only a beacon of the network this node follows counts as received, so
    // a foreign network nearby does not hide the loss of its own manager
    last_sync_beacon_received_ = current_time;
    sync_beacon_hop_used_ = sync_beacon.GetHopCount();
    followed_beacon_source_ = sync_beacon.GetSource();
    if (security_engine_) {
        // The distance a sponsor reports with a timing proof
        security_engine_->SetDistanceToManager(static_cast<uint8_t>(
            std::min<unsigned>(sync_beacon.GetHopCount() + 1u, UINT8_MAX)));
    }

    {
        std::lock_guard<std::mutex> lock(network_mutex_);
        bool params_changed = false;
        bool layout_changed = false;

        // Update network manager from the sync beacon header
        AddressType beacon_nm = sync_beacon.GetNetworkManager();
        if (network_manager_ != beacon_nm) {
            network_manager_ = beacon_nm;
            params_changed = true;
            LOG_INFO("Updated network manager to 0x%04X from sync beacon",
                     beacon_nm);
        }

        // Preserve stable network_id_ from beacon (survives NM elections)
        uint16_t beacon_network_id = sync_beacon.GetNetworkId();
        if (beacon_network_id != 0 && network_id_ != beacon_network_id) {
            network_id_ = beacon_network_id;
            LOG_INFO("Stored network_id 0x%04X from sync beacon",
                     network_id_.load());
        }

        // Cancel any pending election — a live NM is broadcasting
        if ((state_ == ProtocolState::FAULT_RECOVERY ||
             state_ == ProtocolState::NM_ELECTION) &&
            election_deadline_ms_) {
            LOG_INFO(
                "Cancelling NM election: received sync beacon from NM 0x%04X",
                beacon_nm);
            election_deadline_ms_.reset();
        }

        // Store max_hops from the sync beacon for slot allocation calculations
        uint8_t beacon_max_hops = sync_beacon.GetMaxHops();
        if (beacon_max_hops != current_network_depth_) {
            SetMaxHopCount(beacon_max_hops);
            params_changed = true;
            layout_changed = true;
            LOG_DEBUG("Updated network max_hops to %d from sync beacon",
                      current_network_depth_);
        }

        // Ignore an empty (corrupt) superframe size; otherwise adopt the
        // NM-announced slot count.
        SlotCount total_slots = sync_beacon.GetTotalSlots();
        if (total_slots != 0 &&
            total_slots != number_of_slots_per_superframe_) {
            SetNumberOfSlotsPerSuperframe(total_slots);
            params_changed = true;
            layout_changed = true;
            LOG_DEBUG(
                "Updated number_of_slots_per_superframe_ to %d from sync "
                "beacon",
                number_of_slots_per_superframe_);
        }

        // Store authoritative node count from NM's sync beacon, clamped to the
        // configured maximum so a corrupt beacon can't overflow our schedule.
        uint8_t node_count = std::min<uint8_t>(sync_beacon.GetNodeCount(),
                                               config_.slots.max_network_nodes);
        if (node_count != beacon_node_count_) {
            beacon_node_count_ = node_count;
            params_changed = true;
            layout_changed = true;
            LOG_DEBUG("Updated beacon_node_count_ to %d from sync beacon",
                      beacon_node_count_);
        }

        // The data band is laid out in the order the manager announces,
        // whatever this node's own configuration says
        const DataBandOrder announced_order =
            (sync_beacon.GetHeader().GetLayoutFlags() &
             wire::kLayoutFlagDataBandOrder) != 0
                ? DataBandOrder::INTERLEAVED
                : DataBandOrder::ASCENDING;
        if (announced_order != data_band_order_in_use_) {
            data_band_order_in_use_ = announced_order;
            params_changed = true;
            LOG_INFO("Data band order %d taken from the sync beacon",
                     static_cast<int>(announced_order));
        }

        if (params_changed) {
            MarkSlotTableDirty();
        }
        if (layout_changed) {
            // More changes tend to follow, and a member that misses the
            // beacon of one of them would lay out its data band wrongly
            NoteLayoutInMotion();
        } else if (layout_unsettled_beacons_ > 0) {
            --layout_unsettled_beacons_;
        }
    }

    // A member sends its routing frames in the control slot of its index.
    // When the manager announces a control band that ends before that slot
    // the manager no longer holds the index for this node: the node gives
    // it back and asks for one, like a node that hears the beacon in
    // DISCOVERY. A few beacons in a row are needed, since one beacon may
    // predate the layout this node already follows.
    if (state_ == ProtocolState::NORMAL_OPERATION &&
        my_control_slot_index_ != 0xFF &&
        my_control_slot_index_ >= beacon_node_count_) {
        beacons_without_control_slot_++;
        if (beacons_without_control_slot_ >= kBeaconsWithoutControlSlot) {
            LOG_WARNING(
                "Manager 0x%04X announces %d control slots and this node "
                "holds index %d: giving it back and joining again",
                network_manager_.load(), beacon_node_count_,
                my_control_slot_index_);
            my_control_slot_index_ = 0xFF;
            selected_sponsor_ = 0;
            beacons_without_control_slot_ = 0;
            control_slot_rejoins_++;
            SetState(ProtocolState::DISCOVERY);
        }
    } else {
        beacons_without_control_slot_ = 0;
    }

    // A node that lost its manager, or is electing itself, and hears a beacon
    // pivots to DISCOVERY so the block below joins the manager that sent it.
    // This holds for every role: a node with the NETWORK_MANAGER role would
    // otherwise restart discovery by creating a network next to the one it
    // just heard.
    if (state_ == ProtocolState::NM_ELECTION ||
        state_ == ProtocolState::FAULT_RECOVERY) {
        selected_sponsor_ = 0;  // reset so sponsor is picked from this beacon
        SetState(ProtocolState::DISCOVERY);
        if (security_engine_) {
            // The node joins again with this beacon as its tentative context
            security_engine_->AdoptTentative(
                sync_beacon.GetNetworkId(), sync_beacon.GetNetworkManager(),
                sync_beacon.GetHeader().GetNetTime());
        }
    }

    // Sync beacons are weak evidence: relayed beacons must not install
    // phantom multi-hop routes from a single observation. Install only when
    // the beacon comes directly from the NM. A relayed beacon keeps the
    // route to the NM fresh only when the next hop of that route forwarded
    // it, from no farther away than the route says: the beacon of another
    // neighbour says nothing about the path this node sends on.
    AddressType beacon_source = sync_beacon.GetSource();
    AddressType beacon_nm = sync_beacon.GetNetworkManager();
    uint8_t our_hop_count_to_nm = sync_beacon.GetHopCount() + 1;
    if (beacon_nm != node_address_) {
        beacon_hops_to_nm_ = our_hop_count_to_nm;
        superframe_counter_ = sync_beacon.GetSuperframeCounter();
        followed_manager_priority_ = sync_beacon.GetManagerPriority();
        followed_manager_term_ = sync_beacon.GetManagerTerm();
        current_time = GetRTOS().getTickCount();
        bool direct_nm_beacon = (beacon_source == beacon_nm);
        const auto nm_route = routing_table_->FindNode(beacon_nm);
        const bool has_route = nm_route && nm_route->is_active;
        if (direct_nm_beacon) {
            // Don't displace an existing indirect route on a sync-beacon
            // observation alone: the direct link could be unidirectional.
            // The indirect route is not refreshed either, its own next hop
            // keeps it alive.
            const bool have_indirect =
                has_route && nm_route->next_hop != beacon_nm;
            if (!have_indirect) {
                uint8_t beacon_quality =
                    routing_table_->GetDirectLinkQuality(beacon_source);
                if (beacon_quality == 0) {
                    beacon_quality = types::protocols::lora_mesh::
                        NetworkNodeRoute::LinkQualityStats::kProvisionalQuality;
                }
                bool route_updated = routing_table_->UpdateRoute(
                    beacon_source, beacon_nm, our_hop_count_to_nm,
                    beacon_quality, config_.slots.default_data_slots, 0,
                    current_time);
                if (route_updated) {
                    LOG_DEBUG(
                        "Updated route to NM 0x%04X via 0x%04X, hop_count=%d",
                        beacon_nm, beacon_source, our_hop_count_to_nm);
                }
            }
        } else if (has_route && nm_route->next_hop == beacon_source &&
                   our_hop_count_to_nm <= nm_route->routing_entry.hop_count) {
            routing_table_->RefreshRoute(beacon_nm, current_time);
        }
    }

    // Special handling for DISCOVERY state: sync beacon indicates existing network
    if (state_ == ProtocolState::DISCOVERY) {
        AddressType source = sync_beacon.GetSource();

        // Sponsor selection: Use first sync beacon sender as sponsor
        if (selected_sponsor_ == 0) {
            selected_sponsor_ = source;
            round_sponsor_ = source;
            unanswered_sponsor_ = avoid_sponsor_;
            avoid_sponsor_ = 0;
            avoid_sponsor_until_ms_.reset();
            LOG_INFO(
                "Selected sponsor node 0x%04X from first sync beacon received",
                selected_sponsor_);
        }

        auto network_id = sync_beacon.GetNetworkId();
        LOG_INFO("Discovery: Found existing network with id 0x%04X",
                 network_id);

        AddressType network_manager = sync_beacon.GetNetworkManager();

        // Trigger transition to JOINING state
        LOG_INFO("Transitioning from DISCOVERY to JOINING for network 0x%04X",
                 network_id);

        Result join_result = StartJoining(network_manager, GetJoinTimeout());
        if (!join_result.IsSuccess()) {
            LOG_ERROR("Failed to start joining process: %s",
                      join_result.GetErrorMessage().c_str());
        }
        // Add the source as a direct neighbor, but only mark as NM if it actually is
        bool is_network_manager = (source == network_manager);
        UpdateNetworkNode(source, is_network_manager,
                          config_.slots.default_data_slots);

        // Adopt the Network Manager's superframe timing for the join schedule
        Result sync_result = PerformTimingSynchronization(
            sync_beacon, reception_timestamp, "Discovery");
        if (!sync_result.IsSuccess()) {
            LOG_WARNING("Discovery timing synchronization failed: %s",
                        sync_result.GetErrorMessage().c_str());
            // Continue with joining process even if synchronization fails
        }
        AnchorSecurityToBeacon(sync_beacon, reception_timestamp);

        // The join timeout counts superframes of the network just taken
        LOG_INFO("Join timeout: %" PRIu32 " ms (%" PRIu32 " superframes)",
                 GetJoinTimeout(), kJoinTimeoutSuperframes);

        no_received_sync_beacon_count_ = 0;  // Reset missed beacon counter
        sync_beacon_outstanding_ = false;

        return join_result;
    }

    {
        // The beacon is heard: the node sleeps in its unused slots again
        if (listening_widened_.exchange(false)) {
            MarkSlotTableDirty();
        }
        Result rebuild_result = UpdateSlotTableIfDirty(false);
        if (!rebuild_result.IsSuccess()) {
            LOG_ERROR("Failed to update slot table: %s",
                      rebuild_result.GetErrorMessage().c_str());
            return rebuild_result;
        }
    }

    // Capture forwarding decision and slot duration before stopping the
    // superframe service, so the beacon is queued inside the pre_start_action
    // callback (while the service is still stopped) and the update task cannot
    // reach the SYNC_BEACON_TX slot before ForwardSyncBeacon() has queued it.
    bool should_forward = ShouldForwardSyncBeacon(sync_beacon);
    uint32_t slot_duration = sync_beacon.GetSlotDuration();

    // Perform timing synchronization with Network Manager
    // The action captures one pointer, which std::function stores inline
    struct ForwardAction {
        NetworkService* service;
        const SyncBeaconMessage* beacon;
        uint32_t slot_duration;
        bool should_forward;
    };

    const ForwardAction forward_action{this, &sync_beacon, slot_duration,
                                       should_forward};
    Result sync_result = PerformTimingSynchronization(
        sync_beacon, reception_timestamp, "Normal", [&forward_action]() {
            // Invoked after SynchronizeWith() but before StartSuperframe(),
            // so the update task cannot run yet — no race condition possible.
            if (forward_action.should_forward) {
                Result forward_result =
                    forward_action.service->ForwardSyncBeacon(
                        *forward_action.beacon, forward_action.slot_duration);
                if (!forward_result.IsSuccess()) {
                    LOG_WARNING("Failed to forward sync beacon: %s",
                                forward_result.GetErrorMessage().c_str());
                }
            }
        });
    if (!sync_result.IsSuccess()) {
        LOG_WARNING("Normal operation timing synchronization failed: %s",
                    sync_result.GetErrorMessage().c_str());
        // Continue even if synchronization fails
    }
    if (security_engine_) {
        security_engine_->TimingTaken(schedule_moved_by_beacon_);
        RestartTimingStep();
    }
    AnchorSecurityToBeacon(sync_beacon, reception_timestamp);
    RenewTimingBudgetIfDue();

    no_received_sync_beacon_count_ = 0;  // Reset missed beacon counter
    sync_beacon_outstanding_ = false;
    if (settled_superframes_ < UINT8_MAX) {
        ++settled_superframes_;
    }
    if (beacons_since_join_ < kJoinAnnounceBeacons) {
        ++beacons_since_join_;
    }
    if (awaiting_resync_.exchange(false)) {
        LOG_INFO("Schedule confirmed by a sync beacon after the resume");
    }

    return Result::Success();
}

bool NetworkService::IsAvoidedSponsor(const SyncBeaconMessage& sync_beacon) {
    if (!security_engine_ || avoid_sponsor_ == 0 ||
        state_ != ProtocolState::DISCOVERY ||
        sync_beacon.GetSource() != avoid_sponsor_) {
        return false;
    }
    const uint32_t now = GetRTOS().getTickCount();
    if (!avoid_sponsor_until_ms_) {
        // Another sender of this network has kAvoidSponsorSuperframes to
        // show up. After that this sender is the only one there is.
        const uint32_t superframe_ms =
            static_cast<uint32_t>(sync_beacon.GetTotalSlots()) *
            sync_beacon.GetSlotDuration();
        avoid_sponsor_until_ms_ =
            now + kAvoidSponsorSuperframes * superframe_ms;
        return true;
    }
    if (!utils::TimeReached(now, *avoid_sponsor_until_ms_)) {
        return true;
    }
    avoid_sponsor_ = 0;
    avoid_sponsor_until_ms_.reset();
    return false;
}

bool NetworkService::TakeEarlierCopy(const SyncBeaconMessage& sync_beacon,
                                     uint32_t reception_timestamp) {
    if (!security_engine_ || state_ != ProtocolState::NORMAL_OPERATION ||
        !superframe_service_ || !sync_beacon.GetHeader().HasNetTime()) {
        return false;
    }
    const security::BeaconTiming timing =
        MakeBeaconTiming(sync_beacon, reception_timestamp);
    const uint32_t net_time = sync_beacon.GetHeader().GetNetTime();
    if (!security_engine_->IsEarlierCopy(sync_beacon.GetNetworkId(),
                                         sync_beacon.GetNetworkManager(),
                                         net_time, timing)) {
        return false;
    }
    if (security_engine_->OnBeacon(sync_beacon.GetNetworkId(),
                                   sync_beacon.GetNetworkManager(), net_time,
                                   GetRTOS().getTickCount(), &timing) !=
        security::BeaconVerdict::kEarlier) {
        return true;
    }
    LOG_INFO(
        "Sync beacon from 0x%04X puts the superframe earlier than the copy "
        "followed before: taking its timing",
        sync_beacon.GetSource());
    // Only the timing is taken. The beacon was counted, forwarded and used
    // for the slot table when its first copy was followed.
    Result sync_result = PerformTimingSynchronization(
        sync_beacon, reception_timestamp, "Earlier copy");
    if (!sync_result.IsSuccess()) {
        LOG_WARNING("Timing synchronization to an earlier copy failed: %s",
                    sync_result.GetErrorMessage().c_str());
    }
    security_engine_->TimingTaken(schedule_moved_by_beacon_);
    AnchorSecurityToBeacon(sync_beacon, reception_timestamp);
    return true;
}

void NetworkService::HoldSyncBeacon(const SyncBeaconMessage& sync_beacon,
                                    uint32_t current_time) {
    LOG_INFO(
        "Sync beacon of manager 0x%04X held until the next one confirms it",
        sync_beacon.GetNetworkManager());
    // The next beacon decides, so an election in progress waits for it
    const uint32_t wait_ms = 2 * sync_beacon.GetSuperframeDuration();
    if (election_deadline_ms_ &&
        utils::TimeReached(current_time + wait_ms, *election_deadline_ms_)) {
        election_deadline_ms_ = current_time + wait_ms;
    }
    if (state_ == ProtocolState::NM_ELECTION && nm_election_start_ms_) {
        nm_election_start_ms_ = current_time + wait_ms;
    }
    if (ShouldForwardSyncBeacon(sync_beacon)) {
        Result forward_result =
            ForwardSyncBeacon(sync_beacon, sync_beacon.GetSlotDuration());
        if (!forward_result.IsSuccess()) {
            LOG_WARNING("Failed to forward a held sync beacon: %s",
                        forward_result.GetErrorMessage().c_str());
        }
    }
}

bool NetworkService::StartedInSyncBand(uint32_t reception_timestamp,
                                       uint32_t time_on_air_ms) const {
    const uint32_t slot_ms = superframe_service_->GetSlotDuration();
    const uint32_t superframe_ms = superframe_service_->GetSuperframeDuration();
    if (slot_ms == 0 || superframe_ms == 0) {
        return true;
    }
    const uint32_t band_ms =
        (static_cast<uint32_t>(current_network_depth_) + 1) * slot_ms;
    const uint32_t tolerance_ms = slot_ms / 4;
    // A node can be late by its lateness bound, and a beacon that comes
    // that much before the node's superframe start is the one that puts
    // it right
    uint32_t early_ms = tolerance_ms;
    if (security_engine_) {
        const uint64_t bound = security::LatenessBoundMs(
            security_engine_->timing(), config_.guard_time_ms);
        early_ms = static_cast<uint32_t>(std::min<uint64_t>(
            std::max<uint64_t>(bound, tolerance_ms), superframe_ms / 2));
    }
    // Position of the start of the reception inside the superframe, moved
    // forward by the early tolerance so that a start before the superframe
    // counts as well
    const uint32_t superframe_start =
        GetRTOS().getTickCount() -
        superframe_service_->GetTimeSinceSuperframeStart();
    const uint32_t reception_start = reception_timestamp - time_on_air_ms;
    const int64_t elapsed =
        static_cast<int32_t>(reception_start - superframe_start);
    int64_t position = (elapsed + early_ms) % superframe_ms;
    if (position < 0) {
        position += superframe_ms;
    }
    return position < static_cast<int64_t>(band_ms) + early_ms + tolerance_ms;
}

bool NetworkService::IsBeaconOutOfStep(const SyncBeaconMessage& sync_beacon,
                                       uint32_t reception_timestamp) const {
    if (state_ != ProtocolState::NORMAL_OPERATION || !superframe_service_) {
        return false;
    }
    // A member that is not in step, from a resume until it follows a beacon,
    // takes the next beacon wherever it comes: its own schedule may be off
    if (!security_engine_->InStep()) {
        return false;
    }
    // A member that missed the beacon of this superframe listens for one
    // wherever it comes
    if (HeardSyncBeaconThisSuperframe()) {
        const uint32_t time_on_air_ms = CalculateTimeOnAir(
            static_cast<uint8_t>(sync_beacon.GetTotalSize() + BeaconTagSize()));
        if (!StartedInSyncBand(reception_timestamp, time_on_air_ms)) {
            return true;
        }
    }
    // A copy of the beacon the node follows already gives nothing
    return sync_beacon_hop_used_ != 0xFF &&
           sync_beacon.GetHeader().GetNetTime() ==
               security_engine_->SeenNetTime();
}

void NetworkService::AnchorSecurityToBeacon(
    const SyncBeaconMessage& sync_beacon, uint32_t reception_timestamp) {
    if (!security_engine_ || !sync_beacon.GetHeader().HasNetTime()) {
        return;
    }
    security_engine_->AnchorToBeacon(sync_beacon.GetHeader().GetNetTime(),
                                     reception_timestamp,
                                     GetSecuritySchedule());
}

bool NetworkService::ListensForAnotherManager() const {
    const uint8_t started = superframes_since_election_;
    // The first superframe always carries the beacon, so the nodes that
    // lost the manager find the network again at once
    if (!listens_after_election_ || started < 2 ||
        state_ != ProtocolState::NETWORK_MANAGER) {
        return false;
    }
    const uint32_t announced = last_announced_layout_;
    if (announced != 0 && announced != AnnouncedLayoutKey()) {
        // The members wait for this beacon to follow the new layout
        return false;
    }
    return ManagerListensInTurn(node_address_,
                                static_cast<uint8_t>(started - 2));
}

uint32_t NetworkService::AnnouncedLayoutKey() const {
    return (static_cast<uint32_t>(GetSlotCount()) << 16) |
           (static_cast<uint32_t>(current_network_depth_) << 8) |
           GetAllocatedControlSlots() | 0x80000000u;
}

Result NetworkService::SendSyncBeacon() {
    // One step per beacon of the manager
    superframe_counter_ = static_cast<uint8_t>(
        (superframe_counter_ + 1) %
        SuperframeCounterModulus(config_.slots.max_network_nodes));
    Result result = sync_beacon_service_->SendSyncBeacon(MakeSyncContext());
    if (result && listens_after_election_) {
        last_announced_layout_ = AnnouncedLayoutKey();
    }
    return result;
}

uint8_t NetworkService::GetSyncSubslotsPerSlot() const {
    uint32_t toa_ms = 0;
    if (hardware_manager_) {
        toa_ms = CalculateTimeOnAir(static_cast<uint8_t>(
            BaseHeader::Size() + SyncBeaconHeader::SyncBeaconFieldsSize() +
            (config_.frame_overhead != 0 ? wire::kAuthenticatedBeaconExtra
                                         : 0)));
    }
    const uint32_t slot_duration_ms =
        superframe_service_ ? superframe_service_->GetSlotDuration() : 0;
    if (slot_duration_ms == 0) {
        return std::max<uint8_t>(config_.sync_subslots.num_subslots, 1);
    }
    return SubslotScheduler::SubslotsThatFit(slot_duration_ms,
                                             config_.sync_subslots, toa_ms);
}

uint8_t NetworkService::GetSyncSlotsPerLayer() const {
    return SyncSlotsPerLayer(
        SyncPositionGroups(config_.slots.max_network_nodes),
        GetSyncSubslotsPerSlot());
}

SyncBeaconPosition NetworkService::GetSyncForwardPosition() const {
    const uint8_t subslots = GetSyncSubslotsPerSlot();
    const uint8_t max_nodes = config_.slots.max_network_nodes;
    return PickSyncBeaconPosition(
        max_nodes, SyncSlotsPerLayer(SyncPositionGroups(max_nodes), subslots),
        subslots, my_control_slot_index_, node_address_, superframe_counter_,
        config_.sync_subslots.strategy ==
            types::protocols::lora_mesh::SubslotAssignment::ADDRESS_MODULO);
}

Result NetworkService::ForwardSyncBeacon(
    const SyncBeaconMessage& original_beacon, uint32_t processing_delay) {
    return sync_beacon_service_->ForwardSyncBeacon(
        original_beacon, processing_delay, MakeSyncContext());
}

bool NetworkService::ShouldForwardSyncBeacon(const SyncBeaconMessage& beacon) {
    return sync_beacon_service_->ShouldForwardSyncBeacon(beacon,
                                                         MakeSyncContext());
}

Result NetworkService::HandleSuperframeStart() {
    // A forwarded sync beacon is only valid within the superframe in which it
    // was received. If the SYNC_BEACON_TX slot's subslot window already closed
    // before the forward completed, the queued copy persists into the next
    // superframe and would be transmitted with stale timing. Drop any leftover
    // before the new superframe's slot handlers run.
    message_queue_service_->ClearQueue(
        types::protocols::lora_mesh::SlotAllocation::SlotType::SYNC_BEACON_TX);
    relayed_join_target_count_ = 0;

    if (security_engine_ && state_ == ProtocolState::NETWORK_MANAGER) {
        // The manager's network time advances with its superframes. Without
        // a term for the next superframe the node sends nothing.
        Result time_result = security_engine_->ManagerSuperframeStart(
            GetSecuritySchedule(), GetRTOS().getTickCount());
        if (!time_result) {
            LOG_ERROR("Network time not advanced: %s",
                      time_result.GetErrorMessage().c_str());
        }
    }

    // Link quality tracking for active operational states only
    if (state_ == ProtocolState::NETWORK_MANAGER ||
        state_ == ProtocolState::NORMAL_OPERATION) {
        ScheduleRoutingMessageExpectations();
    }

    RetireExpiredHolds();

    // Periodic route cleanup runs in all states — stale routes should
    // expire regardless of protocol state (e.g., after entering
    // FAULT_RECOVERY or DISCOVERY following neighbor loss)
    {
        uint32_t current_time = GetRTOS().getTickCount();
        if ((current_time - last_cleanup_time_) >= kCleanupIntervalMs) {
            last_cleanup_time_ = current_time;
            RemoveInactiveNodes();
        }
    }

    // Sync beacon transmission is handled by slot-based processing
    // in ProcessSlotMessages() when SYNC_BEACON_TX slot is encountered.
    // This prevents duplicate transmissions at superframe start.
    if (listens_after_election_) {
        if (state_ != ProtocolState::NETWORK_MANAGER ||
            superframes_since_election_ > kManagerListenSuperframes) {
            listens_after_election_ = false;
        } else {
            ++superframes_since_election_;
        }
    }

    if (state_ == ProtocolState::NETWORK_MANAGER &&
        network_manager_ == node_address_) {
        if (PruneControlSlotReservations()) {
            pending_slot_table_rebuild_ = true;
        }

        Result result = ApplyPendingJoin();
        if (!result) {
            return result;
        }

        // Update current_network_depth_ from routing table
        uint8_t routing_max_hops = NextNetworkDepth();
        if (routing_max_hops != current_network_depth_) {
            SetMaxHopCount(routing_max_hops);
            LOG_INFO("Updated network max_hops to %d from routing table",
                     current_network_depth_);
            pending_slot_table_rebuild_ = true;
        }

        // Flush any deferred slot table rebuild (e.g., from mid-superframe slot requests).
        // This runs independently of ApplyPendingJoin; if both were pending simultaneously,
        // ApplyPendingJoin already cleared the flag and called UpdateSlotTable().
        if (pending_slot_table_rebuild_) {
            pending_slot_table_rebuild_ = false;
            Result rebuild_result = UpdateSlotTable();
            if (!rebuild_result) {
                LOG_ERROR("Failed to update slot table for pending join: %s",
                          rebuild_result.GetErrorMessage().c_str());
                return rebuild_result;
            }
        }

        LOG_DEBUG(
            "Network Manager superframe start - sync beacon will be sent in "
            "slot 0");

    } else if (state_ == ProtocolState::JOINING) {
        // A direct join is answered within the superframe of its request, so
        // a request still unanswered now has been lost (Slotted ALOHA).
        if (join_attempt_ == JoinAttempt::kSent) {
            if (message_queue_service_->HasMessage(MessageType::JOIN_REQUEST)) {
                message_queue_service_->RemoveMessage(
                    MessageType::JOIN_REQUEST);
            }
            if (join_retry_count_ < UINT8_MAX) {
                join_retry_count_++;
            }
            // A relayed response can still arrive during the next superframe
            join_backoff_remaining_ =
                DrawJoinBackoff() + (IsSponsoredJoin() ? 1 : 0);
            join_attempt_ = JoinAttempt::kIdle;
            LOG_DEBUG(
                "Join attempt unanswered (retry #%d), backoff: %d superframes",
                join_retry_count_, join_backoff_remaining_);
        }

        if (join_attempt_ == JoinAttempt::kScheduled) {
            // Its discovery slot did not occur (resync or a smaller band)
            ScheduleJoinAttempt();
        } else if (join_backoff_remaining_ > 0) {
            join_backoff_remaining_--;
        } else {
            ScheduleJoinAttempt();
        }

    } else if (state_ == ProtocolState::NORMAL_OPERATION) {
        // A beacon up to half a superframe before this start belongs to the
        // superframe starting now: a schedule slightly behind the network's
        // hears it first
        const bool beacon_arrived_early =
            superframe_service_ &&
            ReceivedSyncBeaconWithin(
                superframe_service_->GetSuperframeDuration() / 2);
        // A beacon is counted as missed once its superframe has ended, so
        // the beacon of the superframe starting now is not counted yet
        if (sync_beacon_outstanding_) {
            if (no_received_sync_beacon_count_ < UINT8_MAX) {
                no_received_sync_beacon_count_++;
            }
            settled_superframes_ = 0;
        }
        sync_beacon_outstanding_ = !beacon_arrived_early;
        if (no_received_sync_beacon_count_ >= kMaxNoReceivedSyncBeacons) {
            LOG_WARNING(
                "No sync beacon in %d consecutive superframes, entering "
                "FaultRecovery",
                kMaxNoReceivedSyncBeacons);
            SetState(ProtocolState::FAULT_RECOVERY);
            StartElectionBackoff();
        } else if (no_received_sync_beacon_count_ >=
                       kListenEverywhereThreshold ||
                   (no_received_sync_beacon_count_ > 0 &&
                    beacons_since_join_ == 0)) {
            // The superframe may have another length than the one this node
            // holds: after its own join, which can lengthen it, or after
            // beacons that did not come in the sync slots either
            ListenInEverySlot();
        } else if (no_received_sync_beacon_count_ >=
                   kExpandListeningThreshold) {
            ExpandSyncBeaconListening();
        }
    } else if (state_ == ProtocolState::FAULT_RECOVERY) {
        CheckElectionBackoff();
    }

    TurnOpenSuperframe();
    return Result::Success();
}

void NetworkService::HandleDiscoverySlotStart(uint8_t discovery_index) {
    if (state_ != ProtocolState::JOINING ||
        join_attempt_ != JoinAttempt::kScheduled ||
        discovery_index != join_request_disc_index_) {
        return;
    }

    Result result =
        SendJoinRequest(network_manager_, config_.slots.default_data_slots);
    if (!result) {
        LOG_ERROR("Failed to send JoinRequest: %s",
                  result.GetErrorMessage().c_str());
        return;
    }
    join_attempt_ = JoinAttempt::kSent;
}

Result NetworkService::ApplyPendingJoin() {
    // Only apply if we're the network manager and have pending joins
    if (state_ != ProtocolState::NETWORK_MANAGER ||
        network_manager_ != node_address_ || pending_joins_.empty()) {
        return Result::Success();
    }

    LOG_INFO("Applying %zu pending join request(s) at superframe boundary",
             pending_joins_.size());

    // Re-establish routes for all pending joins before rebuilding the slot table.
    // RemoveInactiveNodes() (called just before this function) may have expired
    // routes (is_active=false), causing IsDirectNeighbor() → false →
    // SLEEP instead of RX in UpdateSlotTable().
    for (const auto& pending : pending_joins_) {
        auto source = pending.GetSource();
        auto allocated_slots = pending.GetRequestedSlots();
        AddressType sponsor = pending.GetHeader().GetSponsorAddress();
        bool has_external_sponsor = (sponsor != 0 && sponsor != node_address_);
        AddressType route_next_hop;
        if (has_external_sponsor) {
            route_next_hop = routing_table_->FindNextHop(sponsor);
            if (route_next_hop == 0)
                route_next_hop = sponsor;
        } else {
            route_next_hop = source;
        }
        uint8_t routing_hop_count =
            pending.GetHopCount() + (has_external_sponsor ? 2 : 1);
        routing_table_->UpdateRoute(route_next_hop, source, routing_hop_count,
                                    255, allocated_slots, 0,
                                    GetRTOS().getTickCount());
        LOG_INFO(
            "Re-established route to joining node 0x%04X via 0x%04X (hops=%d)",
            source, route_next_hop, routing_hop_count);
    }

    // ApplyPendingJoin calls UpdateSlotTable() below; clear deferred flag to prevent a
    // redundant rebuild in HandleSuperframeStart() when both are pending simultaneously.
    pending_slot_table_rebuild_ = false;

    // Single UpdateSlotTable call after all routes are established
    Result result = UpdateSlotTable();
    if (!result) {
        LOG_ERROR("Failed to update slot table for pending joins: %s",
                  result.GetErrorMessage().c_str());
        pending_joins_.clear();
        return result;
    }

    for (const auto& pending : pending_joins_) {
        LOG_INFO("Node 0x%04X successfully added to network with %d slots",
                 pending.GetSource(), pending.GetRequestedSlots());
    }

    pending_joins_.clear();

    return Result::Success();
}

Result NetworkService::ForwardJoinRequest(
    const JoinRequestMessage& join_request) {
    if (state_ != ProtocolState::NORMAL_OPERATION &&
        state_ != ProtocolState::NETWORK_MANAGER) {
        LOG_WARNING("Ignoring join request in state: %d",
                    static_cast<int>(state_.load()));
        return Result::Success();
    }
    HoldSleepForRelayedJoin(join_request.GetSource());

    // Best-effort slot conversion; DISCOVERY_RX fallback TX handles delivery
    // regardless, so don't abort forwarding if no slot can be converted.
    ScheduleDiscoverySlotForwarding();

    // Calculate next hop towards network manager using routing table
    AddressType next_hop = routing_table_->FindNextHop(network_manager_);
    if (next_hop == 0) {
        // No route to network manager, try direct connection
        next_hop = network_manager_;
        LOG_WARNING(
            "No route to network manager 0x%04X, attempting direct connection",
            network_manager_.load());
        // TODO: This should be an error and remove the actual message.
    }

    // Create forwarded join request preserving original source and sponsor
    // Increment hop_count to track how many hops the message has traveled
    auto forwarded_request = JoinRequestMessage::Create(
        join_request.GetDestination(),
        join_request
            .GetSource(),  // Preserve original source for end-to-end tracking
        join_request.GetRequestedSlots(),
        // In authenticated mode the challenge travels with the request
        security_engine_ ? join_request.GetAdditionalInfo()
                         : std::vector<uint8_t>{},
        next_hop,  // Set next hop for routing
        join_request.GetHeader()
            .GetSponsorAddress(),       // Preserve sponsor address
        join_request.GetHopCount() + 1  // Increment hop count for forwarding
    );

    if (!forwarded_request) {
        LOG_ERROR("Failed to create forwarded join request");
        return Result(LoraMesherErrorCode::kMemoryError,
                      "Failed to create forwarded join request");
    }

    auto base_msg =
        message_queue_service_->NewMessage(forwarded_request->ToBaseMessage());
    Result queue_result = message_queue_service_->AddMessageToQueue(
        SlotAllocation::SlotType::DISCOVERY_TX, std::move(base_msg));
    if (!queue_result) {
        LOG_ERROR("Failed to queue forwarded join request: %s",
                  queue_result.GetErrorMessage().c_str());
        return queue_result;
    }

    LOG_INFO(
        "Forwarded join request from 0x%04X to network manager 0x%04X via "
        "next hop 0x%04X (sponsor: 0x%04X, hop_count: %d)",
        forwarded_request->GetSource(), network_manager_.load(), next_hop,
        forwarded_request->GetHeader().GetSponsorAddress(),
        forwarded_request->GetHopCount());

    return Result::Success();
}

Result NetworkService::ForwardJoinResponseToSponsoredNode(
    const JoinResponseMessage& join_response) {
    if (state_ != ProtocolState::NORMAL_OPERATION &&
        state_ != ProtocolState::NETWORK_MANAGER) {
        LOG_WARNING("Ignoring join response forwarding in state: %d",
                    static_cast<int>(state_.load()));
        return Result::Success();
    }

    // Get the final target node address (stored in target_address field)
    AddressType joining_node = join_response.GetHeader().GetTargetAddress();
    if (!MayRelayJoinResponse(join_response)) {
        return Result::Success();
    }
    HoldSleepForRelayedJoin(joining_node);

    // If the response is ACCEPTED, add the joining node as a direct neighbor
    // This is CRITICAL: as sponsor, we have a direct link to the joining node
    // We must add this route BEFORE forwarding so routing tables are consistent
    if (join_response.GetStatus() ==
            JoinResponseHeader::ResponseStatus::ACCEPTED &&
        joining_node != 0) {
        routing_table_->UpdateRoute(
            joining_node,  // source: the joining node itself
            joining_node,  // destination: the joining node
            1,             // hop_count: direct neighbor (1 hop)
            200,           // link_quality: good quality for direct link
            join_response.GetAllocatedSlots(),  // allocated_data_slots
            0,                                  // capabilities: unknown yet
            GetRTOS().getTickCount());
        LOG_DEBUG(
            "Sponsor added joining node 0x%04X as direct neighbor (hops=1)",
            joining_node);

        // The data band assigns the joiner's slots by its control slot index,
        // so the next slot table listens to them
        const uint8_t control_slot_index = join_response.GetControlSlotIndex();
        if (control_slot_index < config_.slots.max_network_nodes) {
            routing_table_->SetControlSlotIndex(joining_node,
                                                control_slot_index);
            MarkSlotTableDirty();
        }
    }

    // Sanity check: we should be the current destination (sponsor)
    if (join_response.GetDestination() != node_address_) {
        LOG_ERROR(
            "Attempted to forward join response but we're not the intended "
            "recipient (0x%04X)",
            join_response.GetDestination());
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Not the intended recipient for this response");
    }

    // Sanity check: target address should be set for sponsored responses
    if (joining_node == 0) {
        LOG_WARNING(
            "Join response has no target address, treating as direct delivery");
        return Result::Success();
    }

    // Create final join response for the joining node (remove sponsor information)
    auto final_response = JoinResponseMessage::Create(
        joining_node,               // Direct to joining node now
        join_response.GetSource(),  // From network manager
        join_response.GetNetworkId(), join_response.GetAllocatedSlots(),
        join_response.GetStatus(), {},       // No additional info
        joining_node,                        // Next hop is the joining node
        0,                                   // No sponsor (final delivery)
        join_response.GetControlSlotIndex()  // Control slot index
    );

    if (!final_response) {
        LOG_ERROR("Failed to create final join response for sponsored node");
        return Result(LoraMesherErrorCode::kMemoryError,
                      "Failed to create final join response");
    }

    auto base_msg =
        message_queue_service_->NewMessage(final_response->ToBaseMessage());
    Result queue_result = message_queue_service_->AddMessageToQueue(
        SlotAllocation::SlotType::DISCOVERY_TX, std::move(base_msg));
    if (!queue_result) {
        LOG_ERROR("Failed to queue join response for sponsored node: %s",
                  queue_result.GetErrorMessage().c_str());
        return queue_result;
    }

    LOG_INFO(
        "Forwarded join response to sponsored node 0x%04X: status=%d, slots=%d",
        joining_node, static_cast<int>(join_response.GetStatus()),
        join_response.GetAllocatedSlots());

    return Result::Success();
}

Result NetworkService::ForwardJoinResponse(
    const JoinResponseMessage& join_response) {
    if (state_ != ProtocolState::NORMAL_OPERATION &&
        state_ != ProtocolState::NETWORK_MANAGER) {
        LOG_WARNING("Ignoring join response forwarding in state: %d",
                    static_cast<int>(state_.load()));
        return Result::Success();
    }
    if (!MayRelayJoinResponse(join_response)) {
        return Result::Success();
    }
    HoldSleepForRelayedJoin(join_response.GetHeader().GetTargetAddress());

    // Best-effort slot conversion; DISCOVERY_RX fallback TX handles delivery
    // regardless, so don't abort forwarding if no slot can be converted.
    ScheduleDiscoverySlotForwarding();

    // Calculate next hop toward destination (sponsor)
    AddressType dest = join_response.GetDestination();
    AddressType next_hop = routing_table_->FindNextHop(dest);
    if (next_hop == 0) {
        next_hop = dest;  // Direct if no route found
        LOG_WARNING("No route to sponsor 0x%04X, attempting direct", dest);
    }

    // If accepted, add the joining node to our routing table with correct hop count
    // The joining node is reached via the sponsor, so its hop count = sponsor's hop count + 1
    AddressType joining_node = join_response.GetHeader().GetTargetAddress();
    if (join_response.GetStatus() ==
            JoinResponseHeader::ResponseStatus::ACCEPTED &&
        joining_node != 0) {
        auto sponsor_route = routing_table_->FindNode(dest);
        if (sponsor_route) {
            uint8_t hops_to_joining =
                sponsor_route->routing_entry.hop_count + 1;
            routing_table_->UpdateRoute(
                next_hop,  // source: learned via sponsor path but add next_hop
                joining_node,     // destination: the joining node
                hops_to_joining,  // hop_count: sponsor's hops + 1
                200,              // link_quality
                join_response.GetAllocatedSlots(),  // allocated_data_slots
                0,                                  // capabilities: unknown yet
                GetRTOS().getTickCount());
            LOG_DEBUG(
                "Added joining node 0x%04X with hops=%d (via sponsor 0x%04X)",
                joining_node, hops_to_joining, dest);
        }
    }

    // Create forwarded response with updated next_hop
    auto forwarded = JoinResponseMessage::Create(
        dest, join_response.GetSource(), join_response.GetNetworkId(),
        join_response.GetAllocatedSlots(), join_response.GetStatus(),
        {},        // No additional info
        next_hop,  // Updated next hop
        join_response.GetHeader().GetTargetAddress(),
        join_response.GetControlSlotIndex()  // Control slot index
    );

    if (!forwarded) {
        LOG_ERROR("Failed to create forwarded join response");
        return Result(LoraMesherErrorCode::kMemoryError,
                      "Failed to create forwarded join response");
    }

    auto base_msg =
        message_queue_service_->NewMessage(forwarded->ToBaseMessage());
    Result queue_result = message_queue_service_->AddMessageToQueue(
        SlotAllocation::SlotType::DISCOVERY_TX, std::move(base_msg));
    if (!queue_result) {
        LOG_ERROR("Failed to queue forwarded join response: %s",
                  queue_result.GetErrorMessage().c_str());
        return queue_result;
    }

    LOG_INFO(
        "Forwarded join response to 0x%04X via next hop 0x%04X (target: "
        "0x%04X)",
        dest, next_hop, join_response.GetHeader().GetTargetAddress());

    return Result::Success();
}

bool NetworkService::MayRelayJoinResponse(
    const JoinResponseMessage& join_response) {
    const AddressType joining_node =
        join_response.GetHeader().GetTargetAddress();
    // An answer that comes back to the manager that sent it has gone round
    // a routing loop
    if (join_response.GetSource() == node_address_) {
        LOG_WARNING("Not relaying own join response for 0x%04X: it came back",
                    joining_node);
        return false;
    }
    // The manager answers a joiner at most once per superframe, so a second
    // copy for the same joiner is the first one on another path or on its
    // way back
    const auto end = relayed_join_targets_.begin() + relayed_join_target_count_;
    if (std::find(relayed_join_targets_.begin(), end, joining_node) != end) {
        LOG_INFO(
            "Not relaying join response for 0x%04X again in this superframe",
            joining_node);
        return false;
    }
    if (relayed_join_target_count_ < relayed_join_targets_.size()) {
        relayed_join_targets_[relayed_join_target_count_++] = joining_node;
    }
    return true;
}

bool NetworkService::ScheduleDiscoverySlotForwarding() {
    return slot_scheduler_->ScheduleDiscoverySlotForwarding(network_manager_);
}

void NetworkService::ResetNetworkState() {
    const size_t node_count = routing_table_->GetSize();
    const size_t slot_count = slot_scheduler_->GetSlotCount();

    // Clearing the routing table and abandoning pending reliable messages
    // report through user callbacks, so network_mutex_ is not held here.
    routing_table_->Clear();
    slot_scheduler_->Reset();
    MarkSlotTableDirty();
    pending_slot_table_rebuild_ = false;
    awaiting_resync_ = false;
    listening_widened_ = false;
    ResetJoinRounds();
    layout_unsettled_beacons_ = 0;
    settled_superframes_ = 0;
    beacon_hops_to_nm_ = 0;
    relayed_joiner_ = 0;
    incompatible_beacon_count_ = 0;
    reported_incompatible_ = {};
    next_reported_incompatible_ = 0;
    sleep_tally_ = {};
    reliable_messaging_->Reset();
    message_cache_.Reset();

    {
        std::lock_guard<std::mutex> lock(network_mutex_);
        local_allocated_data_slots_ = 0;
    }

    // Network membership
    network_found_ = false;
    network_creator_ = false;
    is_synchronized_ = false;
    network_manager_ = 0;
    network_id_ = 0;
    resume_as_manager_ = false;
    manager_resume_deadline_ms_.reset();
    warm_discovery_extension_ms_ = 0;
    {
        std::lock_guard<std::mutex> lock(reservations_mutex_);
        control_slot_reservations_.clear();
    }
    selected_sponsor_ = 0;
    my_control_slot_index_ = 0xFF;
    rejoin_spread_superframes_ = 0;
    beacons_without_control_slot_ = 0;

    // Values learned from sync beacons
    current_network_depth_ = 0;
    number_of_slots_per_superframe_ = 0;
    beacon_node_count_ = 1;
    no_received_sync_beacon_count_ = 0;
    sync_beacon_outstanding_ = false;
    last_sync_beacon_received_.reset();
    sync_beacon_hop_used_ = 0xFF;
    followed_beacon_source_ = 0;

    // Timers
    discovery_start_time_ = 0;
    joining_start_time_ = 0;
    last_sync_time_ = 0;
    last_cleanup_time_ = 0;

    // Joining
    pending_joins_.clear();
    ResetJoinRetryState();
    if (security_engine_) {
        security_engine_->LeaveNetwork();
    }

    // Network Manager election
    election_deadline_ms_.reset();
    election_priority_ = 0xFF;
    nm_election_start_ms_.reset();
    listens_after_election_ = false;
    superframes_since_election_ = 0;
    surrendered_in_election_ = false;
    surrender_discovery_retries_ = 0;

    SetState(ProtocolState::INITIALIZING);

    LOG_DEBUG("Network state reset - cleared %zu nodes and %zu slots",
              node_count, slot_count);
}

uint8_t NetworkService::GetMaxHopsFromRoutingTable() const {
    uint8_t max_hop_count = 0;
    routing_table_->ForEachNode([&max_hop_count](const NetworkNodeRoute& node) {
        if (node.is_active) {
            max_hop_count =
                std::max(max_hop_count, node.routing_entry.hop_count);
        }
    });

    return max_hop_count;
}

uint8_t NetworkService::DepthRiseSuperframes() const {
    const uint32_t superframe_ms =
        superframe_service_ ? superframe_service_->GetSuperframeDuration() : 0;
    if (superframe_ms == 0) {
        return kMinDepthRiseSuperframes;
    }
    const uint32_t superframes = config_.route_timeout_ms / superframe_ms + 1;
    return static_cast<uint8_t>(std::clamp<uint32_t>(
        superframes, kMinDepthRiseSuperframes, kMaxDepthRiseSuperframes));
}

uint8_t NetworkService::NextNetworkDepth() {
    const uint8_t rise_superframes = DepthRiseSuperframes();
    for (auto& record : depth_records_) {
        record.seen = false;
    }
    routing_table_->ForEachNode([&](const NetworkNodeRoute& node) {
        // The manager's own index on another node is the entry of a manager
        // that is gone: no member of this network is behind it
        if (!node.is_active ||
            (my_control_slot_index_ != 0xFF &&
             node.control_slot_index == my_control_slot_index_)) {
            return;
        }
        const uint8_t hops = node.routing_entry.hop_count;
        auto it = std::find_if(depth_records_.begin(), depth_records_.end(),
                               [&node](const DepthRecord& record) {
                                   return record.address == node.GetAddress();
                               });
        if (it == depth_records_.end()) {
            depth_records_.push_back({node.GetAddress(), hops, 0, 0, true});
            return;
        }
        it->seen = true;
        it->absent_superframes = 0;
        if (hops <= it->counted_hops) {
            it->counted_hops = hops;
            it->farther_superframes = 0;
        } else if (++it->farther_superframes >= rise_superframes) {
            // The node has been farther away for as long as a route to a
            // node that left takes to expire: it did move
            it->counted_hops = hops;
            it->farther_superframes = 0;
        }
    });
    // A node whose route expired is remembered for as long as a climbing
    // route takes to expire, so the same node coming back farther away is
    // not taken for a new one
    depth_records_.erase(
        std::remove_if(depth_records_.begin(), depth_records_.end(),
                       [rise_superframes](DepthRecord& record) {
                           return !record.seen && ++record.absent_superframes >=
                                                      rise_superframes;
                       }),
        depth_records_.end());

    uint8_t depth = 0;
    for (const auto& record : depth_records_) {
        if (record.seen) {
            depth = std::max(depth, record.counted_hops);
        }
    }

    const uint8_t current = current_network_depth_;
    if (depth >= current) {
        shallower_superframes_ = 0;
        shallower_peak_ = 0;
        return depth;
    }
    // A shallower network is announced once it has stayed shallower, at the
    // deepest value seen meanwhile
    shallower_peak_ = std::max(shallower_peak_, depth);
    if (++shallower_superframes_ < kDepthShrinkSuperframes) {
        return current;
    }
    const uint8_t settled = shallower_peak_;
    shallower_superframes_ = 0;
    shallower_peak_ = 0;
    return settled;
}

uint8_t NetworkService::FindLowestAvailableControlSlot() {
    std::bitset<0xFF> used_indices;
    if (my_control_slot_index_ != 0xFF) {
        used_indices.set(my_control_slot_index_);  // NM's own slot (0)
    }
    routing_table_->ForEachNode([&used_indices](const NetworkNodeRoute& node) {
        if (node.control_slot_index != 0xFF) {
            used_indices.set(node.control_slot_index);
        }
    });
    {
        std::lock_guard<std::mutex> lock(reservations_mutex_);
        for (const auto& reservation : control_slot_reservations_) {
            used_indices.set(reservation.control_slot_index);
        }
    }
    // Find lowest gap
    for (uint8_t i = 0; i < 255; i++) {
        if (!used_indices.test(i)) {
            return i;
        }
    }
    return 255;  // Fallback (shouldn't happen with <255 nodes)
}

// ---------------------------------------------------------------------------
// NM election helpers
// ---------------------------------------------------------------------------

uint8_t NetworkService::ComputeElectionPriority() const {
    // Lower value = higher priority.
    // NETWORK_MANAGER role: base 0–63 (always beats AUTO)
    // AUTO role:            base 64–191
    // NODE_ONLY:            never wins (returns 0xFF)
    if (node_role_ == NodeRole::NODE_ONLY)
        return 0xFF;

    const bool manager_role = node_role_ == NodeRole::NETWORK_MANAGER;
    uint8_t role_base = manager_role ? 0 : 64;
    // Lower address → lower priority value. The low address byte gives
    // 0–63 for the NETWORK_MANAGER role and 0–127 for AUTO.
    uint8_t addr_component =
        static_cast<uint8_t>((node_address_ & 0xFF) >> (manager_role ? 2 : 1));
    return static_cast<uint8_t>(
        std::min(static_cast<uint16_t>(role_base + addr_component),
                 static_cast<uint16_t>(0xFE)));
}

bool NetworkService::CanBecomeManager() {
    if (!security_engine_ || security_engine_->HasTermLeft()) {
        return true;
    }
    security_engine_->ReportNoTermLeft();
    return false;
}

void NetworkService::StartElectionBackoff() {
    if (node_role_ == NodeRole::NODE_ONLY) {
        election_deadline_ms_.reset();  // NODE_ONLY never elects
        return;
    }
    if (!CanBecomeManager()) {
        // A node that cannot start a term leaves the election to the others
        LOG_WARNING(
            "No term left under this key: not taking part in the "
            "election");
        election_deadline_ms_.reset();
        return;
    }

    election_priority_ = ComputeElectionPriority();

    // Backoff formula (all in ms):
    //   listen_window + role_bonus + addr_bonus + jitter
    // The listen window covers a few superframes of the lost network, scaled
    // by the hops the manager's beacons travel, so a manager that only reset
    // is heard again before anyone replaces it.
    const uint8_t hops_to_nm = std::max<uint8_t>(GetHopDistanceToNM(), 1);
    const uint64_t superframe_ms =
        superframe_service_ ? superframe_service_->GetSuperframeDuration() : 0;
    const uint64_t network_listen_ms =
        superframe_ms * (kElectionListenSuperframes +
                         kElectionListenSuperframesPerHop * (hops_to_nm - 1u));
    const uint32_t listen_window_ms = static_cast<uint32_t>(std::min<uint64_t>(
        std::max<uint64_t>(kElectionListenWindowMs, network_listen_ms),
        UINT32_MAX / 4));
    uint32_t role_bonus_ms =
        (node_role_ == NodeRole::NETWORK_MANAGER) ? 0 : kElectionListenWindowMs;
    // addr_bonus: up to 1 extra listen window spread over address space
    uint32_t addr_bonus_ms =
        (kElectionListenWindowMs * (node_address_ & 0xFF)) / 256;
    uint32_t jitter_ms = static_cast<uint32_t>(GetRTOS().GetRandom()) %
                         (kElectionListenWindowMs / 2 + 1);

    uint32_t backoff_ms =
        listen_window_ms + role_bonus_ms + addr_bonus_ms + jitter_ms;

    election_deadline_ms_ = GetRTOS().getTickCount() + backoff_ms;

    // Without beacons the old schedule is stale; listen on every slot so a
    // higher-priority NM_CLAIM is heard whenever it is sent
    SetDiscoverySlots();

    LOG_INFO("Election backoff started: priority=%d, delay=%" PRIu32
             "ms "
             "(listen=%" PRIu32 " role_bonus=%" PRIu32 " addr_bonus=%" PRIu32
             " jitter=%" PRIu32 ")",
             election_priority_, backoff_ms, listen_window_ms, role_bonus_ms,
             addr_bonus_ms, jitter_ms);
}

uint32_t NetworkService::GetElectionBackoffRemaining() const {
    if (!election_deadline_ms_) {
        return 0;
    }
    const uint32_t now = GetRTOS().getTickCount();
    return utils::TimeReached(now, *election_deadline_ms_)
               ? 0
               : *election_deadline_ms_ - now;
}

void NetworkService::CheckElectionBackoff() {
    if (state_ != ProtocolState::FAULT_RECOVERY || !election_deadline_ms_ ||
        GetElectionBackoffRemaining() > 0) {
        return;
    }
    LOG_INFO("Election backoff expired (priority=%d), entering NM_ELECTION",
             election_priority_);
    election_deadline_ms_.reset();
    // With discovery slots the NM_CLAIM leaves in the next slot through the
    // DISCOVERY_RX fallback
    SetDiscoverySlots();
    SendNMClaim();
    nm_election_start_ms_ = GetRTOS().getTickCount();
    SetState(ProtocolState::NM_ELECTION);
}

Result NetworkService::SendNMClaim() {
    if (!CanBecomeManager()) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "No term left: this node claims no manager role");
    }
    uint8_t node_count =
        static_cast<uint8_t>(routing_table_->GetSize() + 1);  // +1 for self
    auto claim_opt = NMClaimMessage::Create(node_address_, election_priority_,
                                            node_count, network_id_);
    if (!claim_opt) {
        LOG_ERROR("Failed to create NM_CLAIM message");
        return Result::Error(LoraMesherErrorCode::kConfigurationError);
    }

    auto base_msg =
        message_queue_service_->NewMessage(claim_opt->ToBaseMessage());
    Result queue_result = message_queue_service_->AddMessageToQueue(
        types::protocols::lora_mesh::SlotAllocation::SlotType::DISCOVERY_TX,
        std::move(base_msg));
    if (!queue_result) {
        LOG_ERROR("Failed to queue NM_CLAIM: %s",
                  queue_result.GetErrorMessage().c_str());
        return queue_result;
    }

    LOG_INFO("Queued NM_CLAIM (priority=%d, network_id=0x%04X)",
             election_priority_, network_id_.load());
    return Result::Success();
}

bool NetworkService::YieldsToManagerOfSameNetwork(
    const SyncBeaconMessage& beacon) const {
    const AddressType other_manager = beacon.GetNetworkManager();
    // A beacon naming this node is a forwarded copy of its own beacon
    if (network_id_ == 0 || beacon.GetNetworkId() != network_id_ ||
        !IsUnicastAddress(other_manager) || other_manager == node_address_ ||
        network_manager_ != node_address_) {
        return false;
    }
    if (!IsPlausibleSyncBeacon(beacon)) {
        return false;
    }
    return OutranksAsManager(
        ManagerRank{other_manager, beacon.GetManagerPriority(),
                    beacon.GetManagerTerm(), beacon.GetNodeCount()},
        OwnManagerRank(), config_.slots.max_network_nodes);
}

ManagerRank NetworkService::OwnManagerRank() const {
    return ManagerRank{node_address_, election_priority_, 0,
                       std::max<uint8_t>(GetAllocatedControlSlots(), 1)};
}

ManagerRank NetworkService::FollowedManagerRank() const {
    return ManagerRank{network_manager_, followed_manager_priority_,
                       followed_manager_term_,
                       std::max<uint8_t>(beacon_node_count_, 1)};
}

bool NetworkService::YieldsToManagerByNetworkTime(
    const SyncBeaconMessage& beacon) {
    const AddressType other_manager = beacon.GetNetworkManager();
    if (!beacon.GetHeader().HasNetTime() || network_id_ == 0 ||
        beacon.GetNetworkId() != network_id_ ||
        !IsUnicastAddress(other_manager) || other_manager == node_address_ ||
        network_manager_ != node_address_ || !IsPlausibleSyncBeacon(beacon)) {
        return false;
    }
    const uint32_t now = GetRTOS().getTickCount();
    const uint64_t beacon_time = beacon.GetHeader().GetNetTime();
    const uint64_t own_time = security_engine_->ClockAt(now);
    switch (security_engine_->OnBeacon(beacon.GetNetworkId(), other_manager,
                                       beacon.GetHeader().GetNetTime(), now)) {
        case security::BeaconVerdict::kConfirm:
        case security::BeaconVerdict::kChallenge:
            // The other manager is ahead in network time: its beacons are
            // the ones the members follow
            return true;
        case security::BeaconVerdict::kRefuse:
            // Two managers at the same network time are ordered by what
            // their beacons carry. A beacon behind this node's time orders
            // nothing: it may have been sent long ago.
            return beacon_time + security::kTimeWindow >= own_time &&
                   OutranksAsManager(
                       ManagerRank{other_manager, beacon.GetManagerPriority(),
                                   beacon.GetManagerTerm(),
                                   beacon.GetNodeCount()},
                       OwnManagerRank(), config_.slots.max_network_nodes);
        case security::BeaconVerdict::kHold:
        default:
            return false;
    }
}

bool NetworkService::NamesAnotherManager(
    const SyncBeaconMessage& beacon) const {
    const AddressType beacon_manager = beacon.GetNetworkManager();
    return network_manager_ != 0 && beacon_manager != network_manager_ &&
           beacon_manager != node_address_ && IsUnicastAddress(beacon_manager);
}

bool NetworkService::KeepsManagerAgainst(
    const SyncBeaconMessage& beacon) const {
    // Two managers of one network are ordered by what their beacons carry
    // (OutranksAsManager). The beacons of the one that yields are not
    // followed while the other one is alive.
    const bool other_stays = OutranksAsManager(
        ManagerRank{beacon.GetNetworkManager(), beacon.GetManagerPriority(),
                    beacon.GetManagerTerm(), beacon.GetNodeCount()},
        FollowedManagerRank(), config_.slots.max_network_nodes);
    return !other_stays &&
           no_received_sync_beacon_count_ < kExpandListeningThreshold;
}

void NetworkService::LeaveManagerFor(const SyncBeaconMessage& beacon) {
    LOG_WARNING(
        "Network 0x%04X is now managed by 0x%04X (was 0x%04X): giving back "
        "control slot index %d and joining it",
        network_id_.load(), beacon.GetNetworkManager(), network_manager_.load(),
        my_control_slot_index_);
    my_control_slot_index_ = 0xFF;
    selected_sponsor_ = 0;
    manager_changes_++;
    // Every member of the old manager hears the change within the same
    // superframe, and the new manager admits kMaxPendingJoins nodes per
    // superframe: the first request waits a random number of superframes
    // inside the time the manager needs for all of them
    const uint32_t window =
        (static_cast<uint32_t>(beacon_node_count_) + kMaxPendingJoins - 1) /
        kMaxPendingJoins;
    rejoin_spread_superframes_ = static_cast<uint8_t>(
        window > 1 ? GetRTOS().GetRandom() % std::min<uint32_t>(window, 8) : 0);
    SetState(ProtocolState::DISCOVERY);
}

void NetworkService::YieldNetworkToManager(AddressType other_manager) {
    LOG_WARNING(
        "Network 0x%04X is also managed by 0x%04X, which outranks this node: "
        "yielding and joining it",
        network_id_.load(), other_manager);
    surrendered_in_election_ = true;
    surrender_discovery_retries_ = 0;
    election_deadline_ms_.reset();
    nm_election_start_ms_.reset();
    network_found_ = false;
    network_creator_ = false;
    selected_sponsor_ = 0;
    // The manager kept no beacon reception time of its own
    last_sync_beacon_received_.reset();
    pending_joins_.clear();
    {
        std::lock_guard<std::mutex> lock(reservations_mutex_);
        control_slot_reservations_.clear();
    }
    discovery_start_time_ = GetRTOS().getTickCount();
    SetDiscoverySlots();
    SetState(ProtocolState::DISCOVERY);
}

Result NetworkService::ProcessNMClaim(const BaseMessage& message) {
    auto claim_opt = NMClaimMessage::CreateFromBaseMessage(message);
    if (!claim_opt) {
        LOG_ERROR("Failed to deserialize NM_CLAIM message");
        return Result::Error(LoraMesherErrorCode::kSerializationError);
    }
    const auto& claim = *claim_opt;

    AddressType claimant = claim.GetSource();
    uint8_t their_priority = claim.GetPriority();

    LOG_INFO("Received NM_CLAIM from 0x%04X, priority=%d (ours=%d)", claimant,
             their_priority, election_priority_);

    // Claims are ordered by priority value, then by address: between two
    // different nodes exactly one outranks the other
    const bool same_priority = their_priority == election_priority_;
    const bool claimant_outranks_us =
        their_priority < election_priority_ ||
        (same_priority && claimant < node_address_);
    const bool we_outrank_claimant =
        their_priority > election_priority_ ||
        (same_priority && claimant > node_address_);

    // NETWORK_MANAGER state: a claim for this manager's own network, sent by
    // a member that was promoted or by a second claimant of one election.
    // If the incoming claim has a better (lower) priority we yield; otherwise
    // we answer with our own claim so the claimant surrenders.
    if (state_ == ProtocolState::NETWORK_MANAGER) {
        // A claim made for another network concerns that network only
        const uint16_t claim_network_id = claim.GetNetworkId();
        if (network_id_ != 0 && claim_network_id != 0 &&
            claim_network_id != network_id_) {
            LOG_DEBUG(
                "Ignoring NM_CLAIM of 0x%04X for network 0x%04X (ours: "
                "0x%04X)",
                claimant, claim_network_id, network_id_.load());
            return Result::Success();
        }
        if (claimant_outranks_us) {
            LOG_INFO(
                "Claimant 0x%04X priority 0x%02X beats ours 0x%02X: "
                "yielding network 0x%04X",
                claimant, their_priority, election_priority_,
                network_id_.load());
            // Adopt winner's network id so our nodes eventually re-join there
            if (claim.GetNetworkId() != 0) {
                network_id_ = claim.GetNetworkId();
            }
            surrendered_in_election_ = true;
            // Enter DISCOVERY directly — cannot call StartDiscovery() because
            // NETWORK_MANAGER-role nodes skip discovery and re-create a network.
            // By setting state to DISCOVERY we stop broadcasting sync beacons
            // (our nodes lose sync → FAULT_RECOVERY → rejoin the winner) and
            // we listen for the winner's beacon to join their network.
            network_found_ = false;
            network_creator_ = false;
            selected_sponsor_ = 0;
            discovery_start_time_ = GetRTOS().getTickCount();
            SetDiscoverySlots();
            SetState(ProtocolState::DISCOVERY);
        } else {
            // Our priority wins — send counter-claim so the remote NM can
            // compare priorities and yield without waiting for beacon alignment
            SendNMClaim();
        }
        return Result::Success();
    }

    // A warm-restarted manager still listening for its network hears an
    // election for it: keep listening until the winner's first beacon can
    // arrive, then join the winner instead of resuming in parallel
    if (manager_resume_deadline_ms_ && claim.GetNetworkId() == network_id_) {
        const uint32_t deadline =
            GetRTOS().getTickCount() + manager_resume_listen_ms_ +
            (superframe_service_ ? 2 * superframe_service_->GetSlotDuration()
                                 : 0);
        if (!utils::TimeReached(*manager_resume_deadline_ms_, deadline)) {
            manager_resume_deadline_ms_ = deadline;
        }
        LOG_INFO(
            "Election for network 0x%04X by 0x%04X: listening for its winner "
            "before resuming as manager",
            network_id_.load(), claimant);
        return Result::Success();
    }

    // Only relevant in FAULT_RECOVERY or NM_ELECTION states
    if (state_ != ProtocolState::FAULT_RECOVERY &&
        state_ != ProtocolState::NM_ELECTION) {
        return Result::Success();
    }

    // If their priority is lower (= higher priority), surrender
    if (claimant_outranks_us) {
        LOG_INFO(
            "Surrendering to higher-priority claimant 0x%04X (their=%d "
            "ours=%d)",
            claimant, their_priority, election_priority_);
        election_deadline_ms_.reset();  // cancel our election
        surrendered_in_election_ = true;

        // Store network_id from the claimant's beacon if available
        if (claim.GetNetworkId() != 0) {
            network_id_ = claim.GetNetworkId();
        }

        // Enter DISCOVERY directly — cannot call StartDiscovery() because
        // NETWORK_MANAGER-role nodes skip discovery and re-create a network.
        network_found_ = false;
        network_creator_ = false;
        selected_sponsor_ = 0;
        discovery_start_time_ = GetRTOS().getTickCount();
        SetDiscoverySlots();
        SetState(ProtocolState::DISCOVERY);
    } else if (we_outrank_claimant && state_ == ProtocolState::FAULT_RECOVERY &&
               election_deadline_ms_) {
        // A weaker node claims while our backoff still runs: claim now, so it
        // surrenders within its election window instead of both nodes
        // creating the network
        LOG_INFO(
            "Weaker claimant 0x%04X (their=%d ours=%d): claiming immediately",
            claimant, their_priority, election_priority_);
        election_deadline_ms_ = GetRTOS().getTickCount();
        CheckElectionBackoff();
    }
    // Otherwise our own claim, already sent, settles the election

    return Result::Success();
}

Result NetworkService::ApplyRoleChange(NodeRole new_role) {
    if (new_role != NodeRole::AUTO && new_role != NodeRole::NETWORK_MANAGER &&
        new_role != NodeRole::NODE_ONLY) {
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "Invalid NodeRole value");
    }

    const NodeRole old_role = node_role_;
    if (old_role == new_role) {
        LOG_DEBUG("ApplyRoleChange: already role %d, no-op",
                  static_cast<int>(new_role));
        return Result::Success();
    }

    LOG_INFO("Role change: %d -> %d (state=%d)", static_cast<int>(old_role),
             static_cast<int>(new_role), static_cast<int>(state_.load()));

    node_role_ = new_role;
    config_.node_role = new_role;

    const bool promoting_to_nm = (new_role == NodeRole::NETWORK_MANAGER);
    const bool demoting_from_nm_state =
        (state_ == ProtocolState::NETWORK_MANAGER &&
         new_role != NodeRole::NETWORK_MANAGER);

    if (promoting_to_nm) {
        switch (state_) {
            case ProtocolState::NETWORK_MANAGER:
                election_priority_ = ComputeElectionPriority();
                return Result::Success();
            case ProtocolState::INITIALIZING:
            case ProtocolState::DISCOVERY:
            case ProtocolState::FAULT_RECOVERY:
            case ProtocolState::NM_ELECTION:
                LOG_INFO("Promoting to NETWORK_MANAGER: creating network");
                return CreateNetwork();
            case ProtocolState::JOINING:
                election_priority_ = ComputeElectionPriority();
                LOG_INFO(
                    "Promotion deferred: currently JOINING, role takes "
                    "effect at next state transition");
                return Result::Success();
            case ProtocolState::NORMAL_OPERATION:
                election_priority_ = ComputeElectionPriority();
                LOG_INFO(
                    "Promoting to NETWORK_MANAGER in NORMAL_OPERATION: "
                    "broadcasting NM_CLAIM (priority=%d) to unseat incumbent",
                    election_priority_);
                return SendNMClaim();
        }
        return Result::Success();
    }

    if (demoting_from_nm_state) {
        LOG_INFO("Demoting from NETWORK_MANAGER: surrendering network 0x%04X",
                 network_id_.load());
        surrendered_in_election_ = true;
        network_found_ = false;
        network_creator_ = false;
        selected_sponsor_ = 0;
        discovery_start_time_ = GetRTOS().getTickCount();
        Result r = SetDiscoverySlots();
        if (!r) {
            LOG_ERROR("Failed to set discovery slots during demotion: %s",
                      r.GetErrorMessage().c_str());
            return r;
        }
        SetState(ProtocolState::DISCOVERY);
        election_priority_ = ComputeElectionPriority();
        return Result::Success();
    }

    election_priority_ = ComputeElectionPriority();
    if (state_ == ProtocolState::DISCOVERY && new_role == NodeRole::AUTO) {
        discovery_start_time_ = GetRTOS().getTickCount();
    }
    if (new_role == NodeRole::NODE_ONLY) {
        // A NODE_ONLY node never elects: drop a running backoff, and leave
        // an open election window to look for a network to join
        election_deadline_ms_.reset();
        if (state_ == ProtocolState::NM_ELECTION) {
            LOG_INFO("Role is NODE_ONLY: leaving NM_ELECTION for DISCOVERY");
            network_found_ = false;
            network_creator_ = false;
            selected_sponsor_ = 0;
            discovery_start_time_ = GetRTOS().getTickCount();
            Result r = SetDiscoverySlots();
            if (!r) {
                LOG_ERROR("Failed to set discovery slots: %s",
                          r.GetErrorMessage().c_str());
                return r;
            }
            SetState(ProtocolState::DISCOVERY);
        }
    }
    return Result::Success();
}

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
