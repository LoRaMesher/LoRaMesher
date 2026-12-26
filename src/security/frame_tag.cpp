/**
 * @file frame_tag.cpp
 * @brief Seal, open, encryption and decryption of a frame as a byte buffer
 */

#include "security/build_options.hpp"

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE

#include "security/frame_tag.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>

#include "security/aes_modes.hpp"
#include "security/crypto_backend.hpp"
#include "security/kdf.hpp"

namespace loramesher {
namespace security {

namespace {

/// Longest frame on air
constexpr size_t kMaxFrameSize = 255;
/// Longest extra input
constexpr size_t kMaxExtraSize = 4;

std::atomic<uint32_t> g_cmac_calls{0};

}  // namespace

FrameShape ClassifyFrame(std::span<const uint8_t> frame) {
    if (frame.size() <= kFrameTypeOffset) {
        return FrameShape::kMalformed;
    }
    const uint8_t type = frame[kFrameTypeOffset];
    if ((type & kProtectedTypeBit) == 0) {
        return FrameShape::kPlain;
    }
    if ((type & kEncryptedTypeBit) == 0 || frame.size() < kFrameHeaderSize) {
        return FrameShape::kMalformed;
    }
    const size_t payload_size = frame[kFramePayloadSizeOffset];
    if (payload_size < kTagSize ||
        frame.size() != kFrameHeaderSize + payload_size) {
        return FrameShape::kMalformed;
    }
    return FrameShape::kProtected;
}

uint32_t ReadTag(std::span<const uint8_t> frame) {
    if (frame.size() < kFrameHeaderSize + kTagSize) {
        return 0;
    }
    const uint8_t* tag = frame.data() + frame.size() - kTagSize;
    return static_cast<uint32_t>(tag[0]) |
           (static_cast<uint32_t>(tag[1]) << 8) |
           (static_cast<uint32_t>(tag[2]) << 16) |
           (static_cast<uint32_t>(tag[3]) << 24);
}

bool StripTag(std::vector<uint8_t>& frame, size_t tag_size) {
    if (ClassifyFrame(frame) != FrameShape::kProtected ||
        frame[kFramePayloadSizeOffset] < tag_size) {
        return false;
    }
    frame.resize(frame.size() - tag_size);
    frame[kFrameTypeOffset] =
        static_cast<uint8_t>(frame[kFrameTypeOffset] & ~kSealedTypeBits);
    frame[kFramePayloadSizeOffset] =
        static_cast<uint8_t>(frame[kFramePayloadSizeOffset] - tag_size);
    return true;
}

FrameTagger::FrameTagger(std::shared_ptr<const ICryptoBackend> backend)
    : backend_(std::move(backend)) {
    if (!backend_) {
        backend_ = std::make_shared<DefaultCryptoBackend>();
    }
}

FrameTagger::~FrameTagger() {
    // The backend may outlive the tagger
    backend_->Forget(tag_key_);
    backend_->Forget(seed_key_);
    backend_->Forget(stream_key_);
    SecureZero(tag_key_);
    SecureZero(seed_key_);
    SecureZero(stream_key_);
}

bool FrameTagger::SetNetworkKey(const Key128& network_key) {
    has_key_ = false;
    // One label per use, so no key serves two purposes
    bool derived = DeriveKey(*backend_, network_key, "LMT1", 0, tag_key_) ==
                       CryptoStatus::kOk &&
                   DeriveKey(*backend_, network_key, "LMV1", 0, seed_key_) ==
                       CryptoStatus::kOk &&
                   DeriveKey(*backend_, network_key, "LME1", 0, stream_key_) ==
                       CryptoStatus::kOk;
    // The network key is not used again: nothing of it stays in the backend
    backend_->Forget(network_key);
    static constexpr uint8_t kKeyCheckLabel[4] = {'L', 'M', 'K', 'C'};
    std::array<uint8_t, kTagSize> check{};
    derived = derived && backend_->Cmac(tag_key_, kKeyCheckLabel, check) ==
                             CryptoStatus::kOk;
    if (!derived) {
        backend_->Forget(tag_key_);
        SecureZero(tag_key_);
        SecureZero(seed_key_);
        SecureZero(stream_key_);
        return false;
    }
    key_check_ = static_cast<uint32_t>(check[0]) |
                 (static_cast<uint32_t>(check[1]) << 8) |
                 (static_cast<uint32_t>(check[2]) << 16) |
                 (static_cast<uint32_t>(check[3]) << 24);
    has_key_ = true;
    return true;
}

bool FrameTagger::ComputeTag(const TagContext& context,
                             std::span<const uint8_t> frame,
                             std::span<const uint8_t> extra,
                             std::span<uint8_t> tag) const {
    if (!has_key_ || frame.size() > kMaxFrameSize ||
        (tag.size() != kTagSize && tag.size() != kBeaconTagSize) ||
        extra.size() > kMaxExtraSize) {
        return false;
    }
    // The tag input is the context, the frame and the extra bytes, fed to
    // the CMAC one after the other
    const auto encoded = EncodeContext(context);
    const std::span<const uint8_t> parts[3] = {encoded, frame, extra};
    g_cmac_calls.fetch_add(1, std::memory_order_relaxed);
    return backend_->CmacParts(tag_key_, parts, tag) == CryptoStatus::kOk;
}

namespace {

/// The domain fixes the tag length: 8 bytes for a beacon, 4 bytes for every
/// other frame. The tag input ends with the frame and the extra bytes, and
/// this pairing is what tells where one ends and the other starts.
bool TagSizeFitsDomain(const TagContext& context, size_t tag_size) {
    return tag_size ==
           (context.domain == TagDomain::kBeacon ? kBeaconTagSize : kTagSize);
}

}  // namespace

bool FrameTagger::Seal(const TagContext& context, std::vector<uint8_t>& frame,
                       std::span<const uint8_t> extra, size_t tag_size) const {
    if (frame.size() < kFrameHeaderSize ||
        !TagSizeFitsDomain(context, tag_size) ||
        frame.size() + tag_size > kMaxFrameSize ||
        (frame[kFrameTypeOffset] & kSealedTypeBits) != 0 ||
        frame.size() != kFrameHeaderSize + frame[kFramePayloadSizeOffset]) {
        return false;
    }
    const uint8_t plain_type = frame[kFrameTypeOffset];
    const uint8_t plain_size = frame[kFramePayloadSizeOffset];
    frame[kFrameTypeOffset] =
        static_cast<uint8_t>(plain_type | kSealedTypeBits);
    frame[kFramePayloadSizeOffset] =
        static_cast<uint8_t>(plain_size + tag_size);

    std::array<uint8_t, kBeaconTagSize> buffer{};
    const std::span<uint8_t> tag(buffer.data(), tag_size);
    if (!ComputeTag(context, frame, extra, tag)) {
        frame[kFrameTypeOffset] = plain_type;
        frame[kFramePayloadSizeOffset] = plain_size;
        return false;
    }
    frame.insert(frame.end(), tag.begin(), tag.end());
    return true;
}

bool FrameTagger::Verify(const TagContext& context,
                         std::span<const uint8_t> frame,
                         std::span<const uint8_t> extra,
                         size_t tag_size) const {
    if (ClassifyFrame(frame) != FrameShape::kProtected ||
        !TagSizeFitsDomain(context, tag_size) ||
        frame[kFramePayloadSizeOffset] < tag_size) {
        return false;
    }
    std::array<uint8_t, kBeaconTagSize> buffer{};
    const std::span<uint8_t> expected(buffer.data(), tag_size);
    if (!ComputeTag(context, frame.first(frame.size() - tag_size), extra,
                    expected)) {
        return false;
    }
    return ConstantTimeEqual(expected, frame.last(tag_size));
}

bool FrameTagger::KeystreamSeed(
    const TagContext& context, uint8_t type, uint8_t size,
    std::span<const uint8_t> tag,
    std::array<uint8_t, kKeystreamSeedSize>& seed) const {
    if (!has_key_ || !TagSizeFitsDomain(context, tag.size())) {
        return false;
    }
    TagContext seed_context = context;
    if (context.domain == TagDomain::kBeacon) {
        // A beacon is decrypted by nodes that know nothing of its network
        seed_context = TagContext{};
        seed_context.domain = TagDomain::kBeacon;
    }
    const auto encoded = EncodeContext(seed_context);
    const uint8_t shape[2] = {type, size};
    const std::span<const uint8_t> parts[3] = {encoded, shape, tag};
    g_cmac_calls.fetch_add(1, std::memory_order_relaxed);
    if (backend_->CmacParts(seed_key_, parts, seed) != CryptoStatus::kOk) {
        return false;
    }
    seed[kKeystreamSeedSize - 1] = 0;
    return true;
}

bool FrameTagger::Crypt(const TagContext& context, std::span<uint8_t> frame,
                        size_t tag_size) const {
    // The keystream of the largest frame fits the buffer, and its 16
    // blocks fit the one counter byte
    static_assert(sizeof(stream_) >= kMaxFrameSize,
                  "keystream buffer shorter than the largest frame");
    static_assert(kMaxFrameSize <= 256 * kAesBlockSize,
                  "block counter of one byte too short");
    if (ClassifyFrame(frame) != FrameShape::kProtected ||
        frame.size() > kMaxFrameSize || !TagSizeFitsDomain(context, tag_size) ||
        frame[kFramePayloadSizeOffset] < tag_size) {
        return false;
    }
    const size_t body_end = frame.size() - tag_size;
    // The version and layout flags of a beacon stay readable
    const size_t body_start =
        kFrameHeaderSize + (context.domain == TagDomain::kBeacon ? 1 : 0);
    if (body_start > body_end) {
        return false;
    }
    std::array<uint8_t, kKeystreamSeedSize> counter{};
    if (!KeystreamSeed(context, frame[kFrameTypeOffset],
                       frame[kFramePayloadSizeOffset], frame.last(tag_size),
                       counter)) {
        return false;
    }
    // The keystream covers the destination and the source first and then
    // the body. It is made in full before a byte of the frame changes, in
    // a buffer of the tagger, which keeps it off the stack of the task.
    const size_t length = kEncryptedHeadSize + (body_end - body_start);
    auto& stream = stream_;
    bool ok = true;
    for (size_t done = 0; done < length && ok; done += kAesBlockSize) {
        AesBlock block{};
        ok = backend_->EncryptBlock(stream_key_, counter, block) ==
             CryptoStatus::kOk;
        const size_t take = std::min(kAesBlockSize, length - done);
        std::memcpy(stream.data() + done, block.data(), take);
        SecureZero(block);
        ++counter[kKeystreamSeedSize - 1];
    }
    if (ok) {
        for (size_t i = 0; i < kEncryptedHeadSize; ++i) {
            frame[i] ^= stream[i];
        }
        for (size_t i = body_start; i < body_end; ++i) {
            frame[i] ^= stream[kEncryptedHeadSize + (i - body_start)];
        }
    }
    SecureZero(stream);
    SecureZero(counter);
    return ok;
}

void FrameTagger::WipeBody(std::span<uint8_t> frame, size_t tag_size) {
    if (frame.size() < kFrameHeaderSize + tag_size) {
        return;
    }
    std::fill(frame.begin(), frame.begin() + kEncryptedHeadSize, uint8_t{0});
    std::fill(frame.begin() + kFrameHeaderSize, frame.end() - tag_size,
              uint8_t{0});
}

uint32_t FrameTagger::TotalCmacCalls() {
    return g_cmac_calls.load(std::memory_order_relaxed);
}

}  // namespace security
}  // namespace loramesher

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE
