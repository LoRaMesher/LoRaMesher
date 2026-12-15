/**
 * @file sim_designs.hpp
 * @brief The measured scenarios of C1 and C2: a 10-node line and a 5 x 5
 * grid with telemetry from every node to a sink and a few alarms
 *
 * The constants mirror MeshProto/C2/SimBounds.lean of the Lean project,
 * which checks every hypothesis of C1.universal and C2.universal that does
 * not mention the network (polyOk, C1.okK, C2.okK, Tb > 0 and the deadline
 * conditions) and evaluates the proven bounds:
 *
 * - slots of 80 ms; regulatory window W = 45000 slots (one hour), B = 450;
 * - pattern (p, d, w) with polyOk for M = nodes and Delta = most neighbours;
 * - C2: Tb = 2L, Td = 10L, Tf = 5L, c = w (C2.universal needs c >= 2dDelta+1);
 * - at most rho = 3 messages per source over the run, Trho = D + 1, so
 *   Lambda = nodes * rho, H = (Lambda + 1) L and
 *   D = T_disc + hmax H + 1 meets both deadline conditions.
 *
 * The network hypotheses hold by construction: a static topology once every
 * node has booted (every message is created after the last boot), at most
 * Delta neighbours per receiver, and every message on a persistent path.
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "lean_c1.hpp"
#include "lean_c2.hpp"
#include "network_scenario.hpp"

namespace loramesher {
namespace lean_proto {

struct Design {
    std::string name;
    Topology topology;
    uint32_t sink = 0;
    /// Most neighbours of a receiver, longest shortest path to the sink
    uint32_t delta = 0;
    uint32_t hmax = 0;
    /// Most messages of one source over the run
    uint32_t rho = 3;
    uint64_t p = 0;
    uint64_t d = 2;
    uint64_t w = 0;
    /// Tb, Td and Tf in pattern periods L
    uint64_t beacon_periods = 2;
    uint64_t discovery_periods = 10;
    uint64_t forget_periods = 5;
    uint32_t telemetry_rounds = 2;
    uint64_t round_period = 0;
    uint32_t alarms = 3;
    uint64_t horizon = 0;
    uint32_t slot_ms = 80;
    uint32_t guard_ms = 10;
    uint64_t window_slots = 45000;
    size_t payload_bytes = 8;

    uint64_t Period() const { return p * p; }

    uint64_t BeaconPeriod() const { return beacon_periods * Period(); }

    uint64_t DiscoveryPeriod() const { return discovery_periods * Period(); }

    uint64_t ForgetTime() const { return forget_periods * Period(); }

    uint64_t DiscoveryTime() const {
        return DiscoveryPeriod() + BeaconPeriod() + Period();
    }

    /// Lambda = Nmax * rho (Trho = D + 1)
    uint64_t Live() const { return uint64_t{topology.nodes} * rho; }

    /// Per-hop delay H = (Lambda + 1) L
    uint64_t Hop() const { return (Live() + 1) * Period(); }

    /// Deadline D = T_disc + hmax H + 1
    uint64_t Deadline() const { return DiscoveryTime() + hmax * Hop() + 1; }
};

/// 10 nodes on a line, sink at an end: p = 31, d = 2, w = 9 (L = 961)
Design LineDesign();
/// 5 x 5 grid, sink in a corner: p = 43, d = 2, w = 17 (L = 1849)
Design GridDesign();
/// The design called @p name; throws for an unknown name
Design DesignNamed(const std::string& name);

C1Params C1ParamsOf(const Design& design);
C2Params C2ParamsOf(const Design& design);

struct DesignedScenario {
    NetworkScenario scenario;
    /// "telemetry" or "alarm", per message
    std::vector<std::string> kinds;
};

/**
 * @brief Boots uniform in [0, 2L) and telemetry jitter uniform in [0, L)
 * from std::mt19937(seed); telemetry from every node but the sink in each
 * round from slot 2L on, and one alarm from each of the nodes farthest from
 * the sink during the first round
 */
DesignedScenario ScenarioOf(const Design& design, uint32_t seed);

}  // namespace lean_proto
}  // namespace loramesher
