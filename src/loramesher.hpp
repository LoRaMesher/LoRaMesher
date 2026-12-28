/**
 * @file loramesher.hpp
 * @brief Main LoraMesher library interface
 */
#pragma once

#include <functional>
#include <memory>
#include <new>
#include <optional>
#include <vector>

#include "config/system_config.hpp"
#include "hardware/hardware_manager.hpp"
#include "protocols/lora_mesh_protocol.hpp"
#include "protocols/protocol_manager.hpp"
#include "security/memory_security_store.hpp"
#include "security/nvs_security_store.hpp"
#include "security/security_events.hpp"
#include "security/security_store.hpp"
#include "types/application/application_types.hpp"
#include "types/configurations/loramesher_configuration.hpp"
#include "types/configurations/network_preset.hpp"
#include "types/messages/base_message.hpp"
#include "types/node_capabilities.hpp"
#include "types/storage/memory_state_store.hpp"
#include "types/storage/nvs_state_store.hpp"
#include "types/storage/rtc_state_store.hpp"
#include "utils/compat/span.hpp"
#include "utils/logger.hpp"

namespace loramesher {

/// Options for reliable unicast sends.
struct ReliableOptions {
    /// Timeout of each attempt. 0 = derive from hop count and superframe.
    /// Capped at INT32_MAX ms (about 24.8 days).
    uint32_t timeout_ms = 0;
    uint8_t max_retries = 3;
};

/// Options for group sends.
struct GroupSendOptions {
    bool request_acks = false;
    /// How long acknowledgements are collected. 0 = derive from the network
    /// depth, the superframe duration and max_retries. Capped at INT32_MAX ms
    /// (about 24.8 days).
    uint32_t window_ms = 0;
    uint8_t max_retries = 0;
};

/**
 * @brief Main class of the LoraMesher library
 *
 * Provides a unified interface for hardware and protocol management,
 * message handling, and network operations.
 */
class LoraMesher {
   public:
    class Builder;  // Forward declaration of Builder

    /**
     * @brief Callback type for received messages
     */
    using MessageReceivedCallback = std::function<void(const BaseMessage&)>;

    /**
     * @brief Destructor
     */
    ~LoraMesher();

    // Non-copyable
    LoraMesher(const LoraMesher&) = delete;
    LoraMesher& operator=(const LoraMesher&) = delete;

    // Moveable
    LoraMesher(LoraMesher&&) noexcept = default;
    LoraMesher& operator=(LoraMesher&&) noexcept = default;

    /**
     * @brief Start the LoraMesher network
     *
     * Initializes hardware and protocols on the first call, then starts the
     * protocol. Calling Start() again after Stop() restarts the node, which
     * rediscovers and rejoins a network from scratch unless SaveState()
     * stored a snapshot before Stop(). Calling it while running is a no-op.
     *
     * Must not be called from a library callback: the protocol rejects it
     * with kInvalidState.
     *
     * @return Result Success if started successfully, otherwise the error of
     *         the protocol that failed to start (LoraMesher stays stopped)
     */
    [[nodiscard]] Result Start();

    /**
     * @brief Stop the LoraMesher network
     *
     * Parks the library's tasks, puts the radio to sleep and discards the
     * network state, queued messages and pending reliable deliveries. The
     * instance can be started again with Start().
     *
     * Must not be called from a library callback (data, delivery, route or
     * state callbacks run on the protocol task): such a call is rejected,
     * logs an error and leaves LoraMesher running. Call it from another task.
     */
    void Stop();

    /**
     * @brief Send a message over the network
     * 
     * @param msg The message to send
     * @return Result Success if message was sent, error details otherwise
     */
    [[nodiscard]] Result SendMessage(const BaseMessage& msg);

    /**
     * @brief Send a broadcast message to all nodes in the mesh network
     *
     * The message propagates through the mesh using TTL-based flooding.
     * Each node receives the message once (de-duplicated) and re-broadcasts
     * it to its neighbors until TTL expires.
     *
     * @param data User data payload
     * @return Result Success if message was queued, error details otherwise
     */
    [[nodiscard]] Result SendBroadcast(std::span<const uint8_t> data);

    /**
     * @brief Check if the node is ready to originate a message
     *
     * Returns Success when the underlying mesh protocol is in
     * NORMAL_OPERATION or NETWORK_MANAGER, both network and superframe are
     * synchronized, and at least one TX data slot is allocated. Otherwise
     * returns a Result whose error code identifies the unmet condition.
     *
     * A node that has just joined is not ready until its second sync beacon
     * as a member: its neighbours start listening to its data slots then.
     *
     * @return Result Success if Send() / SendBroadcast() is expected to
     *                succeed at the API boundary
     */
    [[nodiscard]] Result IsReadyToSend() const;

    /**
     * @brief Check readiness for a specific destination
     *
     * Same conditions as the no-arg overload plus self-send rejection and
     * (for unicast destinations) a route-table lookup. Broadcast
     * destinations short-circuit to the base predicate. A non-Success
     * result for a missing route means Send() to that destination returns
     * the same error.
     *
     * @param destination Destination node address
     * @return Result Success if Send(destination, ...) is expected to
     *                succeed
     */
    [[nodiscard]] Result IsReadyToSend(AddressType destination) const;

    /**
     * @brief True once the node has given up joining the network it hears
     *
     * The network rejected the node (it is full, or the node is beyond its
     * hop limit), or never answered, in three join rounds in a row. A
     * NODE_ONLY node then stays in DISCOVERY and asks again about every 256
     * superframes. A node with another role creates a network of its own,
     * which clears the flag.
     *
     * @return true while the node has given the network up
     */
    bool IsJoinSuspended() const;

    /**
     * @brief Generate address from hardware ID without full initialization
     *
     * This static method allows users to determine the auto-generated hardware
     * address before building LoraMesher. This is useful for configuring
     * role-based settings (like NodeRole) based on the address.
     *
     * @return AddressType The address that would be auto-generated, or 0 if hardware ID unavailable
     * @note Can be called before Build() to configure role-based settings
     */
    static AddressType GenerateAddressFromHardware();

    /**
     * @brief Get the node's address in the network
     *
     * @return AddressType The node address
     */
    AddressType GetNodeAddress() const;

    /**
     * @brief Get the active protocol type
     * 
     * @return protocols::ProtocolType The active protocol type
     */
    protocols::ProtocolType GetActiveProtocolType() const;

    /**
     * @brief Get the LoRaMesh protocol instance
     * @return std::shared_ptr<protocols::LoRaMeshProtocol> Shared pointer to the LoRaMesh protocol,
     *         or nullptr if not available
     */
    std::shared_ptr<protocols::LoRaMeshProtocol> GetLoRaMeshProtocol();

    /**
     * @brief Get the LoRaMesh protocol instance (const version)
     * @return std::shared_ptr<const protocols::LoRaMeshProtocol> Shared pointer to the LoRaMesh protocol,
     *         or nullptr if not available
     */
    std::shared_ptr<const protocols::LoRaMeshProtocol> GetLoRaMeshProtocol()
        const;

    /**
     * @brief Get the hardware manager
     *
     * @return std::shared_ptr<hardware::HardwareManagerInterface> The hardware manager
     */
    std::shared_ptr<hardware::IHardwareManager> GetHardwareManager() const {
        return hardware_manager_;
    }

    // Application Layer Interface

    /**
     * @brief Simple data send method for application layer
     *
     * A destination without a route in the routing table is refused with
     * kNoRoute and nothing is transmitted.
     *
     * @param destination Destination node address
     * @param data Data payload to send
     * @return Result Success if message was queued, error details otherwise
     */
    [[nodiscard]] Result Send(AddressType destination,
                              const std::vector<uint8_t>& data);

    /**
     * @brief Set callback for received data messages
     *
     * Reports the source and payload of every message delivered to this node
     * (unicast, group or broadcast). Use SetDataCallbackEx() to also get the
     * destination, sequence number and hop count; when both are set, both
     * fire.
     *
     * @warning This callback should be small or transfer the message into another task for processing.
     *
     * @param callback Function to call when data is received
     */
    void SetDataCallback(DataReceivedCallback callback);

    // Reliable delivery and group multicast

    /// Stable per-message identifier exposed to the application.
    using MessageId = protocols::reliability::MessageId;
    /// Reliable-delivery outcome reported to the delivery callback.
    using DeliveryResult = protocols::reliability::DeliveryResult;
    /// Delivery outcome callback type.
    using DeliveryCallback = protocols::reliability::DeliveryCallback;
    /// Inbound callback reporting the message metadata.
    using DataReceivedExCallback = loramesher::DataReceivedExCallback;

    /**
     * @brief Send data reliably (acknowledged) to a destination
     *
     * Refused with {0,0} when the routing table holds no route to the
     * destination. If the route is lost while the message is pending, its
     * retransmissions are held back and the message ends as Failed.
     *
     * @return Assigned message id, or {0,0} on failure
     */
    MessageId SendReliable(AddressType destination,
                           const std::vector<uint8_t>& data,
                           ReliableOptions options = {});

    /**
     * @brief Send data to a group, optionally collecting acknowledgements
     * @return Assigned message id, or {0,0} on failure
     */
    MessageId SendGroup(AddressType group, std::span<const uint8_t> data,
                        GroupSendOptions options = {});

    /** @brief Join a logical group */
    Result JoinGroup(AddressType group);

    /** @brief Leave a logical group */
    Result LeaveGroup(AddressType group);

    /** @brief Whether this node is a member of the given group */
    bool IsMemberOfGroup(AddressType group) const;

    /** @brief Get the groups this node belongs to */
    std::vector<AddressType> GetGroups() const;

    /**
     * @brief Register the sender-side outcome callback
     *
     * Reports the result of each SendReliable() (Delivered with the
     * acknowledging node and round-trip time, or Failed). For a SendGroup()
     * that requests acknowledgements it reports Delivered once per member
     * that acknowledges, then GroupWindowClosed with the number of members
     * that acknowledged.
     *
     * A message that is open when the node deep-sleeps continues after the
     * wake-up. The application restarts with the node, so register the
     * callback before Start() and keep any MessageId you need across the
     * sleep, for example in RTC_DATA_ATTR memory. A node that wakes too late
     * to resume reports each open message as Failed and each open group
     * window as GroupWindowClosed from Start().
     *
     * @warning Runs on the protocol task; keep it short.
     *
     * @param callback Function to call with each outcome
     */
    void SetDeliveryCallback(DeliveryCallback callback);

    /**
     * @brief Set callback for received data messages, with metadata
     *
     * Same events as SetDataCallback(), reported as a ReceivedData: source,
     * destination (this node, a group or broadcast), sender sequence number,
     * hops travelled and payload. The payload is valid only during the call.
     *
     * @warning Runs on the protocol task; keep it short.
     *
     * @param callback Function to call when data is received
     */
    void SetDataCallbackEx(DataReceivedExCallback callback);

    /// Callback that reports a network whose sync beacons this node refuses
    using IncompatibleNetworkCallback =
        std::function<void(const wire::IncompatibleNetwork&)>;

    /**
     * @brief Set callback for networks this node hears and cannot join
     *
     * Reports, once per network and reason, a sync beacon with another
     * format, wire version, layout flag or shared slot configuration than
     * this node. The node does not synchronise to such a network.
     *
     * @warning Runs on the protocol task; keep it short.
     *
     * @param callback Function to call with the network and the reason
     */
    void SetIncompatibleNetworkCallback(IncompatibleNetworkCallback callback);

    /**
     * @brief Number of sync beacons refused as incompatible since Start()
     */
    uint32_t GetIncompatibleBeaconCount() const;

    /**
     * @brief Register a callback for the events of the authenticated mode
     *
     * The callback runs in the protocol task and gets the event and one
     * value that belongs to it (a count or a network time). A node with the
     * mode off gets kProtectedNetworkOnChannel when tagged frames are heard
     * in three superframes in a row.
     *
     * Set it before Start(): the protocol task reads the callback without
     * a lock, so setting it while the node runs is not safe. The callback
     * runs inside the handling of a beacon or a frame. Keep it short and
     * light on stack: set a flag or post to a queue, and do the work in a
     * task of the application.
     *
     * @param callback Function to call, or nullptr to remove it
     */
    void SetSecurityEventCallback(security::SecurityEventCallback callback);

    /**
     * @brief Counters of the authenticated mode
     *
     * With the mode off only rx_protected_dropped counts: tagged frames the
     * node heard and dropped.
     */
    security::SecurityStats GetSecurityStats() const;

    /**
     * @brief Frame protection the node runs with
     */
    security::SecurityMode GetSecurityMode() const;

    /**
     * @brief Largest application payload of one DATA message, in bytes
     *
     * The maximum packet size less the DATA header. In authenticated mode
     * the 4-byte tag is taken off as well.
     */
    size_t GetMaxDataPayloadSize() const;

    /**
     * @brief Get current routing table with raw entry data
     *
     * @return std::vector<RouteEntry> Vector of routing entries
     */
    std::vector<RouteEntry> GetRoutingTable() const;

    /**
     * @brief Get current network status information
     *
     * @return NetworkStatus Current network status
     */
    NetworkStatus GetNetworkStatus() const;

    /**
     * @brief Get current slot allocation table
     *
     * @return Consistent copy of the active slot allocations (empty when the
     *         mesh protocol is not running)
     */
    std::vector<types::protocols::lora_mesh::SlotAllocation> GetSlotTable()
        const;

    /**
     * @brief Get milliseconds to sleep before calling Send() for the next TX data slot
     *
     * Returns how long to delay so that Send() + protocol processing completes
     * before the next TX data slot begins. Subtracts guard_time_ms from the
     * raw slot start time.
     *
     * Returns 0 if no TX slots are allocated or the node has not joined a network.
     *
     * @param guard_time_ms Milliseconds subtracted from slot start (default 200ms)
     * @return uint32_t Milliseconds to sleep before calling Send()
     */
    uint32_t GetTimeUntilNextDataSlot(
        uint32_t guard_time_ms =
            protocols::LoRaMeshProtocol::kDefaultDataSlotGuardTimeMs) const;

    /**
     * @brief Get the next stretch of the schedule in which this node is silent
     *
     * In a silent window the node neither transmits nor listens on the mesh
     * channel: all its slots there are SLEEP slots. An application can use
     * the time for something that must not overlap the node's own mesh
     * activity, such as a transmission on a second radio.
     *
     * The window is taken from the slot table: the next run of SLEEP slots
     * that holds @p airtime_ms with @p guard_ms kept clear at each end. The
     * sleep band of the superframe is such a run for every node, and
     * SilentWindow::network_wide tells whether the window lies in it. A run
     * that is under way is reported with time_until_start_ms 0 when enough
     * of it is left.
     *
     * A transmission of at most @p airtime_ms that starts between the start
     * of the window and start_slack_ms later ends before the window does.
     * Whatever the application does in the window must be over when it
     * ends: the library does not wait for it and does not move a slot.
     *
     * The window describes the schedule at the time of the call. Check it
     * with IsSilentWindowValid() before using it, or call this method again.
     *
     * With a prepare-sleep callback the MCU light-sleeps through runs of
     * SLEEP slots. An application that works in the window vetoes that
     * sleep from the callback.
     *
     * @param airtime_ms Longest transmission to place in the window (0: any)
     * @param guard_ms Margin kept clear after the node's last active slot
     *        and before its next one (default 100 ms)
     * @param network_wide_only Only report windows in the sleep band
     * @return The window, or nullopt when the node is not a synchronized
     *         member of a network (NORMAL_OPERATION or NETWORK_MANAGER), the
     *         active protocol is not LoRaMesh, or no run of SLEEP slots is
     *         long enough
     */
    std::optional<SilentWindow> GetNextSilentWindow(
        uint32_t airtime_ms = 0,
        uint32_t guard_ms =
            protocols::LoRaMeshProtocol::kDefaultSilentWindowGuardMs,
        bool network_wide_only = false) const;

    /**
     * @brief Counter of the changes to this node's SLEEP slots
     *
     * Grows whenever the slot table is rebuilt or reshaped in a way that
     * changes which slots are SLEEP. A SilentWindow whose generation differs
     * from this value was read from a table that no longer holds.
     *
     * @return uint32_t Current generation, 0 if the active protocol is not
     *         LoRaMesh
     */
    uint32_t GetSilentWindowGeneration() const;

    /**
     * @brief Whether a window from GetNextSilentWindow() can still be used
     *
     * @param window Window to check
     * @return true while the node is still a synchronized member, its SLEEP
     *         slots are the ones the window was read from, the schedule has
     *         not moved by more than the window's guard, and the window has
     *         not ended
     */
    bool IsSilentWindowValid(const SilentWindow& window) const;

    /**
     * @brief Get number of TX data slots allocated to this node per superframe
     *
     * @return uint8_t Number of TX slots, or 0 if not in NORMAL_OPERATION
     */
    uint8_t GetDataSlotsPerSuperframe() const;

    /**
     * @brief Get the duration of the current superframe
     *
     * @return uint32_t Superframe duration in milliseconds, or 0 if the active
     *         protocol is not LoRaMesh or it has not been initialized
     */
    uint32_t GetSuperframeDuration() const;

    /**
     * @brief Get the identifier of the network this node belongs to
     *
     * @return uint16_t Network id, or 0 if the node is not in a network or
     *         the active protocol is not LoRaMesh
     */
    uint16_t GetNetworkId() const;

    /**
     * @brief Read the duty cycle ledger of this node
     *
     * The ledger adds up the time on air of every frame this node hands to
     * its radio (beacons, routing, data, acknowledgements, forwarded frames)
     * over a sliding window, one hour by default, and compares it with the
     * limit set with Builder::withDutyCycleLimit(), 1 % by default. The time
     * on air is computed from the radio configuration and the frame length.
     *
     * A join frame (any frame of a discovery slot) that does not fit the
     * limit waits in its queue for a later discovery slot: held_frames and
     * holding of the status report it. Beacons, routing frames and data
     * are never delayed or refused.
     *
     * The account is kept in RAM: it starts empty after a reset, a power
     * loss or a wake-up from deep sleep. The old edge of the window moves in
     * steps of one sixtieth of the window, so the reported airtime can
     * include up to that much time before the window and is never below the
     * airtime of the window itself.
     *
     * @return DutyCycleStatus Airtime used, budget, and their ratio
     */
    DutyCycleStatus GetDutyCycleStatus() const;

    /**
     * @brief Read the progress counters of the library's tasks
     *
     * Works with the task watchdog switch on or off. An application that
     * runs its own supervisor reads the counters periodically and acts when
     * one stands still, see TaskHealth.
     *
     * @return TaskHealth Loop counters, watchdog state and the watchdog
     *         timeout the live configuration needs
     */
    TaskHealth GetTaskHealth() const;

    /**
     * @brief Time on air this node used inside the duty cycle window
     *
     * @return uint32_t Airtime in milliseconds, rounded up
     */
    uint32_t GetAirtimeUsedMs() const;

    /**
     * @brief Time until a frame of a given size fits the duty cycle limit
     *
     * Assumes the node sends nothing else in the meantime, which a mesh
     * member does every superframe (beacon forwarding, routing), so read it
     * as a lower bound. Informative only: Send() does not wait for it.
     *
     * @param frame_size Length of the frame on the air in bytes: the
     *        application payload plus the protocol headers
     * @return uint32_t 0 if the frame fits now, the wait in milliseconds
     *         otherwise, UINT32_MAX if the frame alone exceeds the budget of
     *         a whole window
     */
    uint32_t GetTimeUntilFrameAllowed(uint8_t frame_size) const;

    /**
     * @brief Save the mesh state into the state store before a planned reset
     *
     * Call right before an OTA reboot or deep sleep (and before Stop()). On the
     * next Start() the node resumes in the same network: a network manager
     * keeps its network id and its members' control slots, and every node
     * continues its message sequence numbers. Requires a store set with
     * Builder::withStateStore().
     *
     * @return Result Success, or an error if no store is configured, the
     *         active protocol is not LoRaMesh, or the store failed
     */
    Result SaveState();

    /**
     * @brief Get number of messages pending in the TX queue
     *
     * @return size_t Number of messages waiting to be transmitted
     */
    size_t GetTxQueueSize() const;

    /**
     * @brief Get number of messages pending in the RX queue
     *
     * @return size_t Number of messages waiting to be processed
     */
    size_t GetRxQueueSize() const;

    /**
     * @brief Set local node capabilities
     *
     * Updates the capabilities for this node. Changes will be propagated
     * in the next routing table broadcast.
     *
     * @param capabilities Capabilities bitmap (NodeCapabilities flags)
     */
    void SetNodeCapabilities(uint8_t capabilities);

    /**
     * @brief Request a runtime change of this node's NodeRole
     *
     * Thread-safe. The request is queued on the protocol task and applied
     * at a safe point, driving the appropriate state transition:
     *  - NODE_ONLY/AUTO -> NETWORK_MANAGER before joining a network: the
     *    node creates a network immediately.
     *  - NODE_ONLY/AUTO -> NETWORK_MANAGER while already joined: the node
     *    broadcasts NM_CLAIM with its new priority; an incumbent NM with a
     *    worse priority surrenders and the network re-elects the claimant.
     *    This is an election inside one network.
     *  - NETWORK_MANAGER -> NODE_ONLY/AUTO while acting as NM: the node
     *    surrenders and enters DISCOVERY; the rest of the network runs an
     *    election to pick a new NM (~5 superframes of disruption).
     *
     * Typical use: boot all nodes as NODE_ONLY; promote one to
     * NETWORK_MANAGER from an external event (e.g. Wi-Fi connect).
     *
     * Do not switch nodes to AUTO: an election among AUTO nodes can split
     * the mesh into networks that stay separate.
     *
     * @param role Desired NodeRole
     * @return Result Success if queued; error if LoraMesher is not running
     */
    [[nodiscard]] Result SetNodeRole(NodeRole role);

    /**
     * @brief Get the node role currently in effect
     *
     * May transiently differ from a just-queued SetNodeRole() call until
     * the protocol task drains the notification queue.
     *
     * @return NodeRole Current role
     */
    NodeRole GetNodeRole() const;

    /**
     * @brief Get local node capabilities
     *
     * @return uint8_t Local node capabilities bitmap
     */
    uint8_t GetNodeCapabilities() const;

    /**
     * @brief Get capabilities for a remote node
     *
     * @param node_address Address of the node to query
     * @return uint8_t Node capabilities bitmap (0 if unknown)
     */
    uint8_t GetNodeCapabilities(AddressType node_address) const;

    /**
     * @brief Find the closest node that has a specific capability
     *
     * Searches all active routes for nodes matching the given capability flag
     * and returns the one with the lowest route cost (based on hop count and
     * link quality).
     *
     * @param capability Capability bitmap to match (e.g. NodeCapabilities::GATEWAY)
     * @return std::optional<RouteEntry> The closest matching node, or nullopt if none found
     */
    std::optional<RouteEntry> GetClosestNodeByCapability(
        uint8_t capability) const;

    /**
     * @brief Find the closest gateway node in the network
     *
     * Convenience method equivalent to
     * GetClosestNodeByCapability(NodeCapabilities::GATEWAY).
     *
     * @return std::optional<RouteEntry> The closest gateway, or nullopt if none found
     */
    std::optional<RouteEntry> GetClosestGateway() const;

   private:
    friend class Builder;  // Allow Builder to access private constructor

    /**
     * @brief Private constructor
     * 
     * @param config The configuration
     */
    explicit LoraMesher(const Config& config);

    /**
     * @brief Initialize the system components
     * 
     * @return Result Success if initialization was successful
     */
    [[nodiscard]] Result Initialize();

    /**
     * @brief Create and initialize the protocol
     *
     * @return Result Success if protocol initialization was successful
     */
    [[nodiscard]] Result InitializeProtocol();

    /**
     * @brief Resolve the node address from configuration or auto-generation
     *
     * Encapsulates all address resolution logic: checks for configured address,
     * attempts hardware-based generation, falls back to random generation.
     *
     * @param protocol_config The protocol configuration (may be updated with generated address)
     * @return AddressType The resolved node address
     */
    AddressType ResolveNodeAddress(ProtocolConfig& protocol_config);

    /**
     * @brief Hardware event callback
     * 
     * @param event The radio event
     */
    void OnRadioEvent(radio::RadioEventPtr event);

    // Core components
    std::shared_ptr<hardware::IHardwareManager> hardware_manager_;
    std::unique_ptr<protocols::ProtocolManager> protocol_manager_;
    /// Kept so that it reaches a protocol created after it was set
    security::SecurityEventCallback security_event_callback_;
    std::shared_ptr<protocols::Protocol> active_protocol_;

    // Configuration
    Config config_;

    // State
    bool is_initialized_ = false;
    bool is_running_ = false;
    AddressType node_address_ = 0;

    // Callbacks
    MessageReceivedCallback message_callback_ = nullptr;
    DataReceivedCallback data_callback_ = nullptr;
};

/**
 * @brief Builder class for LoraMesher configuration
 * 
 * Provides a fluent interface for configuring and creating LoraMesher instances.
 */
class LoraMesher::Builder {
   public:
    /**
     * @brief Constructor
     */
    Builder() : config_(Config::CreateDefault()) {}

    /**
     * @brief Set the radio configuration
     * 
     * @param config The radio configuration
     * @return Builder& Reference to this builder for method chaining
     */
    Builder& withRadioConfig(const RadioConfig& config) {
        config_.setRadioConfig(config);
        return *this;
    }

    /**
     * @brief Set the protocol configuration
     * 
     * @param config The protocol configuration
     * @return Builder& Reference to this builder for method chaining
     */
    Builder& withProtocolConfig(const ProtocolConfig& config) {
        config_.setProtocolConfig(config);
        return *this;
    }

    /**
     * @brief Set the pin configuration
     * 
     * @param config The pin configuration
     * @return Builder& Reference to this builder for method chaining
     */
    Builder& withPinConfig(const PinConfig& config) {
        config_.setPinConfig(config);
        return *this;
    }

    /**
     * @brief Set the node address
     * 
     * @param address The node address (0 for auto-assign)
     * @return Builder& Reference to this builder for method chaining
     */
    Builder& withNodeAddress(AddressType address) {
        auto protocol_config = config_.getProtocolConfig();
        protocol_config.setNodeAddress(address);
        config_.setProtocolConfig(protocol_config);
        return *this;
    }

    /**
     * @brief Enable/disable automatic address generation from hardware
     *
     * When enabled (default), automatic address generation will use hardware unique IDs
     * (such as ESP32 eFuse MAC) to generate collision-resistant addresses.
     * When disabled, falls back to enhanced random generation.
     *
     * @param enable True to use hardware ID for address generation (default: true)
     * @return Builder& Reference to this builder for method chaining
     */
    Builder& withAutoAddressFromHardware(bool enable = true) {
        config_.setAutoAddressFromHardware(enable);
        return *this;
    }

    /**
     * @brief Set node capabilities
     *
     * @param capabilities Node capabilities bitmap (NodeCapabilities flags)
     * @return Builder& Reference to this builder for method chaining
     */
    Builder& withNodeCapabilities(uint8_t capabilities) {
        auto protocol_config = config_.getProtocolConfig();
        if (protocol_config.getProtocolType() ==
            protocols::ProtocolType::kLoraMesh) {
            auto lora_config = protocol_config.getLoRaMeshConfig();
            lora_config.setNodeCapabilities(capabilities);
            protocol_config.setLoRaMeshConfig(lora_config);
            config_.setProtocolConfig(protocol_config);
        }
        return *this;
    }

    /**
     * @brief Set the callback invoked before device enters sleep
     *
     * Setting this callback enables MCU light sleep through runs of SLEEP
     * slots (ESP32 only). The FreeRTOS tick count stands still during that
     * sleep, so tick-based waits of the application (vTaskDelay(), Arduino
     * delay(), queue timeouts, software timers) count awake time only. Pace
     * periodic work with esp_timer_get_time() or millis().
     *
     * @param callback Function to call before sleep
     * @return Builder& Reference to this builder for method chaining
     */
    Builder& withPrepareSleepCallback(power::PrepareSleepCallback callback) {
        auto protocol_config = config_.getProtocolConfig();
        if (protocol_config.getProtocolType() ==
            protocols::ProtocolType::kLoraMesh) {
            auto lora_config = protocol_config.getLoRaMeshConfig();
            lora_config.setPrepareSleepCallback(std::move(callback));
            protocol_config.setLoRaMeshConfig(lora_config);
            config_.setProtocolConfig(protocol_config);
        }
        return *this;
    }

    /**
     * @brief Set the callback invoked when device wakes from sleep
     *
     * @param callback Function to call after wake up
     * @return Builder& Reference to this builder for method chaining
     */
    Builder& withWakeUpCallback(power::WakeUpCallback callback) {
        auto protocol_config = config_.getProtocolConfig();
        if (protocol_config.getProtocolType() ==
            protocols::ProtocolType::kLoraMesh) {
            auto lora_config = protocol_config.getLoRaMeshConfig();
            lora_config.setWakeUpCallback(std::move(callback));
            protocol_config.setLoRaMeshConfig(lora_config);
            config_.setProtocolConfig(protocol_config);
        }
        return *this;
    }

    /**
     * @brief Turn on the authenticated mode with a 16-byte network key
     *
     * Every frame then carries a tag made with the key: 4 bytes, and 8 on a
     * sync beacon, and the content of the frame is encrypted with the key.
     * Install the same key on every node of the network. Any holder of the
     * key can read the frames and make frames that are accepted.
     * On a native build a store must be set with withSecurityStore(). Must
     * follow withLoRaMeshProtocol().
     *
     * @param key Network key
     * @return Builder& Reference to this builder for method chaining
     */
#if LORAMESHER_ENABLE_AUTHENTICATED_MODE
    Builder& withNetworkKey(const security::Key128& key) {
        auto protocol_config = config_.getProtocolConfig();
        if (protocol_config.getProtocolType() ==
            protocols::ProtocolType::kLoraMesh) {
            auto lora_config = protocol_config.getLoRaMeshConfig();
            lora_config.setNetworkKey(key);
            protocol_config.setLoRaMeshConfig(lora_config);
            config_.setProtocolConfig(protocol_config);
        }
        return *this;
    }
#else
    template <typename Key = security::Key128>
    Builder& withNetworkKey(const Key& /*key*/) {
        static_assert(sizeof(Key) == 0,
                      "withNetworkKey() needs a build with "
                      "-DLORAMESHER_ENABLE_AUTHENTICATED_MODE=1");
        return *this;
    }
#endif

    /**
     * @brief Set where the authenticated mode keeps its record across
     * power loss
     *
     * The record holds the terms the node used as manager, a boot number
     * and the count of failed tag checks. On ESP32 the default is
     * non-volatile storage (NVS). Must follow withLoRaMeshProtocol().
     *
     * @param store Store of the 20-byte record
     * @return Builder& Reference to this builder for method chaining
     */
    Builder& withSecurityStore(
        std::shared_ptr<security::ISecurityStore> store) {
        auto protocol_config = config_.getProtocolConfig();
        if (protocol_config.getProtocolType() ==
            protocols::ProtocolType::kLoraMesh) {
            auto lora_config = protocol_config.getLoRaMeshConfig();
            lora_config.setSecurityStore(std::move(store));
            protocol_config.setLoRaMeshConfig(lora_config);
            config_.setProtocolConfig(protocol_config);
        }
        return *this;
    }

    /**
     * @brief Lets a node start when its stored security record cannot be
     * decoded
     *
     * Without this call such a node does not start and Start() returns
     * kSecurityRecordCorrupt. With it the record is replaced by one that
     * has no term left: the node reports kSecurityRecordReplaced, works as
     * a member, and does not take the manager role until the network key
     * changes. Must follow withLoRaMeshProtocol().
     *
     * @param enabled Replace a record that cannot be decoded
     * @return Builder& Reference to this builder for method chaining
     */
    Builder& withSecurityRecordRecovery(bool enabled = true) {
        auto protocol_config = config_.getProtocolConfig();
        if (protocol_config.getProtocolType() ==
            protocols::ProtocolType::kLoraMesh) {
            auto lora_config = protocol_config.getLoRaMeshConfig();
            lora_config.setSecurityRecordRecovery(enabled);
            protocol_config.setLoRaMeshConfig(lora_config);
            config_.setProtocolConfig(protocol_config);
        }
        return *this;
    }

    /**
     * @brief Set the store that keeps the mesh state across resets
     *
     * Use an RtcStateStore to survive deep sleep and an NvsStateStore to
     * survive an OTA reboot or power loss (ESP32). Call
     * LoraMesher::SaveState() before the reset. Must follow
     * withLoRaMeshProtocol().
     *
     * @param store State store
     * @return Builder& Reference to this builder for method chaining
     */
    Builder& withStateStore(std::shared_ptr<storage::IStateStore> store) {
        auto protocol_config = config_.getProtocolConfig();
        if (protocol_config.getProtocolType() ==
            protocols::ProtocolType::kLoraMesh) {
            auto lora_config = protocol_config.getLoRaMeshConfig();
            lora_config.setStateStore(std::move(store));
            protocol_config.setLoRaMeshConfig(lora_config);
            config_.setProtocolConfig(protocol_config);
        }
        return *this;
    }

