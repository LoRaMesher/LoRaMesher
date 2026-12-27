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
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/routing_table_message.hpp"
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

    /// Election priority a node of role AUTO with this address announces
    static uint8_t AutoPriority(AddressType address) {
        return static_cast<uint8_t>(64 + ((address & 0xFF) >> 1));
    }

    /// A beacon of @p network_id as @p manager sends it, or as @p forwarder
    /// relays it one hop further. @p node_count is the size of the manager's
    /// half and @p priority its election priority, by default the one of a
    /// node of role AUTO.
    static BaseMessage Beacon(uint16_t network_id, AddressType manager,
                              AddressType forwarder = 0, uint8_t node_count = 1,
                              int priority = -1) {
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, manager, network_id, 20, 1000, manager, 0, 2, node_count);
        EXPECT_TRUE(beacon.has_value());
        beacon->SetManagerRank(priority < 0 ? AutoPriority(manager)
                                            : static_cast<uint8_t>(priority),
                               0);
        if (forwarder != 0) {
            beacon = beacon->CreateForwardedBeacon(forwarder, 0, 0);
            EXPECT_TRUE(beacon.has_value());
        }
        return beacon->ToBaseMessage();
    }

    /// The node joins @p network under @p manager as a member
    void BecomeMember(Node& node, uint16_t network, AddressType manager,
                      uint8_t node_count, int priority = -1) {
        ASSERT_TRUE(node.superframe->StartSuperframe());
        node.service->SetState(State::DISCOVERY);
        Deliver(node, Beacon(network, manager, 0, node_count, priority));
        ASSERT_EQ(node.service->GetState(), State::JOINING);
        auto response = JoinResponseMessage::Create(
            node.address, manager, network, 2,
            JoinResponseHeader::ResponseStatus::ACCEPTED, {}, node.address, 0,
            1);
        ASSERT_TRUE(response.has_value());
        Deliver(node, response->ToBaseMessage());
        ASSERT_EQ(node.service->GetState(), State::NORMAL_OPERATION);
        ASSERT_EQ(node.service->GetNetworkManagerAddress(), manager);
    }

    void Deliver(Node& receiver, const BaseMessage& frame,
                 uint32_t timestamp = 100) {
        Result r = receiver.service->ProcessReceivedMessage(frame, timestamp);
        EXPECT_TRUE(r) << r.GetErrorMessage();
    }

    /// A routing table of @p sender, a member that follows @p manager
    static BaseMessage RoutingTableOf(AddressType sender, AddressType manager) {
        auto table =
            RoutingTableMessage::Create(0xFFFF, sender, manager, 1, {});
        EXPECT_TRUE(table.has_value());
        return table->ToBaseMessage();
    }

    static int SleepSlots(Node& node) {
        int count = 0;
        node.service->ForEachSlot(
            [&count](const types::protocols::lora_mesh::SlotAllocation& slot) {
                count += slot.type == SlotType::SLEEP ? 1 : 0;
            });
        return count;
    }

    void StartSuperframes(Node& node, int count) {
        for (int i = 0; i < count; ++i) {
            mock_->advanceTime(node.superframe->GetSuperframeDuration());
            ASSERT_TRUE(node.service->HandleSuperframeStart());
        }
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
    auto manager = MakeNode(kHighManager, NodeRole::AUTO);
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

// The beacon carries the election priority of its manager: a manager of the
// NETWORK_MANAGER role stays against a manager of the AUTO role, whatever
// the two addresses
TEST_F(SameNetworkTwoManagersTest, ElectionPriorityOrdersBeforeTheAddress) {
    auto high = MakeNode(kHighManager, NodeRole::NETWORK_MANAGER);
    BecomeManager(*high);
    Deliver(*high, Beacon(high->service->GetNetworkId(), kLowManager));
    EXPECT_EQ(high->service->GetState(), State::NETWORK_MANAGER)
        << "a manager of the NETWORK_MANAGER role yielded to the AUTO role";

    auto low = MakeNode(kLowManager, NodeRole::AUTO);
    BecomeManager(*low);
    // Priority 20: a node of the NETWORK_MANAGER role
    Deliver(*low, Beacon(low->service->GetNetworkId(), kHighManager, 0, 1, 20));
    EXPECT_EQ(low->service->GetState(), State::JOINING)
        << "the lower address kept the network against a better priority";
    EXPECT_EQ(low->service->GetNetworkManagerAddress(), kHighManager);
}

// A manager without members yields to a manager with members, whatever the
// priorities
TEST_F(SameNetworkTwoManagersTest, ManagerAloneYieldsToManagerWithMembers) {
    auto manager = MakeNode(kLowManager, NodeRole::NETWORK_MANAGER);
    BecomeManager(*manager);
    const uint16_t network = manager->service->GetNetworkId();

    Deliver(*manager, Beacon(network, kHighManager, 0, 3));

    EXPECT_EQ(manager->service->GetState(), State::JOINING)
        << "a manager alone kept the network against one with members";
    EXPECT_EQ(manager->service->GetNetworkManagerAddress(), kHighManager);
}

// Two halves that are too large for one network stay as they are
TEST_F(SameNetworkTwoManagersTest, NobodyYieldsWhenTheHalvesDoNotFit) {
    auto manager = MakeNode(kHighManager, NodeRole::AUTO);
    BecomeManager(*manager);
    const uint16_t network = manager->service->GetNetworkId();

    // The node limit of the fixture is 20
    Deliver(*manager, Beacon(network, kLowManager, 0, 20));

    EXPECT_EQ(manager->service->GetState(), State::NETWORK_MANAGER);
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

    Deliver(*manager, Beacon(kOtherNetwork, kLowManager, 0, 3));
    Deliver(*manager, Beacon(0, kLowManager, 0, 3));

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

    // Each hears the beacon of the other as that node sends it, in both
    // orders of arrival. The node of the NETWORK_MANAGER role has the
    // better priority.
    const uint8_t high_priority = (kHighManager & 0xFF) >> 2;
    Deliver(*low, Beacon(network, kHighManager, 0, 1, high_priority));
    Deliver(*high, Beacon(network, kLowManager), 40000);

    EXPECT_EQ(high->service->GetState(), State::NETWORK_MANAGER);
    EXPECT_EQ(low->service->GetState(), State::JOINING)
        << "the election priority in the beacon did not order the managers";
    EXPECT_EQ(low->service->GetNetworkManagerAddress(), kHighManager);
}

// A member that hears a manager of its network that outranks its own gives
// its control slot back and joins that manager
TEST_F(SameNetworkTwoManagersTest, MemberMovesToTheManagerThatStays) {
    auto member = MakeNode(kMember, NodeRole::NODE_ONLY);
    BecomeMember(*member, 0xBEEF, kHighManager, 3);

    // A beacon is taken half a superframe after the one before it
    mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);
    mock_->advanceTime(member->superframe->GetSuperframeDuration() / 2 + 1000);
    Deliver(*member, Beacon(0xBEEF, kLowManager, 0, 3), 40000);
    mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);

    EXPECT_EQ(member->service->GetState(), State::JOINING)
        << "the member stayed with the manager that yields";
    EXPECT_EQ(member->service->GetNetworkManagerAddress(), kLowManager);
}

// A member whose manager stays takes nothing from the beacon of the other
TEST_F(SameNetworkTwoManagersTest, MemberIgnoresTheManagerThatYields) {
    auto member = MakeNode(kMember, NodeRole::NODE_ONLY);
    BecomeMember(*member, 0xBEEF, kLowManager, 3);

    Deliver(*member, Beacon(0xBEEF, kHighManager, 0, 3), 40000);
    Deliver(*member, Beacon(0xBEEF, kHighManager, 0x0A60, 3), 80000);

    EXPECT_EQ(member->service->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(member->service->GetNetworkManagerAddress(), kLowManager)
        << "the member took the manager that yields from its beacon";
}

// The member of the smaller half follows the size rule too: the manager
// with members stays against a manager alone, whatever the addresses
TEST_F(SameNetworkTwoManagersTest, MemberStaysWithItsManagerAgainstOneAlone) {
    auto member = MakeNode(kMember, NodeRole::NODE_ONLY);
    BecomeMember(*member, 0xBEEF, kHighManager, 3);

    Deliver(*member, Beacon(0xBEEF, kLowManager, 0, 1), 40000);

    EXPECT_EQ(member->service->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(member->service->GetNetworkManagerAddress(), kHighManager);
}

TEST_F(SameNetworkTwoManagersTest, YieldedManagerDoesNotRecreateAtOnce) {
    auto manager = MakeNode(kHighManager, NodeRole::NETWORK_MANAGER);
    BecomeManager(*manager);
    const uint16_t network = manager->service->GetNetworkId();

    Deliver(*manager, Beacon(network, kLowManager, 0, 3));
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

// ---------------------------------------------------------------------------
// Open superframes: a node that may have another manager of its network
// next to it listens in the slots it would sleep in, for one superframe
// ---------------------------------------------------------------------------

TEST_F(SameNetworkTwoManagersTest,
       RoutingTableOfAnotherManagerOpensASuperframe) {
    auto manager = MakeNode(kHighManager, NodeRole::AUTO);
    BecomeManager(*manager);
    StartSuperframes(*manager, 1);
    const int asleep = SleepSlots(*manager);
    ASSERT_GT(asleep, 0);

    Deliver(*manager, RoutingTableOf(kMember, kLowManager));
    EXPECT_EQ(SleepSlots(*manager), asleep) << "opened before the superframe";
    StartSuperframes(*manager, 1);
    EXPECT_EQ(SleepSlots(*manager), 0);
    EXPECT_EQ(manager->service->GetOpenSuperframes(), 1u);
    EXPECT_EQ(manager->service->GetState(), State::NETWORK_MANAGER);

    // One superframe, then the node sleeps again
    StartSuperframes(*manager, 1);
    EXPECT_EQ(SleepSlots(*manager), asleep);
}

TEST_F(SameNetworkTwoManagersTest, OpenSuperframeHasNoListenWindows) {
    auto manager = MakeNode(kHighManager, NodeRole::AUTO);
    BecomeManager(*manager);
    StartSuperframes(*manager, 1);
    EXPECT_TRUE(manager->service->GetConfirmedScheduleAgeMs().has_value());

    Deliver(*manager, RoutingTableOf(kMember, kLowManager));
    StartSuperframes(*manager, 1);
    ASSERT_EQ(manager->service->GetOpenSuperframes(), 1u);
    EXPECT_FALSE(manager->service->GetConfirmedScheduleAgeMs().has_value())
        << "a node listens to whole slots in its open superframe";

    StartSuperframes(*manager, 1);
    EXPECT_TRUE(manager->service->GetConfirmedScheduleAgeMs().has_value());
}

TEST_F(SameNetworkTwoManagersTest, OpenSuperframesKeepAPause) {
    auto member = MakeNode(kMember, NodeRole::NODE_ONLY);
    BecomeMember(*member, 0xBEEF, kLowManager, 5);
    // One superframe of the member, with the beacon of its manager
    const auto superframe = [&](bool other_routing_table) {
        Deliver(*member, Beacon(0xBEEF, kLowManager, 0, 5));
        if (other_routing_table) {
            Deliver(*member, RoutingTableOf(0x0A60, kHighManager));
        }
        StartSuperframes(*member, 1);
        ASSERT_EQ(member->service->GetState(), State::NORMAL_OPERATION);
    };
    superframe(true);
    ASSERT_EQ(member->service->GetOpenSuperframes(), 1u);

    // A routing table in every superframe opens no further one for the
    // pause of 16 superframes
    for (int i = 0; i < NetworkService::kOpenSuperframePause - 2; ++i) {
        superframe(true);
        EXPECT_EQ(member->service->GetOpenSuperframes(), 1u)
            << "superframe " << i;
    }
    superframe(false);
    superframe(true);
    EXPECT_EQ(member->service->GetOpenSuperframes(), 2u);
}

TEST_F(SameNetworkTwoManagersTest, RoutingTableOfOwnNetworkOpensNothing) {
    auto manager = MakeNode(kHighManager, NodeRole::AUTO);
    BecomeManager(*manager);
    Deliver(*manager, RoutingTableOf(kMember, kHighManager));
    StartSuperframes(*manager, 2);
    EXPECT_EQ(manager->service->GetOpenSuperframes(), 0u);
}

TEST_F(SameNetworkTwoManagersTest,
       ManagerWithoutMembersOpensOneSuperframeIn16) {
    auto manager = MakeNode(kHighManager, NodeRole::AUTO);
    BecomeManager(*manager);
    StartSuperframes(*manager, NetworkService::kOpenSuperframePause - 1);
    EXPECT_EQ(manager->service->GetOpenSuperframes(), 0u);
    const int asleep = SleepSlots(*manager);
    ASSERT_GT(asleep, 0);

    StartSuperframes(*manager, 1);
    EXPECT_EQ(manager->service->GetOpenSuperframes(), 1u);
    EXPECT_EQ(SleepSlots(*manager), 0);
    StartSuperframes(*manager, 1);
    EXPECT_EQ(SleepSlots(*manager), asleep);

    StartSuperframes(*manager, NetworkService::kOpenSuperframePause - 2);
    EXPECT_EQ(manager->service->GetOpenSuperframes(), 1u);
    StartSuperframes(*manager, 1);
    EXPECT_EQ(manager->service->GetOpenSuperframes(), 2u);
}

TEST_F(SameNetworkTwoManagersTest, MemberOpensASuperframeToo) {
    auto member = MakeNode(kMember, NodeRole::NODE_ONLY);
    BecomeMember(*member, 0xBEEF, kLowManager, 5);
    ASSERT_GT(SleepSlots(*member), 0);

    Deliver(*member, RoutingTableOf(0x0A60, kHighManager));
    StartSuperframes(*member, 1);
    ASSERT_EQ(member->service->GetState(), State::NORMAL_OPERATION);
    EXPECT_EQ(member->service->GetOpenSuperframes(), 1u);
    EXPECT_EQ(SleepSlots(*member), 0);
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
