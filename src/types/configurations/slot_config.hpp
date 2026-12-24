/**
 * @file slot_config.hpp
 * @brief Limits and tunable parameters of the TDMA superframe layout
 */
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

/// Largest superframe, in slots, a node can schedule. Sizes the slot table and
/// the saved schedule, so it is fixed at build time (`-DLORAMESHER_MAX_SLOTS`).
#ifndef LORAMESHER_MAX_SLOTS
#define LORAMESHER_MAX_SLOTS 512
#endif

namespace loramesher {

/// Number of slots in a superframe, or the index of one of them
using SlotCount = uint16_t;

/// Largest superframe a node can schedule
inline constexpr size_t kMaxSuperframeSlots = LORAMESHER_MAX_SLOTS;

/// Smallest superframe the Network Manager announces by default
inline constexpr SlotCount kMinSuperframeSlots = 16;

/// Largest superframe size the sync beacon can announce
inline constexpr size_t kMaxAnnouncedSlots = 65535;

static_assert(kMaxSuperframeSlots >= kMinSuperframeSlots,
              "LORAMESHER_MAX_SLOTS must hold the smallest superframe");
static_assert(kMaxSuperframeSlots <= kMaxAnnouncedSlots,
              "LORAMESHER_MAX_SLOTS exceeds what the sync beacon can announce");

/**
 * @brief Parameters that shape the superframe
 *
 * Every node derives its slot table from these values and from what the sync
 * beacon announces, so all nodes of a network must use the same values.
 */
struct SlotConfig {
    /// Data slots owned by each node
    uint8_t default_data_slots = 2;
    /// Ceiling on the data band, in slots
    uint8_t max_data_slots = 100;
    /// Ceiling on the control band: one control slot per node, the Network
    /// Manager included
    uint8_t max_network_nodes = 50;
    /// Discovery slots per hop layer of the network
    uint8_t discovery_slots_per_hop = 2;
    /// Extra slots the Network Manager adds to absorb routing churn
    uint8_t churn_margin_slots = 2;
    /// Target TX duty cycle of the Network Manager (0.01 = 1 %)
    float target_duty_cycle = 0.01f;
    /// Smallest fraction of the superframe left as sleep
    float min_sleep_fraction = 0.30f;
    /// Smallest superframe the Network Manager announces
    SlotCount min_superframe_slots = kMinSuperframeSlots;
    /// Largest superframe the Network Manager announces
    SlotCount max_superframe_slots =
        static_cast<SlotCount>(kMaxSuperframeSlots);

    /// Largest value accepted for churn_margin_slots
    static constexpr uint8_t kMaxChurnMarginSlots = 32;

    /**
     * @brief Copy of this configuration with every value inside its range
     *
     * @return SlotConfig Configuration safe to build a slot table from
     */
    SlotConfig Sanitized() const {
        SlotConfig result = *this;
        result.churn_margin_slots =
            std::min(churn_margin_slots, kMaxChurnMarginSlots);
        result.target_duty_cycle = std::clamp(target_duty_cycle, 0.001f, 1.0f);
        result.min_sleep_fraction = std::clamp(min_sleep_fraction, 0.0f, 0.9f);
        result.max_superframe_slots =
            std::clamp<SlotCount>(max_superframe_slots, 1,
                                  static_cast<SlotCount>(kMaxSuperframeSlots));
        result.min_superframe_slots = std::clamp<SlotCount>(
            min_superframe_slots, 1, result.max_superframe_slots);
        return result;
    }

    bool operator==(const SlotConfig& other) const = default;
};

}  // namespace loramesher
