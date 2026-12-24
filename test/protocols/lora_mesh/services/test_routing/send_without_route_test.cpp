/**
 * @file send_without_route_test.cpp
 * @brief What a sender learns about a message for a node it has no route to
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "routing_test_fixture.hpp"
#include "types/messages/base_message.hpp"

namespace loramesher {
namespace test {

namespace {
using protocols::reliability::MessageId;
}  // namespace

class SendWithoutRouteTests : public RoutingTestFixture {
   protected:
    struct OnAir {
        size_t frames = 0;
        uint32_t airtime_ms = 0;
    };

    /// Frames of @p type that @p node put on the air for @p destination
    OnAir FramesFor(TestNode& node, AddressType destination, MessageType type) {
        OnAir result;
        for (const auto& bytes :
             virtual_network_.GetSentMessages(node.address)) {
            auto message = BaseMessage::CreateFromSerialized(bytes);
            if (!message.has_value() || message->GetType() != type ||
                message->GetDestination() != destination) {
                continue;
            }
            result.frames++;
            result.airtime_ms += CalculateLoRaTimeOnAir(
                static_cast<uint8_t>(bytes.size()),
                node.radio_config.getSpreadingFactor(),
                static_cast<uint32_t>(node.radio_config.getBandwidth() * 1000),
                node.radio_config.getCodingRate(),
                node.radio_config.getPreambleLength(), true,
                node.radio_config.getCRC());
        }
        return result;
    }

    bool Knows(TestNode& node, AddressType address) {
        for (const auto& route : node.protocol->GetNetworkNodes()) {
            if (route.routing_entry.destination == address) {
                return true;
            }
        }
        return false;
    }

    /// Manager, a member and a second member that then leaves range. Returns
    /// once neither remaining node holds an entry for the node that left.
    void FormAndLoseLeaver() {
        manager_ = &CreateManagerNode("Manager", 0x1000);
        member_ = &CreateJoiningNode("Member", 0x1001);
        leaver_ = &CreateJoiningNode("Leaver", 0x1002);
        SetLinkStatus(*manager_, *member_, true);
        SetLinkStatus(*manager_, *leaver_, true);
        SetLinkStatus(*member_, *leaver_, true);
        std::vector<TestNode*> nodes = {manager_, member_, leaver_};
        for (auto* node : nodes) {
            ASSERT_TRUE(StartNode(*node));
        }
        ASSERT_TRUE(WaitForNetworkFormation(nodes, 2));
        ASSERT_TRUE(WaitForFullMeshConvergence(nodes));

        SimulateNodeFailure(*leaver_);
        superframe_ms_ = GetSuperframeDuration(*manager_);
        const uint32_t budget_ms =
            2 * manager_->protocol->GetServiceConfiguration()
                    .network_config.node_timeout_ms +
            12 * superframe_ms_;
        ASSERT_TRUE(AdvanceTime(budget_ms, budget_ms, 50u, 0, [&]() {
            return !Knows(*member_, leaver_->address) &&
                   !Knows(*manager_, leaver_->address);
        })) << "the entry for the node that left was never erased";
        ASSERT_EQ(GetNextHop(*member_, leaver_->address), 0);
        virtual_network_.ClearAllSentMessages();
    }

    TestNode* manager_ = nullptr;
    TestNode* member_ = nullptr;
    TestNode* leaver_ = nullptr;
    uint32_t superframe_ms_ = 0;
};

/**
 * A plain message for a node that has no entry in the routing table.
 */
TEST_F(SendWithoutRouteTests, SendDataReportsAMissingRoute) {
    FormAndLoseLeaver();
    if (HasFatalFailure()) {
        return;
    }

    Result result = SendMessage(*member_, *leaver_, {0xD0, 0x01});
    AdvanceTime(3 * superframe_ms_, 3 * superframe_ms_, 50u);
    const OnAir on_air =
        FramesFor(*member_, leaver_->address, MessageType::DATA);
    std::cout << "SendData without a route: result "
              << (result ? "success" : result.GetErrorMessage()) << ", "
              << on_air.frames << " frame(s) on the air, " << on_air.airtime_ms
              << " ms" << std::endl;

    EXPECT_FALSE(result)
        << "SendData reported success for a destination without a route";
    EXPECT_EQ(on_air.frames, 0u)
        << "a frame was transmitted with the destination as next hop";
}

/**
 * The same for an address that never was in the network.
 */
TEST_F(SendWithoutRouteTests, SendDataToAnUnknownAddressReportsAMissingRoute) {
    FormAndLoseLeaver();
    if (HasFatalFailure()) {
        return;
    }
    const AddressType kNeverSeen = 0x2345;

    char addr_str[8];
    snprintf(addr_str, sizeof(addr_str), "0x%04X", member_->address);
    GetRTOS().SetCurrentTaskNodeAddress(addr_str);
    Result result = member_->protocol->SendData(kNeverSeen, {0xD0, 0x02});
    GetRTOS().SetCurrentTaskNodeAddress("0xFFFF");
    AdvanceTime(3 * superframe_ms_, 3 * superframe_ms_, 50u);
    const OnAir on_air = FramesFor(*member_, kNeverSeen, MessageType::DATA);

    EXPECT_FALSE(result)
        << "SendData reported success for an address nobody announced";
    EXPECT_EQ(on_air.frames, 0u);
}

/**
 * A reliable message for the same node is refused when it is sent: no
 * attempt is transmitted and the application does not wait for an outcome.
 */
TEST_F(SendWithoutRouteTests, ReliableSendWithoutRouteIsRefused) {
    FormAndLoseLeaver();
    if (HasFatalFailure()) {
        return;
    }
    constexpr uint8_t kMaxRetries = 3;

    char addr_str[8];
    snprintf(addr_str, sizeof(addr_str), "0x%04X", member_->address);
    GetRTOS().SetCurrentTaskNodeAddress(addr_str);
    const MessageId id =
        member_->protocol->GetNetworkServiceForTest()->SendReliable(
            leaver_->address, {0xD0, 0x03}, kMaxRetries, 0);
    GetRTOS().SetCurrentTaskNodeAddress("0xFFFF");

    AdvanceTime(3 * superframe_ms_, 3 * superframe_ms_, 50u);
    const OnAir on_air =
        FramesFor(*member_, leaver_->address, MessageType::DATA_RELIABLE);
    std::cout << "reliable send without a route: id source 0x" << std::hex
              << id.source << std::dec << ", " << on_air.frames
              << " frame(s) on the air, " << on_air.airtime_ms << " ms"
              << std::endl;

    EXPECT_EQ(id.source, 0u)
        << "the reliable send was accepted for a destination without a route";
    EXPECT_EQ(on_air.frames, 0u)
        << on_air.frames << " attempts were transmitted without a route, "
        << on_air.airtime_ms << " ms of airtime";
    EXPECT_TRUE(member_->delivery_outcomes.empty())
        << "a refused send reported an outcome";
}

}  // namespace test
}  // namespace loramesher
