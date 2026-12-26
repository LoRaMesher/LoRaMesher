/**
 * @file member_manager_change_test.cpp
 * @brief Sync beacon of the node's own network under another manager,
 *        received by a member
 *
 * A control slot index is granted by one manager. Each test joins a
 * NetworkService to a manager, which grants it control slot index 2, and
 * then delivers a sync beacon to it as a received frame.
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

TEST(MemberManagerChangeTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

#include "os/rtos_mock.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

class MemberManagerChangeTest : public ::testing::Test {
   protected:
    using State = INetworkService::ProtocolState;
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

    static constexpr AddressType kNewManager = 0x0A02;
    static constexpr AddressType kManager = 0x0A50;
    static constexpr AddressType kRelay = 0x0A60;
    static constexpr AddressType kHighManager = 0x0A90;
    static constexpr AddressType kMember = 0x0A77;
    static constexpr uint16_t kNetwork = 0xBEEF;
    // Room for the 20 members of the largest network of these tests: a
    // beacon that announces more bands than slots is discarded
    static constexpr uint16_t kSlots = 24;
    static constexpr uint16_t kSlotMs = 1000;
    static constexpr uint32_t kSuperframeMs = kSlots * kSlotMs;
    static constexpr uint8_t kGrantedIndex = 2;

    void SetUp() override {
        mock_ = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        ASSERT_NE(mock_, nullptr);
        mock_->SeedRandom(42);
        mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);
        queue_ = std::make_shared<MessageQueueService>(10);
        superframe_ = std::make_shared<SuperframeService>();
        service_ = std::make_unique<NetworkService>(kMember, queue_,
                                                    superframe_, nullptr);
        INetworkService::NetworkConfig cfg;
        cfg.node_address = kMember;
        cfg.node_role = NodeRole::AUTO;
        cfg.max_hops = 5;
        cfg.max_packet_size = 255;
        cfg.slots.default_data_slots = 2;
        cfg.slots.max_network_nodes = 50;
        ASSERT_TRUE(service_->Configure(cfg));
    }

    void TearDown() override {
        service_.reset();
        superframe_->StopSuperframe();
        superframe_.reset();
        queue_.reset();
        mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
    }

    /// Beacon sent by @p manager itself
    bool ReceiveBeacon(AddressType manager, uint8_t node_count) {
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, manager, kNetwork, kSlots, kSlotMs, manager, 0, 1,
            node_count);
        EXPECT_TRUE(beacon.has_value());
        return service_->ProcessReceivedMessage(beacon->ToBaseMessage(),
                                                GetRTOS().getTickCount());
    }

    /// Beacon of @p manager forwarded by @p relay, one hop from the manager.
    /// It carries the node count the manager announced.
    bool ReceiveRelayedBeacon(AddressType manager, AddressType relay,
                              uint8_t node_count = 3) {
        auto original = SyncBeaconMessage::CreateOriginal(
            0xFFFF, manager, kNetwork, kSlots, kSlotMs, manager, 0, 1,
            node_count);
        EXPECT_TRUE(original.has_value());
        auto beacon = original->CreateForwardedBeacon(relay, 0, 0);
        EXPECT_TRUE(beacon.has_value());
        return service_->ProcessReceivedMessage(beacon->ToBaseMessage(),
                                                GetRTOS().getTickCount());
    }

    bool ReceiveAccept(AddressType manager, uint8_t control_index) {
        auto response = JoinResponseMessage::Create(
            kMember, manager, kNetwork, 2,
            JoinResponseHeader::ResponseStatus::ACCEPTED, {}, kMember, 0,
            control_index);
        EXPECT_TRUE(response.has_value());
        return service_->ProcessReceivedMessage(response->ToBaseMessage(), 0);
    }

    /// Join kManager, which announces @p node_count nodes
    void JoinManager(uint8_t node_count = 3) {
        ASSERT_TRUE(superframe_->StartSuperframe());
        ASSERT_TRUE(service_->StartDiscovery(5000));
        ASSERT_TRUE(ReceiveBeacon(kManager, node_count));
        ASSERT_EQ(service_->GetState(), State::JOINING);
        ASSERT_TRUE(ReceiveAccept(kManager, kGrantedIndex));
        ASSERT_EQ(service_->GetState(), State::NORMAL_OPERATION);
        ASSERT_EQ(service_->GetNetworkManagerAddress(), kManager);
        ASSERT_EQ(service_->GetMyControlSlotIndex(), kGrantedIndex);
        DropQueuedFrames();
        // A beacon is accepted half a superframe after the one before it
        mock_->advanceTime(kSuperframeMs / 2 + 1000);
    }

    void DropQueuedFrames() {
        for (SlotType type :
             {SlotType::DISCOVERY_TX, SlotType::CONTROL_TX, SlotType::TX}) {
            while (queue_->ExtractMessageOfType(type)) {}
        }
    }

    int CountSlots(SlotType type) {
        int count = 0;
        service_->ForEachSlot(
            [&](const types::protocols::lora_mesh::SlotAllocation& slot) {
                count += slot.type == type ? 1 : 0;
            });
        return count;
    }

    os::RTOSMock* mock_ = nullptr;
    std::shared_ptr<MessageQueueService> queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
};

TEST_F(MemberManagerChangeTest, MemberHoldsTransmitSlotsUnderItsManager) {
    JoinManager();
    ASSERT_TRUE(ReceiveBeacon(kManager, 3));
    EXPECT_EQ(CountSlots(SlotType::CONTROL_TX), 1);
    EXPECT_EQ(CountSlots(SlotType::TX), 2);
    EXPECT_EQ(service_->GetManagerChanges(), 0u);
}

TEST_F(MemberManagerChangeTest, BeaconOfAnotherManagerTakesTheIndexAway) {
    JoinManager();
    ASSERT_TRUE(ReceiveBeacon(kNewManager, 3));

    EXPECT_EQ(service_->GetState(), State::JOINING);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kNewManager);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), 0xFF);
    EXPECT_EQ(service_->GetManagerChanges(), 1u);
    // No slot of the new manager's superframe is this node's to send in,
    // except the discovery slots of the join request
    EXPECT_EQ(CountSlots(SlotType::CONTROL_TX), 0);
    EXPECT_EQ(CountSlots(SlotType::TX), 0);
    EXPECT_EQ(CountSlots(SlotType::SYNC_BEACON_TX), 0);
}

TEST_F(MemberManagerChangeTest, MemberAsksTheNewManagerForAnIndex) {
    JoinManager();
    ASSERT_TRUE(ReceiveBeacon(kNewManager, 3));
    ASSERT_EQ(service_->GetState(), State::JOINING);

    // Three nodes are admitted within one superframe: no wait. The request
    // goes out in one of the discovery slots of a network of depth 1.
    service_->HandleDiscoverySlotStart(0);
    service_->HandleDiscoverySlotStart(2);
    auto request = queue_->ExtractMessageOfType(SlotType::DISCOVERY_TX);
    ASSERT_TRUE(request);
    EXPECT_EQ(request->GetType(), MessageType::JOIN_REQUEST);
    EXPECT_EQ(request->GetDestination(), kNewManager);

    ASSERT_TRUE(ReceiveAccept(kNewManager, 1));
    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kNewManager);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), 1);
}

TEST_F(MemberManagerChangeTest, GrantOfTheOldManagerIsNotTakenAfterTheChange) {
    JoinManager();
    ASSERT_TRUE(ReceiveBeacon(kNewManager, 3));
    ASSERT_EQ(service_->GetState(), State::JOINING);

    ASSERT_TRUE(ReceiveAccept(kManager, kGrantedIndex));
    EXPECT_EQ(service_->GetState(), State::JOINING);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), 0xFF);
}

TEST_F(MemberManagerChangeTest, RoutesSurviveTheChange) {
    JoinManager();
    const size_t nodes_before = service_->GetNetworkNodes().size();
    ASSERT_GE(nodes_before, 1u);
    ASSERT_TRUE(ReceiveBeacon(kNewManager, 3));
    EXPECT_GE(service_->GetNetworkNodes().size(), nodes_before);
}

TEST_F(MemberManagerChangeTest, RelayedBeaconOfItsManagerKeepsTheIndex) {
    JoinManager();
    ASSERT_TRUE(ReceiveRelayedBeacon(kManager, kRelay));

    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kManager);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), kGrantedIndex);
    EXPECT_EQ(service_->GetManagerChanges(), 0u);
}

TEST_F(MemberManagerChangeTest, RelayedBeaconOfAnotherManagerTakesTheIndex) {
    JoinManager();
    ASSERT_TRUE(ReceiveRelayedBeacon(kNewManager, kRelay));

    EXPECT_EQ(service_->GetState(), State::JOINING);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kNewManager);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), 0xFF);
}

// Of two managers of one network the higher address yields, so a member of
// the lower one does not move to it
TEST_F(MemberManagerChangeTest, HigherAddressManagerIsNotFollowed) {
    JoinManager();
    ASSERT_TRUE(ReceiveBeacon(kHighManager, 3));

    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kManager);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), kGrantedIndex);
    EXPECT_EQ(service_->GetManagerChanges(), 0u);
}

// Its own manager silent for two superframes: the member follows the
// manager it hears, whatever its address
TEST_F(MemberManagerChangeTest, HigherAddressManagerIsFollowedAfterSilence) {
    JoinManager();
    for (int superframe = 0; superframe < 3; superframe++) {
        mock_->advanceTime(kSuperframeMs);
        ASSERT_TRUE(service_->HandleSuperframeStart());
    }
    ASSERT_GE(service_->GetMissedSyncBeaconCount(), 2);
    ASSERT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    ASSERT_TRUE(ReceiveBeacon(kHighManager, 3));

    EXPECT_EQ(service_->GetState(), State::JOINING);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kHighManager);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), 0xFF);
    EXPECT_EQ(service_->GetManagerChanges(), 1u);
}

// A manager that restarts and resumes its network keeps its address
TEST_F(MemberManagerChangeTest, ManagerBackAfterSilenceKeepsTheIndex) {
    JoinManager();
    mock_->advanceTime(3 * kSuperframeMs);
    ASSERT_TRUE(ReceiveBeacon(kManager, 3));

    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), kGrantedIndex);
    EXPECT_EQ(service_->GetManagerChanges(), 0u);
}

// Twenty members that change manager in one superframe do not all ask in
// the first one: the manager admits three per superframe
TEST_F(MemberManagerChangeTest, FirstRequestIsSpreadOverTheAdmissionTime) {
    int waited = 0;
    int longest = 0;
    for (uint32_t seed = 1; seed <= 40; seed++) {
        TearDown();
        SetUp();
        mock_->SeedRandom(seed);
        JoinManager(20);
        ASSERT_TRUE(ReceiveBeacon(kNewManager, 2));
        ASSERT_EQ(service_->GetState(), State::JOINING);
        int superframes = 0;
        while (superframes < 20) {
            service_->HandleDiscoverySlotStart(0);
            service_->HandleDiscoverySlotStart(2);
            if (queue_->HasMessage(MessageType::JOIN_REQUEST)) {
                break;
            }
            ASSERT_TRUE(service_->HandleSuperframeStart());
            superframes++;
        }
        waited += superframes > 0 ? 1 : 0;
        longest = std::max(longest, superframes);
    }
    // ceil(20 / 3) = 7 superframes: no wait, or the request goes out in the
    // second to seventh superframe after the change
    EXPECT_GT(waited, 20);
    EXPECT_LE(longest, 7);
    EXPECT_GE(longest, 5);
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
