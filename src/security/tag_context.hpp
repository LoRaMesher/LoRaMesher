/**
 * @file tag_context.hpp
 * @brief Constants of the authenticated mode and the context a tag covers
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace loramesher {
namespace security {

/// Bytes of tag at the end of every protected frame but the sync beacon
constexpr size_t kTagSize = 4;
/// Bytes of tag at the end of a sync beacon. A beacon is accepted in any
/// slot and at any later time, so its tag is the longer one.
constexpr size_t kBeaconTagSize = 8;
/// Bytes of context in front of the frame in the tag input
constexpr size_t kContextSize = 13;
/// Bit of the type byte that marks a protected frame
constexpr uint8_t kProtectedTypeBit = 0x80;
/// Bit of a protected type byte that says the frame is encrypted. Every
/// protected frame has it set. A protected frame without it has the layout
/// of an earlier firmware and is refused.
constexpr uint8_t kEncryptedTypeBit = 0x08;
/// The two bits a plain type byte gains on the air
constexpr uint8_t kSealedTypeBits = kProtectedTypeBit | kEncryptedTypeBit;
/// Bytes at the start of a frame that are encrypted: destination and source
constexpr size_t kEncryptedHeadSize = 4;
/// Bytes of the value the keystream of a frame is made from
constexpr size_t kKeystreamSeedSize = 16;

/// Bits of the term and of the superframe number in the network time
constexpr uint8_t kTermBits = 20;
constexpr uint8_t kSfBits = 12;
/// Last term
constexpr uint32_t kTermMax = (1u << kTermBits) - 1;
/// Last superframe number of a term
constexpr uint32_t kSfMax = (1u << kSfBits) - 1;

/// Superframes a node runs after its last verified beacon, ordinary frames
constexpr uint32_t kTimeWindow = 1;
/// The same for election claims
constexpr uint32_t kElectionWindow = 16;
/// Largest forward jump of the network time followed without a rejoin
constexpr uint32_t kJumpMax = 65536;
/// Failed checks between two writes of the count to flash
constexpr uint32_t kFailFlushStep = 1024;
/// Failed checks at which an event is raised
constexpr uint32_t kFailNotice = 1u << 10;
constexpr uint32_t kFailWarning = 1u << 16;
constexpr uint32_t kFailKeyChange = 1u << 20;
/// Terms within kTermRatePeriodMs that raise an event
constexpr uint32_t kTermRateLimit = 16;
constexpr uint32_t kTermRatePeriodMs = 24u * 60u * 60u * 1000u;
/// Join challenges a node remembers for the answers it sends. After a
/// change of manager every member joins again, many of them through the
/// same node, so the table holds a small network at once.
constexpr size_t kSponsorChallenges = 8;

/// Builds a network time from a term and a superframe number
constexpr uint32_t MakeNetTime(uint32_t term, uint32_t sf) {
    return (term << kSfBits) | (sf & kSfMax);
}

/// Term of a network time
constexpr uint32_t TermOf(uint32_t net_time) {
    return net_time >> kSfBits;
}

/// Superframe number of a network time inside its term
constexpr uint32_t SfOf(uint32_t net_time) {
    return net_time & kSfMax;
}

/// What kind of frame a tag belongs to
enum class TagDomain : uint8_t {
    kOrdinary = 0x01,           ///< Every frame without a domain of its own
    kBeacon = 0x02,             ///< Sync beacon
    kFinalJoinResponse = 0x03,  ///< Join answer on its last hop
};

/// Network time and slot in which a frame starts
struct Stamp {
    uint32_t net_time = 0;
    uint16_t slot = 0;

    constexpr bool operator==(const Stamp& other) const {
        return net_time == other.net_time && slot == other.slot;
    }

    constexpr bool operator!=(const Stamp& other) const {
        return !(*this == other);
    }

    constexpr bool operator<(const Stamp& other) const {
        return net_time < other.net_time ||
               (net_time == other.net_time && slot < other.slot);
    }

    constexpr bool operator>(const Stamp& other) const { return other < *this; }
};

/// Values a tag covers that are not sent
struct TagContext {
    TagDomain domain = TagDomain::kOrdinary;
    uint16_t network_id = 0;
    uint16_t owner = 0;     ///< Node that started the term
    uint32_t net_time = 0;  ///< term << 12 | superframe number
    uint16_t slot = 0;      ///< Slot in which the frame starts, 0 for a beacon
    uint16_t tx = 0;        ///< Reserved, 0
};

/**
 * @brief Encodes a context as the 13 bytes that precede the frame in the tag
 * input, integers little-endian
 */
constexpr std::array<uint8_t, kContextSize> EncodeContext(
    const TagContext& context) {
    return {
        static_cast<uint8_t>(context.domain),
        static_cast<uint8_t>(context.network_id & 0xFF),
        static_cast<uint8_t>(context.network_id >> 8),
        static_cast<uint8_t>(context.owner & 0xFF),
        static_cast<uint8_t>(context.owner >> 8),
        static_cast<uint8_t>(context.net_time & 0xFF),
        static_cast<uint8_t>((context.net_time >> 8) & 0xFF),
        static_cast<uint8_t>((context.net_time >> 16) & 0xFF),
        static_cast<uint8_t>((context.net_time >> 24) & 0xFF),
        static_cast<uint8_t>(context.slot & 0xFF),
        static_cast<uint8_t>(context.slot >> 8),
        static_cast<uint8_t>(context.tx & 0xFF),
        static_cast<uint8_t>(context.tx >> 8),
    };
}

}  // namespace security
}  // namespace loramesher
