/**
 * @file stale_slot_transition_test.cpp
 * @brief A slot transition served after its slot ended must not transmit.
 *
 * The superframe task queues one transition per slot for the protocol task.
 * A protocol task that is held past a slot boundary (Pause() and Resume(), or
 * a long application callback) finds transitions of slots that are already
 * over. The frames of those slots must stay queued for the node's next own
 * slot: the slot that is current by then belongs to another node.
 */

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

#include "routing_test_fixture.hpp"
#include "types/protocols/lora_mesh/slot_allocation.hpp"

namespace loramesher {
namespace test {

using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

class StaleSlotTransitionTests : public RoutingTestFixture {
   protected:
    SlotType TypeOfSlot(TestNode& node, uint16_t slot) {
        for (const auto& alloc : node.protocol->GetSlotTable()) {
            if (alloc.slot_number == slot) {
                return alloc.type;
            }
        }
        return SlotType::SLEEP;
    }

    std::string DescribeSlots(TestNode& node) {
        std::string out = node.name + ":";
        for (const auto& alloc : node.protocol->GetSlotTable()) {
            out += " " + std::to_string(alloc.slot_number) + "=" +
                   types::protocols::lora_mesh::slot_utils::SlotTypeToString(
                       alloc.type);
        }
        return out;
    }

    /**
     * @brief Pause a node while the clock runs
     *
     * Pause() waits for the protocol task to park, so it runs on a helper
     * thread while this thread advances virtual time.
     */
    Result PauseNode(TestNode& node) {
        char addr_str[8];
        snprintf(addr_str, sizeof(addr_str), "0x%04X", node.address);
        std::atomic<bool> done{false};
        Result result = Result::Success();
        std::thread pauser([&]() {
            GetRTOS().SetCurrentTaskNodeAddress(addr_str);
            result = node.protocol->Pause();
            done.store(true, std::memory_order_release);
        });

        auto* mock = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        while (!done.load(std::memory_order_acquire)) {
            if (mock != nullptr && mock->HasExternalWait()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                if (done.load(std::memory_order_acquire) ||
                    !mock->HasExternalWait()) {
                    continue;
                }
                time_controller_.AdvanceTime(1);
            } else {
                std::this_thread::yield();
            }
        }
        pauser.join();
        return result;
    }

    /// Advance in 1 ms steps until @p node is in @p slot
    bool AdvanceUntilSlot(TestNode& node, uint16_t slot, uint32_t max_ms) {
        for (uint32_t elapsed = 0; elapsed < max_ms; ++elapsed) {
            if (node.protocol->GetCurrentSlot() == slot) {
                return true;
            }
            time_controller_.AdvanceTime(1);
        }
        return node.protocol->GetCurrentSlot() == slot;
    }
};

/**
 * @brief A node paused across its own CONTROL_TX slot and resumed in the
 *        CONTROL_TX slot of a neighbour stays silent in the neighbour's slot.
 */
TEST_F(StaleSlotTransitionTests, ResumedNodeDoesNotTransmitInAnotherNodesSlot) {
    auto& mgr = CreateManagerNode("Mgr", 0x3001);
    auto& node_a = CreateJoiningNode("A", 0x3002);
    auto& node_b = CreateJoiningNode("B", 0x3003);

    SetLinkStatus(mgr, node_a, true);
    SetLinkStatus(mgr, node_b, true);
    SetLinkStatus(node_a, node_b, true);

    ASSERT_TRUE(StartNode(mgr));
    ASSERT_TRUE(StartNode(node_a));
    ASSERT_TRUE(StartNode(node_b));

    std::vector<TestNode*> nodes = {&mgr, &node_a, &node_b};
    ASSERT_TRUE(WaitForNetworkFormation(nodes, 2));
    ASSERT_TRUE(WaitForRoutingStabilization(nodes));

    const std::string tables = DescribeSlots(mgr) + "\n" +
                               DescribeSlots(node_a) + "\n" +
                               DescribeSlots(node_b);
    SCOPED_TRACE(tables);

    // Find two neighbouring control slots: the first owned by one member, the
    // second by the other.
    TestNode* early = nullptr;
    TestNode* late = nullptr;
    uint16_t early_slot = 0;
    const uint16_t total =
        static_cast<uint16_t>(node_a.protocol->GetSlotTable().size());
    for (uint16_t slot = 1; slot + 1 < total && early == nullptr; ++slot) {
        for (auto [first, second] :
             {std::pair{&node_a, &node_b}, std::pair{&node_b, &node_a}}) {
            if (TypeOfSlot(*first, slot) == SlotType::CONTROL_TX &&
                TypeOfSlot(*second, slot + 1) == SlotType::CONTROL_TX &&
                TypeOfSlot(*first, slot + 1) == SlotType::CONTROL_RX) {
                early = first;
                late = second;
                early_slot = slot;
                break;
            }
        }
    }
    ASSERT_NE(early, nullptr) << "No neighbouring member control slots";
    const uint16_t late_slot = early_slot + 1;

    const uint32_t slot_ms = GetSlotDuration(*early);
    const uint32_t superframe_ms = GetSuperframeDuration(*early);

    // Park the early node in the slot before its own CONTROL_TX slot.
    ASSERT_TRUE(AdvanceUntilSlot(*early, early_slot - 1, 2 * superframe_ms));
    AdvanceTime(slot_ms / 2, 0, 1);
    ASSERT_EQ(early->protocol->GetCurrentSlot(), early_slot - 1);
    ASSERT_TRUE(PauseNode(*early));
    ASSERT_EQ(early->protocol->GetCurrentSlot(), early_slot - 1)
        << "Pause took longer than the rest of the slot";

    // Its own slot passes while it is paused.
    ASSERT_TRUE(AdvanceUntilSlot(*early, early_slot, slot_ms));
    const size_t sent_before =
        virtual_network_.GetSentMessageCount(early->address);
    ASSERT_TRUE(AdvanceUntilSlot(*early, late_slot, slot_ms + 1));
    ASSERT_EQ(virtual_network_.GetSentMessageCount(early->address), sent_before)
        << "A paused node transmitted";

    // Resume at the start of the neighbour's CONTROL_TX slot.
    const size_t late_sent_before =
        virtual_network_.GetSentMessageCount(late->address);
    virtual_network_.ResetCollisionCount(mgr.address);
    ASSERT_TRUE(early->protocol->Resume());

    size_t sent_in_late_slot = 0;
    for (uint32_t elapsed = 0; elapsed < slot_ms; ++elapsed) {
        time_controller_.AdvanceTime(1);
        if (early->protocol->GetCurrentSlot() != late_slot) {
            break;
        }
        sent_in_late_slot =
            virtual_network_.GetSentMessageCount(early->address) - sent_before;
    }

    EXPECT_EQ(sent_in_late_slot, 0u)
        << early->name << " transmitted in slot " << late_slot
        << ", the CONTROL_TX slot of " << late->name << " and its own "
        << types::protocols::lora_mesh::slot_utils::SlotTypeToString(
               TypeOfSlot(*early, late_slot))
        << " slot";
    EXPECT_GT(virtual_network_.GetSentMessageCount(late->address),
              late_sent_before)
        << late->name << " did not use its CONTROL_TX slot";
    EXPECT_EQ(virtual_network_.GetCollisionCount(mgr.address), 0u)
        << "The frame of " << late->name
        << " collided at the manager with a frame sent outside its slot";
}

}  // namespace test
}  // namespace loramesher
