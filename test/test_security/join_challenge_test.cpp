/**
 * @file join_challenge_test.cpp
 * @brief Join challenge of a node and challenges a sponsor remembers
 */

#include <gtest/gtest.h>

#include <set>

#include "security/build_options.hpp"
#include "security/join_challenge.hpp"
#include "security/memory_security_store.hpp"

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE

namespace loramesher {
namespace security {
namespace {

// Rule J1
TEST(JoinChallengeTest, BootNumberIsWrittenBeforeTheFirstChallenge) {
    MemorySecurityStore store;
    SecurityRecord record;
    record.boot_number = 2;
    JoinChallenge challenge;

    const auto first = challenge.Next(record, store);
    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(store.store_count(), 1u);
    EXPECT_EQ(record.boot_number, 3u);
    // Boot number in the low 3 bytes, sequence in the fourth: on the wire
    // this is 03 00 00 followed by the sequence
    EXPECT_EQ(*first, 0x00000003u);
    const auto bytes = EncodeChallenge(*first);
    EXPECT_EQ(bytes[0], 0x03);
    EXPECT_EQ(bytes[3], 0x00);
    EXPECT_EQ(DecodeChallenge(bytes.data()), *first);

    const auto second = challenge.Next(record, store);
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(*second, 0x01000003u);
    // No further write for the next requests
    EXPECT_EQ(store.store_count(), 1u);
}

// Rule J1: at 255 the node writes a new boot number
TEST(JoinChallengeTest, SequenceEndTakesANewBootNumber) {
    MemorySecurityStore store;
    SecurityRecord record;
    JoinChallenge challenge;
    std::set<uint32_t> seen;
    for (int i = 0; i < 255; ++i) {
        const auto value = challenge.Next(record, store);
        ASSERT_TRUE(value.has_value());
        EXPECT_TRUE(seen.insert(*value).second);
    }
    EXPECT_EQ(store.store_count(), 1u);
    EXPECT_EQ(record.boot_number, 1u);

    const auto value = challenge.Next(record, store);
    ASSERT_TRUE(value.has_value());
    EXPECT_EQ(store.store_count(), 2u);
    EXPECT_EQ(record.boot_number, 2u);
    EXPECT_EQ(*value, 0x00000002u);
    EXPECT_TRUE(seen.insert(*value).second);
}

// Rule J1 at the end of the boot numbers. The field has 24 bits. The last
// number is used with all its sequence numbers, and then no challenge is
// made: a number that starts again at 0 would repeat an old challenge.
TEST(JoinChallengeTest, LastBootNumberIsNeverFollowedByTheFirst) {
    MemorySecurityStore store;
    SecurityRecord record;
    record.boot_number = JoinChallenge::kLastBootNumber - 1;
    JoinChallenge challenge;
    std::set<uint32_t> seen;
    for (int i = 0; i < 255; ++i) {
        const auto value = challenge.Next(record, store);
        ASSERT_TRUE(value.has_value());
        EXPECT_EQ(*value & 0x00FFFFFFu, JoinChallenge::kLastBootNumber);
        EXPECT_TRUE(seen.insert(*value).second);
    }
    EXPECT_FALSE(challenge.Exhausted());
    EXPECT_FALSE(challenge.Next(record, store).has_value());
    EXPECT_TRUE(challenge.Exhausted());
    EXPECT_EQ(record.boot_number, JoinChallenge::kLastBootNumber);
    EXPECT_EQ(store.store_count(), 1u);

    // After a restart the node has no challenge either
    JoinChallenge restarted;
    EXPECT_FALSE(restarted.Next(record, store).has_value());
    EXPECT_TRUE(restarted.Exhausted());
    EXPECT_EQ(store.store_count(), 1u);
}

// A write that fails gives no challenge, so no request leaves the node
TEST(JoinChallengeTest, FailedWriteGivesNoChallenge) {
    MemorySecurityStore store;
    SecurityRecord record;
    JoinChallenge challenge;
    store.FailNextWrites(1);
    EXPECT_FALSE(challenge.Next(record, store).has_value());
    EXPECT_EQ(record.boot_number, 0u);
    const auto value = challenge.Next(record, store);
    ASSERT_TRUE(value.has_value());
    EXPECT_EQ(*value, 0x00000001u);
}

// Section 13 test 13. Lean: safe_challenge_never_repeats,
// risk_challenge_counter_in_ram.
TEST(JoinChallengeTest, NeverRepeatsAcrossAThousandRestarts) {
    MemorySecurityStore store;
    std::set<uint32_t> seen;
    for (int restart = 0; restart < 1000; ++restart) {
        // A restart loses everything in RAM: the record is read again
        SecurityRecord record;
        ASSERT_TRUE(store.Load(record));
        JoinChallenge challenge;

        // Requests sent in this run: none, one or several
        const int requests = restart % 4;
        for (int i = 0; i < requests; ++i) {
            const auto value = challenge.Next(record, store);
            ASSERT_TRUE(value.has_value());
            EXPECT_TRUE(seen.insert(*value).second)
                << "challenge " << *value << " repeated at restart " << restart;
        }
        if (restart % 7 == 3) {
            // A restart between the flash write and the request: the
            // number is written, the challenge is drawn and never sent
            ASSERT_TRUE(challenge.Next(record, store).has_value());
        }
    }
    EXPECT_GT(seen.size(), 1000u);
}

// A resume draws a new boot number as well
TEST(JoinChallengeTest, RestartOfTheGeneratorWritesAgain) {
    MemorySecurityStore store;
    SecurityRecord record;
    JoinChallenge challenge;
    const auto first = challenge.Next(record, store);
    challenge.Restart();
    const auto second = challenge.Next(record, store);
    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(second.has_value());
    EXPECT_NE(*first, *second);
    EXPECT_EQ(store.store_count(), 2u);
}

// Rule J3
TEST(SponsorTableTest, RemembersUntilTheExpiry) {
    SponsorTable table;
    table.Remember(0x0A05, {0x11, 0, 0}, 100, 0);
    EXPECT_EQ(table.Find(0x0A05, 99)->challenge, 0x11u);
    EXPECT_EQ(table.Find(0x0A05, 100)->challenge, 0x11u);
    EXPECT_FALSE(table.Find(0x0A05, 101).has_value());
    EXPECT_FALSE(table.Find(0x0A06, 50).has_value());
}

// Rule J3: the oldest entry is replaced when the table is full of
// requests whose time is not over
TEST(SponsorTableTest, ReplacesTheOldestWhenFull) {
    SponsorTable table;
    for (uint16_t i = 1; i <= kSponsorChallenges; ++i) {
        table.Remember(i, {0x10u + i, 0, 0}, 100, 0);
    }
    table.Remember(0x99, {0x99, 0, 0}, 100, 0);
    EXPECT_FALSE(table.Find(1, 0).has_value());
    for (uint16_t i = 2; i <= kSponsorChallenges; ++i) {
        EXPECT_EQ(table.Find(i, 0)->challenge, 0x10u + i);
    }
    EXPECT_EQ(table.Find(0x99, 0)->challenge, 0x99u);
}

// A new request of the same joiner replaces its challenge
TEST(SponsorTableTest, NewRequestOfAJoinerReplacesItsChallenge) {
    SponsorTable table;
    table.Remember(1, {0x11, 0, 0}, 100, 0);
    table.Remember(2, {0x22, 0, 0}, 100, 0);
    table.Remember(1, {0x12, 0, 0}, 120, 0);
    EXPECT_EQ(table.Find(1, 110)->challenge, 0x12u);
    EXPECT_EQ(table.Find(2, 0)->challenge, 0x22u);
    table.Clear();
    EXPECT_FALSE(table.Find(1, 0).has_value());
    EXPECT_FALSE(table.Find(2, 0).has_value());
}

}  // namespace
}  // namespace security
}  // namespace loramesher

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE
