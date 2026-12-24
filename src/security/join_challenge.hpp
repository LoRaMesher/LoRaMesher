/**
 * @file join_challenge.hpp
 * @brief Join challenges of a joining node and the challenges a member
 * remembers for the answers it sends
 */

#pragma once

#include <array>
#include <cstdint>
#include <optional>

#include "security/security_store.hpp"
#include "security/tag_context.hpp"
#include "types/messages/base_header.hpp"

namespace loramesher {
namespace security {

/// Bytes of a join challenge on air: boot number (3), sequence (1)
constexpr size_t kChallengeSize = 4;

/// Encodes a challenge as its 4 bytes, little-endian
constexpr std::array<uint8_t, kChallengeSize> EncodeChallenge(
    uint32_t challenge) {
    return {static_cast<uint8_t>(challenge & 0xFF),
            static_cast<uint8_t>((challenge >> 8) & 0xFF),
            static_cast<uint8_t>((challenge >> 16) & 0xFF),
            static_cast<uint8_t>((challenge >> 24) & 0xFF)};
}

/// Reads a challenge from its 4 bytes
constexpr uint32_t DecodeChallenge(const uint8_t* bytes) {
    return static_cast<uint32_t>(bytes[0]) |
           (static_cast<uint32_t>(bytes[1]) << 8) |
           (static_cast<uint32_t>(bytes[2]) << 16) |
           (static_cast<uint32_t>(bytes[3]) << 24);
}

/**
 * @brief Source of challenges that are new for this node under its key
 *
 * A challenge is the low 24 bits of a boot number kept in flash and a
 * sequence number kept in RAM. The boot number is raised and written before
 * the first challenge after every start or resume, and again when the
 * sequence number is used up. No random source is involved.
 */
class JoinChallenge {
   public:
    /// Last sequence number used with one boot number
    static constexpr uint8_t kLastSequence = 254;

    /**
     * @brief Makes the next challenge
     *
     * @param record The node's security record, updated when a new boot
     * number is taken
     * @param store Where the record is written before the challenge is used
     * @return The challenge, or nothing when the write failed
     */
    std::optional<uint32_t> Next(SecurityRecord& record, ISecurityStore& store);

    /// Forgets the boot number in use, as after a start or a resume
    void Restart() { boot_written_ = false; }

   private:
    bool boot_written_ = false;
    uint32_t boot_ = 0;
    uint8_t next_sequence_ = 0;
};

/**
 * @brief Challenges of the join requests a node heard on their first hop
 *
 * The node that sends the last hop of a join answer looks the challenge up
 * here. An entry lives until a given network time. With the table full the
 * oldest entry is replaced.
 */
class SponsorTable {
   public:
    /// Remembers the challenge of a joiner until @p expiry (network time)
    void Remember(AddressType joiner, uint32_t challenge, uint64_t expiry);

    /// Challenge stored for a joiner and still alive at @p now
    std::optional<uint32_t> Find(AddressType joiner, uint32_t now) const;

    /// Drops every entry
    void Clear();

   private:
    struct Entry {
        bool used = false;
        AddressType joiner = 0;
        uint32_t challenge = 0;
        uint64_t expiry = 0;
        uint32_t order = 0;
    };

    std::array<Entry, kSponsorChallenges> entries_{};
    uint32_t next_order_ = 0;
};

}  // namespace security
}  // namespace loramesher
