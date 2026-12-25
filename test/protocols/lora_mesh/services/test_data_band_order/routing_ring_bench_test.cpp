/**
 * @file routing_ring_bench_test.cpp
 * @brief Counts next hops that form a ring, with one node that only the
 *        manager hears over a link that loses most frames
 *
 * Sixteen nodes: a cluster of twelve around the manager, one node with weak
 * links into the cluster, one node W in range of the manager only, and two
 * nodes behind W. Every superframe the next hops of all nodes towards every
 * destination are followed, and each closed walk is counted as a ring.
 * Prints one `[RING]` line. Two smaller tests time how long the routes take
 * to follow a link that is cut and a node that leaves. Runs with
 * LORAMESHER_BAND_BENCH_FULL=1.
 */

#include <gtest/gtest.h>

#include <map>
#include <random>
#include <set>

#include "data_band_bench_fixture.hpp"

namespace loramesher {
namespace test {

class RoutingRingBench : public DataBandBenchFixture {
   protected:
    static constexpr int kCluster = 12;
    static constexpr int kWeakHeard = 12;  ///< W: in range of the manager only
    static constexpr int kBehindA = 13;
    static constexpr int kBehindB = 14;
    static constexpr int kEdge = 15;  ///< weak links into the cluster
    static constexpr int kNodes = 16;

    struct RingCount {
        int superframes = 0;  ///< with at least one ring
        int rings = 0;        ///< rings summed over the superframes
        int of_two = 0;
        int of_three = 0;
        int longer = 0;
        int longest_run = 0;  ///< superframes in a row with a ring
        int run = 0;
        int highest_hop_count = 0;  ///< of an active route, any node
    };

    void SetUp() override {
        RoutingTestFixture::SetUp();
        UseTestSeed(GetParam().seed);
        if (!FullRun()) {
            GTEST_SKIP() << "Long-running benchmark; set "
                            "LORAMESHER_BAND_BENCH_FULL=1 to run it";
        }
    }

    /// Link with the same loss in both directions
    void AddLink(std::vector<Edge>& edges, int a, int b, float loss) {
        edges.push_back({a, b});
        loss_[{a, b}] = loss;
        loss_[{b, a}] = loss;
    }

    /**
     * @param w_to_manager Loss of the frames W sends to the manager
     * @param manager_to_w Loss of the frames the manager sends to W
     */
    std::vector<Edge> Shape(float w_to_manager, float manager_to_w) {
        std::vector<Edge> edges;
        for (int i = 0; i < kCluster; i++) {
            for (int j = i + 1; j < kCluster; j++) {
                AddLink(edges, i, j, 0.05f);
            }
        }
        AddLink(edges, kEdge, 1, 0.5f);
        AddLink(edges, kEdge, 2, 0.5f);
        AddLink(edges, kWeakHeard, 0, 0.0f);
        loss_[{kWeakHeard, 0}] = w_to_manager;
        loss_[{0, kWeakHeard}] = manager_to_w;
        AddLink(edges, kWeakHeard, kBehindA, 0.1f);
        AddLink(edges, kWeakHeard, kBehindB, 0.1f);
        AddLink(edges, kBehindA, kBehindB, 0.1f);
        return edges;
    }

    void LoseFrames() {
        rng_.seed(GetParam().seed);
        virtual_network_.SetDropFilter(
            [this](uint32_t from, uint32_t to, const std::vector<uint8_t>&) {
                const auto it = loss_.find({IndexOf(from), IndexOf(to)});
                if (it == loss_.end()) {
                    return false;
                }
                std::lock_guard<std::mutex> lock(rng_mutex_);
                return std::uniform_real_distribution<float>(0.0f, 1.0f)(rng_) <
                       it->second;
            });
    }

    /// Follow the next hops of every node towards every destination
    void SampleRings(RingCount& count) {
        std::set<std::pair<int, int>> rings;  // destination, lowest member
        std::map<std::pair<int, int>, int> length;
        for (int dest = 0; dest < Size(); dest++) {
            const AddressType address = net_[dest]->address;
            for (int start = 0; start < Size(); start++) {
                if (start == dest || stopped_.count(start)) {
                    continue;
                }
                count.highest_hop_count =
                    std::max<int>(count.highest_hop_count,
                                  GetNextHop(*net_[start], address) != 0
                                      ? GetHopCount(*net_[start], address)
                                      : 0);
                std::vector<int> walk = {start};
                int at = start;
                for (int step = 0; step <= Size(); step++) {
                    const AddressType next = GetNextHop(*net_[at], address);
                    if (next == 0 || next == address) {
                        break;
                    }
                    const int index = IndexOf(next);
                    if (index < 0 || index >= Size() || stopped_.count(index)) {
                        break;
                    }
                    const auto seen =
                        std::find(walk.begin(), walk.end(), index);
                    if (seen != walk.end()) {
                        const int lowest = *std::min_element(seen, walk.end());
                        rings.insert({dest, lowest});
                        length[{dest, lowest}] =
                            static_cast<int>(walk.end() - seen);
                        break;
                    }
                    walk.push_back(index);
                    at = index;
                }
            }
        }
        for (const auto& ring : rings) {
            const int nodes = length[ring];
            count.rings++;
            count.of_two += nodes == 2 ? 1 : 0;
            count.of_three += nodes == 3 ? 1 : 0;
            count.longer += nodes > 3 ? 1 : 0;
            if (ring_log_.size() < 4) {
                ring_log_.push_back("t=" + std::to_string(Now()) + " dest N" +
                                    std::to_string(ring.first) + " ring of " +
                                    std::to_string(nodes) + " with N" +
                                    std::to_string(ring.second));
            }
        }
        count.superframes += rings.empty() ? 0 : 1;
        count.run = rings.empty() ? 0 : count.run + 1;
        count.longest_run = std::max(count.longest_run, count.run);
    }

    void RunWeaklyHeard(const std::string& scenario, float w_to_manager,
                        float manager_to_w) {
        constexpr int kSuperframes = 120;
        max_hops_ = 5;
        Build(scenario, kNodes, Shape(w_to_manager, manager_to_w));
        ASSERT_TRUE(FormNaturally(false)) << "network did not form";
        RunSuperframes(10);
        LoseFrames();

        const AddressType w = net_[kWeakHeard]->address;
        const uint32_t started = Now();
        uint32_t slots = SuperframeSlots();
        int size_changes = 0;
        int fault_recoveries = 0;
        std::vector<bool> in_fault(kNodes, false);
        on_step_ = [&]() {
            const uint32_t now_slots = SuperframeSlots();
            if (now_slots != slots) {
                size_changes++;
                slots = now_slots;
            }
            for (int i = 1; i < kNodes; i++) {
                const bool fault = net_[i]->protocol->GetState() ==
                                   ProtocolState::FAULT_RECOVERY;
                fault_recoveries += fault && !in_fault[i] ? 1 : 0;
                in_fault[i] = fault;
            }
        };
        RingCount count;
        std::map<int, int> manager_hops;  // to W, 0 = no route
        AddressType manager_next_hop = GetNextHop(*net_[0], w);
        int manager_route_changes = 0;
        std::vector<std::pair<int, uint32_t>> up;    // sender, id
        std::vector<std::pair<int, uint32_t>> down;  // receiver, id
        int refused = 0;
        for (int round = 0; round < kSuperframes; round++) {
            WaitForSlot(0);
            SampleRings(count);
            const AddressType next_hop = GetNextHop(*net_[0], w);
            manager_hops[next_hop != 0 ? GetHopCount(*net_[0], w) : 0]++;
            manager_route_changes += next_hop != manager_next_hop ? 1 : 0;
            manager_next_hop = next_hop;
            for (int i = 1; i < kNodes; i++) {
                if (round % 4 != i % 4) {
                    continue;
                }
                const uint32_t id = next_id_++;
                if (InNetwork(i) &&
                    SendMessage(*net_[i], *net_[0], MakePayload(id, 8))) {
                    up.push_back({i, id});
                } else {
                    refused++;
                }
            }
            // The manager to one of the three remote nodes
            const int target = kWeakHeard + round % 3;
            const uint32_t id = next_id_++;
            if (SendMessage(*net_[0], *net_[target], MakePayload(id, 8))) {
                down.push_back({target, id});
            } else {
                refused++;
            }
        }
        on_step_ = nullptr;
        const double hours = (Now() - started) / 3600000.0;
        virtual_network_.SetDropFilter(nullptr);
        RunSuperframes(6);

        int cluster_sent = 0, cluster_got = 0, remote_sent = 0, remote_got = 0;
        for (const auto& message : up) {
            const bool got = FindReception(0, message.second) != nullptr;
            const bool remote =
                message.first >= kWeakHeard && message.first <= kBehindB;
            (remote ? remote_sent : cluster_sent)++;
            (remote ? remote_got : cluster_got) += got ? 1 : 0;
        }
        int down_got = 0;
        for (const auto& message : down) {
            down_got +=
                FindReception(message.first, message.second) != nullptr ? 1 : 0;
        }
        std::string histogram;
        for (const auto& entry : manager_hops) {
            histogram += (histogram.empty() ? "" : ",") +
                         std::to_string(entry.first) + ":" +
                         std::to_string(entry.second);
        }
        printf(
            "[RING] scenario=%s seed=%u superframes=%d hours=%.2f "
            "ring_superframes=%d rings=%d of_two=%d of_three=%d longer=%d "
            "longest_run=%d highest_hop_count=%d manager_hops_to_w=%s "
            "manager_route_changes=%d route_changes_per_hour=%.1f "
            "size_changes=%d size_changes_per_hour=%.1f fault_recoveries=%d "
            "refused=%d cluster=%d/%d remote=%d/%d to_remote=%d/%zu "
            "members_end=%d managers=%d\n",
            scenario.c_str(), GetParam().seed, kSuperframes, hours,
            count.superframes, count.rings, count.of_two, count.of_three,
            count.longer, count.longest_run, count.highest_hop_count,
            histogram.c_str(), manager_route_changes,
            manager_route_changes / hours, size_changes, size_changes / hours,
            fault_recoveries, refused, cluster_got, cluster_sent, remote_got,
            remote_sent, down_got, down.size(), MemberCount(), ManagerCount());
        for (const auto& line : ring_log_) {
            printf("[RINGLOG] scenario=%s seed=%u %s\n", scenario.c_str(),
                   GetParam().seed, line.c_str());
        }
        fflush(stdout);
        EXPECT_EQ(ManagerCount(), 1);
    }

