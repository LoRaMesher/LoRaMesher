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
    utils::PoolStats events;    ///< Blocks that hold a radio event
    size_t storage_bytes = 0;   ///< Bytes the pool allocated when it was made
};

/**
 * @brief Storage for every message and radio event a running node holds
 *
 * The pool is allocated once. A node that uses it takes received frames,
 * queued frames and radio events from it, so the node allocates nothing from
 * the heap for them while it runs. When every block is in use a request
 * returns an empty pointer and is counted: the caller drops the frame and
 * reports an error.
 */
class MessagePool {
   public:
    /**
     * @brief Construct a pool
     *
     * @param message_blocks Number of messages the pool can hold
     * @param event_blocks Number of radio events the pool can hold
     * @param max_payload_size Largest payload a message of the pool can
     *        hold. A block has room for no more, and a larger message is
     *        refused and counted.
     */
    MessagePool(size_t message_blocks, size_t event_blocks,
                size_t max_payload_size = BaseMessage::kMaxPayloadSize)
        : messages_(message_blocks, BaseMessage::BlockBytes(max_payload_size)),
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
     * @param message Message to move
     * @return MessagePtr Owner of the message, empty when no block is free
     */
    MessagePtr MakeMessage(BaseMessage&& message) {
        return messages_.MakeWith([&message](void* block, size_t block_bytes) {
            return BaseMessage::ConstructInBlock(block, block_bytes,
                                                 std::move(message));
        });
    }

    /**
     * @brief Largest payload a message of the pool can hold
     *
     * @return size_t Payload bytes of one message block
     */
    size_t GetMaxPayloadSize() const {
        return messages_.GetBlockBytes() -
               (sizeof(BaseMessage) - BaseMessage::kMaxPayloadSize);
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
        stats.events = events_.GetStats();
        stats.storage_bytes =
            messages_.GetStorageBytes() + events_.GetStorageBytes();
        return stats;
    }

   private:
    utils::FixedPool<BaseMessage> messages_;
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
    return std::make_unique<BaseMessage>(std::move(message));
}

/// @copydoc NewMessage(MessagePool*, BaseMessage&&)
inline MessagePtr NewMessage(MessagePool* pool, const BaseMessage& message) {
    if (pool != nullptr) {
        return pool->MakeMessage(message);
    }
    return std::make_unique<BaseMessage>(message);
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
