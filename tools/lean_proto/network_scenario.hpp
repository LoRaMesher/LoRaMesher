/**
 * @file network_scenario.hpp
 * @brief Networks of nodes running a Lean step function (C1, C2, LSP or LSC) on
 * the physical channel, with per-node and per-message outcomes
 */
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "c1_scenario.hpp"
#include "slot_node.hpp"

namespace loramesher {
namespace lean_proto {

/**
 * @brief Who hears whom: links are decodable (link SNR), weak links are
 * below sensitivity and only add interference power; other pairs are out of
 * range
 */
struct Topology {
    uint32_t nodes = 0;
    std::vector<std::pair<uint32_t, uint32_t>> links;
    std::vector<std::pair<uint32_t, uint32_t>> weak_links;

    /// Node i hears i - 1 and i + 1; nodes two apart are weak links
    static Topology Line(uint32_t nodes);
    /// Node r * cols + c hears its 4 grid neighbours; diagonal neighbours and
    /// nodes two apart in a row or column are weak links
    static Topology Grid(uint32_t rows, uint32_t cols);

    std::vector<std::vector<uint32_t>> Neighbours() const;
    /// Hops from every node to @p node (shortest path over the links)
    std::vector<uint32_t> HopsTo(uint32_t node) const;
};

struct NetworkScenario {
    std::string name;
    Topology topology;
    SlotTiming timing;
    std::vector<uint64_t> boot_slots;  ///< One per node; node i has ID i
    std::vector<ScenarioMessage> messages;
    /// Slots [0, horizon_slots) are simulated
    uint64_t horizon_slots = 3000;
    /// Window of the listening and airtime budgets, in slots
    uint64_t window_slots = 45000;
    uint8_t spreading_factor = 7;
    int8_t tx_power_dbm = 17;
    double link_snr_db = 10.0;
    double weak_snr_db = -25.0;
    size_t payload_bytes = 8;
    /// Fraction of each hour a node may transmit (1 % or 10 % band)
    double duty_cycle_budget = 0.01;
};

/// Message index of a beacon in a TxRecord
constexpr uint32_t kBeaconMessage = 0xFFFFFFFF;

struct TxRecord {
    TxRecord(uint64_t slot_ = 0, uint32_t node_ = 0, uint32_t message_ = 0,
             uint64_t age_ = 0, uint64_t sender_ = 0, uint64_t phase_ = 0)
        : slot(slot_),
          node(node_),
          message(message_),
          age(age_),
          sender(sender_),
          phase(phase_) {}

    uint64_t slot = 0;
    uint32_t node = 0;
    uint32_t message = 0;  ///< kBeaconMessage for a beacon
    uint64_t age = 0;
    uint64_t sender = 0;
    uint64_t phase = 0;
    /// Sequence number and neighbour entries (LSP and LSC only)
    uint64_t seq = 0;
    std::vector<std::pair<uint64_t, uint64_t>> entries;

    auto operator<=>(const TxRecord&) const = default;
};

/// The residue a node froze, and when (LSP and LSC)
struct FreezeRecord {
    uint64_t slot = 0;
    uint32_t node = 0;
    uint64_t residue = 0;

    auto operator<=>(const FreezeRecord&) const = default;
};

struct LearnRecord {
    uint64_t slot = 0;
    uint32_t node = 0;
    uint64_t neighbour = 0;
    uint64_t offset = 0;

    auto operator<=>(const LearnRecord&) const = default;
};

struct NodeOutcome {
    uint32_t node = 0;
    uint64_t boot_slot = 0;
    uint32_t degree = 0;
    /// Slots from boot to the horizon, and the radio action in them
    uint64_t slots = 0;
    uint64_t rx_slots = 0;
    uint64_t tx_slots = 0;
    uint64_t data_tx_slots = 0;
    uint64_t beacon_tx_slots = 0;
    uint64_t sleep_slots = 0;
    /// Most RX slots in any window of window_slots slots
    uint64_t max_window_rx_slots = 0;
    /// Most transmit slots in any window of window_slots slots
    uint64_t max_window_tx_slots = 0;
    /// Radio accounting of the channel (from registration to the horizon)
    uint64_t receive_us = 0;
    uint64_t idle_us = 0;
    uint64_t sleep_us = 0;
    uint64_t transmit_us = 0;
    double energy_mah = 0.0;
    uint64_t airtime_us = 0;
    uint64_t max_hour_airtime_us = 0;
    uint64_t duty_cycle_violations = 0;
    uint64_t frames_decoded = 0;
    uint64_t extra_frames = 0;
    /// Most transmissions of one message by this node
    uint64_t max_tx_per_message = 0;
    uint64_t max_tx_age = 0;
    /// Distinct neighbours learned, and learn events about non-neighbours
    uint64_t learned_neighbours = 0;
    uint64_t learned_non_neighbours = 0;

    bool operator==(const NodeOutcome&) const = default;
};

struct MessageOutcome {
    uint32_t message = 0;
    uint32_t src = 0;
    uint32_t dst = 0;
    uint64_t created = 0;
    uint32_t hops = 0;
    bool delivered = false;
    uint64_t delivered_slot = 0;
    /// Deliveries at the destination and elsewhere (1 and 0 expected)
    uint32_t deliveries = 0;
    uint32_t misdeliveries = 0;

    uint64_t Latency() const { return delivered_slot - created; }

    bool operator==(const MessageOutcome&) const = default;
};

struct NetworkResult {
    std::string protocol;
    std::vector<DeliveryRecord> deliveries;
    std::vector<TxRecord> transmissions;
    std::vector<LearnRecord> learns;
    /// Every data frame decoded, at every node (slot, node, message)
    std::vector<DeliveryRecord> receptions;
    std::vector<FreezeRecord> freezes;
    /// Transmitted headers that do not conform to the frame fields of the
    /// proved instance (protocols with a Conforms check; 0 expected)
    uint64_t nonconforming_frames = 0;
    std::vector<NodeOutcome> nodes;
    std::vector<MessageOutcome> messages;
    test::sim::LossCounters losses;

    /// Everything recorded is equal (the determinism check)
    bool SameAs(const NetworkResult& other) const;

    /// Text report: per-message latency, per-node accounting, losses
    std::string Report(const NetworkScenario& scenario) const;
};

/// Runs the scenario on the fiber RTOS in virtual time
template <typename Protocol>
NetworkResult RunNetwork(const NetworkScenario& scenario,
                         const typename Protocol::Params& params);

}  // namespace lean_proto
}  // namespace loramesher
