/**
 * @file message_cache_test.cpp
 * @brief Unit tests for the per-node sequence counter and de-duplication cache
 */

#include <gtest/gtest.h>

#include "protocols/lora_mesh/services/message_cache.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

namespace {
constexpr AddressType kSender = 0x1001;
constexpr AddressType kOther = 0x2002;
/// Time of the calls in tests that do not move the clock
constexpr uint32_t kNow = 5000;
constexpr uint32_t kMaxAgeMs = 60000;
}  // namespace

TEST(MessageCacheTest, RecordIfNewRejectsDuplicates) {
    MessageCache cache;
    EXPECT_TRUE(cache.RecordIfNew(kSender, 7, kNow));
    EXPECT_FALSE(cache.RecordIfNew(kSender, 7, kNow));
    EXPECT_TRUE(cache.RecordIfNew(kOther, 7, kNow));
    EXPECT_TRUE(cache.Contains(kSender, 7, kNow));
}

TEST(MessageCacheTest, OldestEntryIsEvictedWhenFull) {
    MessageCache cache;
    for (size_t i = 0; i <= MessageCache::kCapacity; ++i) {
        cache.Record(kSender, static_cast<uint8_t>(i), kNow);
    }
    EXPECT_FALSE(cache.Contains(kSender, 0, kNow));
    EXPECT_TRUE(cache.Contains(kSender, MessageCache::kCapacity, kNow));
}

/**
 * @brief A node that resets keeps numbering its packets where it left off,
 *        so neighbours that still cache its recent packets accept new ones.
 */
TEST(MessageCacheTest, ResetDoesNotReuseRecentSequences) {
    MessageCache sender;
    MessageCache neighbour;
    for (int i = 0; i < 3; ++i) {
        neighbour.Record(kSender, sender.NextSeq(), kNow);
    }

    sender.Reset();

    for (int i = 0; i < 3; ++i) {
        EXPECT_TRUE(neighbour.RecordIfNew(kSender, sender.NextSeq(), kNow));
    }
}

/**
 * @brief RestoreLastSeq() sets where the count continues, wrapping at 255
 */
TEST(MessageCacheTest, RestoreLastSeqContinuesTheCount) {
    MessageCache cache;
    cache.RestoreLastSeq(254);
    EXPECT_EQ(cache.NextSeq(), 255);
    EXPECT_EQ(cache.NextSeq(), 0);
}

TEST(MessageCacheTest, ResetClearsReceivedEntries) {
    MessageCache cache;
    cache.Record(kOther, 9, kNow);
    cache.Reset();
    EXPECT_FALSE(cache.Contains(kOther, 9, kNow));
}

TEST(MessageCacheTest, RestoredEntriesKeepTheirEvictionOrder) {
    MessageCache cache;
    for (size_t i = 0; i <= MessageCache::kCapacity; ++i) {
        cache.Record(kSender, static_cast<uint8_t>(i), kNow);
    }
    const auto seen = cache.GetSeenMessages(kNow);
    ASSERT_EQ(seen.size(), MessageCache::kCapacity);
    EXPECT_EQ(seen.front(), (storage::SeenMessage{kSender, 1, kNow}));
    EXPECT_EQ(
        seen.back(),
        (storage::SeenMessage{
            kSender, static_cast<uint8_t>(MessageCache::kCapacity), kNow}));

    MessageCache restored;
    ASSERT_TRUE(restored.RestoreSeenMessages(seen));
    EXPECT_EQ(restored.GetSeenMessages(kNow), seen);
    EXPECT_FALSE(restored.Contains(kSender, 0, kNow));
    EXPECT_TRUE(restored.Contains(kSender, 1, kNow));

    // The next record evicts the oldest restored entry
    restored.Record(kOther, 1, kNow);
    EXPECT_FALSE(restored.Contains(kSender, 1, kNow));
    EXPECT_TRUE(restored.Contains(kSender, 2, kNow));
}

TEST(MessageCacheTest, PartialCacheRoundTrips) {
    MessageCache cache;
    cache.Record(kSender, 4, kNow);
    cache.Record(kOther, 9, kNow);

    MessageCache restored;
    restored.Record(kOther, 77, kNow);
    ASSERT_TRUE(restored.RestoreSeenMessages(cache.GetSeenMessages(kNow)));
    EXPECT_EQ(restored.GetSeenMessages(kNow), cache.GetSeenMessages(kNow));
    EXPECT_FALSE(restored.Contains(kOther, 77, kNow));
}

TEST(MessageCacheTest, TooManyEntriesAreNotRestored) {
    MessageCache cache;
    cache.Record(kSender, 4, kNow);
    std::vector<storage::SeenMessage> too_many(MessageCache::kCapacity + 1,
                                               {kOther, 1});
    EXPECT_FALSE(cache.RestoreSeenMessages(too_many));
    EXPECT_TRUE(cache.Contains(kSender, 4, kNow));
}

TEST(MessageCacheTest, EntryWithoutAnAgeLimitNeverExpires) {
    MessageCache cache;
    EXPECT_EQ(cache.GetMaxAgeMs(), 0u);
    cache.Record(kSender, 7, 1000);
    EXPECT_TRUE(cache.Contains(kSender, 7, 1000 + 0x7FFFFFFFu));
    EXPECT_FALSE(cache.RecordIfNew(kSender, 7, 1000 + 0xF0000000u));
}

TEST(MessageCacheTest, EntryCountsUpToItsAgeLimitAndNotBeyond) {
    MessageCache cache;
    cache.SetMaxAgeMs(kMaxAgeMs);
    cache.Record(kSender, 7, 1000);

    EXPECT_TRUE(cache.Contains(kSender, 7, 1000));
    EXPECT_TRUE(cache.Contains(kSender, 7, 1000 + kMaxAgeMs - 1));
    // Exactly at the limit a copy can still be in flight
    EXPECT_TRUE(cache.Contains(kSender, 7, 1000 + kMaxAgeMs));
    EXPECT_FALSE(cache.Contains(kSender, 7, 1000 + kMaxAgeMs + 1));
}

TEST(MessageCacheTest, RecordIfNewAtTheAgeLimitIsADuplicate) {
    MessageCache cache;
    cache.SetMaxAgeMs(kMaxAgeMs);
    ASSERT_TRUE(cache.RecordIfNew(kSender, 7, 1000));
    EXPECT_FALSE(cache.RecordIfNew(kSender, 7, 1000 + kMaxAgeMs));
    // One millisecond later the sequence belongs to a new packet, which is
    // then a duplicate for its own lifetime
    EXPECT_TRUE(cache.RecordIfNew(kSender, 7, 1000 + kMaxAgeMs + 1));
    EXPECT_FALSE(cache.RecordIfNew(kSender, 7, 1000 + 2 * kMaxAgeMs + 1));
    EXPECT_TRUE(cache.RecordIfNew(kSender, 7, 1000 + 2 * kMaxAgeMs + 2));
}

TEST(MessageCacheTest, AgeIsMeasuredAcrossTheTickWrap) {
    MessageCache cache;
    cache.SetMaxAgeMs(kMaxAgeMs);
    const uint32_t recorded = 0xFFFFFFFFu - 100;
    cache.Record(kSender, 7, recorded);

    // 101 ms later the tick count reads 0
    EXPECT_TRUE(cache.Contains(kSender, 7, 0));
    EXPECT_TRUE(cache.Contains(kSender, 7, recorded + kMaxAgeMs));
    EXPECT_LT(recorded + kMaxAgeMs, recorded);
    EXPECT_FALSE(cache.Contains(kSender, 7, recorded + kMaxAgeMs + 1));
    EXPECT_TRUE(cache.RecordIfNew(kSender, 7, recorded + kMaxAgeMs + 1));
}

TEST(MessageCacheTest, EntryRecordedAfterTheWrapIsNotOlderThanOneBefore) {
    MessageCache cache;
    cache.SetMaxAgeMs(kMaxAgeMs);
    cache.Record(kSender, 7, 0xFFFFFF00u);
    cache.Record(kSender, 8, 0x00000100u);

    const uint32_t now = 0xFFFFFF00u + kMaxAgeMs + 1;
    EXPECT_FALSE(cache.Contains(kSender, 7, now));
    EXPECT_TRUE(cache.Contains(kSender, 8, now));
}

TEST(MessageCacheTest, ExpiredEntryDoesNotReturnWhenTheTickCountComesRound) {
    MessageCache cache;
    cache.SetMaxAgeMs(kMaxAgeMs);
    cache.Record(kSender, 7, 1000);

    // The next record finds the entry expired and removes it
    cache.Record(kOther, 1, 1000 + kMaxAgeMs + 1);

    // 2^32 ms after it was recorded, the tick count reads the same again
    EXPECT_FALSE(cache.Contains(kSender, 7, 1000));
    EXPECT_FALSE(cache.Contains(kSender, 7, 1000 + kMaxAgeMs));
}

TEST(MessageCacheTest, AgeLimitAppliesToEntriesAlreadyRecorded) {
    MessageCache cache;
    cache.Record(kSender, 7, 1000);
    ASSERT_TRUE(cache.Contains(kSender, 7, 1000 + 10 * kMaxAgeMs));

    cache.SetMaxAgeMs(kMaxAgeMs);
    EXPECT_FALSE(cache.Contains(kSender, 7, 1000 + 10 * kMaxAgeMs));

    // A longer limit brings back an entry that is still in the cache
    cache.SetMaxAgeMs(20 * kMaxAgeMs);
    EXPECT_TRUE(cache.Contains(kSender, 7, 1000 + 10 * kMaxAgeMs));
}

TEST(MessageCacheTest, ExpiredEntriesAreNotSaved) {
    MessageCache cache;
    cache.SetMaxAgeMs(kMaxAgeMs);
    cache.Record(kSender, 7, 1000);
    cache.Record(kOther, 9, 1000 + kMaxAgeMs);

    const auto seen = cache.GetSeenMessages(1000 + kMaxAgeMs + 1);
    ASSERT_EQ(seen.size(), 1u);
    EXPECT_EQ(seen[0], (storage::SeenMessage{kOther, 9, 1000 + kMaxAgeMs}));
}

TEST(MessageCacheTest, RestoredEntriesKeepTheirAge) {
    MessageCache cache;
    cache.SetMaxAgeMs(kMaxAgeMs);
    cache.Record(kSender, 7, 1000);
    cache.Record(kOther, 9, 31000);

    // The node slept: its tick count went on
    MessageCache restored;
    restored.SetMaxAgeMs(kMaxAgeMs);
    ASSERT_TRUE(restored.RestoreSeenMessages(cache.GetSeenMessages(31000)));

    EXPECT_TRUE(restored.Contains(kSender, 7, 1000 + kMaxAgeMs));
    EXPECT_FALSE(restored.Contains(kSender, 7, 1000 + kMaxAgeMs + 1));
    EXPECT_TRUE(restored.Contains(kOther, 9, 31000 + kMaxAgeMs));
    EXPECT_FALSE(restored.Contains(kOther, 9, 31000 + kMaxAgeMs + 1));
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
