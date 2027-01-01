/**
 * @file slot_scheduler.cpp
 * @brief Implementation of the TDMA slot-table scheduler.
 */

#include "slot_scheduler.hpp"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>

#include "utils/logger.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {

SlotScheduler::SlotScheduler(Host host) : host_(std::move(host)) {}

Result SlotScheduler::UpdateSlotTableIfDirty(const Context& ctx, bool force) {
    if (!force && !slot_table_dirty_) {
        return Result::Success();
    }
    return RebuildSlotTable(ctx);
}

void SlotScheduler::Reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    slot_count_ = 0;
    sleep_band_slot_count_ = 0;
    ++silent_generation_;
}

storage::SlotSchedule SlotScheduler::GetSchedule() const {
    std::lock_guard<std::mutex> lock(mutex_);
    storage::SlotSchedule schedule;
    schedule.slots.assign(slot_table_.begin(),
                          slot_table_.begin() + slot_count_);
    schedule.control_slots = allocated_control_slots_;
    schedule.discovery_slots = allocated_discovery_slots_;
    schedule.rebuild_pending = slot_table_dirty_;
    return schedule;
}

bool SlotScheduler::RestoreSchedule(const storage::SlotSchedule& schedule) {
    if (schedule.slots.size() > kMaxSlots) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    std::copy(schedule.slots.begin(), schedule.slots.end(),
              slot_table_.begin());
    slot_count_ = static_cast<uint16_t>(schedule.slots.size());
    allocated_control_slots_ = schedule.control_slots;
    allocated_discovery_slots_ = schedule.discovery_slots;
    slot_table_dirty_ = schedule.rebuild_pending;
    // A saved schedule does not say where its sleep band lies
    sleep_band_slot_count_ = 0;
    ++silent_generation_;
    return true;
}

std::vector<SlotScheduler::SlotAllocation> SlotScheduler::GetSlotTable() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return {slot_table_.begin(), slot_table_.begin() + slot_count_};
}

void SlotScheduler::ForEachSlot(
    const std::function<void(const SlotAllocation&)>& visitor) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (size_t i = 0; i < slot_count_; ++i) {
        visitor(slot_table_[i]);
    }
}

SlotScheduler::SlotLookup SlotScheduler::LookUpSlot(uint16_t slot) const {
    std::lock_guard<std::mutex> lock(mutex_);
    SlotLookup lookup;
    if (slot >= slot_count_) {
        return lookup;
    }
    lookup.type = slot_table_[slot].type;
    if (slot_table_[slot].IsDiscoverySlot()) {
        const auto discovery_slots_before =
            std::count_if(slot_table_.begin(), slot_table_.begin() + slot,
                          [](const SlotAllocation& allocation) {
                              return allocation.IsDiscoverySlot();
                          });
        lookup.discovery_index = static_cast<uint8_t>(discovery_slots_before);
    }
    return lookup;
}

std::optional<SlotScheduler::SilentRun> SlotScheduler::FindSilentRun(
    uint16_t from_slot, uint16_t total_slots, uint16_t min_slot_count,
    bool sleep_band_only) const {
    if (total_slots == 0) {
        return std::nullopt;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    // Slot number of the slot @p offset slots after from_slot
    auto SlotAt = [&](uint32_t offset) {
        return static_cast<uint16_t>((from_slot + offset) % total_slots);
    };
    auto Counts = [&](uint16_t slot) {
        return IsSleepSlotLocked(slot) &&
               (!sleep_band_only || IsInSleepBandLocked(slot));
    };

    uint32_t offset = 0;
    while (offset < total_slots) {
        if (!Counts(SlotAt(offset))) {
            ++offset;
            continue;
        }
        SilentRun run;
        run.first_slot = SlotAt(offset);
        run.slots_ahead = static_cast<uint16_t>(offset);
        run.in_sleep_band = true;
        uint32_t length = 0;
        while (length < total_slots && Counts(SlotAt(offset + length))) {
            run.in_sleep_band = run.in_sleep_band &&
                                IsInSleepBandLocked(SlotAt(offset + length));
            ++length;
        }
        if (length >= min_slot_count) {
            run.slot_count = static_cast<uint16_t>(length);
            if (offset == 0) {
                uint32_t elapsed = 0;
                while (elapsed + length < total_slots &&
                       Counts(SlotAt(total_slots - 1 - elapsed))) {
                    ++elapsed;
                }
                run.slots_elapsed = static_cast<uint16_t>(elapsed);
            }
            run.generation = silent_generation_;
            return run;
        }
        offset += length;
    }
    return std::nullopt;
}

uint32_t SlotScheduler::GetSilentGeneration() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return silent_generation_;
}

bool SlotScheduler::SetSlotTypeLocked(SlotAllocation& slot,
                                      SlotAllocation::SlotType type) {
    const bool was_sleep = slot.type == SlotAllocation::SlotType::SLEEP;
    slot.type = type;
    return was_sleep != (type == SlotAllocation::SlotType::SLEEP);
}

uint16_t SlotScheduler::GetSlotCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return slot_count_;
}

uint8_t SlotScheduler::GetAllocatedControlSlots() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return allocated_control_slots_;
}

uint8_t SlotScheduler::ComputeControlSlots(
    const Context& ctx, const std::vector<NetworkNodeRoute>& nodes) {
    const uint8_t max_nodes = ctx.slots.max_network_nodes;
    if (ctx.network_manager != ctx.node_address) {
        // The sync beacon carries the authoritative node count
        return std::min<uint8_t>(ctx.beacon_node_count, max_nodes);
    }

    // The manager counts the indices it assigned. An index outside the
    // configured range is ignored.
    uint8_t max_index =
        (ctx.my_control_slot_index != 0xFF) ? ctx.my_control_slot_index : 0;
    if (ctx.reserved_control_slot_max < max_nodes) {
        max_index = std::max(max_index, ctx.reserved_control_slot_max);
    }
    for (const auto& node : nodes) {
        if (node.control_slot_index != 0xFF &&
            node.control_slot_index < max_nodes &&
            node.control_slot_index > max_index) {
            max_index = node.control_slot_index;
        }
    }
    return static_cast<uint8_t>(
        std::min<uint16_t>(static_cast<uint16_t>(max_index) + 1,
                           static_cast<uint16_t>(max_nodes)));
}

SlotPlan SlotScheduler::ComputeBandSizes(
    const Context& ctx, const std::vector<NetworkNodeRoute>& nodes) const {
    SlotPlanInput input;
    input.config = ctx.slots;
    input.network_creator = ctx.network_creator;
    input.control_slots = ComputeControlSlots(ctx, nodes);
    input.network_depth = ctx.current_network_depth;
    input.sync_slots_per_layer = ctx.sync_slots_per_layer;
    input.announced_slots = ctx.number_of_slots_per_superframe;
    input.slot_duration_ms = host_.get_slot_duration();
    if (ctx.network_creator) {
        // The manager is the worst case for the duty cycle: it sends the sync
        // beacon, its routing table and its data
        input.nm_tx_time_ms = host_.calculate_nm_tx_time(
            input.control_slots, ctx.slots.default_data_slots);
    }

    const SlotPlan plan = ComputeSlotPlanWithRenewals(
        input, ctx.network_creator && host_.renewal_duty_share
                   ? host_.renewal_duty_share(input.control_slots)
                   : 0.0f);

    if (plan.active_band_truncated) {
        LOG_WARNING("Active slots %u do not fit in a superframe of %u slots",
                    plan.total_active_slots, plan.slot_count);
    }
    LOG_DEBUG("Total slots in the superframe %d (target TX duty cycle: %.2f%%)",
              plan.total_superframe_slots,
              ctx.slots.target_duty_cycle * 100.0f);
    LOG_DEBUG("Active slots %d: sync %d, control %d, discovery %d, data %d",
              plan.total_active_slots, plan.sync_beacon_slots,
              plan.control_slots, plan.discovery_slots, plan.total_data_slots);
    LOG_DEBUG("SLEEP slots %d | actual TX duty cycle: %.2f%%", plan.sleep_slots,
              plan.actual_tx_duty_cycle * 100.0f);
    if (plan.slot_count != plan.total_superframe_slots) {
        LOG_DEBUG("Slot count %d follows the announced superframe, not %d",
                  plan.slot_count, plan.total_superframe_slots);
    }

    return plan;
}

AddressType SlotScheduler::FindDataSlotOwner(
    const Context& ctx, const std::vector<NetworkNodeRoute>& nodes,
    uint8_t control_index) {
    AddressType owner = 0;
    uint32_t owner_last_seen = 0;
    for (const auto& node : nodes) {
        // We listen to every node we hear, whatever our route to it
        const bool heard = node.IsDirectNeighbor() ||
                           (ctx.direct_reception_window_ms > 0 &&
                            node.HeardDirectlyWithin(
                                ctx.now_ms, ctx.direct_reception_window_ms));
        if (!heard) {
            continue;
        }
        uint8_t index = node.control_slot_index;
        // The Network Manager always holds control index 0.
        if (index == 0xFF && node.GetAddress() == ctx.network_manager) {
            index = 0;
        }
        if (index != control_index) {
            continue;
        }
        // Two neighbours can claim the same index while a freed index is
        // being reassigned; the most recently heard one is the current owner.
        // Both were heard within the node timeout, so the signed tick
        // difference orders them across a wrap of the counter.
        if (owner == 0 ||
            static_cast<int32_t>(node.last_seen - owner_last_seen) > 0) {
            owner = node.GetAddress();
            owner_last_seen = node.last_seen;
        }
    }
    return owner;
}

void SlotScheduler::FillSlotTableLocked(
    const Context& ctx, const std::vector<NetworkNodeRoute>& nodes,
    const SlotPlan& plan, uint8_t our_hop_distance) {
    allocated_control_slots_ = plan.control_slots;
    allocated_discovery_slots_ = plan.discovery_slots;
    // Slots the old table did not hold counted as SLEEP
    const uint16_t previous_slot_count = slot_count_;
    bool silent_slots_changed = previous_slot_count != plan.slot_count;
    slot_count_ = plan.slot_count;

    // Single slot_index advances through all allocation phases
    size_t slot_index = 0;
    auto AllocateSlot = [&](SlotAllocation::SlotType type,
                            AddressType addr = 0) {
        const bool was_sleep =
            slot_index >= previous_slot_count ||
            slot_table_[slot_index].type == SlotAllocation::SlotType::SLEEP;
        if (was_sleep != (type == SlotAllocation::SlotType::SLEEP)) {
            silent_slots_changed = true;
        }
        slot_table_[slot_index] = SlotAllocation(slot_index, type, addr);
        slot_index++;
    };

    // ── Phase 1: Sync beacon slots (hop-layered forwarding) ──────────────────
    const size_t slots_per_layer =
        std::max<uint8_t>(ctx.sync_slots_per_layer, 1);
    for (size_t sync_slot = 0;
         sync_slot < plan.sync_beacon_slots && slot_index < slot_count_;
         sync_slot++) {
        // Slot 0 is layer 0, then every layer has slots_per_layer slots
        const size_t hop_layer =
            sync_slot == 0 ? 0 : 1 + (sync_slot - 1) / slots_per_layer;
        SlotAllocation::SlotType sync_type;
        const bool is_manager = ctx.in_network_manager_state &&
                                ctx.network_manager == ctx.node_address;
        if (hop_layer == 0) {
            sync_type = is_manager ? SlotAllocation::SlotType::SYNC_BEACON_TX
                                   : SlotAllocation::SlotType::SYNC_BEACON_RX;
        } else if (is_manager) {
            // The manager listens in the rest of the sync band. A beacon
            // forwarded there under another manager of its network is how
            // it learns that the network has two managers.
            sync_type = SlotAllocation::SlotType::SYNC_BEACON_RX;
        } else if (our_hop_distance == hop_layer) {
            sync_type = SlotAllocation::SlotType::SYNC_BEACON_TX;
        } else if (our_hop_distance == hop_layer + 1) {
            sync_type = SlotAllocation::SlotType::SYNC_BEACON_RX;
        } else {
            sync_type = SlotAllocation::SlotType::SLEEP;
        }
        AllocateSlot(sync_type, kBroadcastAddress);
    }

    // ── Phase 2: Control slots (join-order indexed TX/RX) ────────────────────
    for (size_t i = 0; i < allocated_control_slots_ && slot_index < slot_count_;
         i++) {
        if (ctx.my_control_slot_index != 0xFF &&
            i == ctx.my_control_slot_index && ctx.network_manager != 0) {
            AllocateSlot(SlotAllocation::SlotType::CONTROL_TX,
                         ctx.node_address);
        } else {
            AllocateSlot(SlotAllocation::SlotType::CONTROL_RX,
                         kBroadcastAddress);
        }
    }

    // ── Phase 3: Data slots (control-index indexed TX/RX/SLEEP) ──────────────
    // The owner of data slot k follows from the configured band order, the
    // size of the control band and default_data_slots, so every node derives
    // the same owner for each slot regardless of which nodes its routing
    // table knows.
    for (uint16_t k = 0; k < plan.total_data_slots && slot_index < slot_count_;
         k++) {
        uint8_t control_index =
            DataSlotControlIndex(ctx.slots, plan.control_slots, k);
        if (control_index == ctx.my_control_slot_index) {
            AllocateSlot(SlotAllocation::SlotType::TX, ctx.node_address);
            continue;
        }
        AddressType owner = FindDataSlotOwner(ctx, nodes, control_index);
        if (owner != 0) {
            AllocateSlot(SlotAllocation::SlotType::RX, owner);
        } else {
            AllocateSlot(SlotAllocation::SlotType::SLEEP, 0);
        }
    }

    // ── Phase 4: Sleep (elastic buffer, shrinks to guarantee discovery tail) ──
    size_t remaining =
        (slot_index < slot_count_) ? slot_count_ - slot_index : 0;
    size_t discovery_reserve =
        std::min(static_cast<size_t>(allocated_discovery_slots_), remaining);
    size_t sleep_to_write = remaining - discovery_reserve;
    // No node has an active slot in this band, whatever its role and hop
    if (sleep_band_first_slot_ != slot_index ||
        sleep_band_slot_count_ != sleep_to_write) {
        silent_slots_changed = true;
    }
    sleep_band_first_slot_ = static_cast<uint16_t>(slot_index);
    sleep_band_slot_count_ = static_cast<uint16_t>(sleep_to_write);
    for (size_t i = 0; i < sleep_to_write; i++) {
        AllocateSlot(SlotAllocation::SlotType::SLEEP, 0);
    }

    // ── Phase 5: Discovery slots (always last in the superframe) ──────────────
    for (size_t i = 0; i < discovery_reserve; i++) {
        AllocateSlot(SlotAllocation::SlotType::DISCOVERY_RX, 0);
    }

    if (silent_slots_changed) {
        ++silent_generation_;
    }
}

