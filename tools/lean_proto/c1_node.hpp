/**
 * @file c1_node.hpp
 * @brief Simulated node that runs the Lean C1 step function on the virtual
 * network (SlotNode with C1's frames)
 */
#pragma once

#include <cstdint>
#include <optional>
#include <utility>

#include "lean_c1.hpp"
#include "slot_node.hpp"

namespace loramesher {
namespace lean_proto {

/// Message type byte of C1 data frames (data range 0x1x of the accounting)
constexpr uint8_t kC1FrameType = 0x1C;
/// Header bytes of a C1 frame: dst(2), src(2), type, seq(2), age(3)
constexpr size_t kC1HeaderBytes = 10;

/// Frame bytes of a C1 header and payload
Bytes EncodeC1Frame(const C1Header& header, const Bytes& payload);
/// Header and payload of a C1 frame, std::nullopt if it is not one
std::optional<std::pair<C1Header, Bytes>> DecodeC1Frame(const Bytes& frame);

/// C1 as a protocol of SlotNode
struct C1Protocol {
    using Params = C1Params;
    using Header = C1Header;
    using State = C1State;
    static constexpr const char* kName = "c1";
    static constexpr bool kLearnsNeighbours = false;

    static Bytes Encode(const Header& header, const Bytes& payload) {
        return EncodeC1Frame(header, payload);
    }

    static std::optional<std::pair<Header, Bytes>> Decode(const Bytes& frame) {
        return DecodeC1Frame(frame);
    }

    static bool CarriesPayload(const Header& /*header*/) { return true; }

    /// Message key (source, sequence number) of a frame, if it carries data
    static std::optional<std::pair<uint64_t, uint64_t>> Key(
        const Header& header) {
        return std::make_pair(header.src, header.seq);
    }
};

using C1Node = SlotNode<C1Protocol>;
using Transmission = C1Node::Transmission;

}  // namespace lean_proto
}  // namespace loramesher
