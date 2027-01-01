/**
 * @file distance_vector_routing_table.hpp
 * @brief Distance-vector routing table implementation
 */

#pragma once

#include <algorithm>
#include <array>
#include <mutex>
#include <vector>
#include "protocols/lora_mesh/interfaces/i_routing_table.hpp"
#include "types/messages/loramesher/routing_table_entry.hpp"
#include "types/protocols/lora_mesh/network_node_route.hpp"
#include "utils/compat/span.hpp"
#include "utils/logger.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {

/**
 * @brief Distance-vector routing table implementation
 * 
 * Implements the Bellman-Ford distance-vector routing algorithm optimized for
 * wireless mesh networks. Features include:
 * - Hop count and link quality-based route selection
 * - Route aging and cleanup mechanisms
 * - Thread-safe operations with mutex protection
 * - Support for direct neighbor detection
 * - Link quality tracking and statistics
 */
class DistanceVectorRoutingTable : public IRoutingTable {
   public:
    /**
     * @brief Constructor
     * 
     * @param node_address Local node address
     * @param max_nodes Maximum number of nodes in routing table (0 = unlimited)
     */
    explicit DistanceVectorRoutingTable(AddressType node_address,
                                        size_t max_nodes = 50);

    /**
     * @brief Destructor
     */
    ~DistanceVectorRoutingTable() override = default;

    // Core routing operations (IRoutingTable interface)

    AddressType FindNextHop(AddressType destination) const override;

    bool UpdateRoute(AddressType source, AddressType destination,
                     uint8_t hop_count, uint8_t link_quality,
                     uint8_t allocated_data_slots, uint8_t capabilities,
                     uint32_t current_time) override;

    bool AddNode(
        const types::protocols::lora_mesh::NetworkNodeRoute& node) override;

    bool UpdateNode(AddressType node_address, bool is_network_manager,
                    uint8_t allocated_data_slots, uint8_t capabilities,
                    uint32_t current_time) override;

    bool RemoveNode(AddressType address) override;

    bool RefreshRoute(AddressType destination, uint32_t current_time) override;

    size_t RemoveInactiveNodes(uint32_t current_time, uint32_t route_timeout_ms,
                               uint32_t node_timeout_ms) override;

    // Query operations

    bool IsNodePresent(AddressType address) const override;

    std::optional<types::protocols::lora_mesh::NetworkNodeRoute> FindNode(
        AddressType node_address) const override;

    void ForEachNode(const NodeVisitor& visitor) const override;

    std::vector<types::protocols::lora_mesh::NetworkNodeRoute> GetNodesCopy()
        const override;

    void CopyNodesInto(
        std::vector<types::protocols::lora_mesh::NetworkNodeRoute>& out)
        const override;

    size_t GetSize() const override;

    std::vector<RoutingTableEntry> GetRoutingEntries(
        AddressType exclude_address) const override;

    std::vector<RoutingTableEntry> GetNextBroadcastSlice(
        AddressType exclude_address, size_t max_entries) override;

    void FillNextBroadcastSlice(AddressType exclude_address, size_t max_entries,
                                std::vector<RoutingTableEntry>& out) override;

    BroadcastFrame GetNextBroadcastFrame(AddressType exclude_address,
                                         size_t max_entries,
                                         size_t entry_bytes) override;

    void FillNextBroadcastFrame(AddressType exclude_address, size_t max_entries,
                                size_t entry_bytes,
                                BroadcastFrame& frame) override;

    void ReserveWorkingMemory() override;

    void SetNetworkManagerFlag(AddressType manager_address,
                               uint32_t current_time) override;

    uint8_t GetLinkQuality(AddressType node_address) const override;

    uint8_t GetDirectLinkQuality(AddressType node_address) const override;

    bool HasUnidirectionalRisk(AddressType node_address) const override;

    void DegradeRouteQuality(AddressType destination, uint8_t quality) override;

    // Configuration and callbacks

    void SetLogRoutingCapabilities(bool enable) override;
    size_t LogTableIfDue(uint32_t now_ms, uint32_t interval_ms) override;

    /**
     * @brief Whether RTENTRY log lines currently include capability/slot fields.
     */
    bool IsLoggingCapabilities() const { return log_capabilities_; }