    /// Superframes until @p done holds, sampling rings meanwhile
    int SuperframesUntil(int limit, RingCount& count,
                         const std::function<bool()>& done) {
        for (int superframe = 1; superframe <= limit; superframe++) {
            WaitForSlot(0);
            SampleRings(count);
            if (done()) {
                return superframe;
            }
        }
        return -1;
    }

    std::map<std::pair<int, int>, float> loss_;
    std::set<int> stopped_;
    std::vector<std::string> ring_log_;
    std::mt19937 rng_;
    std::mutex rng_mutex_;
};

TEST_P(RoutingRingBench, WeaklyHeard70BothWays) {
    RunWeaklyHeard("weak70-both", 0.7f, 0.7f);
}

TEST_P(RoutingRingBench, WeaklyHeard80BothWays) {
    RunWeaklyHeard("weak80-both", 0.8f, 0.8f);
}

TEST_P(RoutingRingBench, WeaklyHeard90BothWays) {
    RunWeaklyHeard("weak90-both", 0.9f, 0.9f);
}

TEST_P(RoutingRingBench, WeaklyHeard80OneWay) {
    RunWeaklyHeard("weak80-oneway", 0.8f, 0.05f);
}

// The relay W hears the manager well, and now and then one frame of a
// second cluster node that never hears W. The two nodes behind W have no
// other way to the cluster than W. Counted: superframes in which such a node
// has no route to a cluster node while W has one.
TEST_P(RoutingRingBench, LeafBehindARelayKeepsItsRoutes) {
    constexpr int kSuperframes = 200;
    constexpr int kRarelyHeard = 3;
    max_hops_ = 5;
    std::vector<Edge> edges = Shape(0.02f, 0.02f);
    AddLink(edges, kWeakHeard, kRarelyHeard, 1.0f);
    loss_[{kRarelyHeard, kWeakHeard}] = 0.93f;
    loss_[{kWeakHeard, kBehindA}] = loss_[{kBehindA, kWeakHeard}] = 0.02f;
    loss_[{kWeakHeard, kBehindB}] = loss_[{kBehindB, kWeakHeard}] = 0.02f;
    Build("leaf-behind-relay", kNodes, edges);
    ASSERT_TRUE(FormNaturally(false)) << "network did not form";
    RunSuperframes(10);
    LoseFrames();

    RingCount count;
    std::map<std::pair<int, int>, int> run;  // leaf, destination
    int without = 0;
    int longest = 0;
    int longest_leaf = -1;
    int longest_dest = -1;
    for (int round = 0; round < kSuperframes; round++) {
        WaitForSlot(0);
        SampleRings(count);
        for (int leaf : {kBehindA, kBehindB}) {
            for (int dest = 0; dest < kCluster; dest++) {
                const AddressType address = net_[dest]->address;
                const bool offered =
                    GetNextHop(*net_[kWeakHeard], address) != 0;
                const bool held = GetNextHop(*net_[leaf], address) != 0;
                int& now = run[{leaf, dest}];
                now = offered && !held ? now + 1 : 0;
                without += offered && !held ? 1 : 0;
                if (now > longest) {
                    longest = now;
                    longest_leaf = leaf;
                    longest_dest = dest;
                }
            }
        }
    }
    printf(
        "[STARVE] scenario=leaf-behind-relay seed=%u superframes=%d "
        "superframe_ms=%u without_route=%d longest_run=%d leaf=N%d dest=N%d "
        "ring_superframes=%d rings=%d highest_hop_count=%d members=%d\n",
        GetParam().seed, kSuperframes, SuperframeMs(), without, longest,
        longest_leaf, longest_dest, count.superframes, count.rings,
        count.highest_hop_count, MemberCount());
    fflush(stdout);
    EXPECT_EQ(ManagerCount(), 1);
}

// A ring of six. The link between nodes 1 and 2 is cut, so the way from the
// manager to node 2 goes round the other side: four hops where it was two.
TEST_P(RoutingRingBench, LinkLossWithALongerWayRound) {
    Build("link-loss", 6, RingEdges(6));
    ASSERT_TRUE(FormNaturally()) << "network did not form";
    RunSuperframes(6);
    const AddressType target = net_[2]->address;
    ASSERT_EQ(GetHopCount(*net_[0], target), 2);

    Link(1, 2, false);
    RingCount count;
    const int lost = SuperframesUntil(200, count, [&]() {
        return GetNextHop(*net_[0], target) != net_[1]->address;
    });
    const int found = SuperframesUntil(400, count, [&]() {
        return GetNextHop(*net_[0], target) == net_[5]->address &&
               GetHopCount(*net_[0], target) == 4;
    });
    const int all =
        found < 0
            ? -1
            : SuperframesUntil(400, count, [&]() { return RoutesConverged(); });
    printf(
        "[CONVERGE] scenario=link-loss seed=%u superframe_ms=%u "
        "old_route_dropped_after=%d new_route_after=%d "
        "all_routes_after=%d ring_superframes=%d rings=%d "
        "highest_hop_count=%d members=%d\n",
        GetParam().seed, SuperframeMs(), lost, found < 0 ? -1 : lost + found,
        all < 0 ? -1 : lost + found + all, count.superframes, count.rings,
        count.highest_hop_count, MemberCount());
    fflush(stdout);
    EXPECT_EQ(ManagerCount(), 1);
}

// The manager, a triangle of members around it and one node behind the
// manager only. That node is switched off.
TEST_P(RoutingRingBench, NodeLeaves) {
    Build("node-leaves", 5, {{0, 1}, {0, 2}, {0, 3}, {1, 2}, {2, 3}, {0, 4}});
    ASSERT_TRUE(FormNaturally()) << "network did not form";
    RunSuperframes(6);
    const AddressType gone = net_[4]->address;

    SimulateNodeFailure(*net_[4]);
    stopped_.insert(4);
    RingCount count;
    const int after = SuperframesUntil(600, count, [&]() {
        for (int i = 0; i < 4; i++) {
            if (GetNextHop(*net_[i], gone) != 0) {
                return false;
            }
        }
        return true;
    });
    printf(
        "[CONVERGE] scenario=node-leaves seed=%u superframe_ms=%u "
        "no_route_after=%d ring_superframes=%d rings=%d "
        "highest_hop_count=%d\n",
        GetParam().seed, SuperframeMs(), after, count.superframes, count.rings,
        count.highest_hop_count);
    fflush(stdout);
    EXPECT_EQ(ManagerCount(), 1);
}

std::vector<BenchParam> RingSeeds() {
    std::vector<BenchParam> params;
    for (uint32_t seed : {7u, 1u, 5u}) {
        params.push_back({{"off", false}, seed});
    }
    return params;
}

INSTANTIATE_TEST_SUITE_P(Seeds, RoutingRingBench,
                         ::testing::ValuesIn(RingSeeds()), BenchParamName);

}  // namespace test
}  // namespace loramesher
