/**
 * @file timing_renewal_schedule.hpp
 * @brief When a member sends the requests that renew its timing budget
 */

#pragma once

#include <cstdint>

#include "protocols/lora_mesh/services/subslot_scheduler.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {

/**
 * @brief Superframes in which a member asks for a new timing proof
 *
 * Members that joined in the same superframe use up their timing budget in
 * the same superframe, and all of them send in the first discovery slot
 * after the beacon that says so. Each member therefore waits a number of
 * superframes of its own before its first request and before each
 * repetition, drawn from its address and its tick counter, so two requests
 * that met on the air do not meet again every time.
 *
 * One call of RequestNow() per superframe while the renewal is due.
 */
class TimingRenewalSchedule {
   public:
    /// Least superframes between two requests of one renewal: a request and
    /// its answer cross a multi-hop network in that time
    static constexpr uint8_t kRetrySuperframes = 4;
    /// Superframes after a request in which the node does not sleep
    static constexpr uint8_t kAwakeSuperframes = 2;
    /// Number of different waits a member can draw before its first
    /// request. The renewal falls due with a quarter of the budget left,
    /// and the smallest budget a configuration may have is 16 superframes:
    /// the wait leaves most of those four for the answer.
    static constexpr uint8_t kFirstSpreadSuperframes = 2;
    /// Number of different waits a member can draw before a repetition
    static constexpr uint8_t kRetrySpreadSuperframes = 4;

    /// The wait a member draws, 0 to @p spread - 1
    static uint8_t Spread(uint16_t address, uint32_t seed, uint8_t spread) {
        return static_cast<uint8_t>(
            SubslotScheduler::MixAddressFrame(address, seed) % spread);
    }

    /**
     * @brief Counts one superframe in which the renewal is due
     *
     * @param address The node's address
     * @param seed A number that differs between nodes and calls (the tick)
     * @return true when a request is to be sent in this superframe
     */
    bool RequestNow(uint16_t address, uint32_t seed) {
        if (!due_) {
            due_ = true;
            wait_ = Spread(address, seed, kFirstSpreadSuperframes);
        }
        if (awake_ > 0) {
            --awake_;
        }
        if (wait_ > 0) {
            --wait_;
            return false;
        }
        return true;
    }

    /// A request went to the queue: the next one waits
    void RequestSent(uint16_t address, uint32_t seed) {
        pending_ = true;
        awake_ = kAwakeSuperframes;
        wait_ = static_cast<uint8_t>(
            kRetrySuperframes - 1 +
            Spread(address, seed, kRetrySpreadSuperframes));
    }

    /// The renewal is no longer due, or its answer came
    void Reset() { *this = TimingRenewalSchedule{}; }

    /// A request is waiting for its answer
    bool pending() const { return pending_; }

    /// The answer to the last request can still come: the node stays awake
    /// for it, because the answer is timed on the tick counter
    bool StayAwake() const { return pending_ && awake_ > 0; }

   private:
    bool due_ = false;
    bool pending_ = false;
    uint8_t wait_ = 0;   ///< Superframes until the next request
    uint8_t awake_ = 0;  ///< Superframes the node still stays awake
};

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
