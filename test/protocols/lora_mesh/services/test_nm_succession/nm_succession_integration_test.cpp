/**
 * @file nm_succession_integration_test.cpp
 * @brief Ranked Network Manager succession on a multi-node virtual network
 *
 * With the succession enabled the members keep their schedule when the
 * manager is lost, the member with the lowest control slot index takes over
 * and nobody rejoins.
 */

#include <gtest/gtest.h>

#include "nm_succession_bench.hpp"

namespace loramesher {
namespace test {

class NMSuccessionIntegrationTest : public SuccessionBenchFixture {
   protected:
    static Scenario ManagerDies(std::string name, int nodes,
                                std::vector<std::pair<int, int>> edges,
                                int window) {
        Scenario sc;
        sc.name = std::move(name);
        sc.nodes = nodes;
        sc.edges = std::move(edges);
        sc.kind = FailureKind::kManagerDies;
        sc.window_superframes = window;
        return sc;
    }
};

/**
 * @brief One hop: the member with control slot index 1 takes over after five
 * missed beacons, on the running schedule
 */
TEST_F(NMSuccessionIntegrationTest, OneHopLowestIndexTakesOver) {
    const Scenario sc = ManagerDies("mesh5", 5, Mesh(5), 12);

    const Metrics m = RunScenario(sc, true);

    ASSERT_TRUE(m.formed);
    EXPECT_EQ(m.final_managers, 1);
    EXPECT_TRUE(m.final_settled);
    EXPECT_EQ(m.final_manager_index, 1);
    EXPECT_GT(m.first_manager_sf, 3.9);
    EXPECT_LE(m.first_manager_sf, 5.1);
    EXPECT_LE(m.settle_sf, 6.1);
    EXPECT_EQ(m.nodes_left_schedule, 0);
    EXPECT_EQ(m.control_index_changed, 0);
    EXPECT_NEAR(m.dual_manager_sf, 0.0, 0.01);
}

/**
 * @brief Data between members flows while the network has no manager
 */
TEST_F(NMSuccessionIntegrationTest, DataFlowsWithoutManager) {
    const Scenario sc = ManagerDies("mesh5", 5, Mesh(5), 12);

    const Metrics m = RunScenario(sc, true);

    ASSERT_TRUE(m.formed);
    EXPECT_GT(m.probes_sent, 0);
    EXPECT_EQ(m.probes_delivered, m.probes_sent);
    EXPECT_NEAR(m.data_restored_sf, 0.0, 0.01);
}

/**
 * @brief Two members that do not hear each other end with one manager
 */
TEST_F(NMSuccessionIntegrationTest, HiddenPairOneManager) {
    const Scenario sc =
        ManagerDies("hidden4", 4, {{0, 1}, {0, 2}, {0, 3}, {1, 3}, {2, 3}}, 14);

    const Metrics m = RunScenario(sc, true);

    ASSERT_TRUE(m.formed);
    EXPECT_EQ(m.final_managers, 1);
    EXPECT_TRUE(m.final_settled);
    EXPECT_EQ(m.nodes_left_schedule, 0);
    EXPECT_NEAR(m.dual_manager_sf, 0.0, 0.01);
}

/**
 * @brief Multi-hop: the beacon of the successor reaches a node three hops
 * away and nobody else takes over
 */
TEST_F(NMSuccessionIntegrationTest, LineSuccessorReachesFarNodes) {
    const Scenario sc = ManagerDies("line5", 5, Line(5), 14);

    const Metrics m = RunScenario(sc, true);

    ASSERT_TRUE(m.formed);
    EXPECT_EQ(m.final_managers, 1);
    EXPECT_TRUE(m.final_settled);
    EXPECT_EQ(m.final_manager_index, 1);
    EXPECT_EQ(m.nodes_left_schedule, 0);
    EXPECT_EQ(m.control_index_changed, 0);
}

/**
 * @brief A ring that opens: the nodes that were behind the manager are up to
 * eight hops from the successor, hear its first beacon and do not take over
 * while the schedule hold lasts
 */
TEST_F(NMSuccessionIntegrationTest, OpenedRingHasOneSuccessor) {
    Scenario sc = ManagerDies("ring10", 10, Ring(10), 16);
    sc.max_hops = 10;

    const Metrics m = RunScenario(sc, true);

    ASSERT_TRUE(m.formed);
    EXPECT_EQ(m.final_managers, 1);
    EXPECT_TRUE(m.final_settled);
    EXPECT_EQ(m.final_manager_index, 1);
    EXPECT_LE(m.settle_sf, 6.1);
    EXPECT_NEAR(m.dual_manager_sf, 0.0, 0.01);
    EXPECT_EQ(m.nodes_left_schedule, 0);
}

/**
 * @brief Two halves that were apart for ten superframes after the takeover
 * keep the same slot layout and are one network two superframes after they
 * hear each other again
 */
TEST_F(NMSuccessionIntegrationTest, SplitHalvesMergeWhenTheLinkReturns) {
    Scenario sc;
    sc.name = "split6";
    sc.nodes = 6;
    sc.edges = {{0, 1}, {0, 2}, {1, 2}, {3, 4}, {3, 5}, {4, 5}, {2, 3}};
    sc.kind = FailureKind::kSplit;
    sc.split_link = {2, 3};
    sc.second_event_superframes = 20;
    sc.window_superframes = 28;

    const Metrics m = RunScenario(sc, true);

    ASSERT_TRUE(m.formed);
    EXPECT_EQ(m.final_managers, 1);
    EXPECT_TRUE(m.final_settled);
    EXPECT_GE(m.settle_after_event_sf, 0.0);
    EXPECT_LE(m.settle_after_event_sf, 3.0);
    EXPECT_EQ(m.nodes_left_schedule, 0);
}

/**
 * @brief A node that was joining when the manager died is a member two
 * superframes after the successor's first beacon
 */
TEST_F(NMSuccessionIntegrationTest, JoiningNodeFollowsTheSuccessor) {
    Scenario sc = ManagerDies("joining5", 5, Mesh(5), 12);
    sc.late_joiner = 4;

    const Metrics m = RunScenario(sc, true);

    ASSERT_TRUE(m.formed);
    EXPECT_EQ(m.final_managers, 1);
    EXPECT_TRUE(m.final_settled);
    EXPECT_GE(m.settle_sf, 0.0);
    EXPECT_LE(m.settle_sf, 7.5);
}

/**
 * @brief Index 1 is gone too: index 2 takes over one gap later
 */
TEST_F(NMSuccessionIntegrationTest, SkipsDeadFirstRank) {
    Scenario sc = ManagerDies("two_die_mesh5", 5, Mesh(5), 14);
    sc.kind = FailureKind::kManagerAndFirstRank;

    const Metrics m = RunScenario(sc, true);

    ASSERT_TRUE(m.formed);
    EXPECT_EQ(m.final_managers, 1);
    EXPECT_TRUE(m.final_settled);
    EXPECT_EQ(m.final_manager_index, 2);
    EXPECT_GT(m.first_manager_sf, 6.9);
    EXPECT_LE(m.first_manager_sf, 8.1);
    EXPECT_EQ(m.nodes_left_schedule, 0);
}

/**
 * @brief The old manager comes back in range on the same schedule: it
 * yields to the newer term and stays in the network as a member
 */
TEST_F(NMSuccessionIntegrationTest, ReturningManagerYieldsToNewerTerm) {
    Scenario sc = ManagerDies("return_links_mesh5", 5, Mesh(5), 22);
    sc.kind = FailureKind::kManagerReturnsLinks;
    sc.second_event_superframes = 10;

    const Metrics m = RunScenario(sc, true);

    ASSERT_TRUE(m.formed);
    EXPECT_EQ(m.final_managers, 1);
    EXPECT_TRUE(m.final_settled);
    EXPECT_NE(m.final_manager, node_[0]->address);
    EXPECT_EQ(State(0), ProtocolState::NORMAL_OPERATION);
    EXPECT_EQ(ControlIndex(0), 0);
    EXPECT_GE(m.settle_after_event_sf, 0.0);
    EXPECT_LE(m.settle_after_event_sf, 3.0);
}

/**
 * @brief With the switch off the same failure goes through today's
 * election: the members leave the schedule and rejoin
 */
TEST_F(NMSuccessionIntegrationTest, SwitchOffKeepsTheElection) {
    const Scenario sc = ManagerDies("mesh5", 5, Mesh(5), 30);

    const Metrics m = RunScenario(sc, false);

    ASSERT_TRUE(m.formed);
    EXPECT_EQ(m.final_managers, 1);
    EXPECT_EQ(m.nodes_left_schedule, 4);
    EXPECT_GT(m.first_manager_sf, 6.0);
}

}  // namespace test
}  // namespace loramesher
