/**
 * @file nm_succession_test.cpp
 * @brief Ranked Network Manager succession: the rules of one node
 *
 * Each test drives one NetworkService with received frames and superframe
 * starts. A member takes over after base + control slot index * gap missed
 * beacons, follows a sync beacon whose view (term, manager) is its own or
 * better, and adopts a strictly better view from a routing table message.
 */

#include <gtest/gtest.h>

#include <memory>
#include <optional>
#include <vector>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/messages/loramesher/join_request_message.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/routing_table_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"

#ifdef ARDUINO

TEST(NMSuccessionTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

#include "os/rtos_mock.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

class NMSuccessionTest : public ::testing::Test {
   protected:
    static constexpr AddressType kNodeAddress = 0x1005;
    static constexpr AddressType kManager = 0x1001;
    static constexpr AddressType kLowerManager = 0x1000;
    static constexpr AddressType kOtherManager = 0x1003;
    static constexpr uint16_t kNetworkId = 0xABCD;
    static constexpr uint8_t kTotalSlots = 20;
    static constexpr uint16_t kSlotDurationMs = 1000;
    static constexpr uint32_t kSuperframeMs = kTotalSlots * kSlotDurationMs;
    static constexpr uint8_t kNodeCount = 6;

    using State = INetworkService::ProtocolState;
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

    void SetUp() override {
        mock_ = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        ASSERT_NE(mock_, nullptr);
        mock_->SeedRandom(42);
        mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);
        // Tick 0 means "no beacon yet" to the service
        mock_->advanceTime(1000);
    }

    void TearDown() override {
        if (superframe_) {
            superframe_->StopSuperframe();
        }
        service_.reset();
        superframe_.reset();
        message_queue_.reset();
        mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
    }

    void MakeNode(bool succession, NodeRole role = NodeRole::AUTO,
                  uint8_t gap = 3, uint8_t base = 2) {
        message_queue_ = std::make_shared<MessageQueueService>(10);
        superframe_ = std::make_shared<SuperframeService>();
        service_ = std::make_unique<NetworkService>(
            kNodeAddress, message_queue_, superframe_, nullptr);

        INetworkService::NetworkConfig cfg;
        cfg.node_address = kNodeAddress;
        cfg.node_role = role;
        cfg.max_hops = 5;
        cfg.max_packet_size = 255;
        cfg.default_data_slots = 2;
        cfg.max_network_nodes = 20;
        cfg.succession_enabled = succession;
        cfg.succession_gap_superframes = gap;
        cfg.succession_base_missed_beacons = base;
        cfg.succession_hold_superframes = hold_superframes_;
        cfg.target_duty_cycle = duty_cycle_;
        ASSERT_TRUE(service_->Configure(cfg));
    }

    /// A beacon of @p manager with a chosen schedule, forwarded @p hops times
    static BaseMessage ScheduleBeacon(AddressType manager, uint8_t term,
                                      uint8_t total_slots, uint8_t depth,
                                      uint8_t node_count, uint8_t hops = 0) {
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, manager, kNetworkId, total_slots, kSlotDurationMs, manager,
            0, depth, node_count);
        EXPECT_TRUE(beacon.has_value());
        for (uint8_t hop = 0; hop < hops; hop++) {
            beacon = beacon->CreateForwardedBeacon(
                static_cast<AddressType>(0x2000 + hop), 0, 0);
            EXPECT_TRUE(beacon.has_value());
        }
        beacon->SetNmTerm(term);
        return beacon->ToBaseMessage();
    }

    /// Join the network of kManager, whose beacons announce @p total_slots
    /// slots, depth @p depth and a control band of @p node_count
    void BecomeMemberOf(uint8_t index, uint8_t total_slots, uint8_t depth,
                        uint8_t node_count) {
        service_->StartDiscovery(5000);
        Receive(ScheduleBeacon(kManager, 0, total_slots, depth, node_count));
        ASSERT_EQ(service_->GetState(), State::JOINING);
        auto response = JoinResponseMessage::Create(
            kNodeAddress, kManager, kNetworkId, 2,
            JoinResponseHeader::ResponseStatus::ACCEPTED, {}, kNodeAddress, 0,
            index);
        ASSERT_TRUE(response.has_value());
        Receive(response->ToBaseMessage());
        ASSERT_EQ(service_->GetState(), State::NORMAL_OPERATION);
        mock_->advanceTime(kSuperframeMs);
        Receive(ScheduleBeacon(kManager, 0, total_slots, depth, node_count));
        ASSERT_TRUE(service_->HandleSuperframeStart());
    }

    /// Superframes that pass until the beacon of this manager announces
    /// @p node_count control slots and depth @p depth, at most @p limit
    int SuperframesUntilBeaconHas(uint8_t node_count, uint8_t depth,
                                  int limit) {
        for (int superframes = 0; superframes < limit; superframes++) {
            auto beacon = OwnBeacon();
            if (beacon && beacon->GetNodeCount() == node_count &&
                beacon->GetMaxHops() == depth) {
                return superframes;
            }
            mock_->advanceTime(kSuperframeMs);
            EXPECT_TRUE(service_->HandleSuperframeStart());
        }
        return limit;
    }

    /// The join request this node sends in the superframe that starts
    std::optional<JoinRequestMessage> NextJoinRequest() {
        message_queue_->ClearAllQueues();
        EXPECT_TRUE(service_->HandleSuperframeStart());
        for (uint8_t index = 0; index < 32; index++) {
            service_->HandleDiscoverySlotStart(index);
        }
        auto frame =
            message_queue_->ExtractMessageOfType(SlotType::DISCOVERY_TX);
        if (!frame) {
            return std::nullopt;
        }
        return JoinRequestMessage::CreateFromBaseMessage(*frame);
    }

    static BaseMessage Beacon(AddressType manager, std::optional<uint8_t> term,
                              uint16_t network_id = kNetworkId) {
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, manager, network_id, kTotalSlots, kSlotDurationMs, manager,
            0, 1, kNodeCount);
        EXPECT_TRUE(beacon.has_value());
        beacon->SetNmTerm(term);
        return beacon->ToBaseMessage();
    }

    /// A routing table message sent by @p source that names @p manager
    static BaseMessage RoutingFrame(AddressType source, AddressType manager,
                                    std::optional<uint8_t> term,
                                    uint8_t source_index) {
        auto routing = RoutingTableMessage::Create(0xFFFF, source, manager, 1,
                                                   {}, 0, 2, source_index);
        EXPECT_TRUE(routing.has_value());
        routing->SetNmTerm(term);
        return routing->ToBaseMessage();
    }

    /// A first routing table message, with no term, makes @p neighbour
    /// known to this node
    void MeetNeighbour(AddressType neighbour, uint8_t index) {
        Receive(RoutingFrame(neighbour, kManager, std::nullopt, index));
    }

    void Receive(const BaseMessage& frame) {
        Result r =
            service_->ProcessReceivedMessage(frame, GetRTOS().getTickCount());
        EXPECT_TRUE(r) << r.GetErrorMessage();
    }

    /// Join kManager's network and get control slot @p index
    void BecomeMember(uint8_t index, std::optional<uint8_t> term) {
        service_->StartDiscovery(5000);
        Receive(Beacon(kManager, term));
        ASSERT_EQ(service_->GetState(), State::JOINING);
        auto response = JoinResponseMessage::Create(
            kNodeAddress, kManager, kNetworkId, 2,
            JoinResponseHeader::ResponseStatus::ACCEPTED, {}, kNodeAddress, 0,
            index);
        ASSERT_TRUE(response.has_value());
        Receive(response->ToBaseMessage());
        ASSERT_EQ(service_->GetState(), State::NORMAL_OPERATION);
        ASSERT_EQ(service_->GetMyControlSlotIndex(), index);
    }

    void BecomeManager() {
        ASSERT_TRUE(superframe_->StartSuperframe());
        Result created = service_->CreateNetwork();
        ASSERT_TRUE(created) << created.GetErrorMessage();
        ASSERT_EQ(service_->GetState(), State::NETWORK_MANAGER);
    }

    /// One superframe passes without a sync beacon
    void MissBeacon() {
        mock_->advanceTime(kSuperframeMs);
        ASSERT_TRUE(service_->HandleSuperframeStart());
    }

    /// One superframe passes and the beacon of the node's manager arrives
    void HearBeacon(AddressType manager, std::optional<uint8_t> term) {
        mock_->advanceTime(kSuperframeMs);
        Receive(Beacon(manager, term));
        ASSERT_TRUE(service_->HandleSuperframeStart());
    }

    /// The sync beacon this node sends as manager
    std::optional<SyncBeaconMessage> OwnBeacon() {
        message_queue_->ClearAllQueues();
        EXPECT_TRUE(service_->SendSyncBeacon());
        auto frame =
            message_queue_->ExtractMessageOfType(SlotType::SYNC_BEACON_TX);
        if (!frame) {
            return std::nullopt;
        }
        return SyncBeaconMessage::CreateFromBaseMessage(*frame);
    }

    os::RTOSMock* mock_ = nullptr;
    uint8_t hold_superframes_ = 16;
    float duty_cycle_ = 0.01f;
    std::shared_ptr<MessageQueueService> message_queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
};

TEST_F(NMSuccessionTest, TermComparisonIsSerial) {
    EXPECT_TRUE(NetworkService::IsNewerTerm(1, 0));
    EXPECT_FALSE(NetworkService::IsNewerTerm(0, 1));
    EXPECT_FALSE(NetworkService::IsNewerTerm(7, 7));
    EXPECT_TRUE(NetworkService::IsNewerTerm(0, 255));
    EXPECT_FALSE(NetworkService::IsNewerTerm(255, 0));
    EXPECT_TRUE(NetworkService::IsNewerTerm(127, 0));
    EXPECT_FALSE(NetworkService::IsNewerTerm(128, 0));
    EXPECT_FALSE(NetworkService::IsNewerTerm(0, 128));
}

TEST_F(NMSuccessionTest, MemberTakesOverAtBasePlusIndexTimesGap) {
    MakeNode(true);
    BecomeMember(3, 4);
    ASSERT_EQ(service_->GetSuccessionThreshold(), 11);

    for (int missed = 1; missed <= 10; missed++) {
        MissBeacon();
        ASSERT_EQ(service_->GetState(), State::NORMAL_OPERATION)
            << "after " << missed << " missed beacons";
    }
    MissBeacon();

    EXPECT_EQ(service_->GetState(), State::NETWORK_MANAGER);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kNodeAddress);
    EXPECT_EQ(service_->GetNmTerm(), 5);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), 3);
    EXPECT_EQ(service_->GetNetworkId(), kNetworkId);

    auto beacon = OwnBeacon();
    ASSERT_TRUE(beacon.has_value());
    EXPECT_EQ(beacon->GetNetworkManager(), kNodeAddress);
    EXPECT_EQ(beacon->GetNetworkId(), kNetworkId);
    ASSERT_TRUE(beacon->GetNmTerm().has_value());
    EXPECT_EQ(*beacon->GetNmTerm(), 5);
}

TEST_F(NMSuccessionTest, ManagerWithNonZeroIndexKeepsItsSlots) {
    MakeNode(true);
    BecomeMember(3, 0);
    for (int missed = 0; missed < 11; missed++) {
        MissBeacon();
    }
    ASSERT_EQ(service_->GetState(), State::NETWORK_MANAGER);

    const auto table = service_->GetSlotTable();
    ASSERT_GT(table.size(), 12u);
    // One hop: two sync slots, then the control band of the announced size
    EXPECT_EQ(table[0].type, SlotType::SYNC_BEACON_TX);
    EXPECT_EQ(table[1].type, SlotType::SYNC_BEACON_RX);
    EXPECT_EQ(table[2 + 3].type, SlotType::CONTROL_TX);
    EXPECT_EQ(table[2].type, SlotType::CONTROL_RX);
    EXPECT_EQ(table[2 + kNodeCount + 2 * 3].type, SlotType::TX);
    EXPECT_EQ(table[2 + kNodeCount + 2 * 3 + 1].type, SlotType::TX);
}

TEST_F(NMSuccessionTest, HeardBeaconClearsTheCount) {
    MakeNode(true);
    BecomeMember(1, 0);
    ASSERT_EQ(service_->GetSuccessionThreshold(), 5);

    for (int round = 0; round < 3; round++) {
        for (int missed = 0; missed < 4; missed++) {
            MissBeacon();
        }
        ASSERT_EQ(service_->GetState(), State::NORMAL_OPERATION);
        HearBeacon(kManager, 0);
    }
    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kManager);
}

TEST_F(NMSuccessionTest, SwitchOffEntersFaultRecoveryAtFiveMissedBeacons) {
    MakeNode(false);
    BecomeMember(3, std::nullopt);

    for (int missed = 1; missed <= 4; missed++) {
        MissBeacon();
        ASSERT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    }
    MissBeacon();

    EXPECT_EQ(service_->GetState(), State::FAULT_RECOVERY);
    EXPECT_TRUE(service_->IsElectionPending());
}

TEST_F(NMSuccessionTest, NodeOnlyNeverTakesOverAndGivesUpPastTheLastRank) {
    MakeNode(true, NodeRole::NODE_ONLY);
    BecomeMember(1, 0);

    // Announced control band of kNodeCount slots: the last rank would take
    // over before 2 + 6 * 3 missed beacons
    for (int missed = 1; missed < 20; missed++) {
        MissBeacon();
        ASSERT_EQ(service_->GetState(), State::NORMAL_OPERATION)
            << "after " << missed << " missed beacons";
    }
    MissBeacon();

    EXPECT_EQ(service_->GetState(), State::FAULT_RECOVERY);
    EXPECT_FALSE(service_->IsElectionPending());
}

TEST_F(NMSuccessionTest, MemberIgnoresBeaconWithOlderTerm) {
    MakeNode(true);
    BecomeMember(2, 5);

    mock_->advanceTime(kSuperframeMs);
    Receive(Beacon(kOtherManager, 4));

    EXPECT_EQ(service_->GetNetworkManagerAddress(), kManager);
    EXPECT_EQ(service_->GetNmTerm(), 5);
    // The ignored beacon does not count as heard
    ASSERT_TRUE(service_->HandleSuperframeStart());
    EXPECT_EQ(service_->GetMissedSyncBeaconCount(), 1);
}

TEST_F(NMSuccessionTest, MemberIgnoresSameTermBeaconOfHigherAddress) {
    MakeNode(true);
    BecomeMember(2, 5);

    mock_->advanceTime(kSuperframeMs);
    Receive(Beacon(kOtherManager, 5));

    EXPECT_EQ(service_->GetNetworkManagerAddress(), kManager);
}

