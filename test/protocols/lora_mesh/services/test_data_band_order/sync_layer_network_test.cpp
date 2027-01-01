/**
 * @file sync_layer_network_test.cpp
 * @brief Sync band layer of a node that has lost its route to the manager
 *
 * A ring of six loses the link between nodes 1 and 2. Node 2 was two hops
 * from the manager and is four hops away afterwards, behind node 3. The
 * test watches node 2 for 150 superframes: the layer it counts itself in,
 * the sync beacons it misses and whether it leaves the network. Prints one
 * `[LAYER]` line.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>

#include "data_band_bench_fixture.hpp"

namespace loramesher {
namespace test {

class SyncLayerNetworkTest : public DataBandBenchFixture {
   protected:
    static constexpr int kNodes = 6;
    static constexpr int kSuperframes = 150;
    /// Superframes node 2 gets to notice that its neighbour is gone
    static constexpr int kSettleSuperframes = 40;

    void SetUp() override {
        RoutingTestFixture::SetUp();
        UseTestSeed(GetParam().seed);
    }

    /// A ring of six nodes whose largest packet is @p packet_size bytes
    void BuildRing(uint8_t packet_size) {
        scenario_ = "sync-layer";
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

TEST_P(SyncLayerNetworkTest, NodeBehindACutLinkKeepsItsBeacon) {
    const int packet_size = std::atoi(GetParam().variant.name);
    BuildRing(static_cast<uint8_t>(packet_size));
    ASSERT_TRUE(FormNaturally()) << "network did not form";
    RunSuperframes(6);
    ASSERT_EQ(Net(2)->GetHopDistanceToNM(), 2);

    Link(1, 2, false);
    int out_of_network = 0;
    int missed_in_a_row = 0;
    int wrong_layer = 0;
    for (int superframe = 0; superframe < kSuperframes; superframe++) {
        RunSuperframes(1);
        out_of_network += InNetwork(2) ? 0 : 1;
        if (superframe >= kSettleSuperframes) {
            missed_in_a_row = std::max<int>(missed_in_a_row,
                                            Net(2)->GetMissedSyncBeaconCount());
            wrong_layer += Net(2)->GetHopDistanceToNM() == 4 ? 0 : 1;
        }
    }
    printf(
        "[LAYER] packet=%d seed=%u superframe_ms=%u "
        "superframes_out_of_network=%d most_beacons_missed_in_a_row=%d "
        "superframes_in_a_wrong_layer=%d layer_at_end=%u\n",
        packet_size, GetParam().seed, SuperframeMs(), out_of_network,
        missed_in_a_row, wrong_layer, Net(2)->GetHopDistanceToNM());
    fflush(stdout);

    EXPECT_EQ(out_of_network, 0) << "node 2 left the network";
    EXPECT_LE(missed_in_a_row, 1);
    EXPECT_EQ(wrong_layer, 0);
    EXPECT_EQ(ManagerCount(), 1);
}

INSTANTIATE_TEST_SUITE_P(Rings, SyncLayerNetworkTest,
                         ::testing::Values(BenchParam{{"106", false}, 3},
                                           BenchParam{{"170", false}, 5},
                                           BenchParam{{"85", false}, 7},
                                           BenchParam{{"255", false}, 1}),
                         BenchParamName);

}  // namespace test
}  // namespace loramesher
