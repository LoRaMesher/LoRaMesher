/**
 * @file slot_scheduler.hpp
 * @brief TDMA slot-table scheduler.
 *
 * Owns the superframe slot table and all of the slot-shaping operations
 * (rebuild, discovery/joining layouts, sync-beacon listening expansion,
 * discovery-forwarding). The owning NetworkService supplies the coordinator
 * state it needs as a read-only @ref Context snapshot plus a @ref Host bundle
 * of closures; the scheduler never reaches back into the coordinator directly.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <vector>

#include "protocols/lora_mesh/interfaces/i_superframe_service.hpp"
#include "protocols/lora_mesh/services/slot_plan.hpp"
#include "types/configurations/slot_config.hpp"
#include "types/error_codes/result.hpp"
#include "types/messages/base_header.hpp"
#include "types/protocols/lora_mesh/network_node_route.hpp"
#include "types/protocols/lora_mesh/slot_allocation.hpp"
#include "types/storage/resume_snapshot.hpp"
#include "utils/compat/span.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {

/// Consecutive superframes that ended without a sync beacon before all sync
/// slots are expanded to RX.
static const uint8_t kExpandListeningThreshold = 2;

/// Consecutive superframes that ended without a sync beacon before every
/// slot the node would sleep in is turned to RX.
static const uint8_t kListenEverywhereThreshold = 3;

/**
 * @brief Owns and shapes the TDMA slot table for a single node.
 *
 * The table is rebuilt and reshaped on the protocol task and read from both
 * the protocol task and the application thread, so every access to it is
 * guarded by an internal mutex. Host closures are never invoked while that
 * mutex is held, so the scheduler's lock is always the innermost one.
 */
class SlotScheduler {
   public:
    using SlotAllocation = types::protocols::lora_mesh::SlotAllocation;
    using NetworkNodeRoute = types::protocols::lora_mesh::NetworkNodeRoute;

    /**
     * @brief Read-only snapshot of coordinator state needed to build the table.
     *
     * Cheap to construct (scalars only); built per call by the coordinator.
     */
    struct Context {
        AddressType node_address = 0;
        AddressType network_manager = 0;
        bool in_network_manager_state = false;
        bool network_creator = false;
        uint8_t current_network_depth = 0;
        SlotCount number_of_slots_per_superframe = 0;
        uint8_t beacon_node_count = 1;
        uint8_t my_control_slot_index = 0xFF;
        /// Highest control slot index the manager holds for members expected
        /// back after its restart (0 = none)
        uint8_t reserved_control_slot_max = 0;
        uint8_t no_received_sync_beacon_count = 0;
        /// Sync slots of every hop layer after the manager (at least 1)
        uint8_t sync_slots_per_layer = 1;
        /// Layout parameters of the superframe
        SlotConfig slots;
        /// Current time (ms)
        uint32_t now_ms = 0;
        /// A node heard directly within this window gets RX in its data
        /// slots whatever its route (ms, 0: direct neighbours only)
        uint32_t direct_reception_window_ms = 0;
    };

    /**
     * @brief Closures bound to the owning NetworkService.
     */
    struct Host {
        /// All routing nodes (ordered as the routing table returns them).
        std::function<std::vector<NetworkNodeRoute>()> get_routing_nodes;
        /// Optional: the same nodes copied into a vector the scheduler
        /// keeps, so that a rebuild reuses its memory. When unset the
        /// scheduler calls get_routing_nodes.
        std::function<void(std::vector<NetworkNodeRoute>&)> copy_routing_nodes;
        /// This node's hop distance to the Network Manager (0 if NM).
        std::function<uint8_t()> get_hop_distance_to_nm;
        /// Slot duration in ms (returns a sane fallback when unavailable).
        std::function<uint32_t()> get_slot_duration;
        /// Total NM TX time (ms) for the given control/data slot counts.
        std::function<uint32_t(uint8_t control_slots, uint8_t data_slots)>
            calculate_nm_tx_time;
        /// Share of time on air kept for the manager's renewal answers in a
        /// network of the given size, see RenewalDutyShare(). May be empty.
        std::function<float(uint8_t control_slots)> renewal_duty_share;
        /// Push the new total slot count to the superframe service.
        std::function<Result(uint16_t total_slots)> notify_superframe;
    };

    /**
     * @brief Construct a scheduler bound to its owning coordinator.
     *
     * @param host Closures used to read coordinator state and publish the
     *             resulting superframe size.
     */
    explicit SlotScheduler(Host host);

    // --- Dirty tracking / rebuild ------------------------------------------

    /// Mark the slot table dirty so the next rebuild regenerates it.
    void MarkDirty() { slot_table_dirty_ = true; }

