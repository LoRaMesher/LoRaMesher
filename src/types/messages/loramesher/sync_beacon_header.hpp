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
 * The payload starts with a version and flags byte and a hash of the shared
 * slot configuration. The hop count and the hop limit share one byte and the
 * propagation delay has 3 bytes.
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

    /// Superframe counter of the manager, copied by every forwarder
    uint8_t GetSuperframeCounter() const { return superframe_counter_; }

    /// Sets the superframe counter (the manager, once per superframe)
    void SetSuperframeCounter(uint8_t superframe_counter) {
        superframe_counter_ = superframe_counter;
    }

    /// Election priority of the manager (lower wins), copied by forwarders
    uint8_t GetManagerPriority() const { return manager_priority_; }

    /// Term of the manager, copied by forwarders. 0: no term
    uint8_t GetManagerTerm() const { return nm_term_; }

    /// Sets the election priority and the term of the manager
    void SetManagerRank(uint8_t manager_priority, uint8_t nm_term) {
        manager_priority_ = manager_priority;
        nm_term_ = nm_term;
    }

    /// Version and layout flags byte
    uint8_t GetVerFlags() const { return ver_flags_; }

    /// Wire version
    uint8_t GetWireVersion() const { return wire::GetWireVersion(ver_flags_); }

    /// Layout flags
    uint8_t GetLayoutFlags() const { return wire::GetLayoutFlags(ver_flags_); }

    /// Hash of the shared slot configuration
    uint8_t GetConfigHash() const { return config_hash_; }

    /**
     * @brief Sets the two leading bytes of the payload
     *
     * A header that was not given them carries this firmware's wire version,
     * no layout flag and the hash value that is not checked.
     *
     * @param ver_flags Wire version in bits 7 to 5, layout flags in bits 4 to 0
     * @param config_hash Hash of the shared configuration
     */
    void SetVersioned(uint8_t ver_flags, uint8_t config_hash);

    /**
     * @brief Whether the beacon carries a network time (authenticated mode)
     */
    bool HasNetTime() const { return has_net_time_; }

    /**
     * @brief Network time carried by the beacon, 0 without one
     */
    uint32_t GetNetTime() const { return net_time_; }

    /**
     * @brief Adds the network time of the authenticated mode to a versioned
     * beacon
     *
     * Sets the PROTECTED layout flag. The 4 bytes follow the node count.
     *
     * @param net_time term << 12 | superframe number
     */
    void SetNetTime(uint32_t net_time);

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
               sizeof(uint8_t) +      // node_count
               sizeof(uint8_t) +      // superframe_counter
               sizeof(uint8_t) +      // manager_priority
               sizeof(uint8_t);       // nm_term
    }

    /// Byte offset of propagation_delay_ms within the serialized payload
    static constexpr size_t kPropagationDelayPayloadOffset =
        sizeof(uint8_t) +      // ver_flags
        sizeof(uint8_t) +      // config_hash
        sizeof(uint16_t) +     // network_id
        sizeof(uint16_t) +     // total_slots
        sizeof(uint16_t) +     // slot_duration_ms
        sizeof(AddressType) +  // network_manager
        sizeof(uint8_t);       // hops

    /// Size of propagation_delay_ms on the wire, in bytes
    static constexpr size_t kPropagationDelaySize = 3;

    static_assert(kPropagationDelayPayloadOffset == 11,
                  "Offset must match serialization order in Serialize()");

    /**
     * @brief Reads the sync beacon fields of a payload
     *
     * @param base Base header the payload belongs to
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
        return BaseHeader::Size() + SyncBeaconFieldsSize() +
               (has_net_time_ ? wire::kBeaconNetTimeSize : 0);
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

    /// Superframe counter of the manager
    uint8_t superframe_counter_ = 0;
    /// Election priority of the manager (lower wins)
    uint8_t manager_priority_ = 0xFF;
    /// Term of the manager (0: no term)
    uint8_t nm_term_ = 0;

    /// Wire version and layout flags
    uint8_t ver_flags_ = wire::MakeVerFlags(wire::kWireVersion, 0);
    /// Hash of the shared configuration
    uint8_t config_hash_ = wire::kConfigHashUnchecked;
    bool has_net_time_ = false;  ///< Serialize the network time
    uint32_t net_time_ = 0;      ///< Network time, authenticated mode only
};

}  // namespace loramesher