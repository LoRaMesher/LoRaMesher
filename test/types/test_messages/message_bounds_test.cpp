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

// ---------------------------------------------------------------------------
// GroupMessage
// ---------------------------------------------------------------------------

TEST(MessageBoundsTest, GroupMessage) {
    const AddressType kGroup = 0x8001;
    const size_t max_payload =
        BaseMessage::kMaxPayloadSize - GroupMessage::kGroupFieldsSize;
    const std::vector<uint8_t> payload = Pattern(max_payload);

    auto largest = GroupMessage::Create(kGroup, kSrc, 3, 0, 9, payload);
    ASSERT_TRUE(largest.has_value());
    BaseMessage base = largest->ToBaseMessage();
    EXPECT_EQ(base.GetPayload().size(), BaseMessage::kMaxPayloadSize);
    auto from_base = GroupMessage::CreateFromBaseMessage(base);
    ASSERT_TRUE(from_base.has_value());
    EXPECT_EQ(from_base->GetPayload(), payload);

    auto frame = largest->Serialize();
    ASSERT_TRUE(frame.has_value());
    EXPECT_EQ(frame->size(), BaseMessage::kMaxSerializedSize);
    EXPECT_EQ((*frame)[kPayloadSizeOffset], 255);

    // One byte more
    EXPECT_FALSE(
        GroupMessage::Create(kGroup, kSrc, 3, 0, 9, Pattern(max_payload + 1))
            .has_value());

    // Announced length larger than the bytes present: the group message is
    // parsed from a BaseMessage, which refuses such a frame
    EXPECT_FALSE(BaseMessage::CreateFromSerialized(WithLastByteMissing(*frame))
                     .has_value());

    // A payload shorter than the group fields
    std::vector<uint8_t> short_payload(GroupMessage::kGroupFieldsSize - 1, 0);
    auto short_base = BaseMessage::Create(kGroup, kSrc, MessageType::DATA_GROUP,
                                          short_payload);
    ASSERT_TRUE(short_base.has_value());
    EXPECT_FALSE(GroupMessage::CreateFromBaseMessage(*short_base).has_value());
}

// ---------------------------------------------------------------------------
// RoutingTableMessage
// ---------------------------------------------------------------------------

TEST(MessageBoundsTest, RoutingTableMessage) {
    std::vector<RoutingTableEntry> entries;
    for (uint8_t i = 0; i < RoutingTableMessage::kMaxRoutingEntries; ++i) {
        entries.emplace_back(static_cast<AddressType>(0x0100 + i), 1, 200, 2);
    }

    auto largest = RoutingTableMessage::Create(kDest, kSrc, 0x0001, 7, entries);
    ASSERT_TRUE(largest.has_value());
    BaseMessage base = largest->ToBaseMessage();
    const size_t payload_size = RoutingTableHeader::RoutingTableFieldsSize() +
                                entries.size() * RoutingTableEntry::Size();
    ASSERT_LE(payload_size, BaseMessage::kMaxPayloadSize);
    EXPECT_EQ(base.GetPayload().size(), payload_size);
    auto from_base = RoutingTableMessage::CreateFromBaseMessage(base);
    ASSERT_TRUE(from_base.has_value());
    EXPECT_EQ(from_base->GetEntries().size(), entries.size());

    auto frame = largest->Serialize();
    ASSERT_TRUE(frame.has_value());
    EXPECT_EQ(frame->size(), BaseHeader::Size() + payload_size);
    auto parsed = RoutingTableMessage::CreateFromSerialized(*frame);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->GetEntries().size(), entries.size());

    // One entry more
    entries.emplace_back(static_cast<AddressType>(0x0200), 1, 200, 2);
    EXPECT_FALSE(RoutingTableMessage::Create(kDest, kSrc, 0x0001, 7, entries)
                     .has_value());
    // A frame whose entry count is above the limit
    const size_t entry_count_offset = BaseHeader::Size() + 3;
    auto too_many = *frame;
    too_many[entry_count_offset] = RoutingTableMessage::kMaxRoutingEntries + 1;
    too_many.resize(too_many.size() + RoutingTableEntry::Size(), 0);
    EXPECT_FALSE(
        RoutingTableMessage::CreateFromSerialized(too_many).has_value());
    auto base_too_many = BaseMessage::CreateFromSerialized(
        AnnouncingOneByteMore(WithOneByteMore(*frame)));
    ASSERT_TRUE(base_too_many.has_value());
    base_too_many->MutablePayload()[3] =
        RoutingTableMessage::kMaxRoutingEntries + 1;
    EXPECT_FALSE(
        RoutingTableMessage::CreateFromBaseMessage(*base_too_many).has_value());

    // Announced length larger than the bytes present
    EXPECT_FALSE(
        RoutingTableMessage::CreateFromSerialized(WithLastByteMissing(*frame))
            .has_value());
    EXPECT_FALSE(
        RoutingTableMessage::CreateFromSerialized(AnnouncingOneByteMore(*frame))
            .has_value());

    // Announced payload shorter than the entries the header counts
    auto short_announce = *frame;
    short_announce[kPayloadSizeOffset] =
        static_cast<uint8_t>(short_announce[kPayloadSizeOffset] - 1);
    EXPECT_FALSE(
        RoutingTableMessage::CreateFromSerialized(short_announce).has_value());
}

