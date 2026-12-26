/**
 * @file nvs_security_store.cpp
 * @brief Security record store in ESP32 non-volatile storage (flash)
 */

#include "security/build_options.hpp"

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE

#include "security/nvs_security_store.hpp"

#if defined(ESP_PLATFORM)

#include <nvs.h>

#include <utility>

namespace loramesher {
namespace security {

NvsSecurityStore::NvsSecurityStore(std::string name_space, std::string key)
    : name_space_(std::move(name_space)), key_(std::move(key)) {}

Result NvsSecurityStore::Load(SecurityRecord& record) {
    // Opening for writing creates a missing namespace, so a failure here is
    // a real error and never an empty store
    nvs_handle_t handle;
    if (nvs_open(name_space_.c_str(), NVS_READWRITE, &handle) != ESP_OK) {
        return Result(LoraMesherErrorCode::kHardwareError,
                      "Cannot open NVS namespace");
    }
    uint8_t blob[kSecurityRecordSize];
    size_t size = sizeof(blob);
    const esp_err_t status = nvs_get_blob(handle, key_.c_str(), blob, &size);
    nvs_close(handle);

    if (status == ESP_ERR_NVS_NOT_FOUND) {
        record = SecurityRecord{};
        return Result::Success();
    }
    if (status == ESP_ERR_NVS_INVALID_LENGTH) {
        return Result(LoraMesherErrorCode::kSerializationError,
                      "Security record in NVS has a wrong size");
    }
    if (status != ESP_OK) {
        return Result(LoraMesherErrorCode::kHardwareError,
                      "Cannot read security record from NVS");
    }
    auto decoded = DecodeSecurityRecord(std::span<const uint8_t>(blob, size));
    if (!decoded) {
        return Result(LoraMesherErrorCode::kSerializationError,
                      "Security record in NVS is corrupt");
    }
    record = *decoded;
    return Result::Success();
}

Result NvsSecurityStore::Store(const SecurityRecord& record) {
    nvs_handle_t handle;
    if (nvs_open(name_space_.c_str(), NVS_READWRITE, &handle) != ESP_OK) {
        return Result(LoraMesherErrorCode::kHardwareError,
                      "Cannot open NVS namespace");
    }
    const auto blob = EncodeSecurityRecord(record);
    esp_err_t status =
        nvs_set_blob(handle, key_.c_str(), blob.data(), blob.size());
    if (status == ESP_OK) {
        status = nvs_commit(handle);
    }
    nvs_close(handle);
    if (status != ESP_OK) {
        return Result(LoraMesherErrorCode::kHardwareError,
                      "Cannot write security record to NVS");
    }
    return Result::Success();
}

}  // namespace security
}  // namespace loramesher

#endif  // ESP_PLATFORM

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE
