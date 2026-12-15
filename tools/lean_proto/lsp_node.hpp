/**
 * @file lsp_node.hpp
 * @brief Simulated node that runs the Lean LSP step function on the virtual
 * network (SlotNode with LSP's frames)
 */
#pragma once

#include <cstdint>
#include <optional>
#include <utility>

#include "lean_lsp.hpp"
#include "slot_node.hpp"

namespace loramesher {
namespace lean_proto {

/// Message type byte of LSP data frames (data range 0x1x of the accounting)
constexpr uint8_t kLspDataFrameType = 0x1E;
/// Message type byte of LSP beacons (control, outside the data range)
constexpr uint8_t kLspBeaconFrameType = 0x2C;
/// dst(2) src(2) type seq age(2) sender(2) phase(2) n, then n (id, res)
constexpr size_t kLspDataHeaderBytes = 13;
/// broadcast(2) sender(2) type phase(2) n, then n (id, res)
constexpr size_t kLspBeaconHeaderBytes = 8;

/// Frame bytes of an LSP header and payload (a beacon has no payload)
Bytes EncodeLspFrame(const LspHeader& header, const Bytes& payload);
/// Header and payload of an LSP frame, std::nullopt if it is not one
std::optional<std::pair<LspHeader, Bytes>> DecodeLspFrame(const Bytes& frame);

/// LSP as a protocol of SlotNode
struct LspProtocol {
    using Params = LspParams;
    using Header = LspHeader;
    using State = LspState;
    static constexpr const char* kName = "lsp";
    static constexpr bool kLearnsNeighbours = true;

    static Bytes Encode(const Header& header, const Bytes& payload) {
        return EncodeLspFrame(header, payload);
    }

    static std::optional<std::pair<Header, Bytes>> Decode(const Bytes& frame) {
        return DecodeLspFrame(frame);
    }

    static bool CarriesPayload(const Header& header) {
        return header.data.has_value();
    }

    /// The header conforms to the frame fields of the proved instance
    static bool Conforms(const Header& header, const Params& params) {
        return LspHeaderConforms(header, params);
    }
};

using LspNode = SlotNode<LspProtocol>;

}  // namespace lean_proto
}  // namespace loramesher
