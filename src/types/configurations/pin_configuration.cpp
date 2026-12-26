#include "pin_configuration.hpp"
#include <string>

namespace loramesher {

// PinConfig Implementation
PinConfig::PinConfig(int8_t nss, int8_t reset, int8_t dio0, int8_t dio1,
                     int8_t sck, int8_t miso, int8_t mosi)
    : nss_(nss),
      reset_(reset),
      dio0_(dio0),
      dio1_(dio1),
      sck_(sck),
      miso_(miso),
      mosi_(mosi) {}

void PinConfig::setNss(int8_t nss) {
    nss_ = nss;
}

void PinConfig::setReset(int8_t reset) {
    reset_ = reset;
}

void PinConfig::setDio0(int8_t dio0) {
    dio0_ = dio0;
}

void PinConfig::setDio1(int8_t dio1) {
    dio1_ = dio1;
}

PinConfig PinConfig::CreateDefault() {
    return PinConfig{};  // Uses default constructor values
}

bool PinConfig::IsValid() const {
    return nss_ >= 0 && reset_ >= 0 && dio0_ >= 0 && dio1_ >= 0;
}

std::string PinConfig::Validate() const {
    std::string errors;
    if (nss_ < 0)
        errors += "Invalid NSS pin. ";
    if (reset_ < 0)
        errors += "Invalid Reset pin. ";
    if (dio0_ < 0)
        errors += "Invalid DIO0 pin. ";
    if (dio1_ < 0)
        errors += "Invalid DIO1 pin. ";
    return errors;
}

}  // namespace loramesher