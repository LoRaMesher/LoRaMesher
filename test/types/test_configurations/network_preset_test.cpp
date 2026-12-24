/**
 * @file network_preset_test.cpp
 * @brief Tests of the ready-made network configurations
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <stdexcept>
#include <string>

#include "protocols/lora_mesh/services/slot_plan.hpp"
#include "types/configurations/network_preset.hpp"
#include "utils/lora_airtime.hpp"

namespace loramesher {
namespace test {
namespace {

constexpr NetworkPreset kAllPresets[] = {
    NetworkPreset::BALANCED,    NetworkPreset::BATTERY_SENSOR,
    NetworkPreset::LOW_LATENCY, NetworkPreset::HIGH_THROUGHPUT,
    NetworkPreset::LONG_RANGE,
};

/// Figures written in the documentation of a preset: network_preset.hpp,
/// README.md and PROTOCOL_SPEC.md. Network of 10 nodes, 3 hops deep, leaf
/// that hears 2 neighbours.
struct DocumentedPreset {
    NetworkPreset preset;
    float frequency_mhz;
    uint8_t spreading_factor;
    float bandwidth_khz;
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
    {NetworkPreset::BALANCED, 869.9F, 7, 125.0F, 2, 232, 500, 198, 99000, 72,
     13.6F, 1.00F, 50, 121500},
    {NetworkPreset::BATTERY_SENSOR, 869.9F, 7, 125.0F, 1, 90, 300, 300, 90000,
     40, 8.0F, 0.45F, 50, 90000},
    {NetworkPreset::LOW_LATENCY, 868.3F, 7, 500.0F, 1, 118, 200, 56, 11200, 321,
     42.9F, 1.00F, 16, 13600},
    {NetworkPreset::HIGH_THROUGHPUT, 868.3F, 7, 250.0F, 4, 245, 300, 305, 91500,
     157, 10.8F, 1.00F, 25, 102600},
    {NetworkPreset::LONG_RANGE, 869.9F, 12, 125.0F, 1, 41, 2600, 310, 806000, 4,
     7.7F, 1.00F, 20, 1133600},
};

/// Preset and spreading factor that cannot keep the 1 % duty cycle, with the
/// largest node count that can
struct RefusedCombination {
    NetworkPreset preset;
    uint8_t spreading_factor;
    uint8_t fitting_nodes;
};

constexpr RefusedCombination kRefused[] = {
    {NetworkPreset::BALANCED, 10, 24},
    {NetworkPreset::BALANCED, 11, 19},
    {NetworkPreset::BALANCED, 12, 18},
    {NetworkPreset::HIGH_THROUGHPUT, 10, 24},
    {NetworkPreset::HIGH_THROUGHPUT, 11, 14},
    {NetworkPreset::HIGH_THROUGHPUT, 12, 11},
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

TEST(NetworkPresetTest, DocumentedFiguresMatchTheSizingCode) {
    for (const auto& doc : kDocumented) {
        SCOPED_TRACE(NetworkPresetName(doc.preset));
        const NetworkPresetConfig config =
            NetworkPresetConfig::Create(doc.preset);

        EXPECT_FLOAT_EQ(NetworkPresetFrequencyMhz(doc.preset),
                        doc.frequency_mhz);
        EXPECT_FLOAT_EQ(config.radio.getFrequency(), doc.frequency_mhz);
        EXPECT_EQ(config.radio.getSpreadingFactor(), doc.spreading_factor);
        EXPECT_FLOAT_EQ(config.radio.getBandwidth(), doc.bandwidth_khz);
        EXPECT_EQ(config.protocol.getDefaultDataSlots(), doc.data_slots);
        EXPECT_EQ(config.protocol.getMaxNetworkNodes(), doc.max_nodes);
        EXPECT_FLOAT_EQ(config.protocol.getTargetDutyCycle(), 0.01F);

        const NetworkFigures figures = config.Estimate(10, 3, 2);
        EXPECT_EQ(figures.max_payload_bytes, doc.max_payload_bytes);
        EXPECT_EQ(figures.slot_duration_ms, doc.slot_duration_ms);
        EXPECT_EQ(figures.superframe_slots, doc.superframe_slots);
        EXPECT_EQ(figures.superframe_ms, doc.superframe_ms);
        EXPECT_EQ(figures.max_delay_per_hop_ms, doc.superframe_ms);
        EXPECT_EQ(static_cast<uint32_t>(figures.messages_per_hour),
                  doc.messages_per_hour);
        EXPECT_NEAR(figures.radio_on_fraction * 100.0F, doc.radio_on_percent,
                    0.05F);
        EXPECT_NEAR(figures.manager_duty_cycle * 100.0F,
                    doc.manager_duty_percent, 0.005F);
        EXPECT_TRUE(figures.duty_cycle_target_met);
        EXPECT_TRUE(figures.active_band_fits);

        const NetworkFigures full = config.Estimate(doc.max_nodes, 5, 4);
        EXPECT_EQ(full.node_count, doc.max_nodes);
        EXPECT_EQ(full.superframe_ms, doc.max_nodes_superframe_ms);
        EXPECT_TRUE(full.duty_cycle_target_met);
        EXPECT_TRUE(full.active_band_fits);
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
    EXPECT_THROW(NetworkPresetConfig::Create(NetworkPreset::BALANCED, 13),
                 std::invalid_argument);

    const NetworkPresetConfig sf6 =
        NetworkPresetConfig::Create(NetworkPreset::BALANCED, 6);
    EXPECT_EQ(sf6.Validate(), "Spreading factor not supported (7 to 12)");
}

TEST(NetworkPresetTest, AHigherDutyCycleNeedsASubBandThatAllowsIt) {
    NetworkPresetConfig config =
        NetworkPresetConfig::Create(NetworkPreset::BALANCED, 12);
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
    const RadioConfig library_default;
    ASSERT_FLOAT_EQ(library_default.getFrequency(), 869.9F);

    // 125 kHz at 869.9 MHz stays under 870.0 MHz
    for (NetworkPreset preset :
         {NetworkPreset::BALANCED, NetworkPreset::BATTERY_SENSOR,
          NetworkPreset::LONG_RANGE}) {
        EXPECT_EQ(
            NetworkPresetConfig::Create(preset, library_default).Validate(), "")
            << NetworkPresetName(preset);
    }

    // 250 kHz and 500 kHz at 869.9 MHz cross 870.0 MHz
    EXPECT_EQ(NetworkPresetConfig::Create(NetworkPreset::HIGH_THROUGHPUT,
                                          library_default)
                  .Validate(),
              "A 250 kHz channel centred at 869.900 MHz does not fit inside "
              "one sub-band of the 863 to 870 MHz band");
    EXPECT_EQ(
        NetworkPresetConfig::Create(NetworkPreset::LOW_LATENCY, library_default)
            .Validate(),
        "A 500 kHz channel centred at 869.900 MHz does not fit inside "
        "one sub-band of the 863 to 870 MHz band");

    struct Case {
        NetworkPreset preset;
        float frequency_mhz;
        bool fits;
    };

    const Case cases[] = {
        // 500 kHz fits 868.0 to 868.6 MHz only around 868.3 MHz
        {NetworkPreset::LOW_LATENCY, 868.3F, true},
        {NetworkPreset::LOW_LATENCY, 868.35F, true},
        {NetworkPreset::LOW_LATENCY, 868.1F, false},
        {NetworkPreset::LOW_LATENCY, 868.5F, false},
        {NetworkPreset::LOW_LATENCY, 866.5F, true},
        // 500 kHz never fits the 250 kHz wide 10 % sub-band
        {NetworkPreset::LOW_LATENCY, 869.525F, false},
        // 250 kHz fits it at its centre only
        {NetworkPreset::HIGH_THROUGHPUT, 869.525F, true},
        {NetworkPreset::HIGH_THROUGHPUT, 869.5F, false},
        {NetworkPreset::HIGH_THROUGHPUT, 868.3F, true},
        {NetworkPreset::HIGH_THROUGHPUT, 869.85F, true},
        // A channel between two sub-bands
        {NetworkPreset::BALANCED, 868.65F, false},
        {NetworkPreset::BALANCED, 869.3F, false},
    };
    for (const Case& c : cases) {
        RadioConfig radio;
        radio.setFrequency(c.frequency_mhz);
        const std::string error =
            NetworkPresetConfig::Create(c.preset, radio).Validate();
        EXPECT_EQ(error.empty(), c.fits)
            << NetworkPresetName(c.preset) << " at " << c.frequency_mhz
            << " MHz: " << error;
    }

    // The presets plan for 1 %: a 0.1 % sub-band refuses them
    RadioConfig radio;
    radio.setFrequency(868.95F);
    EXPECT_EQ(
        NetworkPresetConfig::Create(NetworkPreset::BALANCED, radio).Validate(),
        "A 1.0 % target duty cycle exceeds the 0.1 % of the 868.70 to "
        "869.20 MHz sub-band");

    // Frequencies outside 863 to 870 MHz are not checked
    for (float frequency_mhz : {433.0F, 915.0F}) {
        radio.setFrequency(frequency_mhz);
        for (NetworkPreset preset : kAllPresets) {
            EXPECT_EQ(NetworkPresetConfig::Create(preset, radio).Validate(), "")
                << NetworkPresetName(preset) << " at " << frequency_mhz;
        }
    }
}

TEST(NetworkPresetTest, ValidateReportsAdjustmentsThatCannotWork) {
    NetworkPresetConfig config =
        NetworkPresetConfig::Create(NetworkPreset::BATTERY_SENSOR);
    config.protocol.setDefaultDataSlots(0);
    EXPECT_EQ(config.Validate(), "Every node needs at least 1 data slot");

    // 4 data slots for each of 50 nodes exceed the 100 slots of the data band
    config = NetworkPresetConfig::Create(NetworkPreset::BALANCED);
    config.protocol.setDefaultDataSlots(4);
    EXPECT_NE(config.Validate().find("could never send"), std::string::npos);

    config = NetworkPresetConfig::Create(NetworkPreset::BATTERY_SENSOR);
    config.protocol.setMaxPacketSize(22);
    EXPECT_NE(config.Validate().find("minimum 23 bytes"), std::string::npos);

    // A 64 byte packet at 500 kHz gives a 150 ms slot: a routing table frame
    // sent 100 ms into the slot does not end inside it
    config = NetworkPresetConfig::Create(NetworkPreset::LOW_LATENCY);
    config.protocol.setMaxPacketSize(64);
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
}

}  // namespace
}  // namespace test
}  // namespace loramesher
