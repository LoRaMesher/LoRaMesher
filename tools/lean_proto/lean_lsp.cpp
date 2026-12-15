/**
 * @file lean_lsp.cpp
 * @brief Calls into the LSP step functions compiled from Lean
 */
#include "lean_lsp.hpp"

#include <stdexcept>

#include "lean_bytes.hpp"

extern "C" {
lean_object* lean_lsp_init(uint64_t me, lean_object* params);
lean_object* lean_lsp_act(lean_object* state, uint64_t k, lean_object* dsts);
lean_object* lean_lsp_recv(lean_object* state, uint64_t k, lean_object* frame);
}

namespace loramesher {
namespace lean_proto {

namespace {

constexpr size_t kDeliveryWords = 3;
/// S Tsw Tfz Tb Tf chunk senderBits phaseBits q p g d w
constexpr size_t kExtWords = 13;
/// hasRes res
constexpr size_t kResWords = 2;
/// id off res last; id via res last
constexpr size_t kEntryWords = 4;

uint64_t WordAt(const Words& words, size_t at) {
    if (at >= words.size()) {
        throw std::runtime_error("lean_lsp: words end early");
    }
    return words[at];
}

bool Fits(uint64_t value, uint64_t bits) {
    return bits >= 64 || value < (uint64_t{1} << bits);
}

}  // namespace

Words LspParams::ToWords() const {
    return {q,
            p,
            g,
            d,
            w,
            schedule,
            switch_slot,
            freeze_slot,
            beacon_frames,
            forget_time,
            chunk,
            sender_bits,
            phase_bits,
            alarm_deadline,
            telemetry_deadline,
            dst_bits,
            src_bits,
            seq_bits,
            age_bits};
}

Bytes LspInitBytes(uint64_t me, const Bytes& params) {
    EnsureLeanInitialized();
    return TakeByteArray(lean_lsp_init(me, NewByteArray(params)));
}

Bytes LspActBytes(const Bytes& state, uint64_t k, const Bytes& dsts) {
    EnsureLeanInitialized();
    return TakeByteArray(
        lean_lsp_act(NewByteArray(state), k, NewByteArray(dsts)));
}

Bytes LspRecvBytes(const Bytes& state, uint64_t k, const Bytes& frame) {
    EnsureLeanInitialized();
    return TakeByteArray(
        lean_lsp_recv(NewByteArray(state), k, NewByteArray(frame)));
}

Words LspHeaderWords(const LspHeader& header) {
    Words words;
    if (header.data) {
        const C1Header& d = *header.data;
        words = {1, d.dst, d.src, d.seq, d.age};
    } else {
        words = {0, 0, 0, 0, 0};
    }
    words.push_back(header.sender);
    words.push_back(header.phase);
    words.push_back(header.entries.size());
    for (const auto& [id, residue] : header.entries) {
        words.push_back(id);
        words.push_back(residue);
    }
    return words;
}

Words LspFrameWords(const LspHeader& header) {
    Words words = LspHeaderWords(header);
    words.push_back(header.data ? 1 : 0);
    return words;
}

uint64_t LspHandOverSlot(uint64_t requested, uint64_t boot, bool alarm) {
    const uint64_t t = requested > boot ? requested : boot;
    const bool even = (t - boot) % 2 == 0;
    return even == alarm ? t : t + 1;
}

bool LspHeaderConforms(const LspHeader& header, const LspParams& params) {
    if (header.data) {
        const C1Header& d = *header.data;
        if (!Fits(d.dst, params.dst_bits) || !Fits(d.src, params.src_bits) ||
            !Fits(d.seq, params.seq_bits) || !Fits(d.age, params.age_bits)) {
            return false;
        }
    }
    if (!Fits(header.sender, params.sender_bits) ||
        !Fits(header.phase, params.phase_bits) ||
        header.entries.size() > params.chunk) {
        return false;
    }
    for (const auto& [id, residue] : header.entries) {
        if (!Fits(id, params.sender_bits) ||
            !Fits(residue, params.phase_bits)) {
            return false;
        }
    }
    return true;
}

LspAction LspTakeAction(const Words& out, Words& state) {
    LspAction action;
    action.kind = static_cast<C1ActKind>(WordAt(out, 0));
    if (WordAt(out, 1) != 0) {
        action.header.data = C1Header{WordAt(out, 2), WordAt(out, 3),
                                      WordAt(out, 4), WordAt(out, 5)};
    }
    action.header.sender = WordAt(out, 6);
    action.header.phase = WordAt(out, 7);
    const uint64_t count = WordAt(out, 8);
    size_t at = 9;
    for (uint64_t i = 0; i < count; ++i, at += 2) {
        action.header.entries.emplace_back(WordAt(out, at),
                                           WordAt(out, at + 1));
    }
    if (WordAt(out, at) != 0) {
        action.item = C1Handle{WordAt(out, at + 1), WordAt(out, at + 2)};
    }
    at += 3;
    if (out.size() <= at) {
        throw std::runtime_error("lean_lsp: act returned no state");
    }
    state.assign(out.begin() + static_cast<std::ptrdiff_t>(at), out.end());
    return action;
}

std::optional<C1Handle> LspTakeDelivery(const Words& out, Words& state) {
    if (out.size() <= kDeliveryWords) {
        throw std::runtime_error("lean_lsp: recv returned no state");
    }
    std::optional<C1Handle> delivered;
    if (out[0] != 0) {
        delivered = C1Handle{out[1], out[2]};
    }
    state.assign(out.begin() + kDeliveryWords, out.end());
    return delivered;
}

std::optional<uint64_t> LspFrozenResidueOf(const Words& state) {
    if (WordAt(state, kExtWords) == 0) {
        return std::nullopt;
    }
    return WordAt(state, kExtWords + 1);
}

std::vector<LspNeighbour> LspNeighboursOf(const Words& state) {
    size_t at = kExtWords + kResWords;
    const uint64_t count = WordAt(state, at++);
    std::vector<LspNeighbour> neighbours;
    for (uint64_t i = 0; i < count; ++i, at += kEntryWords) {
        neighbours.push_back({WordAt(state, at), WordAt(state, at + 1),
                              WordAt(state, at + 2), WordAt(state, at + 3)});
    }
    return neighbours;
}

std::vector<LspFar> LspFarEntriesOf(const Words& state) {
    size_t at = kExtWords + kResWords;
    at += 1 + WordAt(state, at) * kEntryWords;  // neighbour table
    const uint64_t count = WordAt(state, at++);
    std::vector<LspFar> far;
    for (uint64_t i = 0; i < count; ++i, at += kEntryWords) {
        far.push_back({WordAt(state, at), WordAt(state, at + 1),
                       WordAt(state, at + 2), WordAt(state, at + 3)});
    }
    return far;
}

LspState::LspState(uint64_t me, const LspParams& params)
    : words_(WordsOrThrow(LspInitBytes(me, ToBytes(params.ToWords())),
                          "lsp init")) {}

LspAction LspState::Act(uint64_t k,
                        const std::vector<uint64_t>& new_destinations) {
    const Words out = WordsOrThrow(
        LspActBytes(ToBytes(words_), k, ToBytes(new_destinations)), "lsp act");
    return LspTakeAction(out, words_);
}

std::optional<C1Handle> LspState::Recv(uint64_t k,
                                       const std::optional<LspHeader>& frame) {
    Words frame_words;
    if (frame) {
        frame_words = LspFrameWords(*frame);
    }
    const Words out = WordsOrThrow(
        LspRecvBytes(ToBytes(words_), k, ToBytes(frame_words)), "lsp recv");
    return LspTakeDelivery(out, words_);
}

std::optional<uint64_t> LspState::FrozenResidue() const {
    return LspFrozenResidueOf(words_);
}

std::vector<LspNeighbour> LspState::Neighbours() const {
    return LspNeighboursOf(words_);
}

std::vector<LspFar> LspState::FarEntries() const {
    return LspFarEntriesOf(words_);
}

}  // namespace lean_proto
}  // namespace loramesher
