/**
 * @file lean_bytes.hpp
 * @brief ByteArray hand-over to and from Lean (for the wrapper sources only)
 */
#pragma once

#include <lean/lean.h>

#include <cstring>

#include "lean_runtime.hpp"

namespace loramesher {
namespace lean_proto {

/// A fresh Lean ByteArray holding @p bytes; the callee takes ownership
inline lean_object* NewByteArray(const Bytes& bytes) {
    lean_object* array = lean_alloc_sarray(1, bytes.size(), bytes.size());
    if (!bytes.empty()) {
        std::memcpy(lean_sarray_cptr(array), bytes.data(), bytes.size());
    }
    return array;
}

/// Copies a ByteArray returned by Lean and releases it
inline Bytes TakeByteArray(lean_object* array) {
    const uint8_t* data = lean_sarray_cptr(array);
    Bytes bytes(data, data + lean_sarray_size(array));
    lean_dec_ref(array);
    return bytes;
}

}  // namespace lean_proto
}  // namespace loramesher
