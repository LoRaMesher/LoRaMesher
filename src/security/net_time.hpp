/**
 * @file net_time.hpp
 * @brief Term rule of a manager and beacon verdict of a member
 */

#pragma once

#include <cstdint>
#include <optional>

#include "security/tag_context.hpp"

namespace loramesher {
namespace security {

/**
 * @brief Term a node uses when it starts to act as manager
 *
 * One above both the term reserved in flash and the term of the last network
 * time the node followed.
 *
 * @return The term, or nothing when no term is left
 */
constexpr std::optional<uint32_t> NextManagerTerm(uint32_t reserved_term,
                                                  uint32_t followed_term) {
    const uint32_t base =
        reserved_term > followed_term ? reserved_term : followed_term;
    if (base >= kTermMax) {
        return std::nullopt;
    }
    return base + 1;
}

/// What a joined node does with a beacon that verified
enum class BeaconVerdict : uint8_t {
    kForeign = 0,  ///< Another network
    kRefuse,       ///< No effect
    kFollow,       ///< Time and timing are taken from the beacon
    kChallenge,    ///< Too far ahead: the node joins again
    kConfirm,      ///< Second beacon of a new owner or time: the node switches
    kHold,         ///< First beacon of a new owner or time: kept as candidate
    /// Copy of the beacon the node follows that puts the superframe
    /// earlier: only its timing is taken
    kEarlier,
};

/// A beacon kept until the next one confirms it
struct BeaconCandidate {
    bool valid = false;
    uint16_t owner = 0;
    uint32_t net_time = 0;
};

/// What a joined node knows about the network time
struct MemberTime {
    uint16_t network_id = 0;
    uint16_t owner = 0;  ///< Owner of the current term
    uint32_t seen = 0;   ///< Time of the last beacon followed or confirmed
    BeaconCandidate candidate;
};

/**
 * @brief Verdict of a joined node on a verified beacon
 *
 * A node never goes back in time, and a beacon of the time it already
 * follows gives it nothing. Its own clock runs on while it sleeps or misses
 * beacons, and a beacon more than one superframe behind that clock is
 * refused, whoever sent it. The clock the node stamps frames with stops at
 * the end of a term. Its count of superframes goes on, and a beacon of its
 * own manager at most one ahead of that count is followed into the next
 * term.
 *
 * @param member The node's view of the network time
 * @param clock The node's own network time now, which stops at the end of
 * the term the node follows
 * @param network_id Network of the beacon
 * @param owner Manager named in the beacon
 * @param net_time Time carried by the beacon
 * @param own_time The node's own network time now without the stop at the
 * end of the term, 0 to use @p clock
 */
constexpr BeaconVerdict JudgeBeacon(const MemberTime& member, uint32_t clock,
                                    uint16_t network_id, uint16_t owner,
                                    uint32_t net_time, uint64_t own_time = 0) {
    if (network_id != member.network_id) {
        return BeaconVerdict::kForeign;
    }
    if (net_time <= member.seen) {
        return BeaconVerdict::kRefuse;
    }
    const uint64_t running = own_time > clock ? own_time : clock;
    if (static_cast<uint64_t>(net_time) + kTimeWindow < running) {
        return BeaconVerdict::kRefuse;
    }
    const uint64_t next = static_cast<uint64_t>(clock) + 1;
    if (net_time <= next) {
        return owner == member.owner ? BeaconVerdict::kFollow
                                     : BeaconVerdict::kRefuse;
    }
    if (owner == member.owner && net_time <= running + 1) {
        // The node's own count of superframes reaches this time, across
        // the end of a term as well: the beacon of its manager that it
        // expects next
        return BeaconVerdict::kFollow;
    }
    if (net_time > next + kJumpMax) {
        return BeaconVerdict::kChallenge;
    }
    if (member.candidate.valid && member.candidate.owner == owner &&
        member.candidate.net_time == net_time - 1) {
        return BeaconVerdict::kConfirm;
    }
    return BeaconVerdict::kHold;
}

}  // namespace security
}  // namespace loramesher
