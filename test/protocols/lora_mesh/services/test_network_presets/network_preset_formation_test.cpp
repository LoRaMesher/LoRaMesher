/**
 * @file network_preset_formation_test.cpp
 * @brief Networks built from each preset form and deliver messages
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "../test_routing/routing_test_fixture.hpp"
#include "types/configurations/network_preset.hpp"

namespace loramesher {
namespace test {

/**
 * @brief Three nodes in a line, all configured from the same preset
 *
 * Topology: N1(NM) <-> N2 <-> N3
 */
class NetworkPresetFormationTests
    : public RoutingTestFixture,
      public ::testing::WithParamInterface<NetworkPreset> {
   protected:
    /// Step of the virtual clock (ms)
    uint32_t step_ms_ = 15;

    TestNode& CreatePresetNode(const std::string& name, AddressType address,
                               NodeRole role,
                               const NetworkPresetConfig& preset) {
        return CreateNode(
            name, address, role, PinConfig(), preset.radio,
            [preset](LoRaMeshProtocolConfig& config) {
                LoRaMeshProtocolConfig from_preset = preset.protocol;
                from_preset.setNodeAddress(config.getNodeAddress());
                from_preset.setNodeRole(config.getNodeRole());
                config = from_preset;
            });
    }

    bool WaitUntil(uint32_t budget_ms, std::function<bool()> condition) {
        return AdvanceTime(budget_ms, budget_ms, step_ms_, 0,
                           std::move(condition));
    }

    static size_t AwakeSlots(TestNode& node) {
        const auto table = node.protocol->GetSlotTable();
        return static_cast<size_t>(
            std::count_if(table.begin(), table.end(), [](const auto& slot) {
                return slot.type != types::protocols::lora_mesh::
                                        SlotAllocation::SlotType::SLEEP;
            }));
    }
};

TEST_P(NetworkPresetFormationTests, ThreeNodeLineFormsAndDelivers) {
    const NetworkPresetConfig preset = NetworkPresetConfig::Create(GetParam());
    ASSERT_EQ(preset.Validate(), "");
    // 3 nodes, 2 hops deep, and the leaf hears its parent only
    const NetworkFigures figures = preset.Estimate(3, 2, 1);
    step_ms_ = std::clamp<uint32_t>(figures.slot_duration_ms / 10, 15, 100);

    auto& node1 =
        CreatePresetNode("Node1", 0x1000, NodeRole::NETWORK_MANAGER, preset);
    auto& node2 =
        CreatePresetNode("Node2", 0x1001, NodeRole::NODE_ONLY, preset);
    auto& node3 =
        CreatePresetNode("Node3", 0x1002, NodeRole::NODE_ONLY, preset);
    SetLinkStatus(node1, node2, true);
    SetLinkStatus(node2, node3, true);

    std::vector<TestNode*> nodes = {&node1, &node2, &node3};
    for (auto* node : nodes) {
        ASSERT_TRUE(StartNode(*node)) << "Failed to start " << node->name;
    }

    using ProtocolState = protocols::lora_mesh::INetworkService::ProtocolState;
    ASSERT_TRUE(WaitUntil(figures.superframe_ms * 12, [&]() {
        return node1.protocol->GetState() == ProtocolState::NETWORK_MANAGER &&
               node2.protocol->GetState() == ProtocolState::NORMAL_OPERATION &&
               node3.protocol->GetState() == ProtocolState::NORMAL_OPERATION;
    })) << "Network formation failed";

    ASSERT_TRUE(WaitUntil(figures.superframe_ms * 12, [&]() {
        return GetHopCount(node1, node3.address) == 2 &&
               GetHopCount(node3, node1.address) == 2 &&
               node3.protocol->GetSlotTable().size() ==
                   node1.protocol->GetSlotTable().size();
    })) << "Routes did not converge";
    WaitUntil(figures.superframe_ms * 2, []() { return false; });

    // The live network runs the superframe the preset documents. The radio
    // of this fixture rounds the time on air up to a whole millisecond, which
    // can add one slot to the superframe.
    EXPECT_EQ(GetSlotDuration(node1), figures.slot_duration_ms);
    const size_t live_slots = node1.protocol->GetSlotTable().size();
    EXPECT_GE(live_slots, figures.superframe_slots);
    EXPECT_LE(live_slots, figures.superframe_slots + 1U);
    EXPECT_EQ(node3.protocol->GetSlotTable().size(), live_slots);
    EXPECT_EQ(AwakeSlots(node3),
              static_cast<size_t>(std::lround(figures.radio_on_fraction *
                                              figures.superframe_slots)));

    const std::vector<uint8_t> reading = {0x01, 0x02, 0x03, 0x04};
    ASSERT_TRUE(SendMessage(node3, node1, reading));
    EXPECT_TRUE(WaitUntil(figures.superframe_ms * 4, [&]() {
        return HasReceivedMessageFrom(node1, node3.address, MessageType::DATA);
    })) << "The manager did not receive the message of the leaf";

    const std::vector<uint8_t> command = {0xC0, 0xFF, 0xEE};
    ASSERT_TRUE(SendMessage(node1, node3, command));
    EXPECT_TRUE(WaitUntil(figures.superframe_ms * 4, [&]() {
        return HasReceivedMessageFrom(node3, node1.address, MessageType::DATA);
    })) << "The leaf did not receive the message of the manager";

    // The largest payload the preset documents is accepted, one more is not
    std::vector<uint8_t> largest(figures.max_payload_bytes, 0xAB);
    EXPECT_TRUE(node1.protocol->SendData(node3.address, largest).IsSuccess());
    largest.push_back(0xAB);
    EXPECT_FALSE(node1.protocol->SendData(node3.address, largest).IsSuccess());
}

INSTANTIATE_TEST_SUITE_P(
    AllPresets, NetworkPresetFormationTests,
    ::testing::Values(NetworkPreset::BALANCED, NetworkPreset::BATTERY_SENSOR,
                      NetworkPreset::LOW_LATENCY,
                      NetworkPreset::HIGH_THROUGHPUT, NetworkPreset::LONG_RANGE,
                      NetworkPreset::LARGE_NETWORK),
    [](const ::testing::TestParamInfo<NetworkPreset>& info) {
        return std::string(NetworkPresetName(info.param));
    });

}  // namespace test
}  // namespace loramesher
