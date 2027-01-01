/**
 * @file first_beacon_after_join_test.cpp
 * @brief A node that joins three hops out misses the first sync beacon
 *        after its join
 *
 * A ring of six forms. The join of node 3, opposite the manager, makes the
 * superframe longer, and node 3 learns the new length from the next sync
 * beacon. The test drops every sync beacon sent to node 3 for one
 * superframe after its join and counts how often node 3 joins and how
 * often it enters fault recovery. Prints one `[FIRST-BEACON]` line.
 */

#include <gtest/gtest.h>

#include <atomic>

#include "data_band_bench_fixture.hpp"

namespace loramesher {
namespace test {

class FirstBeaconAfterJoinTest : public DataBandBenchFixture {
   protected:
    static constexpr uint8_t kSyncBeaconType =
        static_cast<uint8_t>(MessageType::SYNC_BEACON);
    static constexpr size_t kTypeOffset = 4;

    void SetUp() override {
        RoutingTestFixture::SetUp();
        UseTestSeed(GetParam().seed);
    }
};

TEST_P(FirstBeaconAfterJoinTest, JoinerThatMissesItStaysInTheNetwork) {
    Build("first-beacon", 6, RingEdges(6));
    const uint32_t joiner = net_[3]->address;
    std::atomic<uint32_t> drop_until{0};
    std::atomic<int> dropped{0};
    int joins = 0;
    int fault_recoveries = 0;
    ProtocolState last = net_[3]->protocol->GetState();

    virtual_network_.SetDropFilter(
        [&](uint32_t, uint32_t to, const std::vector<uint8_t>& frame) {
            if (to != joiner || frame.size() <= kTypeOffset ||
                frame[kTypeOffset] != kSyncBeaconType ||
                GetRTOS().getTickCount() >= drop_until) {
                return false;
            }
            dropped++;
            return true;
        });
    on_step_ = [&]() {
        const ProtocolState state = net_[3]->protocol->GetState();
        if (state == last) {
            return;
        }
        if (state == ProtocolState::NORMAL_OPERATION) {
            joins++;
            if (joins == 1) {
                // One superframe of the length before the join
                drop_until = Now() + SuperframeMs();
            }
        } else if (state == ProtocolState::FAULT_RECOVERY) {
            fault_recoveries++;
        }
        last = state;
    };

    FormNaturally(false);
    RunSuperframes(30);

    printf(
        "[FIRST-BEACON] seed=%u superframe_ms=%u beacons_dropped=%d joins=%d "
        "fault_recoveries=%d in_network=%d\n",
        GetParam().seed, SuperframeMs(), dropped.load(), joins,
        fault_recoveries, InNetwork(3) ? 1 : 0);
    fflush(stdout);

    EXPECT_GE(dropped.load(), 1) << "no beacon was dropped";
    EXPECT_EQ(joins, 1);
    EXPECT_EQ(fault_recoveries, 0);
    EXPECT_TRUE(InNetwork(3));
    EXPECT_EQ(ManagerCount(), 1);
}

INSTANTIATE_TEST_SUITE_P(Seeds, FirstBeaconAfterJoinTest,
                         ::testing::Values(BenchParam{{"off", false}, 42},
                                           BenchParam{{"off", false}, 7},
                                           BenchParam{{"off", false}, 3}),
                         BenchParamName);

}  // namespace test
}  // namespace loramesher
