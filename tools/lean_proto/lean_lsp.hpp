/**
 * @file lean_lsp.hpp
 * @brief C++ access to the LSP step functions compiled from Lean
 *
 * The Lean module MeshProto.LSP.Abi exports lean_lsp_init, lean_lsp_act and
 * lean_lsp_recv in the word format of C1 (layouts in MeshProto/LSP/Abi.lean).
 * LSP is LS (learned short schedules) with alarm priority: in learn mode a
 * node beacons in the slots of a long CRT pattern and learns its neighbours
 * and two-hop nodes; it freezes the first residue modulo S not used by a
 * known node of smaller ID, and from local slot Tsw on it transmits only in
 * its residue, the first live alarm before any telemetry message.
 *
 * THE CLASS CONVENTION is LSP's: destinations handed to act at an even
 * local slot are alarms, those handed over at an odd local slot are
 * telemetry; the class travels in the parity of the sequence number (even:
 * alarm). LspHandOverSlot() gives the slot at which an application hands a
 * message of a given class over.
 */
#pragma once

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "lean_c1.hpp"
#include "lean_runtime.hpp"

namespace loramesher {
namespace lean_proto {

/**
 * @brief Constants of LSP: the learn-mode CRT pattern (q, p, g, d, w) of
 * period p q, the short schedule S, the switch and freeze slots, the
 * short-mode beacon spacing (frames), the forgetting time, the neighbour
 * entries per frame, the header widths and the deadlines of both classes
 * (all times in slots)
 */
struct LspParams {
    uint64_t q = 17;
    uint64_t p = 16;
    uint64_t g = 3;
    uint64_t d = 3;
    uint64_t w = 13;
    uint64_t schedule = 17;  ///< S
    uint64_t switch_slot = 3400;
    uint64_t freeze_slot = 3300;
    uint64_t beacon_frames = 100;
    uint64_t forget_time = 274;
    uint64_t chunk = 4;
    uint64_t sender_bits = 8;
    uint64_t phase_bits = 9;
    uint64_t alarm_deadline = 750;
    uint64_t telemetry_deadline = 7500;
    uint64_t dst_bits = 16;
    uint64_t src_bits = 16;
    uint64_t seq_bits = 8;
    uint64_t age_bits = 16;

    /// Period of the learn-mode pattern
    uint64_t Period() const { return p * q; }

    /// The 19 parameter words of lean_lsp_init
    Words ToWords() const;
};

/// Header of an LSP frame: the C1 data header (none for a beacon), the
/// sender, the phase (k mod S) S + residue and (id, residue) entries
struct LspHeader {
    std::optional<C1Header> data;
    uint64_t sender = 0;
    uint64_t phase = 0;
    std::vector<std::pair<uint64_t, uint64_t>> entries;

    bool operator==(const LspHeader&) const = default;
};

/// Radio action of one slot
struct LspAction {
    C1ActKind kind = C1ActKind::kReceive;
    LspHeader header;
    std::optional<C1Handle> item;
};

/// Neighbour table entry: its clock minus the own one modulo S (offset),
/// its residue in the own clock, the local slot of its last decoded frame
struct LspNeighbour {
    uint64_t id = 0;
    uint64_t offset = 0;
    uint64_t residue = 0;
    uint64_t last = 0;

    bool operator==(const LspNeighbour&) const = default;
};

/// Two-hop entry: node id reported by neighbour via
struct LspFar {
    uint64_t id = 0;
    uint64_t via = 0;
    uint64_t residue = 0;
    uint64_t last = 0;

    bool operator==(const LspFar&) const = default;
};

/// lean_lsp_init on raw parameter bytes
Bytes LspInitBytes(uint64_t me, const Bytes& params);
/// lean_lsp_act on raw bytes; empty result when the state does not parse
Bytes LspActBytes(const Bytes& state, uint64_t k, const Bytes& dsts);
/// lean_lsp_recv on raw bytes; empty result when an input does not parse
Bytes LspRecvBytes(const Bytes& state, uint64_t k, const Bytes& frame);

/// Header words (hasData dst src seq age sender phase n (id res)*n)
Words LspHeaderWords(const LspHeader& header);
/// Frame words of a decoded header: header words and hasPayload (a data
/// frame carries a payload, a beacon does not)
Words LspFrameWords(const LspHeader& header);

/// Whether a sequence number is an alarm's (even) or telemetry's (odd)
inline bool LspIsAlarmSeq(uint64_t seq) {
    return seq % 2 == 0;
}

/**
 * @brief The global slot at which a message requested at global slot
 * @p requested is handed to act: the first slot from max(requested, boot)
 * whose local slot is even for an alarm and odd for telemetry (at most one
 * slot later)
 */
uint64_t LspHandOverSlot(uint64_t requested, uint64_t boot, bool alarm);

/// Whether a header conforms to the frame fields of the proved instance
/// (every field below 2^width, at most chunk entries)
bool LspHeaderConforms(const LspHeader& header, const LspParams& params);

/*
 * Readers of the word layouts of MeshProto/LSP/Abi.lean. LSC
 * (MeshProto/LSC/Abi.lean) uses the same state, header and result layouts,
 * so lean_lsc.cpp reads its words with them too.
 */

/// The action in the output words of act; @p state receives the new state
LspAction LspTakeAction(const Words& out, Words& state);
/// The handle to deliver in the output words of recv; @p state receives the
/// new state
std::optional<C1Handle> LspTakeDelivery(const Words& out, Words& state);
/// The frozen residue of the state words, once frozen
std::optional<uint64_t> LspFrozenResidueOf(const Words& state);
/// The neighbour table of the state words
std::vector<LspNeighbour> LspNeighboursOf(const Words& state);
/// The two-hop table of the state words (for LSC also its three-hop entries)
std::vector<LspFar> LspFarEntriesOf(const Words& state);

/**
 * @brief The protocol state of one node, kept as the serialised words that
 * the Lean functions take and return
 */
class LspState {
   public:
    LspState(uint64_t me, const LspParams& params);

    /// Runs act at local slot @p k with the new application destinations
    LspAction Act(uint64_t k, const std::vector<uint64_t>& new_destinations);

    /// Runs recv at local slot @p k; returns the handle to deliver, if any
    std::optional<C1Handle> Recv(uint64_t k,
                                 const std::optional<LspHeader>& frame);

    /// The neighbour table, read from the state words
    std::vector<LspNeighbour> Neighbours() const;
    /// The two-hop table
    std::vector<LspFar> FarEntries() const;
    /// The frozen residue (own clock), once frozen
    std::optional<uint64_t> FrozenResidue() const;

    const Words& words() const { return words_; }

   private:
    Words words_;
};

}  // namespace lean_proto
}  // namespace loramesher
