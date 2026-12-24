/**
 * @file range_check_test.cpp
 * @brief Range checks of the receive handlers
 *
 * A sync beacon and a join response carry counts and indices that shape the
 * slot table. These tests feed frames whose values contradict each other or
 * lie outside what the node can hold, and check that the frame is dropped,
 * counted and answered with an error, and that the slot table stays inside
 * the superframe.
 */

#include <gtest/gtest.h>

#include <memory>
#include <vector>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"

#ifdef ARDUINO

TEST(RangeCheckTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

class RangeCheckTest : public ::testing::Test {
   protected:
    static constexpr AddressType kNodeAddress = 0x1001;
    static constexpr AddressType kManager = 0x2000;
    static constexpr uint16_t kNetworkId = 0xABCD;
    static constexpr uint16_t kSlotDurationMs = 1000;
    static constexpr uint8_t kMaxNodes = 20;

    using State = INetworkService::ProtocolState;
    using Status = JoinResponseHeader::ResponseStatus;
    using Check = NetworkService::RangeCheckFailure;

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
        cfg.slots.max_network_nodes = kMaxNodes;
        ASSERT_TRUE(service_->Configure(cfg));
    }

    void TearDown() override {
        superframe_->StopSuperframe();
        service_.reset();
        superframe_.reset();
        message_queue_.reset();
    }

    /// Start again with a node that has heard nothing
    void Recreate() {
        TearDown();
        SetUp();
    }

    /// A sync beacon of kManager with every schedule field given
    static BaseMessage Beacon(uint16_t total_slots, uint8_t hop_count,
                              uint8_t max_hops, uint8_t node_count,
                              AddressType manager = kManager) {
        SyncBeaconHeader header(0xFFFF, kManager, kNetworkId, total_slots,
                                kSlotDurationMs, manager, hop_count, 0,
                                max_hops, node_count);
        std::vector<uint8_t> frame(header.GetSize());
        utils::ByteSerializer serializer(frame);
        EXPECT_TRUE(header.Serialize(serializer));
        auto message = BaseMessage::CreateFromSerialized(frame);
        EXPECT_TRUE(message.has_value());
        return *message;
    }

    Result Receive(const BaseMessage& message) {
        return service_->ProcessReceivedMessage(message,
                                                GetRTOS().getTickCount());
    }

    /// Receive a frame given as the bytes that arrive from the radio
    Result ReceiveFrame(const std::vector<uint8_t>& frame) {
        auto message = BaseMessage::CreateFromSerialized(frame);
        EXPECT_TRUE(message.has_value());
        return Receive(*message);
    }

    void EnterJoining() {
        ASSERT_TRUE(service_->StartDiscovery(5000));
        ASSERT_TRUE(Receive(Beacon(20, 0, 3, 2)));
        ASSERT_EQ(service_->GetState(), State::JOINING);
        ASSERT_EQ(service_->GetNetworkManagerAddress(), kManager);
    }

    Result ReceiveAcceptedJoin(uint8_t control_slot_index,
                               uint16_t network_id = kNetworkId) {
        auto response = JoinResponseMessage::Create(
            kNodeAddress, kManager, network_id, 2, Status::ACCEPTED, {}, 0, 0,
            control_slot_index);
        EXPECT_TRUE(response.has_value());
        return Receive(response->ToBaseMessage());
    }

    /// Every slot of the slot table lies inside the superframe
    void ExpectSlotTableInsideSuperframe() const {
        const auto table = service_->GetSlotTable();
        const uint16_t total_slots = superframe_->GetTotalSlots();
        EXPECT_LE(table.size(), total_slots);
        for (const auto& slot : table) {
            EXPECT_LT(slot.slot_number, total_slots);
        }
    }

    std::shared_ptr<MessageQueueService> message_queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
};

// --- Sync beacon: slot table inside the announced superframe ----------------

TEST_F(RangeCheckTest, SuperframeBelowTheLocalMinimumIsFollowed) {
    ASSERT_TRUE(service_->StartDiscovery(5000));

    // 15 slots: fewer than this node's own min_superframe_slots (16)
    ASSERT_LT(15u, kMinSuperframeSlots);
    EXPECT_TRUE(Receive(Beacon(15, 0, 2, 3)));

    EXPECT_EQ(service_->GetState(), State::JOINING);
    EXPECT_EQ(superframe_->GetTotalSlots(), 15u);
    EXPECT_EQ(service_->GetSlotTable().size(), 15u);
    ExpectSlotTableInsideSuperframe();
    EXPECT_EQ(service_->GetRangeCheckFailureCount(Check::kSyncBeacon), 0u);
}

TEST_F(RangeCheckTest, SavedBeaconFramesKeepTheSlotTableInsideTheSuperframe) {
    // The sync beacons of the saved inputs of fuzz_rx_single and fuzz_rx_seq
    const std::vector<std::vector<uint8_t>> frames = {
        {0xFF, 0xFF, 0x04, 0x40, 0x46, 0x0F, 0xFF, 0xFF, 0x0F, 0x00, 0x5D,
         0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x03},
        {0xFF, 0xFF, 0x03, 0x30, 0x46, 0x0F, 0x86, 0x12, 0x03, 0x00, 0x20,
         0x53, 0x80, 0x01, 0x96, 0x00, 0x86, 0x12, 0x03, 0x00, 0x20},
        {0x39, 0x00, 0x04, 0x40, 0x46, 0x0F, 0x11, 0x06, 0x02, 0x00, 0xE0,
         0xFE, 0x07, 0x04, 0x40, 0x0F, 0x46, 0x11, 0xF4, 0x01, 0x14},
        {0xFF, 0xFF, 0x03, 0x30, 0x46, 0x0F, 0x00, 0xE8, 0x03, 0x00, 0x20,
         0x01, 0x96, 0x00, 0x00, 0x00, 0x03, 0x01, 0x05, 0x00, 0x04},
    };

    for (const auto& frame : frames) {
        Recreate();
        ASSERT_TRUE(service_->StartDiscovery(5000));
        (void)ReceiveFrame(frame);
        ExpectSlotTableInsideSuperframe();
        (void)service_->HandleSuperframeStart();
        ExpectSlotTableInsideSuperframe();
    }
}

// --- Sync beacon: values that contradict each other -------------------------

TEST_F(RangeCheckTest, BeaconWithAHopCountAboveItsDepthIsRefused) {
    ASSERT_TRUE(service_->StartDiscovery(5000));

    const Result result = Receive(Beacon(20, 3, 2, 2));

    EXPECT_FALSE(result);
    EXPECT_EQ(service_->GetState(), State::DISCOVERY);
    EXPECT_EQ(service_->GetNetworkId(), 0u);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), 0u);
    EXPECT_EQ(service_->GetRangeCheckFailureCount(Check::kSyncBeacon), 1u);
}

TEST_F(RangeCheckTest, BeaconAtItsDepthIsAccepted) {
    ASSERT_TRUE(service_->StartDiscovery(5000));

    EXPECT_TRUE(Receive(Beacon(20, 2, 2, 2)));

    EXPECT_EQ(service_->GetState(), State::JOINING);
    EXPECT_EQ(service_->GetRangeCheckFailureCount(Check::kSyncBeacon), 0u);
}

TEST_F(RangeCheckTest, BeaconThatCannotHoldItsOwnBandsIsRefused) {
    ASSERT_TRUE(service_->StartDiscovery(5000));

    // 3 sync slots and 4 control slots need 7 slots
    const Result result = Receive(Beacon(6, 0, 2, 4));

    EXPECT_FALSE(result);
    EXPECT_EQ(service_->GetState(), State::DISCOVERY);
    EXPECT_EQ(service_->GetNetworkId(), 0u);
    EXPECT_EQ(service_->GetRangeCheckFailureCount(Check::kSyncBeacon), 1u);
}

TEST_F(RangeCheckTest, BeaconThatJustHoldsItsOwnBandsIsAccepted) {
    ASSERT_TRUE(service_->StartDiscovery(5000));

    EXPECT_TRUE(Receive(Beacon(7, 0, 2, 4)));

    EXPECT_EQ(service_->GetState(), State::JOINING);
    EXPECT_EQ(superframe_->GetTotalSlots(), 7u);
    ExpectSlotTableInsideSuperframe();
    EXPECT_EQ(service_->GetRangeCheckFailureCount(Check::kSyncBeacon), 0u);
}

TEST_F(RangeCheckTest, BeaconWhoseManagerIsNoNodeIsRefused) {
    ASSERT_TRUE(service_->StartDiscovery(5000));

    uint32_t refused = 0;
    for (const AddressType manager : {AddressType{0}, kBroadcastAddress}) {
        const Result result = Receive(Beacon(20, 0, 3, 2, manager));

        EXPECT_FALSE(result) << "manager " << manager;
        EXPECT_EQ(service_->GetState(), State::DISCOVERY);
        EXPECT_EQ(service_->GetNetworkId(), 0u);
        EXPECT_EQ(service_->GetNetworkManagerAddress(), 0u);
        EXPECT_EQ(service_->GetRangeCheckFailureCount(Check::kSyncBeacon),
                  ++refused);
    }

    // The same beacon naming a node as manager is followed
    EXPECT_TRUE(Receive(Beacon(20, 0, 3, 2)));
    EXPECT_EQ(service_->GetState(), State::JOINING);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kManager);
}

TEST_F(RangeCheckTest, RefusedBeaconLeavesAMemberUntouched) {
    EnterJoining();
    ASSERT_TRUE(ReceiveAcceptedJoin(1));
    ASSERT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    const auto table_before = service_->GetSlotTable().size();
    const uint16_t total_before = superframe_->GetTotalSlots();

    EXPECT_FALSE(Receive(Beacon(3, 0, 0, 32)));
    EXPECT_FALSE(Receive(Beacon(20, 9, 3, 2)));

    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(service_->GetSlotTable().size(), table_before);
    EXPECT_EQ(superframe_->GetTotalSlots(), total_before);
    EXPECT_EQ(service_->GetRangeCheckFailureCount(Check::kSyncBeacon), 2u);
    ExpectSlotTableInsideSuperframe();
}

