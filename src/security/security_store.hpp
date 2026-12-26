/**
 * @file security_store.hpp
 * @brief The record the authenticated mode keeps in non-volatile memory
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "types/error_codes/result.hpp"
#include "utils/compat/span.hpp"

namespace loramesher {
namespace security {

/// Size of the encoded record, in bytes
constexpr size_t kSecurityRecordSize = 20;

/// Values that must survive a power loss
struct SecurityRecord {
    uint32_t key_check = 0;      ///< Identifies the key the record belongs to
    uint32_t reserved_term = 0;  ///< Highest term the node may have used
    uint32_t boot_number = 0;    ///< Source of the join challenges
    uint32_t fail_stored = 0;    ///< Failed tag checks, in steps of 1,024

    bool operator==(const SecurityRecord& other) const {
        return key_check == other.key_check &&
               reserved_term == other.reserved_term &&
               boot_number == other.boot_number &&
               fail_stored == other.fail_stored;
    }
};

/**
 * @brief Non-volatile home of the security record
 *
 * Store() returns only after the record is durable: the caller uses a value
 * only after the write that covers it has returned success.
 */
class ISecurityStore {
   public:
    virtual ~ISecurityStore() = default;

    /**
     * @brief Reads the record
     *
     * A store that holds no record yet returns success and leaves a
     * default record. kSerializationError means that a record is stored and
     * cannot be decoded. Any other error means the store could not be read.
     */
    virtual Result Load(SecurityRecord& record) = 0;

    /// Writes the record and returns once it is durable
    virtual Result Store(const SecurityRecord& record) = 0;
};

/**
 * @brief Encodes a record: magic (1), version (1), key check (4), reserved
 * term (4), boot number (4), failed checks (4), CRC-16 (2), little-endian
 */
std::array<uint8_t, kSecurityRecordSize> EncodeSecurityRecord(
    const SecurityRecord& record);

/// Decodes a record, nothing when the size, magic, version or CRC is wrong
std::optional<SecurityRecord> DecodeSecurityRecord(
    std::span<const uint8_t> bytes);

}  // namespace security
}  // namespace loramesher
