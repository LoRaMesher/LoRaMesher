/**
 * @file delivery_windows_test.cpp
 * @brief Unit tests for the per-stream delivery de-duplication windows.
 */

#include <gtest/gtest.h>

#include "protocols/reliability/delivery_windows.hpp"

namespace loramesher {
namespace protocols {
namespace reliability {
namespace test {

namespace {

constexpr AddressType kSource = 0x0010;
constexpr uint32_t kRegressionMs = 10000;
constexpr uint32_t kIdleMs = 20000;

}  // namespace

class DeliveryWindowsTest : public ::testing::Test {
   protected:
    bool Accept(uint8_t seq, uint32_t ts = 1000,
                StreamKind kind = StreamKind::kUnicast,
                AddressType source = kSource) {
        return windows_.Accept(source, kind, epoch_, seq, ts, kRegressionMs);
    }

    /// Accept with the idle threshold in use
    bool AcceptAged(uint8_t seq, uint32_t ts) {
        return windows_.Accept(kSource, StreamKind::kUnicast, epoch_, seq, ts,
                               kRegressionMs, kIdleMs);
    }

    DeliveryWindows windows_;
    /// Stream epoch of the messages Accept() offers
    uint8_t epoch_ = 0;
};

TEST_F(DeliveryWindowsTest, FirstMessageOfAStreamIsNew) {
    EXPECT_TRUE(Accept(7));
}

TEST_F(DeliveryWindowsTest, RepeatedSequenceIsDuplicate) {
    EXPECT_TRUE(Accept(7));
    EXPECT_FALSE(Accept(7));
}

TEST_F(DeliveryWindowsTest, OutOfOrderInsideWindowIsDeliveredOnce) {
    EXPECT_TRUE(Accept(10));
    EXPECT_TRUE(Accept(12));
    EXPECT_TRUE(Accept(11));
    EXPECT_FALSE(Accept(11));
    EXPECT_FALSE(Accept(10));
    EXPECT_FALSE(Accept(12));
}

TEST_F(DeliveryWindowsTest, LargeJumpAheadClearsOlderHistory) {
    EXPECT_TRUE(Accept(10));
    EXPECT_TRUE(Accept(10 + DeliveryWindows::kWindow));
    // 10 is now a full window behind: treated as a new stream start.
    EXPECT_TRUE(Accept(10));
}

TEST_F(DeliveryWindowsTest, SequenceWrapIsAhead) {
    EXPECT_TRUE(Accept(250));
    EXPECT_TRUE(Accept(3));
    EXPECT_FALSE(Accept(250));
    EXPECT_FALSE(Accept(3));
}

TEST_F(DeliveryWindowsTest, WrappedSequenceIsNewAfterAFullCycle) {
    // A sender that wraps its 8-bit counter reuses 7 for a new message.
    uint8_t seq = 7;
    EXPECT_TRUE(Accept(seq));
    for (int i = 0; i < 256; ++i) {
        ++seq;
        EXPECT_TRUE(Accept(seq)) << "seq " << static_cast<int>(seq);
    }
    EXPECT_EQ(seq, 7);
}

TEST_F(DeliveryWindowsTest, FarBehindIsANewStreamStart) {
    EXPECT_TRUE(Accept(100));
    EXPECT_TRUE(Accept(100 - DeliveryWindows::kWindow));
    EXPECT_FALSE(Accept(100 - DeliveryWindows::kWindow));
}

TEST_F(DeliveryWindowsTest, SenderRestartResetsTheWindow) {
    EXPECT_TRUE(Accept(5, /*ts=*/50000));
    // Same sequence, but the sender's clock went back beyond the threshold.
    EXPECT_TRUE(Accept(5, /*ts=*/1000));
}

TEST_F(DeliveryWindowsTest, SmallClockRegressionKeepsTheWindow) {
    EXPECT_TRUE(Accept(5, /*ts=*/50000));
    // A retransmission stamped earlier than a later message still dedups.
    EXPECT_TRUE(Accept(6, /*ts=*/52000));
    EXPECT_FALSE(Accept(5, /*ts=*/51000));
}

TEST_F(DeliveryWindowsTest, SequenceReturningAfterAnIdleSenderClockIsNew) {
    EXPECT_TRUE(AcceptAged(5, /*ts=*/50000));
    EXPECT_FALSE(AcceptAged(5, /*ts=*/50000 + kIdleMs));
    // The same sequence, stamped later than any attempt of the first one
    EXPECT_TRUE(AcceptAged(5, /*ts=*/50000 + 2 * kIdleMs + 1));
}

TEST_F(DeliveryWindowsTest, IdleRestartForgetsTheRememberedSequences) {
    EXPECT_TRUE(AcceptAged(5, /*ts=*/50000));
    EXPECT_TRUE(AcceptAged(6, /*ts=*/50100));
    EXPECT_TRUE(AcceptAged(7, /*ts=*/50200));

    EXPECT_TRUE(AcceptAged(6, /*ts=*/50200 + kIdleMs + 1));
    EXPECT_TRUE(AcceptAged(5, /*ts=*/50200 + kIdleMs + 2));
    EXPECT_FALSE(AcceptAged(6, /*ts=*/50200 + kIdleMs + 3));
}

TEST_F(DeliveryWindowsTest,
       RetransmissionsInsideTheIdleThresholdStayDuplicates) {
    EXPECT_TRUE(AcceptAged(5, /*ts=*/50000));
    // Each attempt moves the newest timestamp, so a message retried for
    // longer than the threshold is still one message
    for (uint32_t attempt = 1; attempt <= 10; ++attempt) {
        EXPECT_FALSE(AcceptAged(5, 50000 + attempt * (kIdleMs - 1)))
            << "attempt " << attempt;
    }
}

TEST_F(DeliveryWindowsTest, IdleThresholdHoldsAcrossClockWrap) {
    EXPECT_TRUE(AcceptAged(5, /*ts=*/0xFFFFFF00u));
    EXPECT_FALSE(AcceptAged(5, /*ts=*/0x00000100u));
    EXPECT_TRUE(AcceptAged(5, /*ts=*/0x00000100u + kIdleMs + 1));
}

TEST_F(DeliveryWindowsTest, NoIdleThresholdKeepsEverySequenceRemembered) {
    EXPECT_TRUE(Accept(5, /*ts=*/50000));
    EXPECT_FALSE(Accept(5, /*ts=*/50000 + 100 * kIdleMs));
}

TEST_F(DeliveryWindowsTest, AnotherEpochStartsTheStreamAfresh) {
    epoch_ = 41;
    EXPECT_TRUE(Accept(5));
    EXPECT_FALSE(Accept(5));

    // Same sequence and a later timestamp: only the epoch tells the new
    // stream from a retransmission
    epoch_ = 42;
    EXPECT_TRUE(Accept(5, /*ts=*/2000));
    EXPECT_FALSE(Accept(5, /*ts=*/3000));
}

TEST_F(DeliveryWindowsTest, RestartedSenderInsideTheWindowIsNew) {
    epoch_ = 3;
    uint32_t ts = 30000;
    for (uint8_t seq = 69; seq <= 100; ++seq) {
        ASSERT_TRUE(Accept(seq, ts));
        ts += 1000;
    }

    // Every sequence of the new run is one the window remembers
    epoch_ = 4;
    for (uint8_t seq = 80; seq <= 100; ++seq) {
        EXPECT_TRUE(Accept(seq, ts)) << "seq " << static_cast<int>(seq);
        ts += 1000;
    }
    // Inside the new run, a retransmission is still a duplicate
    EXPECT_FALSE(Accept(80, ts));
    EXPECT_FALSE(Accept(100, ts));
}

TEST_F(DeliveryWindowsTest, EpochThatWrapsIsAnotherEpoch) {
    epoch_ = 255;
    EXPECT_TRUE(Accept(5));
    epoch_ = 0;
    EXPECT_TRUE(Accept(5));
    EXPECT_FALSE(Accept(5));
}

TEST_F(DeliveryWindowsTest, SenderThatRestartsTwiceIsNewEachTime) {
    for (uint8_t epoch : {uint8_t{254}, uint8_t{255}, uint8_t{0}}) {
        epoch_ = epoch;
        EXPECT_TRUE(Accept(5)) << "epoch " << static_cast<int>(epoch);
        EXPECT_TRUE(Accept(6));
        EXPECT_FALSE(Accept(5));
        EXPECT_FALSE(Accept(6));
    }
}

TEST_F(DeliveryWindowsTest, EpochIsKeptPerStream) {
    epoch_ = 1;
    EXPECT_TRUE(Accept(9, 1000, StreamKind::kUnicast));
    EXPECT_TRUE(Accept(9, 1000, StreamKind::kUnicast, 0x0011));
    epoch_ = 2;
    EXPECT_TRUE(Accept(9, 1000, StreamKind::kUnicast, 0x0011));

    // The other sender did not restart
    epoch_ = 1;
    EXPECT_FALSE(Accept(9, 1000, StreamKind::kUnicast));
}

TEST_F(DeliveryWindowsTest, LateCopyOfThePreviousRunIsDeliveredNotDropped) {
    epoch_ = 1;
    EXPECT_TRUE(Accept(5));
    epoch_ = 2;
    EXPECT_TRUE(Accept(9));

    // A copy of the previous run restarts the stream: it is delivered, and
    // so is the next message of the new run
    epoch_ = 1;
    EXPECT_TRUE(Accept(6));
    epoch_ = 2;
    EXPECT_TRUE(Accept(10));
    EXPECT_FALSE(Accept(10));
}

TEST_F(DeliveryWindowsTest, FarBehindStillStartsTheStreamInsideAnEpoch) {
    epoch_ = 7;
    EXPECT_TRUE(Accept(100));
    EXPECT_TRUE(Accept(100 - DeliveryWindows::kWindow));
    EXPECT_FALSE(Accept(100 - DeliveryWindows::kWindow));
}

TEST_F(DeliveryWindowsTest, RestoredStreamsKeepTheirEpoch) {
    epoch_ = 200;
    EXPECT_TRUE(Accept(5));

    DeliveryWindows restored;
    ASSERT_TRUE(restored.RestoreStreams(windows_.GetStreams()));
    ASSERT_EQ(restored.GetStreams().size(), 1u);
    EXPECT_EQ(restored.GetStreams().front().epoch, 200u);

    EXPECT_FALSE(restored.Accept(kSource, StreamKind::kUnicast, 200, 5, 1000,
                                 kRegressionMs));
    EXPECT_TRUE(restored.Accept(kSource, StreamKind::kUnicast, 201, 5, 1000,
                                kRegressionMs));
}

TEST_F(DeliveryWindowsTest, UnicastAndGroupStreamsAreIndependent) {
    EXPECT_TRUE(Accept(9, 1000, StreamKind::kUnicast));
    EXPECT_TRUE(Accept(9, 1000, StreamKind::kGroup));
    EXPECT_FALSE(Accept(9, 1000, StreamKind::kUnicast));
    EXPECT_FALSE(Accept(9, 1000, StreamKind::kGroup));
}

TEST_F(DeliveryWindowsTest, SourcesAreIndependent) {
    EXPECT_TRUE(Accept(9, 1000, StreamKind::kUnicast, 0x0010));
    EXPECT_TRUE(Accept(9, 1000, StreamKind::kUnicast, 0x0011));
}

TEST_F(DeliveryWindowsTest, LeastRecentlyUsedStreamIsEvictedWhenFull) {
    for (size_t i = 0; i < DeliveryWindows::kCapacity; ++i) {
        ASSERT_TRUE(Accept(1, 1000, StreamKind::kUnicast,
                           static_cast<AddressType>(0x100 + i)));
    }
    // Touch the first stream so the second becomes least recently used.
    EXPECT_FALSE(Accept(1, 1000, StreamKind::kUnicast, 0x100));

    EXPECT_TRUE(Accept(1, 1000, StreamKind::kUnicast, 0x200));

    EXPECT_FALSE(Accept(1, 1000, StreamKind::kUnicast, 0x100));
    // The evicted stream has lost its history.
    EXPECT_TRUE(Accept(1, 1000, StreamKind::kUnicast, 0x101));
}

TEST_F(DeliveryWindowsTest, RestoredStreamsKeepTheirHistory) {
    EXPECT_TRUE(Accept(5, 1000));
    EXPECT_TRUE(Accept(7, 1200));
    EXPECT_TRUE(Accept(3, 1000, StreamKind::kGroup));

    DeliveryWindows restored;
    ASSERT_TRUE(restored.RestoreStreams(windows_.GetStreams()));
    EXPECT_EQ(restored.GetStreams(), windows_.GetStreams());

    EXPECT_FALSE(restored.Accept(kSource, StreamKind::kUnicast, 0, 5, 1000,
                                 kRegressionMs));
    EXPECT_FALSE(restored.Accept(kSource, StreamKind::kUnicast, 0, 7, 1200,
                                 kRegressionMs));
    EXPECT_TRUE(restored.Accept(kSource, StreamKind::kUnicast, 0, 6, 1100,
                                kRegressionMs));
    EXPECT_FALSE(restored.Accept(kSource, StreamKind::kGroup, 0, 3, 1000,
                                 kRegressionMs));
}

TEST_F(DeliveryWindowsTest, RestoredStreamsKeepTheirEvictionOrder) {
    for (size_t i = 0; i < DeliveryWindows::kCapacity; ++i) {
        ASSERT_TRUE(Accept(1, 1000, StreamKind::kUnicast,
                           static_cast<AddressType>(0x100 + i)));
    }
    EXPECT_FALSE(Accept(1, 1000, StreamKind::kUnicast, 0x100));
    const auto streams = windows_.GetStreams();
    ASSERT_EQ(streams.size(), DeliveryWindows::kCapacity);
    EXPECT_EQ(streams.front().source, 0x101);
    EXPECT_EQ(streams.back().source, 0x100);

    DeliveryWindows restored;
    ASSERT_TRUE(restored.RestoreStreams(streams));
    // A new stream evicts the least recently used one, as before
    EXPECT_TRUE(restored.Accept(0x200, StreamKind::kUnicast, 0, 1, 1000,
                                kRegressionMs));
    EXPECT_FALSE(restored.Accept(0x100, StreamKind::kUnicast, 0, 1, 1000,
                                 kRegressionMs));
    EXPECT_TRUE(restored.Accept(0x101, StreamKind::kUnicast, 0, 1, 1000,
                                kRegressionMs));
}

TEST_F(DeliveryWindowsTest, InvalidStreamsAreNotRestored) {
    EXPECT_TRUE(Accept(5, 1000));
    const auto before = windows_.GetStreams();
    const storage::DeliveryStream valid{0x0011, false, 1, 1, 0};

    std::vector<storage::DeliveryStream> too_many(
        DeliveryWindows::kCapacity + 1, valid);
    for (size_t i = 0; i < too_many.size(); ++i) {
        too_many[i].source = static_cast<AddressType>(0x100 + i);
    }
    EXPECT_FALSE(windows_.RestoreStreams(too_many));
    EXPECT_FALSE(windows_.RestoreStreams(
        std::vector<storage::DeliveryStream>{valid, valid}));
    EXPECT_FALSE(windows_.RestoreStreams(
        std::vector<storage::DeliveryStream>{{0x0011, false, 1, 2, 0}}));
    EXPECT_EQ(windows_.GetStreams(), before);

    EXPECT_TRUE(windows_.RestoreStreams({}));
    EXPECT_TRUE(windows_.GetStreams().empty());
}

}  // namespace test
}  // namespace reliability
}  // namespace protocols
}  // namespace loramesher
