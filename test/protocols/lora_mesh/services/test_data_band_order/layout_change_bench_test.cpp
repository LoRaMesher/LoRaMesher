/**
 * @file layout_change_bench_test.cpp
 * @brief Measures data delivery and data slots with two transmitters while
 *        sync beacons are lost, in a stable network and while nodes join
 *
 * Only sync beacons are dropped, each with the given probability per
 * receiver, so the numbers show what a member does without the beacon of a
 * superframe. Every test prints one `[LAYOUT]` line. The assertions cover
 * one manager only.
 */

#include <gtest/gtest.h>

#include <random>

#include "data_band_bench_fixture.hpp"

namespace loramesher {
namespace test {

class LayoutChangeBench : public DataBandBenchFixture {
   protected:
    struct Sent {
        int to;
        uint32_t id;
        uint32_t sent_at;
    };

    /// Drop every sync beacon with probability @p rate at each receiver
    void DropBeacons(float rate) {
        rng_.seed(GetParam().seed);
        virtual_network_.SetDropFilter(
            [this, rate](uint32_t, uint32_t, const std::vector<uint8_t>& data) {
                if (data.size() <= 4 ||
                    data[4] != static_cast<uint8_t>(MessageType::SYNC_BEACON)) {
                    return false;
                }
                std::lock_guard<std::mutex> lock(rng_mutex_);
                const bool drop = std::uniform_real_distribution<float>(
                                      0.0f, 1.0f)(rng_) < rate;
                beacons_dropped_ += drop ? 1 : 0;
                return drop;
            });
    }

    void Send(int from, int to) {
        const uint32_t id = next_id_++;
        const uint32_t sent_at = Now();
        if (SendMessage(*net_[from], *net_[to], MakePayload(id, 8))) {
            sent_.push_back({to, id, sent_at});
        } else {
            refused_++;
        }
    }

    /// One message from every member to the manager and one back
    void SendRound(int round) {
        std::vector<int> members;
        for (int i = 1; i < Size(); i++) {
            if (InNetwork(i)) {
                members.push_back(i);
                Send(i, 0);
            }
        }
        if (!members.empty()) {
            Send(0, members[round % members.size()]);
        }
    }

    /**
     * @brief Compare the slot tables at the start of the data band
     *
     * Counts the slots in which two nodes of the network hold a data TX
     * slot, and the members whose control band, superframe length or sync
     * band differs from the manager's.
     */
    void SampleLayout() {
        WaitForSlot(DataBand().first);
        std::vector<int> members;
        std::vector<std::vector<types::protocols::lora_mesh::SlotAllocation>>
            tables(Size());
        for (int i = 0; i < Size(); i++) {
            if (InNetwork(i)) {
                tables[i] = net_[i]->protocol->GetSlotTable();
                members.push_back(i);
            }
        }
        superframes_sampled_++;
        const size_t length = tables[0].size();
        for (size_t slot = 0; slot < length; slot++) {
            int data_tx = 0;
            for (int i : members) {
                data_tx += slot < tables[i].size() &&
                                   tables[i][slot].type == SlotType::TX
                               ? 1
                               : 0;
            }
            two_tx_slots_ += data_tx > 1 ? 1 : 0;
        }
        for (int i : members) {
            if (i == 0) {
                continue;
            }
            member_superframes_++;
            const bool count_differs = Net(i)->GetAllocatedControlSlots() !=
                                       Net(0)->GetAllocatedControlSlots();
            const bool length_differs = tables[i].size() != length;
            stale_count_ += count_differs ? 1 : 0;
            stale_length_ += length_differs ? 1 : 0;
            if (count_differs || length_differs) {
                stale_with_beacon_ +=
                    Net(i)->GetMissedSyncBeaconCount() == 0 ? 1 : 0;
            }
        }
    }

    void PrintLayout(float rate) {
        int delivered = 0;
        uint64_t delay_ms = 0;
        for (const auto& message : sent_) {
            if (const Reception* reception =
                    FindReception(message.to, message.id)) {
                delivered++;
                delay_ms += reception->time_ms - message.sent_at;
            }
        }
        printf(
            "[LAYOUT] scenario=%s variant=%s seed=%u beacon_loss=%.2f "
            "nodes=%d members=%d managers=%d sf_slots=%u superframes=%d "
            "sent=%zu refused=%d delivered=%d mean_delay_ms=%u "
            "data_frames=%u data_overlaps=%u two_tx_slots=%d "
            "member_superframes=%d stale_count=%d stale_length=%d "
            "stale_with_beacon=%d beacons_dropped=%u given_up=%u\n",
            scenario_.c_str(), GetParam().variant.name, GetParam().seed, rate,
            Size(), MemberCount(), ManagerCount(), SuperframeSlots(),
            superframes_sampled_, sent_.size(), refused_, delivered,
            delivered ? static_cast<uint32_t>(delay_ms / delivered) : 0,
            data_frames_.load(), data_overlaps_.load(), two_tx_slots_,
            member_superframes_, stale_count_, stale_length_,
            stale_with_beacon_, beacons_dropped_.load(), DataSlotsGivenUp());
        for (const auto& line : overlap_log_) {
            printf("[OVERLAP] scenario=%s variant=%s seed=%u %s\n",
                   scenario_.c_str(), GetParam().variant.name, GetParam().seed,
                   line.c_str());
        }
        fflush(stdout);
    }

    uint32_t DataSlotsGivenUp() {
        uint32_t total = 0;
        for (auto* node : net_) {
            total += node->protocol->GetDataSlotsHeldBack();
        }
        return total;
    }

    /// Traffic in a formed binary tree that loses sync beacons
    void RunSteady(float rate) {
        Build("steady", 7, TreeEdges(7));
        ASSERT_TRUE(FormNaturally()) << "network did not form";
        DropBeacons(rate);
        for (int round = 0; round < 40; round++) {
            WaitForSlot(0);
            SendRound(round);
            SampleLayout();
        }
        virtual_network_.SetDropFilter(nullptr);
        RunSuperframes(4);
        PrintLayout(rate);
        EXPECT_EQ(ManagerCount(), 1);
    }

    /**
     * @brief Nodes join one per superframe while the members send data
     *
     * Each node is started after its parent in the topology, so a node that
     * is not a neighbour of the manager joins through a member.
     *
     * @param n Nodes of the network at the end
     * @param edges Links between them
     */
    void RunJoinStorm(const std::string& scenario, int n,
                      const std::vector<Edge>& edges, float rate) {
        constexpr int kFormedFirst = 3;
        Build(scenario, n, edges);
        for (int i = 0; i < kFormedFirst; i++) {
            ASSERT_TRUE(StartNode(*net_[i]));
        }
        const std::vector<TestNode*> first(net_.begin(),
                                           net_.begin() + kFormedFirst);
        ASSERT_TRUE(WaitForNetworkFormation(first, kFormedFirst - 1));
        RunSuperframes(4);
        DropBeacons(rate);
        const int rounds = (n - kFormedFirst) + 30;
        for (int round = 0; round < rounds; round++) {
            WaitForSlot(0);
            const int joiner = kFormedFirst + round;
            if (joiner < n) {
                ASSERT_TRUE(StartNode(*net_[joiner]));
            }
            SendRound(round);
            SampleLayout();
        }
        virtual_network_.SetDropFilter(nullptr);
        RunSuperframes(4);
        PrintLayout(rate);
        EXPECT_EQ(ManagerCount(), 1);
    }

    std::mt19937 rng_;
    std::mutex rng_mutex_;
    std::atomic<uint32_t> beacons_dropped_{0};
    std::vector<Sent> sent_;
    int refused_ = 0;
    int superframes_sampled_ = 0;
    int two_tx_slots_ = 0;
    int member_superframes_ = 0;
    int stale_count_ = 0;
    int stale_length_ = 0;
    int stale_with_beacon_ = 0;
};

TEST_P(LayoutChangeBench, SteadyNoLoss) {
    RunSteady(0.0f);
}

TEST_P(LayoutChangeBench, SteadyBeaconLoss10) {
    RunSteady(0.10f);
}

TEST_P(LayoutChangeBench, SteadyBeaconLoss20) {
    RunSteady(0.20f);
}

TEST_P(LayoutChangeBench, SteadyBeaconLoss30) {
    RunSteady(0.30f);
}

TEST_P(LayoutChangeBench, JoinStormNoLoss) {
    RunJoinStorm("storm", 10, TreeEdges(10), 0.0f);
}

TEST_P(LayoutChangeBench, JoinStormBeaconLoss10) {
    RunJoinStorm("storm", 10, TreeEdges(10), 0.10f);
}

TEST_P(LayoutChangeBench, JoinStormBeaconLoss20) {
    RunJoinStorm("storm", 10, TreeEdges(10), 0.20f);
}

TEST_P(LayoutChangeBench, JoinStormBeaconLoss30) {
    RunJoinStorm("storm", 10, TreeEdges(10), 0.30f);
}

/**
 * @brief Runs in every test run, for both data band orders
 */
class LayoutChangeTest : public LayoutChangeBench {
   protected:
    void SetUp() override {
        RoutingTestFixture::SetUp();
        UseTestSeed(GetParam().seed);
    }
};

// A node joins a line of four next to the manager. The relay in the middle
// does not receive the sync beacons of the superframe in which the manager
// adds the control slot, nor of the one after it, while data crosses the
// line in both directions.
TEST_P(LayoutChangeTest, MemberWithoutTheBeaconOfANewLayoutSendsNoData) {
    constexpr int kVictim = 2;
    Build("missed-layout", 5, LineEdges(4));
    for (int i = 0; i < 4; i++) {
        ASSERT_TRUE(StartNode(*net_[i]));
    }
    const std::vector<TestNode*> line(net_.begin(), net_.begin() + 4);
    ASSERT_TRUE(WaitForNetworkFormation(line, 3));
    ASSERT_TRUE(RunUntil(60, [this]() {
        const auto dist = Distances();
        for (int i = 0; i < 4; i++) {
            for (int j = 0; j < 4; j++) {
                if (i != j && GetHopCount(*net_[i], net_[j]->address) !=
                                  static_cast<uint8_t>(dist[i][j])) {
                    return false;
                }
            }
        }
        return CountListeningGaps() == 0;
    }));
    RunSuperframes(6);
    ASSERT_EQ(DataSlotsGivenUp(), 0u);

    std::atomic<bool> dropping{false};
    const uint32_t victim_address = net_[kVictim]->address;
    virtual_network_.SetDropFilter(
        [&dropping, victim_address](uint32_t, uint32_t to,
                                    const std::vector<uint8_t>& data) {
            return dropping && to == victim_address && data.size() > 4 &&
                   data[4] == static_cast<uint8_t>(MessageType::SYNC_BEACON);
        });
    const uint8_t control_slots_before = Net(0)->GetAllocatedControlSlots();
    uint32_t drop_until = 0;
    bool changed = false;
    on_step_ = [&]() {
        if (!changed &&
            Net(0)->GetAllocatedControlSlots() != control_slots_before) {
            changed = true;
            drop_until = Now() + (3 * SuperframeMs()) / 2;
        }
        dropping = changed && Now() < drop_until;
    };

    Link(4, 0, true);
    ASSERT_TRUE(StartNode(*net_[4]));
    for (int round = 0; round < 14; round++) {
        WaitForSlot(0);
        Send(3, 0);
        Send(0, 3);
        Send(kVictim, 0);
    }
    on_step_ = nullptr;
    virtual_network_.SetDropFilter(nullptr);
    RunSuperframes(4);
    PrintLayout(0.0f);

    ASSERT_TRUE(changed) << "the newcomer never joined";
    EXPECT_EQ(ManagerCount(), 1);
    EXPECT_EQ(data_overlaps_.load(), 0u)
        << "two nodes in range of one receiver sent in one data slot";
    EXPECT_GT(net_[kVictim]->protocol->GetDataSlotsHeldBack(), 0u);
}

INSTANTIATE_TEST_SUITE_P(
    Orders, LayoutChangeTest,
    ::testing::Values(BenchParam{BenchVariant{"off", false}, 42},
                      BenchParam{BenchVariant{"interleaved", true}, 42}),
    BenchParamName);

INSTANTIATE_TEST_SUITE_P(Variants, LayoutChangeBench,
                         ::testing::ValuesIn(AllBenchParams()), BenchParamName);

}  // namespace test
}  // namespace loramesher