TEST_F(NMSuccessionTest, MemberFollowsNewerTerm) {
    MakeNode(true);
    BecomeMember(2, 5);

    mock_->advanceTime(kSuperframeMs);
    Receive(Beacon(kOtherManager, 6));

    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kOtherManager);
    EXPECT_EQ(service_->GetNmTerm(), 6);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), 2);
}

TEST_F(NMSuccessionTest, MemberFollowsSameTermLowerAddress) {
    MakeNode(true);
    BecomeMember(2, 5);

    mock_->advanceTime(kSuperframeMs);
    Receive(Beacon(kLowerManager, 5));

    EXPECT_EQ(service_->GetNetworkManagerAddress(), kLowerManager);
    EXPECT_EQ(service_->GetNmTerm(), 5);
}

TEST_F(NMSuccessionTest, TermWrapsFrom255To0) {
    MakeNode(true);
    BecomeMember(2, 255);

    mock_->advanceTime(kSuperframeMs);
    Receive(Beacon(kOtherManager, 0));

    EXPECT_EQ(service_->GetNetworkManagerAddress(), kOtherManager);
    EXPECT_EQ(service_->GetNmTerm(), 0);
}

TEST_F(NMSuccessionTest, MemberAdoptsBetterViewFromRoutingFrame) {
    MakeNode(true);
    BecomeMember(2, 5);
    MeetNeighbour(kOtherManager, 1);

    Receive(RoutingFrame(kOtherManager, kOtherManager, 6, 1));

    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kOtherManager);
    EXPECT_EQ(service_->GetNmTerm(), 6);
}

TEST_F(NMSuccessionTest, MemberIgnoresViewOfUnknownSender) {
    MakeNode(true);
    BecomeMember(2, 5);

    Receive(RoutingFrame(kOtherManager, kOtherManager, 6, 1));

    EXPECT_EQ(service_->GetNetworkManagerAddress(), kManager);
    EXPECT_EQ(service_->GetNmTerm(), 5);
}

TEST_F(NMSuccessionTest, MemberAdoptsViewRelayedByKnownNeighbour) {
    MakeNode(true);
    BecomeMember(2, 5);
    MeetNeighbour(0x1009, 4);

    // The neighbour follows a manager this node has no route to
    Receive(RoutingFrame(0x1009, kOtherManager, 6, 4));

    EXPECT_EQ(service_->GetNetworkManagerAddress(), kOtherManager);
    EXPECT_EQ(service_->GetNmTerm(), 6);
}

TEST_F(NMSuccessionTest, MemberKeepsViewAgainstWorseRoutingFrame) {
    MakeNode(true);
    BecomeMember(2, 5);
    MeetNeighbour(kOtherManager, 1);

    Receive(RoutingFrame(kOtherManager, kOtherManager, 4, 1));
    Receive(RoutingFrame(kOtherManager, kOtherManager, 5, 1));

    EXPECT_EQ(service_->GetNetworkManagerAddress(), kManager);
    EXPECT_EQ(service_->GetNmTerm(), 5);
}

TEST_F(NMSuccessionTest, RoutingFrameWithoutTermChangesNothing) {
    MakeNode(true);
    BecomeMember(2, 5);

    Receive(RoutingFrame(kOtherManager, kOtherManager, std::nullopt, 1));

    EXPECT_EQ(service_->GetNetworkManagerAddress(), kManager);
    EXPECT_EQ(service_->GetNmTerm(), 5);
}

TEST_F(NMSuccessionTest, ManagerYieldsToNewerTermInRoutingFrame) {
    MakeNode(true);
    BecomeMember(3, 0);
    for (int missed = 0; missed < 11; missed++) {
        MissBeacon();
    }
    ASSERT_EQ(service_->GetState(), State::NETWORK_MANAGER);
    ASSERT_EQ(service_->GetNmTerm(), 1);
    MeetNeighbour(kOtherManager, 1);

    Receive(RoutingFrame(kOtherManager, kOtherManager, 2, 1));

    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kOtherManager);
    EXPECT_EQ(service_->GetNmTerm(), 2);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), 3);
    const auto table = service_->GetSlotTable();
    ASSERT_FALSE(table.empty());
    EXPECT_NE(table[0].type, SlotType::SYNC_BEACON_TX);
}

TEST_F(NMSuccessionTest, ManagerYieldsToLowerAddressOfTheSameTerm) {
    MakeNode(true);
    BecomeMember(3, 0);
    for (int missed = 0; missed < 11; missed++) {
        MissBeacon();
    }
    ASSERT_EQ(service_->GetState(), State::NETWORK_MANAGER);

    MeetNeighbour(0x1009, 4);
    MeetNeighbour(kOtherManager, 1);

    // Another successor of term 1 with a higher address: this node stays
    Receive(RoutingFrame(0x1009, 0x1009, 1, 4));
    EXPECT_EQ(service_->GetState(), State::NETWORK_MANAGER);

    // And one with a lower address: this node yields
    Receive(RoutingFrame(kOtherManager, kOtherManager, 1, 1));
    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kOtherManager);
}

TEST_F(NMSuccessionTest, ManagerKeepsNetworkAgainstOlderTerm) {
    MakeNode(true);
    BecomeMember(3, 0);
    for (int missed = 0; missed < 11; missed++) {
        MissBeacon();
    }
    ASSERT_EQ(service_->GetState(), State::NETWORK_MANAGER);

    // The old manager is back with the term it had
    MeetNeighbour(kManager, 0);
    Receive(RoutingFrame(kManager, kManager, 0, 0));
    Receive(Beacon(kManager, 0));

    EXPECT_EQ(service_->GetState(), State::NETWORK_MANAGER);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kNodeAddress);
    EXPECT_EQ(service_->GetNmTerm(), 1);
}

TEST_F(NMSuccessionTest, ManagerYieldsToNewerTermInBeacon) {
    MakeNode(true);
    BecomeManager();
    ASSERT_EQ(service_->GetNmTerm(), 0);
    const uint16_t network_id = service_->GetNetworkId();

    // A beacon forwarded in the sync band names a successor of term 1
    auto forwarded = SyncBeaconMessage::CreateForwarded(
        0xFFFF, 0x1009, network_id, kTotalSlots, kSlotDurationMs, kOtherManager,
        1, 0, 0, 2);
    ASSERT_TRUE(forwarded.has_value());
    forwarded->SetNmTerm(1);
    Receive(forwarded->ToBaseMessage());

    EXPECT_EQ(service_->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kOtherManager);
    EXPECT_EQ(service_->GetNmTerm(), 1);
    EXPECT_EQ(service_->GetMyControlSlotIndex(), 0);
}

TEST_F(NMSuccessionTest, FramesCarryTheTermOnlyWhenEnabled) {
    MakeNode(false);
    BecomeManager();
    auto beacon_off = OwnBeacon();
    ASSERT_TRUE(beacon_off.has_value());
    EXPECT_FALSE(beacon_off->GetNmTerm().has_value());
    EXPECT_EQ(beacon_off->ToBaseMessage().GetPayload().size(),
              SyncBeaconHeader::SyncBeaconFieldsSize());
    auto routing_off = service_->CreateRoutingTableMessage();
    ASSERT_NE(routing_off, nullptr);
    EXPECT_EQ(routing_off->GetPayload().size(),
              RoutingTableHeader::RoutingTableFieldsSize());
    superframe_->StopSuperframe();

    MakeNode(true);
    BecomeManager();
    auto beacon_on = OwnBeacon();
    ASSERT_TRUE(beacon_on.has_value());
    ASSERT_TRUE(beacon_on->GetNmTerm().has_value());
    EXPECT_EQ(*beacon_on->GetNmTerm(), 0);
    EXPECT_EQ(beacon_on->ToBaseMessage().GetPayload().size(),
              SyncBeaconHeader::SyncBeaconFieldsSize() + 1);
    auto routing_on = service_->CreateRoutingTableMessage();
    ASSERT_NE(routing_on, nullptr);
    EXPECT_EQ(routing_on->GetPayload().size(),
              RoutingTableHeader::RoutingTableFieldsSize() + 1);
    auto parsed = RoutingTableMessage::CreateFromBaseMessage(*routing_on);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->GetNmTerm().has_value());
    EXPECT_EQ(*parsed->GetNmTerm(), 0);
}

TEST_F(NMSuccessionTest, SwitchOffIgnoresTheTermOfReceivedFrames) {
    MakeNode(false);
    BecomeMember(2, 5);

    mock_->advanceTime(kSuperframeMs);
    Receive(RoutingFrame(kOtherManager, kOtherManager, 9, 1));
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kManager);

    // Today a member follows the manager named by any beacon of its network
    Receive(Beacon(kOtherManager, 1));
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kOtherManager);
    EXPECT_FALSE(service_->IsNmTermKnown());
}

// --- Schedule hold ----------------------------------------------------------

TEST_F(NMSuccessionTest, SuccessorKeepsLengthBandAndDepthDuringTheHold) {
    hold_superframes_ = 4;
    duty_cycle_ = 1.0f;
    MakeNode(true);
    BecomeMemberOf(1, 60, 3, 6);
    ASSERT_EQ(service_->GetSlotTable().size(), 60u);

    for (int missed = 0; missed < 5; missed++) {
        MissBeacon();
    }
    ASSERT_EQ(service_->GetState(), State::NETWORK_MANAGER);
    ASSERT_TRUE(service_->IsSuccessionHoldActive());

    // The routing table of the successor holds one node, one hop away. The
    // hold keeps the announced schedule until the table stops changing.
    int held_superframes = 0;
    while (service_->IsSuccessionHoldActive() && held_superframes < 400) {
        auto beacon = OwnBeacon();
        ASSERT_TRUE(beacon.has_value());
        ASSERT_EQ(beacon->GetTotalSlots(), 60);
        ASSERT_EQ(beacon->GetMaxHops(), 3);
        ASSERT_EQ(beacon->GetNodeCount(), 6);
        MissBeacon();
        held_superframes++;
    }
    EXPECT_GE(held_superframes, 4);
    ASSERT_LT(held_superframes, 400);

    // After it the manager announces what its routing table holds: itself,
    // with its own control slot 1
    EXPECT_LT(SuperframesUntilBeaconHas(2, 0, 400), 400);
    EXPECT_EQ(OwnBeacon()->GetTotalSlots(), 60);
}

TEST_F(NMSuccessionTest, ManagerHoldsTheScheduleOfLostMembers) {
    hold_superframes_ = 4;
    duty_cycle_ = 1.0f;
    MakeNode(true);
    BecomeManager();
    Receive(RoutingFrame(0x1002, kNodeAddress, 0, 1));
    Receive(RoutingFrame(0x1003, kNodeAddress, 0, 2));
    Receive(RoutingFrame(0x1004, kNodeAddress, 0, 3));
    MissBeacon();
    auto before = OwnBeacon();
    ASSERT_TRUE(before.has_value());
    ASSERT_EQ(before->GetNodeCount(), 4);
    ASSERT_EQ(before->GetMaxHops(), 1);
    ASSERT_FALSE(service_->IsSuccessionHoldActive());

    // Nothing is heard any more. The routes expire, which starts the hold.
    int superframes = 0;
    while (!service_->IsSuccessionHoldActive() && superframes < 400) {
        MissBeacon();
        superframes++;
    }
    ASSERT_LT(superframes, 400);
    for (int held = 0; held < 4; held++) {
        auto beacon = OwnBeacon();
        ASSERT_TRUE(beacon.has_value());
        EXPECT_EQ(beacon->GetNodeCount(), 4);
        EXPECT_EQ(beacon->GetMaxHops(), 1);
        EXPECT_EQ(beacon->GetTotalSlots(), before->GetTotalSlots());
        MissBeacon();
    }

    // The nodes leave the routing table, and their control slots stay for
    // one more hold
    while (service_->GetNetworkSize() > 0 && superframes < 400) {
        MissBeacon();
        superframes++;
    }
    ASSERT_EQ(service_->GetNetworkSize(), 0u);
    const int kept = SuperframesUntilBeaconHas(1, 0, 400);
    EXPECT_GE(kept, 4);
    EXPECT_LT(kept, 400);
}

TEST_F(NMSuccessionTest, SwitchOffManagerFollowsItsRoutingTable) {
    duty_cycle_ = 1.0f;
    MakeNode(false);
    BecomeManager();
    Receive(RoutingFrame(0x1002, kNodeAddress, std::nullopt, 1));
    Receive(RoutingFrame(0x1003, kNodeAddress, std::nullopt, 2));
    MissBeacon();
    ASSERT_EQ(OwnBeacon()->GetMaxHops(), 1);

    // The depth falls in the superframe in which the routes expire
    int superframes = 0;
    while (service_->GetNetworkSize() > 0 && superframes < 400) {
        MissBeacon();
        ASSERT_FALSE(service_->IsSuccessionHoldActive());
        superframes++;
    }
    ASSERT_EQ(service_->GetNetworkSize(), 0u);
    EXPECT_EQ(OwnBeacon()->GetMaxHops(), 0);
}

// --- Depth announced at takeover --------------------------------------------

TEST_F(NMSuccessionTest, SuccessorCoversNodesBehindTheOldManager) {
    duty_cycle_ = 1.0f;
    MakeNode(true);
    BecomeMemberOf(1, 60, 2, 8);
    // 0x1009 is reached through the old manager
    auto routes = RoutingTableMessage::Create(
        0xFFFF, kManager, kManager, 1, {RoutingTableEntry(0x1009, 1, 200, 2)},
        0, 2, 0);
    ASSERT_TRUE(routes.has_value());
    routes->SetNmTerm(0);
    Receive(routes->ToBaseMessage());

    for (int missed = 0; missed < 5; missed++) {
        MissBeacon();
    }
    ASSERT_EQ(service_->GetState(), State::NETWORK_MANAGER);

    // Six members besides the old manager and this node, hop limit 5
    auto beacon = OwnBeacon();
    ASSERT_TRUE(beacon.has_value());
    EXPECT_EQ(beacon->GetMaxHops(), 5);
    EXPECT_EQ(beacon->GetTotalSlots(), 60);
    EXPECT_EQ(beacon->GetNodeCount(), 8);
}

TEST_F(NMSuccessionTest, TakeoverDepthIsLimitedByTheSuperframeLength) {
    duty_cycle_ = 1.0f;
    MakeNode(true);
    // 8 control and 16 data slots leave room for 4 layers in 36 slots
    BecomeMemberOf(1, 36, 2, 8);
    auto routes = RoutingTableMessage::Create(
        0xFFFF, kManager, kManager, 1, {RoutingTableEntry(0x1009, 1, 200, 2)},
        0, 2, 0);
    ASSERT_TRUE(routes.has_value());
    routes->SetNmTerm(0);
    Receive(routes->ToBaseMessage());

    for (int missed = 0; missed < 5; missed++) {
        MissBeacon();
    }
    ASSERT_EQ(service_->GetState(), State::NETWORK_MANAGER);

    auto beacon = OwnBeacon();
    ASSERT_TRUE(beacon.has_value());
    EXPECT_EQ(beacon->GetMaxHops(), 3);
    EXPECT_EQ(beacon->GetTotalSlots(), 36);
}

