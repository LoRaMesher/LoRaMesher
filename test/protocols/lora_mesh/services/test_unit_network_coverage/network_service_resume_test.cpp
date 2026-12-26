/**
 * @file network_service_resume_test.cpp
 * @brief Unit tests of a member resuming its membership after a deep sleep
 */

#include <gtest/gtest.h>

#include <memory>
#include <utility>
#include <vector>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/messages/loramesher/ack_payload.hpp"
#include "types/messages/loramesher/broadcast_message.hpp"
#include "types/messages/loramesher/data_message.hpp"
#include "types/messages/loramesher/join_request_message.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"
#include "types/storage/resume_snapshot_codec.hpp"

#ifdef ARDUINO

TEST(NetworkServiceResumeTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

#include "os/rtos_mock.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

using ProtocolState = INetworkService::ProtocolState;
using types::protocols::lora_mesh::NetworkNodeRoute;
using types::protocols::lora_mesh::SlotAllocation;
constexpr power::SleepKind kLight = power::SleepKind::LIGHT;
constexpr power::SleepKind kDeep = power::SleepKind::DEEP;

class NetworkServiceResumeTest : public ::testing::Test {
   protected:
    static constexpr AddressType kManager = 0x1000;
    static constexpr AddressType kMember = 0x2001;
    static constexpr AddressType kNeighbour = 0x2002;
    static constexpr uint16_t kNetworkId = 0xBEEF;
    static constexpr uint8_t kControlSlot = 2;
    static constexpr uint8_t kMaxNodes = 20;

    void SetUp() override {
        mock_ = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        ASSERT_NE(mock_, nullptr);
        mock_->SeedRandom(42);
        mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);
    }

    void TearDown() override {
        nodes_.clear();
        mock_->ResetNodeClocks();
        mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
    }

    struct Node {
        std::shared_ptr<MessageQueueService> queue;
        std::shared_ptr<SuperframeService> superframe;
        std::unique_ptr<NetworkService> service;
    };

    Node& MakeNode(AddressType address, NodeRole role = NodeRole::NODE_ONLY) {
        auto node = std::make_unique<Node>();
        node->queue = std::make_shared<MessageQueueService>(10);
        node->superframe = std::make_shared<SuperframeService>();
        node->service = std::make_unique<NetworkService>(
            address, node->queue, node->superframe, nullptr);
        INetworkService::NetworkConfig cfg;
        cfg.node_address = address;
        cfg.node_role = role;
        cfg.max_hops = 5;
        cfg.max_packet_size = 255;
        cfg.slots.default_data_slots = 2;
        cfg.slots.max_network_nodes = kMaxNodes;
        EXPECT_TRUE(node->service->Configure(cfg));
        nodes_.push_back(std::move(node));
        return *nodes_.back();
    }

    static BaseMessage Beacon() {
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, kManager, kNetworkId, 20, 1000, kManager, 0, 1, 3);
        EXPECT_TRUE(beacon.has_value());
        return beacon->ToBaseMessage();
    }

    /// A member that joined through the manager's beacon, heard a second
    /// beacon and knows a direct neighbour with link history
    Node& MakeJoinedMember() {
        Node& node = MakeNode(kMember);
        NetworkService& member = *node.service;
        EXPECT_TRUE(node.superframe->StartSuperframe());
        EXPECT_TRUE(member.StartDiscovery(5000));
        EXPECT_TRUE(
            member.ProcessReceivedMessage(Beacon(), GetRTOS().getTickCount()));
        EXPECT_EQ(member.GetState(), ProtocolState::JOINING);

        auto response = JoinResponseMessage::Create(
            kMember, kManager, kNetworkId, 2,
            JoinResponseHeader::ResponseStatus::ACCEPTED, {}, kMember, 0,
            kControlSlot);
        EXPECT_TRUE(response.has_value());
        EXPECT_TRUE(
            member.ProcessReceivedMessage(response->ToBaseMessage(), 0));
        EXPECT_EQ(member.GetState(), ProtocolState::NORMAL_OPERATION);

        // The next superframe's beacon; its successors arrive a second after
        // each superframe start
        mock_->advanceTime(20000);
        EXPECT_TRUE(
            member.ProcessReceivedMessage(Beacon(), GetRTOS().getTickCount()));
        mock_->advanceTime(19000);

        member.UpdateRouteEntry(kNeighbour, kNeighbour, 1, 200, 2, 0);
        auto neighbour = member.GetRoutingTable()->FindNode(kNeighbour);
        EXPECT_TRUE(neighbour.has_value());
        for (int i = 0; i < 5; ++i) {
            neighbour->link_stats.ExpectMessage();
            neighbour->link_stats.ReceivedMessage(GetRTOS().getTickCount(),
                                                  -90.0f, 7.5f);
        }
        neighbour->link_stats.UpdateRemoteQuality(180);
        neighbour->path_rtt = {3000, 400};
        EXPECT_TRUE(member.GetRoutingTable()->AddNode(*neighbour));
        EXPECT_TRUE(member.UpdateSlotTable());
        return node;
    }

    /// A joined member that has heard beacons long enough to sleep
    Node& MakeSettledMember() {
        Node& node = MakeJoinedMember();
        for (int i = 0; i < 2; ++i) {
            EXPECT_TRUE(node.service->HandleSuperframeStart());
            mock_->advanceTime(1000);
            EXPECT_TRUE(node.service->ProcessReceivedMessage(
                Beacon(), GetRTOS().getTickCount()));
            mock_->advanceTime(19000);
        }
        return node;
    }

    static void FillTiming(storage::ResumeSnapshot& snapshot,
                           const SuperframeService& superframe) {
        snapshot.timing.total_slots = superframe.GetTotalSlots();
        snapshot.timing.slot_duration_ms = superframe.GetSlotDuration();
    }

    static std::vector<std::pair<uint16_t, SlotAllocation::SlotType>> Slots(
        const NetworkService& service) {
        std::vector<std::pair<uint16_t, SlotAllocation::SlotType>> slots;
        service.ForEachSlot([&](const SlotAllocation& allocation) {
            slots.emplace_back(allocation.slot_number, allocation.type);
        });
        return slots;
    }

    os::RTOSMock* mock_ = nullptr;
    std::vector<std::unique_ptr<Node>> nodes_;
};

TEST_F(NetworkServiceResumeTest, ResumedMemberMatchesTheOriginal) {
    Node& original = MakeJoinedMember();
    auto snapshot = original.service->CaptureResumeSnapshot();
    ASSERT_TRUE(snapshot.has_value());
    FillTiming(*snapshot, *original.superframe);
    const auto blob = storage::ResumeSnapshotCodec::Encode(*snapshot);
    ASSERT_TRUE(blob.has_value());

    Node& resumed = MakeNode(kMember);
    ASSERT_TRUE(resumed.service->ApplyResumeSnapshot(*snapshot));

    EXPECT_EQ(resumed.service->GetState(), ProtocolState::NORMAL_OPERATION);
    EXPECT_EQ(resumed.service->GetNetworkManagerAddress(), kManager);
    EXPECT_EQ(resumed.service->GetNetworkId(), kNetworkId);
    EXPECT_EQ(resumed.service->GetMyControlSlotIndex(), kControlSlot);
    EXPECT_EQ(resumed.service->GetMissedSyncBeaconCount(), 0u);
    EXPECT_EQ(resumed.superframe->GetTotalSlots(),
              original.superframe->GetTotalSlots());
    EXPECT_EQ(resumed.superframe->GetSlotDuration(),
              original.superframe->GetSlotDuration());
    EXPECT_EQ(Slots(*resumed.service), Slots(*original.service));
    EXPECT_EQ(
        resumed.service->GetRoutingTable()->GetDirectLinkQuality(kNeighbour),
        original.service->GetRoutingTable()->GetDirectLinkQuality(kNeighbour));
    EXPECT_EQ(resumed.service->GetRoutingTable()->GetLinkQuality(kNeighbour),
              original.service->GetRoutingTable()->GetLinkQuality(kNeighbour));

    // Everything captured comes back unchanged
    auto recaptured = resumed.service->CaptureResumeSnapshot();
    ASSERT_TRUE(recaptured.has_value());
    recaptured->timing = snapshot->timing;
    EXPECT_EQ(storage::ResumeSnapshotCodec::Encode(*recaptured), blob);
}

TEST_F(NetworkServiceResumeTest, ResumedMemberKeepsItsStreamEpoch) {
    Node& original = MakeJoinedMember();
    auto snapshot = original.service->CaptureResumeSnapshot();
    ASSERT_TRUE(snapshot.has_value());
    FillTiming(*snapshot, *original.superframe);
    EXPECT_EQ(snapshot->network.stream_epoch,
              original.service->CaptureSnapshot().stream_epoch);
    snapshot->network.stream_epoch = 0x99;

    // Its sequence streams continue, so their epoch stays
    Node& resumed = MakeNode(kMember);
    ASSERT_TRUE(resumed.service->ApplyResumeSnapshot(*snapshot));
    EXPECT_EQ(resumed.service->CaptureSnapshot().stream_epoch, 0x99);

    // A node that cannot resume starts its streams anew, with the next epoch
    Node& restarted = MakeNode(kMember);
    ASSERT_TRUE(restarted.service->ApplySnapshot(snapshot->network));
    EXPECT_EQ(restarted.service->CaptureSnapshot().stream_epoch, 0x9A);
}

TEST_F(NetworkServiceResumeTest, SnapshotHoldsMembershipAndLinkHistory) {
    Node& member = MakeJoinedMember();
    auto snapshot = member.service->CaptureResumeSnapshot();
    ASSERT_TRUE(snapshot.has_value());

    EXPECT_FALSE(snapshot->network.was_network_manager);
    EXPECT_EQ(snapshot->network.network_id, kNetworkId);
    EXPECT_EQ(snapshot->member.network_manager, kManager);
    EXPECT_EQ(snapshot->member.control_slot_index, kControlSlot);
    EXPECT_EQ(snapshot->member.slots_per_superframe, 20u);
    EXPECT_EQ(snapshot->member.beacon_node_count, 3u);

    EXPECT_EQ(snapshot->member.allocated_data_slots, 2u);

    const NetworkNodeRoute* neighbour = nullptr;
    for (const auto& route : snapshot->routes) {
        if (route.GetAddress() == kNeighbour) {
            neighbour = &route;
        }
    }
    ASSERT_NE(neighbour, nullptr);
    EXPECT_EQ(neighbour->link_stats.messages_received, 5u);
    EXPECT_EQ(neighbour->link_stats.remote_link_quality, 180u);
    EXPECT_EQ(neighbour->path_rtt.srtt_ms, 3000u);
}

