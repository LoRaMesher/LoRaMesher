/**
 * @file data_band_order_follow_test.cpp
 * @brief The data band order a member follows, across a warm restart, a deep
 * sleep and a restart of the manager with another order
 */

#include <gtest/gtest.h>

#include <map>
#include <vector>

#include "node_reboot_fixture.hpp"

namespace loramesher {
namespace test {

class DataBandOrderFollowTest : public NodeRebootFixture {
   protected:
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

    /**
     * Every node that is awake lays the data band out in @p order and no
     * slot has two transmitters.
     */
    void ExpectOneLayout(const std::vector<TestNode*>& nodes,
                         DataBandOrder order) {
        std::map<uint16_t, AddressType> owner;
        for (const TestNode* node : nodes) {
            if (!node->protocol) {
                continue;
            }
            EXPECT_EQ(node->protocol->GetDataBandOrderInUse(), order)
                << node->name;
            size_t tx_slots = 0;
            for (const auto& slot : node->protocol->GetSlotTable()) {
                if (slot.type != SlotType::TX) {
                    continue;
                }
                ++tx_slots;
                const auto [it, inserted] =
                    owner.emplace(slot.slot_number, node->address);
                EXPECT_TRUE(inserted)
                    << "slot " << slot.slot_number
                    << " has two transmitters: 0x" << std::hex << it->second
                    << " and 0x" << node->address;
            }
            EXPECT_EQ(tx_slots, 2u) << node->name;
        }
    }

    NetworkSpec StarOfThree() {
        NetworkSpec spec;
        spec.topology = Topology::kFullMesh;
        spec.node_count = 3;
        spec.member_role = NodeRole::NODE_ONLY;
        return spec;
    }
};

/**
 * A member that restarts with its saved state lays the data band out in the
 * order it followed before any beacon is heard again, whatever it is
 * configured with.
 */
TEST_F(DataBandOrderFollowTest, WarmRestartKeepsTheFollowedOrder) {
    NetworkSpec spec = StarOfThree();
    spec.manager_data_band_order = DataBandOrder::INTERLEAVED;
    auto nodes = BuildNetwork(spec);
    ASSERT_NO_FATAL_FAILURE(StartAndFormNetwork(nodes));
    TestNode& manager = *nodes.front();
    TestNode& member = *nodes.back();
    AdvanceTime(superframe_ms_ * 2);
    ExpectOneLayout(nodes, DataBandOrder::INTERLEAVED);

    // The member comes back out of reach of every other node
    ASSERT_TRUE(SaveNodeState(member));
    ShutdownNode(member);
    for (auto* other : nodes) {
        if (other != &member) {
            SetLinkStatus(member, *other, false);
        }
    }
    AdvanceTime(superframe_ms_);
    ASSERT_TRUE(BootNode(member));
    EXPECT_EQ(member.protocol->GetDataBandOrderInUse(),
              DataBandOrder::INTERLEAVED);

    for (auto* other : nodes) {
        if (other != &member) {
            SetLinkStatus(member, *other, true);
        }
    }
    ASSERT_TRUE(WaitForHealthyNetwork(
        nodes, manager.address, RecoveryBudgetMs(nodes), formed_network_id_))
        << DescribeNetwork(nodes);
    AdvanceTime(superframe_ms_ * 2);
    ExpectOneLayout(nodes, DataBandOrder::INTERLEAVED);
}

/**
 * The order of a network changes only when its manager starts with another
 * configuration. Every member takes the new order from the first beacon it
 * follows and lays out that superframe with it.
 */
TEST_F(DataBandOrderFollowTest, ManagerRestartWithAnotherOrderMovesTheMembers) {
    NetworkSpec spec = StarOfThree();
    auto nodes = BuildNetwork(spec);
    ASSERT_NO_FATAL_FAILURE(StartAndFormNetwork(nodes));
    TestNode& manager = *nodes.front();
    AdvanceTime(superframe_ms_ * 2);
    ExpectOneLayout(nodes, DataBandOrder::ASCENDING);

    spec_.manager_data_band_order = DataBandOrder::INTERLEAVED;
    ASSERT_NO_FATAL_FAILURE(RebootNode(manager, superframe_ms_ * 2, true));
    ASSERT_TRUE(WaitForHealthyNetwork(
        nodes, manager.address, RecoveryBudgetMs(nodes), formed_network_id_))
        << DescribeNetwork(nodes);
    AdvanceTime(superframe_ms_ * 3);
    ExpectOneLayout(nodes, DataBandOrder::INTERLEAVED);
    EXPECT_EQ(ExpectDataFlows(*nodes.back(), manager, 3), 3u);
}

/**
 * Members that deep-sleep every superframe resume with the order they
 * followed and keep their slots apart from the others.
 */
TEST_F(DataBandOrderFollowTest, DeepSleepResumeKeepsTheFollowedOrder) {
    NetworkSpec spec = StarOfThree();
    spec.topology = Topology::kStar;
    spec.manager_data_band_order = DataBandOrder::INTERLEAVED;
    power::DeepSleepPolicy policy;
    policy.enabled = true;
    policy.min_sleep_ms = 1000;
    policy.boot_time_ms = 100;
    policy.clock_drift_ppm = 2000;
    spec.member_deep_sleep = policy;
    auto nodes = BuildNetwork(spec);
    ASSERT_NO_FATAL_FAILURE(StartAndFormNetwork(nodes));
    TestNode& manager = *nodes.front();

    // Several sleeps, then look at the tables whenever every node is awake
    size_t looks = 0;
    const uint32_t budget = superframe_ms_ * 12;
    AdvanceTime(budget, budget, kStepMs, 0, [&]() {
        for (size_t i = 1; i < nodes.size(); ++i) {
            if (CountOf(resumed_boots_, nodes[i]->address) < 3) {
                return false;
            }
        }
        for (auto* node : nodes) {
            if (!node->protocol) {
                return false;
            }
        }
        ++looks;
        ExpectOneLayout(nodes, DataBandOrder::INTERLEAVED);
        return looks >= 3;
    });
    EXPECT_GE(looks, 3u) << DescribeNetwork(nodes);
    for (size_t i = 1; i < nodes.size(); ++i) {
        EXPECT_EQ(CountOf(fallback_boots_, nodes[i]->address), 0u)
            << nodes[i]->name << " rejoined instead of resuming";
    }
    EXPECT_EQ(ExpectDataFlows(manager, *nodes.back(), 2), 2u);
}

}  // namespace test
}  // namespace loramesher
