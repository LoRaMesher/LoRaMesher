/**
 * @file cold_start_two_networks_test.cpp
 * @brief Cold start of AUTO nodes: how many networks form
 *
 * Two AUTO nodes in radio range are expected to end in one network. The tests
 * start them at the same instant and one after the other, and check that one
 * node is the Network Manager and the other one is its member.
 *
 * The tests whose name starts with DISABLED_Measure print a table and assert
 * nothing about the count. Run them with --gtest_also_run_disabled_tests.
 */

#include <gtest/gtest.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#include "lora_mesh_test_fixture.hpp"

namespace loramesher {
namespace test {

namespace {
using ProtocolState = protocols::lora_mesh::INetworkService::ProtocolState;
}  // namespace

class ColdStartTwoNetworksTests : public LoRaMeshTestFixture {
   protected:
    uint64_t NowMs() const {
        return static_cast<os::RTOSMock*>(&GetRTOS())->getVirtualTime();
    }

    /// Node with the library's default duty cycle target (1 %)
    TestNode& CreateDefaultsNode(const std::string& name, AddressType address) {
        return CreateNode(name, address, NodeRole::AUTO, PinConfig(),
                          RadioConfig(), [](LoRaMeshProtocolConfig& config) {
                              config.setTargetDutyCycle(0.01f);
                          });
    }

    static bool IsManager(const TestNode& node) {
        return node.protocol->GetState() == ProtocolState::NETWORK_MANAGER;
    }

    static bool IsMember(const TestNode& node) {
        return node.protocol->GetState() == ProtocolState::NORMAL_OPERATION;
    }

    /// One manager, the other node its member, same network id
    static bool IsOneNetwork(const TestNode& a, const TestNode& b) {
        const bool roles_ok =
            (IsManager(a) && IsMember(b)) || (IsManager(b) && IsMember(a));
        return roles_ok &&
               a.protocol->GetNetworkId() == b.protocol->GetNetworkId();
    }

    /// Advance until neither node is in DISCOVERY
    bool WaitUntilBothLeftDiscovery(TestNode& a, TestNode& b,
                                    uint32_t budget_ms) {
        return AdvanceTime(budget_ms, budget_ms, 10, 0, [&]() {
            return a.protocol->GetState() != ProtocolState::DISCOVERY &&
                   b.protocol->GetState() != ProtocolState::DISCOVERY;
        });
    }

    /// Advance until the node is not in DISCOVERY
    bool WaitUntilLeftDiscovery(TestNode& node, uint32_t budget_ms) {
        return AdvanceTime(budget_ms, budget_ms, 10, 0, [&]() {
            return node.protocol->GetState() != ProtocolState::DISCOVERY;
        });
    }
};

/**
 * @brief Two AUTO nodes with neighbouring addresses, powered at the same
 * instant, end in one network.
 */
TEST_F(ColdStartTwoNetworksTests,
       TwoAutoNodesAdjacentAddressesStartedTogetherFormOneNetwork) {
    auto& node_a = CreateNode("NodeA", 0x0002);
    auto& node_b = CreateNode("NodeB", 0x0003);
    SetLinkStatus(node_a, node_b, true);

    ASSERT_TRUE(StartNode(node_a));
    ASSERT_TRUE(StartNode(node_b));
    const uint64_t start_ms = NowMs();

    const uint32_t timeout_a = GetDiscoveryTimeout(node_a);
    const uint32_t timeout_b = GetDiscoveryTimeout(node_b);
    std::cout << "Discovery timeout of 0x0002: " << timeout_a
              << " ms, of 0x0003: " << timeout_b << " ms" << std::endl;

    ASSERT_TRUE(WaitUntilBothLeftDiscovery(
        node_a, node_b, std::max(timeout_a, timeout_b) + 2000));
    std::cout << "Both nodes left DISCOVERY " << (NowMs() - start_ms)
              << " ms after power-on: state of 0x0002 is "
              << static_cast<int>(node_a.protocol->GetState())
              << ", state of 0x0003 is "
              << static_cast<int>(node_b.protocol->GetState()) << std::endl;

    // Observation window: one hour of protocol time
    constexpr uint32_t kObserveMs = 3600 * 1000;
    const bool one_network =
        AdvanceTime(kObserveMs, kObserveMs, 1000, 0,
                    [&]() { return IsOneNetwork(node_a, node_b); });

    std::cout << "After " << (NowMs() - start_ms) << " ms: 0x0002 state "
              << static_cast<int>(node_a.protocol->GetState()) << " network 0x"
              << std::hex << node_a.protocol->GetNetworkId()
              << ", 0x0003 state " << std::dec
              << static_cast<int>(node_b.protocol->GetState()) << " network 0x"
              << std::hex << node_b.protocol->GetNetworkId() << std::dec
              << std::endl;

    EXPECT_FALSE(IsManager(node_a) && IsManager(node_b))
        << "both nodes are Network Manager, of networks 0x" << std::hex
        << node_a.protocol->GetNetworkId() << " and 0x"
        << node_b.protocol->GetNetworkId();
    EXPECT_TRUE(one_network)
        << "the two nodes were not in one network at any moment of the "
           "observation window";
}

/**
 * @brief An AUTO node powered 60 s after the first one joins the network the
 * first one created (SF7, BW 125 kHz, default duty cycle target).
 */
TEST_F(ColdStartTwoNetworksTests,
       AutoNodeStartedSixtySecondsAfterFirstJoinsItsNetwork) {
    auto& first = CreateDefaultsNode("First", 0x1001);
    auto& late = CreateDefaultsNode("Late", 0x2002);
    SetLinkStatus(first, late, true);

    ASSERT_TRUE(StartNode(first));
    const uint64_t start_ms = NowMs();
    AdvanceTime(60000, 0, 10);
    ASSERT_TRUE(IsManager(first))
        << "the first node did not create a network within 60 s";
    const uint32_t superframe_ms = GetSuperframeDuration(first);
    std::cout << "First node: superframe " << superframe_ms << " ms ("
              << first.protocol->GetSlotTable().size() << " slots of "
              << GetSlotDuration(first) << " ms)" << std::endl;

    ASSERT_TRUE(StartNode(late));
    const uint32_t late_timeout = GetDiscoveryTimeout(late);
    std::cout << "Late node: listens " << late_timeout << " ms from "
              << (NowMs() - start_ms) << " ms" << std::endl;

    ASSERT_TRUE(WaitUntilLeftDiscovery(late, late_timeout + 2000));
    std::cout << "Late node left DISCOVERY at " << (NowMs() - start_ms)
              << " ms with state "
              << static_cast<int>(late.protocol->GetState()) << std::endl;

    // Three more superframes for a join to complete
    const bool one_network =
        AdvanceTime(3 * superframe_ms, 3 * superframe_ms, 1000, 0,
                    [&]() { return IsOneNetwork(first, late); });

    EXPECT_FALSE(IsManager(first) && IsManager(late))
        << "the late node created network 0x" << std::hex
        << late.protocol->GetNetworkId() << " next to network 0x"
        << first.protocol->GetNetworkId();
    EXPECT_TRUE(one_network);
}

/**
 * @brief Two AUTO nodes powered at the same instant whose discovery timeouts
 * end seconds apart end in one network (SF7, BW 125 kHz, default duty cycle
 * target).
 */
TEST_F(ColdStartTwoNetworksTests,
       TwoAutoNodesWithTimeoutsSecondsApartStartedTogetherFormOneNetwork) {
    auto& node_a = CreateDefaultsNode("NodeA", 0x0002);
    auto& node_b = CreateDefaultsNode("NodeB", 0x7000);
    SetLinkStatus(node_a, node_b, true);

    ASSERT_TRUE(StartNode(node_a));
    ASSERT_TRUE(StartNode(node_b));
    const uint64_t start_ms = NowMs();

    const uint32_t timeout_a = GetDiscoveryTimeout(node_a);
    const uint32_t timeout_b = GetDiscoveryTimeout(node_b);
    std::cout << "Discovery timeout of 0x0002: " << timeout_a
              << " ms, of 0x7000: " << timeout_b << " ms" << std::endl;

    ASSERT_TRUE(WaitUntilBothLeftDiscovery(
        node_a, node_b, std::max(timeout_a, timeout_b) + 2000));
    std::cout << "Both nodes left DISCOVERY " << (NowMs() - start_ms)
              << " ms after power-on: state of 0x0002 is "
              << static_cast<int>(node_a.protocol->GetState())
              << ", state of 0x7000 is "
              << static_cast<int>(node_b.protocol->GetState()) << std::endl;

    // Observation window: ten minutes of protocol time
    constexpr uint32_t kObserveMs = 600 * 1000;
    const bool one_network =
        AdvanceTime(kObserveMs, kObserveMs, 1000, 0,
                    [&]() { return IsOneNetwork(node_a, node_b); });

    EXPECT_FALSE(IsManager(node_a) && IsManager(node_b))
        << "both nodes are Network Manager, of networks 0x" << std::hex
        << node_a.protocol->GetNetworkId() << " and 0x"
        << node_b.protocol->GetNetworkId();
    EXPECT_TRUE(one_network);
}

/**
 * @brief An AUTO node that creates a network when its discovery times out
 * sends its first SYNC_BEACON in the first superframe, so a listening
 * neighbour finds the network at once (SF7, BW 125 kHz, default duty cycle
 * target).
 */
TEST_F(ColdStartTwoNetworksTests,
       AutoNodeThatCreatesNetworkSendsFirstBeaconInItsFirstSuperframe) {
    auto& creator = CreateDefaultsNode("Creator", 0x1001);
    auto& listener =
        CreateNode("Listener", 0x2002, NodeRole::NODE_ONLY, PinConfig(),
                   RadioConfig(), [](LoRaMeshProtocolConfig& config) {
                       config.setTargetDutyCycle(0.01f);
                   });
    SetLinkStatus(creator, listener, true);

    ASSERT_TRUE(StartNode(listener));
    ASSERT_TRUE(StartNode(creator));
    const uint32_t timeout_ms = GetDiscoveryTimeout(creator);
    ASSERT_TRUE(AdvanceTime(timeout_ms + 2000, timeout_ms + 2000, 10, 0,
                            [&]() { return IsManager(creator); }));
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
TEST_F(ColdStartTwoNetworksTests,
       NetworkManagerRoleNodeSendsFirstBeaconInItsFirstSuperframe) {
    auto& manager =
        CreateNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER, PinConfig(),
                   RadioConfig(), [](LoRaMeshProtocolConfig& config) {
                       config.setTargetDutyCycle(0.01f);
                   });
    auto& listener =
        CreateNode("Listener", 0x2002, NodeRole::NODE_ONLY, PinConfig(),
                   RadioConfig(), [](LoRaMeshProtocolConfig& config) {
                       config.setTargetDutyCycle(0.01f);
                   });
    SetLinkStatus(manager, listener, true);

    // The listener is on the air before the manager creates the network
    ASSERT_TRUE(StartNode(listener));
    AdvanceTime(1000, 0, 10);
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
 * @brief Share of simultaneous cold starts of two AUTO nodes with random
 * addresses that end with two Network Managers.
 */
TEST_F(ColdStartTwoNetworksTests,
       DISABLED_MeasureTwoManagersRateForRandomAddressPairs) {
    constexpr int kTrials = 100;
    std::mt19937 address_rng(test_seed_);
    std::uniform_int_distribution<uint32_t> address_dist(0x0001, 0x7FFF);
    std::vector<AddressType> used;

    int two_managers = 0;
    for (int trial = 0; trial < kTrials; ++trial) {
        AddressType addresses[2];
        for (auto& address : addresses) {
            do {
                address = static_cast<AddressType>(address_dist(address_rng));
            } while (std::find(used.begin(), used.end(), address) !=
                     used.end());
            used.push_back(address);
        }
        auto& node_a = CreateNode("A" + std::to_string(trial), addresses[0]);
        auto& node_b = CreateNode("B" + std::to_string(trial), addresses[1]);
        SetLinkStatus(node_a, node_b, true);
        ASSERT_TRUE(StartNode(node_a));
        ASSERT_TRUE(StartNode(node_b));
        const uint32_t timeout_a = GetDiscoveryTimeout(node_a);
        const uint32_t timeout_b = GetDiscoveryTimeout(node_b);

        ASSERT_TRUE(WaitUntilBothLeftDiscovery(
            node_a, node_b, std::max(timeout_a, timeout_b) + 2000));
        const bool both = IsManager(node_a) && IsManager(node_b);
        if (trial == 0) {
            TestNode& manager = IsManager(node_a) ? node_a : node_b;
            std::printf("superframe of the first manager: %u ms\n",
                        GetSuperframeDuration(manager));
        }
        two_managers += both ? 1 : 0;
        const uint32_t gap = timeout_a > timeout_b ? timeout_a - timeout_b
                                                   : timeout_b - timeout_a;
        std::printf("trial %3d: 0x%04X %5u ms, 0x%04X %5u ms, gap %4u ms: %s\n",
                    trial, addresses[0], timeout_a, addresses[1], timeout_b,
                    gap, both ? "TWO MANAGERS" : "one manager");

        ShutdownNode(node_a);
        ShutdownNode(node_b);
    }
    std::printf("seed %u: two managers in %d of %d simultaneous starts\n",
                test_seed_, two_managers, kTrials);
}

/**
 * @brief Outcome for the second node as a function of its power-on offset
 * (SF7, BW 125 kHz, default duty cycle target).
 */
TEST_F(ColdStartTwoNetworksTests,
       DISABLED_MeasureLateNodeOutcomeByPowerOnOffset) {
    constexpr uint32_t kStepMs = 5000;
    constexpr uint32_t kLastOffsetMs = 180000;

    int joins = 0;
    int second_networks = 0;
    AddressType next_address = 0x1000;
    for (uint32_t offset_ms = 0; offset_ms <= kLastOffsetMs;
         offset_ms += kStepMs) {
        const AddressType first_address = next_address++;
        const AddressType late_address = next_address++;
        auto& first = CreateDefaultsNode("First" + std::to_string(offset_ms),
                                         first_address);
        auto& late = CreateDefaultsNode("Late" + std::to_string(offset_ms),
                                        late_address);
        SetLinkStatus(first, late, true);

        ASSERT_TRUE(StartNode(first));
        const uint32_t first_timeout = GetDiscoveryTimeout(first);
        if (offset_ms > 0) {
            AdvanceTime(offset_ms, 0, 10);
        }
        ASSERT_TRUE(StartNode(late));
        const uint32_t late_timeout = GetDiscoveryTimeout(late);
        ASSERT_TRUE(WaitUntilLeftDiscovery(late, late_timeout + 2000));
        // The first node may still be in DISCOVERY for small offsets
        ASSERT_TRUE(WaitUntilLeftDiscovery(first, first_timeout + 2000));

        const bool second_network = IsManager(first) && IsManager(late);
        second_networks += second_network ? 1 : 0;
        joins += second_network ? 0 : 1;
        std::printf(
            "offset %6u ms: first timeout %5u ms, late timeout %5u ms, first "
            "state %d, late state %d: %s\n",
            offset_ms, first_timeout, late_timeout,
            static_cast<int>(first.protocol->GetState()),
            static_cast<int>(late.protocol->GetState()),
            second_network ? "SECOND NETWORK" : "one network");

        ShutdownNode(first);
        ShutdownNode(late);
    }
    std::printf("one network for %d offsets, second network for %d offsets\n",
                joins, second_networks);
}

}  // namespace test
}  // namespace loramesher
