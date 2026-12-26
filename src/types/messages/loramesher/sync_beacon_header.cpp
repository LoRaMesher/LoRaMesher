/**
 * @file sync_beacon_header.cpp
 * @brief Implementation of multi-hop synchronization beacon header functionality
 */

#include "sync_beacon_header.hpp"

#include <algorithm>

#include "utils/logger.hpp"

namespace loramesher {

SyncBeaconHeader::SyncBeaconHeader(AddressType dest, AddressType src,
                                   uint16_t network_id, uint16_t total_slots,
                                   uint16_t slot_duration_ms,
                                   AddressType network_manager)
    : BaseHeader(dest, src, MessageType::SYNC_BEACON,
                 SyncBeaconHeader::SyncBeaconFieldsSize()),
      network_id_(network_id),
      total_slots_(total_slots),
      slot_duration_ms_(slot_duration_ms),
      network_manager_(network_manager),
      hop_count_(1),             // Original transmission has hop count 1
      propagation_delay_ms_(0),  // No delay for original transmission
      max_hops_(5) {}            // Default network diameter

SyncBeaconHeader::SyncBeaconHeader(AddressType dest, AddressType src,
                                   uint16_t network_id, uint16_t total_slots,
                                   uint16_t slot_duration_ms,
                                   AddressType network_manager,
                                   uint8_t hop_count,
                                   uint32_t propagation_delay_ms,
                                   uint8_t max_hops, uint8_t node_count)
    : BaseHeader(dest, src, MessageType::SYNC_BEACON,
                 SyncBeaconHeader::SyncBeaconFieldsSize()),
      network_id_(network_id),
      total_slots_(total_slots),
      slot_duration_ms_(slot_duration_ms),
      network_manager_(network_manager),
      hop_count_(hop_count),
      propagation_delay_ms_(propagation_delay_ms),
      max_hops_(max_hops),
      node_count_(node_count) {}

Result SyncBeaconHeader::SetSyncInfo(uint16_t network_id, uint16_t total_slots,
                                     uint16_t slot_duration_ms) {
    // Validate parameters
    if (total_slots == 0) {
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "Total slots must be greater than 0");
    }

    if (slot_duration_ms == 0) {
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "Slot duration must be greater than 0");
    }

    network_id_ = network_id;
    total_slots_ = total_slots;
    slot_duration_ms_ = slot_duration_ms;

    return Result::Success();
}

Result SyncBeaconHeader::SetForwardingInfo(uint8_t hop_count,
                                           uint32_t propagation_delay_ms,
                                           uint8_t max_hops) {
    // Validate hop count
    if (hop_count > max_hops) {
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "Hop count cannot exceed max hops");
    }

    hop_count_ = hop_count;
    propagation_delay_ms_ = propagation_delay_ms;
    max_hops_ = max_hops;

    return Result::Success();
}

void SyncBeaconHeader::SetVersioned(uint8_t ver_flags, uint8_t config_hash) {
    ver_flags_ = ver_flags;
    config_hash_ = config_hash;
}

void SyncBeaconHeader::SetNetTime(uint32_t net_time) {
    has_net_time_ = true;
    net_time_ = net_time;
    ver_flags_ =
        static_cast<uint8_t>(ver_flags_ | wire::kAuthenticatedLayoutFlags);
    BaseHeader::SetHeader(GetDestination(), GetSource(),
                          MessageType::SYNC_BEACON,
                          static_cast<uint8_t>(SyncBeaconFieldsSize() +
                                               wire::kBeaconNetTimeSize));
}

SyncBeaconHeader SyncBeaconHeader::CreateForwardedBeacon(
    AddressType forwarding_node, uint32_t processing_delay,
    uint32_t  //guard_time_ms
) const {
    // Create a new header with optimized fields and forwarding node as source
    SyncBeaconHeader forwarded(
        GetDestination(), forwarding_node, network_id_, total_slots_,
        slot_duration_ms_, network_manager_, hop_count_ + 1,
        propagation_delay_ms_ + processing_delay, max_hops_, node_count_);

    // A forwarder repeats the version, the flags and the hash unchanged
    forwarded.SetVersioned(ver_flags_, config_hash_);
    forwarded.SetSuperframeCounter(superframe_counter_);
    forwarded.SetManagerRank(manager_priority_, nm_term_);
    if (has_net_time_) {
        forwarded.SetNetTime(net_time_);
    }

    return forwarded;
}

Result SyncBeaconHeader::Serialize(utils::ByteSerializer& serializer) const {
    // First serialize the base header fields
    Result result = BaseHeader::Serialize(serializer);
    if (!result.IsSuccess()) {
        return result;
    }

    serializer.WriteUint8(ver_flags_);
    serializer.WriteUint8(config_hash_);
    serializer.WriteUint16(network_id_);
    serializer.WriteUint16(total_slots_);
    serializer.WriteUint16(slot_duration_ms_);
    serializer.WriteUint16(network_manager_);
    // hop_count in the high nibble, max_hops in the low nibble
    const uint8_t hop_count =
        std::min<uint8_t>(hop_count_, wire::kMaxPackedHops);
    const uint8_t max_hops = std::min<uint8_t>(max_hops_, wire::kMaxPackedHops);
    serializer.WriteUint8(static_cast<uint8_t>((hop_count << 4) | max_hops));
    // 24-bit little-endian delay
    const uint32_t delay =
        std::min(propagation_delay_ms_, wire::kMaxPropagationDelayMs);
    serializer.WriteUint8(static_cast<uint8_t>(delay & 0xFF));
    serializer.WriteUint8(static_cast<uint8_t>((delay >> 8) & 0xFF));
    serializer.WriteUint8(static_cast<uint8_t>((delay >> 16) & 0xFF));
    serializer.WriteUint8(node_count_);
    serializer.WriteUint8(superframe_counter_);
    serializer.WriteUint8(manager_priority_);
    serializer.WriteUint8(nm_term_);
    if (has_net_time_) {
        serializer.WriteUint32(net_time_);
    }
    return Result::Success();
}

std::optional<SyncBeaconHeader> SyncBeaconHeader::Deserialize(
    utils::ByteDeserializer& deserializer) {

    // First deserialize the base header
    auto base_header = BaseHeader::Deserialize(deserializer);
    if (!base_header) {
        LOG_ERROR("Failed to deserialize base header");
        return std::nullopt;
    }

    // Verify this is a sync beacon message
    if (base_header->GetType() != MessageType::SYNC_BEACON) {
        LOG_ERROR("Wrong message type for sync beacon header: %d",
                  static_cast<int>(base_header->GetType()));
        return std::nullopt;
    }

    return DeserializeFields(*base_header, deserializer);
}

std::optional<SyncBeaconHeader> SyncBeaconHeader::DeserializeFields(
    const BaseHeader& base, utils::ByteDeserializer& deserializer) {
    if (base.GetType() != MessageType::SYNC_BEACON) {
        return std::nullopt;
    }
    auto ver_flags = deserializer.ReadUint8();
    auto config_hash = deserializer.ReadUint8();
    auto network_id = deserializer.ReadUint16();
    auto total_slots = deserializer.ReadUint16();
    auto slot_duration_ms = deserializer.ReadUint16();
    auto network_manager = deserializer.ReadUint16();
    auto hops = deserializer.ReadUint8();
    auto delay_low = deserializer.ReadUint8();
    auto delay_mid = deserializer.ReadUint8();
    auto delay_high = deserializer.ReadUint8();
    auto node_count = deserializer.ReadUint8();
    auto superframe_counter = deserializer.ReadUint8();
    auto manager_priority = deserializer.ReadUint8();
    auto nm_term = deserializer.ReadUint8();

    if (!ver_flags || !config_hash || !network_id || !total_slots ||
        !slot_duration_ms || !network_manager || !hops || !delay_low ||
        !delay_mid || !delay_high || !node_count || !superframe_counter ||
        !manager_priority || !nm_term) {
        LOG_ERROR("Failed to deserialize sync beacon fields");
        return std::nullopt;
    }

    const uint32_t delay = static_cast<uint32_t>(*delay_low) |
                           (static_cast<uint32_t>(*delay_mid) << 8) |
                           (static_cast<uint32_t>(*delay_high) << 16);
    SyncBeaconHeader header(
        base.GetDestination(), base.GetSource(), *network_id, *total_slots,
        *slot_duration_ms, *network_manager, static_cast<uint8_t>(*hops >> 4),
        delay, static_cast<uint8_t>(*hops & 0x0F), *node_count);
    header.SetVersioned(*ver_flags, *config_hash);
    header.SetSuperframeCounter(*superframe_counter);
    header.SetManagerRank(*manager_priority, *nm_term);
    // The network time follows when the flag announces it and the bytes
    // are there
    if ((wire::GetLayoutFlags(*ver_flags) & wire::kLayoutFlagProtected) != 0 &&
        deserializer.getBytesLeft() >= wire::kBeaconNetTimeSize) {
        auto net_time = deserializer.ReadUint32();
        if (!net_time) {
            LOG_ERROR("Failed to deserialize the network time");
            return std::nullopt;
        }
        header.SetNetTime(*net_time);
    }
    return header;
}

}  // namespace loramesher
