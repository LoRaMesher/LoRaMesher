/**
 * @file versioned_beacon_network_test.cpp
 * @brief Networks formed over the sync beacon with version, layout flags and
 * configuration hash
 */

#include <gtest/gtest.h>

#include <map>
#include <vector>

#include "lora_mesh_test_fixture.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"

namespace loramesher {
namespace test {

using ProtocolState = protocols::lora_mesh::INetworkService::ProtocolState;

class VersionedBeaconNetworkTests : public LoRaMeshTestFixture {
   protected:
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

    TestNode& CreateNodeWithOrder(const std::string& name, AddressType address,
                                  NodeRole role, DataBandOrder order) {
        return CreateNode(name, address, role, PinConfig(), RadioConfig(),
                          [order](LoRaMeshProtocolConfig& config) {
                              config.setDataBandOrder(order);
                          });
    }

    /// Slots of the data band in which @p node transmits
    static std::vector<uint16_t> TxSlots(const TestNode& node) {
        std::vector<uint16_t> slots;
        for (const auto& slot : node.protocol->GetSlotTable()) {
            if (slot.type == SlotType::TX) {
                slots.push_back(slot.slot_number);
            }
        }
        return slots;
    }

    /**
     * Every node lays the data band out in @p order, owns its data slots
     * and no slot has two transmitters.
     */
    void ExpectOneLayout(const std::vector<TestNode*>& nodes,
                         DataBandOrder order) {
        std::map<uint16_t, AddressType> owner;
        for (const TestNode* node : nodes) {
            EXPECT_EQ(node->protocol->GetDataBandOrderInUse(), order)
                << node->name;
            const auto slots = TxSlots(*node);
            EXPECT_EQ(slots.size(), 2u) << node->name;
            for (uint16_t slot : slots) {
                const auto [it, inserted] = owner.emplace(slot, node->address);
                EXPECT_TRUE(inserted)
                    << "slot " << slot << " has two transmitters: 0x"
                    << std::hex << it->second << " and 0x" << node->address;
            }
        }
    }

    /// Manager and two members in reach of each other, all joined
    std::vector<TestNode*> FormStar(DataBandOrder manager_order,
                                    DataBandOrder member_order) {
        auto& manager = CreateNodeWithOrder(
            "Manager", 0x1001, NodeRole::NETWORK_MANAGER, manager_order);
        auto& first = CreateNodeWithOrder("First", 0x1002, NodeRole::NODE_ONLY,
                                          member_order);
        auto& second = CreateNodeWithOrder("Second", 0x1003,
                                           NodeRole::NODE_ONLY, member_order);
        SetLinkStatus(manager, first, true);
        SetLinkStatus(manager, second, true);
        SetLinkStatus(first, second, true);
        StartUntilManager(manager);
        EXPECT_TRUE(StartNode(first));
        EXPECT_TRUE(WaitUntilJoined(first, manager)) << "first did not join";
        EXPECT_TRUE(StartNode(second));
        EXPECT_TRUE(WaitUntilJoined(second, manager)) << "second did not join";
        // Two more superframes so every node holds the final node count
        AdvanceTime(GetSuperframeDuration(manager) * 2);
        return {&manager, &first, &second};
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
 * @brief Manager, relay and leaf in a line form a network, the relay forwards
 * the beacons with their type and data crosses both hops
 */
TEST_F(VersionedBeaconNetworkTests, LineNetworkFormsAndDelivers) {
    auto& manager = CreateNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& relay = CreateNode("Relay", 0x1002, NodeRole::NODE_ONLY);
    auto& leaf = CreateNode("Leaf", 0x1003, NodeRole::NODE_ONLY);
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
 * @brief Members configured for the ascending data band join a manager that
 * announces the interleaved one and lay their slots out as the manager does
 */
TEST_F(VersionedBeaconNetworkTests,
       AscendingMembersFollowAnInterleavedManager) {
    const auto nodes =
        FormStar(DataBandOrder::INTERLEAVED, DataBandOrder::ASCENDING);
    ExpectOneLayout(nodes, DataBandOrder::INTERLEAVED);
    for (const TestNode* node : nodes) {
        EXPECT_EQ(node->protocol->GetIncompatibleBeaconCount(), 0u);
    }
    ExpectDelivery(*nodes[1], *nodes[0]);
    ExpectDelivery(*nodes[0], *nodes[2]);
}

/**
 * @brief The reverse: members configured for the interleaved data band
 * follow a manager that announces the ascending one
 */
TEST_F(VersionedBeaconNetworkTests,
       InterleavedMembersFollowAnAscendingManager) {
    const auto nodes =
        FormStar(DataBandOrder::ASCENDING, DataBandOrder::INTERLEAVED);
    ExpectOneLayout(nodes, DataBandOrder::ASCENDING);
    ExpectDelivery(*nodes[2], *nodes[0]);
}

/**
 * @brief The two orders give different slot owners in a network of three, so
 * the two tests above compare layouts that differ
 */
TEST_F(VersionedBeaconNetworkTests, TheTwoOrdersGiveDifferentSlotOwners) {
    SlotConfig ascending;
    SlotConfig interleaved;
    interleaved.data_band_order = DataBandOrder::INTERLEAVED;
    ASSERT_EQ(ascending.default_data_slots, 2);
    EXPECT_NE(DataSlotControlIndex(ascending, 3, 1),
              DataSlotControlIndex(interleaved, 3, 1));
}

/**
 * @brief A relay forwards the beacon with the layout flag of the manager, and
 * the leaf behind it follows the announced order
 */
TEST_F(VersionedBeaconNetworkTests, RelayedBeaconKeepsTheDataBandFlag) {
    auto& manager =
        CreateNodeWithOrder("Manager", 0x1001, NodeRole::NETWORK_MANAGER,
                            DataBandOrder::INTERLEAVED);
    auto& relay = CreateNodeWithOrder("Relay", 0x1002, NodeRole::NODE_ONLY,
                                      DataBandOrder::ASCENDING);
    auto& leaf = CreateNodeWithOrder("Leaf", 0x1003, NodeRole::NODE_ONLY,
                                     DataBandOrder::ASCENDING);
    SetLinkStatus(manager, relay, true);
    SetLinkStatus(relay, leaf, true);
    SetLinkStatus(manager, leaf, false);

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(relay));
    ASSERT_TRUE(WaitUntilJoined(relay, manager)) << "relay did not join";
    ASSERT_TRUE(StartNode(leaf));
    ASSERT_TRUE(WaitUntilJoined(leaf, manager)) << "leaf did not join";
    AdvanceTime(GetSuperframeDuration(manager) * 2);

    size_t relayed = 0;
    for (const auto& frame : virtual_network_.GetSentMessages(relay.address)) {
        if (frame.size() > 6 && frame[4] == 0x41) {
            ++relayed;
            EXPECT_EQ(wire::GetLayoutFlags(frame[6]),
                      wire::kLayoutFlagDataBandOrder);
        }
    }
    EXPECT_GT(relayed, 0u);
    ExpectOneLayout({&manager, &relay, &leaf}, DataBandOrder::INTERLEAVED);
    ExpectDelivery(leaf, manager);
}

/**
 * @brief A node with another slot configuration reports the hash and stays
 * out
 */
TEST_F(VersionedBeaconNetworkTests, OtherSlotConfigurationIsRefusedByHash) {
    auto& manager = CreateNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& node =
        CreateNode("OtherConfig", 0x1002, NodeRole::NODE_ONLY, PinConfig(),
                   RadioConfig(), [](LoRaMeshProtocolConfig& config) {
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
