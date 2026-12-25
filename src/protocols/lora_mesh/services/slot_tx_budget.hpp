/**
 * @file slot_tx_budget.hpp
 * @brief Time budget of a transmission inside a TDMA slot
 */

#pragma once

#include <cstdint>

/**
 * @brief Time from the tick the protocol task takes before a transmission
 * to the first symbol on the air, in ms
 *
 * A board measurement. The tick of a transmission is moved later by this
 * value before it is used for timing. Default 0: not compensated.
 */
#ifndef LORAMESHER_TX_START_LATENCY_COMP_MS
#define LORAMESHER_TX_START_LATENCY_COMP_MS 0
#endif

/**
 * @brief Time from the last symbol of a frame on the air to the tick the
 * radio event gets, in ms
 *
 * A board measurement. The receive tick of every frame is moved earlier by
 * this value before it is used for timing. Default 0: not compensated.
 */
#ifndef LORAMESHER_RX_REPORT_LATENCY_COMP_MS
#define LORAMESHER_RX_REPORT_LATENCY_COMP_MS 0
#endif

namespace loramesher {
namespace protocols {
namespace lora_mesh {

/// LORAMESHER_TX_START_LATENCY_COMP_MS as a typed value
inline constexpr uint32_t kTxStartLatencyCompMs =
    LORAMESHER_TX_START_LATENCY_COMP_MS;

/// LORAMESHER_RX_REPORT_LATENCY_COMP_MS as a typed value
inline constexpr uint32_t kRxReportLatencyCompMs =
    LORAMESHER_RX_REPORT_LATENCY_COMP_MS;

/// Time kept free at the end of a slot for the receiver to process the packet
/// (SPI transfer, interrupt latency, queue insertion), in ms
inline constexpr uint32_t kRxProcessingMarginMs = 20;

/// Delay from a slot's start until the node gets to transmit in it (slot
/// detection, task scheduling, logging) that messages built to fill a slot
/// must tolerate, in ms
inline constexpr uint32_t kTxStartLatencyBudgetMs = 100;

/**
 * @brief Whether a transmission fits in a slot
 *
 * @param time_in_slot_ms Time from the slot's start until the transmission
 *        is attempted
 * @param guard_ms Guard time waited before transmitting
 * @param toa_ms Time on air of the packet
 * @param slot_ms Slot duration
 * @return true if the packet and the receiver's processing margin end within
 *         the slot
 */
inline constexpr bool FitsInSlot(uint32_t time_in_slot_ms, uint32_t guard_ms,
                                 uint32_t toa_ms, uint32_t slot_ms) {
    return static_cast<uint64_t>(time_in_slot_ms) + guard_ms + toa_ms +
               kRxProcessingMarginMs <=
           slot_ms;
}

/**
 * @brief Latest start of a transmission in a slot with one sender, on the
 * sender's own clock
 *
 * The sender waits one guard time after its slot start and may start up to
 * kTxStartLatencyBudgetMs later. A receiver allows one more guard time for
 * the error between the two clocks.
 *
 * @param guard_ms Guard time
 * @param slot_ms Slot duration
 * @return The limit in ms after the slot start, 0 for no limit: no guard
 *         time, or a slot that ends before the receiver's limit
 */
inline constexpr uint32_t SenderStartLimitMs(uint32_t guard_ms,
                                             uint32_t slot_ms) {
    return guard_ms != 0 && static_cast<uint64_t>(2) * guard_ms +
                                    kTxStartLatencyBudgetMs <
                                slot_ms
               ? guard_ms + kTxStartLatencyBudgetMs
               : 0;
}

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
