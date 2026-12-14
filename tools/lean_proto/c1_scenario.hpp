/**
 * @file c1_scenario.hpp
 * @brief Line networks of C1 nodes on the physical channel
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "c1_node.hpp"

namespace loramesher {
namespace lean_proto {

/// An application message: created at global slot @p slot at node @p src
struct ScenarioMessage {
    uint64_t slot = 0;
    uint32_t src = 0;
    uint32_t dst = 0;
};

/**
 * @brief A line of nodes: node i hears only i - 1 and i + 1; nodes two
 * apart are below sensitivity and still add interference power
 */
struct LineScenario {
    C1Params params;
    SlotTiming timing;
    std::vector<uint64_t> boot_slots;  ///< One per node; node i has ID i
    std::vector<ScenarioMessage> messages;
    uint64_t horizon_slots = 3000;
    uint8_t spreading_factor = 7;
    int8_t tx_power_dbm = 17;
    double neighbour_snr_db = 10.0;
    double two_hop_snr_db = -25.0;
    size_t payload_bytes = 10;
};

struct DeliveryRecord {
    uint64_t slot = 0;
    uint32_t node = 0;
    uint32_t message = 0;

    auto operator<=>(const DeliveryRecord&) const = default;
};

struct TransmissionRecord {
    uint64_t slot = 0;
    uint32_t node = 0;
    uint32_t message = 0;
    uint64_t age = 0;

    auto operator<=>(const TransmissionRecord&) const = default;
};

struct NodeReport {
    uint32_t node = 0;
    uint64_t boot_slot = 0;
    uint64_t tx_frames = 0;
    uint64_t rx_frames = 0;
    uint64_t airtime_us = 0;
    uint64_t max_hour_airtime_us = 0;
    uint64_t duty_cycle_violations = 0;
    double energy_mah = 0.0;
    uint64_t extra_frames = 0;
    /// Most transmissions of one message by this node
    uint64_t max_tx_per_message = 0;
};

struct LineResult {
    std::vector<DeliveryRecord> deliveries;
    std::vector<TransmissionRecord> transmissions;
    std::vector<NodeReport> nodes;
    test::sim::LossCounters losses;

    /// Text report: per-message delivery and latency, per-node accounting
    std::string Report(const LineScenario& scenario) const;
};

/// Runs the scenario on the fiber RTOS in virtual time
LineResult RunLine(const LineScenario& scenario);

/// Payload of message @p index: its index and filler bytes
Bytes MessagePayload(uint32_t index, size_t size);
/// Index of the message carried by @p payload
uint32_t MessageIndex(const Bytes& payload);

}  // namespace lean_proto
}  // namespace loramesher
