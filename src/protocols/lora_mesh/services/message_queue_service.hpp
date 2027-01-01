/**
 * @file message_queue_service.hpp
 * @brief Implementation of message queue service
 */

#pragma once

#include <array>
#include <mutex>
#include <vector>

#include "protocols/lora_mesh/interfaces/i_message_queue_service.hpp"
#include "types/messages/base_message.hpp"
#include "types/protocols/lora_mesh/slot_allocation.hpp"
#include "types/radio/message_pool.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {

/**
 * @brief Implementation of message queue service
 *
 * Manages queues for different message types using a fixed-size array
 * indexed by SlotType enum value to avoid unordered_map heap overhead.
 */
class MessageQueueService : public IMessageQueueService {
   public:
    /// SlotType enum values: TX=1 ... SYNC_BEACON_RX=9; index 0 unused
    static constexpr size_t kNumSlotTypes = 10;

    /**
     * @brief Constructor
     *
     * @param max_queue_size Maximum size for each queue (0 = unlimited)
     */
    explicit MessageQueueService(size_t max_queue_size = 20);

    /**
     * @brief Virtual destructor
     */
    virtual ~MessageQueueService() = default;

    // IMessageQueueService interface implementation
    Result AddMessageToQueue(
        types::protocols::lora_mesh::SlotAllocation::SlotType type,
        MessagePtr message) override;

    using IMessageQueueService::NewMessage;

    MessagePtr NewMessage(BaseMessage&& message) override;

    /**
     * @brief Set the pool the queued messages come from
     *
     * @param pool Pool of the node, nullptr to use the heap
     */
    void SetMessagePool(std::shared_ptr<MessagePool> pool);

    MessagePtr ExtractMessageOfType(
        types::protocols::lora_mesh::SlotAllocation::SlotType type) override;

    bool IsQueueEmpty(types::protocols::lora_mesh::SlotAllocation::SlotType
                          type) const override;

    size_t GetQueueSize(types::protocols::lora_mesh::SlotAllocation::SlotType
                            type) const override;

    void ClearAllQueues() override;

    /**
     * @brief Put back a message taken with ExtractMessageOfType()
     *
     * The message held a place in the queue before it was taken, so it is
     * accepted even when the queue is at capacity. It goes to the end of the
     * queue.
     *
     * @param type Slot type of the queue the message was taken from
     * @param message The message to put back
     * @return Result kSuccess if queued; kInvalidArgument if the slot type is
     *         out of range.
     */
    Result RequeueMessage(
        types::protocols::lora_mesh::SlotAllocation::SlotType type,
        MessagePtr message);

    /**
     * @brief Put back a message taken with ExtractMessageOfType() as the
     * next one to be taken
     *
     * Like RequeueMessage(), with the message at the head of the queue, so
     * the order of the queue is the order before the message was taken.
     *
     * @param type Slot type of the queue the message was taken from
     * @param message The message to put back
     * @return Result kSuccess if queued; kInvalidArgument if the slot type is
     *         out of range.
     */
    Result RequeueMessageFirst(
        types::protocols::lora_mesh::SlotAllocation::SlotType type,
        MessagePtr message);

    /**
     * @brief Set maximum queue size
     *
     * @param max_size Maximum size (0 = unlimited)
     */
    void SetMaxQueueSize(size_t max_size);

    /**
     * @brief Get maximum queue size
     *
     * @return size_t Maximum queue size
     */
    size_t GetMaxQueueSize() const override;

    /**
     * @brief Clear a specific message queue
     *
     * @param type Type of queue to clear
     */
    void ClearQueue(
        types::protocols::lora_mesh::SlotAllocation::SlotType type) override;

    /**
     * @brief Check if any queues have messages
     *
     * @return bool True if any queue has messages
     */
    bool HasAnyMessages() const;

    /**
     * @brief Get total messages across all queues
     *
     * @return size_t Total message count
     */
    size_t GetTotalMessageCount() const;

    /**
     * @brief Check if a specific message type queue has messages
     * @param type Type of message to check
     * @return bool True if the queue has messages, false otherwise
     */
    bool HasMessage(MessageType type) const override;

    /**
     * @brief Remove the first occurrence of a specific message type from any queue
     * @param type Type of message to remove
     * @return true if a message was removed, false if none found
     */
    bool RemoveMessage(MessageType type) override;

   private:
    /// Queues indexed by SlotType numeric value (index 0 unused)
    std::array<std::vector<MessagePtr>, kNumSlotTypes> message_queues_;
    /// Gives every queue room for its limit, so adding a message to a
    /// queue allocates nothing. Caller holds queue_mutex_.
    void ReserveQueues();

    size_t max_queue_size_;
    /// Pool of the node, nullptr while messages use the heap
    std::shared_ptr<MessagePool> message_pool_;
    mutable std::mutex queue_mutex_;
};

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
