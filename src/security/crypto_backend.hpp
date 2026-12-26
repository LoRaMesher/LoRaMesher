/**
 * @file crypto_backend.hpp
 * @brief Crypto backends for the supported platforms
 */

#pragma once

#include <array>
#include <cstring>
#include <optional>

#include "security/aes_modes.hpp"
#include "security/i_crypto_backend.hpp"
#include "security/mbedtls_aes128.hpp"
#include "security/software_aes128.hpp"

namespace loramesher {
namespace security {

/**
 * @brief ICryptoBackend over one AES-128 block implementation
 *
 * The CMAC code is the same for every block implementation, so a
 * platform only supplies the block encryption. The block object, with its
 * key schedule, is built once per key. The backend keeps the block objects
 * and the CMAC subkeys of the three keys used last, which are the three
 * keys a node derives from its network key, until the backend is destroyed
 * or a key is forgotten. A backend object is used from one task.
 *
 * @tparam Block Block cipher constructible from an Aes128Key, derived from
 *         IAes128Block, with an IsHealthy() accessor
 */
template <typename Block>
class BlockCryptoBackend final : public ICryptoBackend {
   public:
    CryptoStatus CmacParts(const Aes128Key& key,
                           std::span<const std::span<const uint8_t>> parts,
                           std::span<uint8_t> mac) const override {
        if (!IsCmacTagSize(mac.size())) {
            return CryptoStatus::kInvalidArgument;
        }
        AesBlock full_mac{};
        Kept& kept = KeptFor(key);
        Block& block = *kept.block;
        if (!kept.has_subkey) {
            // The subkey depends on the key alone and is made once
            CmacSubkey(block, kept.subkey);
            kept.has_subkey = block.IsHealthy();
        }
        CmacWithSubkey(block, kept.subkey, parts, full_mac);
        const CryptoStatus status =
            block.IsHealthy() ? CryptoStatus::kOk : CryptoStatus::kBackendError;
        if (status == CryptoStatus::kOk) {
            std::memcpy(mac.data(), full_mac.data(), mac.size());
        } else {
            SecureZero(mac);
        }
        SecureZero(full_mac);
        return status;
    }

    CryptoStatus EncryptBlock(const Aes128Key& key, const AesBlock& input,
                              AesBlock& output) const override {
        Block& block = *KeptFor(key).block;
        block.EncryptBlock(input.data(), output.data());
        if (!block.IsHealthy()) {
            SecureZero(output);
            return CryptoStatus::kBackendError;
        }
        return CryptoStatus::kOk;
    }

    /// Key schedules built since the backend was created
    uint32_t key_schedule_count() const { return key_schedule_count_; }

    /// Keys whose block objects are kept: tag, keystream seed and keystream
    static constexpr size_t kKeptKeys = 3;

    void Forget(const Aes128Key& key) const override {
        for (Kept& kept : kept_) {
            if (kept.block && ConstantTimeEqual(kept.key, key)) {
                kept.Clear();
            }
        }
    }

    ~BlockCryptoBackend() override {
        for (Kept& kept : kept_) {
            kept.Clear();
        }
    }

   private:
    static bool IsCmacTagSize(size_t size) {
        return size >= kCmacMinTagSize && size <= kCmacMaxTagSize;
    }

    struct Kept {
        std::optional<Block> block;
        Aes128Key key{};
        AesBlock subkey{};  ///< First CMAC subkey of the key
        bool has_subkey = false;

        /// Overwrites the key, its subkey and its key schedule
        void Clear() {
            block.reset();
            SecureZero(key);
            SecureZero(subkey);
            has_subkey = false;
        }
    };

    /**
     * @brief The block cipher of a key, built once and kept until
     * kKeptKeys other keys have been used or the key is forgotten
     */
    Kept& KeptFor(const Aes128Key& key) const {
        Kept* free_place = nullptr;
        for (Kept& kept : kept_) {
            if (!kept.block) {
                if (free_place == nullptr) {
                    free_place = &kept;
                }
            } else if (ConstantTimeEqual(kept.key, key)) {
                return kept;
            }
        }
        Kept* place = free_place;
        if (place == nullptr) {
            // No place is free: the places are taken in turn
            place = &kept_[next_];
            next_ = (next_ + 1) % kKeptKeys;
        }
        place->Clear();
        place->block.emplace(key);
        place->key = key;
        ++key_schedule_count_;
        return *place;
    }

    mutable std::array<Kept, kKeptKeys> kept_{};
    mutable size_t next_ = 0;
    mutable uint32_t key_schedule_count_ = 0;
};

/// Backend that runs everywhere, used by native builds and plain MCUs
using PortableCryptoBackend = BlockCryptoBackend<SoftwareAes128>;

#if LORAMESHER_SECURITY_USE_MBEDTLS
/// Backend on the mbedTLS AES module, hardware accelerated on ESP32
using MbedTlsCryptoBackend = BlockCryptoBackend<MbedTlsAes128>;

using DefaultCryptoBackend = MbedTlsCryptoBackend;
#else
using DefaultCryptoBackend = PortableCryptoBackend;
#endif

}  // namespace security
}  // namespace loramesher