// ---------------------------------------------------------------------------
// Fixed-size messages
// ---------------------------------------------------------------------------

TEST(MessageBoundsTest, SyncBeaconMessage) {
    auto beacon = SyncBeaconMessage::CreateOriginal(
        kBroadcastAddress, kSrc, 0xABCD, 20, 1000, kSrc, 50, 3, 2);
    ASSERT_TRUE(beacon.has_value());
    const size_t frame_size =
        BaseHeader::Size() + SyncBeaconHeader::SyncBeaconFieldsSize();

    BaseMessage base = beacon->ToBaseMessage();
    EXPECT_EQ(base.GetPayload().size(),
              SyncBeaconHeader::SyncBeaconFieldsSize());
    EXPECT_TRUE(SyncBeaconMessage::CreateFromBaseMessage(base).has_value());

    auto frame = beacon->Serialize();
    ASSERT_TRUE(frame.has_value());
    EXPECT_EQ(frame->size(), frame_size);
    auto parsed = SyncBeaconMessage::CreateFromSerialized(*frame);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->GetTotalSlots(), 20);

    // A byte after the announced payload is not part of the beacon
    EXPECT_TRUE(SyncBeaconMessage::CreateFromSerialized(WithOneByteMore(*frame))
                    .has_value());
    // Longer than any frame
    std::vector<uint8_t> oversize = *frame;
    oversize.resize(BaseMessage::kMaxSerializedSize + 1, 0);
    EXPECT_FALSE(SyncBeaconMessage::CreateFromSerialized(oversize).has_value());

    // Announced length larger than the bytes present
    EXPECT_FALSE(
        SyncBeaconMessage::CreateFromSerialized(WithLastByteMissing(*frame))
            .has_value());
    EXPECT_FALSE(
        SyncBeaconMessage::CreateFromSerialized(AnnouncingOneByteMore(*frame))
            .has_value());

    // Announced payload shorter than the beacon fields
    auto short_announce = *frame;
    short_announce[kPayloadSizeOffset] =
        static_cast<uint8_t>(SyncBeaconHeader::SyncBeaconFieldsSize() - 1);
    EXPECT_FALSE(
        SyncBeaconMessage::CreateFromSerialized(short_announce).has_value());
}

TEST(MessageBoundsTest, NMClaimMessage) {
    auto claim = NMClaimMessage::Create(kSrc, 5, 3, 0xABCD);
    ASSERT_TRUE(claim.has_value());

    BaseMessage base = claim->ToBaseMessage();
    EXPECT_EQ(base.GetPayload().size(), NMClaimHeader::NMClaimFieldsSize());
    EXPECT_TRUE(NMClaimMessage::CreateFromBaseMessage(base).has_value());

    auto frame = claim->Serialize();
    ASSERT_TRUE(frame.has_value());
    EXPECT_EQ(frame->size(),
              BaseHeader::Size() + NMClaimHeader::NMClaimFieldsSize());
    auto parsed = NMClaimMessage::CreateFromSerialized(*frame);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->GetNetworkId(), 0xABCD);

    // A byte after the announced payload is not part of the claim, and the
    // parsed claim announces its own fixed size
    auto longer = AnnouncingOneByteMore(WithOneByteMore(*frame));
    auto parsed_longer = NMClaimMessage::CreateFromSerialized(longer);
    ASSERT_TRUE(parsed_longer.has_value());
    EXPECT_EQ(parsed_longer->Serialize(), frame);

    std::vector<uint8_t> oversize = *frame;
    oversize.resize(BaseMessage::kMaxSerializedSize + 1, 0);
    EXPECT_FALSE(NMClaimMessage::CreateFromSerialized(oversize).has_value());

    // Announced length larger than the bytes present
    EXPECT_FALSE(
        NMClaimMessage::CreateFromSerialized(WithLastByteMissing(*frame))
            .has_value());
    EXPECT_FALSE(
        NMClaimMessage::CreateFromSerialized(AnnouncingOneByteMore(*frame))
            .has_value());

    // Another message type with the same length
    auto other_type = *frame;
    other_type[BaseHeader::Size() - 2] =
        static_cast<uint8_t>(MessageType::SLOT_REQUEST);
    EXPECT_FALSE(NMClaimMessage::CreateFromSerialized(other_type).has_value());
}

TEST(MessageBoundsTest, SlotRequestMessage) {
    auto request = SlotRequestMessage::Create(kDest, kSrc, 3);
    ASSERT_TRUE(request.has_value());

    BaseMessage base = request->ToBaseMessage();
    EXPECT_EQ(base.GetPayload().size(), 1u);
    EXPECT_TRUE(SlotRequestMessage::CreateFromBaseMessage(base).has_value());

    // The serialized form is the payload alone and carries no length field
    auto bytes = request->Serialize();
    ASSERT_TRUE(bytes.has_value());
    EXPECT_EQ(bytes->size(), request->GetTotalSize());
    EXPECT_TRUE(SlotRequestMessage::CreateFromSerialized(*bytes).has_value());
    EXPECT_FALSE(SlotRequestMessage::CreateFromSerialized({}).has_value());

    auto empty = BaseMessage::Create(kDest, kSrc, MessageType::SLOT_REQUEST,
                                     std::span<const uint8_t>());
    ASSERT_TRUE(empty.has_value());
    EXPECT_FALSE(SlotRequestMessage::CreateFromBaseMessage(*empty).has_value());
}

TEST(MessageBoundsTest, SlotAllocationMessage) {
    auto allocation = SlotAllocationMessage::Create(kDest, kSrc, 0xABCD, 2, 5);
    ASSERT_TRUE(allocation.has_value());

    BaseMessage base = allocation->ToBaseMessage();
    EXPECT_EQ(base.GetPayload().size(), allocation->GetTotalSize());

    // The serialized form is the payload alone and carries no length field
    auto bytes = allocation->Serialize();
    ASSERT_TRUE(bytes.has_value());
    EXPECT_EQ(bytes->size(), allocation->GetTotalSize());
    EXPECT_TRUE(
        SlotAllocationMessage::CreateFromSerialized(*bytes).has_value());
    EXPECT_FALSE(
        SlotAllocationMessage::CreateFromSerialized(WithLastByteMissing(*bytes))
            .has_value());
}

}  // namespace test
}  // namespace loramesher
