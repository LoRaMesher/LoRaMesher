/**
 * @file test/utils/log_capture.hpp
 * @brief Collects the log lines written while it is alive
 */
#pragma once

#include <algorithm>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "utils/logger.hpp"

namespace loramesher {
namespace test {

/**
 * @brief Replaces the log handler for its lifetime and keeps every message
 *
 * The handler that was installed before is put back by the destructor, and
 * the run-time level returns to DEBUG, the level of a new logger.
 */
class LogCapture {
   public:
    explicit LogCapture(LogLevel level = LogLevel::kInfo)
        : lines_(std::make_shared<Lines>()) {
        previous_ = LOG.SetHandler(std::make_unique<Handler>(lines_));
        LOG.SetLogLevel(level);
    }

    ~LogCapture() {
        LOG.SetHandler(std::move(previous_));
        LOG.SetLogLevel(LogLevel::kDebug);
    }

    LogCapture(const LogCapture&) = delete;
    LogCapture& operator=(const LogCapture&) = delete;

    /// Messages that start with @p prefix, in the order they were written.
    std::vector<std::string> StartingWith(const std::string& prefix) const {
        std::lock_guard<std::mutex> lock(lines_->mutex);
        std::vector<std::string> found;
        for (const std::string& line : lines_->text) {
            if (line.rfind(prefix, 0) == 0) {
                found.push_back(line);
            }
        }
        return found;
    }

    /// Number of messages that start with @p prefix.
    size_t Count(const std::string& prefix) const {
        return StartingWith(prefix).size();
    }

    /// Forget what was collected so far.
    void Clear() {
        std::lock_guard<std::mutex> lock(lines_->mutex);
        lines_->text.clear();
    }

   private:
    struct Lines {
        std::mutex mutex;
        std::vector<std::string> text;
    };

    class Handler : public LogHandler {
       public:
        explicit Handler(std::shared_ptr<Lines> lines)
            : lines_(std::move(lines)) {}

        void Write(LogLevel /*level*/, const char* /*node_addr*/,
                   const char* message) override {
            std::lock_guard<std::mutex> lock(lines_->mutex);
            lines_->text.emplace_back(message != nullptr ? message : "");
        }

        void Flush() override {}

       private:
        std::shared_ptr<Lines> lines_;
    };

    std::shared_ptr<Lines> lines_;
    std::unique_ptr<LogHandler> previous_;
};

}  // namespace test
}  // namespace loramesher