    /**
     * @brief Format a single RTENTRY log line for a route entry.
     *
     * When @p include_caps is true the line carries the node's capabilities and
     * allocated data slots (`cap=0x.. slots=..`), which tools can parse to
     * reconstruct gateway roles and per-node slot allocations.
     *
     * @param node The route entry to format
     * @param include_caps Whether to append capability/slot fields
     * @return std::string The formatted RTENTRY line
     */
    static std::string FormatRouteEntry(
        const types::protocols::lora_mesh::NetworkNodeRoute& node,
        bool include_caps);

    /// Size of a buffer that holds any RTENTRY line with its terminator.
    static constexpr size_t kRouteEntryLineSize = 128;

    /**
     * @brief Format a single RTENTRY log line into a caller's buffer.
     *
     * Writes the same text as the overload that returns a string, without
     * allocating. The text is cut to fit @p buf_size and always terminated.
     *
     * @param node The route entry to format
     * @param include_caps Whether to append capability/slot fields
     * @param buf Destination buffer
     * @param buf_size Size of @p buf in bytes, kRouteEntryLineSize fits all
     */
    static void FormatRouteEntry(
        const types::protocols::lora_mesh::NetworkNodeRoute& node,
        bool include_caps, char* buf, size_t buf_size);

    void SetRouteUpdateCallback(RouteUpdateCallback callback) override;

    void SetMaxNodes(size_t max_nodes) override;

    void SetMaxHops(uint8_t max_hops) override;

    std::optional<types::protocols::lora_mesh::PathRtt> GetPathRtt(
        AddressType destination) const override;

    bool SetPathRtt(AddressType destination,
                    const types::protocols::lora_mesh::PathRtt& rtt) override;

    bool SetControlSlotIndex(AddressType node_address,
                             uint8_t control_slot_index) override;

    void Clear() override;

    void FollowManager(AddressType manager) override;

    // Statistics and diagnostics

    std::string GetStatistics() const override;

    void UpdateLinkStatistics() override;

    void NotifyLocalRoutingBroadcast() override;

    void SetLinkQualityParams(uint8_t ewma_alpha_fixed,
                              uint8_t inactivation_threshold,
                              uint8_t reactivation_threshold) override;

    bool ProcessRoutingTableMessage(
        AddressType source_address, std::span<const RoutingTableEntry> entries,
        uint32_t reception_timestamp, uint8_t local_link_quality,
        uint8_t max_hops, uint8_t source_capabilities = 0,
        uint8_t source_allocated_data_slots = 0, float rssi = 0.0f,
        float snr = 0.0f, uint8_t remote_absent_threshold = 1,
        std::span<const RoutingRefreshEntry> refresh = {},
        int source_sequence = kNoSourceSequence,
        std::span<utils::RouteVerdict> verdicts = {}) override;

   private:
    using NodeRoute = types::protocols::lora_mesh::NetworkNodeRoute;

    /**
     * @brief A route to a destination as advertised by a neighbour
     *
     * Hop count and link quality are those of the whole path through the
     * advertising neighbour, which would be the next hop of the route.
     */
    struct RouteAdvertisement {
        AddressType destination;       ///< Advertised destination
        AddressType via;               ///< Advertising neighbour
        uint8_t hop_count;             ///< Hops to the destination through via
        uint8_t link_quality;          ///< Quality of the path through via
        uint8_t allocated_data_slots;  ///< Data slots of the destination
        uint8_t capabilities;          ///< Capabilities, 0 when unknown
        uint32_t timestamp;            ///< Time the advertisement arrived
        /// Whether it arrived as an entry of a routing table message
        bool from_routing_message;
        /// Whether the advertising neighbour names the destination itself as
        /// its next hop, one hop away
        bool first_hand = false;
    };

    /**
     * @brief Smallest hop count this node has held for one destination
     *
     * See IsFeasible(). Kept while the node holds an active route to the
     * destination and for a hold time after it lost the last one.
     */
    struct FeasibleDistance {
        AddressType address;
        uint8_t hops;
        bool routeless;            ///< No active route at the last cleanup
        uint32_t routeless_since;  ///< First cleanup without an active route
    };

    /**
     * @brief What one received routing table message says about its sender
     */
    struct SourceReport {
        AddressType address;           ///< Sender of the message
        uint32_t timestamp;            ///< Time the message arrived
        uint8_t local_link_quality;    ///< Sender's reception quality of us
        uint8_t capabilities;          ///< Sender's capabilities
        uint8_t allocated_data_slots;  ///< Sender's allocated data slots
        float rssi;                    ///< RSSI of the reception (dBm)
        float snr;                     ///< SNR of the reception (dB)
        /// Consecutive reports omitting us before the link counts as
        /// unidirectional
        uint8_t remote_absent_threshold;
        /// Whether the sender names us in a refresh entry, which stands for
        /// the reception quality of its last full entry
        bool listed_by_refresh = false;
        /// Sequence of the sender, or kNoSourceSequence
        int sequence = kNoSourceSequence;
    };

    // Internal helper methods

    /**
     * @brief Find a node by address
     * 
     * @param node_address Address to search for
     * @return Iterator to the node, or end() if not found
     */
    std::vector<types::protocols::lora_mesh::NetworkNodeRoute>::iterator
    GetNode(AddressType node_address);

    /**
     * @brief Find a node by address (const version)
     * 
     * @param node_address Address to search for
     * @return Const iterator to the node, or end() if not found
     */
    std::vector<types::protocols::lora_mesh::NetworkNodeRoute>::const_iterator
    GetNode(AddressType node_address) const;

    /**
     * @brief Check if adding a node would exceed the limit
     * 
     * @return bool True if limit would be exceeded
     */
    bool WouldExceedLimit() const;

    /**
     * @brief Evict the oldest non-manager node when the table is full
     *
     * @param keep_address Address of a node that must stay in the table
     *        (0 = none)
     * @return bool False when the table is full and no node can be evicted
     */
    bool MakeRoomForNode(AddressType keep_address = 0);

    /**
     * @brief Remove the oldest non-manager node to make space
     * 
     * @param keep_address Address of a node that must stay in the table
     *        (0 = none)
     * @return bool True if a node was removed
     */
    bool RemoveOldestNode(AddressType keep_address = 0);

    /**
     * @brief Calculate comprehensive link quality for a node
     * 
     * @param node_address Target node address
     * @return uint8_t Calculated link quality (0-255)
     */
    uint8_t CalculateComprehensiveLinkQuality(AddressType node_address) const;

    /**
     * @brief Link quality of a stored node
     *
     * @param node Stored node
     * @return uint8_t The measured quality of the direct link once the node
     *         was heard directly, else the quality of its stored route
     */
    static uint8_t MeasuredLinkQuality(const NodeRoute& node);

    /**
     * @brief Whether a stored route is an active one-hop route to the node
     *        itself
     *
     * @param node Stored node
     */
    static bool IsDirectRoute(const NodeRoute& node);

    /**
     * @brief Whether an address is stored with an active one-hop route
     *
     * @param node_address Address to look up
     */
    bool IsActiveDirectNeighbor(AddressType node_address) const;

    /**
     * @brief Check if a potential route is better than the current route
     * 
     * @param current Current route
     * @param potential Potential new route
     * @return bool True if potential route is better
     */
    bool IsBetterRoute(
        const types::protocols::lora_mesh::NetworkNodeRoute& current,
        const types::protocols::lora_mesh::NetworkNodeRoute& potential) const;

    /**
     * @brief Notify callback of route changes
     * 
     * @param route_added True if route was added/updated
     * @param destination Destination address
     * @param next_hop Next hop address
     * @param hop_count Number of hops
     */
    void NotifyRouteUpdate(bool route_added, AddressType destination,
                           AddressType next_hop, uint8_t hop_count);

    void LogRouteEntry(
        const types::protocols::lora_mesh::NetworkNodeRoute& node);

    /**
     * @brief Update the stored sender of a routing table message
     *
     * Records the reception, takes over the sender's capabilities and data
     * slots, selects between the direct route and the stored relay route,
     * and re-activates an inactive sender.
     *
     * @param source Stored node of the sender
     * @param report What the message says about its sender
     * @return bool True if the route or the attributes of the sender changed
     */
    bool UpdateSourceNeighbor(NodeRoute& source, const SourceReport& report);

    /**
     * @brief Record a direct reception in the sender's link statistics
     *
     * @param source Stored node of the sender
     * @param report What the message says about its sender
     * @return uint8_t Quality of the direct link after the reception
     */
    uint8_t RecordSourceReception(NodeRoute& source,
                                  const SourceReport& report);

    /**
     * @brief Take over the capabilities and data slots the sender reports
     *
     * @param source Stored node of the sender
     * @param report What the message says about its sender
     * @return bool True if either changed
     */
    bool UpdateSourceAttributes(NodeRoute& source, const SourceReport& report);

    /**
     * @brief Select between the direct route to a sender and its stored route
     *
     * The direct route is taken when the sender is inactive, when the stored
     * route is already direct, or when the direct link is not confirmed
     * unidirectional and the stored relay route is unusable or costs no less
     * than a direct link of trusted quality.
     *
     * @param source Stored node of the sender
     * @param direct_quality Quality of the direct link to the sender
     * @return bool True if the route changed to the direct one
     */
    bool UpdateRouteToSource(NodeRoute& source, uint8_t direct_quality);

    /**
     * @brief Store the sender of a routing table message as a new direct
     *        neighbour
     *
     * @param report What the message says about its sender
     * @return bool False when the table has no room for it
     */
    bool AddSourceNeighbor(const SourceReport& report);

    /**
     * @brief Cap the quality of active multi-hop routes through a neighbour
     *
     * @param neighbor Next hop of the routes to cap
     * @param link_quality Quality of the link to the neighbour
     * @return bool True if any route quality was lowered
     */
    bool CapRouteQualityThroughNeighbor(AddressType neighbor,
                                        uint8_t link_quality);

    /**
     * @brief Process one entry of a routing table message
     *
     * Skips entries that cannot be used, then adds the destination or
     * applies the advertisement to its stored route. last_seen of a stored
     * route is refreshed only when the sender is its next hop and advertises
     * a path no longer than the stored one.
     *
     * @param entry The advertised entry
     * @param source_address Sender of the message
     * @param source_link_quality Quality of the link to the sender
     * @param max_hops Longest accepted path through the sender
     * @param reception_timestamp Time the message arrived
     * @param sequenced Whether the message carries sequences. The entry
     *        then refreshes the route only with a sequence that is news,
     *        see IsSequenceNews()
     * @param verdict Receives what was done with the entry
     * @return bool True if the table changed
     */
    bool ApplyAdvertisedEntry(const RoutingTableEntry& entry,
                              AddressType source_address,
                              uint8_t source_link_quality, uint8_t max_hops,
                              uint32_t reception_timestamp, bool sequenced,
                              utils::RouteVerdict& verdict);

    /**
     * @brief Process one refresh entry of a routing table message
     *
     * Acts only on a stored route whose next hop is the sender: the entry
     * is applied as the full entry the sender last sent, with the hop count
     * and the sequence of the refresh entry.
     */
    bool ApplyRefreshEntry(const RoutingRefreshEntry& refresh,
                           AddressType source_address,
                           uint8_t source_link_quality, uint8_t max_hops,
                           uint32_t reception_timestamp,
                           utils::RouteVerdict& verdict);

    /**
     * @brief Whether a sequence heard for a route tells something new
     *
     * The next hop of the route passes on what it holds, so any value other
     * than the stored one is news, a restart of the destination included.
     * From another neighbour only a value ahead of the stored one is news.
     */
    static bool IsSequenceNews(const NodeRoute& node, AddressType via,
                               uint8_t sequence);

    /// Whether @p sequence is the stored one or ahead of it
    static bool IsSequenceCurrent(const NodeRoute& node, uint8_t sequence);

    /// Whether a destination can go as a refresh entry in the next frame
    static bool CanSendAsRefresh(const NodeRoute& node,
                                 const RoutingTableEntry& entry);

    /// Fills @p slice as FillNextBroadcastSlice() does and leaves the normal
    /// rotation it was taken from in slice_normal_scratch_. Caller holds
    /// table_mutex_.
    void FillSliceLocked(AddressType exclude_address, size_t max_entries,
                         std::vector<RoutingTableEntry>& slice);