    /**
     * @brief Let a member deep-sleep through long runs of SLEEP slots
     *
     * Needs a state store that allows a write before every sleep, such as
     * an RtcStateStore set with withStateStore(). Must follow
     * withLoRaMeshProtocol().
     *
     * @param policy Deep-sleep policy (enabled is forced to true)
     * @return Builder& Reference to this builder for method chaining
     */
    Builder& withDeepSleep(power::DeepSleepPolicy policy = {}) {
        auto protocol_config = config_.getProtocolConfig();
        if (protocol_config.getProtocolType() ==
            protocols::ProtocolType::kLoraMesh) {
            auto lora_config = protocol_config.getLoRaMeshConfig();
            policy.enabled = true;
            lora_config.setDeepSleepPolicy(policy);
            protocol_config.setLoRaMeshConfig(lora_config);
            config_.setProtocolConfig(protocol_config);
        }
        return *this;
    }

    /**
     * @brief Put the library's tasks under the platform's task watchdog
     *
     * Off unless this is called. The protocol task, the superframe task and
     * the radio event task then subscribe to the task watchdog (ESP-IDF:
     * esp_task_wdt) and feed it once per pass of their own loop. They
     * unsubscribe while the protocol is paused or stopped, while the radio
     * event task is suspended and while the MCU sleeps. A task that stops
     * looping is reported by the platform, which by default panics and
     * restarts the node.
     *
     * The library does not change the watchdog's timeout. Start() fails
     * when @p platform_timeout_ms is shorter than the configuration needs,
     * and its message names the value to set. GetTaskHealth() reports that
     * value too. Must follow withLoRaMeshProtocol().
     *
     * @param platform_timeout_ms Timeout the application gave the task
     *        watchdog, in milliseconds. 0, the default, takes the value the
     *        SDK was built with (CONFIG_ESP_TASK_WDT_TIMEOUT_S, 5 s in the
     *        Arduino core). That is a compile-time value: pass the real one
     *        when the application changed the timeout at run time with
     *        esp_task_wdt_reconfigure() or esp_task_wdt_init()
     * @return Builder& Reference to this builder for method chaining
     */
    Builder& withTaskWatchdog(uint32_t platform_timeout_ms = 0) {
        auto protocol_config = config_.getProtocolConfig();
        if (protocol_config.getProtocolType() ==
            protocols::ProtocolType::kLoraMesh) {
            auto lora_config = protocol_config.getLoRaMeshConfig();
            TaskWatchdogConfig task_watchdog;
            task_watchdog.enabled = true;
            task_watchdog.platform_timeout_ms = platform_timeout_ms;
            lora_config.setTaskWatchdog(task_watchdog);
            protocol_config.setLoRaMeshConfig(lora_config);
            config_.setProtocolConfig(protocol_config);
        }
        return *this;
    }

    /**
     * @brief Set the limit and window of the duty cycle ledger
     *
     * The ledger reports this node's time on air against the limit, see
     * LoraMesher::GetDutyCycleStatus(). Join frames that do not fit the
     * limit wait, every other frame is sent on schedule. Independent of
     * the protocol's target_duty_cycle, which sizes the superframe: a
     * limit below that target cannot be met.
     *
     * @param limit Share of the window the node may transmit, in (0, 1]
     *        (0.01 is 1 %, the default)
     * @param window_ms Length of the sliding window, 1 s to 24 h (default:
     *        one hour)
     * @return Builder& Reference to this builder for method chaining
     */
    Builder& withDutyCycleLimit(
        float limit, uint32_t window_ms = DutyCycleConfig::kDefaultWindowMs) {
        DutyCycleConfig duty_cycle;
        duty_cycle.limit = limit;
        duty_cycle.window_ms = window_ms;
        config_.setDutyCycleConfig(duty_cycle);
        return *this;
    }

    /**
     * @brief Configure for LoRaMesh protocol
     * 
     * @param config The LoRaMesh protocol configuration
     * @return Builder& Reference to this builder for method chaining
     */
    Builder& withLoRaMeshProtocol(
        const LoRaMeshProtocolConfig& config = LoRaMeshProtocolConfig()) {
        ProtocolConfig protocol_config;
        protocol_config.setLoRaMeshConfig(config);
        config_.setProtocolConfig(protocol_config);
        return *this;
    }

    /**
     * @brief Check the configuration collected so far
     *
     * @return Result Success, or kInvalidParameter with a message that names
     *         each value that is out of range
     */
    [[nodiscard]] Result Validate() const { return config_.Check(); }

    /**
     * @brief Build the LoraMesher instance
     *
     * An invalid configuration gives no instance: the reasons are written to
     * the log as an error and Validate() returns them. The caller must test
     * the pointer before use.
     *
     * @return std::unique_ptr<LoraMesher> The created instance, or nullptr
     *         when the configuration is invalid or memory ran out
     */
    [[nodiscard]] std::unique_ptr<LoraMesher> Build() {
        const Result check = Validate();
        if (!check) {
            LOG_ERROR("%s", check.GetErrorMessage().c_str());
            return nullptr;
        }
        return std::unique_ptr<LoraMesher>(new (std::nothrow)
                                               LoraMesher(config_));
    }

   private:
    Config config_;  ///< The configuration being built
};

}  // namespace loramesher