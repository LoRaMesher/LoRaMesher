/**
 * @file frame_builder_test.cpp
 * @brief The heap-free builders and readers of data, broadcast and group
 *        frames give the same bytes and fields as the message classes
 */

#include <gtest/gtest.h>

#include <array>
#include <vector>

#include "types/messages/base_message.hpp"
#include "types/messages/loramesher/broadcast_message.hpp"
#include "types/messages/loramesher/data_message.hpp"
#include "types/messages/loramesher/group_message.hpp"

namespace loramesher {
namespace test {
namespace {

constexpr AddressType kDest = 0x1234;
constexpr AddressType kSrc = 0x5678;
constexpr AddressType kNextHop = 0x9ABC;
constexpr AddressType kOtherHop = 0x0042;
constexpr AddressType kGroup = 0xFF01;

std::vector<uint8_t> Payload(size_t size) {
    std::vector<uint8_t> payload(size);
    for (size_t i = 0; i < size; i++) {
        payload[i] = static_cast<uint8_t>(i * 7 + 3);
    }
    return payload;
}

std::vector<uint8_t> Bytes(const BaseMessage& message) {
    auto bytes = message.Serialize();
    EXPECT_TRUE(bytes.has_value());
    return bytes.value_or(std::vector<uint8_t>{});
}

const size_t kDataSizes[] = {
    0, 1, 20, 100, BaseMessage::kMaxPayloadSize - DataHeader::DataFieldsSize()};

TEST(FrameBuilderTest, SerializeIntoWritesTheBytesOfSerialize) {
    for (size_t size :
         {size_t{0}, size_t{1}, size_t{64}, BaseMessage::kMaxPayloadSize}) {
        BaseMessage message(kDest, kSrc, MessageType::DATA, Payload(size));
        const std::vector<uint8_t> expected = Bytes(message);

        std::array<uint8_t, BaseHeader::Size() + BaseMessage::kMaxPayloadSize>
            buffer{};
        const size_t written = message.SerializeInto(buffer);
        ASSERT_EQ(written, expected.size());
        EXPECT_EQ(
            std::vector<uint8_t>(buffer.begin(), buffer.begin() + written),
            expected);
    }
}

TEST(FrameBuilderTest, SerializeIntoRefusesABufferThatIsTooSmall) {
    BaseMessage message(kDest, kSrc, MessageType::DATA, Payload(10));
    std::array<uint8_t, 8> small{};
    EXPECT_EQ(message.SerializeInto(small), 0u);
    std::vector<uint8_t> exact(message.GetTotalSize());
    EXPECT_EQ(message.SerializeInto(exact), message.GetTotalSize());
}

TEST(FrameBuilderTest, DataBuildMatchesCreate) {
    for (MessageType type :
         {MessageType::DATA, MessageType::DATA_RELIABLE, MessageType::ACK}) {
        for (size_t size : kDataSizes) {
            const std::vector<uint8_t> payload = Payload(size);
            auto classic = DataMessage::Create(kDest, kSrc, kNextHop, payload,
                                               9, 200, type);
            auto built = DataMessage::Build(kDest, kSrc, kNextHop, payload, 9,
                                            200, type);
            ASSERT_TRUE(classic.has_value());
            ASSERT_TRUE(built.has_value());
            EXPECT_EQ(Bytes(*built), Bytes(classic->ToBaseMessage()))
                << "type " << static_cast<int>(type) << " size " << size;
        }
    }
}

TEST(FrameBuilderTest, DataBuildRefusesWhatCreateRefuses) {
    const std::vector<uint8_t> too_large = Payload(
        BaseMessage::kMaxPayloadSize - DataHeader::DataFieldsSize() + 1);
    EXPECT_FALSE(DataMessage::Create(kDest, kSrc, kNextHop, too_large));
    EXPECT_FALSE(DataMessage::Build(kDest, kSrc, kNextHop, too_large));
    EXPECT_FALSE(DataMessage::Build(kDest, kSrc, kNextHop, Payload(4), 3, 1,
                                    MessageType::ROUTE_TABLE));
}

TEST(FrameBuilderTest, DataParseReadsTheFieldsOfCreateFromBaseMessage) {
    for (size_t size : kDataSizes) {
        auto frame = DataMessage::Build(kDest, kSrc, kNextHop, Payload(size), 6,
                                        77, MessageType::DATA_RELIABLE);
        ASSERT_TRUE(frame.has_value());
        auto classic = DataMessage::CreateFromBaseMessage(*frame);
        auto view = DataMessage::Parse(*frame);
        ASSERT_TRUE(classic.has_value());
        ASSERT_TRUE(view.has_value());
        EXPECT_EQ(view->destination, classic->GetDestination());
        EXPECT_EQ(view->source, classic->GetSource());
        EXPECT_EQ(view->next_hop, classic->GetNextHop());
        EXPECT_EQ(view->ttl, classic->GetTTL());
        EXPECT_EQ(view->seq_num, classic->GetSeqNum());
        EXPECT_EQ(view->type, MessageType::DATA_RELIABLE);
        EXPECT_EQ(
            std::vector<uint8_t>(view->payload.begin(), view->payload.end()),
            Payload(size));
        // The payload is read in place
        if (size > 0) {
            EXPECT_EQ(view->payload.data(), frame->GetPayload().data() +
                                                DataHeader::DataFieldsSize());
        }
    }
}

TEST(FrameBuilderTest, DataParseRefusesOtherFrames) {
    BaseMessage routing(kDest, kSrc, MessageType::ROUTE_TABLE, Payload(8));
    EXPECT_FALSE(DataMessage::Parse(routing));
    BaseMessage short_data(kDest, kSrc, MessageType::DATA, Payload(2));
    EXPECT_FALSE(DataMessage::Parse(short_data));
    EXPECT_FALSE(DataMessage::CreateFromBaseMessage(short_data));
}

TEST(FrameBuilderTest, DataBuildForwardedMatchesCreateForwarded) {
    for (size_t size : kDataSizes) {
        auto frame = DataMessage::Build(kDest, kSrc, kNextHop, Payload(size), 5,
                                        31, MessageType::DATA);
        ASSERT_TRUE(frame.has_value());
        auto original = DataMessage::CreateFromBaseMessage(*frame);
        ASSERT_TRUE(original.has_value());
        auto classic = DataMessage::CreateForwarded(*original, kOtherHop);
        auto built = DataMessage::BuildForwarded(*frame, kOtherHop);
        ASSERT_TRUE(classic.has_value());
        ASSERT_TRUE(built.has_value());
        EXPECT_EQ(Bytes(*built), Bytes(classic->ToBaseMessage()));

        auto view = DataMessage::Parse(*built);
        ASSERT_TRUE(view.has_value());
        EXPECT_EQ(view->next_hop, kOtherHop);
        EXPECT_EQ(view->ttl, 4);
    }
}

TEST(FrameBuilderTest, AFrameAtItsLastHopIsNotForwarded) {
    for (uint8_t ttl : {uint8_t{0}, uint8_t{1}}) {
        auto data = DataMessage::Build(kDest, kSrc, kNextHop, Payload(4), ttl);
        ASSERT_TRUE(data.has_value());
        EXPECT_FALSE(DataMessage::BuildForwarded(*data, kOtherHop));
        EXPECT_FALSE(DataMessage::CreateForwarded(
            *DataMessage::CreateFromBaseMessage(*data), kOtherHop));

        auto broadcast = BroadcastMessage::Build(kSrc, ttl, 1, Payload(4));
        ASSERT_TRUE(broadcast.has_value());
        EXPECT_FALSE(BroadcastMessage::BuildForwarded(*broadcast));

        auto group = GroupMessage::Build(kGroup, kSrc, ttl, 0, 1, Payload(4));
        ASSERT_TRUE(group.has_value());
        EXPECT_FALSE(GroupMessage::BuildForwarded(*group));
    }
}

TEST(FrameBuilderTest, BroadcastBuildersMatchTheMessageClass) {
    const size_t sizes[] = {
        0, 1, 20,
        BaseMessage::kMaxPayloadSize - BroadcastMessage::kBroadcastFieldsSize};
    for (size_t size : sizes) {
        const std::vector<uint8_t> payload = Payload(size);
        auto classic = BroadcastMessage::Create(kSrc, 5, 42, payload);
        auto built = BroadcastMessage::Build(kSrc, 5, 42, payload);
        ASSERT_TRUE(classic.has_value());
        ASSERT_TRUE(built.has_value());
        EXPECT_EQ(Bytes(*built), Bytes(classic->ToBaseMessage()));

        auto view = BroadcastMessage::Parse(*built);
        ASSERT_TRUE(view.has_value());
        EXPECT_EQ(view->source, kSrc);
        EXPECT_EQ(view->ttl, 5);
        EXPECT_EQ(view->seq_num, 42);
        EXPECT_EQ(
            std::vector<uint8_t>(view->payload.begin(), view->payload.end()),
            payload);

        auto classic_forwarded = BroadcastMessage::CreateForwarded(*classic);
        auto built_forwarded = BroadcastMessage::BuildForwarded(*built);
        ASSERT_TRUE(classic_forwarded.has_value());
        ASSERT_TRUE(built_forwarded.has_value());
        EXPECT_EQ(Bytes(*built_forwarded),
                  Bytes(classic_forwarded->ToBaseMessage()));
    }
    EXPECT_FALSE(BroadcastMessage::Build(
        kSrc, 5, 42,
        Payload(BaseMessage::kMaxPayloadSize -
                BroadcastMessage::kBroadcastFieldsSize + 1)));
    BaseMessage data(kDest, kSrc, MessageType::DATA, Payload(8));
    EXPECT_FALSE(BroadcastMessage::Parse(data));
}

TEST(FrameBuilderTest, GroupBuildersMatchTheMessageClass) {
    const size_t sizes[] = {
        0, 1, 20,
        BaseMessage::kMaxPayloadSize - GroupMessage::kGroupFieldsSize};
    for (uint8_t flags : {uint8_t{0}, GroupMessage::kFlagRequestAcks}) {
        for (size_t size : sizes) {
            const std::vector<uint8_t> payload = Payload(size);
            auto classic =
                GroupMessage::Create(kGroup, kSrc, 4, flags, 17, payload);
            auto built =
                GroupMessage::Build(kGroup, kSrc, 4, flags, 17, payload);
            ASSERT_TRUE(classic.has_value());
            ASSERT_TRUE(built.has_value());
            EXPECT_EQ(Bytes(*built), Bytes(classic->ToBaseMessage()));

            auto view = GroupMessage::Parse(*built);
            ASSERT_TRUE(view.has_value());
            EXPECT_EQ(view->group, kGroup);
            EXPECT_EQ(view->source, kSrc);
            EXPECT_EQ(view->ttl, 4);
            EXPECT_EQ(view->flags, flags);
            EXPECT_EQ(view->seq_num, 17);
            EXPECT_EQ(view->RequestAcks(), classic->RequestAcks());
            EXPECT_EQ(std::vector<uint8_t>(view->payload.begin(),
                                           view->payload.end()),
                      payload);

            auto classic_forwarded = GroupMessage::CreateForwarded(*classic);
            auto built_forwarded = GroupMessage::BuildForwarded(*built);
            ASSERT_TRUE(classic_forwarded.has_value());
            ASSERT_TRUE(built_forwarded.has_value());
            EXPECT_EQ(Bytes(*built_forwarded),
                      Bytes(classic_forwarded->ToBaseMessage()));
        }
    }
    EXPECT_FALSE(GroupMessage::Build(kDest, kSrc, 4, 0, 17, Payload(4)));
    EXPECT_FALSE(
        GroupMessage::Build(kGroup, kSrc, 4, 0, 17,
                            Payload(BaseMessage::kMaxPayloadSize -
                                    GroupMessage::kGroupFieldsSize + 1)));
}

}  // namespace
}  // namespace test
}  // namespace loramesher