    /**
     * @brief Value that changes when the set of routes changes
     *
     * Covers the destination, next hop, hop count and active state of every
     * node. Link quality and ages are left out. Caller holds table_mutex_.
     */
    uint32_t RouteSignatureLocked() const;

    /**
     * @brief Store an advertised destination that is not yet in the table
     *
     * @param entry The advertised entry, whose remaining fields are kept
     * @param advertisement The advertised route through the sender
     * @return bool False when the table has no room for it
     */
    bool AddAdvertisedNode(const RoutingTableEntry& entry,
                           const RouteAdvertisement& advertisement);

    /**
     * @brief Apply an advertisement to the stored route of its destination
     *
     * Replaces the route, counts the advertisement towards the re-activation
     * of an inactive route, or leaves the route as it is, and then lets the
     * capabilities follow the advertisement. Leaves last_seen to the caller
     * unless the route is replaced.
     *
     * @param node Stored route of the advertised destination
     * @param advertisement The advertised route
     * @return bool True if the stored route or its capabilities changed
     */
    bool ApplyAdvertisementToKnownRoute(
        NodeRoute& node, const RouteAdvertisement& advertisement);

    /**
     * @brief Decide whether an advertisement replaces the stored route
     *
     * An active route is replaced by a better one. An inactive route is
     * replaced by any route that is not longer.
     *
     * @param node Stored route of the advertised destination
     * @param advertisement The advertised route
     * @return bool True if the advertised route replaces the stored one
     */
    bool AdvertisementReplacesRoute(
        const NodeRoute& node, const RouteAdvertisement& advertisement) const;

    /**
     * @brief Count a longer advertisement for an inactive route
     *
     * An entry of a routing message counts only if it is feasible, and
     * after reactivation_threshold_ of them the route goes through the
     * advertising neighbour. For a route given by the join path the route is
     * re-activated as stored while its next hop is alive, otherwise through
     * the advertising neighbour.
     *
     * @param node Stored inactive route of the advertised destination
     * @param advertisement The advertised route
     * @param feasible Result of IsFeasible() for this advertisement
     * @return bool True if the route was re-activated
     */
    bool CountAdvertisementForInactiveRoute(
        NodeRoute& node, const RouteAdvertisement& advertisement,
        bool feasible);

    /// Answer of IsFeasible()
    enum class Feasibility : uint8_t {
        kNo,         ///< The neighbour's path may run through this node
        kYes,        ///< Not longer than a path this node has held
        kAfterHold,  ///< Longer, and this node had no route for the hold time
    };

    /**
     * @brief Whether this node may route to a destination through the
     *        advertising neighbour
     *
     * The next hops of all nodes towards one destination form no ring as
     * long as every node only moves to a neighbour that is closer to the
     * destination than the node itself has been. So an entry of a routing
     * message is feasible when the hop count through the neighbour is not
     * above the smallest hop count this node holds for the destination,
     * when the neighbour reaches the destination directly, or when it comes
     * from the next hop of an active route with a path that is not longer.
     *
     * A longer path is feasible once this node has had no active route to
     * the destination for the hold time (see ReleaseFeasibleDistances()):
     * no node has this node as its next hop by then, so the smallest hop
     * count can start again from the path taken. A destination this node
     * holds no hop count for is feasible through any neighbour. Routes
     * given by the join path and by sync beacons are not judged here.
     *
     * A change of manager ends the routes through the manager that is no
     * longer followed, together with their hop counts (see
     * FollowManager()).
     *
     * @param node Stored route of the destination, nullptr if there is none
     * @param advertisement The advertised route
     * @return Feasibility kNo if the route must not be taken
     */
    Feasibility IsFeasible(const NodeRoute* node,
                           const RouteAdvertisement& advertisement) const;

    /**
     * @brief Log that a node without a route refused an offered one
     *
     * At most one line per kRefusalLogPeriodMs, whatever the destination.
     */
    void LogRefusedRoute(const RouteAdvertisement& advertisement,
                         const FeasibleDistance& held) const;