TEST_F(NetworkServiceResumeTest, OnlyMembersInNormalOperationCapture) {
    Node& fresh = MakeNode(kMember);
    EXPECT_FALSE(fresh.service->CaptureResumeSnapshot().has_value());

    Node& joining = MakeNode(0x2005);
    ASSERT_TRUE(joining.superframe->StartSuperframe());
    ASSERT_TRUE(joining.service->StartDiscovery(5000));
    ASSERT_TRUE(joining.service->ProcessReceivedMessage(
        Beacon(), GetRTOS().getTickCount()));
    ASSERT_EQ(joining.service->GetState(), ProtocolState::JOINING);
    EXPECT_FALSE(joining.service->CaptureResumeSnapshot().has_value());

    Node& manager = MakeNode(kManager, NodeRole::NETWORK_MANAGER);
    ASSERT_TRUE(manager.superframe->StartSuperframe());
    ASSERT_TRUE(manager.service->CreateNetwork());
    EXPECT_FALSE(manager.service->CaptureResumeSnapshot().has_value());
}

TEST_F(NetworkServiceResumeTest, UnusableSnapshotChangesNothing) {
    Node& member = MakeJoinedMember();
    auto snapshot = member.service->CaptureResumeSnapshot();
    ASSERT_TRUE(snapshot.has_value());
    FillTiming(*snapshot, *member.superframe);

    const auto refused = [&](AddressType address, NodeRole role,
                             const storage::ResumeSnapshot& candidate) {
        Node& node = MakeNode(address, role);
        const Result result = node.service->ApplyResumeSnapshot(candidate);
        return !result &&
               node.service->GetState() == ProtocolState::INITIALIZING &&
               node.service->GetRoutingTable()->GetSize() == 0 &&
               node.service->GetNetworkId() == 0;
    };

    EXPECT_TRUE(refused(0x2009, NodeRole::NODE_ONLY, *snapshot));
    EXPECT_TRUE(refused(kMember, NodeRole::NETWORK_MANAGER, *snapshot));

    storage::ResumeSnapshot inconsistent = *snapshot;
    inconsistent.timing.slot_duration_ms += 1;
    EXPECT_TRUE(refused(kMember, NodeRole::NODE_ONLY, inconsistent));

    storage::ResumeSnapshot too_many_routes = *snapshot;
    for (AddressType i = 0; i < kMaxNodes; ++i) {
        too_many_routes.routes.emplace_back(
            static_cast<AddressType>(0x3000 + i), kNeighbour, 2, 100, 0);
    }
    EXPECT_TRUE(refused(kMember, NodeRole::NODE_ONLY, too_many_routes));

    storage::ResumeSnapshot bad_streams = *snapshot;
    bad_streams.delivery_streams = {{kNeighbour, false, 1, 2, 0}};
    EXPECT_TRUE(refused(kMember, NodeRole::NODE_ONLY, bad_streams));
}

TEST_F(NetworkServiceResumeTest, SnapshotWithAnUnusableControlSlotIsRefused) {
    using Check = NetworkService::RangeCheckFailure;
    Node& member = MakeJoinedMember();
    auto snapshot = member.service->CaptureResumeSnapshot();
    ASSERT_TRUE(snapshot.has_value());
    FillTiming(*snapshot, *member.superframe);

    // The manager's index, the first index beyond the control band, a
    // larger one, and "unassigned"
    for (const int index : {0, int{kMaxNodes}, 254, 0xFF}) {
        storage::ResumeSnapshot candidate = *snapshot;
        candidate.member.control_slot_index = static_cast<uint8_t>(index);
        Node& node = MakeNode(kMember);

        EXPECT_FALSE(node.service->IsResumeSnapshotUsable(candidate))
            << "index " << index;
        EXPECT_FALSE(node.service->ApplyResumeSnapshot(candidate))
            << "index " << index;
        EXPECT_EQ(node.service->GetState(), ProtocolState::INITIALIZING);
        EXPECT_EQ(node.service->GetMyControlSlotIndex(), 0xFF);
        EXPECT_EQ(node.service->GetRoutingTable()->GetSize(), 0u);
        EXPECT_EQ(node.service->GetNetworkId(), 0u);
        EXPECT_EQ(
            node.service->GetRangeCheckFailureCount(Check::kResumeSnapshot),
            2u);
    }

    // The last index of the control band is one a member can hold
    storage::ResumeSnapshot last_index = *snapshot;
    last_index.member.control_slot_index = kMaxNodes - 1;
    Node& node = MakeNode(kMember);
    EXPECT_TRUE(node.service->IsResumeSnapshotUsable(last_index));
    EXPECT_TRUE(node.service->ApplyResumeSnapshot(last_index));
    EXPECT_EQ(node.service->GetMyControlSlotIndex(), kMaxNodes - 1);
    EXPECT_EQ(node.service->GetRangeCheckFailureCount(Check::kResumeSnapshot),
              0u);
}

TEST_F(NetworkServiceResumeTest,
       SnapshotWithSlotsOutsideItsSuperframeIsRefused) {
    Node& member = MakeJoinedMember();
    auto snapshot = member.service->CaptureResumeSnapshot();
    ASSERT_TRUE(snapshot.has_value());
    FillTiming(*snapshot, *member.superframe);
    ASSERT_EQ(snapshot->schedule.slots.size(), snapshot->timing.total_slots);

    // One slot more than the superframe the schedule was saved with
    storage::ResumeSnapshot candidate = *snapshot;
    candidate.schedule.slots.emplace_back(
        static_cast<uint16_t>(candidate.schedule.slots.size()),
        SlotAllocation::SlotType::SLEEP, 0);
    Node& node = MakeNode(kMember);

    EXPECT_FALSE(node.service->ApplyResumeSnapshot(candidate));
    EXPECT_EQ(node.service->GetState(), ProtocolState::INITIALIZING);
    EXPECT_TRUE(node.service->GetSlotTable().empty());
}

