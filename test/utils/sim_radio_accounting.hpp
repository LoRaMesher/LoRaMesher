/**
 * @file sim_radio_accounting.hpp
 * @brief Per-node radio accounting of the desktop simulator
 *
 * Tracks, exactly in virtual time (microseconds), how long a node's radio
 * spends in each state, the energy this costs, its airtime against a
 * duty-cycle budget and the frames it sends and receives per message type.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <utility>
#include <vector>

#include "sim_channel.hpp"
#include "types/radio/radio_state.hpp"

namespace loramesher {
namespace test {
namespace sim {

/// Offset of the message type in a frame (after destination and source)
inline constexpr size_t kFrameTypeOffset = 4;

/**
 * @brief Message type byte of a frame, 0 if the frame is too short
 */
inline uint8_t FrameType(const std::vector<uint8_t>& frame) {
    return frame.size() > kFrameTypeOffset ? frame[kFrameTypeOffset] : 0;
}

/**
 * @brief Whether a message type carries application data (0x1x)
 */
inline bool IsDataFrameType(uint8_t type) {
    return (type & 0xF0) == 0x10;
}

/**
 * @brief Number of frames and their total size
 */
struct FrameCount {
    uint64_t frames = 0;
    uint64_t bytes = 0;

    FrameCount& operator+=(const FrameCount& other) {
        frames += other.frames;
        bytes += other.bytes;
        return *this;
    }
};

/**
 * @brief Snapshot of one node's radio accounting
 */
struct RadioStats {
    uint64_t observed_us = 0;            ///< Time covered by the accounting
    std::array<uint64_t, 6> state_us{};  ///< Indexed by radio::RadioState
    double energy_mah = 0.0;  ///< Radio and MCU charge over observed_us
    uint64_t airtime_us = 0;  ///< Sum of the time on air of sent frames
    /// Most airtime in any sliding duty-cycle window
    uint64_t max_sliding_window_airtime_us = 0;
    /// Most airtime in one fixed window (aligned on the accounting start)
    uint64_t max_fixed_window_airtime_us = 0;
    /// Frames at whose end the trailing window exceeded the budget
    uint64_t sliding_window_violations = 0;
    /// Fixed windows whose airtime exceeded the budget
    uint64_t fixed_window_violations = 0;
    /// Frames sent while the previous one was still on air; they start
    /// when it ends
    uint64_t queued_transmissions = 0;
    std::map<uint8_t, FrameCount> tx_by_type;
    std::map<uint8_t, FrameCount> rx_by_type;

    uint64_t TimeIn(radio::RadioState state) const {
        return state_us[static_cast<size_t>(state)];
    }

    /// Charge extrapolated to one day of the observed behaviour
    double EnergyMahPerDay() const {
        return observed_us == 0 ? 0.0
                                : energy_mah * 86'400'000'000.0 /
                                      static_cast<double>(observed_us);
    }

    /// Energy in millijoules at the model's supply voltage
    double EnergyMj(const EnergyModel& model) const {
        return energy_mah * 3.6 * model.supply_voltage_v * 1000.0;
    }

    /// Frames of data types (data == true) or of all other types
    FrameCount Tx(bool data) const { return Sum(tx_by_type, data); }

    FrameCount Rx(bool data) const { return Sum(rx_by_type, data); }

   private:
    static FrameCount Sum(const std::map<uint8_t, FrameCount>& by_type,
                          bool data) {
        FrameCount total;
        for (const auto& [type, count] : by_type) {
            if (IsDataFrameType(type) == data) {
                total += count;
            }
        }
        return total;
    }
};

/**
 * @brief Radio state timeline, energy, airtime and frame counters of a node
 *
 * A transmission occupies the radio for its whole time on air: state changes
 * requested meanwhile take effect when it ends (the simulated Send() returns
 * at once, a real radio returns after the frame). A frame sent while another
 * is on air starts when that one ends. Requesting the current state again
 * changes nothing.
 */
class RadioAccounting {
   public:
    using RadioState = radio::RadioState;

    RadioAccounting() = default;

    /**
     * @param now_us Start of the accounting
     * @param state Radio state at that time
     */
    RadioAccounting(uint64_t now_us, RadioState state)
        : state_(state), since_us_(now_us), origin_us_(now_us) {
        transitions_.emplace_back(now_us, state);
    }

    /**
     * @brief Radio entered @p state at @p now_us (deferred while on air)
     */
    void SetState(uint64_t now_us, RadioState state) {
        Settle(now_us);
        if (tx_until_us_ > now_us) {
            state_after_tx_ = state;
            return;
        }
        Enter(now_us, state);
    }

