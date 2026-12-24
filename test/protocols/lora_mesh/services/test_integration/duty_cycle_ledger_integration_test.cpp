/**
 * @file duty_cycle_ledger_integration_test.cpp
 * @brief Duty cycle ledger of running nodes against the frames on the air
 *
 * The virtual network keeps every frame a node hands to its radio. The
 * ledger of the node must hold the time on air of exactly those frames, and
 * it must never hold a transmission back.
 */

#include <gtest/gtest.h>
#include <algorithm>
#include <cstdint>
#include <deque>
#include <iostream>
#include <vector>

#include "lora_mesh_test_fixture.hpp"
#include "utils/lora_airtime.hpp"

namespace loramesher {
namespace test {

class DutyCycleLedgerIntegrationTests : public LoRaMeshTestFixture {
   protected:
    /// Sum over the frames the virtual network saw from one node
    struct OnAir {
        size_t frames = 0;
        /// Time on air by the library's equation (microseconds)
        uint64_t library_us = 0;
        /// Time on air as the virtual network charges it (ms per frame,
        /// rounded up)
        uint64_t network_ms = 0;
    };

    uint64_t NowMs() const {
        return static_cast<os::RTOSMock*>(&GetRTOS())->getVirtualTime();
    }

    /// Time on air of one frame of @p node by the library's equation
    static uint32_t LibraryAirtimeUs(const TestNode& node, size_t bytes) {
        const RadioConfig& radio = node.radio_config;
        return airtime::CalculateTimeOnAirUs(
            radio.getSpreadingFactor(), radio.getBandwidth(),
            radio.getCodingRate(), static_cast<uint16_t>(bytes),
            radio.getPreambleLength(), radio.getCRC(), true,
            airtime::ShouldEnableLdro(radio.getSpreadingFactor(),
                                      radio.getBandwidth()));
    }

    /// Time on air of one frame of @p node as the virtual network models it
    static uint32_t NetworkAirtimeMs(const TestNode& node, size_t bytes) {
        const RadioConfig& radio = node.radio_config;
        return CalculateLoRaTimeOnAir(
            static_cast<uint8_t>(bytes), radio.getSpreadingFactor(),
            static_cast<uint32_t>(radio.getBandwidth() * 1000),
            radio.getCodingRate(), radio.getPreambleLength(), true,
            radio.getCRC());
    }

    OnAir FramesOnAir(const TestNode& node) const {
        OnAir total;
        for (const auto& frame :
             virtual_network_.GetSentMessages(node.address)) {
            ++total.frames;
            total.library_us += LibraryAirtimeUs(node, frame.size());
            total.network_ms += NetworkAirtimeMs(node, frame.size());
        }
        return total;
    }

    /// The ledger of @p node holds exactly the frames the network saw
    void ExpectLedgerMatchesAir(TestNode& node) {
        const OnAir on_air = FramesOnAir(node);
        const DutyCycleStatus status =
            node.hardware_manager->GetDutyCycleStatus();

        EXPECT_EQ(status.frames, on_air.frames) << node.name;
        EXPECT_EQ(status.airtime_ms, (on_air.library_us + 999) / 1000)
            << node.name;
        // The network rounds every frame up to a whole millisecond
        EXPECT_LE(status.airtime_ms, on_air.network_ms) << node.name;
        EXPECT_GE(status.airtime_ms + on_air.frames, on_air.network_ms)
            << node.name;
        const double usage = static_cast<double>(on_air.library_us) /
                             (static_cast<double>(status.budget_ms) * 1000.0);
        EXPECT_NEAR(status.usage, usage, 1e-4 * std::max(1.0, usage))
            << node.name;
    }

    std::vector<TestNode*> StartLineOfThree() {
        auto nodes = GenerateLineTopology(3, 0x1000, "Node", 0);
        for (auto* node : nodes) {
            EXPECT_TRUE(StartNode(*node));
        }
        EXPECT_TRUE(WaitForNetworkFormation(nodes, 2));
        return nodes;
    }
};

/**
 * @brief Half an hour of a three-node line with traffic in both directions:
 * at every checkpoint each ledger equals the sum of the frames its node put
 * on the air, and the ledger's default settings are one hour at 1 %.
 */
TEST_F(DutyCycleLedgerIntegrationTests, LongRunMatchesTheFramesOnTheAir) {
    auto nodes = StartLineOfThree();
    ASSERT_EQ(nodes.size(), 3u);
    TestNode& manager = *nodes[0];
    TestNode& relay = *nodes[1];
    TestNode& leaf = *nodes[2];

    const DutyCycleStatus defaults =
        manager.hardware_manager->GetDutyCycleStatus();
    EXPECT_EQ(defaults.window_ms, 3600000u);
    EXPECT_EQ(defaults.budget_ms, 36000u);
    EXPECT_FLOAT_EQ(defaults.limit, 0.01f);

    const uint32_t superframe_ms = GetSuperframeDuration(manager);
    ASSERT_GT(superframe_ms, 0u);

    const uint64_t start_ms = NowMs();
    const uint64_t kRunMs = 30 * 60 * 1000;
    uint8_t counter = 0;
    size_t checkpoints = 0;
    while (NowMs() - start_ms < kRunMs) {
        // Traffic that the relay forwards, a little every superframe
        (void)leaf.protocol->SendData(manager.address,
                                      {0xA0, counter, 0x01, 0x02, 0x03});
        (void)manager.protocol->SendData(leaf.address,
                                         std::vector<uint8_t>(40, counter));
        ++counter;
        AdvanceTime(superframe_ms, 0, 1000);

        if (counter % 16 == 0) {
            for (auto* node : nodes) {
                ExpectLedgerMatchesAir(*node);
            }
            ++checkpoints;
        }
    }
    EXPECT_GT(checkpoints, 3u);

    for (auto* node : nodes) {
        ExpectLedgerMatchesAir(*node);
        const DutyCycleStatus status =
            node->hardware_manager->GetDutyCycleStatus();
        EXPECT_GT(status.frames, 100u) << node->name;
        EXPECT_GT(status.airtime_ms, 0u) << node->name;
        std::cout << node->name << ": " << status.frames << " frames, "
                  << status.airtime_ms << " ms on air in " << (NowMs() / 1000)
                  << " s, " << (status.duty_cycle * 100.0f)
                  << " % of the window, " << (status.usage * 100.0f)
                  << " % of the limit" << std::endl;
    }
    // The relay forwarded data, so it sent more than its own control frames
    EXPECT_FALSE(GetReceivedMessages(manager).empty());
    EXPECT_FALSE(GetReceivedMessages(leaf).empty());
    (void)relay;
}

/**
 * @brief With a window of five minutes the ledger follows the frames of the
 * last five minutes: never fewer, and at most those of one bucket more.
 */
TEST_F(DutyCycleLedgerIntegrationTests, SlidingWindowFollowsTheLastWindow) {
    auto nodes = GenerateLineTopology(3, 0x1000, "Node", 0);
    ASSERT_EQ(nodes.size(), 3u);
    TestNode& manager = *nodes[0];

    DutyCycleConfig five_minutes;
    five_minutes.window_ms = 300000;
    five_minutes.limit = 0.01f;
    ASSERT_TRUE(manager.hardware_manager->ConfigureDutyCycle(five_minutes));
    const uint32_t kBucketMs = 5000;
    const uint32_t kStepMs = 100;

    for (auto* node : nodes) {
        ASSERT_TRUE(StartNode(*node));
    }

    // Frames of the manager with the virtual time of the step they appeared
    // in: a frame stamped t started in (t - kStepMs, t]
    struct Stamped {
        uint64_t seen_ms;
        uint32_t airtime_us;
    };

    std::deque<Stamped> frames;
    size_t seen = 0;
    auto airtime_since = [&](uint64_t from_ms) {
        uint64_t sum = 0;
        for (const auto& frame : frames) {
            if (frame.seen_ms >= from_ms) {
                sum += frame.airtime_us;
            }
        }
        return sum;
    };

    const uint64_t kRunMs = 20 * 60 * 1000;
    const uint64_t start_ms = NowMs();
    size_t checks = 0;
    uint64_t next_check_ms = start_ms + 7000;
    while (NowMs() - start_ms < kRunMs) {
        AdvanceTime(kStepMs, 0, kStepMs);
        const uint64_t now = NowMs();
        const auto sent = virtual_network_.GetSentMessages(manager.address);
        for (; seen < sent.size(); ++seen) {
            frames.push_back(
                {now, LibraryAirtimeUs(manager, sent[seen].size())});
        }

        if (now < next_check_ms) {
            continue;
        }
        next_check_ms = now + 7300;
        ++checks;

        const DutyCycleStatus status =
            manager.hardware_manager->GetDutyCycleStatus();
        const uint64_t window = five_minutes.window_ms;
        // Frames that certainly started inside the last window
        const uint64_t inside =
            airtime_since(now > window ? now - window + kStepMs : 0);
        // Frames that may still be in the account: one bucket more
        const uint64_t reach = window + kBucketMs + kStepMs;
        const uint64_t at_most = airtime_since(now > reach ? now - reach : 0);
        EXPECT_GE(static_cast<uint64_t>(status.airtime_ms) * 1000, inside)
            << "at " << now << " ms";
        EXPECT_LE(static_cast<uint64_t>(status.airtime_ms) * 1000,
                  at_most + 999)
            << "at " << now << " ms";
    }
    EXPECT_GT(checks, 100u);

    // The run is four windows long: frames left the account
    const DutyCycleStatus status =
        manager.hardware_manager->GetDutyCycleStatus();
    EXPECT_LT(static_cast<uint64_t>(status.airtime_ms) * 1000,
              airtime_since(0));
    EXPECT_GT(status.airtime_ms, 0u);
    EXPECT_EQ(status.frames, frames.size());
}

/**
 * @brief A node far above its limit keeps transmitting: the ledger reports
 * the excess and the wait, and the mesh delivers as before.
 */
TEST_F(DutyCycleLedgerIntegrationTests, ReachingTheLimitDoesNotStopTheNode) {
    auto nodes = GenerateLineTopology(3, 0x1000, "Node", 0);
    ASSERT_EQ(nodes.size(), 3u);
    TestNode& manager = *nodes[0];
    TestNode& leaf = *nodes[2];

    // 20 parts per million of one hour: 72 ms, less than two short frames
    DutyCycleConfig tight;
    tight.window_ms = 3600000;
    tight.limit = 0.00002f;
    for (auto* node : nodes) {
        ASSERT_TRUE(node->hardware_manager->ConfigureDutyCycle(tight));
        ASSERT_TRUE(StartNode(*node));
    }
    ASSERT_TRUE(WaitForNetworkFormation(nodes, 2));

    const uint32_t superframe_ms = GetSuperframeDuration(manager);
    AdvanceTime(3 * superframe_ms, 0, 1000);

    for (auto* node : nodes) {
        const DutyCycleStatus status =
            node->hardware_manager->GetDutyCycleStatus();
        EXPECT_EQ(status.budget_ms, 72u);
        EXPECT_GT(status.usage, 1.0f) << node->name;
        EXPECT_GT(node->hardware_manager->GetTimeUntilFrameAllowed(20), 0u)
            << node->name;
        // A frame longer than the whole budget can never fit
        EXPECT_EQ(node->hardware_manager->GetTimeUntilFrameAllowed(255),
                  UINT32_MAX)
            << node->name;
    }

    // Above the limit the nodes still send, forward and deliver
    const size_t frames_before = FramesOnAir(manager).frames;
    const size_t received_before = GetReceivedMessages(manager).size();
    ASSERT_TRUE(leaf.protocol->SendData(manager.address, {0x01, 0x02, 0x03}));
    AdvanceTime(4 * superframe_ms, 0, 1000);

    EXPECT_GT(FramesOnAir(manager).frames, frames_before);
    EXPECT_GT(GetReceivedMessages(manager).size(), received_before);
    for (auto* node : nodes) {
        ExpectLedgerMatchesAir(*node);
    }
}

}  // namespace test
}  // namespace loramesher
