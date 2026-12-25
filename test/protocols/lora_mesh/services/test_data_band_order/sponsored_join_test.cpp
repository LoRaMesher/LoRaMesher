/**
 * @file sponsored_join_test.cpp
 * @brief A node joins through a member while the manager is in its range,
 *        and through a member when the manager is out of its range
 *
 * A joiner takes the sender of the first sync beacon it hears as sponsor.
 * Each test prints one `[JOIN]` line with the time the join took.
 */

#include <gtest/gtest.h>

#include "data_band_bench_fixture.hpp"

namespace loramesher {
namespace test {

class SponsoredJoinTest : public DataBandBenchFixture {
   protected:
    void SetUp() override {
        RoutingTestFixture::SetUp();
        UseTestSeed(GetParam().seed);
    }

    static std::vector<Edge> FullMesh(int n) {
        std::vector<Edge> edges;
        for (int i = 0; i < n; i++) {
            for (int j = i + 1; j < n; j++) {
                edges.push_back({i, j});
            }
        }
        return edges;
    }

    /// Form nodes 0 and 1, then start node 2 and time its join
    double JoinThirdNode(const std::string& scenario,
                         const std::vector<Edge>& edges,
                         bool hide_manager_beacons) {
        Build(scenario, 3, edges);
        EXPECT_TRUE(StartNode(*net_[0]));
        EXPECT_TRUE(StartNode(*net_[1]));
        EXPECT_TRUE(WaitForNetworkFormation({net_[0], net_[1]}, 1));
        RunSuperframes(4);

        // The joiner misses the manager's beacons until it has a sponsor,
        // so the first beacon it hears is the one the member forwards
        std::atomic<bool> hide{hide_manager_beacons};
        const uint32_t manager = net_[0]->address;
        const uint32_t joiner = net_[2]->address;
        virtual_network_.SetDropFilter([&hide, manager, joiner](
                                           uint32_t from, uint32_t to,
                                           const std::vector<uint8_t>& data) {
            return hide && from == manager && to == joiner && data.size() > 4 &&
                   data[4] == static_cast<uint8_t>(MessageType::SYNC_BEACON);
        });
        on_step_ = [&]() {
            if (net_[2]->protocol->GetState() == ProtocolState::JOINING) {
                hide = false;
            }
        };
        const uint32_t superframe_ms = SuperframeMs();
        EXPECT_TRUE(StartNode(*net_[2]));
        const uint32_t started = Now();
        const bool joined =
            AdvanceTime(40 * superframe_ms, 40 * superframe_ms, kStepMs, 0,
                        [this]() { return InNetwork(2); });
        const double superframes =
            joined ? static_cast<double>(Now() - started) / superframe_ms
                   : -1.0;
        on_step_ = nullptr;
        virtual_network_.SetDropFilter(nullptr);
        printf("[JOIN] scenario=%s seed=%u joined=%d superframes=%.2f\n",
               scenario.c_str(), GetParam().seed, joined ? 1 : 0, superframes);
        fflush(stdout);
        return superframes;
    }
};

// Manager, member and joiner all hear each other. The joiner hears the
// member's forwarded beacon first and names the member as sponsor.
TEST_P(SponsoredJoinTest,
       JoinerInRangeOfTheManagerJoinsWithinThreeSuperframes) {
    const double superframes = JoinThirdNode("direct-range", FullMesh(3), true);
    EXPECT_GT(superframes, 0.0) << "the node did not join";
    EXPECT_LE(superframes, 3.0);
    RunSuperframes(3);
    ExpectHealthyNetwork();
}

// The joiner hears the member only: the member relays request and answer
TEST_P(SponsoredJoinTest, JoinerOutOfRangeOfTheManagerJoinsThroughTheMember) {
    const double superframes = JoinThirdNode("relayed", LineEdges(3), false);
    EXPECT_GT(superframes, 0.0) << "the node did not join";
    EXPECT_LE(superframes, 5.0);
}

std::vector<BenchParam> JoinSeeds() {
    std::vector<BenchParam> params;
    for (uint32_t seed : {42u, 7u, 2024u, 1u, 2u, 3u, 4u, 5u}) {
        params.push_back({{"off", false}, seed});
    }
    return params;
}

INSTANTIATE_TEST_SUITE_P(Seeds, SponsoredJoinTest,
                         ::testing::ValuesIn(JoinSeeds()), BenchParamName);

/**
 * @brief Ten nodes in range of each other start together, 40 seeds. Runs
 *        with LORAMESHER_BAND_BENCH_FULL=1.
 */
class FormationBench : public SponsoredJoinTest {
   protected:
    void SetUp() override {
        RoutingTestFixture::SetUp();
        UseTestSeed(GetParam().seed);
        if (!FullRun()) {
            GTEST_SKIP() << "Long-running benchmark; set "
                            "LORAMESHER_BAND_BENCH_FULL=1 to run it";
        }
    }
};

TEST_P(FormationBench, TenNodesInRange) {
    Build("formation", 10, FullMesh(10));
    for (auto* node : net_) {
        ASSERT_TRUE(StartNode(*node));
    }
    const uint32_t started = Now();
    uint32_t last_join = 0;
    int joined_before = 0;
    const uint32_t limit_ms = 1800000;
    const bool formed = AdvanceTime(limit_ms, limit_ms, kStepMs, 0, [&]() {
        const int members = MemberCount();
        if (members != joined_before) {
            joined_before = members;
            last_join = Now();
        }
        return members == Size() && ManagerCount() == 1;
    });
    printf("[FORM] seed=%u formed=%d members=%d managers=%d seconds=%.1f\n",
           GetParam().seed, formed ? 1 : 0, MemberCount(), ManagerCount(),
           (last_join - started) / 1000.0);
    fflush(stdout);
    EXPECT_TRUE(formed);
}

std::vector<BenchParam> FortySeeds() {
    std::vector<BenchParam> params;
    for (uint32_t seed = 1; seed <= 40; seed++) {
        params.push_back({{"off", false}, seed});
    }
    return params;
}

INSTANTIATE_TEST_SUITE_P(Seeds, FormationBench,
                         ::testing::ValuesIn(FortySeeds()), BenchParamName);

}  // namespace test
}  // namespace loramesher
