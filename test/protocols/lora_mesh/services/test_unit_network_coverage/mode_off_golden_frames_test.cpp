/**
 * @file mode_off_golden_frames_test.cpp
 * @brief Frames of a short scenario with the authenticated mode off, byte for
 * byte as release 3.0.0 produces them
 *
 * A manager creates a network, a node joins it and sends data. The frames
 * each service queues for transmission are compared with recorded bytes.
 * The sync beacon is the 24-byte beacon of wire version 2, with the
 * superframe counter, the manager's election priority and its term at the
 * end. The superframe is one slot longer than with the 21-byte beacon, and
 * the send time inside the reliable frames follows it.
 */

#include <gtest/gtest.h>

#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/messages/loramesher/join_request_message.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"

#ifdef ARDUINO

TEST(ModeOffGoldenFramesTest, SkipOnArduino) {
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

class ModeOffGoldenFramesTest : public ::testing::Test {
   protected:
    static constexpr AddressType kManager = 0x1000;
    static constexpr AddressType kJoiner = 0x2001;
    static constexpr uint8_t kMaxHops = 5;
    static constexpr uint8_t kDiscoverySlots = 2 * (kMaxHops + 1);

    struct Node {
        AddressType address = 0;
        std::shared_ptr<MessageQueueService> queue;
        std::shared_ptr<SuperframeService> superframe;
        std::unique_ptr<NetworkService> service;
    };

    using Frames = std::vector<std::pair<std::string, std::string>>;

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

    Node& MakeNode(AddressType address) {
        auto node = std::make_unique<Node>();
        node->address = address;
        node->queue = std::make_shared<MessageQueueService>(10);
        node->superframe = std::make_shared<SuperframeService>();
        node->service = std::make_unique<NetworkService>(
            address, node->queue, node->superframe, nullptr);
        INetworkService::NetworkConfig cfg;
        cfg.node_address = address;
        cfg.max_hops = kMaxHops;
        cfg.max_packet_size = 255;
        cfg.slots.default_data_slots = 2;
        cfg.slots.max_network_nodes = 8;
        EXPECT_TRUE(node->service->Configure(cfg));
        EXPECT_TRUE(node->superframe->StartSuperframe());
        nodes_.push_back(std::move(node));
        return *nodes_.back();
    }

    static std::string Hex(const std::vector<uint8_t>& bytes) {
        std::string text;
        char buffer[4];
        for (const uint8_t byte : bytes) {
            std::snprintf(buffer, sizeof(buffer), "%02X", byte);
            text += buffer;
        }
        return text;
    }

    /// Takes the next frame @p node queued for @p type and records its bytes
    std::unique_ptr<BaseMessage> Take(Node& node, SlotType type,
                                      const std::string& name) {
        auto message = node.queue->ExtractMessageOfType(type);
        if (!message) {
            frames_.emplace_back(name, "none");
            return nullptr;
        }
        auto bytes = message->Serialize();
        frames_.emplace_back(name, bytes ? Hex(*bytes) : "unserializable");
        return message;
    }

    /// Manager creates a network, the joiner joins it, both go on for one
    /// superframe
    void RunScenario() {
        Node& manager = MakeNode(kManager);
        ASSERT_TRUE(manager.service->CreateNetwork());
        ASSERT_EQ(manager.service->GetState(), ProtocolState::NETWORK_MANAGER);
        Node& joiner = MakeNode(kJoiner);
        ASSERT_TRUE(joiner.service->StartDiscovery(5000));

        ASSERT_TRUE(manager.service->SendSyncBeacon());
        auto beacon = Take(manager, SlotType::SYNC_BEACON_TX, "manager beacon");
        ASSERT_NE(beacon, nullptr);
        ASSERT_TRUE(joiner.service->ProcessReceivedMessage(
            *beacon, mock_->getTickCount()));
        ASSERT_EQ(joiner.service->GetState(), ProtocolState::JOINING);

        std::unique_ptr<BaseMessage> request;
        for (uint8_t slot = 0; slot < kDiscoverySlots && !request; slot++) {
            joiner.service->HandleDiscoverySlotStart(slot);
            if (!joiner.queue->IsQueueEmpty(SlotType::DISCOVERY_TX)) {
                request = Take(joiner, SlotType::DISCOVERY_TX, "join request");
            }
        }
        ASSERT_NE(request, nullptr);
        ASSERT_TRUE(manager.service->ProcessReceivedMessage(*request, 0));
        auto response = Take(manager, SlotType::DISCOVERY_TX, "join response");
        ASSERT_NE(response, nullptr);
        ASSERT_TRUE(manager.service->ApplyPendingJoin());
        ASSERT_TRUE(joiner.service->ProcessReceivedMessage(*response, 0));
        ASSERT_EQ(joiner.service->GetState(), ProtocolState::NORMAL_OPERATION);

        // The next superframe: a beacon that counts two nodes, which the
        // joiner hears, then the routing tables and an election claim
        mock_->advanceTime(manager.superframe->GetSuperframeDuration());
        ASSERT_TRUE(manager.service->HandleSuperframeStart());
        ASSERT_TRUE(joiner.service->HandleSuperframeStart());
        ASSERT_TRUE(manager.service->SendSyncBeacon());
        beacon = Take(manager, SlotType::SYNC_BEACON_TX, "second beacon");
        ASSERT_NE(beacon, nullptr);
        ASSERT_TRUE(joiner.service->ProcessReceivedMessage(
            *beacon, mock_->getTickCount()));
        Take(joiner, SlotType::SYNC_BEACON_TX, "forwarded beacon");

        ASSERT_TRUE(manager.service->SendRoutingTableUpdate());
        auto routes =
            Take(manager, SlotType::CONTROL_TX, "manager routing table");
        ASSERT_NE(routes, nullptr);
        ASSERT_TRUE(joiner.service->ProcessReceivedMessage(*routes, 0));
        ASSERT_TRUE(joiner.service->SendRoutingTableUpdate());
        Take(joiner, SlotType::CONTROL_TX, "member routing table");
        ASSERT_TRUE(joiner.service->SendNMClaim());
        Take(joiner, SlotType::DISCOVERY_TX, "election claim");

        // Data from the new member to the manager: best effort, broadcast
        // and reliable, and the manager's acknowledgement
        const std::vector<uint8_t> payload = {0xC0, 0xFF, 0xEE};
        ASSERT_TRUE(joiner.service->SendData(kManager, payload));
        Take(joiner, SlotType::TX, "data");
        ASSERT_TRUE(joiner.service->SendBroadcast(payload));
        Take(joiner, SlotType::TX, "broadcast");
        ASSERT_NE(joiner.service->SendReliable(kManager, payload, 3).source,
                  0u);
        auto reliable = Take(joiner, SlotType::TX, "reliable data");
        ASSERT_NE(reliable, nullptr);
        ASSERT_TRUE(manager.service->ProcessReceivedMessage(*reliable, 0));
        Take(manager, SlotType::TX, "acknowledgement");
    }

    os::RTOSMock* mock_ = nullptr;
    std::vector<std::unique_ptr<Node>> nodes_;
    Frames frames_;
};

/**
 * Section 13 test 21. With the mode off every frame of the scenario has the
 * bytes of release 3.0.0. The expected bytes were produced by running this
 * scenario on the branch of the sync beacon without any code of the mode
 * (commit a472d9b). The file is also built into
 * the suite test_build_options, which runs with the code of the mode left
 * out of the build as well.
 */
TEST_F(ModeOffGoldenFramesTest, FramesEqualRelease300) {
    RunScenario();
    const Frames expected = {
        {"manager beacon", "FFFF0010411240403B21CF005A0A00100000000001014000"},
        {"join request", "001001204206020010001000"},
        {"join response", "0120001043093B2102000000000001"},
        {"second beacon", "FFFF0010411240403B21D3005A0A00100100000002024000"},
        {"forwarded beacon",
         "FFFF0120411240403B21D3005A0A0010115A0A0002024000"},
        {"manager routing table",
         "FFFF00103212001001010002000120018002000100012000"},
        {"member routing table",
         "FFFF01203212001001010002010010014002000000001001"},
        {"election claim", "FFFF01204704FF023B21"},
        {"data", "00100120110700100AD7C0FFEE"},
        {"broadcast", "FFFF01201207FFFF0AD8C0FFEE"},
        {"reliable data", "00100120130D00100AD9BF516ECA1700C0FFEE"},
        {"acknowledgement", "01200010210A01200A00BF006ECA1700"},
    };
    ASSERT_EQ(frames_.size(), expected.size());
    for (size_t i = 0; i < expected.size(); ++i) {
        EXPECT_EQ(frames_[i], expected[i]) << "frame " << i;
    }
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
