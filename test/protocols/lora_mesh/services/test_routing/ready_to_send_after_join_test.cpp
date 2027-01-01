/**
 * @file ready_to_send_after_join_test.cpp
 * @brief IsReadyToSend() of a new member and of the nodes around it
 *
 * Line 0 - 1 - 2 with node 0 as manager. Node 3 then joins in range of
 * nodes 1 and 2. Each of the three sends to the others whenever
 * IsReadyToSend() allows it, and every accepted message has to arrive.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "routing_test_fixture.hpp"

namespace loramesher {
namespace test {

class ReadyToSendAfterJoinTests : public RoutingTestFixture {
   protected:
    using ProtocolState = protocols::lora_mesh::INetworkService::ProtocolState;
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

    static constexpr AddressType kBaseAddress = 0x1000;
    static constexpr uint32_t kStepMs = 10;
    static constexpr int kJoiner = 3;

    /// Messages one node sent to another and the time of the first one
    struct Flow {
        int from = 0;
        int to = 0;
        std::vector<uint32_t> ids;
        uint32_t last_sent_at = 0;
        uint32_t first_ready_at = 0;
        /// Time the sender reported ready while its next hop had no receive
        /// slot for one of the sender's data slots
        uint32_t ready_unheard_ms = 0;
        /// Length of the run of such time that is open now
        uint32_t gap_run_ms = 0;

        /// End the open run. Nodes rebuild their slot tables when the sync
        /// beacon reaches them, one beacon slot per hop apart, and no data
        /// slot lies in between: a run inside @p beacon_phase_ms is that
        /// spread and is not counted.
        void CloseGapRun(uint32_t beacon_phase_ms) {
            if (gap_run_ms > beacon_phase_ms) {
                ready_unheard_ms += gap_run_ms;
            }
            gap_run_ms = 0;
        }
    };

    void Build(int n) {
        for (int i = 0; i < n; i++) {
            CreateNode(
                "N" + std::to_string(i),
                static_cast<AddressType>(kBaseAddress + i),
                i == 0 ? NodeRole::NETWORK_MANAGER : NodeRole::NODE_ONLY);
            net_.push_back(nodes_.back().get());
        }
        receptions_.assign(n, {});
        for (int i = 0; i < n; i++) {
            net_[i]->protocol->SetDataReceivedCallback(
                [this, i](AddressType, const std::vector<uint8_t>& data) {
                    if (data.size() >= 4) {
                        receptions_[i].push_back(ReadId(data));
                    }
                });
            for (int j = i + 1; j < n; j++) {
                SetLinkStatus(*net_[i], *net_[j], false);
            }
        }
    }

    void Link(int a, int b) { SetLinkStatus(*net_[a], *net_[b], true); }

    static uint32_t ReadId(const std::vector<uint8_t>& data) {
        return static_cast<uint32_t>(data[0]) |
               static_cast<uint32_t>(data[1]) << 8 |
               static_cast<uint32_t>(data[2]) << 16 |
               static_cast<uint32_t>(data[3]) << 24;
    }

    static std::vector<uint8_t> MakePayload(uint32_t id) {
        return {static_cast<uint8_t>(id),
                static_cast<uint8_t>(id >> 8),
                static_cast<uint8_t>(id >> 16),
                static_cast<uint8_t>(id >> 24),
                0xA5,
                0xA5,
                0xA5,
                0xA5};
    }

    bool Received(int node, uint32_t id) const {
        for (uint32_t received : receptions_[node]) {
            if (received == id) {
                return true;
            }
        }
        return false;
    }

    uint32_t Now() { return GetRTOS().getTickCount(); }

    bool InNetwork(int index) {
        const auto state = net_[index]->protocol->GetState();
        return state == ProtocolState::NORMAL_OPERATION ||
               state == ProtocolState::NETWORK_MANAGER;
    }

    uint32_t SuperframeMs() { return GetSuperframeDuration(*net_[0]); }

    /// Time the sync beacon band takes at the start of a superframe, for
    /// the node whose layout has the longest one. The band is every slot
    /// before the first control slot, the ones a node sleeps in included.
    uint32_t BeaconPhaseMs() {
        uint32_t longest_band = 0;
        for (const TestNode* node : net_) {
            uint32_t band_slots = 0;
            for (const auto& slot : node->protocol->GetSlotTable()) {
                if (slot.type == SlotType::CONTROL_RX ||
                    slot.type == SlotType::CONTROL_TX) {
                    break;
                }
                band_slots++;
            }
            longest_band = std::max(longest_band, band_slots);
        }
        return longest_band * net_[0]->protocol->GetSlotDuration();
    }

    bool RunUntil(uint32_t timeout_ms, std::function<bool()> condition) {
        return AdvanceTime(timeout_ms, timeout_ms, kStepMs, 0,
                           std::move(condition));
    }

    void Run(uint32_t time_ms) {
        RunUntil(time_ms, []() { return false; });
    }

    /// The first three nodes are members and know the line 0 - 1 - 2
    bool LineFormed() {
        for (int i = 0; i < 3; i++) {
            if (!InNetwork(i)) {
                return false;
            }
            for (int j = 0; j < 3; j++) {
                const int hops = i > j ? i - j : j - i;
                if (i != j && GetHopCount(*net_[i], net_[j]->address) !=
                                  static_cast<uint8_t>(hops)) {
                    return false;
                }
            }
        }
        return true;
    }

    /// Data TX slots of @p sender that @p listener does not listen to
    int ListeningGaps(int sender, int listener) {
        const auto tx = net_[sender]->protocol->GetSlotTable();
        const auto rx = net_[listener]->protocol->GetSlotTable();
        int gaps = 0;
        for (size_t slot = 0; slot < tx.size(); slot++) {
            if (tx[slot].type == SlotType::TX &&
                (slot >= rx.size() || rx[slot].type != SlotType::RX ||
                 rx[slot].target_address != net_[sender]->address)) {
                gaps++;
            }
        }
        return gaps;
    }

    /// Index of the node that @p sender hands a frame for @p destination to
    int NextHop(int sender, int destination) {
        for (const auto& node : net_[sender]->protocol->GetNetworkNodes()) {
            if (node.GetAddress() != net_[destination]->address) {
                continue;
            }
            for (size_t i = 0; i < net_.size(); i++) {
                if (net_[i]->address == node.next_hop) {
                    return static_cast<int>(i);
                }
            }
        }
        return destination;
    }

    std::vector<TestNode*> net_;
    std::vector<std::vector<uint32_t>> receptions_;
};

TEST_F(ReadyToSendAfterJoinTests, AcceptedMessagesAroundAJoinArrive) {
    Build(4);
    Link(0, 1);
    Link(1, 2);
    for (int i = 0; i < 3; i++) {
        ASSERT_TRUE(StartNode(*net_[i]));
    }
    const uint32_t timeout = GetDiscoveryTimeout(*net_[0]) * 20;
    ASSERT_TRUE(RunUntil(timeout, [&]() { return LineFormed(); }));
    Run(3 * SuperframeMs());
    Link(kJoiner, 1);
    Link(kJoiner, 2);
    ASSERT_TRUE(StartNode(*net_[kJoiner]));
    ASSERT_TRUE(RunUntil(timeout, [&]() { return InNetwork(kJoiner); }));
    const uint32_t joined_at = Now();

    // The joiner to each neighbour and each neighbour to the joiner
    std::vector<Flow> flows = {
        {kJoiner, 1}, {kJoiner, 2}, {1, kJoiner}, {2, kJoiner}};
    const uint32_t superframe = SuperframeMs();
    uint32_t beacon_phase = BeaconPhaseMs();
    ASSERT_GT(beacon_phase, 0u);
    uint32_t next_id = 1;
    for (uint32_t elapsed = 0; elapsed < 6 * superframe; elapsed += kStepMs) {
        // The join makes the network one hop deeper and adds a beacon slot.
        // The joiner rebuilds its table at the beacon of the node it
        // follows, so the spread is the phase of the longest layout seen.
        beacon_phase = std::max(beacon_phase, BeaconPhaseMs());
        for (Flow& flow : flows) {
            const bool ready =
                static_cast<bool>(net_[flow.from]->protocol->IsReadyToSend(
                    net_[flow.to]->address));
            if (ready &&
                ListeningGaps(flow.from, NextHop(flow.from, flow.to)) > 0) {
                flow.gap_run_ms += kStepMs;
            } else {
                flow.CloseGapRun(beacon_phase);
            }
            const bool due =
                flow.ids.empty() || Now() - flow.last_sent_at >= superframe;
            if (!ready || !due) {
                continue;
            }
            if (flow.ids.empty()) {
                flow.first_ready_at = Now();
            }
            flow.ids.push_back(next_id);
            ASSERT_TRUE(SendMessage(*net_[flow.from], *net_[flow.to],
                                    MakePayload(next_id++)));
            flow.last_sent_at = Now();
        }
        Run(kStepMs);
    }
    Run(2 * superframe);

    for (Flow& flow : flows) {
        flow.CloseGapRun(beacon_phase);
        int lost = 0;
        for (uint32_t id : flow.ids) {
            lost += Received(flow.to, id) ? 0 : 1;
        }
        const double ready_after =
            static_cast<double>(flow.first_ready_at - joined_at) / superframe;
        printf(
            "[JOIN] node %d -> node %d: ready %.2f superframes after the "
            "join, lost %d of %zu accepted messages, ready without a "
            "listener for %u ms (beacon phase %u ms)\n",
            flow.from, flow.to, ready_after, lost, flow.ids.size(),
            flow.ready_unheard_ms, beacon_phase);
        EXPECT_EQ(lost, 0) << "node " << flow.from << " to node " << flow.to;
        EXPECT_EQ(flow.ready_unheard_ms, 0u)
            << "node " << flow.from << " reported ready towards node "
            << flow.to << " while its next hop did not listen to its data "
            << "slots";
        EXPECT_GE(flow.ids.size(), 3u)
            << "node " << flow.from << " stayed not ready towards node "
            << flow.to;
        EXPECT_LE(ready_after, 3.0)
            << "node " << flow.from << " to node " << flow.to;
    }
}

}  // namespace test
}  // namespace loramesher
