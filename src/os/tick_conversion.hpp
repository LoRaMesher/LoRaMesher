/**
 * @file src/os/tick_conversion.hpp
 * @brief Conversion of a time in milliseconds to ticks of the RTOS
 */
#pragma once

#include <cstdint>

namespace loramesher {
namespace os {

/**
 * @brief Ticks that last at least a number of milliseconds
 *
 * Rounds up, so that a wait of the returned ticks is not shorter than
 * @p ms: a wait of less than one tick is one tick, not zero.
 *
 * @param ms Time in milliseconds
 * @param tick_rate_hz Ticks of the RTOS per second
 * @return uint32_t Ticks, at most UINT32_MAX - 1
 */
constexpr uint32_t MsToTicksRoundedUp(uint32_t ms, uint32_t tick_rate_hz) {
    const uint64_t ticks =
        (static_cast<uint64_t>(ms) * tick_rate_hz + 999U) / 1000U;
    // The largest value is the "wait for ever" of the RTOS
    return ticks >= UINT32_MAX ? UINT32_MAX - 1U : static_cast<uint32_t>(ticks);
}

}  // namespace os
}  // namespace loramesher
