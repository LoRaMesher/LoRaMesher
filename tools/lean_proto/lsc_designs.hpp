/**
 * @file lsc_designs.hpp
 * @brief The measured scenarios of LSC: the 10-node line and the 5 x 5 grid
 * of the LSP runs, the grid with hidden terminals (inside LSC's class
 * Class3) and the same grid with LSP's learn-pattern length (outside it)
 *
 * The constants mirror MeshProto/LSC/SimBounds.lean of the Lean project,
 * which evaluates every hypothesis of LSC.universal and LSC.universal_tele
 * that does not mention the network, and the proven bounds:
 *
 * - slots of 125 ms (10 ms guard, frames of at most 61 bytes, 112.9 ms at
 *   SF7); W = 28800 slots (one hour); the 10 % band, B = 2880 slots;
 * - alarm deadline Da = 60 s = 480 slots, telemetry Dt = 10 min = 4800;
 * - short schedule S = 21 (at most 20 other nodes within three decode hops
 *   of any node of the grid, LSC.Grid.grid_ball3), c1 = 4 neighbour
 *   entries and c1 + c1 c1 = 20 entries per frame;
 * - learn mode: a CRT pattern (q, p, g, d, w) certified for the interferers
 *   of a receiver, hidden ones included (Delta_I): (29, 14, 4, 3, 13),
 *   L = 406, for Delta_I <= 4 (line10, grid25), and (41, 40, 6, 3, 37),
 *   L = 1640, for Delta_I = 12 (grid25h); Tf = L + 2; boots uniform in
 *   [0, 2L), so Tskew = 2L - 1; Tfz = Tskew + tconv(L, N) with
 *   tconv(L, N) = 6L + 12 + N (3L + 4) + 3L + 3 (LSC.Cost.tconv, Timing3
 *   with equality) and Tsw = Tfz + Tskew; short-mode beacons every 100
 *   frames;
 * - traffic, from L slots after the latest possible agreement 2L - 1 + Tsw:
 *   a burst of Lambda_a alarms from the Lambda_a nodes farthest from the
 *   sink, then, 5400 slots later, a burst of Lambda_a alarms from the
 *   farthest node alone; one round of telemetry from every node but the
 *   sink 200 slots before each burst, with a jitter in [0, 400). Lambda_a
 *   is the largest value the latency condition allows (4 over the line's 5
 *   hops, 5 over the grid's 4). The bursts are farther apart than
 *   Dt + 400, so any Dt + 1 slots hold one telemetry round (N - 1 messages)
 *   and any Da + Dt + 1 slots one burst; one source creates at most
 *   Lambda_a alarms in Da + 1 slots and one telemetry message in Dt + 1.
 *
 * Every message is handed over with LSP's class convention
 * (LspHandOverSlot): an alarm at an even local slot of its source,
 * telemetry at an odd one.
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "lean_lsc.hpp"
#include "lsp_designs.hpp"
#include "network_scenario.hpp"

namespace loramesher {
namespace lean_proto {

/// A learn-mode CRT pattern (q, p, g, d, w), period p q
struct CrtPattern {
    uint64_t q = 0;
    uint64_t p = 0;
    uint64_t g = 0;
    uint64_t d = 0;
    uint64_t w = 0;
};

/// Certified for Delta_I <= 4 interferers and M <= 29^2 IDs, L = 406
constexpr CrtPattern kLscPattern4{29, 14, 4, 3, 13};
/// Certified for Delta_I <= 12 interferers (LSC.Cost.crt12), L = 1640
constexpr CrtPattern kLscPattern12{41, 40, 6, 3, 37};

struct LscDesign {
    std::string name;
    Topology topology;
    uint32_t sink = 0;
    /// Most decodable neighbours of a receiver, most interferers of a
    /// receiver (hidden ones included), longest shortest path to the sink
    uint32_t delta = 0;
    uint32_t delta_i = 0;
    uint32_t hmax = 0;
    CrtPattern pattern = kLscPattern4;
    /// Network loads of the traffic (NetLoad) and per-source loads
    uint32_t lambda_a = 0;
    uint32_t lambda_t = 0;
    uint32_t lambda_at = 0;
    uint32_t rho_a = 0;
    uint32_t rho_t = 1;
    /// SNR of the links and of the weak (undecodable) pairs
    double link_snr_db = 10.0;
    double weak_snr_db = -25.0;
    /// Whether the channel meets Class3 with delta_i (the comparison script
    /// checks it on the topology and the SNRs)
    bool inside_hypotheses = true;
    uint32_t slot_ms = 125;
    uint32_t guard_ms = 10;
    uint64_t window_slots = 28800;
    size_t payload_bytes = 8;
    double duty_cycle_budget = 0.10;
    /// Gap between the two alarm bursts, in slots (> Dt + 400)
    uint64_t burst_gap = 5400;

    uint32_t Nodes() const { return topology.nodes; }
};

/// 10 nodes on a line, sink = node 5 (hmax 5), Lambda_a = 4
LscDesign LscLineDesign();
/// 5 x 5 grid, sink = node 12 in the centre (hmax 4), Lambda_a = 5
LscDesign LscGridDesign();
/// The grid with hidden terminals of the LSP runs (links at -4 dB SNR,
/// diagonal neighbours and nodes two apart at -8 dB): 12 interferers at the
/// centre, all within two decode hops, so Class3 holds with Delta_I = 12
/// and the L = 1640 pattern
LscDesign LscHiddenGridDesign();
/// The same grid with the L = 406 pattern, certified for 4 interferers
/// only: outside Class3 (IntBound), run to see whether learning needs the
/// longer pattern in practice
LscDesign LscHiddenGridFastDesign();
/// The design called @p name; throws for an unknown name
LscDesign LscDesignNamed(const std::string& name);

/// The LSC constants of a design (they mirror SimBounds.lean)
LscParams LscParamsOf(const LscDesign& design);

/// Skew bound of the boots, 2L - 1
uint64_t LscBootSkew(const LscParams& params);

/// Slots from T1 to the earliest admissible freeze (LSC.Cost.tconv)
uint64_t LscConvergeSlots(uint64_t period, uint64_t nodes);

/// First traffic slot (L after the latest possible agreement) and horizon
uint64_t LscFirstTraffic(const LscDesign& design);
uint64_t LscHorizon(const LscDesign& design);

/**
 * @brief Boots uniform in [0, 2L) and telemetry jitter uniform in [0, 400)
 * from std::mt19937(seed); the traffic described in this file, handed over
 * with LSP's class convention
 */
LspDesignedScenario LscScenarioOf(const LscDesign& design, uint32_t seed);

}  // namespace lean_proto
}  // namespace loramesher
