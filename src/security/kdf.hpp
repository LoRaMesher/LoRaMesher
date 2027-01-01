/**
 * @file kdf.hpp
 * @brief Derivation of a key from the network key
 */

#pragma once

#include "security/i_crypto_backend.hpp"

namespace loramesher {
namespace security {

/**
 * @brief KDF(K, label, x) = AES-CMAC(K, label followed by x), full 16-byte output
 *
 * @param backend Crypto backend
 * @param parent Parent key K
 * @param label Four ASCII bytes, no terminator
 * @param x One byte that tells apart keys of one label
 * @param key Receives the derived key
 * @return kOk, or kBackendError with key zeroed
 */
CryptoStatus DeriveKey(const ICryptoBackend& backend, const Aes128Key& parent,
                       const char label[4], uint8_t x, Aes128Key& key);

}  // namespace security
}  // namespace loramesher
