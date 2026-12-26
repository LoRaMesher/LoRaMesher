/**
 * @file same_network_two_managers_test.cpp
 * @brief Sync beacon of the node's own network under another manager,
 *        received by a network manager
 *
 * One network id can end up with two managers after an election in which
 * two claimants did not hear each other. Each test builds a NetworkService
 * that manages a network and delivers a sync beacon to it as a received
 * frame.
 */

#include <gtest/gtest.h>

#include <memory>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"

#ifdef ARDUINO

TEST(SameNetworkTwoManagersTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

#include "os/rtos_mock.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

class SameNetworkTwoManagersTest : public ::testing::Test {
   protected:
    using State = INetworkService::ProtocolState;
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

    static constexpr AddressType kLowManager = 0x0A02;
    static constexpr AddressType kHighManager = 0x0A50;
    static constexpr AddressType kMember = 0x0A77;
    static constexpr uint16_t kOtherNetwork = 0xB0B0;

    /// One node: a NetworkService with its own queue and superframe
    struct Node {
        AddressType address = 0;
        std::shared_ptr<MessageQueueService> queue;
        std::shared_ptr<SuperframeService> superframe;
        std::unique_ptr<NetworkService> service;

        ~Node() {
            service.reset();
            if (superframe) {
                superframe->StopSuperframe();
            }
        }
    };

    void SetUp() override {
        mock_ = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        ASSERT_NE(mock_, nullptr);
        mock_->SeedRandom(42);
    }

    std::unique_ptr<Node> MakeNode(AddressType address, NodeRole role) {
        auto node = std::make_unique<Node>();
        node->address = address;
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
        cfg.slots.max_network_nodes = 20;
        EXPECT_TRUE(node->service->Configure(cfg));
        return node;
    }

    /// The node creates its network and manages it
    void BecomeManager(Node& node) {
        ASSERT_TRUE(node.superframe->StartSuperframe());
        Result created = node.service->CreateNetwork();
        ASSERT_TRUE(created) << created.GetErrorMessage();
        ASSERT_EQ(node.service->GetState(), State::NETWORK_MANAGER);
    }

    /// A beacon of @p network_id as @p manager sends it, or as @p forwarder
    /// relays it one hop further
    static BaseMessage Beacon(uint16_t network_id, AddressType manager,
                              AddressType forwarder = 0) {
        if (forwarder == 0) {
            auto beacon = SyncBeaconMessage::CreateOriginal(
                0xFFFF, manager, network_id, 20, 1000, manager, 0, 1, 2);
            EXPECT_TRUE(beacon.has_value());
            return beacon->ToBaseMessage();
        }
        auto beacon = SyncBeaconMessage::CreateForwarded(
            0xFFFF, forwarder, network_id, 20, 1000, manager, 1, 0, 0, 2);
        EXPECT_TRUE(beacon.has_value());
        return beacon->ToBaseMessage();
    }

    void Deliver(Node& receiver, const BaseMessage& frame,
                 uint32_t timestamp = 100) {
        Result r = receiver.service->ProcessReceivedMessage(frame, timestamp);
        EXPECT_TRUE(r) << r.GetErrorMessage();
    }

    os::RTOSMock* mock_ = nullptr;
};

TEST_F(SameNetworkTwoManagersTest, ManagerYieldsToLowerAddressManager) {
    auto manager = MakeNode(kHighManager, NodeRole::AUTO);
    BecomeManager(*manager);
    const uint16_t network = manager->service->GetNetworkId();
    ASSERT_NE(network, 0u);

    Deliver(*manager, Beacon(network, kLowManager));

    EXPECT_EQ(manager->service->GetState(), State::JOINING)
        << "the manager kept a network that a lower address also manages";
    EXPECT_EQ(manager->service->GetNetworkManagerAddress(), kLowManager);
    EXPECT_EQ(manager->service->GetNetworkId(), network);
    EXPECT_FALSE(manager->service->IsNetworkCreator());
}

TEST_F(SameNetworkTwoManagersTest, ManagerYieldsToForwardedBeacon) {
    auto manager = MakeNode(kHighManager, NodeRole::NETWORK_MANAGER);
    BecomeManager(*manager);
    const uint16_t network = manager->service->GetNetworkId();

    Deliver(*manager, Beacon(network, kLowManager, kMember));

    EXPECT_EQ(manager->service->GetState(), State::JOINING);
    EXPECT_EQ(manager->service->GetNetworkManagerAddress(), kLowManager);
}

TEST_F(SameNetworkTwoManagersTest, ManagerKeepsNetworkAgainstHigherAddress) {
    auto manager = MakeNode(kLowManager, NodeRole::AUTO);
    BecomeManager(*manager);
    const uint16_t network = manager->service->GetNetworkId();

    Deliver(*manager, Beacon(network, kHighManager));
    Deliver(*manager, Beacon(network, kHighManager, kMember));

    EXPECT_EQ(manager->service->GetState(), State::NETWORK_MANAGER);
    EXPECT_EQ(manager->service->GetNetworkManagerAddress(), kLowManager);
}

TEST_F(SameNetworkTwoManagersTest, ManagerIgnoresForwardedCopyOfOwnBeacon) {
    auto manager = MakeNode(kHighManager, NodeRole::AUTO);
    BecomeManager(*manager);
    const uint16_t network = manager->service->GetNetworkId();

    // The forwarder has a lower address than the manager it relays
    Deliver(*manager, Beacon(network, kHighManager, kLowManager));

    EXPECT_EQ(manager->service->GetState(), State::NETWORK_MANAGER);
    EXPECT_EQ(manager->service->GetNetworkManagerAddress(), kHighManager);
}

TEST_F(SameNetworkTwoManagersTest, ManagerKeepsNetworkAgainstAnotherNetwork) {
    auto manager = MakeNode(kHighManager, NodeRole::AUTO);
    BecomeManager(*manager);
    const uint16_t network = manager->service->GetNetworkId();
    ASSERT_NE(network, kOtherNetwork);

    Deliver(*manager, Beacon(kOtherNetwork, kLowManager));
    Deliver(*manager, Beacon(0, kLowManager));

    EXPECT_EQ(manager->service->GetState(), State::NETWORK_MANAGER);
    EXPECT_EQ(manager->service->GetNetworkId(), network);
}

TEST_F(SameNetworkTwoManagersTest, ManagerIgnoresImplausibleBeacon) {
    auto manager = MakeNode(kHighManager, NodeRole::AUTO);
    BecomeManager(*manager);
    const uint16_t network = manager->service->GetNetworkId();

    // A beacon whose sync band does not fit the superframe it announces
    auto beacon = SyncBeaconMessage::CreateOriginal(
        0xFFFF, kLowManager, network, 10, 1000, kLowManager, 0, 12, 2);
    ASSERT_TRUE(beacon.has_value());
    Deliver(*manager, beacon->ToBaseMessage());

    EXPECT_EQ(manager->service->GetState(), State::NETWORK_MANAGER);
}

TEST_F(SameNetworkTwoManagersTest, ExactlyOneOfTwoManagersYields) {
    auto low = MakeNode(kLowManager, NodeRole::AUTO);
    auto high = MakeNode(kHighManager, NodeRole::NETWORK_MANAGER);
    BecomeManager(*low);
    const uint16_t network = low->service->GetNetworkId();

    // The second node learns the network id as a member, then manages it too
    high->service->SetState(State::DISCOVERY);
    Deliver(*high, Beacon(network, 0x0A90));
    ASSERT_EQ(high->service->GetNetworkId(), network);
    Result created = high->service->CreateNetwork();
    ASSERT_TRUE(created) << created.GetErrorMessage();
    ASSERT_EQ(high->service->GetState(), State::NETWORK_MANAGER);
    ASSERT_EQ(high->service->GetNetworkId(), network);

    // Each hears the beacon of the other, in both orders of arrival
    Deliver(*low, Beacon(network, kHighManager));
    Deliver(*high, Beacon(network, kLowManager), 40000);
    Deliver(*low, Beacon(network, kHighManager), 80000);

    EXPECT_EQ(low->service->GetState(), State::NETWORK_MANAGER);
    EXPECT_EQ(high->service->GetState(), State::JOINING)
        << "the NETWORK_MANAGER role does not order two managers: a beacon "
           "carries no priority";
    EXPECT_EQ(high->service->GetNetworkManagerAddress(), kLowManager);
}

TEST_F(SameNetworkTwoManagersTest, YieldedManagerDoesNotRecreateAtOnce) {
    auto manager = MakeNode(kHighManager, NodeRole::NETWORK_MANAGER);
    BecomeManager(*manager);
    const uint16_t network = manager->service->GetNetworkId();

    Deliver(*manager, Beacon(network, kLowManager));
    ASSERT_EQ(manager->service->GetState(), State::JOINING);

    // The join times out: the node waits in discovery for the other manager
    // across the surrender windows before it may manage a network again
    manager->service->SetState(State::DISCOVERY);
    Result r = manager->service->PerformDiscovery(0);
    EXPECT_TRUE(r) << r.GetErrorMessage();
    EXPECT_EQ(manager->service->GetState(), State::DISCOVERY);
}

/**
 * A node that lost its manager and hears a sync beacon joins the manager the
 * beacon names, whatever its role.
 */
TEST_F(SameNetworkTwoManagersTest, BeaconInFaultRecoveryStartsTheJoin) {
    for (NodeRole role :
         {NodeRole::AUTO, NodeRole::NODE_ONLY, NodeRole::NETWORK_MANAGER}) {
        SCOPED_TRACE(testing::Message() << "role " << static_cast<int>(role));
        auto node = MakeNode(kHighManager, role);
        ASSERT_TRUE(node->superframe->StartSuperframe());
        node->service->SetState(State::FAULT_RECOVERY);
        node->service->StartElectionBackoff();

        Deliver(*node, Beacon(kOtherNetwork, kLowManager));

        EXPECT_EQ(node->service->GetState(), State::JOINING);
        EXPECT_EQ(node->service->GetNetworkManagerAddress(), kLowManager);
        EXPECT_FALSE(node->service->IsElectionPending());
        EXPECT_FALSE(node->service->IsNetworkCreator());
    }
}

TEST_F(SameNetworkTwoManagersTest,
       ForwardedBeaconInFaultRecoveryStartsTheJoin) {
    auto node = MakeNode(kHighManager, NodeRole::NETWORK_MANAGER);
    ASSERT_TRUE(node->superframe->StartSuperframe());
    node->service->SetState(State::FAULT_RECOVERY);
    node->service->StartElectionBackoff();

    Deliver(*node, Beacon(kOtherNetwork, kLowManager, kMember));

    EXPECT_EQ(node->service->GetState(), State::JOINING);
    EXPECT_EQ(node->service->GetNetworkManagerAddress(), kLowManager);
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
