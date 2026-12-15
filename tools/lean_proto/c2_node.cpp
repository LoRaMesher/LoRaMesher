/**
 * @file c2_node.cpp
 * @brief Frames of the C2 nodes
 */
#include "c2_node.hpp"

#include "frame_fields.hpp"

namespace loramesher {
namespace lean_proto {

namespace {

constexpr uint64_t kBroadcast = 0xFFFF;

}  // namespace

Bytes EncodeC2Frame(const C2Header& header, const Bytes& payload) {
    Bytes frame;
    if (!header.data) {
        frame.reserve(kC2BeaconBytes);
        PutField(frame, kBroadcast, 2);
        PutField(frame, header.sender, 2);
        frame.push_back(kC2BeaconFrameType);
        PutField(frame, header.phase, 1);
        return frame;
    }
    const C1Header& data = *header.data;
    frame.reserve(kC2DataHeaderBytes + payload.size());
    PutField(frame, data.dst, 2);
    PutField(frame, data.src, 2);
    frame.push_back(kC2DataFrameType);
    PutField(frame, data.seq, 2);
    PutField(frame, data.age, 3);
    PutField(frame, header.sender, 2);
    PutField(frame, header.phase, 1);
    frame.insert(frame.end(), payload.begin(), payload.end());
    return frame;
}

std::optional<std::pair<C2Header, Bytes>> DecodeC2Frame(const Bytes& frame) {
    if (frame.size() == kC2BeaconBytes && frame[4] == kC2BeaconFrameType) {
        C2Header header;
        header.sender = GetField(frame, 2, 2);
        header.phase = GetField(frame, 5, 1);
        return std::make_pair(header, Bytes{});
    }
    if (frame.size() < kC2DataHeaderBytes || frame[4] != kC2DataFrameType) {
        return std::nullopt;
    }
    C2Header header;
    header.data = C1Header{GetField(frame, 0, 2), GetField(frame, 2, 2),
                           GetField(frame, 5, 2), GetField(frame, 7, 3)};
    header.sender = GetField(frame, 10, 2);
    header.phase = GetField(frame, 12, 1);
    return std::make_pair(
        header, Bytes(frame.begin() + kC2DataHeaderBytes, frame.end()));
}

}  // namespace lean_proto
}  // namespace loramesher