void SlotScheduler::ReserveWorkingMemory() {
    std::lock_guard<std::mutex> rebuild_lock(rebuild_mutex_);
    if (host_.copy_routing_nodes) {
        host_.copy_routing_nodes(rebuild_nodes_);
    }
}

Result SlotScheduler::RebuildSlotTable(const Context& ctx) {
    // One rebuild at a time owns the node copy. The host closures called
    // below do not rebuild, so this lock is never taken twice by one task.
    std::lock_guard<std::mutex> rebuild_lock(rebuild_mutex_);
    if (host_.copy_routing_nodes) {
        host_.copy_routing_nodes(rebuild_nodes_);
    } else {
        rebuild_nodes_ = host_.get_routing_nodes();
    }
    const std::vector<NetworkNodeRoute>& nodes = rebuild_nodes_;
    const uint8_t our_hop_distance = host_.get_hop_distance_to_nm();
    const SlotPlan plan = ComputeBandSizes(ctx, nodes);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        FillSlotTableLocked(ctx, nodes, plan, our_hop_distance);
    }

    LogSlotTable(ctx, our_hop_distance);

    LOG_INFO(
        "Updated slot table: %d total (%d active: %d sync + %d ctrl + %d disc "
        "+ %d data, %d sleep, %.1f%% TX duty cycle)",
        plan.total_superframe_slots, plan.total_active_slots,
        plan.sync_beacon_slots, plan.control_slots, plan.discovery_slots,
        plan.total_data_slots, plan.sleep_slots,
        plan.actual_tx_duty_cycle * 100.0f);

    // Notify superframe service of new slot table
    Result result = host_.notify_superframe(plan.slot_count);
    if (!result) {
        LOG_ERROR("Failed to update superframe service with new slot table");
        return result;
    }

    slot_table_dirty_ = false;
    return Result::Success();
}

void SlotScheduler::LogSlotTable(const Context& ctx,
                                 uint8_t our_hop_distance) const {
#if LORAMESHER_LOG_LEVEL > 0
    (void)ctx;
    (void)our_hop_distance;
    return;
#else
    if (!LOG.IsEnabled(LogLevel::kDebug)) {
        return;
    }

    // The table is written one log line at a time from this buffer: a
    // header, one grid row per 20 slots, then the data slot detail.
    constexpr size_t kLineSize = 128;
    constexpr size_t kSlotsPerRow = 20;
    // Longest detail item, "RX:#65535-65535(FFFF)", plus its separator
    constexpr size_t kMaxDetailItem = 24;
    char line[kLineSize];
    line[0] = '\0';

    auto Abbrev = [](SlotAllocation::SlotType t) -> const char* {
        switch (t) {
            case SlotAllocation::SlotType::SYNC_BEACON_TX:
                return "ST";
            case SlotAllocation::SlotType::SYNC_BEACON_RX:
                return "SR";
            case SlotAllocation::SlotType::CONTROL_TX:
                return "CT";
            case SlotAllocation::SlotType::CONTROL_RX:
                return "CR";
            case SlotAllocation::SlotType::TX:
                return "TX";
            case SlotAllocation::SlotType::RX:
                return "RX";
            case SlotAllocation::SlotType::SLEEP:
                return "..";
            case SlotAllocation::SlotType::DISCOVERY_RX:
                return "DR";
            case SlotAllocation::SlotType::DISCOVERY_TX:
                return "DT";
            default:
                return "??";
        }
    };

    size_t off = 0;
    auto Append = [&](const char* fmt,
                      ...) __attribute__((format(printf, 2, 3))) {
        if (off + 1 >= kLineSize)
            return;
        va_list args;
        va_start(args, fmt);
        int n = vsnprintf(line + off, kLineSize - off, fmt, args);
        va_end(args);
        if (n > 0)
            off += std::min(static_cast<size_t>(n), kLineSize - off - 1);
    };
    auto EmitLine = [&]() {
        if (off > 0) {
            LOG.LogRaw(LogLevel::kDebug, line);
        }
        off = 0;
        line[0] = '\0';
    };

    std::lock_guard<std::mutex> lock(mutex_);
    Append("SlotTable[%u] NM=%04X hop=%u:", slot_count_, ctx.network_manager,
           our_hop_distance);
    EmitLine();

    // Grid rows, 20 slots per row
    for (size_t row_start = 0; row_start < slot_count_;
         row_start += kSlotsPerRow) {
        Append("%02zu|", row_start);
        size_t row_end = std::min(row_start + kSlotsPerRow,
                                  static_cast<size_t>(slot_count_));
        for (size_t i = row_start; i < row_end; i++) {
            Append(i > row_start ? " %s" : "%s", Abbrev(slot_table_[i].type));
        }
        EmitLine();
    }

    // Data slot detail: group consecutive same-type slots with addresses
    size_t i = 0;
    while (i < slot_count_) {
        const auto& slot = slot_table_[i];
        if (slot.type != SlotAllocation::SlotType::TX &&
            slot.type != SlotAllocation::SlotType::RX) {
            i++;
            continue;
        }

        size_t run_start = i;
        while (i + 1 < slot_count_ && slot_table_[i + 1].type == slot.type &&
               slot_table_[i + 1].target_address == slot.target_address) {
            i++;
        }

        if (off + kMaxDetailItem >= kLineSize)
            EmitLine();
        Append(off == 0 ? "  " : " ");

        if (slot.type == SlotAllocation::SlotType::TX) {
            if (run_start == i)
                Append("TX:#%zu(self)", run_start);
            else
                Append("TX:#%zu-%zu(self)", run_start, i);
        } else {
            if (run_start == i)
                Append("RX:#%zu(%04X)", run_start, slot.target_address);
            else
                Append("RX:#%zu-%zu(%04X)", run_start, i, slot.target_address);
        }
        i++;
    }
    EmitLine();
#endif
}

Result SlotScheduler::SetDiscoverySlots() {
    std::lock_guard<std::mutex> lock(mutex_);
    allocated_discovery_slots_ = static_cast<uint16_t>(
        std::max(ISuperframeService::DEFAULT_DISCOVERY_SLOT_COUNT,
                 static_cast<uint32_t>(slot_count_)));

    slot_count_ = static_cast<uint16_t>(allocated_discovery_slots_);
    sleep_band_slot_count_ = 0;
    ++silent_generation_;
    for (size_t i = 0; i < allocated_discovery_slots_; i++) {
        SlotAllocation slot;
        slot.slot_number = i;
        slot.target_address = kBroadcastAddress;  // Discovery to broadcast
        slot.type = SlotAllocation::SlotType::DISCOVERY_RX;

        slot_table_[i] = slot;
    }

    LOG_INFO("Updated discovery slots to %d", allocated_discovery_slots_);
    return Result::Success();
}

