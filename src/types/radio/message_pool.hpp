/**
 * @file message_pool.hpp
 * @brief Fixed pool of the messages and radio events of one node
 */

#pragma once

#include <cstddef>
#include <memory>
#include <utility>

#include "radio_event.hpp"
#include "types/messages/base_message.hpp"
#include "utils/fixed_pool.hpp"

namespace loramesher {

/**
 * @brief Counters of a message pool
 */
struct MessagePoolStats {
    utils::PoolStats messages;  ///< Blocks that hold a message
    /// Full-size blocks, for a message longer than the node's packet limit
    utils::PoolStats long_messages;
    utils::PoolStats events;   ///< Blocks that hold a radio event
    size_t storage_bytes = 0;  ///< Bytes the pool allocated when it was made
};

/**
 * @brief Storage for every message and radio event a running node holds
 *
 * The pool is allocated once. A node that uses it takes received frames,
 * queued frames and radio events from it, so the node allocates nothing from
 * the heap for them while it runs. When every block is in use a request
 * returns an empty pointer and is counted: the caller drops the frame and
 * reports an error.
 *
 * A message block has room for the largest payload the node allows. A few
 * full-size blocks take the messages that are longer: a frame received
 * from a node with a larger packet limit, for example.
 */
class MessagePool {
   public:
    /// Full-size blocks of a pool whose message blocks are shorter
    static constexpr size_t kLongMessageBlocks = 2;

    /**
     * @brief Construct a pool
     *
     * @param message_blocks Number of messages the pool can hold
     * @param event_blocks Number of radio events the pool can hold
     * @param max_payload_size Largest payload the node allows. A message
     *        block has room for no more when that makes the pool smaller,
     *        and a longer message takes one of kLongMessageBlocks
     *        full-size blocks.
     */
    MessagePool(size_t message_blocks, size_t event_blocks,
                size_t max_payload_size = BaseMessage::kMaxPayloadSize)
        : messages_(message_blocks,
                    MessageBlockBytes(message_blocks, max_payload_size)),
          long_messages_(messages_.GetBlockBytes() < FullBlockBytes()
                             ? kLongMessageBlocks
                             : 0,
                         FullBlockBytes()),
          events_(event_blocks) {}

    /**
     * @brief Copy a message into a free block
     *
     * @param message Message to copy
     * @return MessagePtr Owner of the copy, empty when no block is free
     */
    MessagePtr MakeMessage(const BaseMessage& message) {
        return MakeMessage(BaseMessage(message));
    }

    /**
     * @brief Move a message into a free block
     *
     * A message longer than a message block takes a full-size block.
     *
     * @param message Message to move
     * @return MessagePtr Owner of the message, empty when no block is free
     */
    MessagePtr MakeMessage(BaseMessage&& message) {
        // A message longer than the packet limit of the node takes a
        // full-size block
        auto& pool = message.GetPayload().size() > GetMaxPayloadSize()
                         ? long_messages_
                         : messages_;
        return pool.MakeWith([&message](void* block, size_t block_bytes) {
            return StoredMessage::ConstructInBlock(block, block_bytes,
                                                   std::move(message));
        });
    }

    /**
     * @brief Largest payload a message block of the pool can hold
     *
     * @return size_t Payload bytes of one message block
     */
    size_t GetMaxPayloadSize() const {
        return messages_.GetBlockBytes() - StoredMessage::BlockBytes(0);
    }

    /**
     * @brief Construct a radio event in a free block
     *
     * @param type Type of the event
     * @param message Message of the event, may be empty
     * @return radio::RadioEventPtr Owner of the event, empty when no block is
     *         free. The message is released in that case.
     */
    radio::RadioEventPtr MakeEvent(radio::RadioEventType type,
                                   MessagePtr message = MessagePtr()) {
        return events_.Make(type, std::move(message));
    }

    /**
     * @brief Counters of the pool
     *
     * @return MessagePoolStats Use, high-water marks and refused requests
     */
    MessagePoolStats GetStats() const {
        MessagePoolStats stats;
        stats.messages = messages_.GetStats();
        stats.long_messages = long_messages_.GetStats();
        stats.events = events_.GetStats();
        stats.storage_bytes = messages_.GetStorageBytes() +
                              long_messages_.GetStorageBytes() +
                              events_.GetStorageBytes();
        return stats;
    }

   private:
    /// Bytes of a message block: short when the bytes that saves over all
    /// blocks are more than the full-size blocks cost, else full size
    static size_t MessageBlockBytes(size_t message_blocks,
                                    size_t max_payload_size) {
        const size_t short_bytes = StoredMessage::BlockBytes(max_payload_size);
        const size_t saved = message_blocks * (FullBlockBytes() - short_bytes);
        return saved > kLongMessageBlocks * FullBlockBytes() ? short_bytes
                                                             : FullBlockBytes();
    }

    /// Bytes of a block for a message with the largest payload
    static size_t FullBlockBytes() {
        return StoredMessage::BlockBytes(BaseMessage::kMaxPayloadSize);
    }

    utils::FixedPool<StoredMessage> messages_;
    utils::FixedPool<StoredMessage> long_messages_;
    utils::FixedPool<radio::RadioEvent> events_;
};

/**
 * @brief Put a message in the pool, or on the heap when there is no pool
 *
 * @param pool Pool of the node, nullptr to use the heap
 * @param message Message to store
 * @return MessagePtr Owner of the message, empty when the pool has no free
 *         block
 */
inline MessagePtr NewMessage(MessagePool* pool, BaseMessage&& message) {
    if (pool != nullptr) {
        return pool->MakeMessage(std::move(message));
    }
    return NewHeapMessage(std::move(message));
}

/// @copydoc NewMessage(MessagePool*, BaseMessage&&)
inline MessagePtr NewMessage(MessagePool* pool, const BaseMessage& message) {
    if (pool != nullptr) {
        return pool->MakeMessage(message);
    }
    return NewHeapMessage(message);
}

namespace radio {

/**
 * @brief Make a radio event in the pool, or on the heap when there is no pool
 *
 * @param pool Pool of the node, nullptr to use the heap
 * @param type Type of the event
 * @param message Message of the event, may be empty
 * @return RadioEventPtr Owner of the event, empty when the pool has no free
 *         block
 */
inline RadioEventPtr NewRadioEvent(MessagePool* pool, RadioEventType type,
                                   MessagePtr message = MessagePtr()) {
    if (pool != nullptr) {
        return pool->MakeEvent(type, std::move(message));
    }
    return std::make_unique<RadioEvent>(type, std::move(message));
}

}  // namespace radio
}  // namespace loramesher
