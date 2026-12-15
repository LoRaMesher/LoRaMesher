/**
 * @file lsc_node.hpp
 * @brief Simulated node that runs the Lean LSC step function on the virtual
 * network (SlotNode with LSC's frames)
 *
 * LSC's frames have LSP's layout (lsp_node.hpp) with their own type bytes:
 * data frame dst(2) src(2) type 0x1F seq(1) age(2) sender(2) phase(2) n
 * (id res)*n payload, beacon 0xFFFF sender(2) type 0x2D phase(2) n (id res)*n.
 * The list holds up to c1 neighbour entries and up to c1 marked two-hop
 * entries (res >= S) per neighbour: at most 20 entries for c1 = 4, so a data
 * frame with an 8-byte payload has at most 61 bytes.
 */
#pragma once

#include <cstdint>
#include <optional>
#include <utility>

#include "lean_lsc.hpp"
#include "lsp_node.hpp"
#include "slot_node.hpp"

namespace loramesher {
namespace lean_proto {

/// Message type byte of LSC data frames (data range 0x1x of the accounting)
constexpr uint8_t kLscDataFrameType = 0x1F;
/// Message type byte of LSC beacons (control, outside the data range)
constexpr uint8_t kLscBeaconFrameType = 0x2D;

constexpr LsFrameTypes kLscFrameTypes{kLscDataFrameType, kLscBeaconFrameType};

/// Frame bytes of an LSC header and payload (a beacon has no payload)
inline Bytes EncodeLscFrame(const LspHeader& header, const Bytes& payload) {
    return EncodeLsFrame(header, payload, kLscFrameTypes);
}

/// Header and payload of an LSC frame, std::nullopt if it is not one
inline std::optional<std::pair<LspHeader, Bytes>> DecodeLscFrame(
    const Bytes& frame) {
    return DecodeLsFrame(frame, kLscFrameTypes);
}

/// LSC as a protocol of SlotNode
struct LscProtocol {
    using Params = LscParams;
    using Header = LspHeader;
    using State = LscState;
    static constexpr const char* kName = "lsc";
    static constexpr bool kLearnsNeighbours = true;

    static Bytes Encode(const Header& header, const Bytes& payload) {
        return EncodeLscFrame(header, payload);
    }

    static std::optional<std::pair<Header, Bytes>> Decode(const Bytes& frame) {
        return DecodeLscFrame(frame);
    }

    static bool CarriesPayload(const Header& header) {
        return header.data.has_value();
    }

    /// The header conforms to the frame fields of the proved instance
    static bool Conforms(const Header& header, const Params& params) {
        return LscHeaderConforms(header, params);
    }
};

using LscNode = SlotNode<LscProtocol>;

}  // namespace lean_proto
}  // namespace loramesher
