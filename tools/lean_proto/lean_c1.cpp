/**
 * @file lean_c1.cpp
 * @brief Calls into the C1 step functions compiled from Lean
 */
#include "lean_c1.hpp"

#include <lean/lean.h>

#include <cstring>
#include <mutex>
#include <stdexcept>

// Module initialiser of MeshProto.Export.Abi. Its name carries the Lake
// package name (lp_<package>_ prefix since Lean 4.2x), so CMake passes it.
#ifndef LORAMESHER_LEAN_C1_MODULE_INIT
#error "LORAMESHER_LEAN_C1_MODULE_INIT must name the Lean module initialiser"
#endif

extern "C" {
lean_object* lean_c1_init(uint64_t me, uint64_t p, uint64_t d, uint64_t w,
                          uint64_t deadline, uint64_t dst_bits,
                          uint64_t src_bits, uint64_t seq_bits,
                          uint64_t age_bits);
lean_object* lean_c1_act(lean_object* state, uint64_t k, lean_object* dsts);
lean_object* lean_c1_recv(lean_object* state, uint64_t k, lean_object* frame);
lean_object* LORAMESHER_LEAN_C1_MODULE_INIT(uint8_t builtin);
// Runtime initialisation (not declared by lean.h)
void lean_initialize_runtime_module(void);
}

namespace loramesher {
namespace lean_proto {

namespace {

constexpr size_t kActionWords = 8;
constexpr size_t kDeliveryWords = 3;

/// A fresh Lean ByteArray holding @p bytes; the callee takes ownership
lean_object* NewByteArray(const Bytes& bytes) {
    lean_object* array = lean_alloc_sarray(1, bytes.size(), bytes.size());
    if (!bytes.empty()) {
        std::memcpy(lean_sarray_cptr(array), bytes.data(), bytes.size());
    }
    return array;
}

/// Copies a ByteArray returned by Lean and releases it
Bytes TakeByteArray(lean_object* array) {
    const uint8_t* data = lean_sarray_cptr(array);
    Bytes bytes(data, data + lean_sarray_size(array));
    lean_dec_ref(array);
    return bytes;
}

Words WordsOrThrow(const Bytes& bytes, const char* what) {
    std::optional<Words> words = ToWords(bytes);
    if (!words || words->empty()) {
        throw std::runtime_error(std::string("lean_c1: ") + what +
                                 " returned no state");
    }
    return *words;
}

}  // namespace

void EnsureLeanInitialized() {
    static std::once_flag once;
    std::call_once(once, [] {
        lean_initialize_runtime_module();
        lean_set_panic_messages(false);
        lean_object* result = LORAMESHER_LEAN_C1_MODULE_INIT(1);
        lean_set_panic_messages(true);
        lean_io_mark_end_initialization();
        if (!lean_io_result_is_ok(result)) {
            lean_io_result_show_error(result);
            lean_dec_ref(result);
            throw std::runtime_error("lean_c1: module initialisation failed");
        }
        lean_dec_ref(result);
    });
}

Bytes C1InitBytes(uint64_t me, uint64_t p, uint64_t d, uint64_t w,
                  uint64_t deadline, uint64_t dst_bits, uint64_t src_bits,
                  uint64_t seq_bits, uint64_t age_bits) {
    EnsureLeanInitialized();
    return TakeByteArray(lean_c1_init(me, p, d, w, deadline, dst_bits, src_bits,
                                      seq_bits, age_bits));
}

Bytes C1ActBytes(const Bytes& state, uint64_t k, const Bytes& dsts) {
    EnsureLeanInitialized();
    return TakeByteArray(
        lean_c1_act(NewByteArray(state), k, NewByteArray(dsts)));
}

Bytes C1RecvBytes(const Bytes& state, uint64_t k, const Bytes& frame) {
    EnsureLeanInitialized();
    return TakeByteArray(
        lean_c1_recv(NewByteArray(state), k, NewByteArray(frame)));
}

Bytes ToBytes(const Words& words) {
    Bytes bytes;
    bytes.reserve(words.size() * 8);
    for (uint64_t word : words) {
        for (int i = 0; i < 8; ++i) {
            bytes.push_back(static_cast<uint8_t>(word >> (8 * i)));
        }
    }
    return bytes;
}

std::optional<Words> ToWords(const Bytes& bytes) {
    if (bytes.size() % 8 != 0) {
        return std::nullopt;
    }
    Words words(bytes.size() / 8, 0);
    for (size_t i = 0; i < bytes.size(); ++i) {
        words[i / 8] |= uint64_t{bytes[i]} << (8 * (i % 8));
    }
    return words;
}

C1State::C1State(uint64_t me, const C1Params& params)
    : words_(WordsOrThrow(
          C1InitBytes(me, params.p, params.d, params.w, params.deadline,
                      params.dst_bits, params.src_bits, params.seq_bits,
                      params.age_bits),
          "init")) {}

C1Action C1State::Act(uint64_t k,
                      const std::vector<uint64_t>& new_destinations) {
    Words out = WordsOrThrow(
        C1ActBytes(ToBytes(words_), k, ToBytes(new_destinations)), "act");
    if (out.size() <= kActionWords) {
        throw std::runtime_error("lean_c1: act returned no state");
    }
    C1Action action;
    action.kind = static_cast<C1ActKind>(out[0]);
    action.header = C1Header{out[1], out[2], out[3], out[4]};
    if (out[5] != 0) {
        action.item = C1Handle{out[6], out[7]};
    }
    words_.assign(out.begin() + kActionWords, out.end());
    return action;
}

std::optional<C1Handle> C1State::Recv(uint64_t k,
                                      const std::optional<C1Header>& frame) {
    Words frame_words;
    if (frame) {
        frame_words = {frame->dst, frame->src, frame->seq, frame->age, 1};
    }
    Words out = WordsOrThrow(
        C1RecvBytes(ToBytes(words_), k, ToBytes(frame_words)), "recv");
    if (out.size() <= kDeliveryWords) {
        throw std::runtime_error("lean_c1: recv returned no state");
    }
    std::optional<C1Handle> delivered;
    if (out[0] != 0) {
        delivered = C1Handle{out[1], out[2]};
    }
    words_.assign(out.begin() + kDeliveryWords, out.end());
    return delivered;
}

}  // namespace lean_proto
}  // namespace loramesher
