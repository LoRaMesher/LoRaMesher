/**
 * @file task_watchdog_config.hpp
 * @brief Supervision of the library's tasks by the platform's task watchdog
 */
#pragma once

#include <algorithm>
#include <cstdint>

namespace loramesher {

/**
 * @brief Whether the library's long-lived tasks subscribe to the platform's
 * task watchdog
 *
 * Off by default. When enabled, the protocol task, the superframe task and
 * the radio event task subscribe to the task watchdog (ESP-IDF: esp_task_wdt)
 * and feed it once per pass of their own loop. A task that stops looping is
 * then reported by the platform, which by default panics and restarts.
 *
 * The library never changes the watchdog's timeout: the watchdog belongs to
 * the application and to every other component that uses it. The application
 * sets a timeout that is long enough (see RequiredTimeoutMs()) and states it
 * here. Start() fails when the stated timeout is too short.
 */
struct TaskWatchdogConfig {
    /// Whether the library tasks subscribe to the task watchdog
    bool enabled = false;

    /// Timeout the platform's task watchdog runs with, in milliseconds.
    /// 0 takes the value the SDK was built with
    /// (CONFIG_ESP_TASK_WDT_TIMEOUT_S on ESP-IDF).
    uint32_t platform_timeout_ms = 0;

    /// Added on top of the longest wait and the frame times
    static constexpr uint32_t kMarginMs = 1000;

    /// Longest wait of the radio event task for an interrupt while the
    /// switch is on
    static constexpr uint32_t kRadioEventWaitMs = 1000;

    /**
     * @brief Shortest watchdog timeout under which no healthy task trips
     *
     * The longest time a healthy task stays away from the top of its loop
     * is its longest wait plus the work that can follow it:
     * - the superframe task waits one slot at most,
     * - the radio event task waits kRadioEventWaitMs for an interrupt,
     * - the protocol task waits 100 ms and then handles one slot, which
     *   fits in a slot by design,
     * and each of them can then be held for one blocking transmission of a
     * full frame, during which the transmitting task does not return and
     * the radio is locked. A second full frame is allowed for a slot that
     * is handled late, and kMarginMs for scheduling.
     *
     * @param slot_duration_ms Duration of one slot of the live superframe
     * @param max_frame_time_on_air_ms Time on air of the largest frame
     * @return uint32_t Timeout in milliseconds
     */
    static constexpr uint32_t RequiredTimeoutMs(
        uint32_t slot_duration_ms, uint32_t max_frame_time_on_air_ms) {
        const uint64_t required = static_cast<uint64_t>(std::max(
                                      slot_duration_ms, kRadioEventWaitMs)) +
                                  2ULL * max_frame_time_on_air_ms + kMarginMs;
        return required > UINT32_MAX ? UINT32_MAX
                                     : static_cast<uint32_t>(required);
    }
};

}  // namespace loramesher
