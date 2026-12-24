/**
 * @file join_request_forwarding_test.cpp
 * @brief Bytes of a JOIN_REQUEST that a member forwards toward the manager
 */

#include <gtest/gtest.h>

#include <memory>
#include <vector>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "security/build_options.hpp"
#include "security/memory_security_store.hpp"
#include "security/security_engine.hpp"
#include "types/messages/loramesher/join_request_message.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"
#include "types/messages/wire_version.hpp"

#ifdef ARDUINO

TEST(JoinRequestForwardingTest, SkipOnArduino) {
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

class JoinRequestForwardingTest : public ::testing::Test {
   protected:
    static constexpr AddressType kManager = 0x1000;
    static constexpr AddressType kMember = 0x2001;
    static constexpr AddressType kJoiner = 0x3003;
    static constexpr uint16_t kNetworkId = 0xBEEF;
    static constexpr uint8_t kTotalSlots = 20;
    static constexpr uint16_t kSlotMs = 1000;

    void SetUp() override {
        mock_ = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        ASSERT_NE(mock_, nullptr);
        mock_->SeedRandom(42);
        mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);
    }

    void TearDown() override {
        service_.reset();
        superframe_.reset();
        message_queue_.reset();
        mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
    }

    /// A member that joined through the manager's beacon
    void BuildMember(bool authenticated) {
        message_queue_ = std::make_shared<MessageQueueService>(10);
        superframe_ = std::make_shared<SuperframeService>();
        service_ = std::make_unique<NetworkService>(kMember, message_queue_,
                                                    superframe_, nullptr);
        INetworkService::NetworkConfig cfg;
        cfg.node_address = kMember;
        cfg.node_role = NodeRole::NODE_ONLY;
        cfg.max_hops = 5;
        cfg.max_packet_size = 255;
        cfg.slots.default_data_slots = 2;
        cfg.slots.max_network_nodes = 20;
        ASSERT_TRUE(service_->Configure(cfg));
#if LORAMESHER_ENABLE_AUTHENTICATED_MODE
        if (authenticated) {
            constexpr security::Key128 key = {
                0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
                0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F};
            auto engine = std::make_shared<security::SecurityEngine>(
                kMember, std::make_shared<security::MemorySecurityStore>());
            ASSERT_TRUE(engine->Init(key));
            service_->SetSecurityEngine(engine);
        }
#endif

        ASSERT_TRUE(superframe_->StartSuperframe());
        ASSERT_TRUE(service_->StartDiscovery(5000));
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, kManager, kNetworkId, kTotalSlots, kSlotMs, kManager, 0, 2,
            3);
        ASSERT_TRUE(beacon.has_value());
        if (authenticated) {
            beacon->SetVersioned(wire::MakeVerFlags(wire::kWireVersion, 0),
                                 cfg.slots.Sanitized().ConfigHash());
            beacon->SetNetTime(security::MakeNetTime(1, 3));
        }
        ASSERT_TRUE(service_->ProcessReceivedMessage(beacon->ToBaseMessage(),
                                                     GetRTOS().getTickCount()));
        ASSERT_EQ(service_->GetState(), ProtocolState::JOINING);
        auto response = JoinResponseMessage::Create(
            kMember, kManager, kNetworkId, 2,
            JoinResponseHeader::ResponseStatus::ACCEPTED, {}, kMember, 0, 2);
        ASSERT_TRUE(response.has_value());
        ASSERT_TRUE(
            service_->ProcessReceivedMessage(response->ToBaseMessage(), 0));
        ASSERT_EQ(service_->GetState(), ProtocolState::NORMAL_OPERATION);
        message_queue_->ClearAllQueues();
    }

    /// Hands the member a first-hop JOIN_REQUEST that names it as sponsor,
    /// with @p info after its fields, and returns the frame it forwards
    std::vector<uint8_t> ForwardedRequest(const std::vector<uint8_t>& info) {
        auto request = JoinRequestMessage::Create(kManager, kJoiner, 2, info,
                                                  kMember, kMember);
        EXPECT_TRUE(request.has_value());
        EXPECT_TRUE(
            service_->ProcessReceivedMessage(request->ToBaseMessage(), 0));
        auto forwarded =
            message_queue_->ExtractMessageOfType(SlotType::DISCOVERY_TX);
        if (!forwarded) {
            ADD_FAILURE() << "no JOIN_REQUEST was forwarded";
            return {};
        }
        EXPECT_EQ(forwarded->GetType(), MessageType::JOIN_REQUEST);
        auto bytes = forwarded->Serialize();
        EXPECT_TRUE(bytes.has_value());
        return bytes ? *bytes : std::vector<uint8_t>{};
    }

    os::RTOSMock* mock_ = nullptr;
    std::shared_ptr<MessageQueueService> message_queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
};

/**
 * Mode off. The forwarded JOIN_REQUEST has the 12 bytes of release 3.0.0:
 * bytes that follow the fields of the request it heard are not forwarded.
 */
TEST_F(JoinRequestForwardingTest, ModeOffForwardsNoBytesAfterTheFields) {
    BuildMember(false);
    const std::vector<uint8_t> with_extra =
        ForwardedRequest({0xAA, 0xBB, 0xCC, 0xDD});
    const std::vector<uint8_t> expected = {
        0x00, 0x10,  // destination: the manager
        0x03, 0x30,  // source: the joining node
        0x42,        // JOIN_REQUEST
        0x06,        // payload size
        0x02,        // requested slots
        0x00, 0x10,  // next hop: the manager
        0x01, 0x20,  // sponsor: this member
        0x01,        // hop count
    };
    EXPECT_EQ(with_extra, expected);

    const std::vector<uint8_t> without_extra = ForwardedRequest({});
    EXPECT_EQ(with_extra, without_extra);
}

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE
/**
 * Authenticated mode. The 4 bytes of the challenge travel with the request.
 */
TEST_F(JoinRequestForwardingTest, AuthenticatedModeForwardsTheChallenge) {
    BuildMember(true);
    const std::vector<uint8_t> forwarded =
        ForwardedRequest({0xAA, 0xBB, 0xCC, 0xDD});
    ASSERT_EQ(forwarded.size(), 16u);
    EXPECT_EQ(std::vector<uint8_t>(forwarded.end() - 4, forwarded.end()),
              (std::vector<uint8_t>{0xAA, 0xBB, 0xCC, 0xDD}));
}
#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
