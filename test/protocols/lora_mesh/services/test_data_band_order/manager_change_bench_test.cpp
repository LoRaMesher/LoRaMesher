/**
 * @file manager_change_bench_test.cpp
 * @brief Members of one manager come under another manager of the same
 *        network: who holds which control slot index afterwards, and what
 *        the change costs
 *
 * A network is split in two halves that cannot hear each other. The half
 * without the manager elects its own, which keeps the network id, and both
 * managers admit new nodes, so both hand out the same control slot indices.
 * Then the halves hear each other again: the manager with the higher
 * address yields and its members come under the other one. Every test
 * prints one `[MGRCHANGE]` line.
 */

#include <gtest/gtest.h>

#include <map>

#include "data_band_bench_fixture.hpp"

namespace loramesher {
namespace test {

class ManagerChangeBench : public DataBandBenchFixture {
   protected:
    static constexpr int kKept = 0;     ///< Manager that keeps the network
    static constexpr int kYielder = 1;  ///< Manager elected in the other half

    struct Sent {
        int to;
        uint32_t id;
    };

    /**
     * @brief Node 0 manages the network, node 1 can be elected, the others
     *        only join
     *
     * Node 0 has the lowest address, so node 1 yields to it.
     */
    void BuildHalves(const std::string& scenario, int movers, int stayers) {
        scenario_ = scenario;
        movers_ = movers;
        stayers_ = stayers;
        const int n = 2 + movers + stayers;
        const BenchVariant variant = GetParam().variant;
        auto customizer = [variant](LoRaMeshProtocolConfig& config) {
            config.setDataBandOrder(variant.interleaved
                                        ? DataBandOrder::INTERLEAVED
                                        : DataBandOrder::ASCENDING);
        };
        for (int i = 0; i < n; i++) {
            CreateNode("N" + std::to_string(i),
                       static_cast<AddressType>(kBaseAddress + i),
                       i == kKept      ? NodeRole::NETWORK_MANAGER
                       : i == kYielder ? NodeRole::AUTO
                                       : NodeRole::NODE_ONLY,
                       PinConfig(), RadioConfig(), customizer);
            net_.push_back(nodes_.back().get());
        }
        receptions_.assign(n, {});
        for (int i = 0; i < n; i++) {
            InstallReceiveCallback(i);
            for (int j = i + 1; j < n; j++) {
                SetLinkStatus(*net_[i], *net_[j], false);
            }
        }
        virtual_network_.SetTransmitObserver(
            [this](uint32_t source, uint32_t start, uint32_t toa,
                   const std::vector<uint8_t>& data) {
                CountJoinFrames(source, start, toa, data);
                OnTransmit(source, start, toa, data);
            });
    }

    bool IsMover(int i) const { return i >= 2 && i < 2 + movers_; }

    bool InYielderHalf(int i) const { return i == kYielder || IsMover(i); }

    /// Link every pair of one half, or every pair across the halves
    void LinkHalves(bool across, bool active) {
        for (int i = 0; i < Size(); i++) {
            for (int j = i + 1; j < Size(); j++) {
                if ((InYielderHalf(i) != InYielderHalf(j)) == across) {
                    Link(i, j, active);
                }
            }
        }
    }

    void CountJoinFrames(uint32_t source, uint32_t start, uint32_t toa,
                         const std::vector<uint8_t>& data) {
        std::lock_guard<std::mutex> lock(join_mutex_);
        const uint8_t type = data.size() > 4 ? data[4] : 0;
        const int index = IndexOf(source);
        const bool is_request =
            type == static_cast<uint8_t>(MessageType::JOIN_REQUEST);
        while (!on_air_.empty() && on_air_.front().end + 10000 < start) {
            on_air_.pop_front();
        }
        for (const auto& other : on_air_) {
            const bool other_request =
                other.type == static_cast<uint8_t>(MessageType::JOIN_REQUEST);
            if (other.source != index && other.end > start &&
                other.start < start + toa && (is_request || other_request)) {
                join_overlaps_++;
            }
        }
        on_air_.push_back({index, start, start + toa, type});
        join_requests_ += is_request ? 1 : 0;
    }

    void Send(int from, int to) {
        const uint32_t id = next_id_++;
        if (SendMessage(*net_[from], *net_[to], MakePayload(id, 8))) {
            sent_.push_back({to, id});
        } else {
            refused_++;
        }
    }

    /// Every mover sends to the next one, every stayer to the manager
    void SendRound() {
        for (int i = 2; i < Size(); i++) {
            if (!IsMover(i)) {
                Send(i, kKept);
            } else if (movers_ > 1) {
                Send(i, 2 + (i - 2 + 1) % movers_);
            }
        }
    }

    /// Nodes that follow node 0, and control slot indices two of them hold
    void CountFollowers(int& followers, int& shared_indices) {
        std::map<uint8_t, int> holders;
        followers = 0;
        for (int i = 0; i < Size(); i++) {
            if (InNetwork(i) &&
                Net(i)->GetNetworkManagerAddress() == net_[kKept]->address) {
                followers++;
                holders[Net(i)->GetMyControlSlotIndex()]++;
            }
        }
        shared_indices = 0;
        for (const auto& entry : holders) {
            shared_indices += entry.second > 1 ? 1 : 0;
        }
    }

    bool HalvesFormed() {
        for (int i = 0; i < Size(); i++) {
            const AddressType manager =
                net_[InYielderHalf(i) ? kYielder : kKept]->address;
            if (!InNetwork(i) ||
                Net(i)->GetNetworkManagerAddress() != manager) {
                return false;
            }
        }
        return true;
    }

    /**
     * @brief Split, let both halves grow, join them again and measure
     *
     * @param rounds Superframes measured after the halves hear each other
     */
    void RunSplitAndHeal(int movers, int stayers, int rounds) {
        BuildHalves("split-heal", movers, stayers);
        Link(kKept, kYielder, true);
        ASSERT_TRUE(StartNode(*net_[kKept]));
        ASSERT_TRUE(RunUntilState(kKept, 20000));
        ASSERT_TRUE(StartNode(*net_[kYielder]));
        ASSERT_TRUE(WaitForNetworkFormation({net_[kKept], net_[kYielder]}, 1));
        RunSuperframes(3);

        // The second node loses the manager and takes over the network id
        Link(kKept, kYielder, false);
        ASSERT_TRUE(RunUntil(60, [this]() {
            return net_[kYielder]->protocol->GetState() ==
                   ProtocolState::NETWORK_MANAGER;
        })) << "the cut-off node did not become a manager";
        ASSERT_EQ(Net(kYielder)->GetNetworkId(), Net(kKept)->GetNetworkId());

        // Both halves grow: each manager hands out indices on its own
        LinkHalves(false, true);
        for (int i = 2; i < Size(); i++) {
            ASSERT_TRUE(StartNode(*net_[i]));
        }
        ASSERT_TRUE(RunUntil(40 + 6 * Size(), [this]() {
            return HalvesFormed();
        })) << "the halves did not form";
        RunSuperframes(8);
        ASSERT_TRUE(HalvesFormed());
        const std::string indices_before = ControlIndices();

        // The halves hear each other again
        WaitForSlot(0);
        LinkHalves(true, true);
        const uint32_t healed_at = Now();
        const uint32_t requests_before = join_requests_;
        const uint32_t join_overlaps_before = join_overlaps_;
        const uint32_t data_overlaps_before = data_overlaps_;
        const uint32_t control_overlaps_before = control_overlaps_;
        uint32_t settled_at = 0;
        int shared_index_superframes = 0;
        int followers = 0;
        int shared = 0;
        for (int round = 0; round < rounds; round++) {
            WaitForSlot(0);
            SendRound();
            WaitForSlot(DataBand().first);
            CountFollowers(followers, shared);
            shared_index_superframes += shared > 0 ? 1 : 0;
            if (settled_at == 0 && followers == Size() && shared == 0 &&
                ManagerCount() == 1) {
                settled_at = Now();
            } else if (followers != Size() || shared != 0) {
                settled_at = 0;
            }
        }
        RunSuperframes(4);
        CountFollowers(followers, shared);

        int delivered = 0;
        for (const auto& message : sent_) {
            delivered += FindReception(message.to, message.id) ? 1 : 0;
        }
        uint32_t manager_changes = 0;
        for (int i = 0; i < Size(); i++) {
            manager_changes += Net(i)->GetManagerChanges();
        }
        const uint32_t superframe_ms = SuperframeMs();
        printf(
            "[MGRCHANGE] scenario=%s variant=%s seed=%u movers=%d stayers=%d "
            "managers=%d followers=%d shared_indices_end=%d "
            "shared_index_superframes=%d settled_superframes=%.1f "
            "manager_changes=%u join_requests=%u join_overlaps=%u "
            "control_overlaps=%u data_overlaps=%u sent=%zu refused=%d "
            "delivered=%d sf_slots=%u indices_before=%s indices_end=%s\n",
            scenario_.c_str(), GetParam().variant.name, GetParam().seed,
            movers_, stayers_, ManagerCount(), followers, shared,
            shared_index_superframes,
            settled_at
                ? static_cast<double>(settled_at - healed_at) / superframe_ms
                : -1.0,
            manager_changes, join_requests_ - requests_before,
            join_overlaps_ - join_overlaps_before,
            control_overlaps_.load() - control_overlaps_before,
            data_overlaps_.load() - data_overlaps_before, sent_.size(),
            refused_, delivered, SuperframeSlots(), indices_before.c_str(),
            ControlIndices().c_str());
        fflush(stdout);

        EXPECT_EQ(ManagerCount(), 1);
        EXPECT_EQ(net_[kKept]->protocol->GetState(),
                  ProtocolState::NETWORK_MANAGER);
        EXPECT_EQ(followers, Size());
        EXPECT_EQ(shared, 0)
            << "two nodes hold one control slot index: " << ControlIndices();
    }

    struct OnAir {
        int source;
        uint32_t start;
        uint32_t end;
        uint8_t type;
    };

    int movers_ = 0;
    int stayers_ = 0;
    std::mutex join_mutex_;
    std::deque<OnAir> on_air_;
    uint32_t join_requests_ = 0;
    uint32_t join_overlaps_ = 0;
    std::vector<Sent> sent_;
    int refused_ = 0;
};

TEST_P(ManagerChangeBench, TenMembersChangeManager) {
    RunSplitAndHeal(10, 4, 40);
}

TEST_P(ManagerChangeBench, TwentyMembersChangeManager) {
    RunSplitAndHeal(20, 4, 50);
}

/**
 * @brief Runs in every test run, for both data band orders
 */
class ManagerChangeTest : public ManagerChangeBench {
   protected:
    void SetUp() override {
        RoutingTestFixture::SetUp();
        UseTestSeed(GetParam().seed);
    }
};

TEST_P(ManagerChangeTest, MembersOfTheYieldingManagerGetNewIndices) {
    RunSplitAndHeal(3, 1, 24);
}

INSTANTIATE_TEST_SUITE_P(Variants, ManagerChangeBench,
                         ::testing::ValuesIn(AllBenchParams()), BenchParamName);

INSTANTIATE_TEST_SUITE_P(Orders, ManagerChangeTest,
                         ::testing::Values(BenchParam{{"off", false}, 42},
                                           BenchParam{{"interleaved", true},
                                                      42}),
                         BenchParamName);

}  // namespace test
}  // namespace loramesher
