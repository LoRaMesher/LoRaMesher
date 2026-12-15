/**
 * @file lsp_designs.hpp
 * @brief The measured scenarios of LSP: a 10-node line and a 5 x 5 grid with
 * alarms and telemetry to a central sink, inside LSP's hypotheses, and the
 * grid with hidden terminals, outside them
 *
 * The constants mirror MeshProto/LSP/SimBounds.lean of the Lean project,
 * which evaluates every hypothesis of LSP.universal and LSP.universal_tele
 * that does not mention the network, and the proven bounds:
 *
 * - slots of 80 ms (10 ms guard, frames of at most 29 bytes, 66.8 ms at
 *   SF7); W = 45000 slots (one hour); the 10 % band, B = 4500 slots;
 * - alarm deadline Da = 60 s = 750 slots, telemetry Dt = 10 min = 7500;
 * - learn mode: the CRT pattern (q, p, g, d, w) = (17, 16, 3, 3, 13) of
 *   period L = 272; short schedule S = 17 = 4 * 4 + 1; Tf = L + 2; boots
 *   uniform in [0, 2L), so Tskew = 2L - 1; Tfz = Tskew + tConv and
 *   Tsw = Tfz + Tskew with tConv = 2Tf + 4L + 6 + N(2L + 3) (LS's
 *   reference timing); short-mode beacons every 100 frames;
 * - traffic, from L slots after the latest possible agreement 2L - 1 + Tsw:
 *   a burst of Lambda_a alarms from the Lambda_a nodes farthest from the
 *   sink, then, 1000 slots later, a burst of Lambda_a alarms from the
 *   farthest node alone; two rounds of telemetry from every node but the
 *   sink, 200 slots before each burst plus a jitter in [0, 400). So any
 *   Da + 1 slots hold at most Lambda_a alarms, any Dt + 1 slots at most
 *   2 (N - 1) telemetry messages and any Da + Dt + 1 slots 2 Lambda_a
 *   alarms; one source creates at most Lambda_a alarms in Da + 1 slots and
 *   2 telemetry messages in Dt + 1 slots.
 *
 * Every message is handed over with LSP's class convention
 * (LspHandOverSlot): an alarm at an even local slot of its source,
 * telemetry at an odd one.
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "lean_lsp.hpp"
#include "network_scenario.hpp"

namespace loramesher {
namespace lean_proto {

struct LspDesign {
    std::string name;
    Topology topology;
    uint32_t sink = 0;
    /// Most neighbours of a receiver, longest shortest path to the sink
    uint32_t delta = 0;
    uint32_t hmax = 0;
    /// Network loads of the traffic (NetLoad) and per-source loads
    uint32_t lambda_a = 0;
    uint32_t lambda_t = 0;
    uint32_t lambda_at = 0;
    uint32_t rho_a = 0;
    uint32_t rho_t = 2;
    /// SNR of the links and of the weak (undecodable) pairs
    double link_snr_db = 10.0;
    double weak_snr_db = -25.0;
    /// Whether the channel meets LS.Class (no hidden interferer, at most
    /// delta interferers per receiver): weak pairs cannot break a frame
    bool inside_hypotheses = true;
    uint64_t horizon = 45000;
    uint32_t slot_ms = 80;
    uint32_t guard_ms = 10;
    uint64_t window_slots = 45000;
    size_t payload_bytes = 8;
    double duty_cycle_budget = 0.10;
    /// Gap between the two alarm bursts, in slots (> Da + 1)
    uint64_t burst_gap = 1000;

    uint32_t Nodes() const { return topology.nodes; }
};

/// 10 nodes on a line, sink = node 5 (hmax 5), Lambda_a = 8
LspDesign LspLineDesign();
/// 5 x 5 grid, sink = node 12 in the centre (hmax 4), Lambda_a = 9
LspDesign LspGridDesign();
/// The grid with weak links: neighbours at -4 dB SNR, diagonal neighbours
/// and nodes two apart at -8 dB: below the SF7 sensitivity (-7.5 dB) but
/// within the 6 dB capture threshold, so they are hidden interferers
LspDesign LspHiddenGridDesign();
/// The design called @p name; throws for an unknown name
LspDesign LspDesignNamed(const std::string& name);

/// The LSP constants of a design (they mirror SimBounds.lean)
LspParams LspParamsOf(const LspDesign& design);

/// Skew bound of the boots, 2L - 1
uint64_t LspBootSkew(const LspParams& params);

struct LspDesignedScenario {
    NetworkScenario scenario;
    /// "telemetry" or "alarm", per message
    std::vector<std::string> kinds;
    /// Slot the application asked for (the message slot is its hand-over)
    std::vector<uint64_t> requested;
};

/**
 * @brief Boots uniform in [0, 2L) and telemetry jitter uniform in [0, 400)
 * from std::mt19937(seed); the traffic described in this file, handed over
 * with LSP's class convention
 */
LspDesignedScenario LspScenarioOf(const LspDesign& design, uint32_t seed);

}  // namespace lean_proto
}  // namespace loramesher
