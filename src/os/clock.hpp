/**
 * @file clock.hpp
 * @brief Time and random number sources used by the protocol services
 */
#pragma once

#include <cstdint>

namespace loramesher {
namespace os {

/**
 * @brief Source of the node's time
 *
 * The protocol services read time only through this interface, so a test or
 * a simulation can give them a clock of its own.
 */
class IClock {
   public:
    virtual ~IClock() = default;

    /**
     * @brief Current time of the node
     * @return Time in milliseconds; wraps around at 2^32
     */
    virtual uint32_t NowMs() const = 0;

    /**
     * @brief Time of a clock that keeps running through deep sleep
     *
     * Only differences between two readings are meaningful.
     *
     * @return Clock time in microseconds
     */
    virtual uint64_t PersistentUs() const = 0;

    /**
     * @brief Make NowMs() continue from @p now_ms at this instant
     *
     * @param now_ms Time the clock must read now
     */
    virtual void ContinueFrom(uint32_t now_ms) = 0;
};

/**
 * @brief Source of random numbers
 */
class IRandom {
   public:
    virtual ~IRandom() = default;

    /**
     * @brief Next random number
     * @return Uniformly distributed 32-bit value
     */
    virtual uint32_t Next() = 0;
};

/**
 * @brief Clock backed by the RTOS tick count of the running node
 */
class RtosClock : public IClock {
   public:
    uint32_t NowMs() const override;
    uint64_t PersistentUs() const override;
    void ContinueFrom(uint32_t now_ms) override;
};

/**
 * @brief Random numbers from the RTOS of the running node
 */
class RtosRandom : public IRandom {
   public:
    uint32_t Next() override;
};

}  // namespace os
}  // namespace loramesher
