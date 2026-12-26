/**
 * @file security_store.cpp
 * @brief Encoding of the security record
 */

#include "security/build_options.hpp"

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE

#include "security/security_store.hpp"

namespace loramesher {
namespace security {

namespace {

constexpr uint8_t kRecordMagic = 0xA7;
constexpr uint8_t kRecordVersion = 1;
constexpr size_t kCrcOffset = kSecurityRecordSize - 2;

/// CRC-16/CCITT-FALSE: polynomial 0x1021, initial value 0xFFFF
uint16_t Crc16(std::span<const uint8_t> data) {
    uint16_t crc = 0xFFFF;
    for (uint8_t byte : data) {
        crc = static_cast<uint16_t>(crc ^ (static_cast<uint16_t>(byte) << 8));
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x8000) ? static_cast<uint16_t>((crc << 1) ^ 0x1021)
                                 : static_cast<uint16_t>(crc << 1);
        }
    }
    return crc;
}

void PutUint32(uint8_t* out, uint32_t value) {
    out[0] = static_cast<uint8_t>(value & 0xFF);
    out[1] = static_cast<uint8_t>((value >> 8) & 0xFF);
    out[2] = static_cast<uint8_t>((value >> 16) & 0xFF);
    out[3] = static_cast<uint8_t>((value >> 24) & 0xFF);
}

uint32_t GetUint32(const uint8_t* in) {
    return static_cast<uint32_t>(in[0]) | (static_cast<uint32_t>(in[1]) << 8) |
           (static_cast<uint32_t>(in[2]) << 16) |
           (static_cast<uint32_t>(in[3]) << 24);
}

}  // namespace

std::array<uint8_t, kSecurityRecordSize> EncodeSecurityRecord(
    const SecurityRecord& record) {
    std::array<uint8_t, kSecurityRecordSize> bytes{};
    bytes[0] = kRecordMagic;
    bytes[1] = kRecordVersion;
    PutUint32(&bytes[2], record.key_check);
    PutUint32(&bytes[6], record.reserved_term);
    PutUint32(&bytes[10], record.boot_number);
    PutUint32(&bytes[14], record.fail_stored);
    const uint16_t crc =
        Crc16(std::span<const uint8_t>(bytes.data(), kCrcOffset));
    bytes[kCrcOffset] = static_cast<uint8_t>(crc & 0xFF);
    bytes[kCrcOffset + 1] = static_cast<uint8_t>(crc >> 8);
    return bytes;
}

std::optional<SecurityRecord> DecodeSecurityRecord(
    std::span<const uint8_t> bytes) {
    if (bytes.size() != kSecurityRecordSize || bytes[0] != kRecordMagic ||
        bytes[1] != kRecordVersion) {
        return std::nullopt;
    }
    const uint16_t crc = Crc16(bytes.first(kCrcOffset));
    const uint16_t stored = static_cast<uint16_t>(
        bytes[kCrcOffset] |
        (static_cast<uint16_t>(bytes[kCrcOffset + 1]) << 8));
    if (crc != stored) {
        return std::nullopt;
    }
    SecurityRecord record;
    record.key_check = GetUint32(&bytes[2]);
    record.reserved_term = GetUint32(&bytes[6]);
    record.boot_number = GetUint32(&bytes[10]);
    record.fail_stored = GetUint32(&bytes[14]);
    return record;
}

}  // namespace security
}  // namespace loramesher

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE
