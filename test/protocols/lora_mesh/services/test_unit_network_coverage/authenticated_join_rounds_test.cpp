/**
 * @file authenticated_join_rounds_test.cpp
 * @brief The pause between join rounds in authenticated mode: what the
 * security engine holds while the node waits and when it asks again
 */

#include <gtest/gtest.h>

#include <memory>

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

TEST(AuthenticatedJoinRoundsTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

#include "os/rtos_mock.hpp"

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

/**
 * A node in DISCOVERY with its engine. The service receives frames as the
 * protocol hands them over, after the tag check.
 */
class AuthenticatedJoinRoundsTest : public ::testing::Test {
   protected:
    using State = INetworkService::ProtocolState;
    using Status = JoinResponseHeader::ResponseStatus;

    static constexpr AddressType kNode = 0x0A50;
    static constexpr AddressType kManager = 0x0A02;
    static constexpr uint16_t kNetwork = 0xA0A0;
    static constexpr uint32_t kSuperframeMs = 20000;
    static constexpr uint32_t kDiscoveryTimeoutMs = 5000;
    static constexpr security::Key128 kKey = {
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
        0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F};

    void SetUp() override {
        mock_ = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        ASSERT_NE(mock_, nullptr);
        mock_->SeedRandom(42);
        mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);

        queue_ = std::make_shared<MessageQueueService>(10);
        superframe_ = std::make_shared<SuperframeService>();
        service_ = std::make_unique<NetworkService>(kNode, queue_, superframe_,
                                                    nullptr);
        config_.node_address = kNode;
        config_.node_role = NodeRole::NODE_ONLY;
        config_.max_hops = 5;
        config_.max_packet_size = 255;
        config_.slots.default_data_slots = 2;
        config_.slots.max_network_nodes = 20;
        config_.frame_overhead = security::kTagSize;
        ASSERT_TRUE(service_->Configure(config_));

        engine_ = std::make_shared<security::SecurityEngine>(
            kNode, std::make_shared<security::MemorySecurityStore>());
        ASSERT_TRUE(engine_->Init(kKey));
        service_->SetSecurityEngine(engine_);

        ASSERT_TRUE(superframe_->StartSuperframe());
        ASSERT_TRUE(service_->StartDiscovery(kDiscoveryTimeoutMs));
        ASSERT_EQ(service_->GetState(), State::DISCOVERY);
    }

    void TearDown() override {
        service_.reset();
        if (superframe_) {
            superframe_->StopSuperframe();
        }
        mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
    }

    /// Deliver the manager's beacon of @p net_time, a superframe after the
    /// last frame
    void HearBeacon(uint32_t net_time) {
        mock_->advanceTime(kSuperframeMs);
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, kManager, kNetwork, 20, 1000, kManager, 0, 1, 2);
        ASSERT_TRUE(beacon.has_value());
        beacon->SetVersioned(wire::MakeVerFlags(wire::kWireVersion, 0),
                             config_.slots.Sanitized().ConfigHash());
        beacon->SetNetTime(net_time);
        Result r = service_->ProcessReceivedMessage(beacon->ToBaseMessage(),
                                                    GetRTOS().getTickCount());
        EXPECT_TRUE(r) << r.GetErrorMessage();
    }

    /// Deliver a beacon of any network, sent by @p source, a superframe
    /// after the last frame
    void HearBeaconOf(uint32_t net_time, uint16_t network, AddressType manager,
                      AddressType source) {
        mock_->advanceTime(kSuperframeMs);
        auto beacon =
            source == manager
                ? SyncBeaconMessage::CreateOriginal(0xFFFF, manager, network,
                                                    20, 1000, manager, 0, 1, 2)
                : SyncBeaconMessage::CreateForwarded(
                      0xFFFF, source, network, 20, 1000, manager, 1, 0, 0, 4);
        ASSERT_TRUE(beacon.has_value());
        beacon->SetVersioned(wire::MakeVerFlags(wire::kWireVersion, 0),
                             config_.slots.Sanitized().ConfigHash());
        beacon->SetNetTime(net_time);
        Result r = service_->ProcessReceivedMessage(beacon->ToBaseMessage(),
                                                    GetRTOS().getTickCount());
        EXPECT_TRUE(r) << r.GetErrorMessage();
    }

    /// The round in progress gets no answer, and the protocol task starts
    /// discovery again
    void LetTheRoundTimeOut() {
        ASSERT_EQ(service_->GetState(), State::JOINING);
        mock_->advanceTime(service_->GetJoinTimeout() + 1);
        ASSERT_TRUE(service_->PerformJoining(service_->GetJoinTimeout()));
        ASSERT_EQ(service_->GetState(), State::FAULT_RECOVERY);
        Result r = service_->StartDiscovery(kDiscoveryTimeoutMs);
        ASSERT_TRUE(r) << r.GetErrorMessage();
        ASSERT_EQ(service_->GetState(), State::DISCOVERY);
    }

    /// The manager's answer, then the restart of discovery the protocol task
    /// does after a rejection
    void HearRejection() {
        auto response = JoinResponseMessage::Create(
            kNode, kManager, kNetwork, 2, Status::REJECTED, {}, kNode, 0, 3);
        ASSERT_TRUE(response.has_value());
        Result r = service_->ProcessReceivedMessage(response->ToBaseMessage(),
                                                    GetRTOS().getTickCount());
        EXPECT_TRUE(r) << r.GetErrorMessage();
        ASSERT_EQ(service_->GetState(), State::FAULT_RECOVERY);
        r = service_->StartDiscovery(kDiscoveryTimeoutMs);
        ASSERT_TRUE(r) << r.GetErrorMessage();
        ASSERT_EQ(service_->GetState(), State::DISCOVERY);
    }

    void ExpectNoContext() {
        EXPECT_FALSE(engine_->gate().tentative());
        EXPECT_FALSE(engine_->gate().joined());
        EXPECT_FALSE(engine_->gate().synced());
    }

    void ExpectTentative(uint32_t net_time) {
        EXPECT_TRUE(engine_->gate().tentative());
        EXPECT_FALSE(engine_->gate().joined());
        EXPECT_EQ(engine_->SeenNetTime(), net_time);
        EXPECT_EQ(engine_->member().owner, kManager);
        EXPECT_EQ(engine_->member().network_id, kNetwork);
    }

    os::RTOSMock* mock_ = nullptr;
    INetworkService::NetworkConfig config_;
    std::shared_ptr<MessageQueueService> queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
    std::shared_ptr<security::SecurityEngine> engine_;
};

/**
 * Rules B4 and J2 with the pause between join rounds. While a node waits
 * after a failed round, the beacons of that network give it no tentative
 * context, so it seals no JOIN_REQUEST. The first beacon after the pause
 * gives the context of that superframe, and the next round asks with it.
 */
TEST_F(AuthenticatedJoinRoundsTest, PausedNodeHoldsNoContextOfTheNetwork) {
    const uint32_t first = security::MakeNetTime(3, 100);

    HearBeacon(first);
    ASSERT_EQ(service_->GetState(), State::JOINING);
    ExpectTentative(first);

    HearRejection();
    EXPECT_EQ(service_->GetFailedJoinRounds(), 1u);
    ExpectNoContext();

    // The pause after the first round is 2 superframes
    HearBeacon(first + 1);
    EXPECT_EQ(service_->GetState(), State::DISCOVERY);
    ExpectNoContext();

    HearBeacon(first + 2);
    EXPECT_EQ(service_->GetState(), State::JOINING);
    ExpectTentative(first + 2);
}

/**
 * A node that gave a network up after three rounds asks again 256
 * superframes later. The beacon it then hears is far ahead of the last one
 * it used. A node that is not joined takes it as its tentative context at
 * once: the jump limit of rule B2 is for members.
 */
TEST_F(AuthenticatedJoinRoundsTest, SuspendedNodeAsksAgainWithTheNewTime) {
    uint32_t net_time = security::MakeNetTime(3, 100);
    // Rounds 1 to 3, with the pauses of 2 and 4 superframes between them
    for (const uint32_t pause : {2u, 4u, 0u}) {
        HearBeacon(net_time);
        ASSERT_EQ(service_->GetState(), State::JOINING);
        HearRejection();
        for (uint32_t i = 1; i < pause; ++i) {
            HearBeacon(net_time + i);
            ASSERT_EQ(service_->GetState(), State::DISCOVERY);
        }
        net_time += pause;
    }
    ASSERT_EQ(service_->GetFailedJoinRounds(), 3u);
    ASSERT_TRUE(service_->IsJoinSuspended());
    ExpectNoContext();

    HearBeacon(net_time + 10);
    EXPECT_EQ(service_->GetState(), State::DISCOVERY);
    ExpectNoContext();

    // Past the suspension, in the next term of the network
    mock_->advanceTime(256 * kSuperframeMs);
    const uint32_t later = security::MakeNetTime(4, 7);
    HearBeacon(later);
    EXPECT_EQ(service_->GetState(), State::JOINING);
    ExpectTentative(later);
}

