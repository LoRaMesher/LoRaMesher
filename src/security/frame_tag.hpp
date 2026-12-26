/**
 * @file frame_tag.hpp
 * @brief Seal and open of a frame as a byte buffer: type bits, length rules,
 * the tag and the encryption of everything but type, size and tag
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
 * A protected frame has bit 7 and bit 3 of the type set, carries at least
 * a tag, and is exactly 6 + payload_size bytes long.
 */
FrameShape ClassifyFrame(std::span<const uint8_t> frame);

/// The tag of a protected frame as a number, 0 when the frame is too short
uint32_t ReadTag(std::span<const uint8_t> frame);

/**
 * @brief Removes the tag of a protected frame, clears the two type bits and
 * lowers payload_size, leaving the plain frame. The body is not changed:
 * the caller has decrypted it.
 *
 * @return false when the buffer is not a protected frame
 */
bool StripTag(std::vector<uint8_t>& frame, size_t tag_size = kTagSize);

/**
 * @brief Computes and checks the tags of one network key and encrypts and
 * decrypts the frames
 *
 * Three keys are derived once from the network key, each with its own
 * label: one for the tags, one for the keystream seed and one for the
 * keystream. The network key itself is not stored, and the backend is
 * told to forget it as soon as the three keys are made.
 *
 * The tag is the CMAC of the context, the frame with nothing encrypted and
 * the extra bytes. The keystream of a frame is AES in counter mode under
 * the keystream key, started from a seed: the CMAC, under the seed key, of
 * the context, the type byte, the size byte and the tag. Two frames get
 * the same keystream only when all of these are the same. The tag depends
 * on every byte of the frame, so frames that differ in any byte get
 * different keystreams even where their contexts are the same, up to the
 * chance that two tags are equal.
 */
class FrameTagger {
   public:
    /// @param backend AES backend, the platform default when null
    explicit FrameTagger(std::shared_ptr<const ICryptoBackend> backend = {});
    ~FrameTagger();

    FrameTagger(const FrameTagger&) = delete;
    FrameTagger& operator=(const FrameTagger&) = delete;

    /**
     * @brief Derives the three keys and the key check value from a network
     * key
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
     * Sets the two type bits, adds the tag size to payload_size and
     * appends the tag of @p tag_size bytes. The body is not encrypted yet:
     * Crypt() does that. The buffer is unchanged when the call fails. The
     * tag size must be the one of the domain of the context: kBeaconTagSize
     * for a beacon and kTagSize for every other frame. Seal(), Verify(),
     * Crypt() and KeystreamSeed() refuse another pairing.
     */
    bool Seal(const TagContext& context, std::vector<uint8_t>& frame,
              std::span<const uint8_t> extra, size_t tag_size = kTagSize) const;

    /**
     * @brief Checks the tag of a protected frame in constant time
     * @param frame The frame with its tag and with its body decrypted
     */
    bool Verify(const TagContext& context, std::span<const uint8_t> frame,
                std::span<const uint8_t> extra,
                size_t tag_size = kTagSize) const;

    /**
     * @brief Encrypts or decrypts a protected frame in place
     *
     * The same call does both. It changes the destination, the source and
     * every byte after the size byte up to the tag. The type byte, the size
     * byte and the tag stay as they are, and so does the first byte after
     * the size byte of a sync beacon (its version and layout flags).
     *
     * @param context The context of the frame. For a sync beacon only the
     *        domain is used, so a node that knows nothing of the network
     *        can decrypt it.
     * @param frame The frame with its tag
     * @return false when no key is set, the frame is not a protected one
     *         of @p tag_size or AES failed. The frame is then unchanged.
     */
    bool Crypt(const TagContext& context, std::span<uint8_t> frame,
               size_t tag_size = kTagSize) const;

    /**
     * @brief The seed of the keystream of a frame
     *
     * @param context Context as in Crypt()
     * @param type Type byte as on the air
     * @param size Size byte as on the air
     * @param tag The tag of the frame
     * @param seed Receives the seed. Byte 15 is the block counter and
     *        starts at 0.
     */
    bool KeystreamSeed(const TagContext& context, uint8_t type, uint8_t size,
                       std::span<const uint8_t> tag,
                       std::array<uint8_t, kKeystreamSeedSize>& seed) const;

    /// Overwrites the encrypted part of a frame with zeros
    static void WipeBody(std::span<uint8_t> frame, size_t tag_size = kTagSize);

    /// Tag and keystream seed computations of all taggers since the process
    /// started
    static uint32_t TotalCmacCalls();

   private:
    std::shared_ptr<const ICryptoBackend> backend_;
    Aes128Key tag_key_{};
    Aes128Key seed_key_{};
    Aes128Key stream_key_{};
    /// Keystream of the frame in work, zero between two calls. A tagger is
    /// used from one task.
    mutable std::array<uint8_t, 255> stream_{};
    uint32_t key_check_ = 0;
    bool has_key_ = false;
};

}  // namespace security
}  // namespace loramesher
