/**
 * @file deep_ring_topology_test.cpp
 * @brief Formation and delivery in deep lines and in rings
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "routing_test_fixture.hpp"

namespace loramesher {
namespace test {

class DeepRingTopologyTests : public RoutingTestFixture {
   protected:
    using ProtocolState = protocols::lora_mesh::INetworkService::ProtocolState;
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

    static constexpr AddressType kBaseAddress = 0x1000;
    static constexpr uint32_t kStepMs = 10;

    struct Reception {
        uint32_t time_ms;
        uint32_t id;
    };

    void TearDown() override {
        on_step_ = nullptr;
        RoutingTestFixture::TearDown();
    }

    void OnTimeAdvanced() override {
        if (on_step_) {
            on_step_();
        }
    }

    /**
     * @brief Create @p n unlinked nodes, node 0 being the manager
     *
     * @param max_hops Configured hop limit of every node (0: the default)
     */
    void Build(int n, uint8_t max_hops = 0) {
        auto customizer = [max_hops](LoRaMeshProtocolConfig& config) {
            if (max_hops != 0) {
                config.setMaxHops(max_hops);
            }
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
            net_[i]->protocol->SetDataReceivedCallback(
                [this, i](AddressType, const std::vector<uint8_t>& data) {
                    if (data.size() >= 4) {
                        receptions_[i].push_back({Now(), ReadId(data)});
                    }
                });
            for (int j = i + 1; j < n; j++) {
                SetLinkStatus(*net_[i], *net_[j], false);
            }
        }
    }

    void Link(int a, int b, bool active = true) {
        SetLinkStatus(*net_[a], *net_[b], active);
    }

    void LinkLine(int n) {
        for (int i = 0; i + 1 < n; i++) {
            Link(i, i + 1);
        }
    }

    void LinkRing(int n) {
        LinkLine(n);
        Link(n - 1, 0);
    }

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
        for (const auto& reception : receptions_[node]) {
            if (reception.id == id) {
                return true;
            }
        }
        return false;
    }

    int Size() const { return static_cast<int>(net_.size()); }

    uint32_t Now() { return GetRTOS().getTickCount(); }

    protocols::lora_mesh::NetworkService* Net(int index) {
        return net_[index]->protocol->GetNetworkServiceForTest();
    }

    bool InNetwork(int index) {
        const auto state = net_[index]->protocol->GetState();
        return state == ProtocolState::NORMAL_OPERATION ||
               state == ProtocolState::NETWORK_MANAGER;
    }

    int MemberCount() {
        int count = 0;
        for (int i = 0; i < Size(); i++) {
            count += InNetwork(i) ? 1 : 0;
        }
        return count;
    }

    uint32_t SuperframeMs() { return GetSuperframeDuration(*net_[0]); }

    bool RunUntil(uint32_t timeout_ms, std::function<bool()> condition) {
        return AdvanceTime(timeout_ms, timeout_ms, kStepMs, 0,
                           std::move(condition));
    }

    void Run(uint32_t time_ms) {
        RunUntil(time_ms, []() { return false; });
    }

    /// Advance to the start of the manager's next superframe
    void WaitForSuperframeStart() {
        auto* manager = net_[0]->protocol.get();
        const uint32_t timeout = 2 * SuperframeMs();
        AdvanceTime(timeout, timeout, 5, 0,
                    [manager]() { return manager->GetCurrentSlot() != 0; });
        AdvanceTime(timeout, timeout, 5, 0,
                    [manager]() { return manager->GetCurrentSlot() == 0; });
    }

    /// Hop count between every pair of nodes agrees with @p expected
    bool RoutesMatch(const std::vector<std::vector<int>>& expected) {
        for (int i = 0; i < Size(); i++) {
            if (!InNetwork(i)) {
                return false;
            }
            for (int j = 0; j < Size(); j++) {
                if (i != j && GetHopCount(*net_[i], net_[j]->address) !=
                                  static_cast<uint8_t>(expected[i][j])) {
                    return false;
                }
            }
        }
        return true;
    }

    static std::vector<std::vector<int>> LineDistances(int n) {
        std::vector<std::vector<int>> dist(n, std::vector<int>(n, 0));
        for (int i = 0; i < n; i++) {
            for (int j = 0; j < n; j++) {
                dist[i][j] = std::abs(i - j);
            }
        }
        return dist;
    }

    static std::vector<std::vector<int>> RingDistances(int n) {
        std::vector<std::vector<int>> dist(n, std::vector<int>(n, 0));
        for (int i = 0; i < n; i++) {
            for (int j = 0; j < n; j++) {
                const int direct = std::abs(i - j);
                dist[i][j] = std::min(direct, n - direct);
            }
        }
        return dist;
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

    /// The line 0 - 1 - 2 holds its routes and listens along every link
    bool RoutesMatch3() {
        return GetHopCount(*net_[0], net_[2]->address) == 2 &&
               GetHopCount(*net_[2], net_[0]->address) == 2 &&
               ListeningGaps(0, 1) + ListeningGaps(1, 0) + ListeningGaps(1, 2) +
                       ListeningGaps(2, 1) ==
                   0;
    }

    void PrintState(const char* label) {
        printf("[STATE] %s t=%u ms\n", label, Now());
        for (int i = 0; i < Size(); i++) {
            printf(
                "  N%d state=%d slots=%zu depth_to_nm=%d missed_beacons=%d "
                "ctrl_idx=%d routes:",
                i, static_cast<int>(net_[i]->protocol->GetState()),
                net_[i]->protocol->GetSlotTable().size(),
                Net(i)->GetHopDistanceToNM(),
                Net(i)->GetMissedSyncBeaconCount(),
                Net(i)->GetMyControlSlotIndex());
            for (const auto& route : net_[i]->protocol->GetNetworkNodes()) {
                printf(" %04X/%d%s", route.routing_entry.destination,
                       route.routing_entry.hop_count,
                       route.is_active ? "" : "x");
            }
            printf("\n");
        }
        fflush(stdout);
    }

    std::vector<TestNode*> net_;
    std::vector<std::vector<Reception>> receptions_;
    std::function<void()> on_step_;
};

