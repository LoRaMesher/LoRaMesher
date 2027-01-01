/**
 * @file lora_mesh_protocol.hpp
 * @brief Refactored LoRaMesh protocol using service-oriented architecture
 */

#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include "config/task_config.hpp"
#include "hardware/hardware_manager.hpp"
#include "lora_mesh/services/listen_window.hpp"
#include "lora_mesh/services/message_queue_service.hpp"
#include "lora_mesh/services/network_service.hpp"
#include "lora_mesh/services/subslot_scheduler.hpp"
#include "lora_mesh/services/superframe_service.hpp"
#include "os/rtos.hpp"
#include "os/task_progress.hpp"
#include "os/task_run_gate.hpp"
#include "security/security_engine.hpp"
#include "security/security_events.hpp"
#include "types/application/application_types.hpp"
#include "types/configurations/protocol_configuration.hpp"
#include "types/messages/loramesher/sync_beacon_header.hpp"
#include "types/protocols/protocol.hpp"
#include "types/radio/message_pool.hpp"
#include "utils/compat/span.hpp"
#include "utils/duty_cycle_ledger.hpp"
#include "utils/packet_log.hpp"

namespace loramesher {
namespace protocols {

/**
 * @brief Refactored LoRaMesh protocol implementation
 * 
 * Coordinates multiple services to provide mesh networking capabilities.
 * The protocol acts as a thin coordination layer while services handle
 * the actual protocol logic.
 */
class LoRaMeshProtocol : public Protocol {
   public:
    /**
     * @brief Service configuration containing all sub-configurations
     */
    struct ServiceConfiguration {
        lora_mesh::INetworkService::NetworkConfig network_config;
        size_t message_queue_size = 10;
        uint32_t superframe_update_interval_ms = 20;
    };

    /**
     * @brief Protocol event notification types for event-driven operation
     */
    enum class ProtocolNotificationType : uint8_t {
        RADIO_EVENT = 1,  ///< Radio event received, process radio queue
        STATE_TIMEOUT,    ///< State timeout occurred, check state transitions
        STATE_CHANGE,     ///< Protocol state changed, update behavior
        SHUTDOWN,         ///< Protocol task exit requested
        SLOT_TRANSITION,  ///< Superframe slot boundary reached; drain slot_transition_queue_
        ROLE_CHANGE_REQUEST,  ///< Application requested a runtime NodeRole change; apply pending_role_
        PAUSE  ///< Protocol task park requested
    };

    /**
     * @brief Payload carried by SLOT_TRANSITION notifications
     */
    struct SlotTransitionData {
        uint16_t slot;
        bool new_superframe;
        uint32_t
            arrival_time_ms;  ///< GetTimeInSlot() captured when the superframe callback fired
        uint32_t
            schedule_epoch;  ///< GetScheduleEpoch() captured when the superframe callback fired
    };

    /**
     * @brief Constructor
     */
    LoRaMeshProtocol();

    /**
     * @brief Destructor
     */
    ~LoRaMeshProtocol() override;

    /**
     * @brief Initialize the protocol and all services
     * 
     * @param hardware Hardware manager interface
     * @param node_address Local node address
     * @return Result Success or error details
     */
    Result Init(std::shared_ptr<hardware::IHardwareManager> hardware,
                AddressType node_address) override;

    /**
     * @brief Configure the protocol with specific settings
     * 
     * @param config Protocol configuration
     * @return Result Success or error details
     */
    Result Configure(const LoRaMeshProtocolConfig& config);

    /**
     * @brief Check that the state a deep-sleeping member saves fits the
     *        configured state store
     *
     * Compares the largest resume state of a member of a full network
     * (max_network_nodes nodes, a superframe of max_superframe_slots slots)
     * with the capacity of the store. A node whose state does not fit when
     * it is about to sleep stays awake for that sleep period.
     *
     * @param config Configuration to check
     * @return Success when deep sleep is off, no store is set or the state
     *         always fits. kBufferOverflow with the sizes otherwise.
     */
    static Result CheckResumeStateCapacity(
        const LoRaMeshProtocolConfig& config);

    /**
     * @brief Start protocol operation
     *
     * Starts the radio, the superframe and network discovery, then lets the
     * protocol task run. Calling Start() on a started protocol is a no-op.
     * After a Stop() that timed out, Start() first completes that stop.
     * Called from the protocol task, it returns kInvalidState.
     *
     * @return Result Success or error details
     */
    Result Start() override;

    /**
     * @brief Stop protocol operation
     *
     * Parks the protocol and superframe tasks at a point where they hold no
     * locks, waiting at most max(5 s, 3 slot durations) for the protocol task
     * to finish its current work. It then disconnects the radio and
     * superframe callbacks and discards the network state, queued messages
     * and pending reliable deliveries, so a later Start() joins a network
     * from scratch unless SaveState() stored a snapshot before Stop().
     * Calling Stop() on a stopped protocol is a no-op.
     *
     * Must not be called from the protocol task, which runs the data, route,
     * state and delivery callbacks: such a call returns kInvalidState and
     * the protocol keeps running.
     *
     * @return Result Success, or an error if the protocol task did not park
     *         in time (nothing is torn down and Stop() can be called again)
     *         or if called from the protocol task
     */
    Result Stop() override;

    /**
     * @brief Send a message through the protocol
     *
     * @param message Message to send
     * @return Result Success or error details
     */
    Result SendMessage(const BaseMessage& message) override;

    /**
     * @brief Send user data to a destination through the mesh network
     *
     * Creates a DataMessage with proper next-hop routing and queues
     * it for transmission. The data will be routed through the mesh
     * network to reach the destination.
     *
     * @param destination Final destination address
     * @param data User data payload to send
     * @return Result Success or error (e.g., no route found)
     */
    Result SendData(AddressType destination, const std::vector<uint8_t>& data);

    /**
     * @brief Send a broadcast message to all nodes in the mesh
     *
     * @param data User data payload
     * @return Result Success or error
     */
    Result SendBroadcast(std::span<const uint8_t> data);

    /**
     * @brief Send user data with acknowledged (reliable) delivery
     * @return Assigned message id, or {0,0} on failure
     */
    reliability::MessageId SendReliable(AddressType destination,
                                        const std::vector<uint8_t>& data,
                                        uint8_t max_retries,
                                        uint32_t timeout_ms = 0);

    /**
     * @brief Send data to a group via membership-gated flooding
     */
    Result SendGroup(AddressType group, std::span<const uint8_t> data);

    /**
     * @brief Send data to a group collecting per-recipient acknowledgements
     * @return Assigned message id, or {0,0} on failure
     */
    reliability::MessageId SendGroupReliable(AddressType group,
                                             std::span<const uint8_t> data,
                                             uint8_t max_retries,
                                             uint32_t window_ms);

    /** @brief Join a logical group (local membership) */
    Result JoinGroup(AddressType group);

    /** @brief Leave a logical group */
    Result LeaveGroup(AddressType group);

    /** @brief Whether this node is a member of the given group */
    bool IsMemberOfGroup(AddressType group) const;

    /** @brief Get the groups this node belongs to */
    std::vector<AddressType> GetGroups() const;

    /** @brief Register the reliable-delivery outcome callback */
    void SetDeliveryCallback(reliability::DeliveryCallback callback);

    /** @brief Register the inbound callback reporting the message metadata */
    void SetDataReceivedExCallback(
        lora_mesh::NetworkService::DataReceivedExCallback callback);

    /** @brief Register the callback for networks this node cannot join */
    void SetIncompatibleNetworkCallback(
        lora_mesh::NetworkService::IncompatibleNetworkCallback callback);

    /** @brief Number of sync beacons refused as incompatible */
    uint32_t GetIncompatibleBeaconCount() const;

    /**
     * @brief Register the callback for the events of the authenticated mode
     *
     * Called from the protocol task. Set it before Start().
     */
    void SetSecurityEventCallback(security::SecurityEventCallback callback);

    /** @brief Counters of the authenticated mode */
    security::SecurityStats GetSecurityStats() const;

    /** @brief Frame protection the protocol runs with */
    security::SecurityMode GetSecurityMode() const;

    /**
     * @brief Largest application payload of a DATA message, in bytes
     *
     * The configured maximum packet size less the DATA header, and less the
     * 4-byte tag in authenticated mode.
     */
    size_t GetMaxDataPayloadSize() const;

    /**
     * @brief Pause all protocol services
     *
     * Parks the protocol task, freezes superframe advancement and puts the
     * radio to sleep. Network state is kept for Resume(). Like Stop(), it
     * returns kInvalidState when called from the protocol task.
     *
     * @return Result Success, or an error if the protocol task did not park
     *         in time or if called from the protocol task
     */
    Result Pause();

    /**
     * @brief Resume all protocol services
     *
     * @return Result Success or error details
     */
    Result Resume();

    /**
     * @brief Get current protocol state
     * 
     * @return ProtocolState Current state
     */
    lora_mesh::INetworkService::ProtocolState GetState() const;

    /**
     * @brief True once the node has given up joining the network it hears
     *
     * The network rejected the node, or left it unanswered, in three join
     * rounds in a row. A NODE_ONLY node stays in DISCOVERY and asks again
     * about every 256 superframes. A node with another role creates a
     * network of its own, which clears the flag.
     */
    bool IsJoinSuspended() const;

    /**
     * @brief Check if protocol is synchronized
     *
     * @return bool True if synchronized
     */
    bool IsSynchronized() const;

    /**
     * @brief Check if the node is ready to originate a message
     *
     * Returns Success when the protocol is in NORMAL_OPERATION or
     * NETWORK_MANAGER, both network and superframe services are
     * synchronized, a member that resumed from deep sleep has heard a beacon
     * since, at least one TX data slot is allocated, and the TX queue holds
     * fewer messages than the node's data slots carry in a superframe
     * (kQueueFull otherwise). Returns a
     * specific error code identifying the first failed condition otherwise.
     *
     * @return Result Success if a Send() / SendBroadcast() call is expected
     *                to succeed at the API boundary; otherwise a Result with
     *                an error code describing the unmet condition
     */
    [[nodiscard]] Result IsReadyToSend() const;

    /**
     * @brief Check readiness for a specific destination
     *
     * Same conditions as IsReadyToSend() with two additions: rejects sends
     * to self, and (for unicast destinations) requires a known multi-hop
     * route via FindNextHop(). Broadcast destinations short-circuit to the
     * base predicate. A non-Success result does not preclude Send() from
     * succeeding — direct delivery to a one-hop neighbor is attempted as a
     * best-effort fallback.
     *
     * @param destination Destination node address
     * @return Result Success if Send(destination, ...) is expected to
     *                succeed; otherwise a Result with an error code
     */
    [[nodiscard]] Result IsReadyToSend(AddressType destination) const;

    /**
     * @brief Get network manager address
     * 
     * @return AddressType Network manager address
     */
    AddressType GetNetworkManager() const;

    /**
     * @brief Identifier of the network this node belongs to
     *
     * @return Network id, 0 when the node is not in a network
     */
    uint16_t GetNetworkId() const;

    /**
     * @brief Save the state to keep across a reset into the state store
     *
     * Call right before a planned reset (OTA reboot, deep sleep) and before
     * Stop(), which clears the state. The next Start() restores the snapshot
     * once and erases it from the store.
     *
     * @return Success, kInvalidState if no state store is configured, or the
     *         store's error
     */
    Result SaveState();

    /**
     * @brief Get current slot number
     * 
     * @return uint16_t Current slot
     */
    uint16_t GetCurrentSlot() const;

    /**
     * @brief Get time since last superframe start
     *
     * @return uint32_t Time in ms
     */
    uint32_t GetTimeSinceLastSync() const;

    /**
     * @brief Get the Slot duration in ms
     * 
     * @return uint32_t Slot duration in milliseconds
     */
    uint32_t GetSlotDuration() const;

    /**
     * @brief Read the progress counters of the library's tasks and the
     * state of their task watchdog subscription
     */
    TaskHealth GetTaskHealth() const;

    /**
     * @brief Set route update callback
     *
     * @param callback Callback function
     */
    void SetRouteUpdateCallback(
        lora_mesh::INetworkService::RouteUpdateCallback callback);

    /**
     * @brief Set data received callback
     *
     * @param callback Callback function
     */
    void SetDataReceivedCallback(
        lora_mesh::INetworkService::DataReceivedCallback callback);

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
     * @brief Get local node capabilities
     *
     * @return uint8_t Local node capabilities bitmap
     */
    uint8_t GetLocalNodeCapabilities() const;

    /**
     * @brief Get capabilities for a specific node
     *
     * @param node_address Address of the node to query
     * @return uint8_t Node capabilities bitmap (0 if node not found)
     */
    uint8_t GetNodeCapabilities(AddressType node_address) const;

    /**
     * @brief Get a snapshot of all network nodes with their routing information
     *
     * @return std::vector<NetworkNodeRoute> Copy of all nodes and their routes
     */
    std::vector<types::protocols::lora_mesh::NetworkNodeRoute> GetNetworkNodes()
        const;

    /**
     * @brief Request a runtime change of this node's role.
     *
     * Thread-safe. The request is queued on the protocol task and applied
     * at a safe point via NetworkService::ApplyRoleChange(). Returns
     * synchronously after queueing — the actual state transition happens
     * asynchronously.
     *
     * A change requested while the protocol is stopped is applied at the
     * next Start(). Avoid AUTO: an election among AUTO nodes can split the
     * mesh into networks that stay separate.
     *
     * @param role Desired NodeRole (AUTO, NETWORK_MANAGER, or NODE_ONLY)
     * @return Result Success if queued; error if the protocol is not
     *         initialized
     */
    Result RequestNodeRoleChange(NodeRole role);

    /**
     * @brief Get the node role currently in effect.
     *
     * May transiently differ from a just-queued change until the protocol
     * task drains the notification queue.
     */
    NodeRole GetNodeRole() const;

#ifdef DEBUG
    lora_mesh::NetworkService* GetNetworkServiceForTest() {
        return network_service_.get();
    }

    lora_mesh::SuperframeService* GetSuperframeServiceForTest() {
        return superframe_service_.get();
    }
#endif

    /**
     * @brief Get Service Configuration
     * 
     * @return const ServiceConfiguration& Current service configuration
     */
    const ServiceConfiguration& GetServiceConfiguration() const;

    /**
     * @brief Get the discovery timeout
     * 
     * @return uint32_t Discovery timeout in milliseconds
     */
    uint32_t GetDiscoveryTimeout();

    /**
     * @brief Get the join timeout
     * 
     * @return uint32_t Join timeout in milliseconds
     */
    uint32_t GetJoinTimeout();

    /**
     * @brief Get the Slot duration in ms
     * 
     * @return uint32_t Slot duration in milliseconds
     */
    uint32_t GetSlotDuration();

    /**
     * @brief Order of the data band the slot table is laid out in
     *
     * A manager uses its configured order. A member uses the order its
     * manager announces in the sync beacon, whatever its own configuration
     * says.
     */
    DataBandOrder GetDataBandOrderInUse() const {
        return network_service_->GetDataBandOrderInUse();
    }

    /**
     * @brief Get current slot table
     *
     * @return Consistent copy of the active slot allocations
     */
    std::vector<types::protocols::lora_mesh::SlotAllocation> GetSlotTable()
        const {
        return network_service_->GetSlotTable();
    }

    /**
     * @brief Default guard time for data slot timing queries (ms)
     *
     * Accounts for FreeRTOS task wake-up latency, application processing,
     * and protocol queue pickup before the TX slot begins.
     */
    static constexpr uint32_t kDefaultDataSlotGuardTimeMs = 200;

    /**
     * @brief Get milliseconds to sleep before calling Send() for the next TX data slot
     *
     * Returns how long to delay so that Send() + protocol processing completes
     * before the next TX data slot begins. Subtracts guard_time_ms from the
     * raw slot start time.
     *
     * - If currently in a TX slot or within guard_time_ms of one: skips to the
     *   same slot in the next superframe.
     * - Returns 0 if no TX slots are allocated or the protocol is not running.
     *
     * @param guard_time_ms Milliseconds subtracted from slot start (default 200ms)
     * @return uint32_t Milliseconds to sleep before calling Send()
     */
    uint32_t GetTimeUntilNextDataSlot(
        uint32_t guard_time_ms = kDefaultDataSlotGuardTimeMs) const;

    /**
     * @brief Compute how long to wait before calling Send() for one slot
     *
     * Slots repeat every superframe, so a slot whose start in the current
     * superframe has passed is targeted at its next occurrence. A slot that
     * starts within guard_time_ms is skipped in favour of the following
     * occurrence.
     *
     * @param slot_start_ms Start of the slot in the current superframe (tick ms)
     * @param now_ms Current tick time in milliseconds
     * @param superframe_duration_ms Superframe duration in milliseconds (non-zero)
     * @param guard_time_ms Milliseconds subtracted from the slot start
     * @return uint32_t Milliseconds until guard_time_ms before the slot starts
     */
    static uint32_t ComputeWaitUntilSlot(uint32_t slot_start_ms,
                                         uint32_t now_ms,
                                         uint32_t superframe_duration_ms,
                                         uint32_t guard_time_ms);

    /**
     * @brief Get number of TX data slots allocated to this node per superframe
     *
     * @return uint8_t Number of TX slots, or 0 if not in NORMAL_OPERATION
     */
    uint8_t GetDataSlotsPerSuperframe() const;

    /**
     * @brief Counters of the interrupt-driven transmit
     */
    struct InterruptTransmitStats {
        uint32_t started = 0;    ///< Transmissions started
        uint32_t completed = 0;  ///< Ended by the interrupt of the radio
        uint32_t timed_out = 0;  ///< Ended by the timeout, no interrupt came
        /// Transmit turns passed because a frame was still in the air. A
        /// frame waiting for such a turn stays queued.
        uint32_t deferred = 0;
    };

    /**
     * @brief Counters of the interrupt-driven transmit
     *
     * @return InterruptTransmitStats All zero while the transmit is not
     *         interrupt driven, see IsTransmitInterruptDriven()
     */
    InterruptTransmitStats GetInterruptTransmitStats() const;

    /**
     * @brief What the node holds back to stay within its duty cycle limit
     */
    struct DutyHoldStats {
        /// Discovery slot frames that waited for a later slot since the
        /// node started. A frame that waits through several slots counts
        /// once per slot.
        uint32_t held_frames = 0;
        /// True while discovery slot frames wait
        bool holding = false;
        /// Time on air of the discovery slot frames sent inside the window
        /// of the duty cycle ledger (ms)
        uint32_t discovery_airtime_ms = 0;
    };

    /**
     * @brief What the node holds back to stay within its duty cycle limit
     *
     * The limit and the time on air are those of the duty cycle ledger of
     * the hardware layer (IHardwareManager::GetDutyCycleStatus()).
     *
     * @return DutyHoldStats Safe to call from any task
     */
    DutyHoldStats GetDutyHoldStats() const;

    /**
     * @brief Whether a transmission returns while the frame is in the air
     *
     * Decided when the protocol starts, from the configured TransmitMode
     * and from what the radio can do.
     *
     * @return bool True if the transmit is interrupt driven, false if the
     *         protocol task waits for the end of each frame
     */
    bool IsTransmitInterruptDriven() const {
        return interrupt_driven_transmit_;
    }

    /**
     * @brief Counters of the message pool
     *
     * @return MessagePoolStats Blocks in use, high-water marks and refused
     *         requests since the pool was made. All zero when the node does
     *         not use a message pool.
     */
    MessagePoolStats GetMessagePoolStats() const;

    /**
     * @brief Number of message blocks the pool needs so it cannot run out
     *
     * @param message_queue_size Limit of each transmit queue
     * @return size_t Messages the receive queue, the transmit queues and the
     *         radio hand-over can hold at the same time
     */
    static size_t RequiredMessagePoolBlocks(size_t message_queue_size);

    /**
     * @brief Data TX slots this node left unused since start
     *
     * A member leaves its data slots of a superframe unused when the
     * superframe layout is in motion and it did not receive the sync beacon
     * of that superframe. See NetworkService::MayTransmitInDataSlots().
     *
     * @return uint32_t Number of data TX slots left unused
     */
    uint32_t GetDataSlotsHeldBack() const {
        return data_slots_held_back_.load(std::memory_order_relaxed);
    }

    /**
     * @brief Get the duration of the current superframe
     *
     * @return uint32_t Superframe duration in milliseconds, or 0 if the
     *         superframe service is not initialized
     */
    uint32_t GetSuperframeDuration() const;

    /**
     * @brief Default margin kept clear at both ends of a silent window (ms)
     *
     * Covers the clock offset between neighbours and the wake-up of the
     * radio before the next active slot.
     */
    static constexpr uint32_t kDefaultSilentWindowGuardMs = 100;

    /**
     * @brief Next stretch of the schedule in which this node is silent
     *
     * Looks through the slot table for the next run of SLEEP slots, the
     * sleep band included, that holds @p airtime_ms plus @p guard_ms at each
     * end. A run that is under way is reported with time_until_start_ms 0
     * when enough of it is left.
     *
     * @param airtime_ms Longest transmission the caller wants to place in
     *        the window (0: any window)
     * @param guard_ms Margin kept clear after the last active slot and
     *        before the next one
     * @param network_wide_only Only report windows inside the sleep band,
     *        where no node of the network has an active slot
     * @return The window, or nullopt when the node is not a synchronized
     *         member of a network or no run of SLEEP slots is long enough
     */
    std::optional<SilentWindow> GetNextSilentWindow(
        uint32_t airtime_ms = 0,
        uint32_t guard_ms = kDefaultSilentWindowGuardMs,
        bool network_wide_only = false) const;

    /**
     * @brief Counter of the changes to this node's SLEEP slots
     *
     * Grows whenever a rebuild or reshaping of the slot table changes which
     * slots are SLEEP, the number of slots or the sleep band. A window
     * reported under another value was read from a table that no longer
     * holds.
     *
     * @return uint32_t Current generation
     */
    uint32_t GetSilentWindowGeneration() const;

    /**
     * @brief Whether a reported silent window can still be used
     *
     * @param window Window returned by GetNextSilentWindow()
     * @return true while the node is a synchronized member, the SLEEP slots
     *         are the ones the window was read from, the schedule has not
     *         moved by more than the window's guard, and the window has not
     *         ended
     */
    bool IsSilentWindowValid(const SilentWindow& window) const;

    /**
     * @brief Place a run of SLEEP slots in time
     *
     * @param run Run found from the slot in progress
     * @param slot_start_ms Start of the slot in progress (tick ms)
     * @param now_ms Current tick time, inside the slot in progress
     * @param slot_duration_ms Duration of a slot
     * @param airtime_ms Transmission the window must hold
     * @param guard_ms Margin kept clear at both ends of the run
     * @return The window, or nullopt if what is left of the run does not
     *         hold @p airtime_ms between the guards. The schedule fields
     *         (generation, superframe_ms, schedule_origin_ms) are left 0
     */
    static std::optional<SilentWindow> PlaceSilentWindow(
        const lora_mesh::SlotScheduler::SilentRun& run, uint32_t slot_start_ms,
        uint32_t now_ms, uint32_t slot_duration_ms, uint32_t airtime_ms,
        uint32_t guard_ms);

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
     * @brief Time to wait in a slot handler before a guarded frame starts
     *
     * @param guard_time_ms Guard time of the slot
     * @param time_in_slot_ms Time since the slot started
     * @return uint32_t Rest of the guard time, 0 when it has passed
     */
    static constexpr uint32_t GuardWaitMs(uint32_t guard_time_ms,
                                          uint32_t time_in_slot_ms) {
        return time_in_slot_ms < guard_time_ms ? guard_time_ms - time_in_slot_ms
                                               : 0;
    }

   private:
    /**
     * @brief Main protocol task function
     * 
     * @param parameters Protocol instance pointer
     */
    static void ProtocolTaskFunction(void* parameters);

    /**
     * @brief Process radio events
     * 
     * Polls for radio events and forwards to network service
     */
    void ProcessRadioEvents();

    /**
     * @brief Put the radio in the state the current slot needs after a
     *        radio event: receive inside a listening window, sleep otherwise
     *
     * @param receive_failure_text Log text for a failed switch to receive
     */
    void SetRadioStateAfterEvent(const char* receive_failure_text);

    /**
     * @brief Whether a frame started with the interrupt-driven transmit is
     *        still in the air
     *
     * A slot that finds one keeps its own frame queued and counts it.
     *
     * @return bool True if the slot cannot transmit
     */
    bool TransmitStillInTheAir();

    /// Chooses the transmit mode from the configuration and from what the
    /// radio can do, and tells the hardware.
    void SelectTransmitMode();

    /**
     * @brief Sends a frame taken from a queue, or puts it back
     *
     * With the interrupt-driven transmit a frame that finds the radio still
     * transmitting goes back to its queue and is counted. In every other
     * case the frame is sent. In authenticated mode the frame is sealed
     * first, and a frame that may not be sealed now goes back to the front
     * of its queue.
     *
     * @param slot_type Queue the frame was taken from
     * @param message The frame
     * @return Result Result of the send or of putting the frame back
     */
    Result SendOrKeepQueued(
        types::protocols::lora_mesh::SlotAllocation::SlotType slot_type,
        MessagePtr message);

    /**
     * @brief Handle slot transition callback from superframe service
     *
     * Runs the slot's radio action only while that slot is still the current
     * one. A transition served after its slot ended keeps the superframe
     * bookkeeping and skips the slot.
     *
     * @param current_slot Slot number the transition was posted for
     * @param new_superframe Whether this is a new superframe
     */
    void OnSlotTransition(uint16_t current_slot, bool new_superframe);

    /**
     * @brief Handle state change callback from network service
     * 
     * @param new_state New protocol state
     */
    void OnStateChange(lora_mesh::INetworkService::ProtocolState new_state);

    /**
     * @brief True while the slot table describes a network this node is a
     *        synchronized member of
     */
    bool HasMemberSchedule() const;

    /**
     * @brief Next slot after the current one that is not SLEEP
     *
     * SLEEP slots are not always contiguous (the sync and data bands contain
     * some), so this scans the slot table from the current slot.
     *
     * @return The slot number, or the superframe's slot count (the start of
     *         the next superframe) when no active slot follows
     */
    uint16_t GetNextActiveSlot();

    /**
     * @brief Time from now until @p slot of the current superframe starts
     *
     * @return Milliseconds until the slot starts (0 if overdue)
     */
    uint32_t GetTimeUntilSlot(uint16_t slot);

    /**
     * @brief True if the node only listens from @p slot until it receives its
     *        sync beacon
     *
     * A node resumed from deep sleep may not transmit before a beacon has
     * confirmed its schedule, so it only deep-sleeps through a run that
     * leads to the beacon without a transmit slot in between.
     *
     * @param slot First slot after the sleep (may be the slot count)
     */
    bool ListensUntilSyncBeacon(uint16_t slot);

    /**
     * @brief Put the radio and, when power management is active, the MCU to
     *        sleep for the rest of the current run of SLEEP slots
     */
    void SleepThroughSleepRun();

    /**
     * @brief Deep-sleep through the rest of the SLEEP run if the policy allows
     *
     * A member with nothing queued saves its resume snapshot and
     * deep-sleeps until shortly before the next active slot; on hardware the
     * call does not return.
     *
     * @param until_active_ms Time from now to the next active slot
     * @param next_active_slot Next active slot (see GetNextActiveSlot())
     * @return false if the node stays up
     */
    bool TryDeepSleep(uint32_t until_active_ms, uint16_t next_active_slot);

    /**
     * @brief Erases a resume snapshot the node does not sleep with
     *
     * In authenticated mode the store is read back. While it still holds a
     * snapshot the node stays locked, and the erase is tried again at the
     * start of every superframe.
     *
     * @return true when the node may go on (the lock is lifted)
     */
    bool DiscardStoredState(storage::IStateStore& store);

    /**
     * @brief Process messages for current slot type
     * 
     * @param slot_type Type of current slot
     * @param slot Number of the current slot
     */
    void ProcessSlotMessages(
        types::protocols::lora_mesh::SlotAllocation::SlotType slot_type,
        uint16_t slot);

    /**
     * @brief Drain all remaining events from the radio event queue
     *
     * This method is called during cleanup to ensure all events are properly
     * deleted before the queue is destroyed, preventing memory leaks.
     */
    void DrainRadioEventQueue();

    /**
     * @brief Discard pending radio events, notifications and slot transitions
     */
    void DrainProtocolQueues();

    /**
     * @brief Connect the network service callbacks to the protocol
     *
     * Called once from Init(). The bindings last for the protocol's lifetime
     * and are not touched by Start()/Stop(), so a route update callback set
     * by the application survives a restart.
     */
    void BindNetworkServiceCallbacks();

    /**
     * @brief Connect the radio and superframe callbacks to the protocol queues
     *
     * Called by Start(); the callbacks stay connected while the protocol is
     * started, including while it is paused or the MCU sleeps.
     *
     * @return Result Success, or the hardware error if the radio callback
     *         could not be set
     */
    Result WireCallbacks();

    /**
     * @brief Disconnect the radio and superframe callbacks
     *
     * Called by Stop(), a failed Start() and the destructor.
     */
    void UnwireCallbacks();

    /**
     * @brief Stop() body; caller holds lifecycle_mutex_
     */
    Result StopLocked();

    /**
     * @brief Undo the steps of a Start() that failed after wiring callbacks
     */
    void RollbackStart();

    /**
     * @brief Make the message pool when the configuration asks for it and
     *        hand the pool in use to the queue service and the hardware
     */
    void SetUpMessagePool();

    /**
     * @brief Park the protocol task and wait until it is parked
     *
     * @return Result Success, or kTimeout if the task did not park within
     *         StopTimeoutMs()
     */
    Result ParkProtocolTask();

    /**
     * @brief Make the protocol task leave its loop and delete it
     */
    void ShutdownProtocolTask();

    /**
     * @brief Bound on waiting for the protocol task to park or exit
     *
     * @return max(5 s, 3 slot durations) in milliseconds
     */
    uint32_t StopTimeoutMs() const;

    /**
     * @brief Send notification to protocol task for event-driven processing
     *
     * @param notification_type Type of notification to send
     */
    void NotifyProtocolTask(ProtocolNotificationType notification_type);

    /**
     * @brief Create service configuration from protocol config
     * 
     * @param config Protocol configuration
     * @return ServiceConfiguration Service configuration
     */
    ServiceConfiguration CreateServiceConfig(
        const LoRaMeshProtocolConfig& config);

#ifdef DEBUG
    /**
     * @brief Create service configuration for test purposes
     * 
     * @param config Protocol configuration
     * @return ServiceConfiguration Service configuration
     */
    ServiceConfiguration CreateServiceConfigForTest(
        const LoRaMeshProtocolConfig& config);
#endif  // DEBUG

    /**
     * @brief Start the discovery process to find other nodes
     * 
     * @return Result Success or error details
     */
    Result StartDiscovery();

    /// How Start() brings the node up
    enum class StartMode : uint8_t {
        kCold,         ///< Discover or form a network
        kWarmRestart,  ///< Discover with the restored warm-restart state
        kResumed,      ///< Membership resumed after a deep sleep
    };

    /**
     * @brief Restore the state saved before a reset, if any
     *
     * Reads the state store once and erases it, so a snapshot is never
     * applied twice. A member woken from deep sleep in time resumes its
     * membership; otherwise the snapshot's warm-restart state applies. A
     * missing, corrupted or foreign snapshot leaves the node to start cold.
     *
     * @return How Start() continues
     */
    StartMode RestoreState();

    /**
     * @brief Apply a warm-restart snapshot
     *
     * @return kWarmRestart, or kCold if the snapshot does not apply
     */
    StartMode ApplyWarmRestart(const storage::NetworkSnapshot& snapshot);

    /**
     * @brief Resume the membership saved before a deep sleep
     *
     * Continues the protocol clock from the persistent clock, restores the
     * network state and resumes the superframe schedule.
     *
     * @param snapshot Snapshot saved before the deep sleep
     * @return true if resumed; false if the node woke too late or the
     *         snapshot does not apply
     */
    bool ResumeAfterDeepSleep(const storage::ResumeSnapshot& snapshot);

    /**
     * @brief Adds a routing table message into the queue service if it does not exist
     * 
     * @return Result Success or error details
     */
    Result AddRoutingMessageToQueueService();

    /// Returns true if a message can be transmitted before the slot ends.
    /// @param message_size  Bytes (for ToA calculation via hardware)
    /// @param additional_delay_ms  Pre-TX delay not yet elapsed (guard time, subslot wait)
    bool CanFitInSlot(uint8_t message_size,
                      uint32_t additional_delay_ms = 0) const;

    /// Returns true if a message of this size can be transmitted in a slot of
    /// the current duration when its transmission starts as early as possible.
    /// @param message_size  Serialized size in bytes
    /// @param min_delay_ms  Delay always waited before transmitting (guard time)
    bool CanEverFitInSlot(size_t message_size, uint32_t min_delay_ms) const;

    /// Builds the state of the authenticated mode from the configured key
    /// and store. The key is erased from the configuration.
    Result ConfigureSecurity();

    /// Bytes the authenticated mode adds to a frame on air (0 with it off)
    size_t FrameOverhead() const;

    /// Size on air of a queued message
    size_t OnAirSize(const BaseMessage& message) const;

    /// Hands a received frame to the network service. In authenticated mode
    /// the frame is opened first and only an accepted one is handed over.
    void DispatchReceivedMessage(const BaseMessage& message,
                                 uint32_t reception_timestamp, float rssi,
                                 float snr);

    /// Tag checks allowed in a slot of type @p slot_type
    uint8_t TagCheckCap(
        types::protocols::lora_mesh::SlotAllocation::SlotType slot_type) const;

    /**
     * @brief Latest start of a frame after the start of a slot of a type
     *
     * In a data or control slot one node sends. It waits one guard time
     * after the slot start and may start up to kStartLimitLatencyMs
     * later (SenderStartLimitMs, which the sender keeps). A frame that
     * starts later than two guard times, that latency and the node's
     * lateness bound is refused there. Slots with subslots
     * have no limit, and neither has a slot that ends before the limit.
     *
     * @return The limit in ms, 0 for no limit
     */
    uint32_t StartLimitMs(
        types::protocols::lora_mesh::SlotAllocation::SlotType slot_type) const;

    /// Raises the events for frames of the other kind on the channel
    void TrackOtherKindFrames();

    /// Whether the PKT_TX and PKT_RX lines are written: INFO is compiled in
    /// and passes the run-time level.
    bool PacketLogEnabled() const;

    /// Sets the slot and superframe of a record to the position of the
    /// node's schedule at record.time_ms.
    void FillSchedulePosition(utils::PacketLogRecord& record) const;

    /// Hands a frame to the radio and writes its PKT_TX line with the result.
    /// For a sealed frame @p plain is the frame before the seal: the line
    /// has its addresses, next hop and sequence, and the type and size of
    /// the frame on air.
    Result SendToRadio(const BaseMessage& message,
                       const BaseMessage* plain = nullptr);

    /// Notes a frame the radio took: a discovery slot frame is added to
    /// discovery_ledger_, and any other frame checks whether the frames
    /// that are never held pass the duty cycle limit by themselves
    void NoteFrameSent(size_t frame_size);

    /// Whether a discovery slot frame of @p frame_size bytes fits the duty
    /// cycle limit now. Counts the frame as held when it does not.
    bool DutyLimitAllowsDiscoveryFrame(uint8_t frame_size);

    /// Extracts a queued message and sends it with guard-time + ToA check.
    /// A message that fits no slot is discarded.
    Result TrySendGuardedMessage(
        types::protocols::lora_mesh::SlotAllocation::SlotType slot_type);

    /// Extracts a queued message, attempts subslotted TX. Falls back to
    /// immediate TX if the subslot offset pushes ToA past the slot boundary.
    Result TrySendSubslottedMessage(
        types::protocols::lora_mesh::SlotAllocation::SlotType slot_type,
        const lora_mesh::SubslotConfig& config, uint16_t identifier);

    /// Selects the subslot identifier for a given assignment strategy:
    /// ADDRESS_MODULO uses the node address, RANDOM a hardware-random value,
    /// and ADDRESS_HASH a nonlinear mix of the node address with the current
    /// superframe counter so that addresses congruent modulo the subslot count
    /// diverge across superframes instead of colliding every frame.
    uint16_t ComputeSubslotIdentifier(const lora_mesh::SubslotConfig& config);

    /// True if a transmission that starts now is too late for the listen
    /// windows of its receivers.
    /// @param nominal_start_ms  Offset in the slot the sender aims for
    /// @param waited_for_start  The sender slept until that offset
    bool StartsAfterListenWindow(uint32_t nominal_start_ms,
                                 bool waited_for_start) const;

    /// Size on the air of a sync beacon, the frame a sync slot is laid out
    /// for.
    uint8_t SyncBeaconLayoutFrameSize() const;

    /// Sets up the listen windows of the listening slot the radio has just
    /// entered. Without windows the radio stays in receive for the slot.
    void ArmListenWindow(
        types::protocols::lora_mesh::SlotAllocation::SlotType slot_type,
        uint16_t slot);

    /// Listen plan of a slot whose senders start at subslot starts.
    /// @param side_ms  Extra time on both sides of every start
    lora_mesh::ListenPlan BuildSubslotListenPlan(
        const lora_mesh::SubslotConfig& config, uint8_t layout_frame_size,
        uint32_t drift_ms, uint32_t side_ms, uint32_t detect_ms) const;

    /// Runs the step of the listen plan that is due, if any.
    void ServiceListenWindow();

    /// Puts the radio where the listen plan has it now and sets the time of
    /// the next step. At the close of a window the radio is asked for an
    /// arriving frame and stays in receive for it.
    void AdvanceListenPlan();

    /// Ends the listen plan of the current slot. The radio listens for the
    /// rest of the slot.
    void DisarmListenWindow();

    /// Time until the next step of the listen plan, UINT32_MAX without one.
    uint32_t TimeUntilListenStep() const;

    // Services
    std::shared_ptr<lora_mesh::MessageQueueService> message_queue_service_;
    std::shared_ptr<lora_mesh::SuperframeService> superframe_service_;
    std::shared_ptr<lora_mesh::NetworkService> network_service_;

    // Task management
    os::TaskHandle_t protocol_task_handle_;
    os::TaskRunGate
        task_gate_;  ///< Parks, releases and stops the protocol task
    std::mutex lifecycle_mutex_;  ///< Serializes Start/Stop/Pause/Resume
    std::atomic<bool> started_{
        false};  ///< Between a successful Start() and Stop()
    bool stop_pending_ =
        false;  ///< A Stop() timed out waiting for the task to park; guarded by lifecycle_mutex_
    /// A radio event as it crosses the radio event queue
    using QueuedRadioEvent = utils::DetachedPoolPtr<radio::RadioEvent>;

    os::QueueHandle_t radio_event_queue_;

    /// Storage of the messages and radio events, nullptr without the pool
    std::shared_ptr<MessagePool> message_pool_;
    os::QueueHandle_t
        protocol_notification_queue_;  ///< Queue for protocol event notifications
    os::QueueHandle_t
        slot_transition_queue_;  ///< Queue carrying SlotTransitionData for SLOT_TRANSITION events

    // Configuration
    LoRaMeshProtocolConfig config_;
    ServiceConfiguration service_config_;

    // Power management callbacks
    power::PrepareSleepCallback prepare_sleep_callback_ = nullptr;
    power::WakeUpCallback wake_up_callback_ = nullptr;
    power::PowerState current_power_state_ = power::PowerState::ACTIVE;
    /// Last reason logged for keeping the MCU awake (nullptr: none)
    const char* logged_sleep_hold_ = nullptr;

    // Subslot scheduling state
    bool in_subslotted_slot_ =
        false;  ///< True during subslotted slots (radio stays in RX)
    bool in_rx_slot_ =
        false;  ///< True during RX listening slots (CONTROL_RX/RX/SYNC_BEACON_RX);
                ///< radio stays in RX for the whole slot to catch every sender
    uint32_t current_slot_arrival_time_ms_ =
        0;  ///< GetTimeInSlot() at slot boundary (from SlotTransitionData)
    /// Frames kept queued because a frame was still in the air
    std::atomic<uint32_t> transmits_deferred_{0};
    /// Time on air of the discovery slot frames, in the window of the
    /// ledger of the hardware layer. The rest of that ledger is the time
    /// on air of the frames that are never held.
    mutable utils::DutyCycleLedger discovery_ledger_;
    /// Discovery slot frames that waited for a later slot
    std::atomic<uint32_t> duty_held_frames_{0};
    /// True while discovery slot frames wait for the duty cycle limit
    std::atomic<bool> duty_holding_{false};
    /// True while the frame handed to the radio is one of a discovery slot
    bool sending_discovery_frame_ = false;
    /// Tick of the last warning that the frames never held pass the limit
    uint32_t duty_warning_ms_ = 0;
    bool duty_warned_ = false;
    /// The transmit mode chosen at start, read in the slot handlers
    bool interrupt_driven_transmit_ = false;

    /// Authenticated mode of the node, nullptr with the mode off
    security::SecurityEngineHandle security_engine_;
    security::SecurityEventCallback security_event_callback_;
    /// Tag checks allowed in the slot in progress
    uint8_t tag_check_cap_ = 2;
    /// Latest start of a frame after the start of the current slot, in
    /// ms, 0 when the slot has no such limit
    uint32_t start_limit_ms_ = 0;
    /// Frames of the other kind dropped until the last superframe start
    uint32_t other_kind_drops_seen_ = 0;
    /// The stored security record was replaced when the node was configured
    bool security_record_replaced_ = false;
    /// A discarded resume snapshot is still in the store
    bool state_erase_pending_ = false;
    /// Superframes in a row that brought frames of the other kind
    uint8_t other_kind_superframes_ = 0;
    bool other_kind_event_raised_ = false;
    /// Data TX slots left unused, see GetDataSlotsHeldBack()
    std::atomic<uint32_t> data_slots_held_back_{0};

    // Listen windows of the current slot
    lora_mesh::ListenPlan listen_plan_;
    bool listen_armed_ = false;  ///< listen_plan_ drives the radio
    uint16_t listen_slot_ = 0;   ///< Slot listen_plan_ belongs to
    bool listen_radio_on_ =
        false;  ///< The radio is in receive for a window of the plan
    bool listen_hold_ =
        false;  ///< A frame was arriving at a window close; stay for it
    bool listen_tx_pending_ =
        false;  ///< Own transmission started, its event not yet handled
    bool listen_step_set_ = false;  ///< listen_step_ms_ is valid
    uint32_t listen_step_ms_ = 0;   ///< Tick time of the plan's next step
    /// Cleared when the radio answered that it cannot report arriving frames
    bool radio_reports_activity_ = true;
    /// Size on the air of the sync beacon this node last forwarded, 0
    /// before the first one
    uint8_t sync_beacon_frame_size_ = 0;
    /// Largest clock error of the light sleeps since the schedule was last
    /// confirmed, in ms
    uint32_t listen_sleep_error_ms_ = 0;
    uint32_t listen_sleep_end_ms_ =
        0;  ///< Tick time the last light sleep ended

    // Task watchdog
    os::TaskProgress task_progress_;  ///< Loop counter of the protocol task
    /// Whether the three tasks are asked to subscribe
    std::atomic<bool> watchdog_active_{false};
    /// Timeout the platform's task watchdog runs with, 0 when not known
    std::atomic<uint32_t> watchdog_platform_timeout_ms_{0};
    /// Slot duration the subscription was last decided for
    std::atomic<uint32_t> watchdog_planned_slot_ms_{0};

    /**
     * @brief Shortest watchdog timeout the live superframe and the radio
     * settings need
     */
    uint32_t GetRequiredWatchdogTimeoutMs() const;

    /**
     * @brief Ask the three library tasks to subscribe, or to unsubscribe
     */
    void SetTaskWatchdogActive(bool active);

    /**
     * @brief Check the platform's timeout against the configuration and
     * put the tasks under the watchdog
     *
     * @return Result An error that names the timeout to set when the
     *         platform's timeout is too short or not known
     */
    Result StartTaskWatchdog();

    /**
     * @brief Decide the subscription again when the slot duration changed
     *
     * Runs on the protocol task. A node that adopts a superframe with
     * longer slots than its watchdog timeout covers takes its tasks out of
     * the watchdog and logs a warning.
     */
    void RefreshTaskWatchdog();

    // Runtime role change — written by application threads, read on the
    // protocol task when draining ROLE_CHANGE_REQUEST notifications.
    std::atomic<NodeRole> pending_role_{NodeRole::AUTO};

    // Constants
    // Kept below the radio-event (15) and superframe (14) tasks so radio I/O
    // and slot timing still preempt routing work, but above app/MQTT tasks so
    // the protocol task is not starved (which delays reception handling and
    // per-slot radio arming).
    static constexpr uint32_t TASK_PRIORITY =
        config::TaskPriorities::kNormalPriority;
    static constexpr size_t RADIO_QUEUE_SIZE = 10;
    static constexpr size_t PROTOCOL_NOTIFICATION_QUEUE_SIZE =
        16;  ///< Protocol notification queue size
    static constexpr uint32_t QUEUE_WAIT_TIMEOUT_MS = 100;
    /// Shortest MCU light sleep worth entering (ms)
    static constexpr uint32_t kMinLightSleepMs = 10;
    static constexpr uint32_t DEFAULT_HELLO_INTERVAL_MS = 60000;
    /// Time between the expiry of a route and the removal of its node (ms)
    static constexpr uint32_t kNodeRemovalGraceMs = 120000;
    /// Bound on waiting for a newly created protocol task to park
    static constexpr uint32_t kTaskStartTimeoutMs = 2000;
    /// Lower bound of StopTimeoutMs()
    static constexpr uint32_t kMinStopTimeoutMs = 5000;
    /// Slot durations covered by StopTimeoutMs()
    static constexpr uint32_t kStopTimeoutSlots = 3;
};

}  // namespace protocols
}  // namespace loramesher