Result SlotScheduler::SetJoiningSlots(const Context& ctx) {
    // Use the same slot structure as the network but only listen to necessary slots
    // This ensures synchronization with the network manager's timing

    // First, use the normal slot allocation algorithm to get the network structure
    Result result = UpdateSlotTableIfDirty(ctx, true);
    if (!result.IsSuccess()) {
        LOG_ERROR("Failed to update slot table for joining: %s",
                  result.GetErrorMessage().c_str());
        return result;
    }

    // Modify slots for joining behavior:
    // - Convert most slots to SLEEP for power efficiency
    // - Keep essential CONTROL_RX slots for routing table updates
    // - Keep DISCOVERY_RX slots for receiving join responses
    // - Add DISCOVERY_TX slot for join requests

    size_t discovery_tx_added = 0;
    size_t active_slots = 0;
    bool silent_slots_changed = false;

    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& slot : ActiveSlotsLocked()) {
        switch (slot.type) {
            case SlotAllocation::SlotType::SYNC_BEACON_RX:
                // Keep sync beacon slots active for synchronization
                active_slots++;
                break;

            case SlotAllocation::SlotType::SYNC_BEACON_TX:
                // Do not send sync beacon when joining
                slot.type = SlotAllocation::SlotType::SYNC_BEACON_RX;
                active_slots++;
                break;

            case SlotAllocation::SlotType::CONTROL_RX:
                // Keep control RX slots for join responses and network monitoring
                active_slots++;
                break;

            case SlotAllocation::SlotType::CONTROL_TX:
                // Convert TX slots into RX slots, we want to still listen TX slots.
                slot.type = SlotAllocation::SlotType::CONTROL_RX;
                active_slots++;
                break;

            case SlotAllocation::SlotType::DISCOVERY_RX:
                // Keep discovery RX slots for network monitoring
                active_slots++;
                // Convert first discovery TX slot to send join requests to network manager
                if (discovery_tx_added == 0) {
                    LOG_DEBUG(
                        "Converting slot %d from DISCOVERY_RX to DISCOVERY_TX "
                        "for joining",
                        slot.slot_number);
                    slot.target_address = ctx.network_manager;
                    slot.type = SlotAllocation::SlotType::DISCOVERY_TX;
                    discovery_tx_added++;
                } else {
                    LOG_DEBUG("Keeping slot %d as DISCOVERY_RX for joining",
                              slot.slot_number);
                }
                break;

            case SlotAllocation::SlotType::DISCOVERY_TX:
                // Keep discovery TX slots for waiting join response messages.
                active_slots++;
                break;

            case SlotAllocation::SlotType::TX:
            case SlotAllocation::SlotType::RX:
                // Convert data slots to sleep (no data transmission while joining)
                slot.type = SlotAllocation::SlotType::SLEEP;
                slot.target_address = 0;
                silent_slots_changed = true;
                break;

            case SlotAllocation::SlotType::SLEEP:
                // Already sleep, no change
                break;
        }
    }

    if (silent_slots_changed) {
        ++silent_generation_;
    }

    const size_t total = slot_count_;
    float duty_cycle =
        total > 0 ? static_cast<float>(active_slots) / total * 100.0f : 0.0f;

    LOG_INFO(
        "Set joining slots: %zu active + %zu sleep = %zu total (%.1f%% duty "
        "cycle) - synchronized with network",
        active_slots, total - active_slots, total, duty_cycle);

    return Result::Success();
}

void SlotScheduler::ExpandSyncBeaconListening(const Context& ctx) {
    const uint16_t sync_beacon_slots = static_cast<uint16_t>(
        SyncBandSlots(ctx.current_network_depth, ctx.sync_slots_per_layer));
    std::lock_guard<std::mutex> lock(mutex_);
    const uint16_t limit = std::min(sync_beacon_slots, slot_count_);

    bool silent_slots_changed = false;
    for (uint16_t i = 0; i < limit; i++) {
        auto& slot = slot_table_[i];
        if (slot.type == SlotAllocation::SlotType::SLEEP ||
            slot.type == SlotAllocation::SlotType::SYNC_BEACON_TX) {
            silent_slots_changed |= SetSlotTypeLocked(
                slot, SlotAllocation::SlotType::SYNC_BEACON_RX);
        }
    }
    if (silent_slots_changed) {
        ++silent_generation_;
    }

    LOG_WARNING(
        "Expanded sync beacon listening to all %d sync slots after %d "
        "missed beacons",
        limit, ctx.no_received_sync_beacon_count);
}