    /**
     * @brief Set the held hop count to that of a longer path taken after
     *        the hold time
     */
    void RaiseHeldHops(AddressType destination, uint8_t hop_count);

    /**
     * @brief Note the hop count of a route this node now holds
     */
    void NoteHeldHops(AddressType destination, uint8_t hop_count);

    /**
     * @brief Forget the smallest hop count of destinations lost long enough
     *
     * A node that loses its route stops advertising it. A route with this
     * node as next hop is kept fresh only by that advertisement, so it
     * expires one route timeout later. The hold time is one and a half
     * route timeouts, counted from the first cleanup without an active
     * route. After it the smallest hop count is forgotten.
     */
    void ReleaseFeasibleDistances(uint32_t current_time,
                                  uint32_t route_timeout_ms);

    /**
     * @brief Replace the stored route by the advertised one
     *
     * Takes over next hop, hop count, link quality, data slots and trusted
     * capabilities, and notifies the callback if anything changed.
     *
     * @param node Stored route of the advertised destination
     * @param advertisement The advertised route
     * @return bool True if anything changed
     */
    bool ReplaceRoute(NodeRoute& node, const RouteAdvertisement& advertisement);

    /**
     * @brief Whether advertised capabilities replace the stored ones
     *
     * @param node Stored route of the advertised destination
     * @param advertisement The advertised route
     * @return bool True if the stored capabilities should change
     */
    static bool TrustsAdvertisedCapabilities(
        const NodeRoute& node, const RouteAdvertisement& advertisement);

    /**
     * @brief Store and remember the advertised capabilities
     *
     * @param node Stored route of the advertised destination
     * @param advertisement The advertised route
     */
    void AdoptAdvertisedCapabilities(NodeRoute& node,
                                     const RouteAdvertisement& advertisement);

    /**
     * @brief Capabilities to store for a destination not yet in the table
     *
     * Remembers advertised capabilities. Recalls the last-known ones when
     * the advertisement carries none.
     *
     * @param advertisement The advertised route
     * @return uint8_t Capabilities for the new node
     */
    uint8_t CapabilitiesForNewNode(const RouteAdvertisement& advertisement);

    /**
     * @brief Record the last-known non-zero capabilities for a destination
     *
     * Capabilities are remembered independently of the route entry so that a
     * node erased by aging and later re-learned (possibly from a relay whose
     * rotating slice has not yet refreshed the capability bit) restores its
     * last-known capabilities instead of reverting to unknown (0x00).
     *
     * Backed by a fixed-capacity table to avoid runtime heap growth: when the
     * table is full the farthest (highest hop count) remembered node is
     * evicted in favour of a closer one.
     *
     * @param destination Destination address
     * @param capabilities Capabilities bitmap; ignored when 0
     * @param hop_count Hop count to the destination (used for eviction)
     */
    void RememberCapabilities(AddressType destination, uint8_t capabilities,
                              uint8_t hop_count);

    /**
     * @brief Recall the last-known capabilities for a destination
     *
     * @param destination Destination address
     * @return uint8_t Last-known capabilities, or 0 if none recorded
     */
    uint8_t RecallCapabilities(AddressType destination) const;

    // Link quality parameters (configurable via SetLinkQualityParams)

    uint8_t ewma_alpha_fixed_ = 77;  ///< EWMA alpha in fixed-point (0.30 * 256)
    /// Consecutive misses before hard invalidation (is_active = false)
    uint8_t inactivation_threshold_ = 10;
    /// Minimum received messages before invalidation applies
    static constexpr uint8_t kMinMessagesBeforeInvalidation = 1;
    /// Consecutive receptions required to re-activate an inactive route
    uint8_t reactivation_threshold_ = 2;
    /// Max superframes to keep probing an inactivated direct neighbor
    static constexpr uint8_t kMaxInactiveProbes = 32;
    /// Minimum quality to re-activate a probing neighbor (~25% PDR)
    static constexpr uint8_t kReactivationQualityThreshold = 64;
    /// Link quality assumed for a node that is not in the table
    static constexpr uint8_t kUnknownNodeLinkQuality = 128;
    /// Longest accepted route until SetMaxHops() is called
    static constexpr uint8_t kDefaultMaxHops = 10;

    // Member variables

    AddressType node_address_;        ///< Local node address
    mutable std::mutex table_mutex_;  ///< Thread safety mutex
    std::vector<types::protocols::lora_mesh::NetworkNodeRoute>
        nodes_;                           ///< Routing table
    size_t max_nodes_;                    ///< Maximum number of nodes
    uint8_t max_hops_ = kDefaultMaxHops;  ///< Longest accepted route
    /// Most destinations with a remembered smallest hop count
    static constexpr size_t kMaxFeasibleDistances = 128;
    std::vector<FeasibleDistance> feasible_;
    /// One and a half times the route timeout of the last cleanup
    uint32_t hold_level_ms_ = 0;
    /// Shortest time between two lines of LogRefusedRoute()
    static constexpr uint32_t kRefusalLogPeriodMs = 60000;
    mutable uint32_t last_refusal_log_ms_ = 0;
    mutable bool refusal_logged_ = false;
    /// Manager this node follows, 0 before the first one
    AddressType followed_manager_ = 0;
    RouteUpdateCallback route_callback_;  ///< Route update callback
    /// When true, RTENTRY log lines include capabilities and data-slot fields.
    bool log_capabilities_ = false;

    /// RouteSignatureLocked() of the table at its last RT_TABLE dump
    uint32_t table_log_signature_ = 0;
    /// Time of the last RT_TABLE dump
    uint32_t table_log_time_ms_ = 0;
    /// Whether an RT_TABLE dump was written since the table was created
    bool table_logged_ = false;

    // Statistics
    mutable uint32_t lookup_count_;       ///< Number of route lookups
    mutable uint32_t update_count_;       ///< Number of route updates
    mutable uint32_t last_cleanup_time_;  ///< Last cleanup timestamp

    /// Rotation cursors for sliced routing broadcasts
    struct BroadcastCursor {
        /// Next normal entry; wraps when the active set is exhausted
        size_t normal = 0;
        /// Next capability-bearing entry, when there are more of them than
        /// fit in the per-slice priority reservation
        size_t priority = 0;
    };

    /// Where the next slice starts. It moves on to pending_broadcast_cursor_
    /// only when the slice is sent (NotifyLocalRoutingBroadcast()), so a
    /// slice whose transmission was skipped is built again. Reset on Clear().
    BroadcastCursor broadcast_cursor_;
    /// Where the slice after the last one built starts
    BroadcastCursor pending_broadcast_cursor_;
    /// Capability-bearing entries of the slice being built. Kept between
    /// calls so that building a slice reuses its memory. Requires
    /// table_mutex_.
    std::vector<RoutingTableEntry> slice_priority_scratch_;
    /// Entries without capabilities of the slice being built. Requires
    /// table_mutex_.
    std::vector<RoutingTableEntry> slice_normal_scratch_;

    /// Slice a frame is built from, kept to avoid an allocation per frame
    std::vector<RoutingTableEntry> frame_slice_scratch_;

    /// One destination of the frame that waits to be sent
    struct PendingAdvertisement {
        RoutingTableEntry entry;  ///< The entry as built for the frame
        bool full;                ///< Sent in full or as a refresh entry
    };

    /// What the frame built last says, taken over into the routes when
    /// NotifyLocalRoutingBroadcast() reports it sent
    std::vector<PendingAdvertisement> pending_advertisements_;

    /// Entries that may repeat the stored sequence and still refresh
    static constexpr uint8_t kSequenceRepeatsAllowed = 1;

    /// Largest change of a quality field that still goes as a refresh entry
    static constexpr uint8_t kRefreshQualityTolerance = 25;

    /// Fixed-capacity memory of last-known capabilities for the closest
    /// capability-bearing nodes. Survives route aging so a re-learned node
    /// restores its capabilities, without allocating at runtime.
    static constexpr size_t kMaxRememberedCapabilities = 16;

    struct RememberedCapability {
        AddressType address = 0;
        uint8_t capabilities = 0;
        uint8_t hop_count = 0xFF;
        bool valid = false;
    };

    std::array<RememberedCapability, kMaxRememberedCapabilities>
        remembered_capabilities_{};
};

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher