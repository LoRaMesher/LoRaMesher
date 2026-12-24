/**
 * @file returning_manager_test.cpp
 * @brief An AUTO member that was out of range long enough to elect itself and
 *        then returns to its network
 */

#include <gtest/gtest.h>

#include <vector>

#include "routing_test_fixture.hpp"

namespace loramesher {
namespace test {

namespace {
using ProtocolState = protocols::lora_mesh::INetworkService::ProtocolState;
}  // namespace

class ReturningManagerTests : public RoutingTestFixture {};

/**
 * Manager, a NODE_ONLY member and an AUTO member in range of each other. The
 * AUTO member walks out of range of both, stays away until it has created a
 * network of its own, and walks back.
 */
TEST_F(ReturningManagerTests, MemberThatElectedItselfAwayRejoinsItsNetwork) {
    auto& manager = CreateManagerNode("Manager", 0x1000);
    auto& member = CreateJoiningNode("Member", 0x1001);
    auto& walker = CreateNode("Walker", 0x1002, NodeRole::AUTO);
    SetLinkStatus(manager, member, true);
    SetLinkStatus(manager, walker, true);
    SetLinkStatus(member, walker, true);
    std::vector<TestNode*> nodes = {&manager, &member, &walker};
    ASSERT_TRUE(StartNode(manager));
    const uint32_t first_superframe_ms = GetSuperframeDuration(manager);
    AdvanceTime(2 * first_superframe_ms, 2 * first_superframe_ms, 50u);
    ASSERT_TRUE(StartNode(member));
    ASSERT_TRUE(StartNode(walker));
    ASSERT_TRUE(WaitForNetworkFormation(nodes, 2));
    ASSERT_TRUE(WaitForFullMeshConvergence(nodes));
    ASSERT_EQ(manager.protocol->GetState(), ProtocolState::NETWORK_MANAGER);
    const uint16_t network_id = manager.protocol->GetNetworkId();
    ASSERT_EQ(walker.protocol->GetNetworkId(), network_id);

    const uint32_t superframe_ms = GetSuperframeDuration(manager);
    const uint32_t left_at_ms = GetRTOS().getTickCount();
    SimulateNodeFailure(walker);
    const uint32_t away_budget_ms = 60 * superframe_ms;
    ASSERT_TRUE(AdvanceTime(away_budget_ms, away_budget_ms, 50u, 0, [&]() {
        return walker.protocol->GetState() == ProtocolState::NETWORK_MANAGER;
    })) << "the node that left never created a network";
    const uint32_t away_ms = GetRTOS().getTickCount() - left_at_ms;
    std::cout << "the walker became a manager " << away_ms << " ms ("
              << away_ms / superframe_ms
              << " superframes) after it left, network id 0x" << std::hex
              << walker.protocol->GetNetworkId() << " against 0x" << network_id
              << std::dec << std::endl;
    EXPECT_NE(walker.protocol->GetNetworkId(), network_id)
        << "the second manager announces the network id of the first";

    SimulateNodeRecovery(walker);
    virtual_network_.ResetCollisionCount(member.address);
    virtual_network_.ResetCollisionCount(manager.address);
    virtual_network_.ResetCollisionCount(walker.address);

    const int kObservedSuperframes = 40;
    int superframes_with_two_managers = 0;
    int member_manager_changes = 0;
    int member_state_changes = 0;
    int superframes_member_out_of_network = 0;
    AddressType member_manager = member.protocol->GetNetworkManager();
    ProtocolState member_state = member.protocol->GetState();
    for (int i = 0; i < kObservedSuperframes; i++) {
        AdvanceTime(superframe_ms, superframe_ms, 50u, 0, [&]() {
            const AddressType now_manager =
                member.protocol->GetNetworkManager();
            if (now_manager != member_manager) {
                member_manager_changes++;
                member_manager = now_manager;
            }
            const ProtocolState now_state = member.protocol->GetState();
            if (now_state != member_state) {
                member_state_changes++;
                member_state = now_state;
            }
            return false;
        });
        if (member.protocol->GetState() != ProtocolState::NORMAL_OPERATION) {
            superframes_member_out_of_network++;
        }
        if (manager.protocol->GetState() == ProtocolState::NETWORK_MANAGER &&
            walker.protocol->GetState() == ProtocolState::NETWORK_MANAGER) {
            superframes_with_two_managers++;
        }
    }
    std::cout << "after the return: " << superframes_with_two_managers << " of "
              << kObservedSuperframes
              << " superframes with two managers, the member changed manager "
              << member_manager_changes << " times and state "
              << member_state_changes << " times and was out of the network in "
              << superframes_member_out_of_network
              << " superframes, collisions at member "
              << virtual_network_.GetCollisionCount(member.address)
              << ", at manager "
              << virtual_network_.GetCollisionCount(manager.address)
              << ", at walker "
              << virtual_network_.GetCollisionCount(walker.address)
              << std::endl;

    EXPECT_EQ(walker.protocol->GetState(), ProtocolState::NORMAL_OPERATION)
        << "the node that came back is still a manager " << kObservedSuperframes
        << " superframes after its return";
    EXPECT_EQ(member_manager_changes, 0)
        << "a member in range of both managers changed manager";
    EXPECT_EQ(superframes_member_out_of_network, 0)
        << "a member in range of both managers lost its network";
    EXPECT_EQ(virtual_network_.GetCollisionCount(member.address), 0u)
        << "frames of the two networks collided at the member";
}

}  // namespace test
}  // namespace loramesher