    /// The slot table, its band sizes and its dirty flag, for saving them.
    storage::SlotSchedule GetSchedule() const;

    /**
     * @brief Restore a schedule returned by GetSchedule()
     *
     * @return true if restored; false (table unchanged) if the schedule has
     *         more than kMaxSlots slots
     */
    bool RestoreSchedule(const storage::SlotSchedule& schedule);

    /// Clear the slot table (used when the node leaves/resets the network).
    void Reset();

    /// Rebuild when dirty, or unconditionally when @p force is set.
    Result UpdateSlotTableIfDirty(const Context& ctx, bool force);

    // --- Slot-table layouts -------------------------------------------------

    /// Lay out a discovery-only slot table (used before joining a network).
    Result SetDiscoverySlots();

    /// Lay out the power-efficient JOINING slot table (RX-mostly + 1 join TX).
    Result SetJoiningSlots(const Context& ctx);

    /// Expand sync-beacon slots to RX after repeated missed beacons.
    void ExpandSyncBeaconListening(const Context& ctx);

    /// Turn the sync-beacon slots and every SLEEP slot to RX, so a beacon of
    /// a superframe with another length is heard wherever it falls. The next
    /// rebuild restores the table.
    void ListenInEverySlot(const Context& ctx);

    /// Turn every SLEEP slot to RX and leave the other slots as they are,
    /// so a node keeps its place in its network and hears what falls in
    /// between. The next rebuild restores the table.
    /// @return Slots that changed
    uint16_t ListenInSleepSlots();

    /// Restore the SYNC_BEACON_TX slot demoted by ExpandSyncBeaconListening().
    void RestoreSyncBeaconTxSlot(const Context& ctx);

    /// Temporarily flip a DISCOVERY_RX slot to DISCOVERY_TX for forwarding.
    bool ScheduleDiscoverySlotForwarding(AddressType network_manager);

    // --- Queries ------------------------------------------------------------

    /// True if @p address has an RX slot allocated to it (TDMA reachable).
    bool IsTDMANeighbor(AddressType address) const;

    /**
     * @brief Consistent copy of the active slot allocations.
     *
     * @return Snapshot of the table; never reflects a partial rebuild.
     */
    std::vector<SlotAllocation> GetSlotTable() const;

    /**
     * @brief Visit every active slot allocation without copying the table.
     *
     * The table is locked for the duration of the visit, so @p visitor must
     * not call back into the scheduler.
     *
     * @param visitor Called once per slot, in slot order.
     */
    void ForEachSlot(
        const std::function<void(const SlotAllocation&)>& visitor) const;

    /// Type of one slot and its position among the discovery slots.
    struct SlotLookup {
        SlotAllocation::SlotType type = SlotAllocation::SlotType::SLEEP;
        /// Discovery slots before the slot, counted in 8 bits (0 unless the
        /// slot is a discovery slot)
        uint8_t discovery_index = 0;
    };

    /**
     * @brief Look up @p slot in the slot table.
     *
     * The table holds the allocation of slot N at position N.
     *
     * @param slot Slot number in the superframe.
     * @return The slot's type and discovery index; SLEEP for a slot past the
     *         end of the table.
     */
    SlotLookup LookUpSlot(uint16_t slot) const;

    /// A run of consecutive SLEEP slots, see FindSilentRun().
    struct SilentRun {
        /// First slot of the run that lies at or after the slot searched from
        uint16_t first_slot = 0;
        /// Consecutive SLEEP slots from first_slot on, at most one superframe
        uint16_t slot_count = 0;
        /// Slots between the slot searched from and first_slot (0: the slot
        /// searched from belongs to the run)
        uint16_t slots_ahead = 0;
        /// SLEEP slots right before first_slot, counted only when
        /// slots_ahead is 0: how long the run has been going on
        uint16_t slots_elapsed = 0;
        /// True if every slot of the run lies in the sleep band, which is
        /// SLEEP for every node that holds the same plan
        bool in_sleep_band = false;
        /// GetSilentGeneration() of the table the run was read from
        uint32_t generation = 0;
    };

    /**
     * @brief Find the next run of SLEEP slots, going round the superframe.
     *
     * Searches from @p from_slot through one whole superframe of
     * @p total_slots slots. A slot past the end of the slot table counts as
     * SLEEP. A run that is under way at @p from_slot is reported from
     * @p from_slot on.
     *
     * @param from_slot Slot to search from.
     * @param total_slots Slots of the superframe.
     * @param min_slot_count Shortest run to report.
     * @param sleep_band_only Only count slots of the sleep band.
     * @return The first run of at least @p min_slot_count slots, or nullopt.
     */
    std::optional<SilentRun> FindSilentRun(uint16_t from_slot,
                                           uint16_t total_slots,
                                           uint16_t min_slot_count,
                                           bool sleep_band_only) const;

