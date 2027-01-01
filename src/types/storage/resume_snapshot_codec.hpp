/**
 * @file resume_snapshot_codec.hpp
 * @brief Binary encoding of a ResumeSnapshot
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "types/configurations/slot_config.hpp"
#include "types/storage/resume_snapshot.hpp"
#include "utils/compat/span.hpp"

namespace loramesher {
namespace storage {

/**
 * @brief Encodes and decodes ResumeSnapshot blobs
 *
 * Little-endian layout:
 * | Size    | Field                                                  |
 * |---------|--------------------------------------------------------|
 * | 4       | Magic "LMR1"                                           |
 * | 1       | Format version                                         |
 * | 1       | Length L of the embedded NetworkSnapshot blob          |
 * | L       | NetworkSnapshot blob (SnapshotCodec format)            |
 * | 30      | Timing: tick (4), persistent time (8), wake deadline   |
 * |         | (4), superframe start (4), superframes completed (4),  |
 * |         | slot duration (4), total slots (2)                     |
 * | 32      | Member: manager (2), slots per superframe (2), beacon  |
 * |         | node count (1), control slot (1), data slots (1),      |
 * |         | table version (1), last sync (4), last sync beacon (4),|
 * |         | last route cleanup (4), light-sleep clock error (4,    |
 * |         | signed ppm) and samples (1), deep-sleep clock error (4,|
 * |         | signed ppm) and samples (1), schedule offset at the    |
 * |         | last beacon (2, signed ms)                             |
 * | 2       | Group stream: started (1), next sequence (1)           |
 * | 2       | Slot count N                                           |
 * | 5 x N   | Slots: number (2), type (1), target (2)                |
 * | 4       | Control slots (1), discovery slots (2), flags (1,      |
 * |         | bit 0: slot table rebuild pending)                     |
 * | 1       | Route count R                                          |
 * | R x var | Routes, see below                                      |
 * | 1       | Sequence stream count S                                |
 * | 3 x S   | Streams: destination (2), next sequence (1)            |
 * | 1       | Delivery stream count D                                |
 * | 13 x D  | Delivery streams: source (2), group (1), highest (1),  |
 * |         | bitmap (4), last send timestamp (4), stream epoch (1)  |
 * | 1       | Seen message count M                                   |
 * | 7 x M   | Seen messages: source (2), sequence (1), time recorded |
 * |         | (4, tick)                                              |
 * | 1       | Open reliable message count P                          |
 * | P x var | Open reliable messages, see below                      |
 * | 4       | CRC-32 of all previous bytes                           |
 *
 * Each route is a record of up to 23 bytes: destination (2), next hop (2), hop count,
 * link quality, data slots, capabilities, advertised control slot, reception
 * quality (1 each), advertised next hop (2), sequence of the destination
 * (1), local control slot (1), last seen (4), last updated (4), with the
 * flags (1) after the destination. Flag bits 0-1 hold the network manager
 * and active flags. Bit 2 appends the link statistics (33 bytes) and bit 3
 * the path round-trip time (8 bytes); both are omitted while they hold
 * their initial values. Bit 4 says that the sequence was heard and bit 5
 * that an entry repeated it. Bit 6 marks a destination that is its own
 * next hop, and the next hop (2) is then left out.
 *
 * Each open reliable message is a 29-byte record followed by its payload:
 * destination (2), sequence (1), flags (1), retries left, retries allowed,
 * attempts not queued in a row and their limit (1 each), first timeout,
 * current timeout, timeout bound, requeue delay and next deadline (4 each),
 * payload length (1). Flag bit 0 is exponential backoff, bit 1 an attempt
 * waiting to be queued again and bit 2 that this attempt is a
 * retransmission. A message to a group address then carries its window:
 * window deadline (4), responder count (1) and the responders (2 each).
 */
class ResumeSnapshotCodec {
   public:
    /// Magic "LMR1" read as a little-endian 32-bit value
    static constexpr uint32_t kMagic = 0x31524D4C;
    static constexpr uint8_t kFormatVersion = 8;
    /// Version of a snapshot that ends with the state of the authenticated
    /// mode (ResumeSnapshot::kSecurityStateSize bytes before the CRC)
    static constexpr uint8_t kFormatVersionAuthenticated = 9;
    static constexpr size_t kRouteSize = 23;
    static constexpr size_t kLinkStatsSize = 33;
    static constexpr size_t kPathRttSize = 8;
    static constexpr size_t kSequenceStreamSize = 3;
    static constexpr size_t kMaxRoutes = 255;
    static constexpr size_t kMaxSequenceStreams = 254;
    static constexpr size_t kDeliveryStreamSize = 13;
    static constexpr size_t kMaxDeliveryStreams = 32;
    static constexpr size_t kSeenMessageSize = 7;
    static constexpr size_t kMaxSeenMessages = 32;
    static constexpr size_t kSlotSize = 5;
    static constexpr size_t kMaxSlots = kMaxSuperframeSlots;
    static constexpr size_t kPendingReliableSize = 29;
    static constexpr size_t kGroupWindowSize = 5;
    static constexpr size_t kMaxPendingReliable = 8;
    static constexpr size_t kMaxPendingPayload = 245;
    static constexpr size_t kMaxResponders = 254;

    /**
     * @brief Size in bytes of the encoded @p snapshot
     */
    static size_t EncodedSize(const ResumeSnapshot& snapshot);

    /**
     * @brief Largest blob of a member with no reliable message open
     *
     * Counts a route with link statistics and round-trip time and a sequence
     * stream for each of @p network_nodes nodes, one slot table entry for
     * each of @p superframe_slots slots, and full delivery-stream and
     * duplicate caches. Each open reliable message adds
     * kPendingReliableSize bytes and its payload on top.
     *
     * @param network_nodes Nodes the routing table can hold
     * @param superframe_slots Slots of the superframe the member follows
     * @param authenticated The snapshot ends with the state of the
     *        authenticated mode
     * @return Size in bytes
     */
    static size_t WorstCaseSize(size_t network_nodes, size_t superframe_slots,
                                bool authenticated = false);

    /**
     * @brief Encode a snapshot
     *
     * @param snapshot Snapshot to encode
     * @return The blob, or std::nullopt if the snapshot is not valid
     */
    static std::optional<std::vector<uint8_t>> Encode(
        const ResumeSnapshot& snapshot);

    /**
     * @brief Decode a blob produced by Encode()
     *
     * @param data Blob to decode
     * @return The snapshot, or std::nullopt if the blob is rejected
     */
    static std::optional<ResumeSnapshot> Decode(std::span<const uint8_t> data);

    /**
     * @brief True if @p data starts like a blob produced by Encode()
     */
    static bool HasMagic(std::span<const uint8_t> data);

    /**
     * @brief Check the content rules every encoded snapshot satisfies
     *
     * The embedded NetworkSnapshot is valid and belongs to a member; the
     * network manager is another unicast node; the superframe has slots of
     * non-zero duration matching the snapshot's superframe duration; routes,
     * sequence streams and delivery streams name distinct unicast nodes
     * (delivery streams: per kind) and fit their counts; every delivery
     * stream has delivered its highest sequence; seen messages come from
     * unicast nodes and fit their count; the slot table fits kMaxSlots, is in
     * slot order and holds known slot types. Open reliable messages fit their
     * count, go to another unicast node or to a group, differ in destination
     * or sequence (group messages: in sequence) and carry at most
     * kMaxPendingPayload bytes. Only group messages have a window deadline
     * and responders, which are distinct unicast nodes.
     */
    static bool IsValid(const ResumeSnapshot& snapshot);
};

}  // namespace storage
}  // namespace loramesher
