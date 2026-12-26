/**
 * @file join_frame_binding_test.cpp
 * @brief Join frames are bound to the manager that is being joined
 *
 * Two networks on the same radio settings can overlap. These tests feed
 * JOIN_REQUEST and JOIN_RESPONSE frames to a NetworkService and check that
 * only the manager a request is addressed to answers it, and that a joining
 * node only acts on the answer of the manager it asked.
 */

#include <gtest/gtest.h>

#include <memory>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/configurations/protocol_configuration.hpp"
#include "types/messages/loramesher/join_request_message.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/nm_claim_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"

#ifdef ARDUINO

TEST(JoinFrameBindingTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

class JoinFrameBindingTest : public ::testing::Test {
   protected:
    static constexpr AddressType kNodeAddress = 0x1001;
    static constexpr AddressType kManager = 0x2000;
    static constexpr AddressType kSponsor = 0x3003;
    static constexpr AddressType kJoiner = 0x4004;
    static constexpr AddressType kForeignManager = 0x5000;
    static constexpr uint16_t kNetworkId = 0xABCD;
    static constexpr uint16_t kForeignNetworkId = 0x2222;
    static constexpr uint8_t kTotalSlots = 20;
    static constexpr uint16_t kSlotDurationMs = 1000;
    static constexpr uint8_t kControlSlot = 3;

    using State = INetworkService::ProtocolState;
    using Status = JoinResponseHeader::ResponseStatus;

    void SetUp() override {
        message_queue_ = std::make_shared<MessageQueueService>(10);
        superframe_ = std::make_shared<SuperframeService>();
        service_ = std::make_unique<NetworkService>(
            kNodeAddress, message_queue_, superframe_, nullptr);

        INetworkService::NetworkConfig cfg;
        cfg.node_address = kNodeAddress;
        cfg.max_hops = 5;
        cfg.max_packet_size = 255;
        cfg.slots.default_data_slots = 2;
        cfg.slots.max_network_nodes = 20;
        ASSERT_TRUE(service_->Configure(cfg));
    }

    void TearDown() override {
        superframe_->StopSuperframe();
        service_.reset();
        superframe_.reset();
        message_queue_.reset();
    }

    void BecomeManager() {
        ASSERT_TRUE(superframe_->StartSuperframe());
        Result created = service_->CreateNetwork();
        ASSERT_TRUE(created) << created.GetErrorMessage();
        ASSERT_EQ(service_->GetState(), State::NETWORK_MANAGER);
    }

    /// Hear a beacon of kManager's network while in DISCOVERY, which starts
    /// joining it; a beacon_source other than kManager becomes the sponsor
    void EnterJoining(AddressType beacon_source) {
        service_->StartDiscovery(5000);
        auto beacon = beacon_source == kManager
                          ? SyncBeaconMessage::CreateOriginal(
                                0xFFFF, kManager, kNetworkId, kTotalSlots,
                                kSlotDurationMs, kManager, 0, 1)
                          : SyncBeaconMessage::CreateForwarded(
                                0xFFFF, beacon_source, kNetworkId, kTotalSlots,
                                kSlotDurationMs, kManager, 1, 0, 0, 1);
        ASSERT_TRUE(beacon.has_value());
        ASSERT_TRUE(
            service_->ProcessReceivedMessage(beacon->ToBaseMessage(), 0));
        ASSERT_EQ(service_->GetState(), State::JOINING);
        ASSERT_EQ(service_->GetNetworkManagerAddress(), kManager);
    }

    Result ReceiveJoinRequest(AddressType destination, AddressType next_hop,
                              AddressType sponsor) {
        auto request = JoinRequestMessage::Create(destination, kJoiner, 2, {},
                                                  next_hop, sponsor);
        EXPECT_TRUE(request.has_value());
        return service_->ProcessReceivedMessage(request->ToBaseMessage(), 0);
    }

    /// A response as the joining node hears it: sent by the manager, or by
    /// the sponsor on the last hop, with the answering manager as source
    Result ReceiveJoinResponse(AddressType answering_manager,
                               uint16_t network_id, Status status) {
        auto response = JoinResponseMessage::Create(
            kNodeAddress, answering_manager, network_id, 2, status, {},
            kNodeAddress, 0, kControlSlot);
        EXPECT_TRUE(response.has_value());
        return service_->ProcessReceivedMessage(response->ToBaseMessage(), 0);
    }

    /// Route to a node two hops away through a neighbour
    void GiveRouteTo(AddressType node, AddressType neighbour) {
        service_->UpdateRouteEntry(neighbour, neighbour, 0, 200, 2, 0);
        service_->UpdateRouteEntry(neighbour, node, 1, 200, 2, 0);
        ASSERT_EQ(service_->GetRoutingTable()->FindNextHop(node), neighbour);
    }

    /// Empty the discovery queue and return how many frames it held
    int DrainDiscoveryQueue() {
        using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
        int queued = 0;
        while (message_queue_->ExtractMessageOfType(SlotType::DISCOVERY_TX)) {
            queued++;
        }
        return queued;
    }

    std::shared_ptr<MessageQueueService> message_queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
};

// --- JOIN_REQUEST: which manager answers -----------------------------------

TEST_F(JoinFrameBindingTest, ManagerAnswersDirectRequestAddressedToIt) {
    BecomeManager();

    ASSERT_TRUE(ReceiveJoinRequest(kNodeAddress, kNodeAddress, kNodeAddress));

    EXPECT_TRUE(message_queue_->HasMessage(MessageType::JOIN_RESPONSE));
    EXPECT_TRUE(service_->IsNodeInNetwork(kJoiner));
}

TEST_F(JoinFrameBindingTest, ManagerAnswersSponsoredRequestAddressedToIt) {
    BecomeManager();

    ASSERT_TRUE(ReceiveJoinRequest(kNodeAddress, kNodeAddress, kSponsor));

    EXPECT_TRUE(message_queue_->HasMessage(MessageType::JOIN_RESPONSE));
    EXPECT_TRUE(service_->IsNodeInNetwork(kJoiner));
}

// The joiner's own frame of a sponsored request, heard by the manager on
// its way to the sponsor
TEST_F(JoinFrameBindingTest, ManagerLeavesOverheardSponsoredRequestToSponsor) {
    BecomeManager();

    ASSERT_TRUE(ReceiveJoinRequest(kNodeAddress, kSponsor, kSponsor));

    EXPECT_FALSE(message_queue_->HasMessage(MessageType::JOIN_RESPONSE));
    EXPECT_FALSE(service_->IsNodeInNetwork(kJoiner));

    // The copy relayed by the sponsor is answered
    ASSERT_TRUE(ReceiveJoinRequest(kNodeAddress, kNodeAddress, kSponsor));
    EXPECT_TRUE(message_queue_->HasMessage(MessageType::JOIN_RESPONSE));
    EXPECT_TRUE(service_->IsNodeInNetwork(kJoiner));
}

TEST_F(JoinFrameBindingTest, ManagerIgnoresDirectRequestForAnotherManager) {
    BecomeManager();

    ASSERT_TRUE(
        ReceiveJoinRequest(kForeignManager, kForeignManager, kForeignManager));

    EXPECT_FALSE(message_queue_->HasMessage(MessageType::JOIN_RESPONSE));
    EXPECT_FALSE(service_->IsNodeInNetwork(kJoiner));
    EXPECT_EQ(service_->GetState(), State::NETWORK_MANAGER);
}

TEST_F(JoinFrameBindingTest, ManagerIgnoresSponsoredRequestForAnotherManager) {
    BecomeManager();

    // Overheard on its first hop, from the joiner to a sponsor of the other
    // network
    ASSERT_TRUE(ReceiveJoinRequest(kForeignManager, kSponsor, kSponsor));

    EXPECT_FALSE(message_queue_->HasMessage(MessageType::JOIN_RESPONSE));
    EXPECT_FALSE(service_->IsNodeInNetwork(kJoiner));
}

TEST_F(JoinFrameBindingTest, ManagerThatYieldedToAClaimIgnoresJoinRequest) {
    BecomeManager();
    // A manager acts only on a claim for its own network
    auto claim =
        NMClaimMessage::Create(kForeignManager, 0, 1, service_->GetNetworkId());
    ASSERT_TRUE(claim.has_value());
    ASSERT_TRUE(service_->ProcessReceivedMessage(claim->ToBaseMessage(), 0));
    ASSERT_EQ(service_->GetState(), State::DISCOVERY);

    ASSERT_TRUE(ReceiveJoinRequest(kNodeAddress, kNodeAddress, kNodeAddress));

    EXPECT_FALSE(message_queue_->HasMessage(MessageType::JOIN_RESPONSE));
    EXPECT_FALSE(service_->IsNodeInNetwork(kJoiner));
    EXPECT_EQ(service_->GetState(), State::DISCOVERY);
}

TEST_F(JoinFrameBindingTest, DemotedManagerIgnoresJoinRequest) {
    BecomeManager();
    ASSERT_TRUE(service_->ApplyRoleChange(NodeRole::NODE_ONLY));
    ASSERT_EQ(service_->GetState(), State::DISCOVERY);

    ASSERT_TRUE(ReceiveJoinRequest(kNodeAddress, kNodeAddress, kNodeAddress));

    EXPECT_FALSE(message_queue_->HasMessage(MessageType::JOIN_RESPONSE));
    EXPECT_FALSE(service_->IsNodeInNetwork(kJoiner));
}

// --- JOIN_RESPONSE: whose answer the joining node acts on ------------------

TEST_F(JoinFrameBindingTest, JoinerAcceptsDirectAnswerOfItsManager) {
    EnterJoining(kManager);

    ASSERT_TRUE(ReceiveJoinResponse(kManager, kNetworkId, Status::ACCEPTED));

    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kManager);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), kControlSlot);
}

TEST_F(JoinFrameBindingTest, JoinerAcceptsSponsoredAnswerOfItsManager) {
    EnterJoining(kSponsor);

    ASSERT_TRUE(ReceiveJoinResponse(kManager, kNetworkId, Status::ACCEPTED));

    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kManager);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), kControlSlot);
}

// The answer the manager sends to the sponsor, heard by the joiner itself
TEST_F(JoinFrameBindingTest, JoinerTakesAnswerSentToItsSponsor) {
    EnterJoining(kSponsor);

    auto response = JoinResponseMessage::Create(
        kSponsor, kManager, kNetworkId, 2, Status::ACCEPTED, {}, kSponsor,
        kNodeAddress, kControlSlot);
    ASSERT_TRUE(response.has_value());
    ASSERT_TRUE(service_->ProcessReceivedMessage(response->ToBaseMessage(), 0));

    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), kControlSlot);
}

// The same answer names another joiner: not this node's
TEST_F(JoinFrameBindingTest, JoinerLeavesAnswerForAnotherTarget) {
    EnterJoining(kSponsor);

    auto response = JoinResponseMessage::Create(
        kSponsor, kManager, kNetworkId, 2, Status::ACCEPTED, {}, kSponsor,
        kJoiner, kControlSlot);
    ASSERT_TRUE(response.has_value());
    ASSERT_TRUE(service_->ProcessReceivedMessage(response->ToBaseMessage(), 0));

    EXPECT_EQ(service_->GetState(), State::JOINING);
}

// --- JOIN_RESPONSE on its way to a sponsor ----------------------------------

// A relay whose route to the sponsor leads back to the manager returns the
// answer to it
TEST_F(JoinFrameBindingTest, ManagerDoesNotRelayItsOwnAnswerThatCameBack) {
    BecomeManager();
    GiveRouteTo(kSponsor, kManager);

    auto response = JoinResponseMessage::Create(
        kSponsor, kNodeAddress, kNetworkId, 2, Status::ACCEPTED, {},
        kNodeAddress, kJoiner, kControlSlot);
    ASSERT_TRUE(response.has_value());
    ASSERT_TRUE(service_->ProcessReceivedMessage(response->ToBaseMessage(), 0));

    EXPECT_FALSE(message_queue_->HasMessage(MessageType::JOIN_RESPONSE));
}

// Two relays that name each other as next hop towards the sponsor pass the
// answer back and forth
TEST_F(JoinFrameBindingTest, MemberRelaysAnAnswerOncePerSuperframe) {
    EnterJoining(kManager);
    ASSERT_TRUE(ReceiveJoinResponse(kManager, kNetworkId, Status::ACCEPTED));
    ASSERT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    GiveRouteTo(kSponsor, kManager);
    DrainDiscoveryQueue();

    auto relayed = [this]() {
        auto response = JoinResponseMessage::Create(
            kSponsor, kManager, kNetworkId, 2, Status::ACCEPTED, {},
            kNodeAddress, kJoiner, kControlSlot);
        EXPECT_TRUE(response.has_value());
        EXPECT_TRUE(
            service_->ProcessReceivedMessage(response->ToBaseMessage(), 0));
        return DrainDiscoveryQueue();
    };
    EXPECT_EQ(relayed(), 1);
    EXPECT_EQ(relayed(), 0);
    EXPECT_EQ(relayed(), 0);

    // The answer to the joiner's next attempt comes in a later superframe
    ASSERT_TRUE(service_->HandleSuperframeStart());
    EXPECT_EQ(relayed(), 1);
}

// The sponsor hands the answer to the joiner on the last hop
TEST_F(JoinFrameBindingTest, SponsorHandsAnAnswerOverOncePerSuperframe) {
    EnterJoining(kManager);
    ASSERT_TRUE(ReceiveJoinResponse(kManager, kNetworkId, Status::ACCEPTED));
    ASSERT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    DrainDiscoveryQueue();

    auto handed_over = [this]() {
        auto response = JoinResponseMessage::Create(
            kNodeAddress, kManager, kNetworkId, 2, Status::ACCEPTED, {},
            kNodeAddress, kJoiner, kControlSlot);
        EXPECT_TRUE(response.has_value());
        EXPECT_TRUE(
            service_->ProcessReceivedMessage(response->ToBaseMessage(), 0));
        return DrainDiscoveryQueue();
    };
    EXPECT_EQ(handed_over(), 1);
    EXPECT_EQ(handed_over(), 0);

    ASSERT_TRUE(service_->HandleSuperframeStart());
    EXPECT_EQ(handed_over(), 1);
}

TEST_F(JoinFrameBindingTest, JoinerIgnoresAcceptanceFromAnotherManager) {
    EnterJoining(kSponsor);
    const uint8_t control_slot_before = service_->GetMyControlSlotIndex();

    ASSERT_TRUE(ReceiveJoinResponse(kForeignManager, kForeignNetworkId,
                                    Status::ACCEPTED));

    EXPECT_EQ(service_->GetState(), State::JOINING);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kManager);
    EXPECT_EQ(service_->GetNetworkId(), kNetworkId);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), control_slot_before);

    // The answer of the manager that was asked still completes the join
    ASSERT_TRUE(ReceiveJoinResponse(kManager, kNetworkId, Status::ACCEPTED));
    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), kControlSlot);
}

TEST_F(JoinFrameBindingTest, JoinerIgnoresRejectionFromAnotherManager) {
    EnterJoining(kManager);

    ASSERT_TRUE(ReceiveJoinResponse(kForeignManager, kForeignNetworkId,
                                    Status::REJECTED));

    EXPECT_EQ(service_->GetState(), State::JOINING);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kManager);
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
