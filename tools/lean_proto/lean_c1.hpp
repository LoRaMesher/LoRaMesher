/**
 * @file lean_c1.hpp
 * @brief C++ access to the C1 step functions compiled from Lean
 *
 * The Lean module MeshProto.Export.Abi exports lean_c1_init, lean_c1_act and
 * lean_c1_recv. Every argument and result is a Lean ByteArray of
 * little-endian 64-bit words (layouts in MeshProto/Export/Abi.lean), so this
 * wrapper only copies bytes in and out and never reads a Lean structure.
 */
#pragma once

#include <cstdint>
#include <optional>
#include <vector>

namespace loramesher {
namespace lean_proto {

using Bytes = std::vector<uint8_t>;
using Words = std::vector<uint64_t>;

/**
 * @brief Initialise the Lean runtime and the exported module once per process
 *
 * Every function below calls it; it is idempotent and must run on the thread
 * (or fiber thread) that later calls Lean.
 */
void EnsureLeanInitialized();

/// lean_c1_init on raw bytes
Bytes C1InitBytes(uint64_t me, uint64_t p, uint64_t d, uint64_t w,
                  uint64_t deadline, uint64_t dst_bits, uint64_t src_bits,
                  uint64_t seq_bits, uint64_t age_bits);
/// lean_c1_act on raw bytes; empty result when the state does not parse
Bytes C1ActBytes(const Bytes& state, uint64_t k, const Bytes& dsts);
/// lean_c1_recv on raw bytes; empty result when an input does not parse
Bytes C1RecvBytes(const Bytes& state, uint64_t k, const Bytes& frame);

Bytes ToBytes(const Words& words);
/// Words of @p bytes; std::nullopt when the size is not a multiple of 8
std::optional<Words> ToWords(const Bytes& bytes);

/**
 * @brief Constants of C1: pattern (p, d, w), deadline D in slots and the
 * header field widths in bits (C1 never sends a value that does not fit)
 */
struct C1Params {
    uint64_t p = 11;
    uint64_t d = 2;
    uint64_t w = 9;
    uint64_t deadline = 4000;
    uint64_t dst_bits = 8;
    uint64_t src_bits = 8;
    uint64_t seq_bits = 16;
    uint64_t age_bits = 13;

    uint64_t Period() const { return p * p; }
};

/// Header of a C1 data frame
struct C1Header {
    uint64_t dst = 0;
    uint64_t src = 0;
    uint64_t seq = 0;
    uint64_t age = 0;

    bool operator==(const C1Header&) const = default;
};

/// Local payload reference: (local slot of arrival, position)
struct C1Handle {
    uint64_t slot = 0;
    uint64_t position = 0;

    auto operator<=>(const C1Handle&) const = default;
};

enum class C1ActKind : uint8_t { kSleep = 0, kReceive = 1, kTransmit = 2 };

/// Radio action of one slot
struct C1Action {
    C1ActKind kind = C1ActKind::kReceive;
    C1Header header;
    std::optional<C1Handle> item;
};

/**
 * @brief The protocol state of one node, kept as the serialised words that
 * the Lean functions take and return
 */
class C1State {
   public:
    C1State(uint64_t me, const C1Params& params);

    /// Runs act at local slot @p k with the new application destinations
    C1Action Act(uint64_t k, const std::vector<uint64_t>& new_destinations);

    /// Runs recv at local slot @p k; returns the handle to deliver, if any
    std::optional<C1Handle> Recv(uint64_t k,
                                 const std::optional<C1Header>& frame);

    const Words& words() const { return words_; }

   private:
    Words words_;
};

}  // namespace lean_proto
}  // namespace loramesher
