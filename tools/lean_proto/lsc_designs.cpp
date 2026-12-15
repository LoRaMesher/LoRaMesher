/**
 * @file lsc_designs.cpp
 * @brief The measured scenarios of LSC
 */
#include "lsc_designs.hpp"

#include <algorithm>
#include <numeric>
#include <random>
#include <stdexcept>

namespace loramesher {
namespace lean_proto {

namespace {

constexpr uint64_t kAlarmDeadline = 480;       // 60 s of 125 ms slots
constexpr uint64_t kTelemetryDeadline = 4800;  // 10 min
constexpr uint64_t kTelemetryLead = 200;
constexpr uint64_t kTelemetryJitter = 400;

}  // namespace

LscDesign LscLineDesign() {
    LscDesign design;
    design.name = "line10";
    design.topology = Topology::Line(10);
    design.sink = 5;
    design.delta = 2;
    design.delta_i = 2;
    design.hmax = 5;
    design.lambda_a = 4;
    design.lambda_t = 9;
    design.lambda_at = 4;
    design.rho_a = 4;
    return design;
}

LscDesign LscGridDesign() {
    LscDesign design;
    design.name = "grid25";
    design.topology = Topology::Grid(5, 5);
    design.sink = 12;
    design.delta = 4;
    design.delta_i = 4;
    design.hmax = 4;
    design.lambda_a = 5;
    design.lambda_t = 24;
    design.lambda_at = 5;
    design.rho_a = 5;
    return design;
}

LscDesign LscHiddenGridDesign() {
    LscDesign design = LscGridDesign();
    design.name = "grid25h";
    design.link_snr_db = -4.0;
    design.weak_snr_db = -8.0;
    design.delta_i = 12;
    design.pattern = kLscPattern12;
    return design;
}

LscDesign LscHiddenGridFastDesign() {
    LscDesign design = LscHiddenGridDesign();
    design.name = "grid25h_fast";
    design.delta_i = 4;
    design.pattern = kLscPattern4;
    design.inside_hypotheses = false;
    return design;
}

LscDesign LscDesignNamed(const std::string& name) {
    for (const LscDesign& design :
         {LscLineDesign(), LscGridDesign(), LscHiddenGridDesign(),
          LscHiddenGridFastDesign()}) {
        if (design.name == name) {
            return design;
        }
    }
    throw std::invalid_argument("unknown LSC scenario " + name);
}

uint64_t LscBootSkew(const LscParams& params) {
    return 2 * params.Period() - 1;
}

uint64_t LscConvergeSlots(uint64_t period, uint64_t nodes) {
    return (6 * period + 12) + nodes * (3 * period + 4) + 3 * period + 3;
}

LscParams LscParamsOf(const LscDesign& design) {
    LscParams params;
    LspParams& ls = params.ls;
    ls.q = design.pattern.q;
    ls.p = design.pattern.p;
    ls.g = design.pattern.g;
    ls.d = design.pattern.d;
    ls.w = design.pattern.w;
    ls.schedule = 21;
    params.c1 = 4;
    ls.chunk = params.c1 + params.c1 * params.c1;
    ls.sender_bits = 8;
    ls.phase_bits = 9;
    const uint64_t period = params.Period();
    const uint64_t skew = LscBootSkew(params);
    ls.forget_time = period + 2;
    ls.beacon_frames = 100;
    ls.freeze_slot = skew + LscConvergeSlots(period, design.Nodes());
    ls.switch_slot = ls.freeze_slot + skew;
    ls.alarm_deadline = kAlarmDeadline;
    ls.telemetry_deadline = kTelemetryDeadline;
    return params;
}

uint64_t LscFirstTraffic(const LscDesign& design) {
    const LscParams params = LscParamsOf(design);
    return LscBootSkew(params) + params.ls.switch_slot + params.Period();
}

uint64_t LscHorizon(const LscDesign& design) {
    return LscFirstTraffic(design) + design.burst_gap + kTelemetryDeadline +
           kTelemetryJitter;
}

LspDesignedScenario LscScenarioOf(const LscDesign& design, uint32_t seed) {
    const LscParams params = LscParamsOf(design);
    LspDesignedScenario out;
    NetworkScenario& scenario = out.scenario;
    scenario.name = design.name;
    scenario.topology = design.topology;
    scenario.timing.slot_ms = design.slot_ms;
    scenario.timing.guard_ms = design.guard_ms;
    scenario.horizon_slots = LscHorizon(design);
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

    const uint64_t first = LscFirstTraffic(design);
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
