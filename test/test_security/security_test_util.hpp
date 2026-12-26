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

/// One test vector: a plain frame, its context, the frame with its tag
/// and the frame on air
struct TestVector {
    const char* name;
    TagDomain domain;
    uint16_t slot;
    const char* plain;   ///< Frame before sealing
    const char* extra;   ///< Extra tag input, not sent
    const char* tagged;  ///< Frame with its tag, nothing encrypted
    const char* seed;    ///< Seed of the keystream
    const char* on_air;  ///< Frame as sent
};

/// V1 to V6 of the specification. V4 is the frame of V3 in the next slot.
/// The values were computed with the Python package cryptography (CMAC and
/// AES in counter mode), not with this library.
inline const TestVector kTestVectors[] = {
    {"V1 beacon", TagDomain::kBeacon, 0,
     "ffff010a4116 4e5aefbe1400ee02010a0532000003 054000 05200000", "",
     "ffff010ac91e4e5aefbe1400ee02010a053200000305400005200000bc6d819f6aca11"
     "8b",
     "df50a088790b75e94957084db42e7d00",
     "b6b02d3bc91e4ecf11faef214fdf8a9e15b166f097a4079c4efab313bc6d819f6aca11"
     "8b"},
    {"V2 NM_CLAIM", TagDomain::kOrdinary, 9, "ffff020a4704 0703efbe", "",
     "ffff020acf080703efbe2812695f", "d76408f00ff2f1c44e82f5b99760e900",
     "bc7ecaf4cf08c2e79b492812695f"},
    {"V3 DATA", TagDomain::kOrdinary, 12, "010a030a1109 020a052a 68656c6c6f",
     "", "010a030a990d020a052a68656c6c6fad2e16f8",
     "ca191f1d0c90e0d1ca236a5a1e6b3700",
     "4225373c990d3f7e4246ff805d7339ad2e16f8"},
    {"V4 DATA one slot later", TagDomain::kOrdinary, 13,
     "010a030a1109 020a052a 68656c6c6f", "",
     "010a030a990d020a052a68656c6c6fea3aefee",
     "a3b6df299d11f0427b689dc9e5654800",
     "92b15f16990dd2e09176b6149d222aea3aefee"},
    {"V5 JOIN_REQUEST", TagDomain::kOrdinary, 15,
     "010a050a420a 01020a020a00 03000000", "",
     "010a050aca0e01020a020a0003000000e7a6a584",
     "2cab700c426b26d60202d35cb1827300",
     "d7a92d2dca0e0477459cb0e3959fb4c4e7a6a584"},
    {"V6 final JOIN_RESPONSE", TagDomain::kFinalJoinResponse, 16,
     "050a010a4309 efbe0100050a050a04", "03000000",
     "050a010acb0defbe0100050a050a041bcb004e",
     "1b829b0ba18a9fc1b3b3144834762800",
     "3d50122fcb0dae18404dcdc2b9c1b61bcb004e"},
};

/// The three keys derived from the network key of the vectors
inline constexpr const char* kVectorTagKey = "e8e3c64b8ebfa6d49f191cb24473e6f6";
inline constexpr const char* kVectorSeedKey =
    "347c8341424c925c09ceaaff4d338782";
inline constexpr const char* kVectorStreamKey =
    "3204039b84201cab1ac5d3407b8e7865";

/// A frame of the largest size, 255 bytes on air, sealed in the context of
/// V3: header 010a030a11f5 and 245 body bytes (7 * i + 3) mod 256
inline constexpr const char* kVectorLongOnAir =
    "06d327b399f91f5cc93a6a495914b1fb202d64545774ba5246ab3623e6e2dfe2ed51edf0"
    "7e6907fc960dc44c8607ab6fa21c8df9aa0e3038dd6f018abd50603e4aa2650768e06fa2"
    "3ba6562af01c6936d5767e227ea0c24fc898d4702255d1a24754da0fd1ef1a2244cdb359"
    "3348757de4157f68f2833fb6ec25c8ecac73fb369e77ab2cf1425cab6131bc4d0bb5640d"
    "c4600ab1429a52c65858e2aae399f09a4783074b31c3a5e184d9c76c2f022d0d7075675a"
    "4354ae5bd2418ad4c67d9d2c9a1bf69e19192789a9216169cf503a3b1f4b3a983057db58"
    "ddb437c0f45fe4bdea058de45ad490b8a309c08520ce5a607fa703786e249cd1f662cd08"
    "6d99c3";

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
