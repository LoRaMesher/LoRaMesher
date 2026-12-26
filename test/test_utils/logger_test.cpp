/**
 * @file test/test_utils/logger_test.cpp
 * @brief Unit tests for the Logger utility
 */
#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "utils/file_log_handler.hpp"
#include "utils/logger.hpp"

using namespace loramesher;

/**
 * @class LoggerTest
 * @brief Test fixture for testing the Logger utility
 */
class LoggerTest : public ::testing::Test {
   protected:
    void SetUp() override {
        // Setup code for Logger tests
    }

    void TearDown() override {
        // Clean up any resources
    }
};

/**
 * @brief Test logging at different levels
 */
TEST_F(LoggerTest, LogLevelTest) {
    // Set log level to Info
    LOG.SetLogLevel(LogLevel::kInfo);

    // This Debug message should not appear
    LOG.Debug("This is a debug message: %d", 1);

    // This Info message should appear
    LOG.Info("This is an info message: %s", "info");

    // This Warning message should appear
    LOG.Warning("This is a warning message");

    // This Error message should appear
    LOG.Error("This is an error message: %.2f", 3.14);

    // Change log level to Debug
    LOG.SetLogLevel(LogLevel::kDebug);

    // Now Debug messages should appear
    LOG.Debug("This is another debug message: %d", 2);
}

namespace {

class CountingLogHandler : public LogHandler {
   public:
    int writes_ = 0;
    int flushes_ = 0;
    LogLevel last_level_ = LogLevel::kInfo;
    std::string last_message_;

    void Write(LogLevel level, const char* /*node_addr*/,
               const char* message) override {
        writes_++;
        last_level_ = level;
        last_message_ = message ? message : "";
    }

    void Flush() override { flushes_++; }
};

}  // namespace

TEST_F(LoggerTest, LogRawWritesPreformattedMessage) {
    auto handler = std::make_unique<CountingLogHandler>();
    auto* raw = handler.get();
    LOG.SetHandler(std::move(handler));
    LOG.SetLogLevel(LogLevel::kDebug);

    LOG.LogRaw(LogLevel::kInfo, "raw-message");

    EXPECT_GE(raw->writes_, 1);
    EXPECT_EQ(raw->last_message_, "raw-message");
    EXPECT_EQ(raw->last_level_, LogLevel::kInfo);
}

TEST_F(LoggerTest, FlushDispatchesToHandler) {
    auto handler = std::make_unique<CountingLogHandler>();
    auto* raw = handler.get();
    LOG.SetHandler(std::move(handler));

    int before = raw->flushes_;
    LOG.Flush();
    EXPECT_GT(raw->flushes_, before);
}

TEST_F(LoggerTest, SetHandlerReturnsTheReplacedHandler) {
    auto first = std::make_unique<CountingLogHandler>();
    auto* first_raw = first.get();
    LOG.SetHandler(std::move(first));

    std::unique_ptr<LogHandler> previous =
        LOG.SetHandler(std::make_unique<CountingLogHandler>());

    EXPECT_EQ(previous.get(), first_raw);
}

TEST_F(LoggerTest, FileLogHandlerStaysClosedWhenTheFileCannotBeOpened) {
    FileLogHandler handler("/nonexistent-directory-for-this-test/log.txt",
                           false, true);

    EXPECT_FALSE(handler.IsOpen());
    handler.Write(LogLevel::kInfo, "0x0001", "dropped line");
    handler.Flush();
    EXPECT_FALSE(handler.IsOpen());
}

TEST_F(LoggerTest, SetHandlerToNullDoesNotCrashOnSubsequentLog) {
    LOG.SetHandler(nullptr);
    LOG.Info("after-null-handler");
}

namespace {

/// Handler whose Write() stays inside the logger lock until released.
class BlockingLogHandler : public LogHandler {
   public:
    void Write(LogLevel /*level*/, const char* /*node_addr*/,
               const char* /*message*/) override {
        std::unique_lock<std::mutex> lock(mutex_);
        entered_ = true;
        changed_.notify_all();
        changed_.wait(lock, [this] { return released_; });
    }

    void Flush() override {}

    void WaitUntilEntered() {
        std::unique_lock<std::mutex> lock(mutex_);
        changed_.wait(lock, [this] { return entered_; });
    }

    void Release() {
        std::lock_guard<std::mutex> lock(mutex_);
        released_ = true;
        changed_.notify_all();
    }

   private:
    std::mutex mutex_;
    std::condition_variable changed_;
    bool entered_ = false;
    bool released_ = false;
};

}  // namespace

/**
 * @brief A line below the run-time level returns without waiting for the
 * logger lock, so it is dropped before any other logger work.
 */
TEST_F(LoggerTest, LineBelowLevelDoesNotWaitForTheLock) {
    auto handler = std::make_unique<BlockingLogHandler>();
    auto* blocking = handler.get();
    std::unique_ptr<LogHandler> previous = LOG.SetHandler(std::move(handler));
    LOG.SetLogLevel(LogLevel::kError);

    std::thread holder([] { LOG.Error("holds the logger lock"); });
    blocking->WaitUntilEntered();

    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 20; i++) {
        LOG.Debug("dropped %d", i);
        LOG.Log(LogLevel::kInfo, "dropped %d", i);
        LOG_WARNING("dropped %d", i);
        LOG.LogRaw(LogLevel::kWarning, "dropped");
    }
    const auto elapsed = std::chrono::steady_clock::now() - start;

    blocking->Release();
    holder.join();
    LOG.SetLogLevel(LogLevel::kDebug);
    LOG.SetHandler(std::move(previous));

    // Each call that reaches the lock waits 100 ms for it.
    EXPECT_LT(
        std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(),
        1000);
}

TEST_F(LoggerTest, IsEnabledFollowsTheRunTimeLevel) {
    LOG.SetLogLevel(LogLevel::kWarning);
    EXPECT_FALSE(LOG.IsEnabled(LogLevel::kDebug));
    EXPECT_FALSE(LOG.IsEnabled(LogLevel::kInfo));
    EXPECT_TRUE(LOG.IsEnabled(LogLevel::kWarning));
    EXPECT_TRUE(LOG.IsEnabled(LogLevel::kError));

    LOG.SetLogLevel(LogLevel::kDebug);
    EXPECT_TRUE(LOG.IsEnabled(LogLevel::kDebug));
}

TEST_F(LoggerTest, MacrosFormatAndFilterByRunTimeLevel) {
    auto handler = std::make_unique<CountingLogHandler>();
    auto* raw = handler.get();
    std::unique_ptr<LogHandler> previous = LOG.SetHandler(std::move(handler));

    LOG.SetLogLevel(LogLevel::kWarning);
    LOG_INFO("info %d", 1);
    LOG_DEBUG("debug %d", 2);
    EXPECT_EQ(raw->writes_, 0);

    LOG_WARNING("warning %s %u", "text", 3u);
    EXPECT_EQ(raw->writes_, 1);
    EXPECT_EQ(raw->last_message_, "warning text 3");
    EXPECT_EQ(raw->last_level_, LogLevel::kWarning);

    LOG_ERROR("no arguments");
    EXPECT_EQ(raw->writes_, 2);
    EXPECT_EQ(raw->last_message_, "no arguments");

    LOG.SetLogLevel(LogLevel::kDebug);
    LOG.SetHandler(std::move(previous));
}

/**
 * @brief A macro above the compile-time level writes nothing and does not
 * evaluate its arguments.
 */
TEST_F(LoggerTest, CompiledOutMacroWritesNothing) {
    auto handler = std::make_unique<CountingLogHandler>();
    auto* raw = handler.get();
    std::unique_ptr<LogHandler> previous = LOG.SetHandler(std::move(handler));
    LOG.SetLogLevel(LogLevel::kDebug);

    int evaluations = 0;
    LORAMESHER_LOG_CHECK_ONLY(LogLevel::kError, "value %d", ++evaluations);

    EXPECT_EQ(raw->writes_, 0);
    EXPECT_EQ(evaluations, 0);

    LOG.SetHandler(std::move(previous));
}

TEST_F(LoggerTest, DefaultLevelIsWarningAndStackMonitorFollowsTheLevel) {
    EXPECT_EQ(LORAMESHER_DEFAULT_LOG_LEVEL, 2);
#if LORAMESHER_LOG_LEVEL <= 1
    EXPECT_EQ(LORAMESHER_LOG_STACK_MONITOR, 1);
#else
    EXPECT_EQ(LORAMESHER_LOG_STACK_MONITOR, 0);
#endif
}