/**
 * @file security_engine.hpp
 * @brief Authenticated mode of one node: seals the frames it sends and opens
 * the frames it receives
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include "security/build_options.hpp"
#include "security/fail_counter.hpp"
#include "security/frame_tag.hpp"
#include "security/join_challenge.hpp"
#include "security/net_time.hpp"
#include "security/security_events.hpp"
#include "security/security_store.hpp"
#include "security/tag_context.hpp"
#include "security/time_gate.hpp"
#include "security/timing_bound.hpp"
#include "security/timing_proof.hpp"
#include "types/error_codes/result.hpp"
#include "types/messages/base_header.hpp"
#include "utils/compat/span.hpp"

namespace loramesher {
namespace security {

/// Offsets inside a sync beacon of the protected layout, tag excluded
constexpr size_t kBeaconVerFlagsOffset = 6;
constexpr size_t kBeaconConfigHashOffset = 7;
constexpr size_t kBeaconNetworkIdOffset = 8;
constexpr size_t kBeaconManagerOffset = 14;
constexpr size_t kBeaconNetTimeOffset = 24;
/// Size of a sync beacon of the protected layout before the tag is added
constexpr size_t kBeaconPlainSize = 28;

/// Result of an attempt to seal a frame
enum class SealStatus : uint8_t {
    kSealed = 0,  ///< The buffer holds the protected frame
    kRefused,     ///< Not now: the frame stays queued for a later slot
    kDropped,     ///< Never: the frame cannot be sent in this mode
};

/// Result of opening a received frame
enum class OpenStatus : uint8_t {
    kAccepted = 0,  ///< The buffer holds the plain frame
    kPlain,         ///< Frame without the protected bit
    kMalformed,     ///< Wrong length, reserved bit or unknown type
    kIgnored,       ///< Join answer for another node, no tag check
    kCheckCap,      ///< The slot has used its tag checks
    kGateRefused,   ///< Refused by time, floor, lock or mark, no tag check
    kAuthFailed,    ///< The tag did not verify
};

/// A short word for a status, as the log prints it
constexpr const char* OpenStatusName(OpenStatus status) {
    switch (status) {
        case OpenStatus::kAccepted:
            return "accepted";
        case OpenStatus::kPlain:
            return "plain";
        case OpenStatus::kMalformed:
            return "malformed";
        case OpenStatus::kIgnored:
            return "not_for_node";
        case OpenStatus::kCheckCap:
            return "check_cap";
        case OpenStatus::kGateRefused:
            return "gate";
        case OpenStatus::kAuthFailed:
            return "bad_tag";
    }
    return "unknown";
}

/// Join answers that do not verify under one open challenge before the
/// node reports them
constexpr uint16_t kJoinAnswersNotVerifiedNotice = 64;

/// Size of the engine's part of a resume snapshot, in bytes
constexpr size_t kEngineSnapshotSize = 39;

/// Where a timing proof puts the schedule of a node
struct ProvenTiming {
    /// Tick at which a superframe of the sponsor started
    uint32_t superframe_start_ms = 0;
    /// How much later than the sponsor's the node's schedule was, in ms
    int32_t lateness_ms = 0;
};

/// Superframe timing of a node as the engine needs it
struct EngineSchedule {
    uint32_t superframe_start_ms = 0;  ///< Tick at which a superframe began
    uint32_t slot_duration_ms = 0;
    uint16_t total_slots = 0;

    uint32_t Duration() const { return slot_duration_ms * total_slots; }

    bool IsValid() const { return slot_duration_ms != 0 && total_slots != 0; }
};

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE

/**
 * @brief Everything the authenticated mode keeps for one node
 *
 * All calls come from the protocol task, except GetStats(), which any task
 * may call.
 *
 * The engine keeps its own view of the superframe timing, the anchor: a
 * network time and the tick at which that superframe started. The stamp of
 * a frame is computed from a tick and the anchor, the same way for a frame
 * that is sealed and a frame that is opened.
 */
class SecurityEngine {
   public:
    /// Size of the engine's part of a resume snapshot, in bytes
    static constexpr size_t kSnapshotSize = kEngineSnapshotSize;

    /// Superframe timing of the node
    using Schedule = EngineSchedule;

    /**
     * @param node_address Address of this node
     * @param store Non-volatile home of the security record
     * @param backend AES backend, the platform default when null
     */
    SecurityEngine(AddressType node_address,
                   std::shared_ptr<ISecurityStore> store,
                   std::shared_ptr<const ICryptoBackend> backend = {});

    /**
     * @brief Derives the tag key and loads the security record
     *
     * A record that belongs to another key is replaced by a fresh one that
     * keeps only the boot number. A store with no record gets a fresh one
     * whose boot number starts at @p random_boot, cut to the lower half of
     * its range. A node whose record holds no term and that creates a
     * network starts its first term above @p random_term, cut to the lower
     * half of the term range. So a node whose record was erased repeats
     * the challenges and terms of an earlier life under the same key only
     * by chance.
     *
     * A record that cannot be decoded gives kSecurityRecordCorrupt. With
     * @p replace_corrupt_record it is replaced by a record that has no
     * term left: the node works as a member and does not take the manager
     * role under this key, because the terms it used are not known. Its
     * boot number starts at @p random_boot as well.
     *
     * @param random_boot Value of the platform's random source
     * @param random_term Another value of the platform's random source
     */
    Result Init(const Key128& network_key, bool replace_corrupt_record = false,
                uint32_t random_boot = 0, uint32_t random_term = 0);

    /// Bits of a random value a new record takes as its boot number: the
    /// lower half of the 24-bit range
    static constexpr uint32_t kRandomBootMask = 0x007FFFFFu;
    /// Bits of a random value a new record takes as its reserved term: the
    /// lower half of the term range
    static constexpr uint32_t kRandomTermMask = kTermMax >> 1;

    /// Counts a renewal request the node sent
    void CountRenewalAsked() { Count(&SecurityStats::timing_renewals_asked); }

    /// Counts a frame kept queued because its slot was too far gone
    void CountTxLateStart() { Count(&SecurityStats::tx_late_start); }

    /// Init() replaced a record that could not be decoded
    bool RecordWasReplaced() const { return record_replaced_; }

    void SetEventCallback(SecurityEventCallback callback);

    /// Hash of the slot configuration a beacon must carry, 0 for any
    void SetConfigHash(uint8_t config_hash) { config_hash_ = config_hash; }

    /// Superframes a remembered join challenge stays valid
    void SetJoinTimeoutSuperframes(uint32_t superframes) {
        join_timeout_superframes_ = superframes;
    }

    SecurityStats GetStats() const;

    // --- Manager ---------------------------------------------------------

    /**
     * @brief Starts a new term with this node as its owner
     *
     * The term is written to the store before it is used. Fails, changing
     * nothing, when the write fails or no term is left.
     */
    Result StartTerm(uint16_t network_id, const Schedule& schedule,
                     uint32_t now_ms);

    /**
     * @brief Advances the network time of a manager at a superframe start
     *
     * Moves to the next term when the superframe number wraps. That term
     * is in the store already when RunDeferredWrites() ran in the last
     * kTermAheadSuperframes superframes of the term, and is written here
     * otherwise. On failure the node stops sealing.
     */
    Result ManagerSuperframeStart(const Schedule& schedule, uint32_t now_ms);

    /// Superframes before the end of a term from which the next term is
    /// written ahead
    static constexpr uint32_t kTermAheadSuperframes = 16;

    /**
     * @brief Whether a write of the security record waits for a quiet slot
     *
     * @param slot_ms Slot duration of the node's schedule
     */
    bool HasDeferredWrite(uint32_t slot_ms) const;

    /**
     * @brief Does one waiting write of the security record
     *
     * The caller runs this in a slot in which the node neither sends nor
     * listens, so the time a flash write takes costs no frame. Three
     * writes wait for it: the count of failed checks, every 1,024 of
     * them. The next term of a manager, from kTermAheadSuperframes before
     * its first use. The boot number of a member's next challenge, from
     * half the timing budget on and when few sequence numbers are left.
     * Each is written before its first use here or, when no quiet slot
     * came in time, at the use itself.
     */
    void RunDeferredWrites(uint32_t slot_ms);

    /**
     * @brief Writes the boot number of the next challenge now
     *
     * For a node that starts looking for a network: its first join request
     * then needs no write while a beacon is handled.
     *
     * @return false when the write failed or no boot number is left
     */
    bool PrepareChallenge();

    bool IsManager() const { return is_manager_; }

    /// A term is left for this node to become manager under this key
    bool HasTermLeft() const;
    /// Raises kTermSpaceExhausted, once until a term is started
    void ReportNoTermLeft();

    // --- Members ---------------------------------------------------------

    /**
     * @brief Applies a beacon that verified
     *
     * A node that is not joined takes the beacon as its tentative context.
     * A joined node follows, confirms, holds or refuses it.
     *
     * With @p timing a joined member also checks where the beacon puts the
     * superframe. A beacon that puts it later than the timing budget
     * allows is refused, and the second such beacon in a row gives
     * kChallenge. A beacon that puts it earlier is followed at any
     * distance. When the budget is used up, the next beacon of the manager
     * gives kChallenge. The second beacon of another manager or term gives
     * kChallenge as well: its schedule is taken with a timing proof. On
     * kChallenge the node joins again. A late beacon counts once per
     * network time. A copy of the beacon the node follows that puts the
     * superframe earlier by half the guard time or more gives kEarlier.
     *
     * @param timing Where the beacon puts its superframe, null for a
     * manager that hears another manager
     * @return kFollow, kConfirm or kEarlier when the caller takes the
     * beacon's timing and then calls TimingTaken() and AnchorToBeacon()
     */
    BeaconVerdict OnBeacon(uint16_t network_id, uint16_t owner,
                           uint32_t net_time, uint32_t now_ms,
                           const BeaconTiming* timing = nullptr);

    /**
     * @brief Whether a beacon is a copy of the one the node follows that
     * puts the superframe earlier
     *
     * True for a joined node in step, a beacon of its network, manager
     * and current network time, and a start that lies earlier than the
     * node's own by half the guard time or more. The service of a manager
     * does not ask: a manager takes no timing from a beacon.
     */
    bool IsEarlierCopy(uint16_t network_id, uint16_t owner, uint32_t net_time,
                       const BeaconTiming& timing) const;

    /// Whether a node without a network refused a verified beacon of a
    /// network other than its tentative one since the last call
    bool TakeOtherNetworkHeard();

    /**
     * @brief Notes a verified beacon of a network that the caller does
     * not hand to OnBeacon()
     *
     * A node without a network that holds a tentative one remembers that
     * another network is on the air, as OnBeacon() does for a beacon it
     * refuses.
     */
    void NoteOtherNetwork(uint16_t network_id);
    /**
     * @brief Books the correction of the beacon that was just followed
     *
     * @param schedule_moved The node moved its schedule to the beacon. A
     * correction too small to be worth a move leaves the schedule as it is.
     */
    void TimingTaken(bool schedule_moved);

    /// Corrections and drift since the last join
    const TimingState& timing() const { return timing_; }

    /// Adds honest clock error that no beacon accounted for, before a
    /// sleep, in microseconds
    void AddTimingDrift(uint32_t drift_us) {
        timing_.drift_us += drift_us;
        MirrorTimingDrift();
    }

    /// Adds clock error of a sleep between a join request and its answer,
    /// in microseconds
    void AddProofWaitDrift(uint32_t drift_us) {
        request_wait_drift_us_ += drift_us;
    }

    /// Hops from this node to the manager, 0 for the manager itself. A
    /// sponsor reports the value with a timing proof. A node that has
    /// followed no beacon in its network yet has kUnknownDistance.
    void SetDistanceToManager(uint8_t distance) { distance_ = distance; }

    /// Distance of a node that does not know how far the manager is. No
    /// member renews its timing proof against such a sponsor.
    static constexpr uint8_t kUnknownDistance = 0xFF;

    /**
     * @brief Result of the last join answer that proved the timing
     *
     * The engine counts its stamps from the proven schedule from the
     * answer on. The caller moves its own schedule there, or keeps it with
     * KeepScheduleAfterProof(). Returns the result once.
     */
    std::optional<ProvenTiming> TakeTimingProof();

    /**
     * @brief The caller keeps its schedule after a timing proof
     *
     * The stamps are counted from @p schedule again, and the lateness the
     * proof measured for it is booked.
     */
    void KeepScheduleAfterProof(const Schedule& schedule, int32_t lateness_ms);

    /// A joined node should renew its timing budget: it sends a join
    /// request under a new challenge and stays in its network meanwhile
    bool TimingRenewalDue(uint32_t slot_ms) const {
        return gate_.joined() && security::TimingRenewalDue(timing_, slot_ms);
    }

    /// A joined node has used half of its timing budget and asks for a
    /// renewal when its turn comes
    bool TimingRenewalWanted(uint32_t slot_ms) const {
        return gate_.joined() &&
               security::TimingRenewalWanted(timing_, slot_ms);
    }

    /// This superframe is the one in which the node with the number
    /// @p turn_of_node sends the first request of a renewal
    bool TimingRenewalAskNow(uint32_t slot_ms, uint32_t turn_of_node,
                             uint32_t superframes_since_proof) const {
        return gate_.joined() && security::TimingRenewalAskNow(
                                     timing_, slot_ms, gate_.seen(),
                                     turn_of_node, superframes_since_proof);
    }

    /// What this superframe is for a repeated request of the node with the
    /// number @p turn_of_node in a network of @p node_count nodes
    RenewalTurn TimingRenewalTurn(uint32_t slot_ms, uint32_t turn_of_node,
                                  uint32_t node_count,
                                  uint32_t superframes_since_proof) const {
        return security::TimingRenewalTurn(timing_, slot_ms, gate_.seen(),
                                           turn_of_node, node_count,
                                           superframes_since_proof);
    }

    /**
     * @brief Ties the network time of a followed beacon to the schedule
     *
     * @param net_time Time carried by the beacon
     * @param rx_ms Tick inside the beacon's reception
     * @param schedule The node's schedule after it took the beacon's timing
     */
    void AnchorToBeacon(uint32_t net_time, uint32_t rx_ms,
                        const Schedule& schedule);

    /// Makes a beacon the tentative context of a node that starts a join
    void AdoptTentative(uint16_t network_id, uint16_t owner, uint32_t net_time);

    /// The node left its network and listens again. Marks are kept.
    void LeaveNetwork();

    // --- Frames ----------------------------------------------------------

    /**
     * @brief Seals a plain frame for transmission
     *
     * @param frame Plain frame in, protected frame out when sealed
     * @param tx_start_ms Tick at which the transmission starts
     * @param airtime_ms Time on air of the protected frame
     */
    SealStatus Seal(std::vector<uint8_t>& frame, uint32_t tx_start_ms,
                    uint32_t airtime_ms);

    /**
     * @brief Opens a received frame
     *
     * @param frame Frame as received in, plain frame out when accepted
     * @param rx_end_ms Tick at which the reception ended
     * @param airtime_ms Time on air of the received length
     * @param check_cap Tag checks allowed in the current slot
     * @param start_limit_ms Latest start of a frame after the start of its
     * slot, for a slot in which one node sends at the slot start. 0 for a
     * slot with subslots, where no limit applies. Beacons and final join
     * answers are not limited.
     */
    OpenStatus Open(std::vector<uint8_t>& frame, uint32_t rx_end_ms,
                    uint32_t airtime_ms, uint8_t check_cap,
                    uint32_t start_limit_ms = 0);

    /// A new slot began: the per-slot count of tag checks starts again
    void StartSlot() { gate_.StartSlot(); }

    /**
     * @brief Challenge for the next join request of this node
     * @return Nothing when the boot number could not be written
     */
    std::optional<uint32_t> NewJoinChallenge();

    /// Stamp of a frame that starts at a tick, nothing without a usable time
    std::optional<Stamp> StampAt(uint32_t time_ms) const;

    /// The node's own network time at a tick
    uint32_t ClockAt(uint32_t time_ms) const;

    // --- Deep sleep ------------------------------------------------------

    /// Captures the snapshot and locks the node: it seals nothing afterwards
    std::array<uint8_t, kSnapshotSize> Capture();

    /// A captured snapshot was discarded: the node seals again
    void Unlock() { gate_.set_locked(false); }

