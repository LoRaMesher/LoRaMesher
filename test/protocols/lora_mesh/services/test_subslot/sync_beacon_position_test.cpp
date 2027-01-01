/**
 * @file sync_beacon_position_test.cpp
 * @brief The position in which a node forwards the sync beacon
 *
 * Goes through every pair of control slot indices for each node limit that
 * changes the group sequence and counts the superframes in which the two
 * take the same group, over two full turns of the superframe counter.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <set>

#include "protocols/lora_mesh/services/sync_beacon_position.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

namespace {

struct GroupCase {
    uint8_t max_nodes;  ///< Node limit of the network
    uint8_t groups;
    uint16_t indices;  ///< Control slot indices the sequence tells apart
    uint8_t longest_run;
};

/// The largest node limit of each sequence, and the smallest of the next
const GroupCase kCases[] = {{1, 3, 27, 2},  {27, 3, 27, 2},  {28, 3, 81, 3},
                            {81, 3, 81, 3}, {82, 4, 256, 3}, {255, 4, 256, 3}};

/// Longest run of superframes in which the two indices share a group, the
/// counter wrapping around, and the superframes of one turn in which they do
struct Shared {
    uint16_t longest_run = 0;
    uint16_t superframes = 0;
};

Shared SharedGroups(uint8_t max_nodes, uint8_t a, uint8_t b) {
    Shared shared;
    uint16_t run = 0;
    const uint16_t modulus = SuperframeCounterModulus(max_nodes);
    for (uint16_t step = 0; step < 2 * modulus; step++) {
        const uint8_t counter = static_cast<uint8_t>(step % modulus);
        if (SyncPositionGroup(max_nodes, a, counter) ==
            SyncPositionGroup(max_nodes, b, counter)) {
            run++;
            shared.longest_run = std::max(shared.longest_run, run);
            if (step < modulus) {
                shared.superframes++;
            }
        } else {
            run = 0;
        }
    }
    return shared;
}

}  // namespace

TEST(SyncBeaconPositionTest, GroupsAndSlotsFollowTheNodeLimit) {
    EXPECT_EQ(SyncPositionGroups(1), 3);
    EXPECT_EQ(SyncPositionGroups(16), 3);
    EXPECT_EQ(SyncPositionGroups(50), 3);
    EXPECT_EQ(SyncPositionGroups(81), 3);
    EXPECT_EQ(SyncPositionGroups(82), 4);
    EXPECT_EQ(SyncPositionGroups(255), 4);

    EXPECT_EQ(MaxSharedGroupRun(16), 2);
    EXPECT_EQ(MaxSharedGroupRun(27), 2);
    EXPECT_EQ(MaxSharedGroupRun(28), 3);
    EXPECT_EQ(MaxSharedGroupRun(255), 3);

    // A multiple of the period of the sequence in use
    EXPECT_EQ(SuperframeCounterModulus(27) % 26, 0);
    EXPECT_EQ(SuperframeCounterModulus(28) % 80, 0);
    EXPECT_EQ(SuperframeCounterModulus(82) % 15, 0);

    EXPECT_EQ(SyncSlotsPerLayer(3, 1), 3);
    EXPECT_EQ(SyncSlotsPerLayer(4, 1), 4);
    EXPECT_EQ(SyncSlotsPerLayer(3, 2), 2);
    EXPECT_EQ(SyncSlotsPerLayer(4, 2), 2);
    EXPECT_EQ(SyncSlotsPerLayer(3, 3), 1);
    EXPECT_EQ(SyncSlotsPerLayer(4, 3), 2);
    EXPECT_EQ(SyncSlotsPerLayer(3, 5), 1);
    EXPECT_EQ(SyncSlotsPerLayer(4, 5), 1);
    EXPECT_EQ(SyncSlotsPerLayer(3, 0), 3);
}

// The bound of the design: two different control slot indices never share a
// group in more than MaxSharedGroupRun() consecutive superframes, and that
// run stays below the 5 missed beacons that send a member to fault recovery.
TEST(SyncBeaconPositionTest, TwoIndicesNeverShareAGroupForLong) {
    for (const GroupCase& c : kCases) {
        uint16_t longest = 0;
        uint16_t most_shared = 0;
        uint32_t pairs = 0;
        for (uint16_t a = 0; a < c.indices; a++) {
            for (uint16_t b = static_cast<uint16_t>(a + 1); b < c.indices;
                 b++) {
                const Shared shared =
                    SharedGroups(c.max_nodes, static_cast<uint8_t>(a),
                                 static_cast<uint8_t>(b));
                longest = std::max(longest, shared.longest_run);
                most_shared = std::max(most_shared, shared.superframes);
                pairs++;
            }
        }
        const uint16_t modulus = SuperframeCounterModulus(c.max_nodes);
        printf(
            "[POSITION] max_nodes=%u groups=%u indices=%u pairs=%u "
            "longest_shared_run=%u most_shared_superframes=%u of %u\n",
            c.max_nodes, c.groups, c.indices, static_cast<unsigned>(pairs),
            longest, most_shared, modulus);
        EXPECT_EQ(SyncPositionGroups(c.max_nodes), c.groups);
        EXPECT_EQ(MaxSharedGroupRun(c.max_nodes), c.longest_run);
        EXPECT_EQ(longest, c.longest_run) << "max_nodes " << +c.max_nodes;
        EXPECT_LT(longest, 5) << "max_nodes " << +c.max_nodes;
        // Less than half of the superframes of a turn
        EXPECT_LT(most_shared, modulus / 2) << "max_nodes " << +c.max_nodes;
    }
}

TEST(SyncBeaconPositionTest, GroupIsBelowTheNumberOfGroups) {
    for (const GroupCase& c : kCases) {
        std::set<uint8_t> seen;
        for (uint16_t index = 0; index < 256; index++) {
            for (uint16_t counter = 0;
                 counter < SuperframeCounterModulus(c.max_nodes); counter++) {
                const uint8_t group =
                    SyncPositionGroup(c.max_nodes, static_cast<uint8_t>(index),
                                      static_cast<uint8_t>(counter));
                ASSERT_LT(group, c.groups);
                seen.insert(group);
            }
        }
        EXPECT_EQ(seen.size(), c.groups);
    }
}

// Two nodes in different groups never get the same position, whatever the
// number of subslots, and every position is inside the layer.
TEST(SyncBeaconPositionTest, DifferentGroupsMeanDifferentPositions) {
    for (const GroupCase& c : kCases) {
        for (uint8_t subslots = 1; subslots <= 5; subslots++) {
            const uint8_t slots = SyncSlotsPerLayer(c.groups, subslots);
            for (uint16_t counter = 0;
                 counter < SuperframeCounterModulus(c.max_nodes); counter++) {
                for (uint8_t a = 0; a < 16; a++) {
                    const SyncBeaconPosition pa = PickSyncBeaconPosition(
                        c.max_nodes, slots, subslots, a,
                        static_cast<uint16_t>(0x1000 + a),
                        static_cast<uint8_t>(counter));
                    ASSERT_LT(pa.slot, slots);
                    ASSERT_LT(pa.subslot, subslots);
                    for (uint8_t b = static_cast<uint8_t>(a + 1); b < 16; b++) {
                        if (SyncPositionGroup(c.max_nodes, a,
                                              static_cast<uint8_t>(counter)) ==
                            SyncPositionGroup(c.max_nodes, b,
                                              static_cast<uint8_t>(counter))) {
                            continue;
                        }
                        const SyncBeaconPosition pb = PickSyncBeaconPosition(
                            c.max_nodes, slots, subslots, b,
                            static_cast<uint16_t>(0x1000 + b),
                            static_cast<uint8_t>(counter));
                        ASSERT_FALSE(pa.slot == pb.slot &&
                                     pa.subslot == pb.subslot)
                            << "max_nodes " << +c.max_nodes << " subslots "
                            << +subslots << " counter " << counter
                            << " indices " << +a << " " << +b;
                    }
                }
            }
        }
    }
}

// A node without a control slot index still gets a position of the layer
TEST(SyncBeaconPositionTest, NodeWithoutAnIndexUsesItsAddress) {
    const SyncBeaconPosition position =
        PickSyncBeaconPosition(16, 3, 1, kNoControlSlotIndex, 0x1003, 7);
    EXPECT_LT(position.slot, 3);
    EXPECT_EQ(position.subslot, 0);
    const SyncBeaconPosition same =
        PickSyncBeaconPosition(16, 3, 1, 0x03, 0x1003, 7);
    EXPECT_EQ(position.slot, same.slot);
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
