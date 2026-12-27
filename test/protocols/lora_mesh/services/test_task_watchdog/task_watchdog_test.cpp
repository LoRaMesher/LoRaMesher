/**
 * @file task_watchdog_test.cpp
 * @brief The library's tasks under the simulated task watchdog, in running
 *        networks
 *
 * The mock RTOS records which tasks subscribe, every feed, and every task
 * that stays subscribed for longer than the timeout without feeding. The
 * nodes are told a generous platform timeout so that they start, and the
 * simulated watchdog is then set to exactly the timeout the library says it
 * needs: a healthy network must not trip it, a task that stops looping must.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <iostream>
#include <thread>

#include "../test_node_reboot/node_reboot_fixture.hpp"
#include "types/configurations/network_preset.hpp"

namespace loramesher {
namespace test {
namespace {

class TaskWatchdogTest : public NodeRebootFixture {
   protected:
    /// Platform timeout stated to the nodes, long enough for every test
    static constexpr uint32_t kStatedTimeoutMs = 120000;

    void SetUp() override {
        NodeRebootFixture::SetUp();
        Mock()->ResetWatchdog();
    }

    void TearDown() override {
        NodeRebootFixture::TearDown();
        Mock()->ResetWatchdog();
    }

    static os::RTOSMock* Mock() {
        return static_cast<os::RTOSMock*>(&GetRTOS());
    }

    static std::string AddressOf(const TestNode& node) {
        char addr_str[8];
        snprintf(addr_str, sizeof(addr_str), "0x%04X", node.address);
        return addr_str;
    }

    /// A network whose nodes all have the task watchdog switch on
    static NetworkSpec WatchedSpec(
        int node_count, uint32_t stated_timeout_ms = kStatedTimeoutMs) {
        NetworkSpec spec;
        spec.topology = Topology::kStar;
        spec.node_count = node_count;
        spec.member_role = NodeRole::NODE_ONLY;
        spec.extra_config =
            [stated_timeout_ms](LoRaMeshProtocolConfig& config) {
                TaskWatchdogConfig task_watchdog;
                task_watchdog.enabled = true;
                task_watchdog.platform_timeout_ms = stated_timeout_ms;
                config.setTaskWatchdog(task_watchdog);
            };
        return spec;
    }

    /**
     * @brief Set the simulated watchdog to the longest timeout any of
     *        @p nodes says it needs, and return it
     */
    uint32_t TightenWatchdog(const std::vector<TestNode*>& nodes) {
        uint32_t required_ms = 0;
        for (auto* node : nodes) {
            required_ms = std::max(
                required_ms,
                node->protocol->GetTaskHealth().watchdog_required_timeout_ms);
        }
        Mock()->SetWatchdogTimeoutMs(required_ms);
        return required_ms;
    }

    /// Names of the tasks of @p node that are subscribed now
    static std::vector<std::string> WatchedTasksOf(const TestNode& node) {
        return Mock()->GetWatchedTaskNames(AddressOf(node));
    }

    static bool IsWatched(const TestNode& node, const std::string& task) {
        const auto watched = WatchedTasksOf(node);
        return std::find(watched.begin(), watched.end(), task) != watched.end();
    }

    /**
     * @brief Run until the protocol task, the superframe task and the radio
     *        event task of @p node are subscribed at the same time
     *
     * The radio event task is out of the watchdog whenever the radio sleeps,
     * so the three are together only while the node listens.
     */
    bool WaitUntilAllThreeWatched(const TestNode& node, uint32_t budget_ms) {
        return AdvanceTime(budget_ms, budget_ms, kStepMs, 0, [&]() {
            return WatchedTasksOf(node).size() == 3 &&
                   IsWatched(node, "LoRaMeshMain") &&
                   IsWatched(node, "SuperframeUpdate");
        });
    }

    static std::string DescribeTrips() {
        std::ostringstream out;
        for (const auto& trip : Mock()->GetWatchdogTrips()) {
            out << "\n  " << trip.task_name << " of " << trip.node_address
                << " at " << trip.time_ms << " ms, last feed at "
                << trip.last_feed_ms << " ms";
        }
        return out.str();
    }

    /**
     * @brief Run @p call for @p node on a helper thread while virtual time
     *        advances, as StopNode() does for Stop()
     */
    Result CallWhileTimeRuns(TestNode& node,
                             const std::function<Result()>& call) {
        std::atomic<bool> done{false};
        Result result = Result::Success();
        const std::string address = AddressOf(node);
        std::thread helper([&]() {
            GetRTOS().SetCurrentTaskNodeAddress(address.c_str());
            result = call();
            done.store(true, std::memory_order_release);
        });
        while (!done.load(std::memory_order_acquire)) {
            if (Mock()->HasExternalWait()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                if (done.load(std::memory_order_acquire) ||
                    !Mock()->HasExternalWait()) {
                    continue;
                }
                AdvanceTime(kStepMs);
            } else {
                std::this_thread::yield();
            }
        }
        helper.join();
        return result;
    }
};

TEST_F(TaskWatchdogTest, SwitchOffSubscribesNothingAndCountersAdvance) {
    NetworkSpec spec;
    spec.topology = Topology::kStar;
    spec.node_count = 3;
    spec.member_role = NodeRole::NODE_ONLY;
    auto nodes = BuildNetwork(spec);
    StartAndFormNetwork(nodes);
    ASSERT_FALSE(HasFatalFailure());

    std::vector<TaskHealth> before;
    for (auto* node : nodes) {
        before.push_back(node->protocol->GetTaskHealth());
    }
    EXPECT_TRUE(StaysHealthy(nodes, nodes.front()->address, superframe_ms_ * 5,
                             formed_network_id_))
        << DescribeNetwork(nodes);

    for (size_t i = 0; i < nodes.size(); ++i) {
        const TaskHealth health = nodes[i]->protocol->GetTaskHealth();
        EXPECT_FALSE(health.watchdog_enabled) << nodes[i]->name;
        EXPECT_FALSE(health.watchdog_active) << nodes[i]->name;
        EXPECT_FALSE(health.protocol_task_watched) << nodes[i]->name;
        EXPECT_FALSE(health.superframe_task_watched) << nodes[i]->name;
        EXPECT_FALSE(health.radio_task_watched) << nodes[i]->name;
        EXPECT_GT(health.protocol_task_loops, before[i].protocol_task_loops)
            << nodes[i]->name;
        EXPECT_GT(health.superframe_task_loops, before[i].superframe_task_loops)
            << nodes[i]->name;
        EXPECT_GT(health.radio_task_loops, before[i].radio_task_loops)
            << nodes[i]->name;
        // The timeout to configure is reported before the switch is used
        EXPECT_GT(health.watchdog_required_timeout_ms, 0u) << nodes[i]->name;
        EXPECT_EQ(health.watchdog_platform_timeout_ms, 5000u);
    }
    const auto stats = Mock()->GetWatchdogStats();
    EXPECT_EQ(stats.subscribes, 0u);
    EXPECT_EQ(stats.feeds, 0u);
    EXPECT_EQ(stats.pauses, 0u);
    EXPECT_TRUE(Mock()->GetWatchedTaskNames().empty());
}

TEST_F(TaskWatchdogTest, HealthyNetworkStaysUnderTheWatchdog) {
    auto nodes = BuildNetwork(WatchedSpec(3));
    Mock()->SetWatchdogTimeoutMs(kStatedTimeoutMs);
    StartAndFormNetwork(nodes);
    ASSERT_FALSE(HasFatalFailure());
    const uint32_t required_ms = TightenWatchdog(nodes);
    std::cout << "[watchdog] default radio settings: slot "
              << GetSlotDuration(*nodes.front()) << " ms, superframe "
              << superframe_ms_ << " ms, required timeout " << required_ms
              << " ms" << std::endl;
    // The SDK's 5 s cover the default configuration
    EXPECT_LE(required_ms, 5000u);

    const uint32_t feeds_before = Mock()->GetWatchdogStats().feeds;
    EXPECT_TRUE(StaysHealthy(nodes, nodes.front()->address, superframe_ms_ * 20,
                             formed_network_id_))
        << DescribeNetwork(nodes);
    EXPECT_EQ(ExpectDataFlows(*nodes[1], *nodes[0], 3), 3u);
    EXPECT_EQ(ExpectDataFlows(*nodes[0], *nodes[2], 3), 3u);

    for (auto* node : nodes) {
        EXPECT_TRUE(WaitUntilAllThreeWatched(*node, superframe_ms_ * 2))
            << node->name;
        const TaskHealth health = node->protocol->GetTaskHealth();
        EXPECT_TRUE(health.watchdog_enabled) << node->name;
        EXPECT_TRUE(health.watchdog_active) << node->name;
        EXPECT_TRUE(health.protocol_task_watched) << node->name;
        EXPECT_TRUE(health.superframe_task_watched) << node->name;
        EXPECT_EQ(health.watchdog_platform_timeout_ms, kStatedTimeoutMs);
    }
    EXPECT_GT(Mock()->GetWatchdogStats().feeds, feeds_before);
    EXPECT_TRUE(Mock()->GetWatchdogTrips().empty()) << DescribeTrips();
}

TEST_F(TaskWatchdogTest, StartFailsWhenTheStatedTimeoutIsTooShort) {
    auto nodes = BuildNetwork(WatchedSpec(1, 500));
    Result result = StartNode(*nodes.front());
    ASSERT_FALSE(result);
    EXPECT_EQ(result.getErrorCode(), LoraMesherErrorCode::kInvalidParameter);
    EXPECT_NE(result.GetErrorMessage().find("too short"), std::string::npos)
        << result.GetErrorMessage();
    EXPECT_TRUE(WatchedTasksOf(*nodes.front()).empty());
    AdvanceTime(3000);
    EXPECT_TRUE(WatchedTasksOf(*nodes.front()).empty());
    EXPECT_FALSE(nodes.front()->protocol->GetTaskHealth().watchdog_active);
    EXPECT_TRUE(Mock()->GetWatchdogTrips().empty()) << DescribeTrips();
}

TEST_F(TaskWatchdogTest, StartFailsWhenThePlatformTimeoutIsNotKnown) {
    auto nodes = BuildNetwork(WatchedSpec(1, 0));
    Mock()->SetWatchdogTimeoutMs(0);
    Result result = StartNode(*nodes.front());
    ASSERT_FALSE(result);
    EXPECT_NE(result.GetErrorMessage().find("not known"), std::string::npos)
        << result.GetErrorMessage();
    EXPECT_TRUE(WatchedTasksOf(*nodes.front()).empty());
}

TEST_F(TaskWatchdogTest, AutomaticFormFailsWhenThePlatformValueIsTooShort) {
    auto nodes = BuildNetwork(WatchedSpec(1, 0));
    Mock()->SetWatchdogTimeoutMs(500);
    Result result = StartNode(*nodes.front());
    ASSERT_FALSE(result);
    EXPECT_EQ(result.getErrorCode(), LoraMesherErrorCode::kInvalidParameter);
    const std::string message = result.GetErrorMessage();
    EXPECT_NE(message.find("500 ms is too short"), std::string::npos)
        << message;
    // The message names the call the application must add
    const TaskHealth health = nodes.front()->protocol->GetTaskHealth();
    EXPECT_FALSE(health.watchdog_active);
    EXPECT_EQ(health.watchdog_platform_timeout_ms, 500u);
    EXPECT_NE(message.find("withTaskWatchdog("), std::string::npos) << message;
    EXPECT_NE(message.find("esp_task_wdt_reconfigure"), std::string::npos)
        << message;
    EXPECT_TRUE(WatchedTasksOf(*nodes.front()).empty());
}

TEST_F(TaskWatchdogTest, StatedTimeoutWinsOverThePlatformValue) {
    // The platform value alone would refuse the start
    auto nodes = BuildNetwork(WatchedSpec(1));
    Mock()->SetWatchdogTimeoutMs(500);
    ASSERT_TRUE(StartNode(*nodes.front()));
    const TaskHealth health = nodes.front()->protocol->GetTaskHealth();
    EXPECT_TRUE(health.watchdog_active);
    EXPECT_EQ(health.watchdog_platform_timeout_ms, kStatedTimeoutMs);
}

TEST_F(TaskWatchdogTest, StatedTimeoutOfZeroTakesThePlatformValue) {
    auto nodes = BuildNetwork(WatchedSpec(1, 0));
    ASSERT_TRUE(StartNode(*nodes.front()));
    EXPECT_TRUE(WaitUntilAllThreeWatched(
        *nodes.front(), nodes.front()->protocol->GetSuperframeDuration() * 3))
        << ::testing::PrintToString(WatchedTasksOf(*nodes.front()));
    const TaskHealth health = nodes.front()->protocol->GetTaskHealth();
    EXPECT_TRUE(health.watchdog_active);
    EXPECT_EQ(health.watchdog_platform_timeout_ms, 5000u);
}

TEST_F(TaskWatchdogTest, TaskThatStopsLoopingIsDetected) {
    auto nodes = BuildNetwork(WatchedSpec(2));
    Mock()->SetWatchdogTimeoutMs(kStatedTimeoutMs);
    StartAndFormNetwork(nodes);
    ASSERT_FALSE(HasFatalFailure());
    TestNode& manager = *nodes[0];
    TestNode& member = *nodes[1];
    const uint32_t required_ms = TightenWatchdog(nodes);
    ASSERT_TRUE(StaysHealthy(nodes, manager.address, superframe_ms_ * 3,
                             formed_network_id_));
    ASSERT_TRUE(Mock()->GetWatchdogTrips().empty()) << DescribeTrips();

    // The member's protocol task stays in its data callback until the task
    // is deleted
    std::atomic<bool> entered{false};
    member.protocol->SetDataReceivedCallback(
        [&entered](AddressType, const std::vector<uint8_t>&) {
            entered = true;
            while (!GetRTOS().ShouldStopOrPause()) {
                GetRTOS().delay(1000);
            }
        });
    ASSERT_TRUE(SendMessage(manager, member, {1, 2, 3}));
    const uint32_t budget_ms = superframe_ms_ * 20 + required_ms * 2;
    AdvanceTime(budget_ms, budget_ms, kStepMs, 0,
                []() { return !Mock()->GetWatchdogTrips().empty(); });

    ASSERT_TRUE(entered);
    const auto trips = Mock()->GetWatchdogTrips();
    ASSERT_FALSE(trips.empty());
    EXPECT_EQ(trips[0].task_name, "LoRaMeshMain");
    EXPECT_EQ(trips[0].node_address, AddressOf(member));
    EXPECT_GT(trips[0].time_ms - trips[0].last_feed_ms, required_ms);
    for (const auto& trip : trips) {
        EXPECT_EQ(trip.node_address, AddressOf(member)) << trip.task_name;
    }
    // The counter of the stuck task stands still, the others keep counting
    const TaskHealth stuck = member.protocol->GetTaskHealth();
    AdvanceTime(superframe_ms_ * 2);
    const TaskHealth later = member.protocol->GetTaskHealth();
    EXPECT_EQ(later.protocol_task_loops, stuck.protocol_task_loops);
    EXPECT_GT(later.superframe_task_loops, stuck.superframe_task_loops);

    // A power cut ends the blocked task
    ShutdownNode(member);
}

TEST_F(TaskWatchdogTest, ScheduleThatNeverFiresShowsInTheSlotFigure) {
    auto nodes = BuildNetwork(WatchedSpec(1));
    Mock()->SetWatchdogTimeoutMs(kStatedTimeoutMs);
    TestNode& node = *nodes.front();
    ASSERT_TRUE(StartNode(node));
    const uint32_t superframe_ms = node.protocol->GetSuperframeDuration();
    ASSERT_TRUE(WaitUntilAllThreeWatched(node, superframe_ms * 3));
    AdvanceTime(superframe_ms * 2);

    auto* superframe = node.protocol->GetSuperframeServiceForTest();
    const TaskHealth healthy = node.protocol->GetTaskHealth();
    EXPECT_EQ(healthy.superframes_since_last_slot, 0u);
    EXPECT_LE(healthy.time_since_last_slot_ms,
              superframe->GetSlotDuration() + kStepMs);
    const auto state_before = node.protocol->GetState();

    // The superframe start now lies about 12 days ahead of the clock, as
    // after a schedule that was not carried across the tick wrap
    superframe->TestSetSuperframeStartTime(GetRTOS().getTickCount() +
                                           0x40000000u);
    AdvanceTime(superframe_ms * 10);

    const TaskHealth stuck = node.protocol->GetTaskHealth();
    // The node reports the same state and its tasks keep looping and
    // feeding, so the task watchdog stays quiet
    EXPECT_EQ(node.protocol->GetState(), state_before);
    EXPECT_GT(stuck.superframe_task_loops, healthy.superframe_task_loops);
    EXPECT_GT(stuck.protocol_task_loops, healthy.protocol_task_loops);
    EXPECT_TRUE(stuck.superframe_task_watched);
    EXPECT_TRUE(stuck.watchdog_active);
    EXPECT_TRUE(Mock()->GetWatchdogTrips().empty()) << DescribeTrips();
    // The slot figure shows it
    EXPECT_GE(stuck.superframes_since_last_slot, 9u);
    EXPECT_GE(stuck.time_since_last_slot_ms, superframe_ms * 9);
    std::cout << "stuck schedule: " << stuck.superframes_since_last_slot
              << " superframes since the last slot, superframe task loops "
              << healthy.superframe_task_loops << " -> "
              << stuck.superframe_task_loops << ", required timeout "
              << stuck.watchdog_required_timeout_ms << " ms" << std::endl;

    // The superframe task waits at most 5 s for a slot start that lies far
    // ahead. Only a watchdog timeout shorter than that wait reports it
    const uint32_t required_ms = TightenWatchdog(nodes);
    ASSERT_LT(required_ms, 5000u);
    AdvanceTime(superframe_ms * 2);
    const auto trips = Mock()->GetWatchdogTrips();
    ASSERT_FALSE(trips.empty());
    EXPECT_EQ(trips[0].task_name, "SuperframeUpdate");
}

TEST_F(TaskWatchdogTest, PausedNodeLeavesTheWatchdogAndComesBack) {
    auto nodes = BuildNetwork(WatchedSpec(2));
    Mock()->SetWatchdogTimeoutMs(kStatedTimeoutMs);
    StartAndFormNetwork(nodes);
    ASSERT_FALSE(HasFatalFailure());
    TestNode& member = *nodes[1];
    const uint32_t required_ms = TightenWatchdog(nodes);
    ASSERT_TRUE(WaitUntilAllThreeWatched(member, superframe_ms_ * 2));

    ASSERT_TRUE(CallWhileTimeRuns(
        member, [&member]() { return member.protocol->Pause(); }));
    AdvanceTime(required_ms * 20);
    // The protocol task is parked and the radio event task is suspended
    // with the radio asleep. The superframe task keeps its loop.
    EXPECT_FALSE(IsWatched(member, "LoRaMeshMain"));
    EXPECT_FALSE(member.protocol->GetTaskHealth().protocol_task_watched);
    EXPECT_FALSE(member.protocol->GetTaskHealth().radio_task_watched);
    EXPECT_TRUE(Mock()->GetWatchdogTrips().empty()) << DescribeTrips();

    ASSERT_TRUE(CallWhileTimeRuns(
        member, [&member]() { return member.protocol->Resume(); }));
    AdvanceTime(superframe_ms_ * 4);
    EXPECT_TRUE(member.protocol->GetTaskHealth().protocol_task_watched);
    EXPECT_TRUE(Mock()->GetWatchdogTrips().empty()) << DescribeTrips();
}

TEST_F(TaskWatchdogTest, StoppedNodeLeavesTheWatchdogAndComesBack) {
    auto nodes = BuildNetwork(WatchedSpec(2));
    Mock()->SetWatchdogTimeoutMs(kStatedTimeoutMs);
    StartAndFormNetwork(nodes);
    ASSERT_FALSE(HasFatalFailure());
    TestNode& member = *nodes[1];
    const uint32_t required_ms = TightenWatchdog(nodes);
    ASSERT_TRUE(WaitUntilAllThreeWatched(member, superframe_ms_ * 2));

    // Stop() parks the protocol task and the superframe task. The radio
    // stays on, so its event task keeps looping and stays subscribed.
    ASSERT_TRUE(StopNode(member));
    AdvanceTime(1000);
    EXPECT_FALSE(IsWatched(member, "LoRaMeshMain"));
    EXPECT_FALSE(IsWatched(member, "SuperframeUpdate"));
    AdvanceTime(required_ms * 20);
    EXPECT_TRUE(Mock()->GetWatchdogTrips().empty()) << DescribeTrips();

    ASSERT_TRUE(StartNode(member));
    EXPECT_TRUE(WaitUntilAllThreeWatched(member, superframe_ms_ * 4));
    EXPECT_TRUE(Mock()->GetWatchdogTrips().empty()) << DescribeTrips();
}

TEST_F(TaskWatchdogTest, LightSleepingMembersDoNotTrip) {
    NetworkSpec spec = WatchedSpec(3);
    spec.member_light_sleep = true;
    spec.target_duty_cycle = 0.2f;
    auto nodes = BuildNetwork(spec);
    Mock()->SetWatchdogTimeoutMs(kStatedTimeoutMs);
    StartAndFormNetwork(nodes);
    ASSERT_FALSE(HasFatalFailure());
    const uint32_t required_ms = TightenWatchdog(nodes);
    std::cout << "[watchdog] light sleep: superframe " << superframe_ms_
              << " ms, required timeout " << required_ms << " ms" << std::endl;

    EXPECT_TRUE(StaysHealthy(nodes, nodes.front()->address, superframe_ms_ * 12,
                             formed_network_id_))
        << DescribeNetwork(nodes);

    const auto stats = Mock()->GetWatchdogStats();
    EXPECT_GT(stats.pauses, 10u);
    // A member can be asleep at this very moment
    EXPECT_LE(stats.pauses - stats.resumes, nodes.size() - 1);
    for (size_t i = 1; i < nodes.size(); ++i) {
        const auto requests = SleepRequestsOf(*nodes[i]);
        EXPECT_FALSE(requests.empty()) << nodes[i]->name;
    }
    EXPECT_TRUE(Mock()->GetWatchdogTrips().empty()) << DescribeTrips();
}

/**
 * @brief Listen windows and the watchdog together. A member sleeps its radio
 * after the window of every listening slot, which suspends the radio event
 * task many times per superframe. The member's radio is in receive for less
 * than its listening slots last, data flows, and no task trips the watchdog
 * at the timeout the nodes report.
 */
TEST_F(TaskWatchdogTest, MembersWithListenWindowsDoNotTrip) {
    NetworkSpec spec = WatchedSpec(3);
    const auto watched_config = spec.extra_config;
    spec.extra_config = [watched_config](LoRaMeshProtocolConfig& config) {
        watched_config(config);
        config.setShortListenWindow(true);
    };
    auto nodes = BuildNetwork(spec);
    Mock()->SetWatchdogTimeoutMs(kStatedTimeoutMs);
    StartAndFormNetwork(nodes);
    ASSERT_FALSE(HasFatalFailure());
    const uint32_t required_ms = TightenWatchdog(nodes);

    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
    TestNode& member = *nodes[1];
    uint32_t listening_slots = 0;
    for (const auto& slot : member.protocol->GetSlotTable()) {
        if (slot.type == SlotType::RX || slot.type == SlotType::CONTROL_RX ||
            slot.type == SlotType::SYNC_BEACON_RX ||
            slot.type == SlotType::SYNC_BEACON_TX ||
            slot.type == SlotType::DISCOVERY_RX) {
            listening_slots++;
        }
    }
    ASSERT_GT(listening_slots, 0u);

    constexpr uint32_t kSuperframes = 12;
    const uint32_t receive_before_ms =
        member.network_adapter->GetReceiveTimeMs();
    EXPECT_TRUE(StaysHealthy(nodes, nodes.front()->address,
                             superframe_ms_ * kSuperframes, formed_network_id_))
        << DescribeNetwork(nodes);
    const uint32_t receive_ms =
        member.network_adapter->GetReceiveTimeMs() - receive_before_ms;
    const double share = static_cast<double>(receive_ms) /
                         (static_cast<double>(kSuperframes) * listening_slots *
                          GetSlotDuration(member));
    std::cout << "[watchdog] listen windows: required timeout " << required_ms
              << " ms, receive share of the listening slots " << share
              << std::endl;
    EXPECT_LT(share, 0.95) << "the member listened to whole slots";

    EXPECT_EQ(ExpectDataFlows(*nodes[1], *nodes[0], 3), 3u);
    EXPECT_EQ(ExpectDataFlows(*nodes[0], *nodes[2], 3), 3u);
    EXPECT_TRUE(Mock()->GetWatchdogTrips().empty()) << DescribeTrips();
}

TEST_F(TaskWatchdogTest, DeepSleepingMembersDoNotTrip) {
    NetworkSpec spec = WatchedSpec(3);
    power::DeepSleepPolicy policy;
    policy.enabled = true;
    policy.min_sleep_ms = 1000;
    policy.boot_time_ms = 100;
    policy.clock_drift_ppm = 2000;
    spec.member_deep_sleep = policy;
    auto nodes = BuildNetwork(spec);
    Mock()->SetWatchdogTimeoutMs(kStatedTimeoutMs);
    StartAndFormNetwork(nodes);
    ASSERT_FALSE(HasFatalFailure());
    TightenWatchdog(nodes);

    EXPECT_TRUE(StaysHealthy(nodes, nodes.front()->address, superframe_ms_ * 20,
                             formed_network_id_))
        << DescribeNetwork(nodes);

    size_t deep_sleeps = 0;
    for (size_t i = 1; i < nodes.size(); ++i) {
        EXPECT_GE(CountOf(deep_sleeps_, nodes[i]->address), 5u)
            << nodes[i]->name;
        deep_sleeps += CountOf(deep_sleeps_, nodes[i]->address);
    }
    // Every deep sleep took the node's tasks out of the watchdog first
    EXPECT_GE(Mock()->GetWatchdogStats().pauses, deep_sleeps);
    EXPECT_TRUE(Mock()->GetWatchdogTrips().empty()) << DescribeTrips();
}

TEST_F(TaskWatchdogTest, SlotLongerThanTheTimeoutCoversTakesTheTasksOut) {
    auto nodes = BuildNetwork(WatchedSpec(1));
    Mock()->SetWatchdogTimeoutMs(kStatedTimeoutMs);
    TestNode& node = *nodes.front();
    ASSERT_TRUE(StartNode(node));
    ASSERT_TRUE(WaitUntilAllThreeWatched(
        node, node.protocol->GetSuperframeDuration() * 3))
        << ::testing::PrintToString(WatchedTasksOf(node));
    ASSERT_TRUE(node.protocol->GetTaskHealth().watchdog_active);

    // The node adopts a superframe whose slots outlast the stated timeout
    auto* superframe = node.protocol->GetSuperframeServiceForTest();
    const uint16_t total_slots = superframe->GetTotalSlots();
    const uint32_t slot_ms = superframe->GetSlotDuration();
    ASSERT_TRUE(
        superframe->UpdateSuperframeConfig(total_slots, kStatedTimeoutMs));
    AdvanceTime(kStatedTimeoutMs * 4);

    TaskHealth health = node.protocol->GetTaskHealth();
    EXPECT_TRUE(health.watchdog_enabled);
    EXPECT_FALSE(health.watchdog_active);
    EXPECT_GT(health.watchdog_required_timeout_ms, kStatedTimeoutMs);
    EXPECT_TRUE(WatchedTasksOf(node).empty());
    EXPECT_TRUE(Mock()->GetWatchdogTrips().empty()) << DescribeTrips();

    // Back to slots the timeout covers: the tasks subscribe again
    ASSERT_TRUE(superframe->UpdateSuperframeConfig(total_slots, slot_ms));
    AdvanceTime(kStatedTimeoutMs * 2);
    health = node.protocol->GetTaskHealth();
    EXPECT_TRUE(health.watchdog_active);
    EXPECT_TRUE(health.protocol_task_watched);
    EXPECT_TRUE(health.superframe_task_watched);
    EXPECT_TRUE(Mock()->GetWatchdogTrips().empty()) << DescribeTrips();
}

TEST_F(TaskWatchdogTest, SlowestRadioSettingsNeedMoreThanTheDefaultTimeout) {
    RadioConfig radio;
    radio.setSpreadingFactor(12);
    const auto watched = [](uint32_t stated_ms) {
        return [stated_ms](LoRaMeshProtocolConfig& config) {
            config.setTargetDutyCycle(1.0f);
            TaskWatchdogConfig task_watchdog;
            task_watchdog.enabled = true;
            task_watchdog.platform_timeout_ms = stated_ms;
            config.setTaskWatchdog(task_watchdog);
        };
    };

    // With the SDK's 5 s the node refuses to start
    TestNode& refused = CreateNode("Refused", 0x1100, NodeRole::NETWORK_MANAGER,
                                   PinConfig(), radio, watched(0));
    Result result = StartNode(refused);
    ASSERT_FALSE(result);
    EXPECT_NE(result.GetErrorMessage().find("too short"), std::string::npos)
        << result.GetErrorMessage();
    ShutdownNode(refused);

    // With a timeout that covers a full frame it runs and never trips
    Mock()->SetWatchdogTimeoutMs(kStatedTimeoutMs);
    TestNode& manager =
        CreateNode("Manager", kBaseAddress, NodeRole::NETWORK_MANAGER,
                   PinConfig(), radio, watched(kStatedTimeoutMs));
    TestNode& member =
        CreateNode("Member", kBaseAddress + 1, NodeRole::NODE_ONLY, PinConfig(),
                   radio, watched(kStatedTimeoutMs));
    SetLinkStatus(manager, member, true);
    std::vector<TestNode*> nodes{&manager, &member};
    StartAndFormNetwork(nodes);
    ASSERT_FALSE(HasFatalFailure());
    const uint32_t required_ms = TightenWatchdog(nodes);
    std::cout << "[watchdog] SF12, 125 kHz: slot " << GetSlotDuration(manager)
              << " ms, superframe " << superframe_ms_
              << " ms, required timeout " << required_ms << " ms" << std::endl;
    EXPECT_GT(required_ms, 5000u);

    EXPECT_TRUE(StaysHealthy(nodes, manager.address, superframe_ms_ * 6,
                             formed_network_id_))
        << DescribeNetwork(nodes);
    EXPECT_EQ(ExpectDataFlows(member, manager, 2), 2u);
    EXPECT_TRUE(WaitUntilAllThreeWatched(manager, superframe_ms_ * 2));
    EXPECT_TRUE(WaitUntilAllThreeWatched(member, superframe_ms_ * 2));
    EXPECT_TRUE(Mock()->GetWatchdogTrips().empty()) << DescribeTrips();
}

/**
 * @brief Every network preset runs under the timeout the node reports for
 * it, through an open superframe
 *
 * A manager without members listens in its sleep slots for one superframe
 * in every 16. The node reads the needed timeout from its own slot and
 * radio settings, and the simulated watchdog runs with exactly that value.
 */
TEST_F(TaskWatchdogTest, EveryPresetRunsUnderTheTimeoutItReports) {
    const NetworkPreset presets[] = {
        NetworkPreset::BALANCED,    NetworkPreset::BATTERY_SENSOR,
        NetworkPreset::LOW_LATENCY, NetworkPreset::HIGH_THROUGHPUT,
        NetworkPreset::LONG_RANGE,  NetworkPreset::LARGE_NETWORK};
    AddressType address = 0x1200;
    for (const NetworkPreset preset : presets) {
        const NetworkPresetConfig preset_config =
            NetworkPresetConfig::Create(preset);
        const char* preset_name = NetworkPresetName(preset);
        SCOPED_TRACE(preset_name);
        Mock()->SetWatchdogTimeoutMs(kStatedTimeoutMs);
        TestNode& manager = CreateNode(
            preset_name, address++, NodeRole::NETWORK_MANAGER, PinConfig(),
            preset_config.radio,
            [preset_config](LoRaMeshProtocolConfig& config) {
                LoRaMeshProtocolConfig from_preset = preset_config.protocol;
                from_preset.setNodeAddress(config.getNodeAddress());
                from_preset.setNodeRole(config.getNodeRole());
                TaskWatchdogConfig task_watchdog;
                task_watchdog.enabled = true;
                task_watchdog.platform_timeout_ms = kStatedTimeoutMs;
                from_preset.setTaskWatchdog(task_watchdog);
                config = from_preset;
            });
        ASSERT_TRUE(StartNode(manager));
        const uint32_t superframe_ms =
            manager.protocol->GetSuperframeDuration();
        const uint32_t step_ms =
            std::clamp<uint32_t>(GetSlotDuration(manager) / 10, 15, 100);
        ASSERT_TRUE(AdvanceTime(superframe_ms * 4, superframe_ms * 4, step_ms,
                                0, [&]() {
                                    return manager.protocol->GetState() ==
                                           ProtocolState::NETWORK_MANAGER;
                                }));

        std::vector<TestNode*> nodes{&manager};
        const uint32_t required_ms = TightenWatchdog(nodes);
        auto* network = manager.protocol->GetNetworkServiceForTest();
        ASSERT_NE(network, nullptr);
        const uint32_t open_before = network->GetOpenSuperframes();
        const uint32_t budget_ms =
            manager.protocol->GetSuperframeDuration() * 20;
        AdvanceTime(budget_ms, budget_ms, step_ms, 0, []() { return false; });

        const TaskHealth health = manager.protocol->GetTaskHealth();
        std::cout << "[watchdog] preset " << preset_name << ": slot "
                  << GetSlotDuration(manager) << " ms, superframe "
                  << manager.protocol->GetSuperframeDuration()
                  << " ms, required timeout " << required_ms
                  << " ms, open superframes "
                  << network->GetOpenSuperframes() - open_before << std::endl;
        EXPECT_GT(network->GetOpenSuperframes(), open_before);
        EXPECT_TRUE(health.watchdog_active);
        EXPECT_TRUE(health.protocol_task_watched);
        EXPECT_TRUE(health.superframe_task_watched);
        EXPECT_EQ(health.superframes_since_last_slot, 0u);
        EXPECT_TRUE(Mock()->GetWatchdogTrips().empty()) << DescribeTrips();
        ShutdownNode(manager);
    }
}

}  // namespace
}  // namespace test
}  // namespace loramesher
