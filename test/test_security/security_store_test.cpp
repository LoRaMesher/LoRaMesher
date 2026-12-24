/**
 * @file security_store_test.cpp
 * @brief Flash record of the authenticated mode and count of failed checks
 */

#include <gtest/gtest.h>

#include "security/build_options.hpp"
#include "security/fail_counter.hpp"
#include "security/memory_security_store.hpp"
#include "security/security_store.hpp"

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE

namespace loramesher {
namespace security {
namespace {

SecurityRecord SampleRecord() {
    SecurityRecord record;
    record.key_check = 0x11223344;
    record.reserved_term = 0x000ABCDE;
    record.boot_number = 0x01020304;
    record.fail_stored = 2048;
    return record;
}

// Section 5.3: one record of 20 bytes
TEST(SecurityRecordTest, RoundTripsThroughTwentyBytes) {
    EXPECT_EQ(kSecurityRecordSize, 20u);
    const auto bytes = EncodeSecurityRecord(SampleRecord());
    const auto decoded = DecodeSecurityRecord(bytes);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(*decoded, SampleRecord());
}

TEST(SecurityRecordTest, EveryBitFlipIsDetected) {
    const auto bytes = EncodeSecurityRecord(SampleRecord());
    for (size_t bit = 0; bit < bytes.size() * 8; ++bit) {
        auto damaged = bytes;
        damaged[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
        EXPECT_FALSE(DecodeSecurityRecord(damaged).has_value())
            << "bit " << bit;
    }
}

TEST(SecurityRecordTest, WrongSizeIsRefused) {
    const auto bytes = EncodeSecurityRecord(SampleRecord());
    EXPECT_FALSE(DecodeSecurityRecord(
                     std::span<const uint8_t>(bytes.data(), bytes.size() - 1))
                     .has_value());
    EXPECT_FALSE(DecodeSecurityRecord({}).has_value());
}

TEST(MemorySecurityStoreTest, EmptyStoreLoadsAnEmptyRecord) {
    MemorySecurityStore store;
    SecurityRecord record = SampleRecord();
    ASSERT_TRUE(store.Load(record));
    EXPECT_EQ(record, SecurityRecord{});
    EXPECT_FALSE(store.has_record());
}

TEST(MemorySecurityStoreTest, KeepsTheLastRecordAndCanFail) {
    MemorySecurityStore store;
    ASSERT_TRUE(store.Store(SampleRecord()));
    SecurityRecord changed = SampleRecord();
    changed.reserved_term = 99;
    store.FailNextWrites(1);
    EXPECT_FALSE(store.Store(changed));

    SecurityRecord loaded;
    ASSERT_TRUE(store.Load(loaded));
    EXPECT_EQ(loaded, SampleRecord());
    EXPECT_EQ(store.store_count(), 1u);
}

// Rules F1 and F2
TEST(FailCounterTest, FlushesEvery1024) {
    EXPECT_EQ(kFailFlushStep, 1024u);
    FailCounter counter;
    for (uint32_t i = 1; i <= 3000; ++i) {
        const FailCounter::Step step = counter.Add();
        EXPECT_EQ(step.flush, i % 1024 == 0) << i;
        EXPECT_EQ(counter.count(), i);
    }
}

// Rule F3. Section 13 test 19.
TEST(FailCounterTest, RaisesEachEventAtItsThreshold) {
    FailCounter counter;
    counter.Reset(kFailNotice - 1);
    EXPECT_EQ(counter.Add().event, SecurityEvent::kAuthFailuresNotice);
    EXPECT_FALSE(counter.Add().event.has_value());

    counter.Reset(kFailWarning - 1);
    EXPECT_EQ(counter.Add().event, SecurityEvent::kAuthFailuresWarning);
    EXPECT_FALSE(counter.Add().event.has_value());

    counter.Reset(kFailKeyChange - 1);
    EXPECT_EQ(counter.Add().event, SecurityEvent::kKeyChangeRecommended);
    EXPECT_FALSE(counter.Add().event.has_value());

    EXPECT_EQ(kFailNotice, 1u << 10);
    EXPECT_EQ(kFailWarning, 1u << 16);
    EXPECT_EQ(kFailKeyChange, 1u << 20);
}

// Rule F3: the count saturates. Lean: safe_failcount_never_over.
TEST(FailCounterTest, SaturatesAtTheTop) {
    FailCounter counter;
    counter.Reset(UINT32_MAX - 1);
    counter.Add();
    EXPECT_EQ(counter.count(), UINT32_MAX);
    const FailCounter::Step step = counter.Add();
    EXPECT_EQ(counter.count(), UINT32_MAX);
    EXPECT_FALSE(step.flush);
    EXPECT_FALSE(step.event.has_value());
}

}  // namespace
}  // namespace security
}  // namespace loramesher

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE
