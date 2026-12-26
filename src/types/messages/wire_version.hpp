/**
 * @file wire_version.hpp
 * @brief Version, layout flags and configuration hash of the versioned sync
 *        beacon
 */

#pragma once

#include <cstddef>
#include <cstdint>

#include "utils/compat/span.hpp"

namespace loramesher {
namespace wire {

/// Wire version this firmware speaks. 0 is never sent, 7 is reserved.
inline constexpr uint8_t kWireVersion = 1;

/// Number of bits of `layout_flags` in the `ver_flags` byte
inline constexpr uint8_t kLayoutFlagBits = 5;

/// Mask of `layout_flags` in the `ver_flags` byte
inline constexpr uint8_t kLayoutFlagsMask = 0x1F;

/// Layout flag: the data band uses the interleaved order
/// (SlotConfig::data_band_order)
inline constexpr uint8_t kLayoutFlagDataBandOrder = 0x01;

/// Layout flags this firmware implements. Every layout flag changes the
/// slot table or the frame format, so a beacon with any other bit set is
/// refused, and so is a beacon whose implemented flags differ from the
/// node's own configuration.
inline constexpr uint8_t kSupportedLayoutFlags = kLayoutFlagDataBandOrder;

/// Layout flag bit 1: the beacon carries a network time and an
/// authentication tag. Set in every beacon of a network in authenticated
/// mode and in no other.
inline constexpr uint8_t kLayoutFlagProtected = 0x02;

/// Bytes the network time adds to a beacon with kLayoutFlagProtected
inline constexpr size_t kBeaconNetTimeSize = 4;

/// Layout flag bit 2: the tag of the beacon is 8 bytes long. Set in every
/// beacon of a network in authenticated mode, together with
/// kLayoutFlagProtected.
inline constexpr uint8_t kLayoutFlagBeaconTag8 = 0x04;

/// Layout flag bit 3: the frames of the network are encrypted. Set in
/// every beacon of a network in authenticated mode, together with the two
/// flags before it.
inline constexpr uint8_t kLayoutFlagEncrypted = 0x08;

/// Layout flags of a beacon in authenticated mode
inline constexpr uint8_t kAuthenticatedLayoutFlags =
    kLayoutFlagProtected | kLayoutFlagBeaconTag8 | kLayoutFlagEncrypted;

/// Bytes of tag at the end of a beacon with kLayoutFlagBeaconTag8
inline constexpr size_t kBeaconTagSize = 8;

/// Bytes of tag at the end of every other frame in authenticated mode
inline constexpr size_t kFrameTagSize = 4;

/// Bytes a beacon in authenticated mode is longer on air than a plain one:
/// its network time and its tag
inline constexpr size_t kAuthenticatedBeaconExtra =
    kBeaconNetTimeSize + kBeaconTagSize;

/// Value of `config_hash` that a receiver does not check
inline constexpr uint8_t kConfigHashUnchecked = 0x00;

/// Largest hop count and network depth the packed `hops` byte can carry
inline constexpr uint8_t kMaxPackedHops = 15;

/// Largest propagation delay the 3-byte field can carry, in milliseconds
inline constexpr uint32_t kMaxPropagationDelayMs = 0x00FFFFFF;

/**
 * @brief Build the `ver_flags` byte
 *
 * @param wire_version Version in bits 7 to 5
 * @param layout_flags Flags in bits 4 to 0
 */
constexpr uint8_t MakeVerFlags(uint8_t wire_version, uint8_t layout_flags) {
    return static_cast<uint8_t>((wire_version << kLayoutFlagBits) |
                                (layout_flags & kLayoutFlagsMask));
}

/// Wire version carried in a `ver_flags` byte
constexpr uint8_t GetWireVersion(uint8_t ver_flags) {
    return static_cast<uint8_t>(ver_flags >> kLayoutFlagBits);
}

/// Layout flags carried in a `ver_flags` byte
constexpr uint8_t GetLayoutFlags(uint8_t ver_flags) {
    return static_cast<uint8_t>(ver_flags & kLayoutFlagsMask);
}

/**
 * @brief CRC-8 with polynomial 0x07, initial value 0x00, no reflection
 *
 * @param data Bytes to check
 * @return uint8_t CRC of the bytes
 */
constexpr uint8_t Crc8(std::span<const uint8_t> data) {
    uint8_t crc = 0;
    for (uint8_t byte : data) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) {
            crc = static_cast<uint8_t>((crc & 0x80) ? ((crc << 1) ^ 0x07)
                                                    : (crc << 1));
        }
    }
    return crc;
}

/// Why a node does not synchronise to a sync beacon it received
enum class BeaconRefusal : uint8_t {
    kNone = 0,          ///< The beacon is compatible
    kLegacyFormat,      ///< Sync beacon of release 2.0.0 (type 0x46)
    kSize,              ///< Payload size differs from the layout
    kOtherWireVersion,  ///< Another wire version
    kLayoutFlags,       ///< A layout flag this firmware does not implement
    kConfigHash,        ///< Another shared configuration
};

/// What a node reports about a network whose beacons it refuses
struct IncompatibleNetwork {
    BeaconRefusal reason = BeaconRefusal::kNone;
    uint16_t network_id = 0;       ///< 0 when the beacon could not be read
    uint16_t network_manager = 0;  ///< 0 when the beacon could not be read
    uint8_t seen = 0;      ///< Value in the beacon for the refused field
    uint8_t expected = 0;  ///< Value this node expects for that field
};

}  // namespace wire
}  // namespace loramesher
