/**
 * @file listen_window_network_test.cpp
 * @brief Listen windows of running nodes
 *
 * A manager and a member at SF10 (slots of 900 ms). The tests look at the
 * member's radio inside single slots and put frames on the air at chosen
 * offsets of a slot, from a transmitter that only the member hears.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>
#include <vector>

#include "../test_integration/lora_mesh_test_fixture.hpp"
#include "protocols/lora_mesh/services/listen_window.hpp"
#include "security/build_options.hpp"
#if LORAMESHER_ENABLE_AUTHENTICATED_MODE
#include "security/memory_security_store.hpp"
#endif
#include "types/messages/loramesher/data_header.hpp"
#include "types/messages/loramesher/data_message.hpp"

namespace loramesher {
namespace test {

namespace {
using SlotAllocation = types::protocols::lora_mesh::SlotAllocation;
using SlotType = SlotAllocation::SlotType;
using ProtocolState = protocols::lora_mesh::INetworkService::ProtocolState;
using radio::RadioState;
}  // namespace

class ListenWindowNetworkTest : public LoRaMeshTestFixture {
   protected:
    static constexpr AddressType kManager = 0x1000;
    static constexpr AddressType kMember = 0x1001;
    static constexpr AddressType kJoiner = 0x1002;
    /// A transmitter outside the network that only the member hears
    static constexpr AddressType kGhost = 0x1F00;
    static constexpr uint8_t kSpreadingFactor = 10;
    static constexpr uint8_t kSyncBeaconType =
        static_cast<uint8_t>(MessageType::SYNC_BEACON);
    static constexpr size_t kTypeOffset = 4;

    TestNode* manager_ = nullptr;
    TestNode* member_ = nullptr;
    /// True for nodes with a network key
    bool with_key_ = false;
#if LORAMESHER_ENABLE_AUTHENTICATED_MODE
    static constexpr security::Key128 kNetworkKey = {
        0x10, 0x21, 0x32, 0x43, 0x54, 0x65, 0x76, 0x87,
        0x98, 0xA9, 0xBA, 0xCB, 0xDC, 0xED, 0xFE, 0x0F};
    std::vector<std::shared_ptr<security::MemorySecurityStore>> stores_;
#endif
    uint8_t next_seq_ = 100;

    void TearDown() override {
        virtual_network_.SetTransmitObserver(nullptr);
        virtual_network_.SetDropFilter(nullptr);
        virtual_network_.SetActivityReportedFromHeaderEnd(false);
        LoRaMeshTestFixture::TearDown();
    }

    static RadioConfig Sf10() {
        RadioConfig config;
        config.setSpreadingFactor(kSpreadingFactor);
        return config;
    }

    TestNode& Create(const char* name, AddressType address, NodeRole role,
                     bool window_on) {
#if LORAMESHER_ENABLE_AUTHENTICATED_MODE
        if (with_key_) {
            auto store = std::make_shared<security::MemorySecurityStore>();
            stores_.push_back(store);
            return CreateNode(
                name, address, role, PinConfig(), Sf10(),
                [window_on, store](LoRaMeshProtocolConfig& config) {
                    config.setShortListenWindow(window_on);
                    config.setNetworkKey(kNetworkKey);
                    config.setSecurityStore(store);
                });
        }
#endif
        return CreateNode(name, address, role, PinConfig(), Sf10(),
                          [window_on](LoRaMeshProtocolConfig& config) {
                              config.setShortListenWindow(window_on);
                          });
    }

    /// Manager and member in one network, with the ghost transmitter
    /// @param member_radio_reports False for a member radio that cannot
    ///        tell whether a frame is arriving
    void Form(bool window_on, bool member_radio_reports = true) {
        manager_ =
            &Create("Manager", kManager, NodeRole::NETWORK_MANAGER, window_on);
        member_ = &Create("Member", kMember, NodeRole::NODE_ONLY, window_on);
        member_->network_adapter->SetReportsReceiveActivity(
            member_radio_reports);
        SetLinkStatus(*manager_, *member_, true);
        ASSERT_TRUE(StartNode(*manager_));
        ASSERT_TRUE(StartNode(*member_));
        ASSERT_TRUE(WaitForNetworkFormation({manager_, member_}, 1));
        // Routing tables and slot tables settle, and the member has heard
        // sync beacons since its join
        AdvanceTime(4 * GetSuperframeDuration(*manager_), 0, 10);
        ASSERT_EQ(member_->protocol->GetState(),
                  ProtocolState::NORMAL_OPERATION);

        virtual_network_.RegisterNode(kGhost, &powered_off_receiver_,
                                      member_->radio_config);
        virtual_network_.SetLinkStatus(kGhost, kManager, false);
        virtual_network_.SetLinkStatus(kGhost, kMember, true);
    }

    protocols::lora_mesh::SuperframeService* Superframe(TestNode& node) {
        return node.protocol->GetSuperframeServiceForTest();
    }

    uint32_t SlotMs() { return Superframe(*member_)->GetSlotDuration(); }

    uint32_t GuardMs() { return GetGuardTime(*member_); }

    /// Latest start of a sender that waits one guard time
    uint32_t LatestStartMs() {
        return protocols::lora_mesh::ListenLatestStartMs(GuardMs(), false);
    }

    RadioState Radio(const TestNode& node) {
        return virtual_network_.GetNodeRadioState(node.address);
    }

    /// Close of the window of a slot with one sender, for a schedule of
    /// the given age
    uint32_t GuardedCloseMs(uint32_t schedule_age_ms) {
        const auto plan = protocols::lora_mesh::ListenPlan::Guarded(
            SlotMs(), GuardMs(),
            protocols::lora_mesh::ListenDriftAllowanceMs(schedule_age_ms),
            protocols::lora_mesh::ListenDetectTimeMs(
                kSpreadingFactor, member_->radio_config.getBandwidth(),
                member_->radio_config.getPreambleLength()));
        EXPECT_EQ(plan.Count(), 1u);
        return plan.At(0).close_ms;
    }

    /// Latest close of a guarded window in this network: the schedule is
    /// at most two superframes old
    uint32_t LatestGuardedCloseMs() {
        return GuardedCloseMs(2 * GetSuperframeDuration(*member_));
    }

    /// The member's slot in which it listens to the manager's data frames
    uint16_t ManagerDataSlot() {
        for (const auto& slot : member_->protocol->GetSlotTable()) {
            if (slot.type == SlotType::RX) {
                return slot.slot_number;
            }
        }
        ADD_FAILURE() << "the member has no data RX slot";
        return 0;
    }

    uint16_t FirstSlotOfType(TestNode& node, SlotType type) {
        for (const auto& slot : node.protocol->GetSlotTable()) {
            if (slot.type == type) {
                return slot.slot_number;
            }
        }
        ADD_FAILURE() << "no slot of the wanted type";
        return 0;
    }

    /// Advance, 1 ms at a time, to the next start of @p slot at the member
    /// and on to @p offset_ms inside it
    void RunToSlot(uint16_t slot, uint32_t offset_ms) {
        auto* superframe = Superframe(*member_);
        const uint32_t timeout = 2 * GetSuperframeDuration(*member_);
        AdvanceTime(timeout, timeout, 1, 0, [superframe, slot]() {
            return superframe->GetCurrentSlot() != slot;
        });
        ASSERT_TRUE(AdvanceTime(timeout, timeout, 1, 0, [superframe, slot]() {
            return superframe->GetCurrentSlot() == slot;
        }));
        RunToOffset(slot, offset_ms);
    }

    /// Advance inside the current slot of the member to @p offset_ms
    void RunToOffset(uint16_t slot, uint32_t offset_ms) {
        auto* superframe = Superframe(*member_);
        ASSERT_TRUE(AdvanceTime(
            SlotMs(), SlotMs(), 1, 0, [superframe, slot, offset_ms]() {
                return superframe->GetCurrentSlot() == slot &&
                       superframe->GetTimeInSlot() >= offset_ms;
            }));
        ASSERT_EQ(superframe->GetCurrentSlot(), slot);
    }

    /// A data frame from the manager to the member with a marked payload
    std::vector<uint8_t> DataFrame(uint8_t marker, size_t payload_size = 8) {
        std::vector<uint8_t> payload(payload_size, marker);
        auto message = DataMessage::Create(kMember, kManager, kMember, payload,
                                           /*ttl=*/5, next_seq_++);
        EXPECT_TRUE(message.has_value());
        auto bytes = message->Serialize();
        EXPECT_TRUE(bytes.has_value());
        return *bytes;
    }

    bool MemberReceived(uint8_t marker) {
        for (const auto& message : member_->received_messages) {
            const auto& payload = message.GetPayload();
            if (!payload.empty() && payload[0] == marker) {
                return true;
            }
        }
        return false;
    }

    /// Put a marked frame on the air at @p offset_ms of the member's next
    /// data RX slot and report whether the member's application got it
    bool InjectAt(uint32_t offset_ms, uint8_t marker, size_t payload_size = 8) {
        const uint16_t slot = ManagerDataSlot();
        RunToSlot(slot, offset_ms);
        virtual_network_.TransmitMessage(kGhost,
                                         DataFrame(marker, payload_size));
        AdvanceTime(2 * SlotMs(), 0, 5);
        return MemberReceived(marker);
    }

    /// Receive time of the member's radio over @p superframes, as a share
    /// of the time of its listening slots. Above 1 when the radio is also
    /// in receive mode in slots of other types.
    double ReceiveShareOfListeningSlots(uint32_t superframes) {
        uint32_t listening_slots = 0;
        for (const auto& slot : member_->protocol->GetSlotTable()) {
            switch (slot.type) {
                case SlotType::RX:
                case SlotType::CONTROL_RX:
                case SlotType::SYNC_BEACON_RX:
                case SlotType::SYNC_BEACON_TX:
                case SlotType::DISCOVERY_RX:
                    listening_slots++;
                    break;
                default:
                    break;
            }
        }
        RunToSlot(0, 0);
        const uint32_t before = member_->network_adapter->GetReceiveTimeMs();
        AdvanceTime(superframes * GetSuperframeDuration(*member_), 0, 5);
        const uint32_t receive_ms =
            member_->network_adapter->GetReceiveTimeMs() - before;
        return static_cast<double>(receive_ms) /
               (static_cast<double>(superframes) * listening_slots * SlotMs());
    }
};

// --- An empty slot ----------------------------------------------------------

TEST_F(ListenWindowNetworkTest, RadioSleepsAfterTheWindowOfAnEmptySlot) {
    Form(/*window_on=*/true);
    const uint16_t slot = ManagerDataSlot();
    const uint32_t close_ms = LatestGuardedCloseMs();
    ASSERT_LT(close_ms + 100, SlotMs());

    RunToSlot(slot, GuardMs());
    EXPECT_EQ(Radio(*member_), RadioState::kReceive);
    RunToOffset(slot, LatestStartMs());
    EXPECT_EQ(Radio(*member_), RadioState::kReceive)
        << "the radio left before the latest start of a sender";

    RunToOffset(slot, close_ms + 20);
    EXPECT_EQ(Radio(*member_), RadioState::kSleep)
        << "the radio still listens to an empty slot after its window";
    RunToOffset(slot, SlotMs() - 20);
    EXPECT_EQ(Radio(*member_), RadioState::kSleep);
}

TEST_F(ListenWindowNetworkTest, WithoutTheWindowTheWholeSlotIsListenedTo) {
    Form(/*window_on=*/false);
    const uint16_t slot = ManagerDataSlot();
    RunToSlot(slot, LatestGuardedCloseMs() + 20);
    EXPECT_EQ(Radio(*member_), RadioState::kReceive);
    RunToOffset(slot, SlotMs() - 20);
    EXPECT_EQ(Radio(*member_), RadioState::kReceive);
}

