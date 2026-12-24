/**
 * @file nm_succession_bench_test.cpp
 * @brief Manager-loss scenarios measured with ranked succession off and on
 *
 * Every scenario runs with the same topology, seed and failure in both
 * modes and prints its measurements as a "BENCH," line. The tests assert
 * only that the network formed: the comparison is in the printed numbers.
 *
 * The cases are skipped unless the environment variable
 * LORAMESHER_SUCCESSION_BENCH is set to 1:
 *
 *   LORAMESHER_SUCCESSION_BENCH=1 pio test -e test_native_profile \
 *       -f protocols/lora_mesh/services/test_nm_succession
 */

#include <gtest/gtest.h>

#include <cstdlib>
#include <string>
#include <tuple>

#include "nm_succession_bench.hpp"

namespace loramesher {
namespace test {

namespace {

/// True when the benchmark cases were asked for
bool BenchmarkRequested() {
    const char* value = std::getenv("LORAMESHER_SUCCESSION_BENCH");
    return value != nullptr && std::string(value) == "1";
}

std::vector<Scenario> AllScenarios() {
    using Access = SuccessionBenchFixture;
    std::vector<Scenario> all;
    auto add = [&all](std::string name, int nodes,
                      std::vector<std::pair<int, int>> edges, FailureKind kind,
                      int window) -> Scenario& {
        Scenario sc;
        sc.name = std::move(name);
        sc.nodes = nodes;
        sc.edges = std::move(edges);
        sc.kind = kind;
        sc.window_superframes = window;
        all.push_back(sc);
        return all.back();
    };
    const auto dies = FailureKind::kManagerDies;

    // The manager dies: three topologies and a full mesh, two sizes
    add("mesh5", 5, Access::Mesh(5), dies, 30);
    add("line5", 5, Access::Line(5), dies, 40);
    // The survivors of these two form a line of nine nodes, deeper than the
    // default hop limit of the fixture
    add("line10", 10, Access::Line(10), dies, 60).max_hops = 10;
    add("star5", 5, Access::StarManagerLeaf(5), dies, 30);
    add("star10", 10, Access::StarManagerLeaf(10), dies, 40);
    add("ring5", 5, Access::Ring(5), dies, 40);
    add("ring10", 10, Access::Ring(10), dies, 60).max_hops = 10;
    add("ring10_hops5", 10, Access::Ring(10), dies, 60);
    add("tree5", 5, Access::Tree(5), dies, 40);
    add("tree10", 10, Access::Tree(10), dies, 60);
    // Larger networks
    add("star20", 20, Access::StarManagerLeaf(20), dies, 60);
    add("tree20", 20, Access::Tree(20), dies, 80).max_hops = 10;
    add("star50", 50, Access::StarManagerLeaf(50), dies, 90);
    // The manager was the only relay: every survivor is alone
    add("starhub5", 5, Access::StarManagerHub(5), dies, 30);

    // Two members that do not hear each other, with one node between them
    add("hidden4", 4, {{0, 1}, {0, 2}, {0, 3}, {1, 3}, {2, 3}}, dies, 40);

    // The manager dies while node 4 is joining
    add("joining5", 5, Access::Mesh(5), dies, 40).late_joiner = 4;

    // The manager and the first successor die together
    add("two_die_mesh5", 5, Access::Mesh(5), FailureKind::kManagerAndFirstRank,
        40);
    add("two_die_ring6", 6, Access::Ring(6), FailureKind::kManagerAndFirstRank,
        50);

    // The second successor does not hear the first one
    add("oneway3", 3, Access::Mesh(3), FailureKind::kOneWayNextToFirstRank, 40);
    add("oneway5", 5, Access::Mesh(5), FailureKind::kOneWayNextToFirstRank, 40);

    // Frame loss on every link
    add("loss10_mesh5", 5, Access::Mesh(5), dies, 40).loss = 0.10f;
    add("loss30_mesh5", 5, Access::Mesh(5), dies, 40).loss = 0.30f;
    add("loss10_line5", 5, Access::Line(5), dies, 50).loss = 0.10f;
    add("loss30_line5", 5, Access::Line(5), dies, 50).loss = 0.30f;

    // The manager comes back after the others replaced it
    add("return_links_mesh5", 5, Access::Mesh(5),
        FailureKind::kManagerReturnsLinks, 50)
        .second_event_superframes = 16;
    add("return_reboot_mesh5", 5, Access::Mesh(5),
        FailureKind::kManagerReturnsReboot, 50)
        .second_event_superframes = 16;

    // Two halves that each keep running, joined again later
    {
        std::vector<std::pair<int, int>> edges = {
            {0, 1}, {0, 2}, {1, 2}, {3, 4}, {3, 5}, {4, 5}, {2, 3}};
        auto& split = add("split6", 6, edges, FailureKind::kSplit, 60);
        split.split_link = {2, 3};
        split.second_event_superframes = 20;
    }
    return all;
}

}  // namespace

class SuccessionBench
    : public SuccessionBenchFixture,
      public ::testing::WithParamInterface<std::tuple<int, bool, uint32_t>> {};

TEST_P(SuccessionBench, Run) {
    const auto scenarios = AllScenarios();
    const auto& [index, succession, seed] = GetParam();
    const Scenario& sc = scenarios[static_cast<size_t>(index)];
    if (!BenchmarkRequested()) {
        GTEST_SKIP() << "set LORAMESHER_SUCCESSION_BENCH=1 to run";
    }
    UseTestSeed(seed);

    const Metrics m = RunScenario(sc, succession);

    std::cout << CsvHeader() << std::endl;
    std::cout << Csv(sc, succession, seed, m) << std::endl;
    ASSERT_TRUE(m.formed) << "the network did not form before the failure";
}

std::string BenchName(
    const ::testing::TestParamInfo<std::tuple<int, bool, uint32_t>>& info) {
    const auto scenarios = AllScenarios();
    const auto& [index, succession, seed] = info.param;
    return scenarios[static_cast<size_t>(index)].name +
           (succession ? "_on_s" : "_off_s") + std::to_string(seed);
}

INSTANTIATE_TEST_SUITE_P(
    All, SuccessionBench,
    ::testing::Combine(
        ::testing::Range(0, static_cast<int>(AllScenarios().size())),
        ::testing::Bool(), ::testing::Values(42u, 7u, 2024u)),
    BenchName);

/**
 * @brief Frames and bytes per superframe when nothing fails
 */
class SuccessionCost
    : public SuccessionBenchFixture,
      public ::testing::WithParamInterface<std::tuple<int, bool>> {};

TEST_P(SuccessionCost, NormalOperation) {
    const auto& [topology, succession] = GetParam();
    if (!BenchmarkRequested()) {
        GTEST_SKIP() << "set LORAMESHER_SUCCESSION_BENCH=1 to run";
    }
    Scenario sc;
    switch (topology) {
        case 0:
            sc.name = "cost_line5";
            sc.nodes = 5;
            sc.edges = Line(5);
            break;
        case 1:
            sc.name = "cost_mesh5";
            sc.nodes = 5;
            sc.edges = Mesh(5);
            break;
        default:
            sc.name = "cost_star10";
            sc.nodes = 10;
            sc.edges = StarManagerLeaf(10);
            break;
    }
    sc.kind = FailureKind::kNone;
    sc.window_superframes = 20;

    const Metrics m = RunScenario(sc, succession);

    std::cout << CsvHeader() << std::endl;
    std::cout << Csv(sc, succession, test_seed_, m) << std::endl;
    ASSERT_TRUE(m.formed);
    EXPECT_EQ(m.final_managers, 1);
    EXPECT_TRUE(m.final_settled);
}

std::string CostName(
    const ::testing::TestParamInfo<std::tuple<int, bool>>& info) {
    const auto& [topology, succession] = info.param;
    static const char* const kNames[] = {"line5", "mesh5", "star10"};
    return std::string(kNames[topology]) + (succession ? "_on" : "_off");
}

INSTANTIATE_TEST_SUITE_P(All, SuccessionCost,
                         ::testing::Combine(::testing::Range(0, 3),
                                            ::testing::Bool()),
                         CostName);

}  // namespace test
}  // namespace loramesher
