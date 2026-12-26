/**
 * @file time_gate.cpp
 * @brief Marks, windows, floor, lock and check cap of one node
 */

#include "security/build_options.hpp"

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE

#include "security/time_gate.hpp"

namespace loramesher {
namespace security {

uint64_t TimeGate::FloorOf(FrameKind kind) const {
    uint64_t floor = floor_;
    if (kind == FrameKind::kElection) {
        floor += kElectionWindow - kTimeWindow;
    }
    return floor;
}

uint64_t TimeGate::WindowEndOf(FrameKind kind) const {
    const uint32_t window =
        kind == FrameKind::kElection ? kElectionWindow : kTimeWindow;
    return static_cast<uint64_t>(seen_) + window;
}

GateVerdict TimeGate::CheckSeal(FrameKind kind, const Stamp& stamp) const {
    if (locked_) {
        return GateVerdict::kLocked;
    }
    if (!synced_) {
        return GateVerdict::kNotSynced;
    }
    if (stamp.net_time > WindowEndOf(kind)) {
        return GateVerdict::kOutsideWindow;
    }
    // A node that is not joined seals only its own join request
    if (!(kind == FrameKind::kJoinRequest && !joined_)) {
        if (!joined_) {
            return GateVerdict::kNotJoined;
        }
        if (stamp.net_time < FloorOf(kind)) {
            return GateVerdict::kBelowFloor;
        }
    }
    if (!(stamp > seal_mark_)) {
        return GateVerdict::kMarkNotAbove;
    }
    return GateVerdict::kAllowed;
}

void TimeGate::RecordSeal(const Stamp& stamp) {
    if (stamp > seal_mark_) {
        seal_mark_ = stamp;
    }
}

GateVerdict TimeGate::CheckOpen(FrameKind kind, const Stamp& stamp,
                                uint32_t tag) const {
    if (locked_) {
        return GateVerdict::kLocked;
    }
    if (!synced_) {
        return GateVerdict::kNotSynced;
    }
    if (stamp.net_time > WindowEndOf(kind)) {
        return GateVerdict::kOutsideWindow;
    }
    if (!joined_) {
        return GateVerdict::kNotJoined;
    }
    if (stamp.net_time < FloorOf(kind)) {
        return GateVerdict::kBelowFloor;
    }
    if (stamp < recv_mark_) {
        return GateVerdict::kMarkNotAbove;
    }
    if (stamp == recv_mark_ &&
        (cache_full_ || cache_count_ >= kCacheCapacity || InCache(tag))) {
        return GateVerdict::kDuplicate;
    }
    return GateVerdict::kAllowed;
}

void TimeGate::RecordOpen(const Stamp& stamp, uint32_t tag) {
    if (stamp > recv_mark_) {
        recv_mark_ = stamp;
        cache_count_ = 0;
        cache_full_ = false;
    }
    if (stamp == recv_mark_ && cache_count_ < kCacheCapacity) {
        recv_cache_[cache_count_++] = tag;
    }
}

void TimeGate::RestoreMarks(const Stamp& seal_mark, const Stamp& recv_mark) {
    seal_mark_ = seal_mark;
    recv_mark_ = recv_mark;
    cache_count_ = 0;
    cache_full_ = true;
    synced_ = false;
    locked_ = false;
    checks_this_slot_ = 0;
}

uint8_t TimeGate::ExportFlags() const {
    uint8_t flags = kFlagMarkValid;
    if (joined_) {
        flags |= kFlagJoined;
    }
    if (synced_) {
        flags |= kFlagSynced;
    }
    if (locked_) {
        flags |= kFlagLocked;
    }
    if (tentative_) {
        flags |= kFlagTentative;
    }
    return flags;
}

bool TimeGate::InCache(uint32_t tag) const {
    for (uint8_t i = 0; i < cache_count_; ++i) {
        if (recv_cache_[i] == tag) {
            return true;
        }
    }
    return false;
}

}  // namespace security
}  // namespace loramesher

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE
