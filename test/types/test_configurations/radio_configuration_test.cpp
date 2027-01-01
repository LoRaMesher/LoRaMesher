// test/types/test_configurations/radio_configuration_test.cpp
#include <gtest/gtest.h>

#include "types/configurations/radio_configuration.hpp"

namespace loramesher {
namespace test {

class RadioConfigTest : public ::testing::Test {
   protected:
    void SetUp() override {
        defaultConfig = RadioConfig::CreateDefaultSx1276();
    }

    RadioConfig defaultConfig;
};

TEST_F(RadioConfigTest, DefaultConstructorCreatesValidConfig) {
    EXPECT_TRUE(defaultConfig.IsValid());
    EXPECT_FLOAT_EQ(defaultConfig.getFrequency(), 869.900F);
    EXPECT_EQ(defaultConfig.getSpreadingFactor(), 7);
    EXPECT_FLOAT_EQ(defaultConfig.getBandwidth(), 125.0);
    EXPECT_EQ(defaultConfig.getCodingRate(), 5);
    EXPECT_EQ(defaultConfig.getPower(), 17);
}

TEST_F(RadioConfigTest, FrequencyValidation) {
    defaultConfig.setFrequency(100.0F);
    EXPECT_FALSE(defaultConfig.IsValid());
    EXPECT_EQ(defaultConfig.Validate(), "Frequency out of range. ");
    defaultConfig.setFrequency(1100.0F);
    EXPECT_FALSE(defaultConfig.IsValid());
    defaultConfig.setFrequency(868.0F);
    EXPECT_TRUE(defaultConfig.IsValid());
}

TEST_F(RadioConfigTest, SpreadingFactorValidation) {
    defaultConfig.setSpreadingFactor(5);
    EXPECT_FALSE(defaultConfig.IsValid());
    EXPECT_EQ(defaultConfig.Validate(), "Invalid spreading factor. ");
    defaultConfig.setSpreadingFactor(13);
    EXPECT_FALSE(defaultConfig.IsValid());
    defaultConfig.setSpreadingFactor(7);
    EXPECT_TRUE(defaultConfig.IsValid());
}

TEST_F(RadioConfigTest, CodingRateValidation) {
    defaultConfig.setCodingRate(4);
    EXPECT_FALSE(defaultConfig.IsValid());
    EXPECT_EQ(defaultConfig.Validate(), "Invalid coding rate. ");
    defaultConfig.setCodingRate(9);
    EXPECT_FALSE(defaultConfig.IsValid());
    defaultConfig.setCodingRate(5);
    EXPECT_TRUE(defaultConfig.IsValid());
}

TEST_F(RadioConfigTest, ValidationMessages) {
    RadioConfig config(RadioType::kSx1276, 100.0F, 5, -1.0F, 4, 25);
    EXPECT_FALSE(config.IsValid());
    EXPECT_EQ(config.Validate(),
              "Frequency out of range. Invalid spreading factor. "
              "Invalid bandwidth. Invalid coding rate. "
              "Power exceeds maximum. ");
}

// ===========================================================================
// RadioConfigCoverageTest — targets uncovered lines in radio_configuration.cpp
// ===========================================================================

class RadioConfigCoverageTest : public ::testing::Test {
   protected:
    RadioConfig cfg_;  // default-constructed SX1276 config
};

TEST_F(RadioConfigCoverageTest, CreateDefaultSx1278IsValid) {
    RadioConfig c = RadioConfig::CreateDefaultSx1278();
    EXPECT_TRUE(c.IsValid());
    EXPECT_EQ(c.getRadioTypeString(), "SX1278");
}

TEST_F(RadioConfigCoverageTest, CreateDefaultSx1262IsValid) {
    RadioConfig c = RadioConfig::CreateDefaultSx1262();
    EXPECT_TRUE(c.IsValid());
    EXPECT_EQ(c.getRadioTypeString(), "SX1262");
}

TEST_F(RadioConfigCoverageTest, CreateDefaultSx1268IsValid) {
    RadioConfig c = RadioConfig::CreateDefaultSx1268();
    EXPECT_TRUE(c.IsValid());
    EXPECT_EQ(c.getRadioType(), RadioType::kSx1268);
    EXPECT_EQ(c.getRadioTypeString(), "SX1268");
}

TEST_F(RadioConfigCoverageTest, CreateDefaultSx1268IsInsideTheChipBand) {
    // The SX1268 covers 410-810 MHz.
    RadioConfig c = RadioConfig::CreateDefaultSx1268();
    EXPECT_GE(c.getFrequency(), 410.0f);
    EXPECT_LE(c.getFrequency(), 810.0f);
}

TEST_F(RadioConfigCoverageTest, GetRadioTypeStringAllValues) {
    RadioConfig sx1276 = RadioConfig::CreateDefaultSx1276();
    EXPECT_EQ(sx1276.getRadioTypeString(), "SX1276");

    RadioConfig mock(RadioType::kMockRadio, 869.9f, 7, 125.0f, 5, 17);
    EXPECT_EQ(mock.getRadioTypeString(), "MockRadio");
}

TEST_F(RadioConfigCoverageTest, SetterMethodsSucceedOnValidConfig) {
    RadioConfig c = RadioConfig::CreateDefaultSx1276();
    EXPECT_TRUE(c.setSyncWord(0x12).IsSuccess());
    EXPECT_TRUE(c.setCRC(true).IsSuccess());
    EXPECT_TRUE(c.setCRC(false).IsSuccess());
    EXPECT_TRUE(c.setPreambleLength(16).IsSuccess());
}

TEST_F(RadioConfigCoverageTest, SetBandwidthInvalidIsReported) {
    RadioConfig c = RadioConfig::CreateDefaultSx1276();
    c.setBandwidth(-1.0f);
    EXPECT_FALSE(c.IsValid());
    EXPECT_EQ(c.Validate(), "Invalid bandwidth. ");
    c.setBandwidth(0.0f);
    EXPECT_FALSE(c.IsValid());
}

TEST_F(RadioConfigCoverageTest, SetBandwidthValid) {
    RadioConfig c = RadioConfig::CreateDefaultSx1276();
    c.setBandwidth(250.0f);
    EXPECT_FLOAT_EQ(c.getBandwidth(), 250.0f);
    EXPECT_TRUE(c.IsValid());
}

TEST_F(RadioConfigCoverageTest, SetPowerValid) {
    RadioConfig c = RadioConfig::CreateDefaultSx1276();
    c.setPower(14);
    EXPECT_EQ(c.getPower(), 14);
    EXPECT_TRUE(c.IsValid());
}

TEST_F(RadioConfigCoverageTest, SetPowerTooHighIsReported) {
    RadioConfig c = RadioConfig::CreateDefaultSx1276();
    c.setPower(21);
    EXPECT_FALSE(c.IsValid());
    EXPECT_EQ(c.Validate(), "Power exceeds maximum. ");
}

TEST_F(RadioConfigCoverageTest, ValidateMultipleErrors) {
    RadioConfig bad(RadioType::kSx1276, 100.0f, 5, -1.0f, 4, 25);
    EXPECT_FALSE(bad.IsValid());
    EXPECT_FALSE(bad.Validate().empty());
}

TEST_F(RadioConfigCoverageTest, GetRadioTypeReturnsConfiguredType) {
    RadioConfig sx1276 = RadioConfig::CreateDefaultSx1276();
    EXPECT_EQ(sx1276.getRadioType(), RadioType::kSx1276);

    RadioConfig sx1278 = RadioConfig::CreateDefaultSx1278();
    EXPECT_EQ(sx1278.getRadioType(), RadioType::kSx1278);

    RadioConfig sx1262 = RadioConfig::CreateDefaultSx1262();
    EXPECT_EQ(sx1262.getRadioType(), RadioType::kSx1262);

    RadioConfig mock(RadioType::kMockRadio, 869.9f, 7, 125.0f, 5, 17);
    EXPECT_EQ(mock.getRadioType(), RadioType::kMockRadio);
}

TEST_F(RadioConfigCoverageTest, GetSyncWordReturnsConfiguredValue) {
    RadioConfig c = RadioConfig::CreateDefaultSx1276();
    EXPECT_EQ(c.getSyncWord(), 20U);

    c.setSyncWord(0x34);
    EXPECT_EQ(c.getSyncWord(), 0x34);
}

TEST_F(RadioConfigCoverageTest, GetCRCReturnsConfiguredValue) {
    RadioConfig c = RadioConfig::CreateDefaultSx1276();
    EXPECT_TRUE(c.getCRC());

    c.setCRC(false);
    EXPECT_FALSE(c.getCRC());

    c.setCRC(true);
    EXPECT_TRUE(c.getCRC());
}

TEST_F(RadioConfigCoverageTest, GetPreambleLengthReturnsConfiguredValue) {
    RadioConfig c = RadioConfig::CreateDefaultSx1276();
    EXPECT_EQ(c.getPreambleLength(), 8U);

    c.setPreambleLength(16);
    EXPECT_EQ(c.getPreambleLength(), 16U);
}

TEST_F(RadioConfigCoverageTest, SetRadioTypeChangesType) {
    RadioConfig c = RadioConfig::CreateDefaultSx1276();
    EXPECT_EQ(c.getRadioType(), RadioType::kSx1276);

    c.setRadioType(RadioType::kSx1262);
    EXPECT_EQ(c.getRadioType(), RadioType::kSx1262);
}

TEST_F(RadioConfigCoverageTest, TcxoVoltageDefaultIsZero) {
    RadioConfig c;
    EXPECT_FLOAT_EQ(c.getTcxoVoltage(), 0.0F);
}

TEST_F(RadioConfigCoverageTest, SetTcxoVoltageValidRange) {
    RadioConfig c;
    c.setTcxoVoltage(1.8F);
    EXPECT_FLOAT_EQ(c.getTcxoVoltage(), 1.8F);

    c.setTcxoVoltage(0.0F);
    EXPECT_FLOAT_EQ(c.getTcxoVoltage(), 0.0F);

    c.setTcxoVoltage(3.3F);
    EXPECT_FLOAT_EQ(c.getTcxoVoltage(), 3.3F);
}

TEST_F(RadioConfigCoverageTest, SetTcxoVoltageRejectsInvalid) {
    RadioConfig c;
    c.setTcxoVoltage(-0.1F);
    EXPECT_FALSE(c.IsValid());
    EXPECT_EQ(c.Validate(), "TCXO voltage must be between 0.0 and 3.3. ");
    c.setTcxoVoltage(3.4F);
    EXPECT_FALSE(c.IsValid());
    c.setTcxoVoltage(1.8F);
    EXPECT_TRUE(c.IsValid());
}

// ===========================================================================
// GetMaxPacketSizeForSf — LoRaWAN EU868-derived table with BW scaling
// ===========================================================================

TEST(RadioConfigMaxPacketForSfTest, TableAtBw125) {
    EXPECT_EQ(RadioConfig::GetMaxPacketSizeForSf(7, 125.0F), 242);
    EXPECT_EQ(RadioConfig::GetMaxPacketSizeForSf(8, 125.0F), 242);
    EXPECT_EQ(RadioConfig::GetMaxPacketSizeForSf(9, 125.0F), 115);
    EXPECT_EQ(RadioConfig::GetMaxPacketSizeForSf(10, 125.0F), 51);
    EXPECT_EQ(RadioConfig::GetMaxPacketSizeForSf(11, 125.0F), 51);
    EXPECT_EQ(RadioConfig::GetMaxPacketSizeForSf(12, 125.0F), 51);
}

TEST(RadioConfigMaxPacketForSfTest, ScalesAtBw250) {
    // SF7/8: 242 * 2 = 484 -> clamped to 255
    EXPECT_EQ(RadioConfig::GetMaxPacketSizeForSf(7, 250.0F), 255);
    EXPECT_EQ(RadioConfig::GetMaxPacketSizeForSf(8, 250.0F), 255);
    // SF9: 115 * 2 = 230 (below 255)
    EXPECT_EQ(RadioConfig::GetMaxPacketSizeForSf(9, 250.0F), 230);
    // SF10-12: 51 * 2 = 102
    EXPECT_EQ(RadioConfig::GetMaxPacketSizeForSf(10, 250.0F), 102);
    EXPECT_EQ(RadioConfig::GetMaxPacketSizeForSf(11, 250.0F), 102);
    EXPECT_EQ(RadioConfig::GetMaxPacketSizeForSf(12, 250.0F), 102);
}

TEST(RadioConfigMaxPacketForSfTest, ScalesAtBw500) {
    // All SF7-9 clamp to 255 at x4
    EXPECT_EQ(RadioConfig::GetMaxPacketSizeForSf(7, 500.0F), 255);
    EXPECT_EQ(RadioConfig::GetMaxPacketSizeForSf(9, 500.0F), 255);
    // SF10-12: 51 * 4 = 204
    EXPECT_EQ(RadioConfig::GetMaxPacketSizeForSf(10, 500.0F), 204);
    EXPECT_EQ(RadioConfig::GetMaxPacketSizeForSf(12, 500.0F), 204);
}

TEST(RadioConfigMaxPacketForSfTest, ReturnsInValidRange) {
    for (uint8_t sf = 6; sf <= 12; ++sf) {
        for (float bw : {125.0F, 250.0F, 500.0F}) {
            uint8_t v = RadioConfig::GetMaxPacketSizeForSf(sf, bw);
            EXPECT_GE(v, 1);
            EXPECT_LE(v, 255);
        }
    }
}

TEST(RadioConfigMaxPacketForSfTest, UnknownSfReturnsConservativeDefault) {
    // Out-of-range SF falls back to the most conservative cap (51)
    EXPECT_EQ(RadioConfig::GetMaxPacketSizeForSf(6, 125.0F), 51);
    EXPECT_EQ(RadioConfig::GetMaxPacketSizeForSf(13, 125.0F), 51);
}

// ===========================================================================
// setCurrentLimit / IsCurrentLimitAuto
// ===========================================================================

TEST(RadioConfigCurrentLimitTest, DefaultIsAuto) {
    RadioConfig c = RadioConfig::CreateDefaultSx1276();
    EXPECT_TRUE(c.IsCurrentLimitAuto());
    EXPECT_FLOAT_EQ(c.getCurrentLimit(), RadioConfig::kAutoCurrentLimit);
}

TEST(RadioConfigCurrentLimitTest, SetExplicitValueWithinRange) {
    RadioConfig c = RadioConfig::CreateDefaultSx1276();
    c.setCurrentLimit(60.0F);
    EXPECT_FLOAT_EQ(c.getCurrentLimit(), 60.0F);
    EXPECT_FALSE(c.IsCurrentLimitAuto());
}

TEST(RadioConfigCurrentLimitTest, SetAutoExplicitlyKeepsAuto) {
    RadioConfig c = RadioConfig::CreateDefaultSx1276();
    c.setCurrentLimit(45.0F);
    EXPECT_FALSE(c.IsCurrentLimitAuto());

    c.setCurrentLimit(RadioConfig::kAutoCurrentLimit);
    EXPECT_TRUE(c.IsCurrentLimitAuto());
}

TEST(RadioConfigCurrentLimitTest, SetTooLowIsReported) {
    RadioConfig c = RadioConfig::CreateDefaultSx1276();
    c.setCurrentLimit(44.0F);
    EXPECT_FALSE(c.IsValid());
    EXPECT_EQ(c.Validate(),
              "Current limit must be 0 (auto) or between 45 and 240 mA. ");
}

TEST(RadioConfigCurrentLimitTest, SetTooHighIsReported) {
    RadioConfig c = RadioConfig::CreateDefaultSx1276();
    c.setCurrentLimit(241.0F);
    EXPECT_FALSE(c.IsValid());
    c.setCurrentLimit(RadioConfig::kAutoCurrentLimit);
    EXPECT_TRUE(c.IsValid());
}

TEST(RadioConfigCurrentLimitTest, SetAtBoundariesSucceeds) {
    RadioConfig c = RadioConfig::CreateDefaultSx1276();
    c.setCurrentLimit(45.0F);
    EXPECT_FLOAT_EQ(c.getCurrentLimit(), 45.0F);
    EXPECT_TRUE(c.IsValid());
    c.setCurrentLimit(240.0F);
    EXPECT_FLOAT_EQ(c.getCurrentLimit(), 240.0F);
    EXPECT_TRUE(c.IsValid());
}

// ===========================================================================
// RecommendedCurrentLimit — covers all radio type / power-tier branches
// ===========================================================================

TEST(RadioConfigRecommendedCurrentLimitTest, Sx1276PowerTiers) {
    EXPECT_FLOAT_EQ(RadioConfig::RecommendedCurrentLimit(RadioType::kSx1276, 5),
                    45.0F);
    EXPECT_FLOAT_EQ(RadioConfig::RecommendedCurrentLimit(RadioType::kSx1276, 7),
                    45.0F);
    EXPECT_FLOAT_EQ(
        RadioConfig::RecommendedCurrentLimit(RadioType::kSx1276, 10), 60.0F);
    EXPECT_FLOAT_EQ(
        RadioConfig::RecommendedCurrentLimit(RadioType::kSx1276, 14), 60.0F);
    EXPECT_FLOAT_EQ(
        RadioConfig::RecommendedCurrentLimit(RadioType::kSx1276, 17), 100.0F);
    EXPECT_FLOAT_EQ(
        RadioConfig::RecommendedCurrentLimit(RadioType::kSx1276, 20), 150.0F);
}

TEST(RadioConfigRecommendedCurrentLimitTest, Sx1278PowerTiersMatchSx1276) {
    EXPECT_FLOAT_EQ(RadioConfig::RecommendedCurrentLimit(RadioType::kSx1278, 7),
                    45.0F);
    EXPECT_FLOAT_EQ(
        RadioConfig::RecommendedCurrentLimit(RadioType::kSx1278, 14), 60.0F);
    EXPECT_FLOAT_EQ(
        RadioConfig::RecommendedCurrentLimit(RadioType::kSx1278, 17), 100.0F);
    EXPECT_FLOAT_EQ(
        RadioConfig::RecommendedCurrentLimit(RadioType::kSx1278, 20), 150.0F);
}

TEST(RadioConfigRecommendedCurrentLimitTest, Sx1262PowerTiers) {
    EXPECT_FLOAT_EQ(RadioConfig::RecommendedCurrentLimit(RadioType::kSx1262, 5),
                    60.0F);
    EXPECT_FLOAT_EQ(
        RadioConfig::RecommendedCurrentLimit(RadioType::kSx1262, 14), 60.0F);
    EXPECT_FLOAT_EQ(
        RadioConfig::RecommendedCurrentLimit(RadioType::kSx1262, 17), 100.0F);
    EXPECT_FLOAT_EQ(
        RadioConfig::RecommendedCurrentLimit(RadioType::kSx1262, 22), 140.0F);
}

TEST(RadioConfigRecommendedCurrentLimitTest, Sx1268PowerTiersMatchSx1262) {
    for (int8_t power : {5, 14, 17, 22}) {
        EXPECT_FLOAT_EQ(
            RadioConfig::RecommendedCurrentLimit(RadioType::kSx1268, power),
            RadioConfig::RecommendedCurrentLimit(RadioType::kSx1262, power));
    }
}

TEST(RadioConfigRecommendedCurrentLimitTest, MockRadioFallsThroughToDefault) {
    EXPECT_FLOAT_EQ(
        RadioConfig::RecommendedCurrentLimit(RadioType::kMockRadio, 17), 60.0F);
}

}  // namespace test
}  // namespace loramesher