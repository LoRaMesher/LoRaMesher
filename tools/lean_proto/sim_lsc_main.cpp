/**
 * @file sim_lsc_main.cpp
 * @brief Runs a measured scenario of LSC twice, checks that both runs are
 * identical and writes the outcome as JSON
 *
 *   lean_proto_lsc <line10|grid25|grid25h|grid25h_fast> <seed> <out.json>
 *
 * The JSON holds the scenario and protocol constants (meta), one entry per
 * node (radio actions per slot, channel accounting, frozen residue), one per
 * message (class, requested and hand-over slot, hops, delivery), every
 * transmission, every decoded data frame and every freeze.
 * tools/lean_proto/compare_lsc.py sets them next to the bounds proven in
 * Lean (MeshProto/LSC/SimBounds.lean).
 */
#include <chrono>
#include <fstream>
#include <iostream>
#include <string>

#include "json_writer.hpp"
#include "lsc_designs.hpp"
#include "lsc_node.hpp"

namespace loramesher {
namespace lean_proto {
namespace {

void WriteNode(std::ostream& out, const NodeOutcome& n,
               const NetworkResult& result) {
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
    for (const FreezeRecord& f : result.freezes) {
        if (f.node == n.node) {
            node.Add("freeze_slot", f.slot).Add("frozen_residue", f.residue);
        }
    }
}

void WriteMessage(std::ostream& out, const MessageOutcome& m,
                  const std::string& kind, uint64_t requested) {
    JsonObject message(out);
    message.Add("message", m.message)
        .Add("kind", kind)
        .Add("src", m.src)
        .Add("dst", m.dst)
        .Add("requested", requested)
        .Add("created", m.created)
        .Add("hops", m.hops)
        .Add("delivered", m.delivered)
        .Add("delivered_slot", m.delivered_slot)
        .Add("deliveries", m.deliveries)
        .Add("misdeliveries", m.misdeliveries);
}

template <typename T, typename F>
void WriteRows(std::ostream& out, const std::vector<T>& rows, F row) {
    out << "[";
    for (size_t i = 0; i < rows.size(); ++i) {
        out << (i ? ",\n" : "\n");
        row(rows[i]);
    }
    out << "]";
}

void WriteJson(std::ostream& out, const LscDesign& design,
               const LscParams& params, uint32_t seed,
               const LspDesignedScenario& designed, const NetworkResult& result,
               bool identical, double wall_seconds) {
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
            .Add("nodes", design.Nodes())
            .Add("sink", design.sink)
            .Add("delta", design.delta)
            .Add("delta_i", design.delta_i)
            .Add("hmax", design.hmax)
            .Add("lambda_a", design.lambda_a)
            .Add("lambda_t", design.lambda_t)
            .Add("lambda_at", design.lambda_at)
            .Add("rho_a", design.rho_a)
            .Add("rho_t", design.rho_t)
            .Add("inside_hypotheses", design.inside_hypotheses)
            .Add("horizon_slots", scenario.horizon_slots)
            .Add("slot_ms", design.slot_ms)
            .Add("guard_ms", design.guard_ms)
            .Add("window_slots", design.window_slots)
            .Add("payload_bytes", design.payload_bytes)
            .Add("duty_cycle_budget", design.duty_cycle_budget)
            .Add("spreading_factor",
                 static_cast<int>(scenario.spreading_factor))
            .Add("tx_power_dbm", static_cast<int>(scenario.tx_power_dbm))
            .Add("link_snr_db", scenario.link_snr_db)
            .Add("weak_snr_db", scenario.weak_snr_db)
            .Add("capture_threshold_db", model.capture_threshold_db)
            .Add("snr_threshold_db",
                 test::sim::SnrThresholdDb(scenario.spreading_factor))
            .Add("q", params.ls.q)
            .Add("p", params.ls.p)
            .Add("g", params.ls.g)
            .Add("d", params.ls.d)
            .Add("w", params.ls.w)
            .Add("L", params.Period())
            .Add("S", params.ls.schedule)
            .Add("c1", params.c1)
            .Add("Tsw", params.ls.switch_slot)
            .Add("Tfz", params.ls.freeze_slot)
            .Add("Tb", params.ls.beacon_frames)
            .Add("Tf", params.ls.forget_time)
            .Add("Tskew", LscBootSkew(params))
            .Add("chunk", params.ls.chunk)
            .Add("Da", params.ls.alarm_deadline)
            .Add("Dt", params.ls.telemetry_deadline)
            .Add("dst_bits", params.ls.dst_bits)
            .Add("src_bits", params.ls.src_bits)
            .Add("seq_bits", params.ls.seq_bits)
            .Add("age_bits", params.ls.age_bits)
            .Add("sender_bits", params.ls.sender_bits)
            .Add("phase_bits", params.ls.phase_bits)
            .Add("tx_current_ma", model.energy.tx_current_ma)
            .Add("rx_current_ma", model.energy.rx_current_ma)
            .Add("idle_current_ma", model.energy.idle_current_ma)
            .Add("sleep_current_ma", model.energy.sleep_current_ma)
            .Add("frames", result.transmissions.size())
            .Add("data_receptions", result.receptions.size())
            .Add("learn_events", result.learns.size())
            .Add("nonconforming_frames", result.nonconforming_frames);
        std::ostream& boots = meta.Key("boot_slots");
        boots << '[';
        for (size_t i = 0; i < scenario.boot_slots.size(); ++i) {
            boots << (i ? ", " : "") << scenario.boot_slots[i];
        }
        boots << ']';
        std::ostream& links = meta.Key("links");
        links << '[';
        for (size_t i = 0; i < scenario.topology.links.size(); ++i) {
            const auto& [a, b] = scenario.topology.links[i];
            links << (i ? ", " : "") << '[' << a << ", " << b << ']';
        }
        links << ']';
        std::ostream& weak = meta.Key("weak_links");
        weak << '[';
        for (size_t i = 0; i < scenario.topology.weak_links.size(); ++i) {
            const auto& [a, b] = scenario.topology.weak_links[i];
            weak << (i ? ", " : "") << '[' << a << ", " << b << ']';
        }
        weak << ']';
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
    WriteRows(nodes, result.nodes,
              [&](const NodeOutcome& n) { WriteNode(nodes, n, result); });
    std::ostream& messages = root.Key("messages");
    WriteRows(messages, result.messages, [&](const MessageOutcome& m) {
        WriteMessage(messages, m, designed.kinds[m.message],
                     designed.requested[m.message]);
    });
    // [slot, node, message (-1: beacon), age, phase, seq, entries]
    std::ostream& tx = root.Key("tx");
    WriteRows(tx, result.transmissions, [&](const TxRecord& r) {
        tx << '[' << r.slot << ", " << r.node << ", "
           << (r.message == kBeaconMessage ? -1 : int64_t{r.message}) << ", "
           << r.age << ", " << r.phase << ", " << r.seq << ", "
           << r.entries.size() << ']';
    });
    // [slot, node, message]
    std::ostream& rx = root.Key("rx");
    WriteRows(rx, result.receptions, [&](const DeliveryRecord& r) {
        rx << '[' << r.slot << ", " << r.node << ", " << r.message << ']';
    });
    // [slot, node, residue]
    std::ostream& freezes = root.Key("freezes");
    WriteRows(freezes, result.freezes, [&](const FreezeRecord& r) {
        freezes << '[' << r.slot << ", " << r.node << ", " << r.residue << ']';
    });
}

int Run(const std::string& name, uint32_t seed, const std::string& path) {
    const LscDesign design = LscDesignNamed(name);
    const LscParams params = LscParamsOf(design);
    const LspDesignedScenario designed = LscScenarioOf(design, seed);
    const auto start = std::chrono::steady_clock::now();
    const NetworkResult first =
        RunNetwork<LscProtocol>(designed.scenario, params);
    const auto middle = std::chrono::steady_clock::now();
    const NetworkResult second =
        RunNetwork<LscProtocol>(designed.scenario, params);
    const bool identical = first.SameAs(second);
    const double wall = std::chrono::duration<double>(middle - start).count();

    std::cout << first.Report(designed.scenario);
    std::cout << "nonconforming frames: " << first.nonconforming_frames
              << ", runs identical: " << (identical ? "yes" : "NO") << ", "
              << wall << " s per run\n";

    std::ofstream out(path);
    if (!out) {
        std::cerr << "cannot write " << path << '\n';
        return 2;
    }
    WriteJson(out, design, params, seed, designed, first, identical, wall);
    out << '\n';
    return identical ? 0 : 1;
}

}  // namespace
}  // namespace lean_proto
}  // namespace loramesher

int main(int argc, char** argv) {
    if (argc != 4) {
        std::cerr
            << "usage: " << argv[0]
            << " <line10|grid25|grid25h|grid25h_fast> <seed> <out.json>\n";
        return 2;
    }
    return loramesher::lean_proto::Run(
        argv[1], static_cast<uint32_t>(std::stoul(argv[2])), argv[3]);
}