TEST_F(NMSuccessionTest, SuccessorKeepsDepthWhenNoRouteCrossedTheOldManager) {
    MakeNode(true);
    BecomeMemberOf(1, 60, 2, 8);
    MeetNeighbour(0x1002, 2);

    for (int missed = 0; missed < 5; missed++) {
        MissBeacon();
    }
    ASSERT_EQ(service_->GetState(), State::NETWORK_MANAGER);

    auto beacon = OwnBeacon();
    ASSERT_TRUE(beacon.has_value());
    EXPECT_EQ(beacon->GetMaxHops(), 2);
}

// --- Sync layer -------------------------------------------------------------

TEST_F(NMSuccessionTest, MemberForwardsInTheLayerAfterTheBeaconItHeard) {
    MakeNode(true);
    BecomeMemberOf(1, 60, 4, 6);
    ASSERT_EQ(service_->GetSyncLayer(), 1);

    // Two beacons missed: the node listens in every sync slot and hears a
    // beacon that was forwarded twice
    MissBeacon();
    MissBeacon();
    mock_->advanceTime(kSuperframeMs);
    Receive(ScheduleBeacon(kManager, 0, 60, 4, 6, 2));
    EXPECT_EQ(service_->GetSyncLayer(), 3);
    auto table = service_->GetSlotTable();
    EXPECT_EQ(table[3].type, SlotType::SYNC_BEACON_TX);
    ASSERT_TRUE(service_->HandleSuperframeStart());

    // It keeps that layer while the beacons come from there, and listens in
    // the layer of its routing table as well
    mock_->advanceTime(kSuperframeMs);
    Receive(ScheduleBeacon(kManager, 0, 60, 4, 6, 2));
    ASSERT_TRUE(service_->HandleSuperframeStart());
    EXPECT_EQ(service_->GetSyncLayer(), 3);
    table = service_->GetSlotTable();
    EXPECT_EQ(table[0].type, SlotType::SYNC_BEACON_RX);
    EXPECT_EQ(table[2].type, SlotType::SYNC_BEACON_RX);
    EXPECT_EQ(table[3].type, SlotType::SYNC_BEACON_TX);

    // A beacon from a nearer layer moves it back
    mock_->advanceTime(kSuperframeMs);
    Receive(ScheduleBeacon(kManager, 0, 60, 4, 6, 0));
    EXPECT_EQ(service_->GetSyncLayer(), 1);
    table = service_->GetSlotTable();
    EXPECT_EQ(table[1].type, SlotType::SYNC_BEACON_TX);
}

TEST_F(NMSuccessionTest, MemberTakesTheLayerOfANewManagerFromItsBeacon) {
    MakeNode(true);
    BecomeMemberOf(2, 60, 4, 6);
    ASSERT_EQ(service_->GetSyncLayer(), 1);

    mock_->advanceTime(kSuperframeMs);
    auto beacon = SyncBeaconMessage::CreateOriginal(
        0xFFFF, kOtherManager, kNetworkId, 60, kSlotDurationMs, kOtherManager,
        0, 4, 6);
    ASSERT_TRUE(beacon.has_value());
    beacon = beacon->CreateForwardedBeacon(0x2000, 0, 0);
    ASSERT_TRUE(beacon.has_value());
    beacon->SetNmTerm(1);
    Receive(beacon->ToBaseMessage());

    EXPECT_EQ(service_->GetNetworkManagerAddress(), kOtherManager);
    EXPECT_EQ(service_->GetSyncLayer(), 2);
}

TEST_F(NMSuccessionTest, SwitchOffKeepsTheLayerOfTheRoutingTable) {
    MakeNode(false);
    BecomeMember(1, std::nullopt);
    MissBeacon();
    MissBeacon();
    mock_->advanceTime(kSuperframeMs);
    auto beacon = SyncBeaconMessage::CreateOriginal(
        0xFFFF, kManager, kNetworkId, kTotalSlots, kSlotDurationMs, kManager, 0,
        1, kNodeCount);
    ASSERT_TRUE(beacon.has_value());
    beacon = beacon->CreateForwardedBeacon(0x2000, 0, 0);
    ASSERT_TRUE(beacon.has_value());
    Receive(beacon->ToBaseMessage());

    EXPECT_EQ(service_->GetSyncLayer(), 1);
}

