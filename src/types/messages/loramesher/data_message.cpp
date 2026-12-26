/**
 * @file data_message.cpp
 * @brief Implementation of data message functionality
 */

#include "data_message.hpp"

#include <array>

#include "utils/compat/span.hpp"

namespace loramesher {

DataMessage::DataMessage(const DataHeader& header,
                         const std::vector<uint8_t>& payload)
    : header_(header), payload_(payload) {}

std::optional<DataMessage> DataMessage::Create(
    AddressType dest, AddressType src, AddressType next_hop,
    const std::vector<uint8_t>& payload, uint8_t ttl, uint8_t seq_num,
    MessageType type) {

    if (!DataHeader::IsDataHeaderType(type)) {
        LOG_ERROR("Invalid data-family message type: %d",
                  static_cast<int>(type));
        return std::nullopt;
    }

    // Validate payload size
    if (payload.size() >
        BaseMessage::kMaxPayloadSize - DataHeader::DataFieldsSize()) {
        LOG_ERROR("Payload too large: %zu bytes (max %zu)", payload.size(),
                  BaseMessage::kMaxPayloadSize - DataHeader::DataFieldsSize());
        return std::nullopt;
    }

    // Create the header with the data information
    DataHeader header(dest, src, next_hop, payload.size(), ttl, seq_num, type);

    return DataMessage(header, payload);
}

MessageType DataMessage::GetType() const {
    return header_.GetType();
}

std::optional<DataMessage> DataMessage::CreateForwarded(
    const DataMessage& original, AddressType new_next_hop) {

    if (original.GetTTL() <= 1) {
        return std::nullopt;
    }

    return DataMessage::Create(original.GetDestination(), original.GetSource(),
                               new_next_hop, original.GetPayload(),
                               original.GetTTL() - 1, original.GetSeqNum(),
                               original.GetType());
}

std::optional<DataMessage> DataMessage::CreateFromSerialized(
    const std::vector<uint8_t>& data) {

    static const size_t kMinHeaderSize =
        DataHeader::DataFieldsSize() + BaseHeader::Size();

    // Check minimum size requirements for header
    if (data.size() < kMinHeaderSize) {
        LOG_ERROR("Data too small for data message: %zu < %zu", data.size(),
                  kMinHeaderSize);
        return std::nullopt;
    }

    // The frame holds the payload its base header announces, no more than a
    // BaseMessage carries
    auto announced =
        BaseMessage::AnnouncedPayloadSize(data, DataHeader::DataFieldsSize());
    if (!announced) {
        LOG_ERROR("Invalid length for data message: %zu bytes", data.size());
        return std::nullopt;
    }

    utils::ByteDeserializer deserializer(data);

    // Deserialize the header
    auto header = DataHeader::Deserialize(deserializer);
    if (!header) {
        LOG_ERROR("Failed to deserialize data header");
        return std::nullopt;
    }

    // The user payload follows the data fields, up to the announced length
    std::vector<uint8_t> payload(
        data.begin() + kMinHeaderSize,
        data.begin() + BaseHeader::Size() + *announced);

    return DataMessage(*header, payload);
}

std::optional<DataMessage::View> DataMessage::Parse(
    const BaseMessage& message) {
    if (!DataHeader::IsDataHeaderType(message.GetType())) {
        LOG_ERROR("Invalid message type for DataMessage: %d",
                  static_cast<int>(message.GetType()));
        return std::nullopt;
    }

    auto payload = message.GetPayload();
    if (payload.size() < DataHeader::DataFieldsSize()) {
        LOG_ERROR("Payload too small for data fields: %zu < %zu",
                  payload.size(), DataHeader::DataFieldsSize());
        return std::nullopt;
    }

    utils::ByteDeserializer deserializer(payload);

    auto next_hop = deserializer.ReadUint16();
    auto ttl = deserializer.ReadUint8();
    auto seq_num = deserializer.ReadUint8();

    if (!next_hop || !ttl || !seq_num) {
        LOG_ERROR("Failed to read data message payload fields");
        return std::nullopt;
    }

    View view;
    view.destination = message.GetDestination();
    view.source = message.GetSource();
    view.next_hop = *next_hop;
    view.ttl = *ttl;
    view.seq_num = *seq_num;
    view.type = message.GetType();
    view.payload = payload.subspan(DataHeader::DataFieldsSize());
    return view;
}

std::optional<DataMessage> DataMessage::CreateFromBaseMessage(
    const BaseMessage& message) {
    auto view = Parse(message);
    if (!view) {
        return std::nullopt;
    }

    std::vector<uint8_t> user_payload(view->payload.begin(),
                                      view->payload.end());

    DataHeader header(view->destination, view->source, view->next_hop,
                      user_payload.size(), view->ttl, view->seq_num,
                      view->type);

    return DataMessage(header, user_payload);
}

std::optional<BaseMessage> DataMessage::Build(AddressType dest, AddressType src,
                                              AddressType next_hop,
                                              std::span<const uint8_t> payload,
                                              uint8_t ttl, uint8_t seq_num,
                                              MessageType type) {

    if (!DataHeader::IsDataHeaderType(type)) {
        LOG_ERROR("Invalid data-family message type: %d",
                  static_cast<int>(type));
        return std::nullopt;
    }

    if (payload.size() >
        BaseMessage::kMaxPayloadSize - DataHeader::DataFieldsSize()) {
        LOG_ERROR("Payload too large: %zu bytes (max %zu)", payload.size(),
                  BaseMessage::kMaxPayloadSize - DataHeader::DataFieldsSize());
        return std::nullopt;
    }

    DataHeader header(dest, src, next_hop, payload.size(), ttl, seq_num, type);
    return Assemble(header, payload);
}

std::optional<BaseMessage> DataMessage::BuildForwarded(
    const BaseMessage& received, AddressType new_next_hop) {
    auto view = Parse(received);
    if (!view || view->ttl <= 1) {
        return std::nullopt;
    }

    DataHeader header(view->destination, view->source, new_next_hop,
                      view->payload.size(), view->ttl - 1, view->seq_num,
                      view->type);
    return Assemble(header, view->payload);
}

AddressType DataMessage::GetDestination() const {
    return header_.GetDestination();
}

AddressType DataMessage::GetSource() const {
    return header_.GetSource();
}

AddressType DataMessage::GetNextHop() const {
    return header_.GetNextHop();
}

uint8_t DataMessage::GetTTL() const {
    return header_.GetTTL();
}

uint8_t DataMessage::GetSeqNum() const {
    return header_.GetSeqNum();
}

const std::vector<uint8_t>& DataMessage::GetPayload() const {
    return payload_;
}

const DataHeader& DataMessage::GetHeader() const {
    return header_;
}

DataHeader& DataMessage::GetMutableHeader() {
    return header_;
}

size_t DataMessage::GetTotalSize() const {
    return header_.GetSize() + payload_.size();
}

Result DataMessage::SetNextHop(AddressType next_hop) {
    return header_.SetNextHop(next_hop);
}

BaseMessage DataMessage::ToBaseMessage() const {
    return Assemble(header_, payload_);
}

BaseMessage DataMessage::Assemble(const DataHeader& header,
                                  std::span<const uint8_t> payload) {
    // Calculate payload size (only DATA specific fields + user payload)
    size_t total_payload_size = DataHeader::DataFieldsSize() + payload.size();

    std::array<uint8_t, BaseMessage::kMaxPayloadSize> payload_buf{};
    if (total_payload_size > payload_buf.size()) {
        LOG_ERROR("Data message payload too large: %zu > %zu",
                  total_payload_size, payload_buf.size());
        return BaseMessage(header.GetDestination(), header.GetSource(),
                           header.GetType(), {});
    }
    utils::ByteSerializer serializer(payload_buf.data(), payload_buf.size());

    // Serialize only the DATA specific fields (not the BaseHeader part)
    serializer.WriteUint16(header.GetNextHop());
    serializer.WriteUint8(header.GetTTL());
    serializer.WriteUint8(header.GetSeqNum());

    // Add user payload
    if (!payload.empty()) {
        serializer.WriteBytes(payload.data(), payload.size());
    }

    // Create the base message with the correct type and our payload
    return BaseMessage(
        header.GetDestination(), header.GetSource(), header.GetType(),
        std::span<const uint8_t>(payload_buf.data(), serializer.getOffset()));
}

std::optional<std::vector<uint8_t>> DataMessage::Serialize() const {
    if (GetTotalSize() > BaseMessage::kMaxSerializedSize) {
        LOG_ERROR("Data message too large: %zu > %zu", GetTotalSize(),
                  BaseMessage::kMaxSerializedSize);
        return std::nullopt;
    }

    // Create a buffer for the serialized message
    std::vector<uint8_t> serialized(GetTotalSize());
    utils::ByteSerializer serializer(serialized);

    // Serialize the header
    Result result = header_.Serialize(serializer);
    if (!result.IsSuccess()) {
        LOG_ERROR("Failed to serialize data header");
        return std::nullopt;
    }

    // Add user payload
    if (!payload_.empty()) {
        serializer.WriteBytes(payload_.data(), payload_.size());
    }

    return serialized;
}

}  // namespace loramesher
