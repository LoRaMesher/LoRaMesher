/**
 * @file listen_window.hpp
 * @brief Listen windows of a TDMA slot
 *
 * A sender starts at a known offset inside its slot, so a receiver only has
 * to listen around that offset. A listen plan holds the windows of one slot.
 * At the close of a window the receiver asks the radio whether a frame is
 * arriving: it stays for the frame, or sleeps until the next window opens.
 * A window closes after the radio has reported the header of a frame that
 * started at the latest start its sender may use.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "protocols/lora_mesh/services/slot_tx_budget.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {

/// Clock drift between a sender and a receiver, in parts per million of the
/// time since the receiver's last sync beacon: 50 ppm for each of them
/// against the network manager
inline constexpr uint32_t kClockDriftPpm = 100;

/// Symbols of the sync word and the start-of-frame delimiter that follow
/// the preamble
inline constexpr double kSyncSymbols = 4.25;

/// The same below SF7
inline constexpr double kSyncSymbolsBelowSf7 = 6.25;

/// Symbols that carry the explicit header
inline constexpr uint32_t kHeaderSymbols = 8;

/// Symbols a radio may take to report a header after its last symbol
inline constexpr uint32_t kHeaderReportSymbols = 2;

/// Time for the status query at the close of a window, in ms
inline constexpr uint32_t kListenQueryMarginMs = 5;

/// How late a sender may start in a subslot it waited for, in ms. The first
/// subslot of a slot allows kStartLimitLatencyMs, the latency of the start
/// limit of authenticated mode.
inline constexpr uint32_t kSubslotStartJitterMs = 30;

/// Most windows a slot can hold (one per subslot)
inline constexpr size_t kMaxListenWindows = 8;

/**
 * @brief One window, as offsets from the slot start in ms
 */
struct ListenWindow {
    uint32_t open_ms = 0;   ///< Radio in receive from here
    uint32_t close_ms = 0;  ///< Status query here
};

/**
 * @brief Time from the first preamble symbol of a frame until the radio
 *        has reported its header
 *
 * Preamble, sync word, header and kHeaderReportSymbols.
 *
 * @param spreading_factor LoRa spreading factor (6 to 12)
 * @param bandwidth_khz LoRa bandwidth in kHz
 * @param preamble_symbols Programmed preamble length in symbols
 * @return Detection time in ms, rounded up
 */
inline uint32_t ListenDetectTimeMs(uint8_t spreading_factor,
                                   float bandwidth_khz,
                                   uint16_t preamble_symbols) {
    if (bandwidth_khz <= 0.0F || spreading_factor > 12) {
        return 0;
    }
    const double symbol_ms =
        static_cast<double>(1UL << spreading_factor) / bandwidth_khz;
    const double sync_symbols =
        spreading_factor < 7 ? kSyncSymbolsBelowSf7 : kSyncSymbols;
    const double detect_ms =
        (static_cast<double>(preamble_symbols) + sync_symbols + kHeaderSymbols +
         kHeaderReportSymbols) *
        symbol_ms;
    const auto whole_ms = static_cast<uint32_t>(detect_ms);
    return detect_ms > static_cast<double>(whole_ms) ? whole_ms + 1 : whole_ms;
}

/**
 * @brief Clock error between a sender and this node, in ms
 *
 * @param schedule_age_ms Time since the sync beacon this node's schedule
 *        comes from
 * @return Allowance in ms, rounded up
 */
inline constexpr uint32_t ListenDriftAllowanceMs(uint32_t schedule_age_ms) {
    return static_cast<uint32_t>(
        (static_cast<uint64_t>(schedule_age_ms) * kClockDriftPpm + 999999u) /
        1000000u);
}

/**
 * @brief Latest start of a transmission a listen window still catches
 *
 * A sender past this offset keeps its frame for a later slot. For a sender
 * that waits one guard time this is SenderStartLimitMs().
 *
 * @param nominal_start_ms Offset the sender aims for (guard time, or its
 *        subslot start)
 * @param waited_for_start True if the sender slept until the nominal start
 *        (a subslot after the first), false if it starts as soon as the slot
 *        handler reaches it
 * @return Latest start offset in ms
 */
inline constexpr uint32_t ListenLatestStartMs(uint32_t nominal_start_ms,
                                              bool waited_for_start) {
    return nominal_start_ms +
           (waited_for_start ? kSubslotStartJitterMs : kStartLimitLatencyMs);
}

/**
 * @brief Listen windows of one slot
 *
 * An empty plan means the slot is listened to as a whole.
 */
class ListenPlan {
   public:
    /// What the radio does at an instant of the slot
    struct Step {
        bool listen = false;    ///< Inside a window
        bool has_next = false;  ///< next_ms is valid
        /// Close of the current window, or open of the next one
        uint32_t next_ms = 0;
    };

