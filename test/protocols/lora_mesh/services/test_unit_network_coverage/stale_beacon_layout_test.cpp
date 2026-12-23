/**
 * @file stale_beacon_layout_test.cpp
 * @brief Slot tables of two members when one of them misses the sync beacon
 *        that announces a new node count
 */

#include <gtest/gtest.h>

#include <memory>
#include <set>
#include <utility>
#include <vector>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"

#ifdef ARDUINO

TEST(StaleBeaconLayoutTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

#include "os/rtos_mock.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

using ProtocolState = INetworkService::ProtocolState;
using types::protocols::lora_mesh::SlotAllocation;

class StaleBeaconLayoutTest : public ::testing::Test {
   protected:
    static constexpr AddressType kManager = 0x1000;
    static constexpr uint16_t kNetworkId = 0xBEEF;
    static constexpr uint8_t kTotalSlots = 20;
    static constexpr uint32_t kSuperframeMs = kTotalSlots * 1000;

    void SetUp() override {
        mock_ = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        ASSERT_NE(mock_, nullptr);
        mock_->SeedRandom(42);
        mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);
    }

    void TearDown() override {
        nodes_.clear();
        mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
    }

    struct Node {
        std::shared_ptr<MessageQueueService> queue;
        std::shared_ptr<SuperframeService> superframe;
        std::unique_ptr<NetworkService> service;
    };

    /// Sync beacon of a one-hop network with @p node_count nodes
    static BaseMessage Beacon(uint8_t node_count) {
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, kManager, kNetworkId, kTotalSlots, 1000, kManager, 0, 1,
            node_count);
        EXPECT_TRUE(beacon.has_value());
        return beacon->ToBaseMessage();
    }

    /// A member that joined with @p control_slot while the network had
    /// @p node_count nodes
    Node& MakeMember(AddressType address, uint8_t control_slot,
                     uint8_t node_count) {
        auto owned = std::make_unique<Node>();
        owned->queue = std::make_shared<MessageQueueService>(10);
        owned->superframe = std::make_shared<SuperframeService>();
        owned->service = std::make_unique<NetworkService>(
            address, owned->queue, owned->superframe, nullptr);
        INetworkService::NetworkConfig cfg;
        cfg.node_address = address;
        cfg.node_role = NodeRole::NODE_ONLY;
        cfg.max_hops = 5;
        cfg.max_packet_size = 255;
        cfg.default_data_slots = 2;
        cfg.max_network_nodes = 20;
        EXPECT_TRUE(owned->service->Configure(cfg));
        nodes_.push_back(std::move(owned));
        Node& node = *nodes_.back();

        NetworkService& member = *node.service;
        EXPECT_TRUE(node.superframe->StartSuperframe());
        EXPECT_TRUE(member.StartDiscovery(5000));
        EXPECT_TRUE(member.ProcessReceivedMessage(Beacon(node_count),
                                                  GetRTOS().getTickCount()));
        EXPECT_EQ(member.GetState(), ProtocolState::JOINING);
        auto response = JoinResponseMessage::Create(
            address, kManager, kNetworkId, 2,
            JoinResponseHeader::ResponseStatus::ACCEPTED, {}, address, 0,
            control_slot);
        EXPECT_TRUE(response.has_value());
        EXPECT_TRUE(
            member.ProcessReceivedMessage(response->ToBaseMessage(), 0));
        EXPECT_EQ(member.GetState(), ProtocolState::NORMAL_OPERATION);
        EXPECT_TRUE(member.UpdateSlotTable());
        return node;
    }

    /// Slots in which the node transmits a control or a data frame
    static std::set<uint16_t> OwnedTxSlots(const NetworkService& service) {
        std::set<uint16_t> slots;
        service.ForEachSlot([&](const SlotAllocation& allocation) {
            if (allocation.type == SlotAllocation::SlotType::CONTROL_TX ||
                allocation.type == SlotAllocation::SlotType::TX) {
                slots.insert(allocation.slot_number);
            }
        });
        return slots;
    }

    static std::vector<uint16_t> Shared(const std::set<uint16_t>& a,
                                        const std::set<uint16_t>& b) {
        std::vector<uint16_t> shared;
        for (uint16_t slot : a) {
            if (b.count(slot) > 0) {
                shared.push_back(slot);
            }
        }
        return shared;
    }

    os::RTOSMock* mock_ = nullptr;
    std::vector<std::unique_ptr<Node>> nodes_;
};

TEST_F(StaleBeaconLayoutTest, MembersWithTheSameBeaconNeverShareATxSlot) {
    Node& first = MakeMember(0x2001, 1, 3);
    Node& second = MakeMember(0x2002, 2, 3);

    EXPECT_TRUE(
        Shared(OwnedTxSlots(*first.service), OwnedTxSlots(*second.service))
            .empty());
}

TEST_F(StaleBeaconLayoutTest, MemberThatMissedANodeCountChangeSharesNoTxSlot) {
    Node& updated = MakeMember(0x2001, 1, 3);
    Node& stale = MakeMember(0x2002, 2, 3);

    // A fourth node joins. The next beacon announces it and only one of the
    // two members receives that beacon.
    mock_->advanceTime(kSuperframeMs);
    EXPECT_TRUE(updated.service->HandleSuperframeStart());
    EXPECT_TRUE(stale.service->HandleSuperframeStart());
    EXPECT_TRUE(updated.service->ProcessReceivedMessage(
        Beacon(4), GetRTOS().getTickCount()));
    EXPECT_TRUE(updated.service->UpdateSlotTable());
    EXPECT_TRUE(stale.service->UpdateSlotTable());
    ASSERT_EQ(stale.service->GetState(), ProtocolState::NORMAL_OPERATION);

    const auto shared =
        Shared(OwnedTxSlots(*updated.service), OwnedTxSlots(*stale.service));
    EXPECT_TRUE(shared.empty())
        << "both members transmit in slot " << (shared.empty() ? 0 : shared[0]);
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
