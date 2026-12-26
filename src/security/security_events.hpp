/**
 * @file security_events.hpp
 * @brief Mode, events and counters of the authenticated mode
 */

#pragma once

#include <array>
#include <cstdint>
#include <functional>

namespace loramesher {
namespace security {

/// Frame protection of a node. Every node of a network uses the same mode.
enum class SecurityMode : uint8_t {
    kDisabled = 0,       ///< Plain frames, no tag
    kAuthenticated = 1,  ///< A tag on every frame, payloads readable
};

/// A 16-byte network key
using Key128 = std::array<uint8_t, 16>;

/// Conditions the application is told about
enum class SecurityEvent : uint8_t {
    kAuthFailuresNotice = 0,  ///< 1,024 failed tag checks under this key
    kAuthFailuresWarning,     ///< 65,536 failed tag checks under this key
    kKeyChangeRecommended,    ///< 1,048,576 failed tag checks under this key
    kTermSpaceExhausted,      ///< No term is left, the node cannot be manager
    kTermsConsumedFast,       ///< 16 or more terms were used within 24 hours
    kPlainNetworkOnChannel,   ///< Plain frames heard in 3 superframes in a row
    kProtectedNetworkOnChannel,  ///< Tagged frames heard by a plain node
    kTimeJumpNeedsRejoin,  ///< A beacon far ahead of the node's time, it rejoins
    kSnapshotSecurityMismatch,  ///< Resume snapshot of another key or mode
    kSecurityRecordReplaced,  ///< Record not decodable, replaced: no term left
    /// The timing budget since the last join is used up: the node joins
    /// again. The value is the lateness bound it had reached, in ms.
    kTimingBudgetRenewal,
    /// Two beacons of the followed manager in a row were later than the
    /// timing budget allows: the node asks for a new timing proof by
    /// joining again. The value is the offset of the second one, in ms.
    kBeaconsTooLate,
    /// No join challenge is left under this key: the node cannot join
    /// again until it gets a new network key
    kJoinChallengesExhausted,
    /// 64 last hops of join answers did not verify while one challenge of
    /// this node was open. Answers to other nodes count as well, so it is
    /// normal while many nodes join and a sign of forged answers otherwise.
    /// Counted in RAM. The value is the count.
    kJoinAnswersNotVerified,
};

/// Counters of the authenticated mode, all since the node was configured
struct SecurityStats {
    uint32_t tx_sealed = 0;         ///< Frames sent with a tag
    uint32_t tx_seal_refused = 0;   ///< Frames kept back and queued again
    uint32_t rx_accepted = 0;       ///< Frames whose tag verified
    uint32_t rx_auth_failed = 0;    ///< Frames whose tag did not verify
    uint32_t rx_gate_refused = 0;   ///< Frames refused before the tag check
    uint32_t rx_check_cap = 0;      ///< Frames over the per-slot check limit
    uint32_t rx_malformed = 0;      ///< Tagged frames of a wrong length or type
    uint32_t rx_plain_dropped = 0;  ///< Plain frames dropped by a tagged node
    uint32_t rx_protected_dropped = 0;  ///< Tagged frames dropped, mode off
    uint32_t beacon_held = 0;     ///< Beacons kept as candidate, not followed
    uint32_t beacon_refused = 0;  ///< Beacons that verified and were refused
    /// Network times whose beacon put the superframe later than the timing
    /// budget allows. Copies of such a beacon are not counted again.
    uint32_t beacon_late = 0;
    /// Copies of the followed beacon that put the superframe earlier and
    /// whose timing was taken
    uint32_t beacon_earlier = 0;
    /// Frames that started too long after the start of a slot with one
    /// sender, refused before the tag check
    uint32_t rx_late_start = 0;
    /// Frames this node kept queued because it got to send them later in
    /// its slot than a receiver accepts
    uint32_t tx_late_start = 0;
    /// Renewals of the timing budget by a member that stayed in its network
    uint32_t timing_renewals = 0;
    /// Renewal requests the member sent
    uint32_t timing_renewals_asked = 0;
    /// Writes of the security record done in a quiet slot
    uint32_t deferred_writes = 0;
    /// Least free stack of the task that seals and checks, in bytes, since
    /// it started. 0 where the platform does not report it.
    uint32_t seal_task_stack_free = 0;
    /// Clock error booked against the timing budget since the last timing
    /// proof, in microseconds. Twice this value may not pass one slot.
    uint32_t timing_drift_us = 0;
    /// Times the timing budget was used up and the node joined again
    uint32_t timing_rejoins = 0;
    /// Times two late beacons in a row made the node join again
    uint32_t late_beacon_rejoins = 0;
    /// Join answers whose timing proof was refused
    uint32_t timing_proof_refused = 0;
    /// Join answers to an earlier request of this node, ignored
    uint32_t join_stale = 0;
    uint32_t join_no_challenge = 0;  ///< Join answers dropped, no challenge
    /// Last hops of join answers that did not verify with this node's
    /// challenge. The answer to another node and a forged frame look the
    /// same here, so neither counts as a failed check.
    uint32_t join_other_answers = 0;
    uint32_t fail_count = 0;  ///< Failed tag checks under this key, persistent
    uint32_t terms_used = 0;  ///< Term of the node's network time
};

/// Receives an event and one value that belongs to it (a count or a term)
using SecurityEventCallback = std::function<void(SecurityEvent, uint32_t)>;

}  // namespace security
}  // namespace loramesher
