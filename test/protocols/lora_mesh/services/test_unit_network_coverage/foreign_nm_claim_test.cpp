/**
 * @file foreign_nm_claim_test.cpp
 * @brief NM_CLAIM of another network received by a network manager
 *
 * Two networks formed separately can come into radio range. Each test builds
 * NetworkService instances of two networks and delivers an NM_CLAIM queued
 * in one network to the manager of the other as a received frame.
 */

#include <gtest/gtest.h>

#include <memory>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/messages/loramesher/nm_claim_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"

#ifdef ARDUINO

TEST(ForeignNMClaimTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

#include "os/rtos_mock.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

class ForeignNMClaimTest : public ::testing::Test {
   protected:
    using State = INetworkService::ProtocolState;
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

    static constexpr AddressType kManagerA = 0x0A50;
    static constexpr AddressType kMemberA1 = 0x0A02;
    static constexpr AddressType kManagerB = 0x0B01;
    static constexpr AddressType kMemberB = 0x0B07;
    static constexpr uint16_t kNetworkB = 0xB0B0;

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

    std::unique_ptr<Node> MakeNode(AddressType address, NodeRole role) {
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
        cfg.slots.max_network_nodes = 20;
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

    void Deliver(Node& receiver, const BaseMessage& frame,
                 uint32_t timestamp = 100) {
        Result r = receiver.service->ProcessReceivedMessage(frame, timestamp);
        EXPECT_TRUE(r) << r.GetErrorMessage();
    }

    os::RTOSMock* mock_ = nullptr;
};

TEST_F(ForeignNMClaimTest, ManagerKeepsNetworkOnClaimOfAnotherNetwork) {
    auto manager_a = MakeNode(kManagerA, NodeRole::AUTO);
    BecomeManager(*manager_a);
    const uint16_t network_a = manager_a->service->GetNetworkId();
    ASSERT_NE(network_a, 0u);
    ASSERT_NE(network_a, kNetworkB);

    // A member of network B lost its manager and claims the role for B
    auto member_b = MakeNode(kMemberB, NodeRole::AUTO);
    auto beacon = SyncBeaconMessage::CreateOriginal(
        0xFFFF, kManagerB, kNetworkB, 20, 1000, kManagerB, 0, 1, 2);
    ASSERT_TRUE(beacon.has_value());
    member_b->service->SetState(State::DISCOVERY);
    Deliver(*member_b, beacon->ToBaseMessage());
    ASSERT_EQ(member_b->service->GetNetworkId(), kNetworkB);
    member_b->service->SetState(State::FAULT_RECOVERY);
    member_b->service->StartElectionBackoff();
    member_b->queue->ClearAllQueues();
    ASSERT_TRUE(member_b->service->SendNMClaim());
    auto claim_frame =
        member_b->queue->ExtractMessageOfType(SlotType::DISCOVERY_TX);
    ASSERT_NE(claim_frame, nullptr);
    auto claim = NMClaimMessage::CreateFromBaseMessage(*claim_frame);
    ASSERT_TRUE(claim.has_value());
    ASSERT_EQ(claim->GetNetworkId(), kNetworkB);

    // The claimant would outrank the manager inside one network
    auto own_claim_frame = [&]() {
        manager_a->queue->ClearAllQueues();
        EXPECT_TRUE(manager_a->service->SendNMClaim());
        auto frame =
            manager_a->queue->ExtractMessageOfType(SlotType::DISCOVERY_TX);
        EXPECT_NE(frame, nullptr);
        return NMClaimMessage::CreateFromBaseMessage(*frame);
    }();
    ASSERT_TRUE(own_claim_frame.has_value());
    ASSERT_LT(claim->GetPriority(), own_claim_frame->GetPriority());
    manager_a->queue->ClearAllQueues();

    Deliver(*manager_a, *claim_frame);

    EXPECT_EQ(manager_a->service->GetState(), State::NETWORK_MANAGER)
        << "an election in network 0x" << std::hex << kNetworkB
        << " removed the manager of network 0x" << network_a;
    EXPECT_EQ(manager_a->service->GetNetworkId(), network_a);
    EXPECT_EQ(manager_a->queue->GetQueueSize(SlotType::DISCOVERY_TX), 0u)
        << "the manager answered an election of another network";
}

TEST_F(ForeignNMClaimTest, ManagerDoesNotAnswerWeakerClaimOfAnotherNetwork) {
    auto manager_a = MakeNode(kManagerA, NodeRole::AUTO);
    BecomeManager(*manager_a);
    manager_a->queue->ClearAllQueues();

    auto claim = NMClaimMessage::Create(kMemberB, 0xF0, 3, kNetworkB);
    ASSERT_TRUE(claim.has_value());
    Deliver(*manager_a, claim->ToBaseMessage());

    EXPECT_EQ(manager_a->service->GetState(), State::NETWORK_MANAGER);
    EXPECT_EQ(manager_a->queue->GetQueueSize(SlotType::DISCOVERY_TX), 0u)
        << "the manager answered an election of another network";
}

TEST_F(ForeignNMClaimTest, ManagerAnswersWeakerClaimOfOwnNetwork) {
    auto manager_a = MakeNode(kManagerA, NodeRole::AUTO);
    BecomeManager(*manager_a);
    manager_a->queue->ClearAllQueues();

    auto claim = NMClaimMessage::Create(kMemberA1, 0xF0, 3,
                                        manager_a->service->GetNetworkId());
    ASSERT_TRUE(claim.has_value());
    Deliver(*manager_a, claim->ToBaseMessage());

    EXPECT_EQ(manager_a->service->GetState(), State::NETWORK_MANAGER);
    EXPECT_EQ(manager_a->queue->GetQueueSize(SlotType::DISCOVERY_TX), 1u);
}

TEST_F(ForeignNMClaimTest, ManagerYieldsToStrongerClaimOfOwnNetwork) {
    auto manager_a = MakeNode(kManagerA, NodeRole::AUTO);
    BecomeManager(*manager_a);
    const uint16_t network_a = manager_a->service->GetNetworkId();

    auto claim = NMClaimMessage::Create(kMemberA1, 0, 3, network_a);
    ASSERT_TRUE(claim.has_value());
    Deliver(*manager_a, claim->ToBaseMessage());

    EXPECT_EQ(manager_a->service->GetState(), State::DISCOVERY);
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
