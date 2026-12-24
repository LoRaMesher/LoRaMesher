/**
 * @file message_cache.hpp
 * @brief Thread-safe per-node sequence counter and message de-duplication cache
 */

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

#include "types/messages/base_header.hpp"
#include "types/storage/resume_snapshot.hpp"
#include "utils/compat/span.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {

/**
 * @brief Sequence allocator and recently-seen (source, seq) cache
 *
 * Shared by every send and receive path of a node. Sends run on the
 * application thread and receives on the protocol task, so all operations are
 * thread-safe.
 *
 * Each entry keeps the time it was recorded. With a maximum age set, an entry
 * older than that no longer counts as seen: the sequence is 8 bits wide, so
 * a sender comes back to a number while the entry of its earlier packet with
 * that number may still be in the cache. The maximum age is the longest time
 * a copy of a packet can still arrive. Times are tick counts in milliseconds
 * and may wrap.
 */
class MessageCache {
   public:
    static constexpr size_t kCapacity = 32;

    /// Allocate the next per-node sequence number.
    uint8_t NextSeq() {
        return static_cast<uint8_t>(
            seq_.fetch_add(1, std::memory_order_relaxed) + 1);
    }

    /// Last sequence number returned by NextSeq() (0 before the first send).
    uint8_t LastSeq() const { return seq_.load(std::memory_order_relaxed); }

    /**
     * @brief Continue the sequence after @p last_seq
     *
     * Used when the node restarts: the next NextSeq() returns last_seq + 1.
     */
    void RestoreLastSeq(uint8_t last_seq) {
        seq_.store(last_seq, std::memory_order_relaxed);
    }

    /**
     * @brief Set how long a recorded message counts as seen
     *
     * @param max_age_ms Longest age of an entry, in milliseconds. An entry of
     *        exactly this age still counts. 0 keeps every entry until it is
     *        evicted.
     */
    void SetMaxAgeMs(uint32_t max_age_ms) {
        max_age_ms_.store(max_age_ms, std::memory_order_relaxed);
    }

    /// Longest age of an entry that still counts as seen (0: no limit).
    uint32_t GetMaxAgeMs() const {
        return max_age_ms_.load(std::memory_order_relaxed);
    }

    /// True if (source, seq) was recorded no longer ago than the maximum age.
    bool Contains(AddressType source, uint8_t seq, uint32_t now_ms) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return ContainsLocked(source, seq, now_ms);
    }

    /// Record (source, seq) at @p now_ms, evicting the oldest entry when full.
    void Record(AddressType source, uint8_t seq, uint32_t now_ms) {
        std::lock_guard<std::mutex> lock(mutex_);
        RecordLocked(source, seq, now_ms);
    }

    /**
     * @brief Record (source, seq) at @p now_ms unless it is already cached
     *
     * @return true if the entry was new and has been recorded
     */
    bool RecordIfNew(AddressType source, uint8_t seq, uint32_t now_ms) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (ContainsLocked(source, seq, now_ms)) {
            return false;
        }
        RecordLocked(source, seq, now_ms);
        return true;
    }

    /**
     * @brief Clear the cache of received messages
     *
     * The sequence counter keeps counting: neighbours may still cache this
     * node's recent packets, so restarting it would get new packets dropped
     * as duplicates.
     */
    void Reset() {
        std::lock_guard<std::mutex> lock(mutex_);
        entries_.fill({});
        head_ = 0;
    }

    /**
     * @brief Get the messages that count as seen at @p now_ms with the time
     *        each was recorded, in the order they were recorded
     */
    std::vector<storage::SeenMessage> GetSeenMessages(uint32_t now_ms) const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<storage::SeenMessage> seen;
        for (size_t i = 0; i < kCapacity; ++i) {
            const Entry& entry = entries_[(head_ + i) % kCapacity];
            if (entry.valid && !IsExpired(entry, now_ms)) {
                seen.push_back({entry.source, entry.seq, entry.recorded_ms});
            }
        }
        return seen;
    }

    /**
     * @brief Replace the cached messages with ones from GetSeenMessages()
     *
     * Each message keeps the time it was recorded, so the tick count must
     * have continued since GetSeenMessages().
     *
     * @param seen Messages, oldest first
     * @return true if restored; false (cache unchanged) if there are more
     *         than kCapacity messages
     */
    bool RestoreSeenMessages(std::span<const storage::SeenMessage> seen) {
        if (seen.size() > kCapacity) {
            return false;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        entries_.fill({});
        for (size_t i = 0; i < seen.size(); ++i) {
            entries_[i] = {seen[i].source, seen[i].sequence, true,
                           seen[i].recorded_ms};
        }
        head_ = static_cast<uint8_t>(seen.size() % kCapacity);
        return true;
    }

   private:
    struct Entry {
        AddressType source = 0;
        uint8_t seq = 0;
        bool valid = false;
        uint32_t recorded_ms = 0;  ///< Tick count when the entry was recorded
    };

    // The cache takes kCapacity x 8 bytes
    static_assert(sizeof(Entry) == 8);

    /// True if @p entry was recorded longer ago than the maximum age.
    bool IsExpired(const Entry& entry, uint32_t now_ms) const {
        const uint32_t max_age_ms = GetMaxAgeMs();
        return max_age_ms != 0 && now_ms - entry.recorded_ms > max_age_ms;
    }

    bool ContainsLocked(AddressType source, uint8_t seq,
                        uint32_t now_ms) const {
        for (const auto& entry : entries_) {
            if (entry.valid && entry.source == source && entry.seq == seq &&
                !IsExpired(entry, now_ms)) {
                return true;
            }
        }
        return false;
    }

    void RecordLocked(AddressType source, uint8_t seq, uint32_t now_ms) {
        // Expired entries leave the cache here, so none is still in it when
        // the tick count has gone round and its age looks short again
        for (auto& entry : entries_) {
            if (entry.valid && IsExpired(entry, now_ms)) {
                entry.valid = false;
            }
        }
        entries_[head_] = {source, seq, true, now_ms};
        head_ = static_cast<uint8_t>((head_ + 1) % kCapacity);
    }

    mutable std::mutex mutex_;
    std::array<Entry, kCapacity> entries_{};
    uint8_t head_ = 0;
    std::atomic<uint8_t> seq_{0};
    std::atomic<uint32_t> max_age_ms_{0};
};

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
