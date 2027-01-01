/**
 * @file nm_election_priority_test.cpp
 * @brief Network Manager election: order between two claimants
 *
 * Two nodes that hear each other's NM_CLAIM must agree on which of them
 * keeps or takes the manager role. Each test builds two NetworkService
 * instances, takes the NM_CLAIM frame one of them queued and delivers it to
 * the other as a received frame, in both directions.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/messages/loramesher/nm_claim_message.hpp"

#ifdef ARDUINO

TEST(NMElectionPriorityTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

#include "os/rtos_mock.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

class NMElectionPriorityTest : public ::testing::Test {
   protected:
    using State = INetworkService::ProtocolState;
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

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

    /// Election backoffs last seconds: let the test move the clock
    void UseVirtualTime() {
        mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);
        virtual_time_ = true;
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

    /// The node lost its manager and waits for its election backoff
    void EnterFaultRecovery(Node& node) {
        node.service->SetState(State::FAULT_RECOVERY);
        node.service->StartElectionBackoff();
        ASSERT_TRUE(node.service->IsElectionPending());
    }

    /// The node's backoff expires: it queues its NM_CLAIM and waits for
    /// counter-claims in NM_ELECTION
    void ExpireBackoff(Node& node) {
        mock_->advanceTime(
            std::max(kElectionListenWindowMs,
                     kElectionListenSuperframes *
                         node.superframe->GetSuperframeDuration()) +
            3 * kElectionListenWindowMs);
        node.service->CheckElectionBackoff();
        ASSERT_EQ(node.service->GetState(), State::NM_ELECTION);
    }

    /// Removes and returns the NM_CLAIM the node queued for transmission
    std::optional<BaseMessage> TakeClaim(Node& node) {
        while (auto message =
                   node.queue->ExtractMessageOfType(SlotType::DISCOVERY_TX)) {
            if (message->GetType() == MessageType::NM_CLAIM) {
                return *message;
            }
        }
        return std::nullopt;
    }

    /// Queues the node's NM_CLAIM and returns the frame
    BaseMessage Claim(Node& node) {
        node.queue->ClearAllQueues();
        EXPECT_TRUE(node.service->SendNMClaim());
        auto claim = TakeClaim(node);
        EXPECT_TRUE(claim.has_value());
        return *claim;
    }

    /// The sender's NM_CLAIM, made for the network of the receiver: a
    /// manager acts only on a claim for its own network
    BaseMessage ClaimForNetworkOf(Node& sender, const Node& receiver) {
        auto claim = NMClaimMessage::CreateFromBaseMessage(Claim(sender));
        EXPECT_TRUE(claim.has_value());
        auto same_network = NMClaimMessage::Create(
            claim->GetSource(), claim->GetPriority(),
            claim->GetNetworkNodeCount(), receiver.service->GetNetworkId());
        EXPECT_TRUE(same_network.has_value());
        return same_network->ToBaseMessage();
    }

    static uint8_t PriorityOf(const BaseMessage& claim_frame) {
        auto claim = NMClaimMessage::CreateFromBaseMessage(claim_frame);
        EXPECT_TRUE(claim.has_value());
        return claim ? claim->GetPriority() : 0xFF;
    }

    void Deliver(Node& receiver, const BaseMessage& frame) {
        Result r = receiver.service->ProcessReceivedMessage(frame, 0);
        EXPECT_TRUE(r) << r.GetErrorMessage();
    }

    static bool Yielded(const Node& node) {
        return node.service->GetState() == State::DISCOVERY;
    }

    /// Pairs of distinct addresses with the same election priority: they
    /// differ in the lowest bit only, or in the high byte only
    static std::vector<std::pair<AddressType, AddressType>> TiedPairs() {
        return {{0x1002, 0x1003}, {0x1202, 0x3402}};
    }

    os::RTOSMock* mock_ = nullptr;
    bool virtual_time_ = false;
};

TEST_F(NMElectionPriorityTest, TiedManagersExactlyOneYields) {
    for (const auto& [low, high] : TiedPairs()) {
        SCOPED_TRACE(testing::Message()
                     << "pair 0x" << std::hex << low << " 0x" << high);
        auto x = MakeNode(low, NodeRole::AUTO);
        auto y = MakeNode(high, NodeRole::AUTO);
        BecomeManager(*x);
        BecomeManager(*y);

        // Both manage the same network: each claim carries the network id
        // of the manager that hears it
        const BaseMessage claim_x = ClaimForNetworkOf(*x, *y);
        const BaseMessage claim_y = ClaimForNetworkOf(*y, *x);
        ASSERT_EQ(PriorityOf(claim_x), PriorityOf(claim_y));

        Deliver(*x, claim_y);
        Deliver(*y, claim_x);

        EXPECT_EQ(Yielded(*x) + Yielded(*y), 1)
            << "x state " << static_cast<int>(x->service->GetState())
            << ", y state " << static_cast<int>(y->service->GetState());
        EXPECT_EQ(x->service->GetState(), State::NETWORK_MANAGER)
            << "the lower address keeps the network";
    }
}

TEST_F(NMElectionPriorityTest, TiedClaimantsInElectionExactlyOneSurrenders) {
    UseVirtualTime();
    for (const auto& [low, high] : TiedPairs()) {
        SCOPED_TRACE(testing::Message()
                     << "pair 0x" << std::hex << low << " 0x" << high);
        auto x = MakeNode(low, NodeRole::AUTO);
        auto y = MakeNode(high, NodeRole::AUTO);
        EnterFaultRecovery(*x);
        EnterFaultRecovery(*y);
        ExpireBackoff(*x);
        ExpireBackoff(*y);

        auto claim_x = TakeClaim(*x);
        auto claim_y = TakeClaim(*y);
        ASSERT_TRUE(claim_x.has_value());
        ASSERT_TRUE(claim_y.has_value());
        ASSERT_EQ(PriorityOf(*claim_x), PriorityOf(*claim_y));

        Deliver(*x, *claim_y);
        Deliver(*y, *claim_x);

        EXPECT_EQ(Yielded(*x) + Yielded(*y), 1)
            << "x state " << static_cast<int>(x->service->GetState())
            << ", y state " << static_cast<int>(y->service->GetState());
        EXPECT_EQ(x->service->GetState(), State::NM_ELECTION)
            << "the lower address stays in the election";
    }
}

TEST_F(NMElectionPriorityTest, TiedClaimDuringBackoffLowerAddressClaimsAtOnce) {
    UseVirtualTime();
    auto x = MakeNode(0x1002, NodeRole::AUTO);
    auto y = MakeNode(0x1003, NodeRole::AUTO);
    EnterFaultRecovery(*y);
    ExpireBackoff(*y);
    auto claim_y = TakeClaim(*y);
    ASSERT_TRUE(claim_y.has_value());

    // x starts its backoff after y's has expired, so x is still waiting
    EnterFaultRecovery(*x);
    Deliver(*x, *claim_y);

    EXPECT_EQ(x->service->GetState(), State::NM_ELECTION);
    auto claim_x = TakeClaim(*x);
    ASSERT_TRUE(claim_x.has_value());
    ASSERT_EQ(PriorityOf(*claim_x), PriorityOf(*claim_y));

    Deliver(*y, *claim_x);
    EXPECT_EQ(y->service->GetState(), State::DISCOVERY);
}

TEST_F(NMElectionPriorityTest, TiedClaimDuringBackoffHigherAddressSurrenders) {
    UseVirtualTime();
    auto x = MakeNode(0x1002, NodeRole::AUTO);
    auto y = MakeNode(0x1003, NodeRole::AUTO);
    EnterFaultRecovery(*x);
    ExpireBackoff(*x);
    auto claim_x = TakeClaim(*x);
    ASSERT_TRUE(claim_x.has_value());

    EnterFaultRecovery(*y);
    Deliver(*y, *claim_x);

    EXPECT_EQ(y->service->GetState(), State::DISCOVERY);
    EXPECT_FALSE(y->service->IsElectionPending());
    EXPECT_FALSE(TakeClaim(*y).has_value());
}

TEST_F(NMElectionPriorityTest, ConfiguredManagerKeepsNetworkOnAutoMemberClaim) {
    UseVirtualTime();
    auto manager = MakeNode(0x10C8, NodeRole::NETWORK_MANAGER);
    auto member = MakeNode(0x1002, NodeRole::AUTO);
    BecomeManager(*manager);
    manager->queue->ClearAllQueues();

    // The member stops hearing beacons and runs for manager
    EnterFaultRecovery(*member);
    ExpireBackoff(*member);
    auto member_claim = TakeClaim(*member);
    ASSERT_TRUE(member_claim.has_value());

    Deliver(*manager, *member_claim);
    EXPECT_EQ(manager->service->GetState(), State::NETWORK_MANAGER);

    // The manager answers with its own claim and the member gives up
    auto manager_claim = TakeClaim(*manager);
    ASSERT_TRUE(manager_claim.has_value());
    Deliver(*member, *manager_claim);
    EXPECT_EQ(member->service->GetState(), State::DISCOVERY);
}

TEST_F(NMElectionPriorityTest, AutoManagerYieldsToNetworkManagerRoleClaim) {
    const std::vector<std::pair<AddressType, AddressType>> pairs = {
        {0x10C8, 0x1002}, {0x10FF, 0x1000}, {0x1080, 0x1001}};
    for (const auto& [configured_address, auto_address] : pairs) {
        SCOPED_TRACE(testing::Message()
                     << "NETWORK_MANAGER role 0x" << std::hex
                     << configured_address << ", AUTO 0x" << auto_address);
        auto configured =
            MakeNode(configured_address, NodeRole::NETWORK_MANAGER);
        auto incumbent = MakeNode(auto_address, NodeRole::AUTO);
        BecomeManager(*configured);
        BecomeManager(*incumbent);

        // The configured manager claims the network of the incumbent
        Deliver(*incumbent, ClaimForNetworkOf(*configured, *incumbent));
        EXPECT_EQ(incumbent->service->GetState(), State::DISCOVERY);
    }
}

TEST_F(NMElectionPriorityTest, NetworkManagerRoleNeverYieldsToAutoClaim) {
    // Claims of AUTO nodes for every low address byte
    std::vector<BaseMessage> auto_claims;
    for (uint16_t low_byte = 0; low_byte <= 0xFF; ++low_byte) {
        auto node = MakeNode(static_cast<AddressType>(0x2000 | low_byte),
                             NodeRole::AUTO);
        node->service->SetState(State::FAULT_RECOVERY);
        node->service->StartElectionBackoff();
        auto_claims.push_back(Claim(*node));
    }

    // AUTO low bytes every configured manager is checked against; the
    // managers with the weakest priorities are checked against all of them
    const std::vector<uint8_t> sampled_auto = {0x00, 0x01, 0x02, 0x7F,
                                               0x80, 0xFE, 0xFF};
    constexpr int kReportedFailures = 5;
    int failures = 0;

    for (uint16_t low_byte = 0; low_byte <= 0xFF; ++low_byte) {
        auto manager = MakeNode(static_cast<AddressType>(0x1000 | low_byte),
                                NodeRole::NETWORK_MANAGER);
        manager->service->SetState(State::FAULT_RECOVERY);
        manager->service->StartElectionBackoff();
        manager->service->SetState(State::NETWORK_MANAGER);
        const uint8_t manager_priority = PriorityOf(Claim(*manager));

        const bool all_auto = low_byte == 0xC8 || low_byte >= 0xFE;
        for (uint16_t auto_low = 0; auto_low <= 0xFF; ++auto_low) {
            if (!all_auto && std::find(sampled_auto.begin(), sampled_auto.end(),
                                       auto_low) == sampled_auto.end()) {
                continue;
            }
            const BaseMessage& claim = auto_claims[auto_low];
            manager->queue->ClearAllQueues();
            Deliver(*manager, claim);
            if (manager->service->GetState() == State::NETWORK_MANAGER &&
                manager_priority < PriorityOf(claim)) {
                continue;
            }
            if (++failures <= kReportedFailures) {
                ADD_FAILURE()
                    << "NETWORK_MANAGER role node 0x" << std::hex
                    << manager->address << " (priority " << std::dec
                    << static_cast<int>(manager_priority)
                    << ") against AUTO claim from 0x" << std::hex
                    << claim.GetSource() << " (priority " << std::dec
                    << static_cast<int>(PriorityOf(claim)) << "): state "
                    << static_cast<int>(manager->service->GetState());
            }
            manager->service->SetState(State::NETWORK_MANAGER);
        }
    }
    EXPECT_EQ(failures, 0) << "pairs where the configured manager yielded "
                              "or did not have the lower priority value";
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
