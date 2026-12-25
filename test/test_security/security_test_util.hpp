/**
 * @file security_test_util.hpp
 * @brief Helpers shared by the tests of the authenticated mode
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "security/security_events.hpp"
#include "security/tag_context.hpp"

namespace loramesher {
namespace security {
namespace test {

/// Bytes of a hexadecimal string, spaces ignored
inline std::vector<uint8_t> Hex(const std::string& text) {
    std::vector<uint8_t> bytes;
    int high = -1;
    for (const char c : text) {
        int value = -1;
        if (c >= '0' && c <= '9') {
            value = c - '0';
        } else if (c >= 'a' && c <= 'f') {
            value = c - 'a' + 10;
        } else if (c >= 'A' && c <= 'F') {
            value = c - 'A' + 10;
        }
        if (value < 0) {
            continue;
        }
        if (high < 0) {
            high = value;
        } else {
            bytes.push_back(static_cast<uint8_t>((high << 4) | value));
            high = -1;
        }
    }
    return bytes;
}

/// Network key of the test vectors of the specification
inline constexpr Key128 kVectorNetworkKey = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05,
                                             0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B,
                                             0x0C, 0x0D, 0x0E, 0x0F};

/// Common values of the test vectors
inline constexpr uint16_t kVectorNetworkId = 0xBEEF;
inline constexpr uint16_t kVectorOwner = 0x0A01;
inline constexpr uint32_t kVectorNetTime = 0x00002005;

/// One test vector: a plain frame, its context and the frame on air
struct TestVector {
    const char* name;
    TagDomain domain;
    uint16_t slot;
    const char* plain;   ///< Frame before sealing
    const char* extra;   ///< Extra tag input, not sent
    const char* on_air;  ///< Frame after sealing
};

/// V1 to V6 of the specification. V4 is the frame of V3 in the next slot.
inline const TestVector kTestVectors[] = {
    {"V1 beacon", TagDomain::kBeacon, 0,
     "ffff010a4113 265aefbe1400ee02010a0532000003 05200000", "",
     "ffff010ac11b265aefbe1400ee02010a0532000003052000004f9e08bc61ecd8dd"},
    {"V2 NM_CLAIM", TagDomain::kOrdinary, 9, "ffff020a4704 0703efbe", "",
     "ffff020ac7080703efbe38afebbb"},
    {"V3 DATA", TagDomain::kOrdinary, 12, "010a030a1109 020a052a 68656c6c6f",
     "", "010a030a910d020a052a68656c6c6f5a322d0c"},
    {"V4 DATA one slot later", TagDomain::kOrdinary, 13,
     "010a030a1109 020a052a 68656c6c6f", "",
     "010a030a910d020a052a68656c6c6fefe46092"},
    {"V5 JOIN_REQUEST", TagDomain::kOrdinary, 15,
     "010a050a420a 01020a020a00 03000000", "",
     "010a050ac20e01020a020a0003000000ead4a674"},
    {"V6 final JOIN_RESPONSE", TagDomain::kFinalJoinResponse, 16,
     "050a010a4309 efbe0100050a050a04", "03000000",
     "050a010ac30defbe0100050a050a040350927d"},
};

/// Bytes of tag of a test vector: the long one for a beacon
inline size_t VectorTagSize(const TestVector& vector) {
    return vector.domain == TagDomain::kBeacon ? kBeaconTagSize : kTagSize;
}

/// Context of a test vector
inline TagContext VectorContext(const TestVector& vector) {
    TagContext context;
    context.domain = vector.domain;
    context.network_id = kVectorNetworkId;
    context.owner = kVectorOwner;
    context.net_time = kVectorNetTime;
    context.slot = vector.slot;
    return context;
}

}  // namespace test
}  // namespace security
}  // namespace loramesher
