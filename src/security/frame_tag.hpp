/**
 * @file frame_tag.hpp
 * @brief Seal and open of a frame as a byte buffer: type bit, length rules
 * and the 4-byte tag
 */

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "security/i_crypto_backend.hpp"
#include "security/security_events.hpp"
#include "security/tag_context.hpp"
#include "utils/compat/span.hpp"

namespace loramesher {
namespace security {

/// Offsets of the base header inside a frame
constexpr size_t kFrameTypeOffset = 4;
constexpr size_t kFramePayloadSizeOffset = 5;
constexpr size_t kFrameHeaderSize = 6;

/// What a received frame looks like before any tag check
enum class FrameShape : uint8_t {
    kProtected = 0,  ///< Protected type, length consistent with its header
    kPlain,          ///< Type without the protected bit
    kMalformed,      ///< Protected type with a wrong length or a reserved bit
};

/**
 * @brief Classifies a frame by its type byte and its length
 *
 * A protected frame has bit 7 of the type set and bit 3 clear, carries at
 * least a tag, and is exactly 6 + payload_size bytes long.
 */
FrameShape ClassifyFrame(std::span<const uint8_t> frame);

/// The tag of a protected frame as a number, 0 when the frame is too short
uint32_t ReadTag(std::span<const uint8_t> frame);

/**
 * @brief Removes the tag of a protected frame, clears the protected bit and
 * lowers payload_size, leaving the plain frame
 *
 * @return false when the buffer is not a protected frame
 */
bool StripTag(std::vector<uint8_t>& frame, size_t tag_size = kTagSize);

/**
 * @brief Computes and checks the tags of one network key
 *
 * The tag key is derived once from the network key and its key schedule is
 * kept by the backend. The network key itself is not stored.
 */
class FrameTagger {
   public:
    /// @param backend AES backend, the platform default when null
    explicit FrameTagger(std::shared_ptr<const ICryptoBackend> backend = {});
    ~FrameTagger();

    FrameTagger(const FrameTagger&) = delete;
    FrameTagger& operator=(const FrameTagger&) = delete;

    /**
     * @brief Derives the tag key and the key check value from a network key
     * @return false when the AES backend failed
     */
    bool SetNetworkKey(const Key128& network_key);

    /// Whether a key was set
    bool HasKey() const { return has_key_; }

    /// Value that identifies the key in the security record
    uint32_t KeyCheck() const { return key_check_; }

    /**
     * @brief Tag of a frame: first bytes of CMAC(context, frame, extra)
     *
     * @param frame Every byte on air before the tag, payload_size final
     * @param extra Bytes covered and not sent, empty for most frames
     * @param tag Receives the tag. Its size is the tag length, kTagSize or
     *        kBeaconTagSize.
     * @return false when no key is set, the input is too long or AES failed
     */
    bool ComputeTag(const TagContext& context, std::span<const uint8_t> frame,
                    std::span<const uint8_t> extra,
                    std::span<uint8_t> tag) const;

    /**
     * @brief Turns a plain frame into its protected form
     *
     * Sets the protected bit, adds the tag size to payload_size and appends
     * the tag of @p tag_size bytes. The buffer is unchanged when the call
     * fails.
     */
    bool Seal(const TagContext& context, std::vector<uint8_t>& frame,
              std::span<const uint8_t> extra, size_t tag_size = kTagSize) const;

    /**
     * @brief Checks the tag of a protected frame in constant time
     * @param frame The frame as received, tag included
     */
    bool Verify(const TagContext& context, std::span<const uint8_t> frame,
                std::span<const uint8_t> extra,
                size_t tag_size = kTagSize) const;

    /// Tag computations of all taggers since the process started
    static uint32_t TotalCmacCalls();

   private:
    std::shared_ptr<const ICryptoBackend> backend_;
    Aes128Key tag_key_{};
    uint32_t key_check_ = 0;
    bool has_key_ = false;
};

}  // namespace security
}  // namespace loramesher
