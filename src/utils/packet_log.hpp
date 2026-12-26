// src/utils/packet_log.hpp
#pragma once

#include <cstddef>
#include <cstdint>

#include "types/messages/base_message.hpp"

namespace loramesher {
namespace utils {

/**
 * @brief Everything one PKT_TX or PKT_RX log line reports about a frame
 *
 * The line format is a contract with the log analysis tools and is described
 * in docs/LOG_FORMAT.md.
 */
struct PacketLogRecord {
    /// Error code value written as "res=ok"
    static constexpr int kResultOk = 0;

    bool received = false;          ///< true for PKT_RX, false for PKT_TX
    uint8_t type = 0;               ///< MessageType value from the header
    AddressType source = 0;         ///< Source address from the header
    AddressType destination = 0;    ///< Destination address from the header
    size_t size = 0;                ///< Size of the frame on air, in bytes
    bool has_route_fields = false;  ///< Whether next_hop and sequence apply
    AddressType next_hop = 0;       ///< Next hop of a data or ACK frame
    uint8_t sequence = 0;           ///< Sequence number of a data or ACK frame
    uint16_t slot = 0;              ///< Slot of the node's schedule
    uint32_t superframe = 0;        ///< Node's own count of superframes
    uint32_t time_ms = 0;           ///< Node clock: hand-off or reception
    float rssi_dbm = 0.0f;          ///< RSSI of a received frame
    float snr_db = 0.0f;            ///< SNR of a received frame
    int result = kResultOk;         ///< kResultOk or a LoraMesherErrorCode
    uint32_t slot_offset_ms = 0;    ///< Time from the start of the slot
    uint16_t frame_id = 0;          ///< FrameId() of the frame
};

/// Size of a buffer that holds any packet log line with its terminator.
constexpr size_t kPacketLogLineSize = 192;

/**
 * @brief Short identifier of a frame, the same at its sender and receivers
 *
 * CRC-16/CCITT-FALSE of the frame as it is on the air: the six header bytes
 * and the payload. It costs no byte on the air. A frame that is relayed
 * changes on each hop, so each hop has its own identifier. Two different
 * frames share an identifier once in 65536 on average, so a tool also uses
 * the time and the source to pair a reception with its transmission.
 *
 * @param message The frame sent or received
 * @return uint16_t The identifier
 */
uint16_t FrameId(const BaseMessage& message);

/**
 * @brief Fill the fields of a record that come from the frame itself
 *
 * Sets type, source, destination, size and frame identifier, and for the
 * frame types that carry
 * a next hop and a sequence number (DATA, DATA_RELIABLE, DATA_BROADCAST,
 * DATA_GROUP and ACK) those two fields as well.
 *
 * @param message The frame sent or received
 * @param record Record to fill; the other fields are left as they are
 */
void DescribePacket(const BaseMessage& message, PacketLogRecord& record);

/**
 * @brief Write the PKT_TX or PKT_RX line of a record into a buffer
 *
 * Uses integer conversions only and does not allocate. The text is cut to
 * fit @p buf_size and always terminated.
 *
 * @param record The frame and its context
 * @param buf Destination buffer
 * @param buf_size Size of @p buf in bytes, kPacketLogLineSize fits any line
 * @return Length of the text written, without the terminator
 */
size_t FormatPacketLogLine(const PacketLogRecord& record, char* buf,
                           size_t buf_size);

/**
 * @brief Log the PKT_TX or PKT_RX line of a record at INFO level
 *
 * Does nothing in a build or at a run-time level that leaves INFO out.
 *
 * @param record The frame and its context
 */
void LogPacket(const PacketLogRecord& record);

}  // namespace utils
}  // namespace loramesher
