/**
 * @file first_beacon_test.cpp
 * @brief First SYNC_BEACON of a node that becomes Network Manager
 *
 * A node that creates a network starts its superframe at that instant, so its
 * first SYNC_BEACON goes out in slot 0 of the first superframe. A node that
 * takes over a network it was a member of keeps the schedule of that network
 * and sends its first SYNC_BEACON in the next slot 0 of it. In both cases
 * there is one SYNC_BEACON per superframe.
 */

#include <gtest/gtest.h>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <string>

#include "lora_mesh_test_fixture.hpp"
#include "types/storage/memory_state_store.hpp"

namespace loramesher {
namespace test {

namespace {
using ProtocolState = protocols::lora_mesh::INetworkService::ProtocolState;
}  // namespace

class FirstBeaconTests : public LoRaMeshTestFixture {
   protected:
    /// Virtual time advanced per observation step
    static constexpr uint32_t kStepMs = 10;

    /// Sending times of the first two SYNC_BEACONs seen after a given instant
    struct BeaconTimes {
        std::optional<uint64_t> first_ms;
        std::optional<uint64_t> second_ms;
        size_t count = 0;
    };

    uint64_t NowMs() const {
        return static_cast<os::RTOSMock*>(&GetRTOS())->getVirtualTime();
    }

    /// Node with the library's default duty cycle target (1 %)
    TestNode& CreateDefaultsNode(const std::string& name, AddressType address,
                                 NodeRole role) {
        return CreateNode(name, address, role, PinConfig(), RadioConfig(),
                          [](LoRaMeshProtocolConfig& config) {
                              config.setTargetDutyCycle(0.01f);
                          });
    }

    static bool IsManager(const TestNode& node) {
        return node.protocol->GetState() == ProtocolState::NETWORK_MANAGER;
    }

    static bool IsMember(const TestNode& node) {
        return node.protocol->GetState() == ProtocolState::NORMAL_OPERATION;
    }

    bool WaitUntilManager(TestNode& node, uint32_t budget_ms) {
        return AdvanceTime(budget_ms, budget_ms, kStepMs, 0,
                           [&]() { return IsManager(node); });
    }

    bool WaitUntilLeftDiscovery(TestNode& node, uint32_t budget_ms) {
        return AdvanceTime(budget_ms, budget_ms, kStepMs, 0, [&]() {
            return node.protocol->GetState() != ProtocolState::DISCOVERY;
        });
    }

    /// SYNC_BEACON frames the node has put on the air since the test began
    size_t BeaconsSentBy(const TestNode& node) const {
        size_t count = 0;
        for (const auto& frame :
             virtual_network_.GetSentMessages(node.address)) {
            auto message = BaseMessage::CreateFromSerialized(frame);
            if (message && message->GetType() == MessageType::SYNC_BEACON) {
                ++count;
            }
        }
        return count;
    }

    /// Watch the node's SYNC_BEACONs for @p window_ms of virtual time
    BeaconTimes WatchBeacons(const TestNode& node, uint32_t window_ms) {
        BeaconTimes times;
        const size_t sent_before = BeaconsSentBy(node);
        for (uint32_t elapsed = 0; elapsed < window_ms; elapsed += kStepMs) {
            AdvanceTime(kStepMs, 0, kStepMs);
            const size_t sent = BeaconsSentBy(node) - sent_before;
            if (sent >= 1 && !times.first_ms) {
                times.first_ms = NowMs();
            }
            if (sent >= 2 && !times.second_ms) {
                times.second_ms = NowMs();
            }
            times.count = sent;
        }
        return times;
    }

