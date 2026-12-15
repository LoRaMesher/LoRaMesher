/**
 * @file lsp_node.cpp
 * @brief Frames of the LSP nodes (and of the LSC nodes, which carry the same
 * header with other type bytes)
 */
#include "lsp_node.hpp"

#include "frame_fields.hpp"

namespace loramesher {
namespace lean_proto {

namespace {

constexpr uint64_t kBroadcast = 0xFFFF;

void PutEntries(Bytes& frame, const LspHeader& header) {
    PutField(frame, header.entries.size(), 1);
    for (const auto& [id, residue] : header.entries) {
        PutField(frame, id, 1);
        PutField(frame, residue, 1);
    }
}

/// Reads n entries at @p at; false when the frame is too short
bool GetEntries(const Bytes& frame, size_t at, LspHeader& header) {
    const size_t count = frame[at];
    if (frame.size() < at + 1 + 2 * count) {
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        header.entries.emplace_back(frame[at + 1 + 2 * i],
                                    frame[at + 2 + 2 * i]);
    }
    return true;
}

}  // namespace

Bytes EncodeLsFrame(const LspHeader& header, const Bytes& payload,
                    const LsFrameTypes& types) {
    Bytes frame;
    if (!header.data) {
        frame.reserve(kLspBeaconHeaderBytes + 2 * header.entries.size());
        PutField(frame, kBroadcast, 2);
        PutField(frame, header.sender, 2);
        frame.push_back(types.beacon);
        PutField(frame, header.phase, 2);
        PutEntries(frame, header);
        return frame;
    }
    const C1Header& data = *header.data;
    frame.reserve(kLspDataHeaderBytes + 2 * header.entries.size() +
                  payload.size());
    PutField(frame, data.dst, 2);
    PutField(frame, data.src, 2);
    frame.push_back(types.data);
    PutField(frame, data.seq, 1);
    PutField(frame, data.age, 2);
    PutField(frame, header.sender, 2);
    PutField(frame, header.phase, 2);
    PutEntries(frame, header);
    frame.insert(frame.end(), payload.begin(), payload.end());
    return frame;
}

std::optional<std::pair<LspHeader, Bytes>> DecodeLsFrame(
    const Bytes& frame, const LsFrameTypes& types) {
    if (frame.size() >= kLspBeaconHeaderBytes && frame[4] == types.beacon) {
        LspHeader header;
        header.sender = GetField(frame, 2, 2);
        header.phase = GetField(frame, 5, 2);
        if (!GetEntries(frame, 7, header) ||
            frame.size() != kLspBeaconHeaderBytes + 2 * header.entries.size()) {
            return std::nullopt;
        }
        return std::make_pair(header, Bytes{});
    }
    if (frame.size() < kLspDataHeaderBytes || frame[4] != types.data) {
        return std::nullopt;
    }
    LspHeader header;
    header.data = C1Header{GetField(frame, 0, 2), GetField(frame, 2, 2),
                           GetField(frame, 5, 1), GetField(frame, 6, 2)};
    header.sender = GetField(frame, 8, 2);
    header.phase = GetField(frame, 10, 2);
    if (!GetEntries(frame, 12, header)) {
        return std::nullopt;
    }
    const size_t payload_at = kLspDataHeaderBytes + 2 * header.entries.size();
    return std::make_pair(
        header, Bytes(frame.begin() + static_cast<std::ptrdiff_t>(payload_at),
                      frame.end()));
}

Bytes EncodeLspFrame(const LspHeader& header, const Bytes& payload) {
    return EncodeLsFrame(header, payload, kLspFrameTypes);
}

std::optional<std::pair<LspHeader, Bytes>> DecodeLspFrame(const Bytes& frame) {
    return DecodeLsFrame(frame, kLspFrameTypes);
}

}  // namespace lean_proto
}  // namespace loramesher
