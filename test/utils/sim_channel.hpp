/**
 * @file sim_channel.hpp
 * @brief LoRa channel model of the desktop simulator
 *
 * Configuration of the VirtualNetwork channel (legacy binary links or a
 * physical link budget), the LoRa physical-layer formulas it uses and the
 * counters of lost frames by cause.
 *
 * Physical mode (ChannelMode::kPhysical):
 * - Received power = TX power - path loss of the directed pair. The path loss
 *   is set per pair, loaded from a CSV matrix or derived from node positions
 *   with a log-distance model and seeded log-normal shadowing.
 * - Noise floor = -174 dBm + 10 log10(BW) + noise figure. A frame alone is
 *   decodable when its SNR reaches SnrThresholdDb() of its spreading factor.
 * - A frame occupies [start, start + time on air] and is delivered at its end.
 * - Every overlapping transmission on the same frequency channel adds its
 *   power at the receiver, also below sensitivity. Same SF and bandwidth: the
 *   wanted frame survives when it exceeds the sum of these interferers by the
 *   capture threshold and the receiver locked on it (see VirtualNetwork).
 *   Different SF or bandwidth: it survives every interferer that is at most
 *   InterSfToleranceDb() stronger.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <exception>
#include <istream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace loramesher {
namespace test {
namespace sim {

/**
 * @brief How the virtual network decides which frames arrive
 */
enum class ChannelMode : uint8_t {
    kLegacy,   ///< Binary links, any overlap at a receiver loses the frame
    kPhysical  ///< Link budget, SNR thresholds, capture and inter-SF rejection
};

/**
 * @brief Log-distance path loss with log-normal shadowing
 *
 * PL(d) = reference_loss_db + 10 * exponent * log10(d / reference_distance_m)
 *         + X, with X ~ N(0, shadowing_sigma_db) drawn once per node pair from
 * shadowing_seed. Distances below the reference distance use it.
 */
struct LogDistanceModel {
    double reference_distance_m = 1.0;
    double reference_loss_db = 40.0;
    double exponent = 2.7;
    double shadowing_sigma_db = 0.0;
    uint32_t shadowing_seed = 1;
};

/**
 * @brief Supply currents of the radio per state, and of the MCU
 *
 * Defaults: SX1262 at 3.3 V, TX at 14 dBm.
 */
struct EnergyModel {
    double supply_voltage_v = 3.3;
    double tx_current_ma = 45.0;
    double rx_current_ma = 4.6;
    double idle_current_ma = 1.6;
    double sleep_current_ma = 0.0012;
    double mcu_current_ma = 0.0;  ///< Drawn all the time, on top of the radio
};

/**
 * @brief Configuration of the simulated channel and of the radio accounting
 *
 * Set it before registering nodes. The default reproduces the legacy channel.
 */
struct ChannelModel {
    ChannelMode mode = ChannelMode::kLegacy;
    double noise_figure_db = 6.0;
    /// Margin by which a wanted frame must exceed the sum of same-SF
    /// interferers (6 dB typical, 1 dB optimistic)
    double capture_threshold_db = 6.0;
    /// A later, stronger frame can still be locked on when it starts at
    /// most this many preamble symbols after the interferer
    uint32_t lock_preamble_symbols = 3;
    LogDistanceModel log_distance;
    EnergyModel energy;
    /// Fraction of the duty-cycle window a node may transmit
    double duty_cycle_budget = 0.01;
    uint64_t duty_cycle_window_us = 3'600'000'000ULL;
    /// Keep a copy of every transmitted frame (GetSentMessages() and
    /// related queries need it)
    bool record_sent_messages = true;

    /**
     * @brief Physical channel with the default parameters, without the copy
     * of sent frames
     */
    static ChannelModel Physical() {
        ChannelModel model;
        model.mode = ChannelMode::kPhysical;
        model.record_sent_messages = false;
        return model;
    }

    /// Airtime a node may use per duty-cycle window
    uint64_t DutyCycleBudgetUs() const {
        return static_cast<uint64_t>(duty_cycle_budget *
                                     static_cast<double>(duty_cycle_window_us));
    }
};

/**
 * @brief Position of a node in metres
 */
struct Position {
    double x_m = 0.0;
    double y_m = 0.0;
    double z_m = 0.0;
};

// -- Physical-layer formulas ------------------------------------------------

/**
 * @brief LoRa symbol time in microseconds (exact for 125, 250, 500 kHz)
 */
inline uint64_t SymbolTimeUs(uint8_t spreading_factor, uint32_t bandwidth_hz) {
    return (uint64_t{1} << spreading_factor) * 1'000'000ULL / bandwidth_hz;
}

