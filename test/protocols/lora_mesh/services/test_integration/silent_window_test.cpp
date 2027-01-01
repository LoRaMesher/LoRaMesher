/**
 * @file silent_window_test.cpp
 * @brief Silent window accessor of running nodes against their slot tables
 *
 * A line of three nodes (manager, relay, leaf). The window each node reports
 * is checked against a search written here over a copy of its slot table and
 * the superframe timing, and against what the nodes put on the air.
 */

#include <gtest/gtest.h>
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#include "lora_mesh_test_fixture.hpp"

namespace loramesher {
namespace test {

namespace {
using SlotAllocation = types::protocols::lora_mesh::SlotAllocation;
using SlotType = SlotAllocation::SlotType;
using ProtocolState = protocols::lora_mesh::INetworkService::ProtocolState;
}  // namespace

class SilentWindowTests : public LoRaMeshTestFixture {
   protected:
    static constexpr uint32_t kGuardMs =
        protocols::LoRaMeshProtocol::kDefaultSilentWindowGuardMs;

    /// Schedule of one node, read without the accessor under test
    struct Schedule {
        std::vector<SlotAllocation> table;
        uint32_t origin_ms = 0;  ///< Start of a superframe (tick ms)
        uint32_t slot_ms = 0;
        uint16_t total_slots = 0;

        uint32_t SuperframeMs() const { return slot_ms * total_slots; }

        bool IsSleep(uint32_t slot) const {
            slot %= total_slots;
            return slot >= table.size() || table[slot].type == SlotType::SLEEP;
        }

        /// Slot that contains the instant @p time_ms
        uint16_t SlotAt(uint32_t time_ms) const {
            const uint32_t position = (time_ms - origin_ms) % SuperframeMs();
            return static_cast<uint16_t>(position / slot_ms);
        }

        /// True if the node has only SLEEP slots from @p from_ms to @p to_ms
        bool IsSilentBetween(uint32_t from_ms, uint32_t to_ms) const {
            for (uint32_t t = from_ms; t < to_ms; t += slot_ms / 4) {
                if (!IsSleep(SlotAt(t))) {
                    return false;
                }
            }
            return IsSleep(SlotAt(to_ms));
        }

        /// Time from @p time_ms to the start of the next slot that is not
        /// SLEEP (0 if the slot at @p time_ms is active)
        uint32_t TimeToNextActiveSlot(uint32_t time_ms) const {
            const uint32_t position = (time_ms - origin_ms) % SuperframeMs();
            const uint32_t slot = position / slot_ms;
            if (!IsSleep(slot)) {
                return 0;
            }
            for (uint32_t ahead = 1; ahead <= total_slots; ++ahead) {
                if (!IsSleep(slot + ahead)) {
                    return ahead * slot_ms - position % slot_ms;
                }
            }
            return UINT32_MAX;
        }

        /// Time since the end of the last slot that is not SLEEP
        uint32_t TimeSinceLastActiveSlot(uint32_t time_ms) const {
            const uint32_t position = (time_ms - origin_ms) % SuperframeMs();
            const uint32_t slot = position / slot_ms;
            if (!IsSleep(slot)) {
                return 0;
            }
            for (uint32_t back = 1; back <= total_slots; ++back) {
                if (!IsSleep(slot + total_slots - back)) {
                    return (back - 1) * slot_ms + position % slot_ms;
                }
            }
            return UINT32_MAX;
        }
    };

    uint32_t NowMs() const {
        return static_cast<uint32_t>(
            static_cast<os::RTOSMock*>(&GetRTOS())->getVirtualTime());
    }

    Schedule ReadSchedule(TestNode& node) {
        Schedule schedule;
        auto* superframe = node.protocol->GetSuperframeServiceForTest();
        schedule.table = node.protocol->GetSlotTable();
        schedule.origin_ms = superframe->GetSlotStartTime(0);
        schedule.slot_ms = superframe->GetSlotDuration();
        schedule.total_slots = superframe->GetTotalSlots();
        return schedule;
    }

    /// Earliest instant from now on at which the node has been silent for
    /// one guard and stays silent for @p needed_ms plus one guard
    static std::optional<uint32_t> EarliestStart(const Schedule& schedule,
                                                 uint32_t now_ms,
                                                 uint32_t needed_ms,
                                                 uint32_t guard_ms) {
        auto IsStart = [&](uint32_t t) {
            return schedule.IsSleep(schedule.SlotAt(t)) &&
                   schedule.TimeSinceLastActiveSlot(t) >= guard_ms &&
                   schedule.TimeToNextActiveSlot(t) >=
                       std::max<uint32_t>(needed_ms, 1) + guard_ms;
        };
        if (IsStart(now_ms)) {
            return now_ms;
        }
        // Otherwise a window starts one guard after an active slot ends
        const uint32_t into_slot =
            (now_ms - schedule.origin_ms) % schedule.slot_ms;
        const uint32_t slot_start = now_ms - into_slot;
        for (uint32_t ahead = 0; ahead <= 2u * schedule.total_slots; ++ahead) {
            const uint32_t boundary = slot_start + ahead * schedule.slot_ms;
            const uint32_t candidate = boundary + guard_ms;
            const bool active_before = !schedule.IsSleep(
                schedule.SlotAt(boundary - schedule.slot_ms / 2));
            if (active_before && candidate >= now_ms && IsStart(candidate)) {
                return candidate;
            }
        }
        return std::nullopt;
    }

    /// The window @p node reports now agrees with its slot table
    void ExpectWindowMatchesSchedule(TestNode& node, uint32_t airtime_ms,
                                     bool network_wide_only = false) {
        const uint32_t now = NowMs();
        const Schedule schedule = ReadSchedule(node);
        const auto window = node.protocol->GetNextSilentWindow(
            airtime_ms, kGuardMs, network_wide_only);
        ASSERT_TRUE(window.has_value())
            << node.name << " at " << now << " ms, airtime " << airtime_ms;

        // Its slots are SLEEP slots of the table
        ASSERT_GT(window->slot_count, 0u);
        for (uint32_t i = 0; i < window->slot_count; ++i) {
            EXPECT_TRUE(schedule.IsSleep(window->first_slot + i))
                << node.name << " slot " << (window->first_slot + i);
        }
        // and the run ends at an active slot
        EXPECT_FALSE(schedule.IsSleep(window->first_slot + window->slot_count))
            << node.name;

        // In time it lies inside those slots, one guard from each end
        EXPECT_EQ(window->start_ms, now + window->time_until_start_ms);
        const uint32_t end_ms = window->start_ms + window->duration_ms;
        EXPECT_TRUE(schedule.IsSilentBetween(window->start_ms, end_ms))
            << node.name << " window " << window->start_ms << " to " << end_ms;
        EXPECT_GE(schedule.TimeSinceLastActiveSlot(window->start_ms), kGuardMs)
            << node.name;
        EXPECT_EQ(schedule.TimeToNextActiveSlot(end_ms), kGuardMs) << node.name;
        EXPECT_GE(window->duration_ms, airtime_ms);
        EXPECT_EQ(window->start_slack_ms, window->duration_ms - airtime_ms);
        EXPECT_EQ(window->guard_ms, kGuardMs);
        EXPECT_EQ(window->generation,
                  node.protocol->GetSilentWindowGeneration());
        EXPECT_TRUE(node.protocol->IsSilentWindowValid(*window)) << node.name;

        // It is the first stretch of the table that holds the request
        if (!network_wide_only) {
            const auto earliest =
                EarliestStart(schedule, now, airtime_ms, kGuardMs);
            ASSERT_TRUE(earliest.has_value()) << node.name;
            EXPECT_EQ(window->start_ms, *earliest)
                << node.name << " at " << now << " ms, airtime " << airtime_ms;
        }
    }

    std::vector<TestNode*> StartLineOfThree() {
        auto nodes = GenerateLineTopology(3, 0x1000, "Node", 0);
        for (auto* node : nodes) {
            EXPECT_TRUE(StartNode(*node));
        }
        EXPECT_TRUE(WaitForNetworkFormation(nodes, 2));
        // Let the routing tables and with them the slot tables settle
        AdvanceTime(4 * GetSuperframeDuration(*nodes[0]), 0, 100);
        return nodes;
    }

    /// One letter per slot: '.' SLEEP, upper case transmit, lower case listen
    static std::string Draw(const Schedule& schedule) {
        std::string line;
        for (const auto& slot : schedule.table) {
            switch (slot.type) {
                case SlotType::SLEEP:
                    line += '.';
                    break;
                case SlotType::TX:
                    line += 'T';
                    break;
                case SlotType::RX:
                    line += 'r';
                    break;
                case SlotType::SYNC_BEACON_TX:
                    line += 'S';
                    break;
                case SlotType::SYNC_BEACON_RX:
                    line += 's';
                    break;
                case SlotType::CONTROL_TX:
                    line += 'C';
                    break;
                case SlotType::CONTROL_RX:
                    line += 'c';
                    break;
                case SlotType::DISCOVERY_TX:
                    line += 'D';
                    break;
                case SlotType::DISCOVERY_RX:
                    line += 'd';
                    break;
                default:
                    line += '?';
                    break;
            }
        }
        return line;
    }

    void PrintSchedules(const std::vector<TestNode*>& nodes) {
        for (auto* node : nodes) {
            const Schedule schedule = ReadSchedule(*node);
            std::cout << node->name << " " << Draw(schedule) << " ("
                      << schedule.total_slots << " slots of "
                      << schedule.slot_ms << " ms)" << std::endl;
        }
    }

    size_t FramesSentBy(const TestNode& node) const {
        return virtual_network_.GetSentMessages(node.address).size();
    }
};

/**
 * @brief A node that is not a member of a network reports no window.
 */
TEST_F(SilentWindowTests, NoWindowBeforeTheNodeIsAMember) {
    auto& joiner = CreateJoiningNode("Joiner", 0x1001);

    EXPECT_FALSE(joiner.protocol->GetNextSilentWindow().has_value());
    ASSERT_TRUE(StartNode(joiner));
    AdvanceTime(2000, 0, 100);
    ASSERT_EQ(joiner.protocol->GetState(), ProtocolState::DISCOVERY);
    EXPECT_FALSE(joiner.protocol->GetNextSilentWindow().has_value());
    EXPECT_FALSE(joiner.protocol->IsSilentWindowValid(SilentWindow{}));
}

/**
 * @brief Manager, relay and leaf: at instants spread over two superframes the
 * reported window is made of SLEEP slots of the node's own table, keeps the
 * guard at both ends, and is the earliest stretch that holds the request.
 */
TEST_F(SilentWindowTests, WindowMatchesSlotTableForManagerRelayAndLeaf) {
    auto nodes = StartLineOfThree();
    ASSERT_EQ(nodes.size(), 3u);
    ASSERT_EQ(nodes[0]->protocol->GetState(), ProtocolState::NETWORK_MANAGER);

    const uint32_t slot_ms = GetSlotDuration(*nodes[0]);
    const uint32_t superframe_ms = GetSuperframeDuration(*nodes[0]);
    ASSERT_GT(slot_ms, 2 * kGuardMs);
    std::cout << "Superframe " << superframe_ms << " ms, slot " << slot_ms
              << " ms" << std::endl;

    // A step that is no divisor of the slot, so the instants fall at many
    // positions inside the slots
    const uint32_t step_ms = slot_ms / 3 + 7;
    size_t checks = 0;
    for (uint32_t elapsed = 0; elapsed < 2 * superframe_ms;
         elapsed += step_ms) {
        AdvanceTime(step_ms, 0, step_ms);
        for (auto* node : nodes) {
            ExpectWindowMatchesSchedule(*node, 0);
            ExpectWindowMatchesSchedule(*node, slot_ms / 2);
            ExpectWindowMatchesSchedule(*node, 2 * slot_ms);
            ++checks;
        }
        if (HasFatalFailure() || HasNonfatalFailure()) {
            break;
        }
    }
    EXPECT_GT(checks, 30u);
}

/**
 * @brief The sleep band is one window for the whole network: manager, relay
 * and leaf report the same slots for it, and no node transmits in it.
 */
TEST_F(SilentWindowTests, SleepBandWindowIsSharedAndNobodyTransmitsInIt) {
    auto nodes = StartLineOfThree();
    ASSERT_EQ(nodes.size(), 3u);

    std::vector<SilentWindow> windows;
    for (auto* node : nodes) {
        ExpectWindowMatchesSchedule(*node, 0, /*network_wide_only=*/true);
        const auto window =
            node->protocol->GetNextSilentWindow(0, kGuardMs, true);
        ASSERT_TRUE(window.has_value()) << node->name;
        EXPECT_TRUE(window->network_wide) << node->name;
        windows.push_back(*window);
    }
    for (const auto& window : windows) {
        EXPECT_EQ(window.first_slot, windows[0].first_slot);
        EXPECT_EQ(window.slot_count, windows[0].slot_count);
        EXPECT_NEAR(static_cast<double>(window.start_ms),
                    static_cast<double>(windows[0].start_ms),
                    static_cast<double>(kGuardMs));
    }

    // Keep data moving so that silence is not for lack of traffic
    ASSERT_TRUE(nodes[2]->protocol->SendData(nodes[0]->address, {1, 2, 3}));
    ASSERT_TRUE(nodes[0]->protocol->SendData(nodes[2]->address, {4, 5, 6}));

    // Go to the start of the window and watch the air until it ends
    const SilentWindow& window = windows[0];
    AdvanceTime(window.time_until_start_ms, 0, 10);
    std::vector<size_t> sent_before;
    for (auto* node : nodes) {
        sent_before.push_back(FramesSentBy(*node));
    }
    AdvanceTime(window.duration_ms, 0, 10);
    for (size_t i = 0; i < nodes.size(); ++i) {
        EXPECT_EQ(FramesSentBy(*nodes[i]), sent_before[i])
            << nodes[i]->name << " transmitted inside the sleep band";
    }

    // Traffic did flow outside it
    AdvanceTime(3 * GetSuperframeDuration(*nodes[0]), 0, 100);
    EXPECT_FALSE(GetReceivedMessages(*nodes[0]).empty());
    EXPECT_FALSE(GetReceivedMessages(*nodes[2]).empty());
}

/**
 * @brief A transmission of the stated airtime that starts anywhere between
 * the start of the window and its start slack ends before the node's next
 * active slot, and the node itself sends nothing meanwhile.
 */
TEST_F(SilentWindowTests, TransmissionStartedInTheWindowEndsBeforeNextSlot) {
    auto nodes = StartLineOfThree();
    ASSERT_EQ(nodes.size(), 3u);
    const uint32_t slot_ms = GetSlotDuration(*nodes[0]);

    for (auto* node : nodes) {
        for (uint32_t airtime_ms :
             {uint32_t{1}, slot_ms / 3, slot_ms, 3 * slot_ms - 2 * kGuardMs}) {
            const Schedule schedule = ReadSchedule(*node);
            const auto window =
                node->protocol->GetNextSilentWindow(airtime_ms, kGuardMs);
            ASSERT_TRUE(window.has_value())
                << node->name << " airtime " << airtime_ms;

            for (uint32_t offset : {uint32_t{0}, window->start_slack_ms / 2,
                                    window->start_slack_ms}) {
                const uint32_t tx_start = window->start_ms + offset;
                const uint32_t tx_end = tx_start + airtime_ms;
                // The node has no active slot before the transmission ends
                EXPECT_GE(schedule.TimeToNextActiveSlot(tx_start),
                          airtime_ms + kGuardMs)
                    << node->name << " airtime " << airtime_ms << " offset "
                    << offset;
                EXPECT_TRUE(schedule.IsSilentBetween(tx_start, tx_end))
                    << node->name << " airtime " << airtime_ms << " offset "
                    << offset;
            }
            // One millisecond past the slack it would run into the guard
            EXPECT_LT(schedule.TimeToNextActiveSlot(window->start_ms +
                                                    window->start_slack_ms + 1),
                      airtime_ms + kGuardMs)
                << node->name;

            // Live: from the start of the window to the end of the latest
            // transmission the node puts nothing on the air
            AdvanceTime(window->time_until_start_ms, 0, 10);
            ASSERT_TRUE(node->protocol->IsSilentWindowValid(*window))
                << node->name << " airtime " << airtime_ms;
            const size_t sent_before = FramesSentBy(*node);
            AdvanceTime(window->duration_ms, 0, 10);
            EXPECT_EQ(FramesSentBy(*node), sent_before)
                << node->name << " transmitted inside its silent window";
            // The window has ended
            AdvanceTime(1, 0, 1);
            EXPECT_FALSE(node->protocol->IsSilentWindowValid(*window));
        }
    }
}

/**
 * @brief Quiet superframes keep the generation and a reported window. A
 * fourth node that joins rebuilds the slot tables: the generation grows, the
 * old window is no longer valid, and the new window matches the new table.
 */
TEST_F(SilentWindowTests, RebuildChangesGenerationAndInvalidatesTheWindow) {
    auto nodes = StartLineOfThree();
    ASSERT_EQ(nodes.size(), 3u);
    const uint32_t superframe_ms = GetSuperframeDuration(*nodes[0]);

    // Steady state: the tables are rebuilt without a change to SLEEP slots
    std::vector<uint32_t> generations;
    for (auto* node : nodes) {
        generations.push_back(node->protocol->GetSilentWindowGeneration());
    }
    AdvanceTime(5 * superframe_ms, 0, 100);
    for (size_t i = 0; i < nodes.size(); ++i) {
        EXPECT_EQ(nodes[i]->protocol->GetSilentWindowGeneration(),
                  generations[i])
            << nodes[i]->name;
    }

    PrintSchedules(nodes);
    // Keep the sleep band window of each node
    std::vector<SilentWindow> before;
    for (auto* node : nodes) {
        const auto window =
            node->protocol->GetNextSilentWindow(0, kGuardMs, true);
        ASSERT_TRUE(window.has_value()) << node->name;
        ASSERT_TRUE(node->protocol->IsSilentWindowValid(*window));
        before.push_back(*window);
    }

    // A fourth node behind the leaf: one more control slot, two more data
    // slots and one more hop
    auto& newcomer = CreateJoiningNode("Node4", 0x1003);
    SetLinkStatus(*nodes[2], newcomer, true);
    ASSERT_TRUE(StartNode(newcomer));
    const bool joined =
        AdvanceTime(40 * superframe_ms, 40 * superframe_ms, 100, 0, [&]() {
            return newcomer.protocol->GetState() ==
                   ProtocolState::NORMAL_OPERATION;
        });
    ASSERT_TRUE(joined);
    AdvanceTime(6 * GetSuperframeDuration(*nodes[0]), 0, 100);

    for (size_t i = 0; i < nodes.size(); ++i) {
        EXPECT_GT(nodes[i]->protocol->GetSilentWindowGeneration(),
                  generations[i])
            << nodes[i]->name;
        EXPECT_FALSE(nodes[i]->protocol->IsSilentWindowValid(before[i]))
            << nodes[i]->name;

        ExpectWindowMatchesSchedule(*nodes[i], 0);
        ExpectWindowMatchesSchedule(*nodes[i], 0, /*network_wide_only=*/true);
        const auto after =
            nodes[i]->protocol->GetNextSilentWindow(0, kGuardMs, true);
        ASSERT_TRUE(after.has_value()) << nodes[i]->name;
        EXPECT_NE(after->generation, before[i].generation);
        // A window in the right place read from the old table is refused
        SilentWindow stale = *after;
        stale.generation = before[i].generation;
        EXPECT_TRUE(nodes[i]->protocol->IsSilentWindowValid(*after));
        EXPECT_FALSE(nodes[i]->protocol->IsSilentWindowValid(stale))
            << nodes[i]->name;
    }
    ExpectWindowMatchesSchedule(newcomer, 0);
    PrintSchedules(nodes);
}

}  // namespace test
}  // namespace loramesher
