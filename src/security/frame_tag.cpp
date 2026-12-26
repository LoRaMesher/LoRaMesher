/**
 * @file frame_tag.cpp
 * @brief Seal and open of a frame as a byte buffer
 */

#include "security/build_options.hpp"

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE

#include "security/frame_tag.hpp"

#include <atomic>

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
    if ((type & kReservedTypeBit) != 0 || frame.size() < kFrameHeaderSize) {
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
        static_cast<uint8_t>(frame[kFrameTypeOffset] & ~kProtectedTypeBit);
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
    SecureZero(tag_key_);
}

bool FrameTagger::SetNetworkKey(const Key128& network_key) {
    has_key_ = false;
    if (DeriveKey(*backend_, network_key, "LMT1", 0, tag_key_) !=
        CryptoStatus::kOk) {
        SecureZero(tag_key_);
        return false;
    }
    static constexpr uint8_t kKeyCheckLabel[4] = {'L', 'M', 'K', 'C'};
    std::array<uint8_t, kTagSize> check{};
    if (backend_->Cmac(tag_key_, kKeyCheckLabel, check) != CryptoStatus::kOk) {
        SecureZero(tag_key_);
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

bool FrameTagger::Seal(const TagContext& context, std::vector<uint8_t>& frame,
                       std::span<const uint8_t> extra, size_t tag_size) const {
    if (frame.size() < kFrameHeaderSize ||
        (tag_size != kTagSize && tag_size != kBeaconTagSize) ||
        frame.size() + tag_size > kMaxFrameSize ||
        (frame[kFrameTypeOffset] & (kProtectedTypeBit | kReservedTypeBit)) !=
            0 ||
        frame.size() != kFrameHeaderSize + frame[kFramePayloadSizeOffset]) {
        return false;
    }
    const uint8_t plain_type = frame[kFrameTypeOffset];
    const uint8_t plain_size = frame[kFramePayloadSizeOffset];
    frame[kFrameTypeOffset] =
        static_cast<uint8_t>(plain_type | kProtectedTypeBit);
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
        (tag_size != kTagSize && tag_size != kBeaconTagSize) ||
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

uint32_t FrameTagger::TotalCmacCalls() {
    return g_cmac_calls.load(std::memory_order_relaxed);
}

}  // namespace security
}  // namespace loramesher

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE
