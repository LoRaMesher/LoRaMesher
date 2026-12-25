/**
 * @file kdf.cpp
 * @brief Derivation of a key from the network key
 */

#include "security/build_options.hpp"

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE

#include "security/kdf.hpp"

namespace loramesher {
namespace security {

CryptoStatus DeriveKey(const ICryptoBackend& backend, const Aes128Key& parent,
                       const char label[4], uint8_t x, Aes128Key& key) {
    const uint8_t input[5] = {
        static_cast<uint8_t>(label[0]), static_cast<uint8_t>(label[1]),
        static_cast<uint8_t>(label[2]), static_cast<uint8_t>(label[3]), x};
    return backend.Cmac(parent, input, key);
}

}  // namespace security
}  // namespace loramesher

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE
