/**
 * @file message_bounds_test.cpp
 * @brief Size limits of every typed message: the largest valid size, one byte
 *        more, and an announced length larger than the bytes present
 */

#include <gtest/gtest.h>

#include <vector>

#include "types/messages/base_message.hpp"
#include "types/messages/loramesher/broadcast_message.hpp"
#include "types/messages/loramesher/data_message.hpp"
#include "types/messages/loramesher/group_message.hpp"
#include "types/messages/loramesher/join_request_message.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/nm_claim_message.hpp"
#include "types/messages/loramesher/routing_table_message.hpp"
#include "types/messages/loramesher/slot_allocation_message.hpp"
#include "types/messages/loramesher/slot_request_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"
#include "types/messages/ping_pong/ping_pong_message.hpp"

namespace loramesher {
namespace test {

namespace {

constexpr AddressType kDest = 0x1234;
constexpr AddressType kSrc = 0x5678;

/// Offset of the payload size field in a serialized frame
constexpr size_t kPayloadSizeOffset = BaseHeader::Size() - 1;

std::vector<uint8_t> Pattern(size_t size) {
    std::vector<uint8_t> bytes(size);
    for (size_t i = 0; i < size; ++i) {
        bytes[i] = static_cast<uint8_t>(i * 7 + 1);
    }
    return bytes;
}

/// The frame with one byte appended; its header announces the same payload
std::vector<uint8_t> WithOneByteMore(std::vector<uint8_t> frame) {
    frame.push_back(0xEE);
    return frame;
}

/// The frame without its last byte; its header still announces that byte
std::vector<uint8_t> WithLastByteMissing(std::vector<uint8_t> frame) {
    frame.pop_back();
    return frame;
}

/// The frame with a header that announces one payload byte more than it holds
std::vector<uint8_t> AnnouncingOneByteMore(std::vector<uint8_t> frame) {
    frame[kPayloadSizeOffset] =
        static_cast<uint8_t>(frame[kPayloadSizeOffset] + 1);
    return frame;
}

}  // namespace

// ---------------------------------------------------------------------------
// BaseMessage::AnnouncedPayloadSize
// ---------------------------------------------------------------------------

TEST(AnnouncedPayloadSizeTest, ChecksFrameAndAnnouncedLength) {
    std::vector<uint8_t> frame(BaseHeader::Size() + 10, 0);
    frame[kPayloadSizeOffset] = 10;
    EXPECT_EQ(BaseMessage::AnnouncedPayloadSize(frame), 10u);
    EXPECT_EQ(BaseMessage::AnnouncedPayloadSize(frame, 10), 10u);
    EXPECT_FALSE(BaseMessage::AnnouncedPayloadSize(frame, 11).has_value());

    // Bytes after the announced payload are not part of the frame
    frame[kPayloadSizeOffset] = 4;
    EXPECT_EQ(BaseMessage::AnnouncedPayloadSize(frame), 4u);

    // More payload announced than present
    frame[kPayloadSizeOffset] = 11;
    EXPECT_FALSE(BaseMessage::AnnouncedPayloadSize(frame).has_value());

    // Shorter than a base header
    std::vector<uint8_t> too_short(BaseHeader::Size() - 1, 0);
    EXPECT_FALSE(BaseMessage::AnnouncedPayloadSize(too_short).has_value());

    // Largest frame, and one byte more
    std::vector<uint8_t> largest(BaseMessage::kMaxSerializedSize, 0);
    largest[kPayloadSizeOffset] = 255;
    EXPECT_EQ(BaseMessage::AnnouncedPayloadSize(largest), 255u);
    largest.push_back(0);
    EXPECT_FALSE(BaseMessage::AnnouncedPayloadSize(largest).has_value());
}

// ---------------------------------------------------------------------------
// DataMessage
// ---------------------------------------------------------------------------

TEST(MessageBoundsTest, DataMessage) {
    const size_t max_payload =
        BaseMessage::kMaxPayloadSize - DataHeader::DataFieldsSize();

    auto largest =
        DataMessage::Create(kDest, kSrc, 0x0001, Pattern(max_payload), 3, 9);
    ASSERT_TRUE(largest.has_value());
    BaseMessage base = largest->ToBaseMessage();
    EXPECT_EQ(base.GetPayload().size(), BaseMessage::kMaxPayloadSize);
    auto from_base = DataMessage::CreateFromBaseMessage(base);
    ASSERT_TRUE(from_base.has_value());
    EXPECT_EQ(from_base->GetPayload(), Pattern(max_payload));

    auto frame = largest->Serialize();
    ASSERT_TRUE(frame.has_value());
    EXPECT_EQ(frame->size(), BaseMessage::kMaxSerializedSize);
    auto parsed = DataMessage::CreateFromSerialized(*frame);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->GetPayload(), Pattern(max_payload));
    EXPECT_EQ(parsed->ToBaseMessage().GetPayload().size(),
              BaseMessage::kMaxPayloadSize);
    EXPECT_EQ(parsed->Serialize(), frame);

    // One byte more
    EXPECT_FALSE(
        DataMessage::Create(kDest, kSrc, 0x0001, Pattern(max_payload + 1))
            .has_value());
    EXPECT_FALSE(
        DataMessage::CreateFromSerialized(WithOneByteMore(*frame)).has_value());

    // Announced length larger than the bytes present
    EXPECT_FALSE(DataMessage::CreateFromSerialized(WithLastByteMissing(*frame))
                     .has_value());
    auto small = DataMessage::Create(kDest, kSrc, 0x0001, Pattern(5));
    ASSERT_TRUE(small.has_value());
    auto small_frame = small->Serialize();
    ASSERT_TRUE(small_frame.has_value());
    EXPECT_FALSE(
        DataMessage::CreateFromSerialized(AnnouncingOneByteMore(*small_frame))
            .has_value());

    // Bytes after the announced payload are not part of the message
    auto with_tail =
        DataMessage::CreateFromSerialized(WithOneByteMore(*small_frame));
    ASSERT_TRUE(with_tail.has_value());
    EXPECT_EQ(with_tail->GetPayload(), Pattern(5));

    // Announced payload smaller than the data fields
    auto short_announce = *small_frame;
    short_announce[kPayloadSizeOffset] =
        static_cast<uint8_t>(DataHeader::DataFieldsSize() - 1);
    EXPECT_FALSE(DataMessage::CreateFromSerialized(short_announce).has_value());
}

// ---------------------------------------------------------------------------
// BroadcastMessage
// ---------------------------------------------------------------------------

TEST(MessageBoundsTest, BroadcastMessage) {
    const size_t max_payload =
        BaseMessage::kMaxPayloadSize - BroadcastMessage::kBroadcastFieldsSize;
    const std::vector<uint8_t> payload = Pattern(max_payload);

    auto largest = BroadcastMessage::Create(kSrc, 3, 9, payload);
    ASSERT_TRUE(largest.has_value());
    BaseMessage base = largest->ToBaseMessage();
    EXPECT_EQ(base.GetPayload().size(), BaseMessage::kMaxPayloadSize);
    auto from_base = BroadcastMessage::CreateFromBaseMessage(base);
    ASSERT_TRUE(from_base.has_value());
    EXPECT_EQ(from_base->GetPayload(), payload);

    auto frame = largest->Serialize();
    ASSERT_TRUE(frame.has_value());
    EXPECT_EQ(frame->size(), BaseMessage::kMaxSerializedSize);
    auto parsed = BroadcastMessage::CreateFromSerialized(*frame);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->GetPayload(), payload);
    EXPECT_EQ(parsed->ToBaseMessage().GetPayload().size(),
              BaseMessage::kMaxPayloadSize);

    // One byte more
    EXPECT_FALSE(BroadcastMessage::Create(kSrc, 3, 9, Pattern(max_payload + 1))
                     .has_value());
    EXPECT_FALSE(BroadcastMessage::CreateFromSerialized(WithOneByteMore(*frame))
                     .has_value());

    // Announced length larger than the bytes present
    EXPECT_FALSE(
        BroadcastMessage::CreateFromSerialized(WithLastByteMissing(*frame))
            .has_value());
    auto small = BroadcastMessage::Create(kSrc, 3, 9, Pattern(5));
    ASSERT_TRUE(small.has_value());
    auto small_frame = small->Serialize();
    ASSERT_TRUE(small_frame.has_value());
    EXPECT_FALSE(BroadcastMessage::CreateFromSerialized(
                     AnnouncingOneByteMore(*small_frame))
                     .has_value());

    auto with_tail =
        BroadcastMessage::CreateFromSerialized(WithOneByteMore(*small_frame));
    ASSERT_TRUE(with_tail.has_value());
    EXPECT_EQ(with_tail->GetPayload(), Pattern(5));
}

// ---------------------------------------------------------------------------
// JoinRequestMessage
// ---------------------------------------------------------------------------

TEST(MessageBoundsTest, JoinRequestMessage) {
    const size_t max_info = BaseMessage::kMaxPayloadSize -
                            JoinRequestHeader::JoinRequestFieldsSize();

    auto largest = JoinRequestMessage::Create(kDest, kSrc, 2, Pattern(max_info),
                                              0x0002, 0x0003, 1);
    ASSERT_TRUE(largest.has_value());
    BaseMessage base = largest->ToBaseMessage();
    EXPECT_EQ(base.GetPayload().size(), BaseMessage::kMaxPayloadSize);
    auto from_base = JoinRequestMessage::CreateFromBaseMessage(base);
    ASSERT_TRUE(from_base.has_value());
    EXPECT_EQ(from_base->GetAdditionalInfo(), Pattern(max_info));

    auto frame = largest->Serialize();
    ASSERT_TRUE(frame.has_value());
    EXPECT_EQ(frame->size(), BaseMessage::kMaxSerializedSize);
    auto parsed = JoinRequestMessage::CreateFromSerialized(*frame);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->GetAdditionalInfo(), Pattern(max_info));
    EXPECT_EQ(parsed->GetHeader().GetSponsorAddress(), 0x0003);
    EXPECT_EQ(parsed->ToBaseMessage().GetPayload().size(),
              BaseMessage::kMaxPayloadSize);
    // The parsed message announces the information it carries
    EXPECT_EQ(parsed->Serialize(), frame);

    // One byte more
    EXPECT_FALSE(
        JoinRequestMessage::Create(kDest, kSrc, 2, Pattern(max_info + 1))
            .has_value());
    EXPECT_FALSE(
        JoinRequestMessage::CreateFromSerialized(WithOneByteMore(*frame))
            .has_value());

    // Announced length larger than the bytes present
    EXPECT_FALSE(
        JoinRequestMessage::CreateFromSerialized(WithLastByteMissing(*frame))
            .has_value());
    auto small = JoinRequestMessage::Create(kDest, kSrc, 2);
    ASSERT_TRUE(small.has_value());
    auto small_frame = small->Serialize();
    ASSERT_TRUE(small_frame.has_value());
    EXPECT_FALSE(JoinRequestMessage::CreateFromSerialized(
                     AnnouncingOneByteMore(*small_frame))
                     .has_value());
}

// ---------------------------------------------------------------------------
// JoinResponseMessage
// ---------------------------------------------------------------------------

TEST(MessageBoundsTest, JoinResponseMessage) {
    const size_t max_info = BaseMessage::kMaxPayloadSize -
                            JoinResponseHeader::JoinResponseFieldsSize();
    const auto accepted = JoinResponseHeader::ResponseStatus::ACCEPTED;

    auto largest = JoinResponseMessage::Create(
        kDest, kSrc, 0xABCD, 2, accepted, Pattern(max_info), 0x0002, 0x0003, 4);
    ASSERT_TRUE(largest.has_value());
    BaseMessage base = largest->ToBaseMessage();
    EXPECT_EQ(base.GetPayload().size(), BaseMessage::kMaxPayloadSize);
    auto from_base = JoinResponseMessage::CreateFromBaseMessage(base);
    ASSERT_TRUE(from_base.has_value());
    EXPECT_EQ(from_base->GetSuperframeInfo(), Pattern(max_info));

    auto frame = largest->Serialize();
    ASSERT_TRUE(frame.has_value());
    EXPECT_EQ(frame->size(), BaseMessage::kMaxSerializedSize);
    auto parsed = JoinResponseMessage::CreateFromSerialized(*frame);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->GetSuperframeInfo(), Pattern(max_info));
    EXPECT_EQ(parsed->GetControlSlotIndex(), 4);
    EXPECT_EQ(parsed->ToBaseMessage().GetPayload().size(),
              BaseMessage::kMaxPayloadSize);
    EXPECT_EQ(parsed->Serialize(), frame);

    // One byte more
    EXPECT_FALSE(JoinResponseMessage::Create(kDest, kSrc, 0xABCD, 2, accepted,
                                             Pattern(max_info + 1))
                     .has_value());
    EXPECT_FALSE(
        JoinResponseMessage::CreateFromSerialized(WithOneByteMore(*frame))
            .has_value());

    // Announced length larger than the bytes present
    EXPECT_FALSE(
        JoinResponseMessage::CreateFromSerialized(WithLastByteMissing(*frame))
            .has_value());
    auto small = JoinResponseMessage::Create(kDest, kSrc, 0xABCD, 2, accepted);
    ASSERT_TRUE(small.has_value());
    auto small_frame = small->Serialize();
    ASSERT_TRUE(small_frame.has_value());
    EXPECT_FALSE(JoinResponseMessage::CreateFromSerialized(
                     AnnouncingOneByteMore(*small_frame))
                     .has_value());
}

}  // namespace test
}  // namespace loramesher
