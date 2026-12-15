/**
 * @file lean_lsc.hpp
 * @brief C++ access to the LSC step functions compiled from Lean
 *
 * The Lean module MeshProto.LSC.Abi exports lean_lsc_init, lean_lsc_act and
 * lean_lsc_recv in the word format of C1 (layouts in MeshProto/LSC/Abi.lean).
 * LSC is LSP whose nodes learn three decode hops instead of two and colour
 * at distance three, so that a hidden interferer within two decode hops of a
 * receiver gets a slot class different from every sender to that receiver:
 *
 * - a frame lists up to c1 neighbour entries (id, residue) and, for each of
 *   them, up to c1 of its two-hop entries, written (id, S + residue);
 * - a node stores the three-hop entries it learns from a frame of j in the
 *   two-hop table with relay j + 2^senderBits (a depth tag);
 * - the residue it freezes is the first one not used by a known node of
 *   smaller ID within three hops; the data plane is LSP's (alarm priority).
 *
 * The state, header and result words have LSP's layout, so this file reuses
 * LSP's types and readers (lean_lsp.hpp). THE CLASS CONVENTION is LSP's:
 * destinations handed to act at an even local slot are alarms, at an odd one
 * telemetry (LspHandOverSlot, LspIsAlarmSeq).
 */
#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "lean_lsp.hpp"

namespace loramesher {
namespace lean_proto {

/**
 * @brief Constants of LSC: LSP's constants (CRT pattern, S, switch and
 * freeze slots, beacon spacing, forgetting time, entries per frame, header
 * widths, deadlines) and the neighbour entries per frame c1 (a frame lists
 * at most c1 + c1 c1 entries, so ls.chunk >= c1 + c1 c1)
 */
struct LscParams {
    LspParams ls;
    uint64_t c1 = 4;

    /// Period of the learn-mode pattern
    uint64_t Period() const { return ls.Period(); }

    /// The 20 parameter words of lean_lsc_init (LSP's 19, then c1)
    Words ToWords() const;
};

/// lean_lsc_init on raw parameter bytes
Bytes LscInitBytes(uint64_t me, const Bytes& params);
/// lean_lsc_act on raw bytes; empty result when the state does not parse
Bytes LscActBytes(const Bytes& state, uint64_t k, const Bytes& dsts);
/// lean_lsc_recv on raw bytes; empty result when an input does not parse
Bytes LscRecvBytes(const Bytes& state, uint64_t k, const Bytes& frame);

/// Whether a header conforms to the frame fields of the proved instance
/// (LSP's check with LSC's widths: marked residues below 2^phase_bits too)
inline bool LscHeaderConforms(const LspHeader& header,
                              const LscParams& params) {
    return LspHeaderConforms(header, params.ls);
}

/// A three-hop entry: node id, learned from the frames of relay
struct LscThreeHop {
    uint64_t id = 0;
    uint64_t relay = 0;
    uint64_t residue = 0;
    uint64_t last = 0;

    bool operator==(const LscThreeHop&) const = default;
};

/**
 * @brief The protocol state of one node, kept as the serialised words that
 * the Lean functions take and return
 */
class LscState {
   public:
    LscState(uint64_t me, const LscParams& params);

    /// Runs act at local slot @p k with the new application destinations
    LspAction Act(uint64_t k, const std::vector<uint64_t>& new_destinations);

    /// Runs recv at local slot @p k; returns the handle to deliver, if any
    std::optional<C1Handle> Recv(uint64_t k,
                                 const std::optional<LspHeader>& frame);

    /// The neighbour table, read from the state words
    std::vector<LspNeighbour> Neighbours() const;
    /// The two-hop entries (relay below 2^senderBits)
    std::vector<LspFar> FarEntries() const;
    /// The three-hop entries (relay tagged with 2^senderBits, tag removed)
    std::vector<LscThreeHop> ThreeHopEntries() const;
    /// The frozen residue (own clock), once frozen
    std::optional<uint64_t> FrozenResidue() const;

    const Words& words() const { return words_; }

   private:
    Words words_;
    uint64_t tag_ = 0;
};

}  // namespace lean_proto
}  // namespace loramesher