    /**
     * @brief Counter of the changes to the SLEEP slots of the slot table.
     *
     * Grows by one whenever a rebuild or a reshaping of the table changes
     * which slots are SLEEP, the number of slots, or the sleep band. A
     * rebuild that leaves all of them as they were keeps the value.
     */
    uint32_t GetSilentGeneration() const;

    /// Number of valid slots in the slot table.
    uint16_t GetSlotCount() const;

    /// Number of control slots allocated in the slot table.
    uint8_t GetAllocatedControlSlots() const;

    /**
     * @brief Allocate now the copy of the routing nodes a rebuild works on
     *
     * Called once when the node starts, so that the first rebuild takes no
     * memory from the heap.
     */
    void ReserveWorkingMemory();

   private:
    /// Rebuild the table from the current routing nodes and @p ctx.
    Result RebuildSlotTable(const Context& ctx);

    /// Size of the control band: one slot per node of the network.
    static uint8_t ComputeControlSlots(
        const Context& ctx, const std::vector<NetworkNodeRoute>& nodes);

    /// Band sizes and superframe length for @p ctx and the routing @p nodes.
    SlotPlan ComputeBandSizes(const Context& ctx,
                              const std::vector<NetworkNodeRoute>& nodes) const;

    /**
     * @brief Fill the slot table phases (sync / control / data / sleep /
     *        discovery) and adopt @p plan's band sizes. Requires mutex_.
     */
    void FillSlotTableLocked(const Context& ctx,
                             const std::vector<NetworkNodeRoute>& nodes,
                             const SlotPlan& plan, uint8_t our_hop_distance);

    /**
     * @brief Node we hear holding @p control_index, or 0 if none.
     *
     * An active direct neighbour, or a node heard directly within
     * Context::direct_reception_window_ms whatever the route to it.
     *
     * The Network Manager is treated as index 0 when its index is unknown.
     * When several neighbours claim the index, the most recently seen wins.
     */
    static AddressType FindDataSlotOwner(
        const Context& ctx, const std::vector<NetworkNodeRoute>& nodes,
        uint8_t control_index);

    /// Emit a debug rendering of the current slot table.
    void LogSlotTable(const Context& ctx, uint8_t our_hop_distance) const;

    /// Mutable span over the active slot allocations. Requires mutex_.
    std::span<SlotAllocation> ActiveSlotsLocked() {
        return {slot_table_.data(), slot_count_};
    }

    /**
     * @brief Set the type of @p slot and note whether its being SLEEP
     *        changed. Requires mutex_.
     *
     * @return true if the slot became SLEEP or stopped being SLEEP.
     */
    static bool SetSlotTypeLocked(SlotAllocation& slot,
                                  SlotAllocation::SlotType type);

    /// True if @p slot is SLEEP in the current table. Requires mutex_.
    bool IsSleepSlotLocked(uint16_t slot) const {
        return slot >= slot_count_ ||
               slot_table_[slot].type == SlotAllocation::SlotType::SLEEP;
    }

    /// True if @p slot lies in the sleep band. Requires mutex_.
    bool IsInSleepBandLocked(uint16_t slot) const {
        return slot >= sleep_band_first_slot_ &&
               slot - sleep_band_first_slot_ < sleep_band_slot_count_;
    }

    static constexpr size_t kMaxSlots = kMaxSuperframeSlots;

    Host host_;

    /// Guards the slot table, its size and the allocated band sizes.
    mutable std::mutex mutex_;

    /// Held for a whole rebuild: guards rebuild_nodes_. Taken before mutex_.
    std::mutex rebuild_mutex_;

    /// Routing nodes of the rebuild in progress, kept between rebuilds.
    std::vector<NetworkNodeRoute> rebuild_nodes_;

    /// Fixed-size slot table, no heap allocation.
    std::array<SlotAllocation, kMaxSlots> slot_table_{};
    uint16_t slot_count_ = 0;  ///< Number of valid slots in slot_table_
    uint8_t allocated_control_slots_ =
        ISuperframeService::DEFAULT_CONTROL_SLOT_COUNT;
    uint16_t allocated_discovery_slots_ =
        ISuperframeService::DEFAULT_DISCOVERY_SLOT_COUNT;
    /// First slot and length of the sleep band; length 0 while unknown
    uint16_t sleep_band_first_slot_ = 0;
    uint16_t sleep_band_slot_count_ = 0;
    /// Counts the changes to the SLEEP slots, see GetSilentGeneration()
    uint32_t silent_generation_ = 0;

    /// Set when any input to the slot table changes.
    std::atomic<bool> slot_table_dirty_{true};
};

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