/**
 * @brief A line of 7 nodes forms when the hop limit allows its 6 hops
 */
TEST_F(DeepRingTopologyTests, LineOfSevenFormsWithMaxHopsSeven) {
    Build(7, 7);
    LinkLine(7);
    for (auto* node : net_) {
        ASSERT_TRUE(StartNode(*node));
    }
    const uint32_t timeout = GetDiscoveryTimeout(*net_[0]) * 40;
    const auto dist = LineDistances(7);
    const bool formed = RunUntil(timeout, [&]() {
        return MemberCount() == Size() && RoutesMatch(dist);
    });
    PrintState("line of 7, max_hops 7");
    EXPECT_TRUE(formed) << "members: " << MemberCount() << " of " << Size();
}

/**
 * @brief The node opposite the manager in a ring of 6 stays in the network
 *
 * Nodes 2 and 4 forward the sync beacon to node 3 in the same slot. The test
 * records when each of them starts its beacon and how long node 3 keeps its
 * place over 25 minutes.
 */
TEST_F(DeepRingTopologyTests, RingOfSixOppositeNodeKeepsSync) {
    Build(6);
    LinkRing(6);
    std::mutex mutex;

    struct BeaconTx {
        uint32_t time;
        int from;
    };

    std::vector<BeaconTx> beacons;
    const uint32_t opposite = net_[3]->address;
    virtual_network_.SetDropFilter(
        [&](uint32_t from, uint32_t to, const std::vector<uint8_t>& data) {
            if (to == opposite && data.size() > 4 &&
                data[4] == static_cast<uint8_t>(MessageType::SYNC_BEACON)) {
                std::lock_guard<std::mutex> lock(mutex);
                beacons.push_back({GetRTOS().getTickCount(),
                                   static_cast<int>(from) - kBaseAddress});
            }
            return false;
        });
    for (auto* node : net_) {
        ASSERT_TRUE(StartNode(*node));
    }
    const uint32_t timeout = GetDiscoveryTimeout(*net_[0]) * 40;
    const auto dist = RingDistances(6);
    ASSERT_TRUE(RunUntil(timeout, [&]() {
        return MemberCount() == Size() && RoutesMatch(dist);
    }));
    {
        std::lock_guard<std::mutex> lock(mutex);
        beacons.clear();
    }
    virtual_network_.ResetCollisionCount(opposite);

    const uint32_t formed_at = Now();
    int times_left = 0;
    uint32_t first_left_after_ms = 0;
    bool was_member = true;
    on_step_ = [&]() {
        const bool member =
            net_[3]->protocol->GetState() == ProtocolState::NORMAL_OPERATION;
        if (was_member && !member) {
            if (times_left == 0) {
                first_left_after_ms = Now() - formed_at;
            }
            times_left++;
        }
        was_member = member;
    };
    Run(1500000);
    on_step_ = nullptr;
    virtual_network_.SetDropFilter(nullptr);

    // Beacons of the two relays that started within one slot of each other
    int superframes = 0;
    int same_instant = 0;
    const uint32_t slot_ms = GetSlotDuration(*net_[0]);
    for (size_t i = 0; i + 1 < beacons.size(); i++) {
        if (beacons[i].from != beacons[i + 1].from &&
            beacons[i + 1].time - beacons[i].time < slot_ms) {
            superframes++;
            same_instant += beacons[i + 1].time == beacons[i].time ? 1 : 0;
        }
    }
    printf(
        "[RING] superframes=%d both_relays_at_same_ms=%d "
        "collided_copies_at_node3=%u times_left=%d first_left_after_ms=%u\n",
        superframes, same_instant, virtual_network_.GetCollisionCount(opposite),
        times_left, first_left_after_ms);
    EXPECT_EQ(times_left, 0)
        << "node 3 left NORMAL_OPERATION, first after " << first_left_after_ms
        << " ms; its two relays started their beacon in the same millisecond "
        << "in " << same_instant << " of " << superframes << " superframes";
}