TEST_F(NetworkServiceResumeTest,
       SnapshotWithMoreSlotsThanItsAnnouncedSuperframeIsRefused) {
    Node& member = MakeJoinedMember();
    auto snapshot = member.service->CaptureResumeSnapshot();
    ASSERT_TRUE(snapshot.has_value());
    FillTiming(*snapshot, *member.superframe);
    ASSERT_EQ(snapshot->schedule.slots.size(), 20u);
    ASSERT_EQ(snapshot->member.slots_per_superframe, 20u);

    // The table holds 20 slots, the announced superframe 5
    storage::ResumeSnapshot candidate = *snapshot;
    candidate.member.slots_per_superframe = 5;
    Node& node = MakeNode(kMember);

    EXPECT_FALSE(node.service->IsResumeSnapshotUsable(candidate));
    EXPECT_FALSE(node.service->ApplyResumeSnapshot(candidate));
    EXPECT_EQ(node.service->GetState(), ProtocolState::INITIALIZING);
    EXPECT_TRUE(node.service->GetSlotTable().empty());

    // A table that waits for its rebuild is laid out again before it is
    // used, and a member that holds no announced size takes it from the
    // next sync beacon
    storage::ResumeSnapshot waiting = candidate;
    waiting.schedule.rebuild_pending = true;
    EXPECT_TRUE(node.service->IsResumeSnapshotUsable(waiting));
    storage::ResumeSnapshot unannounced = candidate;
    unannounced.member.slots_per_superframe = 0;
    EXPECT_TRUE(node.service->IsResumeSnapshotUsable(unannounced));
}

TEST_F(NetworkServiceResumeTest,
       SlotTableStaysInsideTheSuperframeAfterAResumeAndABeacon) {
    Node& member = MakeJoinedMember();
    auto snapshot = member.service->CaptureResumeSnapshot();
    ASSERT_TRUE(snapshot.has_value());
    FillTiming(*snapshot, *member.superframe);
    storage::ResumeSnapshot candidate = *snapshot;
    candidate.member.slots_per_superframe = 5;

    mock_->advanceTime(25000);
    Node& node = MakeNode(kMember);
    if (node.service->ApplyResumeSnapshot(candidate)) {
        ASSERT_TRUE(node.superframe->ResumeAt(
            candidate.member.last_sync_beacon_ms, 20, 1000, 0));
    }

    // The manager announces the size the node holds, with another slot
    // duration
    mock_->advanceTime(15000);
    auto beacon = SyncBeaconMessage::CreateOriginal(
        0xFFFF, kManager, kNetworkId, 5, 930, kManager, 0, 1, 3);
    ASSERT_TRUE(beacon.has_value());
    node.service->ProcessReceivedMessage(beacon->ToBaseMessage(),
                                         GetRTOS().getTickCount());

    EXPECT_LE(node.service->GetSlotTable().size(),
              node.superframe->GetTotalSlots())
        << "the slot table is longer than the superframe";
}

TEST_F(NetworkServiceResumeTest, DeepSleepNeedsASettledMember) {
    Node& fresh = MakeNode(0x2007);
    EXPECT_STREQ(fresh.service->GetDeepSleepBlocker(),
                 "not in normal operation");

    Node& member = MakeSettledMember();
    EXPECT_EQ(member.service->GetDeepSleepBlocker(), nullptr);

    // A superframe that ends without a beacon: the member has to settle
    // again before it may deep-sleep
    ASSERT_TRUE(member.service->HandleSuperframeStart());
    ASSERT_EQ(member.service->GetMissedSyncBeaconCount(), 0u);
    mock_->advanceTime(20000);
    ASSERT_TRUE(member.service->HandleSuperframeStart());
    ASSERT_GT(member.service->GetMissedSyncBeaconCount(), 0u);
    EXPECT_STREQ(member.service->GetDeepSleepBlocker(),
                 "settling after joining");

    for (int i = 0; i < 3; ++i) {
        mock_->advanceTime(1000);
        ASSERT_TRUE(member.service->ProcessReceivedMessage(
            Beacon(), GetRTOS().getTickCount()));
        mock_->advanceTime(19000);
        ASSERT_TRUE(member.service->HandleSuperframeStart());
    }
    EXPECT_EQ(member.service->GetMissedSyncBeaconCount(), 0u);
    EXPECT_EQ(member.service->GetDeepSleepBlocker(), nullptr);
}

TEST_F(NetworkServiceResumeTest, FrameFromNonUnicastSourceKeepsStateEncodable) {
    const std::vector<uint8_t> payload = {0x01, 0x02};
    for (AddressType source :
         {AddressType{0x8001}, AddressType{0x0000}, kBroadcastAddress}) {
        SCOPED_TRACE(testing::Message() << "source 0x" << std::hex << source);
        Node& member = MakeSettledMember();
        auto broadcast = BroadcastMessage::Create(source, 1, 7, payload);
        ASSERT_TRUE(broadcast.has_value());
        EXPECT_FALSE(member.service->ProcessReceivedMessage(
            broadcast->ToBaseMessage(), GetRTOS().getTickCount()));

        EXPECT_EQ(member.service->GetDeepSleepBlocker(), nullptr);
        auto snapshot = member.service->CaptureResumeSnapshot();
        ASSERT_TRUE(snapshot.has_value());
        FillTiming(*snapshot, *member.superframe);
        EXPECT_TRUE(
            storage::ResumeSnapshotCodec::Encode(*snapshot).has_value());
        nodes_.clear();
    }
}

TEST_F(NetworkServiceResumeTest, PendingScheduleChangeSurvivesTheSleep) {
    Node& original = MakeSettledMember();
    const auto slots_before = Slots(*original.service);
    // A routing change waits for the next rebuild
    ASSERT_TRUE(original.service->UpdateNetworkNode(kNeighbour, false, 3));
    ASSERT_EQ(Slots(*original.service), slots_before);
    EXPECT_EQ(original.service->GetDeepSleepBlocker(), nullptr);

    auto snapshot = original.service->CaptureResumeSnapshot();
    ASSERT_TRUE(snapshot.has_value());
    EXPECT_TRUE(snapshot->schedule.rebuild_pending);
    FillTiming(*snapshot, *original.superframe);

    Node& resumed = MakeNode(kMember);
    ASSERT_TRUE(resumed.service->ApplyResumeSnapshot(*snapshot));
    EXPECT_EQ(Slots(*resumed.service), slots_before);
    auto recaptured = resumed.service->CaptureResumeSnapshot();
    ASSERT_TRUE(recaptured.has_value());
    EXPECT_TRUE(recaptured->schedule.rebuild_pending);

    // Both rebuild at the next beacon, to the same table
    mock_->advanceTime(20000);
    for (Node* node : {&original, &resumed}) {
        ASSERT_TRUE(node->service->ProcessReceivedMessage(
            Beacon(), GetRTOS().getTickCount()));
        auto after = node->service->CaptureResumeSnapshot();
        ASSERT_TRUE(after.has_value());
        EXPECT_FALSE(after->schedule.rebuild_pending);
    }
    EXPECT_EQ(Slots(*resumed.service), Slots(*original.service));
}

TEST_F(NetworkServiceResumeTest, ResumedMemberWaitsForABeacon) {
    Node& original = MakeJoinedMember();
    auto snapshot = original.service->CaptureResumeSnapshot();
    ASSERT_TRUE(snapshot.has_value());
    FillTiming(*snapshot, *original.superframe);
    EXPECT_FALSE(original.service->IsAwaitingResync());

    // The node sleeps through the rest of the superframe and part of the next
    mock_->advanceTime(25000);
    Node& resumed = MakeNode(kMember);
    ASSERT_TRUE(resumed.service->ApplyResumeSnapshot(*snapshot));
    ASSERT_TRUE(resumed.superframe->ResumeAt(
        snapshot->member.last_sync_beacon_ms, 20, 1000, 0));
    EXPECT_TRUE(resumed.service->IsAwaitingResync());
    EXPECT_FALSE(resumed.service->HeardSyncBeaconThisSuperframe());
    EXPECT_STREQ(resumed.service->GetDeepSleepBlocker(),
                 "no sync beacon in this superframe");

    mock_->advanceTime(15000);
    ASSERT_TRUE(resumed.service->ProcessReceivedMessage(
        Beacon(), GetRTOS().getTickCount()));
    EXPECT_FALSE(resumed.service->IsAwaitingResync());
    EXPECT_TRUE(resumed.service->HeardSyncBeaconThisSuperframe());
    EXPECT_EQ(resumed.service->GetDeepSleepBlocker(), nullptr);
}

TEST_F(NetworkServiceResumeTest, NodeThatHasNotJoinedStaysAwake) {
    Node& node = MakeNode(0x2007);
    ASSERT_TRUE(node.superframe->StartSuperframe());
    ASSERT_TRUE(node.service->StartDiscovery(5000));
    EXPECT_STREQ(node.service->GetSleepHold(), "not joined");

    ASSERT_TRUE(node.service->ProcessReceivedMessage(Beacon(),
                                                     GetRTOS().getTickCount()));
    ASSERT_EQ(node.service->GetState(), ProtocolState::JOINING);
    EXPECT_STREQ(node.service->GetSleepHold(), "not joined");
    EXPECT_STREQ(node.service->GetDeepSleepBlocker(),
                 "not in normal operation");
}

TEST_F(NetworkServiceResumeTest, JoinedMemberSettlesBeforeSleeping) {
    Node& member = MakeJoinedMember();  // One beacon heard since joining
    EXPECT_STREQ(member.service->GetSleepHold(), "settling after joining");
    EXPECT_STREQ(member.service->GetDeepSleepBlocker(),
                 "settling after joining");

    for (int i = 0; i < 2; ++i) {
        ASSERT_TRUE(member.service->HandleSuperframeStart());
        mock_->advanceTime(1000);
        ASSERT_TRUE(member.service->ProcessReceivedMessage(
            Beacon(), GetRTOS().getTickCount()));
        mock_->advanceTime(19000);
    }
    EXPECT_EQ(member.service->GetSleepHold(), nullptr);
    EXPECT_EQ(member.service->GetDeepSleepBlocker(), nullptr);

    // A superframe without a beacon starts the settling again
    ASSERT_TRUE(member.service->HandleSuperframeStart());
    mock_->advanceTime(20000);
    ASSERT_TRUE(member.service->HandleSuperframeStart());
    mock_->advanceTime(1000);
    ASSERT_TRUE(member.service->ProcessReceivedMessage(
        Beacon(), GetRTOS().getTickCount()));
    EXPECT_STREQ(member.service->GetSleepHold(), "settling after joining");
}

TEST_F(NetworkServiceResumeTest, ResumedMemberIsAlreadySettled) {
    Node& original = MakeJoinedMember();
    auto snapshot = original.service->CaptureResumeSnapshot();
    ASSERT_TRUE(snapshot.has_value());
    FillTiming(*snapshot, *original.superframe);

    Node& resumed = MakeNode(kMember);
    ASSERT_TRUE(resumed.service->ApplyResumeSnapshot(*snapshot));
    EXPECT_EQ(resumed.service->GetSleepHold(), nullptr);
}

TEST_F(NetworkServiceResumeTest, SponsorStaysAwakeWhileRelayingAJoin) {
    Node& member = MakeSettledMember();
    ASSERT_EQ(member.service->GetSleepHold(), nullptr);

    constexpr AddressType kJoiner = 0x2009;
    auto request =
        JoinRequestMessage::Create(kManager, kJoiner, 2, {}, kMember, kMember);
    ASSERT_TRUE(request.has_value());
    ASSERT_TRUE(
        member.service->ProcessReceivedMessage(request->ToBaseMessage(), 0));
    EXPECT_STREQ(member.service->GetSleepHold(), "relaying a join");

    // Still held in the next superframe, for the response and a retry
    mock_->advanceTime(20000);
    EXPECT_STREQ(member.service->GetSleepHold(), "relaying a join");
    // Released once the superframe after it is over
    mock_->advanceTime(25000);
    EXPECT_EQ(member.service->GetSleepHold(), nullptr);
}

TEST_F(NetworkServiceResumeTest, RelayHoldStaysOverAfterHalfTheTickRange) {
    Node& member = MakeSettledMember();
    constexpr AddressType kJoiner = 0x2009;
    auto request =
        JoinRequestMessage::Create(kManager, kJoiner, 2, {}, kMember, kMember);
    ASSERT_TRUE(request.has_value());
    ASSERT_TRUE(
        member.service->ProcessReceivedMessage(request->ToBaseMessage(), 0));
    ASSERT_STREQ(member.service->GetSleepHold(), "relaying a join");

    // The joiner never joins. The hold ends, and superframes keep starting.
    mock_->advanceTime(45000);
    ASSERT_TRUE(member.service->HandleSuperframeStart());
    ASSERT_EQ(member.service->GetSleepHold(), nullptr);

    // 24.86 days and 49.7 days after the hold ended
    for (int i = 0; i < 2; ++i) {
        mock_->ContinueTickCountFrom(mock_->getTickCount() + 0x80000000u -
                                     1000u);
        EXPECT_EQ(member.service->GetSleepHold(), nullptr)
            << "the ended hold is back after " << (i + 1)
            << " half tick ranges";
    }
}

TEST_F(NetworkServiceResumeTest, RelayHoldEndsWhenTheJoinerIsReachable) {
    Node& member = MakeSettledMember();
    constexpr AddressType kJoiner = 0x2009;
    auto request =
        JoinRequestMessage::Create(kManager, kJoiner, 2, {}, kMember, kMember);
    ASSERT_TRUE(request.has_value());
    ASSERT_TRUE(
        member.service->ProcessReceivedMessage(request->ToBaseMessage(), 0));
    ASSERT_STREQ(member.service->GetSleepHold(), "relaying a join");

    member.service->UpdateRouteEntry(kJoiner, kJoiner, 1, 200, 2, 0);
    EXPECT_EQ(member.service->GetSleepHold(), nullptr);
}

TEST_F(NetworkServiceResumeTest, ManagerStaysAwakeUntilItAnswersAJoin) {
    Node& manager = MakeNode(kManager, NodeRole::NETWORK_MANAGER);
    ASSERT_TRUE(manager.superframe->StartSuperframe());
    ASSERT_TRUE(manager.service->CreateNetwork());
    EXPECT_EQ(manager.service->GetSleepHold(), nullptr);

    auto request =
        JoinRequestMessage::Create(kManager, 0x2009, 2, {}, kManager, 0);
    ASSERT_TRUE(request.has_value());
    ASSERT_TRUE(
        manager.service->ProcessReceivedMessage(request->ToBaseMessage(), 0));
    EXPECT_STREQ(manager.service->GetSleepHold(), "answering a join");

    // The response leaves in the discovery band; the join is applied at the
    // next superframe start
    ASSERT_NE(manager.queue->ExtractMessageOfType(
                  SlotAllocation::SlotType::DISCOVERY_TX),
              nullptr);
    EXPECT_STREQ(manager.service->GetSleepHold(), "answering a join");
    ASSERT_TRUE(manager.service->HandleSuperframeStart());
    EXPECT_EQ(manager.service->GetSleepHold(), nullptr);
}

TEST_F(NetworkServiceResumeTest, SleepsSinceTheLastBeaconAreSampledTogether) {
    Node& member = MakeSettledMember();
    const auto samples =
        member.service->GetSleepClockCalibration(kLight).GetSamples();

    // Two light sleeps in one superframe, then its beacon
    member.service->RecordSleepForCalibration(kLight, 4000);
    member.service->RecordSleepForCalibration(kLight, 6000);
    ASSERT_TRUE(member.service->HandleSuperframeStart());
    mock_->advanceTime(1000);
    ASSERT_TRUE(member.service->ProcessReceivedMessage(
        Beacon(), GetRTOS().getTickCount()));
    mock_->advanceTime(19000);
    EXPECT_EQ(member.service->GetSleepClockCalibration(kLight).GetSamples(),
              samples + 1);

    // Nothing slept since: the next beacon adds no sample
    ASSERT_TRUE(member.service->HandleSuperframeStart());
    mock_->advanceTime(1000);
    ASSERT_TRUE(member.service->ProcessReceivedMessage(
        Beacon(), GetRTOS().getTickCount()));
    mock_->advanceTime(19000);
    EXPECT_EQ(member.service->GetSleepClockCalibration(kLight).GetSamples(),
              samples + 1);
}

