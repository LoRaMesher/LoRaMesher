/**
 * @file lean_c1.cpp
 * @brief Calls into the C1 step functions compiled from Lean
 */
#include "lean_c1.hpp"

#include <stdexcept>

#include "lean_bytes.hpp"

extern "C" {
lean_object* lean_c1_init(uint64_t me, uint64_t p, uint64_t d, uint64_t w,
                          uint64_t deadline, uint64_t dst_bits,
                          uint64_t src_bits, uint64_t seq_bits,
                          uint64_t age_bits);
lean_object* lean_c1_act(lean_object* state, uint64_t k, lean_object* dsts);
lean_object* lean_c1_recv(lean_object* state, uint64_t k, lean_object* frame);
}

namespace loramesher {
namespace lean_proto {

namespace {

constexpr size_t kActionWords = 8;
constexpr size_t kDeliveryWords = 3;

}  // namespace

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

C1State::C1State(uint64_t me, const C1Params& params)
    : words_(WordsOrThrow(
          C1InitBytes(me, params.p, params.d, params.w, params.deadline,
                      params.dst_bits, params.src_bits, params.seq_bits,
                      params.age_bits),
          "c1 init")) {}

C1Action C1State::Act(uint64_t k,
                      const std::vector<uint64_t>& new_destinations) {
    Words out = WordsOrThrow(
        C1ActBytes(ToBytes(words_), k, ToBytes(new_destinations)), "c1 act");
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
        C1RecvBytes(ToBytes(words_), k, ToBytes(frame_words)), "c1 recv");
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
