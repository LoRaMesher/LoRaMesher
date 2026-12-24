/**
 * @file sync_beacon_header.hpp
 * @brief Header definition for multi-hop synchronization beacon messages
 */

#pragma once

#include "types/messages/base_header.hpp"
#include "types/messages/wire_version.hpp"

namespace loramesher {

/**
 * @brief Header for SYNC_BEACON messages
 * 
 * Extends BaseHeader with multi-hop synchronization fields including timing,
 * forwarding information, and network topology data for collision-free
 * sync beacon propagation across mesh networks.
 *
 * The header serializes in one of two layouts of the same size. The
 * unversioned layout has type SYNC_BEACON. The versioned layout has type
 * SYNC_BEACON_VERSIONED and starts with a version and flags byte and a
 * configuration hash, which it pays for with a packed hops byte and a 3-byte
 * propagation delay.
 */
class SyncBeaconHeader : public BaseHeader {
   public:
    /**
     * @brief Default constructor
     */
    SyncBeaconHeader() = default;

    /**
     * @brief Constructor with core sync fields (optimized)
     * 
     * @param dest Destination address (typically broadcast 0xFFFF)
     * @param src Source address (current transmitter)
     * @param network_id Network identifier
     * @param total_slots Number of slots in complete superframe
     * @param slot_duration_ms Individual slot duration in milliseconds
     * @param network_manager Address of the network manager
     */
    SyncBeaconHeader(AddressType dest, AddressType src, uint16_t network_id,
                     uint16_t total_slots, uint16_t slot_duration_ms,
                     AddressType network_manager);

    /**
     * @brief Full constructor with all multi-hop fields (optimized)
     *
     * @param dest Destination address (typically broadcast 0xFFFF)
     * @param src Source address (current transmitter)
     * @param network_id Network identifier
     * @param total_slots Number of slots in complete superframe
     * @param slot_duration_ms Individual slot duration in milliseconds
     * @param network_manager Address of the network manager
     * @param hop_count Hops from Network Manager
     * @param propagation_delay_ms Accumulated forwarding delay
     * @param max_hops Network diameter limit
     * @param node_count Number of active nodes in network
     */
    SyncBeaconHeader(AddressType dest, AddressType src, uint16_t network_id,
                     uint16_t total_slots, uint16_t slot_duration_ms,
                     AddressType network_manager, uint8_t hop_count,
                     uint32_t propagation_delay_ms, uint8_t max_hops,
                     uint8_t node_count = 1);

    // Core synchronization field getters (optimized)
    uint16_t GetNetworkId() const { return network_id_; }

    uint16_t GetTotalSlots() const { return total_slots_; }

    uint16_t GetSlotDuration() const { return slot_duration_ms_; }

    AddressType GetNetworkManager() const { return network_manager_; }

    // Multi-hop forwarding field getters (optimized)
    uint8_t GetHopCount() const { return hop_count_; }

    uint32_t GetPropagationDelay() const { return propagation_delay_ms_; }

    uint8_t GetMaxHops() const { return max_hops_; }

    uint8_t GetNodeCount() const { return node_count_; }

    /// Whether the header serializes in the versioned layout
    bool IsVersioned() const { return versioned_; }

    /// Version and layout flags byte of the versioned layout
    uint8_t GetVerFlags() const { return ver_flags_; }

    /// Wire version of the versioned layout, 0 for the unversioned layout
    uint8_t GetWireVersion() const { return wire::GetWireVersion(ver_flags_); }

    /// Layout flags of the versioned layout
    uint8_t GetLayoutFlags() const { return wire::GetLayoutFlags(ver_flags_); }

    /// Configuration hash of the versioned layout
    uint8_t GetConfigHash() const { return config_hash_; }

    /**
     * @brief Selects the versioned layout and sets its two leading bytes
     *
     * @param ver_flags Wire version in bits 7 to 5, layout flags in bits 4 to 0
     * @param config_hash Hash of the shared configuration
     */
    void SetVersioned(uint8_t ver_flags, uint8_t config_hash);

    // Calculated/derived field getters
    uint32_t GetSuperframeDuration() const {
        return static_cast<uint32_t>(total_slots_) * slot_duration_ms_;
    }

    /**
     * @brief Sets the core synchronization information (optimized)
     * 
     * @param network_id Network identifier
     * @param total_slots Number of slots in superframe
     * @param slot_duration_ms Individual slot duration
     * @return Result Success if setting succeeded, error otherwise
     */
    Result SetSyncInfo(uint16_t network_id, uint16_t total_slots,
                       uint16_t slot_duration_ms);

    /**
     * @brief Sets the multi-hop forwarding information (optimized)
     * 
     * @param hop_count Hops from Network Manager
     * @param propagation_delay_ms Accumulated forwarding delay
     * @param max_hops Network diameter limit
     * @return Result Success if setting succeeded, error otherwise
     */
    Result SetForwardingInfo(uint8_t hop_count, uint32_t propagation_delay_ms,
                             uint8_t max_hops);

    /**
     * @brief Adds propagation delay for forwarding
     *
     * @param additional_delay_ms Delay to add (processing + transmission time)
     */
    void AddPropagationDelay(uint32_t additional_delay_ms) {
        propagation_delay_ms_ += additional_delay_ms;
    }

    /**
     * @brief Sets the propagation delay to a specific value
     *
     * This is used for updating timing just before transmission to capture
     * accurate elapsed time from superframe start.
     *
     * @param propagation_delay_ms New propagation delay value in milliseconds
     */
    void SetPropagationDelay(uint32_t propagation_delay_ms) {
        propagation_delay_ms_ = propagation_delay_ms;
    }

    /**
     * @brief Increments hop count for forwarding
     */
    void IncrementHopCount() { hop_count_++; }

    /**
     * @brief Creates a forwarded version of this beacon for the next hop
     * 
     * @param forwarding_node Address of the node doing the forwarding
     * @param processing_delay Processing and transmission delay to add
     * @param guard_time_ms Guard time to add to propagation delay
     * @return SyncBeaconHeader Beacon prepared for forwarding
     */
    SyncBeaconHeader CreateForwardedBeacon(AddressType forwarding_node,
                                           uint32_t processing_delay,
                                           uint32_t guard_time_ms) const;

    /**
     * @brief Serializes the header to a byte serializer
     * 
     * @param serializer Serializer to write the header to
     * @return Result Success if serialization succeeded, error otherwise
     */
    Result Serialize(utils::ByteSerializer& serializer) const override;

    /**
     * @brief Deserializes a sync beacon header from a byte deserializer
     * 
     * @param deserializer Deserializer containing the header data
     * @return std::optional<SyncBeaconHeader> Deserialized header if successful,
     *         std::nullopt otherwise
     */
    static std::optional<SyncBeaconHeader> Deserialize(
        utils::ByteDeserializer& deserializer);

    /**
     * @brief Calculates the size of the sync beacon specific header extension
     * 
     * @return size_t Size of the sync beacon header fields in bytes
     */
    static constexpr size_t SyncBeaconFieldsSize() {
        return sizeof(uint16_t) +     // network_id
               sizeof(uint16_t) +     // total_slots
               sizeof(uint16_t) +     // slot_duration_ms
               sizeof(AddressType) +  // network_manager
               sizeof(uint8_t) +      // hop_count
               sizeof(uint32_t) +     // propagation_delay_ms
               sizeof(uint8_t) +      // max_hops
               sizeof(uint8_t);       // node_count
    }

    /// Byte offset of propagation_delay_ms within the serialized payload
    static constexpr size_t kPropagationDelayPayloadOffset =
        sizeof(uint16_t) +     // network_id
        sizeof(uint16_t) +     // total_slots
        sizeof(uint16_t) +     // slot_duration_ms
        sizeof(AddressType) +  // network_manager
        sizeof(uint8_t);       // hop_count
    // = 9

    static_assert(kPropagationDelayPayloadOffset == 9,
                  "Offset must match serialization order in Serialize()");

    /// Byte offset of propagation_delay_ms within the payload of the
    /// versioned layout
    static constexpr size_t kVersionedPropagationDelayPayloadOffset =
        sizeof(uint8_t) +      // ver_flags
        sizeof(uint8_t) +      // config_hash
        sizeof(uint16_t) +     // network_id
        sizeof(uint16_t) +     // total_slots
        sizeof(uint16_t) +     // slot_duration_ms
        sizeof(AddressType) +  // network_manager
        sizeof(uint8_t);       // hops

    /// Size of propagation_delay_ms in the versioned layout, in bytes
    static constexpr size_t kVersionedPropagationDelaySize = 3;

    static_assert(kVersionedPropagationDelayPayloadOffset == 11,
                  "Offset must match serialization order in Serialize()");

    /**
     * @brief Reads the sync beacon fields of a payload
     *
     * @param base Base header the payload belongs to. Its type selects the
     *        layout.
     * @param deserializer Deserializer positioned at the first payload byte
     * @return std::optional<SyncBeaconHeader> Header if the type is a sync
     *         beacon type and every field could be read
     */
    static std::optional<SyncBeaconHeader> DeserializeFields(
        const BaseHeader& base, utils::ByteDeserializer& deserializer);

    /**
     * @brief Gets the total size of this header type
     * 
     * @return size_t Size of the header in bytes (base + sync beacon fields)
     */
    size_t GetSize() const override {
        return BaseHeader::Size() + SyncBeaconFieldsSize();
    }

   private:
    // Core synchronization fields
    uint16_t network_id_ = 0;    ///< Network identifier
    uint16_t total_slots_ = 10;  ///< Number of slots in superframe
    uint16_t slot_duration_ms_ =
        1000;  ///< Individual slot duration (optimized from uint32_t)
    AddressType network_manager_ = 0;  ///< Address of the network manager

    // Multi-hop forwarding fields
    uint8_t hop_count_ = 0;              ///< Hops from Network Manager
    uint32_t propagation_delay_ms_ = 0;  ///< Accumulated forwarding delay
    uint8_t max_hops_ = 5;               ///< Network diameter limit

    // Network topology field
    uint8_t node_count_ =
        1;  ///< Active nodes in network (authoritative from NM)

    // Fields of the versioned layout
    bool versioned_ = false;   ///< Serialize in the versioned layout
    uint8_t ver_flags_ = 0;    ///< Wire version and layout flags
    uint8_t config_hash_ = 0;  ///< Hash of the shared configuration
};

}  // namespace loramesher