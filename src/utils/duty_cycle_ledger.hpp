/**
 * @file duty_cycle_ledger.hpp
 * @brief Sliding-window account of the time this node spends transmitting
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>

#include "types/configurations/duty_cycle_config.hpp"

namespace loramesher {
namespace utils {

/**
 * @brief Time on air used inside a sliding window, in fixed memory
 *
 * The window is divided into kBucketCount buckets of equal length. Every
 * recorded transmission adds its time on air to the bucket its start falls
 * in. The account covers the bucket in progress and the kBucketCount buckets
 * before it, so it always spans at least one whole window and at most one
 * window plus one bucket: the reported airtime is never below the airtime of
 * the last window, and exceeds it by at most what was sent in one bucket.
 *
 * Times are readings of a 32-bit millisecond tick counter. They are compared
 * through their signed difference, so the ledger stays correct when the
 * counter wraps, as long as consecutive calls are less than 2^31 ms apart. A
 * reading slightly older than the previous one is treated as the same instant.
 *
 * The ledger measures and reports. It never refuses a transmission.
 *
 * All methods may be called from any task. No memory is allocated.
 */
class DutyCycleLedger {
   public:
    /// Buckets the window is divided into
    static constexpr size_t kBucketCount = 60;

    /// Returned when a frame can never be sent within the limit
    static constexpr uint32_t kNever = UINT32_MAX;

    /**
     * @brief Create a ledger with the default window and limit
     */
    DutyCycleLedger() { ApplyLocked(DutyCycleConfig{}); }

    /**
     * @brief Create a ledger
     *
     * @param config Window and limit; replaced by the defaults when not valid
     */
    explicit DutyCycleLedger(const DutyCycleConfig& config) {
        ApplyLocked(config.IsValid() ? config : DutyCycleConfig{});
    }

    /**
     * @brief Set the window and the limit and forget the recorded airtime
     *
     * @param config Window and limit
     * @return true if applied; false (ledger unchanged) if @p config is not
     *         valid
     */
    bool Configure(const DutyCycleConfig& config) {
        if (!config.IsValid()) {
            return false;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        ApplyLocked(config);
        return true;
    }

    /**
     * @brief Forget the recorded airtime
     */
    void Reset() {
        std::lock_guard<std::mutex> lock(mutex_);
        ClearLocked();
    }

    /**
     * @brief Add one transmission to the account
     *
     * @param now_ms Tick count at the start of the transmission (ms)
     * @param airtime_us Time on air of the frame (microseconds)
     */
    void Record(uint32_t now_ms, uint32_t airtime_us) {
        std::lock_guard<std::mutex> lock(mutex_);
        AdvanceLocked(now_ms);
        uint32_t& bucket = buckets_[head_];
        const uint32_t room = UINT32_MAX - bucket;
        const uint32_t added = (airtime_us < room) ? airtime_us : room;
        bucket += added;
        used_us_ += added;
        ++frames_;
    }

    /**
     * @brief Time on air inside the window that ends at @p now_ms
     *
     * @param now_ms Current tick count (ms)
     * @return Airtime in microseconds
     */
    uint64_t GetAirtimeUs(uint32_t now_ms) {
        std::lock_guard<std::mutex> lock(mutex_);
        AdvanceLocked(now_ms);
        return used_us_;
    }

    /**
     * @brief Time until a frame of @p airtime_us fits inside the limit
     *
     * Assumes the node sends nothing else in the meantime.
     *
     * @param now_ms Current tick count (ms)
     * @param airtime_us Time on air of the frame (microseconds)
     * @return 0 if the frame fits now, otherwise the wait in milliseconds, or
     *         kNever if the frame alone exceeds the budget of a window
     */
    uint32_t GetTimeUntilAvailableMs(uint32_t now_ms, uint32_t airtime_us) {
        std::lock_guard<std::mutex> lock(mutex_);
        AdvanceLocked(now_ms);
        if (airtime_us > budget_us_) {
            return kNever;
        }
        if (used_us_ + airtime_us <= budget_us_) {
            return 0;
        }
        const uint64_t excess_us = used_us_ + airtime_us - budget_us_;

        // Buckets leave the account oldest first, one per bucket length
        const uint32_t into_bucket_ms = ElapsedLocked(now_ms);
        uint64_t released_us = 0;
        for (size_t age = 1; age <= kRingSize; ++age) {
            released_us += buckets_[(head_ + age) % kRingSize];
            if (released_us >= excess_us) {
                return static_cast<uint32_t>(age) * bucket_ms_ - into_bucket_ms;
            }
        }
        return kNever;
    }

    /// Time on air the limit allows inside one window (microseconds)
    uint64_t GetBudgetUs() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return budget_us_;
    }

    /// Length of the sliding window (ms)
    uint32_t GetWindowMs() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return window_ms_;
    }

    /// Length of one bucket (ms): the resolution of the window's old edge
    uint32_t GetBucketMs() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return bucket_ms_;
    }

    /// Configured limit as a share of the window, in parts per million
    uint32_t GetLimitPpm() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return limit_ppm_;
    }

    /// Transmissions recorded since the ledger was configured or reset
    uint32_t GetRecordedFrames() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return frames_;
    }

   private:
    /// The bucket in progress plus one whole window of buckets
    static constexpr size_t kRingSize = kBucketCount + 1;

    /// Adopt @p config, which must be valid, and clear the account
    void ApplyLocked(const DutyCycleConfig& config) {
        window_ms_ = config.window_ms;
        bucket_ms_ = (window_ms_ + kBucketCount - 1) / kBucketCount;
        limit_ppm_ = static_cast<uint32_t>(
            static_cast<double>(config.limit) * 1e6 + 0.5);
        if (limit_ppm_ == 0) {
            limit_ppm_ = 1;
        }
        budget_us_ = static_cast<uint64_t>(window_ms_) * limit_ppm_ / 1000u;
        ClearLocked();
    }

    void ClearLocked() {
        buckets_.fill(0);
        head_ = 0;
        used_us_ = 0;
        frames_ = 0;
        started_ = false;
    }

    /**
     * @brief Time since the bucket in progress began, 0 for an older reading
     *
     * A reading up to one window before the bucket began is an older
     * reading. Any other distance on the wrapping counter is time that
     * passed, so a ledger left alone for more than 2^31 ms still advances.
     */
    uint32_t ElapsedLocked(uint32_t now_ms) const {
        const uint32_t elapsed = now_ms - head_start_ms_;
        const uint32_t behind = head_start_ms_ - now_ms;
        return behind <= window_ms_ ? 0 : elapsed;
    }

    /// Move the bucket in progress to the one that contains @p now_ms
    void AdvanceLocked(uint32_t now_ms) {
        if (!started_) {
            // The first reading is the origin of the bucket grid
            started_ = true;
            head_start_ms_ = now_ms;
            return;
        }
        const uint32_t steps = ElapsedLocked(now_ms) / bucket_ms_;
        if (steps == 0) {
            return;
        }
        if (steps >= kRingSize) {
            buckets_.fill(0);
            used_us_ = 0;
        } else {
            for (uint32_t i = 0; i < steps; ++i) {
                head_ = (head_ + 1) % kRingSize;
                used_us_ -= buckets_[head_];
                buckets_[head_] = 0;
            }
        }
        head_start_ms_ += steps * bucket_ms_;
    }

    mutable std::mutex mutex_;
    /// Airtime per bucket (microseconds); head_ is the bucket in progress
    std::array<uint32_t, kRingSize> buckets_{};
    size_t head_ = 0;
    /// Tick count at which the bucket in progress began
    uint32_t head_start_ms_ = 0;
    /// False until the first reading of the clock
    bool started_ = false;
    /// Sum of all buckets (microseconds)
    uint64_t used_us_ = 0;
    uint32_t frames_ = 0;
    uint32_t window_ms_ = 0;
    uint32_t bucket_ms_ = 1;
    uint32_t limit_ppm_ = 0;
    uint64_t budget_us_ = 0;
};

}  // namespace utils
}  // namespace loramesher
