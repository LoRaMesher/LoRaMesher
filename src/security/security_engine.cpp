/**
 * @file security_engine.cpp
 * @brief Authenticated mode of one node
 */

#include "security/build_options.hpp"

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE

#include "security/security_engine.hpp"

#include <algorithm>
#include <utility>

#include "types/messages/message_type.hpp"
#include "types/messages/wire_version.hpp"

namespace loramesher {
namespace security {

namespace {

/// Offsets inside a JOIN_REQUEST and a JOIN_RESPONSE, tag excluded
constexpr size_t kJoinRequestSponsorOffset = 9;
constexpr size_t kJoinRequestHopCountOffset = 11;
constexpr size_t kJoinRequestChallengeOffset = 12;
constexpr size_t kJoinRequestPlainSize = 16;
constexpr size_t kJoinResponseStatusOffset = 9;
constexpr size_t kJoinResponseTargetOffset = 12;
constexpr size_t kJoinResponsePlainSize = 15;
constexpr uint8_t kJoinStatusAccepted = 0;

uint16_t ReadUint16(const std::vector<uint8_t>& frame, size_t offset) {
    return static_cast<uint16_t>(
        frame[offset] | (static_cast<uint16_t>(frame[offset + 1]) << 8));
}

uint32_t ReadUint32(const std::vector<uint8_t>& frame, size_t offset) {
    return static_cast<uint32_t>(frame[offset]) |
           (static_cast<uint32_t>(frame[offset + 1]) << 8) |
           (static_cast<uint32_t>(frame[offset + 2]) << 16) |
           (static_cast<uint32_t>(frame[offset + 3]) << 24);
}

void WriteUint32(std::vector<uint8_t>& frame, size_t offset, uint32_t value) {
    frame[offset] = static_cast<uint8_t>(value & 0xFF);
    frame[offset + 1] = static_cast<uint8_t>((value >> 8) & 0xFF);
    frame[offset + 2] = static_cast<uint8_t>((value >> 16) & 0xFF);
    frame[offset + 3] = static_cast<uint8_t>((value >> 24) & 0xFF);
}

/// Frame types that have a protected form
bool HasProtectedForm(MessageType type) {
    switch (type) {
        case MessageType::DATA:
        case MessageType::DATA_BROADCAST:
        case MessageType::DATA_RELIABLE:
        case MessageType::DATA_GROUP:
        case MessageType::ACK:
        case MessageType::ROUTE_TABLE:
        case MessageType::SYNC_BEACON:
        case MessageType::JOIN_REQUEST:
        case MessageType::JOIN_RESPONSE:
        case MessageType::SLOT_REQUEST:
        case MessageType::SLOT_ALLOCATION:
        case MessageType::NM_CLAIM:
            return true;
        default:
            return false;
    }
}

/// A join answer on its last hop: addressed to the joining node itself
bool IsFinalJoinResponse(const std::vector<uint8_t>& frame) {
    const uint16_t destination = ReadUint16(frame, 0);
    const uint16_t target = ReadUint16(frame, kJoinResponseTargetOffset);
    return target == 0 || target == destination;
}

}  // namespace

static_assert(kBeaconTagSize == wire::kBeaconTagSize &&
                  kTagSize == wire::kFrameTagSize,
              "the tag sizes of the engine are the ones of the wire format");

size_t SealedFrameSize(std::span<const uint8_t> plain_frame) {
    if (plain_frame.size() > kFrameTypeOffset &&
        static_cast<MessageType>(plain_frame[kFrameTypeOffset]) ==
            MessageType::SYNC_BEACON) {
        return plain_frame.size() + kBeaconTagSize;
    }
    size_t size = plain_frame.size() + kTagSize;
    if (plain_frame.size() == kJoinResponsePlainSize &&
        static_cast<MessageType>(plain_frame[kFrameTypeOffset]) ==
            MessageType::JOIN_RESPONSE) {
        const uint16_t destination = static_cast<uint16_t>(
            plain_frame[0] | (static_cast<uint16_t>(plain_frame[1]) << 8));
        const uint16_t target = static_cast<uint16_t>(
            plain_frame[kJoinResponseTargetOffset] |
            (static_cast<uint16_t>(plain_frame[kJoinResponseTargetOffset + 1])
             << 8));
        if (target == 0 || target == destination) {
            size += kTimingEchoSize;
        }
    }
    return size;
}

SecurityEngine::SecurityEngine(AddressType node_address,
                               std::shared_ptr<ISecurityStore> store,
                               std::shared_ptr<const ICryptoBackend> backend)
    : node_address_(node_address),
      store_(std::move(store)),
      tagger_(std::move(backend)) {}

Result SecurityEngine::Init(const Key128& network_key,
                            bool replace_corrupt_record, uint32_t random_boot,
                            uint32_t random_term) {
    if (!store_) {
        return Result(LoraMesherErrorCode::kInvalidState, "No security store");
    }
    if (!tagger_.SetNetworkKey(network_key)) {
        return Result(LoraMesherErrorCode::kHardwareError,
                      "AES backend failed while deriving the tag key");
    }
    SecurityRecord record;
    Result loaded = store_->Load(record);
    if (!loaded) {
        if (loaded.getErrorCode() != LoraMesherErrorCode::kSerializationError) {
            // The store could not be read: nothing is known and nothing is
            // written
            return loaded;
        }
        if (!replace_corrupt_record) {
            return Result(LoraMesherErrorCode::kSecurityRecordCorrupt,
                          "The security record cannot be decoded");
        }
        // The terms this node used are not known, so it keeps none. A
        // resume snapshot is not applied either.
        record = SecurityRecord{};
        record.key_check = tagger_.KeyCheck();
        record.reserved_term = kTermMax;
        // The challenges this node used are not known either. A random
        // start makes a repeat of an earlier one unlikely.
        // The lower half of the range leaves 8 million starts before the
        // last boot number.
        record.boot_number = random_boot & kRandomBootMask;
        Result stored = store_->Store(record);
        if (!stored) {
            return stored;
        }
        record_replaced_ = true;
        key_changed_ = true;
    }
    if (record.key_check != tagger_.KeyCheck()) {
        // A record of another key, or no record yet
        key_changed_ = record.key_check != 0 || record.reserved_term != 0 ||
                       record.fail_stored != 0;
        const bool blank = !key_changed_ && record.boot_number == 0;
        SecurityRecord fresh;
        fresh.key_check = tagger_.KeyCheck();
        // The boot number of another key's record carries over. A store
        // with no record may have lost one, so the challenges of an earlier
        // life under this key are not known: the count starts at a random
        // place in the lower half of its range.
        fresh.boot_number =
            blank ? random_boot & kRandomBootMask : record.boot_number;
        Result stored = store_->Store(fresh);
        if (!stored) {
            return stored;
        }
        record = fresh;
    }
    record_ = record;
    first_term_base_ = random_term & kRandomTermMask;
    fail_counter_.Reset(record_.fail_stored);
    {
        std::lock_guard<std::mutex> lock(stats_mutex_);
        stats_.fail_count = fail_counter_.count();
    }
    join_challenge_.Restart();
    return Result::Success();
}

void SecurityEngine::SetEventCallback(SecurityEventCallback callback) {
    event_callback_ = std::move(callback);
}

SecurityStats SecurityEngine::GetStats() const {
    std::lock_guard<std::mutex> lock(stats_mutex_);
    SecurityStats stats = stats_;
    stats.timing_drift_us = timing_drift_mirror_us_.load();
    return stats;
}

void SecurityEngine::MirrorTimingDrift() {
    timing_drift_mirror_us_.store(static_cast<uint32_t>(
        std::min<uint64_t>(timing_.drift_us, UINT32_MAX)));
}

void SecurityEngine::Count(uint32_t SecurityStats::* counter) {
    std::lock_guard<std::mutex> lock(stats_mutex_);
    if (stats_.*counter < UINT32_MAX) {
        ++(stats_.*counter);
    }
}

void SecurityEngine::CountMalformed(uint32_t frames) {
    std::lock_guard<std::mutex> lock(stats_mutex_);
    stats_.rx_malformed += frames;
}

void SecurityEngine::Raise(SecurityEvent event, uint32_t value) {
    if (event_callback_) {
        event_callback_(event, value);
    }
}

void SecurityEngine::CountFailure() {
    Count(&SecurityStats::rx_auth_failed);
    const FailCounter::Step step = fail_counter_.Add();
    {
        std::lock_guard<std::mutex> lock(stats_mutex_);
        stats_.fail_count = fail_counter_.count();
    }
    if (step.flush) {
        // Written in a quiet slot, not while a frame is handled
        fail_flush_due_ = true;
    }
    if (step.event) {
        Raise(*step.event, fail_counter_.count());
    }
}

void SecurityEngine::NoteTerm(uint32_t term, uint32_t now_ms) {
    // The terms of a network count for its manager and its members. A node
    // that looks for a network hears beacons of any term.
    if (!is_manager_ && !gate_.joined()) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(stats_mutex_);
        stats_.terms_used = term;
    }
    if (!term_window_open_ ||
        now_ms - term_window_start_ms_ >= kTermRatePeriodMs ||
        term < term_window_first_term_) {
        term_window_open_ = true;
        term_window_start_ms_ = now_ms;
        term_window_first_term_ = term;
        return;
    }
    if (term - term_window_first_term_ >= kTermRateLimit) {
        Raise(SecurityEvent::kTermsConsumedFast, term);
        term_window_start_ms_ = now_ms;
        term_window_first_term_ = term;
    }
}

// --- Time base ------------------------------------------------------------

void SecurityEngine::SetAnchor(uint32_t net_time, const Schedule& schedule) {
    anchor_.valid = schedule.IsValid();
    anchor_.net_time = net_time;
    anchor_.schedule = schedule;
}

std::optional<int64_t> SecurityEngine::RawTimeAt(uint32_t time_ms,
                                                 uint16_t* slot) const {
    if (!anchor_.valid) {
        return std::nullopt;
    }
    const int64_t duration = anchor_.schedule.Duration();
    // Signed distance on the wrapping tick counter
    const int64_t elapsed =
        static_cast<int32_t>(time_ms - anchor_.schedule.superframe_start_ms);
    int64_t superframes = elapsed / duration;
    int64_t inside = elapsed % duration;
    if (inside < 0) {
        inside += duration;
        --superframes;
    }
    if (slot) {
        *slot =
            static_cast<uint16_t>(inside / anchor_.schedule.slot_duration_ms);
    }
    return static_cast<int64_t>(anchor_.net_time) + superframes;
}

std::optional<Stamp> SecurityEngine::StampAt(uint32_t time_ms) const {
    uint16_t slot = 0;
    const std::optional<int64_t> time = RawTimeAt(time_ms, &slot);
    if (!time || *time < 0 || *time > UINT32_MAX) {
        return std::nullopt;
    }
    const uint32_t net_time = static_cast<uint32_t>(*time);
    if (is_manager_) {
        // A manager uses only terms it has reserved
        if (TermOf(net_time) > record_.reserved_term) {
            return std::nullopt;
        }
    } else if (TermOf(net_time) > TermOf(gate_.seen())) {
        // A member does not run into the next term on its own clock
        return std::nullopt;
    }
    return Stamp{net_time, slot};
}

uint32_t SecurityEngine::SlotOffsetAt(uint32_t time_ms) const {
    if (!anchor_.valid) {
        return 0;
    }
    const int64_t duration = anchor_.schedule.Duration();
    const int64_t elapsed =
        static_cast<int32_t>(time_ms - anchor_.schedule.superframe_start_ms);
    int64_t inside = elapsed % duration;
    if (inside < 0) {
        inside += duration;
    }
    return static_cast<uint32_t>(inside % anchor_.schedule.slot_duration_ms);
}

uint32_t SecurityEngine::ClockAt(uint32_t time_ms) const {
    const std::optional<int64_t> time = RawTimeAt(time_ms, nullptr);
    if (!time) {
        return gate_.seen();
    }
    const int64_t last_of_term =
        static_cast<int64_t>(MakeNetTime(TermOf(gate_.seen()), kSfMax));
    int64_t clock = std::max<int64_t>(*time, gate_.seen());
    if (!is_manager_) {
        clock = std::min(clock, last_of_term);
    }
    return static_cast<uint32_t>(std::min<int64_t>(clock, UINT32_MAX));
}

// --- Manager --------------------------------------------------------------

bool SecurityEngine::HasTermLeft() const {
    return NextManagerTerm(record_.reserved_term,
                           TermOf(std::max(followed_high_, gate_.seen())))
        .has_value();
}

void SecurityEngine::ReportNoTermLeft() {
    if (!no_term_reported_) {
        no_term_reported_ = true;
        Raise(SecurityEvent::kTermSpaceExhausted, kTermMax);
    }
}

Result SecurityEngine::StartTerm(uint16_t network_id, const Schedule& schedule,
                                 uint32_t now_ms) {
    // A record without a term may be one that was lost: the terms of an
    // earlier life under this key are not known. A node that creates a
    // network then starts at a random place in the lower half of the
    // range. A member that takes over the network it is in goes on with
    // the next term of that network, which its members follow at once.
    const uint32_t reserved = record_.reserved_term == 0 && !gate_.joined()
                                  ? first_term_base_
                                  : record_.reserved_term;
    const std::optional<uint32_t> term = NextManagerTerm(
        reserved, TermOf(std::max(followed_high_, gate_.seen())));
    if (!term) {
        ReportNoTermLeft();
        return Result(LoraMesherErrorCode::kInvalidState,
                      "No term left under this network key");
    }
    SecurityRecord updated = record_;
    updated.reserved_term = *term;
    Result stored = store_->Store(updated);
    if (!stored) {
        return stored;
    }
    record_ = updated;

    const uint32_t net_time = MakeNetTime(*term, 0);
    member_.network_id = network_id;
    member_.owner = node_address_;
    member_.seen = net_time;
    member_.candidate = BeaconCandidate{};
    gate_.set_seen(net_time);
    gate_.set_floor(net_time);
    gate_.set_joined(true);
    gate_.set_synced(true);
    gate_.set_tentative(false);
    pending_challenge_.reset();
    is_manager_ = true;
    no_term_reported_ = false;
    timing_ = TimingState{};
    MirrorTimingDrift();
    distance_ = 0;
    proof_.reset();
    for (ForwardMark& mark : forward_marks_) {
        mark = ForwardMark{};
    }
    SetAnchor(net_time, schedule);
    NoteTerm(*term, now_ms);
    return Result::Success();
}

Result SecurityEngine::ManagerSuperframeStart(const Schedule& schedule,
                                              uint32_t now_ms) {
    if (!is_manager_) {
        return Result::Success();
    }
    if (!anchor_.valid) {
        SetAnchor(gate_.seen(), schedule);
        return Result::Success();
    }
    // Superframes since the anchor, to the nearest whole one
    const int64_t duration = anchor_.schedule.Duration();
    const int64_t elapsed = static_cast<int32_t>(
        schedule.superframe_start_ms - anchor_.schedule.superframe_start_ms);
    const int64_t steps = (elapsed + duration / 2) / duration;
    if (steps <= 0) {
        SetAnchor(anchor_.net_time, schedule);
        return Result::Success();
    }

    uint64_t net_time =
        static_cast<uint64_t>(anchor_.net_time) + static_cast<uint64_t>(steps);
    if (TermOf(static_cast<uint32_t>(std::min<uint64_t>(
            net_time, UINT32_MAX))) != TermOf(anchor_.net_time) ||
        net_time > UINT32_MAX) {
        // The next term is in the store already when it was written ahead
        const bool written_ahead =
            record_.reserved_term > TermOf(anchor_.net_time);
        const std::optional<uint32_t> term =
            written_ahead ? std::optional<uint32_t>(record_.reserved_term)
                          : NextManagerTerm(record_.reserved_term,
                                            TermOf(anchor_.net_time));
        SecurityRecord updated = record_;
        if (term) {
            updated.reserved_term = *term;
        }
        if (!term || (!written_ahead && !store_->Store(updated))) {
            // Without a reserved term the node is silent
            gate_.set_synced(false);
            if (!term) {
                Raise(SecurityEvent::kTermSpaceExhausted, kTermMax);
            }
            return Result(LoraMesherErrorCode::kInvalidState,
                          "Cannot reserve the next term");
        }
        record_ = updated;
        net_time = MakeNetTime(*term, 0);
        NoteTerm(*term, now_ms);
    }
    const uint32_t time = static_cast<uint32_t>(net_time);
    member_.seen = time;
    gate_.set_seen(time);
    // A manager that was silent for want of a term sends again
    gate_.set_synced(true);
    SetAnchor(time, schedule);
    return Result::Success();
}

bool SecurityEngine::HasDeferredWrite(uint32_t slot_ms) const {
    if (fail_flush_due_) {
        return true;
    }
    if (is_manager_) {
        return gate_.synced() &&
               record_.reserved_term == TermOf(gate_.seen()) &&
               SfOf(gate_.seen()) + kTermAheadSuperframes >= kSfMax &&
               NextManagerTerm(record_.reserved_term, TermOf(gate_.seen()))
                   .has_value();
    }
    if (!gate_.joined() || join_challenge_.Exhausted()) {
        return false;
    }
    return join_challenge_.NearlyUsedUp() ||
           (!join_challenge_.Ready() && TimingRenewalNear(timing_, slot_ms));
}

void SecurityEngine::RunDeferredWrites(uint32_t slot_ms) {
    if (!HasDeferredWrite(slot_ms)) {
        return;
    }
    // One write per call
    Count(&SecurityStats::deferred_writes);
    if (fail_flush_due_) {
        fail_flush_due_ = false;
        SecurityRecord updated = record_;
        updated.fail_stored = fail_counter_.count();
        if (store_->Store(updated)) {
            record_ = updated;
        }
        return;
    }
    if (is_manager_) {
        // The term after this one, some superframes before its first use
        const std::optional<uint32_t> term =
            NextManagerTerm(record_.reserved_term, TermOf(gate_.seen()));
        SecurityRecord updated = record_;
        updated.reserved_term = *term;
        if (store_->Store(updated)) {
            record_ = updated;
        }
        return;
    }
    // The boot number of the next challenge, before the renewal asks for it
    join_challenge_.Prepare(record_, *store_, join_challenge_.NearlyUsedUp());
}

bool SecurityEngine::PrepareChallenge() {
    return join_challenge_.Prepare(record_, *store_);
}

// --- Members --------------------------------------------------------------

void SecurityEngine::AdoptTentative(uint16_t network_id, uint16_t owner,
                                    uint32_t net_time) {
    member_.network_id = network_id;
    member_.owner = owner;
    member_.seen = net_time;
    member_.candidate = BeaconCandidate{};
    gate_.set_seen(net_time);
    gate_.set_joined(false);
    gate_.set_synced(true);
    gate_.set_tentative(true);
    is_manager_ = false;
}

BeaconVerdict SecurityEngine::OnBeacon(uint16_t network_id, uint16_t owner,
                                       uint32_t net_time, uint32_t now_ms,
                                       const BeaconTiming* timing) {
    if (!gate_.joined()) {
        // The first beacon gives the tentative context. Later ones of the
        // same network move it forward. A beacon of another network, of a
        // lower time or of the time already taken changes nothing.
        if (gate_.tentative() &&
            (network_id != member_.network_id || net_time <= member_.seen)) {
            if (network_id != member_.network_id) {
                other_network_heard_ = true;
            }
            return BeaconVerdict::kRefuse;
        }
        AdoptTentative(network_id, owner, net_time);
        NoteTerm(TermOf(net_time), now_ms);
        return BeaconVerdict::kFollow;
    }

    // The node's own time runs on across the end of a term, so a beacon of
    // a term that ended while the node was away is behind it as well
    const std::optional<int64_t> raw_time = RawTimeAt(now_ms, nullptr);
    const uint64_t own_time =
        raw_time && *raw_time > 0 ? static_cast<uint64_t>(*raw_time) : 0;
    BeaconVerdict verdict = JudgeBeacon(member_, ClockAt(now_ms), network_id,
                                        owner, net_time, own_time);
    if (verdict == BeaconVerdict::kRefuse && timing &&
        IsEarlierCopy(network_id, owner, net_time, *timing)) {
        // The beacon the node follows, heard again where it puts the
        // superframe earlier: the correction is exact, and the count of
        // late beacons starts again
        pending_booked_ms_ = static_cast<int32_t>(
            timing->start_ms - anchor_.schedule.superframe_start_ms);
        pending_drift_us_ = 0;
        timing_.late_in_a_row = 0;
        Count(&SecurityStats::beacon_earlier);
        return BeaconVerdict::kEarlier;
    }
    if (verdict == BeaconVerdict::kRefuse && timing && !is_manager_ &&
        owner == member_.owner && net_time > member_.seen) {
        // A beacon of the node's manager that the node has not seen and
        // that is behind the node's own count of superframes: the count
        // ran ahead, as after a missed change of the superframe length.
        // It is a late beacon, by whole superframes.
        const int64_t behind_ms =
            (static_cast<int64_t>(own_time) - static_cast<int64_t>(net_time)) *
            static_cast<int64_t>(timing->duration_ms);
        if (LateBeacon(network_id, owner, net_time, behind_ms) ==
            BeaconVerdict::kChallenge) {
            return BeaconVerdict::kChallenge;
        }
    }
    if (timing && anchor_.valid &&
        (verdict == BeaconVerdict::kFollow ||
         verdict == BeaconVerdict::kConfirm)) {
        const int64_t elapsed = static_cast<int32_t>(
            timing->start_ms - anchor_.schedule.superframe_start_ms);
        const uint32_t own_duration = anchor_.schedule.Duration();
        if (verdict == BeaconVerdict::kConfirm) {
            // Another manager or term counts from another start, and a
            // beacon alone cannot show whether that start is early or
            // late. Its schedule is taken with a timing proof.
            timing_.late_in_a_row = 0;
            AdoptTentative(network_id, owner, net_time);
            NoteTerm(TermOf(net_time), now_ms);
            return BeaconVerdict::kChallenge;
        }
        if (TimingBudgetSpent(timing_, timing->drift_us, timing->slot_ms)) {
            // Only a join answer under a new challenge renews the budget
            const uint64_t bound = LatenessBoundMs(timing_, timing->guard_ms);
            timing_.spent = true;
            Count(&SecurityStats::timing_rejoins);
            Raise(SecurityEvent::kTimingBudgetRenewal,
                  static_cast<uint32_t>(std::min<uint64_t>(bound, UINT32_MAX)));
            AdoptTentative(network_id, owner, net_time);
            return BeaconVerdict::kChallenge;
        }
        // Where the node's own clock puts the superframe of the beacon,
        // counted in whole superframes from the anchor
        const TimingOffset offset =
            TimingOffsetMs(elapsed,
                           static_cast<int64_t>(net_time) -
                               static_cast<int64_t>(anchor_.net_time),
                           own_duration, timing->duration_ms);
        if (!TimingInBudget(timing_, offset.offset_ms, *timing)) {
            return LateBeacon(network_id, owner, net_time, offset.offset_ms);
        }
        timing_.late_in_a_row = 0;
        pending_booked_ms_ = TimingBooked(offset);
        pending_drift_us_ = timing->drift_us;
    } else {
        pending_booked_ms_ = 0;
        pending_drift_us_ = 0;
    }
    switch (verdict) {
        case BeaconVerdict::kFollow:
        case BeaconVerdict::kConfirm:
            member_.owner = owner;
            member_.seen = net_time;
            member_.candidate = BeaconCandidate{};
            gate_.set_seen(net_time);
            gate_.set_synced(true);
            followed_high_ = std::max(followed_high_, net_time);
            NoteTerm(TermOf(net_time), now_ms);
            break;
        case BeaconVerdict::kHold:
            // A beacon of the candidate's owner that is not later than
            // the candidate leaves it as it is
            if (!member_.candidate.valid || member_.candidate.owner != owner ||
                net_time > member_.candidate.net_time) {
                member_.candidate = BeaconCandidate{true, owner, net_time};
            }
            Count(&SecurityStats::beacon_held);
            break;
        case BeaconVerdict::kChallenge:
            Raise(SecurityEvent::kTimeJumpNeedsRejoin, net_time);
            AdoptTentative(network_id, owner, net_time);
            break;
        case BeaconVerdict::kRefuse:
            Count(&SecurityStats::beacon_refused);
            break;
        case BeaconVerdict::kForeign:
        default:
            break;
    }
    return verdict;
}

BeaconVerdict SecurityEngine::LateBeacon(uint16_t network_id, uint16_t owner,
                                         uint32_t net_time, int64_t late_ms) {
    if (timing_.late_counted && timing_.late_net_time == net_time) {
        // A late beacon counts once per network time, however often it is
        // heard
        return BeaconVerdict::kRefuse;
    }
    timing_.late_counted = true;
    timing_.late_net_time = net_time;
    Count(&SecurityStats::beacon_late);
    if (++timing_.late_in_a_row < kLateBeaconsBeforeProof) {
        return BeaconVerdict::kRefuse;
    }
    // The manager is there and its beacons do not fit the node's schedule:
    // the node asks for a new timing proof
    timing_.late_in_a_row = 0;
    Count(&SecurityStats::late_beacon_rejoins);
    Raise(SecurityEvent::kBeaconsTooLate,
          static_cast<uint32_t>(std::clamp<int64_t>(late_ms, 0, UINT32_MAX)));
    AdoptTentative(network_id, owner, net_time);
    return BeaconVerdict::kChallenge;
}

bool SecurityEngine::IsEarlierCopy(uint16_t network_id, uint16_t owner,
                                   uint32_t net_time,
                                   const BeaconTiming& timing) const {
    if (!gate_.joined() || !gate_.synced() || gate_.locked() ||
        !anchor_.valid || network_id != member_.network_id ||
        owner != member_.owner || net_time != member_.seen ||
        net_time != anchor_.net_time ||
        timing.duration_ms != anchor_.schedule.Duration()) {
        return false;
    }
    const int64_t elapsed = static_cast<int32_t>(
        timing.start_ms - anchor_.schedule.superframe_start_ms);
    // A correction below half the guard time moves no schedule
    return elapsed < 0 &&
           -2 * elapsed >= static_cast<int64_t>(timing.guard_ms) &&
           -2 * elapsed < static_cast<int64_t>(timing.duration_ms);
}

bool SecurityEngine::TakeOtherNetworkHeard() {
    const bool heard = other_network_heard_;
    other_network_heard_ = false;
    return heard;
}

void SecurityEngine::NoteOtherNetwork(uint16_t network_id) {
    if (!gate_.joined() && gate_.tentative() &&
        network_id != member_.network_id) {
        other_network_heard_ = true;
    }
}

void SecurityEngine::TimingTaken(bool schedule_moved) {
    if (schedule_moved) {
        timing_.shift_ms += pending_booked_ms_;
    }
    timing_.drift_us += pending_drift_us_;
    MirrorTimingDrift();
    pending_booked_ms_ = 0;
    pending_drift_us_ = 0;
}

std::optional<ProvenTiming> SecurityEngine::TakeTimingProof() {
    const std::optional<ProvenTiming> proof = proof_;
    proof_.reset();
    return proof;
}

void SecurityEngine::KeepScheduleAfterProof(const Schedule& schedule,
                                            int32_t lateness_ms) {
    if (!schedule.IsValid() || !anchor_.valid) {
        return;
    }
    // The superframe of the kept schedule that lies nearest to the proven
    // one has its network time
    const int64_t duration = schedule.Duration();
    const int64_t elapsed = static_cast<int32_t>(
        schedule.superframe_start_ms - anchor_.schedule.superframe_start_ms);
    const int64_t doubled = 2 * elapsed + duration;
    int64_t steps = doubled / (2 * duration);
    if (doubled % (2 * duration) < 0) {
        --steps;
    }
    const int64_t net_time = static_cast<int64_t>(anchor_.net_time) + steps;
    SetAnchor(
        static_cast<uint32_t>(std::clamp<int64_t>(net_time, 0, UINT32_MAX)),
        schedule);
    timing_.shift_ms = lateness_ms;
}

SecurityEngine::ForwardMark& SecurityEngine::ForwardMarkOf(uint16_t owner) {
    ForwardMark* free_entry = nullptr;
    for (ForwardMark& mark : forward_marks_) {
        if (mark.valid && mark.owner == owner) {
            return mark;
        }
        if (!mark.valid && free_entry == nullptr) {
            free_entry = &mark;
        }
    }
    ForwardMark* entry = free_entry;
    while (entry == nullptr) {
        // The entries are taken in turn. The mark of the manager the node
        // follows stays.
        ForwardMark& candidate = forward_marks_[forward_mark_next_];
        forward_mark_next_ =
            static_cast<uint8_t>((forward_mark_next_ + 1) % kForwardMarks);
        if (candidate.owner != member_.owner) {
            entry = &candidate;
        }
    }
    *entry = ForwardMark{};
    entry->valid = true;
    entry->owner = owner;
    return *entry;
}

uint32_t SecurityEngine::beacon_fwd_high() const {
    for (const ForwardMark& mark : forward_marks_) {
        if (mark.valid && mark.sent && mark.owner == member_.owner) {
            return mark.high;
        }
    }
    return 0;
}

void SecurityEngine::AnchorToBeacon(uint32_t net_time, uint32_t rx_ms,
                                    const Schedule& schedule) {
    if (!schedule.IsValid()) {
        return;
    }
    // The beacon was received inside the superframe it opens. The schedule
    // names the start of some superframe, so the one that holds the
    // reception is found first.
    const int64_t duration = schedule.Duration();
    const int64_t elapsed =
        static_cast<int32_t>(rx_ms - schedule.superframe_start_ms);
    int64_t superframes = elapsed / duration;
    if (elapsed % duration < 0) {
        --superframes;
    }
    Schedule anchored = schedule;
    anchored.superframe_start_ms = static_cast<uint32_t>(
        static_cast<int64_t>(schedule.superframe_start_ms) +
        superframes * duration);
    SetAnchor(net_time, anchored);
}

void SecurityEngine::LeaveNetwork() {
    gate_.set_joined(false);
    gate_.set_synced(false);
    gate_.set_tentative(false);
    member_.candidate = BeaconCandidate{};
    pending_challenge_.reset();
    previous_challenge_.reset();
    proof_.reset();
    distance_ = kUnknownDistance;
    sponsors_.Clear();
    is_manager_ = false;
    anchor_.valid = false;
    timing_.late_in_a_row = 0;
    timing_.late_counted = false;
}

std::optional<uint32_t> SecurityEngine::NewJoinChallenge() {
    const std::optional<uint32_t> challenge =
        join_challenge_.Next(record_, *store_);
    if (challenge) {
        previous_challenge_ = pending_challenge_;
        pending_challenge_ = challenge;
        answers_not_verified_ = 0;
    } else if (join_challenge_.Exhausted() && !challenges_reported_) {
        challenges_reported_ = true;
        Raise(SecurityEvent::kJoinChallengesExhausted, 0);
    }
    return challenge;
}

// --- Seal -----------------------------------------------------------------

SealStatus SecurityEngine::SealBeacon(std::vector<uint8_t>& frame,
                                      uint32_t tx_start_ms) {
    if (frame.size() != kBeaconPlainSize ||
        (frame[kBeaconVerFlagsOffset] & wire::kAuthenticatedLayoutFlags) !=
            wire::kAuthenticatedLayoutFlags) {
        return SealStatus::kDropped;
    }
    if (gate_.locked() || !gate_.synced()) {
        Count(&SecurityStats::tx_seal_refused);
        return SealStatus::kRefused;
    }
    const uint16_t owner = ReadUint16(frame, kBeaconManagerOffset);
    if (is_manager_ && owner == node_address_) {
        // A manager's own beacon carries the time of the superframe it opens
        const std::optional<Stamp> stamp = StampAt(tx_start_ms);
        if (!stamp) {
            Count(&SecurityStats::tx_seal_refused);
            return SealStatus::kRefused;
        }
        WriteUint32(frame, kBeaconNetTimeOffset, stamp->net_time);
    }
    const uint32_t net_time = ReadUint32(frame, kBeaconNetTimeOffset);
    // One beacon per network time and owner. A manager's own beacons have
    // their own mark, a forwarded beacon the mark of its owner. A mark
    // says by a flag that a beacon was sent, so time 0 is a time like any
    // other.
    const bool own_beacon = is_manager_ && owner == node_address_;
    ForwardMark* const forward = own_beacon ? nullptr : &ForwardMarkOf(owner);
    uint32_t& sent_high = own_beacon ? own_beacon_high_ : forward->high;
    bool& sent = own_beacon ? own_beacon_sent_ : forward->sent;
    if (sent && net_time <= sent_high) {
        return SealStatus::kDropped;
    }
    TagContext context;
    context.domain = TagDomain::kBeacon;
    context.network_id = ReadUint16(frame, kBeaconNetworkIdOffset);
    context.owner = owner;
    context.net_time = net_time;
    if (!tagger_.Seal(context, frame, {}, kBeaconTagSize)) {
        Count(&SecurityStats::tx_seal_refused);
        return SealStatus::kRefused;
    }
    if (!tagger_.Crypt(context, frame, kBeaconTagSize)) {
        // Nothing leaves the node with a tag and a readable body
        StripTag(frame, kBeaconTagSize);
        Count(&SecurityStats::tx_seal_refused);
        return SealStatus::kRefused;
    }
    sent_high = net_time;
    sent = true;
    Count(&SecurityStats::tx_sealed);
    return SealStatus::kSealed;
}

SealStatus SecurityEngine::Seal(std::vector<uint8_t>& frame,
                                uint32_t tx_start_ms, uint32_t airtime_ms) {
    if (frame.size() < kFrameHeaderSize ||
        (frame[kFrameTypeOffset] & kSealedTypeBits) != 0) {
        return SealStatus::kDropped;
    }
    const MessageType type = static_cast<MessageType>(frame[kFrameTypeOffset]);
    if (!HasProtectedForm(type)) {
        return SealStatus::kDropped;
    }
    if (type == MessageType::SYNC_BEACON) {
        return SealBeacon(frame, tx_start_ms);
    }

    TagContext context;
    std::array<uint8_t, kChallengeSize> extra_bytes{};
    std::span<const uint8_t> extra;
    FrameKind kind = FrameKind::kOrdinary;
    std::optional<SponsorTable::Request> answered;
    std::optional<uint32_t> own_challenge;
    if (type == MessageType::NM_CLAIM) {
        kind = FrameKind::kElection;
    } else if (type == MessageType::JOIN_REQUEST) {
        if (frame.size() != kJoinRequestPlainSize) {
            return SealStatus::kDropped;
        }
        if (ReadUint16(frame, 2) == node_address_ &&
            frame[kJoinRequestHopCountOffset] == 0) {
            if (!gate_.joined()) {
                kind = FrameKind::kJoinRequest;
            }
            own_challenge =
                DecodeChallenge(&frame[kJoinRequestChallengeOffset]);
            if (request_.valid && request_.challenge == *own_challenge) {
                // A challenge leaves once, so the tick of its request is
                // the tick the sponsor measured
                return SealStatus::kDropped;
            }
        }
    } else if (type == MessageType::JOIN_RESPONSE) {
        if (frame.size() != kJoinResponsePlainSize) {
            return SealStatus::kDropped;
        }
        if (IsFinalJoinResponse(frame)) {
            answered =
                sponsors_.Find(ReadUint16(frame, 0), ClockAt(tx_start_ms));
            if (!answered ||
                tx_start_ms - answered->rx_start_ms > kTimingEchoMaxAgeMs) {
                Count(&SecurityStats::join_no_challenge);
                return SealStatus::kDropped;
            }
            extra_bytes = EncodeChallenge(answered->challenge);
            extra = extra_bytes;
            context.domain = TagDomain::kFinalJoinResponse;
        }
    }

    // The whole frame lies in the slot of its stamp
    const std::optional<Stamp> stamp = StampAt(tx_start_ms);
    const std::optional<Stamp> end_stamp = StampAt(tx_start_ms + airtime_ms);
    if (!stamp || !end_stamp || *stamp != *end_stamp ||
        gate_.CheckSeal(kind, *stamp) != GateVerdict::kAllowed) {
        Count(&SecurityStats::tx_seal_refused);
        return SealStatus::kRefused;
    }

    context.network_id = member_.network_id;
    context.owner = member_.owner;
    context.net_time = stamp->net_time;
    context.slot = stamp->slot;
    // The mark rises before the tag exists, so no second frame can take
    // this stamp
    gate_.RecordSeal(*stamp);
    if (answered) {
        // The timing proof: where in this node's slot the request started
        // and how long ago
        TimingEcho echo;
        echo.rx_offset_ms = answered->rx_offset_ms;
        echo.age_ms = tx_start_ms - answered->rx_start_ms;
        echo.distance = distance_;
        const auto echo_bytes = EncodeTimingEcho(echo);
        frame.insert(frame.end(), echo_bytes.begin(), echo_bytes.end());
        frame[kFramePayloadSizeOffset] = static_cast<uint8_t>(
            frame[kFramePayloadSizeOffset] + kTimingEchoSize);
    }
    bool sealed = tagger_.Seal(context, frame, extra);
    if (sealed && !tagger_.Crypt(context, frame)) {
        // Nothing leaves the node with a tag and a readable body
        StripTag(frame);
        sealed = false;
    }
    if (!sealed) {
        if (answered) {
            // The frame leaves this call as it came
            frame.resize(frame.size() - kTimingEchoSize);
            frame[kFramePayloadSizeOffset] = static_cast<uint8_t>(
                frame[kFramePayloadSizeOffset] - kTimingEchoSize);
        }
        Count(&SecurityStats::tx_seal_refused);
        return SealStatus::kRefused;
    }
    if (own_challenge) {
        request_ = RequestMark{true, *own_challenge, tx_start_ms};
        request_wait_drift_us_ = 0;
    }
    Count(&SecurityStats::tx_sealed);
    return SealStatus::kSealed;
}

// --- Open -----------------------------------------------------------------

OpenStatus SecurityEngine::OpenBeacon(std::vector<uint8_t>& frame,
                                      uint8_t check_cap) {
    if (frame.size() != kBeaconPlainSize + kBeaconTagSize) {
        Count(&SecurityStats::rx_malformed);
        return OpenStatus::kMalformed;
    }
    // The version and the layout flags are the one field of a beacon that
    // is not encrypted. The layout must be the protected and encrypted one
    // with the long beacon tag, with no flag this firmware does not know.
    const uint8_t ver_flags = frame[kBeaconVerFlagsOffset];
    const uint8_t layout_flags = wire::GetLayoutFlags(ver_flags);
    const uint8_t known_flags =
        wire::kSupportedLayoutFlags | wire::kAuthenticatedLayoutFlags;
    if (wire::GetWireVersion(ver_flags) != wire::kWireVersion ||
        (layout_flags & wire::kAuthenticatedLayoutFlags) !=
            wire::kAuthenticatedLayoutFlags ||
        (layout_flags & ~known_flags) != 0 || gate_.locked()) {
        Count(&SecurityStats::rx_gate_refused);
        return OpenStatus::kGateRefused;
    }
    if (!gate_.HasCheckLeft(check_cap)) {
        Count(&SecurityStats::rx_check_cap);
        return OpenStatus::kCheckCap;
    }
    gate_.CountCheck();

    // A beacon is decrypted from its own bytes alone, and the context of
    // its tag is then read from the beacon itself. No field is used before
    // the tag has verified.
    TagContext context;
    context.domain = TagDomain::kBeacon;
    if (!tagger_.Crypt(context, frame, kBeaconTagSize)) {
        CountFailure();
        return OpenStatus::kAuthFailed;
    }
    context.network_id = ReadUint16(frame, kBeaconNetworkIdOffset);
    context.owner = ReadUint16(frame, kBeaconManagerOffset);
    context.net_time = ReadUint32(frame, kBeaconNetTimeOffset);
    if (!tagger_.Verify(context, frame, {}, kBeaconTagSize)) {
        FrameTagger::WipeBody(frame, kBeaconTagSize);
        CountFailure();
        return OpenStatus::kAuthFailed;
    }
    const uint8_t config_hash = frame[kBeaconConfigHashOffset];
    if (config_hash != 0 && config_hash_ != 0 && config_hash != config_hash_) {
        // A network of the same key with another shared configuration
        FrameTagger::WipeBody(frame, kBeaconTagSize);
        Count(&SecurityStats::rx_gate_refused);
        return OpenStatus::kGateRefused;
    }
    StripTag(frame, kBeaconTagSize);
    Count(&SecurityStats::rx_accepted);
    return OpenStatus::kAccepted;
}

OpenStatus SecurityEngine::OpenFinalJoinResponse(std::vector<uint8_t>& frame,
                                                 uint32_t rx_start_ms,
                                                 uint8_t check_cap) {
    // A joined node has a challenge open only while it renews its timing
    // budget. Without an open challenge no final answer is for this node,
    // and none is decrypted.
    if (!pending_challenge_) {
        return OpenStatus::kIgnored;
    }
    if (!gate_.HasCheckLeft(check_cap)) {
        Count(&SecurityStats::rx_check_cap);
        return OpenStatus::kCheckCap;
    }
    const std::optional<Stamp> stamp = StampAt(rx_start_ms);
    if (!stamp || gate_.locked() || !gate_.synced() ||
        stamp->net_time > gate_.WindowEndOf(FrameKind::kOrdinary)) {
        Count(&SecurityStats::rx_gate_refused);
        return OpenStatus::kGateRefused;
    }
    gate_.CountCheck();

    TagContext context;
    context.domain = TagDomain::kFinalJoinResponse;
    context.network_id = member_.network_id;
    context.owner = member_.owner;
    context.net_time = stamp->net_time;
    context.slot = stamp->slot;
    const auto challenge = EncodeChallenge(*pending_challenge_);
    // The keystream does not depend on the challenge, so the frame is
    // decrypted once and its tag checked against both challenges
    if (!tagger_.Crypt(context, frame)) {
        CountFailure();
        return OpenStatus::kAuthFailed;
    }
    if (!tagger_.Verify(context, frame, challenge)) {
        if (previous_challenge_ &&
            tagger_.Verify(context, frame,
                           EncodeChallenge(*previous_challenge_))) {
            // The answer to the request before this one: true, and of no
            // use any more
            previous_challenge_.reset();
            FrameTagger::WipeBody(frame);
            Count(&SecurityStats::join_stale);
            return OpenStatus::kIgnored;
        }
        // The answer to another node's request carries a tag made with
        // that node's challenge and cannot verify here. Nothing tells it
        // from a forged frame, so it has a counter of its own and is no
        // failed check.
        FrameTagger::WipeBody(frame);
        Count(&SecurityStats::join_other_answers);
        if (answers_not_verified_ < kJoinAnswersNotVerifiedNotice &&
            ++answers_not_verified_ == kJoinAnswersNotVerifiedNotice) {
            Raise(SecurityEvent::kJoinAnswersNotVerified,
                  answers_not_verified_);
        }
        return OpenStatus::kIgnored;
    }
    if (ReadUint16(frame, 0) != node_address_ || !IsFinalJoinResponse(frame)) {
        // A key holder made a frame of this shape that is no final answer
        // to this node
        FrameTagger::WipeBody(frame);
        Count(&SecurityStats::rx_malformed);
        return OpenStatus::kMalformed;
    }

    const uint32_t answered_challenge = *pending_challenge_;
    const bool accepted =
        frame[kJoinResponseStatusOffset] == kJoinStatusAccepted;
    if (accepted) {
        // The answer joins or renews only with a timing proof: the echo of
        // the request this node sent under the challenge
        const TimingEcho echo =
            DecodeTimingEcho(&frame[kJoinResponsePlainSize]);
        const uint32_t waited_ms = rx_start_ms - request_.tx_start_ms;
        const uint32_t drift_us = static_cast<uint32_t>(std::min<uint64_t>(
            static_cast<uint64_t>(ClockDriftUs(waited_ms, 0, 0)) +
                kTimingProofResolutionUs + request_wait_drift_us_,
            UINT32_MAX));
        const bool measured = request_.valid &&
                              request_.challenge == answered_challenge &&
                              anchor_.valid &&
                              static_cast<int64_t>(AnswerDelayMs(
                                  request_.tx_start_ms, rx_start_ms, echo)) >=
                                  -static_cast<int64_t>(DriftCeilMs(drift_us));
        // A member proves its timing against a node nearer to the manager
        const bool nearer = !gate_.joined() || echo.distance < distance_;
        if (!measured || !nearer) {
            // The challenge stays open: another sponsor may still answer
            // it with a proof that holds
            FrameTagger::WipeBody(frame);
            Count(&SecurityStats::timing_proof_refused);
            return OpenStatus::kGateRefused;
        }
        // The sponsor's slot of this answer on the node's own tick
        // counter, and from it the start of the sponsor's superframe
        const uint32_t slot_ms = anchor_.schedule.slot_duration_ms;
        const uint32_t proven_start =
            ProvenSlotStartMs(request_.tx_start_ms, echo, slot_ms) -
            static_cast<uint32_t>(stamp->slot) * slot_ms;
        const uint32_t own_start =
            anchor_.schedule.superframe_start_ms +
            static_cast<uint32_t>(
                (static_cast<int64_t>(stamp->net_time) -
                 static_cast<int64_t>(anchor_.net_time)) *
                static_cast<int64_t>(anchor_.schedule.Duration()));
        ProvenTiming proof;
        proof.superframe_start_ms = proven_start;
        proof.lateness_ms = static_cast<int32_t>(own_start - proven_start);
        // The stamps are counted from the proven schedule from here on
        Schedule proven = anchor_.schedule;
        proven.superframe_start_ms = proven_start;
        SetAnchor(stamp->net_time, proven);
        timing_ = TimingState{};
        timing_.drift_us = drift_us;
        MirrorTimingDrift();
        proof_ = proof;

        if (gate_.joined()) {
            // A member that stayed in its network keeps its floor and its
            // marks
            Count(&SecurityStats::timing_renewals);
        } else {
            const uint64_t floor =
                static_cast<uint64_t>(stamp->net_time) + kTimeWindow + 1;
            gate_.set_floor(static_cast<uint32_t>(std::min<uint64_t>(
                std::max<uint64_t>(floor, gate_.floor()), UINT32_MAX)));
            gate_.set_joined(true);
            gate_.set_tentative(false);
            followed_high_ = std::max(followed_high_, gate_.seen());
        }
    }
    pending_challenge_.reset();
    previous_challenge_.reset();
    // The plain frame has neither the tag nor the echo
    StripTag(frame);
    frame.resize(kJoinResponsePlainSize);
    frame[kFramePayloadSizeOffset] =
        static_cast<uint8_t>(kJoinResponsePlainSize - kFrameHeaderSize);
    Count(&SecurityStats::rx_accepted);
    return OpenStatus::kAccepted;
}

OpenStatus SecurityEngine::Open(std::vector<uint8_t>& frame, uint32_t rx_end_ms,
                                uint32_t airtime_ms, uint8_t check_cap,
                                uint32_t start_limit_ms) {
    switch (ClassifyFrame(frame)) {
        case FrameShape::kPlain:
            Count(&SecurityStats::rx_plain_dropped);
            return OpenStatus::kPlain;
        case FrameShape::kMalformed:
            Count(&SecurityStats::rx_malformed);
            return OpenStatus::kMalformed;
        case FrameShape::kProtected:
        default:
            break;
    }
    const MessageType type =
        static_cast<MessageType>(frame[kFrameTypeOffset] & ~kSealedTypeBits);
    if (!HasProtectedForm(type)) {
        Count(&SecurityStats::rx_malformed);
        return OpenStatus::kMalformed;
    }
    if (type == MessageType::SYNC_BEACON) {
        return OpenBeacon(frame, check_cap);
    }
    // From here to the tag check only the type byte, the size and the tag
    // of the frame are read. Every other byte is encrypted.

    const uint32_t rx_start_ms = rx_end_ms - airtime_ms;
    FrameKind kind = FrameKind::kOrdinary;
    if (type == MessageType::NM_CLAIM) {
        kind = FrameKind::kElection;
    } else if (type == MessageType::JOIN_RESPONSE) {
        // The last hop carries the timing proof before its tag
        const bool with_echo =
            frame.size() == kJoinResponsePlainSize + kTimingEchoSize + kTagSize;
        if (!with_echo && frame.size() != kJoinResponsePlainSize + kTagSize) {
            Count(&SecurityStats::rx_malformed);
            return OpenStatus::kMalformed;
        }
        // The answer on its last hop is told by its length
        if (with_echo) {
            return OpenFinalJoinResponse(frame, rx_start_ms, check_cap);
        }
    } else if (type == MessageType::JOIN_REQUEST &&
               frame.size() != kJoinRequestPlainSize + kTagSize) {
        Count(&SecurityStats::rx_malformed);
        return OpenStatus::kMalformed;
    }

    if (!gate_.HasCheckLeft(check_cap)) {
        Count(&SecurityStats::rx_check_cap);
        return OpenStatus::kCheckCap;
    }
    const std::optional<Stamp> stamp = StampAt(rx_start_ms);
    const uint32_t tag = ReadTag(frame);
    if (start_limit_ms != 0 && SlotOffsetAt(rx_start_ms) > start_limit_ms) {
        // In a slot with one sender a frame starts near the slot start. A
        // frame that starts later was not sent there by its sender.
        Count(&SecurityStats::rx_late_start);
        Count(&SecurityStats::rx_gate_refused);
        return OpenStatus::kGateRefused;
    }
    if (!stamp || gate_.CheckOpen(kind, *stamp, tag) != GateVerdict::kAllowed) {
        Count(&SecurityStats::rx_gate_refused);
        return OpenStatus::kGateRefused;
    }
    gate_.CountCheck();

    TagContext context;
    context.network_id = member_.network_id;
    context.owner = member_.owner;
    context.net_time = stamp->net_time;
    context.slot = stamp->slot;
    if (!tagger_.Crypt(context, frame)) {
        CountFailure();
        return OpenStatus::kAuthFailed;
    }
    if (!tagger_.Verify(context, frame, {})) {
        FrameTagger::WipeBody(frame);
        CountFailure();
        return OpenStatus::kAuthFailed;
    }
    gate_.RecordOpen(*stamp, tag);
    if (type == MessageType::JOIN_RESPONSE && IsFinalJoinResponse(frame)) {
        // A last hop without the timing proof
        FrameTagger::WipeBody(frame);
        Count(&SecurityStats::rx_malformed);
        return OpenStatus::kMalformed;
    }

    const uint16_t sponsor = type == MessageType::JOIN_REQUEST
                                 ? ReadUint16(frame, kJoinRequestSponsorOffset)
                                 : 0;
    if (type == MessageType::JOIN_REQUEST &&
        frame[kJoinRequestHopCountOffset] == 0 &&
        (sponsor == node_address_ ||
         (sponsor == 0 && ReadUint16(frame, 0) == node_address_))) {
        // Heard on its first hop by the node that will send the final
        // answer: the challenge is kept for it. A request that names
        // another sponsor takes no place in the table.
        SponsorTable::Request request;
        request.challenge =
            DecodeChallenge(&frame[kJoinRequestChallengeOffset]);
        request.rx_start_ms = rx_start_ms;
        request.rx_offset_ms = static_cast<uint16_t>(
            std::min<uint32_t>(SlotOffsetAt(rx_start_ms), UINT16_MAX));
        sponsors_.Remember(
            ReadUint16(frame, 2), request,
            static_cast<uint64_t>(stamp->net_time) + join_timeout_superframes_,
            stamp->net_time);
    }
    StripTag(frame);
    Count(&SecurityStats::rx_accepted);
    return OpenStatus::kAccepted;
}

// --- Deep sleep -----------------------------------------------------------

std::array<uint8_t, SecurityEngine::kSnapshotSize> SecurityEngine::Capture() {
    gate_.set_locked(true);
    std::array<uint8_t, kSnapshotSize> bytes{};
    size_t offset = 0;
    auto put32 = [&](uint32_t value) {
        for (int i = 0; i < 4; ++i) {
            bytes[offset++] = static_cast<uint8_t>((value >> (8 * i)) & 0xFF);
        }
    };
    auto put16 = [&](uint16_t value) {
        bytes[offset++] = static_cast<uint8_t>(value & 0xFF);
        bytes[offset++] = static_cast<uint8_t>(value >> 8);
    };
    put32(gate_.seal_mark().net_time);
    put16(gate_.seal_mark().slot);
    put32(gate_.recv_mark().net_time);
    put16(gate_.recv_mark().slot);
    put32(gate_.seen());
    put32(gate_.floor());
    put16(member_.owner);
    put32(beacon_fwd_high());
    put32(fail_counter_.count());
    bytes[offset++] = gate_.ExportFlags();
    // The timing budget goes on through the sleep
    put32(static_cast<uint32_t>(static_cast<int32_t>(
        std::clamp<int64_t>(timing_.shift_ms, INT32_MIN, INT32_MAX))));
    put32(static_cast<uint32_t>(
        std::min<uint64_t>(timing_.drift_us, UINT32_MAX)));
    return bytes;
}

bool SecurityEngine::Restore(std::span<const uint8_t> snapshot,
                             uint16_t network_id, uint32_t elapsed_superframes,
                             const Schedule& schedule) {
    if (snapshot.size() != kSnapshotSize || key_changed_) {
        key_changed_ = false;
        Raise(SecurityEvent::kSnapshotSecurityMismatch, 0);
        return false;
    }
    size_t offset = 0;
    auto get32 = [&]() {
        uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            value |= static_cast<uint32_t>(snapshot[offset++]) << (8 * i);
        }
        return value;
    };
    auto get16 = [&]() {
        const uint16_t low = snapshot[offset++];
        const uint16_t high = snapshot[offset++];
        return static_cast<uint16_t>(low | (high << 8));
    };
    Stamp seal_mark;
    seal_mark.net_time = get32();
    seal_mark.slot = get16();
    Stamp recv_mark;
    recv_mark.net_time = get32();
    recv_mark.slot = get16();
    const uint32_t seen = get32();
    const uint32_t floor = get32();
    const uint16_t owner = get16();
    const uint32_t beacon_fwd_high = get32();
    const uint32_t fail_count = get32();
    const uint8_t flags = snapshot[offset++];
    const int32_t timing_shift = static_cast<int32_t>(get32());
    const uint32_t timing_drift = get32();

