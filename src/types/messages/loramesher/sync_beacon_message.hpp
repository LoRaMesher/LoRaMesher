/**
 * @file sync_beacon_message.hpp
 * @brief Definition of multi-hop synchronization beacon message for mesh networking
 */

#pragma once

#include "sync_beacon_header.hpp"
#include "types/messages/base_message.hpp"
#include "utils/byte_operations.h"
#include "utils/logger.hpp"

namespace loramesher {

/**
 * @brief Message for multi-hop network synchronization
 * 
 * Implements the IConvertibleToBaseMessage interface to provide conversion
 * to the BaseMessage format for transmission. Uses SyncBeaconHeader for
 * comprehensive synchronization and forwarding information.
 */
class SyncBeaconMessage : public IConvertibleToBaseMessage {
   public:
    /**
     * @brief Creates a new sync beacon message (Network Manager originating, optimized)
     *
     * @param dest Destination address (typically broadcast 0xFFFF)
     * @param src Source address (Network Manager)
     * @param network_id Network identifier
     * @param total_slots Number of slots in superframe
     * @param slot_duration_ms Individual slot duration
     * @param network_manager Address of the network manager
     * @param guard_time_ms Guard time to add to propagation delay
     * @param max_hops Network diameter limit
     * @param node_count Number of active nodes in network
     * @return std::optional<SyncBeaconMessage> Valid message if creation succeeded,
     *         std::nullopt otherwise
     */
    static std::optional<SyncBeaconMessage> CreateOriginal(
        AddressType dest, AddressType src, uint16_t network_id,
        uint16_t total_slots, uint16_t slot_duration_ms,
        AddressType network_manager, uint32_t guard_time_ms, uint8_t max_hops,
        uint8_t node_count = 1);

    /**
     * @brief Creates a forwarded sync beacon message (optimized)
     * 
     * @param dest Destination address (typically broadcast 0xFFFF)
     * @param src Source address (forwarding node)
     * @param network_id Network identifier
     * @param total_slots Number of slots in superframe
     * @param slot_duration_ms Individual slot duration
     * @param network_manager Address of the network manager
     * @param hop_count Hops from Network Manager
     * @param propagation_delay_ms Accumulated forwarding delay
     * @param guard_time_ms Guard time to add to propagation delay
     * @param max_hops Network diameter limit
     * @return std::optional<SyncBeaconMessage> Valid message if creation succeeded,
     *         std::nullopt otherwise
     */
    static std::optional<SyncBeaconMessage> CreateForwarded(
        AddressType dest, AddressType src, uint16_t network_id,
        uint16_t total_slots, uint16_t slot_duration_ms,
        AddressType network_manager, uint8_t hop_count,
        uint32_t propagation_delay_ms, uint32_t guard_time_ms,
        uint8_t max_hops);

    /**
     * @brief Creates a sync beacon message from serialized data
     *
     * @param data Serialized message data
     * @return std::optional<SyncBeaconMessage> Deserialized message if successful,
     *         std::nullopt otherwise
     */
    static std::optional<SyncBeaconMessage> CreateFromSerialized(
        const std::vector<uint8_t>& data);

    /**
     * @brief Creates a sync beacon message directly from a BaseMessage
     *
     * Avoids the Serialize()+deserialize round-trip of CreateFromSerialized
     * by reading the payload in-place.
     *
     * @param msg The base message to extract sync beacon data from
     * @return std::optional<SyncBeaconMessage> Deserialized message if successful,
     *         std::nullopt otherwise
     */
    static std::optional<SyncBeaconMessage> CreateFromBaseMessage(
        const BaseMessage& msg);

    // Core synchronization field getters (optimized)
    uint16_t GetNetworkId() const;
    uint16_t GetTotalSlots() const;
    uint16_t GetSlotDuration() const;
    AddressType GetNetworkManager() const;

    // Multi-hop forwarding field getters (optimized)
    uint8_t GetHopCount() const;
    uint32_t GetPropagationDelay() const;
    uint8_t GetMaxHops() const;
    uint8_t GetNodeCount() const;

    /// Superframe counter of the manager, copied by every forwarder
    uint8_t GetSuperframeCounter() const;

    /// Sets the superframe counter (the manager, once per superframe)
    void SetSuperframeCounter(uint8_t superframe_counter);

    /// Election priority of the manager (lower wins)
    uint8_t GetManagerPriority() const;

    /// Term of the manager (0: no term)
    uint8_t GetManagerTerm() const;

    /// Sets the election priority and the term of the manager
    void SetManagerRank(uint8_t manager_priority, uint8_t nm_term);

    /**
     * @brief Updates the propagation delay field
     *
     * This is used by the pre-send callback to set the accurate timing
     * just before transmission.
     *
     * @param propagation_delay_ms New propagation delay value in milliseconds
     */
    void UpdatePropagationDelay(uint32_t propagation_delay_ms);

    /**
     * @brief Selects the versioned layout and sets its two leading bytes
     *
     * @param ver_flags Wire version in bits 7 to 5, layout flags in bits 4 to 0
     * @param config_hash Hash of the shared configuration
     */
    void SetVersioned(uint8_t ver_flags, uint8_t config_hash);

    /**
     * @brief Adds the network time of the authenticated mode
     *
     * @param net_time term << 12 | superframe number
     */
    void SetNetTime(uint32_t net_time);

    // Calculated/derived field getters
    uint32_t GetSuperframeDuration() const;

    /**
     * @brief Gets the source address (current transmitter)
     * 
     * @return AddressType The source address
     */
    AddressType GetSource() const;

    /**
     * @brief Gets the destination address
     * 
     * @return AddressType The destination address
     */
    AddressType GetDestination() const;

    /**
     * @brief Gets the sync beacon header
     * 
     * @return const SyncBeaconHeader& The sync beacon header
     */
    const SyncBeaconHeader& GetHeader() const;

    /**
     * @brief Gets the total size of the serialized message
     * 
     * @return size_t Total size in bytes
     */
    size_t GetTotalSize() const;

    /**
     * @brief Creates a forwarded version of this beacon for the next hop
     * 
     * @param forwarding_node Address of the node doing the forwarding
     * @param processing_delay Processing and transmission delay to add
     * @param guard_time_ms Guard time to add to propagation delay
     * @return std::optional<SyncBeaconMessage> Forwarded beacon if successful,
     *         std::nullopt otherwise
     */
    std::optional<SyncBeaconMessage> CreateForwardedBeacon(
        AddressType forwarding_node, uint32_t processing_delay,
        uint32_t guard_time_ms) const;

    /**
     * @brief Calculates the original Network Manager timing compensating for delays
     * 
     * @param reception_time When this beacon was received
     * @return uint32_t Estimated original Network Manager transmission time
     */
    uint32_t CalculateOriginalTiming(uint32_t reception_time) const;

    /**
     * @brief Checks if this beacon is from the original Network Manager
     * 
     * @return bool True if this is the original beacon (hop count 0)
     */
    bool IsOriginalBeacon() const;

    /**
     * @brief Converts to a BaseMessage for transmission
     * 
     * @return BaseMessage The converted base message
     */
    BaseMessage ToBaseMessage() const override;

    /**
     * @brief Serializes the complete message
     * 
     * @return std::optional<std::vector<uint8_t>> Serialized message if successful,
     *         std::nullopt otherwise
     */
    std::optional<std::vector<uint8_t>> Serialize() const override;

    void Print() const;

   private:
    /**
     * @brief Private constructor
     * 
     * @param header The sync beacon header
     */
    explicit SyncBeaconMessage(const SyncBeaconHeader& header);

    SyncBeaconHeader header_;  ///< Sync beacon message header
};

}  // namespace loramesher