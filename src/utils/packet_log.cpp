// src/utils/packet_log.cpp
#include "utils/packet_log.hpp"

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstdarg>
#include <cstdio>

#include "config/system_config.hpp"
#include "types/messages/message_type.hpp"
#include "utils/logger.hpp"

namespace loramesher {
namespace utils {

namespace {

// Offsets inside the payload of a routed frame: next hop (2 bytes, little
// endian), TTL, then the sequence number. A group frame has a flags byte
// between the TTL and the sequence number.
constexpr size_t kNextHopOffset = 0;
constexpr size_t kSequenceOffset = 3;
constexpr size_t kGroupSequenceOffset = 4;

/// Appends printf-style text at @p offset and returns the new offset.
size_t Append(char* buf, size_t buf_size, size_t offset, const char* format,
              ...) LORAMESHER_PRINTF_FORMAT(4, 5);

size_t Append(char* buf, size_t buf_size, size_t offset, const char* format,
              ...) {
    if (offset + 1 >= buf_size) {
        return offset;
    }
    va_list args;
    va_start(args, format);
    const int written =
        vsnprintf(buf + offset, buf_size - offset, format, args);
    va_end(args);
    if (written <= 0) {
        return offset;
    }
    return offset +
           std::min(static_cast<size_t>(written), buf_size - offset - 1);
}

/// Appends " name=" and a value with one decimal, as "%.1f" would print it.
size_t AppendTenths(char* buf, size_t buf_size, size_t offset, const char* name,
                    float value) {
    const long tenths = std::lround(static_cast<double>(value) * 10.0);
    const unsigned long magnitude =
        static_cast<unsigned long>(tenths < 0 ? -tenths : tenths);
    return Append(buf, buf_size, offset, " %s=%s%lu.%lu", name,
                  tenths < 0 ? "-" : "", magnitude / 10, magnitude % 10);
}

}  // namespace

void DescribePacket(const BaseMessage& message, PacketLogRecord& record) {
    const MessageType type = message.GetType();
    record.type = static_cast<uint8_t>(type);
    record.source = message.GetSource();
    record.destination = message.GetDestination();
    record.size = message.GetTotalSize();
    record.has_route_fields = false;

    size_t sequence_offset = 0;
    switch (type) {
        case MessageType::DATA:
        case MessageType::DATA_RELIABLE:
        case MessageType::DATA_BROADCAST:
        case MessageType::ACK:
            sequence_offset = kSequenceOffset;
            break;
        case MessageType::DATA_GROUP:
            sequence_offset = kGroupSequenceOffset;
            break;
        default:
            return;
    }

    const auto payload = message.GetPayload();
    if (payload.size() <= sequence_offset) {
        return;
    }
    record.next_hop = static_cast<AddressType>(
        payload[kNextHopOffset] |
        (static_cast<AddressType>(payload[kNextHopOffset + 1]) << 8));
    record.sequence = payload[sequence_offset];
    record.has_route_fields = true;
}

size_t FormatPacketLogLine(const PacketLogRecord& record, char* buf,
                           size_t buf_size) {
    if (buf == nullptr || buf_size == 0) {
        return 0;
    }
    buf[0] = '\0';
    size_t offset = 0;

    const unsigned source = record.source;
    const unsigned destination = record.destination;
    const unsigned type = record.type;
    const unsigned size = static_cast<unsigned>(record.size);

    if (record.received) {
        offset = Append(buf, buf_size, offset,
                        "PKT_RX src=0x%04X dst=0x%04X type=0x%02X size=%u",
                        source, destination, type, size);
        offset = AppendTenths(buf, buf_size, offset, "rssi", record.rssi_dbm);
        offset = AppendTenths(buf, buf_size, offset, "snr", record.snr_db);
    } else {
        offset = Append(buf, buf_size, offset,
                        "PKT_TX dst=0x%04X src=0x%04X type=0x%02X size=%u",
                        destination, source, type, size);
    }

    if (record.has_route_fields) {
        offset = Append(buf, buf_size, offset, " via=0x%04X seq=%u",
                        static_cast<unsigned>(record.next_hop),
                        static_cast<unsigned>(record.sequence));
    } else {
        offset = Append(buf, buf_size, offset, " via=- seq=-");
    }

    offset = Append(buf, buf_size, offset, " slot=%u sf=%" PRIu32 " t=%" PRIu32,
                    static_cast<unsigned>(record.slot), record.superframe,
                    record.time_ms);

    if (record.result == PacketLogRecord::kResultOk) {
        offset = Append(buf, buf_size, offset, " res=ok");
    } else {
        offset = Append(buf, buf_size, offset, " res=err%d", record.result);
    }
    return offset;
}

void LogPacket(const PacketLogRecord& record) {
#if LORAMESHER_LOG_LEVEL > 1
    (void)record;
#else
    if (!LOG.IsEnabled(LogLevel::kInfo)) {
        return;
    }
    char line[kPacketLogLineSize];
    FormatPacketLogLine(record, line, sizeof(line));
    LOG.LogRaw(LogLevel::kInfo, line);
#endif
}

}  // namespace utils
}  // namespace loramesher
