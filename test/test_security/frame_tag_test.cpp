/**
 * @file frame_tag_test.cpp
 * @brief Tag of a frame: test vectors, length rules and bit flips
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

#include "security/build_options.hpp"
#include "security/crypto_backend.hpp"
#include "security/frame_tag.hpp"
#include "security/timing_proof.hpp"
#include "security_test_util.hpp"
#include "utils/lora_airtime.hpp"

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE

namespace loramesher {
namespace security {
namespace {

using test::Hex;
using test::kTestVectors;
using test::TestVector;
using test::VectorContext;

/// Seals and verifies every vector of the specification with @p backend
void CheckVectors(std::shared_ptr<const ICryptoBackend> backend) {
    FrameTagger tagger(std::move(backend));
    ASSERT_TRUE(tagger.SetNetworkKey(test::kVectorNetworkKey));
    for (const TestVector& vector : kTestVectors) {
        SCOPED_TRACE(vector.name);
        const std::vector<uint8_t> extra = Hex(vector.extra);
        const std::vector<uint8_t> on_air = Hex(vector.on_air);

        // A beacon has the long tag, every other frame the short one
        const size_t tag_size = test::VectorTagSize(vector);

        std::vector<uint8_t> frame = Hex(vector.plain);
        ASSERT_TRUE(tagger.Seal(VectorContext(vector), frame, extra, tag_size));
        EXPECT_EQ(frame, on_air);

        EXPECT_TRUE(
            tagger.Verify(VectorContext(vector), on_air, extra, tag_size));
        // The tag of the other length does not verify
        EXPECT_FALSE(
            tagger.Verify(VectorContext(vector), on_air, extra,
                          tag_size == kTagSize ? kBeaconTagSize : kTagSize));
        EXPECT_EQ(ClassifyFrame(on_air), FrameShape::kProtected);

        std::vector<uint8_t> stripped = on_air;
        ASSERT_TRUE(StripTag(stripped, tag_size));
        EXPECT_EQ(stripped, Hex(vector.plain));
    }
}

// Section 13 test 1, portable backend. Lean: safe_honest_tag_verifies,
// safe_aad_injective.
TEST(FrameTagVectors, PortableBackendMatchesTheSpecification) {
    CheckVectors(std::make_shared<PortableCryptoBackend>());
}

// Section 13 test 1, mbedTLS backend. Lean: safe_honest_tag_verifies,
// safe_aad_injective.
TEST(FrameTagVectors, MbedTlsBackendMatchesTheSpecification) {
#if LORAMESHER_SECURITY_USE_MBEDTLS
    CheckVectors(std::make_shared<MbedTlsCryptoBackend>());
#else
    GTEST_SKIP() << "Built without mbedTLS "
                    "(-DLORAMESHER_SECURITY_USE_MBEDTLS=1 not set)";
#endif
}

// The backend a node uses when none is given runs the vectors as well
TEST(FrameTagVectors, DefaultBackendMatchesTheSpecification) {
    CheckVectors(nullptr);
}

// The tag key is derived from the network key with the label "LMT1"
TEST(FrameTagVectors, TagKeyIsDerivedWithItsLabel) {
    PortableCryptoBackend backend;
    Aes128Key network_key{};
    std::copy(test::kVectorNetworkKey.begin(), test::kVectorNetworkKey.end(),
              network_key.begin());
    const std::vector<uint8_t> label = Hex("4c4d543100");
    AesBlock tag_key{};
    ASSERT_EQ(backend.Cmac(network_key, label, tag_key), CryptoStatus::kOk);
    EXPECT_EQ(std::vector<uint8_t>(tag_key.begin(), tag_key.end()),
              Hex("e8e3c64b8ebfa6d49f191cb24473e6f6"));
}

// The 13 context bytes of vector V3, in the order of the specification
TEST(FrameTagContext, EncodesLittleEndianFields) {
    const auto bytes = EncodeContext(VectorContext(kTestVectors[2]));
    EXPECT_EQ(std::vector<uint8_t>(bytes.begin(), bytes.end()),
              Hex("01 efbe 010a 05200000 0c00 0000"));
    const auto beacon = EncodeContext(VectorContext(kTestVectors[0]));
    EXPECT_EQ(std::vector<uint8_t>(beacon.begin(), beacon.end()),
              Hex("02 efbe 010a 05200000 0000 0000"));
}

// Section 13 test 3 at the level of the tag. Lean:
// safe_replay_other_slot_refused, risk_aad_without_slot.
TEST(FrameTagContext, FrameOfOneSlotFailsInTheNext) {
    FrameTagger tagger;
    ASSERT_TRUE(tagger.SetNetworkKey(test::kVectorNetworkKey));
    const std::vector<uint8_t> v3 = Hex(kTestVectors[2].on_air);
    EXPECT_TRUE(tagger.Verify(VectorContext(kTestVectors[2]), v3, {}));
    // V4 is the context one slot later
    EXPECT_FALSE(tagger.Verify(VectorContext(kTestVectors[3]), v3, {}));
    TagContext next_superframe = VectorContext(kTestVectors[2]);
    ++next_superframe.net_time;
    EXPECT_FALSE(tagger.Verify(next_superframe, v3, {}));
}

// Every field of the context changes the tag. Lean: safe_domain_separation,
// safe_aad_injective.
TEST(FrameTagContext, EveryContextFieldIsBound) {
    FrameTagger tagger;
    ASSERT_TRUE(tagger.SetNetworkKey(test::kVectorNetworkKey));
    const std::vector<uint8_t> frame = Hex(kTestVectors[2].on_air);
    const TagContext good = VectorContext(kTestVectors[2]);

    TagContext other = good;
    other.domain = TagDomain::kBeacon;
    EXPECT_FALSE(tagger.Verify(other, frame, {}));
    other = good;
    other.domain = TagDomain::kFinalJoinResponse;
    EXPECT_FALSE(tagger.Verify(other, frame, {}));
    other = good;
    other.network_id ^= 1;
    EXPECT_FALSE(tagger.Verify(other, frame, {}));
    other = good;
    other.owner ^= 0x0100;
    EXPECT_FALSE(tagger.Verify(other, frame, {}));
    other = good;
    other.net_time ^= 0x1000;
    EXPECT_FALSE(tagger.Verify(other, frame, {}));
    other = good;
    other.tx = 1;
    EXPECT_FALSE(tagger.Verify(other, frame, {}));

    // The extra input is bound too
    const std::vector<uint8_t> answer = Hex(kTestVectors[5].on_air);
    EXPECT_TRUE(
        tagger.Verify(VectorContext(kTestVectors[5]), answer, Hex("03000000")));
    EXPECT_FALSE(
        tagger.Verify(VectorContext(kTestVectors[5]), answer, Hex("03000001")));
    EXPECT_FALSE(tagger.Verify(VectorContext(kTestVectors[5]), answer, {}));
}

// Section 13 test 2. Lean: safe_domain_separation, risk_aad_without_header.
TEST(FrameTagBitFlips, EverySingleBitFlipIsRefused) {
    FrameTagger tagger;
    ASSERT_TRUE(tagger.SetNetworkKey(test::kVectorNetworkKey));
    for (const TestVector& vector : kTestVectors) {
        SCOPED_TRACE(vector.name);
        const std::vector<uint8_t> extra = Hex(vector.extra);
        const std::vector<uint8_t> on_air = Hex(vector.on_air);
        for (size_t bit = 0; bit < on_air.size() * 8; ++bit) {
            std::vector<uint8_t> flipped = on_air;
            flipped[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
            const bool accepted =
                ClassifyFrame(flipped) == FrameShape::kProtected &&
                tagger.Verify(VectorContext(vector), flipped, extra);
            EXPECT_FALSE(accepted) << "bit " << bit;
        }
    }
}

// Section 13 test 2, lengths: rule W2 refuses them without a tag check
TEST(FrameTagBitFlips, WrongLengthIsMalformedBeforeAnyTagCheck) {
    for (const TestVector& vector : kTestVectors) {
        SCOPED_TRACE(vector.name);
        const std::vector<uint8_t> on_air = Hex(vector.on_air);
        const uint32_t calls = FrameTagger::TotalCmacCalls();

        std::vector<uint8_t> shorter(on_air.begin(), on_air.end() - 1);
        EXPECT_EQ(ClassifyFrame(shorter), FrameShape::kMalformed);
        std::vector<uint8_t> longer = on_air;
        longer.push_back(0);
        EXPECT_EQ(ClassifyFrame(longer), FrameShape::kMalformed);

        EXPECT_EQ(FrameTagger::TotalCmacCalls(), calls);
    }
}

TEST(FrameTagShape, TypeBitsAndSizesDecideTheShape) {
    // No protected bit
    EXPECT_EQ(ClassifyFrame(Hex("010a030a1109 020a052a 68656c6c6f")),
              FrameShape::kPlain);
    // Shorter than a header
    EXPECT_EQ(ClassifyFrame(Hex("010a030a91")), FrameShape::kMalformed);
    // Reserved bit 3 of the type
    EXPECT_EQ(ClassifyFrame(Hex("010a030a990d020a052a68656c6c6f5a322d0c")),
              FrameShape::kMalformed);
    // A payload too short to hold a tag
    EXPECT_EQ(ClassifyFrame(Hex("010a030a9103aabbcc")), FrameShape::kMalformed);
    // Exactly a tag
    EXPECT_EQ(ClassifyFrame(Hex("010a030a9104aabbccdd")),
              FrameShape::kProtected);
}

TEST(FrameTagShape, StripTagRefusesAPlainFrame) {
    std::vector<uint8_t> plain = Hex("010a030a1109 020a052a 68656c6c6f");
    const std::vector<uint8_t> before = plain;
    EXPECT_FALSE(StripTag(plain));
    EXPECT_EQ(plain, before);
}

TEST(FrameTagShape, SealRefusesAFrameThatIsAlreadyProtectedOrTooLong) {
    FrameTagger tagger;
    ASSERT_TRUE(tagger.SetNetworkKey(test::kVectorNetworkKey));
    std::vector<uint8_t> sealed = Hex(kTestVectors[2].on_air);
    EXPECT_FALSE(tagger.Seal(VectorContext(kTestVectors[2]), sealed, {}));

    // 6 header bytes and 252 payload bytes leave no room for a tag
    std::vector<uint8_t> longest(6 + 252, 0);
    longest[4] = 0x11;
    longest[5] = 252;
    EXPECT_FALSE(tagger.Seal(VectorContext(kTestVectors[2]), longest, {}));
}

TEST(FrameTagKey, WithoutAKeyNothingIsSealedOrVerified) {
    FrameTagger tagger;
    EXPECT_FALSE(tagger.HasKey());
    std::vector<uint8_t> frame = Hex(kTestVectors[2].plain);
    EXPECT_FALSE(tagger.Seal(VectorContext(kTestVectors[2]), frame, {}));
    EXPECT_FALSE(tagger.Verify(VectorContext(kTestVectors[2]),
                               Hex(kTestVectors[2].on_air), {}));
}

TEST(FrameTagKey, KeyCheckIdentifiesTheKey) {
    FrameTagger first;
    FrameTagger second;
    FrameTagger other;
    ASSERT_TRUE(first.SetNetworkKey(test::kVectorNetworkKey));
    ASSERT_TRUE(second.SetNetworkKey(test::kVectorNetworkKey));
    Key128 other_key = test::kVectorNetworkKey;
    other_key[15] ^= 1;
    ASSERT_TRUE(other.SetNetworkKey(other_key));
    EXPECT_EQ(first.KeyCheck(), second.KeyCheck());
    EXPECT_NE(first.KeyCheck(), other.KeyCheck());
    EXPECT_NE(first.KeyCheck(), 0u);

    // A frame of one key fails under the other
    EXPECT_FALSE(other.Verify(VectorContext(kTestVectors[2]),
                              Hex(kTestVectors[2].on_air), {}));
}

TEST(FrameTagKey, EveryTagComputationIsCounted) {
    FrameTagger tagger;
    ASSERT_TRUE(tagger.SetNetworkKey(test::kVectorNetworkKey));
    const uint32_t before = FrameTagger::TotalCmacCalls();
    EXPECT_TRUE(tagger.Verify(VectorContext(kTestVectors[2]),
                              Hex(kTestVectors[2].on_air), {}));
    EXPECT_EQ(FrameTagger::TotalCmacCalls(), before + 1);
}

// What the mode costs on the air, with the default radio settings: 125 kHz,
// coding rate 4/5, 8 preamble symbols, header and CRC on
TEST(AuthenticatedModeCost, AirtimeOfTheTagAndTheTimingProof) {
    const auto airtime_us = [](uint8_t sf, uint16_t bytes) {
        return airtime::CalculateTimeOnAirUs(sf, 125.0f, 5, bytes, 8, true,
                                             true, false);
    };

    // The tag on a frame of any size. LoRa sends whole blocks of symbols,
    // so 4 bytes cost one or two blocks at SF7 and none or one at SF10.
    struct Range {
        uint8_t sf;
        uint32_t least_us;
        uint32_t most_us;
    };

    for (const Range& range : {Range{7, 5120, 10240}, Range{10, 0, 40960}}) {
        uint32_t least = UINT32_MAX;
        uint32_t most = 0;
        for (uint16_t plain = 6; plain + kTagSize <= 255; ++plain) {
            const uint32_t cost =
                airtime_us(range.sf, static_cast<uint16_t>(plain + kTagSize)) -
                airtime_us(range.sf, plain);
            least = std::min(least, cost);
            most = std::max(most, cost);
        }
        EXPECT_EQ(least, range.least_us) << static_cast<int>(range.sf);
        EXPECT_EQ(most, range.most_us) << static_cast<int>(range.sf);
    }

    // Sync beacon: 21 bytes plain, 33 with the network time and its tag of
    // 8 bytes
    EXPECT_EQ(21u + 4u + kBeaconTagSize, 33u);
    EXPECT_EQ(airtime_us(7, 21), 56576u);
    EXPECT_EQ(airtime_us(7, 33), 71936u);
    EXPECT_EQ(airtime_us(10, 21), 370688u);
    EXPECT_EQ(airtime_us(10, 33), 452608u);
    // Join request: 16 bytes plain, 20 with the challenge
    EXPECT_EQ(airtime_us(7, 16), 51456u);
    EXPECT_EQ(airtime_us(7, 20), 56576u);
    EXPECT_EQ(airtime_us(10, 16), 329728u);
    EXPECT_EQ(airtime_us(10, 20), 370688u);
    // Join answer on its last hop: 15 bytes plain, 25 with the timing proof
    // and the tag
    EXPECT_EQ(15u + kTimingEchoSize + kTagSize, 25u);
    EXPECT_EQ(airtime_us(7, 15), 46336u);
    EXPECT_EQ(airtime_us(7, 25), 61696u);
    EXPECT_EQ(airtime_us(10, 15), 329728u);
    EXPECT_EQ(airtime_us(10, 25), 411648u);
}

}  // namespace
}  // namespace security
}  // namespace loramesher

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE
