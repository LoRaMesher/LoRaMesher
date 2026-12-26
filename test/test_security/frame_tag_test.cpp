/**
 * @file frame_tag_test.cpp
 * @brief Tag of a frame: test vectors, length rules and bit flips
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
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
        const std::vector<uint8_t> tagged = Hex(vector.tagged);
        const std::vector<uint8_t> on_air = Hex(vector.on_air);

        // A beacon has the long tag, every other frame the short one
        const size_t tag_size = test::VectorTagSize(vector);

        std::vector<uint8_t> frame = Hex(vector.plain);
        ASSERT_TRUE(tagger.Seal(VectorContext(vector), frame, extra, tag_size));
        EXPECT_EQ(frame, tagged);

        std::array<uint8_t, kKeystreamSeedSize> seed{};
        ASSERT_TRUE(tagger.KeystreamSeed(
            VectorContext(vector), tagged[kFrameTypeOffset],
            tagged[kFramePayloadSizeOffset],
            std::span<const uint8_t>(tagged).last(tag_size), seed));
        EXPECT_EQ(std::vector<uint8_t>(seed.begin(), seed.end()),
                  Hex(vector.seed));

        ASSERT_TRUE(tagger.Crypt(VectorContext(vector), frame, tag_size));
        EXPECT_EQ(frame, on_air);
        EXPECT_EQ(ClassifyFrame(on_air), FrameShape::kProtected);
        // The tag is the one of the frame before encryption
        EXPECT_FALSE(
            tagger.Verify(VectorContext(vector), on_air, extra, tag_size));

        // The same call decrypts
        ASSERT_TRUE(tagger.Crypt(VectorContext(vector), frame, tag_size));
        EXPECT_EQ(frame, tagged);
        EXPECT_TRUE(
            tagger.Verify(VectorContext(vector), frame, extra, tag_size));
        // The tag of the other length does not verify
        EXPECT_FALSE(
            tagger.Verify(VectorContext(vector), frame, extra,
                          tag_size == kTagSize ? kBeaconTagSize : kTagSize));

        ASSERT_TRUE(StripTag(frame, tag_size));
        EXPECT_EQ(frame, Hex(vector.plain));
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
    const std::vector<uint8_t> v3 = Hex(kTestVectors[2].tagged);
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
    const std::vector<uint8_t> frame = Hex(kTestVectors[2].tagged);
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
    const std::vector<uint8_t> answer = Hex(kTestVectors[5].tagged);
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
        const size_t tag_size = test::VectorTagSize(vector);
        // A flip in the frame with its tag, nothing encrypted
        const std::vector<uint8_t> tagged = Hex(vector.tagged);
        for (size_t bit = 0; bit < tagged.size() * 8; ++bit) {
            std::vector<uint8_t> flipped = tagged;
            flipped[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
            const bool accepted =
                ClassifyFrame(flipped) == FrameShape::kProtected &&
                tagger.Verify(VectorContext(vector), flipped, extra, tag_size);
            EXPECT_FALSE(accepted) << "bit " << bit;
        }
        // A flip in the frame on the air: in a clear byte, in the
        // ciphertext or in the tag
        const std::vector<uint8_t> on_air = Hex(vector.on_air);
        for (size_t bit = 0; bit < on_air.size() * 8; ++bit) {
            std::vector<uint8_t> flipped = on_air;
            flipped[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
            const bool accepted =
                ClassifyFrame(flipped) == FrameShape::kProtected &&
                tagger.Crypt(VectorContext(vector), flipped, tag_size) &&
                tagger.Verify(VectorContext(vector), flipped, extra, tag_size);
            EXPECT_FALSE(accepted) << "air bit " << bit;
        }
    }
}

// Section 13 test 2, lengths: rule W2 refuses them without a tag check
TEST(FrameTagBitFlips, WrongLengthIsMalformedBeforeAnyTagCheck) {
    for (const TestVector& vector : kTestVectors) {
        SCOPED_TRACE(vector.name);
        const std::vector<uint8_t> on_air = Hex(vector.tagged);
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
    EXPECT_EQ(ClassifyFrame(Hex("010a030a99")), FrameShape::kMalformed);
    // A tag and no encryption bit: the layout of firmware that only
    // authenticates
    EXPECT_EQ(ClassifyFrame(Hex("010a030a910d020a052a68656c6c6f5a322d0c")),
              FrameShape::kMalformed);
    // The encryption bit without the tag bit is a plain type byte
    EXPECT_EQ(ClassifyFrame(Hex("010a030a1909 020a052a 68656c6c6f")),
              FrameShape::kPlain);
    // A payload too short to hold a tag
    EXPECT_EQ(ClassifyFrame(Hex("010a030a9903aabbcc")), FrameShape::kMalformed);
    // Exactly a tag
    EXPECT_EQ(ClassifyFrame(Hex("010a030a9904aabbccdd")),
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
    std::vector<uint8_t> sealed = Hex(kTestVectors[2].tagged);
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
    std::vector<uint8_t> on_air = Hex(kTestVectors[2].on_air);
    EXPECT_FALSE(tagger.Crypt(VectorContext(kTestVectors[2]), on_air));
    EXPECT_EQ(on_air, Hex(kTestVectors[2].on_air));
    EXPECT_FALSE(tagger.Verify(VectorContext(kTestVectors[2]),
                               Hex(kTestVectors[2].tagged), {}));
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
                              Hex(kTestVectors[2].tagged), {}));
}

TEST(FrameTagKey, EveryTagComputationIsCounted) {
    FrameTagger tagger;
    ASSERT_TRUE(tagger.SetNetworkKey(test::kVectorNetworkKey));
    const uint32_t before = FrameTagger::TotalCmacCalls();
    EXPECT_TRUE(tagger.Verify(VectorContext(kTestVectors[2]),
                              Hex(kTestVectors[2].tagged), {}));
    EXPECT_EQ(FrameTagger::TotalCmacCalls(), before + 1);
}

// The three keys are derived from the network key, each with its own
// label: "LMT1" for the tag, "LMV1" for the seed and "LME1" for the
// keystream. Lean: not modelled.
TEST(FrameEncryption, EachKeyHasItsOwnLabel) {
    PortableCryptoBackend backend;
    Aes128Key network_key{};
    std::copy(test::kVectorNetworkKey.begin(), test::kVectorNetworkKey.end(),
              network_key.begin());

    const struct {
        const char* label;
        const char* key;
    } keys[] = {{"4c4d543100", test::kVectorTagKey},
                {"4c4d563100", test::kVectorSeedKey},
                {"4c4d453100", test::kVectorStreamKey}};

    for (const auto& entry : keys) {
        AesBlock derived{};
        ASSERT_EQ(backend.Cmac(network_key, Hex(entry.label), derived),
                  CryptoStatus::kOk);
        EXPECT_EQ(std::vector<uint8_t>(derived.begin(), derived.end()),
                  Hex(entry.key));
    }
    EXPECT_NE(Hex(test::kVectorTagKey), Hex(test::kVectorSeedKey));
    EXPECT_NE(Hex(test::kVectorTagKey), Hex(test::kVectorStreamKey));
    EXPECT_NE(Hex(test::kVectorSeedKey), Hex(test::kVectorStreamKey));
}

// A frame of the largest size uses 16 blocks of keystream. Lean: not
// modelled.
TEST(FrameEncryption, LargestFrameMatchesTheVector) {
    FrameTagger tagger;
    ASSERT_TRUE(tagger.SetNetworkKey(test::kVectorNetworkKey));
    std::vector<uint8_t> frame = Hex("010a030a11f5");
    for (size_t i = 0; i < 245; ++i) {
        frame.push_back(static_cast<uint8_t>(7 * i + 3));
    }
    const std::vector<uint8_t> plain = frame;
    const TagContext context = VectorContext(kTestVectors[2]);
    ASSERT_TRUE(tagger.Seal(context, frame, {}));
    ASSERT_TRUE(tagger.Crypt(context, frame));
    ASSERT_EQ(frame.size(), 255u);
    EXPECT_EQ(frame, Hex(test::kVectorLongOnAir));
    ASSERT_TRUE(tagger.Crypt(context, frame));
    EXPECT_TRUE(tagger.Verify(context, frame, {}));
    ASSERT_TRUE(StripTag(frame));
    EXPECT_EQ(frame, plain);
}

// On the air only the type byte, the size byte and the tag are those of
// the frame before encryption, and in a beacon its version byte as well.
// Lean: not modelled.
TEST(FrameEncryption, OnlyTypeSizeAndTagStayClear) {
    for (const TestVector& vector : kTestVectors) {
        SCOPED_TRACE(vector.name);
        const std::vector<uint8_t> tagged = Hex(vector.tagged);
        const std::vector<uint8_t> on_air = Hex(vector.on_air);
        const size_t tag_size = test::VectorTagSize(vector);
        ASSERT_EQ(tagged.size(), on_air.size());
        const size_t clear_after_header =
            vector.domain == TagDomain::kBeacon ? 1 : 0;
        size_t changed = 0;
        size_t encrypted = 0;
        for (size_t i = 0; i < on_air.size(); ++i) {
            const bool clear = i == kFrameTypeOffset ||
                               i == kFramePayloadSizeOffset ||
                               (i >= kFrameHeaderSize &&
                                i < kFrameHeaderSize + clear_after_header) ||
                               i >= on_air.size() - tag_size;
            if (clear) {
                EXPECT_EQ(on_air[i], tagged[i]) << "byte " << i;
            } else {
                ++encrypted;
                changed += on_air[i] != tagged[i] ? 1 : 0;
            }
        }
        // A keystream byte is 0 once in 256 times
        EXPECT_GE(changed + 1, encrypted);
        // The destination and the source are not readable
        EXPECT_NE(std::vector<uint8_t>(on_air.begin(), on_air.begin() + 4),
                  std::vector<uint8_t>(tagged.begin(), tagged.begin() + 4));
    }
}

// The same frame in two slots has two keystreams. Lean: not modelled.
TEST(FrameEncryption, SameFrameInTwoSlotsHasTwoCiphertexts) {
    const std::vector<uint8_t> first = Hex(kTestVectors[2].on_air);
    const std::vector<uint8_t> second = Hex(kTestVectors[3].on_air);
    ASSERT_EQ(Hex(kTestVectors[2].plain), Hex(kTestVectors[3].plain));
    ASSERT_EQ(first.size(), second.size());
    size_t same = 0;
    for (size_t i = 0; i < first.size(); ++i) {
        if (i != kFrameTypeOffset && i != kFramePayloadSizeOffset) {
            same += first[i] == second[i] ? 1 : 0;
        }
    }
    EXPECT_LE(same, 1u);
    EXPECT_NE(Hex(kTestVectors[2].seed), Hex(kTestVectors[3].seed));
}

// Two frames in one context that differ in one byte have two tags and so
// two keystreams: the XOR of the two ciphertexts is not the XOR of the two
// frames. Lean: not modelled.
TEST(FrameEncryption, TwoFramesInOneContextHaveTwoKeystreams) {
    FrameTagger tagger;
    ASSERT_TRUE(tagger.SetNetworkKey(test::kVectorNetworkKey));
    const TagContext context = VectorContext(kTestVectors[2]);
    std::vector<uint8_t> first = Hex(kTestVectors[2].plain);
    std::vector<uint8_t> second = first;
    second.back() ^= 0x01;
    ASSERT_TRUE(tagger.Seal(context, first, {}));
    ASSERT_TRUE(tagger.Seal(context, second, {}));
    ASSERT_TRUE(tagger.Crypt(context, first));
    ASSERT_TRUE(tagger.Crypt(context, second));
    size_t same = 0;
    for (size_t i = kFrameHeaderSize; i + kTagSize < first.size(); ++i) {
        same += first[i] == second[i] ? 1 : 0;
    }
    EXPECT_LE(same, 1u);

    // The same frame in the same context is the same bytes on the air
    std::vector<uint8_t> again = Hex(kTestVectors[2].plain);
    std::vector<uint8_t> once = again;
    ASSERT_TRUE(tagger.Seal(context, again, {}));
    ASSERT_TRUE(tagger.Crypt(context, again));
    ASSERT_TRUE(tagger.Seal(context, once, {}));
    ASSERT_TRUE(tagger.Crypt(context, once));
    EXPECT_EQ(again, once);
}

// A beacon is decrypted with nothing but the key: the fields of its
// context play no part in its keystream. Every other frame needs its
// context. Lean: not modelled.
TEST(FrameEncryption, BeaconNeedsNoContextAndOtherFramesDo) {
    FrameTagger tagger;
    ASSERT_TRUE(tagger.SetNetworkKey(test::kVectorNetworkKey));
    std::vector<uint8_t> beacon = Hex(kTestVectors[0].on_air);
    TagContext blank;
    blank.domain = TagDomain::kBeacon;
    ASSERT_TRUE(tagger.Crypt(blank, beacon, kBeaconTagSize));
    EXPECT_EQ(beacon, Hex(kTestVectors[0].tagged));

    std::vector<uint8_t> data = Hex(kTestVectors[2].on_air);
    TagContext other = VectorContext(kTestVectors[2]);
    ++other.slot;
    ASSERT_TRUE(tagger.Crypt(other, data));
    EXPECT_NE(data, Hex(kTestVectors[2].tagged));
    EXPECT_FALSE(tagger.Verify(other, data, {}));
    EXPECT_FALSE(tagger.Verify(VectorContext(kTestVectors[2]), data, {}));
}

// The keystream of a join answer does not depend on the challenge: the
// answer is decrypted once and checked against more than one challenge.
// Lean: not modelled.
TEST(FrameEncryption, KeystreamDoesNotDependOnTheExtraInput) {
    FrameTagger tagger;
    ASSERT_TRUE(tagger.SetNetworkKey(test::kVectorNetworkKey));
    std::vector<uint8_t> answer = Hex(kTestVectors[5].on_air);
    ASSERT_TRUE(tagger.Crypt(VectorContext(kTestVectors[5]), answer));
    EXPECT_TRUE(
        tagger.Verify(VectorContext(kTestVectors[5]), answer, Hex("03000000")));
    EXPECT_FALSE(
        tagger.Verify(VectorContext(kTestVectors[5]), answer, Hex("04000000")));
}

// A frame of another key decrypts to bytes whose tag does not verify
TEST(FrameEncryption, AnotherKeyReadsNothing) {
    FrameTagger other;
    Key128 other_key = test::kVectorNetworkKey;
    other_key[0] ^= 0x80;
    ASSERT_TRUE(other.SetNetworkKey(other_key));
    std::vector<uint8_t> data = Hex(kTestVectors[2].on_air);
    ASSERT_TRUE(other.Crypt(VectorContext(kTestVectors[2]), data));
    EXPECT_NE(data, Hex(kTestVectors[2].tagged));
    EXPECT_FALSE(other.Verify(VectorContext(kTestVectors[2]), data, {}));
}

// A frame that is not a protected one of the given tag size is left as it
// is
TEST(FrameEncryption, CryptRefusesOtherShapes) {
    FrameTagger tagger;
    ASSERT_TRUE(tagger.SetNetworkKey(test::kVectorNetworkKey));
    std::vector<uint8_t> plain = Hex(kTestVectors[2].plain);
    EXPECT_FALSE(tagger.Crypt(VectorContext(kTestVectors[2]), plain));
    EXPECT_EQ(plain, Hex(kTestVectors[2].plain));
    // A beacon needs its version byte and the long tag
    std::vector<uint8_t> short_beacon = Hex("ffff010ac904aabbccdd");
    TagContext beacon;
    beacon.domain = TagDomain::kBeacon;
    EXPECT_FALSE(tagger.Crypt(beacon, short_beacon, kBeaconTagSize));
    std::vector<uint8_t> claim = Hex(kTestVectors[1].on_air);
    EXPECT_FALSE(tagger.Crypt(VectorContext(kTestVectors[1]), claim, 5));
    EXPECT_EQ(claim, Hex(kTestVectors[1].on_air));
}

// After a failed check nothing of the decrypted frame is left
TEST(FrameEncryption, WipeLeavesTypeSizeAndTag) {
    std::vector<uint8_t> frame = Hex(kTestVectors[2].tagged);
    FrameTagger::WipeBody(frame);
    EXPECT_EQ(frame, Hex("00000000990d000000000000000000ad2e16f8"));
    std::vector<uint8_t> tiny = Hex("0102");
    FrameTagger::WipeBody(tiny);
    EXPECT_EQ(tiny, Hex("0102"));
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

// The network key is used to derive the three keys and is then gone: the
// tagger does not store it and the backend is told to forget it.
// Lean: not modelled.
TEST(FrameEncryption, NetworkKeyDoesNotStayInTheBackend) {
    auto backend = std::make_shared<PortableCryptoBackend>();
    Aes128Key raw{};
    std::copy(test::kVectorNetworkKey.begin(), test::kVectorNetworkKey.end(),
              raw.begin());
    AesBlock in{};
    AesBlock out{};
    {
        FrameTagger tagger(backend);
        ASSERT_TRUE(tagger.SetNetworkKey(test::kVectorNetworkKey));
        // The network key and the tag key were built
        const uint32_t built = backend->key_schedule_count();
        EXPECT_EQ(built, 2u);
        // A block under the network key builds its schedule again, so the
        // backend did not hold it
        ASSERT_EQ(backend->EncryptBlock(raw, in, out), CryptoStatus::kOk);
        EXPECT_EQ(backend->key_schedule_count(), built + 1);
        backend->Forget(raw);

        // The three derived keys are kept across frames
        std::vector<uint8_t> frame = Hex("010a030a1109020a052a68656c6c6f");
        TagContext context;
        context.network_id = 0xBEEF;
        context.owner = 0x0A01;
        context.net_time = 0x2005;
        context.slot = 12;
        ASSERT_TRUE(tagger.Seal(context, frame, {}));
        ASSERT_TRUE(tagger.Crypt(context, frame));
        const uint32_t with_three = backend->key_schedule_count();
        EXPECT_EQ(with_three, built + 3);
        ASSERT_TRUE(tagger.Crypt(context, frame));
        ASSERT_TRUE(tagger.Verify(context, frame, {}));
        EXPECT_EQ(backend->key_schedule_count(), with_three);
    }
    // A tagger that is gone leaves none of its keys in a backend that
    // lives on
    const uint32_t after = backend->key_schedule_count();
    for (const char* hex :
         {test::kVectorTagKey, test::kVectorSeedKey, test::kVectorStreamKey}) {
        const std::vector<uint8_t> bytes = Hex(hex);
        Aes128Key key{};
        ASSERT_EQ(bytes.size(), key.size());
        std::copy(bytes.begin(), bytes.end(), key.begin());
        ASSERT_EQ(backend->EncryptBlock(key, in, out), CryptoStatus::kOk);
    }
    EXPECT_EQ(backend->key_schedule_count(), after + 3);
}

// Bit 3 of the type byte marks the encrypted layout, so a plain type that
// has it set cannot be sealed. Lean: not modelled.
TEST(FrameEncryption, PlainTypeWithBitThreeIsNotSealed) {
    FrameTagger tagger;
    ASSERT_TRUE(tagger.SetNetworkKey(test::kVectorNetworkKey));
    TagContext context;
    context.network_id = 0xBEEF;
    context.owner = 0x0A01;
    context.net_time = 0x2005;
    context.slot = 12;
    std::vector<uint8_t> frame = Hex("010a030a1909020a052a68656c6c6f");
    const std::vector<uint8_t> before = frame;
    EXPECT_FALSE(tagger.Seal(context, frame, {}));
    EXPECT_EQ(frame, before);
    frame[4] = 0x11;
    EXPECT_TRUE(tagger.Seal(context, frame, {}));
    EXPECT_EQ(frame[4], 0x99);
}

// A frame longer than the radio carries is not encrypted or decrypted: the
// keystream buffer holds the keystream of 255 bytes. Lean: not modelled.
TEST(FrameEncryption, FrameLongerThanTheRadioCarriesIsRefused) {
    FrameTagger tagger;
    ASSERT_TRUE(tagger.SetNetworkKey(test::kVectorNetworkKey));
    TagContext context;
    context.slot = 3;
    // 6 bytes of header and 250 of payload: 256 bytes
    std::vector<uint8_t> frame(256, 0x5A);
    frame[4] = 0x99;
    frame[5] = 250;
    ASSERT_EQ(ClassifyFrame(frame), FrameShape::kProtected);
    const std::vector<uint8_t> before = frame;
    EXPECT_FALSE(tagger.Crypt(context, frame));
    EXPECT_EQ(frame, before);
    frame.pop_back();
    frame[5] = 249;
    EXPECT_TRUE(tagger.Crypt(context, frame));
}

// The domain fixes the tag length: 8 bytes with the beacon domain, 4 bytes
// with every other one. The tagger refuses a call that pairs them another
// way. Lean: Seal.risk_tag_input_without_domain_is_ambiguous.
TEST(FrameEncryption, TagLengthBelongsToTheDomain) {
    FrameTagger tagger;
    ASSERT_TRUE(tagger.SetNetworkKey(test::kVectorNetworkKey));
    TagContext ordinary;
    ordinary.network_id = 0xBEEF;
    ordinary.owner = 0x0A01;
    ordinary.net_time = 0x2005;
    ordinary.slot = 12;
    TagContext final_answer = ordinary;
    final_answer.domain = TagDomain::kFinalJoinResponse;
    TagContext beacon = ordinary;
    beacon.domain = TagDomain::kBeacon;
    beacon.slot = 0;
    const std::vector<uint8_t> plain = Hex("010a030a1109020a052a68656c6c6f");

    // Seal
    for (const TagContext& context : {ordinary, final_answer}) {
        std::vector<uint8_t> frame = plain;
        EXPECT_FALSE(tagger.Seal(context, frame, {}, kBeaconTagSize));
        EXPECT_EQ(frame, plain);
        EXPECT_TRUE(tagger.Seal(context, frame, {}, kTagSize));
    }
    std::vector<uint8_t> short_beacon = plain;
    EXPECT_FALSE(tagger.Seal(beacon, short_beacon, {}, kTagSize));
    EXPECT_EQ(short_beacon, plain);
    std::vector<uint8_t> long_beacon = plain;
    ASSERT_TRUE(tagger.Seal(beacon, long_beacon, {}, kBeaconTagSize));
    std::vector<uint8_t> frame = plain;
    ASSERT_TRUE(tagger.Seal(ordinary, frame, {}));

    // Verify
    EXPECT_TRUE(tagger.Verify(ordinary, frame, {}, kTagSize));
    EXPECT_FALSE(tagger.Verify(ordinary, frame, {}, kBeaconTagSize));
    EXPECT_TRUE(tagger.Verify(beacon, long_beacon, {}, kBeaconTagSize));
    EXPECT_FALSE(tagger.Verify(beacon, long_beacon, {}, kTagSize));

    // Crypt and the seed
    std::vector<uint8_t> copy = frame;
    EXPECT_FALSE(tagger.Crypt(ordinary, copy, kBeaconTagSize));
    EXPECT_EQ(copy, frame);
    copy = long_beacon;
    EXPECT_FALSE(tagger.Crypt(beacon, copy, kTagSize));
    EXPECT_EQ(copy, long_beacon);
    EXPECT_TRUE(tagger.Crypt(beacon, copy, kBeaconTagSize));
    std::array<uint8_t, kKeystreamSeedSize> seed{};
    const std::vector<uint8_t> tag4 = Hex("01020304");
    const std::vector<uint8_t> tag8 = Hex("0102030405060708");
    EXPECT_TRUE(tagger.KeystreamSeed(ordinary, 0x99, 13, tag4, seed));
    EXPECT_FALSE(tagger.KeystreamSeed(ordinary, 0x99, 13, tag8, seed));
    EXPECT_TRUE(tagger.KeystreamSeed(beacon, 0xC9, 27, tag8, seed));
    EXPECT_FALSE(tagger.KeystreamSeed(beacon, 0xC9, 27, tag4, seed));
}

}  // namespace
}  // namespace security
}  // namespace loramesher

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE
