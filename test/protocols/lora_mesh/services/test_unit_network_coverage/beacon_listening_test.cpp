/**
 * @file beacon_listening_test.cpp
 * @brief How wide a member listens for the sync beacon after it missed one
 *
 * A member sleeps in the slots that are not its own. When sync beacons stay
 * away it first listens in every sync slot, and then in every slot it would
 * sleep in. A member that has joined and has not heard a beacon since does
 * so from the first missed beacon. The tests count the slots a member still
 * sleeps in.
 */

#include <gtest/gtest.h>

#include <memory>
#include <vector>

#include "os/os_port.hpp"
#include "os/rtos_mock.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"

#ifdef ARDUINO

TEST(BeaconListeningTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

class BeaconListeningTest : public ::testing::Test {
   protected:
    static constexpr AddressType kNodeAddress = 0x1001;
    static constexpr AddressType kManager = 0x2000;
    static constexpr AddressType kSponsor = 0x3003;
    static constexpr uint16_t kNetworkId = 0xABCD;
    static constexpr uint8_t kTotalSlots = 40;
    static constexpr uint16_t kSlotDurationMs = 1000;
    static constexpr uint32_t kSuperframeMs = kTotalSlots * kSlotDurationMs;
    static constexpr uint8_t kControlSlots = 4;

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

    /// The beacon of kManager forwarded by the sponsor, one hop out
    void HearBeacon() {
        auto original = SyncBeaconMessage::CreateOriginal(
            0xFFFF, kManager, kNetworkId, kTotalSlots, kSlotDurationMs,
            kManager, 0, 3, kControlSlots);
        ASSERT_TRUE(original.has_value());
        auto beacon = original->CreateForwardedBeacon(kSponsor, 0, 0);
        ASSERT_TRUE(beacon.has_value());
        ASSERT_TRUE(service_->ProcessReceivedMessage(beacon->ToBaseMessage(),
                                                     GetRTOS().getTickCount()));
    }

    void Join() {
        service_->StartDiscovery(5000);
        HearBeacon();
        ASSERT_EQ(service_->GetState(), State::JOINING);
        auto response = JoinResponseMessage::Create(
            kNodeAddress, kManager, kNetworkId, 2, Status::ACCEPTED, {},
            kNodeAddress, 0, 3);
        ASSERT_TRUE(response.has_value());
        ASSERT_TRUE(
            service_->ProcessReceivedMessage(response->ToBaseMessage(), 0));
        ASSERT_EQ(service_->GetState(), State::NORMAL_OPERATION);
        // The superframe of the join ends
        ASSERT_TRUE(service_->HandleSuperframeStart());
        mock_->advanceTime(kSuperframeMs);
    }

    /// One superframe with or without its sync beacon
    void SuperframePasses(bool with_beacon) {
        ASSERT_TRUE(service_->HandleSuperframeStart());
        mock_->advanceTime(kSlotDurationMs);
        if (with_beacon) {
            HearBeacon();
        }
        mock_->advanceTime(kSuperframeMs - kSlotDurationMs);
    }

    size_t SlotsOfType(SlotType type) {
        size_t count = 0;
        for (const auto& slot : service_->GetSlotTable()) {
            count += slot.type == type ? 1 : 0;
        }
        return count;
    }

    os::RTOSMock* mock_ = nullptr;
    std::shared_ptr<MessageQueueService> message_queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
};

// The superframe after the join ends without a beacon. The member cannot
// know the superframe length its own join led to, so it listens in every
// slot it would sleep in.
TEST_F(BeaconListeningTest, JoinerWithoutABeaconListensInEverySlot) {
    Join();
    SuperframePasses(false);
    ASSERT_GT(SlotsOfType(SlotType::SLEEP), 0u);

    ASSERT_TRUE(service_->HandleSuperframeStart());

    EXPECT_EQ(service_->GetMissedSyncBeaconCount(), 1);
    EXPECT_EQ(SlotsOfType(SlotType::SLEEP), 0u);

    // The beacon brings the usual table back
    mock_->advanceTime(kSuperframeMs / 2);
    HearBeacon();
    EXPECT_GT(SlotsOfType(SlotType::SLEEP), 0u);
}

// A member that has heard beacons since its join widens its listening in
// steps: nothing after one missed beacon, the sync slots after two, every
// slot it would sleep in after three.
TEST_F(BeaconListeningTest, SettledMemberWidensItsListeningInSteps) {
    Join();
    SuperframePasses(true);
    SuperframePasses(true);
    const size_t asleep = SlotsOfType(SlotType::SLEEP);
    ASSERT_GT(asleep, 0u);

    SuperframePasses(false);
    ASSERT_TRUE(service_->HandleSuperframeStart());
    ASSERT_EQ(service_->GetMissedSyncBeaconCount(), 1);
    EXPECT_EQ(SlotsOfType(SlotType::SLEEP), asleep);

    mock_->advanceTime(kSuperframeMs);
    ASSERT_TRUE(service_->HandleSuperframeStart());
    ASSERT_EQ(service_->GetMissedSyncBeaconCount(), 2);
    EXPECT_GT(SlotsOfType(SlotType::SLEEP), 0u);

    mock_->advanceTime(kSuperframeMs);
    ASSERT_TRUE(service_->HandleSuperframeStart());
    ASSERT_EQ(service_->GetMissedSyncBeaconCount(), 3);
    EXPECT_EQ(SlotsOfType(SlotType::SLEEP), 0u);

    // The next beacon brings the usual table back
    mock_->advanceTime(kSuperframeMs / 2);
    HearBeacon();
    EXPECT_EQ(SlotsOfType(SlotType::SLEEP), asleep);
}

// After two missed beacons the member listens in every sync slot. The next
// beacon brings the usual table back.
TEST_F(BeaconListeningTest, BeaconEndsTheListeningInEverySyncSlot) {
    Join();
    SuperframePasses(true);
    SuperframePasses(true);
    const size_t asleep = SlotsOfType(SlotType::SLEEP);

    SuperframePasses(false);
    SuperframePasses(false);
    ASSERT_TRUE(service_->HandleSuperframeStart());
    ASSERT_EQ(service_->GetMissedSyncBeaconCount(), 2);
    ASSERT_LT(SlotsOfType(SlotType::SLEEP), asleep);

    mock_->advanceTime(kSlotDurationMs);
    HearBeacon();
    EXPECT_EQ(SlotsOfType(SlotType::SLEEP), asleep);
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
