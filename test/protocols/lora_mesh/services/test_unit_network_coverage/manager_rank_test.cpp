/**
 * @file manager_rank_test.cpp
 * @brief The order of two managers of one network
 */

#include <gtest/gtest.h>

#include <vector>

#include "protocols/lora_mesh/services/manager_rank.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

namespace {

constexpr uint8_t kMaxNodes = 20;

ManagerRank Rank(AddressType address, uint8_t priority, uint8_t term,
                 uint8_t node_count) {
    return ManagerRank{address, priority, term, node_count};
}

}  // namespace

// Step 1: two halves that do not fit in one network stay as they are
TEST(ManagerRankTest, NobodyMovesWhenTheHalvesDoNotFitTogether) {
    const ManagerRank low = Rank(0x0A02, 10, 0, 12);
    const ManagerRank high = Rank(0x0A50, 80, 0, 9);
    EXPECT_FALSE(OutranksAsManager(low, high, kMaxNodes));
    EXPECT_FALSE(OutranksAsManager(high, low, kMaxNodes));
    // One node less and they fit: the priority decides
    const ManagerRank smaller = Rank(0x0A50, 80, 0, 8);
    EXPECT_TRUE(OutranksAsManager(low, smaller, kMaxNodes));
    EXPECT_FALSE(OutranksAsManager(smaller, low, kMaxNodes));
}

// Step 2: a manager alone yields to a manager with members, whatever the
// priorities and the addresses
TEST(ManagerRankTest, ManagerAloneYieldsToManagerWithMembers) {
    const ManagerRank alone = Rank(0x0A02, 0, 0, 1);
    const ManagerRank with_members = Rank(0x0A50, 200, 0, 3);
    EXPECT_TRUE(OutranksAsManager(with_members, alone, kMaxNodes));
    EXPECT_FALSE(OutranksAsManager(alone, with_members, kMaxNodes));
}

// Step 3: with a term on both sides the newer term stays
TEST(ManagerRankTest, NewerTermStaysWhenBothCarryOne) {
    const ManagerRank old_term = Rank(0x0A02, 0, 4, 3);
    const ManagerRank new_term = Rank(0x0A50, 200, 5, 3);
    EXPECT_TRUE(OutranksAsManager(new_term, old_term, kMaxNodes));
    EXPECT_FALSE(OutranksAsManager(old_term, new_term, kMaxNodes));
    // The term wraps at 256
    const ManagerRank before_wrap = Rank(0x0A02, 0, 250, 3);
    const ManagerRank after_wrap = Rank(0x0A50, 200, 3, 3);
    EXPECT_TRUE(OutranksAsManager(after_wrap, before_wrap, kMaxNodes));
    EXPECT_FALSE(OutranksAsManager(before_wrap, after_wrap, kMaxNodes));
    // A side without a term leaves the choice to the priority
    const ManagerRank no_term = Rank(0x0A50, 200, 0, 3);
    EXPECT_FALSE(OutranksAsManager(no_term, old_term, kMaxNodes));
    EXPECT_TRUE(OutranksAsManager(old_term, no_term, kMaxNodes));
}

// Step 4: the lower priority value stays, then the lower address
TEST(ManagerRankTest, PriorityThenAddress) {
    const ManagerRank role_manager = Rank(0x0A50, 20, 0, 3);
    const ManagerRank role_auto = Rank(0x0A02, 65, 0, 3);
    EXPECT_TRUE(OutranksAsManager(role_manager, role_auto, kMaxNodes));
    EXPECT_FALSE(OutranksAsManager(role_auto, role_manager, kMaxNodes));

    const ManagerRank low = Rank(0x0A02, 65, 0, 3);
    const ManagerRank high = Rank(0x0B02, 65, 0, 3);
    EXPECT_TRUE(OutranksAsManager(low, high, kMaxNodes));
    EXPECT_FALSE(OutranksAsManager(high, low, kMaxNodes));
    EXPECT_FALSE(OutranksAsManager(low, low, kMaxNodes));
}

// Over a grid of ranks: the two sides never both move, and when they fit
// together exactly one of them moves
TEST(ManagerRankTest, NeverBothMoveAndOneMovesWhenTheyFit) {
    std::vector<ManagerRank> ranks;
    for (AddressType address : {0x0A02, 0x0A50}) {
        for (uint8_t priority : {0, 64, 65, 255}) {
            for (uint8_t term : {0, 1, 2, 200}) {
                for (uint8_t count : {1, 2, 10, 19}) {
                    ranks.push_back(Rank(address, priority, term, count));
                }
            }
        }
    }
    uint32_t pairs = 0;
    for (const ManagerRank& a : ranks) {
        for (const ManagerRank& b : ranks) {
            if (a.address == b.address) {
                EXPECT_FALSE(OutranksAsManager(a, b, kMaxNodes));
                continue;
            }
            const bool a_stays = OutranksAsManager(a, b, kMaxNodes);
            const bool b_stays = OutranksAsManager(b, a, kMaxNodes);
            EXPECT_FALSE(a_stays && b_stays);
            const bool fit = a.node_count + b.node_count <= kMaxNodes;
            EXPECT_EQ(a_stays || b_stays, fit);
            pairs++;
        }
    }
    EXPECT_EQ(pairs, 2u * 64u * 64u);
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