    gate_.RestoreMarks(seal_mark, recv_mark);
    gate_.set_seen(seen);
    gate_.set_floor(floor);
    gate_.set_joined((flags & TimeGate::kFlagJoined) != 0);
    gate_.set_tentative(false);
    member_.network_id = network_id;
    member_.owner = owner;
    member_.seen = seen;
    member_.candidate = BeaconCandidate{};
    for (ForwardMark& mark : forward_marks_) {
        mark = ForwardMark{};
    }
    // The snapshot holds the mark of the followed manager as one number,
    // with 0 for no beacon forwarded. No manager opens network time 0: a
    // term is 1 or above.
    forward_marks_[0].valid = true;
    forward_marks_[0].sent = beacon_fwd_high != 0;
    forward_marks_[0].owner = owner;
    forward_marks_[0].high = beacon_fwd_high;
    timing_ = TimingState{};
    timing_.shift_ms = timing_shift;
    timing_.drift_us = timing_drift;
    MirrorTimingDrift();
    followed_high_ = std::max(followed_high_, seen);
    // The count in RAM is exact across a sleep, the one in flash lags
    fail_counter_.Reset(std::max(fail_count, record_.fail_stored));
    {
        std::lock_guard<std::mutex> lock(stats_mutex_);
        stats_.fail_count = fail_counter_.count();
    }
    pending_challenge_.reset();
    previous_challenge_.reset();
    proof_.reset();
    distance_ = kUnknownDistance;
    sponsors_.Clear();
    join_challenge_.Restart();
    is_manager_ = false;

    // The clock runs on from the last beacon by the time slept
    const uint64_t clock = static_cast<uint64_t>(seen) + elapsed_superframes;
    SetAnchor(static_cast<uint32_t>(std::min<uint64_t>(clock, UINT32_MAX)),
              schedule);
    return true;
}

}  // namespace security
}  // namespace loramesher

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE
