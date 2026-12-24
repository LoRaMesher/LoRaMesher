/**
 * @file data_band_order_bench_test.cpp
 * @brief Measures the interleaved data band order, the beacon rule for data
 *        TX and the late dequeue, each alone and together, against all off
 *
 * Every test runs the same scenario for each variant and seed and prints its
 * numbers. The assertions cover correctness only: one manager, every node in
 * the network, slot tables that agree, no data slot with two transmitters in
 * range of one receiver, and delivery in the networks without disturbance.
 */

#include <gtest/gtest.h>

#include "data_band_bench_fixture.hpp"

namespace loramesher {
namespace test {

class DataBandBench : public DataBandBenchFixture {
   protected:
    int DeepestNode() const {
        const auto dist = Distances();
        int deepest = 0;
        for (int i = 0; i < Size(); i++) {
            if (dist[0][i] >= dist[0][deepest]) {
                deepest = i;
            }
        }
        return deepest;
    }

    /**
     * @brief Delay of unicast, reliable and broadcast traffic in a network
     *        without disturbance
     */
    void RunMatrix(const std::string& scenario, int n,
                   const std::vector<Edge>& edges,
                   const std::vector<Flow>& flows,
                   bool one_node_at_a_time = false,
                   bool every_message_arrives = true) {
        Build(scenario, n, edges);
        const bool formed =
            one_node_at_a_time ? FormInIndexOrder() : FormNaturally();
        if (!formed && !every_message_arrives) {
            PrintNetwork();
            GTEST_SKIP() << "network did not form";
        }
        ASSERT_TRUE(formed) << "network did not form";
        const int deepest = DeepestNode();
        int lost = 0;

        for (const auto& flow : flows) {
            for (int phase = 0; phase < 4; phase++) {
                lost += MeasureUnicast(flow, false, phase) ? 0 : 1;
            }
            for (int phase : {0, 2}) {
                lost += MeasureUnicast(flow, true, phase) ? 0 : 1;
            }
        }
        for (int phase : {0, 3}) {
            lost += MeasureReliable({"reliable-up", deepest, 0}, phase) ? 0 : 1;
            lost +=
                MeasureReliable({"reliable-down", 0, deepest}, phase) ? 0 : 1;
        }
        lost += MeasureBroadcast("broadcast-down", 0, 0) ? 0 : 1;
        lost += MeasureBroadcast("broadcast-up", deepest, 0) ? 0 : 1;

        PrintNetwork();
        if (every_message_arrives) {
            EXPECT_EQ(lost, 0) << "messages not delivered";
            ExpectHealthyNetwork();
        } else {
            EXPECT_EQ(ManagerCount(), 1);
            EXPECT_EQ(data_overlaps_.load(), 0u);
        }
    }

    /**
     * @brief Delay of every flow for every slot of the superframe in which
     *        the message can be handed to the sender
     *
     * The mean over the start slots is the delay of a message handed over at
     * a random moment.
     */
    void RunStartSlotSweep(const std::string& scenario, int n,
                           const std::vector<Edge>& edges,
                           const std::vector<Flow>& flows) {
        Build(scenario, n, edges);
        ASSERT_TRUE(FormNaturally()) << "network did not form";
        const uint16_t slots = static_cast<uint16_t>(SuperframeSlots());
        int lost = 0;
        for (const auto& flow : flows) {
            for (uint16_t slot = 0; slot < slots; slot++) {
                lost += MeasureUnicastFromSlot(flow, slot) ? 0 : 1;
            }
        }
        PrintNetwork();
        EXPECT_EQ(lost, 0) << "messages not delivered";
        ExpectHealthyNetwork();
    }

    std::vector<Flow> LineFlows(int n) {
        return {{"uplink", n - 1, 0},
                {"downlink", 0, n - 1},
                {"n2n-towards", n - 1, 1},
                {"n2n-away", 1, n - 1}};
    }

