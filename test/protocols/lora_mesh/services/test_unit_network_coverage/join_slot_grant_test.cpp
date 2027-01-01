/**
 * @file join_slot_grant_test.cpp
 * @brief Data slot accounting of a join that is granted fewer slots than it
 * asked for: the manager keeps the granted count for the member
 *
 * These tests drive one NetworkService as network manager and hand it the
 * frames it would receive: JOIN_REQUEST and routing table messages. The
 * superframe boundary is HandleSuperframeStart().
 */

#include <gtest/gtest.h>

#include <memory>
#include <optional>
#include <vector>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/messages/loramesher/join_request_message.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/routing_table_message.hpp"

#ifdef ARDUINO

TEST(JoinSlotGrantTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

#include "os/rtos_mock.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

using ProtocolState = INetworkService::ProtocolState;
using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
using ResponseStatus = JoinResponseHeader::ResponseStatus;

class JoinSlotGrantTest : public ::testing::Test {
   protected:
    static constexpr AddressType kManager = 0x1000;
    static constexpr uint8_t kMaxNetworkNodes = 10;
    static constexpr uint8_t kDataSlots = 2;
    /// Superframes without a routing message after which a silent direct
    /// neighbour must have been marked inactive
    static constexpr int kSilentSuperframes = 20;
    /// The manager keeps the entry of a silent member for a day
    static constexpr uint32_t kNodeTimeoutMs = 24u * 60u * 60u * 1000u;

    struct Answer {
        ResponseStatus status;
        uint8_t allocated_slots;
    };

    void SetUp() override {
        mock_ = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        ASSERT_NE(mock_, nullptr);
        mock_->SeedRandom(42);
        mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);
    }

    void TearDown() override {
        service_.reset();
        mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
    }

    /// Network manager whose superframe holds @p max_data_slots data slots;
    /// the manager owns kDataSlots of them
    NetworkService& MakeManager(uint8_t max_data_slots) {
        queue_ = std::make_shared<MessageQueueService>(10);
        superframe_ = std::make_shared<SuperframeService>();
        service_ = std::make_unique<NetworkService>(kManager, queue_,
                                                    superframe_, nullptr);
        INetworkService::NetworkConfig cfg;
        cfg.node_address = kManager;
        cfg.max_hops = 5;
        cfg.max_packet_size = 255;
        cfg.slots.default_data_slots = kDataSlots;
        cfg.slots.max_network_nodes = kMaxNetworkNodes;
        cfg.slots.max_data_slots = max_data_slots;
        cfg.route_timeout_ms = kNodeTimeoutMs;
        cfg.node_timeout_ms = kNodeTimeoutMs;
        EXPECT_TRUE(service_->Configure(cfg));
        EXPECT_TRUE(superframe_->StartSuperframe());
        EXPECT_TRUE(service_->CreateNetwork());
        EXPECT_EQ(service_->GetState(), ProtocolState::NETWORK_MANAGER);
        return *service_;
    }

    /// A direct JOIN_REQUEST from @p source for @p requested_slots data
    /// slots, and the manager's answer to it
    Answer RequestJoin(AddressType source, uint8_t requested_slots) {
        auto request =
            JoinRequestMessage::Create(kManager, source, requested_slots);
        EXPECT_TRUE(request.has_value());
        EXPECT_TRUE(
            service_->ProcessReceivedMessage(request->ToBaseMessage(), 0));
        auto queued = queue_->ExtractMessageOfType(SlotType::DISCOVERY_TX);
        EXPECT_NE(queued, nullptr);
        if (!queued) {
            return {ResponseStatus::REJECTED, 0};
        }
        auto response = JoinResponseMessage::CreateFromBaseMessage(*queued);
        EXPECT_TRUE(response.has_value());
        if (!response) {
            return {ResponseStatus::REJECTED, 0};
        }
        return {response->GetStatus(), response->GetAllocatedSlots()};
    }

    /// The routing table broadcast of member @p source, which reports the
    /// data slots it holds
    void ReceiveRoutingMessage(AddressType source, uint8_t held_slots) {
        std::vector<RoutingTableEntry> entries;
        RoutingTableEntry manager_entry(kManager, 1, 255, kDataSlots, 0, 0);
        manager_entry.reception_quality = 255;
        manager_entry.next_hop = kManager;
        entries.push_back(manager_entry);
        auto message = RoutingTableMessage::Create(0xFFFF, source, kManager, 1,
                                                   entries, 0, held_slots);
        ASSERT_TRUE(message.has_value());
        ASSERT_TRUE(service_->ProcessReceivedMessage(message->ToBaseMessage(),
                                                     mock_->getTickCount()));
    }

    /// One superframe passes on the manager
    void NextSuperframe() {
        mock_->advanceTime(superframe_->GetSuperframeDuration());
        ASSERT_TRUE(service_->HandleSuperframeStart());
    }

    std::optional<uint8_t> StoredSlots(AddressType node) {
        auto route = service_->GetRoutingTable()->FindNode(node);
        if (!route) {
            return std::nullopt;
        }
        return route->GetAllocatedDataSlots();
    }

    bool IsActive(AddressType node) {
        auto route = service_->GetRoutingTable()->FindNode(node);
        return route && route->is_active;
    }

    os::RTOSMock* mock_ = nullptr;
    std::shared_ptr<MessageQueueService> queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
};

TEST_F(JoinSlotGrantTest, NewMemberKeepsTheGrantedCountAfterTheBoundary) {
    // Five data slots, two of them the manager's: three are free
    MakeManager(5);

    const Answer answer = RequestJoin(0x2001, 200);
    ASSERT_EQ(answer.status, ResponseStatus::ACCEPTED);
    ASSERT_EQ(answer.allocated_slots, 3);
    EXPECT_EQ(StoredSlots(0x2001), 3);

    NextSuperframe();

    EXPECT_EQ(StoredSlots(0x2001), 3);
}

TEST_F(JoinSlotGrantTest, ReleasedSlotsServeAJoinAfterAPartialGrant) {
    // Seven data slots: the manager and a first member hold two each
    MakeManager(7);
    ASSERT_EQ(RequestJoin(0x2001, kDataSlots).status, ResponseStatus::ACCEPTED);
    NextSuperframe();

    const Answer partial = RequestJoin(0x2002, 200);
    ASSERT_EQ(partial.status, ResponseStatus::ACCEPTED);
    ASSERT_EQ(partial.allocated_slots, 3);
    NextSuperframe();

    // Every slot is in use until the first member leaves
    EXPECT_EQ(RequestJoin(0x2003, kDataSlots).status, ResponseStatus::REJECTED);
    ASSERT_TRUE(service_->GetRoutingTable()->RemoveNode(0x2001));

    const Answer next = RequestJoin(0x2003, kDataSlots);
    EXPECT_EQ(next.status, ResponseStatus::ACCEPTED);
    EXPECT_EQ(next.allocated_slots, kDataSlots);
}

TEST_F(JoinSlotGrantTest, ReturningMemberKeepsTheGrantedCountAfterTheBoundary) {
    // Five data slots: the manager and member 0x2001 hold two each
    MakeManager(5);
    ASSERT_EQ(RequestJoin(0x2001, kDataSlots).allocated_slots, kDataSlots);
    NextSuperframe();
    ReceiveRoutingMessage(0x2001, kDataSlots);

    // The member falls silent until the manager marks its route inactive
    for (int i = 0; i < kSilentSuperframes && IsActive(0x2001); i++) {
        NextSuperframe();
    }
    ASSERT_TRUE(StoredSlots(0x2001).has_value());
    ASSERT_FALSE(IsActive(0x2001));

    // Another node takes two of the three free slots meanwhile
    ASSERT_EQ(RequestJoin(0x2002, kDataSlots).allocated_slots, kDataSlots);
    NextSuperframe();

    // The member comes back and asks for two slots where one is left
    const Answer rejoin = RequestJoin(0x2001, kDataSlots);
    ASSERT_EQ(rejoin.status, ResponseStatus::ACCEPTED);
    ASSERT_EQ(rejoin.allocated_slots, 1);
    NextSuperframe();

    EXPECT_EQ(StoredSlots(0x2001), rejoin.allocated_slots)
        << "The manager answered " << static_cast<int>(rejoin.allocated_slots)
        << " data slot(s) and stored another count";

    // The other node leaves: its two slots serve the next join
    ASSERT_TRUE(service_->GetRoutingTable()->RemoveNode(0x2002));
    const Answer next = RequestJoin(0x2003, kDataSlots);
    EXPECT_EQ(next.status, ResponseStatus::ACCEPTED);
    EXPECT_EQ(next.allocated_slots, kDataSlots);
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
