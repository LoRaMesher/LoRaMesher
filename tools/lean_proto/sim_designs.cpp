/**
 * @file sim_designs.cpp
 * @brief The measured scenarios of C1 and C2
 */
#include "sim_designs.hpp"

#include <algorithm>
#include <numeric>
#include <random>
#include <stdexcept>

namespace loramesher {
namespace lean_proto {

namespace {

constexpr uint64_t kDstBits = 16;
constexpr uint64_t kSrcBits = 16;
constexpr uint64_t kSeqBits = 16;
constexpr uint64_t kAgeBits = 24;
constexpr uint64_t kSenderBits = 16;
constexpr uint64_t kPhaseBits = 8;

}  // namespace

Design LineDesign() {
    Design design;
    design.name = "line10";
    design.topology = Topology::Line(10);
    design.delta = 2;
    design.hmax = 9;
    design.p = 31;
    design.w = 9;
    design.round_period = 40000;
    design.horizon = 82000;
    return design;
}

Design GridDesign() {
    Design design;
    design.name = "grid25";
    design.topology = Topology::Grid(5, 5);
    design.delta = 4;
    design.hmax = 8;
    design.p = 43;
    design.w = 17;
    design.round_period = 100000;
    design.horizon = 204000;
    return design;
}

Design DesignNamed(const std::string& name) {
    if (name == "line10") {
        return LineDesign();
    }
    if (name == "grid25") {
        return GridDesign();
    }
    throw std::invalid_argument("unknown scenario " + name);
}

C1Params C1ParamsOf(const Design& design) {
    C1Params params;
    params.p = design.p;
    params.d = design.d;
    params.w = design.w;
    params.deadline = design.Deadline();
    params.dst_bits = kDstBits;
    params.src_bits = kSrcBits;
    params.seq_bits = kSeqBits;
    params.age_bits = kAgeBits;
    return params;
}

C2Params C2ParamsOf(const Design& design) {
    C2Params params;
    params.core = C1ParamsOf(design);
    params.sender_bits = kSenderBits;
    params.phase_bits = kPhaseBits;
    params.beacon_period = design.BeaconPeriod();
    params.discovery_period = design.DiscoveryPeriod();
    params.forget_time = design.ForgetTime();
    params.listen_blocks = design.w;
    return params;
}

DesignedScenario ScenarioOf(const Design& design, uint32_t seed) {
    DesignedScenario out;
    NetworkScenario& scenario = out.scenario;
    scenario.name = design.name;
    scenario.topology = design.topology;
    scenario.timing.slot_ms = design.slot_ms;
    scenario.timing.guard_ms = design.guard_ms;
    scenario.horizon_slots = design.horizon;
    scenario.window_slots = design.window_slots;
    scenario.payload_bytes = design.payload_bytes;

    const uint64_t period = design.Period();
    std::mt19937 random(seed);
    std::uniform_int_distribution<uint64_t> boot(0, 2 * period - 1);
    std::uniform_int_distribution<uint64_t> jitter(0, period - 1);
    for (uint32_t v = 0; v < design.topology.nodes; ++v) {
        scenario.boot_slots.push_back(boot(random));
    }

    const uint64_t first = 2 * period;
    for (uint32_t round = 0; round < design.telemetry_rounds; ++round) {
        for (uint32_t v = 0; v < design.topology.nodes; ++v) {
            if (v == design.sink) {
                continue;
            }
            scenario.messages.push_back(
                {first + round * design.round_period + jitter(random), v,
                 design.sink});
            out.kinds.push_back("telemetry");
        }
    }

    const std::vector<uint32_t> hops = design.topology.HopsTo(design.sink);
    std::vector<uint32_t> order(design.topology.nodes);
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
        return hops[a] != hops[b] ? hops[a] > hops[b] : a > b;
    });
    for (uint32_t i = 0; i < design.alarms && i < order.size(); ++i) {
        scenario.messages.push_back(
            {first + (3 + i) * period, order[i], design.sink});
        out.kinds.push_back("alarm");
    }
    return out;
}

}  // namespace lean_proto
}  // namespace loramesher
