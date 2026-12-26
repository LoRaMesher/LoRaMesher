/**
 * @file time_gate.hpp
 * @brief Decides, without any radio or crypto, whether a frame may be sealed
 * or opened at a given stamp
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "security/tag_context.hpp"

namespace loramesher {
namespace security {

/// Frame kinds the gate tells apart
enum class FrameKind : uint8_t {
    kOrdinary = 0,  ///< Every frame without a rule of its own
    kElection,      ///< NM_CLAIM, with the long window and the election floor
    kJoinRequest,   ///< JOIN_REQUEST of the node itself while it is not joined
};

/// Answer of the gate
enum class GateVerdict : uint8_t {
    kAllowed = 0,
    kLocked,         ///< A resume snapshot was captured
    kNotSynced,      ///< No beacon was followed since the node started
    kOutsideWindow,  ///< The stamp is past the window after the last beacon
    kNotJoined,      ///< The node has not completed a join
    kBelowFloor,     ///< The stamp is below the node's floor
    kMarkNotAbove,   ///< The stamp is not above the mark
    kDuplicate,      ///< The tag was accepted at this stamp already
    kCheckCap,       ///< The slot has used its tag checks
};

/**
 * @brief Marks, windows, floor, lock and check cap of one node
 *
 * The seal mark is the highest stamp the node sealed and is strict: a stamp
 * is sealed only above it. The receive mark is the highest stamp of an
 * accepted frame: a frame is accepted above it, or at it when its tag was
 * not accepted there before.
 */
class TimeGate {
   public:
    /// Tags remembered for the stamp of the receive mark
    static constexpr size_t kCacheCapacity = 16;

    /// Flag bits of ExportFlags()
    static constexpr uint8_t kFlagJoined = 0x01;
    static constexpr uint8_t kFlagSynced = 0x02;
    static constexpr uint8_t kFlagLocked = 0x04;
    static constexpr uint8_t kFlagTentative = 0x08;
    static constexpr uint8_t kFlagMarkValid = 0x10;

    /**
     * @brief Whether a frame may be sealed with a stamp
     *
     * Does not change the gate. RecordSeal() follows a positive answer.
     */
    GateVerdict CheckSeal(FrameKind kind, const Stamp& stamp) const;

    /// Raises the seal mark to a stamp that CheckSeal() allowed
    void RecordSeal(const Stamp& stamp);

    /**
     * @brief Whether a frame received at a stamp may be accepted, before its
     * tag is checked
     *
     * @param tag The frame's tag as a number, for the duplicate check
     */
    GateVerdict CheckOpen(FrameKind kind, const Stamp& stamp,
                          uint32_t tag) const;

    /// Records an accepted frame: raises the receive mark, remembers the tag
    void RecordOpen(const Stamp& stamp, uint32_t tag);

    /// Starts a new receive slot for the check cap
    void StartSlot() { checks_this_slot_ = 0; }

    /// Whether the slot has a tag check left under a cap
    bool HasCheckLeft(uint8_t cap) const { return checks_this_slot_ < cap; }

    /// Counts one tag check in the current slot
    void CountCheck() {
        if (checks_this_slot_ < UINT8_MAX) {
            ++checks_this_slot_;
        }
    }

    /// Lowest time at which the node seals and accepts a frame kind
    uint64_t FloorOf(FrameKind kind) const;

    /// Last time at which the node seals and accepts a frame kind
    uint64_t WindowEndOf(FrameKind kind) const;

    /**
     * @brief State of a node resumed from a snapshot
     *
     * The node is not synchronised, and its receive mark is strict until a
     * frame above it is accepted.
     */
    void RestoreMarks(const Stamp& seal_mark, const Stamp& recv_mark);

    bool joined() const { return joined_; }

    bool synced() const { return synced_; }

    bool locked() const { return locked_; }

    bool tentative() const { return tentative_; }

    uint32_t seen() const { return seen_; }

    uint32_t floor() const { return floor_; }

    const Stamp& seal_mark() const { return seal_mark_; }

    const Stamp& recv_mark() const { return recv_mark_; }

    uint8_t checks_this_slot() const { return checks_this_slot_; }

    void set_joined(bool joined) { joined_ = joined; }

    void set_synced(bool synced) { synced_ = synced; }

    void set_locked(bool locked) { locked_ = locked; }

    void set_tentative(bool tentative) { tentative_ = tentative; }

    void set_seen(uint32_t seen) { seen_ = seen; }

    void set_floor(uint32_t floor) { floor_ = floor; }

    /// The flags as one byte of the resume snapshot
    uint8_t ExportFlags() const;

   private:
    bool InCache(uint32_t tag) const;

    Stamp seal_mark_;
    Stamp recv_mark_;
    std::array<uint32_t, kCacheCapacity> recv_cache_{};
    uint8_t cache_count_ = 0;
    bool cache_full_ = false;
    uint32_t seen_ = 0;
    uint32_t floor_ = 0;
    bool joined_ = false;
    bool synced_ = false;
    bool locked_ = false;
    bool tentative_ = false;
    uint8_t checks_this_slot_ = 0;
};

}  // namespace security
}  // namespace loramesher
