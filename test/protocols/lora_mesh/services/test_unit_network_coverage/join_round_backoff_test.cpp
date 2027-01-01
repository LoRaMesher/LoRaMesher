/**
 * @file join_round_backoff_test.cpp
 * @brief Pauses between the join rounds of a node that is not admitted
 *
 * Each test drives one NetworkService with sync beacons and join responses
 * as received frames, on a virtual clock.
 */

#include <gtest/gtest.h>

#include <memory>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"

#ifdef ARDUINO

TEST(JoinRoundBackoffTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

#include "os/rtos_mock.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

class JoinRoundBackoffTest : public ::testing::Test {
   protected:
    using State = INetworkService::ProtocolState;
    using Status = JoinResponseHeader::ResponseStatus;

    static constexpr AddressType kNode = 0x0A50;
    static constexpr AddressType kManager = 0x0A02;
    static constexpr AddressType kOtherManager = 0x0B02;
    static constexpr uint16_t kNetwork = 0xA0A0;
    static constexpr uint16_t kOtherNetwork = 0xB0B0;
    /// Superframe the beacons announce: 20 slots of 1000 ms
    static constexpr uint32_t kSuperframeMs = 20000;
    static constexpr uint32_t kDiscoveryTimeoutMs = 5000;

    void SetUp() override {
        mock_ = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        ASSERT_NE(mock_, nullptr);
        mock_->SeedRandom(42);
        mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);
    }

    void TearDown() override {
        service_.reset();
        if (superframe_) {
            superframe_->StopSuperframe();
        }
        mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
    }

    void MakeNode(NodeRole role) {
        queue_ = std::make_shared<MessageQueueService>(10);
        superframe_ = std::make_shared<SuperframeService>();
        service_ = std::make_unique<NetworkService>(kNode, queue_, superframe_,
                                                    nullptr);
        INetworkService::NetworkConfig cfg;
        cfg.node_address = kNode;
        cfg.node_role = role;
        cfg.max_hops = 5;
        cfg.max_packet_size = 255;
        cfg.slots.default_data_slots = 2;
        cfg.slots.max_network_nodes = 20;
        ASSERT_TRUE(service_->Configure(cfg));
        ASSERT_TRUE(superframe_->StartSuperframe());
        ASSERT_TRUE(service_->StartDiscovery(kDiscoveryTimeoutMs));
        ASSERT_EQ(service_->GetState(), State::DISCOVERY);
    }

    /// Deliver a beacon of @p network_id sent by @p manager, a superframe
    /// after the last frame
    void HearBeacon(uint16_t network_id, AddressType manager) {
        mock_->advanceTime(kSuperframeMs);
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, manager, network_id, 20, 1000, manager, 0, 1, 2);
        ASSERT_TRUE(beacon.has_value());
        Result r = service_->ProcessReceivedMessage(beacon->ToBaseMessage(),
                                                    GetRTOS().getTickCount());
        EXPECT_TRUE(r) << r.GetErrorMessage();
    }

    void HearJoinResponse(Status status) {
        auto response = JoinResponseMessage::Create(kNode, kManager, kNetwork,
                                                    2, status, {}, kNode, 0, 3);
        ASSERT_TRUE(response.has_value());
        Result r = service_->ProcessReceivedMessage(response->ToBaseMessage(),
                                                    GetRTOS().getTickCount());
        EXPECT_TRUE(r) << r.GetErrorMessage();
    }

    /// One join round with network kNetwork that ends with a rejection,
    /// followed by the restart of discovery the protocol task does
    void FailOneRound() {
        HearBeacon(kNetwork, kManager);
        ASSERT_EQ(service_->GetState(), State::JOINING);
        HearJoinResponse(Status::REJECTED);
        ASSERT_EQ(service_->GetState(), State::FAULT_RECOVERY);
        Result r = service_->StartDiscovery(kDiscoveryTimeoutMs);
        ASSERT_TRUE(r) << r.GetErrorMessage();
        ASSERT_EQ(service_->GetState(), State::DISCOVERY);
    }

    os::RTOSMock* mock_ = nullptr;
    std::shared_ptr<MessageQueueService> queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
};

TEST_F(JoinRoundBackoffTest, RejectedNodeWaitsBeforeTheNextRound) {
    MakeNode(NodeRole::NODE_ONLY);
    FailOneRound();
    EXPECT_EQ(service_->GetFailedJoinRounds(), 1u);
    EXPECT_FALSE(service_->IsJoinSuspended());

    // The pause after the first round is 2 superframes
    HearBeacon(kNetwork, kManager);
    EXPECT_EQ(service_->GetState(), State::DISCOVERY)
        << "a beacon one superframe after the rejection started a round";

    HearBeacon(kNetwork, kManager);
    EXPECT_EQ(service_->GetState(), State::JOINING);
}

TEST_F(JoinRoundBackoffTest, PauseGrowsWithEveryFailedRound) {
    MakeNode(NodeRole::NODE_ONLY);
    FailOneRound();
    HearBeacon(kNetwork, kManager);
    ASSERT_EQ(service_->GetState(), State::DISCOVERY);
    FailOneRound();
    ASSERT_EQ(service_->GetFailedJoinRounds(), 2u);

    // The pause after the second round is 4 superframes
    for (int superframe = 1; superframe < 4; ++superframe) {
        HearBeacon(kNetwork, kManager);
        ASSERT_EQ(service_->GetState(), State::DISCOVERY)
            << "round started " << superframe
            << " superframes after the second rejection";
    }
    HearBeacon(kNetwork, kManager);
    EXPECT_EQ(service_->GetState(), State::JOINING);
}

TEST_F(JoinRoundBackoffTest, UnansweredRoundCountsLikeARejection) {
    MakeNode(NodeRole::NODE_ONLY);
    HearBeacon(kNetwork, kManager);
    ASSERT_EQ(service_->GetState(), State::JOINING);

    mock_->advanceTime(service_->GetJoinTimeout() + 1);
    ASSERT_TRUE(service_->PerformJoining(service_->GetJoinTimeout()));

    EXPECT_EQ(service_->GetState(), State::FAULT_RECOVERY);
    EXPECT_EQ(service_->GetFailedJoinRounds(), 1u);
}

TEST_F(JoinRoundBackoffTest, AnotherNetworkIsJoinedDuringThePause) {
    MakeNode(NodeRole::NODE_ONLY);
    FailOneRound();

    HearBeacon(kOtherNetwork, kOtherManager);

    EXPECT_EQ(service_->GetState(), State::JOINING);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kOtherManager);
}

TEST_F(JoinRoundBackoffTest, AdmissionForgetsTheFailedRounds) {
    MakeNode(NodeRole::NODE_ONLY);
    FailOneRound();
    HearBeacon(kNetwork, kManager);
    HearBeacon(kNetwork, kManager);
    ASSERT_EQ(service_->GetState(), State::JOINING);

    HearJoinResponse(Status::ACCEPTED);

    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(service_->GetFailedJoinRounds(), 0u);
}

TEST_F(JoinRoundBackoffTest, RetryLaterIsNotAFailedRound) {
    MakeNode(NodeRole::NODE_ONLY);
    HearBeacon(kNetwork, kManager);
    ASSERT_EQ(service_->GetState(), State::JOINING);

    HearJoinResponse(Status::RETRY_LATER);

    EXPECT_EQ(service_->GetState(), State::JOINING);
    EXPECT_EQ(service_->GetFailedJoinRounds(), 0u);
}

TEST_F(JoinRoundBackoffTest, NodeOnlyGivesUpAfterThreeRoundsAndReportsIt) {
    MakeNode(NodeRole::NODE_ONLY);
    FailOneRound();
    HearBeacon(kNetwork, kManager);
    FailOneRound();
    for (int i = 0; i < 3; ++i) {
        HearBeacon(kNetwork, kManager);
    }
    FailOneRound();

    EXPECT_TRUE(service_->IsJoinSuspended());
    EXPECT_EQ(service_->GetFailedJoinRounds(), 3u);

    // No round for 256 superframes, then one more
    for (int superframe = 1; superframe < 256; ++superframe) {
        HearBeacon(kNetwork, kManager);
        ASSERT_EQ(service_->GetState(), State::DISCOVERY)
            << "round started " << superframe
            << " superframes after the node gave up";
        ASSERT_TRUE(service_->PerformDiscovery(kDiscoveryTimeoutMs));
    }
    EXPECT_EQ(service_->GetState(), State::DISCOVERY);
    HearBeacon(kNetwork, kManager);
    EXPECT_EQ(service_->GetState(), State::JOINING);
}

TEST_F(JoinRoundBackoffTest, AutoNodeKeepsDiscoveringThroughAPause) {
    MakeNode(NodeRole::AUTO);
    FailOneRound();

    // The discovery timeout runs out inside the pause of 2 superframes
    mock_->advanceTime(kSuperframeMs);
    ASSERT_GT(kSuperframeMs, kDiscoveryTimeoutMs);
    ASSERT_TRUE(service_->PerformDiscovery(kDiscoveryTimeoutMs));

    EXPECT_EQ(service_->GetState(), State::DISCOVERY)
        << "the node created a network between two join rounds";
}

TEST_F(JoinRoundBackoffTest, AutoNodeCreatesItsOwnNetworkAfterThreeRounds) {
    MakeNode(NodeRole::AUTO);
    FailOneRound();
    HearBeacon(kNetwork, kManager);
    FailOneRound();
    for (int i = 0; i < 3; ++i) {
        HearBeacon(kNetwork, kManager);
    }
    FailOneRound();
    ASSERT_TRUE(service_->IsJoinSuspended());

    HearBeacon(kNetwork, kManager);
    ASSERT_EQ(service_->GetState(), State::DISCOVERY);
    mock_->advanceTime(kDiscoveryTimeoutMs + 1000);
    ASSERT_TRUE(service_->PerformDiscovery(kDiscoveryTimeoutMs));

    EXPECT_EQ(service_->GetState(), State::NETWORK_MANAGER);
    EXPECT_NE(service_->GetNetworkId(), kNetwork)
        << "the node manages a network with the id of the one that refused "
           "it";
    EXPECT_NE(service_->GetNetworkId(), 0u);
    EXPECT_FALSE(service_->IsJoinSuspended());
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
