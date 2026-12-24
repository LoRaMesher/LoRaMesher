#include "radio_configuration.hpp"
#include <string>

namespace loramesher {

// RadioConfig Implementation
RadioConfig::RadioConfig(RadioType type, float frequency,
                         uint8_t spreadingFactor, float bandwidth,
                         uint8_t codingRate, int8_t power, uint8_t sync_word,
                         bool crc, uint16_t preamble_length)
    : radio_type_(type),
      frequency_(frequency),
      spreadingFactor_(spreadingFactor),
      bandwidth_(bandwidth),
      codingRate_(codingRate),
      power_(power),
      sync_word_(sync_word),
      crc_(crc),
      preamble_length_(preamble_length),
      tcxo_voltage_(0.0F) {}

void RadioConfig::setFrequency(float frequency) {
    frequency_ = frequency;
}

void RadioConfig::setSpreadingFactor(uint8_t sf) {
    spreadingFactor_ = sf;
}

void RadioConfig::setBandwidth(float bandwidth) {
    bandwidth_ = bandwidth;
}

void RadioConfig::setCodingRate(uint8_t codingRate) {
    codingRate_ = codingRate;
}

void RadioConfig::setPower(int8_t power) {
    power_ = power;
}

RadioConfig RadioConfig::CreateDefaultSx1276() {
    return RadioConfig{};
}

RadioConfig RadioConfig::CreateDefaultSx1278() {
    return RadioConfig{RadioType::kSx1278, 433.0, 7, 125.0, 5, 20};
}

RadioConfig RadioConfig::CreateDefaultSx1262() {
    return RadioConfig{RadioType::kSx1262};
}

RadioConfig RadioConfig::CreateDefaultSx1268() {
    return RadioConfig{RadioType::kSx1268, 433.0, 7, 125.0, 5, 20};
}

std::string RadioConfig::getRadioTypeString() const {
    switch (radio_type_) {
        case RadioType::kSx1276:
            return "SX1276";
        case RadioType::kSx1278:
            return "SX1278";
        case RadioType::kSx1262:
            return "SX1262";
        case RadioType::kSx1268:
            return "SX1268";
        case RadioType::kMockRadio:
            return "MockRadio";
        default:
            return "Unknown";
    }
}

Result RadioConfig::setSyncWord(uint8_t sync_word) {
    // TODO: Validation
    sync_word_ = sync_word;
    return Result::Success();
}

Result RadioConfig::setCRC(bool enabled) {
    crc_ = enabled;
    return Result::Success();
}

Result RadioConfig::setPreambleLength(uint16_t preamble_length) {
    // TODO: Validation
    preamble_length_ = preamble_length;
    return Result::Success();
}

void RadioConfig::setCurrentLimit(float current_limit_ma) {
    current_limit_ma_ = current_limit_ma;
}

uint8_t RadioConfig::GetMaxPacketSizeForSf(uint8_t sf, float bw_khz) {
    uint8_t base = 51;
    switch (sf) {
        case 7:
        case 8:
            base = 242;
            break;
        case 9:
            base = 115;
            break;
        case 10:
        case 11:
        case 12:
            base = 51;
            break;
        default:
            base = 51;
            break;
    }

    uint32_t scaled = base;
    if (bw_khz >= 500.0F - 0.1F) {
        scaled = static_cast<uint32_t>(base) * 4U;
    } else if (bw_khz >= 250.0F - 0.1F) {
        scaled = static_cast<uint32_t>(base) * 2U;
    }

    if (scaled > 255U) {
        scaled = 255U;
    }
    if (scaled < 1U) {
        scaled = 1U;
    }
    return static_cast<uint8_t>(scaled);
}

float RadioConfig::RecommendedCurrentLimit(RadioType type, int8_t power) {
    switch (type) {
        case RadioType::kSx1276:
        case RadioType::kSx1278:
            if (power <= 7)
                return 45.0F;
            if (power <= 14)
                return 60.0F;
            if (power <= 17)
                return 100.0F;
            return 150.0F;

        case RadioType::kSx1262:
        case RadioType::kSx1268:
            if (power <= 14)
                return 60.0F;
            if (power <= 17)
                return 100.0F;
            return 140.0F;

        default:
            return 60.0F;
    }
}

void RadioConfig::setTcxoVoltage(float voltage) {
    tcxo_voltage_ = voltage;
}

bool RadioConfig::IsValid() const {
    return frequency_ >= kMinFrequency && frequency_ <= kMaxFrequency &&
           spreadingFactor_ >= kMinSpreadingFactor &&
           spreadingFactor_ <= kMaxSpreadingFactor && bandwidth_ > 0 &&
           codingRate_ >= 5 && codingRate_ <= 8 && power_ <= kMaxPower &&
           IsCurrentLimitInRange() && IsTcxoVoltageInRange();
}

bool RadioConfig::IsCurrentLimitInRange() const {
    return current_limit_ma_ == kAutoCurrentLimit ||
           (current_limit_ma_ >= kMinCurrentLimitMa &&
            current_limit_ma_ <= kMaxCurrentLimitMa);
}

bool RadioConfig::IsTcxoVoltageInRange() const {
    return tcxo_voltage_ >= 0.0F && tcxo_voltage_ <= kMaxTcxoVoltage;
}

std::string RadioConfig::Validate() const {
    std::string errors;
    if (frequency_ < kMinFrequency || frequency_ > kMaxFrequency) {
        errors += "Frequency out of range. ";
    }
    if (spreadingFactor_ < kMinSpreadingFactor ||
        spreadingFactor_ > kMaxSpreadingFactor) {
        errors += "Invalid spreading factor. ";
    }
    if (bandwidth_ <= 0) {
        errors += "Invalid bandwidth. ";
    }
    if (codingRate_ < 5 || codingRate_ > 8) {
        errors += "Invalid coding rate. ";
    }
    if (power_ > kMaxPower) {
        errors += "Power exceeds maximum. ";
    }
    if (!IsCurrentLimitInRange()) {
        errors += "Current limit must be 0 (auto) or between 45 and 240 mA. ";
    }
    if (!IsTcxoVoltageInRange()) {
        errors += "TCXO voltage must be between 0.0 and 3.3. ";
    }

    return errors;
}

}  // namespace loramesher
