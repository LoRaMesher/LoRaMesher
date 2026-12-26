/**
 * @file routing_log.hpp
 * @brief Text of the routing log lines: RT_TX, RT_RX, RT_TABLE and NM_COUNTS
 *
 * The lines are built from decoded routing fields, never from frame bytes, so
 * their text does not depend on how a frame is encoded on the air. The format
 * is described in docs/ROUTING_LOG.md and pinned by test_utils.
 */

#pragma once

#include <cstddef>
#include <cstdint>

#include "config/system_config.hpp"
#include "types/messages/base_header.hpp"
#include "types/messages/loramesher/routing_table_entry.hpp"
#include "utils/logger.hpp"

namespace loramesher {
namespace utils {

/**
 * @brief What a node did with one entry of a routing frame it received
 *
 * The value is the letter written after the entry in an RT_RX line.
 */
enum class RouteVerdict : char {
    kNotEvaluated = '-',  ///< The frame was not applied, see its res= field
    kAdded = 'A',         ///< New destination, stored
    kUpdated = 'U',       ///< Stored route changed to what the entry offers
    kRefreshed = 'F',     ///< Same route as stored, its age was reset
    kKept = 'K',          ///< Stored route is at least as good, entry not used
    kWaiting = 'W',       ///< Route or offer that is not taken yet
    kSelf = 'S',          ///< The destination is this node
    kSplitHorizon = 'H',  ///< The sender reaches the destination through us
    kHopLimit = 'X',      ///< The route would exceed the hop limit
    kInvalid = 'Z',       ///< Destination 0 or hop count 255
    kTableFull = 'T'      ///< New destination, no room in the table
};

/**
 * @brief Whether a verdict changed the table or refused the entry
 *
 * Added, updated, waiting, hop limit, invalid and table full are notable.
 * Refreshed, kept, self, split horizon and not evaluated repeat in every
 * frame of a settled network and are not.
 */
constexpr bool IsNotableVerdict(RouteVerdict verdict) {
    return verdict == RouteVerdict::kAdded ||
           verdict == RouteVerdict::kUpdated ||
           verdict == RouteVerdict::kWaiting ||
           verdict == RouteVerdict::kHopLimit ||
           verdict == RouteVerdict::kInvalid ||
           verdict == RouteVerdict::kTableFull;
}

/**
 * @brief Which entries of a received frame an RT_RX line lists
 */
enum class RoutingEntryDetail : uint8_t {
    kAll,     ///< Every entry of the frame
    kNotable  ///< Only entries whose verdict is notable
};

/**
 * @brief What a node did with a routing frame as a whole (res= field)
 */
enum class RoutingFrameResult : uint8_t {
    kApplied,          ///< "ok": every entry has its own verdict
    kOtherNetwork,     ///< "foreign": the sender follows another manager
    kSourceNotDirect,  ///< "nosrc": sender is not an active direct neighbour
    kUndecodable       ///< "bad": the frame could not be decoded
};

/**
 * @brief Fields of a routing frame that are not part of an entry
 */
struct RoutingFrameLogInfo {
    bool received = false;  ///< true gives RT_RX, false gives RT_TX
    AddressType peer = 0;   ///< Sender of an RT_RX, destination of an RT_TX
    AddressType network_manager = 0;
    uint8_t table_version = 0;
    uint8_t control_slot_index = 0xFF;  ///< Of the sender, 0xFF when none
    uint8_t capabilities = 0;           ///< Of the sender
    uint8_t data_slots = 0;             ///< Of the sender
    uint8_t reception_quality = 0;      ///< RT_RX: what the sender hears of us
    RoutingFrameResult result = RoutingFrameResult::kApplied;  ///< RT_RX
    /// Refresh entries of the frame, listed after its full entries. Their
    /// verdicts follow those of the full entries.
    const RoutingRefreshEntry* refresh = nullptr;
    uint8_t refresh_count = 0;
};

/**
 * @brief One row of a routing table dump
 */
struct RoutingTableLogRow {
    AddressType destination = 0;
    AddressType next_hop = 0;
    uint8_t hop_count = 0;
    bool active = false;
    uint8_t link_quality = 0;
    uint8_t control_slot_index = 0xFF;
    uint8_t capabilities = 0;
    uint32_t age_s = 0;  ///< Seconds since the destination was last confirmed
};

/**
 * @brief The four counts a network manager announces in its sync beacon
 */
struct ManagerCounts {
    uint16_t total_slots = 0;
    uint8_t control_slots = 0;
    uint8_t depth = 0;
    uint16_t slot_duration_ms = 0;

    bool operator==(const ManagerCounts& other) const {
        return total_slots == other.total_slots &&
               control_slots == other.control_slots && depth == other.depth &&
               slot_duration_ms == other.slot_duration_ms;
    }
};

/// Entries or rows written in one line. A longer list continues in the next
/// line, numbered by the p= field.
inline constexpr size_t kRoutingLogEntriesPerLine = 16;

/// Size of a buffer that holds any routing log line with its terminator.
inline constexpr size_t kRoutingLogLineSize = 720;

/// Largest age written in an RT_TABLE row, in seconds.
inline constexpr uint32_t kRoutingLogMaxAgeS = 99999;

/**
 * @brief Number of lines a list of @p total entries or rows takes
 */
constexpr size_t RoutingLogParts(size_t total) {
    return total == 0 ? 1
                      : (total + kRoutingLogEntriesPerLine - 1) /
                            kRoutingLogEntriesPerLine;
}

/**
 * @brief Number of entries the lines of one routing frame list
 *
 * @param verdicts One verdict per entry, or nullptr
 * @param total Number of entries of the frame
 * @param detail kNotable counts the entries with a notable verdict, none
 *        when @p verdicts is nullptr
 */
size_t RoutingLogListedEntries(const RouteVerdict* verdicts, size_t total,
                               RoutingEntryDetail detail);

/**
 * @brief Write one RT_TX or RT_RX line
 *
 * The n= field is always @p total and the nr= field the number of refresh
 * entries. With kNotable the e= field can list fewer entries, and the p=
 * field counts the lines of the listed entries. The refresh entries of
 * @p info are listed after the full entries.
 *
 * @param info Frame fields
 * @param entries All full entries of the frame
 * @param verdicts One verdict per full entry and then one per refresh
 *        entry for an RT_RX line, or nullptr
 * @param total Number of full entries of the frame
 * @param part Line number, from 0 to the number of parts - 1
 * @param buffer Destination, kRoutingLogLineSize bytes hold any line
 * @param size Size of @p buffer
 * @param detail Which entries the line lists
 * @return Length of the text, 0 when @p size is too small
 */
size_t FormatRoutingFrameLine(
    const RoutingFrameLogInfo& info, const RoutingTableEntry* entries,
    const RouteVerdict* verdicts, size_t total, size_t part, char* buffer,
    size_t size, RoutingEntryDetail detail = RoutingEntryDetail::kAll);

/**
 * @brief Write one RT_TABLE line
 *
 * @param rows Rows of this line only
 * @param row_count Number of rows in @p rows
 * @param total Number of rows of the whole table
 * @param part Line number, from 0
 * @param periodic true for a dump on the interval, false for one on a change
 * @param buffer Destination, kRoutingLogLineSize bytes hold any line
 * @param size Size of @p buffer
 * @return Length of the text, 0 when @p size is too small
 */
size_t FormatRoutingTableLine(const RoutingTableLogRow* rows, size_t row_count,
                              size_t total, size_t part, bool periodic,
                              char* buffer, size_t size);

/**
 * @brief Write the NM_COUNTS line for a change of the announced counts
 *
 * @param previous Counts of the beacon before, ignored when @p first
 * @param current Counts of the beacon being sent
 * @param first true for the first beacon of this manager
 * @param buffer Destination, 128 bytes hold any line
 * @param size Size of @p buffer
 * @return Length of the text, 0 when @p size is too small
 */
size_t FormatManagerCountsLine(const ManagerCounts& previous,
                               const ManagerCounts& current, bool first,
                               char* buffer, size_t size);

/**
 * @brief Whether routing log lines are compiled in and the log level shows them
 *
 * The lines are INFO lines. A caller also applies its own run-time switch.
 */
inline bool RoutingLogCompiledAndVisible() {
#if LORAMESHER_LOG_ROUTING && LORAMESHER_LOG_LEVEL <= 1
    return LOG.IsEnabled(LogLevel::kInfo);
#else
    return false;
#endif
}

/**
 * @brief Which entries an RT_RX line lists at the current log level
 *
 * Every entry when DEBUG lines are compiled in and shown, the notable ones
 * otherwise.
 */
inline RoutingEntryDetail ReceivedRoutingEntryDetail() {
#if LORAMESHER_LOG_LEVEL <= 0
    return LOG.IsEnabled(LogLevel::kDebug) ? RoutingEntryDetail::kAll
                                           : RoutingEntryDetail::kNotable;
#else
    return RoutingEntryDetail::kNotable;
#endif
}

/**
 * @brief Write the RT_TX or RT_RX lines of one routing frame to the log
 *
 * An RT_TX lists every entry. An RT_RX lists what
 * ReceivedRoutingEntryDetail() selects. Does nothing when
 * RoutingLogCompiledAndVisible() is false. Does not allocate.
 */
void LogRoutingFrame(const RoutingFrameLogInfo& info,
                     const RoutingTableEntry* entries,
                     const RouteVerdict* verdicts, size_t total);

/**
 * @brief Write the NM_COUNTS line to the log
 */
void LogManagerCounts(const ManagerCounts& previous,
                      const ManagerCounts& current, bool first);

}  // namespace utils
}  // namespace loramesher
