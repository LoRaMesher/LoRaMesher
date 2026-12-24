/**
 * @file versioned_beacon_network_test.cpp
 * @brief Networks of nodes that speak the versioned sync beacon
 */

#include <gtest/gtest.h>

#include <vector>

#include "lora_mesh_test_fixture.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"

namespace loramesher {
namespace test {

using ProtocolState = protocols::lora_mesh::INetworkService::ProtocolState;

class VersionedBeaconNetworkTests : public LoRaMeshTestFixture {
   protected:
    static void EnableVersionedBeacon(LoRaMeshProtocolConfig& config) {
        config.setVersionedBeacon(true);
    }

    TestNode& CreateVersionedNode(const std::string& name, AddressType address,
                                  NodeRole role) {
        return CreateNode(name, address, role, PinConfig(), RadioConfig(),
                          EnableVersionedBeacon);
    }

    void StartUntilManager(TestNode& node) {
        ASSERT_TRUE(StartNode(node));
        uint32_t timeout = GetDiscoveryTimeout(node) * 2 + 500;
        ASSERT_TRUE(AdvanceTime(timeout, timeout, 15, 0,
                                [&]() {
                                    return node.protocol->GetState() ==
                                           ProtocolState::NETWORK_MANAGER;
                                }))
            << node.name << " did not become network manager";
    }

    bool WaitUntilJoined(TestNode& node, TestNode& manager) {
        uint32_t timeout = GetDiscoveryTimeout(node) * 4 +
                           GetSuperframeDuration(manager) * 6 + 2000;
        return AdvanceTime(timeout, timeout, 15, 0, [&]() {
            return node.protocol->GetState() ==
                       ProtocolState::NORMAL_OPERATION &&
                   node.protocol->GetNetworkManager() == manager.address;
        });
    }

    void ExpectDelivery(TestNode& from, TestNode& to) {
        to.received_messages.clear();
        uint32_t ready_timeout = GetSuperframeDuration(from) * 4 + 2000;
        ASSERT_TRUE(
            AdvanceTime(ready_timeout, ready_timeout, 15, 0,
                        [&]() {
                            return static_cast<bool>(
                                from.protocol->IsReadyToSend(to.address));
                        }))
            << from.name << " never became ready to send to " << to.name;
        ASSERT_TRUE(SendMessage(from, to, {0xC0, 0xFF, 0xEE}));
        uint32_t timeout = GetSuperframeDuration(from) * 4 + 2000;
        EXPECT_TRUE(AdvanceTime(
            timeout, timeout, 15, 0,
            [&]() { return HasReceivedMessageFrom(to, from.address); }))
            << to.name << " did not receive data from " << from.name;
    }

    /// Type bytes of the sync beacons a node sent
    std::vector<uint8_t> SentBeaconTypes(const TestNode& node) {
        std::vector<uint8_t> types;
        for (const auto& frame :
             virtual_network_.GetSentMessages(node.address)) {
            if (frame.size() > 4 && (frame[4] == 0x41 || frame[4] == 0x46)) {
                types.push_back(frame[4]);
            }
        }
        return types;
    }
};

/**
 * @brief Manager, relay and leaf in a line form a network over versioned
 * beacons, the relay forwards them and data crosses both hops
 */
TEST_F(VersionedBeaconNetworkTests, LineNetworkFormsAndDelivers) {
    auto& manager =
        CreateVersionedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& relay = CreateVersionedNode("Relay", 0x1002, NodeRole::NODE_ONLY);
    auto& leaf = CreateVersionedNode("Leaf", 0x1003, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, relay, true);
    SetLinkStatus(relay, leaf, true);
    SetLinkStatus(manager, leaf, false);

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(relay));
    ASSERT_TRUE(WaitUntilJoined(relay, manager)) << "relay did not join";
    ASSERT_TRUE(StartNode(leaf));
    ASSERT_TRUE(WaitUntilJoined(leaf, manager)) << "leaf did not join";

    ExpectDelivery(leaf, manager);
    ExpectDelivery(manager, leaf);

    const auto manager_beacons = SentBeaconTypes(manager);
    const auto relay_beacons = SentBeaconTypes(relay);
    ASSERT_FALSE(manager_beacons.empty());
    ASSERT_FALSE(relay_beacons.empty());
    for (uint8_t type : manager_beacons) {
        EXPECT_EQ(type, 0x41);
    }
    for (uint8_t type : relay_beacons) {
        EXPECT_EQ(type, 0x41);
    }
    EXPECT_EQ(manager.protocol->GetIncompatibleBeaconCount(), 0u);
    EXPECT_EQ(leaf.protocol->GetIncompatibleBeaconCount(), 0u);
}

/**
 * @brief A node with the versioned beacon and a manager without it do not
 * join each other, and the node reports the network it hears
 */
TEST_F(VersionedBeaconNetworkTests,
       VersionedNodeStaysOutOfAnUnversionedNetwork) {
    auto& manager = CreateManagerNode("LegacyManager", 0x1001);
    auto& node =
        CreateVersionedNode("VersionedNode", 0x1002, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, node, true);

    std::vector<wire::IncompatibleNetwork> reports;
    node.protocol->SetIncompatibleNetworkCallback(
        [&](const wire::IncompatibleNetwork& info) {
            reports.push_back(info);
        });

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(node));
    EXPECT_FALSE(WaitUntilJoined(node, manager));

    EXPECT_EQ(node.protocol->GetState(), ProtocolState::DISCOVERY);
    EXPECT_GT(node.protocol->GetIncompatibleBeaconCount(), 0u);
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_EQ(reports[0].reason, wire::BeaconRefusal::kLegacyFormat);
    EXPECT_EQ(reports[0].network_manager, manager.address);
    EXPECT_EQ(manager.protocol->GetNetworkNodes().size(), 0u);
}

/**
 * @brief A node with another slot configuration reports the hash and stays
 * out
 */
TEST_F(VersionedBeaconNetworkTests, OtherSlotConfigurationIsRefusedByHash) {
    auto& manager =
        CreateVersionedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& node =
        CreateNode("OtherConfig", 0x1002, NodeRole::NODE_ONLY, PinConfig(),
                   RadioConfig(), [](LoRaMeshProtocolConfig& config) {
                       config.setVersionedBeacon(true);
                       SlotConfig slots = config.getSlotConfig();
                       slots.discovery_slots_per_hop++;
                       config.setSlotConfig(slots);
                   });
    SetLinkStatus(manager, node, true);

    std::vector<wire::IncompatibleNetwork> reports;
    node.protocol->SetIncompatibleNetworkCallback(
        [&](const wire::IncompatibleNetwork& info) {
            reports.push_back(info);
        });

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(node));
    EXPECT_FALSE(WaitUntilJoined(node, manager));
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_EQ(reports[0].reason, wire::BeaconRefusal::kConfigHash);
    EXPECT_EQ(reports[0].network_id, manager.protocol->GetNetworkId());
}

}  // namespace test
}  // namespace loramesher
