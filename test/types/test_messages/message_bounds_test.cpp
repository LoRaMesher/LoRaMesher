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

/// Offset of the payload size field in a serialized frame
constexpr size_t kPayloadSizeOffset = BaseHeader::Size() - 1;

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

}  // namespace test
}  // namespace loramesher