TEST_F(ListenWindowNetworkTest, ReceiveTimeOfAMemberDropsBelowTwoThirds) {
    Form(/*window_on=*/true);
    const double share = ReceiveShareOfListeningSlots(3);
    printf("[LISTEN-SHARE] window=on share=%.3f\n", share);
    EXPECT_LT(share, 0.66) << "the member's radio is in receive mode for "
                           << share * 100.0 << " % of its listening slots";
    // It still listens through every window
    EXPECT_GT(share, 0.2);
}

TEST_F(ListenWindowNetworkTest, ReceiveTimeWithoutTheWindow) {
    Form(/*window_on=*/false);
    const double share = ReceiveShareOfListeningSlots(3);
    printf("[LISTEN-SHARE] window=off share=%.3f\n", share);
    EXPECT_GT(share, 0.95);
}

// --- A late sender ----------------------------------------------------------

TEST_F(ListenWindowNetworkTest, SenderAtTheLatestStartIsReceived) {
    Form(/*window_on=*/true);
    // The frame starts at the latest offset a sender may use and ends
    // after the close of the window
    const uint32_t latest_ms = LatestStartMs();
    const size_t frame_size = DataFrame(0).size();
    ASSERT_GT(latest_ms + member_->hardware_manager->getTimeOnAir(
                              static_cast<uint8_t>(frame_size)),
              LatestGuardedCloseMs());
    EXPECT_TRUE(InjectAt(latest_ms, 0xA1));
    // and the radio sleeps again once the frame was read
    EXPECT_TRUE(InjectAt(GuardMs(), 0xA2));
}

TEST_F(ListenWindowNetworkTest,
       SenderAtTheLatestStartIsReceivedByARadioThatReportsTheHeader) {
    Form(/*window_on=*/true);
    // The member's radio sees a frame arriving from the end of its header
    virtual_network_.SetActivityReportedFromHeaderEnd(true);
    const uint32_t latest_ms = LatestStartMs();
    const size_t frame_size = DataFrame(0).size();
    ASSERT_GT(latest_ms + member_->hardware_manager->getTimeOnAir(
                              static_cast<uint8_t>(frame_size)),
              LatestGuardedCloseMs());
    EXPECT_TRUE(InjectAt(latest_ms, 0xA4));
    EXPECT_TRUE(InjectAt(GuardMs(), 0xA5));
}

TEST_F(ListenWindowNetworkTest, SenderAfterTheWindowIsMissed) {
    Form(/*window_on=*/true);
    EXPECT_FALSE(InjectAt(LatestGuardedCloseMs() + 30, 0xB1));
    // The same frame is received by a node that listens to whole slots
}

TEST_F(ListenWindowNetworkTest, SenderAfterTheWindowIsHeardWithoutTheWindow) {
    Form(/*window_on=*/false);
    EXPECT_TRUE(InjectAt(LatestGuardedCloseMs() + 30, 0xB2));
}

TEST_F(ListenWindowNetworkTest, RadioStaysUntilTheEndOfALateFrame) {
    Form(/*window_on=*/true);
    const uint16_t slot = ManagerDataSlot();
    const uint32_t latest_ms = LatestStartMs();
    const auto frame = DataFrame(0xA3);
    const uint32_t toa_ms = member_->hardware_manager->getTimeOnAir(
        static_cast<uint8_t>(frame.size()));

    RunToSlot(slot, latest_ms);
    virtual_network_.TransmitMessage(kGhost, frame);
    // After the close of the window and before the end of the frame
    RunToOffset(slot, LatestGuardedCloseMs() + 30);
    ASSERT_LT(LatestGuardedCloseMs() + 30, latest_ms + toa_ms);
    EXPECT_EQ(Radio(*member_), RadioState::kReceive);
    // After the frame
    RunToOffset(slot, latest_ms + toa_ms + 40);
    EXPECT_TRUE(MemberReceived(0xA3));
    EXPECT_EQ(Radio(*member_), RadioState::kSleep);
}

// --- A frame longer than the window ----------------------------------------

