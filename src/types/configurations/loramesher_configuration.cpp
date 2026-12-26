#include "loramesher_configuration.hpp"
#include <string>

namespace loramesher {

// Config Implementation
Config::Config(const PinConfig& pins, const RadioConfig& radio,
               const ProtocolConfig& protocol, uint32_t sleepDuration,
               bool enableDeepSleep)
    : pinConfig_(pins),
      radioConfig_(radio),
      protocolConfig_(protocol),
      sleepDuration_(sleepDuration),
      enableDeepSleep_(enableDeepSleep) {}

void Config::setPinConfig(const PinConfig& config) {
    pinConfig_ = config;
}

void Config::setRadioConfig(const RadioConfig& config) {
    radioConfig_ = config;
}

void Config::setProtocolConfig(const ProtocolConfig& config) {
    // Stored as given. IsValid() and Validate() report what is wrong, and
    // the builder gives no instance for an invalid configuration.
    protocolConfig_ = config;
}

void Config::setSleepDuration(uint32_t duration) {
    sleepDuration_ = duration;
}

void Config::setDeepSleepEnabled(bool enable) {
    enableDeepSleep_ = enable;
}

Config Config::CreateDefault() {
    return Config{};
}

bool Config::IsValid() const {
    return pinConfig_.IsValid() && radioConfig_.IsValid() &&
           protocolConfig_.IsValid() && dutyCycleConfig_.IsValid() &&
           sleepDuration_ > 0;
}

std::string Config::Validate() const {
    std::string errors;
    if (!pinConfig_.IsValid()) {
        errors += "Pin config errors: " + pinConfig_.Validate();
    }
    if (!radioConfig_.IsValid()) {
        errors += "Radio config errors: " + radioConfig_.Validate();
    }
    if (!protocolConfig_.IsValid()) {
        errors += "Protocol config errors: " + protocolConfig_.Validate();
    }
    if (!dutyCycleConfig_.IsValid()) {
        errors += "Duty cycle window or limit out of range. ";
    }
    if (sleepDuration_ == 0) {
        errors += "Invalid sleep duration. ";
    }
    return errors;
}

Result Config::Check() const {
    if (IsValid()) {
        return Result::Success();
    }
    return Result(LoraMesherErrorCode::kInvalidParameter,
                  "Invalid configuration: " + Validate());
}

}  // namespace loramesher