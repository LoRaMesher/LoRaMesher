/**
 * @file task_watchdog_mock_test.cpp
 * @brief Tests of the simulated task watchdog and of os::TaskProgress
 *
 * One task runs a loop that counts its passes through os::TaskProgress, as
 * the library's tasks do. The tests drive what the task does between two
 * passes and read what the simulated watchdog saw in virtual time.
 */

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <thread>

#include "os/rtos_mock.hpp"
#include "os/task_progress.hpp"
#include "types/configurations/task_watchdog_config.hpp"

#ifdef ARDUINO

TEST(TaskWatchdogMockTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

namespace loramesher {
namespace test {

class TaskWatchdogMockTest : public ::testing::Test {
   protected:
    /// What the task does after its next loop pass, once
    enum class Action {
        kNone,
        kBlock,            ///< Block for long_ms_ while subscribed
        kLeaveAndBlock,    ///< Leave the watchdog, then block for long_ms_
        kPauseAllAndBlock  ///< As around an MCU sleep of long_ms_
    };

    static constexpr const char* kNode = "0x2001";
    static constexpr uint32_t kTimeoutMs = 5000;

    void SetUp() override {
        mock_ = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        ASSERT_NE(mock_, nullptr);
        mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);
        mock_->ResetWatchdog();
        ASSERT_EQ(GetRTOS().GetWatchdogTimeoutMs(), kTimeoutMs);
    }

    void TearDown() override {
        if (task_ != nullptr) {
            GetRTOS().DeleteTask(task_);
        }
        mock_->ResetWatchdog();
        GetRTOS().SetCurrentTaskNodeAddress("0xFFFF");
        mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
    }

    /// Create the looping task and wait until it blocks in its first wait
    void StartTask() {
        ASSERT_TRUE(GetRTOS().CreateTask(
            [](void* param) {
                auto* self = static_cast<TaskWatchdogMockTest*>(param);
                self->TaskLoop();
            },
            "Looper", 4096, this, 1, &task_));
        for (int i = 0; i < 400 && !started_; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        ASSERT_TRUE(started_);
        mock_->waitForTasksToReblock(1000);
    }

    void TaskLoop() {
        auto& rtos = GetRTOS();
        rtos.SetCurrentTaskNodeAddress(kNode);
        while (!rtos.ShouldStopOrPause()) {
            progress_.LoopPass();
            started_ = true;
            switch (action_.exchange(Action::kNone)) {
                case Action::kBlock:
                    rtos.delay(long_ms_);
                    break;
                case Action::kLeaveAndBlock:
                    progress_.Leave();
                    rtos.delay(long_ms_);
                    break;
                case Action::kPauseAllAndBlock:
                    rtos.WatchdogPauseAll();
                    rtos.delay(long_ms_);
                    rtos.WatchdogResumeAll();
                    break;
                case Action::kNone:
                    break;
            }
            rtos.delay(wait_ms_);
        }
        progress_.Leave();
    }

    os::RTOSMock* mock_ = nullptr;
    os::TaskHandle_t task_ = nullptr;
    os::TaskProgress progress_;
    std::atomic<bool> started_{false};
    std::atomic<Action> action_{Action::kNone};
    std::atomic<uint32_t> wait_ms_{1000};
    std::atomic<uint32_t> long_ms_{60000};
};

TEST_F(TaskWatchdogMockTest, SwitchOffCountsPassesAndSubscribesNothing) {
    StartTask();
    mock_->advanceTime(20000);

    EXPECT_GE(progress_.GetLoopCount(), 20u);
    EXPECT_FALSE(progress_.IsWatched());
    EXPECT_TRUE(mock_->GetWatchedTaskNames().empty());
    const auto stats = mock_->GetWatchdogStats();
    EXPECT_EQ(stats.subscribes, 0u);
    EXPECT_EQ(stats.feeds, 0u);
    EXPECT_TRUE(mock_->GetWatchdogTrips().empty());
}

TEST_F(TaskWatchdogMockTest, SubscribedTaskFeedsOncePerPassAndNeverTrips) {
    progress_.SetWatchdogEnabled(true);
    StartTask();
    const uint32_t passes_before = progress_.GetLoopCount();
    const uint32_t feeds_before = mock_->GetWatchdogStats().feeds;
    mock_->advanceTime(60000);

    EXPECT_TRUE(progress_.IsWatched());
    EXPECT_EQ(mock_->GetWatchedTaskNames(kNode),
              std::vector<std::string>{"Looper"});
    const auto stats = mock_->GetWatchdogStats();
    EXPECT_EQ(stats.subscribes, 1u);
    EXPECT_EQ(stats.feeds - feeds_before,
              progress_.GetLoopCount() - passes_before);
    EXPECT_GE(stats.feeds, 60u);
    EXPECT_TRUE(mock_->GetWatchdogTrips().empty());
}

TEST_F(TaskWatchdogMockTest, TaskThatStopsLoopingIsReportedOnce) {
    progress_.SetWatchdogEnabled(true);
    StartTask();
    mock_->advanceTime(3000);
    ASSERT_TRUE(mock_->GetWatchdogTrips().empty());

    action_ = Action::kBlock;
    mock_->advanceTime(20000);

    auto trips = mock_->GetWatchdogTrips();
    ASSERT_EQ(trips.size(), 1u);
    EXPECT_EQ(trips[0].task_name, "Looper");
    EXPECT_EQ(trips[0].node_address, kNode);
    EXPECT_GT(trips[0].time_ms - trips[0].last_feed_ms, kTimeoutMs);

    // The task loops again after its block: no further report
    mock_->advanceTime(120000);
    EXPECT_EQ(mock_->GetWatchdogTrips().size(), 1u);
    EXPECT_TRUE(progress_.IsWatched());
}

TEST_F(TaskWatchdogMockTest, WaitOfTheTimeoutPassesAndOneMillisecondMoreTrips) {
    progress_.SetWatchdogEnabled(true);
    wait_ms_ = kTimeoutMs;
    StartTask();
    mock_->advanceTime(60000);
    EXPECT_TRUE(mock_->GetWatchdogTrips().empty());

    wait_ms_ = kTimeoutMs + 1;
    mock_->advanceTime(30000);
    EXPECT_FALSE(mock_->GetWatchdogTrips().empty());
}

TEST_F(TaskWatchdogMockTest, TaskThatLeavesBeforeALongBlockDoesNotTrip) {
    progress_.SetWatchdogEnabled(true);
    StartTask();
    mock_->advanceTime(3000);

    action_ = Action::kLeaveAndBlock;
    mock_->advanceTime(30000);
    EXPECT_TRUE(mock_->GetWatchedTaskNames().empty());
    EXPECT_FALSE(progress_.IsWatched());

    mock_->advanceTime(40000);
    EXPECT_EQ(mock_->GetWatchedTaskNames(), std::vector<std::string>{"Looper"});
    const auto stats = mock_->GetWatchdogStats();
    EXPECT_EQ(stats.subscribes, 2u);
    EXPECT_EQ(stats.unsubscribes, 1u);
    EXPECT_TRUE(mock_->GetWatchdogTrips().empty());
}

TEST_F(TaskWatchdogMockTest, PauseAllCoversAnMcuSleep) {
    progress_.SetWatchdogEnabled(true);
    StartTask();
    mock_->advanceTime(3000);

    action_ = Action::kPauseAllAndBlock;
    mock_->advanceTime(30000);
    EXPECT_TRUE(mock_->IsWatchdogPaused(kNode));
    // The task stays subscribed, it is only not watched for now
    EXPECT_EQ(mock_->GetWatchedTaskNames().size(), 1u);

    mock_->advanceTime(40000);
    EXPECT_FALSE(mock_->IsWatchdogPaused(kNode));
    const auto stats = mock_->GetWatchdogStats();
    EXPECT_EQ(stats.pauses, 1u);
    EXPECT_EQ(stats.resumes, 1u);
    EXPECT_TRUE(mock_->GetWatchdogTrips().empty());
}

TEST_F(TaskWatchdogMockTest, BlockOfTheSameLengthWithoutPauseTrips) {
    progress_.SetWatchdogEnabled(true);
    StartTask();
    mock_->advanceTime(3000);

    action_ = Action::kBlock;
    mock_->advanceTime(70000);
    EXPECT_EQ(mock_->GetWatchdogTrips().size(), 1u);
}

TEST_F(TaskWatchdogMockTest, OwnerHoldsATaskItSuspends) {
    progress_.SetWatchdogEnabled(true);
    StartTask();
    mock_->advanceTime(3000);
    ASSERT_TRUE(progress_.IsWatched());

    progress_.BeginHold();
    ASSERT_TRUE(GetRTOS().SuspendTask(task_));
    progress_.HoldSuspended(task_);
    mock_->advanceTime(60000);
    EXPECT_TRUE(mock_->GetWatchedTaskNames().empty());
    EXPECT_FALSE(progress_.IsWatched());
    EXPECT_TRUE(mock_->GetWatchdogTrips().empty());

    progress_.EndHold();
    ASSERT_TRUE(GetRTOS().ResumeTask(task_));
    mock_->advanceTime(5000);
    EXPECT_TRUE(progress_.IsWatched());
    EXPECT_EQ(mock_->GetWatchedTaskNames().size(), 1u);
    EXPECT_TRUE(mock_->GetWatchdogTrips().empty());
}

TEST_F(TaskWatchdogMockTest, DisablingTakesTheTaskOutAtItsNextPass) {
    progress_.SetWatchdogEnabled(true);
    StartTask();
    mock_->advanceTime(3000);
    ASSERT_EQ(mock_->GetWatchedTaskNames().size(), 1u);

    progress_.SetWatchdogEnabled(false);
    mock_->advanceTime(2000);
    EXPECT_TRUE(mock_->GetWatchedTaskNames().empty());
    EXPECT_FALSE(progress_.IsWatched());
}

TEST_F(TaskWatchdogMockTest, DeletedTaskLeavesTheWatchdog) {
    progress_.SetWatchdogEnabled(true);
    StartTask();
    mock_->advanceTime(3000);
    ASSERT_EQ(mock_->GetWatchedTaskNames().size(), 1u);

    GetRTOS().DeleteTask(task_);
    task_ = nullptr;
    EXPECT_TRUE(mock_->GetWatchedTaskNames().empty());
    mock_->advanceTime(60000);
    EXPECT_TRUE(mock_->GetWatchdogTrips().empty());
}

TEST_F(TaskWatchdogMockTest, PlatformWithoutAWatchdogWatchesNothing) {
    mock_->SetWatchdogTimeoutMs(0);
    progress_.SetWatchdogEnabled(true);
    StartTask();
    action_ = Action::kBlock;
    mock_->advanceTime(120000);
    EXPECT_EQ(GetRTOS().GetWatchdogTimeoutMs(), 0u);
    EXPECT_TRUE(mock_->GetWatchdogTrips().empty());
}

TEST(TaskWatchdogConfigTest, RequiredTimeoutCoversTheLongestLegalBlock) {
    // A slot longer than the radio task's wait: slot + two frames + margin
    EXPECT_EQ(TaskWatchdogConfig::RequiredTimeoutMs(1500, 400), 3300u);
    // A short slot: the radio task's wait of one second is the longest wait
    EXPECT_EQ(TaskWatchdogConfig::RequiredTimeoutMs(200, 100), 2200u);
    // A full frame at SF12 and 125 kHz stays on air for about nine seconds
    EXPECT_EQ(TaskWatchdogConfig::RequiredTimeoutMs(9200, 9000), 28200u);
    EXPECT_EQ(TaskWatchdogConfig::RequiredTimeoutMs(UINT32_MAX, UINT32_MAX),
              UINT32_MAX);
}

TEST(TaskWatchdogConfigTest, SwitchIsOffByDefault) {
    const TaskWatchdogConfig config;
    EXPECT_FALSE(config.enabled);
    EXPECT_EQ(config.platform_timeout_ms, 0u);
}

}  // namespace test
}  // namespace loramesher

#endif  // ARDUINO
