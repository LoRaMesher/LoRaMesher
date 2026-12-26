/**
 * @file duty_hold_test.cpp
 * @brief Sixteen nodes join a manager that is at its duty cycle limit
 *
 * The manager runs alone for one window of its duty cycle ledger, 10
 * minutes here, and the test reads the time on air of its beacons and
 * routing frames in that window. In one case the limit is then set to
 * that figure plus three join answers, so the frames that are never held
 * fit it and little is left. The manager runs alone for one
 * more window so that its account is full. Then fifteen nodes in range
 * start. The manager keeps sending beacons and routing frames, and its
 * join answers wait in the queue until they fit the limit. The other case
 * is the same run with the default limit of 1 %.
 *
 * Each case prints one `[DUTY-HOLD]` line with the time the network took
 * to form after the fifteen nodes started.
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

class DutyHoldTests : public RoutingTestFixture,
                      public ::testing::WithParamInterface<bool> {
   protected:
    using ProtocolState = protocols::lora_mesh::INetworkService::ProtocolState;

    static constexpr AddressType kBaseAddress = 0x1000;
    static constexpr uint32_t kStepMs = 10;
    static constexpr int kNodes = 16;
    static constexpr uint32_t kWindowMs = 600000;

    void Build() {
        for (int i = 0; i < kNodes; i++) {
            CreateNode(
                "N" + std::to_string(i),
                static_cast<AddressType>(kBaseAddress + i),
                i == 0 ? NodeRole::NETWORK_MANAGER : NodeRole::NODE_ONLY);
            net_.push_back(nodes_.back().get());
        }
        for (int i = 0; i < kNodes; i++) {
            for (int j = i + 1; j < kNodes; j++) {
                SetLinkStatus(*net_[i], *net_[j], true);
            }
        }
    }

    bool RunUntil(uint32_t timeout_ms, std::function<bool()> condition) {
        return AdvanceTime(timeout_ms, timeout_ms, kStepMs, 0,
                           std::move(condition));
    }

    uint32_t Now() { return GetRTOS().getTickCount(); }

    bool InNetwork(int index) {
        const auto state = net_[index]->protocol->GetState();
        return state == ProtocolState::NORMAL_OPERATION ||
               state == ProtocolState::NETWORK_MANAGER;
    }

    int NodesInNetwork() {
        int count = 0;
        for (int i = 0; i < kNodes; i++) {
            count += InNetwork(i) ? 1 : 0;
        }
        return count;
    }

    /// Frames @p node put on the air so far
    size_t FramesFrom(TestNode& node) {
        return node.hardware_manager->GetDutyCycleStatus().frames;
    }

    std::vector<TestNode*> net_;
};

TEST_P(DutyHoldTests, SixteenNodesFormWithTheManagerAtItsLimit) {
    const bool at_limit = GetParam();
    Build();
    TestNode& manager = *net_[0];
    ASSERT_TRUE(StartNode(manager));

    // What the manager alone sends in one window
    DutyCycleConfig window;
    window.window_ms = kWindowMs;
    ASSERT_TRUE(manager.hardware_manager->ConfigureDutyCycle(window));
    RunUntil(kWindowMs, []() { return false; });
    const DutyCycleStatus alone =
        manager.hardware_manager->GetDutyCycleStatus();
    ASSERT_GT(alone.airtime_ms, 0u);
    const uint32_t answer_ms = manager.hardware_manager->getTimeOnAir(25);

    if (at_limit) {
        DutyCycleConfig tight = window;
        // The account spans up to one sixtieth more than the window
        tight.limit =
            static_cast<float>(alone.airtime_ms + alone.airtime_ms / 60 +
                               3 * answer_ms) /
            static_cast<float>(kWindowMs);
        ASSERT_TRUE(manager.hardware_manager->ConfigureDutyCycle(tight));
    }
    // The account is full again after one more window
    RunUntil(kWindowMs + kWindowMs / 60, []() { return false; });
    const DutyCycleStatus before =
        manager.hardware_manager->GetDutyCycleStatus();
    EXPECT_EQ(manager.protocol->GetDutyHoldStats().held_frames, 0u);

    for (int i = 1; i < kNodes; i++) {
        ASSERT_TRUE(StartNode(*net_[i]));
    }
    const uint32_t joiners_started_at = Now();
    const size_t frames_before = FramesFrom(manager);
    bool was_holding = false;
    uint32_t most_used_ms = 0;
    const bool formed = RunUntil(6 * kWindowMs, [&]() {
        was_holding =
            was_holding || manager.protocol->GetDutyHoldStats().holding;
        return NodesInNetwork() == kNodes;
    });
    const uint32_t formed_after_ms = Now() - joiners_started_at;
    // The count of the window that ends now, and of the ones after it
    for (int i = 0; i < 3; i++) {
        most_used_ms =
            std::max(most_used_ms,
                     manager.hardware_manager->GetDutyCycleStatus().airtime_ms);
        RunUntil(kWindowMs / 2, []() { return false; });
    }
    const DutyCycleStatus after =
        manager.hardware_manager->GetDutyCycleStatus();
    const auto held = manager.protocol->GetDutyHoldStats();

    std::printf(
        "[DUTY-HOLD] at_limit=%d formed=%d in_network=%d formed_after_ms=%u "
        "held_frames=%u holding_at_end=%d alone_ms=%u answer_ms=%u "
        "budget_ms=%u used_before_ms=%u most_used_ms=%u used_after_ms=%u "
        "manager_frames=%zu\n",
        at_limit ? 1 : 0, formed ? 1 : 0, NodesInNetwork(), formed_after_ms,
        held.held_frames, held.holding ? 1 : 0, alone.airtime_ms, answer_ms,
        after.budget_ms, before.airtime_ms, most_used_ms, after.airtime_ms,
        FramesFrom(manager) - frames_before);
    std::fflush(stdout);

    EXPECT_TRUE(formed) << NodesInNetwork() << " of " << kNodes
                        << " nodes in the network";
    EXPECT_EQ(NodesInNetwork(), kNodes);
    // Beacons and routing frames went out all the time
    EXPECT_GT(FramesFrom(manager), frames_before);
    if (at_limit) {
        EXPECT_TRUE(was_holding);
        EXPECT_GT(held.held_frames, 0u);
    } else {
        EXPECT_FALSE(was_holding);
        EXPECT_EQ(held.held_frames, 0u);
    }
}

INSTANTIATE_TEST_SUITE_P(Duty, DutyHoldTests, ::testing::Bool(),
                         [](const ::testing::TestParamInfo<bool>& info) {
                             return info.param ? "AtItsLimit" : "EmptyCount";
                         });

}  // namespace test
}  // namespace loramesher
