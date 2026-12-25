/**
 * @file control_index_dropped_test.cpp
 * @brief A member whose control slot index lies outside the control band
 *        the manager announces, and a manager whose routing entry of a
 *        member times out
 *
 * A member transmits its routing frames in the control slot of its index.
 * The manager announces the number of control slots in the sync beacon. The
 * member tests feed beacons to a joined NetworkService, the manager tests
 * let the routing entry of a member expire and read the beacon the manager
 * queues.
 */

#include <gtest/gtest.h>

#include <memory>

#include "os/os_port.hpp"
#include "os/rtos_mock.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/configurations/protocol_configuration.hpp"
#include "types/messages/loramesher/join_request_message.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"

#ifdef ARDUINO

TEST(ControlIndexDroppedTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

class ControlIndexDroppedTest : public ::testing::Test {
   protected:
    static constexpr AddressType kNodeAddress = 0x1001;
    static constexpr AddressType kManager = 0x2000;
    static constexpr AddressType kJoiner = 0x4004;
    static constexpr AddressType kOtherJoiner = 0x5005;
    static constexpr uint16_t kNetworkId = 0xABCD;
    static constexpr uint8_t kTotalSlots = 20;
    static constexpr uint16_t kSlotDurationMs = 1000;
    static constexpr uint32_t kSuperframeMs = kTotalSlots * kSlotDurationMs;
    static constexpr uint8_t kControlSlot = 3;
    static constexpr uint32_t kRouteTimeoutMs = 180000;
    static constexpr uint32_t kNodeTimeoutMs = 300000;

    using State = INetworkService::ProtocolState;
    using Status = JoinResponseHeader::ResponseStatus;
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

    void SetUp() override {
        mock_ = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        ASSERT_NE(mock_, nullptr);
        mock_->SeedRandom(42);
        mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);

        message_queue_ = std::make_shared<MessageQueueService>(10);
        superframe_ = std::make_shared<SuperframeService>();
        service_ = std::make_unique<NetworkService>(
            kNodeAddress, message_queue_, superframe_, nullptr);

        INetworkService::NetworkConfig cfg;
        cfg.node_address = kNodeAddress;
        cfg.route_timeout_ms = kRouteTimeoutMs;
        cfg.node_timeout_ms = kNodeTimeoutMs;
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
        mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
    }

    /// A beacon of kManager that announces @p control_slots control slots,
    /// one superframe after the previous one
    void HearBeacon(uint8_t control_slots) {
        mock_->advanceTime(kSuperframeMs);
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, kManager, kNetworkId, kTotalSlots, kSlotDurationMs,
            kManager, 0, 1, control_slots);
        ASSERT_TRUE(beacon.has_value());
        ASSERT_TRUE(service_->ProcessReceivedMessage(beacon->ToBaseMessage(),
                                                     GetRTOS().getTickCount()));
    }

    /// Join kManager's network and receive control slot index kControlSlot
    void JoinAsMember() {
        service_->StartDiscovery(5000);
        HearBeacon(kControlSlot + 1);
        ASSERT_EQ(service_->GetState(), State::JOINING);
        auto response = JoinResponseMessage::Create(
            kNodeAddress, kManager, kNetworkId, 2, Status::ACCEPTED, {},
            kNodeAddress, 0, kControlSlot);
        ASSERT_TRUE(response.has_value());
        ASSERT_TRUE(
            service_->ProcessReceivedMessage(response->ToBaseMessage(), 0));
        ASSERT_EQ(service_->GetState(), State::NORMAL_OPERATION);
        ASSERT_EQ(service_->GetMyControlSlotIndex(), kControlSlot);
    }

    void BecomeManager() {
        ASSERT_TRUE(superframe_->StartSuperframe());
        Result created = service_->CreateNetwork();
        ASSERT_TRUE(created) << created.GetErrorMessage();
        ASSERT_EQ(service_->GetState(), State::NETWORK_MANAGER);
    }

    /// A join request of @p joiner heard by the manager. Returns the control
    /// slot index of the answer, 0xFF if there is none.
    uint8_t Admit(AddressType joiner) {
        auto request = JoinRequestMessage::Create(kNodeAddress, joiner, 2, {},
                                                  kNodeAddress, kNodeAddress);
        EXPECT_TRUE(request.has_value());
        EXPECT_TRUE(
            service_->ProcessReceivedMessage(request->ToBaseMessage(), 0));
        auto queued =
            message_queue_->ExtractMessageOfType(SlotType::DISCOVERY_TX);
        if (!queued) {
            return 0xFF;
        }
        auto response = JoinResponseMessage::CreateFromBaseMessage(*queued);
        return response ? response->GetControlSlotIndex() : 0xFF;
    }

    /// Control slots in the beacon of the next superframe
    int AnnouncedControlSlots() {
        EXPECT_TRUE(service_->HandleSuperframeStart());
        EXPECT_TRUE(service_->UpdateSlotTable());
        EXPECT_TRUE(service_->SendSyncBeacon());
        auto queued =
            message_queue_->ExtractMessageOfType(SlotType::SYNC_BEACON_TX);
        if (!queued) {
            ADD_FAILURE() << "no sync beacon queued";
            return -1;
        }
        auto beacon = SyncBeaconMessage::CreateFromBaseMessage(*queued);
        if (!beacon) {
            ADD_FAILURE() << "queued frame is not a sync beacon";
            return -1;
        }
        return beacon->GetNodeCount();
    }

    /// Superframe starts over @p ms without a frame from any member
    void RunSilent(uint32_t ms) {
        for (uint32_t passed = 0; passed < ms; passed += kSuperframeMs) {
            mock_->advanceTime(kSuperframeMs);
            ASSERT_TRUE(service_->HandleSuperframeStart());
        }
    }

    /// Silent superframes until the manager has removed the routing entry
    /// of @p node. Returns the time that took, 0 if it never happened.
    uint32_t RunUntilRemoved(AddressType node) {
        for (uint32_t passed = kSuperframeMs; passed < 8 * kNodeTimeoutMs;
             passed += kSuperframeMs) {
            mock_->advanceTime(kSuperframeMs);
            EXPECT_TRUE(service_->HandleSuperframeStart());
            if (!service_->IsNodeInNetwork(node)) {
                return passed;
            }
        }
        return 0;
    }

    os::RTOSMock* mock_ = nullptr;
    std::shared_ptr<MessageQueueService> message_queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
};

// --- Member ------------------------------------------------------------------

TEST_F(ControlIndexDroppedTest, MemberInsideTheControlBandStaysJoined) {
    JoinAsMember();

    for (int beacon = 0; beacon < 6; beacon++) {
        HearBeacon(kControlSlot + 1);
    }

    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), kControlSlot);
}

// The manager announces as many control slots as the index of this member:
// the member has no slot to send its routing frames in.
TEST_F(ControlIndexDroppedTest, MemberOutsideTheControlBandJoinsAgain) {
    JoinAsMember();

    HearBeacon(kControlSlot);
    HearBeacon(kControlSlot);
    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), kControlSlot);

    HearBeacon(kControlSlot);
    EXPECT_EQ(service_->GetState(), State::JOINING);
    EXPECT_EQ(service_->GetControlSlotRejoins(), 1u);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), 0xFF);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kManager);
}

TEST_F(ControlIndexDroppedTest, ControlBandThatGrowsBackKeepsTheMember) {
    JoinAsMember();

    for (int round = 0; round < 4; round++) {
        HearBeacon(kControlSlot);
        HearBeacon(kControlSlot);
        HearBeacon(kControlSlot + 1);
    }

    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), kControlSlot);
}

// --- Manager -----------------------------------------------------------------

// The routing entry of the member with the highest index is not refreshed.
// The member may still be there: its index and its control slot stay for
// one more node timeout.
TEST_F(ControlIndexDroppedTest, ManagerKeepsTheControlSlotOfAnExpiredEntry) {
    BecomeManager();
    ASSERT_EQ(Admit(kJoiner), 1);
    ASSERT_EQ(AnnouncedControlSlots(), 2);

    ASSERT_NE(RunUntilRemoved(kJoiner), 0u);

    EXPECT_EQ(AnnouncedControlSlots(), 2);
    // Another node does not get the index
    EXPECT_EQ(Admit(kOtherJoiner), 2);
    // The member itself gets it back
    EXPECT_EQ(Admit(kJoiner), 1);
}

TEST_F(ControlIndexDroppedTest, ManagerFreesTheControlSlotAfterTheHold) {
    BecomeManager();
    ASSERT_EQ(Admit(kJoiner), 1);
    ASSERT_EQ(AnnouncedControlSlots(), 2);

    const uint32_t removed_after = RunUntilRemoved(kJoiner);
    ASSERT_NE(removed_after, 0u);
    EXPECT_EQ(AnnouncedControlSlots(), 2);
    RunSilent(removed_after + 2 * kCleanupIntervalMs);

    EXPECT_EQ(AnnouncedControlSlots(), 1);
    EXPECT_EQ(Admit(kOtherJoiner), 1);
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
