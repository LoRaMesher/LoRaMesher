/**
 * @file message_pool_test.cpp
 * @brief Tests of the pool of messages and radio events of a node
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "types/messages/base_message.hpp"
#include "types/radio/message_pool.hpp"
#include "utils/alloc_counter.hpp"

namespace loramesher {
namespace test {
namespace {

TEST(MessagePoolTest, MessagesAndEventsComeFromThePool) {
    MessagePool pool(2, 1);
    const std::vector<uint8_t> payload{1, 2, 3};
    BaseMessage frame(0x0002, 0x0001, MessageType::DATA, payload);

    AllocationCounter allocations;
    MessagePtr message = NewMessage(&pool, frame);
    ASSERT_TRUE(message);
    EXPECT_EQ(message->GetDestination(), 0x0002);
    EXPECT_EQ(message->GetPayload().size(), 3u);
    radio::RadioEventPtr event = radio::NewRadioEvent(
        &pool, radio::RadioEventType::kReceived, std::move(message));
    ASSERT_TRUE(event);
    EXPECT_TRUE(event->HasMessage());
    EXPECT_EQ(allocations.Count(), 0u);

    MessagePoolStats stats = pool.GetStats();
    EXPECT_EQ(stats.messages.in_use, 1u);
    EXPECT_EQ(stats.events.in_use, 1u);
    EXPECT_GT(stats.storage_bytes, 2 * sizeof(BaseMessage));

    event.reset();
    stats = pool.GetStats();
    EXPECT_EQ(stats.messages.in_use, 0u);
    EXPECT_EQ(stats.events.in_use, 0u);
}

TEST(MessagePoolTest, AFullPoolDropsAndNeverUsesTheHeap) {
    MessagePool pool(1, 1);
    const std::vector<uint8_t> payload{1, 2, 3};
    BaseMessage frame(0x0002, 0x0001, MessageType::DATA, payload);
    MessagePtr held = NewMessage(&pool, frame);
    ASSERT_TRUE(held);

    AllocationCounter allocations;
    MessagePtr refused = NewMessage(&pool, frame);
    EXPECT_FALSE(refused);
    EXPECT_EQ(allocations.Count(), 0u);
    EXPECT_EQ(pool.GetStats().messages.exhausted_count, 1u);

    // An event whose block is refused releases the message it was given
    radio::RadioEventPtr first =
        radio::NewRadioEvent(&pool, radio::RadioEventType::kTransmitted);
    ASSERT_TRUE(first);
    radio::RadioEventPtr second = radio::NewRadioEvent(
        &pool, radio::RadioEventType::kReceived, std::move(held));
    EXPECT_FALSE(second);
    EXPECT_EQ(pool.GetStats().events.exhausted_count, 1u);
    EXPECT_EQ(pool.GetStats().messages.in_use, 0u);
}

TEST(MessagePoolTest, WithoutAPoolTheHeapIsUsed) {
    const std::vector<uint8_t> payload{1, 2, 3};
    BaseMessage frame(0x0002, 0x0001, MessageType::DATA, payload);
    AllocationCounter allocations;
    MessagePtr message = NewMessage(nullptr, frame);
    ASSERT_TRUE(message);
    EXPECT_EQ(message.get_deleter().GetPool(), nullptr);
    EXPECT_EQ(allocations.Count(), 1u);
}

TEST(MessagePoolTest, BlocksAreSizedForTheLargestPayload) {
    const size_t max_payload = 45;  // a 51 byte frame
    MessagePool full(8, 2);
    MessagePool small(8, 2, max_payload);
    EXPECT_EQ(full.GetMaxPayloadSize(), BaseMessage::kMaxPayloadSize);
    EXPECT_EQ(small.GetMaxPayloadSize(), max_payload);
    // Each block is shorter by the payload bytes it leaves out, and the
    // pool has its full-size blocks for longer messages
    EXPECT_LE(small.GetStats().storage_bytes + 8 * 200,
              full.GetStats().storage_bytes +
                  MessagePool::kLongMessageBlocks * (sizeof(BaseMessage) + 40));
    EXPECT_EQ(small.GetStats().long_messages.capacity,
              MessagePool::kLongMessageBlocks);
    EXPECT_EQ(full.GetStats().long_messages.capacity, 0u);

    std::vector<uint8_t> payload(max_payload);
    for (size_t i = 0; i < payload.size(); i++) {
        payload[i] = static_cast<uint8_t>(0x80 + i);
    }
    // Every block full to its last byte: no message reaches into another
    std::vector<MessagePtr> held;
    for (uint16_t i = 0; i < 8; i++) {
        payload[0] = static_cast<uint8_t>(i);
        BaseMessage frame(0x0002, static_cast<AddressType>(0x0100 + i),
                          MessageType::DATA, payload);
        AllocationCounter allocations;
        MessagePtr message = NewMessage(&small, std::move(frame));
        EXPECT_EQ(allocations.Count(), 0u);
        ASSERT_TRUE(message);
        EXPECT_EQ(message->GetPayloadCapacity(), max_payload);
        held.push_back(std::move(message));
    }
    for (uint16_t i = 0; i < 8; i++) {
        payload[0] = static_cast<uint8_t>(i);
        EXPECT_EQ(held[i]->GetSource(), 0x0100 + i);
        const auto stored = held[i]->GetPayload();
        ASSERT_EQ(stored.size(), payload.size());
        EXPECT_TRUE(std::equal(stored.begin(), stored.end(), payload.begin()));
        // The frame on the air is the frame that was put in
        BaseMessage reference(0x0002, static_cast<AddressType>(0x0100 + i),
                              MessageType::DATA, payload);
        EXPECT_EQ(*held[i]->Serialize(), *reference.Serialize());
    }
}

TEST(MessagePoolTest, AMessageLongerThanABlockTakesAFullSizeBlock) {
    MessagePool pool(8, 1, 45);
    std::vector<uint8_t> large(BaseMessage::kMaxPayloadSize);
    for (size_t i = 0; i < large.size(); i++) {
        large[i] = static_cast<uint8_t>(i);
    }
    const BaseMessage frame(0x0002, 0x0001, MessageType::DATA, large);

    AllocationCounter allocations;
    MessagePtr first = NewMessage(&pool, frame);
    MessagePtr second = NewMessage(&pool, frame);
    // The full-size blocks are few: the third long message is refused
    MessagePtr third = NewMessage(&pool, frame);
    EXPECT_EQ(allocations.Count(), 0u);
    ASSERT_TRUE(first);
    ASSERT_TRUE(second);
    EXPECT_FALSE(third);
    EXPECT_EQ(*first->Serialize(), *frame.Serialize());
    EXPECT_EQ(*second->Serialize(), *frame.Serialize());

    MessagePoolStats stats = pool.GetStats();
    EXPECT_EQ(stats.long_messages.capacity, MessagePool::kLongMessageBlocks);
    EXPECT_EQ(stats.long_messages.in_use, 2u);
    EXPECT_EQ(stats.long_messages.exhausted_count, 1u);
    EXPECT_EQ(stats.messages.in_use, 0u);
    EXPECT_EQ(stats.messages.exhausted_count, 0u);
    EXPECT_EQ(stats.messages.oversize_count, 0u);

    // The pool still serves messages that fit, from its message blocks
    const std::vector<uint8_t> fits(45, 0x22);
    MessagePtr ok =
        NewMessage(&pool, BaseMessage(0x0002, 0x0001, MessageType::DATA, fits));
    ASSERT_TRUE(ok);
    EXPECT_EQ(pool.GetStats().messages.in_use, 1u);

    // A full-size block that came back serves the next long message
    first.reset();
    EXPECT_TRUE(NewMessage(&pool, frame));
}

TEST(MessagePoolTest, FullSizeBlocksOnlyWhereShortBlocksSaveMemory) {
    // Blocks one byte short would save less than the full-size blocks cost
    MessagePool nearly_full(8, 1, BaseMessage::kMaxPayloadSize - 1);
    EXPECT_EQ(nearly_full.GetMaxPayloadSize(), BaseMessage::kMaxPayloadSize);
    EXPECT_EQ(nearly_full.GetStats().long_messages.capacity, 0u);
    EXPECT_EQ(nearly_full.GetStats().storage_bytes,
              MessagePool(8, 1).GetStats().storage_bytes);
}

TEST(MessagePoolTest, AMessageInABlockRefusesALargerPayloadLater) {
    MessagePool pool(8, 1, 10);
    const std::vector<uint8_t> small(4, 0x01);
    MessagePtr message = NewMessage(
        &pool, BaseMessage(0x0002, 0x0001, MessageType::DATA, small));
    ASSERT_TRUE(message);

    const std::vector<uint8_t> large(11, 0x02);
    Result set = message->SetMessage(0x0003, 0x0001, MessageType::DATA, large);
    EXPECT_EQ(set.getErrorCode(), LoraMesherErrorCode::kBufferOverflow);
    EXPECT_EQ(message->GetPayload().size(), 4u);

    // An assignment that does not fit leaves an empty message, not a
    // write past the block
    BaseMessage other(0x0004, 0x0005, MessageType::DATA, large);
    *message = other;
    EXPECT_EQ(message->GetPayload().size(), 0u);
    EXPECT_EQ(message->GetTotalSize(), BaseHeader::Size());
    EXPECT_EQ(message->GetDestination(), 0x0004);

    const std::vector<uint8_t> exact(10, 0x03);
    *message = BaseMessage(0x0006, 0x0007, MessageType::DATA, exact);
    EXPECT_EQ(message->GetPayload().size(), 10u);
    EXPECT_EQ(message->GetPayloadCapacity(), 10u);

    // A copy made outside the pool is a whole message again
    BaseMessage copy(*message);
    EXPECT_EQ(copy.GetPayloadCapacity(), BaseMessage::kMaxPayloadSize);
    EXPECT_TRUE(copy.SetMessage(0x0003, 0x0001, MessageType::DATA, large));
}

TEST(MessagePoolTest, ThePayloadStorageIsTheEndOfAMessage) {
    // A block is cut where the payload capacity ends, so nothing of a
    // message may lie behind its payload storage
    const std::vector<uint8_t> payload(1, 0x01);
    BaseMessage message(0x0002, 0x0001, MessageType::DATA, payload);
    const auto* start = reinterpret_cast<const uint8_t*>(&message);
    const size_t payload_offset =
        static_cast<size_t>(message.GetPayload().data() - start);
    EXPECT_LE(payload_offset + BaseMessage::kMaxPayloadSize,
              sizeof(BaseMessage));
    EXPECT_GT(
        payload_offset + BaseMessage::kMaxPayloadSize + alignof(BaseMessage),
        sizeof(BaseMessage));
    EXPECT_EQ(BaseMessage::BlockBytes(BaseMessage::kMaxPayloadSize),
              sizeof(BaseMessage));
    EXPECT_EQ(BaseMessage::BlockBytes(45), sizeof(BaseMessage) - 210);
}

}  // namespace
}  // namespace test
}  // namespace loramesher
