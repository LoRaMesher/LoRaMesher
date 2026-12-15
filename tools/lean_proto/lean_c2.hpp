/**
 * @file lean_c2.hpp
 * @brief C++ access to the C2 step functions compiled from Lean
 *
 * The Lean module MeshProto.C2.Abi exports lean_c2_init, lean_c2_act and
 * lean_c2_recv in the word format of C1 (layouts in MeshProto/C2/Abi.lean).
 * C2 runs C1's data plane unchanged and adds a control plane: frames carry
 * the sender's ID and block index, a node learns the phase of the neighbours
 * it decodes, sends beacons, listens only in discovery windows and in the
 * permission slots of known neighbours, and holds its own messages for the
 * discovery time T_disc = Td + Tb + L before flooding them.
 */
#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "lean_c1.hpp"
#include "lean_runtime.hpp"

namespace loramesher {
namespace lean_proto {

/**
 * @brief Constants of C2: those of C1, the widths of the sender and phase
 * fields, the beacon period Tb, the discovery period Td, the forgetting time
 * Tf and the listening blocks per neighbour c (all times in slots)
 */
struct C2Params {
    C1Params core;
    uint64_t sender_bits = 16;
    uint64_t phase_bits = 8;
    uint64_t beacon_period = 242;
    uint64_t discovery_period = 1210;
    uint64_t forget_time = 605;
    uint64_t listen_blocks = 9;

    uint64_t Period() const { return core.Period(); }

    /// Discovery time T_disc = Td + Tb + L: the gate of a node's own messages
    uint64_t DiscoveryTime() const {
        return discovery_period + beacon_period + Period();
    }
};

/// Header of a C2 frame: the C1 data header, none for a beacon
struct C2Header {
    std::optional<C1Header> data;
    uint64_t sender = 0;
    uint64_t phase = 0;

    bool operator==(const C2Header&) const = default;
};

/// Radio action of one slot
struct C2Action {
    C1ActKind kind = C1ActKind::kReceive;
    C2Header header;
    std::optional<C1Handle> item;
};

/// Neighbour table entry: the neighbour is at position (k + offset) mod L
/// of its pattern when this node is at local slot k
struct C2Neighbour {
    uint64_t id = 0;
    uint64_t offset = 0;
    uint64_t last = 0;  ///< Local slot of the last frame decoded from it

    bool operator==(const C2Neighbour&) const = default;
};

/// lean_c2_init on raw bytes
Bytes C2InitBytes(uint64_t me, const C2Params& params);
/// lean_c2_act on raw bytes; empty result when the state does not parse
Bytes C2ActBytes(const Bytes& state, uint64_t k, const Bytes& dsts);
/// lean_c2_recv on raw bytes; empty result when an input does not parse
Bytes C2RecvBytes(const Bytes& state, uint64_t k, const Bytes& frame);

/// Frame words of a decoded header (hasData dst src seq age sender phase
/// hasPayload); a data frame carries a payload, a beacon does not
Words C2FrameWords(const C2Header& header);

/**
 * @brief The protocol state of one node, kept as the serialised words that
 * the Lean functions take and return
 */
class C2State {
   public:
    C2State(uint64_t me, const C2Params& params);

    /// Runs act at local slot @p k with the new application destinations
    C2Action Act(uint64_t k, const std::vector<uint64_t>& new_destinations);

    /// Runs recv at local slot @p k; returns the handle to deliver, if any
    std::optional<C1Handle> Recv(uint64_t k,
                                 const std::optional<C2Header>& frame);

    /// The neighbour table, read from the state words
    std::vector<C2Neighbour> Neighbours() const;

    const Words& words() const { return words_; }

   private:
    Words words_;
};

}  // namespace lean_proto
}  // namespace loramesher
