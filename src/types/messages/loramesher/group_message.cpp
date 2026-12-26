/**
 * @file group_message.cpp
 * @brief Implementation of group message functionality
 */

#include "group_message.hpp"

#include <array>

#include "utils/compat/span.hpp"

namespace loramesher {

GroupMessage::GroupMessage(AddressType group, AddressType src, uint8_t ttl,
                           uint8_t flags, uint8_t seq_num,
                           const std::vector<uint8_t>& payload)
    : group_(group),
      source_(src),
      ttl_(ttl),
      flags_(flags),
      seq_num_(seq_num),
      payload_(payload) {}

std::optional<GroupMessage> GroupMessage::Create(
    AddressType group, AddressType src, uint8_t ttl, uint8_t flags,
    uint8_t seq_num, std::span<const uint8_t> payload) {

    if (!IsGroupAddress(group)) {
        LOG_ERROR("Group message destination 0x%04X is not a group address",
                  group);
        return std::nullopt;
    }

    if (payload.size() > BaseMessage::kMaxPayloadSize - kGroupFieldsSize) {
        LOG_ERROR("Group payload too large: %zu bytes (max %zu)",
                  payload.size(),
                  BaseMessage::kMaxPayloadSize - kGroupFieldsSize);
        return std::nullopt;
    }

    std::vector<uint8_t> payload_vec(payload.begin(), payload.end());
    return GroupMessage(group, src, ttl, flags, seq_num, payload_vec);
}

std::optional<GroupMessage::View> GroupMessage::Parse(
    const BaseMessage& message) {
    if (message.GetType() != MessageType::DATA_GROUP) {
        LOG_ERROR("Invalid message type for GroupMessage: %d",
                  static_cast<int>(message.GetType()));
        return std::nullopt;
    }

    if (!IsGroupAddress(message.GetDestination())) {
        LOG_ERROR("Group message destination 0x%04X is not a group address",
                  message.GetDestination());
        return std::nullopt;
    }

    auto payload = message.GetPayload();
    if (payload.size() < kGroupFieldsSize) {
        LOG_ERROR("Payload too small for group fields: %zu < %zu",
                  payload.size(), kGroupFieldsSize);
        return std::nullopt;
    }

    utils::ByteDeserializer deserializer(payload);

    auto next_hop = deserializer.ReadUint16();  // consumed but not stored
    auto ttl = deserializer.ReadUint8();
    auto flags = deserializer.ReadUint8();
    auto seq_num = deserializer.ReadUint8();

    if (!next_hop || !ttl || !flags || !seq_num) {
        LOG_ERROR("Failed to read group payload fields");
        return std::nullopt;
    }

    View view;
    view.group = message.GetDestination();
    view.source = message.GetSource();
    view.ttl = *ttl;
    view.flags = *flags;
    view.seq_num = *seq_num;
    view.payload = payload.subspan(kGroupFieldsSize);
    return view;
}

std::optional<GroupMessage> GroupMessage::CreateFromBaseMessage(
    const BaseMessage& message) {
    auto view = Parse(message);
    if (!view) {
        return std::nullopt;
    }

    std::vector<uint8_t> user_payload(view->payload.begin(),
                                      view->payload.end());

    return GroupMessage(view->group, view->source, view->ttl, view->flags,
                        view->seq_num, user_payload);
}

std::optional<BaseMessage> GroupMessage::Build(
    AddressType group, AddressType src, uint8_t ttl, uint8_t flags,
    uint8_t seq_num, std::span<const uint8_t> payload) {
    if (!IsGroupAddress(group)) {
        LOG_ERROR("Group message destination 0x%04X is not a group address",
                  group);
        return std::nullopt;
    }

    if (payload.size() > BaseMessage::kMaxPayloadSize - kGroupFieldsSize) {
        LOG_ERROR("Group payload too large: %zu bytes (max %zu)",
                  payload.size(),
                  BaseMessage::kMaxPayloadSize - kGroupFieldsSize);
        return std::nullopt;
    }
    return Assemble(group, src, ttl, flags, seq_num, payload);
}

std::optional<BaseMessage> GroupMessage::BuildForwarded(
    const BaseMessage& received) {
    auto view = Parse(received);
    if (!view || view->ttl <= 1) {
        return std::nullopt;
    }
    return Assemble(view->group, view->source, view->ttl - 1, view->flags,
                    view->seq_num, view->payload);
}

std::optional<GroupMessage> GroupMessage::CreateForwarded(
    const GroupMessage& original) {

    if (original.ttl_ <= 1) {
        return std::nullopt;
    }

    return GroupMessage(original.group_, original.source_, original.ttl_ - 1,
                        original.flags_, original.seq_num_, original.payload_);
}

BaseMessage GroupMessage::ToBaseMessage() const {
    return Assemble(group_, source_, ttl_, flags_, seq_num_, payload_);
}

BaseMessage GroupMessage::Assemble(AddressType group, AddressType src,
                                   uint8_t ttl, uint8_t flags, uint8_t seq_num,
                                   std::span<const uint8_t> payload) {
    size_t total_payload_size = kGroupFieldsSize + payload.size();

    std::array<uint8_t, BaseMessage::kMaxPayloadSize> payload_buf{};
    if (total_payload_size > payload_buf.size()) {
        LOG_ERROR("Group message payload too large: %zu > %zu",
                  total_payload_size, payload_buf.size());
        return BaseMessage(group, src, MessageType::DATA_GROUP, {});
    }
    utils::ByteSerializer serializer(payload_buf.data(), payload_buf.size());

    serializer.WriteUint16(kBroadcastAddress);  // next_hop
    serializer.WriteUint8(ttl);
    serializer.WriteUint8(flags);
    serializer.WriteUint8(seq_num);

    if (!payload.empty()) {
        serializer.WriteBytes(payload.data(), payload.size());
    }

    return BaseMessage(
        group, src, MessageType::DATA_GROUP,
        std::span<const uint8_t>(payload_buf.data(), serializer.getOffset()));
}

std::optional<std::vector<uint8_t>> GroupMessage::Serialize() const {
    if (GetTotalSize() > BaseMessage::kMaxSerializedSize) {
        LOG_ERROR("Group message too large: %zu > %zu", GetTotalSize(),
                  BaseMessage::kMaxSerializedSize);
        return std::nullopt;
    }

    std::vector<uint8_t> serialized(GetTotalSize());
    utils::ByteSerializer serializer(serialized);

    // BaseHeader fields
    serializer.WriteUint16(group_);  // dest
    serializer.WriteUint16(source_);
    serializer.WriteUint8(static_cast<uint8_t>(MessageType::DATA_GROUP));
    serializer.WriteUint8(
        static_cast<uint8_t>(kGroupFieldsSize + payload_.size()));

    // Group-specific fields
    serializer.WriteUint16(kBroadcastAddress);  // next_hop
    serializer.WriteUint8(ttl_);
    serializer.WriteUint8(flags_);
    serializer.WriteUint8(seq_num_);

    // User payload
    if (!payload_.empty()) {
        serializer.WriteBytes(payload_.data(), payload_.size());
    }

    return serialized;
}

}  // namespace loramesher
