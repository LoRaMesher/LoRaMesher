/**
 * @file clock.cpp
 * @brief RTOS adapters for the time and random number sources
 */

#include "os/clock.hpp"

#include "os/os_port.hpp"

namespace loramesher {
namespace os {

uint32_t RtosClock::NowMs() const {
    return GetRTOS().getTickCount();
}

uint64_t RtosClock::PersistentUs() const {
    return GetRTOS().GetPersistentTimeUs();
}

void RtosClock::ContinueFrom(uint32_t now_ms) {
    GetRTOS().ContinueTickCountFrom(now_ms);
}

uint32_t RtosRandom::Next() {
    return GetRTOS().GetRandom();
}

}  // namespace os
}  // namespace loramesher
