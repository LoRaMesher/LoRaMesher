/**
 * @file discovery_frames_test.cpp
 * @brief Which received frames end DISCOVERY
 *
 * A node in DISCOVERY is handed one frame of each type through
 * ProcessReceivedMessage(). Only a SYNC_BEACON moves it to JOINING; every
 * other frame of a running network leaves it in DISCOVERY.
 */

#include <gtest/gtest.h>
#include <memory>
#include <vector>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/messages/loramesher/data_message.hpp"
#include "types/messages/loramesher/join_request_message.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/nm_claim_message.hpp"
#include "types/messages/loramesher/routing_table_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"

#ifdef ARDUINO

TEST(DiscoveryFramesTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

class DiscoveryFramesTest : public ::testing::Test {
   protected:
    static constexpr AddressType kNodeAddress = 0x1001;
    static constexpr AddressType kManager = 0x2000;
    static constexpr AddressType kMember = 0x3003;
    static constexpr uint16_t kNetworkId = 0xABCD;

    void SetUp() override {
        message_queue_ = std::make_shared<MessageQueueService>(10);
        superframe_ = std::make_shared<SuperframeService>();
        service_ = std::make_unique<NetworkService>(
            kNodeAddress, message_queue_, superframe_, nullptr);

        INetworkService::NetworkConfig cfg;
        cfg.node_address = kNodeAddress;
        cfg.hello_interval_ms = 1000;
        cfg.route_timeout_ms = 5000;
        cfg.node_timeout_ms = 10000;
        cfg.max_hops = 5;
        cfg.max_packet_size = 255;
        cfg.default_data_slots = 2;
        cfg.max_network_nodes = 20;
        ASSERT_TRUE(service_->Configure(cfg));

        ASSERT_TRUE(superframe_->StartSuperframe());
        ASSERT_TRUE(service_->StartDiscovery(5000));
        ASSERT_EQ(service_->GetState(),
                  INetworkService::ProtocolState::DISCOVERY);
    }

    void TearDown() override {
        superframe_->StopSuperframe();
        service_.reset();
        superframe_.reset();
        message_queue_.reset();
    }

    INetworkService::ProtocolState StateAfter(const BaseMessage& message) {
        (void)service_->ProcessReceivedMessage(message,
                                               GetRTOS().getTickCount());
        return service_->GetState();
    }

    std::shared_ptr<MessageQueueService> message_queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
};

TEST_F(DiscoveryFramesTest, RoutingTableFromManagerKeepsDiscovery) {
    std::vector<RoutingTableEntry> entries{
        RoutingTableEntry(kMember, 1, 200, 2)};
    auto routing = RoutingTableMessage::Create(0xFFFF, kManager, kManager, 1,
                                               entries, 0, 2, 0);
    ASSERT_TRUE(routing.has_value());

    EXPECT_EQ(StateAfter(routing->ToBaseMessage()),
              INetworkService::ProtocolState::DISCOVERY);
    EXPECT_FALSE(service_->IsNetworkFound());
}

TEST_F(DiscoveryFramesTest, RoutingTableFromMemberKeepsDiscovery) {
    std::vector<RoutingTableEntry> entries{
        RoutingTableEntry(kManager, 1, 200, 2)};
    auto routing = RoutingTableMessage::Create(0xFFFF, kMember, kManager, 1,
                                               entries, 0, 2, 1);
    ASSERT_TRUE(routing.has_value());

    EXPECT_EQ(StateAfter(routing->ToBaseMessage()),
              INetworkService::ProtocolState::DISCOVERY);
    EXPECT_FALSE(service_->IsNetworkFound());
}

TEST_F(DiscoveryFramesTest, NMClaimKeepsDiscovery) {
    auto claim = NMClaimMessage::Create(kManager, 10, 3, kNetworkId);
    ASSERT_TRUE(claim.has_value());

    EXPECT_EQ(StateAfter(claim->ToBaseMessage()),
              INetworkService::ProtocolState::DISCOVERY);
    EXPECT_FALSE(service_->IsNetworkFound());
}

TEST_F(DiscoveryFramesTest, DataFramesKeepDiscovery) {
    const std::vector<uint8_t> payload{1, 2, 3};
    for (MessageType type : {MessageType::DATA, MessageType::DATA_RELIABLE}) {
        auto data = DataMessage::Create(kNodeAddress, kMember, kNodeAddress,
                                        payload, 3, 1, type);
        ASSERT_TRUE(data.has_value());
        EXPECT_EQ(StateAfter(data->ToBaseMessage()),
                  INetworkService::ProtocolState::DISCOVERY)
            << "frame type " << static_cast<int>(type);
    }

    auto broadcast = BaseMessage::Create(0xFFFF, kMember,
                                         MessageType::DATA_BROADCAST, payload);
    ASSERT_TRUE(broadcast.has_value());
    EXPECT_EQ(StateAfter(*broadcast),
              INetworkService::ProtocolState::DISCOVERY);
    EXPECT_FALSE(service_->IsNetworkFound());
}

TEST_F(DiscoveryFramesTest, JoinFramesOfOtherNodesKeepDiscovery) {
    auto request =
        JoinRequestMessage::Create(kManager, kMember, 2, {}, kManager, 0);
    ASSERT_TRUE(request.has_value());
    EXPECT_EQ(StateAfter(request->ToBaseMessage()),
              INetworkService::ProtocolState::DISCOVERY);

    auto response = JoinResponseMessage::Create(
        kMember, kManager, kNetworkId, 2,
        JoinResponseHeader::ResponseStatus::ACCEPTED, {}, kMember, 0, 1);
    ASSERT_TRUE(response.has_value());
    EXPECT_EQ(StateAfter(response->ToBaseMessage()),
              INetworkService::ProtocolState::DISCOVERY);
    EXPECT_FALSE(service_->IsNetworkFound());
}

TEST_F(DiscoveryFramesTest, SyncBeaconStartsJoining) {
    auto beacon = SyncBeaconMessage::CreateOriginal(
        0xFFFF, kManager, kNetworkId, 20, 1000, kManager, 0, 3, 1);
    ASSERT_TRUE(beacon.has_value());

    EXPECT_EQ(StateAfter(beacon->ToBaseMessage()),
              INetworkService::ProtocolState::JOINING);
    EXPECT_TRUE(service_->IsNetworkFound());
}

TEST_F(DiscoveryFramesTest, ForwardedSyncBeaconStartsJoining) {
    auto original = SyncBeaconMessage::CreateOriginal(
        0xFFFF, kManager, kNetworkId, 20, 1000, kManager, 0, 3, 2);
    ASSERT_TRUE(original.has_value());
    auto forwarded = original->CreateForwardedBeacon(kMember, 0, 0);
    ASSERT_TRUE(forwarded.has_value());

    EXPECT_EQ(StateAfter(forwarded->ToBaseMessage()),
              INetworkService::ProtocolState::JOINING);
    EXPECT_TRUE(service_->IsNetworkFound());
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
