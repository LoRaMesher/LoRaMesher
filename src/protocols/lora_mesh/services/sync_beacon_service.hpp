/**
 * @file sync_beacon_service.hpp
 * @brief Sync-beacon transmit/forward path.
 *
 * Owns the sync-beacon TX behaviour: building an original beacon (Network
 * Manager), forwarding a received beacon, deciding whether to forward, and
 * stamping the propagation-delay field right before transmission. The
 * coordinator supplies a read-only @ref Context snapshot and a single
 * @ref Host callback (restore_tx_slot), the only way this service changes
 * coordinator state. The superframe and message-queue services are held
 * directly.
 *
 * The RX orchestration (`ProcessSyncBeacon`) intentionally stays in
 * NetworkService: it mutates network parameters that routing/election/join also
 * own, so it is coordination rather than sync-beacon logic.
 */

#pragma once

#include <functional>
#include <memory>

#include "protocols/lora_mesh/interfaces/i_message_queue_service.hpp"
#include "protocols/lora_mesh/interfaces/i_superframe_service.hpp"
#include "types/error_codes/result.hpp"
#include "types/messages/base_header.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"
#include "utils/routing_log.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {

/**
 * @brief Builds, forwards, and time-stamps sync beacons.
 *
 * Stateless with respect to coordinator data: every call takes a @ref Context
 * snapshot. Runs on the protocol task, so no internal synchronization.
 */
class SyncBeaconService {
   public:
    /// Read-only snapshot of coordinator state needed to (build|forward) a beacon.
    struct Context {
        AddressType node_address = 0;
        AddressType network_manager = 0;
        uint16_t network_id = 0;
        bool in_network_manager_state = false;  ///< state == NETWORK_MANAGER
        bool in_normal_operation = false;       ///< state == NORMAL_OPERATION
        uint8_t current_network_depth = 0;
        uint8_t max_hops = 0;                 ///< config_.max_hops
        uint16_t guard_time_ms = 0;           ///< config_.guard_time_ms
        uint16_t slot_count = 0;              ///< total slots in the superframe
        uint8_t allocated_control_slots = 0;  ///< advertised node count
        uint8_t layout_flags = 0;        ///< layout flags the manager announces
        uint8_t config_hash = 0;         ///< hash of the shared configuration
        uint8_t superframe_counter = 0;  ///< counter of this superframe
        uint8_t manager_priority = 0xFF;  ///< election priority of the node
        uint8_t nm_term = 0;              ///< term of the manager (0: none)
        bool has_net_time = false;        ///< beacons carry a network time
        uint32_t net_time = 0;            ///< network time of the manager
    };

    /// Coordinator callbacks. Kept to genuine collaborator operations.
    struct Host {
        /// Restore the SYNC_BEACON_TX slot demoted by expanded listening.
        std::function<void()> restore_tx_slot;
    };

    SyncBeaconService(
        std::shared_ptr<ISuperframeService> superframe_service,
        std::shared_ptr<IMessageQueueService> message_queue_service, Host host);

    /// Build and queue an original sync beacon (Network Manager only).
    Result SendSyncBeacon(const Context& ctx);

    /// Build and queue a forwarded copy of a received beacon.
    Result ForwardSyncBeacon(const SyncBeaconMessage& original_beacon,
                             uint32_t processing_delay, const Context& ctx);

    /// True if the received beacon should be forwarded in this node's state.
    bool ShouldForwardSyncBeacon(const SyncBeaconMessage& beacon,
                                 const Context& ctx) const;

    /**
     * @brief Take the change of announced counts that is waiting to be logged
     *
     * SendSyncBeacon() notes a change when the beacon it queues announces
     * other counts than the one before. The note is kept until this call so
     * that the log line can be written after the beacon is handed to the
     * radio.
     *
     * @param previous Receives the counts of the beacon before
     * @param current Receives the counts of the beacon queued last
     * @param first Receives true when no beacon was queued before
     * @return bool True when a change was waiting
     */
    bool TakeAnnouncedCountsChange(utils::ManagerCounts& previous,
                                   utils::ManagerCounts& current, bool& first);

   private:
    /// Attach a pre-send callback that stamps propagation_delay just before TX.
    void SetSyncBeaconPreSendCallback(BaseMessage& base_msg);

    std::shared_ptr<ISuperframeService> superframe_service_;
    std::shared_ptr<IMessageQueueService> message_queue_service_;
    Host host_;

    /// Counts of the original beacon queued last
    utils::ManagerCounts announced_counts_;
    /// Counts announced before announced_counts_, for the pending log line
    utils::ManagerCounts previous_counts_;
    /// Whether an original beacon was queued since this service was created
    bool has_announced_ = false;
    /// Whether the pending change is the first beacon
    bool pending_change_is_first_ = false;
    /// Whether a change of counts waits for TakeAnnouncedCountsChange()
    bool counts_change_pending_ = false;
};

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
