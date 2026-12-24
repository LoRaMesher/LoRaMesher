/**
 * @file nvs_security_store.hpp
 * @brief Security record store in ESP32 non-volatile storage (flash)
 */

#pragma once

#include "security/build_options.hpp"

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE

#if defined(ESP_PLATFORM)

#include <string>

#include "security/security_store.hpp"

namespace loramesher {
namespace security {

/**
 * @brief Keeps the record as one blob in an NVS namespace
 *
 * Store() commits before it returns, so a value is on flash when the caller
 * starts to use it. NVS must be initialised (nvs_flash_init) by the
 * application or the Arduino core.
 */
class NvsSecurityStore : public ISecurityStore {
   public:
    /**
     * @param name_space NVS namespace, at most 15 characters
     * @param key Key of the blob inside the namespace, at most 15 characters
     */
    explicit NvsSecurityStore(std::string name_space = "loramesher",
                              std::string key = "sec_record");

    Result Load(SecurityRecord& record) override;
    Result Store(const SecurityRecord& record) override;

   private:
    std::string name_space_;
    std::string key_;
};

}  // namespace security
}  // namespace loramesher

#endif  // ESP_PLATFORM

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE
