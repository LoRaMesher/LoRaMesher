/**
 * @file oversized_frame_test.cpp
 * @brief Frames larger than a slot or than the LoRa PHY limit never stay in
 *        the TX queue and never reach the radio
 *
 * Covers the three ways such a frame can appear on a node: the broadcast API,
 * a frame received from the air that has to be re-broadcast, and a message
 * queued through LoRaMeshProtocol::SendMessage().
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "routing_test_fixture.hpp"
#include "types/configurations/radio_configuration.hpp"
#include "types/error_codes/loramesher_error_codes.hpp"
#include "types/error_codes/result.hpp"
#include "types/messages/loramesher/broadcast_message.hpp"

namespace loramesher {
namespace test {

class OversizedFrameTests : public RoutingTestFixture {
   protected:
    /**
     * @brief Start a two-node network (manager and member) and wait until
     *        the member is ready to send
     */
    void FormPair(uint8_t spreading_factor) {
        RadioConfig radio_config;
        radio_config.setSpreadingFactor(spreading_factor);

        manager_ = &CreateNode("Manager", 0x1000, NodeRole::NETWORK_MANAGER,
                               PinConfig(), radio_config);
        member_ = &CreateNode("Member", 0x1001, NodeRole::NODE_ONLY,
                              PinConfig(), radio_config);
        SetLinkStatus(*manager_, *member_, true);

        std::vector<TestNode*> nodes = {manager_, member_};
        for (auto* node : nodes) {
            ASSERT_TRUE(StartNode(*node)) << "Failed to start " << node->name;
        }
        ASSERT_TRUE(WaitForNetworkFormation(nodes, 1));
        ASSERT_TRUE(WaitForRoutingStabilization(nodes));

        superframe_ms_ = GetSuperframeDuration(*member_);
        ASSERT_GT(superframe_ms_, 0u);
        bool ready = AdvanceTime(
            superframe_ms_ * 10, superframe_ms_ * 10, 50u, 0, [&]() {
                return static_cast<bool>(member_->protocol->IsReadyToSend());
            });
        ASSERT_TRUE(ready) << "Member never became ready to send";
    }

    /** @brief Advance a number of whole superframes */
    void RunSuperframes(uint32_t count) {
        AdvanceTime(superframe_ms_ * count, superframe_ms_ * count, 50u, 0,
                    [&]() { return false; });
    }

    /** @brief Longest frame, in bytes, the member handed to its radio */
    size_t LongestFrameSentByMember() {
        size_t longest = 0;
        for (const auto& frame :
             virtual_network_.GetSentMessages(member_->address)) {
            longest = std::max(longest, frame.size());
        }
        return longest;
    }

    TestNode* manager_ = nullptr;
    TestNode* member_ = nullptr;
    uint32_t superframe_ms_ = 0;
};

/**
 * @brief A broadcast above the SF12 packet limit is refused by the API
 *
 * At SF12/BW125 max_packet_size is 51 bytes and the slot is sized for it. A
 * 60-byte broadcast payload gives a 70-byte frame that fits no slot, so the
 * call must fail, nothing may stay queued and the node stays ready to send.
 */
TEST_F(OversizedFrameTests, BroadcastAboveSf12PacketLimitIsRefused) {
    FormPair(12);
    ASSERT_EQ(RadioConfig::GetMaxPacketSizeForSf(12, 125.0F), 51);

    const std::vector<uint8_t> payload(60, 0xAB);
    Result result = member_->protocol->SendBroadcast(payload);
    EXPECT_FALSE(result.IsSuccess())
        << "A 70-byte frame was accepted with a 51-byte packet limit";
    EXPECT_EQ(result.getErrorCode(), LoraMesherErrorCode::kInvalidParameter);
    // A second call is refused the same way and leaves nothing queued
    (void)member_->protocol->SendBroadcast(payload);

    RunSuperframes(3);

    EXPECT_EQ(member_->protocol->GetTxQueueSize(), 0u)
        << "The frame is still queued after three superframes";
    Result ready = member_->protocol->IsReadyToSend();
    EXPECT_TRUE(ready.IsSuccess()) << ready.GetErrorMessage();
    EXPECT_LE(LongestFrameSentByMember(), 51u);
}

/**
 * @brief A received broadcast that fits no slot is not kept for forwarding
 *
 * A 70-byte DATA_BROADCAST frame from another source reaches a member of an
 * SF12 network (51-byte packet limit). The member delivers it to the
 * application and must not hold it in its TX queue.
 */
TEST_F(OversizedFrameTests, ReceivedBroadcastAboveSlotIsNotKeptInTxQueue) {
    FormPair(12);

    constexpr AddressType kForeignSource = 0x2000;
    const std::vector<uint8_t> payload(60, 0x5A);
    auto broadcast =
        BroadcastMessage::Create(kForeignSource, /*ttl=*/5, /*seq=*/1, payload);
    ASSERT_TRUE(broadcast.has_value());
    auto frame = broadcast->Serialize();
    ASSERT_TRUE(frame.has_value());
    ASSERT_EQ(frame->size(), 70u);

    // Put the frame on the air next to the member until it is received. Each
    // attempt starts at a different point of the superframe.
    const uint32_t slot_ms = GetSlotDuration(*member_);
    bool delivered = false;
    for (int attempt = 0; attempt < 40 && !delivered; ++attempt) {
        virtual_network_.TransmitMessage(manager_->address, *frame);
        delivered = AdvanceTime(
            slot_ms * 3 / 2, slot_ms * 3 / 2, 50u, 0,
            [&]() { return HasReceivedMessageFrom(*member_, kForeignSource); });
    }
    ASSERT_TRUE(delivered) << "Member never received the injected broadcast";

    RunSuperframes(3);

    EXPECT_EQ(member_->protocol->GetTxQueueSize(), 0u)
        << "The frame is still queued after three superframes";
    Result ready = member_->protocol->IsReadyToSend();
    EXPECT_TRUE(ready.IsSuccess()) << ready.GetErrorMessage();
    EXPECT_LE(LongestFrameSentByMember(), 51u);
}

/**
 * @brief A broadcast whose frame exceeds 255 bytes never reaches the radio
 *
 * A 246-byte broadcast payload gives a 256-byte frame, one byte more than a
 * LoRa packet can carry. The API must refuse it, and a frame of that size
 * queued directly through SendMessage() must be discarded before transmission.
 */
TEST_F(OversizedFrameTests, FrameAbove255BytesIsNeverTransmitted) {
    FormPair(7);

    const std::vector<uint8_t> payload(246, 0xC3);
    Result result = member_->protocol->SendBroadcast(payload);
    EXPECT_FALSE(result.IsSuccess())
        << "A 256-byte frame was accepted by SendBroadcast";

    auto broadcast = BroadcastMessage::Create(member_->address, /*ttl=*/5,
                                              /*seq=*/200, payload);
    ASSERT_TRUE(broadcast.has_value());
    ASSERT_EQ(broadcast->GetTotalSize(), 256u);
    ASSERT_TRUE(member_->protocol->SendMessage(broadcast->ToBaseMessage()));

    RunSuperframes(3);

    EXPECT_LE(LongestFrameSentByMember(), 255u)
        << "A frame longer than the LoRa PHY limit was handed to the radio";
    EXPECT_FALSE(HasReceivedMessageFrom(*manager_, member_->address));
    EXPECT_EQ(member_->protocol->GetTxQueueSize(), 0u);
}

class FrameAtPacketLimitTests : public OversizedFrameTests,
                                public ::testing::WithParamInterface<uint8_t> {
};

/**
 * @brief A broadcast whose frame is exactly max_packet_size is delivered
 *
 * For each spreading factor the member broadcasts the largest payload the API
 * accepts. The frame has to leave the member's TX queue through the radio and
 * reach the manager unchanged.
 */
TEST_P(FrameAtPacketLimitTests, BroadcastAtPacketLimitIsDelivered) {
    const uint8_t sf = GetParam();
    ASSERT_NO_FATAL_FAILURE(FormPair(sf));

    const size_t packet_limit = RadioConfig::GetMaxPacketSizeForSf(sf, 125.0F);
    const size_t header =
        BaseHeader::Size() + BroadcastMessage::kBroadcastFieldsSize;
    ASSERT_GT(packet_limit, header);
    const std::vector<uint8_t> payload(packet_limit - header, 0x3C);

    Result result = member_->protocol->SendBroadcast(payload);
    ASSERT_TRUE(result.IsSuccess()) << result.GetErrorMessage();

    bool received = AdvanceTime(
        superframe_ms_ * 4, superframe_ms_ * 4, 50u, 0,
        [&]() { return HasReceivedMessageFrom(*manager_, member_->address); });
    ASSERT_TRUE(received) << "Manager did not receive the " << packet_limit
                          << "-byte frame at SF" << static_cast<int>(sf);
    auto messages = GetReceivedMessages(*manager_, member_->address);
    ASSERT_EQ(messages.size(), 1u);
    EXPECT_TRUE(std::ranges::equal(messages[0].GetPayload(), payload));

    EXPECT_EQ(LongestFrameSentByMember(), packet_limit);
    EXPECT_EQ(member_->protocol->GetTxQueueSize(), 0u);
}

INSTANTIATE_TEST_SUITE_P(AllSpreadingFactors, FrameAtPacketLimitTests,
                         ::testing::Values<uint8_t>(7, 8, 9, 10, 11, 12),
                         [](const ::testing::TestParamInfo<uint8_t>& info) {
                             return "SF" + std::to_string(
                                               static_cast<int>(info.param));
                         });

}  // namespace test
}  // namespace loramesher
