/**
 * @file listen_window_bench_test.cpp
 * @brief Formation, join and delivery with the listen window on and off,
 * without and with a network key
 *
 * Each case forms a network without its last node, lets that node join the
 * running network, sends unicast traffic between the manager and the
 * deepest node and then lets the network run. It prints one
 * `[LISTEN-BENCH]` line with the times, the deliveries, the share of time
 * the nodes were in the network and the share of time their radios were in
 * receive mode.
 *
 * The cases run only when LORAMESHER_LISTEN_BENCH=1.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include "../test_data_band_order/data_band_bench_fixture.hpp"
#include "security/build_options.hpp"
#if LORAMESHER_ENABLE_AUTHENTICATED_MODE
#include "security/memory_security_store.hpp"
#endif

namespace loramesher {
namespace test {

class ListenWindowBench : public DataBandBenchFixture {
   protected:
    static bool Enabled() {
        const char* value = std::getenv("LORAMESHER_LISTEN_BENCH");
        return value != nullptr && value[0] == '1';
    }

    void SetUp() override {
        RoutingTestFixture::SetUp();
        UseTestSeed(GetParam().seed);
        if (!Enabled()) {
            GTEST_SKIP() << "Long-running benchmark; set "
                            "LORAMESHER_LISTEN_BENCH=1 to run it";
        }
        if (WithKey() && !security::kAuthenticatedModeBuilt) {
            GTEST_SKIP() << "built without authenticated mode";
        }
    }

    /// Variants "on" and "onkey" have the listen window
    bool WindowOn() const {
        return std::string(GetParam().variant.name).rfind("on", 0) == 0;
    }

    /// Variants "offkey" and "onkey" have a network key
    bool WithKey() const {
        return std::string(GetParam().variant.name).find("key") !=
               std::string::npos;
    }

    void CustomizeNodeConfig(LoRaMeshProtocolConfig& config) override {
        config.setShortListenWindow(WindowOn());
#if LORAMESHER_ENABLE_AUTHENTICATED_MODE
        if (WithKey()) {
            static constexpr security::Key128 kNetworkKey = {
                0x10, 0x21, 0x32, 0x43, 0x54, 0x65, 0x76, 0x87,
                0x98, 0xA9, 0xBA, 0xCB, 0xDC, 0xED, 0xFE, 0x0F};
            stores_.push_back(
                std::make_shared<security::MemorySecurityStore>());
            config.setNetworkKey(kNetworkKey);
            config.setSecurityStore(stores_.back());
        }
#endif
    }

    RadioConfig NodeRadioConfig() const override {
        RadioConfig config;
        config.setSpreadingFactor(spreading_factor_);
        return config;
    }

    struct Delivery {
        int sent = 0;
        int delivered = 0;
        uint64_t delay_sum_ms = 0;
        uint32_t delay_max_ms = 0;
    };

    void Measure(int from, int to, bool large, int phase, Delivery& out) {
        const int hops = Distances()[from][to];
        WaitForSlot(PhaseSlot(phase));
        const uint32_t id = next_id_++;
        const uint32_t sent_at = Now();
        Result sent =
            SendMessage(*net_[from], *net_[to],
                        MakePayload(id, large ? LargePayloadSize() : 8));
        if (!sent) {
            return;
        }
        out.sent++;
        if (RunUntil(hops + 4, [this, to, id]() {
                return FindReception(to, id) != nullptr;
            })) {
            const uint32_t delay = FindReception(to, id)->time_ms - sent_at;
            out.delivered++;
            out.delay_sum_ms += delay;
            out.delay_max_ms = std::max(out.delay_max_ms, delay);
        }
    }

    void Run(const std::string& scenario, int n, const std::vector<Edge>& edges,
             int deepest) {
        Build(scenario, n, edges);
        const int last = n - 1;

        // The network without its last node
        const uint32_t start_ms = Now();
        std::vector<TestNode*> first(net_.begin(), net_.end() - 1);
        for (auto* node : first) {
            ASSERT_TRUE(StartNode(*node));
        }
        const bool formed = WaitForNetworkFormation(first, n - 2);
        const uint32_t form_ms = Now() - start_ms;
        RunSuperframes(4);

        // The last node joins the running network
        const uint32_t join_start_ms = Now();
        ASSERT_TRUE(StartNode(*net_[last]));
        const bool joined = RunUntilState(
            last, GetDiscoveryTimeout(*net_[last]) + 40 * SuperframeMs());
        const uint32_t join_ms = Now() - join_start_ms;
        const bool converged = WaitConverged(60);

        // From here on: who is in the network, and the radios
        std::vector<uint64_t> in_network(n, 0);
        uint64_t steps = 0;
        int fault_recoveries = 0;
        std::vector<ProtocolState> last_state(n);
        for (int i = 0; i < n; i++) {
            last_state[i] = net_[i]->protocol->GetState();
        }
        on_step_ = [&]() {
            steps++;
            for (int i = 0; i < n; i++) {
                in_network[i] += InNetwork(i) ? 1 : 0;
                const ProtocolState state = net_[i]->protocol->GetState();
                if (state != last_state[i] &&
                    state == ProtocolState::FAULT_RECOVERY) {
                    fault_recoveries++;
                }
                last_state[i] = state;
            }
        };
        const uint32_t measure_start_ms = Now();
        std::vector<uint32_t> receive_before(n);
        for (int i = 0; i < n; i++) {
            receive_before[i] = net_[i]->network_adapter->GetReceiveTimeMs();
        }

        Delivery delivery;
        for (int phase = 0; phase < 4; phase++) {
            Measure(deepest, 0, false, phase, delivery);
            Measure(0, deepest, false, phase, delivery);
            Measure(deepest, 0, true, phase, delivery);
            Measure(0, deepest, true, phase, delivery);
        }
        RunSuperframes(10);
        on_step_ = nullptr;

        const uint32_t measured_ms = Now() - measure_start_ms;
        double in_network_sum = 0.0;
        double in_network_min = 100.0;
        double receive_members = 0.0;
        double receive_manager = 0.0;
        for (int i = 0; i < n; i++) {
            const double share =
                steps ? 100.0 * static_cast<double>(in_network[i]) /
                            static_cast<double>(steps)
                      : 0.0;
            in_network_sum += share;
            in_network_min = std::min(in_network_min, share);
            const double receive =
                100.0 *
                (net_[i]->network_adapter->GetReceiveTimeMs() -
                 receive_before[i]) /
                static_cast<double>(measured_ms);
            if (i == 0) {
                receive_manager = receive;
            } else {
                receive_members += receive / (n - 1);
            }
        }

        printf(
            "[LISTEN-BENCH] scenario=%s sf=%u window=%s seed=%u nodes=%d "
            "formed=%d form_ms=%u joined=%d join_ms=%u converged=%d "
            "sent=%d delivered=%d delay_mean_ms=%u delay_max_ms=%u "
            "in_network_pct=%.2f in_network_min_pct=%.2f "
            "fault_recoveries=%d rx_manager_pct=%.1f rx_members_pct=%.1f "
            "slot_ms=%u sf_slots=%u\n",
            scenario.c_str(), spreading_factor_, GetParam().variant.name,
            GetParam().seed, n, formed ? 1 : 0, form_ms, joined ? 1 : 0,
            join_ms, converged ? 1 : 0, delivery.sent, delivery.delivered,
            delivery.delivered ? static_cast<uint32_t>(delivery.delay_sum_ms /
                                                       delivery.delivered)
                               : 0,
            delivery.delay_max_ms, in_network_sum / n, in_network_min,
            fault_recoveries, receive_manager, receive_members, SlotMs(),
            SuperframeSlots());
        fflush(stdout);
        EXPECT_TRUE(formed);
        EXPECT_TRUE(joined);
    }

    uint8_t spreading_factor_ = 7;
#if LORAMESHER_ENABLE_AUTHENTICATED_MODE
    /// One store per node of a network with a key
    std::vector<std::shared_ptr<security::MemorySecurityStore>> stores_;
#endif
};

TEST_P(ListenWindowBench, Line5Sf7) {
    spreading_factor_ = 7;
    Run("line5", 5, LineEdges(5), 4);
}

TEST_P(ListenWindowBench, Tree7Sf7) {
    spreading_factor_ = 7;
    Run("tree7", 7, TreeEdges(7), 6);
}

TEST_P(ListenWindowBench, Line5Sf10) {
    spreading_factor_ = 10;
    Run("line5", 5, LineEdges(5), 4);
}

TEST_P(ListenWindowBench, Tree7Sf10) {
    spreading_factor_ = 10;
    Run("tree7", 7, TreeEdges(7), 6);
}

namespace {
std::vector<BenchParam> ListenBenchParams() {
    static const BenchVariant kVariants[] = {
        {"off", false}, {"on", false}, {"offkey", false}, {"onkey", false}};
    std::vector<BenchParam> params;
    for (const auto& variant : kVariants) {
        for (uint32_t seed = 1; seed <= 10; seed++) {
            params.push_back({variant, seed});
        }
    }
    return params;
}
}  // namespace

INSTANTIATE_TEST_SUITE_P(Window, ListenWindowBench,
                         ::testing::ValuesIn(ListenBenchParams()),
                         BenchParamName);

}  // namespace test
}  // namespace loramesher
