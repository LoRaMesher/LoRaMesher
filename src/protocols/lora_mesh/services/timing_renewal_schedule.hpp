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
 * after the beacon that says so. The first request leaves in the
 * superframe that is the turn of the node (security::IsRenewalTurn), which
 * the caller checks. A
 * request that got no answer is repeated after a number of superframes
 * that each member draws from its address and from how many requests it
 * has sent, so two requests that met on the air do not meet again every
 * time.
 *
 * One call of RequestNow() per superframe from the first request on, and
 * in the superframe of the first request.
 */
class TimingRenewalSchedule {
   public:
    /// Least superframes between two requests of one renewal: a request and
    /// its answer cross a multi-hop network in that time
    static constexpr uint8_t kRetrySuperframes = 4;
    /// Superframes after a request in which the node does not sleep
    static constexpr uint8_t kAwakeSuperframes = 2;
    /// Number of different waits a member can draw before a repetition
    static constexpr uint8_t kRetrySpreadSuperframes = 4;

    /**
     * @brief Superframes a member adds to kRetrySuperframes before it
     * repeats a request
     *
     * @param address The node's address
     * @param requests_sent Requests the node sent before the one that is
     *        waiting, since it started
     * @return 0 to kRetrySpreadSuperframes - 1
     */
    static uint8_t RetrySpread(uint16_t address, uint32_t requests_sent) {
        return static_cast<uint8_t>(
            SubslotScheduler::MixAddressFrame(address, requests_sent) %
            kRetrySpreadSuperframes);
    }

    /**
     * @brief Counts one superframe in which the renewal is due
     *
     * @return true when a request is to be sent in this superframe
     */
    bool RequestNow() {
        if (awake_ > 0) {
            --awake_;
        }
        if (pending_ && wait_ > 0) {
            --wait_;
            return false;
        }
        return true;
    }

    /// A request of the node at @p address went to the queue: the next one
    /// waits
    void RequestSent(uint16_t address) {
        pending_ = true;
        awake_ = kAwakeSuperframes;
        wait_ = static_cast<uint8_t>(kRetrySuperframes - 1 +
                                     RetrySpread(address, requests_sent_));
        ++requests_sent_;
    }

    /// The renewal is no longer due, or its answer came
    void Reset() {
        pending_ = false;
        wait_ = 0;
        awake_ = 0;
    }

    /// A request is waiting for its answer
    bool pending() const { return pending_; }

    /// The answer to the last request can still come: the node stays awake
    /// for it, because the answer is timed on the tick counter
    bool StayAwake() const { return pending_ && awake_ > 0; }

   private:
    bool pending_ = false;
    uint8_t wait_ = 0;            ///< Superframes until the next request
    uint8_t awake_ = 0;           ///< Superframes the node still stays awake
    uint32_t requests_sent_ = 0;  ///< Requests since the node started
};

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
