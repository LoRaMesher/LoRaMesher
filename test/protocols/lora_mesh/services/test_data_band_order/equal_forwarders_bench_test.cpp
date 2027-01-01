/**
 * @file equal_forwarders_bench_test.cpp
 * @brief A node behind two forwarders of the same layer, by the number of
 *        sync beacon subslots
 *
 * In a ring of six, node 3 hears the sync beacon from nodes 2 and 4, which
 * both forward it in the sync slots of layer 2 and do not hear each other.
 * The network forms by itself and runs 60 superframes. The bench counts
 * what node 3 sees and prints one `[EQUAL-FWD]` line per case: 10 seeds
 * each for 5, 2 and 1 subslots with the default node limit of 50, and for
 * 1 subslot with a limit of 16 nodes.
 */

#include <gtest/gtest.h>

#include <cstdlib>
#include <string>
#include <vector>

#include "data_band_bench_fixture.hpp"

namespace loramesher {
namespace test {

class EqualForwardersBench : public DataBandBenchFixture {
   protected:
    void SetUp() override {
        RoutingTestFixture::SetUp();
        UseTestSeed(GetParam().seed);
    }

    /// The subslot count is the number in the variant name
    uint8_t Subslots() const {
        return static_cast<uint8_t>(std::atoi(GetParam().variant.name + 3));
    }

    /// Node limit of the network: the variant flag asks for 16, the default
    /// of the library otherwise
    bool SixteenNodes() const { return GetParam().variant.interleaved; }

    void BuildRing(int n) {
        scenario_ = "equal-forwarders";
        const uint8_t subslots = Subslots();
        const bool sixteen = SixteenNodes();
        auto customizer = [n, subslots,
                           sixteen](LoRaMeshProtocolConfig& config) {
            if (sixteen) {
                config.setMaxNetworkNodes(16);
            }
            if (n > config.getMaxHops()) {
                config.setMaxHops(static_cast<uint8_t>(n));
            }
            auto sync = config.getSyncBeaconSubslotConfig();
            sync.num_subslots = subslots;
            config.setSyncBeaconSubslotConfig(sync);
        };
        for (int i = 0; i < n; i++) {
            CreateNode("N" + std::to_string(i),
                       static_cast<AddressType>(kBaseAddress + i),
                       i == 0 ? NodeRole::NETWORK_MANAGER : NodeRole::NODE_ONLY,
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
        for (const auto& edge : RingEdges(n)) {
            Link(edge.first, edge.second, true);
        }
    }
};

TEST_P(EqualForwardersBench, NodeBehindTwoForwarders) {
    BuildRing(6);
    int joins = 0;
    int fault_recoveries = 0;
    uint32_t steps = 0;
    uint32_t steps_in_network = 0;
    uint32_t steps_beacon_missing = 0;
    ProtocolState last = net_[3]->protocol->GetState();

    on_step_ = [&]() {
        const ProtocolState state = net_[3]->protocol->GetState();
        steps++;
        if (state == ProtocolState::NORMAL_OPERATION) {
            steps_in_network++;
            if (Net(3)->GetMissedSyncBeaconCount() > 0) {
                steps_beacon_missing++;
            }
        }
        if (state == last) {
            return;
        }
        if (state == ProtocolState::NORMAL_OPERATION) {
            joins++;
        } else if (state == ProtocolState::FAULT_RECOVERY) {
            fault_recoveries++;
        }
        last = state;
    };

    for (auto* node : net_) {
        ASSERT_TRUE(StartNode(*node));
    }
    RunSuperframes(60);

    const uint32_t in_network_pct =
        steps == 0 ? 0 : 100 * steps_in_network / steps;
    const uint32_t missing_pct =
        steps_in_network == 0 ? 0
                              : 100 * steps_beacon_missing / steps_in_network;
    const auto table = Net(3)->GetSlotTable();
    printf(
        "[EQUAL-FWD] subslots=%u max_nodes=%u seed=%u slots=%u "
        "slots_per_layer=%u joins=%d fault_recoveries=%d in_network_pct=%u "
        "beacon_missing_pct=%u in_network_at_end=%d\n",
        Subslots(), SixteenNodes() ? 16 : 50, GetParam().seed,
        static_cast<unsigned>(table.size()), Net(3)->GetSyncSlotsPerLayer(),
        joins, fault_recoveries, in_network_pct, missing_pct,
        InNetwork(3) ? 1 : 0);
    fflush(stdout);

    EXPECT_EQ(joins, 1);
    EXPECT_EQ(fault_recoveries, 0);
    EXPECT_TRUE(InNetwork(3));
    EXPECT_EQ(ManagerCount(), 1);
}

std::vector<BenchParam> EqualForwarderCases() {
    std::vector<BenchParam> cases;
    for (const BenchVariant& variant :
         {BenchVariant{"sub5", false}, BenchVariant{"sub2", false},
          BenchVariant{"sub1", false}, BenchVariant{"sub1", true}}) {
        for (uint32_t seed : {1u, 2u, 3u, 5u, 7u, 11u, 13u, 17u, 42u, 2024u}) {
            cases.push_back(BenchParam{variant, seed});
        }
    }
    return cases;
}

std::string EqualForwarderName(
    const ::testing::TestParamInfo<BenchParam>& info) {
    return std::string(info.param.variant.name) +
           (info.param.variant.interleaved ? "_n16" : "_n50") + "_s" +
           std::to_string(info.param.seed);
}

INSTANTIATE_TEST_SUITE_P(Subslots, EqualForwardersBench,
                         ::testing::ValuesIn(EqualForwarderCases()),
                         EqualForwarderName);

}  // namespace test
}  // namespace loramesher
