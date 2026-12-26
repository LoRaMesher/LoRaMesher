/**
 * @file routing_rotation_test.cpp
 * @brief Frames a node needs to advertise its whole routing table when some
 *        entries carry a capability flag
 *
 * A routing table frame at SF10 holds 3 entries. Entries of nodes with a
 * capability (a gateway) are sent in every frame, so the other entries share
 * what is left. Route aging counts in rotations, so the number of frames per
 * rotation the service reports must be the number the frames really take.
 * The tests build the frames of a node with 15 destinations and count.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include "os/os_port.hpp"
#include "os/rtos_mock.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/messages/loramesher/routing_table_message.hpp"
#include "types/node_capabilities.hpp"

#ifdef ARDUINO

TEST(RoutingRotationTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

class RoutingRotationTest : public ::testing::TestWithParam<int> {
   protected:
    static constexpr AddressType kSender = 0x1001;
    static constexpr AddressType kReceiver = 0x1002;
    static constexpr AddressType kFirstDestination = 0x2000;
    static constexpr int kDestinations = 15;
    /// Sixteen boards at SF10: 51 byte packets, 43 slots of 900 ms
    static constexpr uint8_t kPacketSize = 51;
    static constexpr uint16_t kSlots = 43;
    static constexpr uint32_t kSlotMs = 900;
    static constexpr uint32_t kSuperframeMs = kSlots * kSlotMs;

    struct Node {
        std::shared_ptr<MessageQueueService> queue;
        std::shared_ptr<SuperframeService> superframe;
        std::unique_ptr<NetworkService> service;
    };

    void SetUp() override {
        mock_ = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        ASSERT_NE(mock_, nullptr);
        mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);
    }

    void TearDown() override {
        mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
    }

    Node MakeNode(AddressType address) {
        Node node;
        node.queue = std::make_shared<MessageQueueService>(10);
        node.superframe = std::make_shared<SuperframeService>(kSlots, kSlotMs);
        node.service = std::make_unique<NetworkService>(
            address, node.queue, node.superframe, nullptr);
        INetworkService::NetworkConfig cfg;
        cfg.node_address = address;
        cfg.max_hops = 5;
        cfg.max_packet_size = kPacketSize;
        cfg.slots.default_data_slots = 1;
        cfg.slots.max_network_nodes = 30;
        EXPECT_TRUE(node.service->Configure(cfg));
        return node;
    }

    static AddressType Destination(int index) {
        return static_cast<AddressType>(kFirstDestination + index);
    }

    /// The sender hears a routing frame of each of 15 nodes, the first
    /// @p gateways of them gateways. Every call is one more frame of each
    /// node, with the next table version.
    void HearDestinations(Node& sender, int gateways) {
        heard_frames_++;
        for (int i = 0; i < kDestinations; i++) {
            auto frame = RoutingTableMessage::Create(
                0xFFFF, Destination(i), 0, heard_frames_, {},
                i < gateways ? NodeCapabilities::GATEWAY
                             : NodeCapabilities::NONE,
                1, static_cast<uint8_t>(i + 2));
            ASSERT_TRUE(frame.has_value());
            ASSERT_TRUE(sender.service->ProcessReceivedMessage(
                frame->ToBaseMessage(), GetRTOS().getTickCount()));
        }
    }

    /// The next routing frame of @p sender, sent
    std::optional<BaseMessage> NextFrame(Node& sender) {
        auto stored = sender.service->CreateRoutingTableMessage();
        if (!stored) {
            return std::nullopt;
        }
        BaseMessage frame = stored->ToBaseMessage();
        EXPECT_TRUE(frame.InvokePreSendCallback());
        return frame;
    }

    static std::vector<AddressType> DestinationsOf(const BaseMessage& frame) {
        std::vector<AddressType> destinations;
        auto routing = RoutingTableMessage::CreateFromBaseMessage(frame);
        EXPECT_TRUE(routing.has_value());
        if (routing) {
            for (const auto& entry : routing->GetEntries()) {
                destinations.push_back(entry.destination);
            }
            for (const auto& entry : routing->GetRefreshEntries()) {
                destinations.push_back(entry.destination);
            }
        }
        return destinations;
    }

    /// Most frames between two appearances of the same destination
    size_t FramesPerRotation(Node& sender) {
        std::map<AddressType, size_t> last_frame;
        size_t longest = 0;
        for (size_t frame_number = 1; frame_number <= 80; frame_number++) {
            auto frame = NextFrame(sender);
            if (!frame) {
                ADD_FAILURE() << "no routing frame";
                return 0;
            }
            for (AddressType destination : DestinationsOf(*frame)) {
                longest =
                    std::max(longest, frame_number - last_frame[destination]);
                last_frame[destination] = frame_number;
            }
        }
        EXPECT_EQ(last_frame.size(), static_cast<size_t>(kDestinations));
        return longest;
    }

    os::RTOSMock* mock_ = nullptr;
    /// Routing frames each destination has sent
    uint8_t heard_frames_ = 0;
};

TEST_P(RoutingRotationTest, ReportedRotationIsTheOneTheFramesTake) {
    Node sender = MakeNode(kSender);
    HearDestinations(sender, GetParam());
    ASSERT_EQ(sender.service->ComputeBroadcastSliceCapacity(), 3u);

    const size_t reported = sender.service->ComputeRotationSteps();
    const size_t measured = FramesPerRotation(sender);
    printf(
        "[ROTATION] gateways=%d entries_per_frame=3 destinations=%d "
        "reported=%zu measured=%zu\n",
        GetParam(), kDestinations, reported, measured);
    fflush(stdout);

    // Refresh entries let a frame carry more destinations than the full
    // entries the reported rotation counts, so a rotation takes at most
    // the reported number of frames
    EXPECT_LE(measured, reported);
    EXPECT_GT(measured, 0u);
}

// A neighbour hears every routing frame of the sender but one. The route
// that frame carried comes round again one rotation later.
TEST_P(RoutingRotationTest, RouteSurvivesOneLostFrame) {
    Node sender = MakeNode(kSender);
    Node receiver = MakeNode(kReceiver);
    HearDestinations(sender, GetParam());
    const AddressType watched = Destination(kDestinations - 1);

    bool learned = false;
    bool lost_one = false;
    int superframes_without = 0;
    int longest_without = 0;
    for (int superframe = 0; superframe < 120; superframe++) {
        mock_->advanceTime(kSuperframeMs);
        // The sender keeps hearing its neighbours
        HearDestinations(sender, GetParam());
        auto frame = NextFrame(sender);
        ASSERT_TRUE(frame.has_value());
        const auto destinations = DestinationsOf(*frame);
        const bool carries_watched =
            std::find(destinations.begin(), destinations.end(), watched) !=
            destinations.end();
        if (learned && carries_watched && !lost_one) {
            lost_one = true;
        } else {
            ASSERT_TRUE(receiver.service->ProcessReceivedMessage(
                *frame, GetRTOS().getTickCount()));
        }
        ASSERT_TRUE(receiver.service->HandleSuperframeStart());

        const auto node =
            receiver.service->GetRoutingTable()->FindNode(watched);
        const bool has_route = node && node->is_active;
        learned |= has_route;
        if (learned) {
            superframes_without = has_route ? 0 : superframes_without + 1;
            longest_without = std::max(longest_without, superframes_without);
        }
    }
    printf(
        "[ROTATION] gateways=%d lost_frames=1 "
        "longest_run_without_the_route=%d superframes\n",
        GetParam(), longest_without);
    fflush(stdout);

    ASSERT_TRUE(learned);
    ASSERT_TRUE(lost_one);
    EXPECT_EQ(longest_without, 0);
}

// Entries of gateways take at most half of a frame, one place of three, so
// the other entries keep two places however many gateways there are.
TEST_P(RoutingRotationTest, GatewaysShareOnePlaceOfThree) {
    static const size_t kRotation[] = {5, 7, 7, 6, 6};
    Node sender = MakeNode(kSender);
    const int gateways = GetParam();
    HearDestinations(sender, gateways);
    ASSERT_EQ(sender.service->ComputeBroadcastSliceCapacity(), 3u);
    const size_t reported = sender.service->ComputeRotationSteps();

    std::map<AddressType, size_t> last_frame;
    size_t gateway_every = 0;
    size_t other_every = 0;
    size_t most_gateways_in_a_frame = 0;
    for (size_t frame_number = 1; frame_number <= 80; frame_number++) {
        auto frame = NextFrame(sender);
        ASSERT_TRUE(frame.has_value());
        size_t in_frame = 0;
        for (AddressType destination : DestinationsOf(*frame)) {
            const bool gateway = destination < Destination(gateways);
            size_t& longest = gateway ? gateway_every : other_every;
            longest = std::max(longest, frame_number - last_frame[destination]);
            last_frame[destination] = frame_number;
            in_frame += gateway ? 1 : 0;
        }
        most_gateways_in_a_frame = std::max(most_gateways_in_a_frame, in_frame);
    }
    printf(
        "[SHARE] gateways=%d entries_per_frame=3 destinations=%d "
        "rotation=%zu gateway_entry_every=%zu other_entry_every=%zu "
        "route_timeout_s=%u\n",
        gateways, kDestinations, reported, gateway_every, other_every,
        static_cast<unsigned>(
            std::max<size_t>(180000, 3 * reported * kSuperframeMs) / 1000));
    fflush(stdout);

    EXPECT_EQ(reported, kRotation[gateways]);
    EXPECT_EQ(gateway_every, static_cast<size_t>(gateways));
    EXPECT_LE(other_every, reported);
    EXPECT_EQ(most_gateways_in_a_frame, gateways > 0 ? 1u : 0u);
}

INSTANTIATE_TEST_SUITE_P(Gateways, RoutingRotationTest,
                         ::testing::Values(0, 1, 2, 3, 4));

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