/**
 * @brief Low data rate optimisation is mandatory from 16 ms symbols on
 */
inline bool LdroRequired(uint8_t spreading_factor, uint32_t bandwidth_hz) {
    return SymbolTimeUs(spreading_factor, bandwidth_hz) >= 16'000;
}

/**
 * @brief LoRa time on air in whole microseconds
 *
 * Semtech formula (SX127x datasheet 4.1.1.6), counted in quarter symbols so
 * the result is exact; the same arithmetic as LoRaSpec.toaUs.
 *
 * @param payload_bytes Payload length in bytes
 * @param spreading_factor Spreading factor (7-12)
 * @param bandwidth_hz Bandwidth in Hz
 * @param coding_rate_denom Coding rate denominator (5-8 for 4/5 to 4/8)
 * @param preamble_symbols Programmed preamble length
 * @param explicit_header Whether the explicit header is sent
 * @param crc_enabled Whether the payload CRC is sent
 * @param ldro Whether low data rate optimisation is on
 */
inline uint64_t TimeOnAirUs(uint16_t payload_bytes, uint8_t spreading_factor,
                            uint32_t bandwidth_hz, uint8_t coding_rate_denom,
                            uint16_t preamble_symbols, bool explicit_header,
                            bool crc_enabled, bool ldro) {
    const int64_t sf = spreading_factor;
    const int64_t numerator = 8 * int64_t{payload_bytes} + 28 +
                              (crc_enabled ? 16 : 0) - 4 * sf -
                              (explicit_header ? 0 : 20);
    const int64_t denominator = 4 * (sf - (ldro ? 2 : 0));
    const int64_t blocks =
        numerator > 0 ? (numerator + denominator - 1) / denominator : 0;
    const uint64_t payload_symbols =
        8 + static_cast<uint64_t>(blocks) * coding_rate_denom;
    const uint64_t quarter_symbols =
        4 * uint64_t{preamble_symbols} + 17 + 4 * payload_symbols;
    return quarter_symbols * (uint64_t{1} << spreading_factor) * 1'000'000ULL /
           (4 * uint64_t{bandwidth_hz});
}

/**
 * @brief Thermal noise floor in dBm: -174 + 10 log10(BW) + NF
 */
inline double NoiseFloorDbm(uint32_t bandwidth_hz, double noise_figure_db) {
    return -174.0 + 10.0 * std::log10(static_cast<double>(bandwidth_hz)) +
           noise_figure_db;
}

/**
 * @brief Lowest SNR at which a frame alone is decoded
 *
 * SF7 -7.5 dB down to SF12 -20 dB, 2.5 dB per SF step.
 */
inline double SnrThresholdDb(uint8_t spreading_factor) {
    return -7.5 - 2.5 * (static_cast<double>(spreading_factor) - 7.0);
}

/**
 * @brief How much stronger an interferer with another SF may be before the
 * wanted frame (of this SF) is lost
 */
inline double InterSfToleranceDb(uint8_t spreading_factor) {
    static constexpr std::array<double, 6> kToleranceDb = {8.0,  11.0, 13.0,
                                                           17.0, 20.0, 23.0};
    if (spreading_factor < 7) {
        return kToleranceDb.front();
    }
    if (spreading_factor > 12) {
        return kToleranceDb.back();
    }
    return kToleranceDb[spreading_factor - 7];
}

inline double DbmToMw(double dbm) {
    return std::pow(10.0, dbm / 10.0);
}

inline double MwToDbm(double mw) {
    return 10.0 * std::log10(mw);
}

/**
 * @brief Avalanche hash (splitmix64 finaliser)
 */
inline uint64_t Mix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

/**
 * @brief Shadowing of the pair {a, b} in dB, N(0, sigma) from the seed
 *
 * Symmetric in a and b and independent of the order of the calls.
 */
inline double ShadowingDb(uint32_t seed, uint32_t a, uint32_t b,
                          double sigma_db) {
    if (sigma_db <= 0.0) {
        return 0.0;
    }
    const uint64_t low = a < b ? a : b;
    const uint64_t high = a < b ? b : a;
    const uint64_t h1 = Mix64((uint64_t{seed} << 32) ^ (low << 16) ^ high);
    const uint64_t h2 = Mix64(h1);
    // Uniforms in (0, 1) from the top 53 bits
    const double u1 =
        (static_cast<double>(h1 >> 11) + 0.5) / 9007199254740992.0;
    const double u2 =
        (static_cast<double>(h2 >> 11) + 0.5) / 9007199254740992.0;
    const double kTwoPi = 6.283185307179586;
    return sigma_db * std::sqrt(-2.0 * std::log(u1)) * std::cos(kTwoPi * u2);
}