/**
 * @brief Downlink traffic takes the other way round a ring after a link cut
 *
 * Ring of 6, link 1 - 2 is cut. The manager reaches node 2 through
 * 5 - 4 - 3 from then on.
 */
TEST_F(DeepRingTopologyTests, RingOfSixReroutesDownlinkAfterLinkCut) {
    Build(6);
    LinkRing(6);
    for (auto* node : net_) {
        ASSERT_TRUE(StartNode(*node));
    }
    const uint32_t timeout = GetDiscoveryTimeout(*net_[0]) * 40;
    const auto dist = RingDistances(6);
    ASSERT_TRUE(RunUntil(timeout, [&]() {
        return MemberCount() == Size() && RoutesMatch(dist);
    }));
    Run(2 * SuperframeMs());
    WaitForSuperframeStart();
    Link(1, 2, false);
    const uint32_t cut_at = Now();

    const int kRounds = 40;
    std::vector<uint32_t> down_ids;
    std::vector<uint32_t> up_ids;
    uint32_t rerouted_after_ms = 0;
    for (int round = 0; round < kRounds; round++) {
        WaitForSuperframeStart();
        down_ids.push_back(2 * round + 1);
        up_ids.push_back(2 * round + 2);
        SendMessage(*net_[0], *net_[2], MakePayload(down_ids.back()));
        SendMessage(*net_[2], *net_[0], MakePayload(up_ids.back()));
        if (rerouted_after_ms == 0 &&
            GetNextHop(*net_[0], net_[2]->address) == net_[5]->address) {
            rerouted_after_ms = Now() - cut_at;
        }
    }
    Run(8 * SuperframeMs());
    int down = 0;
    int up = 0;
    int first_down = -1;
    for (int round = 0; round < kRounds; round++) {
        if (Received(2, down_ids[round])) {
            down++;
            first_down = first_down < 0 ? round : first_down;
        }
        up += Received(0, up_ids[round]) ? 1 : 0;
    }
    printf(
        "[CUT] superframe_ms=%u downlink=%d/%d first_delivered_round=%d "
        "uplink=%d/%d manager_rerouted_after_ms=%u next_hop_now=0x%04X\n",
        SuperframeMs(), down, kRounds, first_down, up, kRounds,
        rerouted_after_ms, GetNextHop(*net_[0], net_[2]->address));
    EXPECT_EQ(GetNextHop(*net_[0], net_[2]->address), net_[5]->address)
        << "the manager still routes to node 2 through node 1";
    EXPECT_GT(down, 0) << "no downlink message arrived in " << kRounds
                       << " superframes after the cut";
}

