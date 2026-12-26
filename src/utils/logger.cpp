#include "logger.hpp"
#include <mutex>
#include "os/os_port.hpp"

namespace loramesher {

Logger::Logger() : logger_semaphore_(nullptr) {
#ifdef LORAMESHER_BUILD_ARDUINO
    handler_ = std::make_unique<SerialLogHandler>();
#else
    handler_ = std::make_unique<ConsoleLogHandler>();
#endif
}

void Logger::LogRaw(LogLevel level, const char* message) {
    if (!IsEnabled(level)) {
        return;
    }
    WriteLocked(level, message);
}

void Logger::Log(LogLevel level, const char* format, ...) {
    if (!IsEnabled(level)) {
        return;
    }
    va_list args;
    va_start(args, format);
    LogV(level, format, args);
    va_end(args);
}

void Logger::LogV(LogLevel level, const char* format, va_list args) {
    if (!IsEnabled(level)) {
        return;
    }
    char buffer[LOGGER_BUFFER_SIZE];
    vsnprintf(buffer, sizeof(buffer), format, args);
    WriteLocked(level, buffer);
}

void Logger::Debug(const char* format, ...) {
    if (!IsEnabled(LogLevel::kDebug)) {
        return;
    }
    va_list args;
    va_start(args, format);
    LogV(LogLevel::kDebug, format, args);
    va_end(args);
}

void Logger::Info(const char* format, ...) {
    if (!IsEnabled(LogLevel::kInfo)) {
        return;
    }
    va_list args;
    va_start(args, format);
    LogV(LogLevel::kInfo, format, args);
    va_end(args);
}

void Logger::Warning(const char* format, ...) {
    if (!IsEnabled(LogLevel::kWarning)) {
        return;
    }
    va_list args;
    va_start(args, format);
    LogV(LogLevel::kWarning, format, args);
    va_end(args);
}

void Logger::Error(const char* format, ...) {
    if (!IsEnabled(LogLevel::kError)) {
        return;
    }
    va_list args;
    va_start(args, format);
    LogV(LogLevel::kError, format, args);
    va_end(args);
}

void Logger::WriteLocked(LogLevel level, const char* message) {
    EnsureSemaphoreInitialized();

    if (!logger_semaphore_ ||
        !GetRTOS().TakeSystemSemaphore(logger_semaphore_, 100)) {
        return;
    }

#if LORAMESHER_HAS_EXCEPTIONS
    // A handler supplied by the application may throw: the semaphore is
    // given back on that path too.
    try {
        LogMessage(level, message);
    } catch (...) {
        GetRTOS().GiveSystemSemaphore(logger_semaphore_);
        return;
    }
#else
    LogMessage(level, message);
#endif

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

    if (IsEnabled(level) && handler_) {
        handler_->Write(level, GetRTOS().GetCurrentTaskNodeAddress(), message);
    }
}

void Logger::SetLogLevel(LogLevel level) {
    min_log_level_.store(level, std::memory_order_relaxed);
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
