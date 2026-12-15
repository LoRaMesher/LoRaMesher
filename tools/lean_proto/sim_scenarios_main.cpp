/**
 * @file sim_scenarios_main.cpp
 * @brief Runs a measured scenario of C1 or C2 twice, checks that both runs
 * are identical and writes the outcome as JSON
 *
 *   lean_proto_scenarios <line10|grid25> <c1|c2> <seed> <out.json>
 *
 * The JSON holds the scenario and protocol constants (meta), one entry per
 * node (radio actions per slot, channel accounting) and one per message
 * (creation, hops, delivery). tools/lean_proto/compare_bounds.py sets them
 * next to the bounds proven in Lean.
 */
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "c1_node.hpp"
#include "c2_node.hpp"
#include "sim_designs.hpp"

namespace loramesher {
namespace lean_proto {
namespace {

/// Writes one JSON object member per call, comma separated
class JsonObject {
   public:
    explicit JsonObject(std::ostream& out) : out_(out) { out_ << '{'; }

    ~JsonObject() { out_ << '}'; }

    template <typename T>
    JsonObject& Add(const std::string& key, const T& value) {
        Key(key);
        out_ << value;
        return *this;
    }

    JsonObject& Add(const std::string& key, double value) {
        Key(key);
        char text[64];
        std::snprintf(text, sizeof(text), "%.9g", value);
        out_ << text;
        return *this;
    }

    JsonObject& Add(const std::string& key, bool value) {
        Key(key);
        out_ << (value ? "true" : "false");
        return *this;
    }

    JsonObject& Add(const std::string& key, const std::string& value) {
        Key(key);
        out_ << '"' << value << '"';
        return *this;
    }

    JsonObject& Add(const std::string& key, const char* value) {
        return Add(key, std::string(value));
    }

    /// Starts a member whose value the caller writes
    std::ostream& Key(const std::string& key) {
        if (!first_) {
            out_ << ", ";
        }
        first_ = false;
        out_ << '"' << key << "\": ";
        return out_;
    }

   private:
    std::ostream& out_;
    bool first_ = true;
};

void WriteNode(std::ostream& out, const NodeOutcome& n) {
    JsonObject node(out);
    node.Add("node", n.node)
        .Add("boot_slot", n.boot_slot)
        .Add("degree", n.degree)
        .Add("slots", n.slots)
        .Add("rx_slots", n.rx_slots)
        .Add("tx_slots", n.tx_slots)
        .Add("data_tx_slots", n.data_tx_slots)
        .Add("beacon_tx_slots", n.beacon_tx_slots)
        .Add("sleep_slots", n.sleep_slots)
        .Add("max_window_rx_slots", n.max_window_rx_slots)
        .Add("max_window_tx_slots", n.max_window_tx_slots)
        .Add("receive_us", n.receive_us)
        .Add("idle_us", n.idle_us)
        .Add("sleep_us", n.sleep_us)
        .Add("transmit_us", n.transmit_us)
        .Add("energy_mah", n.energy_mah)
        .Add("airtime_us", n.airtime_us)
        .Add("max_hour_airtime_us", n.max_hour_airtime_us)
        .Add("duty_cycle_violations", n.duty_cycle_violations)
        .Add("frames_decoded", n.frames_decoded)
        .Add("extra_frames", n.extra_frames)
        .Add("max_tx_per_message", n.max_tx_per_message)
        .Add("max_tx_age", n.max_tx_age)
        .Add("learned_neighbours", n.learned_neighbours)
        .Add("learned_non_neighbours", n.learned_non_neighbours);
}

void WriteMessage(std::ostream& out, const MessageOutcome& m,
                  const std::string& kind) {
    JsonObject message(out);
    message.Add("message", m.message)
        .Add("kind", kind)
        .Add("src", m.src)
        .Add("dst", m.dst)
        .Add("created", m.created)
        .Add("hops", m.hops)
        .Add("delivered", m.delivered)
        .Add("delivered_slot", m.delivered_slot)
        .Add("deliveries", m.deliveries)
        .Add("misdeliveries", m.misdeliveries);
}

void WriteJson(std::ostream& out, const Design& design, const C2Params& c2,
               uint32_t seed, const DesignedScenario& designed,
               const NetworkResult& result, bool identical,
               double wall_seconds) {
    const NetworkScenario& scenario = designed.scenario;
    const test::sim::ChannelModel model = test::sim::ChannelModel::Physical();
    JsonObject root(out);
    {
        std::ostream& meta_out = root.Key("meta");
        JsonObject meta(meta_out);
        meta.Add("scenario", design.name)
            .Add("protocol", result.protocol)
            .Add("seed", seed)
            .Add("runs", 2)
            .Add("runs_identical", identical)
            .Add("wall_seconds_per_run", wall_seconds)
            .Add("nodes", design.topology.nodes)
            .Add("sink", design.sink)
            .Add("delta", design.delta)
            .Add("hmax", design.hmax)
            .Add("rho", design.rho)
            .Add("telemetry_rounds", design.telemetry_rounds)
            .Add("round_period", design.round_period)
            .Add("alarms", design.alarms)
            .Add("horizon_slots", design.horizon)
            .Add("slot_ms", design.slot_ms)
            .Add("guard_ms", design.guard_ms)
            .Add("window_slots", design.window_slots)
            .Add("payload_bytes", design.payload_bytes)
            .Add("spreading_factor",
                 static_cast<int>(scenario.spreading_factor))
            .Add("tx_power_dbm", static_cast<int>(scenario.tx_power_dbm))
            .Add("link_snr_db", scenario.link_snr_db)
            .Add("weak_snr_db", scenario.weak_snr_db)
            .Add("p", c2.core.p)
            .Add("d", c2.core.d)
            .Add("w", c2.core.w)
            .Add("L", c2.Period())
            .Add("D", c2.core.deadline)
            .Add("Tb", c2.beacon_period)
            .Add("Td", c2.discovery_period)
            .Add("Tf", c2.forget_time)
            .Add("c", c2.listen_blocks)
            .Add("tDisc", c2.DiscoveryTime())
            .Add("Lambda", design.Live())
            .Add("H", design.Hop())
            .Add("dst_bits", c2.core.dst_bits)
            .Add("src_bits", c2.core.src_bits)
            .Add("seq_bits", c2.core.seq_bits)
            .Add("age_bits", c2.core.age_bits)
            .Add("sender_bits", c2.sender_bits)
            .Add("phase_bits", c2.phase_bits)
            .Add("tx_current_ma", model.energy.tx_current_ma)
            .Add("rx_current_ma", model.energy.rx_current_ma)
            .Add("idle_current_ma", model.energy.idle_current_ma)
            .Add("sleep_current_ma", model.energy.sleep_current_ma)
            .Add("duty_cycle_budget", model.duty_cycle_budget)
            .Add("frames", result.transmissions.size())
            .Add("learn_events", result.learns.size());
        std::ostream& boots = meta.Key("boot_slots");
        boots << '[';
        for (size_t i = 0; i < scenario.boot_slots.size(); ++i) {
            boots << (i ? ", " : "") << scenario.boot_slots[i];
        }
        boots << ']';
        std::ostream& losses_out = meta.Key("losses");
        JsonObject losses(losses_out);
        for (size_t c = 0;
             c < static_cast<size_t>(test::sim::LossCause::kCount); ++c) {
            losses.Add(
                test::sim::LossCauseName(static_cast<test::sim::LossCause>(c)),
                result.losses.lost[c]);
        }
        losses.Add("delivered", result.losses.delivered);
    }
    std::ostream& nodes = root.Key("nodes");
    nodes << "[\n";
    for (size_t i = 0; i < result.nodes.size(); ++i) {
        nodes << (i ? ",\n" : "");
        WriteNode(nodes, result.nodes[i]);
    }
    nodes << "]";
    std::ostream& messages = root.Key("messages");
    messages << "[\n";
    for (size_t i = 0; i < result.messages.size(); ++i) {
        messages << (i ? ",\n" : "");
        WriteMessage(messages, result.messages[i], designed.kinds[i]);
    }
    messages << "]";
}

template <typename Protocol>
int RunScenario(const Design& design, const typename Protocol::Params& params,
                const C2Params& c2, uint32_t seed, const std::string& path) {
    const DesignedScenario designed = ScenarioOf(design, seed);
    const auto start = std::chrono::steady_clock::now();
    const NetworkResult first = RunNetwork<Protocol>(designed.scenario, params);
    const auto middle = std::chrono::steady_clock::now();
    const NetworkResult second =
        RunNetwork<Protocol>(designed.scenario, params);
    const bool identical = first.SameAs(second);
    const double wall = std::chrono::duration<double>(middle - start).count();

    std::cout << first.Report(designed.scenario);
    std::cout << "runs identical: " << (identical ? "yes" : "NO") << ", "
              << wall << " s per run\n";

    std::ofstream out(path);
    if (!out) {
        std::cerr << "cannot write " << path << '\n';
        return 2;
    }
    WriteJson(out, design, c2, seed, designed, first, identical, wall);
    out << '\n';
    return identical ? 0 : 1;
}

}  // namespace
}  // namespace lean_proto
}  // namespace loramesher

int main(int argc, char** argv) {
    using namespace loramesher::lean_proto;
    if (argc != 5) {
        std::cerr << "usage: " << argv[0]
                  << " <line10|grid25> <c1|c2> <seed> <out.json>\n";
        return 2;
    }
    const Design design = DesignNamed(argv[1]);
    const std::string protocol = argv[2];
    const uint32_t seed = static_cast<uint32_t>(std::stoul(argv[3]));
    const C2Params c2 = C2ParamsOf(design);
    if (protocol == "c1") {
        return RunScenario<C1Protocol>(design, C1ParamsOf(design), c2, seed,
                                       argv[4]);
    }
    if (protocol == "c2") {
        return RunScenario<C2Protocol>(design, c2, c2, seed, argv[4]);
    }
    std::cerr << "unknown protocol " << protocol << '\n';
    return 2;
}
