/**
 * @file slot_config.hpp
 * @brief Limits and tunable parameters of the TDMA superframe layout
 */
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "types/messages/wire_version.hpp"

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

/// Order in which the data band hands its slots to the control indices
enum class DataBandOrder : uint8_t {
    /// The slots of a control index are consecutive, indices ascending
    ASCENDING = 0,
    /// The first slots of each index run in ascending index order and the
    /// remaining ones in descending order, alternating block by block
    INTERLEAVED = 1,
};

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
    /// Order of the data band
    DataBandOrder data_band_order = DataBandOrder::ASCENDING;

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

    /**
     * @brief Hash of the parameters every node of a network must share
     *
     * CRC-8 over default_data_slots, max_data_slots, max_network_nodes,
     * discovery_slots_per_hop and min_superframe_slots (little-endian), in
     * that order. The versioned sync beacon carries it so that a node with
     * another configuration does not join. The value that means "not checked"
     * is never returned.
     *
     * @return uint8_t Hash between 1 and 255
     */
    constexpr uint8_t ConfigHash() const {
        const uint8_t bytes[] = {
            default_data_slots,
            max_data_slots,
            max_network_nodes,
            discovery_slots_per_hop,
            static_cast<uint8_t>(min_superframe_slots & 0xFF),
            static_cast<uint8_t>(min_superframe_slots >> 8),
        };
        const uint8_t crc = wire::Crc8(bytes);
        return crc == wire::kConfigHashUnchecked ? uint8_t{0xFF} : crc;
    }

    /**
     * @brief Compares every member
     *
     * Written out member by member so that compilers without defaulted
     * comparison operators build it. A new member must be added here.
     */
    bool operator==(const SlotConfig& other) const {
        return default_data_slots == other.default_data_slots &&
               max_data_slots == other.max_data_slots &&
               max_network_nodes == other.max_network_nodes &&
               discovery_slots_per_hop == other.discovery_slots_per_hop &&
               churn_margin_slots == other.churn_margin_slots &&
               target_duty_cycle == other.target_duty_cycle &&
               min_sleep_fraction == other.min_sleep_fraction &&
               min_superframe_slots == other.min_superframe_slots &&
               max_superframe_slots == other.max_superframe_slots &&
               data_band_order == other.data_band_order;
    }
};

/**
 * @brief Control index that owns a slot of the data band
 *
 * The owner depends only on values every node of the network shares, so all
 * nodes derive the same owner for each slot.
 *
 * ASCENDING gives slot k to index k / default_data_slots. INTERLEAVED splits
 * the band in blocks of default_data_slots slots: in block b the first
 * default_data_slots - default_data_slots / 2 slots belong to index b and the
 * remaining ones to index control_slots - 1 - b. With one data slot per node
 * both orders are the same.
 *
 * @param config Layout parameters of the superframe
 * @param control_slots Size of the control band (one index per node)
 * @param data_slot Position of the slot inside the data band
 * @return Control index of the owner; 0 when a node owns no data slot
 */
constexpr uint8_t DataSlotControlIndex(const SlotConfig& config,
                                       uint8_t control_slots,
                                       SlotCount data_slot) {
    const uint16_t per_node = config.default_data_slots;
    if (per_node == 0) {
        return 0;
    }
    const uint16_t block = data_slot / per_node;
    if (config.data_band_order == DataBandOrder::INTERLEAVED) {
        const uint16_t ascending = per_node - per_node / 2;
        if (data_slot % per_node >= ascending && block < control_slots) {
            return static_cast<uint8_t>(control_slots - 1 - block);
        }
    }
    return static_cast<uint8_t>(block);
}

}  // namespace loramesher
