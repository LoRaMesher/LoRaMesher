/**
 * @file i_crypto_backend.hpp
 * @brief Interface of the AES-128 primitives used to protect frames
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "utils/compat/span.hpp"

namespace loramesher {
namespace security {

/// Size of an AES block and of an AES-128 key, in bytes
constexpr size_t kAesBlockSize = 16;
/// Shortest truncated CMAC tag, in bytes
constexpr size_t kCmacMinTagSize = 4;
/// Full CMAC tag length, in bytes
constexpr size_t kCmacMaxTagSize = kAesBlockSize;

using AesBlock = std::array<uint8_t, kAesBlockSize>;
using Aes128Key = std::array<uint8_t, kAesBlockSize>;

/**
 * @brief Outcome of a crypto primitive
 *
 * A plain enum keeps the failure path free of heap allocation. A frame with
 * a bad tag is an expected event on a radio link.
 */
enum class CryptoStatus : uint8_t {
    kOk = 0,           ///< Operation completed
    kInvalidArgument,  ///< A length is outside what the primitive accepts
    kBackendError,     ///< The AES implementation reported a failure
};

/**
 * @brief AES-128 block and CMAC behind one interface
 *
 * Every call takes the key, so one backend serves any number of keys. Calls
 * work on caller buffers and do not allocate. A backend may keep the key
 * schedules of the keys it used last, so one backend object is used from
 * one task.
 */
class ICryptoBackend {
   public:
    virtual ~ICryptoBackend() = default;

    /**
     * @brief Compute the AES-128-CMAC of a message given in parts (RFC 4493)
     *
     * The MAC is the one of the parts joined in their order.
     *
     * @param key AES-128 key
     * @param parts Parts of the message, any of them may be empty
     * @param mac Receives the leading bytes of the MAC. Its size selects the
     *        tag length, from kCmacMinTagSize to kCmacMaxTagSize
     * @return kOk, kInvalidArgument with mac left untouched, or
     *         kBackendError with mac zeroed
     */
    virtual CryptoStatus CmacParts(
        const Aes128Key& key, std::span<const std::span<const uint8_t>> parts,
        std::span<uint8_t> mac) const = 0;

    /// AES-128-CMAC of a message in one piece, see CmacParts()
    CryptoStatus Cmac(const Aes128Key& key, std::span<const uint8_t> message,
                      std::span<uint8_t> mac) const {
        const std::span<const uint8_t> parts[1] = {message};
        return CmacParts(key, parts, mac);
    }

    /**
     * @brief Encrypt one block with AES-128
     *
     * @param key AES-128 key
     * @param input Block to encrypt
     * @param output Receives the encrypted block, may be the same as input
     * @return kOk, or kBackendError with output zeroed
     */
    virtual CryptoStatus EncryptBlock(const Aes128Key& key,
                                      const AesBlock& input,
                                      AesBlock& output) const = 0;

    /**
     * @brief Drop everything the backend keeps of a key
     *
     * A backend that keeps key schedules or other values made from a key
     * overwrites those of @p key. The next call with that key builds them
     * again. A backend that keeps nothing has nothing to do.
     *
     * @param key Key that is not used again soon, or must not stay in memory
     */
    virtual void Forget(const Aes128Key& key) const { (void)key; }
};

}  // namespace security
}  // namespace loramesher
