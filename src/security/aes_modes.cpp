/**
 * @file aes_modes.cpp
 * @brief CMAC built on any AES-128 block encryption
 */

#include "security/build_options.hpp"

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE

#include "security/aes_modes.hpp"

namespace loramesher {
namespace security {

namespace {

/// Double a value in GF(2^128), the CMAC subkey step
void DoubleBlock(AesBlock& block) {
    const uint8_t carry = block[0] >> 7;
    for (size_t i = 0; i + 1 < kAesBlockSize; ++i) {
        block[i] = static_cast<uint8_t>((block[i] << 1) | (block[i + 1] >> 7));
    }
    block[kAesBlockSize - 1] = static_cast<uint8_t>(
        (block[kAesBlockSize - 1] << 1) ^ (0x87 & (0 - carry)));
}

}  // namespace

bool ConstantTimeEqual(std::span<const uint8_t> a, std::span<const uint8_t> b) {
    if (a.size() != b.size()) {
        return false;
    }
    volatile uint8_t difference = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        difference = difference | (a[i] ^ b[i]);
    }
    return difference == 0;
}

void SecureZero(std::span<uint8_t> buffer) {
    volatile uint8_t* bytes = buffer.data();
    for (size_t i = 0; i < buffer.size(); ++i) {
        bytes[i] = 0;
    }
}

void CmacSubkey(IAes128Block& cipher, AesBlock& subkey) {
    subkey.fill(0);
    cipher.EncryptBlock(subkey.data(), subkey.data());
    DoubleBlock(subkey);
}

void Cmac(IAes128Block& cipher, std::span<const std::span<const uint8_t>> parts,
          AesBlock& mac) {
    AesBlock subkey{};
    CmacSubkey(cipher, subkey);
    CmacWithSubkey(cipher, subkey, parts, mac);
    SecureZero(subkey);
}

void CmacWithSubkey(IAes128Block& cipher, const AesBlock& first_subkey,
                    std::span<const std::span<const uint8_t>> parts,
                    AesBlock& mac) {
    AesBlock subkey = first_subkey;

    // The state holds the bytes of the block that is being filled. A full
    // block is encrypted only when one more byte follows, so the last
    // block, full or not, stays for the final step.
    AesBlock state{};
    size_t filled = 0;
    for (const std::span<const uint8_t> part : parts) {
        for (const uint8_t byte : part) {
            if (filled == kAesBlockSize) {
                cipher.EncryptBlock(state.data(), state.data());
                filled = 0;
            }
            state[filled++] ^= byte;
        }
    }
    if (filled != kAesBlockSize) {
        // An incomplete last block takes the padding and the second subkey
        state[filled] ^= 0x80;
        DoubleBlock(subkey);
    }
    for (size_t i = 0; i < kAesBlockSize; ++i) {
        state[i] ^= subkey[i];
    }
    cipher.EncryptBlock(state.data(), mac.data());
    SecureZero(subkey);
    SecureZero(state);
}

void Cmac(IAes128Block& cipher, std::span<const uint8_t> message,
          AesBlock& mac) {
    const std::span<const uint8_t> parts[1] = {message};
    Cmac(cipher, parts, mac);
}

}  // namespace security
}  // namespace loramesher

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE
