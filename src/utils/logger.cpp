#include "logger.hpp"
#include <mutex>
#include "os/os_port.hpp"

#ifndef LORAMESHER_BUILD_ARDUINO
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <optional>
#include <string>

#include "utils/file_log_handler.hpp"
#endif

/// Minimum log level when LORAMESHER_LOG is unset (0 = debug ... 4 = none)
#ifndef LORAMESHER_RUNTIME_LOG_DEFAULT
#define LORAMESHER_RUNTIME_LOG_DEFAULT 0
#endif

namespace loramesher {

#ifndef LORAMESHER_BUILD_ARDUINO
namespace {

/**
 * @brief Parse a LORAMESHER_LOG value (case-insensitive)
 */
std::optional<LogLevel> ParseLogLevel(const char* text) {
    std::string name(text);
    for (char& c : name) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (name == "debug") {
        return LogLevel::kDebug;
    }
    if (name == "info") {
        return LogLevel::kInfo;
    }
    if (name == "warning") {
        return LogLevel::kWarning;
    }
    if (name == "error") {
        return LogLevel::kError;
    }
    if (name == "none") {
        return LogLevel::kNone;
    }
    return std::nullopt;
}

LogLevel LogLevelFromEnvironment() {
    static_assert(LORAMESHER_RUNTIME_LOG_DEFAULT >= 0 &&
                      LORAMESHER_RUNTIME_LOG_DEFAULT <= 4,
                  "LORAMESHER_RUNTIME_LOG_DEFAULT must be 0..4");
    const auto fallback = static_cast<LogLevel>(LORAMESHER_RUNTIME_LOG_DEFAULT);
    const char* text = std::getenv("LORAMESHER_LOG");
    if (text == nullptr || text[0] == '\0') {
        return fallback;
    }
    std::optional<LogLevel> level = ParseLogLevel(text);
    if (!level) {
        std::fprintf(stderr,
                     "LORAMESHER_LOG=%s is not one of debug, info, warning, "
                     "error, none; keeping the default\n",
                     text);
        return fallback;
    }
    return *level;
}

}  // namespace
#endif  // LORAMESHER_BUILD_ARDUINO

Logger::Logger() : logger_semaphore_(nullptr) {
#ifdef LORAMESHER_BUILD_ARDUINO
    handler_ = std::make_unique<SerialLogHandler>();
#else
    SetLogLevel(LogLevelFromEnvironment());
    const char* path = std::getenv("LORAMESHER_LOG_FILE");
    if (path != nullptr && path[0] != '\0') {
        try {
            handler_ = std::make_unique<FileLogHandler>(path, false, true);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "LORAMESHER_LOG_FILE: %s\n", e.what());
        }
    }
    if (!handler_) {
        handler_ = std::make_unique<ConsoleLogHandler>();
    }
#endif
}

void Logger::LogRaw(LogLevel level, const char* message) {
    if (level < min_log_level_.load(std::memory_order_relaxed)) {
        return;
    }
    EnsureSemaphoreInitialized();

    if (!logger_semaphore_ ||
        !GetRTOS().TakeSystemSemaphore(logger_semaphore_, 100)) {
        return;
    }

    try {
        LogMessage(level, message);
    } catch (...) {
        GetRTOS().GiveSystemSemaphore(logger_semaphore_);
        return;
    }

    GetRTOS().GiveSystemSemaphore(logger_semaphore_);
}

void Logger::Log(LogLevel level, const char* format, ...) {
    if (level < min_log_level_.load(std::memory_order_relaxed)) {
        return;
    }
    EnsureSemaphoreInitialized();

    char buffer[LOGGER_BUFFER_SIZE];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);

    if (!logger_semaphore_ ||
        !GetRTOS().TakeSystemSemaphore(logger_semaphore_, 100)) {
        return;
    }

    try {
        LogMessage(level, buffer);
    } catch (...) {
        GetRTOS().GiveSystemSemaphore(logger_semaphore_);
        return;
    }

    GetRTOS().GiveSystemSemaphore(logger_semaphore_);
}

void Logger::EnsureSemaphoreInitialized() {
    static std::once_flag flag;
    std::call_once(flag, [this] {
        if (!shutdown_requested_) {
            logger_semaphore_ = GetRTOS().CreateSystemSemaphore();
        }
    });
}

void Logger::LogMessage(LogLevel level, const char* message) {
    if (shutdown_requested_) {
        return;
    }

    if (level >= min_log_level_ && handler_) {
        handler_->Write(level, GetRTOS().GetCurrentTaskNodeAddress(), message);
    }
}

void Logger::SetLogLevel(LogLevel level) {
    min_log_level_.store(level, std::memory_order_relaxed);
}

LogLevel Logger::GetLogLevel() const {
    return min_log_level_.load(std::memory_order_relaxed);
}

std::unique_ptr<LogHandler> Logger::SetHandler(
    std::unique_ptr<LogHandler> handler) {
    EnsureSemaphoreInitialized();

    if (!logger_semaphore_ ||
        !GetRTOS().TakeSystemSemaphore(logger_semaphore_, 100)) {
        fprintf(stderr, "Logger::SetHandler: timeout acquiring semaphore\n");
        return nullptr;
    }
    std::unique_ptr<LogHandler> previous = std::move(handler_);
    handler_ = std::move(handler);
    GetRTOS().GiveSystemSemaphore(logger_semaphore_);
    return previous;
}

void Logger::Flush() {
    EnsureSemaphoreInitialized();

    if (logger_semaphore_ &&
        GetRTOS().TakeSystemSemaphore(logger_semaphore_, 100)) {
        if (handler_) {
            handler_->Flush();
        }
        GetRTOS().GiveSystemSemaphore(logger_semaphore_);
    }
}

Logger::~Logger() {
    shutdown_requested_ = true;

    // IMPORTANT: Do not delete the system semaphore during static destruction.
    // Deleting a potentially locked std::timed_mutex causes undefined behavior (SIGABRT).
    // This is intentional - the OS will reclaim this memory when the process exits.
    // This leak-by-design pattern is standard for global infrastructure objects.
    logger_semaphore_ = nullptr;
}

// Global logger instance
Logger LOG;

}  // namespace loramesher