    /**
     * @brief Check the beacons of a node that has just created its network
     *
     * One SYNC_BEACON in slot 0 of the first superframe, the next one a
     * superframe later and none in between.
     */
    void ExpectBeaconInFirstSlotAndEverySuperframe(TestNode& manager) {
        const uint64_t created_ms = NowMs();
        const uint32_t slot_ms = GetSlotDuration(manager);
        const uint32_t superframe_ms = GetSuperframeDuration(manager);
        ASSERT_GT(slot_ms, 4 * kStepMs);
        ASSERT_GT(superframe_ms, slot_ms);

        // Up to the end of slot 0 of the second superframe, less two steps
        // for the step in which the network was created
        const BeaconTimes times =
            WatchBeacons(manager, superframe_ms + slot_ms - 2 * kStepMs);

        ASSERT_TRUE(times.first_ms.has_value())
            << "no SYNC_BEACON in the first superframe (" << superframe_ms
            << " ms)";
        std::cout << "Superframe " << superframe_ms << " ms, slot " << slot_ms
                  << " ms. First SYNC_BEACON " << (*times.first_ms - created_ms)
                  << " ms after the network was created" << std::endl;
        EXPECT_LT(*times.first_ms - created_ms, slot_ms)
            << "the first SYNC_BEACON was sent after slot 0";

        ASSERT_TRUE(times.second_ms.has_value())
            << "no second SYNC_BEACON a superframe after the first";
        std::cout << "Second SYNC_BEACON "
                  << (*times.second_ms - *times.first_ms)
                  << " ms after the first" << std::endl;
        EXPECT_NEAR(static_cast<double>(*times.second_ms - *times.first_ms),
                    static_cast<double>(superframe_ms), 2.0 * kStepMs);
        EXPECT_EQ(times.count, 2u)
            << "more than one SYNC_BEACON in a superframe";
    }
};

/**
 * @brief An AUTO node that creates a network when its discovery times out
 * sends its first SYNC_BEACON in the first superframe, so a listening
 * neighbour finds the network at once (SF7, BW 125 kHz, default duty cycle
 * target).
 */
TEST_F(FirstBeaconTests,
       AutoNodeThatCreatesNetworkSendsFirstBeaconInItsFirstSuperframe) {
    auto& creator = CreateDefaultsNode("Creator", 0x1001, NodeRole::AUTO);
    auto& listener =
        CreateDefaultsNode("Listener", 0x2002, NodeRole::NODE_ONLY);
    SetLinkStatus(creator, listener, true);

    ASSERT_TRUE(StartNode(listener));
    ASSERT_TRUE(StartNode(creator));
    const uint32_t timeout_ms = GetDiscoveryTimeout(creator);
    ASSERT_TRUE(WaitUntilManager(creator, timeout_ms + 2000));
    const uint64_t created_ms = NowMs();

    const uint32_t slot_ms = GetSlotDuration(creator);
    const uint32_t superframe_ms = GetSuperframeDuration(creator);
    const bool found_in_first_slot = WaitUntilLeftDiscovery(listener, slot_ms);
    if (!found_in_first_slot) {
        WaitUntilLeftDiscovery(listener, 2 * superframe_ms);
    }
    std::cout << "Superframe " << superframe_ms << " ms, slot " << slot_ms
              << " ms. Listener left DISCOVERY " << (NowMs() - created_ms)
              << " ms after the network was created" << std::endl;

    EXPECT_TRUE(found_in_first_slot)
        << "no SYNC_BEACON reached the listener in slot 0 of the first "
           "superframe";
}

/**
 * @brief A NETWORK_MANAGER role node, which creates its network at start,
 * sends its first SYNC_BEACON in the first superframe (SF7, BW 125 kHz,
 * default duty cycle target).
 */
TEST_F(FirstBeaconTests,
       NetworkManagerRoleNodeSendsFirstBeaconInItsFirstSuperframe) {
    auto& manager =
        CreateDefaultsNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& listener =
        CreateDefaultsNode("Listener", 0x2002, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, listener, true);

    // The listener is on the air before the manager creates the network
    ASSERT_TRUE(StartNode(listener));
    AdvanceTime(1000, 0, kStepMs);
    ASSERT_TRUE(StartNode(manager));
    const uint64_t created_ms = NowMs();
    ASSERT_TRUE(IsManager(manager));

    const uint32_t slot_ms = GetSlotDuration(manager);
    const bool found_in_first_slot = WaitUntilLeftDiscovery(listener, slot_ms);
    std::cout << "Listener left DISCOVERY " << (NowMs() - created_ms)
              << " ms after the network was created" << std::endl;

    EXPECT_TRUE(found_in_first_slot)
        << "no SYNC_BEACON reached the listener in slot 0 of the first "
           "superframe";
}

/**
 * @brief An AUTO node whose discovery timed out sends one SYNC_BEACON in
 * slot 0 of its first superframe and the next one a superframe later.
 */
TEST_F(FirstBeaconTests, AutoNodeSendsOneBeaconPerSuperframeFromCreation) {
    auto& creator = CreateNode("Creator", 0x1001, NodeRole::AUTO);
    ASSERT_TRUE(StartNode(creator));
    ASSERT_TRUE(WaitUntilManager(creator, GetDiscoveryTimeout(creator) + 2000));
    EXPECT_EQ(BeaconsSentBy(creator), 0u);

    ExpectBeaconInFirstSlotAndEverySuperframe(creator);
}

/**
 * @brief A NETWORK_MANAGER role node sends one SYNC_BEACON in slot 0 of its
 * first superframe and the next one a superframe later.
 */
TEST_F(FirstBeaconTests,
       NetworkManagerRoleNodeSendsOneBeaconPerSuperframeFromCreation) {
    auto& manager = CreateNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    ASSERT_TRUE(StartNode(manager));
    ASSERT_TRUE(IsManager(manager));

    ExpectBeaconInFirstSlotAndEverySuperframe(manager);
}

/**
 * @brief A NETWORK_MANAGER role node that is stopped and started again
 * creates a network at the second start as it did at the first one.
 */
TEST_F(FirstBeaconTests, RestartedNetworkManagerSendsFirstBeaconAtCreation) {
    auto& manager = CreateNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    ASSERT_TRUE(StartNode(manager));
    AdvanceTime(3 * GetSuperframeDuration(manager), 0, kStepMs);

    ASSERT_TRUE(StopNode(manager));
    AdvanceTime(1000, 0, kStepMs);
    ASSERT_TRUE(StartNode(manager));
    ASSERT_TRUE(IsManager(manager));

    ExpectBeaconInFirstSlotAndEverySuperframe(manager);
}

/**
 * @brief A NODE_ONLY node in DISCOVERY that is promoted to NETWORK_MANAGER
 * sends its first SYNC_BEACON in slot 0 of the superframe it starts.
 */
TEST_F(FirstBeaconTests, PromotedNodeSendsFirstBeaconAtCreation) {
    auto& node = CreateNode("Node", 0x1001, NodeRole::NODE_ONLY);
    ASSERT_TRUE(StartNode(node));
    AdvanceTime(GetDiscoveryTimeout(node) + 2000, 0, kStepMs);
    ASSERT_EQ(node.protocol->GetState(), ProtocolState::DISCOVERY);

    ASSERT_TRUE(
        node.protocol->RequestNodeRoleChange(NodeRole::NETWORK_MANAGER));
    ASSERT_TRUE(WaitUntilManager(node, 1000));
    EXPECT_EQ(BeaconsSentBy(node), 0u);

    ExpectBeaconInFirstSlotAndEverySuperframe(node);
}

/**
 * @brief A Network Manager that boots with its saved state listens for its
 * network first, then resumes it and sends its first SYNC_BEACON in slot 0
 * of the superframe it starts.
 */
TEST_F(FirstBeaconTests, WarmRestartedManagerSendsFirstBeaconWhenItResumes) {
    auto store = std::make_shared<storage::MemoryStateStore>();
    auto& manager =
        CreateNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER, PinConfig(),
                   RadioConfig(), [store](LoRaMeshProtocolConfig& config) {
                       config.setTargetDutyCycle(1.0f);
                       config.setStateStore(store);
                   });
    ASSERT_TRUE(StartNode(manager));
    const uint32_t superframe_ms = GetSuperframeDuration(manager);
    AdvanceTime(3 * superframe_ms, 0, kStepMs);
    const uint16_t network_id = manager.protocol->GetNetworkId();

