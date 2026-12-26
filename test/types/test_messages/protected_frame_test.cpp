/**
 * @file protected_frame_test.cpp
 * @brief Parse entries for frames with the protected bit, the beacon layout
 * with a network time, and the airtime of the frames of authenticated mode
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <vector>

#include "protocols/lora_mesh/services/subslot_scheduler.hpp"
#include "types/messages/base_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"
#include "types/messages/message_type.hpp"
#include "types/messages/wire_version.hpp"
#include "utils/lora_airtime.hpp"

namespace loramesher {
namespace test {

namespace {

constexpr std::array<MessageType, 13> kEveryType = {
    MessageType::DATA,          MessageType::DATA_BROADCAST,
    MessageType::DATA_RELIABLE, MessageType::DATA_GROUP,
    MessageType::ACK,           MessageType::HELLO,
    MessageType::ROUTE_TABLE,   MessageType::SYNC,
    MessageType::JOIN_REQUEST,  MessageType::JOIN_RESPONSE,
    MessageType::SLOT_REQUEST,  MessageType::SLOT_ALLOCATION,
    MessageType::NM_CLAIM};

/// A frame of @p raw_type with @p payload_size bytes of payload
std::vector<uint8_t> Frame(uint8_t raw_type, uint8_t payload_size) {
    std::vector<uint8_t> frame = {0x01, 0x0A,     0x03,
                                  0x0A, raw_type, payload_size};
    for (uint8_t i = 0; i < payload_size; ++i) {
        frame.push_back(static_cast<uint8_t>(0x30 + i));
    }
    return frame;
}

SyncBeaconHeader ProtectedBeaconHeader(uint32_t net_time) {
    SyncBeaconHeader header(0xFFFF, 0x0A01, 0xBEEF, 20, 750, 0x0A01, 0, 50, 5,
                            3);
    header.SetVersioned(
        wire::MakeVerFlags(wire::kWireVersion, wire::kLayoutFlagProtected),
        0x5A);
    header.SetNetTime(net_time);
    return header;
}

std::vector<uint8_t> SerializeHeader(const SyncBeaconHeader& header) {
    std::vector<uint8_t> bytes(header.GetSize());
    utils::ByteSerializer serializer(bytes);
    EXPECT_TRUE(header.Serialize(serializer));
    return bytes;
}

uint32_t Airtime(uint8_t sf, uint8_t coding_rate, uint16_t bytes) {
    return airtime::CalculateTimeOnAirMs(sf, 125.0f, coding_rate, bytes, 8,
                                         true, true,
                                         airtime::ShouldEnableLdro(sf, 125.0f));
}

}  // namespace

/**
 * @brief Section 13 test 21, rule F1. The parse entry of a node with the mode
 * off refuses every frame whose type has bit 7 set, for every message type.
 * Lean: safe_off_is_transparent.
 */
TEST(ProtectedFrameTest, PlainEntryRefusesEveryProtectedType) {
    for (const MessageType type : kEveryType) {
        const uint8_t raw = static_cast<uint8_t>(type);
        ASSERT_TRUE(BaseMessage::CreateFromSerialized(Frame(raw, 8)))
            << "type " << int(raw);
        EXPECT_FALSE(BaseMessage::CreateFromSerialized(Frame(raw | 0x80, 8)))
            << "type " << int(raw);
        EXPECT_FALSE(
            BaseMessage::CreateFromSerialized(Frame(raw | 0x80, 8), false))
            << "type " << int(raw);
        // The type byte of an encrypted frame
        EXPECT_FALSE(BaseMessage::CreateFromSerialized(Frame(raw | 0x88, 8)))
            << "type " << int(raw);
        EXPECT_FALSE(
            BaseMessage::CreateFromSerialized(Frame(raw | 0x88, 8), false))
            << "type " << int(raw);
    }
}

/**
 * @brief Rule F1. The entry of a node in authenticated mode takes a frame
 * with bit 7 and bit 3 set and keeps every byte as it was sent: the type
 * byte, the encrypted addresses and payload, and the tag.
 */
TEST(ProtectedFrameTest, ProtectedEntryKeepsTheFrameAsSent) {
    for (const MessageType type : kEveryType) {
        const uint8_t raw = static_cast<uint8_t>(type) | 0x88;
        const std::vector<uint8_t> frame = Frame(raw, 9);
        auto message = BaseMessage::CreateFromSerialized(frame, true);
        ASSERT_TRUE(message.has_value()) << "type " << int(raw);
        EXPECT_EQ(static_cast<uint8_t>(message->GetType()), raw);
        EXPECT_EQ(message->GetPayload().size(), 9u);
        auto bytes = message->Serialize();
        ASSERT_TRUE(bytes.has_value());
        EXPECT_EQ(*bytes, frame);
    }
}

/**
 * @brief Rule F2. A protected type without bit 3, which is the layout of
 * firmware that tags and does not encrypt, an unknown type under the two
 * bits and a length that differs from the header are refused.
 */
TEST(ProtectedFrameTest, ProtectedEntryRefusesOtherLayoutAndBadLength) {
    ASSERT_TRUE(BaseMessage::CreateFromSerialized(Frame(0x99, 8), true));
    // DATA with a tag and without the encryption bit, for every type
    EXPECT_FALSE(BaseMessage::CreateFromSerialized(Frame(0x91, 8), true));
    for (const MessageType type : kEveryType) {
        const uint8_t raw = static_cast<uint8_t>(type) | 0x80;
        EXPECT_FALSE(BaseMessage::CreateFromSerialized(Frame(raw, 8), true))
            << "type " << int(raw);
    }
    // No main type
    EXPECT_FALSE(BaseMessage::CreateFromSerialized(Frame(0x89, 8), true));
    // Subtype 0
    EXPECT_FALSE(BaseMessage::CreateFromSerialized(Frame(0x98, 8), true));

    std::vector<uint8_t> frame = Frame(0x99, 8);
    frame.push_back(0x00);
    EXPECT_FALSE(BaseMessage::CreateFromSerialized(frame, true));
    frame.resize(frame.size() - 2);
    EXPECT_FALSE(BaseMessage::CreateFromSerialized(frame, true));
    frame.resize(5);
    EXPECT_FALSE(BaseMessage::CreateFromSerialized(frame, true));
}

/**
 * @brief The entry for protected frames parses a plain frame exactly as the
 * plain entry.
 */
TEST(ProtectedFrameTest, ProtectedEntryParsesPlainFramesUnchanged) {
    for (const MessageType type : kEveryType) {
        const std::vector<uint8_t> frame = Frame(static_cast<uint8_t>(type), 8);
        auto plain = BaseMessage::CreateFromSerialized(frame);
        auto other = BaseMessage::CreateFromSerialized(frame, true);
        ASSERT_TRUE(plain.has_value());
        ASSERT_TRUE(other.has_value());
        EXPECT_EQ(*plain->Serialize(), *other->Serialize());
    }
}

/**
 * @brief Rule B1, section 3.2. The beacon of authenticated mode carries the
 * PROTECTED, BEACON_TAG8 and ENCRYPTED flags and 4 bytes of network time at
 * the end:
 * 19 bytes of payload, 25 bytes before the tag and 33 bytes on the air.
 */
TEST(ProtectedFrameTest, BeaconWithNetTimeIs25BytesBeforeTheTag) {
    const SyncBeaconHeader header = ProtectedBeaconHeader(0x00002005);
    EXPECT_TRUE(header.HasNetTime());
    EXPECT_EQ(header.GetSize(), 25u);
    const std::vector<uint8_t> bytes = SerializeHeader(header);
    ASSERT_EQ(bytes.size(), 25u);
    EXPECT_EQ(bytes[4], 0x41);
    EXPECT_EQ(bytes[5], 19);
    EXPECT_EQ(bytes[6], wire::MakeVerFlags(wire::kWireVersion,
                                           wire::kAuthenticatedLayoutFlags));
    EXPECT_EQ(wire::kAuthenticatedLayoutFlags, wire::kLayoutFlagProtected |
                                                   wire::kLayoutFlagBeaconTag8 |
                                                   wire::kLayoutFlagEncrypted);
    EXPECT_EQ(wire::kAuthenticatedLayoutFlags, 0x0E);
    EXPECT_EQ(bytes[21], 0x05);
    EXPECT_EQ(bytes[22], 0x20);
    EXPECT_EQ(bytes[23], 0x00);
    EXPECT_EQ(bytes[24], 0x00);
    EXPECT_EQ(bytes.size() + wire::kBeaconTagSize, 33u);

    auto message = SyncBeaconMessage::CreateFromSerialized(bytes);
    ASSERT_TRUE(message.has_value());
    EXPECT_TRUE(message->GetHeader().HasNetTime());
    EXPECT_EQ(message->GetHeader().GetNetTime(), 0x00002005u);
}

/**
 * @brief Rule B4. A forwarded beacon carries the network time of the beacon
 * it forwards.
 */
TEST(ProtectedFrameTest, ForwardedBeaconKeepsTheNetTime) {
    auto message = SyncBeaconMessage::CreateFromSerialized(
        SerializeHeader(ProtectedBeaconHeader(0x00123456)));
    ASSERT_TRUE(message.has_value());
    auto forwarded = message->CreateForwardedBeacon(0x0A02, 10, 50);
    ASSERT_TRUE(forwarded.has_value());
    EXPECT_TRUE(forwarded->GetHeader().HasNetTime());
    EXPECT_EQ(forwarded->GetHeader().GetNetTime(), 0x00123456u);
    EXPECT_EQ(forwarded->GetHeader().GetSize(), 25u);
}

/**
 * @brief A versioned beacon has 15 bytes of payload, or 19 with the PROTECTED
 * flag. Every other length is refused.
 */
TEST(ProtectedFrameTest, BeaconLengthMustMatchTheProtectedFlag) {
    // A received beacon reaches the beacon parser as a parsed frame
    const auto parse = [](const std::vector<uint8_t>& bytes) {
        auto frame = BaseMessage::CreateFromSerialized(bytes);
        EXPECT_TRUE(frame.has_value());
        return frame ? SyncBeaconMessage::CreateFromBaseMessage(*frame)
                     : std::nullopt;
    };
    const std::vector<uint8_t> with_time =
        SerializeHeader(ProtectedBeaconHeader(7));
    EXPECT_TRUE(parse(with_time).has_value());

    // Flag set, network time cut off: parsed as a beacon without a network
    // time. The flag stays visible, and the receiver refuses the beacon by
    // its flags or by its size.
    std::vector<uint8_t> cut(with_time.begin(), with_time.end() - 4);
    cut[5] = 15;
    auto without_time = parse(cut);
    ASSERT_TRUE(without_time.has_value());
    EXPECT_FALSE(without_time->GetHeader().HasNetTime());
    EXPECT_EQ(without_time->GetHeader().GetLayoutFlags(),
              wire::kAuthenticatedLayoutFlags);
    // Flag clear, network time present
    std::vector<uint8_t> unflagged = with_time;
    unflagged[6] = wire::MakeVerFlags(wire::kWireVersion, 0);
    EXPECT_FALSE(parse(unflagged).has_value());
    // Flag set, one byte too many
    std::vector<uint8_t> longer = with_time;
    longer.push_back(0);
    longer[5] = 20;
    EXPECT_FALSE(parse(longer).has_value());
}

/**
 * @brief The versioned beacon without the flag is unchanged: 21 bytes.
 */
TEST(ProtectedFrameTest, BeaconWithoutTheFlagHasNoNetTime) {
    SyncBeaconHeader header(0xFFFF, 0x0A01, 0xBEEF, 20, 750, 0x0A01, 0, 50, 5,
                            3);
    header.SetVersioned(wire::MakeVerFlags(wire::kWireVersion, 0), 0x5A);
    EXPECT_FALSE(header.HasNetTime());
    EXPECT_EQ(header.GetSize(), 21u);
    EXPECT_EQ(SerializeHeader(header).size(), 21u);
}

/**
 * @brief Section 13 test 23. Airtime of the 33-byte beacon and of the
 * 20-byte JOIN_REQUEST at 125 kHz, and the number of subslots of 5 that a
 * slot sized for the largest packet keeps for each, next to what the plain
 * 21-byte beacon keeps.
 * Lean: cost_beacon_airtime, cost_sync_subslots and cost_discovery_subslots
 * hold these figures for a 29-byte beacon. The 33-byte figures are not
 * modelled.
 */
TEST(ProtectedFrameTest, BeaconAndJoinRequestFitTheirSubslots) {
    struct Row {
        uint8_t sf;
        uint8_t max_packet;
        uint32_t beacon_ms;
        uint8_t sync_kept;
        uint8_t plain_sync_kept;
        uint8_t discovery_kept;
    };

    // Largest packet per spreading factor at 125 kHz
    const std::array<Row, 3> rows = {{{7, 242, 72, 3, 4, 4},
                                      {9, 115, 247, 2, 3, 3},
                                      {12, 51, 1810, 1, 1, 1}}};
    constexpr uint32_t kGuardMs = 50;
    constexpr uint32_t kMarginMs = 50;

    for (const Row& row : rows) {
        const uint32_t beacon_ms = Airtime(row.sf, 5, 33);
        const uint32_t join_ms = Airtime(row.sf, 5, 20);
        EXPECT_EQ(beacon_ms, row.beacon_ms) << "SF" << int(row.sf);

        // Slot of the largest packet, rounded up to 50 ms
        const uint32_t raw =
            Airtime(row.sf, 5, row.max_packet) + kGuardMs + kMarginMs;
        const uint32_t slot_ms = ((raw + 49) / 50) * 50;

        const auto kept = [&](uint32_t toa_ms) {
            protocols::lora_mesh::SubslotConfig config;
            config.num_subslots = 5;
            config.guard_time_ms = kGuardMs;
            uint8_t highest = 0;
            for (uint16_t id = 0; id < 5; ++id) {
                const auto timing =
                    protocols::lora_mesh::SubslotScheduler::ComputeTiming(
                        slot_ms, config, id, toa_ms);
                EXPECT_TRUE(timing.is_valid) << "SF" << int(row.sf);
                EXPECT_LE(timing.tx_start_offset_ms + toa_ms, slot_ms)
                    << "SF" << int(row.sf);
                highest = std::max<uint8_t>(highest, timing.assigned_subslot);
            }
            return static_cast<uint8_t>(highest + 1);
        };
        EXPECT_EQ(kept(beacon_ms), row.sync_kept) << "SF" << int(row.sf);
        EXPECT_EQ(kept(Airtime(row.sf, 5, 21)), row.plain_sync_kept)
            << "SF" << int(row.sf);
        EXPECT_EQ(kept(join_ms), row.discovery_kept) << "SF" << int(row.sf);
        if (row.sf == 7) {
            // The 4 bytes more of the beacon tag cost one subslot here: a
            // beacon of 29 bytes would keep 4
            EXPECT_EQ(kept(Airtime(7, 5, 29)), 4);
        }
    }
}

/**
 * @brief Section 13 test 23. Airtime steps of the beacon at SF7 and coding
 * rate 4/5: 33 bytes are one step of 5 symbols above 29 bytes, and one
 * more byte costs the next step.
 */
TEST(ProtectedFrameTest, BeaconAirtimeStepsAtSf7) {
    EXPECT_EQ(Airtime(7, 5, 29), 67u);
    EXPECT_EQ(Airtime(7, 5, 30), 72u);
    EXPECT_EQ(Airtime(7, 5, 33), 72u);
    EXPECT_EQ(Airtime(7, 5, 34), 77u);
}

}  // namespace test
}  // namespace loramesher
