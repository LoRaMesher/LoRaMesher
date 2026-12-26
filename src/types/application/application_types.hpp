/**
 * @file application_types.hpp
 * @brief Data structures for application layer interface
 */

#pragma once

#include <cstdint>
#include <functional>
#include <vector>
#include "types/messages/base_header.hpp"
#include "types/protocols/lora_mesh/protocol_state.hpp"
#include "utils/compat/span.hpp"

namespace loramesher {

/**
 * @brief Raw routing table entry for application access
 */
struct RouteEntry {
    AddressType destination;  ///< Destination node address
    AddressType next_hop;     ///< Next hop address for reaching destination
    uint8_t hop_count;        ///< Number of hops to destination
    uint8_t link_quality;     ///< Link quality metric (0-255)
    uint32_t last_seen_ms;    ///< Milliseconds since route was last updated
    bool is_valid;            ///< Whether route is currently valid
    uint8_t capabilities =
        0;  ///< Node capabilities bitmap (NodeCapabilities flags)
    bool is_network_manager =
        false;  ///< Whether this node is the network manager
    float last_rssi =
        0.0f;  ///< Last RSSI for direct neighbors (dBm), 0 = unknown
    float last_snr = 0.0f;  ///< Last SNR for direct neighbors (dB), 0 = unknown
};

/**
 * @brief Network status information for application access
 */
struct NetworkStatus {
    loramesher::types::protocols::lora_mesh::ProtocolState
        current_state;                 ///< Current protocol state
    AddressType network_manager;       ///< Network manager address
    uint16_t current_slot;             ///< Current slot number
    bool is_synchronized;              ///< Whether node is synchronized
    uint32_t time_since_last_sync_ms;  ///< Time since last sync beacon
    size_t connected_nodes;            ///< Number of known nodes in network
};

/**
 * @brief Progress of the library's long-lived tasks
 *
 * Each counter increases once per pass of the task's own loop and wraps at
 * 2^32. A task whose counter stands still between two readings that are
 * further apart than its longest wait is not running its loop. The protocol
 * task passes at least every 100 ms and the superframe task at least once
 * per slot while the protocol runs. The radio event task passes once per
 * radio interrupt, and at least once per second while the task watchdog
 * switch is on and the radio is not asleep. No counter advances while the
 * protocol is stopped or paused, or while the MCU sleeps.
 * Reported by LoraMesher::GetTaskHealth().
 */
struct TaskHealth {
    uint32_t protocol_task_loops = 0;    ///< Loop passes of the protocol task
    uint32_t superframe_task_loops = 0;  ///< Loop passes of the superframe task
    uint32_t radio_task_loops = 0;  ///< Loop passes of the radio event task

    /// Whether the task was under the task watchdog at its last loop pass
    bool protocol_task_watched = false;
    bool superframe_task_watched = false;  ///< Same, superframe task
    bool radio_task_watched = false;       ///< Same, radio event task

    /// Whether the task watchdog switch is on (Builder::withTaskWatchdog())
    bool watchdog_enabled = false;
    /// Whether the tasks are asked to subscribe. False with the switch on
    /// when the live superframe needs a longer timeout than the platform's
    bool watchdog_active = false;
    /// Shortest watchdog timeout the live configuration needs, in ms. Also
    /// reported with the switch off, once the node has started
    uint32_t watchdog_required_timeout_ms = 0;
    /// Timeout the platform's task watchdog runs with, as stated to the
    /// builder or as the SDK was built, in ms. 0 when not known
    uint32_t watchdog_platform_timeout_ms = 0;

    /// Time since the superframe schedule last started a slot, in ms. Stays
    /// below one slot while the schedule runs. 0 while the node is stopped
    uint32_t time_since_last_slot_ms = 0;
    /// The same time in whole superframes: 0 while the schedule runs. The
    /// task watchdog does not see a schedule that stopped firing, because
    /// the superframe task keeps looping. An application can check this
    /// figure instead
    uint32_t superframes_since_last_slot = 0;
};

/**
 * @brief A stretch of the schedule in which this node is silent
 *
 * The node neither transmits nor listens on the mesh channel in it: every
 * slot of the stretch is a SLEEP slot of this node. Times are in
 * milliseconds. Reported by LoraMesher::GetNextSilentWindow().
 */
struct SilentWindow {
    /// Time from the call to the start of the window (0: it is open now)
    uint32_t time_until_start_ms = 0;
    /// Length of the window; everything must be finished when it ends
    uint32_t duration_ms = 0;
    /// A transmission of the airtime given in the call may start at the
    /// start of the window or up to this long after it, and still ends
    /// inside the window
    uint32_t start_slack_ms = 0;
    /// Start of the window on the library clock (os::RTOS::getTickCount())
    uint32_t start_ms = 0;
    /// First SLEEP slot of the window, as a slot number in the superframe.
    /// For a window that is open it is the slot in progress
    uint16_t first_slot = 0;
    /// Number of consecutive SLEEP slots from first_slot to the next active
    /// slot
    uint16_t slot_count = 0;
    /// Margin kept clear at both ends of the SLEEP slots
    uint32_t guard_ms = 0;
    /// True if the window lies in the sleep band of the superframe, where
    /// no node of the network has an active slot. False for SLEEP slots that
    /// only this node has (other nodes may transmit in them)
    bool network_wide = false;
    /// LoraMesher::GetSilentWindowGeneration() when the window was reported
    uint32_t generation = 0;
    /// Superframe length when the window was reported
    uint32_t superframe_ms = 0;
    /// Start of the superframe on the library clock when the window was
    /// reported
    uint32_t schedule_origin_ms = 0;
};

/**
 * @brief Simple data callback type for application layer
 *
 * @note Recommendation: Forward to separate task for processing
 */
using DataReceivedCallback =
    std::function<void(AddressType source, const std::vector<uint8_t>& data)>;

/**
 * @brief Message delivered to the application, with its routing metadata
 */
struct ReceivedData {
    AddressType source = 0;  ///< Originating node
    /// This node's address, a group address (IsGroupAddress()) or broadcast
    AddressType dest = 0;
    uint8_t seq = 0;   ///< Sender's sequence number in the stream to @c dest
    uint8_t hops = 0;  ///< Hops travelled (1 for a direct neighbour)
    /// Payload bytes; valid only during the callback, copy them to keep them
    std::span<const uint8_t> payload;
};

/**
 * @brief Data callback type that also reports the message metadata
 *
 * @note Recommendation: Forward to separate task for processing
 */
using DataReceivedExCallback = std::function<void(const ReceivedData& message)>;

}  // namespace loramesher