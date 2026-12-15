/**
 * @file lean_lsc.cpp
 * @brief Calls into the LSC step functions compiled from Lean
 */
#include "lean_lsc.hpp"

#include "lean_bytes.hpp"

extern "C" {
lean_object* lean_lsc_init(uint64_t me, lean_object* params);
lean_object* lean_lsc_act(lean_object* state, uint64_t k, lean_object* dsts);
lean_object* lean_lsc_recv(lean_object* state, uint64_t k, lean_object* frame);
}

namespace loramesher {
namespace lean_proto {

Words LscParams::ToWords() const {
    Words words = ls.ToWords();
    words.push_back(c1);
    return words;
}

Bytes LscInitBytes(uint64_t me, const Bytes& params) {
    EnsureLeanInitialized();
    return TakeByteArray(lean_lsc_init(me, NewByteArray(params)));
}

Bytes LscActBytes(const Bytes& state, uint64_t k, const Bytes& dsts) {
    EnsureLeanInitialized();
    return TakeByteArray(
        lean_lsc_act(NewByteArray(state), k, NewByteArray(dsts)));
}

Bytes LscRecvBytes(const Bytes& state, uint64_t k, const Bytes& frame) {
    EnsureLeanInitialized();
    return TakeByteArray(
        lean_lsc_recv(NewByteArray(state), k, NewByteArray(frame)));
}

LscState::LscState(uint64_t me, const LscParams& params)
    : words_(WordsOrThrow(LscInitBytes(me, ToBytes(params.ToWords())),
                          "lsc init")),
      tag_(params.ls.sender_bits >= 64 ? 0
                                       : uint64_t{1} << params.ls.sender_bits) {
}

LspAction LscState::Act(uint64_t k,
                        const std::vector<uint64_t>& new_destinations) {
    const Words out = WordsOrThrow(
        LscActBytes(ToBytes(words_), k, ToBytes(new_destinations)), "lsc act");
    return LspTakeAction(out, words_);
}

std::optional<C1Handle> LscState::Recv(uint64_t k,
                                       const std::optional<LspHeader>& frame) {
    Words frame_words;
    if (frame) {
        frame_words = LspFrameWords(*frame);
    }
    const Words out = WordsOrThrow(
        LscRecvBytes(ToBytes(words_), k, ToBytes(frame_words)), "lsc recv");
    return LspTakeDelivery(out, words_);
}

std::optional<uint64_t> LscState::FrozenResidue() const {
    return LspFrozenResidueOf(words_);
}

std::vector<LspNeighbour> LscState::Neighbours() const {
    return LspNeighboursOf(words_);
}

std::vector<LspFar> LscState::FarEntries() const {
    std::vector<LspFar> two;
    for (const LspFar& entry : LspFarEntriesOf(words_)) {
        if (entry.via < tag_) {
            two.push_back(entry);
        }
    }
    return two;
}

std::vector<LscThreeHop> LscState::ThreeHopEntries() const {
    std::vector<LscThreeHop> three;
    for (const LspFar& entry : LspFarEntriesOf(words_)) {
        if (entry.via >= tag_) {
            three.push_back(
                {entry.id, entry.via - tag_, entry.residue, entry.last});
        }
    }
    return three;
}

}  // namespace lean_proto
}  // namespace loramesher