/**
 * @brief Every neighbour of a new node listens to its first data slots
 *
 * Line 0 - 1 - 2, then node 3 joins in range of 1 and 2. Once per superframe
 * node 3 sends one message to each neighbour, when IsReadyToSend() allows it.
 */
TEST_F(DeepRingTopologyTests, NeighboursListenToJoinerFromItsFirstDataSlot) {
    Build(4);
    LinkLine(3);
    for (int i = 0; i < 3; i++) {
        ASSERT_TRUE(StartNode(*net_[i]));
    }
    const uint32_t timeout = GetDiscoveryTimeout(*net_[0]) * 20;
    ASSERT_TRUE(RunUntil(
        timeout, [&]() { return MemberCount() == 3 && RoutesMatch3(); }));
    Run(3 * SuperframeMs());
    Link(3, 1);
    Link(3, 2);
    ASSERT_TRUE(StartNode(*net_[3]));
    ASSERT_TRUE(RunUntil(timeout, [&]() { return InNetwork(3); }));

    const uint32_t superframe = SuperframeMs();
    uint32_t unheard_ms[2] = {0, 0};
    std::vector<uint32_t> ids[2];
    uint32_t last_sent_at = 0;
    uint32_t next_id = 1;
    for (uint32_t elapsed = 0; elapsed < 6 * superframe; elapsed += kStepMs) {
        const bool due = ids[0].empty() || Now() - last_sent_at >= superframe;
        if (due && net_[3]->protocol->IsReadyToSend(net_[1]->address) &&
            net_[3]->protocol->IsReadyToSend(net_[2]->address)) {
            for (int neighbour = 1; neighbour <= 2; neighbour++) {
                ids[neighbour - 1].push_back(next_id);
                ASSERT_TRUE(SendMessage(*net_[3], *net_[neighbour],
                                        MakePayload(next_id++)));
            }
            last_sent_at = Now();
        }
        for (int neighbour = 1; neighbour <= 2; neighbour++) {
            if (ListeningGaps(3, neighbour) > 0) {
                unheard_ms[neighbour - 1] += kStepMs;
            }
        }
        Run(kStepMs);
    }
    Run(2 * superframe);

    for (int neighbour = 1; neighbour <= 2; neighbour++) {
        int lost = 0;
        for (uint32_t id : ids[neighbour - 1]) {
            lost += Received(neighbour, id) ? 0 : 1;
        }
        printf(
            "[JOIN] node %d did not listen to node 3 for %u ms (%.2f "
            "superframes), lost %d of %zu accepted messages\n",
            neighbour, unheard_ms[neighbour - 1],
            static_cast<double>(unheard_ms[neighbour - 1]) / SuperframeMs(),
            lost, ids[neighbour - 1].size());
        EXPECT_EQ(unheard_ms[neighbour - 1], 0u) << "neighbour " << neighbour;
        EXPECT_EQ(lost, 0) << "neighbour " << neighbour;
    }
}

}  // namespace test
}  // namespace loramesher