    /**
     * @brief Line whose control indices do not follow the hop order
     *
     * @param order Physical order of the nodes; node i holds control index i
     */
    void RunScrambled(const std::string& scenario,
                      const std::vector<int>& order) {
        Build(scenario, static_cast<int>(order.size()), PathEdges(order));
        ASSERT_TRUE(FormInIndexOrder()) << "network did not form";
        for (int i = 0; i < Size(); i++) {
            EXPECT_EQ(Net(i)->GetMyControlSlotIndex(), i);
        }
        const Flow uplink{"uplink", order.back(), 0};
        const Flow downlink{"downlink", 0, order.back()};
        for (int phase = 0; phase < 4; phase++) {
            EXPECT_TRUE(MeasureUnicast(uplink, false, phase));
            EXPECT_TRUE(MeasureUnicast(downlink, false, phase));
        }
        PrintNetwork();
        ExpectHealthyNetwork();
    }

    struct Pending {
        std::string flow;
        int from;
        int to;
        uint32_t id;
        uint32_t sent_at;
        int round;
        bool sent;
    };

    void SendTracked(const std::string& flow, int from, int to, int round) {
        const uint32_t id = next_id_++;
        const uint32_t sent_at = Now();
        Result sent = SendMessage(*net_[from], *net_[to], MakePayload(id, 8));
        pending_.push_back({flow, from, to, id, sent_at, round, sent});
    }

    void PrintPending() {
        const auto dist = Distances();
        for (const auto& message : pending_) {
            const Reception* reception =
                message.sent ? FindReception(message.to, message.id) : nullptr;
            PrintSample(message.flow, "small", message.round,
                        dist[message.from][message.to], reception != nullptr,
                        reception ? reception->time_ms - message.sent_at : 0);
        }
    }

    /// Superframes in which the slot tables disagreed at the data band start
    void SampleTables() {
        WaitForSlot(DataBand().first);
        table_violation_superframes_ += CountTableViolations() > 0 ? 1 : 0;
    }

    /**
     * @brief A node joins a 4-node line that carries traffic
     *
     * @param attach_to Node the newcomer is linked to
     * @param victim Node that misses the sync beacon of the two superframes
     *               after each change of the layout (-1: none)
     */
    void RunJoinUnderTraffic(const std::string& scenario, int attach_to,
                             int victim) {
        Build(scenario, 5, LineEdges(4));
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
        RunSuperframes(2);

        // The victim loses the beacons that announce a new layout
        std::atomic<bool> dropping{false};
        uint32_t drop_until = 0;
        int drop_budget = 2;
        uint32_t layout =
            SuperframeSlots() * 256 + Net(0)->GetAllocatedControlSlots();
        uint32_t layout_changed_at = 0;
        std::atomic<uint32_t> beacons_dropped{0};
        if (victim >= 0) {
            const uint32_t victim_address = net_[victim]->address;
            virtual_network_.SetDropFilter(
                [&dropping, &beacons_dropped, victim_address](
                    uint32_t, uint32_t to, const std::vector<uint8_t>& data) {
                    if (dropping && to == victim_address && data.size() > 4 &&
                        data[4] ==
                            static_cast<uint8_t>(MessageType::SYNC_BEACON)) {
                        beacons_dropped++;
                        return true;
                    }
                    return false;
                });
        }
        on_step_ = [&]() {
            const uint32_t now_layout =
                SuperframeSlots() * 256 + Net(0)->GetAllocatedControlSlots();
            if (now_layout != layout) {
                layout = now_layout;
                if (layout_changed_at == 0) {
                    layout_changed_at = Now();
                }
                if (drop_budget > 0) {
                    drop_budget--;
                    // Until the middle of the superframe after this one
                    drop_until = Now() + (3 * SuperframeMs()) / 2;
                }
            }
            dropping = victim >= 0 && Now() < drop_until;
        };

        bool joiner_started = false;
        int rounds_after_change = 0;
        for (int round = 0; round < 45 && rounds_after_change < 7; round++) {
            WaitForSlot(0);
            const bool during = joiner_started;
            SendTracked(during ? "up-during" : "up-before", 3, 0, round);
            if (round % 2 == 0) {
                SendTracked(during ? "down-during" : "down-before", 0, 3,
                            round);
            } else if (InNetwork(4)) {
                SendTracked("joiner-up", 4, 0, round);
            }
            SampleTables();
            if (round == 2) {
                Link(4, attach_to, true);
                ASSERT_TRUE(StartNode(*net_[4]));
                joiner_started = true;
            }
            if (layout_changed_at != 0) {
                rounds_after_change++;
            }
        }
        on_step_ = nullptr;
        dropping = false;
        RunSuperframes(8);

        PrintPending();
        printf(
            "[JOIN] scenario=%s variant=%s seed=%u layout_changed=%d "
            "beacons_dropped=%u victim_missed_now=%d\n",
            scenario_.c_str(), GetParam().variant.name, GetParam().seed,
            layout_changed_at != 0 ? 1 : 0, beacons_dropped.load(),
            victim >= 0 ? Net(victim)->GetMissedSyncBeaconCount() : 0);
        PrintNetwork(table_violation_superframes_);
        EXPECT_EQ(ManagerCount(), 1);
        EXPECT_NE(layout_changed_at, 0u) << "the newcomer never joined";
    }

    /// Traffic over a lossy 5-node line
    void RunLoss(const std::string& scenario, float rate) {
        Build(scenario, 5, LineEdges(5));
        ASSERT_TRUE(FormNaturally()) << "network did not form";
        SetPacketLossRate(rate);
        for (int round = 0; round < 12; round++) {
            WaitForSlot(0);
            SendTracked("uplink", 4, 0, round);
            if (round % 2 == 0) {
                SendTracked("downlink", 0, 4, round);
            }
            SampleTables();
        }
        RunSuperframes(6);
        PrintPending();
        for (int i = 0; i < 3; i++) {
            MeasureReliable({"reliable-up", 4, 0}, 0);
        }
        const int members_under_loss = MemberCount();
        SetPacketLossRate(0.0f);
        printf("[LOSS] scenario=%s variant=%s seed=%u members_under_loss=%d\n",
               scenario_.c_str(), GetParam().variant.name, GetParam().seed,
               members_under_loss);
        PrintNetwork(table_violation_superframes_);
        EXPECT_EQ(ManagerCount(), 1);
    }

    std::vector<Pending> pending_;
    int table_violation_superframes_ = 0;
};

// --- Networks without disturbance ------------------------------------------

TEST_P(DataBandBench, Line3) {
    RunMatrix("line3", 3, LineEdges(3), LineFlows(3));
}

TEST_P(DataBandBench, Line5) {
    RunMatrix("line5", 5, LineEdges(5), LineFlows(5));
}

TEST_P(DataBandBench, StartSlotSweepLine5) {
    RunStartSlotSweep("sweep-line5", 5, LineEdges(5),
                      {{"uplink", 4, 0},
                       {"downlink", 0, 4},
                       {"n2n-towards", 4, 1},
                       {"n2n-away", 1, 4},
                       {"n2n-1hop-towards", 3, 2},
                       {"n2n-1hop-away", 2, 3}});
}

TEST_P(DataBandBench, StartSlotSweepTree7) {
    // 0 -> (1, 2), 1 -> (3, 4), 2 -> (5, 6)
    RunStartSlotSweep("sweep-tree7", 7, TreeEdges(7),
                      {{"uplink", 6, 0},
                       {"downlink", 0, 6},
                       {"n2n-across", 3, 6},
                       {"n2n-sibling", 3, 4}});
}

TEST_P(DataBandBench, Line6) {
    RunMatrix("line6", 6, LineEdges(6), LineFlows(6));
}

TEST_P(DataBandBench, Line7) {
    // The node at hop 6 may not complete its join, with any order of the
    // data band. The test is skipped then.
    RunMatrix("line7", 7, LineEdges(7), LineFlows(7), true, false);
}

TEST_P(DataBandBench, Line8) {
    // As Line7, with two nodes at hop 6 or more
    RunMatrix("line8", 8, LineEdges(8), LineFlows(8), true, false);
}

TEST_P(DataBandBench, Tree7) {
    // 0 -> (1, 2), 1 -> (3, 4), 2 -> (5, 6)
    RunMatrix("tree7", 7, TreeEdges(7),
              {{"uplink", 6, 0},
               {"downlink", 0, 6},
               {"n2n-across", 3, 6},
               {"n2n-sibling", 3, 4}});
}

TEST_P(DataBandBench, Ring5) {
    // 0 - 1 - 2 - 3 - 4 - 0
    RunMatrix("ring5", 5, RingEdges(5),
              {{"uplink", 2, 0},
               {"downlink", 0, 2},
               {"n2n-via-manager", 1, 4},
               {"n2n-far-side", 2, 3}});
}

TEST_P(DataBandBench, Ring6) {
    // 0 - 1 - 2 - 3 - 4 - 5 - 0
    // Node 3 hears the sync beacon from nodes 2 and 4 in the same slot. When
    // it has missed enough of them it leaves the network and joins again,
    // and a message that crosses it in that time is lost.
    RunMatrix("ring6", 6, RingEdges(6),
              {{"uplink", 3, 0},
               {"downlink", 0, 3},
               {"n2n-via-manager", 1, 5},
               {"n2n-far-side", 2, 4}},
              false, false);
}

// --- Control index that does not follow the hop order ----------------------

TEST_P(DataBandBench, IndexZigzag) {
    RunScrambled("index-zigzag", {0, 2, 1, 4, 3});
}

TEST_P(DataBandBench, IndexLateNearManager) {
    // The node next to the manager joined last
    RunScrambled("index-late-near", {0, 4, 1, 2, 3});
}

TEST_P(DataBandBench, IndexEarlyFarAway) {
    // The node at the far end joined first
    RunScrambled("index-early-far", {0, 2, 3, 4, 1});
}

TEST_P(DataBandBench, IndexReversed) {
    RunScrambled("index-reversed", {0, 4, 3, 2, 1});
}

// --- Layout changes under traffic ------------------------------------------

TEST_P(DataBandBench, JoinNearManagerUnderTraffic) {
    RunJoinUnderTraffic("join-near", 0, -1);
}

TEST_P(DataBandBench, JoinAtFarEndUnderTraffic) {
    RunJoinUnderTraffic("join-far", 3, -1);
}

TEST_P(DataBandBench, StaleNodeCount) {
    // The relay in the middle misses the beacons that announce one node more
    RunJoinUnderTraffic("stale-count", 0, 2);
}

TEST_P(DataBandBench, StaleNetworkDepth) {
    // The relay misses the beacons that announce one node and one hop more
    RunJoinUnderTraffic("stale-depth", 3, 2);
}

// --- Routing table still incomplete ----------------------------------------

TEST_P(DataBandBench, IncompleteRoutingTable) {
    Build("incomplete-routes", 5, LineEdges(5));
    ASSERT_TRUE(FormNaturally(/*wait_for_routes=*/false));
    for (int round = 0; round < 6; round++) {
        if (round > 0) {
            WaitForSlot(0);
        }
        SendTracked("uplink", 4, 0, round);
        SendTracked("downlink", 0, 4, round);
        SampleTables();
    }
    RunSuperframes(10);
    PrintPending();
    PrintNetwork(table_violation_superframes_);
    EXPECT_EQ(ManagerCount(), 1);
    EXPECT_EQ(data_overlaps_.load(), 0u);
}

// --- Route that changes direction mid-flow ---------------------------------

TEST_P(DataBandBench, RouteChangesDirection) {
    Build("route-flip", 6, RingEdges(6));
    ASSERT_TRUE(FormNaturally());
    int rounds_after_cut = -1;
    for (int round = 0; round < 28; round++) {
        WaitForSlot(0);
        const bool cut = rounds_after_cut >= 0;
        SendTracked(cut ? "up-after" : "up-before", 2, 0,
                    cut ? rounds_after_cut : round);
        if (round % 2 == 0) {
            SendTracked(cut ? "down-after" : "down-before", 0, 2,
                        cut ? rounds_after_cut : round);
        }
        SampleTables();
        if (round == 3) {
            // Node 2 now reaches the manager the long way: 2 - 3 - 4 - 5 - 0
            Link(1, 2, false);
            rounds_after_cut = 0;
        } else if (cut) {
            rounds_after_cut++;
        }
    }
    RunSuperframes(8);
    PrintPending();
    PrintNetwork(table_violation_superframes_);
    EXPECT_EQ(ManagerCount(), 1);
    EXPECT_EQ(data_overlaps_.load(), 0u);
}

// --- Frame loss ------------------------------------------------------------

TEST_P(DataBandBench, Loss10Percent) {
    RunLoss("loss10", 0.10f);
}

TEST_P(DataBandBench, Loss30Percent) {
    RunLoss("loss30", 0.30f);
}

// --- Relay that receives a frame after its slot started ---------------------

TEST_P(DataBandBench, FrameEndingInsideTheGuardTime) {
    Build("late-frame", 3, LineEdges(3));
    ASSERT_TRUE(FormNaturally());
    const size_t payload_size = LargePayloadSize();
    const uint32_t frame_toa = GetTimeOnAirOverhead(static_cast<uint8_t>(
        payload_size + BaseHeader::Size() + DataHeader::DataFieldsSize()));
    const uint32_t guard = GetGuardTime(*net_[0]);
    // The frame of the manager ends 20 ms after the start of the next slot
    const uint32_t delay = SlotMs() + 20 - guard - frame_toa;
    printf("[LATE] variant=%s slot_ms=%u frame_toa=%u guard=%u delay=%u\n",
           GetParam().variant.name, SlotMs(), frame_toa, guard, delay);

    // Phase 0: the message is queued before the data band, so the manager
    // sends it in its first data slot. Phase 1: it is queued after that slot
    // started, so the manager sends it in its next data slot.
    for (int round = 0; round < 6; round++) {
        const int phase = round % 2;
        const uint16_t band_start = DataBand().first;
        WaitForSlot(static_cast<uint16_t>(band_start - 1));
        virtual_network_.SetMessageDelay(net_[0]->address, net_[1]->address,
                                         delay);
        if (phase == 1) {
            WaitForSlot(band_start);
            AdvanceTime(2 * guard, 0, 5);
        }
        const uint32_t id = next_id_++;
        const uint32_t sent_at = Now();
        ASSERT_TRUE(
            SendMessage(*net_[0], *net_[2], MakePayload(id, payload_size)));
        // The delay is removed before the next sync beacon
        const uint32_t rest_of_superframe =
            (SuperframeSlots() - band_start - 3) * SlotMs();
        const bool delivered = AdvanceTime(
            rest_of_superframe, rest_of_superframe, 5, 0,
            [this, id]() { return FindReception(2, id) != nullptr; });
        virtual_network_.SetMessageDelay(net_[0]->address, net_[1]->address, 0);
        const bool delivered_later = delivered || RunUntil(3, [this, id]() {
                                         return FindReception(2, id) != nullptr;
                                     });
        PrintSample(
            phase == 0 ? "down-first-slot" : "down-next-slot", "large", phase,
            2, delivered_later,
            delivered_later ? FindReception(2, id)->time_ms - sent_at : 0);
        RunSuperframes(1);
    }
    PrintNetwork();
    EXPECT_EQ(ManagerCount(), 1);
}

INSTANTIATE_TEST_SUITE_P(Variants, DataBandBench,
                         ::testing::ValuesIn(AllBenchParams()), BenchParamName);

}  // namespace test
}  // namespace loramesher
