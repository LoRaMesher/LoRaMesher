/**
 * @file reliable_group_stream_test.cpp
 * @brief Acknowledged group messages exchanged between a sending and a
 *        receiving ReliableMessaging, with a scripted clock and radio.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <vector>

#include "protocols/lora_mesh/services/reliable_messaging.hpp"
#include "types/messages/message_type.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

namespace {

constexpr AddressType kSender = 0x0001;
constexpr AddressType kMember = 0x0002;
constexpr AddressType kMemberGroup = 0x8001;
constexpr AddressType kOtherGroup = 0x8002;
constexpr uint32_t kSuperframeMs = 1000;
constexpr uint8_t kFirstSeq = 7;

}  // namespace

class ReliableGroupStreamTest : public ::testing::Test {
   protected:
    /// One node: its messaging component, the frames it queued and the
    /// group payloads its application received.
    struct Node {
        AddressType address = 0;
        MessageCache cache;
        std::unique_ptr<ReliableMessaging> messaging;
        std::vector<BaseMessage> queued;
        std::vector<uint8_t> delivered_seqs;
        std::vector<reliability::DeliveryResult> outcomes;
    };

    void SetUp() override {
        Start(sender_, kSender);
        Start(member_, kMember);
        ASSERT_TRUE(member_.messaging->JoinGroup(kMemberGroup));
    }

    void Start(Node& node, AddressType address) {
        node.address = address;
        ReliableMessaging::Host host;
        host.node_address = address;
        host.now_ms = [this]() {
            return now_ms_;
        };
        host.enqueue =
            [&node](types::protocols::lora_mesh::SlotAllocation::SlotType,
                    std::unique_ptr<BaseMessage> message) {
                node.queued.push_back(*message);
                return Result::Success();
            };
        host.find_next_hop = [](AddressType dest) {
            return dest;
        };
        host.forward_data_message = [](const DataMessage&) {
            return Result::Success();
        };
        host.deliver_to_app = [&node](AddressType, uint8_t seq, AddressType,
                                      uint8_t, std::span<const uint8_t>) {
            node.delivered_seqs.push_back(seq);
        };
        host.in_operational_state = []() {
            return true;
        };
        host.max_hops = []() -> uint8_t {
            return 4;
        };
        host.max_packet_size = []() -> uint16_t {
            return 255;
        };
        host.superframe_duration = []() -> uint32_t {
            return kSuperframeMs;
        };
        host.network_depth = []() -> uint8_t {
            return 1;
        };
        host.random = []() -> uint32_t {
            return kFirstSeq;
        };
        node.messaging =
            std::make_unique<ReliableMessaging>(node.cache, std::move(host));
        node.messaging->SetDeliveryCallback(
            [&node](const reliability::DeliveryResult& result) {
                node.outcomes.push_back(result);
            });
    }

    /**
     * @brief Send one acknowledged group message and let its window close
     *
     * @param group Destination group
     * @param member_hears Whether the frame reaches the member node
     * @return Message sequence of the send
     */
    uint8_t SendAcknowledged(AddressType group, bool member_hears) {
        const auto id = sender_.messaging->SendGroupReliable(
            group, payload_, /*max_retries=*/0, kSuperframeMs);
        EXPECT_EQ(id.source, kSender);

        if (member_hears) {
            for (const BaseMessage& frame : sender_.queued) {
                EXPECT_TRUE(
                    member_.messaging->ProcessGroupMessage(frame, now_ms_));
            }
            for (const BaseMessage& frame : member_.queued) {
                if (frame.GetType() == MessageType::ACK) {
                    EXPECT_TRUE(sender_.messaging->ProcessAckMessage(frame));
                }
            }
        }
        sender_.queued.clear();
        member_.queued.clear();

        for (int i = 0; i < 2; ++i) {
            now_ms_ += kSuperframeMs;
            sender_.messaging->ProcessReliableTimers();
        }
        EXPECT_EQ(sender_.messaging->GetReliablePendingCount(), 0u);
        return id.seq;
    }

    /**
     * @brief Send best-effort group messages that do not reach the member
     *
     * They share the link-layer sequence counter with acknowledged sends,
     * so the link-layer sequence does not wrap together with the message
     * sequence.
     */
    void SendBestEffort(int count) {
        for (int i = 0; i < count; ++i) {
            ASSERT_TRUE(sender_.messaging->SendGroup(kOtherGroup, payload_));
        }
        sender_.queued.clear();
    }

    /// Number of messages the sender was told the member received.
    size_t DeliveredToMemberReports() const {
        return static_cast<size_t>(std::count_if(
            sender_.outcomes.begin(), sender_.outcomes.end(),
            [](const reliability::DeliveryResult& result) {
                return result.outcome == reliability::Outcome::Delivered &&
                       result.by == kMember;
            }));
    }

    /**
     * @brief Check the sender's reports against what the member received
     *
     * @param sent_to_member Messages sent to the member's group, all heard
     */
    void ExpectReportedAndReceived(size_t sent_to_member) const {
        EXPECT_EQ(DeliveredToMemberReports(), sent_to_member)
            << "messages the sender was told the member received";
        EXPECT_EQ(member_.delivered_seqs.size(), sent_to_member)
            << "The member application received "
            << member_.delivered_seqs.size() << " of " << sent_to_member
            << " messages to group 0x" << std::hex << kMemberGroup << std::dec
            << ". The sender was told the member received "
            << DeliveredToMemberReports() << ".";
    }

    Node sender_;
    Node member_;
    uint32_t now_ms_ = 1000;
    const std::vector<uint8_t> payload_ = {1, 2, 3};
};

/**
 * @brief A member that relays every frame of another group still receives
 *        each message of its own group once the sender's sequence wraps.
 *
 * One sender, one member of group 0x8001. The sender sends 257 acknowledged
 * group messages, one every two superframes: one to 0x8001, 255 to 0x8002,
 * one to 0x8001. The member hears and acknowledges every frame it is asked
 * to.
 */
TEST_F(ReliableGroupStreamTest, MemberRelayingOtherGroupReceivesAfterWrap) {
    EXPECT_EQ(SendAcknowledged(kMemberGroup, /*member_hears=*/true), kFirstSeq);
    for (int i = 0; i < 255; ++i) {
        SendAcknowledged(kOtherGroup, /*member_hears=*/true);
    }
    EXPECT_EQ(SendAcknowledged(kMemberGroup, /*member_hears=*/true), kFirstSeq);

    ExpectReportedAndReceived(2);
}

/**
 * @brief A member that the frames of another group do not reach still
 *        receives each message of its own group once the sender's sequence
 *        wraps.
 *
 * One sender, one member of group 0x8001. The sender sends one acknowledged
 * message to 0x8001, one best-effort group message, 255 acknowledged
 * messages to 0x8002 and one acknowledged message to 0x8001, one every two
 * superframes. The member hears only the two messages to 0x8001.
 */
TEST_F(ReliableGroupStreamTest, MemberOutOfReachOfOtherGroupReceivesAfterWrap) {
    EXPECT_EQ(SendAcknowledged(kMemberGroup, /*member_hears=*/true), kFirstSeq);
    SendBestEffort(1);
    for (int i = 0; i < 255; ++i) {
        SendAcknowledged(kOtherGroup, /*member_hears=*/false);
    }
    EXPECT_EQ(SendAcknowledged(kMemberGroup, /*member_hears=*/true), kFirstSeq);

    ExpectReportedAndReceived(2);
}

/**
 * @brief A sequence that returns inside the member's window after a long
 *        run of messages to another group is a new message.
 *
 * One sender, one member of group 0x8001. The sender sends 32 acknowledged
 * messages to 0x8001, 40 best-effort group messages, 230 acknowledged
 * messages to 0x8002 and one acknowledged message to 0x8001, one every two
 * superframes. The member hears only the 33 messages to 0x8001. The last one
 * carries the sequence of the 7th.
 */
TEST_F(ReliableGroupStreamTest, MemberReceivesMessageReturningInsideWindow) {
    constexpr int kOwnMessages = 32;
    constexpr int kOtherMessages = 230;
    for (int i = 0; i < kOwnMessages; ++i) {
        SendAcknowledged(kMemberGroup, /*member_hears=*/true);
    }
    SendBestEffort(40);
    for (int i = 0; i < kOtherMessages; ++i) {
        SendAcknowledged(kOtherGroup, /*member_hears=*/false);
    }
    EXPECT_EQ(SendAcknowledged(kMemberGroup, /*member_hears=*/true),
              static_cast<uint8_t>(kFirstSeq + 6));

    ExpectReportedAndReceived(kOwnMessages + 1);
}

/**
 * @brief A copy that follows a lost ACK is acknowledged again and delivered
 *        once.
 */
TEST_F(ReliableGroupStreamTest, RetransmissionIsAcknowledgedAndDeliveredOnce) {
    const auto id = sender_.messaging->SendGroupReliable(
        kMemberGroup, payload_, /*max_retries=*/1, /*window_ms=*/0);
    ASSERT_EQ(id.source, kSender);

    // The first attempt reaches the member and its ACK is lost
    ASSERT_EQ(sender_.queued.size(), 1u);
    EXPECT_TRUE(
        member_.messaging->ProcessGroupMessage(sender_.queued[0], now_ms_));
    sender_.queued.clear();
    member_.queued.clear();
    ASSERT_EQ(member_.delivered_seqs.size(), 1u);

    for (int i = 0; i < 4 && sender_.queued.empty(); ++i) {
        now_ms_ += kSuperframeMs;
        sender_.messaging->ProcessReliableTimers();
    }
    ASSERT_EQ(sender_.queued.size(), 1u) << "no retransmission was queued";
    EXPECT_TRUE(
        member_.messaging->ProcessGroupMessage(sender_.queued[0], now_ms_));

    EXPECT_EQ(member_.delivered_seqs.size(), 1u)
        << "the retransmission was delivered again";
    EXPECT_EQ(std::count_if(member_.queued.begin(), member_.queued.end(),
                            [](const BaseMessage& frame) {
                                return frame.GetType() == MessageType::ACK;
                            }),
              1)
        << "the retransmission was not acknowledged";
}

/**
 * @brief A node that has joined no group keeps no state for the group
 *        messages it relays.
 */
TEST_F(ReliableGroupStreamTest, NodeOutsideEveryGroupKeepsNoGroupStream) {
    ASSERT_TRUE(member_.messaging->LeaveGroup(kMemberGroup));

    for (int i = 0; i < 3; ++i) {
        SendAcknowledged(kOtherGroup, /*member_hears=*/true);
    }

    storage::ResumeSnapshot snapshot;
    member_.messaging->CaptureResumeState(snapshot);
    EXPECT_TRUE(snapshot.delivery_streams.empty());
    EXPECT_TRUE(member_.delivered_seqs.empty());
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
