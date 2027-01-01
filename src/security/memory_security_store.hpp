/**
 * @file memory_security_store.hpp
 * @brief Security record store in RAM, for native builds and tests
 */

#pragma once

#include "security/build_options.hpp"

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE

#include <array>
#include <cstdint>

#include "security/security_store.hpp"

namespace loramesher {
namespace security {

/**
 * @brief Keeps the encoded record in memory
 *
 * The content lives as long as the object, so a test models a restart by
 * building a new node around the same store. A test can make the next
 * writes fail to model a power loss during a write.
 */
class MemorySecurityStore : public ISecurityStore {
   public:
    Result Load(SecurityRecord& record) override {
        ++load_count_;
        if (!has_record_) {
            record = SecurityRecord{};
            return Result::Success();
        }
        auto decoded = DecodeSecurityRecord(bytes_);
        if (!decoded) {
            return Result(LoraMesherErrorCode::kSerializationError,
                          "Security record is corrupt");
        }
        record = *decoded;
        return Result::Success();
    }

    Result Store(const SecurityRecord& record) override {
        if (failing_writes_ > 0) {
            --failing_writes_;
            return Result(LoraMesherErrorCode::kHardwareError,
                          "Security record write failed");
        }
        bytes_ = EncodeSecurityRecord(record);
        has_record_ = true;
        ++store_count_;
        return Result::Success();
    }

    /// Damages the stored record: its check value no longer matches
    void CorruptRecord() {
        has_record_ = true;
        bytes_[0] ^= 0xFF;
    }

    /// Makes the next @p count writes fail and leave the record unchanged
    void FailNextWrites(uint32_t count) { failing_writes_ = count; }

    /// Number of writes that succeeded
    uint32_t store_count() const { return store_count_; }

    /// Number of reads
    uint32_t load_count() const { return load_count_; }

    /// Whether a record was written
    bool has_record() const { return has_record_; }

    /// The encoded record as stored
    const std::array<uint8_t, kSecurityRecordSize>& bytes() const {
        return bytes_;
    }

   private:
    std::array<uint8_t, kSecurityRecordSize> bytes_{};
    bool has_record_ = false;
    uint32_t failing_writes_ = 0;
    uint32_t store_count_ = 0;
    uint32_t load_count_ = 0;
};

}  // namespace security
}  // namespace loramesher

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE
