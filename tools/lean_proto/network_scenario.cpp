/**
 * @file network_scenario.cpp
 * @brief Networks of nodes running a Lean step function on the physical
 * channel
 */
#include "network_scenario.hpp"

#include <algorithm>
#include <cstdio>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>

#include "c1_node.hpp"
#include "c2_node.hpp"
#include "lsc_node.hpp"
#include "lsp_node.hpp"

namespace loramesher {
namespace lean_proto {

namespace {

constexpr uint32_t kBandwidthHz = 125000;

double PathLossForSnr(const NetworkScenario& scenario, double snr_db) {
    const test::sim::ChannelModel model = test::sim::ChannelModel::Physical();
    return scenario.tx_power_dbm -
           (test::sim::NoiseFloorDbm(kBandwidthHz, model.noise_figure_db) +
            snr_db);
}

TxRecord MakeTxRecord(uint64_t slot, uint32_t node, const C1Header& header,
                      const Bytes& payload) {
    return {slot, node, MessageIndex(payload), header.age, node, 0};
}

TxRecord MakeTxRecord(uint64_t slot, uint32_t node, const C2Header& header,
                      const Bytes& payload) {
    if (!header.data) {
        return {slot, node, kBeaconMessage, 0, header.sender, header.phase};
    }
    return {slot,          node,        MessageIndex(payload), header.data->age,
            header.sender, header.phase};
}

TxRecord MakeTxRecord(uint64_t slot, uint32_t node, const LspHeader& header,
                      const Bytes& payload) {
    TxRecord record{slot, node, kBeaconMessage, 0, header.sender, header.phase};
    if (header.data) {
        record.message = MessageIndex(payload);
        record.age = header.data->age;
        record.seq = header.data->seq;
    }
    record.entries = header.entries;
    return record;
}

/// Most entries equal to @p kind in any @p window consecutive entries
uint64_t MaxInWindow(const std::vector<C1ActKind>& actions, size_t count,
                     uint64_t window, C1ActKind kind) {
    uint64_t in_window = 0;
    uint64_t best = 0;
    for (size_t i = 0; i < count; ++i) {
        in_window += actions[i] == kind ? 1 : 0;
        if (i >= window) {
            in_window -= actions[i - window] == kind ? 1 : 0;
        }
        best = std::max(best, in_window);
    }
    return best;
}

template <typename Node>
NodeOutcome MakeNodeOutcome(test::VirtualNetwork& network, const Node& node,
                            const NetworkScenario& scenario,
                            const std::vector<std::vector<uint32_t>>& adjacent,
                            const std::vector<TxRecord>& transmissions) {
    const test::sim::RadioStats stats = network.GetRadioStats(node.address());
    NodeOutcome out;
    out.node = node.id();
    out.boot_slot = node.boot_slot();
    out.degree = static_cast<uint32_t>(adjacent[node.id()].size());
    out.slots = scenario.horizon_slots - node.boot_slot();

    const std::vector<C1ActKind>& actions = node.actions();
    const size_t count =
        std::min<size_t>(actions.size(), static_cast<size_t>(out.slots));
    for (size_t k = 0; k < count; ++k) {
        switch (actions[k]) {
            case C1ActKind::kReceive:
                ++out.rx_slots;
                break;
            case C1ActKind::kTransmit:
                ++out.tx_slots;
                break;
            case C1ActKind::kSleep:
                ++out.sleep_slots;
                break;
        }
    }
    out.max_window_rx_slots =
        MaxInWindow(actions, count, scenario.window_slots, C1ActKind::kReceive);
    out.max_window_tx_slots = MaxInWindow(actions, count, scenario.window_slots,
                                          C1ActKind::kTransmit);

    out.receive_us = stats.TimeIn(radio::RadioState::kReceive);
    out.idle_us = stats.TimeIn(radio::RadioState::kIdle);
    out.sleep_us = stats.TimeIn(radio::RadioState::kSleep);
    out.transmit_us = stats.TimeIn(radio::RadioState::kTransmit);
    out.energy_mah = stats.energy_mah;
    out.airtime_us = stats.airtime_us;
    out.max_hour_airtime_us = stats.max_sliding_window_airtime_us;
    out.duty_cycle_violations = stats.sliding_window_violations;
    out.frames_decoded = node.frames_decoded();
    out.extra_frames = node.extra_frames();

    std::map<uint32_t, uint64_t> per_message;
    for (const TxRecord& tx : transmissions) {
        if (tx.node != node.id()) {
            continue;
        }
        if (tx.message == kBeaconMessage) {
            ++out.beacon_tx_slots;
            continue;
        }
        ++out.data_tx_slots;
        out.max_tx_per_message =
            std::max(out.max_tx_per_message, ++per_message[tx.message]);
        out.max_tx_age = std::max(out.max_tx_age, tx.age);
    }

    std::set<uint64_t> learned;
    for (const LearnEvent& learn : node.learns()) {
        learned.insert(learn.neighbour);
        const auto& mine = adjacent[node.id()];
        if (std::find(mine.begin(), mine.end(), learn.neighbour) ==
            mine.end()) {
            ++out.learned_non_neighbours;
        }
    }
    out.learned_neighbours = learned.size();
    return out;
}

}  // namespace

Topology Topology::Line(uint32_t nodes) {
    Topology topology;
    topology.nodes = nodes;
    for (uint32_t i = 0; i + 1 < nodes; ++i) {
        topology.links.emplace_back(i, i + 1);
        if (i + 2 < nodes) {
            topology.weak_links.emplace_back(i, i + 2);
        }
    }
    return topology;
}

Topology Topology::Grid(uint32_t rows, uint32_t cols) {
    Topology topology;
    topology.nodes = rows * cols;
    auto at = [cols](uint32_t r, uint32_t c) {
        return r * cols + c;
    };
    for (uint32_t r = 0; r < rows; ++r) {
        for (uint32_t c = 0; c < cols; ++c) {
            if (c + 1 < cols) {
                topology.links.emplace_back(at(r, c), at(r, c + 1));
            }
            if (r + 1 < rows) {
                topology.links.emplace_back(at(r, c), at(r + 1, c));
            }
            if (c + 2 < cols) {
                topology.weak_links.emplace_back(at(r, c), at(r, c + 2));
            }
            if (r + 2 < rows) {
                topology.weak_links.emplace_back(at(r, c), at(r + 2, c));
            }
            if (r + 1 < rows && c + 1 < cols) {
                topology.weak_links.emplace_back(at(r, c), at(r + 1, c + 1));
            }
            if (r + 1 < rows && c > 0) {
                topology.weak_links.emplace_back(at(r, c), at(r + 1, c - 1));
            }
        }
    }
    return topology;
}

std::vector<std::vector<uint32_t>> Topology::Neighbours() const {
    std::vector<std::vector<uint32_t>> adjacent(nodes);
    for (const auto& [a, b] : links) {
        adjacent[a].push_back(b);
        adjacent[b].push_back(a);
    }
    for (auto& list : adjacent) {
        std::sort(list.begin(), list.end());
    }
    return adjacent;
}

std::vector<uint32_t> Topology::HopsTo(uint32_t node) const {
    const auto adjacent = Neighbours();
    std::vector<uint32_t> hops(nodes, UINT32_MAX);
    std::deque<uint32_t> queue{node};
    hops[node] = 0;
    while (!queue.empty()) {
        const uint32_t v = queue.front();
        queue.pop_front();
        for (uint32_t u : adjacent[v]) {
            if (hops[u] == UINT32_MAX) {
                hops[u] = hops[v] + 1;
                queue.push_back(u);
            }
        }
    }
    return hops;
}

template <typename Protocol>
NetworkResult RunNetwork(const NetworkScenario& scenario,
                         const typename Protocol::Params& params) {
    using Node = SlotNode<Protocol>;
    const uint32_t count = scenario.topology.nodes;
    if (scenario.boot_slots.size() != count) {
        throw std::invalid_argument("one boot slot per node expected");
    }
    test::VirtualNetwork network;
    test::sim::ChannelModel model = test::sim::ChannelModel::Physical();
    model.duty_cycle_budget = scenario.duty_cycle_budget;
    network.SetChannelModel(model);
    test::VirtualTimeController clock(network);

    SlotTiming timing = scenario.timing;
    timing.epoch_ms = GetRTOS().getTickCount() + timing.slot_ms;

    const RadioConfig radio_config(RadioType::kSx1276, 869.9f,
                                   scenario.spreading_factor, 125.0f, 5,
                                   scenario.tx_power_dbm);
    std::vector<std::unique_ptr<Node>> nodes;
    for (uint32_t i = 0; i < count; ++i) {
        nodes.push_back(std::make_unique<Node>(
            network, i, params, timing, scenario.boot_slots[i], radio_config));
    }
    const double link_loss = PathLossForSnr(scenario, scenario.link_snr_db);
    const double weak_loss = PathLossForSnr(scenario, scenario.weak_snr_db);
    for (const auto& [a, b] : scenario.topology.links) {
        network.SetPathLoss(nodes[a]->address(), nodes[b]->address(),
                            link_loss);
    }
    for (const auto& [a, b] : scenario.topology.weak_links) {
        network.SetPathLoss(nodes[a]->address(), nodes[b]->address(),
                            weak_loss);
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

    NetworkResult result;
    result.protocol = Protocol::kName;
    const auto adjacent = scenario.topology.Neighbours();
    for (auto& node : nodes) {
        node->Stop();
        for (const Delivery& delivery : node->deliveries()) {
            result.deliveries.push_back({delivery.global_slot, node->id(),
                                         MessageIndex(delivery.payload)});
        }
        for (const auto& tx : node->transmissions()) {
            if (tx.global_slot < scenario.horizon_slots) {
                result.transmissions.push_back(MakeTxRecord(
                    tx.global_slot, node->id(), tx.header, tx.payload));
            }
            if constexpr (requires { Protocol::Conforms(tx.header, params); }) {
                if (!Protocol::Conforms(tx.header, params)) {
                    ++result.nonconforming_frames;
                }
            }
        }
        for (const DataReception& rx : node->data_receptions()) {
            result.receptions.push_back(
                {rx.global_slot, node->id(), MessageIndex(rx.payload)});
        }
        if (node->freeze()) {
            result.freezes.push_back({node->freeze()->global_slot, node->id(),
                                      node->freeze()->residue});
        }
        for (const LearnEvent& learn : node->learns()) {
            result.learns.push_back(
                {learn.global_slot, node->id(), learn.neighbour, learn.offset});
        }
    }
    std::sort(result.deliveries.begin(), result.deliveries.end());
    std::sort(result.transmissions.begin(), result.transmissions.end());
    std::sort(result.learns.begin(), result.learns.end());
    std::sort(result.receptions.begin(), result.receptions.end());
    std::sort(result.freezes.begin(), result.freezes.end());
    for (auto& node : nodes) {
        result.nodes.push_back(MakeNodeOutcome(network, *node, scenario,
                                               adjacent, result.transmissions));
    }
    result.losses = network.GetTotalLossCounters();

    for (size_t m = 0; m < scenario.messages.size(); ++m) {
        const ScenarioMessage& message = scenario.messages[m];
        MessageOutcome out;
        out.message = static_cast<uint32_t>(m);
        out.src = message.src;
        out.dst = message.dst;
        out.created = message.slot;
        out.hops = scenario.topology.HopsTo(message.dst)[message.src];
        for (const DeliveryRecord& delivery : result.deliveries) {
            if (delivery.message != m) {
                continue;
            }
            if (delivery.node != message.dst) {
                ++out.misdeliveries;
                continue;
            }
            if (out.deliveries++ == 0) {
                out.delivered = true;
                out.delivered_slot = delivery.slot;
            }
        }
        result.messages.push_back(out);
    }
    return result;
}

template NetworkResult RunNetwork<C1Protocol>(const NetworkScenario&,
                                              const C1Params&);
template NetworkResult RunNetwork<C2Protocol>(const NetworkScenario&,
                                              const C2Params&);
template NetworkResult RunNetwork<LscProtocol>(const NetworkScenario&,
                                               const LscParams&);
template NetworkResult RunNetwork<LspProtocol>(const NetworkScenario&,
                                               const LspParams&);

bool NetworkResult::SameAs(const NetworkResult& other) const {
    return protocol == other.protocol && deliveries == other.deliveries &&
           transmissions == other.transmissions && learns == other.learns &&
           receptions == other.receptions && freezes == other.freezes &&
           nonconforming_frames == other.nonconforming_frames &&
           nodes == other.nodes && messages == other.messages &&
           losses.lost == other.losses.lost &&
           losses.delivered == other.losses.delivered;
}

std::string NetworkResult::Report(const NetworkScenario& scenario) const {
    std::ostringstream out;
    char line[256];
    const double slot_s = scenario.timing.slot_ms / 1000.0;
    size_t delivered = 0;
    uint64_t worst = 0;
    for (const MessageOutcome& m : messages) {
        if (m.delivered) {
            ++delivered;
            worst = std::max(worst, m.Latency());
        }
    }
    std::snprintf(line, sizeof(line),
                  "%s %s: delivered %zu/%zu, worst latency %llu slots "
                  "(%.1f s), frames %zu, learns %zu\n",
                  scenario.name.c_str(), protocol.c_str(), delivered,
                  messages.size(), (unsigned long long)worst, worst * slot_s,
                  transmissions.size(), learns.size());
    out << line;
    out << "node boot deg rx_slots tx_slots beacons sleep rx_win airtime_s "
           "hour_air_s viol energy_mAh decoded learned\n";
    for (const NodeOutcome& n : nodes) {
        std::snprintf(
            line, sizeof(line),
            "%4u %6llu %3u %8llu %8llu %7llu %8llu %6llu %9.2f %10.2f %4llu "
            "%10.4f %7llu %7llu\n",
            n.node, (unsigned long long)n.boot_slot, n.degree,
            (unsigned long long)n.rx_slots, (unsigned long long)n.tx_slots,
            (unsigned long long)n.beacon_tx_slots,
            (unsigned long long)n.sleep_slots,
            (unsigned long long)n.max_window_rx_slots, n.airtime_us / 1e6,
            n.max_hour_airtime_us / 1e6,
            (unsigned long long)n.duty_cycle_violations, n.energy_mah,
            (unsigned long long)n.frames_decoded,
            (unsigned long long)n.learned_neighbours);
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
