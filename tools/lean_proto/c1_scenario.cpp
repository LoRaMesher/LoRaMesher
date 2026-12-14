/**
 * @file c1_scenario.cpp
 * @brief Line networks of C1 nodes on the physical channel
 */
#include "c1_scenario.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>

namespace loramesher {
namespace lean_proto {

namespace {

constexpr uint32_t kBandwidthHz = 125000;

double PathLossForSnr(const LineScenario& scenario, double snr_db) {
    const test::sim::ChannelModel model = test::sim::ChannelModel::Physical();
    return scenario.tx_power_dbm -
           (test::sim::NoiseFloorDbm(kBandwidthHz, model.noise_figure_db) +
            snr_db);
}

NodeReport MakeNodeReport(test::VirtualNetwork& network, const C1Node& node) {
    const test::sim::RadioStats stats = network.GetRadioStats(node.address());
    NodeReport report;
    report.node = node.id();
    report.boot_slot = node.boot_slot();
    report.tx_frames = stats.Tx(true).frames;
    report.rx_frames = stats.Rx(true).frames;
    report.airtime_us = stats.airtime_us;
    report.max_hour_airtime_us = stats.max_sliding_window_airtime_us;
    report.duty_cycle_violations = stats.sliding_window_violations;
    report.energy_mah = stats.energy_mah;
    report.extra_frames = node.extra_frames();
    std::map<std::pair<uint64_t, uint64_t>, uint64_t> per_message;
    for (const Transmission& tx : node.transmissions()) {
        uint64_t& count = per_message[{tx.header.src, tx.header.seq}];
        report.max_tx_per_message =
            std::max(report.max_tx_per_message, ++count);
    }
    return report;
}

}  // namespace

Bytes MessagePayload(uint32_t index, size_t size) {
    Bytes payload(std::max<size_t>(size, 4), 0xA5);
    payload[0] = 'C';
    payload[1] = '1';
    payload[2] = static_cast<uint8_t>(index >> 8);
    payload[3] = static_cast<uint8_t>(index);
    return payload;
}

uint32_t MessageIndex(const Bytes& payload) {
    if (payload.size() < 4 || payload[0] != 'C' || payload[1] != '1') {
        throw std::invalid_argument("not a scenario payload");
    }
    return (uint32_t{payload[2]} << 8) | payload[3];
}

LineResult RunLine(const LineScenario& scenario) {
    const size_t count = scenario.boot_slots.size();
    test::VirtualNetwork network;
    network.SetChannelModel(test::sim::ChannelModel::Physical());
    test::VirtualTimeController clock(network);

    SlotTiming timing = scenario.timing;
    timing.epoch_ms = GetRTOS().getTickCount() + timing.slot_ms;

    const RadioConfig radio_config(RadioType::kSx1276, 869.9f,
                                   scenario.spreading_factor, 125.0f, 5,
                                   scenario.tx_power_dbm);
    std::vector<std::unique_ptr<C1Node>> nodes;
    for (uint32_t i = 0; i < count; ++i) {
        nodes.push_back(std::make_unique<C1Node>(network, i, scenario.params,
                                                 timing, scenario.boot_slots[i],
                                                 radio_config));
    }
    const double neighbour_loss =
        PathLossForSnr(scenario, scenario.neighbour_snr_db);
    const double two_hop_loss =
        PathLossForSnr(scenario, scenario.two_hop_snr_db);
    for (uint32_t i = 0; i + 1 < count; ++i) {
        network.SetPathLoss(nodes[i]->address(), nodes[i + 1]->address(),
                            neighbour_loss);
        if (i + 2 < count) {
            network.SetPathLoss(nodes[i]->address(), nodes[i + 2]->address(),
                                two_hop_loss);
        }
    }

    for (size_t m = 0; m < scenario.messages.size(); ++m) {
        const ScenarioMessage& message = scenario.messages[m];
        nodes.at(message.src)
            ->Inject(message.slot, message.dst,
                     MessagePayload(static_cast<uint32_t>(m),
                                    scenario.payload_bytes));
    }
    for (auto& node : nodes) {
        node->Start();
    }
    // Run to the start of slot horizon_slots: recv of the last slot has run
    clock.AdvanceTime(
        static_cast<uint32_t>((scenario.horizon_slots + 1) * timing.slot_ms));

    LineResult result;
    for (auto& node : nodes) {
        node->Stop();
        for (const Delivery& delivery : node->deliveries()) {
            result.deliveries.push_back({delivery.global_slot, node->id(),
                                         MessageIndex(delivery.payload)});
        }
        for (const Transmission& tx : node->transmissions()) {
            result.transmissions.push_back({tx.global_slot, node->id(),
                                            MessageIndex(tx.payload),
                                            tx.header.age});
        }
        result.nodes.push_back(MakeNodeReport(network, *node));
    }
    result.losses = network.GetTotalLossCounters();
    std::sort(result.deliveries.begin(), result.deliveries.end());
    std::sort(result.transmissions.begin(), result.transmissions.end());
    return result;
}

std::string LineResult::Report(const LineScenario& scenario) const {
    std::ostringstream out;
    char line[200];
    const double slot_s = scenario.timing.slot_ms / 1000.0;
    out << "message src dst created delivered latency_slots latency_s hops\n";
    size_t delivered = 0;
    for (size_t m = 0; m < scenario.messages.size(); ++m) {
        const ScenarioMessage& message = scenario.messages[m];
        auto it = std::find_if(
            deliveries.begin(), deliveries.end(), [&](const DeliveryRecord& d) {
                return d.message == m && d.node == message.dst;
            });
        const uint32_t hops = message.src > message.dst
                                  ? message.src - message.dst
                                  : message.dst - message.src;
        if (it == deliveries.end()) {
            std::snprintf(line, sizeof(line),
                          "%7zu %3u %3u %7llu         -   "
                          "          -         - %4u\n",
                          m, message.src, message.dst,
                          (unsigned long long)message.slot, hops);
        } else {
            ++delivered;
            const uint64_t latency = it->slot - message.slot;
            std::snprintf(line, sizeof(line),
                          "%7zu %3u %3u %7llu %9llu %13llu %9.1f %4u\n", m,
                          message.src, message.dst,
                          (unsigned long long)message.slot,
                          (unsigned long long)it->slot,
                          (unsigned long long)latency, latency * slot_s, hops);
        }
        out << line;
    }
    std::snprintf(line, sizeof(line),
                  "delivered %zu/%zu, deliveries in total %zu, frames %zu\n",
                  delivered, scenario.messages.size(), deliveries.size(),
                  transmissions.size());
    out << line;
    out << "node boot tx_frames rx_frames airtime_ms max_hour_airtime_ms "
           "duty_violations energy_mAh max_tx_per_msg\n";
    for (const NodeReport& node : nodes) {
        std::snprintf(
            line, sizeof(line),
            "%4u %4llu %9llu %9llu %10.1f %19.1f %15llu %10.4f "
            "%14llu\n",
            node.node, (unsigned long long)node.boot_slot,
            (unsigned long long)node.tx_frames,
            (unsigned long long)node.rx_frames, node.airtime_us / 1000.0,
            node.max_hour_airtime_us / 1000.0,
            (unsigned long long)node.duty_cycle_violations, node.energy_mah,
            (unsigned long long)node.max_tx_per_message);
        out << line;
    }
    out << "losses:";
    for (size_t c = 0; c < static_cast<size_t>(test::sim::LossCause::kCount);
         ++c) {
        out << ' '
            << test::sim::LossCauseName(static_cast<test::sim::LossCause>(c))
            << '=' << losses.lost[c];
    }
    out << " delivered=" << losses.delivered << '\n';
    return out.str();
}

}  // namespace lean_proto
}  // namespace loramesher
