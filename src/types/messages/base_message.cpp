/**
 * @file message.cpp
 * @brief Implementation of base message functionality
 */

#include "base_message.hpp"

#include <algorithm>
#include <new>

#include "utils/logger.hpp"

namespace loramesher {

BaseMessage::BaseMessage(AddressType dest, AddressType src, MessageType type,
                         std::span<const uint8_t> data)
    : header_(dest, src, type, static_cast<uint8_t>(data.size())),
      payload_size_(static_cast<uint8_t>(data.size())) {
    if (payload_size_ > 0) {
        std::memcpy(payload_data_, data.data(), payload_size_);
    }
}

BaseMessage::BaseMessage(const BaseMessage& other)
    : header_(other.header_),
      payload_size_(other.payload_size_),
      pre_send_callback_(other.pre_send_callback_) {
    if (payload_size_ > 0) {
        std::memcpy(payload_data_, other.payload_data_, payload_size_);
    }
}

bool BaseMessage::FitsOrEmpty(const BaseMessage& other) {
    if (other.payload_size_ <= payload_capacity_) {
        return true;
    }
    header_.SetHeader(other.GetDestination(), other.GetSource(),
                      other.GetType(), 0);
    payload_size_ = 0;
    pre_send_callback_ = nullptr;
    return false;
}

size_t BaseMessage::BlockBytes(size_t payload_capacity) {
    if (payload_capacity >= kMaxPayloadSize) {
        return sizeof(BaseMessage);
    }
    // The payload storage is the last member, so a block may end where the
    // capacity ends
    return sizeof(BaseMessage) - (kMaxPayloadSize - payload_capacity);
}

BaseMessage* BaseMessage::ConstructInBlock(void* block, size_t block_bytes,
                                           BaseMessage&& source) {
    const size_t fixed_bytes = sizeof(BaseMessage) - kMaxPayloadSize;
    if (block == nullptr || block_bytes < fixed_bytes) {
        return nullptr;
    }
    const size_t capacity =
        std::min(block_bytes - fixed_bytes, kMaxPayloadSize);
    if (source.payload_size_ > capacity) {
        return nullptr;
    }
    // The move constructor writes the members and payload_size_ bytes of
    // payload, all inside the block
    BaseMessage* message = new (block) BaseMessage(std::move(source));
    message->payload_capacity_ = static_cast<uint8_t>(capacity);
    return message;
}

BaseMessage& BaseMessage::operator=(const BaseMessage& other) {
    if (this != &other && FitsOrEmpty(other)) {
        header_ = other.header_;
        payload_size_ = other.payload_size_;
        if (payload_size_ > 0) {
            std::memcpy(payload_data_, other.payload_data_, payload_size_);
        }
        pre_send_callback_ = other.pre_send_callback_;
    }
    return *this;
}

BaseMessage::BaseMessage(BaseMessage&& other) noexcept
    : header_(other.header_),
      payload_size_(other.payload_size_),
      pre_send_callback_(std::move(other.pre_send_callback_)) {
    if (payload_size_ > 0) {
        std::memcpy(payload_data_, other.payload_data_, payload_size_);
    }
    other.payload_size_ = 0;
}

BaseMessage& BaseMessage::operator=(BaseMessage&& other) noexcept {
    if (this != &other && FitsOrEmpty(other)) {
        header_ = other.header_;
        payload_size_ = other.payload_size_;
        if (payload_size_ > 0) {
            std::memcpy(payload_data_, other.payload_data_, payload_size_);
        }
        pre_send_callback_ = std::move(other.pre_send_callback_);
        other.payload_size_ = 0;
    }
    return *this;
}

Result BaseMessage::SetHeader(const BaseHeader& header) {
    header_ = header;
    return Result::Success();
}

Result BaseMessage::SetMessage(AddressType dest, AddressType src,
                               MessageType type,
                               std::span<const uint8_t> data) {
    Result result = ValidateInputs(dest, src, type, data);
    if (!result.IsSuccess()) {
        return result;
    }

    if (data.size() > payload_capacity_) {
        return Result::Error(LoraMesherErrorCode::kBufferOverflow);
    }
    header_.SetHeader(dest, src, type, static_cast<uint8_t>(data.size()));
    payload_size_ = static_cast<uint8_t>(data.size());
    if (payload_size_ > 0) {
        std::memcpy(payload_data_, data.data(), payload_size_);
    }

    return Result::Success();
}

std::optional<BaseMessage> BaseMessage::Create(AddressType dest,
                                               AddressType src,
                                               MessageType type,
                                               std::span<const uint8_t> data) {

    Result validation_result = ValidateInputs(dest, src, type, data);
    if (!validation_result.IsSuccess()) {
        LOG_ERROR("Failed to validate message inputs");
        return std::nullopt;
    }

    return BaseMessage(dest, src, type, data);
}

std::optional<BaseMessage> BaseMessage::CreateFromSerialized(
    std::span<const uint8_t> data) {

    if (data.size() < BaseHeader::Size()) {
        LOG_ERROR("Invalid message size");
        return std::nullopt;
    }

    utils::ByteDeserializer deserializer(data);
    auto header = BaseHeader::Deserialize(deserializer);
    if (!header) {
        LOG_ERROR("Failed to deserialize message header");
        return std::nullopt;
    }

    auto payload = deserializer.ReadBytesAsSpan(header->GetPayloadSize());
    if (!payload) {
        LOG_ERROR("Failed to read message payload");
        return std::nullopt;
    }

    return Create(header->GetDestination(), header->GetSource(),
                  header->GetType(), *payload);
}

std::optional<std::vector<uint8_t>> BaseMessage::Serialize() const {
    std::vector<uint8_t> serialized(GetTotalSize());
    if (SerializeInto(serialized) != serialized.size()) {
        return std::nullopt;
    }
    return serialized;
}

size_t BaseMessage::SerializeInto(std::span<uint8_t> buffer) const {
    const size_t total_size = GetTotalSize();
    if (buffer.size() < total_size) {
        LOG_ERROR("Buffer of %zu bytes is too small for a %zu byte message",
                  buffer.size(), total_size);
        return 0;
    }
    utils::ByteSerializer serializer(buffer.data(), total_size);

    // Serialize the header
    Result result = header_.Serialize(serializer);
    if (!result.IsSuccess()) {
        LOG_ERROR("Failed to serialize header: %s",
                  result.GetErrorMessage().c_str());
        return 0;
    }

    // Serialize the payload
    serializer.WriteBytes(payload_data_, payload_size_);
    return total_size;
}

Result BaseMessage::ValidateInputs(AddressType dest, AddressType src,
                                   MessageType type,
                                   std::span<const uint8_t> data) {

    // Check payload size
    if (data.size() > kMaxPayloadSize) {
        LOG_ERROR("Payload size exceeds maximum allowed size");
        return Result::Error(LoraMesherErrorCode::kBufferOverflow);
    }

    if (dest == 0 || src == 0) {
        // TODO: Validate addresses (add any specific address validation rules)
        //     return Result::Error(LoraMesherErrorCode::kInvalidParameter);
    }

    // Validate message type
    return BaseHeader::IsValidMessageType(type);
}

void BaseMessage::SetPreSendCallback(
    std::function<void(BaseMessage&)> callback) {
    pre_send_callback_ = std::move(callback);
}

bool BaseMessage::InvokePreSendCallback() {
    if (pre_send_callback_) {
        pre_send_callback_(*this);
        return true;
    }
    return false;
}

}  // namespace loramesher
