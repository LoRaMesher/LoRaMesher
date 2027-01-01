// utils/logger.hpp
#pragma once

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cstdarg>
#include <cstring>
#include <memory>

#include "config/system_config.hpp"
#include "os/rtos.hpp"

#ifndef LORAMESHER_BUILD_ARDUINO
#include <ctime>
#include <iostream>
#endif

// Marks a member function as printf-like so the compiler checks each format
// string against its arguments. Indices count the implicit object as 1.
#if defined(__GNUC__) || defined(__clang__)
#define LORAMESHER_PRINTF_FORMAT(format_index, first_arg_index) \
    __attribute__((format(printf, format_index, first_arg_index)))
#else
#define LORAMESHER_PRINTF_FORMAT(format_index, first_arg_index)
#endif

namespace loramesher {

#ifndef LOGGER_DISABLE_COLORS

/**
 * @brief ANSI color codes for terminal output
 */
struct Colors {
    static constexpr const char* kReset = "\033[0m\r";
    static constexpr const char* kRed = "\033[31m";
    static constexpr const char* kGreen = "\033[32m";
    static constexpr const char* kYellow = "\033[33m";
    static constexpr const char* kBlue = "\033[34m";
    static constexpr const char* kMagenta = "\033[35m";
    static constexpr const char* kCyan = "\033[36m";
    static constexpr const char* kWhite = "\033[37m";
};

#endif  // LOGGER_DISABLE_COLORS

/**
 * @brief Enumeration for different logging levels.
 */
enum class LogLevel { kDebug, kInfo, kWarning, kError };

/**
 * @brief Abstract interface for log output handlers.
 */
class LogHandler {
   public:
    virtual ~LogHandler() = default;

    /**
     * @brief Write a log message.
     * @param level The severity level of the message.
     * @param node_addr Node address prefix (empty string if none).
     * @param message The message to be logged.
     */
    virtual void Write(LogLevel level, const char* node_addr,
                       const char* message) = 0;

    /**
     * @brief Flushes any buffered log messages.
     * 
     * This ensures all pending log messages are written to the output device.
     */
    virtual void Flush() = 0;

   protected:
#ifndef LOGGER_DISABLE_COLORS
    /**
     * @brief Get color code for log level
     * @param level Log level
     * @return Color code string
     */
    const char* GetColorForLevel(LogLevel level) const {
        switch (level) {
            case LogLevel::kDebug:
                return Colors::kCyan;
            case LogLevel::kInfo:
                return Colors::kGreen;
            case LogLevel::kWarning:
                return Colors::kYellow;
            case LogLevel::kError:
                return Colors::kRed;
            default:
                return Colors::kWhite;
        }
    }
#endif  // LOGGER_DISABLE_COLORS
};

#ifdef LORAMESHER_BUILD_ARDUINO
/**
 * @brief Arduino-specific Serial output handler implementation.
 */
class SerialLogHandler : public LogHandler {
   public:
    /**
     * @brief Constructor that initializes Serial if not already done
     * @param baud_rate The baud rate for Serial communication
     */
    explicit SerialLogHandler(unsigned long baud_rate = 115200) {
        if (!Serial) {
            Serial.begin(baud_rate);
        }
    }

    void Write(LogLevel level, const char* node_addr,
               const char* message) override {
        const char* level_str;
        switch (level) {
            case LogLevel::kDebug:
                level_str = "DEBUG";
                break;
            case LogLevel::kInfo:
                level_str = "INFO";
                break;
            case LogLevel::kWarning:
                level_str = "WARNING";
                break;
            case LogLevel::kError:
                level_str = "ERROR";
                break;
            default:
                level_str = "UNKNOWN";
                break;
        }

        // The whole line goes to the port in one write, so text that another
        // task prints with its own single write cannot land inside it.
        size_t length = 0;
#ifndef LOGGER_DISABLE_COLORS
        length = Append(length, GetColorForLevel(level));
#endif
        length = Append(length, "[");
        length = Append(length, level_str);
        length = Append(length, "] ");
        if (node_addr[0] != '\0') {
            length = Append(length, "[");
            length = Append(length, node_addr);
            length = Append(length, "] ");
        }

        // A message longer than the buffer continues in further writes
        size_t remaining = std::strlen(message);
        while (remaining > kLineBufferSize - kLineEndReserve - length) {
            const size_t chunk = kLineBufferSize - kLineEndReserve - length;
            std::memcpy(line_ + length, message, chunk);
            Serial.write(reinterpret_cast<const uint8_t*>(line_),
                         length + chunk);
            message += chunk;
            remaining -= chunk;
            length = 0;
        }
        std::memcpy(line_ + length, message, remaining);
        length += remaining;
#ifndef LOGGER_DISABLE_COLORS
        length = Append(length, Colors::kReset);
#endif
        length = Append(length, "\r\n");
        Serial.write(reinterpret_cast<const uint8_t*>(line_), length);
    }

    void Flush() override {
        Serial.flush();  // This waits for TX buffer to be empty
    }

   private:
    /// Holds a routing log line, the longest the library writes, with its
    /// prefix, in one piece.
    static constexpr size_t kLineBufferSize = 704;
    /// Room kept for the colour reset and the line end.
    static constexpr size_t kLineEndReserve = 8;

    /// Copies @p text to line_ at @p length and returns the new length. Text
    /// that does not fit is cut.
    size_t Append(size_t length, const char* text) {
        const size_t size =
            std::min(std::strlen(text), kLineBufferSize - length);
        std::memcpy(line_ + length, text, size);
        return length + size;
    }

    /// The line being written. Write() runs under the logger lock.
    char line_[kLineBufferSize];
};

#else
/**
 * @brief Native console output handler implementation.
 */
class ConsoleLogHandler : public LogHandler {
   public:
    void Write(LogLevel level, const char* node_addr,
               const char* message) override {
        const char* level_str;
        switch (level) {
            case LogLevel::kDebug:
                level_str = "DEBUG";
                break;
            case LogLevel::kInfo:
                level_str = "INFO";
                break;
            case LogLevel::kWarning:
                level_str = "WARNING";
                break;
            case LogLevel::kError:
                level_str = "ERROR";
                break;
            default:
                level_str = "UNKNOWN";
                break;
        }

#ifndef LOGGER_DISABLE_COLORS
        const char* color = GetColorForLevel(level);
        std::cout << color << " [" << level_str << "] ";
        if (node_addr[0] != '\0')
            std::cout << "[" << node_addr << "] ";
        std::cout << message << Colors::kReset << std::endl;
#else
        std::cout << " [" << level_str << "] ";
        if (node_addr[0] != '\0')
            std::cout << "[" << node_addr << "] ";
        std::cout << message << std::endl;
#endif
    }

    void Flush() override { std::cout.flush(); }
};
#endif

/**
 * @brief Main logger class providing logging functionality.
 * 
 * This class implements a configurable logging system that can be used
 * across the library. It supports different log levels and custom handlers.
 */
class Logger {
   public:
    Logger();

    /**
     * @brief Destructor for Logger
     *
     * NOTE: This destructor intentionally does NOT delete the system semaphore
     * to avoid undefined behavior during static destruction. Deleting a locked
     * std::timed_mutex causes SIGABRT. This is a leak-by-design pattern that is
     * standard for global infrastructure objects. The OS reclaims this memory
     * when the process exits.
     */
    ~Logger();

    /**
     * @brief Set the minimum log level to be processed.
     * @param level The minimum log level.
     */
    void SetLogLevel(LogLevel level);

    /**
     * @brief Whether a message of @p level passes the run-time level.
     *
     * Lets a caller skip the work of preparing text that would be dropped.
     *
     * @param level The severity level to test.
     * @return true if a message of that level would be written.
     */
    bool IsEnabled(LogLevel level) const {
        return level >= min_log_level_.load(std::memory_order_relaxed);
    }

    /**
     * @brief Set a custom log handler.
     *
     * @param handler Unique pointer to the log handler implementation.
     * @return The handler it replaces, so the caller decides when it is
     *         destroyed; null if none was set or the logger lock could not be
     *         taken (in which case @p handler is discarded).
     */
    std::unique_ptr<LogHandler> SetHandler(std::unique_ptr<LogHandler> handler);

    /**
     * @brief Log a pre-formatted message (bypasses vsnprintf buffer limit).
     * @param level The severity level of the message.
     * @param message The null-terminated message to log.
     * @thread_safety Thread-safe
     */
    void LogRaw(LogLevel level, const char* message);

    /**
     * @brief Log a formatted message with the specified level.
     *
     * The run-time level is tested first: a message below it returns before
     * any formatting and without taking the logger lock.
     *
     * @param level The severity level of the message.
     * @param format The printf-style format string.
     * @param ... Variable arguments for formatting.
     * @thread_safety Thread-safe
     */
    void Log(LogLevel level, const char* format, ...)
        LORAMESHER_PRINTF_FORMAT(3, 4);

    /**
     * @brief Log a formatted message from an argument list.
     * @param level The severity level of the message.
     * @param format The printf-style format string.
     * @param args Arguments for formatting.
     * @thread_safety Thread-safe
     */
    void LogV(LogLevel level, const char* format, va_list args)
        LORAMESHER_PRINTF_FORMAT(3, 0);

    /**
     * @brief Flushes all pending log messages.
     * 
     * This method ensures that all buffered log messages are written to 
     * the output device before returning. It's particularly useful before 
     * system resets or critical operations.
     * 
     * @thread_safety Thread-safe
     */
    void Flush();

    // Convenience methods for different log levels with formatting
    void Debug(const char* format, ...) LORAMESHER_PRINTF_FORMAT(2, 3);
    void Info(const char* format, ...) LORAMESHER_PRINTF_FORMAT(2, 3);
    void Warning(const char* format, ...) LORAMESHER_PRINTF_FORMAT(2, 3);
    void Error(const char* format, ...) LORAMESHER_PRINTF_FORMAT(2, 3);

    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;

   private:
    std::atomic<LogLevel> min_log_level_{LogLevel::kDebug};
    std::unique_ptr<LogHandler> handler_;
    // Mutex with priority inheritance, from the RTOS abstraction
    os::SemaphoreHandle_t logger_semaphore_;
    // Shutdown flag to prevent logging during destruction (atomic for thread safety)
    std::atomic<bool> shutdown_requested_{false};

    void LogMessage(LogLevel level, const char* message);
    void WriteLocked(LogLevel level, const char* message);
    void EnsureSemaphoreInitialized();
};

/**
 * @brief Global logger instance
 */
extern Logger LOG;

// Convenience macros for logging with format strings
// NOTE: Using ##__VA_ARGS__ (GNU extension) instead of C++20 __VA_OPT__(,)
// for compatibility with cppcheck < 2.14. The ##__VA_ARGS__ token-paste removes
// the trailing comma when no arguments are provided, which is functionally
// identical to __VA_OPT__(,). This is supported by GCC, Clang, and MSVC.
// The resulting -Wgnu-zero-variadic-macro-arguments warning is suppressed in
// CMakeLists.txt when building with Clang.
// See: https://github.com/danmar/simplecpp/issues/191
//
// Every macro goes straight to Logger::Log, which carries the printf format
// attribute, so the compiler checks the format string of each call. A macro
// above the compile-time level keeps that check in a branch that is never
// taken: the call and its format string are not part of the binary.
#define LORAMESHER_LOG_CALL(level, fmt, ...) \
    loramesher::LOG.Log(level, fmt, ##__VA_ARGS__)
#define LORAMESHER_LOG_CHECK_ONLY(level, fmt, ...)          \
    do {                                                    \
        if (false) {                                        \
            LORAMESHER_LOG_CALL(level, fmt, ##__VA_ARGS__); \
        }                                                   \
    } while (0)

#if LORAMESHER_LOG_LEVEL <= 0
#define LOG_DEBUG(fmt, ...) \
    LORAMESHER_LOG_CALL(loramesher::LogLevel::kDebug, fmt, ##__VA_ARGS__)
#else
#define LOG_DEBUG(fmt, ...) \
    LORAMESHER_LOG_CHECK_ONLY(loramesher::LogLevel::kDebug, fmt, ##__VA_ARGS__)
#endif

#if LORAMESHER_LOG_LEVEL <= 1
#define LOG_INFO(fmt, ...) \
    LORAMESHER_LOG_CALL(loramesher::LogLevel::kInfo, fmt, ##__VA_ARGS__)
#else
#define LOG_INFO(fmt, ...) \
    LORAMESHER_LOG_CHECK_ONLY(loramesher::LogLevel::kInfo, fmt, ##__VA_ARGS__)
#endif

#if LORAMESHER_LOG_LEVEL <= 2
#define LOG_WARNING(fmt, ...) \
    LORAMESHER_LOG_CALL(loramesher::LogLevel::kWarning, fmt, ##__VA_ARGS__)
#else
#define LOG_WARNING(fmt, ...)                                      \
    LORAMESHER_LOG_CHECK_ONLY(loramesher::LogLevel::kWarning, fmt, \
                              ##__VA_ARGS__)
#endif

#if LORAMESHER_LOG_LEVEL <= 3
#define LOG_ERROR(fmt, ...) \
    LORAMESHER_LOG_CALL(loramesher::LogLevel::kError, fmt, ##__VA_ARGS__)
#else
#define LOG_ERROR(fmt, ...) \
    LORAMESHER_LOG_CHECK_ONLY(loramesher::LogLevel::kError, fmt, ##__VA_ARGS__)
#endif

#define LOG_FLUSH() loramesher::LOG.Flush()

}  // namespace loramesher