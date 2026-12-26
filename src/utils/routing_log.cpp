/**
 * @file routing_log.cpp
 * @brief Text of the routing log lines: RT_TX, RT_RX, RT_TABLE and NM_COUNTS
 */

#include "utils/routing_log.hpp"

#include <algorithm>

#include "utils/logger.hpp"

namespace loramesher {
namespace utils {

namespace {

/// Appends text to a fixed buffer of at least one byte and remembers whether
/// everything fitted.
class LineWriter {
   public:
    LineWriter(char* buffer, size_t size)
        : cursor_(buffer), end_(buffer + size - 1), fits_(true) {}

    void Char(char c) {
        if (cursor_ < end_) {
            *cursor_++ = c;
        } else {
            fits_ = false;
        }
    }

    void Text(const char* text) {
        while (*text != '\0') {
            Char(*text++);
        }
    }

    void Hex(uint32_t value, int digits) {
        static const char kDigits[] = "0123456789ABCDEF";
        for (int shift = (digits - 1) * 4; shift >= 0; shift -= 4) {
            Char(kDigits[(value >> shift) & 0xF]);
        }
    }

    void Dec(uint32_t value) {
        char digits[10];
        int count = 0;
        do {
            digits[count++] = static_cast<char>('0' + value % 10);
            value /= 10;
        } while (value != 0);
        while (count > 0) {
            Char(digits[--count]);
        }
    }

    /// A control slot index, "-" when the node has none.
    void SlotIndex(uint8_t index) {
        if (index == 0xFF) {
            Char('-');
        } else {
            Dec(index);
        }
    }

    /// Terminates the text. Returns its length, 0 when it did not fit.
    size_t Finish(char* buffer) {
        if (!fits_) {
            *buffer = '\0';
            return 0;
        }
        *cursor_ = '\0';
        return static_cast<size_t>(cursor_ - buffer);
    }

