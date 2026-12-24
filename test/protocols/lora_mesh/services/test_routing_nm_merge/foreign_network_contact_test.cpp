/**
 * @file foreign_network_contact_test.cpp
 * @brief Two separately formed networks with one node of each in radio range
 *
 * Network A (a manager and two members) and network B (a manager and four
 * members) form with no link between them. Then the manager of A and one
 * member of B come into range. Network A must keep its routing table, its
 * control band and its superframe.
 *
 * Run with:
 *   pio test -e test_native --filter "protocols/lora_mesh/services/test_routing_nm_merge"
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <iostream>
#include <vector>

#include "../test_routing/routing_test_fixture.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"

namespace loramesher {
namespace test {

class ForeignNetworkContactTests : public RoutingTestFixture {
   protected:
    using ProtocolState = protocols::lora_mesh::INetworkService::ProtocolState;

    static bool Knows(TestNode& node, AddressType address) {
        auto known = node.protocol->GetNetworkNodes();
        return std::any_of(known.begin(), known.end(),
                           [address](const auto& route) {
                               return route.GetAddress() == address;
                           });
    }

    static uint8_t ControlSlots(TestNode& node) {
        return node.protocol->GetNetworkServiceForTest()
            ->GetAllocatedControlSlots();
    }

    void Isolate(const std::vector<TestNode*>& group_a,
                 const std::vector<TestNode*>& group_b) {
        for (auto* a : group_a) {
            for (auto* b : group_b) {
                SetLinkStatus(*a, *b, false);
            }
        }
    }

    void FullMesh(const std::vector<TestNode*>& group) {
        for (size_t i = 0; i < group.size(); ++i) {
            for (size_t j = i + 1; j < group.size(); ++j) {
                SetLinkStatus(*group[i], *group[j], true);
            }
        }
    }
};

TEST_F(ForeignNetworkContactTests, BorderContactLeavesTheScheduleUnchanged) {
    auto& nm_a = CreateNode("NM_A", 0x0A01, NodeRole::NETWORK_MANAGER);
    auto& a2 = CreateNode("A2", 0x0A02, NodeRole::NODE_ONLY);
    auto& a3 = CreateNode("A3", 0x0A03, NodeRole::NODE_ONLY);
    auto& nm_b = CreateNode("NM_B", 0x0B01, NodeRole::NETWORK_MANAGER);
    auto& b2 = CreateNode("B2", 0x0B02, NodeRole::NODE_ONLY);
    auto& b3 = CreateNode("B3", 0x0B03, NodeRole::NODE_ONLY);
    auto& b4 = CreateNode("B4", 0x0B04, NodeRole::NODE_ONLY);
    auto& b5 = CreateNode("B5", 0x0B05, NodeRole::NODE_ONLY);

    std::vector<TestNode*> net_a = {&nm_a, &a2, &a3};
    std::vector<TestNode*> net_b = {&nm_b, &b2, &b3, &b4, &b5};
    FullMesh(net_a);
    FullMesh(net_b);
    Isolate(net_a, net_b);

    for (auto* node : net_a) {
        ASSERT_TRUE(StartNode(*node)) << "Failed to start " << node->name;
    }
    ASSERT_TRUE(WaitForNetworkFormation(net_a, 2)) << "Network A did not form";
    for (auto* node : net_b) {
        ASSERT_TRUE(StartNode(*node)) << "Failed to start " << node->name;
    }
    ASSERT_TRUE(WaitForNetworkFormation(net_b, 4)) << "Network B did not form";
    ASSERT_TRUE(WaitForRoutingStabilization(net_a));
    ASSERT_TRUE(WaitForRoutingStabilization(net_b));

    // The border node of B is the member with the highest control slot index
    TestNode* border_b = &b2;
    for (auto* node : {&b2, &b3, &b4, &b5}) {
        if (node->protocol->GetNetworkServiceForTest()
                ->GetMyControlSlotIndex() >
            border_b->protocol->GetNetworkServiceForTest()
                ->GetMyControlSlotIndex()) {
            border_b = node;
        }
    }
    const uint8_t border_index =
        border_b->protocol->GetNetworkServiceForTest()->GetMyControlSlotIndex();
    ASSERT_GE(border_index, 3u);

    const uint8_t control_slots_before = ControlSlots(nm_a);
    const uint32_t superframe_before = GetSuperframeDuration(nm_a);
    const size_t nodes_before = nm_a.protocol->GetNetworkNodes().size();
    ASSERT_EQ(control_slots_before, 3u);
    ASSERT_EQ(nodes_before, 2u);
    ASSERT_NE(nm_a.protocol->GetNetworkServiceForTest()->GetNetworkId(),
              nm_b.protocol->GetNetworkServiceForTest()->GetNetworkId());

    std::cout << "=== Before contact: A control slots="
              << static_cast<int>(control_slots_before)
              << " superframe=" << superframe_before
              << " ms, B superframe=" << GetSuperframeDuration(nm_b)
              << " ms, border " << border_b->name
              << " index=" << static_cast<int>(border_index) << std::endl;

    // One node of each network in range
    SetLinkStatus(nm_a, *border_b, true);

    const uint32_t superframe_b = GetSuperframeDuration(nm_b);
    const uint32_t budget_ms = 40 * std::max(superframe_before, superframe_b);
    bool schedule_changed = false;
    AdvanceTime(budget_ms, budget_ms, 15u, 0, [&]() {
        schedule_changed = Knows(nm_a, border_b->address) ||
                           ControlSlots(nm_a) != control_slots_before;
        return schedule_changed;
    });
    // Let the slot table and the members of A follow
    const uint32_t settle_ms = 4 * GetSuperframeDuration(nm_a);
    AdvanceTime(settle_ms, settle_ms, 15u, 0, [&]() { return false; });

    std::cout << "=== After contact: A control slots="
              << static_cast<int>(ControlSlots(nm_a))
              << " superframe=" << GetSuperframeDuration(nm_a)
              << " ms, nodes known to NM_A="
              << nm_a.protocol->GetNetworkNodes().size()
              << ", A2 control slots=" << static_cast<int>(ControlSlots(a2))
              << " superframe=" << GetSuperframeDuration(a2)
              << " ms, nodes known to A2="
              << a2.protocol->GetNetworkNodes().size() << std::endl;
    PrintRoutingTable(nm_a);
    PrintRoutingTable(a2);

    EXPECT_FALSE(Knows(nm_a, border_b->address))
        << "a member of network B entered the routing table of the manager "
           "of network A";
    EXPECT_EQ(nm_a.protocol->GetNetworkNodes().size(), nodes_before);
    EXPECT_EQ(ControlSlots(nm_a), control_slots_before)
        << "the control band of network A follows a slot index of network B";
    EXPECT_EQ(GetSuperframeDuration(nm_a), superframe_before);
    for (auto* member : {&a2, &a3}) {
        EXPECT_EQ(member->protocol->GetState(),
                  ProtocolState::NORMAL_OPERATION);
        for (auto* stranger : net_b) {
            EXPECT_FALSE(Knows(*member, stranger->address))
                << member->name << " has a route to " << stranger->name
                << " of network B";
        }
    }
    EXPECT_EQ(nm_a.protocol->GetState(), ProtocolState::NETWORK_MANAGER);
    EXPECT_EQ(nm_b.protocol->GetState(), ProtocolState::NETWORK_MANAGER);
}

}  // namespace test
}  // namespace loramesher
