/**
 * @file election_backoff_test.cpp
 * @brief Network Manager election backoff in FAULT_RECOVERY
 *
 * Each node's election backoff is staggered by role, address and jitter so
 * that the highest-priority node claims first and the others hear its
 * NM_CLAIM. These tests check that the backoff expires at its own deadline
 * (not at the next superframe start) and that a node waiting for its backoff
 * listens on every slot.
 */

#include <gtest/gtest.h>

#include <algorithm>

#include <memory>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "security/tag_context.hpp"

#ifdef ARDUINO

TEST(ElectionBackoffTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

#include "os/rtos_mock.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

class ElectionBackoffTest : public ::testing::Test {
   protected:
    static constexpr AddressType kNodeAddress = 0x1080;

    /// Longer than any backoff of a node one hop from the manager: listen
    /// window (at least kElectionListenSuperframes superframes) + role bonus
    /// + address bonus + jitter
    uint32_t BeyondAnyBackoffMs() const {
        return std::max(kElectionListenWindowMs,
                        kElectionListenSuperframes *
                            superframe_->GetSuperframeDuration()) +
               3 * kElectionListenWindowMs;
    }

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
        cfg.node_role = NodeRole::AUTO;
        cfg.max_hops = 5;
        cfg.max_packet_size = 255;
        cfg.slots.default_data_slots = 2;
        cfg.slots.max_network_nodes = 20;
        ASSERT_TRUE(service_->Configure(cfg));
    }

    void TearDown() override {
        service_.reset();
        superframe_.reset();
        message_queue_.reset();
        mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
    }

    /// Lose the network manager: FAULT_RECOVERY with an election backoff
    void EnterFaultRecovery() {
        service_->SetState(INetworkService::ProtocolState::FAULT_RECOVERY);
        service_->StartElectionBackoff();
        ASSERT_TRUE(service_->IsElectionPending());
    }

    os::RTOSMock* mock_ = nullptr;
    std::shared_ptr<MessageQueueService> message_queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
};

/// Latest superframe, counted from the last beacon a member followed, in
/// which its NM_CLAIM can leave: the superframes that end without a beacon
/// and the one whose start then begins the fault recovery, the listen window
/// of its hop distance, the role and address bonuses with the jitter, and
/// the superframe in which the claim is queued.
uint32_t LatestClaimSuperframe(uint32_t hops, uint32_t superframe_ms) {
    const uint32_t listen_ms = std::max(
        kElectionListenWindowMs,
        superframe_ms * (kElectionListenSuperframes +
                         kElectionListenSuperframesPerHop * (hops - 1)));
    const uint32_t bonus_ms = kElectionListenWindowMs +
                              kElectionListenWindowMs +
                              kElectionListenWindowMs / 2;
    const uint32_t backoff_superframes =
        (listen_ms + bonus_ms + superframe_ms - 1) / superframe_ms;
    return kMaxNoReceivedSyncBeacons + 1 + backoff_superframes + 1;
}

/**
 * In authenticated mode a member seals an NM_CLAIM only up to
 * security::kElectionWindow superframes after the last beacon it followed.
 * The window covers the election of nodes one and two hops from the manager.
 * From three hops on the backoff can end after the window: the claim then
 * stays in the queue and the node takes the manager role without it.
 * Section 13 test 10 of the specification of the mode.
 * Lean: tradeoff_window_one_blocks_election.
 */
TEST(ElectionWindowTest, WindowCoversTheElectionOfNearNodes) {
    EXPECT_EQ(security::kElectionWindow, 16u);
    EXPECT_EQ(kMaxNoReceivedSyncBeacons, 5);
    EXPECT_EQ(kElectionListenSuperframes, 2u);
    EXPECT_EQ(kElectionListenSuperframesPerHop, 4u);

    // One hop: any superframe of 2 s or more
    EXPECT_LE(LatestClaimSuperframe(1, 2000), security::kElectionWindow);
    EXPECT_LE(LatestClaimSuperframe(1, 77000), security::kElectionWindow);
    EXPECT_GT(LatestClaimSuperframe(1, 1700), security::kElectionWindow);
    // Two hops: any superframe of 4.2 s or more
    EXPECT_LE(LatestClaimSuperframe(2, 4200), security::kElectionWindow);
    EXPECT_LE(LatestClaimSuperframe(2, 77000), security::kElectionWindow);
    EXPECT_GT(LatestClaimSuperframe(2, 4000), security::kElectionWindow);
    // Three hops and more are outside the window
    EXPECT_GT(LatestClaimSuperframe(3, 77000), security::kElectionWindow);
    EXPECT_GT(LatestClaimSuperframe(4, 77000), security::kElectionWindow);
}

TEST_F(ElectionBackoffTest, RemainingBackoffCountsDown) {
    EnterFaultRecovery();

    const uint32_t remaining = service_->GetElectionBackoffRemaining();
    ASSERT_GT(remaining, 1000u);

    mock_->advanceTime(1000);
    EXPECT_EQ(service_->GetElectionBackoffRemaining(), remaining - 1000);

    mock_->advanceTime(remaining);
    EXPECT_EQ(service_->GetElectionBackoffRemaining(), 0u);
}

TEST_F(ElectionBackoffTest, ExpiredBackoffStartsElectionWithoutSuperframe) {
    EnterFaultRecovery();
    mock_->advanceTime(BeyondAnyBackoffMs());

    service_->CheckElectionBackoff();

    EXPECT_EQ(service_->GetState(),
              INetworkService::ProtocolState::NM_ELECTION);
    EXPECT_TRUE(message_queue_->HasMessage(MessageType::NM_CLAIM));
}

TEST_F(ElectionBackoffTest, PendingBackoffKeepsWaiting) {
    EnterFaultRecovery();

    service_->CheckElectionBackoff();

    EXPECT_EQ(service_->GetState(),
              INetworkService::ProtocolState::FAULT_RECOVERY);
    EXPECT_FALSE(message_queue_->HasMessage(MessageType::NM_CLAIM));
}

TEST_F(ElectionBackoffTest, BackoffSpanningTickWrapStillWaits) {
    // Move the 32-bit tick counter to 3 s before it wraps; every backoff is
    // longer than that, so its deadline lies past the wrap.
    const uint32_t now = mock_->getTickCount();
    mock_->advanceTime(UINT32_MAX - now - 3000);
    EnterFaultRecovery();

    EXPECT_GT(service_->GetElectionBackoffRemaining(), 3000u);
    service_->CheckElectionBackoff();
    EXPECT_EQ(service_->GetState(),
              INetworkService::ProtocolState::FAULT_RECOVERY);

    mock_->advanceTime(BeyondAnyBackoffMs());
    EXPECT_EQ(service_->GetElectionBackoffRemaining(), 0u);
    service_->CheckElectionBackoff();
    EXPECT_EQ(service_->GetState(),
              INetworkService::ProtocolState::NM_ELECTION);
}

TEST_F(ElectionBackoffTest, WaitingNodeListensOnEverySlot) {
    EnterFaultRecovery();

    auto table = service_->GetSlotTable();
    ASSERT_FALSE(table.empty());
    for (const auto& slot : table) {
        EXPECT_TRUE(slot.IsDiscoverySlot())
            << "Slot " << slot.slot_number
            << " cannot hear another node's NM_CLAIM";
    }
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
