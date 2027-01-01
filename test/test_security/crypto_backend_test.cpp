/**
 * @file crypto_backend_test.cpp
 * @brief Known-answer and negative tests of every available crypto backend
 */

#include <gtest/gtest.h>

#include <array>

#include <vector>

#include "crypto_test_vectors.hpp"
#include "security/build_options.hpp"
#include "security/crypto_backend.hpp"

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE

namespace loramesher {
namespace security {
namespace {

using test_vectors::ArrayFromHex;
using test_vectors::FromHex;

#if LORAMESHER_SECURITY_USE_MBEDTLS
using BackendTypes =
    ::testing::Types<PortableCryptoBackend, MbedTlsCryptoBackend>;
#else
using BackendTypes = ::testing::Types<PortableCryptoBackend>;
#endif

template <typename Backend>
class CryptoBackendTest : public ::testing::Test {
   protected:
    Backend backend_;
};

TYPED_TEST_SUITE(CryptoBackendTest, BackendTypes);

TYPED_TEST(CryptoBackendTest, CmacMatchesRfc4493Vectors) {
    const auto key = ArrayFromHex<Aes128Key>(test_vectors::kRfc4493Key);
    const auto message = FromHex(test_vectors::kRfc4493Message);
    for (const auto& vector : test_vectors::kRfc4493Vectors) {
        SCOPED_TRACE(vector.message_size);
        AesBlock mac{};
        ASSERT_EQ(CryptoStatus::kOk,
                  this->backend_.Cmac(key,
                                      std::span<const uint8_t>(
                                          message.data(), vector.message_size),
                                      mac));
        EXPECT_EQ(ArrayFromHex<AesBlock>(vector.mac), mac);
    }
}

TYPED_TEST(CryptoBackendTest, CmacDependsOnKeyAndMessage) {
    const auto key = ArrayFromHex<Aes128Key>(test_vectors::kRfc4493Key);
    std::vector<uint8_t> message = FromHex(test_vectors::kRfc4493Message);
    AesBlock reference{};
    ASSERT_EQ(CryptoStatus::kOk, this->backend_.Cmac(key, message, reference));

    AesBlock mac{};
    message[17] ^= 0x01;
    ASSERT_EQ(CryptoStatus::kOk, this->backend_.Cmac(key, message, mac));
    EXPECT_NE(reference, mac);
    message[17] ^= 0x01;

    Aes128Key other_key = key;
    other_key[0] ^= 0x80;
    ASSERT_EQ(CryptoStatus::kOk, this->backend_.Cmac(other_key, message, mac));
    EXPECT_NE(reference, mac);
}

TYPED_TEST(CryptoBackendTest, CmacTruncatesToEveryTagLength) {
    const auto key = ArrayFromHex<Aes128Key>(test_vectors::kRfc4493Key);
    const auto message = FromHex(test_vectors::kRfc4493Message);
    AesBlock full{};
    ASSERT_EQ(CryptoStatus::kOk, this->backend_.Cmac(key, message, full));

    for (size_t tag_size = kCmacMinTagSize; tag_size <= kCmacMaxTagSize;
         ++tag_size) {
        SCOPED_TRACE(tag_size);
        std::vector<uint8_t> tag(tag_size);
        ASSERT_EQ(CryptoStatus::kOk, this->backend_.Cmac(key, message, tag));
        EXPECT_EQ(std::vector<uint8_t>(full.data(), full.data() + tag_size),
                  tag);
    }
}

// The MAC of a message given in parts is the MAC of the parts joined, at
// every pair of cut points, block borders and empty parts included
TYPED_TEST(CryptoBackendTest, CmacOfPartsIsTheCmacOfTheWholeMessage) {
    const auto key = ArrayFromHex<Aes128Key>(test_vectors::kRfc4493Key);
    std::vector<uint8_t> message(53);
    for (size_t i = 0; i < message.size(); ++i) {
        message[i] = static_cast<uint8_t>(0x35 + 7 * i);
    }
    for (const size_t size : {size_t{0}, size_t{1}, size_t{15}, size_t{16},
                              size_t{17}, size_t{32}, size_t{53}}) {
        SCOPED_TRACE(size);
        const std::span<const uint8_t> whole(message.data(), size);
        AesBlock reference{};
        ASSERT_EQ(CryptoStatus::kOk,
                  this->backend_.Cmac(key, whole, reference));
        for (size_t first = 0; first <= size; ++first) {
            for (size_t second = first; second <= size; ++second) {
                const std::span<const uint8_t> parts[3] = {
                    whole.first(first), whole.subspan(first, second - first),
                    whole.subspan(second)};
                AesBlock mac{};
                ASSERT_EQ(CryptoStatus::kOk,
                          this->backend_.CmacParts(key, parts, mac));
                ASSERT_EQ(mac, reference) << first << " " << second;
            }
        }
    }
}

TYPED_TEST(CryptoBackendTest, CmacRejectsUnsupportedTagLengths) {
    const Aes128Key key{};
    const std::vector<uint8_t> message = FromHex("0011223344");
    for (const size_t tag_size : {0u, 1u, 2u, 3u, 17u, 32u}) {
        SCOPED_TRACE(tag_size);
        std::vector<uint8_t> tag(tag_size, 0xEE);
        EXPECT_EQ(CryptoStatus::kInvalidArgument,
                  this->backend_.Cmac(key, message, tag));
        EXPECT_EQ(std::vector<uint8_t>(tag_size, 0xEE), tag);
    }
}

TYPED_TEST(CryptoBackendTest, ShortestTagIsFourBytes) {
    EXPECT_EQ(kCmacMinTagSize, 4u);
}

TYPED_TEST(CryptoBackendTest, KeyScheduleIsBuiltOncePerKey) {
    const auto key = ArrayFromHex<Aes128Key>(test_vectors::kRfc4493Key);
    Aes128Key other_key = key;
    other_key[0] ^= 0x01;
    const std::vector<uint8_t> message = FromHex("0011223344");
    std::array<uint8_t, 4> tag{};
    std::array<uint8_t, 4> first_tag{};

    EXPECT_EQ(this->backend_.key_schedule_count(), 0u);
    ASSERT_EQ(CryptoStatus::kOk, this->backend_.Cmac(key, message, first_tag));
    for (int i = 0; i < 20; ++i) {
        ASSERT_EQ(CryptoStatus::kOk, this->backend_.Cmac(key, message, tag));
        EXPECT_EQ(tag, first_tag);
    }
    EXPECT_EQ(this->backend_.key_schedule_count(), 1u);

    // The schedules of three keys are kept: a node alternates between its
    // tag key, its seed key and its keystream key on every frame
    std::array<uint8_t, 4> other_tag{};
    Aes128Key third_key = key;
    third_key[1] ^= 0x01;
    for (int i = 0; i < 5; ++i) {
        ASSERT_EQ(CryptoStatus::kOk,
                  this->backend_.Cmac(other_key, message, other_tag));
        EXPECT_NE(other_tag, first_tag);
        ASSERT_EQ(CryptoStatus::kOk,
                  this->backend_.Cmac(third_key, message, tag));
        EXPECT_NE(tag, first_tag);
        EXPECT_NE(tag, other_tag);
        ASSERT_EQ(CryptoStatus::kOk, this->backend_.Cmac(key, message, tag));
        EXPECT_EQ(tag, first_tag);
    }
    EXPECT_EQ(this->backend_.key_schedule_count(), 3u);

    // A fourth key takes the place of the key that was built first, and
    // that key still gives the first result afterwards
    Aes128Key fourth_key = key;
    fourth_key[2] ^= 0x01;
    ASSERT_EQ(CryptoStatus::kOk, this->backend_.Cmac(fourth_key, message, tag));
    EXPECT_EQ(this->backend_.key_schedule_count(), 4u);
    ASSERT_EQ(CryptoStatus::kOk,
              this->backend_.Cmac(other_key, message, other_tag));
    EXPECT_EQ(this->backend_.key_schedule_count(), 4u);
    ASSERT_EQ(CryptoStatus::kOk, this->backend_.Cmac(key, message, tag));
    EXPECT_EQ(tag, first_tag);
    EXPECT_EQ(this->backend_.key_schedule_count(), 5u);
}

TYPED_TEST(CryptoBackendTest, EncryptBlockMatchesFips197AndSp80038a) {
    AesBlock output{};
    ASSERT_EQ(
        CryptoStatus::kOk,
        this->backend_.EncryptBlock(
            ArrayFromHex<Aes128Key>(test_vectors::kFips197Key),
            ArrayFromHex<AesBlock>(test_vectors::kFips197Plaintext), output));
    EXPECT_EQ(ArrayFromHex<AesBlock>(test_vectors::kFips197Ciphertext), output);

    // Second vector, encrypted in place
    AesBlock block = ArrayFromHex<AesBlock>("6bc1bee22e409f96e93d7e117393172a");
    ASSERT_EQ(
        CryptoStatus::kOk,
        this->backend_.EncryptBlock(
            ArrayFromHex<Aes128Key>(test_vectors::kRfc4493Key), block, block));
    EXPECT_EQ(ArrayFromHex<AesBlock>(test_vectors::kSp80038aEcbFirstBlock),
              block);
}

// A key that is forgotten leaves the backend: its next use builds the key
// schedule again and gives the same result. The other keys stay.
TYPED_TEST(CryptoBackendTest, ForgottenKeyIsBuiltAgain) {
    const auto key = ArrayFromHex<Aes128Key>(test_vectors::kRfc4493Key);
    Aes128Key other_key = key;
    other_key[0] ^= 0x01;
    const std::vector<uint8_t> message = FromHex("0011223344");
    std::array<uint8_t, 8> first{};
    std::array<uint8_t, 8> again{};
    std::array<uint8_t, 8> other{};
    ASSERT_EQ(CryptoStatus::kOk, this->backend_.Cmac(key, message, first));
    ASSERT_EQ(CryptoStatus::kOk,
              this->backend_.Cmac(other_key, message, other));
    ASSERT_EQ(this->backend_.key_schedule_count(), 2u);

    this->backend_.Forget(key);
    ASSERT_EQ(CryptoStatus::kOk,
              this->backend_.Cmac(other_key, message, again));
    EXPECT_EQ(again, other);
    EXPECT_EQ(this->backend_.key_schedule_count(), 2u);
    ASSERT_EQ(CryptoStatus::kOk, this->backend_.Cmac(key, message, again));
    EXPECT_EQ(again, first);
    EXPECT_EQ(this->backend_.key_schedule_count(), 3u);

    // Forgetting a key that is not kept changes nothing
    Aes128Key unknown = key;
    unknown[5] ^= 0x80;
    this->backend_.Forget(unknown);
    ASSERT_EQ(CryptoStatus::kOk, this->backend_.Cmac(key, message, again));
    EXPECT_EQ(again, first);
    EXPECT_EQ(this->backend_.key_schedule_count(), 3u);
}

// The CMAC subkey of a key is kept with the key, and the results are those
// of a backend that has just been made
TYPED_TEST(CryptoBackendTest, KeptSubkeyGivesTheSameMacs) {
    const auto key = ArrayFromHex<Aes128Key>(test_vectors::kRfc4493Key);
    for (size_t length : {0u, 1u, 15u, 16u, 17u, 40u, 64u}) {
        const std::vector<uint8_t> message(length, 0xA5);
        AesBlock kept{};
        AesBlock expected{};
        ASSERT_EQ(CryptoStatus::kOk, this->backend_.Cmac(key, message, kept));
        TypeParam single;
        ASSERT_EQ(CryptoStatus::kOk, single.Cmac(key, message, expected));
        EXPECT_EQ(kept, expected) << "length " << length;
    }
    EXPECT_EQ(this->backend_.key_schedule_count(), 1u);
}

}  // namespace
}  // namespace security
}  // namespace loramesher

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE
