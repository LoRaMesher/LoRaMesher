/**
 * @file ready_after_join_test.cpp
 * @brief Readiness of a new member in its first superframe
 *
 * Each test drives one NetworkService with received frames on a virtual
 * clock.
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

TEST(ReadyAfterJoinTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

#include "os/rtos_mock.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

class ReadyAfterJoinTest : public ::testing::Test {
   protected:
    using State = INetworkService::ProtocolState;

    static constexpr AddressType kNode = 0x0A50;
    static constexpr AddressType kManager = 0x0A02;
    static constexpr uint16_t kNetwork = 0xA0A0;
    static constexpr uint32_t kSuperframeMs = 20000;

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

    void MakeNode(AddressType address, NodeRole role) {
        queue_ = std::make_shared<MessageQueueService>(10);
        superframe_ = std::make_shared<SuperframeService>();
        service_ = std::make_unique<NetworkService>(address, queue_,
                                                    superframe_, nullptr);
        INetworkService::NetworkConfig cfg;
        cfg.node_address = address;
        cfg.node_role = role;
        cfg.max_hops = 5;
        cfg.max_packet_size = 255;
        cfg.slots.default_data_slots = 2;
        cfg.slots.max_network_nodes = 20;
        ASSERT_TRUE(service_->Configure(cfg));
        ASSERT_TRUE(superframe_->StartSuperframe());
    }

    void HearBeacon() {
        mock_->advanceTime(kSuperframeMs);
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, kManager, kNetwork, 20, 1000, kManager, 0, 1, 2);
        ASSERT_TRUE(beacon.has_value());
        Result r = service_->ProcessReceivedMessage(beacon->ToBaseMessage(),
                                                    GetRTOS().getTickCount());
        EXPECT_TRUE(r) << r.GetErrorMessage();
    }

    /// Take kNode from DISCOVERY into the network of kManager
    void JoinAsMember() {
        MakeNode(kNode, NodeRole::NODE_ONLY);
        ASSERT_TRUE(service_->StartDiscovery(5000));
        HearBeacon();
        ASSERT_EQ(service_->GetState(), State::JOINING);
        auto response = JoinResponseMessage::Create(
            kNode, kManager, kNetwork, 2, JoinResponseHeader::ACCEPTED, {},
            kNode, 0, 3);
        ASSERT_TRUE(response.has_value());
        ASSERT_TRUE(service_->ProcessReceivedMessage(response->ToBaseMessage(),
                                                     GetRTOS().getTickCount()));
        ASSERT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    }

    os::RTOSMock* mock_ = nullptr;
    std::shared_ptr<MessageQueueService> queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
};

TEST_F(ReadyAfterJoinTest, NewMemberAnnouncesUntilItsSecondBeacon) {
    JoinAsMember();
    EXPECT_TRUE(service_->IsAnnouncingJoin());

    HearBeacon();
    EXPECT_TRUE(service_->IsAnnouncingJoin())
        << "the neighbours rebuild their schedule at the next beacon";

    HearBeacon();
    EXPECT_FALSE(service_->IsAnnouncingJoin());
}

TEST_F(ReadyAfterJoinTest, NodeOutsideANetworkIsNotAnnouncing) {
    MakeNode(kNode, NodeRole::NODE_ONLY);
    ASSERT_TRUE(service_->StartDiscovery(5000));
    EXPECT_FALSE(service_->IsAnnouncingJoin());
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
