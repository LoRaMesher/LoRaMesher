/**
 * @file join_capacity_test.cpp
 * @brief Join admission at the node limit: the manager and its members share
 * max_network_nodes control slot indices, and every admitted node owns one
 *
 * These tests drive NetworkService instances directly and carry the frames
 * between their message queues by hand: the manager's sync beacon, the
 * joiner's JOIN_REQUEST and the manager's JOIN_RESPONSE.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <vector>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/messages/loramesher/join_request_message.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"

#ifdef ARDUINO

TEST(JoinCapacityTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

#include "os/rtos_mock.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

using ProtocolState = INetworkService::ProtocolState;
using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
using ResponseStatus = JoinResponseHeader::ResponseStatus;

class JoinCapacityTest : public ::testing::Test {
   protected:
    static constexpr AddressType kManager = 0x1000;
    static constexpr uint8_t kMaxNetworkNodes = 3;
    static constexpr uint8_t kDataSlots = 2;
    static constexpr uint8_t kMaxDataSlots = 100;
    static constexpr uint8_t kMaxHops = 5;
    static constexpr uint8_t kDiscoverySlots = 2 * (kMaxHops + 1);

    struct Node {
        AddressType address = 0;
        std::shared_ptr<MessageQueueService> queue;
        std::shared_ptr<SuperframeService> superframe;
        std::unique_ptr<NetworkService> service;
    };

    struct Answer {
        ResponseStatus status;
        uint8_t control_slot_index;
        uint8_t allocated_slots;
    };

    void SetUp() override {
        mock_ = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        ASSERT_NE(mock_, nullptr);
        mock_->SeedRandom(42);
        mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);
    }

    void TearDown() override {
        nodes_.clear();
        mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
    }

    Node& MakeNode(AddressType address,
                   uint8_t max_network_nodes = kMaxNetworkNodes,
                   uint8_t max_data_slots = kMaxDataSlots) {
        auto node = std::make_unique<Node>();
        node->address = address;
        node->queue = std::make_shared<MessageQueueService>(10);
        node->superframe = std::make_shared<SuperframeService>();
        node->service = std::make_unique<NetworkService>(
            address, node->queue, node->superframe, nullptr);
        INetworkService::NetworkConfig cfg;
        cfg.node_address = address;
        cfg.max_hops = kMaxHops;
        cfg.max_packet_size = 255;
        cfg.slots.default_data_slots = kDataSlots;
        cfg.slots.max_network_nodes = max_network_nodes;
        cfg.slots.max_data_slots = max_data_slots;
        EXPECT_TRUE(node->service->Configure(cfg));
        EXPECT_TRUE(node->superframe->StartSuperframe());
        nodes_.push_back(std::move(node));
        return *nodes_.back();
    }

    Node& MakeManager(uint8_t max_network_nodes = kMaxNetworkNodes,
                      uint8_t max_data_slots = kMaxDataSlots) {
        Node& manager = MakeNode(kManager, max_network_nodes, max_data_slots);
        EXPECT_TRUE(manager.service->CreateNetwork());
        EXPECT_EQ(manager.service->GetState(), ProtocolState::NETWORK_MANAGER);
        return manager;
    }

    /// The manager's answer to a JOIN_REQUEST, taken from its queue
    static std::optional<JoinResponseMessage> TakeJoinResponse(Node& manager) {
        auto queued =
            manager.queue->ExtractMessageOfType(SlotType::DISCOVERY_TX);
        if (!queued) {
            return std::nullopt;
        }
        return JoinResponseMessage::CreateFromBaseMessage(*queued);
    }

    /// A direct JOIN_REQUEST from @p source, answered by the manager and,
    /// unless @p apply is false, applied at its next superframe boundary
    Answer RequestJoin(Node& manager, AddressType source, bool apply = true) {
        auto request = JoinRequestMessage::Create(kManager, source, kDataSlots);
        EXPECT_TRUE(request.has_value());
        EXPECT_TRUE(manager.service->ProcessReceivedMessage(
            request->ToBaseMessage(), 0));
        auto response = TakeJoinResponse(manager);
        EXPECT_TRUE(response.has_value());
        if (apply) {
            EXPECT_TRUE(manager.service->ApplyPendingJoin());
        }
        if (!response) {
            return {ResponseStatus::REJECTED, 0xFF, 0};
        }
        return {response->GetStatus(), response->GetControlSlotIndex(),
                response->GetAllocatedSlots()};
    }

    /// The manager transmits its sync beacon; @p listeners receive it
    void BroadcastBeacon(Node& manager, const std::vector<Node*>& listeners) {
        ASSERT_TRUE(manager.service->SendSyncBeacon());
        auto beacon =
            manager.queue->ExtractMessageOfType(SlotType::SYNC_BEACON_TX);
        ASSERT_NE(beacon, nullptr);
        const uint32_t now = mock_->getTickCount();
        for (Node* listener : listeners) {
            ASSERT_TRUE(
                listener->service->ProcessReceivedMessage(*beacon, now));
        }
    }

    /// One superframe passes on the manager
    void NextSuperframe(Node& manager) {
        mock_->advanceTime(manager.superframe->GetSuperframeDuration());
        ASSERT_TRUE(manager.service->HandleSuperframeStart());
    }

    /// Full join exchange of @p joiner over the air frames: beacon, request,
    /// response. Returns the status the joiner received.
    ResponseStatus Join(Node& manager, Node& joiner) {
        ResponseStatus status = ResponseStatus::RETRY_LATER;
        EXPECT_TRUE(joiner.service->StartDiscovery(5000));
        BroadcastBeacon(manager, {&joiner});
        EXPECT_EQ(joiner.service->GetState(), ProtocolState::JOINING);

        std::unique_ptr<BaseMessage> request;
        for (uint8_t slot = 0; slot < kDiscoverySlots && !request; slot++) {
            joiner.service->HandleDiscoverySlotStart(slot);
            request =
                joiner.queue->ExtractMessageOfType(SlotType::DISCOVERY_TX);
        }
        EXPECT_NE(request, nullptr) << "Joiner sent no JOIN_REQUEST";
        if (!request) {
            return status;
        }

        EXPECT_TRUE(manager.service->ProcessReceivedMessage(*request, 0));
        auto response = TakeJoinResponse(manager);
        EXPECT_TRUE(response.has_value());
        if (!response) {
            return status;
        }
        status = response->GetStatus();
        EXPECT_TRUE(joiner.service->ProcessReceivedMessage(
            response->ToBaseMessage(), 0));
        return status;
    }

    static size_t CountSlots(NetworkService& service, SlotType type) {
        const auto table = service.GetSlotTable();
        return static_cast<size_t>(std::count_if(
            table.begin(), table.end(),
            [type](const auto& slot) { return slot.type == type; }));
    }

    os::RTOSMock* mock_ = nullptr;
    std::vector<std::unique_ptr<Node>> nodes_;
};

TEST_F(JoinCapacityTest, ManagerRejectsJoinWhenEveryControlIndexIsTaken) {
    Node& manager = MakeManager();

    const Answer first = RequestJoin(manager, 0x2001);
    const Answer second = RequestJoin(manager, 0x2002);
    EXPECT_EQ(first.status, ResponseStatus::ACCEPTED);
    EXPECT_EQ(first.control_slot_index, 1);
    EXPECT_EQ(second.status, ResponseStatus::ACCEPTED);
    EXPECT_EQ(second.control_slot_index, 2);

    // The manager (index 0) and two members fill a three-node network
    const Answer third = RequestJoin(manager, 0x2003);
    EXPECT_NE(third.status, ResponseStatus::ACCEPTED)
        << "Join accepted with control slot index "
        << static_cast<int>(third.control_slot_index) << " in a network of "
        << static_cast<int>(kMaxNetworkNodes) << " nodes";
    EXPECT_EQ(third.control_slot_index, 0xFF);

    EXPECT_EQ(manager.service->GetNetworkSize(), 2u);
    EXPECT_FALSE(manager.service->GetRoutingTable()->FindNode(0x2003));
    EXPECT_EQ(manager.service->GetAllocatedControlSlots(), kMaxNetworkNodes);
}

TEST_F(JoinCapacityTest, MemberOfFullNetworkRejoinsWithItsIndex) {
    Node& manager = MakeManager();
    ASSERT_EQ(RequestJoin(manager, 0x2001).status, ResponseStatus::ACCEPTED);
    ASSERT_EQ(RequestJoin(manager, 0x2002).status, ResponseStatus::ACCEPTED);

    const Answer rejoin = RequestJoin(manager, 0x2002);

    EXPECT_EQ(rejoin.status, ResponseStatus::ACCEPTED);
    EXPECT_EQ(rejoin.control_slot_index, 2);
    EXPECT_EQ(manager.service->GetNetworkSize(), 2u);
}

TEST_F(JoinCapacityTest, FreedIndexAdmitsANewNode) {
    Node& manager = MakeManager();
    ASSERT_EQ(RequestJoin(manager, 0x2001).status, ResponseStatus::ACCEPTED);
    ASSERT_EQ(RequestJoin(manager, 0x2002).status, ResponseStatus::ACCEPTED);
    ASSERT_NE(RequestJoin(manager, 0x2003).status, ResponseStatus::ACCEPTED);

    ASSERT_TRUE(manager.service->GetRoutingTable()->RemoveNode(0x2001));

    const Answer replacement = RequestJoin(manager, 0x2003);
    EXPECT_EQ(replacement.status, ResponseStatus::ACCEPTED);
    EXPECT_EQ(replacement.control_slot_index, 1);
}

TEST_F(JoinCapacityTest, EveryNodeInNormalOperationOwnsTxSlots) {
    Node& manager = MakeManager();
    std::vector<Node*> joiners = {&MakeNode(0x2001), &MakeNode(0x2002),
                                  &MakeNode(0x2003)};

    std::vector<Node*> members;
    for (Node* joiner : joiners) {
        Join(manager, *joiner);
        NextSuperframe(manager);
        if (joiner->service->GetState() == ProtocolState::NORMAL_OPERATION) {
            members.push_back(joiner);
        }
        BroadcastBeacon(manager, members);
    }

    // The network holds the manager and two members
    EXPECT_EQ(joiners[0]->service->GetState(), ProtocolState::NORMAL_OPERATION);
    EXPECT_EQ(joiners[1]->service->GetState(), ProtocolState::NORMAL_OPERATION);

    for (Node* joiner : joiners) {
        NetworkService& service = *joiner->service;
        if (service.GetState() != ProtocolState::NORMAL_OPERATION) {
            continue;
        }
        ASSERT_TRUE(service.UpdateSlotTable());
        EXPECT_EQ(CountSlots(service, SlotType::CONTROL_TX), 1u)
            << "Member 0x" << std::hex << joiner->address << std::dec
            << " with control slot index "
            << static_cast<int>(service.GetMyControlSlotIndex())
            << " has no control slot";
        EXPECT_EQ(CountSlots(service, SlotType::TX), kDataSlots)
            << "Member 0x" << std::hex << joiner->address << std::dec
            << " has no data slot";
    }

    // The node beyond the limit is told so and leaves the join attempt
    EXPECT_EQ(joiners[2]->service->GetState(), ProtocolState::FAULT_RECOVERY);
    EXPECT_FALSE(joiners[2]->queue->HasMessage(MessageType::JOIN_REQUEST));
}

TEST_F(JoinCapacityTest, RepeatedRequestKeepsTheLastDataSlots) {
    // Six data slots: two for the manager and two for each of two members
    Node& manager = MakeManager(10, 6);
    ASSERT_EQ(RequestJoin(manager, 0x2001).status, ResponseStatus::ACCEPTED);
    const Answer first = RequestJoin(manager, 0x2002);
    ASSERT_EQ(first.status, ResponseStatus::ACCEPTED);
    ASSERT_EQ(first.allocated_slots, kDataSlots);

    // The node asks again in a later superframe, as after a lost response
    const Answer repeated = RequestJoin(manager, 0x2002);

    EXPECT_EQ(repeated.status, ResponseStatus::ACCEPTED);
    EXPECT_EQ(repeated.allocated_slots, kDataSlots);
    EXPECT_EQ(repeated.control_slot_index, first.control_slot_index);
}

TEST_F(JoinCapacityTest, JoinsOfOneSuperframeShareTheFreeDataSlots) {
    // Eight data slots: the manager and one member leave room for two nodes
    Node& manager = MakeManager(10, 8);
    ASSERT_EQ(RequestJoin(manager, 0x2001).status, ResponseStatus::ACCEPTED);

    const Answer first = RequestJoin(manager, 0x2002, false);
    const Answer second = RequestJoin(manager, 0x2003, false);

    EXPECT_EQ(first.status, ResponseStatus::ACCEPTED);
    EXPECT_EQ(first.allocated_slots, kDataSlots);
    EXPECT_EQ(second.status, ResponseStatus::ACCEPTED);
    EXPECT_EQ(second.allocated_slots, kDataSlots);
}

TEST_F(JoinCapacityTest, JoinsOfOneSuperframeFillTheNodeLimit) {
    // Five nodes: the manager, one member and three joiners in one superframe
    Node& manager = MakeManager(5);
    ASSERT_EQ(RequestJoin(manager, 0x2001).status, ResponseStatus::ACCEPTED);

    const Answer first = RequestJoin(manager, 0x2002, false);
    const Answer second = RequestJoin(manager, 0x2003, false);
    const Answer third = RequestJoin(manager, 0x2004, false);

    EXPECT_EQ(first.status, ResponseStatus::ACCEPTED);
    EXPECT_EQ(second.status, ResponseStatus::ACCEPTED);
    EXPECT_EQ(third.status, ResponseStatus::ACCEPTED);
    EXPECT_EQ(third.control_slot_index, 4);
}

TEST_F(JoinCapacityTest, JoinBeyondMaxHopsIsRefused) {
    Node& manager = MakeManager();
    const AddressType sponsor = 0x2001;
    ASSERT_EQ(RequestJoin(manager, sponsor).status, ResponseStatus::ACCEPTED);

    // A relayed request counts one hop more than the relays it passed
    auto relayed = [&](AddressType source, uint8_t relays) {
        auto request = JoinRequestMessage::Create(
            kManager, source, kDataSlots, {}, kManager, sponsor, relays);
        EXPECT_TRUE(request.has_value());
        EXPECT_TRUE(manager.service->ProcessReceivedMessage(
            request->ToBaseMessage(), 0));
        auto response = TakeJoinResponse(manager);
        EXPECT_TRUE(response.has_value());
        return response ? response->GetStatus() : ResponseStatus::RETRY_LATER;
    };

    EXPECT_EQ(relayed(0x2002, kMaxHops - 1), ResponseStatus::ACCEPTED)
        << "a node at hop max_hops was refused";
    EXPECT_EQ(relayed(0x2003, kMaxHops), ResponseStatus::REJECTED)
        << "a node one hop beyond max_hops was admitted";
    EXPECT_FALSE(manager.service->IsNodeInNetwork(0x2003));
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
