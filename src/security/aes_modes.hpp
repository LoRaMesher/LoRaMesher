/**
 * @file aes_modes.hpp
 * @brief CMAC built on any AES-128 block encryption
 */

#pragma once

#include "security/i_crypto_backend.hpp"

namespace loramesher {
namespace security {

/**
 * @brief One keyed AES-128 block encryption
 *
 * CMAC only needs the encrypt direction of the cipher.
 */
class IAes128Block {
   public:
    /**
     * @brief Encrypt one 16-byte block
     *
     * @param in Block to encrypt
     * @param out Receives the encrypted block, may be the same buffer as in
     */
    virtual void EncryptBlock(const uint8_t* in, uint8_t* out) = 0;

   protected:
    ~IAes128Block() = default;
};

/**
 * @brief Compare two byte ranges without an early exit
 *
 * @return True when both ranges have the same size and content
 */
bool ConstantTimeEqual(std::span<const uint8_t> a, std::span<const uint8_t> b);

/**
 * @brief Overwrite a buffer with zeros in a way the compiler keeps
 */
void SecureZero(std::span<uint8_t> buffer);

/**
 * @brief CMAC over a keyed block cipher (RFC 4493), message given in parts
 *
 * The MAC is the one of the parts joined in their order. No copy of the
 * message is made.
 *
 * @param cipher Block cipher keyed with the MAC key
 * @param parts Parts of the message, any of them may be empty
 * @param mac Receives the full 16-byte MAC
 */
void Cmac(IAes128Block& cipher, std::span<const std::span<const uint8_t>> parts,
          AesBlock& mac);

/**
 * @brief First CMAC subkey of a keyed block cipher (K1 of RFC 4493)
 *
 * It depends on the key alone, so a caller that computes many MACs under
 * one key computes it once.
 */
void CmacSubkey(IAes128Block& cipher, AesBlock& subkey);

/// CMAC as Cmac(), with the first subkey of the cipher given by the caller
void CmacWithSubkey(IAes128Block& cipher, const AesBlock& first_subkey,
                    std::span<const std::span<const uint8_t>> parts,
                    AesBlock& mac);

/// CMAC of a message in one piece
void Cmac(IAes128Block& cipher, std::span<const uint8_t> message,
          AesBlock& mac);

}  // namespace security
}  // namespace loramesher
