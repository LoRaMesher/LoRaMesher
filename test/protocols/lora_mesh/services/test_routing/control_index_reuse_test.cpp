/**
 * @file control_index_reuse_test.cpp
 * @brief Control slot index of a member the manager stopped hearing
 *
 * A member whose frames no longer reach anybody still receives the sync
 * beacon. The manager erases it after the node timeout and the index becomes
 * available to the next joiner.
 */

#include <gtest/gtest.h>

#include <set>
#include <string>
#include <vector>

#include "routing_test_fixture.hpp"

namespace loramesher {
namespace test {

namespace {
using ProtocolState = protocols::lora_mesh::INetworkService::ProtocolState;
using types::protocols::lora_mesh::SlotAllocation;
}  // namespace

class ControlIndexReuseTests : public RoutingTestFixture {
   protected:
    static uint8_t ControlIndex(TestNode& node) {
        return node.protocol->GetNetworkServiceForTest()
            ->GetMyControlSlotIndex();
    }

    /// Slots in which the node transmits a control or a data frame
    static std::set<uint16_t> OwnedTxSlots(TestNode& node) {
        std::set<uint16_t> slots;
        for (const auto& allocation : node.protocol->GetSlotTable()) {
            if (allocation.type == SlotAllocation::SlotType::CONTROL_TX ||
                allocation.type == SlotAllocation::SlotType::TX) {
                slots.insert(allocation.slot_number);
            }
        }
        return slots;
    }

    static std::string ToString(const std::set<uint16_t>& slots) {
        std::string text;
        for (uint16_t slot : slots) {
            text += (text.empty() ? "" : ",") + std::to_string(slot);
        }
        return text;
    }

    bool Knows(TestNode& node, AddressType address) {
        for (const auto& route : node.protocol->GetNetworkNodes()) {
            if (route.routing_entry.destination == address) {
                return true;
            }
        }
        return false;
    }
};

/**
 * Manager, a witness member and a far member X in range of each other. The
 * frames of X stop reaching the others while X keeps receiving theirs. After
 * the manager erased X a new node Y joins.
 */
TEST_F(ControlIndexReuseTests, IndexOfAMemberThatIsStillSyncedIsNotReassigned) {
    auto& manager = CreateManagerNode("Manager", 0x1000);
    auto& far = CreateJoiningNode("Far", 0x1001);
    auto& witness = CreateJoiningNode("Witness", 0x1002);
    SetLinkStatus(manager, far, true);
    SetLinkStatus(manager, witness, true);
    SetLinkStatus(far, witness, true);

    ASSERT_TRUE(StartNode(manager));
    ASSERT_TRUE(StartNode(far));
    ASSERT_TRUE(StartNode(witness));
    std::vector<TestNode*> founders = {&manager, &far, &witness};
    ASSERT_TRUE(WaitForNetworkFormation(founders, 2));
    ASSERT_TRUE(WaitForFullMeshConvergence(founders));

    const uint8_t far_index = ControlIndex(far);
    ASSERT_NE(far_index, 0xFF);
    ASSERT_NE(far_index, ControlIndex(witness));

    const uint32_t first_superframe_ms = GetSuperframeDuration(manager);
    ASSERT_TRUE(SendMessage(far, manager, {0xFA, 0x00}));
    ASSERT_TRUE(AdvanceTime(
        3 * first_superframe_ms, 3 * first_superframe_ms, 50u, 0,
        [&]() { return CountReceivedMessages(manager, far.address) == 1; }))
        << "a data frame of the far member did not reach the manager";

    // The uplink of the far member fades. Its downlink stays.
    SetDirectionalLink(far, manager, false);
    SetDirectionalLink(far, witness, false);

    const uint32_t superframe_ms = GetSuperframeDuration(manager);
    ASSERT_GT(superframe_ms, 0u);
    const uint32_t route_timeout_ms =
        manager.protocol->GetServiceConfiguration()
            .network_config.node_timeout_ms;
    const uint32_t erase_budget_ms = 2 * route_timeout_ms + 12 * superframe_ms;
    ASSERT_TRUE(AdvanceTime(erase_budget_ms, erase_budget_ms, 50u, 0, [&]() {
        return !Knows(manager, far.address);
    })) << "the manager never erased the member it stopped hearing";

    AdvanceTime(2 * superframe_ms, 2 * superframe_ms, 50u);
    std::cout << "after the manager erased the far member: far state "
              << static_cast<int>(far.protocol->GetState()) << ", index "
              << static_cast<int>(ControlIndex(far)) << " (was "
              << static_cast<int>(far_index) << ")" << std::endl;

    auto& joiner = CreateJoiningNode("Joiner", 0x1003);
    SetLinkStatus(manager, joiner, true);
    SetLinkStatus(witness, joiner, true);
    SetDirectionalLink(joiner, far, true);
    ASSERT_TRUE(StartNode(joiner));
    const uint32_t join_budget_ms =
        GetDiscoveryTimeout(joiner) * 4 + 10 * superframe_ms;
    ASSERT_TRUE(AdvanceTime(join_budget_ms, join_budget_ms, 50u, 0, [&]() {
        return joiner.protocol->GetState() == ProtocolState::NORMAL_OPERATION;
    })) << "the new node did not join";
    AdvanceTime(3 * superframe_ms, 3 * superframe_ms, 50u);

    // Whether both nodes are synced members holding the same index
    auto both_own = [&]() {
        return far.protocol->GetState() == ProtocolState::NORMAL_OPERATION &&
               joiner.protocol->GetState() == ProtocolState::NORMAL_OPERATION &&
               ControlIndex(far) != 0xFF &&
               ControlIndex(far) == ControlIndex(joiner);
    };
    std::set<uint16_t> shared;
    if (far.protocol->GetState() == ProtocolState::NORMAL_OPERATION) {
        const auto joiner_slots = OwnedTxSlots(joiner);
        for (uint16_t slot : OwnedTxSlots(far)) {
            if (joiner_slots.count(slot) > 0) {
                shared.insert(slot);
            }
        }
    }
    bool far_table_shows_other_owner = false;
    for (const auto& route : far.protocol->GetNetworkNodes()) {
        if (route.routing_entry.destination == joiner.address &&
            route.control_slot_index == ControlIndex(far)) {
            far_table_shows_other_owner = true;
        }
    }
    std::cout << "after the join: far state "
              << static_cast<int>(far.protocol->GetState()) << " index "
              << static_cast<int>(ControlIndex(far)) << " tx slots "
              << ToString(OwnedTxSlots(far)) << ", joiner index "
              << static_cast<int>(ControlIndex(joiner)) << " tx slots "
              << ToString(OwnedTxSlots(joiner))
              << ", the far member's table lists the joiner with the far "
                 "member's index: "
              << (far_table_shows_other_owner ? "yes" : "no") << std::endl;

    EXPECT_FALSE(both_own()) << "two synced members hold control index "
                             << static_cast<int>(ControlIndex(far));
    EXPECT_TRUE(shared.empty())
        << "both members transmit in slots " << ToString(shared);

    // The uplink of the far member comes back. Both nodes are now in range
    // of the manager and of the witness. The joiner sends one data frame per
    // superframe to the manager, and so does the far member while it is a
    // member.
    SetDirectionalLink(far, manager, true);
    SetDirectionalLink(far, witness, true);
    virtual_network_.ResetCollisionCount(manager.address);
    virtual_network_.ResetCollisionCount(witness.address);
    manager.received_messages.clear();
    const int kObservedSuperframes = 40;
    int superframes_with_both_owners = 0;
    size_t joiner_frames = 0;
    for (int i = 1; i <= kObservedSuperframes; i++) {
        if (both_own()) {
            superframes_with_both_owners++;
        }
        if (far.protocol->GetState() == ProtocolState::NORMAL_OPERATION) {
            EXPECT_TRUE(SendMessage(far, manager, {0xFA, 0x01}));
        }
        if (joiner.protocol->GetState() == ProtocolState::NORMAL_OPERATION) {
            EXPECT_TRUE(SendMessage(joiner, manager, {0x10, 0x01}));
            joiner_frames++;
        }
        AdvanceTime(superframe_ms, superframe_ms, 50u);
        if (i % 10 == 0) {
            std::cout << "superframe " << i << " (" << superframe_ms
                      << " ms each): collisions at manager "
                      << virtual_network_.GetCollisionCount(manager.address)
                      << ", at witness "
                      << virtual_network_.GetCollisionCount(witness.address)
                      << ", manager knows far " << Knows(manager, far.address)
                      << " joiner " << Knows(manager, joiner.address)
                      << ", far state "
                      << static_cast<int>(far.protocol->GetState()) << " index "
                      << static_cast<int>(ControlIndex(far))
                      << ", joiner state "
                      << static_cast<int>(joiner.protocol->GetState())
                      << " index " << static_cast<int>(ControlIndex(joiner))
                      << ", data at manager from far "
                      << CountReceivedMessages(manager, far.address)
                      << " from joiner "
                      << CountReceivedMessages(manager, joiner.address)
                      << " of " << joiner_frames << std::endl;
        }
    }
    EXPECT_EQ(superframes_with_both_owners, 0)
        << "both nodes held the index in " << superframes_with_both_owners
        << " of " << kObservedSuperframes << " superframes";
    EXPECT_TRUE(Knows(manager, joiner.address))
        << "the manager erased the node it gave the index to";
    EXPECT_GE(CountReceivedMessages(manager, joiner.address) + 2, joiner_frames)
        << "data frames of the new owner were lost";
}

}  // namespace test
}  // namespace loramesher
