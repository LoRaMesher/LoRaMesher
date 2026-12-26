/**
 * @file routing_table_header.hpp
 * @brief Header definition for routing table messages
 */

#pragma once

#include "types/messages/base_header.hpp"

namespace loramesher {

/**
  * @brief Header for routing table messages
  * 
  * Extends BaseHeader with routing table specific fields: network ID,
  * table version, and entry count.
  */
class RoutingTableHeader : public BaseHeader {
   public:
    /**
      * @brief Default constructor
      */
    RoutingTableHeader() = default;

    /**
      * @brief Constructor with all fields
      *
      * @param dest Destination address
      * @param src Source address
      * @param network_manager_addr Network identifier
      * @param table_version Plus one in every routing frame the node builds.
      *        Other nodes pass it on as the sequence of their route to it
      * @param entry_count Number of full routing entries in the message
      * @param source_capabilities Source node capabilities bitmap
      * @param source_allocated_data_slots Source node's allocated data slots
      * @param source_control_slot_index Source node's own control slot index
      *        (0xFF = unassigned)
      * @param refresh_count Number of refresh entries after the full ones.
      *        Not a field: it follows from the payload size
      */
    RoutingTableHeader(AddressType dest, AddressType src,
                       AddressType network_manager_addr, uint8_t table_version,
                       uint8_t entry_count, uint8_t source_capabilities = 0,
                       uint8_t source_allocated_data_slots = 0,
                       uint8_t source_control_slot_index = 0xFF,
                       uint8_t refresh_count = 0);

    /**
     * @brief Get the network manager address
     * 
     * @return AddressType The network manager address
     */
    AddressType GetNetworkManager() const { return network_manager_addr_; }

    /**
      * @brief Gets the table version
      * 
      * @return uint8_t The table version
      */
    uint8_t GetTableVersion() const { return table_version_; }

    /**
      * @brief Gets the entry count
      *
      * @return uint8_t Number of routing table entries
      */
    uint8_t GetEntryCount() const { return entry_count_; }

    /**
     * @brief Gets the source node capabilities
     *
     * @return uint8_t Capabilities bitmap of the source node
     */
    uint8_t GetSourceCapabilities() const { return source_capabilities_; }

    /**
     * @brief Gets the source node's allocated data slots
     *
     * @return uint8_t Number of allocated data slots for the source node
     */
    uint8_t GetSourceAllocatedDataSlots() const {
        return source_allocated_data_slots_;
    }

    /**
     * @brief Gets the source node's own control slot index
     *
     * @return uint8_t Control slot index of the source (0xFF = unassigned)
     */
    uint8_t GetSourceControlSlotIndex() const {
        return source_control_slot_index_;
    }

    /**
      * @brief Sets the routing table specific information
      * 
      * @param network_manager_addr Network manager address
      * @param table_version Version of the routing table
      * @param entry_count Number of routing entries
      * @return Result Success if setting succeeded, error code otherwise
      */
    Result SetRoutingTableInfo(AddressType network_manager_addr,
                               uint8_t table_version, uint8_t entry_count);

    /**
      * @brief Serializes the header to a byte serializer
      * 
      * Extends the base header serialization with routing table specific fields.
      * 
      * @param serializer Serializer to write the header to
      * @return Result Success if serialization succeeded, error code otherwise
      */
    Result Serialize(utils::ByteSerializer& serializer) const override;

    /**
      * @brief Deserializes a routing table header from a byte deserializer
      * 
      * @param deserializer Deserializer containing the header data
      * @return std::optional<RoutingTableHeader> Deserialized header if successful,
      *         std::nullopt otherwise
      */
    static std::optional<RoutingTableHeader> Deserialize(
        utils::ByteDeserializer& deserializer);

    /**
      * @brief Calculates the size of the routing table specific header extension
      *
      * @return size_t Size of the routing table header fields in bytes
      */
    static constexpr size_t RoutingTableFieldsSize() {
        return sizeof(AddressType) +  // Network manager address
               sizeof(uint8_t) +      // Table version
               sizeof(uint8_t) +      // Entry count
               sizeof(uint8_t) +      // Source capabilities
               sizeof(uint8_t) +      // Source allocated data slots
               sizeof(uint8_t);       // Source control slot index
    }

    /**
      * @brief Gets the total size of this header type
      * 
      * @return size_t Size of the header in bytes (base + routing table specific fields)
      */
    size_t GetSize() const override {
        return BaseHeader::Size() + RoutingTableFieldsSize();
    }

   private:
    AddressType network_manager_addr_ = 0;  ///< Network manager address
    uint8_t table_version_ = 0;             ///< Version of the routing table
    uint8_t entry_count_ = 0;               ///< Number of routing entries
    uint8_t source_capabilities_ = 0;       ///< Source node capabilities
    uint8_t source_allocated_data_slots_ =
        0;  ///< Source node's allocated data slots
    uint8_t source_control_slot_index_ =
        0xFF;  ///< Source node's own control slot index
};

}  // namespace loramesher