TEST_F(NMSuccessionTest, MemberListensInSleepSlotsAfterThreeMissedBeacons) {
    MakeNode(true);
    BecomeMemberOf(3, 60, 2, 6);
    auto sleep_slots = [this]() {
        size_t count = 0;
        for (const auto& slot : service_->GetSlotTable()) {
            count += slot.type == SlotType::SLEEP;
        }
        return count;
    };
    const size_t sleeping = sleep_slots();
    ASSERT_GT(sleeping, 0u);

    // Two missed beacons: the sync slots listen, the rest still sleeps
    MissBeacon();
    MissBeacon();
    EXPECT_GE(sleep_slots() + 3, sleeping);
    MissBeacon();
    EXPECT_EQ(sleep_slots(), 0u);

    // The beacon that is heard sends the sleep slots back to sleep
    mock_->advanceTime(kSuperframeMs);
    Receive(ScheduleBeacon(kManager, 0, 60, 2, 6));
    EXPECT_GE(sleep_slots() + 6, sleeping);
}

TEST_F(NMSuccessionTest, SwitchOffMemberKeepsItsSleepSlots) {
    MakeNode(false);
    BecomeMember(3, std::nullopt);
    size_t sleeping = 0;
    for (const auto& slot : service_->GetSlotTable()) {
        sleeping += slot.type == SlotType::SLEEP;
    }
    ASSERT_GT(sleeping, 0u);
    for (int missed = 0; missed < 4; missed++) {
        MissBeacon();
    }
    size_t still_sleeping = 0;
    for (const auto& slot : service_->GetSlotTable()) {
        still_sleeping += slot.type == SlotType::SLEEP;
    }
    EXPECT_GE(still_sleeping + 2, sleeping);
    EXPECT_GT(still_sleeping, 0u);
}

// --- Joiner -----------------------------------------------------------------

TEST_F(NMSuccessionTest, JoinerAsksTheSuccessorAtItsFirstBeacon) {
    MakeNode(true);
    service_->StartDiscovery(5000);
    Receive(Beacon(kManager, 0));
    ASSERT_EQ(service_->GetState(), State::JOINING);
    // Three requests to the old manager stay unanswered
    for (int attempt = 0; attempt < 3; attempt++) {
        mock_->advanceTime(kSuperframeMs);
        NextJoinRequest();
    }

    mock_->advanceTime(kSuperframeMs);
    Receive(Beacon(kOtherManager, 1));
    ASSERT_EQ(service_->GetState(), State::JOINING);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kOtherManager);

    // The request of this same superframe goes to the successor, with the
    // successor as sponsor and no backoff
    for (uint8_t index = 0; index < 32; index++) {
        service_->HandleDiscoverySlotStart(index);
    }
    auto frame = message_queue_->ExtractMessageOfType(SlotType::DISCOVERY_TX);
    ASSERT_NE(frame, nullptr);
    EXPECT_EQ(frame->GetDestination(), kOtherManager);
    auto request = JoinRequestMessage::CreateFromBaseMessage(*frame);
    ASSERT_TRUE(request.has_value());
    EXPECT_EQ(request->GetHeader().GetSponsorAddress(), kOtherManager);
}

// --- Term across restarts ---------------------------------------------------

TEST_F(NMSuccessionTest, RestartedSuccessorStartsTheTermAfterTheStoredOne) {
    MakeNode(true);
    BecomeMember(1, 6);
    for (int missed = 0; missed < 5; missed++) {
        MissBeacon();
    }
    ASSERT_EQ(service_->GetState(), State::NETWORK_MANAGER);
    ASSERT_EQ(service_->GetNmTerm(), 7);
    const storage::NetworkSnapshot snapshot = service_->CaptureSnapshot();
    ASSERT_TRUE(snapshot.nm_term.has_value());
    EXPECT_EQ(*snapshot.nm_term, 7);

    superframe_->StopSuperframe();
    MakeNode(true);
    ASSERT_TRUE(service_->ApplySnapshot(snapshot));
    ASSERT_TRUE(superframe_->StartSuperframe());
    // The node listens for its network first, then resumes it
    ASSERT_TRUE(service_->StartDiscovery(5000));
    mock_->advanceTime(service_->GetManagerResumeDelayRemaining());
    ASSERT_TRUE(service_->PerformDiscovery(5000));

    EXPECT_EQ(service_->GetState(), State::NETWORK_MANAGER);
    EXPECT_EQ(service_->GetNetworkId(), kNetworkId);
    EXPECT_EQ(service_->GetNmTerm(), 8);
    auto beacon = OwnBeacon();
    ASSERT_TRUE(beacon.has_value());
    ASSERT_TRUE(beacon->GetNmTerm().has_value());
    EXPECT_EQ(*beacon->GetNmTerm(), 8);
}

TEST_F(NMSuccessionTest, MemberSnapshotCarriesTheTermItFollows) {
    MakeNode(true);
    BecomeMember(2, 9);
    auto snapshot = service_->CaptureResumeSnapshot();
    ASSERT_TRUE(snapshot.has_value());
    ASSERT_TRUE(snapshot->network.nm_term.has_value());
    EXPECT_EQ(*snapshot->network.nm_term, 9);
}

TEST_F(NMSuccessionTest, SwitchOffSnapshotHasNoTerm) {
    MakeNode(false);
    BecomeManager();
    EXPECT_FALSE(service_->CaptureSnapshot().nm_term.has_value());
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
