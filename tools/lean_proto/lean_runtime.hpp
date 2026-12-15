/**
 * @file lean_runtime.hpp
 * @brief Lean runtime start-up and the byte format of the exported step
 * functions
 *
 * Every value that crosses the C ABI of the Lean modules MeshProto.Export.Abi
 * (C1), MeshProto.C2.Abi (C2) and MeshProto.LSP.Abi (LSP) is a Lean
 * ByteArray of little-endian 64-bit words, so the wrappers only copy bytes
 * in and out.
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
 * @brief Initialise the Lean runtime and the exported modules once per
 * process
 *
 * Every wrapper calls it; it is idempotent and must run on the thread (or
 * fiber thread) that later calls Lean.
 */
void EnsureLeanInitialized();

Bytes ToBytes(const Words& words);
/// Words of @p bytes; std::nullopt when the size is not a multiple of 8
std::optional<Words> ToWords(const Bytes& bytes);

/// Words of a result of Lean; throws when it is empty or malformed
Words WordsOrThrow(const Bytes& bytes, const char* what);

}  // namespace lean_proto
}  // namespace loramesher
