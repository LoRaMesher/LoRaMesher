/**
 * @file partition_heal_test.cpp
 * @brief Two halves of one network that both have a manager become one
 *        network again
 *
 * A line of six nodes forms under node 0. The link between nodes 2 and 3 is
 * cut, the far half elects a manager of its own under the same network id,
 * and the link comes back. The test prints one `[HEAL]` line per seed with
 * the superframes each step took.
 */

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "data_band_bench_fixture.hpp"

namespace loramesher {
namespace test {

class SplitNetworkHealTest : public DataBandBenchFixture {
   protected:
    void SetUp() override {
        RoutingTestFixture::SetUp();
        UseTestSeed(GetParam().seed);
    }

    /// Node 0 has the NETWORK_MANAGER role, every other node can be elected
    void BuildLine(int n) {
        scenario_ = "partition-heal";
        auto customizer = [n](LoRaMeshProtocolConfig& config) {
            if (n > config.getMaxHops()) {
                config.setMaxHops(static_cast<uint8_t>(n));
            }
        };
        for (int i = 0; i < n; i++) {
            CreateNode("N" + std::to_string(i),
                       static_cast<AddressType>(kBaseAddress + i),
                       i == 0 ? NodeRole::NETWORK_MANAGER : NodeRole::AUTO,
                       PinConfig(), RadioConfig(), customizer);
            net_.push_back(nodes_.back().get());
        }
        receptions_.assign(n, {});
        for (int i = 0; i < n; i++) {
            InstallReceiveCallback(i);
            for (int j = i + 1; j < n; j++) {
                SetLinkStatus(*net_[i], *net_[j], false);
            }
        }
        for (const auto& edge : LineEdges(n)) {
            Link(edge.first, edge.second, true);
        }
    }

    /// Every node is in a network and follows the manager with @p address
    bool AllFollow(AddressType address) {
        for (int i = 0; i < Size(); i++) {
            if (!InNetwork(i) ||
                Net(i)->GetNetworkManagerAddress() != address) {
                return false;
            }
        }
        return true;
    }

    /// Start the nodes from the manager outwards, each one once the node
    /// before it follows the manager
    bool FormAlongTheLine() {
        const AddressType manager = net_[0]->address;
        for (int i = 0; i < Size(); i++) {
            if (!StartNode(*net_[i])) {
                return false;
            }
            const bool joined = RunUntil(60, [this, i, manager]() {
                return InNetwork(i) &&
                       Net(i)->GetNetworkManagerAddress() == manager;
            });
            if (!joined) {
                return false;
            }
        }
        formed_at_ms_ = Now();
        return true;
    }

    uint32_t SuperframesSince(uint32_t start_ms) {
        return (Now() - start_ms) / SuperframeMs();
    }
};

TEST_P(SplitNetworkHealTest, TwoHalvesFallBackToOneManager) {
    BuildLine(6);
    ASSERT_TRUE(FormAlongTheLine());
    ASSERT_EQ(ManagerCount(), 1);
    const AddressType first_manager = net_[0]->address;
    ASSERT_TRUE(RunUntil(40, [&]() { return AllFollow(first_manager); }));
    const uint16_t network_id = Net(0)->GetNetworkId();

    // The far half loses the manager and elects one of its own
    Link(2, 3, false);
    const uint32_t cut_at = Now();
    const bool split = RunUntil(
        120, [&]() { return ManagerCount() == 2 && MemberCount() == Size(); });
    const uint32_t split_superframes = SuperframesSince(cut_at);
    ASSERT_TRUE(split) << "the far half elected no manager";
    for (int i = 0; i < Size(); i++) {
        EXPECT_EQ(Net(i)->GetNetworkId(), network_id) << "node " << i;
    }
    RunSuperframes(3);
    ASSERT_EQ(ManagerCount(), 2);

    // The halves hear each other again
    Link(2, 3, true);
    const uint32_t joined_at = Now();
    const bool healed =
        RunUntil(150, [&]() { return AllFollow(first_manager); });
    const uint32_t heal_superframes = SuperframesSince(joined_at);

    printf(
        "[HEAL] seed=%u split_after_superframes=%u healed=%d "
        "heal_after_superframes=%u managers=%d in_network=%d\n",
        GetParam().seed, split_superframes, healed ? 1 : 0, heal_superframes,
        ManagerCount(), MemberCount());
    fflush(stdout);

    EXPECT_TRUE(healed) << "two managers of one network stayed";
    EXPECT_EQ(ManagerCount(), 1);
    EXPECT_EQ(MemberCount(), Size());
    EXPECT_EQ(net_[0]->protocol->GetState(), ProtocolState::NETWORK_MANAGER)
        << "the manager with the NETWORK_MANAGER role yielded";
}

INSTANTIATE_TEST_SUITE_P(Seeds, SplitNetworkHealTest,
                         ::testing::Values(BenchParam{{"off", false}, 42},
                                           BenchParam{{"off", false}, 7},
                                           BenchParam{{"off", false}, 3}),
                         BenchParamName);

}  // namespace test
}  // namespace loramesher
