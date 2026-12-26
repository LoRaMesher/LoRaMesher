/**
 * @file timing_proof.hpp
 * @brief Timing proof of a join answer: where the sponsor's slots lie on
 * the clock of the node that asked
 *
 * A join request carries a challenge that is new. The node that hears the
 * request on its first hop, the sponsor, notes at which offset in its own
 * slot the request started. When it sends the last hop of the answer it
 * adds that offset, the time that passed since then on its own clock, and
 * its distance to the manager. The tag of the answer covers the three
 * values and the challenge.
 *
 * The node that asked knows the tick at which its request started. From
 * the offset it knows where the sponsor's slot started on its own tick
 * counter, and from the age where the slot of the answer started. Nothing
 * the node heard between its request and the answer enters the result. An
 * answer that is delivered late gives the same result, because the age was
 * measured by the sponsor and not by the arrival.
 *
 * A request that reaches the sponsor late makes the offset larger, and the
 * node then puts its schedule earlier than the sponsor's, never later.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace loramesher {
namespace security {

/// Bytes the sponsor adds to the last hop of a join answer: offset (2),
/// age (3), distance (1)
inline constexpr size_t kTimingEchoSize = 6;

/// Largest age an echo can carry, in ms
inline constexpr uint32_t kTimingEchoMaxAgeMs = 0x00FFFFFFu;

/// Resolution of a timing proof in microseconds: three readings of a tick
/// counter of 1 ms
inline constexpr uint32_t kTimingProofResolutionUs = 3000;

/// What the sponsor measured for one join request
struct TimingEcho {
    /// Offset of the request's start in the sponsor's slot, in ms
    uint16_t rx_offset_ms = 0;
    /// Time from the request's start to the answer's start on the
    /// sponsor's clock, in ms
    uint32_t age_ms = 0;
    /// Hops from the sponsor to the manager, 0 for the manager itself
    uint8_t distance = 0;
};

/// Encodes an echo as its 6 bytes, little-endian
constexpr std::array<uint8_t, kTimingEchoSize> EncodeTimingEcho(
    const TimingEcho& echo) {
    return {static_cast<uint8_t>(echo.rx_offset_ms & 0xFF),
            static_cast<uint8_t>(echo.rx_offset_ms >> 8),
            static_cast<uint8_t>(echo.age_ms & 0xFF),
            static_cast<uint8_t>((echo.age_ms >> 8) & 0xFF),
            static_cast<uint8_t>((echo.age_ms >> 16) & 0xFF),
            echo.distance};
}

/// Reads an echo from its 6 bytes
constexpr TimingEcho DecodeTimingEcho(const uint8_t* bytes) {
    TimingEcho echo;
    echo.rx_offset_ms = static_cast<uint16_t>(
        bytes[0] | (static_cast<uint16_t>(bytes[1]) << 8));
    echo.age_ms = static_cast<uint32_t>(bytes[2]) |
                  (static_cast<uint32_t>(bytes[3]) << 8) |
                  (static_cast<uint32_t>(bytes[4]) << 16);
    echo.distance = bytes[5];
    return echo;
}

/**
 * @brief Tick at which the sponsor's slot that holds its answer started
 *
 * @param request_tx_start_ms Tick at which the node started its request
 * @param echo What the sponsor measured
 * @param slot_ms Slot duration of the network
 * @return The start of the sponsor's slot on the node's tick counter
 */
constexpr uint32_t ProvenSlotStartMs(uint32_t request_tx_start_ms,
                                     const TimingEcho& echo, uint32_t slot_ms) {
    // The sponsor's slot of the request started rx_offset before the
    // request. The answer left age after the request.
    const uint32_t since_slot_start = echo.age_ms + echo.rx_offset_ms;
    const uint32_t whole_slots = slot_ms != 0 ? since_slot_start / slot_ms : 0;
    return request_tx_start_ms - echo.rx_offset_ms + whole_slots * slot_ms;
}

/**
 * @brief Time the answer spent between its start at the sponsor and its
 * start at the node, on the node's clock
 *
 * Zero for an answer that arrives as it is sent. Positive for one that is
 * delivered late. Never clearly negative for a true pair of request and
 * answer.
 */
constexpr int32_t AnswerDelayMs(uint32_t request_tx_start_ms,
                                uint32_t answer_rx_start_ms,
                                const TimingEcho& echo) {
    return static_cast<int32_t>(answer_rx_start_ms - request_tx_start_ms -
                                echo.age_ms);
}

}  // namespace security
}  // namespace loramesher
