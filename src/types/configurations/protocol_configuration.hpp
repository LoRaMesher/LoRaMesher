/**
 * @file protocol_configuration.hpp
 * @brief Configuration classes for communication protocols
 */
#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include "security/build_options.hpp"
#include "security/network_key.hpp"
#include "security/security_events.hpp"
#include "security/security_store.hpp"
#include "security/timing_bound.hpp"
#include "types/configurations/radio_configuration.hpp"
#include "types/configurations/slot_config.hpp"
#include "types/configurations/task_watchdog_config.hpp"
#include "types/messages/base_message.hpp"
#include "types/node_capabilities.hpp"
#include "types/power/power_types.hpp"
#include "types/protocols/lora_mesh/subslot_config.hpp"
#include "types/protocols/protocol.hpp"
#include "types/storage/i_state_store.hpp"

namespace loramesher {

/**
 * @brief Common base class for all protocol configurations
 * 
 * This class provides common configuration parameters that apply to all protocol types,
 * while allowing protocol-specific configurations to extend it.
 */
namespace protocols {
class LoRaMeshProtocol;
}  // namespace protocols

class BaseProtocolConfig {
   public:
    /**
     * @brief Constructor with common protocol parameters
     * 
     * @param node_address The node's address in the network (0 means auto-assign)
     */
    explicit BaseProtocolConfig(AddressType node_address = 0)
        : node_address_(node_address) {}

    /**
     * @brief Virtual destructor
     */
    virtual ~BaseProtocolConfig() = default;

    /**
     * @brief Get the node address
     * 
     * @return AddressType The configured node address (0 if auto-assign)
     */
    AddressType getNodeAddress() const { return node_address_; }

    /**
     * @brief Set the node address
     * 
     * @param address The node address to set (0 for auto-assign)
     */
    void setNodeAddress(AddressType address) { node_address_ = address; }

    /**
     * @brief Get the protocol type this configuration applies to
     * 
     * @return protocols::ProtocolType The type of protocol
     */
    virtual protocols::ProtocolType getProtocolType() const = 0;

    /**
     * @brief Check if configuration is valid
     * 
     * @return bool True if configuration is valid
     */
    virtual bool IsValid() const { return true; }

    /**
     * @brief Validate the configuration and return error message if invalid
     * 
     * @return std::string Empty string if valid, otherwise error description
     */
    virtual std::string Validate() const { return ""; }

   protected:
    AddressType node_address_;  ///< The node's address in the network
};

/**
 * @brief Node role for network formation behavior
 *
 * Controls how a node behaves during network discovery and formation.
 *
 * @warning Do not deploy AUTO: losing the Network Manager starts an
 * election that can split the mesh into networks, and separate networks
 * stay separate.
 * Configure one node as NETWORK_MANAGER and the others as NODE_ONLY. AUTO
 * remains the default for compatibility, and Start() logs a warning for it.
 */
enum class NodeRole : uint8_t {
    AUTO = 0,  ///< Create network if discovery times out (default; see warning)
    NETWORK_MANAGER,  ///< Immediately create network (skip discovery wait)
    NODE_ONLY         ///< Never create network, wait indefinitely to join
};

/**
 * @brief How the protocol task transmits a frame
 */
enum class TransmitMode : uint8_t {
    /// Start the transmission and wait in the radio driver until the frame
    /// has left
    kBlocking = 0,
    /// Start the transmission and go on. The interrupt of the radio reports
    /// the end of the frame.
    kInterruptDriven,
    /// Interrupt driven when the radio can do it, blocking when it cannot
    kAuto
};

/**
 * @brief Configuration for the LoRaMesh protocol
 *
 * Contains specific parameters needed for the LoRaMesh routing protocol.
 */
class LoRaMeshProtocolConfig : public BaseProtocolConfig {
   public:
    /// Largest hop count the protocol supports; also bounds the network depth
    /// a sync beacon may announce. The beacon carries the value in 4 bits.
    static constexpr uint8_t kMaxHopsLimit = wire::kMaxPackedHops;

    /// Network depth a node accepts unless configured otherwise: a route, and
    /// a join, more than this many hops from the network manager is refused
    static constexpr uint8_t kDefaultMaxHops = 5;

    /// Smallest max_packet_size: a routing table frame with one entry, the
    /// largest frame a node must be able to send
    static constexpr uint8_t kMinPacketSize = 24;

    /// Bytes the authenticated mode adds to every frame but the sync beacon
    static constexpr uint8_t kAuthenticationTagSize = wire::kFrameTagSize;

    /// Smallest max_packet_size in use in authenticated mode: the sync
    /// beacon with its network time and its 8-byte tag. The protocol raises
    /// a smaller size to this one.
    static constexpr uint8_t kMinAuthenticatedPacketSize = 36;

    /// The protocol is the only reader of the network key
    friend class protocols::LoRaMeshProtocol;

    /**
     * @brief Constructor with LoRaMesh-specific parameters
     * 
     * @param node_address The node's address in the network (0 means auto-assign)
     * @param hello_interval Interval between hello messages in milliseconds
     * @param route_timeout Time after which routes are considered stale in milliseconds
     * @param max_hops Maximum number of hops for message routing
     * @param max_packet_size Maximum packet size for messages
     * @param data_slots Number of data slots in the superframe
     * @param joining_timeout_ms Timeout for joining the network in milliseconds
     * @param max_network_nodes Maximum number of nodes in the network,
     *        the network manager included
     * @param guard_time_ms TX guard time for RX readiness in milliseconds
     * @param wake_up_guard_ms Guard time before slot boundary for MCU wake-up in ms
     * @param max_data_slots Maximum total data slots allocatable in the superframe
     */
    explicit LoRaMeshProtocolConfig(
        AddressType node_address = 0, uint32_t hello_interval = 60000,
        uint32_t route_timeout = 180000, uint8_t max_hops = kDefaultMaxHops,
        uint8_t max_packet_size = 255, uint8_t default_data_slots = 2,
        uint32_t joining_timeout_ms = 30000, uint8_t max_network_nodes = 50,
        uint32_t guard_time_ms = 50, uint32_t wake_up_guard_ms = 20,
        uint8_t max_data_slots = 100)
        : BaseProtocolConfig(node_address),
          hello_interval_(hello_interval),
          route_timeout_(route_timeout),
          max_hops_(max_hops),
          max_packet_size_(max_packet_size),
          joining_timeout_ms_(joining_timeout_ms),
          guard_time_ms_(guard_time_ms),
          wake_up_guard_ms_(wake_up_guard_ms) {
        slot_config_.default_data_slots = default_data_slots;
        slot_config_.max_network_nodes = max_network_nodes;
        slot_config_.max_data_slots = max_data_slots;
    }

