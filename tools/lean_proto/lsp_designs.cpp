/**
 * @file lsp_designs.cpp
 * @brief The measured scenarios of LSP
 */
#include "lsp_designs.hpp"

#include <algorithm>
#include <numeric>
#include <random>
#include <stdexcept>

#include "c1_scenario.hpp"

namespace loramesher {
namespace lean_proto {

namespace {

constexpr uint64_t kAlarmDeadline = 750;       // 60 s of 80 ms slots
constexpr uint64_t kTelemetryDeadline = 7500;  // 10 min
constexpr uint64_t kTelemetryLead = 200;
constexpr uint64_t kTelemetryJitter = 400;

}  // namespace

LspDesign LspLineDesign() {
    LspDesign design;
    design.name = "line10";
    design.topology = Topology::Line(10);
    design.sink = 5;
    design.delta = 2;
    design.hmax = 5;
    design.lambda_a = 8;
    design.lambda_t = 18;
    design.lambda_at = 16;
    design.rho_a = 8;
    return design;
}

LspDesign LspGridDesign() {
    LspDesign design;
    design.name = "grid25";
    design.topology = Topology::Grid(5, 5);
    design.sink = 12;
    design.delta = 4;
    design.hmax = 4;
    design.lambda_a = 9;
    design.lambda_t = 48;
    design.lambda_at = 18;
    design.rho_a = 9;
    return design;
}

LspDesign LspHiddenGridDesign() {
    LspDesign design = LspGridDesign();
    design.name = "grid25h";
    design.link_snr_db = -4.0;
    design.weak_snr_db = -8.0;
    design.inside_hypotheses = false;
    return design;
}

LspDesign LspDesignNamed(const std::string& name) {
    if (name == "line10") {
        return LspLineDesign();
    }
    if (name == "grid25") {
        return LspGridDesign();
    }
    if (name == "grid25h") {
        return LspHiddenGridDesign();
    }
    throw std::invalid_argument("unknown LSP scenario " + name);
}

uint64_t LspBootSkew(const LspParams& params) {
    return 2 * params.Period() - 1;
}

LspParams LspParamsOf(const LspDesign& design) {
    LspParams params;  // CRT (17, 16, 3, 3, 13), S = 17, widths, chunk 4
    const uint64_t period = params.Period();
    const uint64_t skew = LspBootSkew(params);
    params.forget_time = period + 2;
    params.beacon_frames = 100;
    const uint64_t converge = 2 * params.forget_time + 4 * period + 6 +
                              uint64_t{design.Nodes()} * (2 * period + 3);
    params.freeze_slot = skew + converge;
    params.switch_slot = params.freeze_slot + skew;
    params.alarm_deadline = kAlarmDeadline;
    params.telemetry_deadline = kTelemetryDeadline;
    return params;
}

LspDesignedScenario LspScenarioOf(const LspDesign& design, uint32_t seed) {
    const LspParams params = LspParamsOf(design);
    LspDesignedScenario out;
    NetworkScenario& scenario = out.scenario;
    scenario.name = design.name;
    scenario.topology = design.topology;
    scenario.timing.slot_ms = design.slot_ms;
    scenario.timing.guard_ms = design.guard_ms;
    scenario.horizon_slots = design.horizon;
    scenario.window_slots = design.window_slots;
    scenario.payload_bytes = design.payload_bytes;
    scenario.link_snr_db = design.link_snr_db;
    scenario.weak_snr_db = design.weak_snr_db;
    scenario.duty_cycle_budget = design.duty_cycle_budget;

    const uint64_t period = params.Period();
    std::mt19937 random(seed);
    std::uniform_int_distribution<uint64_t> boot(0, 2 * period - 1);
    std::uniform_int_distribution<uint64_t> jitter(0, kTelemetryJitter - 1);
    for (uint32_t v = 0; v < design.Nodes(); ++v) {
        scenario.boot_slots.push_back(boot(random));
    }

    const std::vector<uint32_t> hops = design.topology.HopsTo(design.sink);
    std::vector<uint32_t> order(design.Nodes());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
        return hops[a] != hops[b] ? hops[a] > hops[b] : a > b;
    });

    auto add = [&](uint64_t requested, uint32_t src, bool alarm) {
        const uint64_t slot =
            LspHandOverSlot(requested, scenario.boot_slots[src], alarm);
        scenario.messages.push_back({slot, src, design.sink});
        out.kinds.push_back(alarm ? "alarm" : "telemetry");
        out.requested.push_back(requested);
    };

    // L slots after the latest possible agreement, 2L - 1 + Tsw
    const uint64_t first = LspBootSkew(params) + params.switch_slot + period;
    for (uint32_t round = 0; round < 2; ++round) {
        const uint64_t burst = first + round * design.burst_gap;
        for (uint32_t v = 0; v < design.Nodes(); ++v) {
            if (v != design.sink) {
                add(burst - kTelemetryLead + jitter(random), v, false);
            }
        }
        for (uint32_t i = 0; i < design.lambda_a; ++i) {
            // round 0: one alarm from each of the farthest nodes; round 1:
            // all from the farthest node
            add(burst, round == 0 ? order[i] : order[0], true);
        }
    }
    return out;
}

}  // namespace lean_proto
}  // namespace loramesher