    /**
     * @brief Record a frame handed to the radio at @p now_us
     *
     * @return Time at which the frame starts on air
     */
    uint64_t StartTransmission(uint64_t now_us, uint64_t toa_us,
                               const std::vector<uint8_t>& frame,
                               const ChannelModel& model) {
        Settle(now_us);
        uint64_t start_us = now_us;
        if (tx_until_us_ > now_us) {
            start_us = tx_until_us_;
            ++queued_transmissions_;
        } else {
            state_after_tx_ = state_;
            Enter(now_us, RadioState::kTransmit);
        }
        tx_until_us_ = start_us + toa_us;

        FrameCount& count = tx_by_type_[FrameType(frame)];
        ++count.frames;
        count.bytes += frame.size();
        airtime_us_ += toa_us;
        RecordSlidingWindow(start_us, tx_until_us_, model);
        RecordFixedWindows(start_us, tx_until_us_, model);
        return start_us;
    }

    /**
     * @brief Record a frame accepted by the radio
     */
    void RecordReception(const std::vector<uint8_t>& frame) {
        FrameCount& count = rx_by_type_[FrameType(frame)];
        ++count.frames;
        count.bytes += frame.size();
    }

    /**
     * @brief Apply a transmission end that is due by @p now_us
     */
    void Settle(uint64_t now_us) {
        if (tx_until_us_ != 0 && tx_until_us_ <= now_us) {
            const uint64_t end = tx_until_us_;
            tx_until_us_ = 0;
            Enter(end, state_after_tx_);
        }
    }

    /**
     * @brief Whether the radio stayed in @p state over [start_us, end_us)
     *
     * Call Settle() first. Times before the accounting started count as not
     * in the state.
     */
    bool InStateThroughout(RadioState state, uint64_t start_us,
                           uint64_t end_us) const {
        bool known = false;
        RadioState at_start = RadioState::kSleep;
        for (const auto& [time, entered] : transitions_) {
            if (time <= start_us) {
                known = true;
                at_start = entered;
            } else if (time < end_us) {
                return false;
            } else {
                break;
            }
        }
        return known && at_start == state;
    }

    /**
     * @brief Whether the radio was in @p state at any time in
     * [start_us, end_us)
     *
     * Call Settle() first.
     */
    bool InStateDuring(RadioState state, uint64_t start_us,
                       uint64_t end_us) const {
        std::optional<RadioState> at_start;
        for (const auto& [time, entered] : transitions_) {
            if (time <= start_us) {
                at_start = entered;
            } else if (time < end_us) {
                if (entered == state) {
                    return true;
                }
            } else {
                break;
            }
        }
        return at_start == state;
    }

    /**
     * @brief Forget state transitions no query will look at
     *
     * Keeps the last transition at or before @p before_us.
     */
    void Prune(uint64_t before_us) {
        while (transitions_.size() >= 2 && transitions_[1].first <= before_us) {
            transitions_.pop_front();
        }
    }

    /**
     * @brief Restart the counters at @p now_us, keeping the radio state
     */
    void Reset(uint64_t now_us) {
        Settle(now_us);
        state_us_.fill(0);
        since_us_ = now_us;
        origin_us_ = now_us;
        airtime_us_ = 0;
        window_frames_.clear();
        window_sum_us_ = 0;
        max_sliding_us_ = 0;
        sliding_violations_ = 0;
        fixed_window_index_ = 0;
        fixed_window_sum_us_ = 0;
        max_fixed_us_ = 0;
        fixed_violations_ = 0;
        queued_transmissions_ = 0;
        tx_by_type_.clear();
        rx_by_type_.clear();
    }

    /**
     * @brief Counters up to @p now_us
     */
    RadioStats Snapshot(uint64_t now_us, const ChannelModel& model) {
        Settle(now_us);
        RadioStats stats;
        stats.state_us = state_us_;
        if (now_us > since_us_) {
            stats.state_us[static_cast<size_t>(state_)] += now_us - since_us_;
        }
        stats.observed_us = now_us > origin_us_ ? now_us - origin_us_ : 0;
        const EnergyModel& energy = model.energy;
        double charge_ma_us =
            energy.mcu_current_ma * static_cast<double>(stats.observed_us);
        for (size_t i = 0; i < stats.state_us.size(); ++i) {
            charge_ma_us += CurrentMa(static_cast<RadioState>(i), energy) *
                            static_cast<double>(stats.state_us[i]);
        }
        stats.energy_mah = charge_ma_us / 3'600'000'000.0;
        stats.airtime_us = airtime_us_;
        stats.max_sliding_window_airtime_us = max_sliding_us_;
        stats.sliding_window_violations = sliding_violations_;
        stats.max_fixed_window_airtime_us =
            std::max(max_fixed_us_, fixed_window_sum_us_);
        stats.fixed_window_violations =
            fixed_violations_ +
            (fixed_window_sum_us_ > model.DutyCycleBudgetUs() ? 1 : 0);
        stats.queued_transmissions = queued_transmissions_;
        stats.tx_by_type = tx_by_type_;
        stats.rx_by_type = rx_by_type_;
        return stats;
    }

    /**
     * @brief Supply current of the radio in @p state
     */
    static double CurrentMa(RadioState state, const EnergyModel& energy) {
        switch (state) {
            case RadioState::kTransmit:
                return energy.tx_current_ma;
            case RadioState::kReceive:
            case RadioState::kCad:
                return energy.rx_current_ma;
            case RadioState::kSleep:
                return energy.sleep_current_ma;
            case RadioState::kIdle:
            case RadioState::kError:
                return energy.idle_current_ma;
        }
        return energy.idle_current_ma;
    }

   private:
    void Enter(uint64_t time_us, RadioState state) {
        if (state == state_) {
            return;
        }
        if (time_us > since_us_) {
            state_us_[static_cast<size_t>(state_)] += time_us - since_us_;
        }
        state_ = state;
        since_us_ = std::max(since_us_, time_us);
        transitions_.emplace_back(time_us, state);
    }

    /**
     * @brief Airtime in the window ending with the frame [start, end)
     *
     * The most airtime in any sliding window is reached by a window that ends
     * with a frame (frames shorter than the window), so checking each frame
     * end gives the exact maximum.
     */
    void RecordSlidingWindow(uint64_t start_us, uint64_t end_us,
                             const ChannelModel& model) {
        const uint64_t window = model.duty_cycle_window_us;
        window_frames_.emplace_back(start_us, end_us);
        window_sum_us_ += end_us - start_us;
        const uint64_t window_start = end_us > window ? end_us - window : 0;
        while (!window_frames_.empty() &&
               window_frames_.front().second <= window_start) {
            window_sum_us_ -=
                window_frames_.front().second - window_frames_.front().first;
            window_frames_.pop_front();
        }
        uint64_t in_window = window_sum_us_;
        if (!window_frames_.empty() &&
            window_frames_.front().first < window_start) {
            in_window -= window_start - window_frames_.front().first;
        }
        max_sliding_us_ = std::max(max_sliding_us_, in_window);
        if (in_window > model.DutyCycleBudgetUs()) {
            ++sliding_violations_;
        }
    }

    void RecordFixedWindows(uint64_t start_us, uint64_t end_us,
                            const ChannelModel& model) {
        const uint64_t window = model.duty_cycle_window_us;
        while (start_us < end_us) {
            const uint64_t index = (start_us - origin_us_) / window;
            const uint64_t boundary = origin_us_ + (index + 1) * window;
            const uint64_t part = std::min(end_us, boundary) - start_us;
            if (index != fixed_window_index_) {
                max_fixed_us_ = std::max(max_fixed_us_, fixed_window_sum_us_);
                if (fixed_window_sum_us_ > model.DutyCycleBudgetUs()) {
                    ++fixed_violations_;
                }
                fixed_window_index_ = index;
                fixed_window_sum_us_ = 0;
            }
            fixed_window_sum_us_ += part;
            start_us += part;
        }
    }

    RadioState state_ = RadioState::kIdle;
    uint64_t since_us_ = 0;
    uint64_t origin_us_ = 0;
    /// End of the frame on air, 0 when not transmitting
    uint64_t tx_until_us_ = 0;
    RadioState state_after_tx_ = RadioState::kIdle;
    std::array<uint64_t, 6> state_us_{};
    /// (time, state entered), oldest first
    std::deque<std::pair<uint64_t, RadioState>> transitions_;

    uint64_t airtime_us_ = 0;
    std::deque<std::pair<uint64_t, uint64_t>> window_frames_;
    uint64_t window_sum_us_ = 0;
    uint64_t max_sliding_us_ = 0;
    uint64_t sliding_violations_ = 0;
    uint64_t fixed_window_index_ = 0;
    uint64_t fixed_window_sum_us_ = 0;
    uint64_t max_fixed_us_ = 0;
    uint64_t fixed_violations_ = 0;
    uint64_t queued_transmissions_ = 0;
    std::map<uint8_t, FrameCount> tx_by_type_;
    std::map<uint8_t, FrameCount> rx_by_type_;
};

}  // namespace sim
}  // namespace test
}  // namespace loramesher
