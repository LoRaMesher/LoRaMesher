/**
 * @file message_pool_test.cpp
 * @brief Tests of the pool of messages and radio events of a node
 */

#include <gtest/gtest.h>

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

}  // namespace
}  // namespace test
}  // namespace loramesher
