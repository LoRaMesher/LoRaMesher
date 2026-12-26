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

BaseMessage::BaseMessage(const BaseHeader& header,
                         std::span<const uint8_t> payload,
                         std::function<void(BaseMessage&)> callback)
    : header_(header),
      payload_size_(static_cast<uint8_t>(payload.size())),
      pre_send_callback_(std::move(callback)) {
    if (payload_size_ > 0) {
        std::memcpy(payload_data_, payload.data(), payload_size_);
    }
}

BaseMessage& BaseMessage::operator=(const BaseMessage& other) {
    if (this != &other) {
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
    if (this != &other) {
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

std::optional<BaseMessage> BaseMessage::CreateFromSerialized(
    std::span<const uint8_t> data, bool accept_protected) {
    constexpr size_t kTypeOffset = 4;
    constexpr size_t kPayloadSizeOffset = 5;
    if (!accept_protected || data.size() < BaseHeader::Size() ||
        !message_type::IsProtectedType(data[kTypeOffset])) {
        return CreateFromSerialized(data);
    }

    const uint8_t raw_type = data[kTypeOffset];
    const size_t payload_size = data[kPayloadSizeOffset];
    const auto plain_type =
        static_cast<MessageType>(raw_type & ~(message_type::kProtectedTypeBit |
                                              message_type::kEncryptedTypeBit));
    if ((raw_type & message_type::kEncryptedTypeBit) == 0 ||
        data.size() != BaseHeader::Size() + payload_size ||
        !message_type::IsValidType(plain_type)) {
        return std::nullopt;
    }

    const auto dest = static_cast<AddressType>(data[0] | (data[1] << 8));
    const auto src = static_cast<AddressType>(data[2] | (data[3] << 8));
    return BaseMessage(dest, src, static_cast<MessageType>(raw_type),
                       data.subspan(BaseHeader::Size(), payload_size));
}

std::optional<size_t> BaseMessage::AnnouncedPayloadSize(
    std::span<const uint8_t> data, size_t min_payload_size) {
    if (data.size() < BaseHeader::Size() || data.size() > kMaxSerializedSize) {
        return std::nullopt;
    }

    // The payload size is the last field of the base header
    const size_t announced = data[BaseHeader::Size() - 1];
    if (announced > data.size() - BaseHeader::Size() ||
        announced < min_payload_size) {
        return std::nullopt;
    }
    return announced;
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
    if (serializer.HasOverflowed()) {
        LOG_ERROR("Message does not fit in its serialization buffer");
        return 0;
    }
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

namespace {

/// A stored message of the heap: the object and room for the largest payload
struct HeapStoredMessage final : StoredMessage {
    explicit HeapStoredMessage(BaseMessage&& source)
        : StoredMessage(source, bytes, BaseMessage::kMaxPayloadSize) {}

    uint8_t bytes[BaseMessage::kMaxPayloadSize];
};

}  // namespace

StoredMessage::StoredMessage(BaseMessage& source, uint8_t* storage,
                             size_t capacity)
    : header_(source.header_),
      pre_send_callback_(std::move(source.pre_send_callback_)),
      payload_data_(storage),
      payload_capacity_(static_cast<uint8_t>(
          std::min(capacity, BaseMessage::kMaxPayloadSize))) {
    payload_size_ = static_cast<uint8_t>(
        std::min<size_t>(source.payload_size_, payload_capacity_));
    if (payload_size_ > 0) {
        std::memcpy(payload_data_, source.payload_data_, payload_size_);
    }
}

size_t StoredMessage::BlockBytes(size_t payload_capacity) {
    return sizeof(StoredMessage) +
           std::min(payload_capacity, BaseMessage::kMaxPayloadSize);
}

StoredMessage* StoredMessage::ConstructInBlock(void* block, size_t block_bytes,
                                               BaseMessage&& source) {
    if (block == nullptr || block_bytes < sizeof(StoredMessage)) {
        return nullptr;
    }
    const size_t capacity = std::min(block_bytes - sizeof(StoredMessage),
                                     BaseMessage::kMaxPayloadSize);
    if (source.GetPayload().size() > capacity) {
        return nullptr;
    }
    // The block is an array of unsigned char. The object is made in its
    // first bytes and the payload uses the elements that follow.
    auto* bytes = static_cast<unsigned char*>(block);
    return new (block)
        StoredMessage(source, bytes + sizeof(StoredMessage), capacity);
}

MessagePtr NewHeapMessage(BaseMessage&& message) {
    return MessagePtr(new HeapStoredMessage(std::move(message)));  // NOLINT
}

MessagePtr NewHeapMessage(const BaseMessage& message) {
    return NewHeapMessage(BaseMessage(message));
}

void DeleteHeapObject(StoredMessage* message) noexcept {
    delete static_cast<HeapStoredMessage*>(message);
}

}  // namespace loramesher
