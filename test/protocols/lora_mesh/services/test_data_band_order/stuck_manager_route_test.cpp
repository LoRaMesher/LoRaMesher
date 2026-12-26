/**
 * @file stuck_manager_route_test.cpp
 * @brief A ring of six loses one link next to the manager
 *
 * Node 3 sits opposite the manager, with a route of three hops on either
 * side. The link between nodes 1 and 2 is cut, so node 2 can only reach the
 * manager the long way round, through node 3. The test waits for node 2 to
 * hold that route and prints one `[STUCK]` line. Each case names the largest
 * packet of the network and the seed: in these four node 3 holds its route
 * through node 2 when the link is cut.
 */

#include <gtest/gtest.h>

#include <cstdlib>

#include "data_band_bench_fixture.hpp"

namespace loramesher {
namespace test {

class StuckManagerRouteTest : public DataBandBenchFixture {
   protected:
    static constexpr int kNodes = 6;
    /// Superframes node 2 gets to find the way round
    static constexpr int kBudgetSuperframes = 150;

    void SetUp() override {
        RoutingTestFixture::SetUp();
        UseTestSeed(GetParam().seed);
    }

    /// A ring of six nodes whose largest packet is @p packet_size bytes
    void BuildRing(uint8_t packet_size) {
        scenario_ = "stuck-manager-route";
        auto customizer = [packet_size](LoRaMeshProtocolConfig& config) {
            config.setMaxHops(kNodes);
            config.setMaxPacketSize(packet_size);
        };
        for (int i = 0; i < kNodes; i++) {
            CreateNode("N" + std::to_string(i),
                       static_cast<AddressType>(kBaseAddress + i),
                       i == 0 ? NodeRole::NETWORK_MANAGER : NodeRole::NODE_ONLY,
                       PinConfig(), RadioConfig(), customizer);
            net_.push_back(nodes_.back().get());
        }
        receptions_.assign(kNodes, {});
        for (int i = 0; i < kNodes; i++) {
            InstallReceiveCallback(i);
            for (int j = i + 1; j < kNodes; j++) {
                SetLinkStatus(*net_[i], *net_[j], false);
            }
        }
        for (const auto& edge : RingEdges(kNodes)) {
            Link(edge.first, edge.second, true);
        }
    }
};

TEST_P(StuckManagerRouteTest, NodeBehindACutLinkFindsTheWayRound) {
    const int packet_size = std::atoi(GetParam().variant.name);
    BuildRing(static_cast<uint8_t>(packet_size));
    ASSERT_TRUE(FormNaturally()) << "network did not form";
    RunSuperframes(6);
    const AddressType manager = net_[0]->address;
    const AddressType node3_before = GetNextHop(*net_[3], manager);

    Link(1, 2, false);
    int found = -1;
    for (int superframe = 0; superframe <= kBudgetSuperframes; superframe++) {
        if (GetNextHop(*net_[2], manager) == net_[3]->address &&
            GetHopCount(*net_[2], manager) == 4) {
            found = superframe;
            break;
        }
        RunSuperframes(1);
    }
    printf(
        "[STUCK] packet=%d entries_per_frame=%zu seed=%u superframe_ms=%u "
        "node3_next_before=0x%04X node3_next=0x%04X node2_next=0x%04X "
        "node2_route_after=%d\n",
        packet_size, Net(0)->ComputeBroadcastSliceCapacity(), GetParam().seed,
        SuperframeMs(), node3_before, GetNextHop(*net_[3], manager),
        GetNextHop(*net_[2], manager), found);
    fflush(stdout);

    EXPECT_GE(found, 0) << "node 2 holds no route to the manager";
    EXPECT_EQ(GetNextHop(*net_[3], manager), net_[4]->address);
    EXPECT_EQ(ManagerCount(), 1);
}

INSTANTIATE_TEST_SUITE_P(Rings, StuckManagerRouteTest,
                         ::testing::Values(BenchParam{{"106", false}, 3},
                                           BenchParam{{"140", false}, 3},
                                           BenchParam{{"170", false}, 5},
                                           BenchParam{{"200", false}, 5}),
                         BenchParamName);

}  // namespace test
}  // namespace loramesher