/**
 * @brief Path loss between two positions with the log-distance model
 */
inline double LogDistancePathLossDb(const LogDistanceModel& model,
                                    const Position& from, const Position& to,
                                    uint32_t from_address,
                                    uint32_t to_address) {
    const double dx = from.x_m - to.x_m;
    const double dy = from.y_m - to.y_m;
    const double dz = from.z_m - to.z_m;
    const double distance = std::max(std::sqrt(dx * dx + dy * dy + dz * dz),
                                     model.reference_distance_m);
    return model.reference_loss_db +
           10.0 * model.exponent *
               std::log10(distance / model.reference_distance_m) +
           ShadowingDb(model.shadowing_seed, from_address, to_address,
                       model.shadowing_sigma_db);
}

// -- Path loss matrix -------------------------------------------------------

/**
 * @brief One directed entry of a path loss matrix
 */
struct PathLossEntry {
    uint32_t source = 0;
    uint32_t destination = 0;
    double path_loss_db = 0.0;
};

/**
 * @brief Parse a CSV path loss matrix
 *
 * One `src,dst,path_loss_db` line per directed pair. Addresses are decimal or
 * 0x-prefixed hexadecimal. Empty lines, lines starting with '#' and a header
 * line whose first field is not a number are skipped.
 *
 * @param input CSV text
 * @return The entries, or std::nullopt if a data line is malformed
 */
inline std::optional<std::vector<PathLossEntry>> ParsePathLossCsv(
    std::istream& input) {
    std::vector<PathLossEntry> entries;
    std::string line;
    bool header_allowed = true;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty() || line.front() == '#') {
            continue;
        }
        std::stringstream fields(line);
        std::string src, dst, loss;
        if (!std::getline(fields, src, ',') ||
            !std::getline(fields, dst, ',') || !std::getline(fields, loss)) {
            return std::nullopt;
        }
        PathLossEntry entry;
        try {
            entry.source = static_cast<uint32_t>(std::stoul(src, nullptr, 0));
            entry.destination =
                static_cast<uint32_t>(std::stoul(dst, nullptr, 0));
            entry.path_loss_db = std::stod(loss);
        } catch (const std::exception&) {
            if (header_allowed) {
                header_allowed = false;
                continue;
            }
            return std::nullopt;
        }
        header_allowed = false;
        entries.push_back(entry);
    }
    return entries;
}

// -- Loss causes ------------------------------------------------------------

/**
 * @brief Why a copy of a frame did not reach its receiver
 */
enum class LossCause : uint8_t {
    kBelowSensitivity,  ///< SNR alone under the SF threshold
    kCollision,     ///< Same-SF interference left too little margin (or SINR)
    kCaptureLost,   ///< Strong enough, but the receiver locked on another frame
    kInterSf,       ///< An interferer with another SF was too strong
    kNotInRx,       ///< Receiver not listening from preamble start to frame end
    kReceiverBusy,  ///< Receiver still held the previous frame
    kHalfDuplex,    ///< Receiver was transmitting during the frame
    kRandomLoss,    ///< Per-link, global or filter-selected loss
    kCount
};

inline const char* LossCauseName(LossCause cause) {
    switch (cause) {
        case LossCause::kBelowSensitivity:
            return "below_sensitivity";
        case LossCause::kCollision:
            return "collision";
        case LossCause::kCaptureLost:
            return "capture_lost";
        case LossCause::kInterSf:
            return "inter_sf";
        case LossCause::kNotInRx:
            return "not_in_rx";
        case LossCause::kReceiverBusy:
            return "receiver_busy";
        case LossCause::kHalfDuplex:
            return "half_duplex";
        case LossCause::kRandomLoss:
            return "random_loss";
        case LossCause::kCount:
            break;
    }
    return "unknown";
}

/**
 * @brief Frames delivered to, and lost at, one receiver (or all of them)
 */
struct LossCounters {
    std::array<uint64_t, static_cast<size_t>(LossCause::kCount)> lost{};
    uint64_t delivered = 0;

    void Add(LossCause cause) { ++lost[static_cast<size_t>(cause)]; }

    uint64_t Get(LossCause cause) const {
        return lost[static_cast<size_t>(cause)];
    }

    LossCounters& operator+=(const LossCounters& other) {
        for (size_t i = 0; i < lost.size(); ++i) {
            lost[i] += other.lost[i];
        }
        delivered += other.delivered;
        return *this;
    }
};

}  // namespace sim
}  // namespace test
}  // namespace loramesher
