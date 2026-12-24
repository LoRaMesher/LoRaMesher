/**
 * @file foreign_routing_table_test.cpp
 * @brief ROUTE_TABLE of another network received by a node that has a network
 *
 * Two networks formed separately can come into radio range. Each test
 * delivers a routing table broadcast of a member of one network to a node of
 * the other as a received frame.
 */

#include <gtest/gtest.h>

#include <memory>
#include <vector>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/messages/loramesher/join_request_message.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/routing_table_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"

#ifdef ARDUINO

TEST(ForeignRoutingTableTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

#include "os/rtos_mock.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

class ForeignRoutingTableTest : public ::testing::Test {
   protected:
    using State = INetworkService::ProtocolState;
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

    static constexpr AddressType kManagerA = 0x0A50;
    static constexpr AddressType kMemberA1 = 0x0A02;
    static constexpr AddressType kMemberA2 = 0x0A03;
    static constexpr AddressType kManagerB = 0x0B01;
    static constexpr AddressType kMemberB = 0x0B07;

    /// One node: a NetworkService with its own queue and superframe
    struct Node {
        AddressType address = 0;
        std::shared_ptr<MessageQueueService> queue;
        std::shared_ptr<SuperframeService> superframe;
        std::unique_ptr<NetworkService> service;

        ~Node() {
            service.reset();
            if (superframe) {
                superframe->StopSuperframe();
            }
        }
    };

    void SetUp() override {
        mock_ = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        ASSERT_NE(mock_, nullptr);
        mock_->SeedRandom(42);
    }

    void TearDown() override {
        if (virtual_time_) {
            mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
        }
    }

    /// Beacons are accepted half a superframe apart: let the test move the
    /// clock
    void UseVirtualTime() {
        mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);
        virtual_time_ = true;
    }

    /// A sync beacon of @p manager for a superframe of 20 slots of 1000 ms
    static BaseMessage Beacon(AddressType manager, uint16_t network_id) {
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, manager, network_id, 20, 1000, manager, 0, 1, 2);
        EXPECT_TRUE(beacon.has_value());
        return beacon->ToBaseMessage();
    }

    std::unique_ptr<Node> MakeNode(AddressType address, NodeRole role,
                                   uint8_t max_network_nodes = 50) {
        auto node = std::make_unique<Node>();
        node->address = address;
        node->queue = std::make_shared<MessageQueueService>(10);
        node->superframe = std::make_shared<SuperframeService>();
        node->service = std::make_unique<NetworkService>(
            address, node->queue, node->superframe, nullptr);

        INetworkService::NetworkConfig cfg;
        cfg.node_address = address;
        cfg.node_role = role;
        cfg.max_hops = 5;
        cfg.max_packet_size = 255;
        cfg.slots.default_data_slots = 2;
        cfg.slots.max_network_nodes = max_network_nodes;
        EXPECT_TRUE(node->service->Configure(cfg));
        return node;
    }

    /// The node creates its network and manages it
    void BecomeManager(Node& node) {
        ASSERT_TRUE(node.superframe->StartSuperframe());
        Result created = node.service->CreateNetwork();
        ASSERT_TRUE(created) << created.GetErrorMessage();
        ASSERT_EQ(node.service->GetState(), State::NETWORK_MANAGER);
    }

    /// The manager admits @p joiner through a join request
    JoinResponseHeader::ResponseStatus Join(Node& manager, AddressType joiner) {
        manager.queue->ClearAllQueues();
        auto request = JoinRequestMessage::Create(manager.address, joiner, 2,
                                                  {}, manager.address, 0);
        EXPECT_TRUE(request.has_value());
        EXPECT_TRUE(manager.service->ProcessReceivedMessage(
            request->ToBaseMessage(), 0));
        auto queued =
            manager.queue->ExtractMessageOfType(SlotType::DISCOVERY_TX);
        if (!queued) {
            ADD_FAILURE() << "no join response queued";
            return JoinResponseHeader::ResponseStatus::RESERVED;
        }
        auto response = JoinResponseMessage::CreateFromBaseMessage(*queued);
        EXPECT_TRUE(response.has_value());
        return response ? response->GetStatus()
                        : JoinResponseHeader::ResponseStatus::RESERVED;
    }

    /// A routing table broadcast of @p source, member of the network of
    /// @p manager, with its own control slot index and advertised routes
    static BaseMessage RoutingTable(
        AddressType source, AddressType manager, uint8_t control_slot_index,
        const std::vector<RoutingTableEntry>& entries = {}) {
        auto message = RoutingTableMessage::Create(
            0xFFFF, source, manager, /*table_version=*/1, entries,
            /*source_capabilities=*/0, /*source_allocated_data_slots=*/2,
            control_slot_index);
        EXPECT_TRUE(message.has_value());
        return message->ToBaseMessage();
    }

    void Deliver(Node& receiver, const BaseMessage& frame,
                 uint32_t timestamp = 100) {
        Result r = receiver.service->ProcessReceivedMessage(frame, timestamp);
        EXPECT_TRUE(r) << r.GetErrorMessage();
    }

    static bool Knows(const Node& node, AddressType address) {
        return node.service->GetRoutingTable()->FindNode(address).has_value();
    }

    static uint8_t ControlSlots(Node& node) {
        EXPECT_TRUE(node.service->UpdateSlotTable());
        return node.service->GetAllocatedControlSlots();
    }

    os::RTOSMock* mock_ = nullptr;
    bool virtual_time_ = false;
};

TEST_F(ForeignRoutingTableTest,
       ManagerControlBandIgnoresRoutingTableOfAnotherNetwork) {
    auto manager_a = MakeNode(kManagerA, NodeRole::NETWORK_MANAGER);
    BecomeManager(*manager_a);
    ASSERT_EQ(Join(*manager_a, kMemberA1),
              JoinResponseHeader::ResponseStatus::ACCEPTED);
    ASSERT_EQ(Join(*manager_a, kMemberA2),
              JoinResponseHeader::ResponseStatus::ACCEPTED);
    Deliver(*manager_a, RoutingTable(kMemberA1, kManagerA, 1));
    Deliver(*manager_a, RoutingTable(kMemberA2, kManagerA, 2));
    ASSERT_EQ(manager_a->service->GetNetworkSize(), 2u);
    ASSERT_EQ(ControlSlots(*manager_a), 3u);

    // One routing table broadcast of a member of network B, whose control
    // slot index in B is 30
    Deliver(*manager_a,
            RoutingTable(kMemberB, kManagerB, 30,
                         {RoutingTableEntry(kManagerB, 1, 200, 2, 0, 0)}));

    EXPECT_FALSE(Knows(*manager_a, kMemberB))
        << "a node of another network entered the routing table";
    EXPECT_EQ(manager_a->service->GetNetworkSize(), 2u);
    EXPECT_EQ(ControlSlots(*manager_a), 3u)
        << "the control band follows the slot index of another network";
}

TEST_F(ForeignRoutingTableTest, NodesOfAnotherNetworkDoNotUseJoinCapacity) {
    // Room for the manager and three members
    auto manager_a = MakeNode(kManagerA, NodeRole::NETWORK_MANAGER, 4);
    BecomeManager(*manager_a);
    ASSERT_EQ(Join(*manager_a, kMemberA1),
              JoinResponseHeader::ResponseStatus::ACCEPTED);

    Deliver(*manager_a, RoutingTable(kMemberB, kManagerB, 1));
    Deliver(*manager_a, RoutingTable(0x0B08, kManagerB, 2));
    Deliver(*manager_a, RoutingTable(0x0B09, kManagerB, 3));

    EXPECT_EQ(Join(*manager_a, kMemberA2),
              JoinResponseHeader::ResponseStatus::ACCEPTED)
        << "nodes of another network filled the join capacity";
}

TEST_F(ForeignRoutingTableTest, MemberIgnoresRoutingTableOfAnotherNetwork) {
    auto member_a = MakeNode(kMemberA1, NodeRole::NODE_ONLY);
    member_a->service->SetState(State::NORMAL_OPERATION);
    Deliver(*member_a, RoutingTable(kManagerA, kManagerA, 0));
    ASSERT_EQ(member_a->service->GetNetworkManagerAddress(), kManagerA);
    ASSERT_TRUE(Knows(*member_a, kManagerA));

    Deliver(*member_a,
            RoutingTable(kMemberB, kManagerB, 30,
                         {RoutingTableEntry(kManagerB, 1, 200, 2, 0, 0)}));

    EXPECT_FALSE(Knows(*member_a, kMemberB));
    EXPECT_FALSE(Knows(*member_a, kManagerB));
    EXPECT_EQ(member_a->service->GetNetworkManagerAddress(), kManagerA);
}

TEST_F(ForeignRoutingTableTest, NodeWithoutNetworkTakesAnyRoutingTable) {
    auto node = MakeNode(kMemberA1, NodeRole::NODE_ONLY);
    node->service->SetState(State::DISCOVERY);

    Deliver(*node, RoutingTable(kMemberB, kManagerB, 3));

    EXPECT_TRUE(Knows(*node, kMemberB));
    EXPECT_EQ(node->service->GetNetworkManagerAddress(), kManagerB);
}

TEST_F(ForeignRoutingTableTest, MemberFollowsManagerChangeOfItsNetwork) {
    UseVirtualTime();
    const uint16_t network_a = 0xA0A0;
    const AddressType new_manager = kMemberA2;
    const AddressType neighbour = 0x0A04;
    auto member_a = MakeNode(kMemberA1, NodeRole::NODE_ONLY);
    member_a->service->SetState(State::DISCOVERY);
    Deliver(*member_a, Beacon(kManagerA, network_a));
    member_a->service->SetState(State::NORMAL_OPERATION);
    ASSERT_EQ(member_a->service->GetNetworkManagerAddress(), kManagerA);

    // A neighbour already follows the manager elected after kManagerA left
    Deliver(*member_a, RoutingTable(neighbour, new_manager, 3));
    EXPECT_FALSE(Knows(*member_a, neighbour));

    // The first beacon of the new manager carries the same network id
    mock_->advanceTime(11000);
    Deliver(*member_a, Beacon(new_manager, network_a),
            GetRTOS().getTickCount());
    ASSERT_EQ(member_a->service->GetNetworkManagerAddress(), new_manager);

    Deliver(*member_a, RoutingTable(neighbour, new_manager, 3),
            GetRTOS().getTickCount());
    EXPECT_TRUE(Knows(*member_a, neighbour));
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
