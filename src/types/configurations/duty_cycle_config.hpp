/**
 * @file duty_cycle_config.hpp
 * @brief Reference period and limit of the transmit duty cycle ledger
 */
#pragma once

#include <cstdint>

namespace loramesher {

/**
 * @brief Settings of the duty cycle ledger
 *
 * The ledger measures the time on air of this node against @ref limit over a
 * sliding window of @ref window_ms. It reports only: no transmission is
 * blocked or delayed by these settings.
 */
struct DutyCycleConfig {
    /// Reference period of one hour, as used by the European sub-band rules
    static constexpr uint32_t kDefaultWindowMs = 3600000;
    /// 1 % of the reference period
    static constexpr float kDefaultLimit = 0.01f;
    /// Shortest accepted window (ms)
    static constexpr uint32_t kMinWindowMs = 1000;
    /// Longest accepted window (ms): one day
    static constexpr uint32_t kMaxWindowMs = 86400000;

    /// Length of the sliding window (ms)
    uint32_t window_ms = kDefaultWindowMs;
    /// Share of the window this node may spend transmitting, in (0, 1]
    float limit = kDefaultLimit;

    /**
     * @brief Whether the ledger accepts these settings
     *
     * @return true if the window and the limit are inside their ranges
     */
    constexpr bool IsValid() const {
        return window_ms >= kMinWindowMs && window_ms <= kMaxWindowMs &&
               limit > 0.0f && limit <= 1.0f;
    }
};

/**
 * @brief Reading of the duty cycle ledger
 */
struct DutyCycleStatus {
    /// Time on air of this node inside the window, rounded up (ms)
    uint32_t airtime_ms = 0;
    /// Time on air the limit allows inside one window (ms)
    uint32_t budget_ms = 0;
    /// Length of the sliding window (ms)
    uint32_t window_ms = 0;
    /// Configured limit as a share of the window (0.01 is 1 %)
    float limit = 0.0f;
    /// Airtime as a share of the window (0.01 is 1 %)
    float duty_cycle = 0.0f;
    /// Airtime as a share of the budget (1.0 means the limit is reached)
    float usage = 0.0f;
    /// Frames recorded since the ledger started
    uint32_t frames = 0;
    /// Discovery slot frames that waited for a later slot because of the
    /// limit, since the node started. A frame that waits through several
    /// slots counts once per slot. Filled in by LoraMesher.
    uint32_t held_frames = 0;
    /// True while discovery slot frames wait. Filled in by LoraMesher.
    bool holding = false;
};

}  // namespace loramesher