void SlotScheduler::ListenInEverySlot(const Context& ctx) {
    const uint16_t sync_beacon_slots = static_cast<uint16_t>(
        SyncBandSlots(ctx.current_network_depth, ctx.sync_slots_per_layer));
    std::lock_guard<std::mutex> lock(mutex_);
    const uint16_t sync_limit = std::min(sync_beacon_slots, slot_count_);

    uint16_t changed = 0;
    for (uint16_t i = 0; i < slot_count_; i++) {
        auto& slot = slot_table_[i];
        if (slot.type == SlotAllocation::SlotType::SLEEP ||
            (i < sync_limit &&
             slot.type == SlotAllocation::SlotType::SYNC_BEACON_TX)) {
            SetSlotTypeLocked(slot, SlotAllocation::SlotType::SYNC_BEACON_RX);
            changed++;
        }
    }
    if (changed > 0) {
        ++silent_generation_;
    }

    LOG_WARNING(
        "Listening for a sync beacon in %d more of %d slots after %d missed "
        "beacons",
        changed, slot_count_, ctx.no_received_sync_beacon_count);
}

uint16_t SlotScheduler::ListenInSleepSlots() {
    std::lock_guard<std::mutex> lock(mutex_);
    uint16_t changed = 0;
    for (uint16_t i = 0; i < slot_count_; i++) {
        auto& slot = slot_table_[i];
        if (slot.type == SlotAllocation::SlotType::SLEEP) {
            SetSlotTypeLocked(slot, SlotAllocation::SlotType::SYNC_BEACON_RX);
            changed++;
        }
    }
    if (changed > 0) {
        ++silent_generation_;
    }
    return changed;
}

void SlotScheduler::RestoreSyncBeaconTxSlot(const Context& ctx) {
    if (ctx.no_received_sync_beacon_count < kExpandListeningThreshold) {
        // No expansion happened this superframe, so nothing to restore.
        // Guards against flipping a slot that is legitimately RX because the
        // slot table is stale w.r.t. our current hop distance (routing table
        // updates do not trigger a slot table rebuild).
        return;
    }
    uint8_t our_hop_distance = host_.get_hop_distance_to_nm();
    if (our_hop_distance == 0) {
        return;
    }
    const uint16_t slots_per_layer =
        std::max<uint8_t>(ctx.sync_slots_per_layer, 1);
    const uint16_t first =
        static_cast<uint16_t>(1 + (our_hop_distance - 1) * slots_per_layer);
    std::lock_guard<std::mutex> lock(mutex_);
    using SlotType = SlotAllocation::SlotType;
    for (uint16_t tx_index = first;
         tx_index < first + slots_per_layer && tx_index < slot_count_;
         tx_index++) {
        auto& slot = slot_table_[tx_index];
        if (slot.type == SlotType::SYNC_BEACON_RX) {
            slot.type = SlotType::SYNC_BEACON_TX;
            LOG_DEBUG(
                "Restored SYNC_BEACON_TX at slot %u after receiving beacon "
                "in expanded-listening mode",
                tx_index);
        }
    }
}

bool SlotScheduler::ScheduleDiscoverySlotForwarding(
    AddressType network_manager) {
    // Convert the next DISCOVERY_RX slot to TX; the next rebuild restores it.
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& slot : ActiveSlotsLocked()) {
        if (slot.type == SlotAllocation::SlotType::DISCOVERY_RX) {
            // Temporarily convert this slot to TX for forwarding
            slot.type = SlotAllocation::SlotType::DISCOVERY_TX;
            slot.target_address = network_manager;

            LOG_DEBUG("Scheduled discovery slot %d for forwarding to 0x%04X",
                      slot.slot_number, network_manager);

            return true;
        }
    }

    LOG_WARNING("No available DISCOVERY_RX slots found for forwarding");
    return false;
}

bool SlotScheduler::IsTDMANeighbor(AddressType address) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (size_t i = 0; i < slot_count_; ++i) {
        if (slot_table_[i].type == SlotAllocation::SlotType::RX &&
            slot_table_[i].target_address == address) {
            return true;
        }
    }
    return false;
}

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
