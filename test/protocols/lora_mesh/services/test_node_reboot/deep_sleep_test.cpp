/**
 * @file deep_sleep_test.cpp
 * @brief Members deep-sleeping through SLEEP runs and resuming their
 *        membership without rejoining
 *
 * A member that deep-sleeps is powered off for the rest of its SLEEP run and
 * boots again with its protocol clock restarted at 0, exactly when its timer
 * fires. The tests check that it resumes in normal operation (no discovery,
 * no join), keeps its control slot and its links, and that data reaches it
 * and leaves it exactly once, while the network stays healthy throughout.
 */

#include <gtest/gtest.h>

#include <algorithm>

#include "node_reboot_fixture.hpp"
#include "security/build_options.hpp"

namespace loramesher {
namespace test {
namespace {

/// Deep sleep for any SLEEP run of a second or more
power::DeepSleepPolicy TestDeepSleepPolicy() {
    power::DeepSleepPolicy policy;
    policy.enabled = true;
    policy.min_sleep_ms = 1000;
    policy.boot_time_ms = 100;
    policy.clock_drift_ppm = 2000;
    return policy;
}

struct DeepSleepScenario {
    const char* label;
    NodeRebootFixture::Topology topology;
    int node_count;
    float target_duty_cycle;
    bool authenticated = false;
};

std::ostream& operator<<(std::ostream& out, const DeepSleepScenario& scenario) {
    return out << scenario.label;
}

class DeepSleepTest : public NodeRebootFixture,
                      public ::testing::WithParamInterface<DeepSleepScenario> {
   protected:
    void TearDown() override {
        for (const auto& [address, count] : sleeps_without_beacon_) {
            ADD_FAILURE() << "Node 0x" << std::hex << address << std::dec
                          << " deep-slept " << count
                          << " times without a beacon in its superframe";
        }
        NodeRebootFixture::TearDown();
    }

    /**
     * @brief Build and form the network of @p scenario with deep-sleeping
     *        members
     *
     * @param light_sleep_clock_ppm When not 0, members also light-sleep
     *        through the SLEEP runs too short for deep sleep, on a sleep
     *        clock off by this much
     */
    std::vector<TestNode*> FormNetwork(const DeepSleepScenario& scenario,
                                       int32_t light_sleep_clock_ppm = 0) {
        NetworkSpec spec;
        spec.topology = scenario.topology;
        spec.node_count = scenario.node_count;
        spec.member_role = NodeRole::NODE_ONLY;
        spec.target_duty_cycle = scenario.target_duty_cycle;
        spec.authenticated = scenario.authenticated;
        spec.member_deep_sleep = TestDeepSleepPolicy();
        if (scenario.authenticated) {
            // The mode takes a sleeping node only with a sleep clock that
            // keeps its timing budget for many superframes: a 32 kHz
            // crystal
            spec.member_deep_sleep->clock_drift_ppm = 20;
            spec.member_deep_sleep->calibrated_drift_ppm = 20;
        }
        spec.member_light_sleep = light_sleep_clock_ppm != 0;
        spec.member_light_sleep_clock_ppm = light_sleep_clock_ppm;
        auto nodes = BuildNetwork(spec);
        StartAndFormNetwork(nodes);
        return nodes;
    }

    /// Run until every member deep-slept and resumed @p times more
    bool WaitForResumes(const std::vector<TestNode*>& nodes, size_t times) {
        std::map<AddressType, size_t> before;
        for (auto* node : nodes) {
            before[node->address] = CountOf(resumed_boots_, node->address);
        }
        const uint32_t budget =
            superframe_ms_ * (static_cast<uint32_t>(times) + 4);
        return AdvanceTime(budget, budget, kStepMs, 0, [&]() {
            for (size_t i = 1; i < nodes.size(); ++i) {
                const AddressType address = nodes[i]->address;
                if (CountOf(resumed_boots_, address) - before[address] <
                    times) {
                    return false;
                }
            }
            return true;
        });
    }

    /// Frames of type @p type that the members sent so far
    size_t CountMemberFrames(const std::vector<TestNode*>& nodes,
                             uint8_t type) {
        size_t count = 0;
        for (size_t i = 1; i < nodes.size(); ++i) {
            for (const auto& frame :
                 virtual_network_.GetSentMessages(nodes[i]->address)) {
                if (frame.size() > 4 && frame[4] == type) {
                    ++count;
                }
            }
        }
        return count;
    }

    /// Every neighbour of @p node still reports a working link to it
    ::testing::AssertionResult LinksIntact(const std::vector<TestNode*>& nodes,
                                           const TestNode& node) {
        for (auto* other : nodes) {
            if (other == &node || !other->protocol) {
                continue;
            }
            auto route = other->protocol->GetNetworkServiceForTest()
                             ->GetRoutingTable()
                             ->FindNode(node.address);
            if (!route || !route->is_active) {
                return ::testing::AssertionFailure()
                       << other->name << " lost its route to " << node.name;
            }
            if (route->IsDirectNeighbor() &&
                (route->link_stats.remote_link_quality == 0 ||
                 route->link_stats.IsUnidirectional())) {
                return ::testing::AssertionFailure()
                       << other->name << " sees a one-way link to "
                       << node.name;
            }
        }
        return ::testing::AssertionSuccess();
    }
};

TEST_P(DeepSleepTest, MembersResumeEverySuperframeWithoutRejoining) {
    auto nodes = FormNetwork(GetParam());
    ASSERT_FALSE(HasFatalFailure());
    TestNode& manager = *nodes.front();

    ASSERT_TRUE(WaitForResumes(nodes, 3)) << DescribeNetwork(nodes);
    EXPECT_TRUE(StaysHealthy(nodes, manager.address, superframe_ms_ * 20,
                             formed_network_id_))
        << DescribeNetwork(nodes);

    for (size_t i = 1; i < nodes.size(); ++i) {
        const TestNode& member = *nodes[i];
        EXPECT_GE(CountOf(deep_sleeps_, member.address), 10u) << member.name;
        EXPECT_EQ(CountOf(fallback_boots_, member.address), 0u)
            << member.name << " rejoined instead of resuming";
        EXPECT_TRUE(LinksIntact(nodes, member));
    }
    EXPECT_EQ(deep_sleeps_.count(manager.address), 0u)
        << "The network manager never deep-sleeps";
    EXPECT_TRUE(unexpected_managers_.empty());

    ASSERT_TRUE(WaitForHealthyNetwork(nodes, manager.address,
                                      superframe_ms_ * 10, formed_network_id_))
        << DescribeNetwork(nodes);
    // Members are all awake in the active part of the superframe
    ASSERT_TRUE(
        AdvanceTime(superframe_ms_ * 2, superframe_ms_ * 2, kStepMs, 0, [&]() {
            return std::all_of(nodes.begin(), nodes.end(), [](TestNode* node) {
                return node->protocol != nullptr;
            });
        }));
    EXPECT_EQ(ControlSlotsOf(nodes), formed_control_slots_);
}

TEST_P(DeepSleepTest, DataReachesSleepingMembersExactlyOnce) {
    auto nodes = FormNetwork(GetParam());
    ASSERT_FALSE(HasFatalFailure());
    TestNode& manager = *nodes.front();
    TestNode& farthest = *nodes.back();
    ASSERT_TRUE(WaitForResumes(nodes, 1)) << DescribeNetwork(nodes);

    EXPECT_EQ(ExpectDataFlows(manager, farthest, 4), 4u);
    EXPECT_EQ(ExpectDataFlows(farthest, manager, 4), 4u);
    if (nodes.size() > 2) {
        EXPECT_EQ(ExpectDataFlows(*nodes[1], farthest, 3), 3u);
    }

    // Traffic did not stop the members from sleeping
    EXPECT_GE(CountOf(resumed_boots_, farthest.address), 4u);
    EXPECT_EQ(CountOf(fallback_boots_, farthest.address), 0u);
    EXPECT_TRUE(unexpected_managers_.empty());
}

TEST_P(DeepSleepTest, ReliableMessagesAreAcknowledgedAcrossSleeps) {
    auto nodes = FormNetwork(GetParam());
    ASSERT_FALSE(HasFatalFailure());
    TestNode& manager = *nodes.front();
    TestNode& farthest = *nodes.back();
    ASSERT_TRUE(WaitForResumes(nodes, 1)) << DescribeNetwork(nodes);

    constexpr int kMessages = 3;
    for (int i = 0; i < kMessages; ++i) {
        const auto id =
            manager.protocol->GetNetworkServiceForTest()->SendReliable(
                farthest.address, {kDataMarker, 0xEE, static_cast<uint8_t>(i)},
                3);
        ASSERT_NE(id.source, 0u);
        AdvanceTime(superframe_ms_);
    }
    const auto delivered = [&]() {
        size_t count = 0;
        for (const auto& outcome : manager.delivery_outcomes) {
            count +=
                outcome.outcome == protocols::reliability::Outcome::Delivered;
        }
        return count;
    };
    EXPECT_TRUE(AdvanceTime(DataBudgetMs(), DataBudgetMs(), kStepMs, 0,
                            [&]() { return delivered() == kMessages; }));

    size_t received = 0;
    for (const auto& msg : farthest.received_messages) {
        const auto payload = msg.GetPayload();
        received += payload.size() == 3 && payload[0] == kDataMarker &&
                    payload[1] == 0xEE;
    }
    EXPECT_EQ(received, static_cast<size_t>(kMessages))
        << "Reliable messages delivered more or less than once";
    EXPECT_EQ(CountOf(fallback_boots_, farthest.address), 0u);
}

TEST_P(DeepSleepTest, SleepClockErrorIsAbsorbed) {
    auto nodes = FormNetwork(GetParam());
    ASSERT_FALSE(HasFatalFailure());
    TestNode& manager = *nodes.front();
    TestNode& farthest = *nodes.back();

    // The default 5000 ppm over a few seconds of sleep
    sleep_clock_error_ms_ = 20;
    ASSERT_TRUE(WaitForResumes(nodes, 4)) << DescribeNetwork(nodes);
    EXPECT_TRUE(StaysHealthy(nodes, manager.address, superframe_ms_ * 10,
                             formed_network_id_))
        << DescribeNetwork(nodes);
    EXPECT_EQ(ExpectDataFlows(manager, farthest, 3), 3u);
    EXPECT_EQ(ExpectDataFlows(farthest, manager, 3), 3u);
    for (size_t i = 1; i < nodes.size(); ++i) {
        EXPECT_EQ(CountOf(fallback_boots_, nodes[i]->address), 0u)
            << nodes[i]->name;
        EXPECT_TRUE(LinksIntact(nodes, *nodes[i]));
    }
}

TEST_P(DeepSleepTest, LargeSleepClockErrorIsCaughtByTheBeacon) {
    if (GetParam().authenticated) {
        GTEST_SKIP() << "In authenticated mode a sleep clock that is off by "
                        "more than its declared figure puts the true beacon "
                        "outside the timing budget: the node joins again, "
                        "see SleepClockWorseThanDeclaredJoinsAgainInTheMode";
    }
    auto nodes = FormNetwork(GetParam());
    ASSERT_FALSE(HasFatalFailure());
    TestNode& manager = *nodes.front();
    TestNode& farthest = *nodes.back();

    // More than a slot per sleep: a resumed member is outside its own
    // beacon slot until it hears the beacon
    sleep_clock_error_ms_ = 700;
    ASSERT_TRUE(WaitForResumes(nodes, 4)) << DescribeNetwork(nodes);
    EXPECT_TRUE(StaysHealthy(nodes, manager.address, superframe_ms_ * 10,
                             formed_network_id_))
        << DescribeNetwork(nodes);
    EXPECT_EQ(ExpectDataFlows(manager, farthest, 3), 3u);
    EXPECT_EQ(ExpectDataFlows(farthest, manager, 3), 3u);
    for (size_t i = 1; i < nodes.size(); ++i) {
        EXPECT_EQ(CountOf(fallback_boots_, nodes[i]->address), 0u)
            << nodes[i]->name;
        EXPECT_TRUE(LinksIntact(nodes, *nodes[i]));
    }
}

TEST_P(DeepSleepTest, SleepClockErrorIsLearned) {
    if (GetParam().authenticated) {
        GTEST_SKIP() << "In authenticated mode a sleep clock that is off by "
                        "more than its declared figure puts the true beacon "
                        "outside the timing budget: the node joins again, "
                        "see SleepClockWorseThanDeclaredJoinsAgainInTheMode";
    }
    auto nodes = FormNetwork(GetParam());
    ASSERT_FALSE(HasFatalFailure());
    TestNode& manager = *nodes.front();
    TestNode& farthest = *nodes.back();

    // Once settled, each sleep corrects a quarter of the residual error, so
    // following a step change of the clock takes about a dozen sleeps
    for (int32_t ppm : {9000, -6000}) {
        SCOPED_TRACE(ppm);
        sleep_clock_ppm_ = ppm;
        ASSERT_TRUE(WaitForResumes(nodes, 12)) << DescribeNetwork(nodes);
        ASSERT_TRUE(AdvanceTime(
            superframe_ms_ * 2, superframe_ms_ * 2, kStepMs, 0, [&]() {
                return std::all_of(
                    nodes.begin(), nodes.end(),
                    [](TestNode* node) { return node->protocol != nullptr; });
            }));
        for (size_t i = 1; i < nodes.size(); ++i) {
            const auto calibration =
                nodes[i]
                    ->protocol->GetNetworkServiceForTest()
                    ->GetSleepClockCalibration(power::SleepKind::DEEP);
            // Each relay re-times the beacon with up to guard/2 of residual
            // offset, which is large against the short simulated sleeps
            const int32_t hops = GetParam().topology == Topology::kLine
                                     ? static_cast<int32_t>(i)
                                     : 1;
            EXPECT_TRUE(calibration.IsCalibrated()) << nodes[i]->name;
            EXPECT_NEAR(calibration.GetPpm(), ppm, 1500 * hops)
                << nodes[i]->name;
        }
        EXPECT_TRUE(StaysHealthy(nodes, manager.address, superframe_ms_ * 4,
                                 formed_network_id_))
            << DescribeNetwork(nodes);
    }
    EXPECT_EQ(ExpectDataFlows(farthest, manager, 3), 3u);
    EXPECT_EQ(ExpectDataFlows(manager, farthest, 3), 3u);
    for (size_t i = 1; i < nodes.size(); ++i) {
        EXPECT_EQ(CountOf(fallback_boots_, nodes[i]->address), 0u);
    }
}

TEST_P(DeepSleepTest, LightAndDeepSleepClocksAreLearnedSeparately) {
    // The RC sleep clock runs at another rate in light sleep than in deep
    constexpr int32_t kLightPpm = 15000;
    constexpr int32_t kDeepPpm = 5000;
    if (GetParam().authenticated) {
        GTEST_SKIP() << "In authenticated mode a sleep clock that is off by "
                        "more than its declared figure puts the true beacon "
                        "outside the timing budget: the node joins again, "
                        "see SleepClockWorseThanDeclaredJoinsAgainInTheMode";
    }
    veto_deep_sleep_ = true;
    auto nodes = FormNetwork(GetParam(), kLightPpm);
    ASSERT_FALSE(HasFatalFailure());
    TestNode& manager = *nodes.front();
    sleep_clock_ppm_ = kDeepPpm;

    // Light sleep alone first, then deep sleep with the light sleeps of the
    // shorter SLEEP runs mixed in
    AdvanceTime(superframe_ms_ * 12);
    veto_deep_sleep_ = false;
    ASSERT_TRUE(WaitForResumes(nodes, 12)) << DescribeNetwork(nodes);
    ASSERT_TRUE(
        AdvanceTime(superframe_ms_ * 2, superframe_ms_ * 2, kStepMs, 0, [&]() {
            return std::all_of(nodes.begin(), nodes.end(), [](TestNode* node) {
                return node->protocol != nullptr;
            });
        }));
    for (size_t i = 1; i < nodes.size(); ++i) {
        auto* service = nodes[i]->protocol->GetNetworkServiceForTest();
        const auto light =
            service->GetSleepClockCalibration(power::SleepKind::LIGHT);
        const auto deep =
            service->GetSleepClockCalibration(power::SleepKind::DEEP);
        const int32_t hops = GetParam().topology == Topology::kLine
                                 ? static_cast<int32_t>(i)
                                 : 1;
        EXPECT_TRUE(light.IsCalibrated()) << nodes[i]->name;
        EXPECT_NEAR(light.GetPpm(), kLightPpm, 2500 * hops) << nodes[i]->name;
        EXPECT_TRUE(deep.IsCalibrated()) << nodes[i]->name;
        EXPECT_NEAR(deep.GetPpm(), kDeepPpm, 1500 * hops) << nodes[i]->name;
    }
    EXPECT_TRUE(StaysHealthy(nodes, manager.address, superframe_ms_ * 4,
                             formed_network_id_))
        << DescribeNetwork(nodes);
}

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE
// Authenticated mode with a sleep clock that is far worse than the deep
// sleep policy says. After a sleep the true beacon lies outside the timing
// budget of the member, as a recorded one would. The member does not fall
// silent and claims no network: after two such beacons it joins again,
// which proves its timing, and the manager answers. When the clock keeps
// its figure again the members are back in the network of the manager.
TEST_P(DeepSleepTest, SleepClockWorseThanDeclaredJoinsAgainInTheMode) {
    if (!GetParam().authenticated) {
        GTEST_SKIP() << "Only authenticated mode has a timing budget";
    }
    auto nodes = FormNetwork(GetParam());
    ASSERT_FALSE(HasFatalFailure());
    TestNode& manager = *nodes.front();
    ASSERT_TRUE(WaitForResumes(nodes, 2)) << DescribeNetwork(nodes);
    const size_t requests_before = CountMemberFrames(nodes, 0xCA);
    const auto answers = [&]() {
        size_t count = 0;
        for (const auto& frame :
             virtual_network_.GetSentMessages(manager.address)) {
            // The final answer carries the timing proof: 25 bytes
            if (frame.size() == 25 && frame[4] == 0xCB) {
                ++count;
            }
        }
        return count;
    };
    const size_t answers_before = answers();

    // More than half a slot per sleep
    sleep_clock_error_ms_ = 300;
    AdvanceTime(superframe_ms_ * 8);
    sleep_clock_error_ms_ = 0;
    EXPECT_GT(CountMemberFrames(nodes, 0xCA), requests_before);
    EXPECT_GT(answers(), answers_before);

    // The sleep clock calibration needs some sleeps to forget the bad ones
    const uint32_t budget = superframe_ms_ * 80;
    EXPECT_TRUE(AdvanceTime(budget, budget, kStepMs, 0, [&]() {
        return std::all_of(nodes.begin() + 1, nodes.end(), [&](TestNode* node) {
            return node->protocol != nullptr &&
                   node->protocol->GetState() ==
                       ProtocolState::NORMAL_OPERATION &&
                   node->protocol->GetNetworkManager() == manager.address;
        });
    })) << DescribeNetwork(nodes);
    // The manager kept its network and no member claimed one
    EXPECT_EQ(manager.protocol->GetState(), ProtocolState::NETWORK_MANAGER);
    EXPECT_EQ(NetworkIdOf(manager), formed_network_id_);
    EXPECT_EQ(CountMemberFrames(nodes, 0xC7), 0u);
    sleeps_without_beacon_.clear();
}

// Authenticated mode: a member that deep-sleeps every superframe renews its
// timing proof without leaving the network. It stays awake for the answer
// after its request and goes back to its sleeps.
TEST_P(DeepSleepTest, SleepingMemberRenewsItsTimingProof) {
    if (!GetParam().authenticated) {
        GTEST_SKIP() << "Only authenticated mode has a timing budget";
    }
    auto nodes = FormNetwork(GetParam());
    ASSERT_FALSE(HasFatalFailure());
    TestNode& manager = *nodes.front();
    TestNode& farthest = *nodes.back();
    ASSERT_TRUE(WaitForResumes(nodes, 2)) << DescribeNetwork(nodes);

    // The budget of a member lasts a few superframes of awake time
    const uint32_t total_slots =
        manager.protocol->GetSuperframeServiceForTest()->GetTotalSlots();
    member_awake_clock_ppm_ = 500000u / (4 * total_slots);
    const size_t requests_before = CountMemberFrames(nodes, 0xCA);
    std::map<AddressType, size_t> resumes_before;
    for (auto* node : nodes) {
        resumes_before[node->address] = CountOf(resumed_boots_, node->address);
    }

    EXPECT_TRUE(StaysHealthy(nodes, manager.address, superframe_ms_ * 60,
                             formed_network_id_))
        << DescribeNetwork(nodes);
    const size_t requests = CountMemberFrames(nodes, 0xCA) - requests_before;
    std::cout << "[ RENEWAL  ] sleeping members sent " << requests
              << " join requests in 60 superframes" << std::endl;
    // Each member renewed, and more than once
    EXPECT_GE(requests, 2 * (nodes.size() - 1));
    for (size_t i = 1; i < nodes.size(); ++i) {
        EXPECT_EQ(CountOf(fallback_boots_, nodes[i]->address), 0u)
            << nodes[i]->name;
        // The sleeps went on between the renewals
        EXPECT_GE(CountOf(resumed_boots_, nodes[i]->address) -
                      resumes_before[nodes[i]->address],
                  20u)
            << nodes[i]->name;
    }
    EXPECT_EQ(ExpectDataFlows(manager, farthest, 3), 3u);
    EXPECT_EQ(ExpectDataFlows(farthest, manager, 3), 3u);
}

// Authenticated mode, rule B7 across a deep sleep. The time a member was
// awake since its last beacon is booked against its timing budget when it
// goes to sleep, so the state it resumes from holds it. Over twenty
// superframes of sleeping and waking the booked clock error is at least
// the awake time at the awake rate, less the superframe in progress.
TEST_P(DeepSleepTest, AwakeTimeBeforeADeepSleepCountsAgainstTheBudget) {
    if (!GetParam().authenticated) {
        GTEST_SKIP() << "Only authenticated mode has a timing budget";
    }
    auto nodes = FormNetwork(GetParam());
    ASSERT_FALSE(HasFatalFailure());
    TestNode& member = *nodes.back();
    ASSERT_TRUE(WaitForResumes(nodes, 2)) << DescribeNetwork(nodes);

    // A budget that lasts 80 superframes of awake time: no renewal falls
    // into the test. The rate is in use from the next wake-up of a node.
    const uint32_t total_slots =
        nodes.front()->protocol->GetSuperframeServiceForTest()->GetTotalSlots();
    const uint32_t ppm = 500000u / (80 * total_slots);
    ASSERT_GT(ppm, 0u);
    member_awake_clock_ppm_ = ppm;
    const size_t sleeps_at_start = CountOf(resumed_boots_, member.address);

    bool counting = false;
    uint64_t awake_ms = 0;
    uint32_t first_drift_us = 0;
    uint32_t last_drift_us = 0;
    uint32_t renewals = 0;
    for (uint32_t elapsed = 0; elapsed < 22 * superframe_ms_;
         elapsed += kStepMs) {
        AdvanceTime(kStepMs);
        if (IsSleeping(member) || member.protocol == nullptr) {
            continue;
        }
        if (CountOf(resumed_boots_, member.address) <= sleeps_at_start) {
            continue;
        }
        const security::SecurityStats stats =
            member.protocol->GetSecurityStats();
        ASSERT_EQ(member.protocol->GetState(), ProtocolState::NORMAL_OPERATION);
        if (!counting) {
            counting = true;
            first_drift_us = stats.timing_drift_us;
            renewals = stats.timing_renewals;
            continue;
        }
        ASSERT_EQ(stats.timing_renewals, renewals);
        ASSERT_GE(stats.timing_drift_us, last_drift_us)
            << "the booked clock error went down without a timing proof";
        awake_ms += kStepMs;
        last_drift_us = stats.timing_drift_us;
    }
    ASSERT_TRUE(counting);
    ASSERT_GT(awake_ms, 4 * superframe_ms_) << "the member hardly woke";
    const uint64_t booked_us = last_drift_us - first_drift_us;
    const uint64_t awake_us = awake_ms * ppm / 1000;
    const uint64_t one_superframe_us =
        static_cast<uint64_t>(superframe_ms_) * ppm / 1000;
    std::cout << "[ BUDGET   ] awake " << awake_ms << " ms of "
              << 22 * superframe_ms_ << " ms, booked " << booked_us
              << " us, awake time at " << ppm << " ppm is " << awake_us
              << " us, one superframe " << one_superframe_us << " us"
              << std::endl;
    EXPECT_GE(booked_us + one_superframe_us, awake_us);
    sleeps_without_beacon_.clear();
}
#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE

TEST_P(DeepSleepTest, ResumeAfterTheBeaconWaitsForTheNextBeacon) {
    auto nodes = FormNetwork(GetParam());
    ASSERT_FALSE(HasFatalFailure());
    TestNode& manager = *nodes.front();
    TestNode& farthest = *nodes.back();
    ASSERT_TRUE(WaitForResumes(nodes, 1)) << DescribeNetwork(nodes);

    // The clock gains on every sleep, and one wake-up comes after the beacon
    // slot of its superframe: the node must hear a beacon before sleeping.
    // In authenticated mode the clock keeps its declared figure, because a
    // larger error is refused there as a late beacon.
    sleep_clock_error_ms_ = GetParam().authenticated ? 0 : 200;
    next_wake_delay_ms_ = superframe_ms_ / 3;
    ASSERT_TRUE(WaitForResumes(nodes, 4)) << DescribeNetwork(nodes);
    ASSERT_FALSE(next_wake_delay_ms_.has_value());
    EXPECT_TRUE(StaysHealthy(nodes, manager.address, superframe_ms_ * 10,
                             formed_network_id_))
        << DescribeNetwork(nodes);
    EXPECT_EQ(ExpectDataFlows(farthest, manager, 3), 3u);
    EXPECT_EQ(ExpectDataFlows(manager, farthest, 3), 3u);
    EXPECT_TRUE(LinksIntact(nodes, farthest));
}

TEST_P(DeepSleepTest, ResumedMemberIsReadyToSendOnlyAfterItsBeacon) {
    auto nodes = FormNetwork(GetParam());
    ASSERT_FALSE(HasFatalFailure());
    TestNode& manager = *nodes.front();
    ASSERT_TRUE(WaitForResumes(nodes, 1)) << DescribeNetwork(nodes);

    // The next wake-up comes after the beacon slot of its superframe, so the
    // member waits most of a superframe for a beacon
    next_wake_delay_ms_ = superframe_ms_ / 3;
    TestNode* resumed = nullptr;
    const auto awaiting_resync = [&]() {
        for (size_t i = 1; i < nodes.size(); ++i) {
            if (nodes[i]->protocol != nullptr &&
                nodes[i]
                    ->protocol->GetNetworkServiceForTest()
                    ->IsAwaitingResync()) {
                resumed = nodes[i];
                return true;
            }
        }
        return false;
    };
    ASSERT_TRUE(AdvanceTime(superframe_ms_ * 4, superframe_ms_ * 4, kStepMs, 0,
                            awaiting_resync))
        << DescribeNetwork(nodes);

    const Result waiting = resumed->protocol->IsReadyToSend();
    EXPECT_FALSE(waiting) << resumed->name;
    EXPECT_EQ(waiting.getErrorCode(), LoraMesherErrorCode::kInvalidState);
    EXPECT_FALSE(resumed->protocol->IsReadyToSend(manager.address));

    // The beacon confirms the schedule, and uplinks sent right away arrive
    const auto confirmed = [&]() {
        return resumed->protocol != nullptr &&
               !resumed->protocol->GetNetworkServiceForTest()
                    ->IsAwaitingResync();
    };
    ASSERT_TRUE(AdvanceTime(superframe_ms_ * 2, superframe_ms_ * 2, kStepMs, 0,
                            confirmed))
        << DescribeNetwork(nodes);
    EXPECT_TRUE(resumed->protocol->IsReadyToSend(manager.address))
        << resumed->name;
    EXPECT_EQ(ExpectDataFlows(*resumed, manager, 3), 3u);
}

TEST_P(DeepSleepTest, ReadinessBoundsTheQueueAndKeepsDeepSleep) {
    auto nodes = FormNetwork(GetParam());
    ASSERT_FALSE(HasFatalFailure());
    TestNode& manager = *nodes.front();
    TestNode& farthest = *nodes.back();
    ASSERT_TRUE(WaitForResumes(nodes, 1)) << DescribeNetwork(nodes);
    const auto ready = [&]() {
        return farthest.protocol != nullptr &&
               farthest.protocol->IsReadyToSend(manager.address);
    };
    ASSERT_TRUE(
        AdvanceTime(superframe_ms_ * 2, superframe_ms_ * 2, kStepMs, 0, ready))
        << DescribeNetwork(nodes);

    // Readiness stops the application once the queue holds what the
    // node's data slots carry in a superframe
    const uint8_t data_slots = farthest.protocol->GetDataSlotsPerSuperframe();
    ASSERT_GT(data_slots, 0u);
    uint8_t queued = 0;
    while (ready() && queued <= data_slots) {
        ASSERT_TRUE(
            SendMessage(farthest, manager, {kDataMarker, 0xEE, queued}));
        ++queued;
    }
    EXPECT_EQ(queued, data_slots);
    EXPECT_EQ(farthest.protocol->IsReadyToSend(manager.address).getErrorCode(),
              LoraMesherErrorCode::kQueueFull);

    // The data slots carry the queue before the SLEEP run, and an
    // application that sends once per wake, as soon as the node is ready,
    // keeps it deep-sleeping every superframe
    const size_t sleeps = CountOf(deep_sleeps_, farthest.address);
    size_t sent_at_resume = CountOf(resumed_boots_, farthest.address);
    size_t sent = 0;
    static_cast<void>(
        AdvanceTime(superframe_ms_ * 8, superframe_ms_ * 8, kStepMs, 0, [&]() {
            const size_t resumes = CountOf(resumed_boots_, farthest.address);
            if (resumes != sent_at_resume && ready()) {
                EXPECT_TRUE(SendMessage(
                    farthest, manager,
                    {kDataMarker, 0xEF, static_cast<uint8_t>(sent)}));
                sent_at_resume = resumes;
                ++sent;
            }
            return false;
        }));
    EXPECT_GE(CountOf(deep_sleeps_, farthest.address), sleeps + 7)
        << DescribeNetwork(nodes);
    EXPECT_GE(sent, 6u);
}

TEST_P(DeepSleepTest, NewNodeJoinsThroughADeepSleepingSponsor) {
    if (GetParam().authenticated) {
        GTEST_SKIP() << "In authenticated mode a resumed member accepts only "
                        "beacons until it has followed one, and the discovery "
                        "band lies before that beacon";
    }
    auto nodes = FormNetwork(GetParam());
    ASSERT_FALSE(HasFatalFailure());
    TestNode& manager = *nodes.front();
    TestNode& sponsor = *nodes.back();
    ASSERT_TRUE(WaitForResumes(nodes, 1)) << DescribeNetwork(nodes);

    // The newcomer hears only a member that deep-sleeps every superframe;
    // the member is awake in the discovery band at the end of the superframe
    const AddressType address =
        static_cast<AddressType>(kBaseAddress + nodes.size());
    TestNode& newcomer =
        CreateNode("Newcomer", address, NodeRole::NODE_ONLY, PinConfig(),
                   RadioConfig(), MakeCustomizer(address));
    for (auto* node : nodes) {
        SetLinkStatus(newcomer, *node, node == &sponsor);
    }
    nodes.push_back(&newcomer);
    ASSERT_TRUE(StartNode(newcomer));
    const size_t sponsor_sleeps = CountOf(deep_sleeps_, sponsor.address);

    ASSERT_TRUE(WaitForHealthyNetwork(
        nodes, manager.address, RecoveryBudgetMs(nodes), formed_network_id_))
        << DescribeNetwork(nodes);
    EXPECT_GT(CountOf(deep_sleeps_, sponsor.address), sponsor_sleeps)
        << "The sponsor kept deep-sleeping while the newcomer joined";
    EXPECT_EQ(CountOf(fallback_boots_, sponsor.address), 0u);
    EXPECT_EQ(ExpectDataFlows(newcomer, manager, 2), 2u);
}

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE
// A resume snapshot saved with authenticated mode on is not resumed with the
// mode off, and the other way round: the node boots as after a power cut.
TEST_P(DeepSleepTest, SnapshotOfTheOtherModeIsNotResumed) {
    auto nodes = FormNetwork(GetParam());
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(WaitForResumes(nodes, 1)) << DescribeNetwork(nodes);
    TestNode& member = *nodes.back();
    const AddressType address = member.address;
    const size_t fallbacks = CountOf(fallback_boots_, address);

    // The next boot of the member runs in the other mode
    if (GetParam().authenticated) {
        security_stores_.erase(address);
    } else {
        security_stores_[address] =
            std::make_shared<security::MemorySecurityStore>();
        // The mode takes a sleeping node only with a crystal sleep clock
        spec_.member_deep_sleep->clock_drift_ppm = 20;
        spec_.member_deep_sleep->calibrated_drift_ppm = 20;
    }
    ASSERT_TRUE(AdvanceTime(
        superframe_ms_ * 4, superframe_ms_ * 4, kStepMs, 0,
        [&]() { return CountOf(fallback_boots_, address) > fallbacks; }))
        << DescribeNetwork(nodes);
    ASSERT_NE(member.protocol, nullptr);
    EXPECT_EQ(member.protocol->GetSecurityMode(),
              GetParam().authenticated
                  ? security::SecurityMode::kDisabled
                  : security::SecurityMode::kAuthenticated);
}
#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE

// Rule S7. A save that reports an error may have written part of the state.
// In authenticated mode the member goes on sealing only once the store is
// empty again: while the erase fails it stays silent, and it sends again
// when the erase works. With the mode off the member goes on as before.
TEST_P(DeepSleepTest, SnapshotThatCannotBeErasedKeepsTheNodeSilent) {
    auto nodes = FormNetwork(GetParam());
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(WaitForResumes(nodes, 1)) << DescribeNetwork(nodes);
    TestNode& member = *nodes.back();
    LimitedStateStore& store = *stores_.at(member.address);
    const auto sent = [&]() {
        return virtual_network_.GetSentMessages(member.address).size();
    };

    store.FailSavesAfterWriting(true);
    store.RefuseClears(true);
    const size_t failed = store.GetFailedSaves();
    ASSERT_TRUE(AdvanceTime(superframe_ms_ * 4, superframe_ms_ * 4, kStepMs, 0,
                            [&]() { return store.GetFailedSaves() > failed; }))
        << DescribeNetwork(nodes);
    ASSERT_TRUE(store.Load().has_value());

    // Three superframes with the snapshot still in the store
    const size_t sent_before = sent();
    AdvanceTime(superframe_ms_ * 3, superframe_ms_ * 3, kStepMs, 0,
                []() { return false; });
    ASSERT_NE(member.protocol, nullptr);
    EXPECT_FALSE(IsSleeping(member));
    if (GetParam().authenticated) {
        EXPECT_EQ(sent(), sent_before)
            << "the member sent frames while its snapshot was stored";
    } else {
        EXPECT_GT(sent(), sent_before);
    }

    // The store works again: the member erases the snapshot and sends
    store.FailSavesAfterWriting(false);
    store.RefuseClears(false);
    const size_t sent_locked = sent();
    ASSERT_TRUE(AdvanceTime(superframe_ms_ * 8, superframe_ms_ * 8, kStepMs, 0,
                            [&]() { return sent() > sent_locked; }))
        << DescribeNetwork(nodes);
}

// A snapshot that is still in the store after the erase at a wake could be
// applied at a later wake too. In authenticated mode the node does not
// resume from it: it starts cold, joins again and does not deep-sleep
// until the erase works. With the mode off the node resumes as before.
TEST_P(DeepSleepTest, SnapshotStillStoredAtAWakeIsNotResumed) {
    auto nodes = FormNetwork(GetParam());
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(WaitForResumes(nodes, 1)) << DescribeNetwork(nodes);
    TestNode& manager = *nodes.front();
    TestNode& member = *nodes.back();
    LimitedStateStore& store = *stores_.at(member.address);

    store.RefuseClears(true);
    const size_t resumed = CountOf(resumed_boots_, member.address);
    const size_t fallback = CountOf(fallback_boots_, member.address);
    if (GetParam().authenticated) {
        ASSERT_TRUE(AdvanceTime(
            superframe_ms_ * 4, superframe_ms_ * 4, kStepMs, 0,
            [&]() {
                return CountOf(fallback_boots_, member.address) > fallback;
            }))
            << DescribeNetwork(nodes);
        EXPECT_EQ(CountOf(resumed_boots_, member.address), resumed);
        // The node holds the snapshot: it does not sleep on it again
        const size_t sleeps = CountOf(deep_sleeps_, member.address);
        AdvanceTime(superframe_ms_ * 6, superframe_ms_ * 6, kStepMs, 0,
                    []() { return false; });
        EXPECT_EQ(CountOf(resumed_boots_, member.address), resumed);
        EXPECT_EQ(CountOf(deep_sleeps_, member.address), sleeps);
        EXPECT_FALSE(IsSleeping(member));
    } else {
        ASSERT_TRUE(AdvanceTime(
            superframe_ms_ * 4, superframe_ms_ * 4, kStepMs, 0,
            [&]() {
                return CountOf(resumed_boots_, member.address) > resumed;
            }))
            << DescribeNetwork(nodes);
        EXPECT_EQ(CountOf(fallback_boots_, member.address), fallback);
    }

    store.RefuseClears(false);
    ASSERT_TRUE(WaitForHealthyNetwork(
        nodes, manager.address, RecoveryBudgetMs(nodes), formed_network_id_))
        << DescribeNetwork(nodes);
    EXPECT_TRUE(unexpected_managers_.empty());
}

TEST_P(DeepSleepTest, LateWakeFallsBackToRejoining) {
    auto nodes = FormNetwork(GetParam());
    ASSERT_FALSE(HasFatalFailure());
    TestNode& manager = *nodes.front();
    ASSERT_TRUE(WaitForResumes(nodes, 1)) << DescribeNetwork(nodes);

    // The next wake-ups come more than a superframe too late
    extra_wake_delay_ms_ = superframe_ms_ * 2;
    TestNode& farthest = *nodes.back();
    const size_t sleeps = CountOf(deep_sleeps_, farthest.address);
    ASSERT_TRUE(AdvanceTime(
        superframe_ms_ * 4, superframe_ms_ * 4, kStepMs, 0,
        [&]() { return CountOf(fallback_boots_, farthest.address) > 0; }))
        << DescribeNetwork(nodes);
    extra_wake_delay_ms_ = 0;
    EXPECT_GT(CountOf(deep_sleeps_, farthest.address), sleeps);

    // The late node rejoins the same network and keeps its slot
    ASSERT_TRUE(WaitForHealthyNetwork(
        nodes, manager.address, RecoveryBudgetMs(nodes), formed_network_id_))
        << DescribeNetwork(nodes);
    EXPECT_TRUE(unexpected_managers_.empty());
    EXPECT_EQ(ExpectDataFlows(farthest, manager, 2), 2u);
}

INSTANTIATE_TEST_SUITE_P(
    Scenarios, DeepSleepTest,
    ::testing::Values(
        DeepSleepScenario{"Star3", NodeRebootFixture::Topology::kStar, 3, 1.0f},
        DeepSleepScenario{"Line3", NodeRebootFixture::Topology::kLine, 3, 1.0f},
        DeepSleepScenario{"Line4_LowDuty", NodeRebootFixture::Topology::kLine,
                          4, 0.2f}),
    [](const ::testing::TestParamInfo<DeepSleepScenario>& info) {
        return std::string(info.param.label);
    });

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE
// A star with every node in authenticated mode: a member seals nothing
// between the capture of its state and the beacon after its resume, and data
// still reaches it exactly once. Section 13 tests 7, 8 and 9 of the
// specification of the mode. Lean: safe_nothing_passes_before_beacon,
// safe_slot_leaf_wakes, safe_leaf_resync.
// A line is left out: its relay deep-sleeps before the far node has joined,
// and a member that deep-sleeps does not sponsor a join in this mode.
INSTANTIATE_TEST_SUITE_P(
    Authenticated, DeepSleepTest,
    ::testing::Values(DeepSleepScenario{
        "Star3", NodeRebootFixture::Topology::kStar, 3, 1.0f, true}),
    [](const ::testing::TestParamInfo<DeepSleepScenario>& info) {
        return std::string(info.param.label);
    });
#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE

}  // namespace
}  // namespace test
}  // namespace loramesher
