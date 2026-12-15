/**
 * @file lean_c2.cpp
 * @brief Calls into the C2 step functions compiled from Lean
 */
#include "lean_c2.hpp"

#include <stdexcept>

#include "lean_bytes.hpp"

extern "C" {
lean_object* lean_c2_init(uint64_t me, uint64_t p, uint64_t d, uint64_t w,
                          uint64_t deadline, uint64_t dst_bits,
                          uint64_t src_bits, uint64_t seq_bits,
                          uint64_t age_bits, uint64_t sender_bits,
                          uint64_t phase_bits, uint64_t beacon_period,
                          uint64_t discovery_period, uint64_t forget_time,
                          uint64_t listen_blocks);
lean_object* lean_c2_act(lean_object* state, uint64_t k, lean_object* dsts);
lean_object* lean_c2_recv(lean_object* state, uint64_t k, lean_object* frame);
}

namespace loramesher {
namespace lean_proto {

namespace {

/// kind hasData dst src seq age sender phase hasItem hk hj
constexpr size_t kActionWords = 11;
constexpr size_t kDeliveryWords = 3;
/// senderBits phaseBits Tb Td Tf c
constexpr size_t kExtWords = 6;
/// dst src seq age kIn hk hj
constexpr size_t kItemWords = 7;
/// id off last
constexpr size_t kNeighbourWords = 3;

uint64_t WordAt(const Words& words, size_t at) {
    if (at >= words.size()) {
        throw std::runtime_error("lean_c2: state words end early");
    }
    return words[at];
}

}  // namespace

Bytes C2InitBytes(uint64_t me, const C2Params& params) {
    EnsureLeanInitialized();
    const C1Params& c = params.core;
    return TakeByteArray(lean_c2_init(
        me, c.p, c.d, c.w, c.deadline, c.dst_bits, c.src_bits, c.seq_bits,
        c.age_bits, params.sender_bits, params.phase_bits, params.beacon_period,
        params.discovery_period, params.forget_time, params.listen_blocks));
}

Bytes C2ActBytes(const Bytes& state, uint64_t k, const Bytes& dsts) {
    EnsureLeanInitialized();
    return TakeByteArray(
        lean_c2_act(NewByteArray(state), k, NewByteArray(dsts)));
}

Bytes C2RecvBytes(const Bytes& state, uint64_t k, const Bytes& frame) {
    EnsureLeanInitialized();
    return TakeByteArray(
        lean_c2_recv(NewByteArray(state), k, NewByteArray(frame)));
}

Words C2FrameWords(const C2Header& header) {
    if (header.data) {
        const C1Header& d = *header.data;
        return {1, d.dst, d.src, d.seq, d.age, header.sender, header.phase, 1};
    }
    return {0, 0, 0, 0, 0, header.sender, header.phase, 0};
}

C2State::C2State(uint64_t me, const C2Params& params)
    : words_(WordsOrThrow(C2InitBytes(me, params), "c2 init")) {}

C2Action C2State::Act(uint64_t k,
                      const std::vector<uint64_t>& new_destinations) {
    Words out = WordsOrThrow(
        C2ActBytes(ToBytes(words_), k, ToBytes(new_destinations)), "c2 act");
    if (out.size() <= kActionWords) {
        throw std::runtime_error("lean_c2: act returned no state");
    }
    C2Action action;
    action.kind = static_cast<C1ActKind>(out[0]);
    if (out[1] != 0) {
        action.header.data = C1Header{out[2], out[3], out[4], out[5]};
    }
    action.header.sender = out[6];
    action.header.phase = out[7];
    if (out[8] != 0) {
        action.item = C1Handle{out[9], out[10]};
    }
    words_.assign(out.begin() + kActionWords, out.end());
    return action;
}

std::optional<C1Handle> C2State::Recv(uint64_t k,
                                      const std::optional<C2Header>& frame) {
    Words frame_words;
    if (frame) {
        frame_words = C2FrameWords(*frame);
    }
    Words out = WordsOrThrow(
        C2RecvBytes(ToBytes(words_), k, ToBytes(frame_words)), "c2 recv");
    if (out.size() <= kDeliveryWords) {
        throw std::runtime_error("lean_c2: recv returned no state");
    }
    std::optional<C1Handle> delivered;
    if (out[0] != 0) {
        delivered = C1Handle{out[1], out[2]};
    }
    words_.assign(out.begin() + kDeliveryWords, out.end());
    return delivered;
}

std::vector<C2Neighbour> C2State::Neighbours() const {
    size_t at = kExtWords;
    at += 1 + WordAt(words_, at);                 // C1 state with its length
    at += 1 + WordAt(words_, at) * kItemWords;    // held messages
    const uint64_t count = WordAt(words_, at++);  // neighbour table
    std::vector<C2Neighbour> neighbours;
    for (uint64_t i = 0; i < count; ++i, at += kNeighbourWords) {
        neighbours.push_back({WordAt(words_, at), WordAt(words_, at + 1),
                              WordAt(words_, at + 2)});
    }
    return neighbours;
}

}  // namespace lean_proto
}  // namespace loramesher