// --- Join response: control slot index --------------------------------------

TEST_F(RangeCheckTest, AcceptedJoinWithAnUnusableControlSlotIsDropped) {
    EnterJoining();

    uint32_t refused = 0;
    // The manager's index, the first index beyond the control band, two
    // larger ones, and "unassigned"
    for (const int index : {0, int{kMaxNodes}, 35, 249, 0xFF}) {
        const Result result = ReceiveAcceptedJoin(static_cast<uint8_t>(index));

        EXPECT_FALSE(result) << "index " << index;
        EXPECT_EQ(service_->GetState(), State::JOINING) << "index " << index;
        EXPECT_EQ(service_->GetMyControlSlotIndex(), 0xFF) << "index " << index;
        EXPECT_EQ(service_->GetRangeCheckFailureCount(Check::kJoinResponse),
                  ++refused);
    }
    EXPECT_FALSE(service_->IsNodeInNetwork(kNodeAddress));
}

TEST_F(RangeCheckTest, AcceptedJoinWithTheFirstMemberIndexIsTaken) {
    EnterJoining();

    EXPECT_TRUE(ReceiveAcceptedJoin(1));

    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), 1);
    EXPECT_EQ(service_->GetRangeCheckFailureCount(Check::kJoinResponse), 0u);
}

TEST_F(RangeCheckTest, AcceptedJoinWithTheLastMemberIndexIsTaken) {
    EnterJoining();

    EXPECT_TRUE(ReceiveAcceptedJoin(kMaxNodes - 1));

    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), kMaxNodes - 1);
    ExpectSlotTableInsideSuperframe();
}

TEST_F(RangeCheckTest, SavedJoinResponseFramesAreDropped) {
    // The join responses of the saved inputs of fuzz_rx_single and
    // fuzz_rx_seq: control slot indices 35 and 249
    const std::vector<std::vector<uint8_t>> frames = {
        {0x01, 0x10, 0x00, 0x20, 0x43, 0x09, 0x33, 0x4C, 0x00, 0x00, 0x00, 0x00,
         0x00, 0x00, 0x23},
        {0x01, 0x10, 0x00, 0x20, 0x43, 0x09, 0xCD, 0xAB, 0x02, 0x00, 0x00, 0x00,
         0x00, 0x00, 0xF9},
    };
    EnterJoining();

    for (const auto& frame : frames) {
        EXPECT_FALSE(ReceiveFrame(frame));
        EXPECT_EQ(service_->GetState(), State::JOINING);
        EXPECT_EQ(service_->GetMyControlSlotIndex(), 0xFF);
    }
    EXPECT_EQ(service_->GetRangeCheckFailureCount(Check::kJoinResponse), 2u);
}

// --- Join response: network id ----------------------------------------------

TEST_F(RangeCheckTest, JoinResponseForAnotherNetworkIsDropped) {
    EnterJoining();
    ASSERT_EQ(service_->GetNetworkId(), kNetworkId);

    // From the manager this node asked, with a usable index, for a network
    // this node did not ask to join
    const Result accepted = ReceiveAcceptedJoin(1, kNetworkId + 1);

    EXPECT_FALSE(accepted);
    EXPECT_EQ(service_->GetState(), State::JOINING);
    EXPECT_EQ(service_->GetNetworkId(), kNetworkId);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), 0xFF);
    EXPECT_EQ(service_->GetRangeCheckFailureCount(Check::kJoinResponse), 1u);

    // A refusal for another network does not end the join round either
    auto rejected = JoinResponseMessage::Create(
        kNodeAddress, kManager, kNetworkId + 1, 0, Status::REJECTED);
    ASSERT_TRUE(rejected.has_value());
    EXPECT_FALSE(Receive(rejected->ToBaseMessage()));
    EXPECT_EQ(service_->GetState(), State::JOINING);
    EXPECT_EQ(service_->GetRangeCheckFailureCount(Check::kJoinResponse), 2u);

    // The response for the network asked is taken
    EXPECT_TRUE(ReceiveAcceptedJoin(1));
    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
}

TEST_F(RangeCheckTest, RejectedJoinNeedsNoControlSlot) {
    EnterJoining();
    auto response = JoinResponseMessage::Create(
        kNodeAddress, kManager, kNetworkId, 0, Status::RETRY_LATER);
    ASSERT_TRUE(response.has_value());

    EXPECT_TRUE(Receive(response->ToBaseMessage()));

    EXPECT_EQ(service_->GetState(), State::JOINING);
    EXPECT_EQ(service_->GetRangeCheckFailureCount(Check::kJoinResponse), 0u);
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
