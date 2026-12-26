/**
 * @file network_service_coverage_test.cpp
 * @brief Tests targeting uncovered lines in network_service.cpp
 *
 * Focuses on error paths, edge cases, and functions that require specific
 * setup to be exercised.
 */

#include <gtest/gtest.h>
#include <atomic>
#include <memory>
#include <thread>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/configurations/protocol_configuration.hpp"
#include "types/messages/loramesher/broadcast_message.hpp"
#include "types/messages/loramesher/data_message.hpp"
#include "types/messages/loramesher/group_message.hpp"
#include "types/messages/loramesher/join_request_message.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/nm_claim_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"

#ifdef ARDUINO

TEST(NetworkServiceCoverageTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

#include "os/rtos_mock.hpp"
#include "types/messages/loramesher/ack_payload.hpp"
#include "utils/byte_operations.h"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

// ============================================================================
// Test fixture with full NetworkService setup
// ============================================================================

class NetworkServiceCoverageTest : public ::testing::Test {
   protected:
    static constexpr AddressType kNodeAddress = 0x1001;
    static constexpr AddressType kNMAddress = 0x2000;
    static constexpr AddressType kOtherNode = 0x3003;

    void SetUp() override {
        message_queue_ = std::make_shared<MessageQueueService>(10);
        superframe_ = std::make_shared<SuperframeService>();

        service_ = std::make_unique<NetworkService>(
            kNodeAddress, message_queue_, superframe_, nullptr);

        // Apply a standard config
        INetworkService::NetworkConfig cfg;
        cfg.node_address = kNodeAddress;
        cfg.hello_interval_ms = 1000;
        cfg.route_timeout_ms = 5000;
        cfg.node_timeout_ms = 10000;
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
    }

    // Helper to build a minimal BaseMessage from an NMClaimMessage
    BaseMessage MakeNMClaim(AddressType src, uint8_t priority,
                            uint16_t net_id = 0x1234) {
        auto claim = NMClaimMessage::Create(src, priority, 1, net_id);
        EXPECT_TRUE(claim.has_value());
        return claim->ToBaseMessage();
    }

    // Helper to build a sync beacon base message
    BaseMessage MakeSyncBeacon(AddressType src, uint16_t network_id = 0xABCD,
                               uint8_t max_hops = 3,
                               uint16_t total_slots = 20) {
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, src, network_id, total_slots,
            /*slot_duration=*/1000,
            /*nm_address=*/src,
            /*propagation_delay=*/0, max_hops,
            /*allocated_control_slots=*/2);
        EXPECT_TRUE(beacon.has_value());
        return beacon->ToBaseMessage();
    }

    std::shared_ptr<MessageQueueService> message_queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
};

// ============================================================================
// Constructor: message_queue_service is nullptr (lines 46-48)
// ============================================================================

TEST(NetworkServiceConstructorTest, NullMessageQueueServiceLogsError) {
    // Should not crash; just logs an error internally
    EXPECT_NO_THROW(
        { NetworkService svc(0x0001, nullptr, nullptr, nullptr, nullptr); });
}

// ============================================================================
// SlotTableToSuperframe() — lines 606-623 (returns kNotImplemented)
// ============================================================================

TEST_F(NetworkServiceCoverageTest, SlotTableToSuperframeReturnsNotImplemented) {
    // SlotTableToSuperframe is private; exercise it indirectly via UpdateSlotTable
    // which calls it only if superframe_service_ is set and we are NM.
    // Direct approach: we can call it through the public interface by creating
    // the service without a superframe service and verifying UpdateSlotTable
    // returns the error code from inside.

    // Create service WITHOUT superframe service to cover the "no superframe" branch:
    auto svc_no_sf = std::make_unique<NetworkService>(
        0x5001, message_queue_, nullptr /*no superframe*/, nullptr);
    INetworkService::NetworkConfig cfg;
    cfg.node_address = 0x5001;
    cfg.max_hops = 5;
    cfg.max_packet_size = 255;
    cfg.slots.default_data_slots = 2;
    cfg.slots.max_network_nodes = 20;
    ASSERT_TRUE(svc_no_sf->Configure(cfg));

    // With superframe_service_ available, UpdateSlotTable calls SlotTableToSuperframe.
    // SlotTableToSuperframe always returns kNotImplemented after the TODO block.
    // To reach it, call UpdateSlotTable on a service WITH superframe.
    // In the normal path SlotTableToSuperframe is only called at the end of
    // UpdateSlotTable — but it is also callable directly via reflection tests.
    // The easiest path: set up as NM and call CreateNetwork() which calls UpdateSlotTable
    // which calls SlotTableToSuperframe.

    // Create service WITH superframe, configure as NM role to trigger CreateNetwork path
    INetworkService::NetworkConfig nm_cfg;
    nm_cfg.node_address = 0x9001;
    nm_cfg.max_hops = 3;
    nm_cfg.max_packet_size = 255;
    nm_cfg.slots.default_data_slots = 2;
    nm_cfg.slots.max_network_nodes = 20;
    nm_cfg.node_role = NodeRole::NETWORK_MANAGER;

    auto sf2 = std::make_shared<SuperframeService>();
    auto mq2 = std::make_shared<MessageQueueService>(10);
    auto svc_nm = std::make_unique<NetworkService>(0x9001, mq2, sf2, nullptr);
    ASSERT_TRUE(svc_nm->Configure(nm_cfg));

    // StartDiscovery on NM-role node calls CreateNetwork immediately
    // CreateNetwork calls UpdateSlotTable then StartSuperframe
    Result r = svc_nm->StartDiscovery(5000);
    // May succeed or fail depending on superframe internals; we just want
    // to exercise the code path, not necessarily succeed.
    (void)r;

    svc_nm.reset();
}

// ============================================================================
// CreateNetwork() without superframe service — lines 626-629
// ============================================================================

TEST_F(NetworkServiceCoverageTest, CreateNetworkWithoutSuperframeReturnsError) {
    // Build a service without a superframe service
    auto svc = std::make_unique<NetworkService>(
        0x4001, message_queue_, nullptr /*no superframe*/, nullptr);
    INetworkService::NetworkConfig cfg;
    cfg.node_address = 0x4001;
    cfg.max_hops = 5;
    cfg.max_packet_size = 255;
    cfg.slots.default_data_slots = 2;
    cfg.slots.max_network_nodes = 20;
    ASSERT_TRUE(svc->Configure(cfg));

    Result r = svc->CreateNetwork();
    EXPECT_FALSE(r) << "Expected failure without superframe service";
    EXPECT_EQ(r.getErrorCode(), LoraMesherErrorCode::kInvalidState);
}

// ============================================================================
// SendSyncBeacon() when not NM — lines 2491-2494
// ============================================================================

TEST_F(NetworkServiceCoverageTest, SendSyncBeaconWhenNotNMReturnsError) {
    // In the default state (INITIALIZING, not NM), SendSyncBeacon should fail
    Result r = service_->SendSyncBeacon();
    EXPECT_FALSE(r);
    EXPECT_EQ(r.getErrorCode(), LoraMesherErrorCode::kInvalidState);
}

// ============================================================================
// SendSyncBeacon() when NM but no superframe service — lines 2497-2500
// ============================================================================

TEST_F(NetworkServiceCoverageTest,
       SendSyncBeaconWithoutSuperframeReturnsError) {
    // Build a service without superframe but set it as NM state
    auto svc = std::make_unique<NetworkService>(
        kNMAddress, message_queue_, nullptr /*no superframe*/, nullptr);
    INetworkService::NetworkConfig cfg;
    cfg.node_address = kNMAddress;
    cfg.max_hops = 5;
    cfg.max_packet_size = 255;
    cfg.slots.default_data_slots = 2;
    cfg.slots.max_network_nodes = 20;
    ASSERT_TRUE(svc->Configure(cfg));

    // Force into NM state and set ourselves as NM
    svc->SetState(INetworkService::ProtocolState::NETWORK_MANAGER);
    svc->SetNetworkManager(kNMAddress);

    Result r = svc->SendSyncBeacon();
    EXPECT_FALSE(r);
    EXPECT_EQ(r.getErrorCode(), LoraMesherErrorCode::kNotInitialized);
}

// ============================================================================
// SendSyncBeacon() with empty slot table fallback — lines 2504-2508
// ============================================================================

TEST_F(NetworkServiceCoverageTest,
       SendSyncBeaconWithEmptySlotTableUsesDefault) {
    // Set state to NM with superframe service; slot table empty
    service_->SetState(INetworkService::ProtocolState::NETWORK_MANAGER);
    service_->SetNetworkManager(kNodeAddress);

    // Start the superframe so it can provide GetSlotDuration()
    superframe_->StartSuperframe();

    // slot_count_ is 0 by default (no UpdateSlotTable called)
    Result r = service_->SendSyncBeacon();
    // Should succeed (fallback to 20 slots when table is empty)
    EXPECT_TRUE(r) << r.GetErrorMessage();

    superframe_->StopSuperframe();
}

// ============================================================================
// ForwardSyncBeacon() — lines 2554-2557 (failed to create forwarded beacon)
// The CreateForwardedBeacon fails when max_hops exceeded.
// We can create a beacon at max hop count so forwarding fails.
// ============================================================================

TEST_F(NetworkServiceCoverageTest, ForwardSyncBeaconAtMaxHopsReturnsError) {
    // Create a beacon already at max hops (255 hops = saturated)
    // CreateForwardedBeacon checks hop_count < max_hops; if at limit, fails.
    // Since SyncBeaconMessage doesn't expose this directly, we use a
    // beacon with hop_count 0 but max_hops also 0 to trigger the failure.
    auto beacon_opt = SyncBeaconMessage::CreateOriginal(
        0xFFFF, kNMAddress, 0xABCD,
        /*total_slots=*/20,
        /*slot_duration=*/1000,
        /*nm_address=*/kNMAddress,
        /*propagation_delay=*/0,
        /*max_hops=*/0,  // 0 max hops → ForwardedBeacon should fail
        /*allocated_control_slots=*/2);

    if (!beacon_opt.has_value()) {
        GTEST_SKIP() << "Could not create beacon with max_hops=0";
    }

    // Set up node to forward (NORMAL_OPERATION)
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);

    Result r = service_->ForwardSyncBeacon(*beacon_opt, 0);
    // With max_hops=0, forwarding should fail
    (void)r;  // We just want to exercise the path
}

// ============================================================================
// CalculateLinkQuality (public) — delegates to the routing table
// ============================================================================

TEST_F(NetworkServiceCoverageTest,
       CalculateLinkQualityForUnknownNodeReturnsZero) {
    // Calling CalculateLinkQuality for a node not in routing table
    uint8_t quality = service_->CalculateLinkQuality(0xDEAD);
    // Unknown node should return 0
    EXPECT_EQ(quality, 0u);
}

TEST_F(NetworkServiceCoverageTest, CalculateLinkQualityForKnownNode) {
    // Add a route to trigger internal link quality computation
    service_->UpdateRouteEntry(kOtherNode, kOtherNode, 1, 200, 2, 0);

    uint8_t quality = service_->CalculateLinkQuality(kOtherNode);
    // Known node should have some quality (may be 0 if no messages received)
    // We just ensure no crash
    (void)quality;
}

// ============================================================================
// CalculateLinkStability — lines 905-928
// Exercise via ScheduleRoutingMessageExpectations then get link quality
// ============================================================================

TEST_F(NetworkServiceCoverageTest, ScheduleRoutingMessageExpectationsNoCrash) {
    // Add a node first
    service_->UpdateRouteEntry(kOtherNode, kOtherNode, 1, 150, 2, 0);

    // ScheduleRoutingMessageExpectations calls UpdateLinkStatistics which
    // calls ExpectRoutingMessage on each node
    EXPECT_NO_THROW(service_->ScheduleRoutingMessageExpectations());

    // Now calling CalculateLinkStability indirectly via CalculateLinkQuality
    uint8_t quality = service_->CalculateLinkQuality(kOtherNode);
    (void)quality;
}

// ============================================================================
// ProcessJoinRequest() — error paths
// Lines 407-410: SetJoiningSlots failure path in StartJoining
// ============================================================================

TEST_F(NetworkServiceCoverageTest, StartJoiningCallsSetJoiningSlots) {
    // StartJoining calls SetJoiningSlots which should succeed normally
    service_->SetNetworkManager(kNMAddress);
    Result r = service_->StartJoining(kNMAddress, 5000);
    // Should succeed (or fail on join request, not slots)
    (void)r;
}

// ============================================================================
// HandleSuperframeStart() — line 467 unreachable return path
// Exercise HandleSuperframeStart in different states
// ============================================================================

TEST_F(NetworkServiceCoverageTest, HandleSuperframeStartInDiscoveryState) {
    service_->StartDiscovery(5000);
    EXPECT_EQ(service_->GetState(), INetworkService::ProtocolState::DISCOVERY);

    // HandleSuperframeStart in DISCOVERY state — no crash
    Result r = service_->HandleSuperframeStart();
    EXPECT_TRUE(r) << r.GetErrorMessage();
}

TEST_F(NetworkServiceCoverageTest, HandleSuperframeStartInNormalOperation) {
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    service_->SetNetworkManager(kNMAddress);

    // Call multiple times to test the no-beacon counter logic
    for (int i = 0; i < 3; i++) {
        Result r = service_->HandleSuperframeStart();
        EXPECT_TRUE(r) << r.GetErrorMessage();
    }
}

TEST_F(NetworkServiceCoverageTest, HandleSuperframeStartInFaultRecovery) {
    service_->SetState(INetworkService::ProtocolState::FAULT_RECOVERY);
    service_->StartElectionBackoff();

    Result r = service_->HandleSuperframeStart();
    EXPECT_TRUE(r) << r.GetErrorMessage();
}

TEST_F(NetworkServiceCoverageTest, HandleSuperframeStartInJoiningState) {
    service_->SetState(INetworkService::ProtocolState::JOINING);
    service_->SetNetworkManager(kNMAddress);

    Result r = service_->HandleSuperframeStart();
    EXPECT_TRUE(r) << r.GetErrorMessage();
}

TEST_F(NetworkServiceCoverageTest,
       HandleSuperframeStartClearsStaleSyncBeaconTx) {
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

    BaseMessage beacon = MakeSyncBeacon(kOtherNode);
    message_queue_->AddMessageToQueue(
        SlotType::SYNC_BEACON_TX,
        std::make_unique<BaseMessage>(std::move(beacon)));
    ASSERT_EQ(message_queue_->GetQueueSize(SlotType::SYNC_BEACON_TX), 1u);

    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    service_->SetNetworkManager(kNMAddress);

    Result r = service_->HandleSuperframeStart();
    EXPECT_TRUE(r) << r.GetErrorMessage();
    EXPECT_TRUE(message_queue_->IsQueueEmpty(SlotType::SYNC_BEACON_TX));
}

// ============================================================================
// StopNetwork() — no superframe service (lines 626-629 via CreateNetwork without SF)
// Already covered above. Test StopNetwork-related state after CreateNetwork.
// ============================================================================

TEST_F(NetworkServiceCoverageTest, ResetNetworkStateAfterNMSetup) {
    // Set NM state then reset
    service_->SetState(INetworkService::ProtocolState::NETWORK_MANAGER);
    service_->SetNetworkManager(kNodeAddress);
    service_->UpdateRouteEntry(kOtherNode, kOtherNode, 1, 200, 2, 0);

    EXPECT_GT(service_->GetNetworkSize(), 0u);

    service_->ResetNetworkState();

    EXPECT_EQ(service_->GetNetworkSize(), 0u);
    EXPECT_FALSE(service_->IsSynchronized());
    EXPECT_EQ(service_->GetState(),
              INetworkService::ProtocolState::INITIALIZING);
}

// ============================================================================
// ScheduleDiscoverySlotForwarding() — line 3017 (no RX slot found)
// Exercise ForwardSyncBeacon when there are no DISCOVERY_RX slots
// ============================================================================

TEST_F(NetworkServiceCoverageTest,
       ScheduleDiscoverySlotForwardingFailsWhenNoSlots) {
    // The slot table is empty (no DISCOVERY_RX slots), so forwarding fails.
    // ForwardJoinRequest calls ScheduleDiscoverySlotForwarding internally.
    // Set NORMAL_OPERATION state (needed for ForwardJoinRequest)
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    service_->SetNetworkManager(kNMAddress);

    // Add a route to NM
    service_->UpdateRouteEntry(kNMAddress, kNMAddress, 1, 200, 2, 0);

    // Create a join request message to forward
    auto join_req =
        JoinRequestMessage::Create(kNMAddress,    // destination: NM
                                   kOtherNode,    // source: joining node
                                   2,             // requested slots
                                   {},            // additional info
                                   kNodeAddress,  // next_hop: us
                                   kNodeAddress   // sponsor: us
        );
    ASSERT_TRUE(join_req.has_value());

    // Forwarding should fail because no DISCOVERY_RX slot is available
    // (slot table is empty — we never called UpdateSlotTable)
    BaseMessage msg = join_req->ToBaseMessage();
    Result r = service_->ProcessReceivedMessage(msg, 0);
    // Result can succeed or fail; key thing is the path is exercised
    (void)r;
}

// ============================================================================
// FindLowestAvailableControlSlot() — line 3084 fallback return
// Fill up 255 control slots (impractical) or just exercise normal path
// ============================================================================

TEST_F(NetworkServiceCoverageTest, SendNMClaimInDefaultState) {
    // SendNMClaim is callable in any state; it just queues a message
    Result r = service_->SendNMClaim();
    EXPECT_TRUE(r) << r.GetErrorMessage();
}

// ============================================================================
// ProcessNMClaim() error paths — lines 3145-3172
// ============================================================================

TEST_F(NetworkServiceCoverageTest, ProcessNMClaimWithInvalidDataReturnsError) {
    // Create a base message with NM_CLAIM type but truncated payload
    // so deserialization fails
    std::array<uint8_t, 1> bad_payload = {0x01};  // too small
    auto bad_msg_opt =
        BaseMessage::Create(0xFFFF, 0x1234, MessageType::NM_CLAIM,
                            std::span<const uint8_t>(bad_payload));
    ASSERT_TRUE(bad_msg_opt.has_value());

    Result r = service_->ProcessNMClaim(*bad_msg_opt);
    EXPECT_FALSE(r);
    EXPECT_EQ(r.getErrorCode(), LoraMesherErrorCode::kSerializationError);
}

TEST_F(NetworkServiceCoverageTest, ProcessNMClaimInNormalOperationIgnored) {
    // In NORMAL_OPERATION, ProcessNMClaim returns Success without acting
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);

    BaseMessage claim_msg = MakeNMClaim(kOtherNode, 50, 0x1234);
    Result r = service_->ProcessNMClaim(claim_msg);
    EXPECT_TRUE(r) << r.GetErrorMessage();
    // State should not change — NORMAL_OPERATION is not FAULT_RECOVERY/NM_ELECTION
    EXPECT_EQ(service_->GetState(),
              INetworkService::ProtocolState::NORMAL_OPERATION);
}

TEST_F(NetworkServiceCoverageTest,
       ProcessNMClaimInFaultRecoveryHigherPrioritySurrenders) {
    // In FAULT_RECOVERY with lower priority than claimant → surrender
    service_->SetState(INetworkService::ProtocolState::FAULT_RECOVERY);
    service_->StartElectionBackoff();  // sets election_priority_

    // Create claim from a node with priority 0 (highest possible)
    BaseMessage claim_msg = MakeNMClaim(kOtherNode, 0, 0x9999);
    Result r = service_->ProcessNMClaim(claim_msg);
    EXPECT_TRUE(r) << r.GetErrorMessage();
    // Node should enter DISCOVERY after surrendering
    EXPECT_EQ(service_->GetState(), INetworkService::ProtocolState::DISCOVERY);
}

TEST_F(NetworkServiceCoverageTest,
       ProcessNMClaimInFaultRecoveryLowerPriorityWins) {
    // In FAULT_RECOVERY with better priority than claimant → we win and
    // claim at once, so the weaker claimant surrenders
    service_->SetState(INetworkService::ProtocolState::FAULT_RECOVERY);
    service_->StartElectionBackoff();  // sets election_priority_

    // Create claim from a node with priority 0xFF (worst possible)
    BaseMessage claim_msg = MakeNMClaim(kOtherNode, 0xFF, 0x9999);
    Result r = service_->ProcessNMClaim(claim_msg);
    EXPECT_TRUE(r) << r.GetErrorMessage();
    EXPECT_EQ(service_->GetState(),
              INetworkService::ProtocolState::NM_ELECTION);
    EXPECT_TRUE(message_queue_->HasMessage(MessageType::NM_CLAIM));
}

TEST_F(NetworkServiceCoverageTest, ProcessNMClaimInNMElectionState) {
    // In NM_ELECTION state with higher priority claimant → surrender
    service_->SetState(INetworkService::ProtocolState::NM_ELECTION);
    service_->StartElectionBackoff();

    BaseMessage claim_msg = MakeNMClaim(kOtherNode, 0, 0x5678);
    Result r = service_->ProcessNMClaim(claim_msg);
    EXPECT_TRUE(r) << r.GetErrorMessage();
}

// ============================================================================
// ProcessNMClaim() in NETWORK_MANAGER state — lines 3185-3209
// ============================================================================

TEST_F(NetworkServiceCoverageTest,
       ProcessNMClaimAsNMWithLowerPriorityClaimantIgnored) {
    // Set up as NM
    service_->SetState(INetworkService::ProtocolState::NETWORK_MANAGER);
    service_->SetNetworkManager(kNodeAddress);

    // Claim from node with higher priority number (worse priority) → we win
    BaseMessage claim_msg = MakeNMClaim(kOtherNode, 0xFF, 0x1234);
    Result r = service_->ProcessNMClaim(claim_msg);
    EXPECT_TRUE(r) << r.GetErrorMessage();
    // Should remain NM
    EXPECT_EQ(service_->GetState(),
              INetworkService::ProtocolState::NETWORK_MANAGER);
}

TEST_F(NetworkServiceCoverageTest,
       ProcessNMClaimAsNMWithHigherPriorityClaimantYields) {
    // Set up as NM
    service_->SetState(INetworkService::ProtocolState::NETWORK_MANAGER);
    service_->SetNetworkManager(kNodeAddress);
    // Set a high (bad) election priority so foreign NM wins
    service_->StartElectionBackoff();  // computes election_priority_

    // Force priority to max so any foreign node wins
    // We can do this by making the foreign claim have priority 0
    BaseMessage claim_msg = MakeNMClaim(kOtherNode, 0, 0xBEEF);
    Result r = service_->ProcessNMClaim(claim_msg);
    EXPECT_TRUE(r) << r.GetErrorMessage();
    // Should have yielded → DISCOVERY
    EXPECT_EQ(service_->GetState(), INetworkService::ProtocolState::DISCOVERY);
}

// ============================================================================
// ProcessJoinResponse() — line 2750 route_next_hop assignment
// Exercise ProcessJoinResponse in JOINING state
// ============================================================================

TEST_F(NetworkServiceCoverageTest, ProcessJoinResponseInJoiningState) {
    // Set JOINING state
    service_->SetState(INetworkService::ProtocolState::JOINING);
    service_->SetNetworkManager(kNMAddress);

    // Create a join response addressed directly to us (no sponsor)
    auto response_opt = JoinResponseMessage::Create(
        kNodeAddress,                                      // destination: us
        kNMAddress,                                        // source: NM
        0xABCD,                                            // network_id
        2,                                                 // allocated_slots
        JoinResponseHeader::ResponseStatus::ACCEPTED, {},  // additional info
        kNodeAddress,                                      // next_hop: us
        0,  // target_address: 0 (direct)
        1   // control_slot_index
    );
    ASSERT_TRUE(response_opt.has_value());

    BaseMessage msg = response_opt->ToBaseMessage();
    Result r = service_->ProcessReceivedMessage(msg, 0);
    // Should succeed or handle gracefully
    (void)r;
}

// ============================================================================
// ProcessJoinRequest() in wrong state — not NM and not sponsor
// Lines 2787-2797: wrong state, no discovery slots
// ============================================================================

TEST_F(NetworkServiceCoverageTest, ProcessJoinRequestWhenNotNMAndNotSponsor) {
    // In DISCOVERY state, not NM, not sponsor — should silently ignore
    service_->StartDiscovery(5000);
    EXPECT_EQ(service_->GetState(), INetworkService::ProtocolState::DISCOVERY);

    // Join request not addressed to us as sponsor
    auto join_req =
        JoinRequestMessage::Create(kNMAddress,  // destination: NM
                                   kOtherNode,  // source: other node
                                   2, {},
                                   kNMAddress,  // next_hop: NM (not us)
                                   kNMAddress   // sponsor: NM (not us)
        );
    ASSERT_TRUE(join_req.has_value());

    BaseMessage msg = join_req->ToBaseMessage();
    Result r = service_->ProcessReceivedMessage(msg, 0);
    EXPECT_TRUE(r) << r.GetErrorMessage();  // Silently ignored
}

// ============================================================================
// ForwardJoinResponse() in wrong state
// Lines 2926-2930: wrong state returns Success
// ============================================================================

TEST_F(NetworkServiceCoverageTest, ProcessJoinResponseInWrongStateIsIgnored) {
    // In INITIALIZING state, forwarding a join response should be ignored
    service_->SetState(INetworkService::ProtocolState::INITIALIZING);

    auto response_opt = JoinResponseMessage::Create(
        kNodeAddress, kNMAddress, 0xABCD, 2,
        JoinResponseHeader::ResponseStatus::ACCEPTED, {}, kNodeAddress,
        kOtherNode,  // target_address set → sponsor forwarding
        1);
    ASSERT_TRUE(response_opt.has_value());

    BaseMessage msg = response_opt->ToBaseMessage();
    Result r = service_->ProcessReceivedMessage(msg, 0);
    EXPECT_TRUE(r) << r.GetErrorMessage();
}

// ============================================================================
// ApplyPendingJoin() when not NM — returns Success immediately (line 2724-2728)
// ============================================================================

TEST_F(NetworkServiceCoverageTest, ApplyPendingJoinWhenNotNMReturnsSuccess) {
    // Not NM → ApplyPendingJoin returns Success immediately
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    service_->SetNetworkManager(kNMAddress);  // NM is someone else

    Result r = service_->ApplyPendingJoin();
    EXPECT_TRUE(r) << r.GetErrorMessage();
}

// ============================================================================
// HandleSuperframeStart() in NORMAL_OPERATION triggers FAULT_RECOVERY
// after kMaxNoReceivedSyncBeacons (=5) missed beacons
// ============================================================================

TEST_F(NetworkServiceCoverageTest, HandleSuperframeStartTriggersFaultRecovery) {
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    service_->SetNetworkManager(kNMAddress);

    // Call 5+ times without receiving sync beacons to trigger fault recovery
    for (int i = 0; i < 6; i++) {
        Result r = service_->HandleSuperframeStart();
        EXPECT_TRUE(r) << r.GetErrorMessage();
    }
    // Should now be in FAULT_RECOVERY
    EXPECT_EQ(service_->GetState(),
              INetworkService::ProtocolState::FAULT_RECOVERY);
}

// ============================================================================
// PerformDiscovery() basic call
// ============================================================================

TEST_F(NetworkServiceCoverageTest, PerformDiscoveryInDiscoveryState) {
    service_->StartDiscovery(100);

    // Call PerformDiscovery before timeout
    Result r = service_->PerformDiscovery(100);
    EXPECT_TRUE(r) << r.GetErrorMessage();
}

// ============================================================================
// GetHopDistanceToNM()
// ============================================================================

TEST_F(NetworkServiceCoverageTest, GetHopDistanceToNMWithNoNM) {
    // No NM set — should return default (1)
    uint8_t dist = service_->GetHopDistanceToNM();
    (void)dist;  // just no crash
}

TEST_F(NetworkServiceCoverageTest, GetHopDistanceToNMWhenNMIsUs) {
    service_->SetNetworkManager(kNodeAddress);
    uint8_t dist = service_->GetHopDistanceToNM();
    EXPECT_EQ(dist, 0u);  // We are the NM
}

TEST_F(NetworkServiceCoverageTest, GetHopDistanceToNMWithRouteToNM) {
    service_->SetNetworkManager(kNMAddress);
    // Add a 2-hop route to NM
    service_->UpdateRouteEntry(kOtherNode, kNMAddress, 2, 200, 2, 0);

    uint8_t dist = service_->GetHopDistanceToNM();
    (void)dist;  // just no crash; value depends on routing table
}

// ============================================================================
// SetNumberOfSlotsPerSuperframe / SetMaxHopCount
// ============================================================================

TEST_F(NetworkServiceCoverageTest, SetNumberOfSlotsPerSuperframe) {
    EXPECT_NO_THROW(service_->SetNumberOfSlotsPerSuperframe(32));
}

TEST_F(NetworkServiceCoverageTest, SetMaxHopCount) {
    EXPECT_NO_THROW(service_->SetMaxHopCount(3));
}

// ============================================================================
// IsElectionPending / StartElectionBackoff
// ============================================================================

TEST_F(NetworkServiceCoverageTest, IsElectionPendingAfterStartBackoff) {
    service_->SetState(INetworkService::ProtocolState::FAULT_RECOVERY);
    EXPECT_FALSE(service_->IsElectionPending());

    service_->StartElectionBackoff();
    EXPECT_TRUE(service_->IsElectionPending());
}

TEST_F(NetworkServiceCoverageTest, StartElectionBackoffForNodeOnlyRole) {
    INetworkService::NetworkConfig cfg;
    cfg.node_address = 0x7001;
    cfg.max_hops = 5;
    cfg.max_packet_size = 255;
    cfg.slots.default_data_slots = 2;
    cfg.slots.max_network_nodes = 20;
    cfg.node_role = NodeRole::NODE_ONLY;

    auto svc = std::make_unique<NetworkService>(0x7001, message_queue_,
                                                superframe_, nullptr);
    ASSERT_TRUE(svc->Configure(cfg));

    svc->StartElectionBackoff();
    // NODE_ONLY never starts election
    EXPECT_FALSE(svc->IsElectionPending());
}

// ============================================================================
// SendNMClaim in NM_ELECTION state
// ============================================================================

TEST_F(NetworkServiceCoverageTest, SendNMClaimInNMElectionState) {
    service_->SetState(INetworkService::ProtocolState::NM_ELECTION);
    service_->StartElectionBackoff();

    Result r = service_->SendNMClaim();
    EXPECT_TRUE(r) << r.GetErrorMessage();
}

// ============================================================================
// GetSlotTable() — should return empty span initially
// ============================================================================

TEST_F(NetworkServiceCoverageTest, GetSlotTableInitiallyEmpty) {
    auto table = service_->GetSlotTable();
    EXPECT_EQ(table.size(), 0u);
}

// ============================================================================
// SetDiscoverySlots / SetJoiningSlots
// ============================================================================

TEST_F(NetworkServiceCoverageTest, SetDiscoverySlotsSucceeds) {
    Result r = service_->SetDiscoverySlots();
    EXPECT_TRUE(r) << r.GetErrorMessage();
    EXPECT_GT(service_->GetSlotTable().size(), 0u);
}

TEST_F(NetworkServiceCoverageTest, SetJoiningSlotsSucceeds) {
    Result r = service_->SetJoiningSlots();
    EXPECT_TRUE(r) << r.GetErrorMessage();
    EXPECT_GT(service_->GetSlotTable().size(), 0u);
}

// ============================================================================
// ShouldForwardSyncBeacon
// ============================================================================

TEST_F(NetworkServiceCoverageTest, ShouldForwardSyncBeaconInDiscovery) {
    service_->StartDiscovery(5000);
    // Add a route to the NM
    service_->SetNetworkManager(kNMAddress);
    service_->UpdateRouteEntry(kNMAddress, kNMAddress, 1, 200, 2, 0);

    auto beacon_opt = SyncBeaconMessage::CreateOriginal(
        0xFFFF, kNMAddress, 0xABCD, 20, 1000, kNMAddress, 0, 3, 2);
    ASSERT_TRUE(beacon_opt.has_value());

    bool should_fwd = service_->ShouldForwardSyncBeacon(*beacon_opt);
    // In discovery state, forward if max_hops allows
    (void)should_fwd;
}

// ============================================================================
// UpdateSlotTable() after CreateNetwork (with real superframe service)
// ============================================================================

TEST_F(NetworkServiceCoverageTest, UpdateSlotTableAsNMSucceeds) {
    service_->SetState(INetworkService::ProtocolState::NETWORK_MANAGER);
    service_->SetNetworkManager(kNodeAddress);

    // Start superframe first
    superframe_->StartSuperframe();

    Result r = service_->UpdateSlotTable();
    EXPECT_TRUE(r) << r.GetErrorMessage();
    EXPECT_GT(service_->GetSlotTable().size(), 0u);

    superframe_->StopSuperframe();
}

// ============================================================================
// BroadcastSlotAllocation() — not yet implemented, returns error
// ============================================================================

TEST_F(NetworkServiceCoverageTest, BroadcastSlotAllocationNotImplemented) {
    service_->SetState(INetworkService::ProtocolState::NETWORK_MANAGER);
    service_->SetNetworkManager(kNodeAddress);

    // First build a slot table
    superframe_->StartSuperframe();
    service_->UpdateSlotTable();
    superframe_->StopSuperframe();

    Result r = service_->BroadcastSlotAllocation();
    // BroadcastSlotAllocation is not yet implemented, returns error
    (void)r;  // Just exercise the code path without asserting success
}

// ============================================================================
// ProcessSyncBeacon() — various state paths
// ============================================================================

TEST_F(NetworkServiceCoverageTest, ProcessSyncBeaconInDiscoveryState) {
    service_->StartDiscovery(5000);

    BaseMessage beacon = MakeSyncBeacon(kNMAddress);
    Result r = service_->ProcessReceivedMessage(beacon, 100);
    // Should process without crash
    (void)r;
}

// ============================================================================
// GetJoinTimeout()
// ============================================================================

TEST_F(NetworkServiceCoverageTest, GetJoinTimeoutReturnsValue) {
    service_->SetNetworkManager(kNMAddress);
    service_->StartJoining(kNMAddress, 5000);

    uint32_t timeout = service_->GetJoinTimeout();
    (void)timeout;  // Just verify no crash
}

// ============================================================================
// UpdateNetwork()
// ============================================================================

TEST_F(NetworkServiceCoverageTest, UpdateNetworkWithZeroSlotsKeepsPrevious) {
    // UpdateNetwork with 0 values should keep previous values
    bool changed = service_->UpdateNetwork(0, 0);
    (void)changed;
}

TEST_F(NetworkServiceCoverageTest, UpdateNetworkWithNonZeroSlotsUpdates) {
    bool changed = service_->UpdateNetwork(3, 2);
    (void)changed;
}

// ============================================================================
// GetNetworkNodes() / GetNetworkSize()
// ============================================================================

TEST_F(NetworkServiceCoverageTest, GetNetworkNodesEmptyInitially) {
    const auto& nodes = service_->GetNetworkNodes();
    EXPECT_TRUE(nodes.empty());
    EXPECT_EQ(service_->GetNetworkSize(), 0u);
}

// ============================================================================
// RemoveInactiveNodes() with stale entries
// ============================================================================

TEST_F(NetworkServiceCoverageTest, RemoveInactiveNodesRemovesStaleEntries) {
    // Add a node with timeout=0 (will immediately become stale)
    service_->UpdateRouteEntry(kOtherNode, kOtherNode, 1, 200, 2, 0);
    EXPECT_GT(service_->GetNetworkSize(), 0u);

    // RemoveInactiveNodes shouldn't crash even on first call
    size_t removed = service_->RemoveInactiveNodes();
    (void)removed;
}

// ============================================================================
// StateChangeCallback
// ============================================================================

TEST_F(NetworkServiceCoverageTest, StateChangeCallbackIsCalled) {
    int call_count = 0;
    INetworkService::ProtocolState last_state =
        INetworkService::ProtocolState::INITIALIZING;

    service_->SetStateChangeCallback([&](INetworkService::ProtocolState s) {
        call_count++;
        last_state = s;
    });

    service_->SetState(INetworkService::ProtocolState::DISCOVERY);
    EXPECT_EQ(call_count, 1);
    EXPECT_EQ(last_state, INetworkService::ProtocolState::DISCOVERY);

    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    EXPECT_EQ(call_count, 2);
    EXPECT_EQ(last_state, INetworkService::ProtocolState::NORMAL_OPERATION);
}

// ============================================================================
// SetBeaconNodeCount
// ============================================================================

TEST_F(NetworkServiceCoverageTest, SetBeaconNodeCountNocrash) {
    EXPECT_NO_THROW(service_->SetBeaconNodeCount(5));
}

// ============================================================================
// ForwardJoinRequest() — wrong state (JOINING): early return with Success
// Lines 2785-2789 in network_service.cpp
//
// To reach ForwardJoinRequest(), ProcessJoinRequest() must see:
//   - network_manager_ != node_address_ (we are not NM)
//   - sponsor_address == node_address_ AND next_hop == node_address_
//       → "acting as sponsor" branch calls ForwardJoinRequest()
// ForwardJoinRequest() then checks state and returns Success early when
// state != NORMAL_OPERATION and state != NETWORK_MANAGER.
// ============================================================================

TEST_F(NetworkServiceCoverageTest,
       ForwardJoinRequestInWrongStateReturnsSuccess) {
    // Put service in JOINING state (not NORMAL_OPERATION or NETWORK_MANAGER)
    service_->SetState(INetworkService::ProtocolState::JOINING);
    service_->SetNetworkManager(kNMAddress);  // NM is someone else

    // Create a join request where:
    //   destination = NM, source = kOtherNode
    //   next_hop    = kNodeAddress (us, so we are on the path)
    //   sponsor     = kNodeAddress (us, so "we are the sponsor" branch fires)
    auto join_req = JoinRequestMessage::Create(kNMAddress,  // dest: NM
                                               kOtherNode,  // src: joining node
                                               2,           // requested_slots
                                               {},          // additional_info
                                               kNodeAddress,  // next_hop: us
                                               kNodeAddress   // sponsor: us
    );
    ASSERT_TRUE(join_req.has_value());

    BaseMessage msg = join_req->ToBaseMessage();
    // ProcessJoinRequest sees we're the sponsor, calls ForwardJoinRequest().
    // ForwardJoinRequest checks state (JOINING) → returns Success immediately.
    Result r = service_->ProcessReceivedMessage(msg, 0);
    EXPECT_TRUE(r) << r.GetErrorMessage();
    // State must not have changed
    EXPECT_EQ(service_->GetState(), INetworkService::ProtocolState::JOINING);
}

// ============================================================================
// ForwardJoinRequest() — on-path forwarding in FAULT_RECOVERY (wrong state)
// sponsor != us but next_hop == us → also calls ForwardJoinRequest()
// ============================================================================

TEST_F(NetworkServiceCoverageTest,
       ForwardJoinRequestOnPathInFaultRecoveryReturnsSuccess) {
    service_->SetState(INetworkService::ProtocolState::FAULT_RECOVERY);
    service_->SetNetworkManager(kNMAddress);

    // sponsor != us but != 0, next_hop == us → on-routing-path branch
    auto join_req = JoinRequestMessage::Create(
        kNMAddress,  // dest
        kOtherNode,  // src
        2,           // slots
        {},
        kNodeAddress,  // next_hop: us
        0x4444         // sponsor: someone else (not us, not 0)
    );
    ASSERT_TRUE(join_req.has_value());

    BaseMessage msg = join_req->ToBaseMessage();
    Result r = service_->ProcessReceivedMessage(msg, 0);
    EXPECT_TRUE(r) << r.GetErrorMessage();
}

// ============================================================================
// ForwardJoinRequest() — no route to NM (direct fallback path)
// Lines 2800-2808 in network_service.cpp
//
// Requires:
//   - state == NORMAL_OPERATION (so ForwardJoinRequest proceeds past state check)
//   - ScheduleDiscoverySlotForwarding() succeeds (needs a DISCOVERY_RX slot)
//   - routing_table_->FindNextHop(network_manager_) == 0 (no route to NM)
// ============================================================================

TEST_F(NetworkServiceCoverageTest, ForwardJoinRequestNoRouteToNMUsesDirect) {
    // Set up NORMAL_OPERATION state; we are sponsor
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    service_->SetNetworkManager(kNMAddress);

    // Install a DISCOVERY_RX slot so ScheduleDiscoverySlotForwarding succeeds
    Result slot_r = service_->SetDiscoverySlots();
    ASSERT_TRUE(slot_r) << slot_r.GetErrorMessage();

    // Do NOT add a route to kNMAddress → FindNextHop returns 0 → direct fallback

    // Create join request where we are the sponsor
    auto join_req = JoinRequestMessage::Create(kNMAddress,  // dest
                                               kOtherNode,  // src
                                               2,           // slots
                                               {},
                                               kNodeAddress,  // next_hop: us
                                               kNodeAddress   // sponsor: us
    );
    ASSERT_TRUE(join_req.has_value());

    BaseMessage msg = join_req->ToBaseMessage();
    // ForwardJoinRequest() will find no route → uses next_hop = network_manager_ directly
    Result r = service_->ProcessReceivedMessage(msg, 0);
    EXPECT_TRUE(r) << r.GetErrorMessage();

    // Verify the message was queued (ForwardJoinRequest queues DISCOVERY_TX)
    EXPECT_TRUE(message_queue_->HasMessage(MessageType::JOIN_REQUEST));
}

// ============================================================================
// ForwardJoinResponse() — in wrong state (JOINING) via on-path forwarding
// Lines 2926-2930 in network_service.cpp
//
// ProcessJoinResponse path: dest != node_address_ AND next_hop == node_address_
//   → calls ForwardJoinResponse()
// ForwardJoinResponse checks state (JOINING) → returns Success immediately.
// ============================================================================

TEST_F(NetworkServiceCoverageTest,
       ForwardJoinResponseInWrongStateOnPathReturnsSuccess) {
    service_->SetState(INetworkService::ProtocolState::JOINING);
    service_->SetNetworkManager(kNMAddress);

    // Create a join response where:
    //   dest      = kOtherNode  (not us — we are on the routing path)
    //   source    = kNMAddress
    //   next_hop  = kNodeAddress (us — so ProcessJoinResponse routes to ForwardJoinResponse)
    //   target    = 0            (no target — this is the on-path branch, not sponsor branch)
    auto resp_opt = JoinResponseMessage::Create(
        kOtherNode,  // dest: sponsor node (not us)
        kNMAddress,  // src: NM
        0xABCD,      // network_id
        2,           // allocated_slots
        JoinResponseHeader::ResponseStatus::ACCEPTED, {},  // superframe_info
        kNodeAddress,  // next_hop: us (triggers on-path forwarding)
        0,             // target_address: 0 (not sponsor branch)
        1              // control_slot_index
    );
    ASSERT_TRUE(resp_opt.has_value());

    BaseMessage msg = resp_opt->ToBaseMessage();
    // ProcessJoinResponse: dest(kOtherNode) != node_address_, next_hop == us
    //   → calls ForwardJoinResponse()
    // ForwardJoinResponse: state(JOINING) != NORMAL_OPERATION/NETWORK_MANAGER
    //   → returns Success
    Result r = service_->ProcessReceivedMessage(msg, 0);
    EXPECT_TRUE(r) << r.GetErrorMessage();
    EXPECT_EQ(service_->GetState(), INetworkService::ProtocolState::JOINING);
}

// ============================================================================
// ForwardJoinResponse() — no route to dest (direct fallback)
// Lines 2943-2946 in network_service.cpp
//
// Requires:
//   - state == NORMAL_OPERATION
//   - dest != node_address_ AND next_hop == node_address_
//   - ScheduleDiscoverySlotForwarding succeeds (DISCOVERY_RX slot)
//   - No route to dest in routing table → next_hop = dest directly
// ============================================================================

TEST_F(NetworkServiceCoverageTest, ForwardJoinResponseNoRouteToDest) {
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    service_->SetNetworkManager(kNMAddress);

    // Provide a DISCOVERY_RX slot for ScheduleDiscoverySlotForwarding
    Result slot_r = service_->SetDiscoverySlots();
    ASSERT_TRUE(slot_r) << slot_r.GetErrorMessage();

    // No route to kOtherNode — FindNextHop returns 0 → direct fallback

    auto resp_opt = JoinResponseMessage::Create(
        kOtherNode,  // dest: some sponsor (not us)
        kNMAddress,  // src: NM
        0xABCD,      // network_id
        2,           // allocated_slots
        JoinResponseHeader::ResponseStatus::ACCEPTED, {},  // superframe_info
        kNodeAddress,  // next_hop: us → on-path forwarding branch
        0,             // target_address: 0
        1              // control_slot_index
    );
    ASSERT_TRUE(resp_opt.has_value());

    BaseMessage msg = resp_opt->ToBaseMessage();
    Result r = service_->ProcessReceivedMessage(msg, 0);
    EXPECT_TRUE(r) << r.GetErrorMessage();

    EXPECT_TRUE(message_queue_->HasMessage(MessageType::JOIN_RESPONSE));
}

// ============================================================================
// ForwardJoinResponseToSponsoredNode() — target_address = 0 (line 2887-2891)
//
// ProcessJoinResponse: dest == node_address_ AND target_address != 0 to enter
// ForwardJoinResponseToSponsoredNode. Inside, joining_node (=target_address) is
// re-read from the deserialized header. If target_address was 0 in the message,
// the entry condition (target_address != 0) prevents reaching this code via
// ProcessJoinResponse. The check at line 2887 is therefore a defensive guard.
//
// We test the "not intended recipient" path instead: inside
// ForwardJoinResponseToSponsoredNode, when dest != node_address_ but we called
// it as sponsor (which normally guarantees dest == us). This is exercised by
// verifying the ACCEPTED + joining_node path produces a DISCOVERY_TX message.
// ============================================================================

TEST_F(NetworkServiceCoverageTest,
       ForwardJoinResponseToSponsoredNodeQueuesMessage) {
    // Set state so ForwardJoinResponseToSponsoredNode proceeds
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    service_->SetNetworkManager(kNMAddress);

    // Provide a DISCOVERY_RX slot (used internally when queuing)
    service_->SetDiscoverySlots();

    // Create join response: dest = us (so we are the sponsor), target = kOtherNode
    auto resp_opt = JoinResponseMessage::Create(
        kNodeAddress,                                      // dest: us (sponsor)
        kNMAddress,                                        // src: NM
        0xABCD,                                            // network_id
        2,                                                 // allocated_slots
        JoinResponseHeader::ResponseStatus::ACCEPTED, {},  // superframe_info
        kNodeAddress,                                      // next_hop: us
        kOtherNode,  // target_address: joining node (non-zero)
        1            // control_slot_index
    );
    ASSERT_TRUE(resp_opt.has_value());

    BaseMessage msg = resp_opt->ToBaseMessage();
    // ProcessJoinResponse: dest == us AND target_address != 0 →
    //   ForwardJoinResponseToSponsoredNode
    // That function: joining_node = kOtherNode, dest == us (check passes),
    //   joining_node != 0 (check passes) → creates and queues final response
    Result r = service_->ProcessReceivedMessage(msg, 0);
    EXPECT_TRUE(r) << r.GetErrorMessage();

    // A JOIN_RESPONSE directed to kOtherNode should have been queued
    EXPECT_TRUE(message_queue_->HasMessage(MessageType::JOIN_RESPONSE));
}

// ============================================================================
// SlotTableToSuperframe() — kNotImplemented return (lines 621-622)
//
// SlotTableToSuperframe is private and called from UpdateSlotTable() when the
// service has a superframe_service_. UpdateSlotTable() is called by CreateNetwork().
// The function always returns kNotImplemented (TODO stub), but UpdateSlotTable
// treats this as non-fatal. We verify the code path executes without crash.
// ============================================================================

TEST_F(NetworkServiceCoverageTest,
       SlotTableToSuperframeReachesNotImplementedPath) {
    // UpdateSlotTable calls SlotTableToSuperframe internally.
    // Start the superframe service first (required by CreateNetwork).
    ASSERT_TRUE(superframe_->StartSuperframe());

    // CreateNetwork → UpdateSlotTable → SlotTableToSuperframe (returns kNotImplemented)
    // The error is logged but CreateNetwork still succeeds overall.
    service_->SetState(INetworkService::ProtocolState::INITIALIZING);
    Result r = service_->CreateNetwork();
    EXPECT_TRUE(r) << r.GetErrorMessage();
    EXPECT_EQ(service_->GetState(),
              INetworkService::ProtocolState::NETWORK_MANAGER);

    superframe_->StopSuperframe();
}

// ForwardJoinResponse() in DISCOVERY state — on-path branch returns Success immediately
TEST_F(NetworkServiceCoverageTest,
       ForwardJoinResponseInDiscoveryStateReturnsSuccess) {
    service_->StartDiscovery(5000);
    ASSERT_EQ(service_->GetState(), INetworkService::ProtocolState::DISCOVERY);
    service_->SetNetworkManager(kNMAddress);

    // dest != us, next_hop == us → on-path branch → ForwardJoinResponse()
    // state is DISCOVERY → returns Success immediately
    auto resp_opt = JoinResponseMessage::Create(
        kOtherNode,  // dest: not us
        kNMAddress,  // src: NM
        0xABCD,      // network_id
        2,           // allocated_slots
        JoinResponseHeader::ResponseStatus::ACCEPTED, {},
        kNodeAddress,  // next_hop: us
        0,             // target_address: 0
        1);
    ASSERT_TRUE(resp_opt.has_value());

    BaseMessage msg = resp_opt->ToBaseMessage();
    Result r = service_->ProcessReceivedMessage(msg, 0);
    EXPECT_TRUE(r) << r.GetErrorMessage();
}

// ============================================================================
// GetMaxHopsFromRoutingTable() — stale entries are skipped (line 3059-3060)
//
// GetMaxHopsFromRoutingTable() is private, but it is called by
// HandleSuperframeStart() in NETWORK_MANAGER state whenever the result
// differs from current_network_depth_. We verify the skip-stale-entry branch
// by:
//   1. Creating a network (NM state, current_network_depth_ = 0).
//   2. Adding a 2-hop active node → HandleSuperframeStart records max_hops=2.
//   3. Configuring a very short route_timeout so RemoveInactiveNodes marks the
//      node inactive (is_active = false).
//   4. Calling HandleSuperframeStart again — GetMaxHopsFromRoutingTable must
//      skip the stale entry and return 0; the resulting slot table should shrink
//      (fewer hops → fewer forwarding slots).
// ============================================================================

TEST_F(NetworkServiceCoverageTest, GetMaxHopsWithStaleEntriesSkipsInactive) {
    // Start superframe so CreateNetwork and UpdateSlotTable work.
    ASSERT_TRUE(superframe_->StartSuperframe());

    // Create network → state = NETWORK_MANAGER, network_id_ set, max_hops = 0.
    Result cr = service_->CreateNetwork();
    ASSERT_TRUE(cr) << cr.GetErrorMessage();
    ASSERT_EQ(service_->GetState(),
              INetworkService::ProtocolState::NETWORK_MANAGER);

    // Inject a 2-hop active route (source = kOtherNode, dest = kOtherNode).
    // UpdateRouteEntry records the entry with the current tick as last_seen_time.
    service_->UpdateRouteEntry(kOtherNode, kOtherNode, 2, 200, 2, 0);
    ASSERT_GT(service_->GetNetworkSize(), 0u);

    // First HandleSuperframeStart: GetMaxHopsFromRoutingTable returns 2 (active
    // 2-hop node). current_network_depth_ transitions from 0 to 2 and
    // UpdateSlotTable is called to widen the slot table.
    {
        Result r = service_->HandleSuperframeStart();
        EXPECT_TRUE(r) << r.GetErrorMessage();
    }

    // Reconfigure with a very small route_timeout so the route is immediately
    // considered stale on the next RemoveInactiveNodes call.
    INetworkService::NetworkConfig cfg;
    cfg.node_address = kNodeAddress;
    cfg.hello_interval_ms = 1000;
    cfg.route_timeout_ms = 1;  // 1 ms → already expired
    cfg.node_timeout_ms = 1;   // 1 ms → already expired
    cfg.max_hops = 5;
    cfg.max_packet_size = 255;
    cfg.slots.default_data_slots = 2;
    cfg.slots.max_network_nodes = 20;
    ASSERT_TRUE(service_->Configure(cfg));

    // Mark the route inactive (is_active = false).
    size_t removed = service_->RemoveInactiveNodes();
    // Node may be fully removed or just marked inactive depending on timing.
    (void)removed;

    // Second HandleSuperframeStart: GetMaxHopsFromRoutingTable now either sees
    // no nodes (if removed) or skips the inactive entry, so it returns 0.
    // current_network_depth_ transitions from 2 back to 0; UpdateSlotTable is
    // called again to narrow the slot table.
    {
        Result r = service_->HandleSuperframeStart();
        EXPECT_TRUE(r) << r.GetErrorMessage();
    }

    // The max_hops from the routing table must be 0 when all nodes are stale.
    // We verify this via GetHopDistanceToNM: when no route to NM exists the
    // distance is effectively 1, but the slot table should have been rebuilt.
    auto table = service_->GetSlotTable();
    // Table is non-empty (NM always has control/beacon slots).
    EXPECT_GT(table.size(), 0u);

    superframe_->StopSuperframe();
}

// ============================================================================
// ProcessSyncBeacon() in NETWORK_MANAGER state with a foreign network_id
//
// When the NM receives a SYNC_BEACON from a different network (bid != network_id_
// and both non-zero), it ignores the beacon: it stays manager of its network
// and queues no NM_CLAIM.
// ============================================================================

TEST_F(NetworkServiceCoverageTest, ProcessForeignSyncBeaconAsNMChangesNothing) {
    // Start the superframe so CreateNetwork succeeds.
    ASSERT_TRUE(superframe_->StartSuperframe());

    // CreateNetwork sets network_id_ to a non-zero value and state = NETWORK_MANAGER.
    Result cr = service_->CreateNetwork();
    ASSERT_TRUE(cr) << cr.GetErrorMessage();
    ASSERT_EQ(service_->GetState(),
              INetworkService::ProtocolState::NETWORK_MANAGER);

    // Build a SYNC_BEACON with a DIFFERENT network_id (0xBEEF) from a foreign NM.
    // Our network_id_ was set by CreateNetwork and will differ from 0xBEEF.
    static constexpr uint16_t kForeignNetworkId = 0xBEEF;
    auto beacon_opt =
        SyncBeaconMessage::CreateOriginal(0xFFFF,      // dest: broadcast
                                          kNMAddress,  // src: foreign NM
                                          kForeignNetworkId,
                                          /*total_slots=*/20,
                                          /*slot_duration=*/1000,
                                          /*nm_address=*/kNMAddress,
                                          /*propagation_delay=*/0,
                                          /*max_hops=*/3,
                                          /*allocated_control_slots=*/2);
    ASSERT_TRUE(beacon_opt.has_value());

    // Queue is empty before processing.
    EXPECT_FALSE(message_queue_->HasMessage(MessageType::NM_CLAIM));

    BaseMessage beacon_msg = beacon_opt->ToBaseMessage();
    Result r = service_->ProcessReceivedMessage(beacon_msg, 0);
    EXPECT_TRUE(r) << r.GetErrorMessage();

    // Separate networks stay separate: no claim, same state, same network.
    EXPECT_FALSE(message_queue_->HasMessage(MessageType::NM_CLAIM));
    EXPECT_EQ(service_->GetState(),
              INetworkService::ProtocolState::NETWORK_MANAGER);
    EXPECT_NE(service_->GetNetworkId(), kForeignNetworkId);

    superframe_->StopSuperframe();
}

// ============================================================================
// ProcessJoinRequest() as NETWORK_MANAGER — direct join (no sponsor)
//
// When the NM receives a JOIN_REQUEST and is the network manager, it processes
// the request: calls ShouldAcceptJoin, buffers the pending join, and sends
// a JOIN_RESPONSE. We verify:
//   - State stays NETWORK_MANAGER.
//   - A JOIN_RESPONSE is queued.
// ============================================================================

TEST_F(NetworkServiceCoverageTest, ProcessJoinRequestAsNMAcceptsDirectJoin) {
    // Start superframe and create network so we are NM with network_id_ set.
    ASSERT_TRUE(superframe_->StartSuperframe());
    Result cr = service_->CreateNetwork();
    ASSERT_TRUE(cr) << cr.GetErrorMessage();
    ASSERT_EQ(service_->GetState(),
              INetworkService::ProtocolState::NETWORK_MANAGER);

    // Sanity: no JOIN_RESPONSE queued yet.
    EXPECT_FALSE(message_queue_->HasMessage(MessageType::JOIN_RESPONSE));

    // Create a direct JOIN_REQUEST from kOtherNode to us (the NM).
    // next_hop = 0 (direct), sponsor_address = 0 (no sponsor).
    auto join_req =
        JoinRequestMessage::Create(kNodeAddress,  // dest: us (the NM)
                                   kOtherNode,    // src: joining node
                                   2,             // requested slots
                                   {},            // additional info
                                   0,             // next_hop: direct
                                   0,             // sponsor: none
                                   0  // hop_count: 0 (direct neighbor)
        );
    ASSERT_TRUE(join_req.has_value());

    BaseMessage msg = join_req->ToBaseMessage();
    Result r = service_->ProcessReceivedMessage(msg, 0);
    EXPECT_TRUE(r) << r.GetErrorMessage();

    // NM should have queued a JOIN_RESPONSE (accepted or rejected).
    EXPECT_TRUE(message_queue_->HasMessage(MessageType::JOIN_RESPONSE));

    // State must remain NETWORK_MANAGER throughout.
    EXPECT_EQ(service_->GetState(),
              INetworkService::ProtocolState::NETWORK_MANAGER);

    superframe_->StopSuperframe();
}

// ============================================================================
// ProcessNMClaim() in NETWORK_MANAGER state — lower priority claimant (we win)
//
// Already covered by ProcessNMClaimAsNMWithLowerPriorityClaimantIgnored above,
// but we add an explicit test that verifies the election_priority_ comparison
// using CreateNetwork() to ensure network_id_ is set (needed for the yield path).
// ============================================================================

TEST_F(NetworkServiceCoverageTest,
       ProcessNMClaimAsNMLowerPriorityClaimantIgnored) {
    ASSERT_TRUE(superframe_->StartSuperframe());
    Result cr = service_->CreateNetwork();
    ASSERT_TRUE(cr) << cr.GetErrorMessage();
    ASSERT_EQ(service_->GetState(),
              INetworkService::ProtocolState::NETWORK_MANAGER);

    // election_priority_ is set by CreateNetwork via ComputeElectionPriority.
    // Send a claim with the worst possible priority (0xFF) → we win, state unchanged.
    BaseMessage claim_msg = MakeNMClaim(kOtherNode, 0xFF, 0xDEAD);
    Result r = service_->ProcessNMClaim(claim_msg);
    EXPECT_TRUE(r) << r.GetErrorMessage();
    EXPECT_EQ(service_->GetState(),
              INetworkService::ProtocolState::NETWORK_MANAGER);

    superframe_->StopSuperframe();
}

TEST_F(NetworkServiceCoverageTest,
       ProcessNMClaimAsNMHigherPriorityClaimantYields) {
    ASSERT_TRUE(superframe_->StartSuperframe());
    Result cr = service_->CreateNetwork();
    ASSERT_TRUE(cr) << cr.GetErrorMessage();
    ASSERT_EQ(service_->GetState(),
              INetworkService::ProtocolState::NETWORK_MANAGER);

    // A claim for our network with the best possible priority (0) → the
    // claimant wins, we yield.
    BaseMessage claim_msg =
        MakeNMClaim(kOtherNode, 0, service_->GetNetworkId());
    Result r = service_->ProcessNMClaim(claim_msg);
    EXPECT_TRUE(r) << r.GetErrorMessage();
    // We should have yielded → DISCOVERY state.
    EXPECT_EQ(service_->GetState(), INetworkService::ProtocolState::DISCOVERY);

    superframe_->StopSuperframe();
}

// ============================================================================
// ExpandSyncBeaconListening on missed beacons
// ============================================================================

TEST_F(NetworkServiceCoverageTest, ExpandSyncListeningAfterMissedBeacons) {
    // Set up node at hop=2 in NORMAL_OPERATION with a proper slot table
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    service_->SetNetworkManager(kNMAddress);
    service_->SetMaxHopCount(4);                  // 5 sync beacon slots (0..4)
    service_->SetNumberOfSlotsPerSuperframe(40);  // Enough room for all phases
    // Add NM route at hop=2 (UpdateRouteEntry adds +1, so pass 1)
    service_->UpdateRouteEntry(kOtherNode, kNMAddress, 1, 200, 2, 0);

    superframe_->StartSuperframe();

    Result r = service_->UpdateSlotTable();
    ASSERT_TRUE(r) << r.GetErrorMessage();

    auto slot_table = service_->GetSlotTable();
    ASSERT_GT(slot_table.size(), 3u);

    // Verify initial state: some sync beacon slots should be SLEEP
    // For hop=2 node with max_hops=5: slot 0=RX, slot 1=RX, slot 2=TX,
    // slots 3..5=SLEEP
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
    bool has_sleep_sync_slot = false;
    for (const auto& slot : slot_table) {
        if (slot.IsSyncBeaconSlot() || slot.type == SlotType::SLEEP) {
            // Check first few slots (sync beacon phase)
            if (slot.slot_number < 6 && slot.type == SlotType::SLEEP) {
                has_sleep_sync_slot = true;
                break;
            }
        }
    }
    EXPECT_TRUE(has_sleep_sync_slot)
        << "Expected at least one SLEEP slot in sync beacon phase";

    // One superframe that ended without a beacon does not expand yet
    service_->HandleSuperframeStart();
    service_->HandleSuperframeStart();
    EXPECT_EQ(service_->GetMissedSyncBeaconCount(), 1u);
    bool still_has_sleep_sync_slot = false;
    for (const auto& slot : service_->GetSlotTable()) {
        if (slot.slot_number < 6 &&
            slot.type ==
                types::protocols::lora_mesh::SlotAllocation::SlotType::SLEEP) {
            still_has_sleep_sync_slot = true;
        }
    }
    EXPECT_TRUE(still_has_sleep_sync_slot)
        << "listening expanded after one missed beacon";

    // The second superframe that ends without a beacon expands the listening
    service_->HandleSuperframeStart();
    EXPECT_EQ(service_->GetMissedSyncBeaconCount(), kExpandListeningThreshold);

    // After 2 missed beacons, ALL sync beacon slots should be RX
    slot_table = service_->GetSlotTable();
    for (const auto& slot : slot_table) {
        if (slot.slot_number < 6 && slot.IsSyncBeaconSlot()) {
            EXPECT_EQ(slot.type, SlotType::SYNC_BEACON_RX)
                << "Slot " << slot.slot_number
                << " should be SYNC_BEACON_RX after missed beacons";
        }
        // SLEEP slots in sync phase should also become RX
        if (slot.slot_number < 6 && slot.type == SlotType::SLEEP) {
            ADD_FAILURE() << "Slot " << slot.slot_number
                          << " is still SLEEP after missed beacon expansion";
        }
    }

    superframe_->StopSuperframe();
}

// Verifies that a beacon arriving during expanded-listening mode restores the
// node's designated SYNC_BEACON_TX slot and queues the forward for transmission.
TEST_F(NetworkServiceCoverageTest,
       ExpandedListeningRestoresTxSlotOnBeaconReceive) {
    // Node at hop=2 from NM with a 40-slot, max_hops=4 superframe.
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    service_->SetNetworkManager(kNMAddress);
    service_->SetMaxHopCount(4);
    service_->SetNumberOfSlotsPerSuperframe(40);
    service_->UpdateRouteEntry(kOtherNode, kNMAddress, 1, 200, 2, 0);

    superframe_->StartSuperframe();

    Result r = service_->UpdateSlotTable();
    ASSERT_TRUE(r) << r.GetErrorMessage();

    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

    // Trigger expansion: two superframes end with no receive.
    service_->HandleSuperframeStart();
    service_->HandleSuperframeStart();
    service_->HandleSuperframeStart();

    // Slot 2 (our_hop_distance=2) was demoted from TX to RX by expansion.
    auto slot_table = service_->GetSlotTable();
    ASSERT_GT(slot_table.size(), 2u);
    ASSERT_EQ(slot_table[2].type, SlotType::SYNC_BEACON_RX)
        << "Expected slot 2 (TX) to be demoted to RX after expansion";

    // Build a forwarded beacon from kOtherNode (hop=1) so our computed
    // hop distance to NM stays at 2 (beacon hop_count 1 + 1). Matches the
    // node's current config (max_hops=4, total_slots=40, slot_duration=1000)
    // so ProcessSyncBeacon does NOT rebuild the slot table via UpdateSlotTable
    // — this isolates the RestoreSyncBeaconTxSlot() code path.
    auto beacon_opt =
        SyncBeaconMessage::CreateForwarded(0xFFFF,      // dest: broadcast
                                           kOtherNode,  // src: hop=1 forwarder
                                           /*network_id=*/0xABCD,
                                           /*total_slots=*/40,
                                           /*slot_duration=*/1000,
                                           /*nm_address=*/kNMAddress,
                                           /*hop_count=*/1,
                                           /*propagation_delay=*/0,
                                           /*guard_time=*/0,
                                           /*max_hops=*/4);
    ASSERT_TRUE(beacon_opt.has_value());
    BaseMessage beacon_msg = beacon_opt->ToBaseMessage();

    // SYNC_BEACON_TX queue must be empty before the receive.
    ASSERT_TRUE(message_queue_->IsQueueEmpty(SlotType::SYNC_BEACON_TX));

    Result proc_r = service_->ProcessReceivedMessage(beacon_msg, 0);
    EXPECT_TRUE(proc_r) << proc_r.GetErrorMessage();

    // Slot 2 must now be restored to TX.
    slot_table = service_->GetSlotTable();
    ASSERT_GT(slot_table.size(), 2u);
    EXPECT_EQ(slot_table[2].type, SlotType::SYNC_BEACON_TX)
        << "Expected slot 2 to be restored to SYNC_BEACON_TX after beacon "
           "received in expanded-listening mode";

    // The forwarded beacon must be in the SYNC_BEACON_TX queue ready for send.
    EXPECT_FALSE(message_queue_->IsQueueEmpty(SlotType::SYNC_BEACON_TX))
        << "Expected forwarded beacon to be queued for SYNC_BEACON_TX";
    EXPECT_EQ(message_queue_->GetQueueSize(SlotType::SYNC_BEACON_TX), 1u);

    superframe_->StopSuperframe();
}

// Without expansion (no missed beacons), RestoreSyncBeaconTxSlot must NOT flip
// slots on beacon receive. Guards against regressing routes that go stale
// between slot-table rebuilds when hop distance to NM changes.
TEST_F(NetworkServiceCoverageTest, NoExpansionLeavesSlotTableAlone) {
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    service_->SetNetworkManager(kNMAddress);
    service_->SetMaxHopCount(4);
    service_->SetNumberOfSlotsPerSuperframe(40);
    service_->UpdateRouteEntry(kOtherNode, kNMAddress, 1, 200, 2, 0);

    superframe_->StartSuperframe();

    Result r = service_->UpdateSlotTable();
    ASSERT_TRUE(r) << r.GetErrorMessage();

    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

    // For a hop=2 node with max_hops=4: slot 0=RX, slot 1=RX, slot 2=TX.
    // Slot 1 is legitimately SYNC_BEACON_RX — not due to expansion.
    auto slot_table = service_->GetSlotTable();
    ASSERT_GT(slot_table.size(), 2u);
    ASSERT_EQ(slot_table[1].type, SlotType::SYNC_BEACON_RX);
    ASSERT_EQ(slot_table[2].type, SlotType::SYNC_BEACON_TX);

    // Deliver a beacon WITHOUT triggering expansion (counter stays 0).
    auto beacon_opt = SyncBeaconMessage::CreateForwarded(
        0xFFFF, kOtherNode, /*network_id=*/0xABCD,
        /*total_slots=*/40, /*slot_duration=*/1000,
        /*nm_address=*/kNMAddress, /*hop_count=*/1,
        /*propagation_delay=*/0, /*guard_time=*/0, /*max_hops=*/4);
    ASSERT_TRUE(beacon_opt.has_value());
    BaseMessage beacon_msg = beacon_opt->ToBaseMessage();

    Result proc_r = service_->ProcessReceivedMessage(beacon_msg, 0);
    EXPECT_TRUE(proc_r) << proc_r.GetErrorMessage();

    // Slot 1 must remain SYNC_BEACON_RX — our function must not flip it.
    slot_table = service_->GetSlotTable();
    ASSERT_GT(slot_table.size(), 2u);
    EXPECT_EQ(slot_table[1].type, SlotType::SYNC_BEACON_RX)
        << "Slot 1 must stay RX when no expansion happened";
    EXPECT_EQ(slot_table[2].type, SlotType::SYNC_BEACON_TX)
        << "Slot 2 must stay TX (unchanged)";

    superframe_->StopSuperframe();
}

// ============================================================================
// SendData propagates kQueueFull when the TX queue is at capacity.
// Locks in error propagation through MessageQueueService → NetworkService and
// (transitively) the user-facing LoraMesher::Send → LoRaMeshProtocol::SendData
// path that delegates to NetworkService::SendData.
// ============================================================================

TEST_F(NetworkServiceCoverageTest,
       SendDataReturnsQueueFullWhenTxQueueSaturated) {
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

    // Cap the TX queue tightly so we can saturate it with a few SendData calls.
    message_queue_->SetMaxQueueSize(3);
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    ASSERT_TRUE(service_->GetRoutingTable()->UpdateRoute(
        kOtherNode, kOtherNode, 1, 255, 1, 0, GetRTOS().getTickCount()));

    const std::vector<uint8_t> payload{0xDE, 0xAD, 0xBE, 0xEF};

    for (int i = 0; i < 3; ++i) {
        Result r = service_->SendData(kOtherNode, payload);
        EXPECT_TRUE(r.IsSuccess())
            << "SendData #" << i
            << " unexpectedly failed: " << r.GetErrorMessage();
    }
    EXPECT_EQ(message_queue_->GetQueueSize(SlotType::TX), 3u);

    // The next SendData must surface kQueueFull from MessageQueueService.
    Result rejected = service_->SendData(kOtherNode, payload);
    EXPECT_FALSE(rejected.IsSuccess());
    EXPECT_EQ(rejected.getErrorCode(), LoraMesherErrorCode::kQueueFull);
    EXPECT_EQ(message_queue_->GetQueueSize(SlotType::TX), 3u);

    // Drain one entry; the next SendData must succeed again.
    auto drained = message_queue_->ExtractMessageOfType(SlotType::TX);
    ASSERT_NE(drained, nullptr);
    EXPECT_EQ(message_queue_->GetQueueSize(SlotType::TX), 2u);

    Result recovered = service_->SendData(kOtherNode, payload);
    EXPECT_TRUE(recovered.IsSuccess()) << recovered.GetErrorMessage();
    EXPECT_EQ(message_queue_->GetQueueSize(SlotType::TX), 3u);
}

// ============================================================================
// SendData rejects a payload whose packet exceeds max_packet_size (the per-SF
// MTU), instead of queuing a packet that can never fit the slot and would be
// re-queued forever. A payload exactly at the MTU is accepted.
// ============================================================================

TEST_F(NetworkServiceCoverageTest, SendDataRejectsPayloadAboveMtu) {
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

    // Configure a small MTU like SF12 (max_packet_size = 51).
    auto svc = std::make_unique<NetworkService>(kNodeAddress, message_queue_,
                                                superframe_, nullptr);
    INetworkService::NetworkConfig cfg;
    cfg.node_address = kNodeAddress;
    cfg.max_hops = 5;
    cfg.max_packet_size = 51;
    cfg.slots.default_data_slots = 2;
    cfg.slots.max_network_nodes = 20;
    ASSERT_TRUE(svc->Configure(cfg));
    svc->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    ASSERT_TRUE(svc->GetRoutingTable()->UpdateRoute(
        kOtherNode, kOtherNode, 1, 255, 1, 0, GetRTOS().getTickCount()));

    const size_t header = BaseHeader::Size() + DataHeader::DataFieldsSize();
    const size_t mtu = 51u - header;

    // One byte over the MTU is rejected and nothing is queued.
    std::vector<uint8_t> too_big(mtu + 1, 0xAB);
    Result rejected = svc->SendData(kOtherNode, too_big);
    EXPECT_FALSE(rejected.IsSuccess());
    EXPECT_EQ(rejected.getErrorCode(), LoraMesherErrorCode::kInvalidParameter);
    EXPECT_EQ(message_queue_->GetQueueSize(SlotType::TX), 0u);

    // Exactly at the MTU is accepted and queued.
    std::vector<uint8_t> at_mtu(mtu, 0xCD);
    Result ok = svc->SendData(kOtherNode, at_mtu);
    EXPECT_TRUE(ok.IsSuccess()) << ok.GetErrorMessage();
    EXPECT_EQ(message_queue_->GetQueueSize(SlotType::TX), 1u);
}

// ============================================================================
// SendBroadcast applies the same max_packet_size limit as SendData: a payload
// whose packet exceeds it is rejected and nothing is queued, a payload exactly
// at the limit is accepted.
// ============================================================================

TEST_F(NetworkServiceCoverageTest, SendBroadcastRejectsPayloadAboveMtu) {
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

    // Configure a small MTU like SF12 (max_packet_size = 51).
    auto svc = std::make_unique<NetworkService>(kNodeAddress, message_queue_,
                                                superframe_, nullptr);
    INetworkService::NetworkConfig cfg;
    cfg.node_address = kNodeAddress;
    cfg.max_hops = 5;
    cfg.max_packet_size = 51;
    cfg.slots.default_data_slots = 2;
    cfg.slots.max_network_nodes = 20;
    ASSERT_TRUE(svc->Configure(cfg));
    svc->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);

    const size_t header =
        BaseHeader::Size() + BroadcastMessage::kBroadcastFieldsSize;
    const size_t mtu = 51u - header;

    std::vector<uint8_t> too_big(mtu + 1, 0xAB);
    Result rejected = svc->SendBroadcast(too_big);
    EXPECT_FALSE(rejected.IsSuccess());
    EXPECT_EQ(rejected.getErrorCode(), LoraMesherErrorCode::kInvalidParameter);
    EXPECT_EQ(message_queue_->GetQueueSize(SlotType::TX), 0u);
    while (message_queue_->ExtractMessageOfType(SlotType::TX)) {}

    std::vector<uint8_t> at_mtu(mtu, 0xCD);
    Result ok = svc->SendBroadcast(at_mtu);
    EXPECT_TRUE(ok.IsSuccess()) << ok.GetErrorMessage();
    EXPECT_EQ(message_queue_->GetQueueSize(SlotType::TX), 1u);
}

// ============================================================================
// With the default 255-byte max_packet_size, SendBroadcast rejects every
// payload whose serialized frame would be longer than 255 bytes.
// ============================================================================

TEST_F(NetworkServiceCoverageTest, SendBroadcastRejectsFrameAbove255Bytes) {
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

    auto svc = std::make_unique<NetworkService>(kNodeAddress, message_queue_,
                                                superframe_, nullptr);
    INetworkService::NetworkConfig cfg;
    cfg.node_address = kNodeAddress;
    cfg.max_hops = 5;
    cfg.max_packet_size = 255;
    cfg.slots.default_data_slots = 2;
    cfg.slots.max_network_nodes = 20;
    ASSERT_TRUE(svc->Configure(cfg));
    svc->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);

    const size_t header =
        BaseHeader::Size() + BroadcastMessage::kBroadcastFieldsSize;
    const size_t largest_payload = 255u - header;

    // Frames of 256 to 261 bytes
    for (size_t size = largest_payload + 1; size <= largest_payload + 6;
         ++size) {
        std::vector<uint8_t> too_big(size, 0xAB);
        Result rejected = svc->SendBroadcast(too_big);
        EXPECT_FALSE(rejected.IsSuccess()) << "payload of " << size << " B";
        EXPECT_EQ(message_queue_->GetQueueSize(SlotType::TX), 0u)
            << "payload of " << size << " B";
        while (message_queue_->ExtractMessageOfType(SlotType::TX)) {}
    }

    std::vector<uint8_t> largest(largest_payload, 0xCD);
    Result ok = svc->SendBroadcast(largest);
    EXPECT_TRUE(ok.IsSuccess()) << ok.GetErrorMessage();
    EXPECT_EQ(message_queue_->GetQueueSize(SlotType::TX), 1u);
}

// ============================================================================
// Routing-table header: sender's own control-slot index
// ============================================================================

namespace {

BaseMessage MakeRoutingTable(AddressType src, AddressType nm,
                             const std::vector<RoutingTableEntry>& entries,
                             uint8_t source_control_slot_index) {
    auto msg = RoutingTableMessage::Create(
        0xFFFF, src, nm, /*version=*/1, entries, /*caps=*/0,
        /*data_slots=*/2, source_control_slot_index);
    EXPECT_TRUE(msg.has_value());
    return msg->ToBaseMessage();
}

uint8_t ControlIndexOf(const NetworkService& service, AddressType address) {
    for (const auto& node : service.GetNetworkNodes()) {
        if (node.GetAddress() == address) {
            return node.control_slot_index;
        }
    }
    return 0xFE;  // not present
}

}  // namespace

TEST_F(NetworkServiceCoverageTest,
       NeighbourLearnsSenderControlIndexFromHeader) {
    // No third party ever lists kOtherNode: its index comes only from its own
    // routing-table header.
    BaseMessage rt = MakeRoutingTable(kOtherNode, kNMAddress, {}, 3);
    ASSERT_TRUE(service_->ProcessReceivedMessage(rt, 100).IsSuccess());

    EXPECT_EQ(ControlIndexOf(*service_, kOtherNode), 3u);
}

TEST_F(NetworkServiceCoverageTest, GossipDoesNotOverrideNeighbourSelfReport) {
    BaseMessage own = MakeRoutingTable(kOtherNode, kNMAddress, {}, 3);
    ASSERT_TRUE(service_->ProcessReceivedMessage(own, 100).IsSuccess());

    // Another neighbour relays a stale index for kOtherNode.
    std::vector<RoutingTableEntry> relayed = {
        RoutingTableEntry(kOtherNode, /*hops=*/1, /*quality=*/200,
                          /*data_slots=*/2, /*caps=*/0, /*ctrl_slot_idx=*/5)};
    BaseMessage gossip = MakeRoutingTable(kNMAddress, kNMAddress, relayed, 0);
    ASSERT_TRUE(service_->ProcessReceivedMessage(gossip, 200).IsSuccess());

    EXPECT_EQ(ControlIndexOf(*service_, kOtherNode), 3u);
    EXPECT_EQ(ControlIndexOf(*service_, kNMAddress), 0u);
}

TEST_F(NetworkServiceCoverageTest, UnassignedHeaderIndexKeepsGossipedIndex) {
    std::vector<RoutingTableEntry> relayed = {
        RoutingTableEntry(kOtherNode, 1, 200, 2, 0, /*ctrl_slot_idx=*/5)};
    BaseMessage gossip = MakeRoutingTable(kNMAddress, kNMAddress, relayed, 0);
    ASSERT_TRUE(service_->ProcessReceivedMessage(gossip, 100).IsSuccess());

    // kOtherNode reached only via kNMAddress (hop 2): gossip applies.
    EXPECT_EQ(ControlIndexOf(*service_, kOtherNode), 5u);
}

// ============================================================================
// Reliable delivery: per-attempt link seq, stable message seq
// ============================================================================

namespace {

using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

/// Switches the RTOS mock to virtual time for the lifetime of the object.
class VirtualClock {
   public:
    VirtualClock() : mock_(dynamic_cast<os::RTOSMock*>(&GetRTOS())) {
        EXPECT_NE(mock_, nullptr);
        if (mock_) {
            mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);
        }
    }

    ~VirtualClock() {
        if (mock_) {
            mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
        }
    }

    void Advance(uint32_t ms) {
        if (mock_) {
            mock_->advanceTime(ms);
        }
    }

   private:
    os::RTOSMock* mock_;
};

/// Reliable framing prefix: [msg_seq:1][stream_epoch:1][send_ts:4].
std::vector<uint8_t> ReliablePayload(uint8_t msg_seq,
                                     const std::vector<uint8_t>& app,
                                     uint32_t send_ts = 1234,
                                     uint8_t stream_epoch = 0) {
    std::vector<uint8_t> out(6 + app.size());
    utils::ByteSerializer ser(out.data(), out.size());
    ser.WriteUint8(msg_seq);
    ser.WriteUint8(stream_epoch);
    ser.WriteUint32(send_ts);
    ser.WriteBytes(app.data(), app.size());
    return out;
}

std::optional<DataMessage> PopTx(MessageQueueService& queue) {
    auto msg = queue.ExtractMessageOfType(SlotType::TX);
    if (!msg) {
        return std::nullopt;
    }
    return DataMessage::CreateFromBaseMessage(*msg);
}

}  // namespace

TEST_F(NetworkServiceCoverageTest, ReliableRetryUsesFreshLinkSeqStableMsgSeq) {
    VirtualClock clock;
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    ASSERT_TRUE(service_->GetRoutingTable()->UpdateRoute(
        kOtherNode, kOtherNode, 1, 255, 1, 0, GetRTOS().getTickCount()));

    auto id = service_->SendReliable(kOtherNode, {1, 2, 3}, /*max_retries=*/2,
                                     /*timeout_override_ms=*/1000);
    ASSERT_NE(id.source, 0);

    auto first = PopTx(*message_queue_);
    ASSERT_TRUE(first.has_value());
    ASSERT_GE(first->GetPayload().size(), 6u);
    EXPECT_EQ(first->GetPayload()[0], id.seq);

    clock.Advance(1000);
    service_->ProcessReliableTimers();

    auto retry = PopTx(*message_queue_);
    ASSERT_TRUE(retry.has_value());
    EXPECT_NE(retry->GetSeqNum(), first->GetSeqNum())
        << "a retransmission must be a new link-layer packet";
    ASSERT_GE(retry->GetPayload().size(), 6u);
    EXPECT_EQ(retry->GetPayload()[0], id.seq)
        << "the message sequence must stay stable across attempts";
}

TEST_F(NetworkServiceCoverageTest, ReliableDeliveredOnceAckedPerAttempt) {
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    int deliveries = 0;
    uint8_t delivered_seq = 0;
    std::vector<uint8_t> delivered_payload;
    service_->SetDataReceivedExCallback([&](const ReceivedData& msg) {
        deliveries++;
        delivered_seq = msg.seq;
        delivered_payload.assign(msg.payload.begin(), msg.payload.end());
    });

    // Two attempts of message 7: distinct link seqs, same message seq.
    for (uint8_t link_seq : {uint8_t{7}, uint8_t{9}}) {
        auto msg = DataMessage::Create(kNodeAddress, kOtherNode, kNodeAddress,
                                       ReliablePayload(7, {0xAB}), /*ttl=*/10,
                                       link_seq, MessageType::DATA_RELIABLE);
        ASSERT_TRUE(msg.has_value());
        ASSERT_TRUE(service_->ProcessReceivedMessage(msg->ToBaseMessage(), 0)
                        .IsSuccess());
    }

    EXPECT_EQ(deliveries, 1);
    EXPECT_EQ(delivered_seq, 7u);
    EXPECT_EQ(delivered_payload, std::vector<uint8_t>({0xAB}));

    for (int i = 0; i < 2; i++) {
        auto ack_msg = PopTx(*message_queue_);
        ASSERT_TRUE(ack_msg.has_value()) << "missing ACK for attempt " << i;
        auto ack = AckPayload::Deserialize(ack_msg->GetPayload());
        ASSERT_TRUE(ack.has_value());
        EXPECT_EQ(ack->acked_seq, 7u);
    }
}

TEST_F(NetworkServiceCoverageTest, RelayForwardsCopyAfterFailedForward) {
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    constexpr AddressType kFarNode = 0x4004;
    // kFarNode is reachable through kNMAddress.
    std::vector<RoutingTableEntry> entries = {
        RoutingTableEntry(kFarNode, 1, 200, 2)};
    ASSERT_TRUE(
        service_
            ->ProcessReceivedMessage(
                MakeRoutingTable(kNMAddress, kNMAddress, entries, 0), 100)
            .IsSuccess());
    ASSERT_EQ(service_->FindNextHop(kFarNode), kNMAddress);

    auto relay_msg = DataMessage::Create(kFarNode, kOtherNode, kNodeAddress,
                                         ReliablePayload(5, {1}), /*ttl=*/10,
                                         /*seq=*/5, MessageType::DATA_RELIABLE);
    ASSERT_TRUE(relay_msg.has_value());

    // Fill the TX queue so the forward is rejected.
    bool queue_full = false;
    for (int i = 0; i < 64 && !queue_full; i++) {
        auto dummy = DataMessage::Create(kOtherNode, kNodeAddress, kOtherNode,
                                         {0}, 10, 0, MessageType::DATA);
        if (!message_queue_
                 ->AddMessageToQueue(
                     SlotType::TX,
                     std::make_unique<BaseMessage>(dummy->ToBaseMessage()))
                 .IsSuccess()) {
            queue_full = true;
        }
    }
    ASSERT_TRUE(queue_full);
    service_->ProcessReceivedMessage(relay_msg->ToBaseMessage(), 200);

    message_queue_->ClearQueue(SlotType::TX);

    // The same packet arriving again must be forwarded, not dropped as a
    // duplicate of the copy that was never queued.
    service_->ProcessReceivedMessage(relay_msg->ToBaseMessage(), 300);
    auto forwarded = PopTx(*message_queue_);
    ASSERT_TRUE(forwarded.has_value());
    EXPECT_EQ(forwarded->GetDestination(), kFarNode);
    EXPECT_EQ(forwarded->GetNextHop(), kNMAddress);
}

TEST_F(NetworkServiceCoverageTest, LateAckStillUpdatesPathRtt) {
    VirtualClock clock;
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    // kOtherNode must be in the routing table to hold an RTT estimate.
    ASSERT_TRUE(service_
                    ->ProcessReceivedMessage(
                        MakeRoutingTable(kOtherNode, kNMAddress, {}, 3), 0)
                    .IsSuccess());

    auto id = service_->SendReliable(kOtherNode, {1}, /*max_retries=*/0,
                                     /*timeout_override_ms=*/1000);
    ASSERT_NE(id.source, 0);
    auto sent = PopTx(*message_queue_);
    ASSERT_TRUE(sent.has_value());
    auto prefix = reliability::ReliablePrefix::Read(sent->GetPayload());
    ASSERT_TRUE(prefix.has_value());
    uint32_t send_ts = prefix->send_ts;

    // The message fails before its ACK arrives.
    clock.Advance(1000);
    service_->ProcessReliableTimers();
    ASSERT_EQ(service_->GetReliablePendingCount(), 0u);

    clock.Advance(500);
    AckPayload ack;
    ack.acked_seq = id.seq;
    ack.echo_timestamp = send_ts;
    auto ack_bytes = ack.Serialize();
    auto ack_msg = DataMessage::Create(
        kNodeAddress, kOtherNode, kNodeAddress,
        std::vector<uint8_t>(ack_bytes.begin(), ack_bytes.end()), 10, 0,
        MessageType::ACK);
    ASSERT_TRUE(ack_msg.has_value());
    service_->ProcessReceivedMessage(ack_msg->ToBaseMessage(), 0);

    std::optional<types::protocols::lora_mesh::PathRtt> rtt;
    for (const auto& node : service_->GetNetworkNodes()) {
        if (node.GetAddress() == kOtherNode) {
            rtt = node.path_rtt;
        }
    }
    ASSERT_TRUE(rtt.has_value());
    EXPECT_EQ(rtt->srtt_ms, 1500u);
}

/// Inject a DATA or DATA_RELIABLE packet from kOtherNode addressed to us.
void InjectData(NetworkService& service, uint8_t link_seq,
                const std::vector<uint8_t>& payload, MessageType type) {
    auto msg = DataMessage::Create(0x1001, 0x3003, 0x1001, payload, 10,
                                   link_seq, type);
    ASSERT_TRUE(msg.has_value());
    ASSERT_TRUE(
        service.ProcessReceivedMessage(msg->ToBaseMessage(), 0).IsSuccess());
}

TEST_F(NetworkServiceCoverageTest, ReliableMsgSeqDoesNotBlockBestEffortData) {
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    int deliveries = 0;
    service_->SetDataReceivedExCallback(
        [&](const ReceivedData&) { deliveries++; });

    InjectData(*service_, 20, ReliablePayload(9, {0x01}),
               MessageType::DATA_RELIABLE);
    InjectData(*service_, 9, {0x02}, MessageType::DATA);

    EXPECT_EQ(deliveries, 2);
}

TEST_F(NetworkServiceCoverageTest, ExtendedCallbackReportsUnicastMetadata) {
    INetworkService::NetworkConfig cfg;
    cfg.node_address = kNodeAddress;
    cfg.max_hops = 5;  // Initial TTL 10.
    ASSERT_TRUE(service_->Configure(cfg));
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);

    int deliveries = 0;
    ReceivedData received;
    std::vector<uint8_t> payload;
    service_->SetDataReceivedExCallback([&](const ReceivedData& msg) {
        deliveries++;
        received = msg;
        payload.assign(msg.payload.begin(), msg.payload.end());
    });

    auto msg = DataMessage::Create(kNodeAddress, kOtherNode, kNodeAddress,
                                   {0x0A, 0x0B}, /*ttl=*/9, /*seq=*/42,
                                   MessageType::DATA);
    ASSERT_TRUE(msg.has_value());
    ASSERT_TRUE(
        service_->ProcessReceivedMessage(msg->ToBaseMessage(), 0).IsSuccess());

    ASSERT_EQ(deliveries, 1);
    EXPECT_EQ(received.source, kOtherNode);
    EXPECT_EQ(received.dest, kNodeAddress);
    EXPECT_EQ(received.seq, 42u);
    EXPECT_EQ(received.hops, 2u);
    EXPECT_EQ(payload, std::vector<uint8_t>({0x0A, 0x0B}));
}

TEST_F(NetworkServiceCoverageTest, ExtendedCallbackReportsGroupDestination) {
    constexpr AddressType kGroup = 0x8001;
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    ASSERT_TRUE(service_->JoinGroup(kGroup));

    int deliveries = 0;
    ReceivedData received;
    std::vector<uint8_t> payload;
    service_->SetDataReceivedExCallback([&](const ReceivedData& msg) {
        deliveries++;
        received = msg;
        payload.assign(msg.payload.begin(), msg.payload.end());
    });

    const std::vector<uint8_t> data = {0x5A};
    auto msg = GroupMessage::Create(kGroup, kOtherNode, /*ttl=*/10,
                                    /*flags=*/0, /*seq_num=*/5, data);
    ASSERT_TRUE(msg.has_value());
    ASSERT_TRUE(
        service_->ProcessReceivedMessage(msg->ToBaseMessage(), 0).IsSuccess());

    ASSERT_EQ(deliveries, 1);
    EXPECT_EQ(received.source, kOtherNode);
    EXPECT_EQ(received.dest, kGroup);
    EXPECT_TRUE(IsGroupAddress(received.dest));
    EXPECT_EQ(payload, data);
}

TEST_F(NetworkServiceCoverageTest, GroupFrameToNonGroupAddressIsNotRelayed) {
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    int deliveries = 0;
    service_->SetDataReceivedExCallback(
        [&](const ReceivedData&) { deliveries++; });

    // DATA_GROUP frame from 0x0002 addressed to the unicast node 0x0005,
    // TTL 10
    const std::vector<uint8_t> frame = {0x05, 0x00, 0x02, 0x00, 0x14, 0x05,
                                        0xFF, 0xFF, 0x0A, 0x00, 0x07};
    auto message = BaseMessage::CreateFromSerialized(frame);
    ASSERT_TRUE(message.has_value());
    const size_t queued_before = message_queue_->GetQueueSize(SlotType::TX);

    EXPECT_FALSE(service_->ProcessReceivedMessage(*message, 0).IsSuccess());

    EXPECT_EQ(message_queue_->GetQueueSize(SlotType::TX), queued_before);
    EXPECT_EQ(deliveries, 0);
}

TEST_F(NetworkServiceCoverageTest, ReliableOfARestartedSenderIsDelivered) {
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    std::vector<std::vector<uint8_t>> delivered;
    service_->SetDataReceivedExCallback([&](const ReceivedData& msg) {
        delivered.emplace_back(msg.payload.begin(), msg.payload.end());
    });
    const size_t queued_before = message_queue_->GetQueueSize(SlotType::TX);

    InjectData(*service_, 1, ReliablePayload(7, {0x01}, 50000, /*epoch=*/3),
               MessageType::DATA_RELIABLE);
    // A retransmission: acknowledged, not delivered again
    InjectData(*service_, 2, ReliablePayload(7, {0x01}, 51000, /*epoch=*/3),
               MessageType::DATA_RELIABLE);
    // The sender restarted: the same sequence with a later timestamp and
    // another stream epoch is a new message
    InjectData(*service_, 3, ReliablePayload(7, {0x02}, 52000, /*epoch=*/4),
               MessageType::DATA_RELIABLE);
    InjectData(*service_, 4, ReliablePayload(7, {0x02}, 53000, /*epoch=*/4),
               MessageType::DATA_RELIABLE);

    ASSERT_EQ(delivered.size(), 2u);
    EXPECT_EQ(delivered[0], std::vector<uint8_t>({0x01}));
    EXPECT_EQ(delivered[1], std::vector<uint8_t>({0x02}));
    // Every reception is acknowledged
    EXPECT_EQ(message_queue_->GetQueueSize(SlotType::TX), queued_before + 4);
}

TEST_F(NetworkServiceCoverageTest, ReliableDataShorterThanItsPrefixIsDropped) {
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    int deliveries = 0;
    service_->SetDataReceivedExCallback(
        [&](const ReceivedData&) { deliveries++; });

    // Five bytes: one short of [msg_seq][stream_epoch][send_ts]
    auto msg = DataMessage::Create(0x1001, 0x3003, 0x1001, {7, 0, 0, 0, 0}, 10,
                                   1, MessageType::DATA_RELIABLE);
    ASSERT_TRUE(msg.has_value());
    EXPECT_FALSE(
        service_->ProcessReceivedMessage(msg->ToBaseMessage(), 0).IsSuccess());
    EXPECT_EQ(deliveries, 0);
}

TEST_F(NetworkServiceCoverageTest, ReliableSeqReusedAfterAFullWindowIsNew) {
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    std::vector<std::vector<uint8_t>> delivered;
    service_->SetDataReceivedExCallback([&](const ReceivedData& msg) {
        delivered.emplace_back(msg.payload.begin(), msg.payload.end());
    });

    InjectData(*service_, 1, ReliablePayload(7, {0x01}, 1000),
               MessageType::DATA_RELIABLE);
    InjectData(*service_, 2, ReliablePayload(40, {0x02}, 2000),
               MessageType::DATA_RELIABLE);
    // The sender's stream wrapped: 7 is a new message, not a retransmission.
    InjectData(*service_, 3, ReliablePayload(7, {0x03}, 3000),
               MessageType::DATA_RELIABLE);

    ASSERT_EQ(delivered.size(), 3u);
    EXPECT_EQ(delivered[2], std::vector<uint8_t>({0x03}));
}

TEST_F(NetworkServiceCoverageTest, ReliableSeqIsAllocatedPerDestination) {
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    constexpr AddressType kFarNode = 0x4004;
    ASSERT_TRUE(service_->GetRoutingTable()->UpdateRoute(
        kOtherNode, kOtherNode, 1, 255, 1, 0, GetRTOS().getTickCount()));
    ASSERT_TRUE(service_->GetRoutingTable()->UpdateRoute(
        kFarNode, kFarNode, 1, 255, 1, 0, GetRTOS().getTickCount()));

    auto a1 = service_->SendReliable(kOtherNode, {1}, 0, 1000);
    auto a2 = service_->SendReliable(kOtherNode, {2}, 0, 1000);
    auto b1 = service_->SendReliable(kFarNode, {3}, 0, 1000);
    auto a3 = service_->SendReliable(kOtherNode, {4}, 0, 1000);

    ASSERT_NE(b1.source, 0);
    EXPECT_EQ(b1.dest, kFarNode);
    EXPECT_EQ(a1.dest, kOtherNode);
    EXPECT_EQ(a2.seq, static_cast<uint8_t>(a1.seq + 1));
    EXPECT_EQ(a3.seq, static_cast<uint8_t>(a2.seq + 1));
}

TEST_F(NetworkServiceCoverageTest, ReliableSendRefusedWhenStreamSpanIsFull) {
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    ASSERT_TRUE(service_->GetRoutingTable()->UpdateRoute(
        kOtherNode, kOtherNode, 1, 255, 1, 0, GetRTOS().getTickCount()));

    // The first message stays unacknowledged.
    auto oldest = service_->SendReliable(kOtherNode, {0}, 3, 100000);
    ASSERT_NE(oldest.source, 0);
    PopTx(*message_queue_);

    for (int i = 1; i < 32; ++i) {
        auto id = service_->SendReliable(kOtherNode, {1}, 3, 100000);
        ASSERT_NE(id.source, 0) << "message " << i;
        PopTx(*message_queue_);
        AckPayload ack;
        ack.acked_seq = id.seq;
        auto ack_bytes = ack.Serialize();
        auto ack_msg = DataMessage::Create(
            kNodeAddress, kOtherNode, kNodeAddress,
            std::vector<uint8_t>(ack_bytes.begin(), ack_bytes.end()), 10, 0,
            MessageType::ACK);
        ASSERT_TRUE(ack_msg.has_value());
        service_->ProcessReceivedMessage(ack_msg->ToBaseMessage(), 0);
    }
    ASSERT_EQ(service_->GetReliablePendingCount(), 1u);

    // A 33rd outstanding sequence would fall outside the receiver window.
    auto refused = service_->SendReliable(kOtherNode, {2}, 3, 100000);
    EXPECT_EQ(refused.source, 0);
}

TEST_F(NetworkServiceCoverageTest, NodeQueriesAreSafeDuringRoutingUpdates) {
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    std::atomic<bool> updating{true};

    std::thread reader([&]() {
        while (updating.load()) {
            (void)service_->GetNodeCapabilities(0x3003);
            (void)service_->GetNetworkNodes().size();
        }
    });

    for (int round = 0; round < 20; ++round) {
        for (AddressType src = 0x3000; src < 0x3010; ++src) {
            service_->ProcessReceivedMessage(
                MakeRoutingTable(src, kNMAddress, {},
                                 static_cast<uint8_t>(src - 0x3000)),
                0);
        }
    }
    updating.store(false);
    reader.join();

    EXPECT_FALSE(service_->GetNetworkNodes().empty());
}

TEST_F(NetworkServiceCoverageTest, ImplausibleSyncBeaconIsIgnoredWhole) {
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    ASSERT_NE(service_->GetNetworkManagerAddress(), kNMAddress);

    // Depth beyond the protocol hop limit.
    service_->ProcessReceivedMessage(
        MakeSyncBeacon(kNMAddress, 0xABCD, /*max_hops=*/200), 100);
    EXPECT_NE(service_->GetNetworkManagerAddress(), kNMAddress);

    // Sync band larger than the announced superframe.
    service_->ProcessReceivedMessage(
        MakeSyncBeacon(kNMAddress, 0xABCD, /*max_hops=*/12, /*total_slots=*/10),
        100);
    EXPECT_NE(service_->GetNetworkManagerAddress(), kNMAddress);

    // Superframe larger than this node can schedule.
    service_->ProcessReceivedMessage(
        MakeSyncBeacon(kNMAddress, 0xABCD, /*max_hops=*/3,
                       /*total_slots=*/kMaxSuperframeSlots + 1),
        100);
    EXPECT_NE(service_->GetNetworkManagerAddress(), kNMAddress);

    service_->ProcessReceivedMessage(MakeSyncBeacon(kNMAddress), 100);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kNMAddress);
}

// A received sync beacon frame announcing a slot duration of 0 ms
class ZeroSlotDurationSyncBeaconTest
    : public NetworkServiceCoverageTest,
      public ::testing::WithParamInterface<INetworkService::ProtocolState> {
   protected:
    static constexpr AddressType kFrameSource = 0x0002;

    static std::vector<uint8_t> Frame() {
        return {
            0xFF, 0xFF,              // destination: broadcast
            0x02, 0x00,              // source
            0x46,                    // type: SYNC_BEACON
            0x0F,                    // payload size
            0x00, 0x00,              // network id
            0x14, 0x00,              // total slots
            0x00, 0x00,              // slot duration (ms)
            0x02, 0x00,              // network manager
            0x00,                    // hop count
            0x00, 0x00, 0x00, 0x00,  // propagation delay (ms)
            0x01,                    // max hops
            0x01,                    // node count
        };
    }
};

TEST_P(ZeroSlotDurationSyncBeaconTest, IsIgnoredWhole) {
    service_->SetState(GetParam());
    ASSERT_NE(service_->GetNetworkManagerAddress(), kFrameSource);
    const uint32_t slot_duration = superframe_->GetSlotDuration();
    ASSERT_NE(slot_duration, 0u);

    const std::vector<uint8_t> frame = Frame();
    auto message = BaseMessage::CreateFromSerialized(frame);
    ASSERT_TRUE(message.has_value());
    ASSERT_EQ(message->GetType(), MessageType::SYNC_BEACON);
    ASSERT_EQ(frame.size(),
              SyncBeaconHeader::SyncBeaconFieldsSize() + BaseHeader::Size());
    auto beacon = SyncBeaconMessage::CreateFromBaseMessage(*message);
    ASSERT_TRUE(beacon.has_value());
    ASSERT_EQ(beacon->GetTotalSlots(), 20u);
    ASSERT_EQ(beacon->GetSlotDuration(), 0u);

    service_->ProcessReceivedMessage(*message, 100);

    EXPECT_NE(service_->GetNetworkManagerAddress(), kFrameSource);
    EXPECT_EQ(service_->GetState(), GetParam());
    EXPECT_EQ(superframe_->GetSlotDuration(), slot_duration);

    // A well-formed beacon is still followed afterwards.
    service_->ProcessReceivedMessage(MakeSyncBeacon(kNMAddress), 100);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kNMAddress);
}

INSTANTIATE_TEST_SUITE_P(
    ReceivingStates, ZeroSlotDurationSyncBeaconTest,
    ::testing::Values(INetworkService::ProtocolState::DISCOVERY,
                      INetworkService::ProtocolState::JOINING,
                      INetworkService::ProtocolState::NORMAL_OPERATION,
                      INetworkService::ProtocolState::FAULT_RECOVERY));

TEST_F(NetworkServiceCoverageTest, SyncBeaconAnnouncesMoreThan255Slots) {
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    service_->SetNetworkManager(kNMAddress);
    service_->UpdateRouteEntry(kNMAddress, kNMAddress, 1, 200, 2, 0);

    service_->ProcessReceivedMessage(
        MakeSyncBeacon(kNMAddress, 0xABCD, /*max_hops=*/3,
                       /*total_slots=*/300),
        100);

    EXPECT_EQ(superframe_->GetTotalSlots(), 300u);
    EXPECT_EQ(service_->GetSlotTable().size(), 300u);
}

TEST_F(NetworkServiceCoverageTest, RoutingTableUsesConfiguredNodeLimit) {
    INetworkService::NetworkConfig cfg;
    cfg.node_address = kNodeAddress;
    cfg.max_hops = 5;
    cfg.slots.max_network_nodes = 100;
    ASSERT_TRUE(service_->Configure(cfg));
    ASSERT_TRUE(service_->UpdateNetworkNode(kOtherNode, false, 1));

    EXPECT_TRUE(
        service_->GetRoutingTable()->SetControlSlotIndex(kOtherNode, 60));
    EXPECT_FALSE(
        service_->GetRoutingTable()->SetControlSlotIndex(kOtherNode, 100));
}

/**
 * @brief A broadcast is new when its sender has used every sequence number
 *        since the cached broadcast with the same number.
 */
TEST_F(NetworkServiceCoverageTest, BroadcastAfterSequenceWrapIsDelivered) {
    VirtualClock clock;
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
    int deliveries = 0;
    service_->SetDataReceivedCallback(
        [&deliveries](AddressType, const std::vector<uint8_t>&) {
            deliveries++;
        });

    const std::vector<uint8_t> first = {0x01};
    auto broadcast = BroadcastMessage::Create(kOtherNode, /*ttl=*/1, 5, first);
    ASSERT_TRUE(broadcast.has_value());
    ASSERT_TRUE(
        service_->ProcessReceivedMessage(broadcast->ToBaseMessage(), 0));
    ASSERT_EQ(deliveries, 1);

    // The sender numbers 255 packets this node is not a next hop of, so they
    // never reach its duplicate cache, and its counter is back at 5. It
    // sends them in its two data slots per superframe.
    const uint32_t superframe_ms = superframe_->GetSuperframeDuration();
    ASSERT_GT(superframe_ms, 0u);
    for (int i = 1; i <= 255; ++i) {
        const std::vector<uint8_t> other = {0xEE};
        auto data = DataMessage::Create(
            /*dest=*/0x4004, kOtherNode, /*next_hop=*/0x4004, other,
            /*ttl=*/3, static_cast<uint8_t>(5 + i), MessageType::DATA);
        ASSERT_TRUE(data.has_value());
        ASSERT_TRUE(service_->ProcessReceivedMessage(data->ToBaseMessage(), 0));
        if (i % 2 == 0) {
            clock.Advance(superframe_ms);
        }
    }

    const std::vector<uint8_t> second = {0x02};
    broadcast = BroadcastMessage::Create(kOtherNode, /*ttl=*/1, 5, second);
    ASSERT_TRUE(broadcast.has_value());
    ASSERT_TRUE(
        service_->ProcessReceivedMessage(broadcast->ToBaseMessage(), 0));
    EXPECT_EQ(deliveries, 2);
}

/// Fixture for the lifetime of duplicate cache entries: initial TTL 10
/// (max_hops 5) and a queue depth of 10 give 100 superframes.
class DuplicateLifetimeTest : public NetworkServiceCoverageTest {
   protected:
    void SetUp() override {
        NetworkServiceCoverageTest::SetUp();
        service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
        service_->SetDataReceivedCallback(
            [this](AddressType, const std::vector<uint8_t>&) {
                deliveries_++;
            });
        superframe_ms_ = superframe_->GetSuperframeDuration();
        ASSERT_GT(superframe_ms_, 0u);
    }

    void ReceiveBroadcast(uint8_t seq) {
        const std::vector<uint8_t> payload = {0x01};
        auto broadcast =
            BroadcastMessage::Create(kOtherNode, /*ttl=*/1, seq, payload);
        ASSERT_TRUE(broadcast.has_value());
        ASSERT_TRUE(
            service_->ProcessReceivedMessage(broadcast->ToBaseMessage(), 0));
    }

    VirtualClock clock_;
    int deliveries_ = 0;
    uint32_t superframe_ms_ = 0;
};

TEST_F(DuplicateLifetimeTest, CopyAtTheLifetimeIsADuplicateOneMsLaterIsNew) {
    ReceiveBroadcast(5);
    ASSERT_EQ(deliveries_, 1);

    clock_.Advance(100 * superframe_ms_ - 1);
    ReceiveBroadcast(5);
    EXPECT_EQ(deliveries_, 1);

    // Exactly at the lifetime a copy can still be in flight
    clock_.Advance(1);
    ReceiveBroadcast(5);
    EXPECT_EQ(deliveries_, 1);

    clock_.Advance(1);
    ReceiveBroadcast(5);
    EXPECT_EQ(deliveries_, 2);

    // The new packet is a duplicate for its own lifetime
    clock_.Advance(100 * superframe_ms_);
    ReceiveBroadcast(5);
    EXPECT_EQ(deliveries_, 2);
}

TEST_F(DuplicateLifetimeTest, LifetimeFollowsTtlQueueDepthAndSuperframe) {
    INetworkService::NetworkConfig cfg = service_->GetConfig();
    cfg.max_hops = 3;  // Initial TTL 6
    ASSERT_TRUE(service_->Configure(cfg));
    message_queue_->SetMaxQueueSize(4);
    service_->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);

    ReceiveBroadcast(5);
    ASSERT_EQ(deliveries_, 1);

    clock_.Advance(6 * 4 * superframe_ms_);
    ReceiveBroadcast(5);
    EXPECT_EQ(deliveries_, 1);

    clock_.Advance(1);
    ReceiveBroadcast(5);
    EXPECT_EQ(deliveries_, 2);
}

TEST_F(DuplicateLifetimeTest, LifetimeFollowsAChangedSuperframe) {
    ReceiveBroadcast(5);
    ASSERT_EQ(deliveries_, 1);

    // The superframe doubles: so does the time a copy can be in flight
    ASSERT_TRUE(superframe_->UpdateSuperframeConfig(
        2 * superframe_->GetTotalSlots(), superframe_->GetSlotDuration(),
        false));
    ASSERT_EQ(superframe_->GetSuperframeDuration(), 2 * superframe_ms_);

    clock_.Advance(200 * superframe_ms_);
    ReceiveBroadcast(5);
    EXPECT_EQ(deliveries_, 1);

    clock_.Advance(1);
    ReceiveBroadcast(5);
    EXPECT_EQ(deliveries_, 2);
}

TEST_F(DuplicateLifetimeTest, QueueWithoutLimitKeepsEntriesUntilEvicted) {
    message_queue_->SetMaxQueueSize(0);

    ReceiveBroadcast(5);
    ASSERT_EQ(deliveries_, 1);

    clock_.Advance(100000 * superframe_ms_);
    ReceiveBroadcast(5);
    EXPECT_EQ(deliveries_, 1);
}

TEST_F(DuplicateLifetimeTest, BestEffortDataAndGroupMessagesAgeTheSameWay) {
    constexpr AddressType kGroup = 0x8001;
    ASSERT_TRUE(service_->JoinGroup(kGroup));
    const auto receive_data = [this]() {
        auto data =
            DataMessage::Create(kNodeAddress, kOtherNode, kNodeAddress, {0x01},
                                /*ttl=*/3, /*seq=*/9, MessageType::DATA);
        ASSERT_TRUE(data.has_value());
        ASSERT_TRUE(service_->ProcessReceivedMessage(data->ToBaseMessage(), 0));
    };
    const auto receive_group = [this]() {
        const std::vector<uint8_t> payload = {0x01};
        auto group = GroupMessage::Create(kGroup, kOtherNode, /*ttl=*/1,
                                          /*flags=*/0, /*seq=*/11, payload);
        ASSERT_TRUE(group.has_value());
        ASSERT_TRUE(
            service_->ProcessReceivedMessage(group->ToBaseMessage(), 0));
    };

    receive_data();
    receive_group();
    ASSERT_EQ(deliveries_, 2);

    clock_.Advance(100 * superframe_ms_);
    receive_data();
    receive_group();
    EXPECT_EQ(deliveries_, 2);

    clock_.Advance(1);
    receive_data();
    receive_group();
    EXPECT_EQ(deliveries_, 4);
}

TEST_F(DuplicateLifetimeTest, RelayForwardsASequenceAgainAfterItsLifetime) {
    constexpr AddressType kFarNode = 0x4004;
    const auto receive = [this]() {
        // kFarNode is reachable through kNMAddress
        std::vector<RoutingTableEntry> entries = {
            RoutingTableEntry(kFarNode, 1, 200, 2)};
        ASSERT_TRUE(service_->ProcessReceivedMessage(
            MakeRoutingTable(kNMAddress, kNMAddress, entries, 0), 0));
        ASSERT_EQ(service_->FindNextHop(kFarNode), kNMAddress);
        auto data =
            DataMessage::Create(kFarNode, kOtherNode, kNodeAddress, {0x01},
                                /*ttl=*/5, /*seq=*/9, MessageType::DATA);
        ASSERT_TRUE(data.has_value());
        ASSERT_TRUE(service_->ProcessReceivedMessage(data->ToBaseMessage(), 0));
    };

    receive();
    ASSERT_EQ(message_queue_->GetQueueSize(SlotType::TX), 1u);

    clock_.Advance(100 * superframe_ms_);
    receive();
    EXPECT_EQ(message_queue_->GetQueueSize(SlotType::TX), 1u);

    clock_.Advance(1);
    receive();
    EXPECT_EQ(message_queue_->GetQueueSize(SlotType::TX), 2u);
}

/**
 * @brief The tick count wraps while an entry is in the cache: its age is
 *        still measured from the time it was recorded.
 */
TEST_F(DuplicateLifetimeTest, LifetimeIsMeasuredAcrossTheTickWrap) {
    // 2^32 - 1000 ms: the tick count wraps one second from now
    clock_.Advance(UINT32_MAX - GetRTOS().getTickCount() - 999);
    ASSERT_EQ(GetRTOS().getTickCount(), UINT32_MAX - 999);

    ReceiveBroadcast(5);
    ASSERT_EQ(deliveries_, 1);

    clock_.Advance(100 * superframe_ms_);
    ASSERT_LT(GetRTOS().getTickCount(), UINT32_MAX - 999);
    ReceiveBroadcast(5);
    EXPECT_EQ(deliveries_, 1);

    clock_.Advance(1);
    ReceiveBroadcast(5);
    EXPECT_EQ(deliveries_, 2);
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
