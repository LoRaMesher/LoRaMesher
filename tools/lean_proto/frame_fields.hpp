/**
 * @file frame_fields.hpp
 * @brief Big-endian header fields of the frames of the Lean protocols
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <stdexcept>

#include "lean_runtime.hpp"

namespace loramesher {
namespace lean_proto {

/// Appends @p value in @p width bytes; throws if it does not fit
inline void PutField(Bytes& out, uint64_t value, size_t width) {
    if (width < 8 && (value >> (8 * width)) != 0) {
        throw std::out_of_range("frame field does not fit its width");
    }
    for (size_t i = width; i-- > 0;) {
        out.push_back(static_cast<uint8_t>(value >> (8 * i)));
    }
}

/// The @p width-byte field at @p at
inline uint64_t GetField(const Bytes& in, size_t at, size_t width) {
    uint64_t value = 0;
    for (size_t i = 0; i < width; ++i) {
        value = (value << 8) | in[at + i];
    }
    return value;
}

}  // namespace lean_proto
}  // namespace loramesher
