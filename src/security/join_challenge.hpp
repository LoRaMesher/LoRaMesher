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
    /// Last boot number: the field has 24 bits and never starts again
    static constexpr uint32_t kLastBootNumber = 0x00FFFFFFu;

    /**
     * @brief Makes the next challenge
     *
     * @param record The node's security record, updated when a new boot
     * number is taken
     * @param store Where the record is written before the challenge is used
     * @return The challenge, or nothing when the write failed or the last
     * boot number is used up
     */
    std::optional<uint32_t> Next(SecurityRecord& record, ISecurityStore& store);

    /**
     * @brief Takes and writes the boot number of the next challenges now
     *
     * Next() then makes a challenge without a write. With @p renew a boot
     * number in use is replaced as well.
     *
     * @return false when the write failed or no boot number is left
     */
    bool Prepare(SecurityRecord& record, ISecurityStore& store,
                 bool renew = false);

    /// A boot number is written and has sequence numbers left
    bool Ready() const {
        return boot_written_ && next_sequence_ <= kLastSequence;
    }

    /// Fewer than kSequenceReserve sequence numbers are left
    bool NearlyUsedUp() const {
        return boot_written_ &&
               next_sequence_ + kSequenceReserve > kLastSequence;
    }

    /// Sequence numbers left at which a new boot number is written ahead
    static constexpr uint8_t kSequenceReserve = 8;

    /// The last boot number is used up: no challenge is left under this key
    bool Exhausted() const { return exhausted_; }

    /// Forgets the boot number in use, as after a start or a resume
    void Restart() { boot_written_ = false; }

   private:
    bool boot_written_ = false;
    bool exhausted_ = false;
    uint32_t boot_ = 0;
    uint8_t next_sequence_ = 0;
};

/**
 * @brief Challenges of the join requests a node heard on their first hop
 *
 * The node that sends the last hop of a join answer looks the challenge up
 * here, with the reception of the request, which it reports in the answer.
 * An entry lives until a given network time. With the table full an entry
 * whose time is over is replaced, and the oldest one when all are alive.
 * Only a request whose tag verified and that names this node as the
 * sender of the final answer makes an entry.
 */
class SponsorTable {
   public:
    /// What is kept of one request
    struct Request {
        uint32_t challenge = 0;
        uint32_t rx_start_ms = 0;   ///< Tick at which the request started
        uint16_t rx_offset_ms = 0;  ///< Its offset in the slot of its stamp
    };

    /// Remembers the request of a joiner until @p expiry (network time).
    /// @p now is the network time of the request.
    void Remember(AddressType joiner, const Request& request, uint64_t expiry,
                  uint32_t now);

    /// Request stored for a joiner and still alive at @p now
    std::optional<Request> Find(AddressType joiner, uint32_t now) const;

    /// Drops every entry
    void Clear();

   private:
    struct Entry {
        bool used = false;
        AddressType joiner = 0;
        Request request;
        uint64_t expiry = 0;
        uint32_t order = 0;
    };

    std::array<Entry, kSponsorChallenges> entries_{};
    uint32_t next_order_ = 0;
};

}  // namespace security
}  // namespace loramesher