TEST_F(ListenWindowNetworkTest, FrameLongerThanTheWindowIsDelivered) {
    Form(/*window_on=*/true);
    // The largest data frame of the network, sent by the manager in its
    // own data slot
    const size_t max_packet = manager_->protocol->GetServiceConfiguration()
                                  .network_config.max_packet_size;
    const size_t header = BaseHeader::Size() + DataHeader::DataFieldsSize();
    std::vector<uint8_t> payload(max_packet - header, 0xC1);
    const uint32_t toa_ms = manager_->hardware_manager->getTimeOnAir(
        static_cast<uint8_t>(max_packet));
    ASSERT_GT(GuardMs() + toa_ms, LatestGuardedCloseMs() + 100)
        << "the frame does not outlast the window";

    ASSERT_TRUE(SendMessage(*manager_, *member_, payload));
    const uint32_t timeout = 3 * GetSuperframeDuration(*manager_);
    EXPECT_TRUE(AdvanceTime(timeout, timeout, 10, 0,
                            [this]() { return MemberReceived(0xC1); }));
}

TEST_F(ListenWindowNetworkTest, DataFlowsBothWaysForTenSuperframes) {
    Form(/*window_on=*/true);
    int sent = 0;
    for (uint8_t i = 0; i < 10; i++) {
        ASSERT_TRUE(
            SendMessage(*manager_, *member_, std::vector<uint8_t>(8, 0xD0)));
        ASSERT_TRUE(
            SendMessage(*member_, *manager_, std::vector<uint8_t>(8, 0xD1)));
        sent++;
        AdvanceTime(GetSuperframeDuration(*manager_), 0, 10);
    }
    AdvanceTime(GetSuperframeDuration(*manager_), 0, 10);
    EXPECT_EQ(GetReceivedMessages(*member_, kManager).size(),
              static_cast<size_t>(sent));
    EXPECT_EQ(GetReceivedMessages(*manager_, kMember).size(),
              static_cast<size_t>(sent));
    EXPECT_EQ(member_->protocol->GetState(), ProtocolState::NORMAL_OPERATION);
}

// --- With a network key -----------------------------------------------------

TEST_F(ListenWindowNetworkTest, WithANetworkKeyDataFlowsThroughTheWindows) {
    if (!security::kAuthenticatedModeBuilt) {
        GTEST_SKIP() << "built without authenticated mode";
    }
    with_key_ = true;
    Form(/*window_on=*/true);
    const uint16_t slot = ManagerDataSlot();
    RunToSlot(slot, LatestGuardedCloseMs() + 20);
    EXPECT_EQ(Radio(*member_), RadioState::kSleep)
        << "the radio still listens to an empty slot after its window";

    int sent = 0;
    for (uint8_t i = 0; i < 10; i++) {
        ASSERT_TRUE(
            SendMessage(*manager_, *member_, std::vector<uint8_t>(8, 0xD0)));
        ASSERT_TRUE(
            SendMessage(*member_, *manager_, std::vector<uint8_t>(8, 0xD1)));
        sent++;
        AdvanceTime(GetSuperframeDuration(*manager_), 0, 10);
    }
    AdvanceTime(GetSuperframeDuration(*manager_), 0, 10);
    EXPECT_EQ(GetReceivedMessages(*member_, kManager).size(),
              static_cast<size_t>(sent));
    EXPECT_EQ(GetReceivedMessages(*manager_, kMember).size(),
              static_cast<size_t>(sent));
    EXPECT_EQ(member_->protocol->GetState(), ProtocolState::NORMAL_OPERATION);
}

// --- The sync slots of a manager --------------------------------------------

TEST_F(ListenWindowNetworkTest, ManagerListensToTheWholeSyncSlotsOfItsMembers) {
    Form(/*window_on=*/true);
    uint16_t slot = 0;
    for (const auto& entry : manager_->protocol->GetSlotTable()) {
        if (entry.type == SlotType::SYNC_BEACON_RX && entry.slot_number > 0) {
            slot = entry.slot_number;
        }
    }
    ASSERT_GT(slot, 0u) << "the manager listens in no sync slot of a member";
    RunToSlot(slot, SlotMs() - 20);
    EXPECT_EQ(Radio(*manager_), RadioState::kReceive)
        << "a beacon forwarded under another manager keeps another time";

    // In the control slot of its member the manager has a window
    const uint16_t control = FirstSlotOfType(*manager_, SlotType::CONTROL_RX);
    RunToSlot(control, SlotMs() - 20);
    EXPECT_EQ(Radio(*manager_), RadioState::kSleep);
}

// --- A schedule that is not confirmed --------------------------------------

TEST_F(ListenWindowNetworkTest, AfterAMissedBeaconTheWholeSlotIsListenedTo) {
    Form(/*window_on=*/true);
    std::atomic<bool> drop_beacons{true};
    virtual_network_.SetDropFilter([&](uint32_t, uint32_t to,
                                       const std::vector<uint8_t>& frame) {
        return drop_beacons && to == kMember && frame.size() > kTypeOffset &&
               frame[kTypeOffset] == kSyncBeaconType;
    });
    auto* network = member_->protocol->GetNetworkServiceForTest();
    const uint32_t timeout = 4 * GetSuperframeDuration(*member_);
    ASSERT_TRUE(AdvanceTime(timeout, timeout, 10, 0, [network]() {
        return network->GetMissedSyncBeaconCount() >= 1;
    }));
    EXPECT_FALSE(network->GetConfirmedScheduleAgeMs().has_value());

    const uint16_t slot = ManagerDataSlot();
    RunToSlot(slot, LatestGuardedCloseMs() + 20);
    EXPECT_EQ(Radio(*member_), RadioState::kReceive)
        << "a member that missed a beacon must listen to the whole slot";
    RunToOffset(slot, SlotMs() - 20);
    EXPECT_EQ(Radio(*member_), RadioState::kReceive);

    // With the next beacon the windows are back
    drop_beacons = false;
    ASSERT_TRUE(AdvanceTime(timeout, timeout, 10, 0, [network]() {
        return network->GetMissedSyncBeaconCount() == 0 &&
               network->GetConfirmedScheduleAgeMs().has_value();
    }));
    RunToSlot(ManagerDataSlot(), LatestGuardedCloseMs() + 20);
    EXPECT_EQ(Radio(*member_), RadioState::kSleep);
    EXPECT_EQ(member_->protocol->GetState(), ProtocolState::NORMAL_OPERATION);
}

TEST_F(ListenWindowNetworkTest, ScheduleAgeIsTheTimeSinceTheLastBeacon) {
    Form(/*window_on=*/true);
    auto* network = member_->protocol->GetNetworkServiceForTest();
    // Just before the manager's beacon slot the schedule is a superframe old
    RunToSlot(0, 0);
    const auto age = network->GetConfirmedScheduleAgeMs();
    ASSERT_TRUE(age.has_value());
    EXPECT_GT(*age, GetSuperframeDuration(*member_) - SlotMs());
    EXPECT_LE(*age, GetSuperframeDuration(*member_) + SlotMs());
    // The manager's age starts again with every superframe
    RunToOffset(0, GuardMs());
    const auto manager_age = manager_->protocol->GetNetworkServiceForTest()
                                 ->GetConfirmedScheduleAgeMs();
    ASSERT_TRUE(manager_age.has_value());
    EXPECT_LT(*manager_age, SlotMs());
}

// --- A radio that cannot report an arriving frame ---------------------------

TEST_F(ListenWindowNetworkTest, RadioWithoutTheQueryListensToTheWholeSlot) {
    Form(/*window_on=*/true, /*member_radio_reports=*/false);
    const uint16_t slot = ManagerDataSlot();
    RunToSlot(slot, LatestGuardedCloseMs() + 20);
    EXPECT_EQ(Radio(*member_), RadioState::kReceive);
    RunToOffset(slot, SlotMs() - 20);
    EXPECT_EQ(Radio(*member_), RadioState::kReceive);
    // so a frame that starts after the window of the others is received
    EXPECT_TRUE(InjectAt(LatestGuardedCloseMs() + 30, 0xE1));
    // and the manager, whose radio can tell, uses its windows
    EXPECT_EQ(member_->protocol->GetState(), ProtocolState::NORMAL_OPERATION);
}

// --- Subslotted slots -------------------------------------------------------

TEST_F(ListenWindowNetworkTest,
       DiscoverySlotIsListenedToThroughItsSubslotStarts) {
    Form(/*window_on=*/true);
    const uint16_t slot = FirstSlotOfType(*member_, SlotType::DISCOVERY_RX);
    const auto& config = LoRaMeshProtocolConfig(kMember);
    // Subslot starts of a join request at SF10
    const uint32_t join_toa_ms = member_->hardware_manager->getTimeOnAir(12);
    std::vector<uint32_t> starts;
    for (uint16_t k = 0; k < config.getDiscoverySubslotConfig().num_subslots;
         k++) {
        const auto timing =
            protocols::lora_mesh::SubslotScheduler::ComputeTiming(
                SlotMs(), config.getDiscoverySubslotConfig(), k, join_toa_ms,
                join_toa_ms);
        ASSERT_TRUE(timing.is_valid);
        if (timing.assigned_subslot != k) {
            break;
        }
        starts.push_back(timing.tx_start_offset_ms);
    }
    ASSERT_EQ(starts.size(), 2u) << "SF10 has two discovery subslots";

    const uint32_t detect_ms = protocols::lora_mesh::ListenDetectTimeMs(
        kSpreadingFactor, member_->radio_config.getBandwidth(),
        member_->radio_config.getPreambleLength());
    // The window of the first start ends after the second one opens, so
    // the two are one window
    const auto plan = protocols::lora_mesh::ListenPlan::Subslots(
        SlotMs(), starts.data(), starts.size(), GuardMs(), 0, GuardMs(),
        detect_ms);
    ASSERT_EQ(plan.Count(), 1u);
    EXPECT_EQ(plan.At(0).open_ms, 0u);
    const uint32_t close_ms = plan.At(0).close_ms;
    EXPECT_EQ(close_ms,
              protocols::lora_mesh::ListenLatestStartMs(starts[1], true) +
                  GuardMs() + detect_ms +
                  protocols::lora_mesh::kListenQueryMarginMs);
    ASSERT_LT(close_ms + 60, SlotMs());

    RunToSlot(slot, starts[0]);
    EXPECT_EQ(Radio(*member_), RadioState::kReceive);
    // One guard before the second start it listens, for a joiner whose
    // schedule is early
    RunToOffset(slot, starts[1] - GuardMs() + 5);
    EXPECT_EQ(Radio(*member_), RadioState::kReceive);
    RunToOffset(slot, starts[1] + GuardMs());
    EXPECT_EQ(Radio(*member_), RadioState::kReceive);
    // After the header of a frame of the last subslot could be reported
    RunToOffset(slot, close_ms + 40);
    EXPECT_EQ(Radio(*member_), RadioState::kSleep);
}

TEST_F(ListenWindowNetworkTest, NodeJoinsBehindAMemberThatUsesWindows) {
    Form(/*window_on=*/true);
    // The joiner hears the member only: its join request, the response and
    // every sync beacon go through the member's subslotted slots
    TestNode& joiner =
        Create("Joiner", kJoiner, NodeRole::NODE_ONLY, /*window_on=*/true);
    SetLinkStatus(joiner, *manager_, false);
    SetLinkStatus(joiner, *member_, true);
    virtual_network_.SetLinkStatus(kGhost, kJoiner, false);
    ASSERT_TRUE(StartNode(joiner));

    const uint32_t timeout =
        GetDiscoveryTimeout(joiner) + 12 * GetSuperframeDuration(*manager_);
    ASSERT_TRUE(AdvanceTime(timeout, timeout, 10, 0, [&joiner]() {
        return joiner.protocol->GetState() == ProtocolState::NORMAL_OPERATION;
    })) << "the node did not join through the member";

    // It stays in, two hops out, and data reaches it
    AdvanceTime(6 * GetSuperframeDuration(*manager_), 0, 10);
    EXPECT_EQ(joiner.protocol->GetState(), ProtocolState::NORMAL_OPERATION);
    ASSERT_TRUE(SendMessage(*manager_, joiner, std::vector<uint8_t>(8, 0xF1)));
    const uint32_t delivery = 4 * GetSuperframeDuration(*manager_);
    EXPECT_TRUE(AdvanceTime(delivery, delivery, 10, 0, [&]() {
        return !GetReceivedMessages(joiner, kManager).empty();
    }));
}

// --- A sender that is served late -------------------------------------------

/// A member whose protocol task is held until 200 ms into its own control
/// slot, later than the latest start its receivers wait for
class LateSenderTest : public ListenWindowNetworkTest {
   protected:
    static constexpr uint32_t kServedAtMs = 200;

    /// Pause() waits for the protocol task to park, so it runs on a helper
    /// thread while this thread advances virtual time
    Result PauseNode(TestNode& node) {
        char addr_str[8];
        snprintf(addr_str, sizeof(addr_str), "0x%04X", node.address);
        std::atomic<bool> done{false};
        Result result = Result::Success();
        std::thread pauser([&]() {
            GetRTOS().SetCurrentTaskNodeAddress(addr_str);
            result = node.protocol->Pause();
            done.store(true, std::memory_order_release);
        });
        auto* mock = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        while (!done.load(std::memory_order_acquire)) {
            if (mock != nullptr && mock->HasExternalWait()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                if (done.load(std::memory_order_acquire) ||
                    !mock->HasExternalWait()) {
                    continue;
                }
                time_controller_.AdvanceTime(1);
            } else {
                std::this_thread::yield();
            }
        }
        pauser.join();
        return result;
    }

    /// Frames the member put on the air in its control slot when its task
    /// was served kServedAtMs into that slot
    /// @param[out] sent_in_next_slot Frames in its next control slot
    size_t FramesOfALateControlSlot(size_t& sent_in_next_slot) {
        const uint16_t slot = FirstSlotOfType(*member_, SlotType::CONTROL_TX);
        EXPECT_GT(slot, 0u);
        auto* superframe = Superframe(*member_);

        RunToSlot(slot - 1, SlotMs() / 2);
        EXPECT_TRUE(PauseNode(*member_));
        EXPECT_EQ(superframe->GetCurrentSlot(), slot - 1);
        while (superframe->GetCurrentSlot() != slot ||
               superframe->GetTimeInSlot() < kServedAtMs) {
            time_controller_.AdvanceTime(1);
        }
        const size_t before = virtual_network_.GetSentMessageCount(kMember);
        EXPECT_TRUE(member_->protocol->Resume());
        size_t sent = 0;
        for (uint32_t elapsed = 0; elapsed < SlotMs(); ++elapsed) {
            time_controller_.AdvanceTime(1);
            if (superframe->GetCurrentSlot() != slot) {
                break;
            }
            sent = virtual_network_.GetSentMessageCount(kMember) - before;
        }

        // Its next control slot, served on time
        RunToSlot(slot, 0);
        const size_t before_next =
            virtual_network_.GetSentMessageCount(kMember);
        RunToOffset(slot, SlotMs() - 5);
        sent_in_next_slot =
            virtual_network_.GetSentMessageCount(kMember) - before_next;
        return sent;
    }
};

TEST_F(LateSenderTest, FrameServedLateIsKeptForTheNextSlot) {
    Form(/*window_on=*/true);
    ASSERT_GT(kServedAtMs, LatestStartMs());
    size_t sent_in_next_slot = 0;
    EXPECT_EQ(FramesOfALateControlSlot(sent_in_next_slot), 0u)
        << "a frame started after the listen window of its receivers";
    EXPECT_EQ(sent_in_next_slot, 1u);
    EXPECT_EQ(member_->protocol->GetState(), ProtocolState::NORMAL_OPERATION);
}

TEST_F(LateSenderTest, WithoutTheWindowAFrameServedLateIsSent) {
    Form(/*window_on=*/false);
    size_t sent_in_next_slot = 0;
    EXPECT_EQ(FramesOfALateControlSlot(sent_in_next_slot), 1u);
    EXPECT_EQ(sent_in_next_slot, 1u);
}

}  // namespace test
}  // namespace loramesher