    GetRTOS().SetCurrentTaskNodeAddress("0x1001");
    const Result saved = manager.protocol->SaveState();
    GetRTOS().SetCurrentTaskNodeAddress("0xFFFF");
    ASSERT_TRUE(saved);
    ShutdownNode(manager);
    AdvanceTime(1000, 0, kStepMs);

    ASSERT_TRUE(BootNode(manager));
    ASSERT_EQ(manager.protocol->GetState(), ProtocolState::DISCOVERY)
        << "the manager did not listen before resuming its network";
    ASSERT_TRUE(WaitUntilManager(manager, 4 * superframe_ms));
    EXPECT_EQ(manager.protocol->GetNetworkId(), network_id);

    ExpectBeaconInFirstSlotAndEverySuperframe(manager);
}

/**
 * @brief A member elected after the Network Manager vanished keeps the
 * schedule of the network: its first SYNC_BEACON goes out within one
 * superframe, in slot 0, and the next one a superframe later. Bit 0 of the
 * member's address is 0, so it does not listen for another manager in its
 * second superframe.
 */
TEST_F(FirstBeaconTests, ElectedSuccessorSendsFirstBeaconWithinOneSuperframe) {
    auto& manager = CreateNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& member = CreateNode("Member", 0x2002, NodeRole::AUTO);
    SetLinkStatus(manager, member, true);

    ASSERT_TRUE(StartNode(manager));
    ASSERT_TRUE(StartNode(member));
    ASSERT_TRUE(AdvanceTime(120000, 120000, kStepMs, 0,
                            [&]() { return IsMember(member); }));
    const uint16_t network_id = member.protocol->GetNetworkId();
    AdvanceTime(3 * GetSuperframeDuration(manager), 0, kStepMs);

    ShutdownNode(manager);
    ASSERT_TRUE(WaitUntilManager(member, 600000))
        << "the member was not elected";
    const uint64_t elected_ms = NowMs();
    EXPECT_EQ(member.protocol->GetNetworkId(), network_id);
    const size_t forwarded_beacons = BeaconsSentBy(member);

    const uint32_t superframe_ms = GetSuperframeDuration(member);
    const BeaconTimes times = WatchBeacons(member, 2 * superframe_ms);
    ASSERT_TRUE(times.first_ms.has_value());
    ASSERT_TRUE(times.second_ms.has_value());
    std::cout << "Superframe " << superframe_ms << " ms. The member had sent "
              << forwarded_beacons << " SYNC_BEACONs before. First SYNC_BEACON "
              << (*times.first_ms - elected_ms)
              << " ms after the election, second "
              << (*times.second_ms - *times.first_ms) << " ms later"
              << std::endl;

    EXPECT_LE(*times.first_ms - elected_ms, superframe_ms + 2 * kStepMs);
    EXPECT_NEAR(static_cast<double>(*times.second_ms - *times.first_ms),
                static_cast<double>(superframe_ms), 2.0 * kStepMs);
    EXPECT_EQ(times.count, 2u);
}

}  // namespace test
}  // namespace loramesher
