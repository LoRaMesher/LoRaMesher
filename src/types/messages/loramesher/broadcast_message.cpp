/**
 * @file broadcast_message.cpp
 * @brief Implementation of broadcast message functionality
 */

#include "broadcast_message.hpp"

#include <array>

#include "utils/compat/span.hpp"

namespace loramesher {

BroadcastMessage::BroadcastMessage(AddressType src, uint8_t ttl,
                                   uint8_t seq_num,
                                   const std::vector<uint8_t>& payload)
    : source_(src), ttl_(ttl), seq_num_(seq_num), payload_(payload) {}

std::optional<BroadcastMessage> BroadcastMessage::Create(
    AddressType src, uint8_t ttl, uint8_t seq_num,
    std::span<const uint8_t> payload) {

    if (payload.size() > BaseMessage::kMaxPayloadSize - kBroadcastFieldsSize) {
        LOG_ERROR("Broadcast payload too large: %zu bytes (max %zu)",
                  payload.size(),
                  BaseMessage::kMaxPayloadSize - kBroadcastFieldsSize);
        return std::nullopt;
    }

    std::vector<uint8_t> payload_vec(payload.begin(), payload.end());
    return BroadcastMessage(src, ttl, seq_num, payload_vec);
}

std::optional<BroadcastMessage> BroadcastMessage::CreateFromSerialized(
    const std::vector<uint8_t>& data) {

    static const size_t kMinSize = BaseHeader::Size() + kBroadcastFieldsSize;

    if (data.size() < kMinSize) {
        LOG_ERROR("Data too small for broadcast message: %zu < %zu",
                  data.size(), kMinSize);
        return std::nullopt;
    }

    // The frame holds the payload its base header announces, no more than a
    // BaseMessage carries
    auto announced =
        BaseMessage::AnnouncedPayloadSize(data, kBroadcastFieldsSize);
    if (!announced) {
        LOG_ERROR("Invalid length for broadcast message: %zu bytes",
                  data.size());
        return std::nullopt;
    }

    utils::ByteDeserializer deserializer(data);

    // Deserialize base header
    auto base_header = BaseHeader::Deserialize(deserializer);
    if (!base_header) {
        LOG_ERROR("Failed to deserialize base header for broadcast");
        return std::nullopt;
    }

    if (base_header->GetType() != MessageType::DATA_BROADCAST) {
        LOG_ERROR("Wrong message type for broadcast: 0x%02X",
                  static_cast<unsigned>(base_header->GetType()));
        return std::nullopt;
    }

    // Read next_hop (always kBroadcastAddress, consumed but not stored)
    auto next_hop = deserializer.ReadUint16();
    if (!next_hop) {
        LOG_ERROR("Failed to read broadcast next_hop");
        return std::nullopt;
    }

    // Read TTL
    auto ttl = deserializer.ReadUint8();
    if (!ttl) {
        LOG_ERROR("Failed to read broadcast TTL");
        return std::nullopt;
    }

    // Read sequence number
    auto seq_num = deserializer.ReadUint8();
    if (!seq_num) {
        LOG_ERROR("Failed to read broadcast seq_num");
        return std::nullopt;
    }

    // The user payload follows the broadcast fields, up to the announced
    // length
    std::vector<uint8_t> payload(
        data.begin() + kMinSize,
        data.begin() + BaseHeader::Size() + *announced);

    return BroadcastMessage(base_header->GetSource(), *ttl, *seq_num, payload);
}

std::optional<BroadcastMessage::View> BroadcastMessage::Parse(
    const BaseMessage& message) {
    if (message.GetType() != MessageType::DATA_BROADCAST) {
        LOG_ERROR("Invalid message type for BroadcastMessage: %d",
                  static_cast<int>(message.GetType()));
        return std::nullopt;
    }

    auto payload = message.GetPayload();
    if (payload.size() < kBroadcastFieldsSize) {
        LOG_ERROR("Payload too small for broadcast fields: %zu < %zu",
                  payload.size(), kBroadcastFieldsSize);
        return std::nullopt;
    }

    utils::ByteDeserializer deserializer(payload);

    auto next_hop = deserializer.ReadUint16();  // consumed but not stored
    auto ttl = deserializer.ReadUint8();
    auto seq_num = deserializer.ReadUint8();

    if (!next_hop || !ttl || !seq_num) {
        LOG_ERROR("Failed to read broadcast payload fields");
        return std::nullopt;
    }

    View view;
    view.source = message.GetSource();
    view.ttl = *ttl;
    view.seq_num = *seq_num;
    view.payload = payload.subspan(kBroadcastFieldsSize);
    return view;
}

std::optional<BroadcastMessage> BroadcastMessage::CreateFromBaseMessage(
    const BaseMessage& message) {
    auto view = Parse(message);
    if (!view) {
        return std::nullopt;
    }

    std::vector<uint8_t> user_payload(view->payload.begin(),
                                      view->payload.end());

    return BroadcastMessage(view->source, view->ttl, view->seq_num,
                            user_payload);
}

std::optional<BaseMessage> BroadcastMessage::Build(
    AddressType src, uint8_t ttl, uint8_t seq_num,
    std::span<const uint8_t> payload) {
    if (payload.size() > BaseMessage::kMaxPayloadSize - kBroadcastFieldsSize) {
        LOG_ERROR("Broadcast payload too large: %zu bytes (max %zu)",
                  payload.size(),
                  BaseMessage::kMaxPayloadSize - kBroadcastFieldsSize);
        return std::nullopt;
    }
    return Assemble(src, ttl, seq_num, payload);
}

std::optional<BaseMessage> BroadcastMessage::BuildForwarded(
    const BaseMessage& received) {
    auto view = Parse(received);
    if (!view || view->ttl <= 1) {
        return std::nullopt;
    }
    return Assemble(view->source, view->ttl - 1, view->seq_num, view->payload);
}

std::optional<BroadcastMessage> BroadcastMessage::CreateForwarded(
    const BroadcastMessage& original) {

    if (original.ttl_ <= 1) {
        return std::nullopt;
    }

    return BroadcastMessage(original.source_, original.ttl_ - 1,
                            original.seq_num_, original.payload_);
}

BaseMessage BroadcastMessage::ToBaseMessage() const {
    return Assemble(source_, ttl_, seq_num_, payload_);
}

BaseMessage BroadcastMessage::Assemble(AddressType src, uint8_t ttl,
                                       uint8_t seq_num,
                                       std::span<const uint8_t> payload) {
    size_t total_payload_size = kBroadcastFieldsSize + payload.size();

    std::array<uint8_t, BaseMessage::kMaxPayloadSize> payload_buf{};
    if (total_payload_size > payload_buf.size()) {
        LOG_ERROR("Broadcast message payload too large: %zu > %zu",
                  total_payload_size, payload_buf.size());
        return BaseMessage(kBroadcastAddress, src, MessageType::DATA_BROADCAST,
                           {});
    }
    utils::ByteSerializer serializer(payload_buf.data(), payload_buf.size());

    // next_hop = broadcast address
    serializer.WriteUint16(kBroadcastAddress);
    // TTL
    serializer.WriteUint8(ttl);
    // Sequence number
    serializer.WriteUint8(seq_num);

    // User payload
    if (!payload.empty()) {
        serializer.WriteBytes(payload.data(), payload.size());
    }

    return BaseMessage(
        kBroadcastAddress, src, MessageType::DATA_BROADCAST,
        std::span<const uint8_t>(payload_buf.data(), serializer.getOffset()));
}

std::optional<std::vector<uint8_t>> BroadcastMessage::Serialize() const {
    if (GetTotalSize() > BaseMessage::kMaxSerializedSize) {
        LOG_ERROR("Broadcast message too large: %zu > %zu", GetTotalSize(),
                  BaseMessage::kMaxSerializedSize);
        return std::nullopt;
    }

    std::vector<uint8_t> serialized(GetTotalSize());
    utils::ByteSerializer serializer(serialized);

    // BaseHeader fields
    serializer.WriteUint16(kBroadcastAddress);  // dest
    serializer.WriteUint16(source_);
    serializer.WriteUint8(static_cast<uint8_t>(MessageType::DATA_BROADCAST));
    serializer.WriteUint8(
        static_cast<uint8_t>(kBroadcastFieldsSize + payload_.size()));

    // Broadcast-specific fields
    serializer.WriteUint16(kBroadcastAddress);  // next_hop
    serializer.WriteUint8(ttl_);
    serializer.WriteUint8(seq_num_);

    // User payload
    if (!payload_.empty()) {
        serializer.WriteBytes(payload_.data(), payload_.size());
    }

    return serialized;
}

}  // namespace loramesher
