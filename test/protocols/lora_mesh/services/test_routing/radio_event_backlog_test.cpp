/**
 * @file radio_event_backlog_test.cpp
 * @brief Received frames are handled on arrival after the protocol task was
 *        held for many slots.
 *
 * While an application callback holds the protocol task, slot transitions
 * and received frames keep notifying it. The notification queue is bounded,
 * so some frames end up queued with no notification of their own. The task
 * must handle every queued frame once it runs again: a frame left behind
 * would be handled only when a later frame arrives.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <vector>

#include "routing_test_fixture.hpp"

namespace loramesher {
namespace test {

class RadioEventBacklogTests : public RoutingTestFixture {
   protected:
    /// Data callbacks seen by the receiver
    std::atomic<int> delivered_{0};
    /// Tick at which the second payload went on air and was delivered
    std::atomic<uint32_t> second_sent_at_{0};
    std::atomic<uint32_t> second_delivered_at_{0};
};

/**
 * @brief A data frame sent after a long application callback reaches the
 *        application within the slot it was transmitted in.
 */
TEST_F(RadioEventBacklogTests, FrameIsHandledOnArrivalAfterALongCallback) {
    auto& mgr = CreateManagerNode("Mgr", 0x4001);
    auto& node = CreateJoiningNode("Node", 0x4002);
    SetLinkStatus(mgr, node, true);

    ASSERT_TRUE(StartNode(mgr));
    ASSERT_TRUE(StartNode(node));

    std::vector<TestNode*> nodes = {&mgr, &node};
    ASSERT_TRUE(WaitForNetworkFormation(nodes, 1));
    ASSERT_TRUE(WaitForRoutingStabilization(nodes));

    const uint32_t slot_ms = GetSlotDuration(node);
    const uint32_t superframe_ms = GetSuperframeDuration(node);
    // Long enough for more notifications than the protocol task's queue
    // holds, and for a beacon of the manager after that.
    const uint32_t stall_ms = superframe_ms + 20 * slot_ms;

    const std::vector<uint8_t> first_payload = {0xA1, 0xA2, 0xA3, 0xA4,
                                                0xA5, 0xA6, 0xA7, 0xA8};
    const std::vector<uint8_t> second_payload = {0xB1, 0xB2, 0xB3, 0xB4,
                                                 0xB5, 0xB6, 0xB7, 0xB8};

    node.protocol->SetDataReceivedCallback(
        [this, stall_ms, second_payload](AddressType /*source*/,
                                         const std::vector<uint8_t>& data) {
            const int count = ++delivered_;
            if (count == 1) {
                // A slow application callback holds the protocol task
                GetRTOS().delay(stall_ms);
            } else if (data == second_payload) {
                second_delivered_at_ = GetRTOS().getTickCount();
            }
        });

    // Record when the second data frame goes on air
    const AddressType mgr_address = mgr.address;
    virtual_network_.SetDropFilter(
        [this, mgr_address, second_payload](uint32_t from, uint32_t /*to*/,
                                            const std::vector<uint8_t>& data) {
            if (from == mgr_address &&
                std::search(data.begin(), data.end(), second_payload.begin(),
                            second_payload.end()) != data.end()) {
                second_sent_at_ = GetRTOS().getTickCount();
            }
            return false;
        });

    ASSERT_TRUE(SendMessage(mgr, node, first_payload));
    ASSERT_TRUE(AdvanceTime(2 * superframe_ms, 2 * superframe_ms, 5, 0,
                            [&]() { return delivered_.load() >= 1; }));

    // The callback returns, then the network runs undisturbed for a while.
    AdvanceTime(stall_ms + 3 * superframe_ms, 0, 5);
    ASSERT_EQ(
        node.protocol->GetState(),
        protocols::lora_mesh::INetworkService::ProtocolState::NORMAL_OPERATION);
    ASSERT_EQ(delivered_.load(), 1);

    ASSERT_TRUE(SendMessage(mgr, node, second_payload));
    ASSERT_TRUE(AdvanceTime(2 * superframe_ms, 2 * superframe_ms, 5, 0,
                            [&]() { return second_sent_at_.load() != 0; }));

    // The frame is on air: one slot is enough for the receiver to handle it.
    AdvanceTime(slot_ms, 0, 5);
    EXPECT_NE(second_delivered_at_.load(), 0u)
        << "The data frame sent at " << second_sent_at_.load()
        << " ms was not handed to the application within one slot (" << slot_ms
        << " ms)";

    // Report how late the frame is handled when it is late.
    if (second_delivered_at_.load() == 0) {
        AdvanceTime(6 * superframe_ms, 6 * superframe_ms, 5, 0,
                    [&]() { return second_delivered_at_.load() != 0; });
        ADD_FAILURE() << "Handled "
                      << (second_delivered_at_.load() - second_sent_at_.load())
                      << " ms after it was sent (superframe " << superframe_ms
                      << " ms)";
    }

    virtual_network_.SetDropFilter(nullptr);
}

}  // namespace test
}  // namespace loramesher
