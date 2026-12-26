/**
 * @file superframe_tick_wrap_test.cpp
 * @brief Tests of the superframe schedule while the 32-bit tick counter wraps
 */

#include <gtest/gtest.h>

#include <memory>
#include <mutex>
#include <ostream>
#include <vector>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"

#ifdef ARDUINO

TEST(SuperframeTickWrapTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

#include "os/rtos_mock.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

class SuperframeTickWrapTest : public ::testing::Test {
   protected:
    static constexpr uint16_t kSlots = 10;
    static constexpr uint32_t kSlotMs = 100;
    static constexpr uint32_t kSuperframeMs = kSlots * kSlotMs;

    struct Transition {
        uint16_t slot;
        bool new_superframe;
        uint32_t time_ms;

        bool operator==(const Transition& other) const {
            return slot == other.slot &&
                   new_superframe == other.new_superframe &&
                   time_ms == other.time_ms;
        }

        friend void PrintTo(const Transition& transition, std::ostream* os) {
            *os << "slot " << transition.slot << " at " << transition.time_ms
                << (transition.new_superframe ? " (new superframe)" : "");
        }
    };

    void SetUp() override {
        mock_ = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        ASSERT_NE(mock_, nullptr);
        mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);
        service_ = std::make_shared<SuperframeService>(kSlots, kSlotMs);
        service_->SetSuperframeCallback(
            [this](uint16_t slot, bool new_superframe) {
                std::lock_guard<std::mutex> lock(mutex_);
                transitions_.push_back(
                    {slot, new_superframe, GetRTOS().getTickCount()});
            });
    }

    void TearDown() override {
        if (service_->IsRunning()) {
            service_->StopSuperframe();
        }
        service_.reset();
        mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
    }

    /// The tick count @p ms before the counter wraps to zero
    static constexpr uint32_t BeforeWrap(uint32_t ms) { return 0u - ms; }

    /// Advance the clock, through the wrap when needed, until it reads
    /// @p tick. Called before the service starts, so no task has to follow.
    void MoveClockTo(uint32_t tick) {
        mock_->advanceTime(tick - mock_->getTickCount());
        ASSERT_EQ(mock_->getTickCount(), tick);
    }

    std::vector<Transition> Transitions() {
        std::lock_guard<std::mutex> lock(mutex_);
        return transitions_;
    }

    /// The first @p count slot transitions of a schedule started at @p start
    static std::vector<Transition> ScheduleFrom(uint32_t start, size_t count) {
        std::vector<Transition> expected;
        for (size_t i = 1; i <= count; ++i) {
            const uint16_t slot = static_cast<uint16_t>(i % kSlots);
            expected.push_back(
                {slot, slot == 0, start + static_cast<uint32_t>(i) * kSlotMs});
        }
        return expected;
    }

    os::RTOSMock* mock_ = nullptr;
    std::shared_ptr<SuperframeService> service_;
    std::mutex mutex_;
    std::vector<Transition> transitions_;
};

TEST_F(SuperframeTickWrapTest, ScheduleContinuesWhenTheTickWrapsInSlotZero) {
    // A node that owns its schedule, as a network manager does
    const uint32_t start = BeforeWrap(50);
    MoveClockTo(start);
    ASSERT_TRUE(service_->StartSuperframe());

    mock_->advanceTime(150);
    EXPECT_EQ(service_->GetCurrentSlot(), 1u);

    mock_->advanceTime(2400);
    EXPECT_EQ(service_->GetCurrentSlot(), 5u);

    // A superframe on the node's own time base reports slot 0 when it starts
    std::vector<Transition> expected = {{0, true, start}};
    const std::vector<Transition> later = ScheduleFrom(start, 25);
    expected.insert(expected.end(), later.begin(), later.end());
    EXPECT_EQ(Transitions(), expected);
}

TEST_F(SuperframeTickWrapTest, NoSlotIsSkippedWhenTheTickWrapsInALaterSlot) {
    // A node that follows a schedule, as a member does: the wrap falls in
    // slot 3
    const uint32_t start = BeforeWrap(350);
    MoveClockTo(start);
    ASSERT_TRUE(service_->ResumeAt(start, kSlots, kSlotMs, 0));

    mock_->advanceTime(450);
    EXPECT_EQ(service_->GetCurrentSlot(), 4u);

    mock_->advanceTime(2100);
    EXPECT_EQ(service_->GetCurrentSlot(), 5u);
    EXPECT_EQ(Transitions(), ScheduleFrom(start, 25));
}

TEST_F(SuperframeTickWrapTest, ElapsedTimesAreMeasuredAcrossTheTickWrap) {
    const uint32_t start = BeforeWrap(150);
    MoveClockTo(start);
    ASSERT_TRUE(service_->ResumeAt(start, kSlots, kSlotMs, 0));

    mock_->advanceTime(151);
    ASSERT_EQ(mock_->getTickCount(), 1u);
    EXPECT_EQ(service_->GetTimeSinceSuperframeStart(), 151u);
    EXPECT_EQ(service_->GetCurrentSlot(), 1u);
    EXPECT_EQ(service_->GetTimeInSlot(), 51u);
    EXPECT_EQ(service_->GetTimeRemainingInSlot(), 49u);
}

TEST_F(SuperframeTickWrapTest, SlotAbove255IsReadAcrossTheTickWrap) {
    // A 512-slot superframe whose slot 300 holds the wrap
    static constexpr uint16_t kLargeSlots = 512;
    const uint32_t start = BeforeWrap(300 * kSlotMs + 50);
    MoveClockTo(start);
    ASSERT_TRUE(service_->ResumeAt(start, kLargeSlots, kSlotMs, 0));

    mock_->advanceTime(300 * kSlotMs + 51);
    ASSERT_EQ(mock_->getTickCount(), 1u);
    EXPECT_EQ(service_->GetTotalSlots(), kLargeSlots);
    EXPECT_EQ(service_->GetTimeSinceSuperframeStart(), 300 * kSlotMs + 51);
    EXPECT_EQ(service_->GetCurrentSlot(), 300u);
    EXPECT_EQ(service_->GetTimeInSlot(), 51u);
    EXPECT_EQ(service_->GetTimeRemainingInSlot(), 49u);

    mock_->advanceTime(211 * kSlotMs);
    EXPECT_EQ(service_->GetCurrentSlot(), 511u);
}

TEST_F(SuperframeTickWrapTest, EarlyNewSuperframeKeepsAStartWhoseEndIsWrapped) {
    // The superframe ends 50 ms after the wrap
    const uint32_t start = BeforeWrap(950);
    MoveClockTo(start);
    ASSERT_TRUE(service_->ResumeAt(start, kSlots, kSlotMs, 0));
    mock_->advanceTime(50);

    ASSERT_TRUE(service_->HandleNewSuperframe());
    EXPECT_EQ(service_->GetSlotStartTime(0), start);
}

TEST_F(SuperframeTickWrapTest, SynchronizeWithAdoptsAStartBeforeTheWrap) {
    // The schedule heard 300 ms after the wrap started 723 ms earlier, in
    // slot 7
    MoveClockTo(300);
    const uint32_t start = BeforeWrap(423);

    ASSERT_TRUE(service_->SynchronizeWith(start, 7));
    service_->DoNotUpdateStartTimeOnNewSuperframe();
    ASSERT_TRUE(service_->StartSuperframe());

    EXPECT_EQ(service_->GetSlotStartTime(0), start);
    EXPECT_EQ(service_->GetTimeSinceSuperframeStart(), 723u);
    EXPECT_EQ(service_->GetCurrentSlot(), 7u);

    mock_->advanceTime(100);
    const auto transitions = Transitions();
    ASSERT_FALSE(transitions.empty()) << "no slot transition";
    EXPECT_EQ(transitions.back().slot, 8u);
    EXPECT_EQ(transitions.back().time_ms, start + 8 * kSlotMs);
}

TEST_F(SuperframeTickWrapTest, SynchronizeWithAdoptsAFutureStartNearTheWrap) {
    const uint32_t now = BeforeWrap(500);
    MoveClockTo(now);

    // 400 ms ahead, before the wrap
    ASSERT_TRUE(service_->SynchronizeWith(BeforeWrap(100), 0));
    EXPECT_EQ(service_->GetSlotStartTime(0), BeforeWrap(100));

    // One superframe ahead, after the wrap
    ASSERT_TRUE(service_->SynchronizeWith(now + kSuperframeMs, 0));
    EXPECT_EQ(service_->GetSlotStartTime(0), now + kSuperframeMs);

    // A start further ahead than one superframe is replaced by the current
    // time
    ASSERT_TRUE(service_->SynchronizeWith(now + kSuperframeMs + 1, 0));
    EXPECT_EQ(service_->GetSlotStartTime(0), now);
}

TEST_F(SuperframeTickWrapTest,
       SynchronizeWithRefusesAFarFutureStartRightAfterTheWrap) {
    // 2 s before the wrap a start 2.5 superframes ahead is announced for
    // slot 7. Its tick value, 500, is lower than the 700 ms that slot 7 lies
    // into a superframe.
    const uint32_t now = BeforeWrap(2000);
    MoveClockTo(now);

    ASSERT_TRUE(service_->SynchronizeWith(500, 7));
    EXPECT_EQ(service_->GetSlotStartTime(0), now)
        << "a start further ahead than one superframe was adopted";
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
