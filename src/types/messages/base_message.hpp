/**
 * @file message.hpp
 * @brief Definition of base message structure for the communication system
 */

#pragma once

#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base_header.hpp"
#include "types/error_codes/result.hpp"
#include "utils/byte_operations.h"
#include "utils/compat/span.hpp"
#include "utils/fixed_pool.hpp"

namespace loramesher {

class StoredMessage;

/**
 * @brief Base message class for all message communications
 *
 * This class provides common message functionality for serialization,
 * deserialization, and basic message operations. It is not intended to be
 * a base class for inheritance, but rather a standard message format that
 * all specific message types can be converted to.
 *
 * The payload is stored in a fixed-size internal array to avoid heap
 * fragmentation on ESP32.
 */
class BaseMessage {
   public:
    /**
     * @brief Maximum allowed payload size (255 bytes due to uint8_t payload_size in header)
     */
    static constexpr size_t kMaxPayloadSize =
        std::numeric_limits<uint8_t>::max();

    /**
     * @brief Creates a new Base Message
     *
     * @param dest Destination address for the message
     * @param src Source address of the message
     * @param type Type of the message
     * @param data Payload data for the message
     * @return std::optional<BaseMessage> Valid message if creation succeeded,
     *         std::nullopt otherwise
     */
    static std::optional<BaseMessage> Create(AddressType dest, AddressType src,
                                             MessageType type,
                                             std::span<const uint8_t> data);

    /**
     * @brief Creates a new Base Message from serialized data
     *
     * @param data Raw byte span containing the serialized message
     * @return std::optional<BaseMessage> Valid message if creation succeeded,
     *         std::nullopt otherwise
     */
    static std::optional<BaseMessage> CreateFromSerialized(
        std::span<const uint8_t> data);

    /**
     * @brief Creates a Base Message from serialized data, optionally
     * admitting frames with an authentication tag
     *
     * With @p accept_protected false this is CreateFromSerialized(data).
     * With it true, a frame whose type byte has the protected bit is kept
     * as received: the message holds the protected type and a payload that
     * ends with the tag. Such a frame is admitted only if its length is
     * exactly the header plus its payload size, its reserved type bit is
     * clear and its type without the protected bit is valid. No tag is
     * checked here.
     *
     * @param data Raw byte span containing the serialized message
     * @param accept_protected Whether protected frames are admitted
     */
    static std::optional<BaseMessage> CreateFromSerialized(
        std::span<const uint8_t> data, bool accept_protected);

    /**
     * @brief Largest serialized frame: a base header and a full payload
     */
    static constexpr size_t kMaxSerializedSize =
        BaseHeader::Size() + kMaxPayloadSize;

    /**
     * @brief Payload length a serialized frame announces, after checking it
     *
     * Reads the payload size field of the base header. The frame is refused
     * when it is shorter than a base header or longer than
     * kMaxSerializedSize, when it announces more payload bytes than it
     * holds, and when it announces fewer than @p min_payload_size. Bytes
     * after the announced payload are not part of the frame.
     *
     * @param data Raw bytes of the serialized frame
     * @param min_payload_size Smallest payload the message type accepts
     * @return std::optional<size_t> Announced payload length in bytes, or
     *         std::nullopt when the frame is refused
     */
    static std::optional<size_t> AnnouncedPayloadSize(
        std::span<const uint8_t> data, size_t min_payload_size = 0);

    /**
     * @brief Constructor
     *
     * @param dest Destination address
     * @param src Source address
     * @param type Message type
     * @param data Payload data
     */
    BaseMessage(AddressType dest, AddressType src, MessageType type,
                std::span<const uint8_t> data);

    /**
     * @brief Copy constructor
     *
     * @param other Message to copy from
     */
    BaseMessage(const BaseMessage& other);

    /**
     * @brief Copy assignment operator
     *
     * @param other Message to copy from
     * @return Reference to this message after copying
     */
    BaseMessage& operator=(const BaseMessage& other);

    /**
     * @brief Move constructor
     *
     * @param other Message to move from
     */
    BaseMessage(BaseMessage&& other) noexcept;

    /**
     * @brief Move assignment operator
     *
     * @param other Message to move from
     * @return Reference to this message after moving
     */
    BaseMessage& operator=(BaseMessage&& other) noexcept;

    /**
     * @brief Destructor
     */
    ~BaseMessage() = default;

    /**
     * @brief Sets the message header
     *
     * @param header New header for the message
     * @return Result Success if setting the header succeeded, error code otherwise
     */
    Result SetHeader(const BaseHeader& header);

    /**
     * @brief Sets message header and payload
     *
     * @param dest Destination address
     * @param src Source address
     * @param type Message type
     * @param data Payload data
     * @return Result Success if setting the header succeeded, error code otherwise
     */
    Result SetMessage(AddressType dest, AddressType src, MessageType type,
                      std::span<const uint8_t> data);

    /**
     * @brief Gets the message header
     *
     * @return Const reference to the message header
     */
    const BaseHeader& GetHeader() const { return header_; }

    /**
     * @brief Gets the message payload as a span
     *
     * @return Span over the payload data (valid for the lifetime of this message)
     */
    std::span<const uint8_t> GetPayload() const {
        return {payload_data_, payload_size_};
    }

    /**
     * @brief Gets a mutable view of the message payload
     *
     * @return Mutable span over the payload data
     */
    std::span<uint8_t> MutablePayload() {
        return {payload_data_, payload_size_};
    }

    /**
     * @brief Gets the total size of the message
     *
     * @return Size in bytes including header and payload
     */
    size_t GetTotalSize() const { return header_.GetSize() + payload_size_; }

    /**
     * @brief Serializes the complete message
     *
     * Serializes both header and payload into a byte vector.
     *
     * @return std::optional<std::vector<uint8_t>> Serialized message if successful,
     *         std::nullopt otherwise
     */
    std::optional<std::vector<uint8_t>> Serialize() const;

    /**
     * @brief Serializes the complete message into a buffer of the caller
     *
     * Writes the same bytes Serialize() returns and allocates nothing.
     *
     * @param buffer Destination, at least GetTotalSize() bytes
     * @return size_t Bytes written, 0 when the buffer is too small or the
     *         header cannot be serialized
     */
    size_t SerializeInto(std::span<uint8_t> buffer) const;

    /**
     * @bief Gets the destination address of the message
     *
     * @return AddressType Destination address
     */
    AddressType GetDestination() const { return header_.GetDestination(); }

    /**
     * @brief Gets the source address of the message
     *
     * @return AddressType Source address
     */
    AddressType GetSource() const { return header_.GetSource(); }

    /**
     * @brief Gets the message type
     *
     * @return MessageType Type of the message
     */
    MessageType GetType() const { return header_.GetType(); }

    /**
     * @brief Sets a callback to be invoked just before message transmission
     *
     * This allows messages to update time-sensitive fields right before
     * serialization and transmission. The callback receives a reference to
     * this message and can modify it.
     *
     * @param callback Function to call before transmission
     */
    void SetPreSendCallback(std::function<void(BaseMessage&)> callback);

    /**
     * @brief Invokes the pre-send callback if one is set
     *
     * This should be called by the protocol layer right before transmission
     * to allow the message to update any time-sensitive fields.
     *
     * @return true if a callback was invoked, false if no callback was set
     */
    bool InvokePreSendCallback();

   private:
    /**
     * @brief Validates all input parameters
     *
     * @param dest Destination address
     * @param src Source address
     * @param type Message type
     * @param data Payload data
     * @return Result Success if validation passed, error code otherwise
     */
    static Result ValidateInputs(AddressType dest, AddressType src,
                                 MessageType type,
                                 std::span<const uint8_t> data);

    friend class StoredMessage;

    /**
     * @brief Builds a message from its parts, as a stored message keeps them
     *
     * @param header Header of the message
     * @param payload Payload bytes, at most kMaxPayloadSize
     * @param callback Callback to invoke before transmission, may be empty
     */
    BaseMessage(const BaseHeader& header, std::span<const uint8_t> payload,
                std::function<void(BaseMessage&)> callback);

    BaseHeader header_;         ///< Message header
    uint8_t payload_size_ = 0;  ///< Actual number of bytes in payload_data_
    /// Optional callback to invoke before transmission
    std::function<void(BaseMessage&)> pre_send_callback_;
    /// Payload bytes, in the object so that a message needs no heap. Only
    /// the first payload_size_ bytes are ever read or written.
    uint8_t payload_data_[kMaxPayloadSize];
};

/**
 * @brief A message as a node keeps it: in a queue or in a radio event
 *
 * A BaseMessage has room for the largest payload and is the form in which a
 * message is built and handled. A stored message holds the same header,
 * payload and pre-send callback, with its payload in storage that follows
 * the object and has room for exactly the capacity it was made with. A
 * block of a message pool can therefore be as short as the largest packet
 * of the node.
 *
 * A stored message is made from a BaseMessage, by a message pool or by
 * NewHeapMessage(), and is read back with ToBaseMessage(). It cannot be
 * copied or moved.
 */
class StoredMessage {
   public:
    StoredMessage(const StoredMessage&) = delete;
    StoredMessage& operator=(const StoredMessage&) = delete;

    /// @copydoc BaseMessage::GetHeader
    const BaseHeader& GetHeader() const { return header_; }

    /// @copydoc BaseMessage::GetPayload
    std::span<const uint8_t> GetPayload() const {
        return {payload_data_, payload_size_};
    }

    /// @copydoc BaseMessage::GetTotalSize
    size_t GetTotalSize() const { return header_.GetSize() + payload_size_; }

    /// @copydoc BaseMessage::GetDestination
    AddressType GetDestination() const { return header_.GetDestination(); }

    /// @copydoc BaseMessage::GetSource
    AddressType GetSource() const { return header_.GetSource(); }

    /// @copydoc BaseMessage::GetType
    MessageType GetType() const { return header_.GetType(); }

    /**
     * @brief Payload bytes the storage of this message has room for
     */
    size_t GetPayloadCapacity() const { return payload_capacity_; }

    /// @copydoc BaseMessage::SetPreSendCallback
    void SetPreSendCallback(std::function<void(BaseMessage&)> callback) {
        pre_send_callback_ = std::move(callback);
    }

    /**
     * @brief The message as a BaseMessage
     *
     * @return BaseMessage Copy of header, payload and pre-send callback
     */
    BaseMessage ToBaseMessage() const {
        return BaseMessage(header_, GetPayload(), pre_send_callback_);
    }

    /**
     * @brief Lets a stored message be given where a BaseMessage is read
     *
     * The conversion makes the copy that ToBaseMessage() makes.
     */
    // NOLINTNEXTLINE(google-explicit-constructor)
    operator BaseMessage() const { return ToBaseMessage(); }

    /// @copydoc BaseMessage::Serialize
    std::optional<std::vector<uint8_t>> Serialize() const {
        return ToBaseMessage().Serialize();
    }

    /**
     * @brief Bytes of a block that holds a stored message
     *
     * @param payload_capacity Largest payload of the message, at most
     *        BaseMessage::kMaxPayloadSize
     * @return size_t Bytes to give to ConstructInBlock()
     */
    static size_t BlockBytes(size_t payload_capacity);

    /**
     * @brief Move a message into a block of bytes
     *
     * The object is made at the start of the block and its payload lies in
     * the bytes of the block that follow it.
     *
     * @param block Bytes of an array of unsigned char, aligned for
     *        StoredMessage
     * @param block_bytes Size of the block, from BlockBytes()
     * @param source Message to move into the block
     * @return StoredMessage* The message at @p block, or nullptr when the
     *         payload of @p source does not fit the block
     */
    static StoredMessage* ConstructInBlock(void* block, size_t block_bytes,
                                           BaseMessage&& source);

   protected:
    /**
     * @brief Constructor
     *
     * @param source Message to store: its header and payload are copied
     *        and its callback is taken
     * @param storage Payload storage that outlives this object
     * @param capacity Bytes of @p storage. A longer payload is cut.
     */
    StoredMessage(BaseMessage& source, uint8_t* storage, size_t capacity);

    ~StoredMessage() = default;

   private:
    friend class utils::FixedPool<StoredMessage>;

    BaseHeader header_;  ///< Message header
    /// Optional callback to invoke before transmission
    std::function<void(BaseMessage&)> pre_send_callback_;
    uint8_t* payload_data_;         ///< Payload storage, not in this object
    uint8_t payload_size_ = 0;      ///< Bytes of payload in use
    uint8_t payload_capacity_ = 0;  ///< Bytes of payload storage
};

/**
 * @brief Owner of a stored message that lives in a message pool or on the
 * heap
 */
using MessagePtr = utils::PoolPtr<StoredMessage>;

/**
 * @brief Store a message on the heap, with room for the largest payload
 *
 * @param message Message to store
 * @return MessagePtr Owner of the stored message
 */
MessagePtr NewHeapMessage(BaseMessage&& message);

/// @copydoc NewHeapMessage(BaseMessage&&)
MessagePtr NewHeapMessage(const BaseMessage& message);

/**
 * @brief Deletes a stored message that NewHeapMessage() made
 *
 * A pool pointer without a pool calls it.
 *
 * @param message Message to delete, may be nullptr
 */
void DeleteHeapObject(StoredMessage* message) noexcept;

/**
 * @brief Interface for message types that can be converted to BaseMessage
 *
 * All specific message types should implement this interface to provide
 * a standard way to convert them to the BaseMessage format for transmission.
 */
class IConvertibleToBaseMessage {
   public:
    /**
     * @brief Virtual destructor
     */
    virtual ~IConvertibleToBaseMessage() = default;

    /**
     * @brief Converts the specific message to a BaseMessage
     *
     * @return BaseMessage representing this message for transmission
     */
    virtual BaseMessage ToBaseMessage() const = 0;

    /**
     * @brief Serializes the message to a byte vector
     *
     * @return std::optional<std::vector<uint8_t>> Serialized message if successful,
     *         std::nullopt otherwise
     */
    virtual std::optional<std::vector<uint8_t>> Serialize() const = 0;
};

}  // namespace loramesher