/**
 * Rule B8 at the service, against recorded frames around a join. The node
 * hears the true beacon and sends its request, which the manager hears.
 * From then on the node gets only recorded frames: the next beacon three
 * superframes and 250 ms after it was sent, and the join answer with the
 * same delay. Both verify. The answer carries the timing proof, so the
 * node ends on the schedule of the manager and at the network time of the
 * manager, and not a quarter of a slot and three superframes behind.
 */
TEST_F(AuthenticatedJoinRoundsTest, LateAnswerLeavesTheNodeOnTheSchedule) {
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
    constexpr uint32_t kSlotMs = 1000;
    constexpr uint32_t kAirtimeMs = 60;
    constexpr uint8_t kCap = 6;
    constexpr uint32_t kDelayMs = 3 * kSuperframeMs + 250;
    const uint32_t first = security::MakeNetTime(1, 0);

    // The true beacon of superframe 0 puts the node on the manager's
    // schedule
    HearBeacon(first);
    ASSERT_EQ(service_->GetState(), State::JOINING);
    const security::SecurityEngine::Schedule truth =
        service_->GetSecuritySchedule();
    const uint32_t beacon_offset =
        mock_->getTickCount() - truth.superframe_start_ms;
    security::SecurityEngine manager(
        kManager, std::make_shared<security::MemorySecurityStore>());
    ASSERT_TRUE(manager.Init(kKey));
    ASSERT_TRUE(manager.StartTerm(kNetwork, truth, truth.superframe_start_ms));
    ASSERT_EQ(manager.SeenNetTime(), first);

    // The request leaves in slot 5 and the manager hears it. The node
    // makes it at the start of the discovery slot it chose.
    for (uint8_t index = 0;
         index < 16 && !queue_->HasMessage(MessageType::JOIN_REQUEST);
         ++index) {
        service_->HandleDiscoverySlotStart(index);
    }
    auto request = queue_->ExtractMessageOfType(SlotType::DISCOVERY_TX);
    ASSERT_NE(request, nullptr);
    ASSERT_EQ(request->GetType(), MessageType::JOIN_REQUEST);
    auto request_frame = request->Serialize();
    ASSERT_TRUE(request_frame.has_value());
    const uint32_t request_tick = truth.superframe_start_ms + 5 * kSlotMs + 50;
    mock_->advanceTime(request_tick - mock_->getTickCount());
    ASSERT_EQ(engine_->Seal(*request_frame, request_tick, kAirtimeMs),
              security::SealStatus::kSealed);
    manager.StartSlot();
    ASSERT_EQ(manager.Open(*request_frame, request_tick + kAirtimeMs,
                           kAirtimeMs, kCap),
              security::OpenStatus::kAccepted);

    // The manager answers in slot 7 of superframe 1
    security::SecurityEngine::Schedule next = truth;
    next.superframe_start_ms += kSuperframeMs;
    ASSERT_TRUE(manager.ManagerSuperframeStart(next, next.superframe_start_ms));
    auto response = JoinResponseMessage::Create(
        kNode, kManager, kNetwork, 2, Status::ACCEPTED, {}, kNode, 0, 3);
    ASSERT_TRUE(response.has_value());
    auto answer_frame = response->ToBaseMessage().Serialize();
    ASSERT_TRUE(answer_frame.has_value());
    const uint32_t answer_tick = next.superframe_start_ms + 7 * kSlotMs + 50;
    manager.StartSlot();
    ASSERT_EQ(manager.Seal(*answer_frame, answer_tick, kAirtimeMs),
              security::SealStatus::kSealed);

    // The node hears the beacon of superframe 1 with the delay and, not
    // being joined, takes its timing
    mock_->advanceTime(next.superframe_start_ms + kDelayMs + beacon_offset -
                       kSuperframeMs - mock_->getTickCount());
    HearBeacon(first + 1);
    ASSERT_EQ(service_->GetState(), State::JOINING);
    const uint32_t moved = service_->GetSecuritySchedule().superframe_start_ms;
    ASSERT_EQ((moved - truth.superframe_start_ms) % kSuperframeMs, 250u)
        << "the recorded beacon did not move the node";

    // The answer arrives with the same delay
    mock_->advanceTime(answer_tick + kDelayMs + kAirtimeMs -
                       mock_->getTickCount());
    engine_->StartSlot();
    ASSERT_EQ(
        engine_->Open(*answer_frame, mock_->getTickCount(), kAirtimeMs, kCap),
        security::OpenStatus::kAccepted);
    auto plain = BaseMessage::CreateFromSerialized(*answer_frame);
    ASSERT_TRUE(plain.has_value());
    Result r =
        service_->ProcessReceivedMessage(*plain, GetRTOS().getTickCount());
    ASSERT_TRUE(r) << r.GetErrorMessage();
    ASSERT_EQ(service_->GetState(), State::NORMAL_OPERATION);

    // The schedule of the node is the schedule of the manager again
    const uint32_t now = mock_->getTickCount();
    const uint32_t start = service_->GetSecuritySchedule().superframe_start_ms;
    const uint32_t off = (start - truth.superframe_start_ms) % kSuperframeMs;
    EXPECT_TRUE(off <= 3 || off >= kSuperframeMs - 3) << off;
    // And its network time is the true one: superframe 4, not superframe 1
    EXPECT_EQ(engine_->ClockAt(now), first + 4);
    const auto stamp = engine_->StampAt(now);
    ASSERT_TRUE(stamp.has_value());
    EXPECT_EQ(stamp->net_time, first + 4);
    EXPECT_EQ(stamp->slot, 7u);
    EXPECT_EQ(engine_->timing().shift_ms, 0);
}