   private:
    char* cursor_;
    char* end_;
    bool fits_;
};

const char* ResultText(RoutingFrameResult result) {
    switch (result) {
        case RoutingFrameResult::kApplied:
            return "ok";
        case RoutingFrameResult::kOtherNetwork:
            return "foreign";
        case RoutingFrameResult::kSourceNotDirect:
            return "nosrc";
        case RoutingFrameResult::kUndecodable:
        default:
            return "bad";
    }
}

/// Writes " n=<total> p=<part>/<parts>", the parts being those of
/// @p listed entries.
void WriteCountAndPart(LineWriter& out, size_t total, size_t listed,
                       size_t part) {
    out.Text(" n=");
    out.Dec(static_cast<uint32_t>(total));
    out.Text(" p=");
    out.Dec(static_cast<uint32_t>(part + 1));
    out.Char('/');
    out.Dec(static_cast<uint32_t>(RoutingLogParts(listed)));
}

/// Whether entry @p index of a frame is listed with @p detail.
bool IsListed(const RouteVerdict* verdicts, size_t index,
              RoutingEntryDetail detail) {
    if (detail == RoutingEntryDetail::kAll) {
        return true;
    }
    return verdicts != nullptr && IsNotableVerdict(verdicts[index]);
}

/// Writes "<name><old>><new>", for example " ctrl=3>4".
void WriteChange(LineWriter& out, const char* name, uint32_t previous,
                 uint32_t current, bool first) {
    out.Text(name);
    if (first) {
        out.Char('-');
    } else {
        out.Dec(previous);
    }
    out.Char('>');
    out.Dec(current);
}

}  // namespace

size_t RoutingLogListedEntries(const RouteVerdict* verdicts, size_t total,
                               RoutingEntryDetail detail) {
    size_t listed = 0;
    for (size_t i = 0; i < total; ++i) {
        if (IsListed(verdicts, i, detail)) {
            ++listed;
        }
    }
    return listed;
}

size_t FormatRoutingFrameLine(const RoutingFrameLogInfo& info,
                              const RoutingTableEntry* entries,
                              const RouteVerdict* verdicts, size_t total,
                              size_t part, char* buffer, size_t size,
                              RoutingEntryDetail detail) {
    if (buffer == nullptr || size == 0) {
        return 0;
    }
    LineWriter out(buffer, size);
    const size_t refresh_total =
        info.refresh == nullptr ? 0 : info.refresh_count;
    // Full entries and then refresh entries, one verdict each
    const size_t items = (entries == nullptr ? 0 : total) + refresh_total;
    const size_t listed = RoutingLogListedEntries(verdicts, items, detail);

    out.Text(info.received ? "RT_RX" : "RT_TX");
    WriteCountAndPart(out, total, listed, part);
    out.Text(" nr=");
    out.Dec(static_cast<uint32_t>(refresh_total));
    out.Text(info.received ? " from=" : " to=");
    out.Hex(info.peer, 4);
    out.Text(" nm=");
    out.Hex(info.network_manager, 4);
    out.Text(" v=");
    out.Dec(info.table_version);
    out.Text(" ci=");
    out.SlotIndex(info.control_slot_index);
    out.Text(" caps=");
    out.Hex(info.capabilities, 2);
    out.Text(" ds=");
    out.Dec(info.data_slots);
    if (info.received) {
        out.Text(" rq=");
        out.Dec(info.reception_quality);
        out.Text(" res=");
        out.Text(ResultText(info.result));
    }
    out.Text(" e=");

    // Position among the listed entries of the first one of this line and
    // of the one after its last
    const size_t first = part * kRoutingLogEntriesPerLine;
    const size_t last = std::min(listed, first + kRoutingLogEntriesPerLine);
    if (first >= last) {
        out.Char('-');
        return out.Finish(buffer);
    }
    size_t position = 0;
    const size_t full_total = items - refresh_total;
    for (size_t i = 0; i < items && position < last; ++i) {
        if (!IsListed(verdicts, i, detail)) {
            continue;
        }
        if (position++ < first) {
            continue;
        }
        if (position - 1 != first) {
            out.Char(',');
        }
        if (i >= full_total) {
            const RoutingRefreshEntry& refresh = info.refresh[i - full_total];
            out.Char('~');
            out.Hex(refresh.destination, 4);
            out.Char(':');
            out.Dec(refresh.hop_count);
            out.Char(':');
            out.Dec(refresh.sequence);
            if (info.received) {
                out.Char(':');
                out.Char(verdicts != nullptr
                             ? static_cast<char>(verdicts[i])
                             : static_cast<char>(RouteVerdict::kNotEvaluated));
            }
            continue;
        }
        const RoutingTableEntry& entry = entries[i];
        out.Hex(entry.destination, 4);
        out.Char(':');
        out.Dec(entry.hop_count);
        out.Char(':');
        out.Hex(entry.next_hop, 4);
        out.Char(':');
        out.Dec(entry.link_quality);
        out.Char(':');
        out.Dec(entry.reception_quality);
        out.Char(':');
        out.SlotIndex(entry.control_slot_index);
        out.Char(':');
        out.Hex(entry.capabilities, 2);
        if (info.received) {
            out.Char(':');
            out.Char(verdicts != nullptr
                         ? static_cast<char>(verdicts[i])
                         : static_cast<char>(RouteVerdict::kNotEvaluated));
        }
        // The sequence is the last item of an entry
        out.Char(':');
        out.Dec(entry.sequence);
    }
    return out.Finish(buffer);
}

size_t FormatRoutingTableLine(const RoutingTableLogRow* rows, size_t row_count,
                              size_t total, size_t part, bool periodic,
                              char* buffer, size_t size) {
    if (buffer == nullptr || size == 0) {
        return 0;
    }
    LineWriter out(buffer, size);

    out.Text("RT_TABLE");
    WriteCountAndPart(out, total, total, part);
    out.Text(periodic ? " why=timer" : " why=change");
    out.Text(" e=");
    if (rows == nullptr || row_count == 0) {
        out.Char('-');
        return out.Finish(buffer);
    }
    for (size_t i = 0; i < row_count; ++i) {
        const RoutingTableLogRow& row = rows[i];
        if (i != 0) {
            out.Char(',');
        }
        out.Hex(row.destination, 4);
        out.Char(':');
        out.Dec(row.hop_count);
        out.Char(':');
        out.Hex(row.next_hop, 4);
        out.Char(':');
        out.Char(row.active ? 'A' : 'I');
        out.Char(':');
        out.Dec(row.link_quality);
        out.Char(':');
        out.SlotIndex(row.control_slot_index);
        out.Char(':');
        out.Hex(row.capabilities, 2);
        out.Char(':');
        out.Dec(std::min(row.age_s, kRoutingLogMaxAgeS));
    }
    return out.Finish(buffer);
}

size_t FormatManagerCountsLine(const ManagerCounts& previous,
                               const ManagerCounts& current, bool first,
                               char* buffer, size_t size) {
    if (buffer == nullptr || size == 0) {
        return 0;
    }
    LineWriter out(buffer, size);

    out.Text("NM_COUNTS");
    WriteChange(out, " slots=", previous.total_slots, current.total_slots,
                first);
    WriteChange(out, " ctrl=", previous.control_slots, current.control_slots,
                first);
    WriteChange(out, " depth=", previous.depth, current.depth, first);
    WriteChange(out, " slot_ms=", previous.slot_duration_ms,
                current.slot_duration_ms, first);

    out.Text(" why=");
    if (first) {
        out.Text("first");
        return out.Finish(buffer);
    }
    bool any = false;
    auto reason = [&out, &any](bool applies, const char* text) {
        if (!applies) {
            return;
        }
        if (any) {
            out.Char('+');
        }
        out.Text(text);
        any = true;
    };
    reason(current.control_slots > previous.control_slots, "ctrl_up");
    reason(current.control_slots < previous.control_slots, "ctrl_down");
    reason(current.depth > previous.depth, "depth_up");
    reason(current.depth < previous.depth, "depth_down");
    reason(current.slot_duration_ms != previous.slot_duration_ms, "slot_ms");
    reason(!any && current.total_slots != previous.total_slots, "slots");
    if (!any) {
        out.Text("none");
    }
    return out.Finish(buffer);
}

void LogRoutingFrame(const RoutingFrameLogInfo& info,
                     const RoutingTableEntry* entries,
                     const RouteVerdict* verdicts, size_t total) {
#if LORAMESHER_LOG_ROUTING && LORAMESHER_LOG_LEVEL <= 1
    if (!LOG.IsEnabled(LogLevel::kInfo)) {
        return;
    }
    const RoutingEntryDetail detail =
        info.received ? ReceivedRoutingEntryDetail() : RoutingEntryDetail::kAll;
    char line[kRoutingLogLineSize];
    const size_t items = (entries == nullptr ? 0 : total) +
                         (info.refresh == nullptr ? 0 : info.refresh_count);
    const size_t parts =
        RoutingLogParts(RoutingLogListedEntries(verdicts, items, detail));
    for (size_t part = 0; part < parts; ++part) {
        if (FormatRoutingFrameLine(info, entries, verdicts, total, part, line,
                                   sizeof(line), detail) > 0) {
            LOG.LogRaw(LogLevel::kInfo, line);
        }
    }
#else
    (void)info;
    (void)entries;
    (void)verdicts;
    (void)total;
#endif
}

void LogManagerCounts(const ManagerCounts& previous,
                      const ManagerCounts& current, bool first) {
#if LORAMESHER_LOG_ROUTING && LORAMESHER_LOG_LEVEL <= 1
    if (!LOG.IsEnabled(LogLevel::kInfo)) {
        return;
    }
    char line[128];
    if (FormatManagerCountsLine(previous, current, first, line, sizeof(line)) >
        0) {
        LOG.LogRaw(LogLevel::kInfo, line);
    }
#else
    (void)previous;
    (void)current;
    (void)first;
#endif
}

}  // namespace utils
}  // namespace loramesher
