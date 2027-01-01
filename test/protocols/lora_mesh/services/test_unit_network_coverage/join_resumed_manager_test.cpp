/**
 * @file join_resumed_manager_test.cpp
 * @brief Join admission on a manager that resumed its network after a warm
 * restart and still holds control slot indices for the members expected back
 *
 * These tests drive one NetworkService restored from a snapshot and hand it
 * the JOIN_REQUEST frames it would receive.
 */

#include <gtest/gtest.h>

#include <memory>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/messages/loramesher/join_request_message.hpp"
#include "types/messages/loramesher/join_response_message.hpp"

#ifdef ARDUINO

TEST(JoinResumedManagerTest, SkipOnArduino) {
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

class JoinResumedManagerTest : public ::testing::Test {
   protected:
    static constexpr AddressType kManager = 0x1000;
    static constexpr uint16_t kNetworkId = 0xBEEF;
    static constexpr uint8_t kMaxNetworkNodes = 4;
    static constexpr uint8_t kDataSlots = 2;
    static constexpr uint32_t kNodeTimeoutMs = 60000;

    struct Answer {
        ResponseStatus status;
        uint8_t control_slot_index;
    };

    void SetUp() override {
        mock_ = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        ASSERT_NE(mock_, nullptr);
        mock_->SeedRandom(42);
        mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);
    }

    void TearDown() override {
        service_.reset();
        mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
    }

    /// A manager of a four-node network that restarted while its three
    /// members 0x2001, 0x2002 and 0x2003 held control slot indices 1, 2, 3
    NetworkService& ResumeManagerOfFullNetwork() {
        queue_ = std::make_shared<MessageQueueService>(10);
        superframe_ = std::make_shared<SuperframeService>();
        service_ = std::make_unique<NetworkService>(kManager, queue_,
                                                    superframe_, nullptr);
        INetworkService::NetworkConfig cfg;
        cfg.node_address = kManager;
        cfg.node_role = NodeRole::NETWORK_MANAGER;
        cfg.max_hops = 5;
        cfg.max_packet_size = 255;
        cfg.slots.default_data_slots = kDataSlots;
        cfg.slots.max_network_nodes = kMaxNetworkNodes;
        cfg.node_timeout_ms = kNodeTimeoutMs;
        EXPECT_TRUE(service_->Configure(cfg));
        EXPECT_TRUE(superframe_->StartSuperframe());

        storage::NetworkSnapshot snapshot;
        snapshot.node_address = kManager;
        snapshot.was_network_manager = true;
        snapshot.network_id = kNetworkId;
        snapshot.last_sequence = 10;
        snapshot.network_depth = 1;
        snapshot.superframe_duration_ms = 0;
        snapshot.reservations = {{0x2001, 1}, {0x2002, 2}, {0x2003, 3}};
        EXPECT_TRUE(service_->ApplySnapshot(snapshot));
        EXPECT_TRUE(service_->StartDiscovery(5000));
        EXPECT_EQ(service_->GetState(), ProtocolState::NETWORK_MANAGER);
        return *service_;
    }

    /// A direct JOIN_REQUEST from @p source and the manager's answer to it
    Answer RequestJoin(AddressType source) {
        auto request = JoinRequestMessage::Create(kManager, source, kDataSlots);
        EXPECT_TRUE(request.has_value());
        EXPECT_TRUE(
            service_->ProcessReceivedMessage(request->ToBaseMessage(), 0));
        auto queued = queue_->ExtractMessageOfType(SlotType::DISCOVERY_TX);
        EXPECT_NE(queued, nullptr);
        if (!queued) {
            return {ResponseStatus::REJECTED, 0xFF};
        }
        auto response = JoinResponseMessage::CreateFromBaseMessage(*queued);
        EXPECT_TRUE(response.has_value());
        if (!response) {
            return {ResponseStatus::REJECTED, 0xFF};
        }
        return {response->GetStatus(), response->GetControlSlotIndex()};
    }

    /// One superframe passes on the manager
    void NextSuperframe() {
        mock_->advanceTime(superframe_->GetSuperframeDuration());
        ASSERT_TRUE(service_->HandleSuperframeStart());
    }

    os::RTOSMock* mock_ = nullptr;
    std::shared_ptr<MessageQueueService> queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
};

TEST_F(JoinResumedManagerTest, NewNodeGetsNoIndexWhileEveryIndexIsHeld) {
    NetworkService& manager = ResumeManagerOfFullNetwork();

    // The manager holds index 0 and keeps 1, 2 and 3 for its members
    const Answer stranger = RequestJoin(0x2009);

    EXPECT_NE(stranger.status, ResponseStatus::ACCEPTED)
        << "Join accepted with control slot index "
        << static_cast<int>(stranger.control_slot_index) << " in a network of "
        << static_cast<int>(kMaxNetworkNodes) << " nodes";
    EXPECT_FALSE(manager.GetRoutingTable()->FindNode(0x2009));
    NextSuperframe();
    EXPECT_LE(manager.GetAllocatedControlSlots(), kMaxNetworkNodes);
}

TEST_F(JoinResumedManagerTest, MembersReturnToTheirIndicesAfterARefusedJoin) {
    ResumeManagerOfFullNetwork();
    RequestJoin(0x2009);
    NextSuperframe();

    for (uint8_t index = 1; index < kMaxNetworkNodes; index++) {
        const Answer member =
            RequestJoin(static_cast<AddressType>(0x2000 + index));
        EXPECT_EQ(member.status, ResponseStatus::ACCEPTED);
        EXPECT_EQ(member.control_slot_index, index);
        NextSuperframe();
    }
}

TEST_F(JoinResumedManagerTest, NewNodeJoinsOnceTheHeldIndicesLapse) {
    ResumeManagerOfFullNetwork();
    ASSERT_NE(RequestJoin(0x2009).status, ResponseStatus::ACCEPTED);

    // No member comes back within the node timeout
    mock_->advanceTime(kNodeTimeoutMs + 1);
    NextSuperframe();

    const Answer stranger = RequestJoin(0x2009);
    EXPECT_EQ(stranger.status, ResponseStatus::ACCEPTED);
    EXPECT_EQ(stranger.control_slot_index, 1);
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
