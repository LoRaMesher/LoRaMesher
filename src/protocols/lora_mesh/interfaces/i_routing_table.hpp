/**
 * @file i_routing_table.hpp
 * @brief Interface for routing table implementations in mesh networks
 */

#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "types/error_codes/result.hpp"
#include "types/messages/base_header.hpp"
#include "types/messages/loramesher/routing_table_entry.hpp"
#include "types/protocols/lora_mesh/network_node_route.hpp"
#include "utils/compat/span.hpp"
#include "utils/routing_log.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {

/**
 * @brief Interface for routing table implementations
 * 
 * Defines the contract for routing table management in mesh networks.
 * Implementations can provide different routing algorithms (distance-vector,
 * geographic, machine learning-based, etc.) while maintaining a consistent API.
 */
class IRoutingTable {
   public:
    /**
     * @brief Callback for route update notifications
     * 
     * @param route_added True if route was added/updated, false if removed
     * @param destination Destination address affected
     * @param next_hop Next hop address (0 if route removed)
     * @param hop_count Number of hops to destination
     */
    using RouteUpdateCallback =
        std::function<void(bool route_added, AddressType destination,
                           AddressType next_hop, uint8_t hop_count)>;

    /**
     * @brief Virtual destructor
     */
    virtual ~IRoutingTable() = default;

    // Core routing operations

    /**
     * @brief Find the next hop for a given destination
     * 
     * @param destination Target destination address
     * @return AddressType Next hop address, or 0 if no route exists
     */
    virtual AddressType FindNextHop(AddressType destination) const = 0;

    /**
     * @brief Update or add a route entry
     *
     * @param source Source of the route update
     * @param destination Destination address
     * @param hop_count Number of hops to destination
     * @param link_quality Link quality metric (0-255)
     * @param allocated_data_slots Number of allocated data slots
     * @param capabilities Node capabilities bitmap
     * @param current_time Current timestamp
     * @return bool True if the route was updated or added
     */
    virtual bool UpdateRoute(AddressType source, AddressType destination,
                             uint8_t hop_count, uint8_t link_quality,
                             uint8_t allocated_data_slots, uint8_t capabilities,
                             uint32_t current_time) = 0;

    /**
     * @brief Refresh last_seen on an existing active route
     *
     * @param destination Destination address of the route to refresh
     * @param current_time Current timestamp
     * @return bool True if an active route existed and was refreshed
     */
    virtual bool RefreshRoute(AddressType destination,
                              uint32_t current_time) = 0;

    /**
     * @brief Add a network node to the routing table
     * 
     * @param node Network node to add
     * @return bool True if the node was added successfully
     */
    virtual bool AddNode(
        const types::protocols::lora_mesh::NetworkNodeRoute& node) = 0;

    /**
     * @brief Update existing node information
     * 
     * @param node_address Node address to update
     * @param is_network_manager Whether node is network manager
     * @param allocated_data_slots Number of allocated data slots
     * @param capabilities Node capability flags
     * @param current_time Current timestamp
     * @return bool True if the node was updated
     */
    virtual bool UpdateNode(AddressType node_address, bool is_network_manager,
                            uint8_t allocated_data_slots, uint8_t capabilities,
                            uint32_t current_time) = 0;

    /**
     * @brief Remove a node from the routing table
     * 
     * @param address Address of node to remove
     * @return bool True if the node was removed
     */
    virtual bool RemoveNode(AddressType address) = 0;

    /**
     * @brief Remove inactive nodes based on timeout
     * 
     * @param current_time Current timestamp
     * @param route_timeout_ms Route timeout in milliseconds
     * @param node_timeout_ms Node timeout in milliseconds
     * @return size_t Number of nodes removed
     */
    virtual size_t RemoveInactiveNodes(uint32_t current_time,
                                       uint32_t route_timeout_ms,
                                       uint32_t node_timeout_ms) = 0;

    // Query operations

    /**
     * @brief Check if a node is present in the routing table
     * 
     * @param address Node address to check
     * @return bool True if the node is present
     */
    virtual bool IsNodePresent(AddressType address) const = 0;

    /**
     * @brief Find a node by address
     *
     * @param node_address Address to search for
     * @return Copy of the node, or nullopt if it is not in the table
     */
    virtual std::optional<types::protocols::lora_mesh::NetworkNodeRoute>
    FindNode(AddressType node_address) const = 0;

    /// Visitor applied to each node by ForEachNode().
    using NodeVisitor = std::function<void(
        const types::protocols::lora_mesh::NetworkNodeRoute&)>;

    /**
     * @brief Apply @p visitor to every node while the table is locked
     *
     * The visitor must not call back into the routing table.
     */
    virtual void ForEachNode(const NodeVisitor& visitor) const = 0;

    /**
     * @brief Get a thread-safe copy of all network nodes
     *
     * @return std::vector<NetworkNodeRoute> Copy of nodes vector
     */
    virtual std::vector<types::protocols::lora_mesh::NetworkNodeRoute>
    GetNodesCopy() const = 0;

    /**
     * @brief Copy all network nodes into a vector the caller keeps
     *
     * A caller that passes the same vector every time pays for its memory
     * once: the copy reuses the capacity the vector already has.
     *
     * @param out Receives the nodes, its previous content is replaced
     */
    virtual void CopyNodesInto(
        std::vector<types::protocols::lora_mesh::NetworkNodeRoute>& out) const {
        out = GetNodesCopy();
    }

    /**
     * @brief Get the number of nodes in the routing table
     * 
     * @return size_t Number of nodes
     */
    virtual size_t GetSize() const = 0;

    /**
     * @brief Get routing table entries for network advertisement
     * 
     * @param exclude_address Address to exclude from the entries (typically own address)
     * @return std::vector<RoutingTableEntry> Vector of routing entries
     */
    virtual std::vector<RoutingTableEntry> GetRoutingEntries(
        AddressType exclude_address) const = 0;

    /**
     * @brief Get the next slice of active routing entries for broadcast
     *
     * Returns up to @p max_entries entries starting at the internal
     * rotation cursor; wraps to the beginning of the active set when the
     * cursor reaches the end. Self entries and @p exclude_address are
     * filtered out. Used by the sender to fragment the routing table
     * across superframes when the full table cannot fit in a single
     * radio frame. The cursor moves past the slice only when
     * NotifyLocalRoutingBroadcast() reports it sent, so a slice that was not
     * transmitted is returned again.
     *
     * @param exclude_address Address to exclude (typically own address)
     * @param max_entries Maximum entries to return in this slice
     * @return std::vector<RoutingTableEntry> Slice of routing entries
     */
    virtual std::vector<RoutingTableEntry> GetNextBroadcastSlice(
        AddressType exclude_address, size_t max_entries) = 0;

    /// Entries of one routing frame
    struct BroadcastFrame {
        std::vector<RoutingTableEntry> entries;    ///< Full entries
        std::vector<RoutingRefreshEntry> refresh;  ///< Refresh entries
    };

    /**
     * @brief Get the entries of the next routing frame
     *
     * Takes the destinations GetNextBroadcastSlice() would return. A
     * destination whose full entry was sent before and has not changed
     * since goes as a refresh entry, at most kRefreshEntriesPerFullEntry
     * times in a row. The bytes this saves carry the destinations that
     * follow in the rotation. The rotation and the record of what was sent
     * move on only when NotifyLocalRoutingBroadcast() reports the frame
     * sent.
     *
     * @param exclude_address Address to exclude (typically own address)
     * @param max_entries Full entries that fit in the frame
     * @param entry_bytes Bytes of the frame that can hold entries
     * @return BroadcastFrame Full and refresh entries of the frame
     */
    virtual BroadcastFrame GetNextBroadcastFrame(AddressType exclude_address,
                                                 size_t max_entries,
                                                 size_t entry_bytes) = 0;

    /**
     * @brief GetNextBroadcastFrame() into a frame the caller keeps
     *
     * A caller that keeps @p frame between calls builds its frames without
     * an allocation once the vectors of the frame have their capacity.
     *
     * @param frame Receives the frame, its previous content is replaced
     */
    virtual void FillNextBroadcastFrame(AddressType exclude_address,
                                        size_t max_entries, size_t entry_bytes,
                                        BroadcastFrame& frame) {
        frame =
            GetNextBroadcastFrame(exclude_address, max_entries, entry_bytes);
    }

    /// Refresh entries a destination is sent as between two full entries
    static constexpr uint8_t kRefreshEntriesPerFullEntry = 3;

    /// Sequence of the sender of a routing table message when the message
    /// was built without one: its entries then refresh routes whatever
    /// their sequence
    static constexpr int kNoSourceSequence = -1;

    /**
     * @brief GetNextBroadcastSlice() into a vector the caller keeps
     *
     * Gives the same entries and moves the cursor the same way. A caller
     * that passes the same vector every time pays for its memory once.
     *
     * @param exclude_address Address to exclude (typically own address)
     * @param max_entries Maximum entries to return in this slice
     * @param out Receives the slice, its previous content is replaced
     */
    virtual void FillNextBroadcastSlice(AddressType exclude_address,
                                        size_t max_entries,
                                        std::vector<RoutingTableEntry>& out) {
        out = GetNextBroadcastSlice(exclude_address, max_entries);
    }

    /**
     * @brief Mark one node as the network manager and every other as not
     *
     * Has the effect of UpdateNode() on every node of the table with its
     * own capabilities and data slots, the manager flag set for
     * @p manager_address only, and @p current_time.
     *
     * @param manager_address Address of the network manager
     * @param current_time Current time (ms)
     */
    virtual void SetNetworkManagerFlag(AddressType manager_address,
                                       uint32_t current_time) {
        for (const auto& node : GetNodesCopy()) {
            UpdateNode(node.routing_entry.destination,
                       node.routing_entry.destination == manager_address,
                       node.GetAllocatedDataSlots(),
                       node.routing_entry.capabilities, current_time);
        }
    }

    /**
     * @brief Allocate now the working memory the table uses later
     *
     * Called once when the node starts, so that the first use of a buffer
     * of the table does not take memory from the heap while the node runs.
     */
    virtual void ReserveWorkingMemory() {}

    /**
     * @brief Calculate link quality for a specific node
     * 
     * @param node_address Target node address
     * @return uint8_t Link quality (0-255), or 0 if node not found
     */
    virtual uint8_t GetLinkQuality(AddressType node_address) const = 0;

    /**
     * @brief Get direct physical link quality from link_stats
     *
     * Returns CalculateQuality() from the node's LinkQualityStats,
     * reflecting the actual measured direct link (EWMA + remote quality),
     * not the route quality. Returns 0 if no direct reception data.
     *
     * @param node_address Target node address
     * @return uint8_t Direct link quality (0-255), or 0 if unknown
     */
    virtual uint8_t GetDirectLinkQuality(AddressType node_address) const = 0;

    /**
     * @brief Check if a hop-1 neighbor has confirmed unidirectional link
     *
     * Returns true when we have received routing messages from the neighbor
     * but their routing table never lists us — meaning the link is
     * asymmetric (we hear them but they cannot hear us).
     *
     * @param node_address Neighbor address to check
     * @return true if confirmed unidirectional (they cannot hear us)
     */
    virtual bool HasUnidirectionalRisk(AddressType node_address) const = 0;

    /**
     * @brief Degrade route quality for a destination
     *
     * Sets quality to the given value if current quality is higher.
     * Used by FindNextHop to proactively degrade routes through
     * unreachable next_hops so the entries loop can replace them.
     */
    virtual void DegradeRouteQuality(AddressType destination,
                                     uint8_t quality) = 0;

    // Configuration and callbacks

    /**
     * @brief Enable or disable capability/data-slot fields in RTENTRY log lines.
     *
     * Off by default. When enabled, RTENTRY lines carry `cap=0x.. slots=..` so
     * external tools can reconstruct gateway roles and per-node slot
     * allocations from a capture. Default implementation is a no-op.
     *
     * @param enable Whether to include the extra fields
     */
    virtual void SetLogRoutingCapabilities(bool enable) { (void)enable; }

    /**
     * @brief Write the table to the log as RT_TABLE lines when one is due
     *
     * A dump is due when a destination was added or removed, or the next
     * hop, hop count or active state of a route changed since the last dump,
     * or when @p interval_ms passed since it. The first call always writes.
     * Writing can take tens of milliseconds on a serial port, so the caller
     * picks a moment when nothing is waiting to be transmitted. Default
     * implementation is a no-op.
     *
     * @param now_ms Current time
     * @param interval_ms Longest time between two dumps, 0 for changes only
     * @return size_t Number of lines written
     */
    virtual size_t LogTableIfDue(uint32_t now_ms, uint32_t interval_ms) {
        (void)now_ms;
        (void)interval_ms;
        return 0;
    }

    /**
     * @brief Set the route update callback
     *
     * The callback runs synchronously while the routing table is locked, so it
     * must not call back into the routing table or the network service.
     *
     * @param callback Callback function to notify of route changes
     */
    virtual void SetRouteUpdateCallback(RouteUpdateCallback callback) = 0;

    /**
     * @brief Set maximum number of nodes in routing table
     * 
     * @param max_nodes Maximum number of nodes (0 for unlimited)
     */
    virtual void SetMaxNodes(size_t max_nodes) = 0;

    /**
     * @brief Set the largest hop count a route may have
     *
     * @param max_hops Routes longer than this are rejected
     */
    virtual void SetMaxHops(uint8_t max_hops) = 0;

    /**
     * @brief Set the control slot index for a node
     *
     * The data band assigns slots by control slot index, so a change
     * requires the slot table to be rebuilt.
     *
     * @param node_address Address of the node
     * @param control_slot_index Assigned control slot index
     * @return bool True if the node is known, the index is in range and the
     *         stored index changed
     */
    virtual bool SetControlSlotIndex(AddressType node_address,
                                     uint8_t control_slot_index) = 0;

    /**
     * @brief Round-trip-time estimate stored for a destination
     *
     * @param destination Destination address
     * @return The estimate, or std::nullopt if the destination is unknown
     */
    virtual std::optional<types::protocols::lora_mesh::PathRtt> GetPathRtt(
        AddressType destination) const = 0;

    /**
     * @brief Store the round-trip-time estimate for a destination
     *
     * The estimate is cleared automatically when the route's next hop or hop
     * count changes.
     *
     * @param destination Destination address
     * @param rtt Estimate to store
     * @return bool True if the destination was found and updated
     */
    virtual bool SetPathRtt(
        AddressType destination,
        const types::protocols::lora_mesh::PathRtt& rtt) = 0;

    /**
     * @brief Clear all routes and nodes from the table
     */
    virtual void Clear() = 0;

    /**
     * @brief Tell the table which network manager this node follows
     *
     * When the manager changes, the multi-hop routes whose next hop is the
     * manager that is no longer followed become inactive at once, and the
     * table may take another path to their destinations without the wait
     * that otherwise applies to a longer path.
     *
     * @param manager Address of the manager now followed, 0 for none
     */
    virtual void FollowManager(AddressType manager) = 0;

    // Statistics and diagnostics

    /**
     * @brief Get routing statistics
     * 
     * @return std::string Human-readable routing statistics
     */
    virtual std::string GetStatistics() const = 0;

    /**
     * @brief Update link statistics for periodic measurements
     *
     * Called periodically to update expected message counts for link quality calculation
     */
    virtual void UpdateLinkStatistics() = 0;

    /**
     * @brief Record that this node broadcast its routing table
     *
     * Moves the broadcast rotation past the last slice built. Peers list us as
     * a reception only after hearing several of our tables, so a peer's
     * omission of us counts toward a unidirectional verdict only after enough
     * local broadcasts since that peer was first heard.
     */
    virtual void NotifyLocalRoutingBroadcast() = 0;

    /**
     * @brief Set link quality parameters
     *
     * @param ewma_alpha_fixed EWMA alpha in fixed-point (0-255, maps to 0.0-1.0)
     * @param inactivation_threshold Consecutive misses before hard inactivation
     * @param reactivation_threshold Consecutive receptions to re-activate
     */
    virtual void SetLinkQualityParams(uint8_t ewma_alpha_fixed,
                                      uint8_t inactivation_threshold,
                                      uint8_t reactivation_threshold) = 0;

    /**
     * @brief Process a routing table message and update routes
     *
     * This method processes a received routing table message and updates the routing
     * table with new or better routes. It handles source node updates and route
     * validation according to the distance-vector algorithm.
     *
     * @param source_address Address of the node that sent the routing message
     * @param entries Vector of routing table entries from the message
     * @param reception_timestamp When the message was received
     * @param local_link_quality Link quality to the source node (0-255)
     * @param max_hops Maximum allowed hop count
     * @param source_capabilities Capabilities bitmap of the source node
     * @param source_allocated_data_slots Number of allocated data slots for source node
     * @param remote_absent_threshold Consecutive sliced broadcasts that may
     *        omit our entry before the direct link is treated as unidirectional
     * @param refresh Refresh entries of the message
     * @param source_sequence Table version of the message, which is the
     *        sequence of its sender, or kNoSourceSequence
     * @param verdicts When not empty, receives what was done with each entry,
     *        in the order of @p entries. An entry beyond its size is not
     *        reported. Every verdict stays kNotEvaluated when the sender is
     *        not an active direct neighbour.
     * @return bool True if any routes were updated
     */
    virtual bool ProcessRoutingTableMessage(
        AddressType source_address, std::span<const RoutingTableEntry> entries,
        uint32_t reception_timestamp, uint8_t local_link_quality,
        uint8_t max_hops, uint8_t source_capabilities = 0,
        uint8_t source_allocated_data_slots = 0, float rssi = 0.0f,
        float snr = 0.0f, uint8_t remote_absent_threshold = 1,
        std::span<const RoutingRefreshEntry> refresh = {},
        int source_sequence = kNoSourceSequence,
        std::span<utils::RouteVerdict> verdicts = {}) = 0;
};

/**
 * @brief Factory function to create default routing table implementation
 * 
 * @param node_address Local node address
 * @param max_nodes Maximum number of nodes (0 for unlimited)
 * @return std::unique_ptr<IRoutingTable> Routing table instance
 */
std::unique_ptr<IRoutingTable> CreateDistanceVectorRoutingTable(
    AddressType node_address, size_t max_nodes = 50);

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher