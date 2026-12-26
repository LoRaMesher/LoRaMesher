#pragma once

#include <cstdint>

namespace loramesher {
namespace airtime {

/**
 * @brief Whether the formulas of this file are defined for the given radio
 *        settings: a spreading factor of 5 to 12 and a bandwidth above 0.
 *
 * A radio configuration stores its values as given, so a value out of range
 * can reach these functions before the configuration is validated.
 */
inline bool AreRadioSettingsInRange(uint8_t spreading_factor,
                                    float bandwidth_khz) {
    return spreading_factor >= 5 && spreading_factor <= 12 &&
           bandwidth_khz > 0.0f;
}

/**
 * @brief Decide whether Low Data Rate Optimization should be enabled.
 *
 * LDRO is enabled when the LoRa symbol time is 16 ms or longer, matching the
 * Semtech reference and RadioLib's automatic behavior.
 *
 * @param spreading_factor Spreading factor (6-12)
 * @param bandwidth_khz Signal bandwidth in kHz
 * @return true if LDRO should be enabled for this configuration, false for
 *         settings out of range
 */
inline bool ShouldEnableLdro(uint8_t spreading_factor, float bandwidth_khz) {
    if (!AreRadioSettingsInRange(spreading_factor, bandwidth_khz)) {
        return false;
    }
    const float symbol_time_ms =
        static_cast<float>(uint32_t(1) << spreading_factor) / bandwidth_khz;
    return symbol_time_ms >= 16.0f;
}

/**
 * @brief Compute the LoRa time-on-air for a payload using the Semtech formula.
 *
 * Implements the airtime equation from the SX127x/SX126x datasheets so the
 * result is independent of the radio driver's internal state.
 *
 * @param spreading_factor Spreading factor (6-12)
 * @param bandwidth_khz Signal bandwidth in kHz
 * @param coding_rate_denom Coding rate denominator (5-8 for 4/5 to 4/8)
 * @param payload_bytes Payload length in bytes
 * @param preamble_symbols Programmed preamble length in symbols
 * @param crc_enabled Whether the payload CRC is enabled
 * @param explicit_header Whether the explicit LoRa header is used
 * @param low_data_rate_optimize Whether LDRO is enabled
 * @return Time-on-air in milliseconds, 0 for settings out of range
 */
inline uint32_t CalculateTimeOnAirMs(
    uint8_t spreading_factor, float bandwidth_khz, uint8_t coding_rate_denom,
    uint16_t payload_bytes, uint16_t preamble_symbols, bool crc_enabled,
    bool explicit_header, bool low_data_rate_optimize) {
    if (!AreRadioSettingsInRange(spreading_factor, bandwidth_khz)) {
        return 0;
    }

    const float bandwidth_hz = bandwidth_khz * 1000.0f;
    const float symbol_time_ms =
        (static_cast<float>(uint32_t(1) << spreading_factor) / bandwidth_hz) *
        1000.0f;

    const int sf = static_cast<int>(spreading_factor);
    const int de = low_data_rate_optimize ? 1 : 0;
    const int ih = explicit_header ? 0 : 1;
    const int crc = crc_enabled ? 1 : 0;
    const int cr = static_cast<int>(coding_rate_denom) - 4;  // 4/5..4/8 -> 1..4

    const float preamble_time_ms =
        (static_cast<float>(preamble_symbols) + 4.25f) * symbol_time_ms;

    const int numerator =
        8 * static_cast<int>(payload_bytes) - 4 * sf + 28 + 16 * crc - 20 * ih;
    const int denominator = 4 * (sf - 2 * de);

    int blocks = 0;
    if (numerator > 0 && denominator > 0) {
        blocks = (numerator + denominator - 1) / denominator;  // ceil
    }
    const int payload_symbols = 8 + blocks * (cr + 4);
    const float payload_time_ms =
        static_cast<float>(payload_symbols) * symbol_time_ms;

    return static_cast<uint32_t>(preamble_time_ms + payload_time_ms + 0.5f);
}

/**
 * @brief Least time from the last symbol of a frame on the air to the
 * receive interrupt of the radio, in microseconds
 *
 * The demodulator reports a frame most of one symbol after its end. This
 * is a lower bound: seven eighths of the symbol time less 0.8 ms. At
 * 125 kHz that is 0.1, 1.0, 2.8, 6.4, 13.5 and 27.9 ms for SF7 to SF12,
 * each at or below the figures published for the SX127x (0, 1.6, 3.3,
 * 7.0, 13.6 and 31.2 ms) by at most 3.3 ms.
 *
 * @param spreading_factor Spreading factor (5-12)
 * @param bandwidth_khz Signal bandwidth in kHz
 * @return The latency in microseconds, 0 for a bandwidth of 0 or less
 */
inline uint32_t DemodulatorReportLatencyUs(uint8_t spreading_factor,
                                           float bandwidth_khz) {
    if (bandwidth_khz <= 0.0f || spreading_factor > 12) {
        return 0;
    }
    const float symbol_us =
        static_cast<float>(uint32_t(1) << spreading_factor) * 1000.0f /
        bandwidth_khz;
    const float latency_us = symbol_us * 7.0f / 8.0f - 800.0f;
    return latency_us > 0.0f ? static_cast<uint32_t>(latency_us + 0.5f) : 0;
}

/// Part of the latency of a frame that is taken off whatever the
/// modulation, in microseconds. Half of what boards showed (10 ms on
/// SX1276 with an ESP32 from the tick the sender takes to the first symbol
/// plus from the receive interrupt to the tick of the receive event): a
/// frame must never be taken for faster than it was, so the value stays
/// below the latency of a board that is quicker than the measured ones.
inline constexpr uint32_t kFrameFixedLatencyUs = 5000;

/**
 * @brief Latency of a frame between two nodes that is safe to take off
 * its receive tick, in milliseconds
 *
 * Counted from the tick the sender takes to the tick of the receive
 * event, beyond the time on air. Below the true latency by design: 5 ms
 * at SF7, 11 ms at SF10 (17 ms measured) and 32 ms at SF12, all at
 * 125 kHz.
 *
 * @param spreading_factor Spreading factor (5-12)
 * @param bandwidth_khz Signal bandwidth in kHz
 * @return The latency in milliseconds
 */
inline uint32_t FrameLatencyMs(uint8_t spreading_factor, float bandwidth_khz) {
    return (kFrameFixedLatencyUs +
            DemodulatorReportLatencyUs(spreading_factor, bandwidth_khz)) /
           1000u;
}

/**
 * @brief Compute the LoRa time-on-air in microseconds, rounded up.
 *
 * Same equation as CalculateTimeOnAirMs() with the symbol count kept in whole
 * quarter symbols, so the result is never below the time the frame occupies
 * the channel. Meant for airtime accounting, where rounding each frame to the
 * nearest millisecond would add up.
 *
 * @param spreading_factor Spreading factor (5-12)
 * @param bandwidth_khz Signal bandwidth in kHz
 * @param coding_rate_denom Coding rate denominator (5-8 for 4/5 to 4/8)
 * @param payload_bytes Payload length in bytes
 * @param preamble_symbols Programmed preamble length in symbols
 * @param crc_enabled Whether the payload CRC is enabled
 * @param explicit_header Whether the explicit LoRa header is used
 * @param low_data_rate_optimize Whether LDRO is enabled
 * @return Time-on-air in microseconds, 0 for settings out of range
 */
inline uint32_t CalculateTimeOnAirUs(
    uint8_t spreading_factor, float bandwidth_khz, uint8_t coding_rate_denom,
    uint16_t payload_bytes, uint16_t preamble_symbols, bool crc_enabled,
    bool explicit_header, bool low_data_rate_optimize) {
    if (!AreRadioSettingsInRange(spreading_factor, bandwidth_khz)) {
        return 0;
    }

    const int sf = static_cast<int>(spreading_factor);
    const int de = low_data_rate_optimize ? 1 : 0;
    const int ih = explicit_header ? 0 : 1;
    const int crc = crc_enabled ? 1 : 0;
    const int cr = static_cast<int>(coding_rate_denom) - 4;  // 4/5..4/8 -> 1..4

    const int numerator =
        8 * static_cast<int>(payload_bytes) - 4 * sf + 28 + 16 * crc - 20 * ih;
    const int denominator = 4 * (sf - 2 * de);

    int blocks = 0;
    if (numerator > 0 && denominator > 0) {
        blocks = (numerator + denominator - 1) / denominator;  // ceil
    }
    const uint32_t payload_symbols =
        8u + static_cast<uint32_t>(blocks) * static_cast<uint32_t>(cr + 4);

    // The preamble lasts its programmed length plus 4.25 symbols
    const uint64_t quarter_symbols =
        4u * (static_cast<uint64_t>(preamble_symbols) + payload_symbols) + 17u;

    // One symbol lasts 2^SF / bandwidth; in microseconds with the bandwidth in
    // kHz that is 2^SF * 1000 / bandwidth_khz
    const double microseconds =
        static_cast<double>(quarter_symbols << spreading_factor) * 250.0 /
        static_cast<double>(bandwidth_khz);
    const double limit = 4294967295.0;
    if (microseconds >= limit) {
        return UINT32_MAX;
    }
    const uint32_t whole = static_cast<uint32_t>(microseconds);
    return (static_cast<double>(whole) < microseconds) ? whole + 1 : whole;
}

}  // namespace airtime
}  // namespace loramesher
