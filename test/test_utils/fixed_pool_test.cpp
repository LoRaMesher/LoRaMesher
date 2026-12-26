/**
 * @file fixed_pool_test.cpp
 * @brief Tests of the fixed-capacity object pool
 */

#include <gtest/gtest.h>

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

#include "utils/alloc_counter.hpp"
#include "utils/fixed_pool.hpp"

namespace loramesher {
namespace utils {
namespace {

/// Counts its live instances and carries a value to check after reuse
struct Tracked {
    static std::atomic<int> live;

    explicit Tracked(uint32_t v) : value(v) { live++; }

    ~Tracked() { live--; }

    uint32_t value;
    uint32_t guard = 0xC0FFEE00;
};

std::atomic<int> Tracked::live{0};

class FixedPoolTest : public ::testing::Test {
   protected:
    void SetUp() override { Tracked::live = 0; }
};

TEST_F(FixedPoolTest, MakeConstructsAndTheOwnerDestroys) {
    FixedPool<Tracked> pool(4);
    {
        PoolPtr<Tracked> object = pool.Make(7u);
        ASSERT_TRUE(object);
        EXPECT_EQ(object->value, 7u);
        EXPECT_TRUE(pool.Owns(object.get()));
        EXPECT_EQ(Tracked::live, 1);
        EXPECT_EQ(pool.GetStats().in_use, 1u);
    }
    EXPECT_EQ(Tracked::live, 0);
    EXPECT_EQ(pool.GetStats().in_use, 0u);
    EXPECT_EQ(pool.GetStats().capacity, 4u);
}

TEST_F(FixedPoolTest, AFullPoolReturnsEmptyAndCounts) {
    FixedPool<Tracked> pool(3);
    std::vector<PoolPtr<Tracked>> owners;
    for (uint32_t i = 0; i < 3; i++) {
        owners.push_back(pool.Make(i));
        ASSERT_TRUE(owners.back());
    }
    EXPECT_FALSE(pool.Make(99u));
    EXPECT_FALSE(pool.Make(100u));

    const PoolStats stats = pool.GetStats();
    EXPECT_EQ(stats.exhausted_count, 2u);
    EXPECT_EQ(stats.in_use, 3u);
    EXPECT_EQ(stats.high_water_mark, 3u);
    EXPECT_EQ(Tracked::live, 3);
    // The objects made before are untouched
    for (uint32_t i = 0; i < 3; i++) {
        EXPECT_EQ(owners[i]->value, i);
    }
}

TEST_F(FixedPoolTest, AReleasedBlockIsUsedAgain) {
    FixedPool<Tracked> pool(2);
    PoolPtr<Tracked> first = pool.Make(1u);
    PoolPtr<Tracked> second = pool.Make(2u);
    EXPECT_FALSE(pool.Make(3u));

    first.reset();
    PoolPtr<Tracked> third = pool.Make(3u);
    ASSERT_TRUE(third);
    EXPECT_EQ(third->value, 3u);
    EXPECT_EQ(second->value, 2u);
    EXPECT_EQ(pool.GetStats().high_water_mark, 2u);
}

TEST_F(FixedPoolTest, ASecondReleaseIsCountedAndChangesNothing) {
    FixedPool<Tracked> pool(2);
    PoolPtr<Tracked> object = pool.Make(1u);
    Tracked* raw = object.get();
    object.reset();
    ASSERT_EQ(pool.GetStats().in_use, 0u);

    // A release through a stale pointer: the block is free already
    PoolDeleter<Tracked> deleter(&pool);
    deleter(raw);

    const PoolStats stats = pool.GetStats();
    EXPECT_EQ(stats.invalid_release_count, 1u);
    EXPECT_EQ(stats.in_use, 0u);
    EXPECT_EQ(Tracked::live, 0);

    // The pool still hands out each block once
    PoolPtr<Tracked> a = pool.Make(10u);
    PoolPtr<Tracked> b = pool.Make(11u);
    ASSERT_TRUE(a);
    ASSERT_TRUE(b);
    EXPECT_NE(a.get(), b.get());
    EXPECT_FALSE(pool.Make(12u));
}

TEST_F(FixedPoolTest, AReleaseOfAForeignPointerIsCounted) {
    FixedPool<Tracked> pool(2);
    FixedPool<Tracked> other(2);
    PoolPtr<Tracked> foreign = other.Make(5u);

    PoolDeleter<Tracked> deleter(&pool);
    deleter(foreign.get());

    EXPECT_EQ(pool.GetStats().invalid_release_count, 1u);
    EXPECT_EQ(other.GetStats().in_use, 1u);
    EXPECT_EQ(foreign->value, 5u);
    EXPECT_FALSE(pool.Owns(foreign.get()));
}

TEST_F(FixedPoolTest, AHeapObjectConvertsAndIsDeleted) {
    PoolPtr<Tracked> object = std::make_unique<Tracked>(9u);
    ASSERT_TRUE(object);
    EXPECT_EQ(object.get_deleter().GetPool(), nullptr);
    EXPECT_EQ(Tracked::live, 1);
    object.reset();
    EXPECT_EQ(Tracked::live, 0);
}

TEST_F(FixedPoolTest, DetachAndAttachKeepOneOwner) {
    FixedPool<Tracked> pool(2);
    DetachedPoolPtr<Tracked> detached = Detach(pool.Make(4u));
    EXPECT_EQ(detached.pool, &pool);
    EXPECT_EQ(pool.GetStats().in_use, 1u);
    {
        PoolPtr<Tracked> owner = Attach(detached);
        EXPECT_EQ(owner->value, 4u);
    }
    EXPECT_EQ(pool.GetStats().in_use, 0u);
    EXPECT_EQ(pool.GetStats().invalid_release_count, 0u);

    // A heap object crosses the same way
    DetachedPoolPtr<Tracked> heap =
        Detach(PoolPtr<Tracked>(std::make_unique<Tracked>(6u)));
    EXPECT_EQ(heap.pool, nullptr);
    PoolPtr<Tracked> owner = Attach(heap);
    EXPECT_EQ(owner->value, 6u);
}

TEST_F(FixedPoolTest, MakeAndReleaseAllocateNothing) {
    FixedPool<Tracked> pool(8);
    test::AllocationCounter allocations;
    for (uint32_t round = 0; round < 100; round++) {
        PoolPtr<Tracked> a = pool.Make(round);
        PoolPtr<Tracked> b = pool.Make(round + 1);
        ASSERT_TRUE(a);
        ASSERT_TRUE(b);
    }
    EXPECT_EQ(allocations.Count(), 0u);
}

TEST_F(FixedPoolTest, AnEmptyPoolRefusesEveryRequest) {
    FixedPool<Tracked> pool(0);
    EXPECT_FALSE(pool.Make(1u));
    EXPECT_EQ(pool.GetStats().exhausted_count, 1u);
    EXPECT_EQ(pool.GetStorageBytes(), 0u);
}

TEST_F(FixedPoolTest, TasksShareThePoolWithoutLosingABlock) {
    constexpr size_t kCapacity = 6;
    constexpr int kThreads = 4;
    constexpr uint32_t kRounds = 20000;
    FixedPool<Tracked> pool(kCapacity);
    std::atomic<uint32_t> damaged{0};

    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; t++) {
        threads.emplace_back([&pool, &damaged, t]() {
            for (uint32_t round = 0; round < kRounds; round++) {
                const uint32_t value = (static_cast<uint32_t>(t) << 24) | round;
                PoolPtr<Tracked> a = pool.Make(value);
                PoolPtr<Tracked> b = pool.Make(value + 1);
                if (a && (a->value != value || a->guard != 0xC0FFEE00)) {
                    damaged++;
                }
                if (b && (b->value != value + 1 || b->guard != 0xC0FFEE00)) {
                    damaged++;
                }
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }

    const PoolStats stats = pool.GetStats();
    EXPECT_EQ(damaged, 0u);
    EXPECT_EQ(stats.in_use, 0u);
    EXPECT_EQ(stats.invalid_release_count, 0u);
    EXPECT_LE(stats.high_water_mark, kCapacity);
    EXPECT_EQ(Tracked::live, 0);
}

/// An object that keeps bytes in the part of its block that follows it
struct Head {
    uint32_t used = 0;
    unsigned char* tail = nullptr;
};

TEST_F(FixedPoolTest, ALongerBlockLeavesItsEndToTheBuilder) {
    const size_t block_bytes = sizeof(Head) + 8;
    FixedPool<Head> pool(3, block_bytes);
    EXPECT_EQ(pool.GetBlockBytes(), block_bytes);
    EXPECT_GE(pool.GetStorageBytes(), 3 * block_bytes);

    auto build = [](void* block, size_t bytes) -> Head* {
        EXPECT_EQ(bytes, sizeof(Head) + 8);
        auto* object = new (block) Head;
        object->tail = static_cast<unsigned char*>(block) + sizeof(Head);
        object->used = 8;
        for (size_t i = 0; i < 8; i++) {
            object->tail[i] = static_cast<unsigned char>(i);
        }
        return object;
    };
    PoolPtr<Head> first = pool.MakeWith(build);
    PoolPtr<Head> second = pool.MakeWith(build);
    PoolPtr<Head> third = pool.MakeWith(build);
    ASSERT_TRUE(first);
    ASSERT_TRUE(second);
    ASSERT_TRUE(third);
    // Neighbours do not overlap: each keeps its own bytes
    second->tail[7] = 0xEE;
    second->tail[0] = 0xDD;
    EXPECT_EQ(first->tail[7], 7);
    EXPECT_EQ(third->tail[0], 0);
    EXPECT_EQ(pool.GetStats().in_use, 3u);
}

TEST_F(FixedPoolTest, ABlockIsNeverShorterThanTheObject) {
    FixedPool<Head> pool(1, 1);
    EXPECT_EQ(pool.GetBlockBytes(), sizeof(Head));
    EXPECT_TRUE(pool.Make());
}

TEST_F(FixedPoolTest, ABuilderThatRefusesLeavesTheBlockFree) {
    FixedPool<Head> pool(1, sizeof(Head) + 8);
    PoolPtr<Head> refused =
        pool.MakeWith([](void*, size_t) -> Head* { return nullptr; });
    EXPECT_FALSE(refused);
    PoolStats stats = pool.GetStats();
    EXPECT_EQ(stats.oversize_count, 1u);
    EXPECT_EQ(stats.exhausted_count, 0u);
    EXPECT_EQ(stats.in_use, 0u);

    PoolPtr<Head> made =
        pool.MakeWith([](void* block, size_t) { return new (block) Head; });
    EXPECT_TRUE(made);
    EXPECT_EQ(pool.GetStats().in_use, 1u);
}

}  // namespace
}  // namespace utils
}  // namespace loramesher