/**
 * A join answer that verifies and that the service does not act on leaves
 * no joined engine behind. The answer here carries the node's challenge and
 * a good tag, and names as its source a node that is not the manager the
 * round asked. The service ignores it, and the engine is a member of no
 * network afterwards, as the service is.
 * Lean: not modelled.
 */
TEST_F(AuthenticatedJoinRoundsTest, AnswerThatIsNotUsedLeavesNoJoinedEngine) {
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
    constexpr uint32_t kSlotMs = 1000;
    constexpr uint32_t kAirtimeMs = 60;
    constexpr uint8_t kCap = 6;
    constexpr AddressType kOtherSource = 0x0B0B;
    const uint32_t first = security::MakeNetTime(1, 0);

    HearBeacon(first);
    ASSERT_EQ(service_->GetState(), State::JOINING);
    const security::SecurityEngine::Schedule truth =
        service_->GetSecuritySchedule();
    security::SecurityEngine manager(
        kManager, std::make_shared<security::MemorySecurityStore>());
    ASSERT_TRUE(manager.Init(kKey));
    ASSERT_TRUE(manager.StartTerm(kNetwork, truth, truth.superframe_start_ms));

    for (uint8_t index = 0;
         index < 16 && !queue_->HasMessage(MessageType::JOIN_REQUEST);
         ++index) {
        service_->HandleDiscoverySlotStart(index);
    }
    auto request = queue_->ExtractMessageOfType(SlotType::DISCOVERY_TX);
    ASSERT_NE(request, nullptr);
    auto request_frame = request->Serialize();
    ASSERT_TRUE(request_frame.has_value());
    const uint32_t request_tick = truth.superframe_start_ms + 5 * kSlotMs + 50;
    mock_->advanceTime(request_tick - mock_->getTickCount());
    ASSERT_EQ(engine_->Seal(*request_frame, request_tick, kAirtimeMs),
              security::SealStatus::kSealed);
    manager.StartSlot();
    ASSERT_EQ(manager.Open(*request_frame, request_tick + kAirtimeMs,
                           kAirtimeMs, kCap),
              security::OpenStatus::kAccepted);

    // The answer in slot 7, with another source than the manager
    auto response = JoinResponseMessage::Create(
        kNode, kOtherSource, kNetwork, 2, Status::ACCEPTED, {}, kNode, 0, 3);
    ASSERT_TRUE(response.has_value());
    auto answer_frame = response->ToBaseMessage().Serialize();
    ASSERT_TRUE(answer_frame.has_value());
    const uint32_t answer_tick = truth.superframe_start_ms + 7 * kSlotMs + 50;
    manager.StartSlot();
    ASSERT_EQ(manager.Seal(*answer_frame, answer_tick, kAirtimeMs),
              security::SealStatus::kSealed);

    mock_->advanceTime(answer_tick + kAirtimeMs - mock_->getTickCount());
    engine_->StartSlot();
    ASSERT_EQ(
        engine_->Open(*answer_frame, mock_->getTickCount(), kAirtimeMs, kCap),
        security::OpenStatus::kAccepted);
    ASSERT_TRUE(engine_->IsJoined());
    auto plain = BaseMessage::CreateFromSerialized(*answer_frame);
    ASSERT_TRUE(plain.has_value());
    Result r =
        service_->ProcessReceivedMessage(*plain, GetRTOS().getTickCount());
    ASSERT_TRUE(r) << r.GetErrorMessage();

    EXPECT_NE(service_->GetState(), State::NORMAL_OPERATION);
    EXPECT_FALSE(engine_->IsJoined());
}

/**
 * Rule B4 for a node in no network. A recorded beacon of a network that is
 * gone verifies, and the node asks it to join. Nobody answers. During the
 * round the beacon of the live network verifies too. The round then does
 * not count towards giving up, the node holds on to no network after it,
 * and the next beacon of the live network starts a round with that one.
 * At most kMaxJoinRounds rounds are left out of the count this way.
 * Lean: not modelled.
 */
TEST_F(AuthenticatedJoinRoundsTest, RecordedBeaconOfADeadNetworkHoldsNoNode) {
    constexpr uint16_t kDeadNetwork = 0xDEAD;
    constexpr AddressType kDeadManager = 0x0A77;
    const uint32_t dead_time = security::MakeNetTime(9, 300);
    const uint32_t live_time = security::MakeNetTime(2, 40);

    HearBeaconOf(dead_time, kDeadNetwork, kDeadManager, kDeadManager);
    ASSERT_EQ(service_->GetState(), State::JOINING);
    EXPECT_EQ(engine_->member().network_id, kDeadNetwork);
    // The live network is heard and changes nothing in this round
    HearBeacon(live_time);
    ASSERT_EQ(service_->GetState(), State::JOINING);
    EXPECT_EQ(engine_->member().network_id, kDeadNetwork);
    EXPECT_EQ(engine_->SeenNetTime(), dead_time);

    LetTheRoundTimeOut();
    EXPECT_EQ(service_->GetFailedJoinRounds(), 0u);
    ExpectNoContext();

    // The live network is asked next
    HearBeacon(live_time + 20);
    EXPECT_EQ(service_->GetState(), State::JOINING);
    ExpectTentative(live_time + 20);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kManager);
}

TEST_F(AuthenticatedJoinRoundsTest, RoundsLeftOutOfTheCountAreLimited) {
    constexpr uint16_t kDeadNetwork = 0xDEAD;
    constexpr AddressType kDeadManager = 0x0A77;
    uint32_t dead_time = security::MakeNetTime(9, 300);
    uint32_t live_time = security::MakeNetTime(2, 40);
    // The recording wins the race to the node every time
    for (uint8_t round = 1; round <= 5; ++round) {
        SCOPED_TRACE(round);
        // Past every pause for the dead network
        mock_->advanceTime(300 * kSuperframeMs);
        dead_time += 1;
        live_time += 400;
        // The sender of a round without an answer is passed over twice
        for (int beacon = 0;
             beacon < 3 && service_->GetState() != State::JOINING; ++beacon) {
            HearBeaconOf(dead_time, kDeadNetwork, kDeadManager, kDeadManager);
        }
        ASSERT_EQ(service_->GetState(), State::JOINING);
        HearBeacon(live_time);
        LetTheRoundTimeOut();
        EXPECT_EQ(service_->GetFailedJoinRounds(), round <= 3 ? 0u : round - 3);
    }
}

/**
 * A round that got no answer named a sender that may not hear the node,
 * as when the beacon was a copy of the manager's sent on by someone else.
 * The beacons of that sender start no round while another sender of the
 * network may show up: the node asks the relay it does hear. With no other
 * sender, the first one is asked again two superframes later.
 * Lean: not modelled.
 */
TEST_F(AuthenticatedJoinRoundsTest, UnansweredSenderIsNotAskedFirstAgain) {
    constexpr AddressType kRelay = 0x0A03;
    uint32_t net_time = security::MakeNetTime(3, 100);
    HearBeacon(net_time);
    ASSERT_EQ(service_->GetState(), State::JOINING);
    LetTheRoundTimeOut();
    ASSERT_EQ(service_->GetFailedJoinRounds(), 1u);
    // Past the pause of the first round
    mock_->advanceTime(4 * kSuperframeMs);
    net_time += 40;

    // The manager's beacon comes first again and starts nothing
    HearBeacon(++net_time);
    EXPECT_EQ(service_->GetState(), State::DISCOVERY);
    ExpectNoContext();
    // The relay's beacon does
    HearBeaconOf(net_time, kNetwork, kManager, kRelay);
    ASSERT_EQ(service_->GetState(), State::JOINING);
    ExpectTentative(net_time);
    {
        using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
        for (uint8_t index = 0;
             index < 16 && !queue_->HasMessage(MessageType::JOIN_REQUEST);
             ++index) {
            service_->HandleDiscoverySlotStart(index);
        }
        auto queued = queue_->ExtractMessageOfType(SlotType::DISCOVERY_TX);
        ASSERT_NE(queued, nullptr);
        auto request =
            JoinRequestMessage::CreateFromSerialized(*queued->Serialize());
        ASSERT_TRUE(request.has_value());
        EXPECT_EQ(request->GetHeader().GetSponsorAddress(), kRelay);
    }

    // That round fails as well, and only the relay is heard from then on:
    // its first two beacons start nothing, the next one does
    LetTheRoundTimeOut();
    mock_->advanceTime(8 * kSuperframeMs);
    net_time += 40;
    HearBeaconOf(++net_time, kNetwork, kManager, kRelay);
    EXPECT_EQ(service_->GetState(), State::DISCOVERY);
    HearBeaconOf(++net_time, kNetwork, kManager, kRelay);
    EXPECT_EQ(service_->GetState(), State::DISCOVERY);
    HearBeaconOf(++net_time, kNetwork, kManager, kRelay);
    EXPECT_EQ(service_->GetState(), State::JOINING);
}

/**
 * A node that never creates a network holds on to no network it heard and
 * did not join: at the end of a discovery time its engine is free, and a
 * beacon of any network starts the next round.
 * Lean: not modelled.
 */
TEST_F(AuthenticatedJoinRoundsTest, DiscoveryTimeoutFreesTheEngine) {
    const uint32_t net_time = security::MakeNetTime(3, 100);
    // The engine heard a network, as after a beacon the service did not
    // act on
    ASSERT_EQ(engine_->OnBeacon(kNetwork, kManager, net_time,
                                GetRTOS().getTickCount()),
              security::BeaconVerdict::kFollow);
    ASSERT_TRUE(engine_->gate().tentative());

    mock_->advanceTime(kDiscoveryTimeoutMs - 10);
    ASSERT_TRUE(service_->PerformDiscovery(kDiscoveryTimeoutMs));
    EXPECT_TRUE(engine_->gate().tentative());
    mock_->advanceTime(20);
    ASSERT_TRUE(service_->PerformDiscovery(kDiscoveryTimeoutMs));
    ExpectNoContext();
    EXPECT_EQ(service_->GetState(), State::DISCOVERY);

    HearBeaconOf(security::MakeNetTime(1, 5), 0x5151, 0x0A66, 0x0A66);
    EXPECT_EQ(service_->GetState(), State::JOINING);
    EXPECT_EQ(engine_->member().network_id, 0x5151);
}

/**
 * Rule B4 for a node in no network, with recordings of two networks that
 * are gone. They are sent in turn, each one second before the beacon of the
 * live network, so the live beacon comes too soon after the last one to
 * start a round. It is noted all the same. Each recorded network is asked
 * once and then stays paused while the other is asked, and the third round
 * goes to the live network. No round counts as failed before that.
 * Lean: not modelled.
 */
TEST_F(AuthenticatedJoinRoundsTest, TwoRecordedNetworksDoNotHideTheLiveOne) {
    uint32_t live_time = security::MakeNetTime(2, 40);
    uint32_t dead_a = security::MakeNetTime(9, 300);
    uint32_t dead_b = security::MakeNetTime(7, 100);
    int live_rounds = 0;
    int dead_rounds = 0;
    int first_live_round = -1;
    uint8_t failed_before_live = 0;
    for (int round = 0; round < 10; ++round) {
        dead_a += 1;
        dead_b += 1;
        live_time += 40;
        if (round % 2 == 0) {
            HearBeaconOf(dead_a, 0xDEAD, 0x0A77, 0x0A77);
        } else {
            HearBeaconOf(dead_b, 0xBEAD, 0x0A78, 0x0A78);
        }
        // The beacon of the live network, one second later
        mock_->advanceTime(1000);
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, kManager, kNetwork, 20, 1000, kManager, 0, 1, 2);
        ASSERT_TRUE(beacon.has_value());
        beacon->SetVersioned(wire::MakeVerFlags(wire::kWireVersion, 0),
                             config_.slots.Sanitized().ConfigHash());
        beacon->SetNetTime(live_time);
        ASSERT_TRUE(service_->ProcessReceivedMessage(beacon->ToBaseMessage(),
                                                     GetRTOS().getTickCount()));
        if (service_->GetState() != State::JOINING) {
            continue;
        }
        if (engine_->member().network_id == kNetwork) {
            if (live_rounds == 0) {
                first_live_round = round;
                failed_before_live = service_->GetFailedJoinRounds();
            }
            ++live_rounds;
        } else {
            ++dead_rounds;
        }
        LetTheRoundTimeOut();
        ASSERT_FALSE(HasFatalFailure());
    }
    // One round for each recording, then the live network
    EXPECT_EQ(first_live_round, 2);
    EXPECT_EQ(failed_before_live, 0u);
    EXPECT_GE(live_rounds, 1);
    // No recording was asked a second time while the other was paused
    EXPECT_EQ(dead_rounds, 2);
}

/**
 * Rule B4. A round that ends without an answer leaves the engine with no
 * network at once, before the protocol task starts discovery again. Until
 * then the node seals nothing for the network that did not answer.
 * Lean: not modelled.
 */
TEST_F(AuthenticatedJoinRoundsTest, UnansweredRoundLeavesNoContextAtOnce) {
    HearBeacon(security::MakeNetTime(1, 0));
    ASSERT_EQ(service_->GetState(), State::JOINING);
    ASSERT_TRUE(engine_->gate().tentative());
    mock_->advanceTime(service_->GetJoinTimeout() + 1);
    ASSERT_TRUE(service_->PerformJoining(service_->GetJoinTimeout()));
    ASSERT_EQ(service_->GetState(), State::FAULT_RECOVERY);
    ExpectNoContext();
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE

#endif  // ARDUINO