TEST_F(NetworkServiceResumeTest, SleepBeforeAMissedBeaconIsNotSampled) {
    Node& member = MakeSettledMember();
    const auto samples =
        member.service->GetSleepClockCalibration(kLight).GetSamples();

    // The beacon of the superframe is missed: the drift seen at the next one
    // includes a superframe awake and is not the sleep clock's error. The
    // last beacon came just before the first start and belongs to it.
    member.service->RecordSleepForCalibration(kLight, 10000);
    ASSERT_TRUE(member.service->HandleSuperframeStart());
    mock_->advanceTime(20000);
    ASSERT_TRUE(member.service->HandleSuperframeStart());
    mock_->advanceTime(20000);
    ASSERT_TRUE(member.service->HandleSuperframeStart());
    mock_->advanceTime(1000);
    ASSERT_TRUE(member.service->ProcessReceivedMessage(
        Beacon(), GetRTOS().getTickCount()));
    EXPECT_EQ(member.service->GetSleepClockCalibration(kLight).GetSamples(),
              samples);
}

TEST_F(NetworkServiceResumeTest, EachKindOfSleepCalibratesItsOwnClock) {
    Node& member = MakeSettledMember();
    NetworkService& service = *member.service;
    const auto light = service.GetSleepClockCalibration(kLight).GetSamples();
    const auto deep = service.GetSleepClockCalibration(kDeep).GetSamples();

    const auto beacon = [&]() {
        ASSERT_TRUE(service.HandleSuperframeStart());
        mock_->advanceTime(1000);
        ASSERT_TRUE(
            service.ProcessReceivedMessage(Beacon(), GetRTOS().getTickCount()));
        mock_->advanceTime(19000);
    };

    service.RecordSleepForCalibration(kDeep, 10000);
    beacon();
    EXPECT_EQ(service.GetSleepClockCalibration(kLight).GetSamples(), light);
    EXPECT_EQ(service.GetSleepClockCalibration(kDeep).GetSamples(), deep + 1);

    // With both kinds, the one that slept longer is sampled
    service.RecordSleepForCalibration(kLight, 4000);
    service.RecordSleepForCalibration(kDeep, 6000);
    beacon();
    EXPECT_EQ(service.GetSleepClockCalibration(kLight).GetSamples(), light);
    EXPECT_EQ(service.GetSleepClockCalibration(kDeep).GetSamples(), deep + 2);

    service.RecordSleepForCalibration(kLight, 8000);
    service.RecordSleepForCalibration(kDeep, 2000);
    beacon();
    EXPECT_EQ(service.GetSleepClockCalibration(kLight).GetSamples(), light + 1);
    EXPECT_EQ(service.GetSleepClockCalibration(kDeep).GetSamples(), deep + 2);
}

TEST_F(NetworkServiceResumeTest, SleepEndingLongBeforeTheBeaconIsNotSampled) {
    Node& member = MakeSettledMember();
    const auto samples =
        member.service->GetSleepClockCalibration(kLight).GetSamples();

    // A resume after the beacon slot: the node stays up most of a superframe
    // on its crystal, so the next beacon's drift is not the sleep's error
    member.service->RecordSleepForCalibration(kLight, 10000);
    mock_->advanceTime(15000);
    ASSERT_TRUE(member.service->HandleSuperframeStart());
    mock_->advanceTime(1000);
    ASSERT_TRUE(member.service->ProcessReceivedMessage(
        Beacon(), GetRTOS().getTickCount()));
    EXPECT_EQ(member.service->GetSleepClockCalibration(kLight).GetSamples(),
              samples);
}

TEST_F(NetworkServiceResumeTest, BeaconJustBeforeTheSuperframeStartIsNotAMiss) {
    Node& member = MakeSettledMember();

    // The node's schedule runs a few ms behind the network's, too little to
    // resynchronize: every beacon arrives just before its superframe starts
    for (int i = 0; i < 4; ++i) {
        mock_->advanceTime(19995);
        ASSERT_TRUE(member.service->ProcessReceivedMessage(
            Beacon(), GetRTOS().getTickCount()));
        mock_->advanceTime(5);
        ASSERT_TRUE(member.service->HandleSuperframeStart());
        EXPECT_STREQ(member.service->GetDeepSleepBlocker(), nullptr) << i;
    }
}

TEST_F(NetworkServiceResumeTest, SuperframeWithoutItsBeaconIsAMiss) {
    Node& member = MakeSettledMember();
    // The beacon of a superframe is missed once that superframe has ended
    ASSERT_TRUE(member.service->HandleSuperframeStart());
    EXPECT_EQ(member.service->GetMissedSyncBeaconCount(), 0u);
    mock_->advanceTime(20000);
    ASSERT_TRUE(member.service->HandleSuperframeStart());
    EXPECT_EQ(member.service->GetMissedSyncBeaconCount(), 1u);
    mock_->advanceTime(20000);
    ASSERT_TRUE(member.service->HandleSuperframeStart());
    EXPECT_EQ(member.service->GetMissedSyncBeaconCount(), 2u);
}

TEST_F(NetworkServiceResumeTest, OpenReliableMessageSurvivesTheSleep) {
    Node& member = MakeSettledMember();
    std::vector<reliability::DeliveryResult> outcomes;
    const auto record = [&](const reliability::DeliveryResult& result) {
        outcomes.push_back(result);
    };
    member.service->SetDeliveryCallback(record);
    ASSERT_EQ(member.service->GetDeepSleepBlocker(), nullptr);

    const std::vector<uint8_t> payload = {1, 2, 3};
    const uint32_t sent_at_ms = GetRTOS().getTickCount();
    const auto id = member.service->SendReliable(kNeighbour, payload, 2, 0);
    ASSERT_NE(id.source, 0u);
    EXPECT_EQ(member.service->GetDeepSleepBlocker(), nullptr);

    auto snapshot = member.service->CaptureResumeSnapshot();
    ASSERT_TRUE(snapshot.has_value());
    FillTiming(*snapshot, *member.superframe);
    ASSERT_EQ(snapshot->pending_reliable.size(), 1u);
    EXPECT_EQ(snapshot->pending_reliable[0].destination, kNeighbour);
    EXPECT_EQ(snapshot->pending_reliable[0].sequence, id.seq);
    EXPECT_EQ(snapshot->pending_reliable[0].payload, payload);
    EXPECT_EQ(snapshot->pending_reliable[0].retries_left, 2u);
    const auto blob = storage::ResumeSnapshotCodec::Encode(*snapshot);
    ASSERT_TRUE(blob.has_value());
    const auto decoded = storage::ResumeSnapshotCodec::Decode(*blob);
    ASSERT_TRUE(decoded.has_value());

    // Less than the timeout toward the neighbour passes
    mock_->advanceTime(2000);
    Node& resumed = MakeNode(kMember);
    resumed.service->SetDeliveryCallback(record);
    ASSERT_TRUE(resumed.service->ApplyResumeSnapshot(*decoded));
    EXPECT_EQ(resumed.service->GetReliablePendingCount(), 0u);
    resumed.service->ResumeOpenReliableMessages(*decoded);
    EXPECT_EQ(resumed.service->GetReliablePendingCount(), 1u);
    resumed.service->ProcessReliableTimers();
    EXPECT_FALSE(resumed.queue->HasAnyMessages());
    EXPECT_TRUE(outcomes.empty());

    // The acknowledgement of the attempt sent before the sleep
    AckPayload ack;
    ack.acked_seq = id.seq;
    ack.echo_timestamp = sent_at_ms;
    const auto bytes = ack.Serialize();
    auto message =
        DataMessage::Create(kMember, kNeighbour, kMember,
                            std::vector<uint8_t>(bytes.begin(), bytes.end()), 5,
                            0, MessageType::ACK);
    ASSERT_TRUE(message.has_value());
    ASSERT_TRUE(resumed.service->ProcessReceivedMessage(
        message->ToBaseMessage(), GetRTOS().getTickCount()));

    ASSERT_EQ(outcomes.size(), 1u);
    EXPECT_EQ(outcomes[0].outcome, reliability::Outcome::Delivered);
    EXPECT_EQ(outcomes[0].id, id);
    EXPECT_EQ(outcomes[0].by, kNeighbour);
    EXPECT_EQ(outcomes[0].rtt_ms, 2000u);
    EXPECT_EQ(resumed.service->GetReliablePendingCount(), 0u);
    // The round trip also updates the estimate toward the destination
    auto route = resumed.service->GetRoutingTable()->FindNode(kNeighbour);
    ASSERT_TRUE(route.has_value());
    EXPECT_NE(route->path_rtt.srtt_ms, 3000u);
}

TEST_F(NetworkServiceResumeTest, OpenReliableMessageOfAnAbandonedSnapshot) {
    Node& member = MakeSettledMember();
    const auto id = member.service->SendReliable(kNeighbour, {1, 2, 3}, 2, 0);
    ASSERT_NE(id.source, 0u);
    auto snapshot = member.service->CaptureResumeSnapshot();
    ASSERT_TRUE(snapshot.has_value());

    // A node that starts without resuming ends the message
    Node& restarted = MakeNode(kMember);
    std::vector<reliability::DeliveryResult> outcomes;
    restarted.service->SetDeliveryCallback(
        [&](const reliability::DeliveryResult& result) {
            outcomes.push_back(result);
        });
    restarted.service->AbandonOpenReliableMessages(*snapshot);
    ASSERT_EQ(outcomes.size(), 1u);
    EXPECT_EQ(outcomes[0].outcome, reliability::Outcome::Failed);
    EXPECT_EQ(outcomes[0].id, id);
    EXPECT_EQ(restarted.service->GetReliablePendingCount(), 0u);
}

TEST_F(NetworkServiceResumeTest, RouteOutlivesOneMissedSuperframe) {
    // A two-minute superframe, longer than the route timeout's floor
    constexpr uint16_t kSlots = 120;
    constexpr uint32_t kSlotMs = 1000;
    constexpr uint32_t kSuperframeMs = kSlots * kSlotMs;
    auto queue = std::make_shared<MessageQueueService>(10);
    auto superframe = std::make_shared<SuperframeService>(kSlots, kSlotMs);
    NetworkService manager(kManager, queue, superframe, nullptr);
    INetworkService::NetworkConfig cfg;
    cfg.node_address = kManager;
    cfg.slots.default_data_slots = 2;
    cfg.slots.max_network_nodes = kMaxNodes;
    ASSERT_TRUE(manager.Configure(cfg));
    ASSERT_TRUE(manager.UpdateRouteEntry(kMember, kMember, 1, 200, 2, 0));

    // A member that resumed late misses one superframe's routing broadcast,
    // and the cleanup runs a while after its next one was due
    mock_->advanceTime(2 * kSuperframeMs + 60000);
    manager.RemoveInactiveNodes();
    auto route = manager.GetRoutingTable()->FindNode(kMember);
    ASSERT_TRUE(route.has_value());
    EXPECT_TRUE(route->is_active);

    // A member gone for longer still expires
    mock_->advanceTime(2 * kSuperframeMs);
    manager.RemoveInactiveNodes();
    route = manager.GetRoutingTable()->FindNode(kMember);
    EXPECT_TRUE(!route.has_value() || !route->is_active);
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
