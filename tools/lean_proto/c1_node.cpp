/**
 * @file c1_node.cpp
 * @brief Frames of the C1 nodes
 */
#include "c1_node.hpp"

#include "frame_fields.hpp"

namespace loramesher {
namespace lean_proto {

Bytes EncodeC1Frame(const C1Header& header, const Bytes& payload) {
    Bytes frame;
    frame.reserve(kC1HeaderBytes + payload.size());
    PutField(frame, header.dst, 2);
    PutField(frame, header.src, 2);
    frame.push_back(kC1FrameType);
    PutField(frame, header.seq, 2);
    PutField(frame, header.age, 3);
    frame.insert(frame.end(), payload.begin(), payload.end());
    return frame;
}

std::optional<std::pair<C1Header, Bytes>> DecodeC1Frame(const Bytes& frame) {
    if (frame.size() < kC1HeaderBytes || frame[4] != kC1FrameType) {
        return std::nullopt;
    }
    C1Header header{GetField(frame, 0, 2), GetField(frame, 2, 2),
                    GetField(frame, 5, 2), GetField(frame, 7, 3)};
    return std::make_pair(header,
                          Bytes(frame.begin() + kC1HeaderBytes, frame.end()));
}

}  // namespace lean_proto
}  // namespace loramesher
