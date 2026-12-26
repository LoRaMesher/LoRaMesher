/**
 * @file test/test_utils/packet_log_test.cpp
 * @brief Pins the PKT_TX and PKT_RX log lines described in docs/LOG_FORMAT.md
 *
 * The exact strings below are the contract with log_analyzer.html,
 * tools/lm_trace.py and experiments/parse_logs.py. A change here needs the
 * same change in docs/LOG_FORMAT.md and in those tools.
 */
#include <gtest/gtest.h>

#include <cstring>
#include <memory>
#include <regex>
#include <string>
#include <vector>

#include "types/messages/base_message.hpp"
#include "types/messages/loramesher/broadcast_message.hpp"
#include "types/messages/loramesher/data_message.hpp"
#include "types/messages/loramesher/group_message.hpp"
#include "types/messages/message_type.hpp"
#include "utils/logger.hpp"
#include "utils/packet_log.hpp"

using namespace loramesher;
using utils::DescribePacket;
using utils::FormatPacketLogLine;
using utils::kPacketLogLineSize;
using utils::PacketLogRecord;

namespace {

std::string Line(const PacketLogRecord& record) {
    char buf[kPacketLogLineSize];
    const size_t length = FormatPacketLogLine(record, buf, sizeof(buf));
    EXPECT_EQ(length, std::strlen(buf));
    return std::string(buf);
}

PacketLogRecord SentData() {
    PacketLogRecord record;
    record.received = false;
    record.type = static_cast<uint8_t>(MessageType::DATA);
    record.source = 0x1000;
    record.destination = 0x1002;
    record.size = 13;
    record.has_route_fields = true;
    record.next_hop = 0x1001;
    record.sequence = 229;
    record.slot = 5;
    record.superframe = 7;
    record.time_ms = 1025800;
    record.slot_offset_ms = 52;
    record.frame_id = 0x3A7C;
    return record;
}

PacketLogRecord ReceivedBeacon() {
    PacketLogRecord record;
    record.received = true;
    record.type = static_cast<uint8_t>(MessageType::SYNC_BEACON);
    record.source = 0x1000;
    record.destination = 0xFFFF;
    record.size = 21;
    record.slot = 0;
    record.superframe = 1;
    record.time_ms = 1000107;
    record.rssi_dbm = -100.0f;
    record.snr_db = 0.0f;
    record.slot_offset_ms = 107;
    record.frame_id = 0x00B4;
    return record;
}

/// Keeps the last message of a level written through the logger.
class LastLineHandler : public LogHandler {
   public:
    int writes_ = 0;
    LogLevel last_level_ = LogLevel::kDebug;
    std::string last_message_;

    void Write(LogLevel level, const char* /*node_addr*/,
               const char* message) override {
        writes_++;
        last_level_ = level;
        last_message_ = message ? message : "";
    }

    void Flush() override {}
};

}  // namespace

TEST(PacketLogFormat, SentDataFrame) {
    EXPECT_EQ(Line(SentData()),
              "PKT_TX dst=0x1002 src=0x1000 type=0x11 size=13 via=0x1001 "
              "seq=229 slot=5 sf=7 t=1025800 res=ok off=52 fid=3A7C");
}

TEST(PacketLogFormat, ReceivedFrameWithoutRouteFields) {
    EXPECT_EQ(Line(ReceivedBeacon()),
              "PKT_RX src=0x1000 dst=0xFFFF type=0x46 size=21 rssi=-100.0 "
              "snr=0.0 via=- seq=- slot=0 sf=1 t=1000107 res=ok off=107 "
              "fid=00B4");
}

TEST(PacketLogFormat, ReceivedDataFrame) {
    PacketLogRecord record = SentData();
    record.received = true;
    record.rssi_dbm = -71.5f;
    record.snr_db = 9.25f;
    EXPECT_EQ(Line(record),
              "PKT_RX src=0x1000 dst=0x1002 type=0x11 size=13 rssi=-71.5 "
              "snr=9.3 via=0x1001 seq=229 slot=5 sf=7 t=1025800 res=ok off=52 "
              "fid=3A7C");
}

TEST(PacketLogFormat, FailedResultCarriesTheErrorCode) {
    PacketLogRecord record = SentData();
    record.result = static_cast<int>(LoraMesherErrorCode::kInvalidState);
    const std::string line = Line(record);
    const std::string expected_end =
        " res=err" +
        std::to_string(static_cast<int>(LoraMesherErrorCode::kInvalidState)) +
        " off=52 fid=3A7C";
    ASSERT_GE(line.size(), expected_end.size());
    EXPECT_EQ(line.substr(line.size() - expected_end.size()), expected_end);
}

TEST(PacketLogFormat, SignalValuesHaveOneDecimal) {
    PacketLogRecord record = ReceivedBeacon();
    record.rssi_dbm = -0.4f;
    record.snr_db = -12.75f;
    const std::string line = Line(record);
    EXPECT_NE(line.find(" rssi=-0.4 "), std::string::npos) << line;
    EXPECT_NE(line.find(" snr=-12.8 "), std::string::npos) << line;
}

TEST(PacketLogFormat, LongestLineFitsTheBuffer) {
    PacketLogRecord record;
    record.received = true;
    record.type = 0xFF;
    record.source = 0xFFFF;
    record.destination = 0xFFFF;
    record.size = 255;
    record.has_route_fields = true;
    record.next_hop = 0xFFFF;
    record.sequence = 255;
    record.slot = 65535;
    record.superframe = UINT32_MAX;
    record.time_ms = UINT32_MAX;
    record.rssi_dbm = -200.5f;
    record.snr_db = -100.5f;
    record.result = 1000;
    record.slot_offset_ms = UINT32_MAX;
    record.frame_id = 0xFFFF;
    const std::string line = Line(record);
    EXPECT_LT(line.size(), kPacketLogLineSize - 1);
    EXPECT_EQ(line.substr(line.size() - 36),
              " res=err1000 off=4294967295 fid=FFFF");
}

TEST(PacketLogFormat, SmallBufferIsTerminated) {
    char buf[16];
    std::memset(buf, 'x', sizeof(buf));
    const size_t length = FormatPacketLogLine(SentData(), buf, sizeof(buf));
    EXPECT_EQ(length, sizeof(buf) - 1);
    EXPECT_EQ(std::string(buf), "PKT_TX dst=0x10");
}

// The patterns of log_analyzer.html and experiments/parse_logs.py that read
// captures made before these lines gained their trailing fields.
TEST(PacketLogFormat, EarlierPatternsStillMatch) {
    const std::regex earlier_tx(
        "PKT_TX dst=0x([0-9A-Fa-f]+) src=0x([0-9A-Fa-f]+) "
        "type=0x([0-9A-Fa-f]+) size=(\\d+)");
    const std::regex earlier_rx(
        "PKT_RX src=0x([0-9A-Fa-f]+) dst=0x([0-9A-Fa-f]+) "
        "type=0x([0-9A-Fa-f]+) size=(\\d+) rssi=(-?\\d+\\.?\\d*) "
        "snr=(-?\\d+\\.?\\d*)");
    std::smatch match;

    const std::string tx = Line(SentData());
    ASSERT_TRUE(std::regex_search(tx, match, earlier_tx));
    EXPECT_EQ(match[1], "1002");
    EXPECT_EQ(match[2], "1000");
    EXPECT_EQ(match[3], "11");
    EXPECT_EQ(match[4], "13");

    const std::string rx = Line(ReceivedBeacon());
    ASSERT_TRUE(std::regex_search(rx, match, earlier_rx));
    EXPECT_EQ(match[1], "1000");
    EXPECT_EQ(match[2], "FFFF");
    EXPECT_EQ(match[3], "46");
    EXPECT_EQ(match[4], "21");
    EXPECT_EQ(match[5], "-100.0");
    EXPECT_EQ(match[6], "0.0");
}

// The full pattern documented in docs/LOG_FORMAT.md.
TEST(PacketLogFormat, DocumentedPatternMatchesEveryField) {
    const std::regex documented(
        "PKT_(TX|RX) (?:dst|src)=0x([0-9A-F]{4}) (?:src|dst)=0x([0-9A-F]{4}) "
        "type=0x([0-9A-F]{2}) size=(\\d+)"
        "(?: rssi=(-?\\d+\\.\\d) snr=(-?\\d+\\.\\d))?"
        " via=(-|0x[0-9A-F]{4}) seq=(-|\\d+) slot=(\\d+) sf=(\\d+) t=(\\d+) "
        "res=(ok|err\\d+) off=(\\d+) fid=([0-9A-F]{4})$");
    std::smatch match;

    const std::string tx = Line(SentData());
    ASSERT_TRUE(std::regex_search(tx, match, documented)) << tx;
    EXPECT_EQ(match[1], "TX");
    EXPECT_EQ(match[8], "0x1001");
    EXPECT_EQ(match[9], "229");
    EXPECT_EQ(match[10], "5");
    EXPECT_EQ(match[11], "7");
    EXPECT_EQ(match[12], "1025800");
    EXPECT_EQ(match[13], "ok");
    EXPECT_EQ(match[14], "52");
    EXPECT_EQ(match[15], "3A7C");

    const std::string rx = Line(ReceivedBeacon());
    ASSERT_TRUE(std::regex_search(rx, match, documented)) << rx;
    EXPECT_EQ(match[1], "RX");
    EXPECT_EQ(match[6], "-100.0");
    EXPECT_EQ(match[8], "-");
    EXPECT_EQ(match[9], "-");
}

TEST(PacketLogDescribe, DataFrameHasNextHopAndSequence) {
    const std::vector<uint8_t> payload = {1, 2, 3};
    for (MessageType type :
         {MessageType::DATA, MessageType::DATA_RELIABLE, MessageType::ACK}) {
        auto data =
            DataMessage::Create(0x1002, 0x1000, 0x1001, payload, 10, 229, type);
        ASSERT_TRUE(data.has_value());
        const BaseMessage frame = data->ToBaseMessage();

        PacketLogRecord record;
        DescribePacket(frame, record);
        EXPECT_EQ(record.type, static_cast<uint8_t>(type));
        EXPECT_EQ(record.source, 0x1000);
        EXPECT_EQ(record.destination, 0x1002);
        EXPECT_EQ(record.size, frame.GetTotalSize());
        EXPECT_TRUE(record.has_route_fields);
        EXPECT_EQ(record.next_hop, 0x1001);
        EXPECT_EQ(record.sequence, 229);
    }
}

// The identifier is the CRC-16/CCITT-FALSE of the bytes handed to the radio,
// so a receiver that rebuilds the frame from those bytes gets the same value.
TEST(PacketLogDescribe, FrameIdIsTheCrcOfTheBytesOnAir) {
    const std::vector<uint8_t> payload = {1, 2, 3};
    auto data = DataMessage::Create(0x1002, 0x1000, 0x1001, payload, 10, 229,
                                    MessageType::DATA);
    ASSERT_TRUE(data.has_value());
    const BaseMessage sent = data->ToBaseMessage();
    const auto on_air = sent.Serialize();
    ASSERT_TRUE(on_air.has_value());

    uint16_t crc = 0xFFFF;
    for (uint8_t byte : *on_air) {
        crc = static_cast<uint16_t>(crc ^ (static_cast<uint16_t>(byte) << 8));
        for (int bit = 0; bit < 8; ++bit) {
            crc = static_cast<uint16_t>(
                (crc & 0x8000u) != 0 ? (crc << 1) ^ 0x1021u : crc << 1);
        }
    }
    EXPECT_EQ(utils::FrameId(sent), crc);

    const auto received = BaseMessage::CreateFromSerialized(*on_air);
    ASSERT_TRUE(received.has_value());
    EXPECT_EQ(utils::FrameId(*received), utils::FrameId(sent));

    PacketLogRecord record;
    DescribePacket(*received, record);
    EXPECT_EQ(record.frame_id, crc);

    // The next hop of a relayed copy differs, and so does its identifier
    auto relayed = DataMessage::Create(0x1002, 0x1000, 0x1002, payload, 9, 229,
                                       MessageType::DATA);
    ASSERT_TRUE(relayed.has_value());
    EXPECT_NE(utils::FrameId(relayed->ToBaseMessage()), crc);
}

TEST(PacketLogDescribe, BroadcastFrameHasSequence) {
    const std::vector<uint8_t> payload = {1, 2, 3};
    auto broadcast = BroadcastMessage::Create(0x1000, 4, 17, payload);
    ASSERT_TRUE(broadcast.has_value());

    PacketLogRecord record;
    DescribePacket(broadcast->ToBaseMessage(), record);
    EXPECT_EQ(record.type, static_cast<uint8_t>(MessageType::DATA_BROADCAST));
    EXPECT_TRUE(record.has_route_fields);
    EXPECT_EQ(record.next_hop, kBroadcastAddress);
    EXPECT_EQ(record.sequence, 17);
}

TEST(PacketLogDescribe, GroupFrameReadsSequenceAfterItsFlags) {
    const std::vector<uint8_t> payload = {1, 2, 3};
    auto group = GroupMessage::Create(0x8001, 0x1000, 4, 0x01, 42, payload);
    ASSERT_TRUE(group.has_value());

    PacketLogRecord record;
    DescribePacket(group->ToBaseMessage(), record);
    EXPECT_EQ(record.type, static_cast<uint8_t>(MessageType::DATA_GROUP));
    EXPECT_EQ(record.destination, 0x8001);
    EXPECT_TRUE(record.has_route_fields);
    EXPECT_EQ(record.next_hop, kBroadcastAddress);
    EXPECT_EQ(record.sequence, 42);
}

TEST(PacketLogDescribe, ControlFrameHasNoRouteFields) {
    const std::vector<uint8_t> payload = {1, 2, 3, 4, 5, 6};
    for (MessageType type :
         {MessageType::SYNC_BEACON, MessageType::ROUTE_TABLE,
          MessageType::JOIN_REQUEST, MessageType::JOIN_RESPONSE,
          MessageType::NM_CLAIM}) {
        auto frame = BaseMessage::Create(0xFFFF, 0x1000, type, payload);
        ASSERT_TRUE(frame.has_value());

        PacketLogRecord record;
        record.has_route_fields = true;
        DescribePacket(*frame, record);
        EXPECT_EQ(record.type, static_cast<uint8_t>(type));
        EXPECT_FALSE(record.has_route_fields);
    }
}

TEST(PacketLogDescribe, ShortDataFrameHasNoRouteFields) {
    const std::vector<uint8_t> payload = {1, 2};
    auto frame =
        BaseMessage::Create(0x1002, 0x1000, MessageType::DATA, payload);
    ASSERT_TRUE(frame.has_value());

    PacketLogRecord record;
    DescribePacket(*frame, record);
    EXPECT_FALSE(record.has_route_fields);
}

TEST(PacketLogWrite, LineIsWrittenAtInfoLevel) {
    auto handler = std::make_unique<LastLineHandler>();
    auto* raw = handler.get();
    std::unique_ptr<LogHandler> previous = LOG.SetHandler(std::move(handler));
    LOG.SetLogLevel(LogLevel::kDebug);

    utils::LogPacket(SentData());

#if LORAMESHER_LOG_LEVEL <= 1
    EXPECT_EQ(raw->writes_, 1);
    EXPECT_EQ(raw->last_level_, LogLevel::kInfo);
    EXPECT_EQ(raw->last_message_, Line(SentData()));
#else
    EXPECT_EQ(raw->writes_, 0);
#endif

    LOG.SetHandler(std::move(previous));
}

TEST(PacketLogWrite, NothingIsWrittenAboveInfoLevel) {
    auto handler = std::make_unique<LastLineHandler>();
    auto* raw = handler.get();
    std::unique_ptr<LogHandler> previous = LOG.SetHandler(std::move(handler));
    LOG.SetLogLevel(LogLevel::kWarning);

    utils::LogPacket(SentData());
    EXPECT_EQ(raw->writes_, 0);

    LOG.SetLogLevel(LogLevel::kDebug);
    LOG.SetHandler(std::move(previous));
}