    /**
     * @brief Plan of a slot with one sender that starts one guard time after
     *        the slot start
     *
     * @param slot_ms Slot duration
     * @param guard_ms Guard time the sender waits
     * @param drift_ms Clock error between sender and receiver
     * @param detect_ms Detection time of the radio (ListenDetectTimeMs)
     * @return The plan, empty if the window would not end before the slot or
     *         the clock error is larger than the guard time
     */
    static ListenPlan Guarded(uint32_t slot_ms, uint32_t guard_ms,
                              uint32_t drift_ms, uint32_t detect_ms) {
        ListenPlan plan;
        if (detect_ms == 0 || drift_ms > guard_ms) {
            return plan;
        }
        plan.Add(0,
                 ListenLatestStartMs(guard_ms, false) + drift_ms + detect_ms +
                     kListenQueryMarginMs,
                 slot_ms);
        plan.Finish(slot_ms);
        return plan;
    }

    /**
     * @brief Plan of a slot whose senders start at subslot starts
     *
     * @param slot_ms Slot duration
     * @param starts_ms Transmit start of every subslot, ascending
     * @param start_count Number of entries in @p starts_ms
     * @param guard_ms Guard time of the slot
     * @param drift_ms Clock error between sender and receiver
     * @param side_ms Extra time on both sides of every start, for senders
     *        whose schedule is less exact than a member's
     * @param detect_ms Detection time of the radio (ListenDetectTimeMs)
     * @return The plan, empty if it would cover the whole slot, has more
     *         starts than a plan holds, or the clock error is larger than
     *         the guard time
     */
    static ListenPlan Subslots(uint32_t slot_ms, const uint32_t* starts_ms,
                               size_t start_count, uint32_t guard_ms,
                               uint32_t drift_ms, uint32_t side_ms,
                               uint32_t detect_ms) {
        ListenPlan plan;
        if (detect_ms == 0 || drift_ms > guard_ms || start_count == 0 ||
            start_count > kMaxListenWindows) {
            return plan;
        }
        const uint32_t early_ms = drift_ms + side_ms + kListenQueryMarginMs;
        for (size_t i = 0; i < start_count; ++i) {
            const uint32_t start = starts_ms[i];
            // The radio is in receive from the slot start when the first
            // sender can start within one guard time of it
            const uint32_t open =
                (start <= early_ms || (i == 0 && start <= guard_ms + early_ms))
                    ? 0
                    : start - early_ms;
            const uint32_t close = ListenLatestStartMs(start, i > 0) +
                                   drift_ms + side_ms + detect_ms +
                                   kListenQueryMarginMs;
            plan.Add(open, close, slot_ms);
        }
        plan.Finish(slot_ms);
        return plan;
    }

    /// True if the slot has no windows and is listened to as a whole
    bool IsWholeSlot() const { return count_ == 0; }

    size_t Count() const { return count_; }

    const ListenWindow& At(size_t index) const { return windows_[index]; }

    /// Time the radio is in receive in an empty slot
    uint32_t ListenTimeMs() const {
        uint32_t total = 0;
        for (size_t i = 0; i < count_; ++i) {
            total += windows_[i].close_ms - windows_[i].open_ms;
        }
        return total;
    }

    /**
     * @brief What the radio does at @p time_in_slot_ms
     */
    Step StepAt(uint32_t time_in_slot_ms) const {
        Step step;
        for (size_t i = 0; i < count_; ++i) {
            if (time_in_slot_ms < windows_[i].open_ms) {
                step.has_next = true;
                step.next_ms = windows_[i].open_ms;
                return step;
            }
            if (time_in_slot_ms < windows_[i].close_ms) {
                step.listen = true;
                step.has_next = true;
                step.next_ms = windows_[i].close_ms;
                return step;
            }
        }
        return step;
    }

   private:
    /// Append a window, joined with the one before when they touch
    void Add(uint32_t open_ms, uint32_t close_ms, uint32_t slot_ms) {
        if (close_ms > slot_ms) {
            close_ms = slot_ms;
        }
        if (open_ms >= close_ms) {
            return;
        }
        if (count_ > 0 && open_ms <= windows_[count_ - 1].close_ms) {
            if (close_ms > windows_[count_ - 1].close_ms) {
                windows_[count_ - 1].close_ms = close_ms;
            }
            return;
        }
        windows_[count_++] = ListenWindow{open_ms, close_ms};
    }

    /// A plan that leaves no time to sleep is the whole slot
    void Finish(uint32_t slot_ms) {
        if (ListenTimeMs() + kRxProcessingMarginMs >= slot_ms) {
            count_ = 0;
        }
    }

    std::array<ListenWindow, kMaxListenWindows> windows_{};
    size_t count_ = 0;
};

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