    /**
     * @brief Get the protocol type
     * 
     * @return protocols::ProtocolType Always returns kLoraMesh
     */
    protocols::ProtocolType getProtocolType() const override {
        return protocols::ProtocolType::kLoraMesh;
    }

    /**
     * @brief Get the hello message interval
     * 
     * @return uint32_t Interval in milliseconds
     */
    uint32_t getHelloInterval() const { return hello_interval_; }

    /**
     * @brief Set the hello message interval
     * 
     * @param interval Interval in milliseconds
     */
    void setHelloInterval(uint32_t interval) { hello_interval_ = interval; }

    /**
     * @brief Get the route timeout
     *
     * A route that was not refreshed for this long is marked inactive, and
     * its node is removed two minutes later. The network service raises the
     * value in use to three routing broadcast rotations when those last
     * longer.
     *
     * @return uint32_t Timeout in milliseconds
     */
    uint32_t getRouteTimeout() const { return route_timeout_; }

    /**
     * @brief Set the route timeout
     * 
     * @param timeout Timeout in milliseconds
     */
    void setRouteTimeout(uint32_t timeout) { route_timeout_ = timeout; }

    /**
     * @brief Get the maximum number of hops
     * 
     * @return uint8_t Maximum hop count
     */
    uint8_t getMaxHops() const { return max_hops_; }

    /**
     * @brief Set the maximum number of hops
     * 
     * @param hops Maximum hop count
     */
    void setMaxHops(uint8_t hops) { max_hops_ = hops; }

    /**
     * @brief Get the maximum packet size
     *
     * @return uint8_t Maximum packet size
     */
    uint8_t getMaxPacketSize() const { return max_packet_size_; }

    /**
     * @brief Set the maximum packet size
     *
     * Marks the value as explicitly user-set, so LoRaMeshProtocol::Configure()
     * warns when it exceeds the SF-safe cap that ApplySfDerivedDefaults()
     * clamps it to.
     *
     * @param size Maximum packet size
     */
    void setMaxPacketSize(uint8_t size) {
        max_packet_size_ = size;
        max_packet_size_user_set_ = true;
    }

    /**
     * @brief Whether max_packet_size was explicitly set by the user
     *
     * Returns true only when setMaxPacketSize() has been called. Values
     * provided via the constructor are treated as defaults.
     */
    bool IsMaxPacketSizeUserSet() const { return max_packet_size_user_set_; }

    /**
     * @brief Apply SF-derived defaults to the configuration
     *
     * Treats max_packet_size as an upper bound that is itself capped by the
     * physical SF-safe limit: the effective value becomes
     * min(max_packet_size, RadioConfig::GetMaxPacketSizeForSf(sf, bw_khz)).
     * A user request below the cap is respected; a request above it (or the
     * 255 default) is reduced to the cap so it can never drive an impossible
     * slot duration. Returns the SF-safe cap so the caller can warn when a
     * user-set value exceeded it.
     *
     * @param sf Active spreading factor
     * @param bw_khz Active bandwidth in kHz
     * @return uint8_t The SF-safe cap for the given (sf, bw). Useful to
     *         compare against getMaxPacketSize() and emit a warning.
     */
    uint8_t ApplySfDerivedDefaults(uint8_t sf, float bw_khz) {
        uint8_t sf_safe = RadioConfig::GetMaxPacketSizeForSf(sf, bw_khz);
        max_packet_size_ = std::min(max_packet_size_, sf_safe);
        return sf_safe;
    }

    /**
     * @brief Get the default number of data slots in the superframe
     * 
     * @return uint8_t Number of data slots
     */
    uint8_t getDefaultDataSlots() const {
        return slot_config_.default_data_slots;
    }

    /**
     * @brief Sets the default number of slots to request when joining
     * 
     * @param num_slots Number of slots to request
     */
    void setDefaultDataSlots(uint8_t num_slots) {
        slot_config_.default_data_slots = num_slots;
    }

    /**
     * @brief Gets the joining timeout in milliseconds
     * 
     * @return uint32_t Timeout in milliseconds
     */
    uint32_t getJoiningTimeout() const { return joining_timeout_ms_; }

    /**
     * @brief Sets the joining timeout in milliseconds
     * 
     * @param timeout_ms Timeout in milliseconds
     */
    void setJoiningTimeout(uint32_t timeout_ms) {
        joining_timeout_ms_ = timeout_ms;
    }

    /**
     * @brief Get the maximum number of nodes in the network
     * 
     * @return uint8_t Maximum number of nodes, the network manager included
     */
    uint8_t getMaxNetworkNodes() const {
        return slot_config_.max_network_nodes;
    }

    /**
     * @brief Set the maximum number of nodes in the network
     *
     * The network manager counts as one node, so it admits up to
     * max_nodes - 1 members. A join request beyond that is rejected.
     *
     * @param max_nodes Maximum number of nodes, the network manager included
     */
    void setMaxNetworkNodes(uint8_t max_nodes) {
        slot_config_.max_network_nodes = max_nodes;
    }

    /**
     * @brief Get the maximum total data slots allocatable in the superframe
     *
     * @return uint8_t Maximum total data slots
     */
    uint8_t getMaxDataSlots() const { return slot_config_.max_data_slots; }

    /**
     * @brief Set the maximum total data slots allocatable in the superframe
     *
     * @param max_slots Maximum total data slots
     */
    void setMaxDataSlots(uint8_t max_slots) {
        slot_config_.max_data_slots = max_slots;
    }

    /**
     * @brief Get every parameter that shapes the superframe
     *
     * @return const SlotConfig& Layout parameters of the superframe
     */
    const SlotConfig& getSlotConfig() const { return slot_config_; }

    /**
     * @brief Set every parameter that shapes the superframe at once
     *
     * All nodes of a network must use the same values. Values outside their
     * range are clamped.
     *
     * @param slot_config Layout parameters of the superframe
     */
    void setSlotConfig(const SlotConfig& slot_config) {
        slot_config_ = slot_config.Sanitized();
    }

    /**
     * @brief Get the order of the data band
     *
     * @return DataBandOrder Order in which data slots are handed out
     */
    DataBandOrder getDataBandOrder() const {
        return slot_config_.data_band_order;
    }

    /**
     * @brief Set the order of the data band
     *
     * All nodes of a network must use the same order: two nodes with
     * different orders transmit in the same data slot.
     *
     * @param order Order in which data slots are handed out
     */
    void setDataBandOrder(DataBandOrder order) {
        slot_config_.data_band_order = order;
    }

    /**
     * @brief Get the TX guard time for RX readiness
     * 
     * @return uint32_t Guard time in milliseconds
     */
    uint32_t getGuardTime() const { return guard_time_ms_; }

    /**
     * @brief Set the TX guard time for RX readiness
     *
     * @param guard_time_ms Guard time in milliseconds
     */
    void setGuardTime(uint32_t guard_time_ms) {
        guard_time_ms_ = guard_time_ms;
        sync_beacon_subslot_config_.guard_time_ms = guard_time_ms;
        discovery_subslot_config_.guard_time_ms = guard_time_ms;
    }

    /**
     * @brief Whether the node listens only around the transmit starts of a
     *        slot
     *
     * @return bool True (the default) if listening slots use listen windows
     */
    bool getShortListenWindow() const { return short_listen_window_; }

    /**
     * @brief Listen only around the transmit starts of a slot, or to whole
     *        slots
     *
     * With listen windows the radio sleeps for the rest of a slot in which
     * no frame started, and a sender that is too late for the window keeps
     * its frame for a later slot. Use the same setting on all nodes of a
     * network. A radio that cannot report an arriving frame listens to
     * whole slots whatever this setting is.
     *
     * @param enabled False to listen to whole slots
     */
    void setShortListenWindow(bool enabled) { short_listen_window_ = enabled; }

    /**
     * @brief Get the wake-up guard time subtracted from sleep duration
     *
     * @return uint32_t Wake-up guard time in milliseconds
     */
    uint32_t getWakeUpGuardTime() const { return wake_up_guard_ms_; }

    /**
     * @brief Set the wake-up guard time subtracted from sleep duration
     *
     * @param wake_up_guard_ms Wake-up guard time in milliseconds
     */
    void setWakeUpGuardTime(uint32_t wake_up_guard_ms) {
        wake_up_guard_ms_ = wake_up_guard_ms;
    }

    /** @brief Get the target TX duty cycle (0.0–1.0, default 0.01 = 1%) */
    float getTargetDutyCycle() const { return slot_config_.target_duty_cycle; }

    /** @brief Set the target TX duty cycle (0.001–1.0) */
    void setTargetDutyCycle(float duty_cycle) {
        slot_config_.target_duty_cycle = std::clamp(duty_cycle, 0.001f, 1.0f);
    }

    /** @brief Get the minimum sleep fraction (0.0–1.0, default 0.30 = 30%) */
    float getMinSleepFraction() const {
        return slot_config_.min_sleep_fraction;
    }

    /** @brief Set the minimum sleep fraction (0.0–0.9) */
    void setMinSleepFraction(float fraction) {
        slot_config_.min_sleep_fraction = std::clamp(fraction, 0.0f, 0.9f);
    }

    /**
     * @brief Whether RTENTRY log lines include capability/data-slot fields.
     *
     * Off by default. When enabled, RTENTRY DEBUG lines carry
     * `cap=0x.. slots=..` so external tools (e.g. the network planner) can
     * reconstruct gateway roles and per-node data-slot allocations from a log.
     */
    bool getLogRoutingCapabilities() const { return log_routing_capabilities_; }

    /** @brief Enable/disable RTENTRY capability/data-slot logging. */
    void setLogRoutingCapabilities(bool enable) {
        log_routing_capabilities_ = enable;
    }

    /**
     * @brief Whether the node takes its messages from a fixed pool
     *
     * @return bool True if the message pool is used
     */
    bool getMessagePoolEnabled() const { return message_pool_enabled_; }

    /**
     * @brief Take messages and radio events from a pool allocated at start
     *
     * On by default: the node allocates the storage for every received,
     * queued and forwarded frame once, when it starts, and a frame that
     * finds no free block is dropped and counted, see
     * LoRaMeshProtocol::GetMessagePoolStats(). With false every frame is
     * allocated from the heap and freed, as before the pool existed. The
     * heap path is kept for one release and is planned to be removed. Read
     * when the protocol starts for the first time.
     *
     * @param enable True to use the message pool, false for the heap
     */
    void setMessagePoolEnabled(bool enable) { message_pool_enabled_ = enable; }

    /**
     * @brief Number of messages the message pool holds
     *
     * @return uint16_t Configured number of blocks, 0 when the protocol
     *         derives it from the queue sizes
     */
    uint16_t getMessagePoolBlocks() const { return message_pool_blocks_; }

    /**
     * @brief Set the number of messages the message pool holds
     *
     * With 0, the default, the pool holds as many messages as the receive
     * queue and the transmit queues can hold together, so it cannot run
     * out. A smaller pool uses less memory and may drop frames under load.
     *
     * @param blocks Number of message blocks, 0 to derive it
     */
    void setMessagePoolBlocks(uint16_t blocks) {
        message_pool_blocks_ = blocks;
    }

    /**
     * @brief How the protocol task transmits
     *
     * @return TransmitMode kAuto by default, kBlocking or kInterruptDriven
     *         when forced
     */
    TransmitMode getTransmitMode() const { return transmit_mode_; }

    /**
     * @brief Force the transmit to be interrupt driven, or to block
     *
     * True: the protocol task starts a transmission and goes on, and the
     * interrupt of the radio reports the end of the frame as a radio event.
     * A transmission whose interrupt does not come is ended by a timeout.
     * The frame starts one guard time after the slot start, measured from
     * the slot start. A radio that cannot do it fails every transmission.
     *
     * False: the protocol task starts a transmission and waits in the radio
     * driver until the frame has left.
     *
     * The bytes on the air are the same in both modes. See
     * setTransmitModeAuto() for the choice by the radio.
     *
     * @param enable True for the interrupt-driven transmit, false for the
     *        blocking one
     */
    void setInterruptDrivenTransmit(bool enable) {
        transmit_mode_ =
            enable ? TransmitMode::kInterruptDriven : TransmitMode::kBlocking;
    }

    /**
     * @brief Let the radio decide how the protocol task transmits
     *
     * The default. Interrupt driven when the radio reports that it can end a
     * transmission by interrupt (a radio module with its interrupt line
     * connected), blocking when it cannot. The choice is made when the
     * protocol starts, see LoRaMeshProtocol::IsTransmitInterruptDriven().
     */
    void setTransmitModeAuto() { transmit_mode_ = TransmitMode::kAuto; }

    /**
     * @brief Whether the node writes the routing log lines
     *
     * On by default. The lines are RT_TX and RT_RX (every routing frame
     * sent and received, with its entries), RT_TABLE (the routing table, on
     * a change and on an interval) and NM_COUNTS (a change of the counts a
     * manager announces). They are INFO lines, described in
     * docs/ROUTING_LOG.md, and are compiled in when LORAMESHER_LOG_ROUTING
     * is 1.
     */
    bool getRoutingLog() const { return routing_log_; }

    /** @brief Enable/disable the routing log lines. */
    void setRoutingLog(bool enable) { routing_log_ = enable; }

    /** @brief Longest time between two RT_TABLE dumps, in ms. */
    uint32_t getRoutingLogTableIntervalMs() const {
        return routing_log_table_interval_ms_;
    }

    /**
     * @brief Set the longest time between two RT_TABLE dumps
     *
     * @param interval_ms Interval in ms, 0 to dump on changes only
     */
    void setRoutingLogTableIntervalMs(uint32_t interval_ms) {
        routing_log_table_interval_ms_ = interval_ms;
    }

    /** @brief Get the churn margin (absolute extra slots, default 2) */
    uint8_t getChurnMarginSlots() const {
        return slot_config_.churn_margin_slots;
    }

    /** @brief Set the churn margin (absolute extra slots, clamped to 0–32) */
    void setChurnMarginSlots(uint8_t slots) {
        slot_config_.churn_margin_slots =
            std::min(slots, SlotConfig::kMaxChurnMarginSlots);
    }

    /** @brief Get EWMA alpha for link quality (0.0–1.0, default 0.30) */
    float getLinkQualityEwmaAlpha() const { return link_quality_ewma_alpha_; }

    /** @brief Set EWMA alpha for link quality (0.05–0.95) */
    void setLinkQualityEwmaAlpha(float alpha) {
        link_quality_ewma_alpha_ = std::clamp(alpha, 0.05f, 0.95f);
    }

    /** @brief Get consecutive misses for hard inactivation (default 10) */
    uint8_t getConsecutiveMissedForInactivation() const {
        return consecutive_missed_for_inactivation_;
    }

    /** @brief Set consecutive misses for inactivation (4–30) */
    void setConsecutiveMissedForInactivation(uint8_t n) {
        consecutive_missed_for_inactivation_ =
            std::clamp(n, static_cast<uint8_t>(4), static_cast<uint8_t>(30));
    }

    /** @brief Get consecutive receptions for re-activation (default 2) */
    uint8_t getMinConsecutiveForReactivation() const {
        return min_consecutive_for_reactivation_;
    }

    /** @brief Set consecutive receptions for re-activation (1–10) */
    void setMinConsecutiveForReactivation(uint8_t n) {
        min_consecutive_for_reactivation_ =
            std::clamp(n, static_cast<uint8_t>(1), static_cast<uint8_t>(10));
    }

    /**
     * @brief Get the node role for network formation
     *
     * @return NodeRole The configured node role
     */
    NodeRole getNodeRole() const { return node_role_; }

    /**
     * @brief Set the node role for network formation
     *
     * Use NETWORK_MANAGER on exactly one node and NODE_ONLY on the others.
     * AUTO can split the mesh into networks that stay separate (see NodeRole).
     *
     * @param role Node role (AUTO, NETWORK_MANAGER, or NODE_ONLY)
     */
    void setNodeRole(NodeRole role) { node_role_ = role; }

    /**
     * @brief Get the prepare sleep callback
     *
     * @return power::PrepareSleepCallback The callback invoked before sleep
     */
    power::PrepareSleepCallback getPrepareSleepCallback() const {
        return prepare_sleep_callback_;
    }

    /**
     * @brief Get the wake up callback
     *
     * @return power::WakeUpCallback The callback invoked after wake up
     */
    power::WakeUpCallback getWakeUpCallback() const {
        return wake_up_callback_;
    }

    /**
     * @brief Get the node capabilities bitmap
     *
     * @return uint8_t Node capabilities flags
     */
    uint8_t getNodeCapabilities() const { return node_capabilities_; }

    /**
     * @brief Set the prepare sleep callback
     *
     * @param callback Callback to invoke before device enters sleep
     */
    void setPrepareSleepCallback(power::PrepareSleepCallback callback) {
        prepare_sleep_callback_ = std::move(callback);
    }

    /**
     * @brief Set the wake up callback
     *
     * @param callback Callback to invoke when device wakes from sleep
     */
    void setWakeUpCallback(power::WakeUpCallback callback) {
        wake_up_callback_ = std::move(callback);
    }

    /**
     * @brief Set the node capabilities bitmap
     *
     * NodeCapabilities::BULK_TRANSFER is reserved for a later release
     * and is cleared here: a node of this release never announces it.
     *
     * @param capabilities Node capabilities flags
     */
    void setNodeCapabilities(uint8_t capabilities) {
        node_capabilities_ = static_cast<uint8_t>(
            capabilities & ~NodeCapabilities::BULK_TRANSFER);
    }

    /**
     * @brief Set the store that keeps protocol state across resets
     *
     * With a store, SaveState() writes a snapshot before a planned reset (OTA
     * reboot, deep sleep) and Start() restores it once, so the node resumes in
     * the same network instead of forming or joining a new one.
     *
     * @param store State store, or nullptr to disable warm restarts
     */
    void setStateStore(std::shared_ptr<storage::IStateStore> store) {
        state_store_ = std::move(store);
    }

    /**
     * @brief Get the store that keeps protocol state across resets
     *
     * @return The state store, or nullptr when warm restarts are disabled
     */
    std::shared_ptr<storage::IStateStore> getStateStore() const {
        return state_store_;
    }

    /**
     * @brief Set when a member deep-sleeps through a run of SLEEP slots
     *
     * Deep sleep needs a state store that allows a write before every sleep
     * (RtcStateStore on ESP32); without one the node only light-sleeps.
     *
     * @param policy Deep-sleep policy
     */
    void setDeepSleepPolicy(const power::DeepSleepPolicy& policy) {
        deep_sleep_policy_ = policy;
    }

    /**
     * @brief Get the deep-sleep policy
     */
    const power::DeepSleepPolicy& getDeepSleepPolicy() const {
        return deep_sleep_policy_;
    }

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE
    /**
     * @brief Installs the 16-byte network key and turns the authenticated
     * mode on
     *
     * A node with a key runs in authenticated mode: every frame carries a
     * tag made with the key (4 bytes, 8 on a sync beacon), and payloads stay
     * readable. The same
     * key goes on every node of the network, out of band. There is no
     * default key. The function exists only in a build with
     * LORAMESHER_ENABLE_AUTHENTICATED_MODE=1.
     */
    void setNetworkKey(const security::Key128& key) {
        network_key_.Set(key);
        authenticated_ = true;
    }
#else
    /// A build without the authenticated mode takes no network key
    template <typename Key = security::Key128>
    void setNetworkKey(const Key& /*key*/) {
        static_assert(sizeof(Key) == 0,
                      "setNetworkKey() needs a build with "
                      "-DLORAMESHER_ENABLE_AUTHENTICATED_MODE=1");
    }
#endif

    /**
     * @brief Whether a network key was installed and not yet consumed
     */
    bool hasNetworkKey() const { return network_key_.Has(); }

    /**
     * @brief Erases the bytes of the network key from this configuration
     * object
     *
     * The configuration stays one of a node in authenticated mode. A
     * protocol built from it without the key does not start: a node that
     * was given a key never runs without the mode.
     */
    void clearNetworkKey() { network_key_.Clear(); }

    /**
     * @brief Frame protection of the node: kAuthenticated once a network
     * key was installed, kDisabled otherwise
     */
    security::SecurityMode getSecurityMode() const {
        return authenticated_ ? security::SecurityMode::kAuthenticated
                              : security::SecurityMode::kDisabled;
    }

    /**
     * @brief Sets where the authenticated mode keeps its record across
     * power loss (terms, boot number, count of failed checks)
     *
     * On ESP32 the protocol uses non-volatile storage (NVS) when no store
     * is set. A native build must set one.
     */
    void setSecurityStore(std::shared_ptr<security::ISecurityStore> store) {
        security_store_ = std::move(store);
    }

    /**
     * @brief Store of the authenticated mode, nullptr when none was set
     */
    std::shared_ptr<security::ISecurityStore> getSecurityStore() const {
        return security_store_;
    }

    /**
     * @brief Chooses what a node does with a stored security record that
     * cannot be decoded
     *
     * Off (default): the node does not start and reports
     * kSecurityRecordCorrupt. On: the record is replaced by one that has no
     * term left, the node reports kSecurityRecordReplaced, works as a member
     * and does not take the manager role under this network key.
     */
    void setSecurityRecordRecovery(bool enabled) {
        security_record_recovery_ = enabled;
    }

    /**
     * @brief Whether a security record that cannot be decoded is replaced
     */
    bool getSecurityRecordRecovery() const { return security_record_recovery_; }

    /**
     * @brief Set whether the library tasks subscribe to the platform's task
     * watchdog
     *
     * @param task_watchdog Switch and the timeout the watchdog runs with
     */
    void setTaskWatchdog(const TaskWatchdogConfig& task_watchdog) {
        task_watchdog_ = task_watchdog;
    }

