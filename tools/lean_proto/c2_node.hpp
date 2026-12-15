/**
 * @file c2_node.hpp
 * @brief Simulated node that runs the Lean C2 step function on the virtual
 * network (SlotNode with C2's frames)
 */
#pragma once

#include <cstdint>
#include <optional>
#include <utility>

#include "lean_c2.hpp"
#include "slot_node.hpp"

namespace loramesher {
namespace lean_proto {

/// Message type byte of C2 data frames (data range 0x1x of the accounting)
constexpr uint8_t kC2DataFrameType = 0x1D;
/// Message type byte of C2 beacons (control, outside the data range)
constexpr uint8_t kC2BeaconFrameType = 0x2B;
/// dst(2) src(2) type seq(2) age(3) sender(2) phase
constexpr size_t kC2DataHeaderBytes = 13;
/// broadcast dst(2) sender(2) type phase
constexpr size_t kC2BeaconBytes = 6;

/// Frame bytes of a C2 header and payload (a beacon has no payload)
Bytes EncodeC2Frame(const C2Header& header, const Bytes& payload);
/// Header and payload of a C2 frame, std::nullopt if it is not one
std::optional<std::pair<C2Header, Bytes>> DecodeC2Frame(const Bytes& frame);

/// C2 as a protocol of SlotNode
struct C2Protocol {
    using Params = C2Params;
    using Header = C2Header;
    using State = C2State;
    static constexpr const char* kName = "c2";
    static constexpr bool kLearnsNeighbours = true;

    static Bytes Encode(const Header& header, const Bytes& payload) {
        return EncodeC2Frame(header, payload);
    }

    static std::optional<std::pair<Header, Bytes>> Decode(const Bytes& frame) {
        return DecodeC2Frame(frame);
    }

    static bool CarriesPayload(const Header& header) {
        return header.data.has_value();
    }

    /// Message key (source, sequence number) of a frame, if it carries data
    static std::optional<std::pair<uint64_t, uint64_t>> Key(
        const Header& header) {
        if (!header.data) {
            return std::nullopt;
        }
        return std::make_pair(header.data->src, header.data->seq);
    }
};

using C2Node = SlotNode<C2Protocol>;

}  // namespace lean_proto
}  // namespace loramesher
