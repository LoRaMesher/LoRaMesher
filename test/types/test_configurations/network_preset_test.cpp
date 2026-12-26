/**
 * @file network_preset_test.cpp
 * @brief Tests of the ready-made network configurations
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string>

#include "protocols/lora_mesh/services/slot_plan.hpp"
#include "security/build_options.hpp"
#include "types/configurations/network_preset.hpp"
#include "types/messages/wire_version.hpp"
#include "utils/lora_airtime.hpp"

namespace loramesher {
namespace test {
namespace {

constexpr NetworkPreset kAllPresets[] = {
    NetworkPreset::BALANCED,    NetworkPreset::BATTERY_SENSOR,
    NetworkPreset::LOW_LATENCY, NetworkPreset::HIGH_THROUGHPUT,
    NetworkPreset::LONG_RANGE,  NetworkPreset::LARGE_NETWORK,
};

/// Figures written in the documentation of a preset: network_preset.hpp,
/// README.md and PROTOCOL_SPEC.md. Network of 10 nodes, 3 hops deep, leaf
/// that hears 2 neighbours.
struct DocumentedPreset {
    NetworkPreset preset;
    uint8_t spreading_factor;
    uint8_t data_slots;
    uint8_t max_payload_bytes;
    uint32_t slot_duration_ms;
    SlotCount superframe_slots;
    uint32_t superframe_ms;
    uint32_t messages_per_hour;
    float radio_on_percent;
    float manager_duty_percent;
    uint8_t max_nodes;
    /// Superframe of max_nodes nodes, 5 hops deep
    uint32_t max_nodes_superframe_ms;
};

constexpr DocumentedPreset kDocumented[] = {
    {NetworkPreset::BALANCED, 7, 3, 75, 250, 251, 62750, 172, 12.7F, 1.00F, 33,
     62750},
    {NetworkPreset::BATTERY_SENSOR, 7, 1, 44, 250, 288, 72000, 50, 9.0F, 0.37F,
     50, 72000},
    {NetworkPreset::LOW_LATENCY, 7, 1, 44, 250, 108, 27000, 133, 24.1F, 0.99F,
     16, 27000},
    {NetworkPreset::HIGH_THROUGHPUT, 7, 6, 232, 500, 506, 253000, 85, 7.7F,
     1.00F, 12, 256000},
    {NetworkPreset::LONG_RANGE, 12, 1, 20, 1750, 264, 462000, 8, 10.6F, 1.00F,
     15, 462000},
    {NetworkPreset::LARGE_NETWORK, 7, 3, 96, 300, 256, 76800, 141, 12.5F, 1.00F,
     50, 95700},
};

/// Largest packet of LONG_RANGE at each spreading factor, with the slot it
/// gives
struct LongRangeStep {
    uint8_t spreading_factor;
    uint8_t max_packet_size;
    uint32_t slot_duration_ms;
    /// Superframe of 5 nodes, 2 hops deep
    uint32_t superframe_ms;
};

constexpr LongRangeStep kLongRangeSteps[] = {
    {9, 39, 400, 74000},
    {10, 34, 600, 127800},
    {11, 31, 1050, 263550},
    {12, 30, 1750, 462000},
};

/// Preset and spreading factor that cannot keep the 1 % duty cycle, with the
/// largest node count that can (0: no node count can)
struct RefusedCombination {
    NetworkPreset preset;
    uint8_t spreading_factor;
    uint8_t fitting_nodes;
};

constexpr RefusedCombination kRefused[] = {
    {NetworkPreset::HIGH_THROUGHPUT, 8, 0},
    {NetworkPreset::HIGH_THROUGHPUT, 9, 0},
    {NetworkPreset::HIGH_THROUGHPUT, 10, 0},
    {NetworkPreset::HIGH_THROUGHPUT, 11, 0},
    {NetworkPreset::HIGH_THROUGHPUT, 12, 0},
};

const RefusedCombination* FindRefused(NetworkPreset preset, uint8_t sf) {
    for (const auto& refused : kRefused) {
        if (refused.preset == preset && refused.spreading_factor == sf) {
            return &refused;
        }
    }
    return nullptr;
}

uint32_t TimeOnAirMs(const RadioConfig& radio, uint8_t size) {
    return airtime::CalculateTimeOnAirMs(
        radio.getSpreadingFactor(), radio.getBandwidth(), radio.getCodingRate(),
        size, radio.getPreambleLength(), radio.getCRC(), true,
        airtime::ShouldEnableLdro(radio.getSpreadingFactor(),
                                  radio.getBandwidth()));
}

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE
/// Key of the presets that are tried in authenticated mode
constexpr security::Key128 kPresetTestKey = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05,
                                             0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B,
                                             0x0C, 0x0D, 0x0E, 0x0F};

/// Presets that are valid without a key and whose node count is too large
/// with one: the beacon of the mode is 12 bytes longer, every frame has a
/// tag and the plan keeps a share for the answers to members that renew
/// their timing proof. Validate() names the node count that works.
struct KeyLimit {
    NetworkPreset preset;
    uint8_t spreading_factor;
    uint8_t node_limit;
};

constexpr KeyLimit kKeyLimits[] = {
    {NetworkPreset::HIGH_THROUGHPUT, 7, 9},
    {NetworkPreset::BALANCED, 11, 27},
    {NetworkPreset::BALANCED, 12, 19},
    {NetworkPreset::LARGE_NETWORK, 10, 40},
    {NetworkPreset::LARGE_NETWORK, 11, 27},
    {NetworkPreset::LARGE_NETWORK, 12, 19},
};

/// Node count Validate() names for a preset with a key, 0 when the preset
/// is as valid with a key as without one
uint8_t KeyNodeLimit(NetworkPreset preset, uint8_t spreading_factor) {
    for (const KeyLimit& limit : kKeyLimits) {
        if (limit.preset == preset &&
            limit.spreading_factor == spreading_factor) {
            return limit.node_limit;
        }
    }
    return 0;
}
#endif

TEST(NetworkPresetTest, DocumentedFiguresMatchTheSizingCode) {
    for (const auto& doc : kDocumented) {
        SCOPED_TRACE(NetworkPresetName(doc.preset));
        const NetworkPresetConfig config =
            NetworkPresetConfig::Create(doc.preset);

        EXPECT_FLOAT_EQ(config.radio.getFrequency(), 869.9F);
        EXPECT_EQ(config.radio.getPower(), 14);
        EXPECT_EQ(config.radio.getSpreadingFactor(), doc.spreading_factor);
        EXPECT_FLOAT_EQ(config.radio.getBandwidth(), 125.0F);
        EXPECT_EQ(config.protocol.getDefaultDataSlots(), doc.data_slots);
        EXPECT_EQ(config.protocol.getMaxNetworkNodes(), doc.max_nodes);
        EXPECT_FLOAT_EQ(config.protocol.getTargetDutyCycle(), 0.01F);

        const NetworkFigures figures = config.Estimate(10, 3, 2);
        EXPECT_EQ(figures.max_payload_bytes, doc.max_payload_bytes);
        EXPECT_EQ(figures.slot_duration_ms, doc.slot_duration_ms);
        EXPECT_EQ(figures.superframe_slots, doc.superframe_slots);
        EXPECT_EQ(figures.superframe_ms, doc.superframe_ms);
        EXPECT_EQ(figures.max_delay_per_hop_ms, doc.superframe_ms);
        EXPECT_EQ(std::lround(figures.messages_per_hour),
                  static_cast<long>(doc.messages_per_hour));
        EXPECT_NEAR(figures.radio_on_fraction * 100.0F, doc.radio_on_percent,
                    0.05F);
        EXPECT_NEAR(figures.manager_duty_cycle * 100.0F,
                    doc.manager_duty_percent, 0.005F);
        EXPECT_TRUE(figures.duty_cycle_target_met);
        EXPECT_TRUE(figures.active_band_fits);

        const NetworkFigures full = config.Estimate(doc.max_nodes, 5, 4);
        printf(
            "[PRESET] %s slots=%u superframe_ms=%u messages_per_hour=%.2f "
            "radio_on_percent=%.2f manager_duty_percent=%.3f "
            "max_nodes_superframe_ms=%u max_nodes_radio_on_percent=%.2f "
            "superframe_ms_5_nodes_2_hops=%u\n",
            NetworkPresetName(doc.preset),
            static_cast<unsigned>(figures.superframe_slots),
            static_cast<unsigned>(figures.superframe_ms),
            static_cast<double>(figures.messages_per_hour),
            static_cast<double>(figures.radio_on_fraction * 100.0F),
            static_cast<double>(figures.manager_duty_cycle * 100.0F),
            static_cast<unsigned>(full.superframe_ms),
            static_cast<double>(full.radio_on_fraction * 100.0F),
            static_cast<unsigned>(config.Estimate(5, 2, 2).superframe_ms));
        EXPECT_EQ(full.node_count, doc.max_nodes);
        EXPECT_EQ(full.superframe_ms, doc.max_nodes_superframe_ms);
        EXPECT_TRUE(full.duty_cycle_target_met);
        EXPECT_TRUE(full.active_band_fits);
    }
}

TEST(NetworkPresetTest, LongRangeShortensThePacketWithTheSpreadingFactor) {
    for (const auto& step : kLongRangeSteps) {
        SCOPED_TRACE("SF" + std::to_string(step.spreading_factor));
        const NetworkPresetConfig config = NetworkPresetConfig::Create(
            NetworkPreset::LONG_RANGE, step.spreading_factor);
        EXPECT_EQ(config.protocol.getMaxPacketSize(), step.max_packet_size);

        const NetworkFigures figures = config.Estimate(5, 2, 2);
        printf(
            "[PRESET] LONG_RANGE SF%u packet=%u slot_ms=%u superframe_ms=%u\n",
            static_cast<unsigned>(step.spreading_factor),
            static_cast<unsigned>(config.protocol.getMaxPacketSize()),
            static_cast<unsigned>(figures.slot_duration_ms),
            static_cast<unsigned>(figures.superframe_ms));
        EXPECT_EQ(figures.slot_duration_ms, step.slot_duration_ms);
        EXPECT_EQ(figures.superframe_ms, step.superframe_ms);
        EXPECT_EQ(config.Validate(), "");
    }
}

TEST(NetworkPresetTest, EstimateFollowsTheSuperframePlan) {
    using protocols::lora_mesh::ComputeManagerTxTimeMs;
    using protocols::lora_mesh::ComputeSlotDurationMs;
    using protocols::lora_mesh::ComputeSlotPlan;
    using protocols::lora_mesh::SlotPlan;
    using protocols::lora_mesh::SlotPlanInput;

    for (NetworkPreset preset : kAllPresets) {
        for (uint8_t sf = 7; sf <= 12; ++sf) {
            SCOPED_TRACE(std::string(NetworkPresetName(preset)) + " SF" +
                         std::to_string(sf));
            const NetworkPresetConfig config =
                NetworkPresetConfig::Create(preset, sf);
            const uint8_t packet =
                std::min(config.protocol.getMaxPacketSize(),
                         RadioConfig::GetMaxPacketSizeForSf(
                             sf, config.radio.getBandwidth()));

            SlotPlanInput input;
            input.config = config.protocol.getSlotConfig();
            input.network_creator = true;
            input.control_slots = 8;
            input.network_depth = 2;
            input.slot_duration_ms =
                ComputeSlotDurationMs(TimeOnAirMs(config.radio, packet),
                                      config.protocol.getGuardTime());
            input.nm_tx_time_ms = ComputeManagerTxTimeMs(
                8, input.config.default_data_slots, packet,
                config.protocol.getGuardTime(), input.slot_duration_ms,
                [&config](uint8_t size) {
                    return TimeOnAirMs(config.radio, size);
                });
            const SlotPlan plan = ComputeSlotPlan(input);

            const NetworkFigures figures = config.Estimate(8, 2, 2);
            EXPECT_EQ(figures.max_packet_size, packet);
            EXPECT_EQ(figures.slot_duration_ms, input.slot_duration_ms);
            EXPECT_EQ(figures.superframe_slots, plan.total_superframe_slots);
            EXPECT_FLOAT_EQ(figures.manager_duty_cycle,
                            plan.actual_tx_duty_cycle);
        }
    }
}

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE
/**
 * In authenticated mode a preset keeps its packet size and its slot. The
 * tag takes 4 bytes of the payload, and the plan counts the network time of
 * the beacon and the tags of the manager's frames. The one exception is
 * LONG_RANGE at SF12, whose packet grows by one byte.
 */
TEST(NetworkPresetTest, AuthenticatedModeCountsTheTagAndTheNetworkTime) {
    using protocols::lora_mesh::ComputeManagerTxTimeMs;
    using protocols::lora_mesh::ComputeSlotPlan;
    using protocols::lora_mesh::SlotPlan;
    using protocols::lora_mesh::SlotPlanInput;

    for (NetworkPreset preset : kAllPresets) {
        for (uint8_t sf = 7; sf <= 12; ++sf) {
            SCOPED_TRACE(std::string(NetworkPresetName(preset)) + " SF" +
                         std::to_string(sf));
            const NetworkPresetConfig plain =
                NetworkPresetConfig::Create(preset, sf);
            NetworkPresetConfig authenticated = plain;
            authenticated.protocol.setNetworkKey(kPresetTestKey);

            const NetworkFigures plain_figures = plain.Estimate(8, 2, 2);
            const NetworkFigures figures = authenticated.Estimate(8, 2, 2);
            // A packet below the 36-byte beacon of the mode is raised to it
            const bool raised =
                plain_figures.max_packet_size <
                LoRaMeshProtocolConfig::kMinAuthenticatedPacketSize;
            EXPECT_EQ(raised, preset == NetworkPreset::LONG_RANGE && sf >= 10);
            if (raised) {
                EXPECT_EQ(figures.max_packet_size, 36);
                EXPECT_GE(figures.slot_duration_ms,
                          plain_figures.slot_duration_ms);
            } else {
                EXPECT_EQ(figures.max_packet_size,
                          plain_figures.max_packet_size);
                EXPECT_EQ(figures.slot_duration_ms,
                          plain_figures.slot_duration_ms);
                EXPECT_EQ(figures.max_payload_bytes + 4,
                          plain_figures.max_payload_bytes);
            }
            // The smallest preset packet holds the 36-byte beacon
            EXPECT_GE(figures.max_packet_size,
                      LoRaMeshProtocolConfig::kMinAuthenticatedPacketSize);

            SlotPlanInput input;
            input.config = authenticated.protocol.getSlotConfig();
            input.network_creator = true;
            input.control_slots = 8;
            input.network_depth = 2;
            input.slot_duration_ms = figures.slot_duration_ms;
            input.nm_tx_time_ms = ComputeManagerTxTimeMs(
                8, input.config.default_data_slots, figures.max_packet_size,
                plain.protocol.getGuardTime(), input.slot_duration_ms,
                [&plain](uint8_t size) {
                    return TimeOnAirMs(plain.radio, size);
                },
                wire::kAuthenticatedBeaconExtra, 4);
            // With a key the plan keeps a share for the renewal answers
            const float renewal_share = protocols::lora_mesh::RenewalDutyShare(
                8, input.slot_duration_ms, [&plain](uint8_t size) {
                    return TimeOnAirMs(plain.radio, size);
                });
            EXPECT_GT(renewal_share, 0.0f);
            const SlotPlan plan =
                protocols::lora_mesh::ComputeSlotPlanWithRenewals(
                    input, renewal_share);
            EXPECT_GT(figures.renewal_duty_cycle, 0.0f);
            EXPECT_FLOAT_EQ(figures.renewal_duty_cycle,
                            plan.reserved_duty_cycle);
            EXPECT_FLOAT_EQ(plain_figures.renewal_duty_cycle, 0.0f);
            EXPECT_EQ(figures.superframe_slots, plan.total_superframe_slots);
            EXPECT_FLOAT_EQ(figures.manager_duty_cycle,
                            plan.actual_tx_duty_cycle);
            EXPECT_GE(
                figures.manager_duty_cycle * figures.superframe_ms,
                plain_figures.manager_duty_cycle * plain_figures.superframe_ms);

            // A preset that is valid with the mode off is valid with the
            // mode on, but for the ones of kKeyLimits
            const uint8_t fitting = KeyNodeLimit(preset, sf);
            if (fitting != 0) {
                EXPECT_TRUE(plain.Validate().empty());
                EXPECT_NE(
                    authenticated.Validate().find(
                        "set at most " + std::to_string(fitting) + " nodes"),
                    std::string::npos)
                    << authenticated.Validate();
                authenticated.protocol.setMaxNetworkNodes(fitting);
                EXPECT_EQ(authenticated.Validate(), "");
            } else {
                EXPECT_EQ(authenticated.Validate().empty(),
                          plain.Validate().empty())
                    << authenticated.Validate();
            }
        }
    }
}
#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE
/**
 * The figures of the presets with a network key, as documented: 10 nodes,
 * 3 hops deep, at the spreading factor of the preset. The plan keeps a
 * share of the duty cycle for the answers to members that renew their
 * timing proof, and the superframe is longer for it.
 */
TEST(NetworkPresetTest, DocumentedFiguresWithAKey) {
    struct Keyed {
        NetworkPreset preset;
        uint16_t superframe_slots;
        float renewal_percent;
        float manager_duty_percent;
        /// False for the preset that is at the largest superframe with 10
        /// nodes and a key (kKeyLimits gives 9 nodes)
        bool target_met;
    };

    const Keyed documented[] = {
        {NetworkPreset::BALANCED, 264, 0.024F, 1.00F, true},
        {NetworkPreset::BATTERY_SENSOR, 288, 0.024F, 0.42F, true},
        {NetworkPreset::LOW_LATENCY, 118, 0.036F, 0.99F, true},
        {NetworkPreset::HIGH_THROUGHPUT, 512, 0.012F, 1.01F, false},
        {NetworkPreset::LONG_RANGE, 295, 0.068F, 1.00F, true},
        {NetworkPreset::LARGE_NETWORK, 267, 0.020F, 1.00F, true},
    };
    for (const Keyed& doc : documented) {
        SCOPED_TRACE(NetworkPresetName(doc.preset));
        const NetworkPresetConfig plain =
            NetworkPresetConfig::Create(doc.preset);
        NetworkPresetConfig keyed = plain;
        keyed.protocol.setNetworkKey(kPresetTestKey);
        const NetworkFigures plain_figures = plain.Estimate(10, 3, 2);
        const NetworkFigures figures = keyed.Estimate(10, 3, 2);
        printf(
            "[PRESET-KEY] %s slots=%u (plain %u) superframe_ms=%u "
            "renewal_percent=%.3f manager_duty_percent=%.3f target_met=%d\n",
            NetworkPresetName(doc.preset), figures.superframe_slots,
            plain_figures.superframe_slots, figures.superframe_ms,
            figures.renewal_duty_cycle * 100.0F,
            figures.manager_duty_cycle * 100.0F,
            figures.duty_cycle_target_met ? 1 : 0);
        EXPECT_EQ(figures.superframe_slots, doc.superframe_slots);
        EXPECT_NEAR(figures.renewal_duty_cycle * 100.0F, doc.renewal_percent,
                    0.001F);
        EXPECT_NEAR(figures.manager_duty_cycle * 100.0F,
                    doc.manager_duty_percent, 0.006F);
        EXPECT_GE(figures.superframe_slots, plain_figures.superframe_slots);
        EXPECT_EQ(figures.duty_cycle_target_met, doc.target_met);
    }
}

TEST(NetworkPresetTest, AuthenticatedModeNeedsRoomForItsBeacon) {
    // LONG_RANGE at SF12 has a 30-byte packet. With a key the library uses
    // 33 bytes, the size of the beacon of the mode.
    NetworkPresetConfig long_range =
        NetworkPresetConfig::Create(NetworkPreset::LONG_RANGE, 12);
    ASSERT_EQ(long_range.protocol.getMaxPacketSize(), 30);
    const uint32_t plain_slot_ms =
        long_range.Estimate(5, 2, 2).slot_duration_ms;
    long_range.protocol.setNetworkKey(kPresetTestKey);
    EXPECT_EQ(long_range.Validate(), "");
    const NetworkFigures figures = long_range.Estimate(5, 2, 2);
    EXPECT_EQ(figures.max_packet_size, 36);
    EXPECT_EQ(figures.max_payload_bytes, 36 - 10 - 4);
    EXPECT_GT(figures.slot_duration_ms, plain_slot_ms);

    // A size that is enough is used as it is
    NetworkPresetConfig config =
        NetworkPresetConfig::Create(NetworkPreset::LONG_RANGE, 9);
    config.protocol.setNetworkKey(kPresetTestKey);
    const uint8_t enough = config.protocol.getMaxPacketSize();
    ASSERT_GE(enough, 36);
    EXPECT_EQ(config.Validate(), "");
    EXPECT_EQ(config.Estimate(5, 2, 2).max_packet_size, enough);

    // A size set below the beacon of the mode is raised to it
    config.protocol.setMaxPacketSize(28);
    EXPECT_EQ(config.Validate(), "");
    EXPECT_EQ(config.Estimate(5, 2, 2).max_packet_size, 36);

    // With the mode off a packet of 28 bytes stays 28 bytes
    config = NetworkPresetConfig::Create(NetworkPreset::LONG_RANGE, 10);
    config.protocol.setMaxPacketSize(28);
    EXPECT_EQ(config.Validate(), "");
    EXPECT_EQ(config.Estimate(5, 2, 2).max_packet_size, 28);
}
#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE

TEST(NetworkPresetTest, EveryPresetIsValidOrRefusedAtEverySpreadingFactor) {
    for (NetworkPreset preset : kAllPresets) {
        for (uint8_t sf = 7; sf <= 12; ++sf) {
            SCOPED_TRACE(std::string(NetworkPresetName(preset)) + " SF" +
                         std::to_string(sf));
            NetworkPresetConfig config =
                NetworkPresetConfig::Create(preset, sf);
            EXPECT_EQ(config.radio.getSpreadingFactor(), sf);
            EXPECT_EQ(config.radio.Validate(), "");
            EXPECT_EQ(config.protocol.Validate(), "");

            const RefusedCombination* refused = FindRefused(preset, sf);
            if (refused == nullptr) {
                EXPECT_EQ(config.Validate(), "");
                EXPECT_TRUE(config.IsValid());
                const NetworkFigures full =
                    config.Estimate(config.protocol.getMaxNetworkNodes(), 5, 4);
                EXPECT_TRUE(full.duty_cycle_target_met);
                EXPECT_LE(full.manager_duty_cycle, 0.01001F);
                continue;
            }

            const std::string error = config.Validate();
            EXPECT_FALSE(config.IsValid());
            EXPECT_NE(error.find("1.0 % duty cycle at SF" + std::to_string(sf)),
                      std::string::npos)
                << error;
            if (refused->fitting_nodes == 0) {
                EXPECT_NE(error.find("fewer data slots"), std::string::npos)
                    << error;
                continue;
            }
            EXPECT_NE(
                error.find("at most " + std::to_string(refused->fitting_nodes) +
                           " nodes"),
                std::string::npos)
                << error;

            // The node count named in the error is the largest that works
            config.protocol.setMaxNetworkNodes(refused->fitting_nodes);
            EXPECT_EQ(config.Validate(), "");
            config.protocol.setMaxNetworkNodes(refused->fitting_nodes + 1);
            EXPECT_FALSE(config.IsValid());
        }
    }
}

TEST(NetworkPresetTest, PresetSpreadingFactorIsTheDefault) {
    EXPECT_EQ(NetworkPresetConfig::Create(NetworkPreset::LONG_RANGE)
                  .radio.getSpreadingFactor(),
              12);
    EXPECT_EQ(NetworkPresetConfig::Create(NetworkPreset::BATTERY_SENSOR)
                  .radio.getSpreadingFactor(),
              7);
}

TEST(NetworkPresetTest, KeepsTheRadioSettingsOfTheBoard) {
    RadioConfig board(RadioType::kSx1262, 868.1F, 9, 250.0F, 6, 14);
    board.setTcxoVoltage(1.8F);

    const NetworkPresetConfig config =
        NetworkPresetConfig::Create(NetworkPreset::BATTERY_SENSOR, board);

    EXPECT_EQ(config.radio.getRadioType(), RadioType::kSx1262);
    EXPECT_FLOAT_EQ(config.radio.getFrequency(), 868.1F);
    EXPECT_EQ(config.radio.getCodingRate(), 6);
    EXPECT_EQ(config.radio.getPower(), 14);
    EXPECT_FLOAT_EQ(config.radio.getTcxoVoltage(), 1.8F);
    EXPECT_EQ(config.radio.getSpreadingFactor(), 7);
    EXPECT_FLOAT_EQ(config.radio.getBandwidth(), 125.0F);
    EXPECT_EQ(config.Validate(), "");
}

TEST(NetworkPresetTest, RejectsSpreadingFactorsOutsideTheRange) {
    const NetworkPresetConfig sf13 =
        NetworkPresetConfig::Create(NetworkPreset::BALANCED, 13);
    EXPECT_EQ(sf13.Validate(), "Invalid spreading factor. ");

    // The figures of a configuration out of range are computed without
    // undefined behaviour, whatever they say
    const NetworkPresetConfig sf200 =
        NetworkPresetConfig::Create(NetworkPreset::LONG_RANGE, 200);
    EXPECT_EQ(sf200.Validate(), "Invalid spreading factor. ");
    const NetworkFigures figures = sf200.Estimate(5, 2, 3);
    EXPECT_EQ(figures.node_count, 5);

    const NetworkPresetConfig sf6 =
        NetworkPresetConfig::Create(NetworkPreset::BALANCED, 6);
    EXPECT_EQ(sf6.Validate(), "Spreading factor not supported (7 to 12)");
}

TEST(NetworkPresetTest, AHigherDutyCycleNeedsASubBandThatAllowsIt) {
    NetworkPresetConfig config =
        NetworkPresetConfig::Create(NetworkPreset::HIGH_THROUGHPUT, 12);
    ASSERT_FALSE(config.IsValid());

    // 869.9 MHz lies in a 1 % sub-band
    config.protocol.setTargetDutyCycle(0.1F);
    EXPECT_EQ(config.Validate(),
              "A 10.0 % target duty cycle exceeds the 1.0 % of the 869.70 to "
              "870.00 MHz sub-band");

    // 869.525 MHz lies in the 10 % sub-band
    config.radio.setFrequency(869.525F);
    EXPECT_EQ(config.Validate(), "");
}

TEST(NetworkPresetTest, ChannelMustFitASubBandOfThe863To870Band) {
    // 125 kHz at 869.9 MHz stays under 870.0 MHz
    for (NetworkPreset preset : kAllPresets) {
        const NetworkPresetConfig config = NetworkPresetConfig::Create(preset);
        EXPECT_FLOAT_EQ(config.radio.getFrequency(), kPresetFrequencyMhz);
        EXPECT_FLOAT_EQ(config.radio.getBandwidth(), kPresetBandwidthKhz);
        EXPECT_EQ(config.Validate(), "") << NetworkPresetName(preset);
    }

    // 250 kHz and 500 kHz at 869.9 MHz cross 870.0 MHz
    NetworkPresetConfig wide =
        NetworkPresetConfig::Create(NetworkPreset::HIGH_THROUGHPUT);
    wide.radio.setBandwidth(250.0F);
    EXPECT_EQ(wide.Validate(),
              "A 250 kHz channel centred at 869.900 MHz does not fit inside "
              "one sub-band of the 863 to 870 MHz band");
    wide.radio.setBandwidth(500.0F);
    EXPECT_EQ(wide.Validate(),
              "A 500 kHz channel centred at 869.900 MHz does not fit inside "
              "one sub-band of the 863 to 870 MHz band");

    struct Case {
        float bandwidth_khz;
        float frequency_mhz;
        bool fits;
    };

    const Case cases[] = {
        // 500 kHz fits 868.0 to 868.6 MHz only around 868.3 MHz
        {500.0F, 868.3F, true},
        {500.0F, 868.35F, true},
        {500.0F, 868.1F, false},
        {500.0F, 868.5F, false},
        {500.0F, 866.5F, true},
        // 500 kHz never fits the 250 kHz wide 10 % sub-band
        {500.0F, 869.525F, false},
        // 250 kHz fits it at its centre only
        {250.0F, 869.525F, true},
        {250.0F, 869.5F, false},
        {250.0F, 868.3F, true},
        {250.0F, 869.85F, true},
        // A channel between two sub-bands
        {125.0F, 868.65F, false},
        {125.0F, 869.3F, false},
    };
    for (const Case& c : cases) {
        NetworkPresetConfig config =
            NetworkPresetConfig::Create(NetworkPreset::HIGH_THROUGHPUT);
        config.radio.setBandwidth(c.bandwidth_khz);
        config.radio.setFrequency(c.frequency_mhz);
        const std::string error = config.Validate();
        EXPECT_EQ(error.empty(), c.fits)
            << c.bandwidth_khz << " kHz at " << c.frequency_mhz
            << " MHz: " << error;
    }

    // The presets plan for 1 %: a 0.1 % sub-band refuses them
    NetworkPresetConfig config =
        NetworkPresetConfig::Create(NetworkPreset::BALANCED);
    config.radio.setFrequency(868.95F);
    EXPECT_EQ(config.Validate(),
              "A 1.0 % target duty cycle exceeds the 0.1 % of the 868.70 to "
              "869.20 MHz sub-band");

    // Frequencies outside 863 to 870 MHz are not checked
    for (float frequency_mhz : {433.0F, 915.0F}) {
        RadioConfig radio;
        radio.setFrequency(frequency_mhz);
        for (NetworkPreset preset : kAllPresets) {
            EXPECT_EQ(NetworkPresetConfig::Create(preset, radio).Validate(), "")
                << NetworkPresetName(preset) << " at " << frequency_mhz;
        }
    }
}

TEST(NetworkPresetTest, PowerMustSuitTheSubBand) {
    // RadioConfig starts at 869.9 MHz and 17 dBm
    const RadioConfig library_default;
    ASSERT_FLOAT_EQ(library_default.getFrequency(), 869.9F);
    ASSERT_EQ(library_default.getPower(), 17);

    NetworkPresetConfig config =
        NetworkPresetConfig::Create(NetworkPreset::BALANCED, library_default);
    EXPECT_EQ(config.Validate(),
              "A power of 17 dBm exceeds the 14 dBm of the 869.70 to 870.00 "
              "MHz sub-band");

    config.radio.setPower(14);
    EXPECT_EQ(config.Validate(), "");

    // 869.4 to 869.65 MHz allows 27 dBm
    config.radio.setFrequency(869.525F);
    config.radio.setPower(20);
    EXPECT_EQ(config.Validate(), "");
}

TEST(NetworkPresetTest, DocumentedVariantsOfLowLatency) {
    // 500 kHz channel between 865 and 868 MHz with a 124 byte packet
    NetworkPresetConfig wide =
        NetworkPresetConfig::Create(NetworkPreset::LOW_LATENCY);
    wide.radio.setBandwidth(500.0F);
    wide.radio.setFrequency(866.5F);
    wide.protocol.setMaxPacketSize(124);
    EXPECT_EQ(wide.Validate(), "");
    NetworkFigures figures = wide.Estimate(5, 2);
    printf("[PRESET] LOW_LATENCY 500 kHz slots=%u radio_on_percent=%.2f\n",
           static_cast<unsigned>(figures.superframe_slots),
           static_cast<double>(figures.radio_on_fraction * 100.0F));
    EXPECT_EQ(figures.slot_duration_ms, 200U);
    EXPECT_EQ(figures.superframe_slots, 47U);
    EXPECT_EQ(figures.superframe_ms, 9400U);

    // 10 % sub-band, no sleep floor
    NetworkPresetConfig busy =
        NetworkPresetConfig::Create(NetworkPreset::LOW_LATENCY);
    busy.radio.setFrequency(869.525F);
    busy.protocol.setTargetDutyCycle(0.1F);
    SlotConfig slots = busy.protocol.getSlotConfig();
    slots.min_sleep_fraction = 0.0F;
    busy.protocol.setSlotConfig(slots);
    EXPECT_EQ(busy.Validate(), "");
    figures = busy.Estimate(5, 2);
    printf("[PRESET] LOW_LATENCY 10 %% slots=%u radio_on_percent=%.2f\n",
           static_cast<unsigned>(figures.superframe_slots),
           static_cast<double>(figures.radio_on_fraction * 100.0F));
    EXPECT_EQ(figures.slot_duration_ms, 250U);
    EXPECT_EQ(figures.superframe_slots, 23U);
    EXPECT_EQ(figures.superframe_ms, 5750U);
}

TEST(NetworkPresetTest, ValidateReportsAdjustmentsThatCannotWork) {
    NetworkPresetConfig config =
        NetworkPresetConfig::Create(NetworkPreset::BATTERY_SENSOR);
    config.protocol.setDefaultDataSlots(0);
    EXPECT_EQ(config.Validate(), "Default data slots must be at least 1");

    // 4 data slots for each of 33 nodes exceed the 100 slots of the data band
    config = NetworkPresetConfig::Create(NetworkPreset::BALANCED);
    config.protocol.setDefaultDataSlots(4);
    EXPECT_NE(config.Validate().find("could never send"), std::string::npos);

    // A data band of 10 slots cannot give 1 slot to each of 50 nodes
    config = NetworkPresetConfig::Create(NetworkPreset::BATTERY_SENSOR);
    SlotConfig slots = config.protocol.getSlotConfig();
    slots.max_data_slots = 10;
    config.protocol.setSlotConfig(slots);
    EXPECT_NE(config.Validate().find("could never send"), std::string::npos);
    config.protocol.setMaxNetworkNodes(10);
    EXPECT_EQ(config.Validate(), "");

    config = NetworkPresetConfig::Create(NetworkPreset::BATTERY_SENSOR);
    config.protocol.setMaxPacketSize(23);
    EXPECT_NE(config.Validate().find("minimum 24 bytes"), std::string::npos);

    // A 24 byte packet at 250 kHz gives a 150 ms slot: a routing table frame
    // sent 60 ms into the slot does not end inside it
    config = NetworkPresetConfig::Create(NetworkPreset::LOW_LATENCY);
    config.radio.setBandwidth(250.0F);
    config.radio.setFrequency(866.5F);
    config.protocol.setMaxPacketSize(24);
    EXPECT_EQ(config.Estimate(5, 2).slot_duration_ms, 150U);
    EXPECT_NE(config.Validate().find("Slot too short"), std::string::npos);

    config = NetworkPresetConfig::Create(NetworkPreset::BALANCED);
    config.protocol.setMaxHops(0);
    EXPECT_EQ(config.Validate(), "Max hops must be at least 1");
}

TEST(NetworkPresetTest, PresetNames) {
    EXPECT_STREQ(NetworkPresetName(NetworkPreset::BALANCED), "BALANCED");
    EXPECT_STREQ(NetworkPresetName(NetworkPreset::BATTERY_SENSOR),
                 "BATTERY_SENSOR");
    EXPECT_STREQ(NetworkPresetName(NetworkPreset::LOW_LATENCY), "LOW_LATENCY");
    EXPECT_STREQ(NetworkPresetName(NetworkPreset::HIGH_THROUGHPUT),
                 "HIGH_THROUGHPUT");
    EXPECT_STREQ(NetworkPresetName(NetworkPreset::LONG_RANGE), "LONG_RANGE");
    EXPECT_STREQ(NetworkPresetName(NetworkPreset::LARGE_NETWORK),
                 "LARGE_NETWORK");
}

}  // namespace
}  // namespace test
}  // namespace loramesher
