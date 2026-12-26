/**
 * @file slot_tx_budget.hpp
 * @brief Time budget of a transmission inside a TDMA slot
 */

#pragma once

#include <cstdint>

/**
 * @brief Part of the latency of a frame that is booked on the sender, in ms
 *
 * The tick of a transmission is moved later by this value before it is
 * used for timing. The latency of a frame is taken off as one sum at the
 * receiver (see LORAMESHER_RX_REPORT_LATENCY_COMP_MS), so the default is 0.
 * A build that measured both ends of its board apart can set both values.
 */
#ifndef LORAMESHER_TX_START_LATENCY_COMP_MS
#define LORAMESHER_TX_START_LATENCY_COMP_MS 0
#endif

namespace loramesher {
namespace protocols {
namespace lora_mesh {

/// LORAMESHER_TX_START_LATENCY_COMP_MS as a typed value
inline constexpr uint32_t kTxStartLatencyCompMs =
    LORAMESHER_TX_START_LATENCY_COMP_MS;

/**
 * @brief Fixed latency of a frame taken off its receive tick, in ms
 *
 * Without LORAMESHER_RX_REPORT_LATENCY_COMP_MS the radio gives the value
 * for its modulation (IHardwareManager::getFrameLatencyMs()): the receive
 * tick of every frame is moved earlier by it before it is used for timing.
 * A build that defines the macro uses that number for every modulation,
 * 0 included.
 */
#ifdef LORAMESHER_RX_REPORT_LATENCY_COMP_MS
inline constexpr bool kRxReportLatencyIsFixed = true;
inline constexpr uint32_t kRxReportLatencyCompMs =
    LORAMESHER_RX_REPORT_LATENCY_COMP_MS;
#else
inline constexpr bool kRxReportLatencyIsFixed = false;
inline constexpr uint32_t kRxReportLatencyCompMs = 0;
#endif

/// Time kept free at the end of a slot for the receiver to process the packet
/// (SPI transfer, interrupt latency, queue insertion), in ms
inline constexpr uint32_t kRxProcessingMarginMs = 20;

/// Delay from a slot's start until the node gets to transmit in it (slot
/// detection, task scheduling, logging) that messages built to fill a slot
/// must tolerate, in ms. The guard time is waited after it. A message that
/// is handled later than this is not sent in that slot: the check before
/// each transmission skips it, so the budget sets how often a full message
/// is skipped and not where a message may end.
inline constexpr uint32_t kTxStartLatencyBudgetMs = 60;

/// Delay from a slot's start until a node gets to transmit in it that the
/// start limit of authenticated mode allows, in ms. A sender that is later
/// keeps the frame for its next slot, and a receiver refuses a frame that
/// starts later than this, two guard times and its lateness bound. It is
/// larger than kTxStartLatencyBudgetMs, which only sizes routing frames, so
/// that a start between the two is still sent.
inline constexpr uint32_t kStartLimitLatencyMs = 100;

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
 * kStartLimitLatencyMs later. A receiver allows one more guard time for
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
                                    kStartLimitLatencyMs <
                                slot_ms
               ? guard_ms + kStartLimitLatencyMs
               : 0;
}

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
