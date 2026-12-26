/**
 * @file depth_stability_bench_test.cpp
 * @brief How often a manager changes the superframe length in a network
 *        that does not change, with frame loss
 *
 * Sixteen nodes: a cluster of twelve around the manager, one node with weak
 * links into the cluster, and three nodes behind one relay at the edge of
 * the cluster. Every frame is lost with a probability set per link. Prints
 * one `[DEPTH]` line. Runs with LORAMESHER_BAND_BENCH_FULL=1.
 */

#include <gtest/gtest.h>

#include <map>
#include <random>

#include "data_band_bench_fixture.hpp"

namespace loramesher {
namespace test {

class DepthStabilityBench : public DataBandBenchFixture {
   protected:
    static constexpr int kCluster = 12;
    static constexpr int kWeak = 12;
    static constexpr int kRelay = 13;
    static constexpr int kNodes = 16;

    void SetUp() override {
        RoutingTestFixture::SetUp();
        UseTestSeed(GetParam().seed);
        if (!FullRun()) {
            GTEST_SKIP() << "Long-running benchmark; set "
                            "LORAMESHER_BAND_BENCH_FULL=1 to run it";
        }
    }

    void AddLink(std::vector<Edge>& edges, int a, int b, float loss) {
        edges.push_back({a, b});
        loss_[{std::min(a, b), std::max(a, b)}] = loss;
    }

    std::vector<Edge> TestbedShape() {
        std::vector<Edge> edges;
        for (int i = 0; i < kCluster; i++) {
            for (int j = i + 1; j < kCluster; j++) {
                AddLink(edges, i, j, 0.05f);
            }
        }
        AddLink(edges, kWeak, 1, 0.5f);
        AddLink(edges, kWeak, 2, 0.5f);
        AddLink(edges, kRelay, 10, 0.3f);
        AddLink(edges, kRelay, 11, 0.3f);
        AddLink(edges, kRelay, 14, 0.2f);
        AddLink(edges, kRelay, 15, 0.2f);
        AddLink(edges, 14, 15, 0.2f);
        return edges;
    }

    void LoseFrames() {
        rng_.seed(GetParam().seed);
        virtual_network_.SetDropFilter(
            [this](uint32_t from, uint32_t to, const std::vector<uint8_t>&) {
                const int a = IndexOf(from);
                const int b = IndexOf(to);
                const auto it = loss_.find({std::min(a, b), std::max(a, b)});
                if (it == loss_.end()) {
                    return false;
                }
                std::lock_guard<std::mutex> lock(rng_mutex_);
                return std::uniform_real_distribution<float>(0.0f, 1.0f)(rng_) <
                       it->second;
            });
    }

    std::map<Edge, float> loss_;
    std::mt19937 rng_;
    std::mutex rng_mutex_;
};

TEST_P(DepthStabilityBench, SixteenNodesWithFrameLoss) {
    constexpr int kSuperframes = 200;
    Build("testbed-shape", kNodes, TestbedShape());
    ASSERT_TRUE(FormNaturally(false)) << "network did not form";
    RunSuperframes(10);
    LoseFrames();

    const uint32_t started = Now();
    uint32_t slots = SuperframeSlots();
    int size_changes = 0;
    int fault_recoveries = 0;
    std::map<uint32_t, int> sizes;
    std::vector<bool> in_fault(kNodes, false);
    std::vector<std::pair<int, uint32_t>> sent;
    int refused = 0;
    on_step_ = [&]() {
        const uint32_t now_slots = SuperframeSlots();
        if (now_slots != slots) {
            size_changes++;
            slots = now_slots;
        }
        for (int i = 1; i < kNodes; i++) {
            const bool fault =
                net_[i]->protocol->GetState() == ProtocolState::FAULT_RECOVERY;
            fault_recoveries += fault && !in_fault[i] ? 1 : 0;
            in_fault[i] = fault;
        }
    };
    for (int round = 0; round < kSuperframes; round++) {
        WaitForSlot(0);
        sizes[SuperframeSlots()]++;
        for (int i = 1; i < kNodes; i++) {
            if (round % 4 != i % 4) {
                continue;
            }
            const uint32_t id = next_id_++;
            if (InNetwork(i) &&
                SendMessage(*net_[i], *net_[0], MakePayload(id, 8))) {
                sent.push_back({i, id});
            } else {
                refused++;
            }
        }
    }
    on_step_ = nullptr;
    const double hours = (Now() - started) / 3600000.0;
    virtual_network_.SetDropFilter(nullptr);
    RunSuperframes(6);

    int delivered = 0;
    int delivered_remote = 0;
    int sent_remote = 0;
    for (const auto& message : sent) {
        const bool got = FindReception(0, message.second) != nullptr;
        delivered += got ? 1 : 0;
        if (message.first >= kRelay) {
            sent_remote++;
            delivered_remote += got ? 1 : 0;
        }
    }
    std::string histogram;
    for (const auto& entry : sizes) {
        histogram += (histogram.empty() ? "" : ",") +
                     std::to_string(entry.first) + ":" +
                     std::to_string(entry.second);
    }
    printf(
        "[DEPTH] seed=%u superframes=%d hours=%.2f size_changes=%d "
        "changes_per_hour=%.1f sizes=%s fault_recoveries=%d sent=%zu "
        "refused=%d delivered=%d sent_remote=%d delivered_remote=%d "
        "members_end=%d managers=%d\n",
        GetParam().seed, kSuperframes, hours, size_changes,
        size_changes / hours, histogram.c_str(), fault_recoveries, sent.size(),
        refused, delivered, sent_remote, delivered_remote, MemberCount(),
        ManagerCount());
    fflush(stdout);
    EXPECT_EQ(ManagerCount(), 1);
}

std::vector<BenchParam> DepthSeeds() {
    std::vector<BenchParam> params;
    for (uint32_t seed : {7u, 2024u, 1u, 2u, 5u}) {
        params.push_back({{"off", false}, seed});
    }
    return params;
}

INSTANTIATE_TEST_SUITE_P(Seeds, DepthStabilityBench,
                         ::testing::ValuesIn(DepthSeeds()), BenchParamName);

}  // namespace test
}  // namespace loramesher
