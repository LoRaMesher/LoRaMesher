/**
 * @file subslot_scheduler.cpp
 * @brief Implementation of deterministic subslot-based collision mitigation
 */

#include "subslot_scheduler.hpp"

#include <algorithm>

#include "protocols/lora_mesh/services/slot_tx_budget.hpp"
#include "utils/logger.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {

SubslotTiming SubslotScheduler::ComputeTiming(uint32_t slot_duration_ms,
                                              const SubslotConfig& config,
                                              uint16_t node_identifier,
                                              uint32_t toa_ms,
                                              uint32_t message_toa_ms) {
    SubslotTiming timing;

    if (config.num_subslots == 0 || slot_duration_ms == 0) {
        LOG_WARNING(
            "Invalid subslot config: num_subslots=%d, slot_duration=%" PRIu32,
            config.num_subslots, slot_duration_ms);
        return timing;  // is_valid = false
    }

    // Compute the equal-division layout for a candidate subslot count.
    // Returns false if the count cannot yield a usable TX window.
    auto compute_layout = [&](uint8_t n, uint32_t& subslot_duration,
                              uint32_t& tx_window) -> bool {
        uint32_t total_guard = static_cast<uint32_t>(n) * config.guard_time_ms;
        if (total_guard >= slot_duration_ms)
            return false;
        // Reserve a trailing guard so the last subslot's TX completes before
        // the slot boundary, leaving the superframe task time to re-schedule.
        uint32_t trailing_guard =
            std::min(kTrailingGuardMs, slot_duration_ms / 10u);
        if (total_guard + trailing_guard >= slot_duration_ms)
            trailing_guard = 0;  // degrade gracefully for very short slots
        uint32_t available_tx_time =
            slot_duration_ms - total_guard - trailing_guard;
        tx_window = available_tx_time / n;
        if (tx_window == 0)
            return false;
        subslot_duration = config.guard_time_ms + tx_window;
        return true;
    };

    // Pick the largest subslot count (up to the configured value) whose TX
    // window holds a transmission of the given ToA, so that a transmission
    // ends before the next subslot's guard and the last one ends before the
    // trailing guard. When ToA is small relative to the slot (low spreading
    // factors) the full configured count fits and behaviour is unchanged; when
    // ToA approaches the slot duration (high spreading factors) the count
    // collapses toward a single subslot rather than scheduling TX past the
    // slot boundary. With ToA unknown (0) the configured count is kept.
    uint8_t effective_subslots = config.num_subslots;
    uint32_t subslot_duration = 0;
    uint32_t tx_window = 0;
    if (toa_ms > 0) {
        effective_subslots = 1;
        for (uint8_t n = config.num_subslots; n >= 1; --n) {
            uint32_t sd = 0;
            uint32_t txw = 0;
            if (compute_layout(n, sd, txw) && toa_ms <= txw) {
                effective_subslots = n;
                break;
            }
            if (n == 1)
                break;
        }
    }

    if (!compute_layout(effective_subslots, subslot_duration, tx_window)) {
        LOG_WARNING("Subslot layout infeasible: slot_duration=%" PRIu32
                    ", subslots=%d",
                    slot_duration_ms, effective_subslots);
        return timing;  // is_valid = false
    }
    timing.tx_window_ms = tx_window;
    timing.subslot_duration_ms = subslot_duration;
    timing.subslot_count = effective_subslots;

    // A message longer than the TX window cannot use every subslot: keep the
    // leading ones in which it ends, with the processing margin, inside the
    // slot.
    const uint32_t own_toa_ms = message_toa_ms > 0 ? message_toa_ms : toa_ms;
    uint8_t usable_subslots = effective_subslots;
    if (own_toa_ms > tx_window) {
        while (usable_subslots > 1 &&
               !FitsInSlot(static_cast<uint32_t>(usable_subslots - 1) *
                                   subslot_duration +
                               config.guard_time_ms,
                           0, own_toa_ms, slot_duration_ms)) {
            --usable_subslots;
        }
    }

    // All assignment strategies map the identifier onto the usable subslots.
    timing.assigned_subslot =
        static_cast<uint8_t>(node_identifier % usable_subslots);

    // TX start = subslot_index * subslot_duration + guard_time
    timing.tx_start_offset_ms = static_cast<uint32_t>(timing.assigned_subslot) *
                                    timing.subslot_duration_ms +
                                config.guard_time_ms;

    // With a known ToA, confirm the transmission completes within the slot.
    if (own_toa_ms > 0 &&
        timing.tx_start_offset_ms + own_toa_ms > slot_duration_ms) {
        LOG_WARNING("Subslot infeasible: offset=%" PRIu32 " + ToA=%" PRIu32
                    " > slot=%" PRIu32,
                    timing.tx_start_offset_ms, own_toa_ms, slot_duration_ms);
        return timing;  // is_valid = false
    }

    timing.is_valid = true;

    LOG_DEBUG("Subslot timing: node_id=%u, subslot=%d/%d, tx_start=%" PRIu32
              " ms, "
              "tx_window=%" PRIu32 " ms",
              node_identifier, timing.assigned_subslot, usable_subslots,
              timing.tx_start_offset_ms, timing.tx_window_ms);

    return timing;
}

uint8_t SubslotScheduler::SubslotsThatFit(uint32_t slot_duration_ms,
                                          const SubslotConfig& config,
                                          uint32_t toa_ms) {
    const SubslotTiming timing =
        ComputeTiming(slot_duration_ms, config, 0, toa_ms);
    return timing.is_valid ? timing.subslot_count : 1;
}

Result SubslotScheduler::ValidateConfig(uint32_t slot_duration_ms,
                                        const SubslotConfig& config,
                                        uint32_t estimated_toa_ms) {
    if (config.num_subslots == 0) {
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "Number of subslots must be > 0");
    }

    if (slot_duration_ms == 0) {
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "Slot duration must be > 0");
    }

    uint32_t total_guard_time =
        static_cast<uint32_t>(config.num_subslots) * config.guard_time_ms;

    if (total_guard_time >= slot_duration_ms) {
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "Guard times exceed slot duration");
    }

    uint32_t available_tx_time = slot_duration_ms - total_guard_time;
    uint32_t trailing_guard =
        std::min(kTrailingGuardMs, slot_duration_ms / 10u);
    if (total_guard_time + trailing_guard < slot_duration_ms) {
        available_tx_time -= trailing_guard;
    }
    uint32_t tx_window_ms = available_tx_time / config.num_subslots;

    if (tx_window_ms == 0) {
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "TX window would be zero");
    }

    if (estimated_toa_ms > tx_window_ms) {
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "Estimated ToA exceeds TX window per subslot");
    }

    return Result::Success();
}

bool SubslotScheduler::IsSubslottedSlotType(
    types::protocols::lora_mesh::SlotAllocation::SlotType slot_type) {
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
    return slot_type == SlotType::SYNC_BEACON_TX ||
           slot_type == SlotType::DISCOVERY_TX ||
           slot_type == SlotType::DISCOVERY_RX;
}

uint16_t SubslotScheduler::MixAddressFrame(uint16_t address, uint32_t frame) {
    uint32_t h = static_cast<uint32_t>(address) * 2654435761u + frame;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return static_cast<uint16_t>(h);
}

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