    /**
     * @brief Restores a node from a snapshot
     *
     * The node is not synchronised until it follows or confirms a beacon.
     *
     * @param network_id Network the node was in
     * @param elapsed_superframes Superframes since the capture, 0 if unknown
     * @param schedule The resumed schedule
     * @return false, with an event, when the key changed since the capture
     */
    bool Restore(std::span<const uint8_t> snapshot, uint16_t network_id,
                 uint32_t elapsed_superframes, const Schedule& schedule);

    // --- State -----------------------------------------------------------

    const TimeGate& gate() const { return gate_; }

    /// Highest network time the node has seen in a beacon it followed
    uint32_t SeenNetTime() const { return gate_.seen(); }

    /// The node has a network time it may seal with. False from a resume
    /// until the next beacon is followed, after the node left its network,
    /// and for a manager that could not store its next term. Missed
    /// beacons do not clear it.
    bool InStep() const { return gate_.synced() && !gate_.locked(); }

    /// Whether the node is a member or the manager of a network
    bool IsJoined() const { return gate_.joined(); }

    const MemberTime& member() const { return member_; }

    /// Highest network time forwarded for the manager the node follows
    uint32_t beacon_fwd_high() const;

    uint32_t fail_count() const { return fail_counter_.count(); }

    bool HasPendingChallenge() const { return pending_challenge_.has_value(); }

    const FrameTagger& tagger() const { return tagger_; }

    /// Counts a frame the radio dropped before it reached the engine
    void CountMalformed(uint32_t frames);

   private:
    struct Anchor {
        bool valid = false;
        uint32_t net_time = 0;
        Schedule schedule;
    };

    void SetAnchor(uint32_t net_time, const Schedule& schedule);
    /// Counts a late beacon of the manager the node follows, once per
    /// network time. The second in a row makes the node tentative and
    /// gives kChallenge, every other one kRefuse.
    BeaconVerdict LateBeacon(uint16_t network_id, uint16_t owner,
                             uint32_t net_time, int64_t late_ms);
    /// Network time at a tick without the end-of-term stop, nothing if unknown
    std::optional<int64_t> RawTimeAt(uint32_t time_ms, uint16_t* slot) const;
    void CountFailure();
    void Raise(SecurityEvent event, uint32_t value);
    void NoteTerm(uint32_t term, uint32_t now_ms);
    void Count(uint32_t SecurityStats::* counter);

    SealStatus SealBeacon(std::vector<uint8_t>& frame, uint32_t tx_start_ms);
    OpenStatus OpenBeacon(std::vector<uint8_t>& frame, uint8_t check_cap);
    OpenStatus OpenFinalJoinResponse(std::vector<uint8_t>& frame,
                                     uint32_t rx_start_ms, uint8_t check_cap);

    AddressType node_address_;
    std::shared_ptr<ISecurityStore> store_;
    FrameTagger tagger_;
    TimeGate gate_;
    MemberTime member_;
    FailCounter fail_counter_;
    JoinChallenge join_challenge_;
    SponsorTable sponsors_;
    SecurityRecord record_;
    Anchor anchor_;
    SecurityEventCallback event_callback_;

    std::optional<uint32_t> pending_challenge_;
    /// The challenge before the pending one: an answer to it is no forgery
    std::optional<uint32_t> previous_challenge_;

    /// The last join request this node sealed
    struct RequestMark {
        bool valid = false;
        uint32_t challenge = 0;
        uint32_t tx_start_ms = 0;
    };

    RequestMark request_;
    /// Clock error of sleeps since the request was sealed
    uint64_t request_wait_drift_us_ = 0;
    std::optional<ProvenTiming> proof_;
    uint8_t distance_ = kUnknownDistance;
    bool challenges_reported_ = false;
    /// Last hops of join answers that did not verify under the challenge
    /// that is open now
    uint16_t answers_not_verified_ = 0;
    /// The count of failed checks waits to be written
    bool fail_flush_due_ = false;

    /// Offset of a tick in the slot that holds it, 0 without a schedule
    uint32_t SlotOffsetAt(uint32_t time_ms) const;

    /// Highest network time of a forwarded beacon of one owner
    struct ForwardMark {
        bool valid = false;  ///< The entry names an owner
        bool sent = false;   ///< A beacon of the owner was sealed
        uint16_t owner = 0;
        uint32_t high = 0;  ///< Its network time, meaningful with sent
    };

    /// Managers whose marks are kept: the one the node follows and four
    /// others, as many as the networks a node keeps apart while it joins
    static constexpr size_t kForwardMarks = 5;

    /// The mark of an owner. A new owner takes a free entry, or the entry
    /// of another manager than the followed one that was taken first.
    ForwardMark& ForwardMarkOf(uint16_t owner);
    ForwardMark forward_marks_[kForwardMarks];
    /// Entry that the next new owner takes when none is free
    uint8_t forward_mark_next_ = 0;
    /// Highest network time this node sealed in a beacon of its own,
    /// meaningful with own_beacon_sent_
    uint32_t own_beacon_high_ = 0;
    bool own_beacon_sent_ = false;
    /// Random place below the first term of a node that creates a network
    /// with a record that holds no term
    uint32_t first_term_base_ = 0;
    TimingState timing_;
    /// Copy of timing_.drift_us for GetStats(), which any task may call
    std::atomic<uint32_t> timing_drift_mirror_us_{0};
    /// Brings that copy up to date
    void MirrorTimingDrift();
    int64_t pending_booked_ms_ = 0;
    /// A tentative node refused a verified beacon of another network
    bool other_network_heard_ = false;
    uint32_t pending_drift_us_ = 0;
    bool no_term_reported_ = false;
    /// Highest network time the node followed as a joined member
    uint32_t followed_high_ = 0;
    uint32_t join_timeout_superframes_ = 13;
    uint32_t term_window_start_ms_ = 0;
    uint32_t term_window_first_term_ = 0;
    bool term_window_open_ = false;
    uint8_t config_hash_ = 0;
    bool is_manager_ = false;
    bool key_changed_ = false;
    bool record_replaced_ = false;

    mutable std::mutex stats_mutex_;
    SecurityStats stats_;
};

/// How the protocol holds its engine. Null while the mode is off.
using SecurityEngineHandle = std::shared_ptr<SecurityEngine>;

/// Size on air of a plain frame once it is sealed: the tag, and for the
/// last hop of a join answer the timing proof
size_t SealedFrameSize(std::span<const uint8_t> plain_frame);

#else  // LORAMESHER_ENABLE_AUTHENTICATED_MODE

/**
 * @brief Stand-in for the engine in a build without the authenticated mode
 *
 * Such a build never creates an engine. The class has the members the
 * protocol calls, so the protocol compiles the same way in both builds, and
 * none of them does anything.
 */
class SecurityEngine {
   public:
    static constexpr size_t kSnapshotSize = kEngineSnapshotSize;

    using Schedule = EngineSchedule;

    void SetConfigHash(uint8_t /*config_hash*/) {}

    void SetJoinTimeoutSuperframes(uint32_t /*superframes*/) {}

    SecurityStats GetStats() const { return SecurityStats{}; }

    Result StartTerm(uint16_t /*network_id*/, const Schedule& /*schedule*/,
                     uint32_t /*now_ms*/) {
        return NotBuilt();
    }

    Result ManagerSuperframeStart(const Schedule& /*schedule*/,
                                  uint32_t /*now_ms*/) {
        return NotBuilt();
    }

    bool HasTermLeft() const { return false; }

    bool HasDeferredWrite(uint32_t /*slot_ms*/) const { return false; }

    void RunDeferredWrites(uint32_t /*slot_ms*/) {}

    bool PrepareChallenge() { return false; }

    void CountRenewalAsked() {}

    void CountTxLateStart() {}

    void ReportNoTermLeft() {}

    BeaconVerdict OnBeacon(uint16_t /*network_id*/, uint16_t /*owner*/,
                           uint32_t /*net_time*/, uint32_t /*now_ms*/,
                           const BeaconTiming* /*timing*/ = nullptr) {
        return BeaconVerdict::kRefuse;
    }

    bool IsEarlierCopy(uint16_t /*network_id*/, uint16_t /*owner*/,
                       uint32_t /*net_time*/,
                       const BeaconTiming& /*timing*/) const {
        return false;
    }

    bool TakeOtherNetworkHeard() { return false; }

    void NoteOtherNetwork(uint16_t /*network_id*/) {}

    void TimingTaken(bool /*schedule_moved*/) {}

    void AddTimingDrift(uint32_t /*drift_us*/) {}

    void AddProofWaitDrift(uint32_t /*drift_us*/) {}

    void SetDistanceToManager(uint8_t /*distance*/) {}

    std::optional<ProvenTiming> TakeTimingProof() { return std::nullopt; }

    void KeepScheduleAfterProof(const Schedule& /*schedule*/,
                                int32_t /*lateness_ms*/) {}

    bool TimingRenewalDue(uint32_t /*slot_ms*/) const { return false; }

    bool TimingRenewalWanted(uint32_t /*slot_ms*/) const { return false; }

    bool TimingRenewalAskNow(uint32_t /*slot_ms*/, uint32_t /*turn_of_node*/,
                             uint32_t /*superframes_since_proof*/) const {
        return false;
    }

    RenewalTurn TimingRenewalTurn(uint32_t /*slot_ms*/,
                                  uint32_t /*turn_of_node*/,
                                  uint32_t /*node_count*/,
                                  uint32_t /*superframes_since_proof*/) const {
        return RenewalTurn::kNoTurns;
    }

    TimingState timing() const { return TimingState{}; }

    void AnchorToBeacon(uint32_t /*net_time*/, uint32_t /*rx_ms*/,
                        const Schedule& /*schedule*/) {}

    void AdoptTentative(uint16_t /*network_id*/, uint16_t /*owner*/,
                        uint32_t /*net_time*/) {}

    void LeaveNetwork() {}

    SealStatus Seal(std::vector<uint8_t>& /*frame*/, uint32_t /*tx_start_ms*/,
                    uint32_t /*airtime_ms*/) {
        return SealStatus::kDropped;
    }

    OpenStatus Open(std::vector<uint8_t>& /*frame*/, uint32_t /*rx_end_ms*/,
                    uint32_t /*airtime_ms*/, uint8_t /*check_cap*/,
                    uint32_t /*start_limit_ms*/ = 0) {
        return OpenStatus::kMalformed;
    }

    void StartSlot() {}

    std::optional<uint32_t> NewJoinChallenge() { return std::nullopt; }

    std::array<uint8_t, kSnapshotSize> Capture() { return {}; }

    void Unlock() {}

    bool Restore(std::span<const uint8_t> /*snapshot*/, uint16_t /*network_id*/,
                 uint32_t /*elapsed_superframes*/,
                 const Schedule& /*schedule*/) {
        return false;
    }

    uint32_t SeenNetTime() const { return 0; }

    bool InStep() const { return false; }

    bool IsJoined() const { return false; }

    uint32_t ClockAt(uint32_t) const { return 0; }

    void CountMalformed(uint32_t /*frames*/) {}

   private:
    static Result NotBuilt() {
        return Result(LoraMesherErrorCode::kSecurityNotBuilt,
                      "This build has no authenticated mode");
    }
};

/**
 * @brief How the protocol holds its engine in a build without the mode
 *
 * Always null, and known to be null at compile time, so the compiler drops
 * every branch of the protocol that asks for the engine.
 */
class SecurityEngineHandle {
   public:
    constexpr SecurityEngineHandle() = default;

    constexpr SecurityEngineHandle(std::nullptr_t) {}

    constexpr explicit operator bool() const { return false; }

    SecurityEngine* operator->() const {
        static SecurityEngine stand_in;
        return &stand_in;
    }

    void reset() {}

    friend constexpr bool operator==(const SecurityEngineHandle&,
                                     std::nullptr_t) {
        return true;
    }

    friend constexpr bool operator!=(const SecurityEngineHandle&,
                                     std::nullptr_t) {
        return false;
    }
};

/// No frame is sealed in a build without the mode
inline size_t SealedFrameSize(std::span<const uint8_t> plain_frame) {
    return plain_frame.size();
}

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE

}  // namespace security
}  // namespace loramesher
