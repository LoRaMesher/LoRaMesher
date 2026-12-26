/**
 * @file missed_layout_beacon_bench_test.cpp
 * @brief A member does not receive the one sync beacon that announces a new
 *        superframe length: how long until it follows the manager again
 *
 * A node joins a network in which every node hears every other one, so the
 * manager adds a control slot and the superframe grows. One member receives
 * neither that beacon nor its forwarded copies. Every test prints one
 * `[MISSED]` line.
 */

#include <gtest/gtest.h>

#include "data_band_bench_fixture.hpp"

namespace loramesher {
namespace test {

class MissedLayoutBeaconBench : public DataBandBenchFixture {
   protected:
    static constexpr int kVictim = 1;

    static std::vector<Edge> FullMesh(int n) {
        std::vector<Edge> edges;
        for (int i = 0; i < n; i++) {
            for (int j = i + 1; j < n; j++) {
                edges.push_back({i, j});
            }
        }
        return edges;
    }

    /**
     * @param members Nodes in the network before the join, manager included
     * @param far_joiner The new node hears one member only, so the network
     *        gets a second hop and the superframe grows by a sync slot and
     *        the slots of the node in one step
     */
    void RunMissedBeacon(int members, bool far_joiner = false) {
        Build(far_joiner ? "missed-depth" : "missed-length", members + 1,
              FullMesh(members + 1));
        if (far_joiner) {
            for (int i = 0; i < members; i++) {
                if (i != members - 1) {
                    Link(i, members, false);
                }
            }
        }
        for (int i = 0; i < members; i++) {
            ASSERT_TRUE(StartNode(*net_[i]));
        }
        const std::vector<TestNode*> first(net_.begin(),
                                           net_.begin() + members);
        ASSERT_TRUE(WaitForNetworkFormation(first, members - 1));
        ASSERT_TRUE(RunUntil(80, [this, members]() {
            for (int i = 0; i < members; i++) {
                if (!InNetwork(i) ||
                    net_[i]->protocol->GetSlotTable().size() !=
                        net_[0]->protocol->GetSlotTable().size()) {
                    return false;
                }
            }
            return true;
        }));
        RunSuperframes(6);

        std::atomic<bool> dropping{false};
        const uint32_t victim_address = net_[kVictim]->address;
        virtual_network_.SetDropFilter([&dropping, victim_address](
                                           uint32_t, uint32_t to,
                                           const std::vector<uint8_t>& data) {
            return dropping && to == victim_address && data.size() > 4 &&
                   data[4] == static_cast<uint8_t>(MessageType::SYNC_BEACON);
        });
        const uint32_t old_slots = SuperframeSlots();
        const uint32_t old_superframe_ms = SuperframeMs();
        uint32_t changed_at = 0;
        uint32_t drop_until = 0;
        uint32_t followed_at = 0;
        uint32_t new_slots = 0;
        int most_missed = 0;
        bool fault_recovery = false;
        uint32_t back_at = 0;
        on_step_ = [&]() {
            const uint32_t slots = SuperframeSlots();
            if (changed_at == 0 && slots != old_slots) {
                changed_at = Now();
                new_slots = slots;
                drop_until = changed_at + old_superframe_ms / 2;
            }
            dropping = changed_at != 0 && Now() < drop_until;
            if (changed_at == 0) {
                return;
            }
            const auto state = net_[kVictim]->protocol->GetState();
            most_missed = std::max<int>(
                most_missed, Net(kVictim)->GetMissedSyncBeaconCount());
            fault_recovery |= state == ProtocolState::FAULT_RECOVERY;
            const bool follows =
                state == ProtocolState::NORMAL_OPERATION &&
                net_[kVictim]->protocol->GetSlotTable().size() == slots;
            if (followed_at == 0 && follows) {
                followed_at = Now();
            }
            if (follows && Net(kVictim)->GetMissedSyncBeaconCount() == 0) {
                back_at = back_at ? back_at : Now();
            } else {
                back_at = 0;
            }
        };

        ASSERT_TRUE(StartNode(*net_[members]));
        RunUntil(80, [&]() { return changed_at != 0; });
        ASSERT_NE(changed_at, 0u) << "the superframe did not change";
        const uint32_t new_superframe_ms = new_slots * SlotMs();
        AdvanceTime(30 * new_superframe_ms, 0, kStepMs);
        on_step_ = nullptr;
        virtual_network_.SetDropFilter(nullptr);

        printf(
            "[MISSED] scenario=%s variant=%s seed=%u members=%d old_slots=%u "
            "new_slots=%u followed_after_superframes=%.2f "
            "steady_after_superframes=%.2f most_missed=%d fault_recovery=%d "
            "state_end=%d slots_end=%zu\n",
            scenario_.c_str(), GetParam().variant.name, GetParam().seed,
            members, old_slots, new_slots,
            followed_at ? static_cast<double>(followed_at - changed_at) /
                              new_superframe_ms
                        : -1.0,
            back_at
                ? static_cast<double>(back_at - changed_at) / new_superframe_ms
                : -1.0,
            most_missed, fault_recovery ? 1 : 0,
            static_cast<int>(net_[kVictim]->protocol->GetState()),
            net_[kVictim]->protocol->GetSlotTable().size());
        fflush(stdout);
        EXPECT_EQ(ManagerCount(), 1);
    }
};

TEST_P(MissedLayoutBeaconBench, Members3) {
    RunMissedBeacon(3);
}

TEST_P(MissedLayoutBeaconBench, Members4) {
    RunMissedBeacon(4);
}

TEST_P(MissedLayoutBeaconBench, Members5) {
    RunMissedBeacon(5);
}

TEST_P(MissedLayoutBeaconBench, Members6) {
    RunMissedBeacon(6);
}

TEST_P(MissedLayoutBeaconBench, Members8) {
    RunMissedBeacon(8);
}

TEST_P(MissedLayoutBeaconBench, Members12) {
    RunMissedBeacon(12);
}

TEST_P(MissedLayoutBeaconBench, SecondHop3) {
    RunMissedBeacon(3, true);
}

TEST_P(MissedLayoutBeaconBench, SecondHop4) {
    RunMissedBeacon(4, true);
}

TEST_P(MissedLayoutBeaconBench, SecondHop6) {
    RunMissedBeacon(6, true);
}

TEST_P(MissedLayoutBeaconBench, SecondHop8) {
    RunMissedBeacon(8, true);
}

INSTANTIATE_TEST_SUITE_P(Variants, MissedLayoutBeaconBench,
                         ::testing::ValuesIn(AllBenchParams()), BenchParamName);

}  // namespace test
}  // namespace loramesher