    /**
     * @brief Get the task watchdog configuration
     */
    const TaskWatchdogConfig& getTaskWatchdog() const { return task_watchdog_; }

    /**
     * @brief Get the subslot config for sync beacon slots
     *
     * @return const SubslotConfig& Sync beacon subslot configuration
     */
    const types::protocols::lora_mesh::SubslotConfig&
    getSyncBeaconSubslotConfig() const {
        return sync_beacon_subslot_config_;
    }

    /**
     * @brief Set the subslot config for sync beacon slots
     *
     * @param config Subslot configuration
     */
    void setSyncBeaconSubslotConfig(
        const types::protocols::lora_mesh::SubslotConfig& config) {
        sync_beacon_subslot_config_ = config;
    }

    /**
     * @brief Get the subslot config for discovery slots
     *
     * @return const SubslotConfig& Discovery subslot configuration
     */
    const types::protocols::lora_mesh::SubslotConfig&
    getDiscoverySubslotConfig() const {
        return discovery_subslot_config_;
    }

    /**
     * @brief Set the subslot config for discovery slots
     *
     * @param config Subslot configuration
     */
    void setDiscoverySubslotConfig(
        const types::protocols::lora_mesh::SubslotConfig& config) {
        discovery_subslot_config_ = config;
    }

    /**
     * @brief Check if configuration is valid
     * 
     * @return bool True if configuration is valid
     */
    bool IsValid() const override { return Validate().empty(); }

    /**
     * @brief Validate the configuration and return error message if invalid
     * 
     * @return std::string Empty string if valid, otherwise error description
     */
    std::string Validate() const override {
        // Group addresses and broadcast are destinations, never node identities.
        if (node_address_ != 0 && !IsUnicastAddress(node_address_)) {
            return "Node address must be unicast (0x0001-0x7FFF) or 0 for "
                   "auto-assignment";
        }
        if (hello_interval_ < 5000) {
            return "Hello interval too short (minimum 5s)";
        }
        if (hello_interval_ > 3600000) {
            return "Hello interval too long (maximum 1h)";
        }
        if (route_timeout_ <= hello_interval_) {
            return "Route timeout must be greater than hello interval";
        }
        if (max_hops_ == 0) {
            return "Max hops must be at least 1";
        }
        if (max_hops_ > kMaxHopsLimit) {
            return "Max hops too large (maximum 15)";
        }
        if (guard_time_ms_ < 10) {
            return "Guard time too short (minimum 10ms)";
        }
        if (guard_time_ms_ > 500) {
            return "Guard time too long (maximum 500ms)";
        }
        if (wake_up_guard_ms_ > 500) {
            return "Wake-up guard time too long (maximum 500ms)";
        }
        if (max_packet_size_ < kMinPacketSize) {
            return "Max packet size too small (minimum 24 bytes)";
        }
        const std::string slot_error = ValidateSlotParameters();
        if (!slot_error.empty()) {
            return slot_error;
        }
        const std::string sleep_error = ValidateDeepSleepPolicy();
        if (!sleep_error.empty()) {
            return sleep_error;
        }
        if (authenticated_ && guard_time_ms_ < security::kMinGuardTimeMs) {
            return "Authenticated mode needs a guard time of at least " +
                   std::to_string(security::kMinGuardTimeMs) +
                   " ms: the first beacon after a join looks late by about "
                   "twice the latency of a frame between the task and the "
                   "radio, and with a shorter guard time the node would "
                   "refuse it and join again";
        }
        return authenticated_ ? ValidateSleepClockForAuthenticatedMode() : "";
    }

    /**
     * @brief Largest sleep clock error the authenticated mode accepts for a
     * node that sleeps, parts per million
     *
     * The timing budget of the mode lasts 500,000 / ppm slot times, with
     * the error counted against the manager's crystal (20 ppm more than
     * the sleep clock). A clock that uses it up in fewer than 16 of the
     * largest superframes would make the node join again all the time.
     */
    uint32_t MaxSleepClockPpmForAuthenticatedMode() const {
        const uint32_t superframe_limit = std::min<uint32_t>(
            slot_config_.max_superframe_slots, kMaxSuperframeSlots);
        const uint32_t against_manager =
            500000u / (security::kMinSuperframesPerRenewal *
                       std::max<uint32_t>(superframe_limit, 1));
        // The manager's crystal takes its share
        const uint32_t manager_share = security::kAwakeClockTolerancePpm / 2;
        return against_manager > manager_share ? against_manager - manager_share
                                               : 0;
    }

   private:
    std::string ValidateSleepClockForAuthenticatedMode() const {
        // A node sleeps when it deep-sleeps by policy or when the
        // application lets it light-sleep
        if (!deep_sleep_policy_.enabled && !prepare_sleep_callback_) {
            return "";
        }
        const uint32_t superframe_limit = std::min<uint32_t>(
            slot_config_.max_superframe_slots, kMaxSuperframeSlots);
        // The accounting uses the calibrated figure once the clock is
        // calibrated and the other one before
        const uint32_t sleep_ppm =
            std::max(deep_sleep_policy_.clock_drift_ppm,
                     deep_sleep_policy_.calibrated_drift_ppm);
        if (security::SuperframesPerRenewal(
                security::SleepClockErrorPpm(sleep_ppm), superframe_limit) >=
            security::kMinSuperframesPerRenewal) {
            return "";
        }
        return "Authenticated mode and sleep need a sleep clock of at most " +
               std::to_string(MaxSleepClockPpmForAuthenticatedMode()) +
               " ppm (clock_drift_ppm and calibrated_drift_ppm of the deep "
               "sleep policy): with a larger error the node would "
               "join again every few superframes to prove its timing";
    }

    std::string ValidateSlotParameters() const {
        const uint32_t nodes = getMaxNetworkNodes();
        const uint32_t node_data_slots = getDefaultDataSlots();
        const uint32_t max_data_slots = getMaxDataSlots();
        if (node_data_slots == 0) {
            return "Default data slots must be at least 1";
        }
        if (nodes < 2) {
            return "Max network nodes must be at least 2";
        }
        if (max_data_slots < node_data_slots) {
            return "Max data slots must hold the data slots of one node";
        }
        // A full network at the hop limit: one sync beacon slot and the
        // discovery slots of each hop layer, one control slot per node and
        // the data band
        const uint32_t hop_layers = static_cast<uint32_t>(max_hops_) + 1;
        const uint32_t active_slots =
            (1 + slot_config_.discovery_slots_per_hop) * hop_layers + nodes +
            std::min(nodes * node_data_slots, max_data_slots);
        const uint32_t superframe_limit = std::min<uint32_t>(
            slot_config_.max_superframe_slots, kMaxSuperframeSlots);
        if (active_slots > superframe_limit) {
            return "Slot parameters need more slots than the largest "
                   "superframe";
        }
        return "";
    }

    std::string ValidateDeepSleepPolicy() const {
        if (!deep_sleep_policy_.enabled) {
            return "";
        }
        if (node_role_ == NodeRole::NETWORK_MANAGER) {
            return "A network manager never deep-sleeps";
        }
        if (deep_sleep_policy_.min_sleep_ms < 1000) {
            return "Deep sleep minimum too short (minimum 1s)";
        }
        if (deep_sleep_policy_.boot_time_ms > 60000) {
            return "Deep sleep boot time too long (maximum 60s)";
        }
        if (deep_sleep_policy_.clock_drift_ppm > 100000 ||
            deep_sleep_policy_.calibrated_drift_ppm > 100000) {
            return "Deep sleep clock drift too large (maximum 100000 ppm)";
        }
        return "";
    }

    uint32_t hello_interval_ =
        60000;  ///< Interval between hello messages in ms
    uint32_t route_timeout_ =
        180000;  ///< Time after which routes are considered stale
    uint8_t max_hops_ =
        kDefaultMaxHops;             ///< Maximum number of hops for routing
    uint8_t max_packet_size_ = 255;  ///< Maximum packet size
    bool max_packet_size_user_set_ =
        false;  ///< True when setMaxPacketSize() was called
    uint32_t joining_timeout_ms_ =
        hello_interval_ * 3;       ///< Joining timeout in ms
    SlotConfig slot_config_;       ///< Layout parameters of the superframe
    uint32_t guard_time_ms_ = 50;  ///< TX guard time for RX readiness in ms
    uint32_t wake_up_guard_ms_ =
        20;  ///< Guard time before slot boundary for MCU wake-up
    /// Listening slots use listen windows around the transmit starts
    bool short_listen_window_ = true;
    /// When true, RTENTRY log lines include capability/data-slot fields.
    bool log_routing_capabilities_ = false;
    /// Messages and radio events come from a pool allocated at start
    bool message_pool_enabled_ = true;
    /// Message blocks of the pool, 0 to derive the number
    uint16_t message_pool_blocks_ = 0;
    /// How the protocol task transmits
    TransmitMode transmit_mode_ = TransmitMode::kAuto;
    /// When true, the RT_TX, RT_RX, RT_TABLE and NM_COUNTS lines are written.
    bool routing_log_ = true;
    /// Longest time between two RT_TABLE dumps, 0 for changes only.
    uint32_t routing_log_table_interval_ms_ = 300000;
    float link_quality_ewma_alpha_ =
        0.30f;  ///< EWMA smoothing factor for link quality
    uint8_t consecutive_missed_for_inactivation_ =
        10;  ///< Consecutive misses before hard inactivation
    uint8_t min_consecutive_for_reactivation_ =
        2;  ///< Consecutive receptions to re-activate
    NodeRole node_role_ = NodeRole::AUTO;  ///< Node role for network formation
    power::PrepareSleepCallback prepare_sleep_callback_ = nullptr;
    power::WakeUpCallback wake_up_callback_ = nullptr;
    uint8_t node_capabilities_ = 0;  ///< Node capabilities bitmap
    /// Keeps protocol state across resets (nullptr = cold start every boot)
    std::shared_ptr<storage::IStateStore> state_store_;
    /// When a member deep-sleeps (disabled by default)
    power::DeepSleepPolicy deep_sleep_policy_;
    /// Network key until the protocol consumes it
    security::NetworkKeySlot network_key_;
    /// A network key was installed: the node runs in authenticated mode
    bool authenticated_ = false;
    /// Non-volatile record of the authenticated mode
    std::shared_ptr<security::ISecurityStore> security_store_;
    /// Replace a security record that cannot be decoded
    bool security_record_recovery_ = false;
    /// Supervision of the library tasks by the task watchdog (off by default)
    TaskWatchdogConfig task_watchdog_;

    /// Subslot config for sync beacon TX slots (ADDRESS_HASH by default).
    /// A deterministic per-superframe hash of the address reshuffles same-hop
    /// forwarders each superframe, so two forwarders whose addresses are
    /// congruent modulo the subslot count do not collide every superframe.
    types::protocols::lora_mesh::SubslotConfig sync_beacon_subslot_config_{
        5, guard_time_ms_,
        types::protocols::lora_mesh::SubslotAssignment::ADDRESS_HASH};

    /// Subslot config for discovery RX/TX slots (RANDOM for Slotted ALOHA)
    types::protocols::lora_mesh::SubslotConfig discovery_subslot_config_{
        5, guard_time_ms_,
        types::protocols::lora_mesh::SubslotAssignment::RANDOM};
};

/**
 * @brief Main protocol configuration class
 * 
 * This class serves as a container for the active protocol configuration
 * and provides methods to access and modify it.
 */
class ProtocolConfig {
   public:
    /**
     * @brief Default constructor with the LoRaMesh protocol and its default
     * configuration
     */
    ProtocolConfig()
        : protocol_type_(protocols::ProtocolType::kLoraMesh),
          config_(std::make_unique<LoRaMeshProtocolConfig>()) {}

    /**
     * @brief Copy constructor
     * 
     * Creates a deep copy of the protocol configuration
     * 
     * @param other The ProtocolConfig to copy from
     */
    ProtocolConfig(const ProtocolConfig& other)
        : protocol_type_(other.protocol_type_) {
        // Deep copy the configuration based on protocol type
        if (other.config_) {
            if (protocol_type_ == protocols::ProtocolType::kLoraMesh) {
                const auto& lora_mesh_config =
                    static_cast<const LoRaMeshProtocolConfig&>(*other.config_);
                config_ =
                    std::make_unique<LoRaMeshProtocolConfig>(lora_mesh_config);
            } else {
                // Default LoRaMesh configuration for any other type
                config_ = std::make_unique<LoRaMeshProtocolConfig>();
            }
        }
    }

    /**
     * @brief Copy assignment operator
     * 
     * Performs a deep copy of the protocol configuration
     * 
     * @param other The ProtocolConfig to copy from
     * @return Reference to this object after assignment
     */
    ProtocolConfig& operator=(const ProtocolConfig& other) {
        if (this != &other) {
            protocol_type_ = other.protocol_type_;

            // Deep copy the configuration based on protocol type
            if (other.config_) {
                if (protocol_type_ == protocols::ProtocolType::kLoraMesh) {
                    const auto& lora_mesh_config =
                        static_cast<const LoRaMeshProtocolConfig&>(
                            *other.config_);
                    config_ = std::make_unique<LoRaMeshProtocolConfig>(
                        lora_mesh_config);
                } else {
                    // Default LoRaMesh configuration for any other type
                    config_ = std::make_unique<LoRaMeshProtocolConfig>();
                }
            } else {
                config_.reset();
            }
        }
        return *this;
    }

    /**
     * @brief Move constructor
     * 
     * @param other The ProtocolConfig to move from
     */
    ProtocolConfig(ProtocolConfig&& other) noexcept
        : protocol_type_(other.protocol_type_),
          config_(std::move(other.config_)) {}

    /**
     * @brief Move assignment operator
     * 
     * @param other The ProtocolConfig to move from
     * @return Reference to this object after assignment
     */
    ProtocolConfig& operator=(ProtocolConfig&& other) noexcept {
        if (this != &other) {
            protocol_type_ = other.protocol_type_;
            config_ = std::move(other.config_);
        }
        return *this;
    }

    /**
     * @brief Constructor with a specific protocol configuration
     * 
     * @param config Unique pointer to a protocol configuration
     */
    explicit ProtocolConfig(std::unique_ptr<BaseProtocolConfig> config)
        : protocol_type_(config->getProtocolType()),
          config_(std::move(config)) {}

    /**
     * @brief Get the active protocol type
     * 
     * @return protocols::ProtocolType The active protocol type
     */
    protocols::ProtocolType getProtocolType() const { return protocol_type_; }

    /**
     * @brief Set the LoRaMesh protocol configuration
     * 
     * @param config The LoRaMesh protocol configuration
     */
    void setLoRaMeshConfig(const LoRaMeshProtocolConfig& config) {
        protocol_type_ = protocols::ProtocolType::kLoraMesh;
        config_ = std::make_unique<LoRaMeshProtocolConfig>(config);
    }

    /**
     * @brief Get the active protocol configuration as LoRaMesh config, when
     *        it is one
     *
     * @return const LoRaMeshProtocolConfig* The LoRaMesh config, or nullptr
     *         when the active configuration is of another protocol
     */
    const LoRaMeshProtocolConfig* tryGetLoRaMeshConfig() const {
        if (protocol_type_ != protocols::ProtocolType::kLoraMesh) {
            return nullptr;
        }
        return static_cast<const LoRaMeshProtocolConfig*>(config_.get());
    }

    /**
     * @brief Get the active protocol configuration as LoRaMesh config
     *
     * When the active configuration is of another protocol the reference is
     * to a default LoRaMesh configuration. tryGetLoRaMeshConfig() tells the
     * two cases apart.
     *
     * @return const LoRaMeshProtocolConfig& Reference to the LoRaMesh config
     */
    const LoRaMeshProtocolConfig& getLoRaMeshConfig() const {
        if (const LoRaMeshProtocolConfig* config = tryGetLoRaMeshConfig()) {
            return *config;
        }
        static const LoRaMeshProtocolConfig kDefaultConfig;
        return kDefaultConfig;
    }

    /**
     * @brief Get the node address
     * 
     * @return AddressType The configured node address
     */
    AddressType getNodeAddress() const { return config_->getNodeAddress(); }

    /**
     * @brief Set the node address
     * 
     * @param address The node address to set
     */
    void setNodeAddress(AddressType address) {
        config_->setNodeAddress(address);
    }

    /**
     * @brief Check if configuration is valid
     * 
     * @return bool True if configuration is valid
     */
    bool IsValid() const { return config_ && config_->IsValid(); }

    /**
     * @brief Validate the configuration and return error message if invalid
     * 
     * @return std::string Empty string if valid, otherwise error description
     */
    std::string Validate() const {
        if (!config_) {
            return "No protocol configuration set";
        }
        return config_->Validate();
    }

    /**
     * @brief Create default protocol configuration
     * 
     * @return ProtocolConfig Default protocol configuration (LoRaMesh)
     */
    static ProtocolConfig CreateDefault() { return ProtocolConfig(); }

   private:
    protocols::ProtocolType protocol_type_;  ///< Active protocol type
    std::unique_ptr<BaseProtocolConfig>
        config_;  ///< Protocol-specific configuration
};

}  // namespace loramesher