/**
 * @file departure_loop_test.cpp
 * @brief Data frames for a node that left, while the routes to it age out
 *
 * Manager A with members B, C, D and E. D hangs off A, E hangs off B. A, B
 * and C form a triangle whose A-C side delivers every second superframe. D
 * leaves range. E then sends one data frame per superframe to D for as long
 * as it holds a route, and every transmission of those frames is counted.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <vector>

#include "routing_test_fixture.hpp"
#include "types/messages/base_message.hpp"

namespace loramesher {
namespace test {

class DepartureLoopTests : public RoutingTestFixture {
   protected:
    void TearDown() override {
        virtual_network_.SetDropFilter(nullptr);
        RoutingTestFixture::TearDown();
    }

    uint32_t AirtimeMs(const TestNode& node, size_t frame_size) const {
        return CalculateLoRaTimeOnAir(
            static_cast<uint8_t>(frame_size),
            node.radio_config.getSpreadingFactor(),
            static_cast<uint32_t>(node.radio_config.getBandwidth() * 1000),
            node.radio_config.getCodingRate(),
            node.radio_config.getPreambleLength(), true,
            node.radio_config.getCRC());
    }
};

TEST_F(DepartureLoopTests, FramesForANodeThatLeftAreNotForwardedInALoop) {
    auto& a = CreateManagerNode("A", 0x1000);
    auto& b = CreateJoiningNode("B", 0x1001);
    auto& c = CreateJoiningNode("C", 0x1002);
    auto& d = CreateJoiningNode("D", 0x1003);
    auto& e = CreateJoiningNode("E", 0x1004);
    SetLinkStatus(a, b, true);
    SetLinkStatus(b, c, true);
    SetLinkStatus(a, c, true);
    SetLinkStatus(a, d, true);
    SetLinkStatus(b, e, true);
    std::vector<TestNode*> nodes = {&a, &b, &c, &d, &e};
    for (auto* node : nodes) {
        ASSERT_TRUE(StartNode(*node));
    }
    ASSERT_TRUE(WaitForNetworkFormation(nodes, 4));
    ASSERT_TRUE(WaitForRoutingStabilization(nodes));

    const uint32_t superframe_ms = GetSuperframeDuration(a);
    ASSERT_GT(superframe_ms, 0u);
    const uint32_t route_timeout_ms =
        a.protocol->GetServiceConfiguration().network_config.route_timeout_ms;
    const uint8_t max_hops =
        a.protocol->GetServiceConfiguration().network_config.max_hops;

    // The A-C side delivers every second superframe
    const uint32_t lossy_since_ms = GetRTOS().getTickCount();
    virtual_network_.SetDropFilter(
        [a_addr = a.address, c_addr = c.address, lossy_since_ms, superframe_ms](
            uint32_t from, uint32_t to, const std::vector<uint8_t>& /*frame*/) {
            const bool side = (from == a_addr && to == c_addr) ||
                              (from == c_addr && to == a_addr);
            if (!side) {
                return false;
            }
            const uint32_t now = GetRTOS().getTickCount();
            return ((now - lossy_since_ms) / superframe_ms) % 2 == 1;
        });
    AdvanceTime(40 * superframe_ms, 40 * superframe_ms, 50u);
    ASSERT_TRUE(HasRouteTo(b, d.address));
    ASSERT_TRUE(HasRouteTo(c, d.address));
    ASSERT_TRUE(HasRouteTo(e, d.address));

    SimulateNodeFailure(d);
    virtual_network_.ClearAllSentMessages();

    std::vector<TestNode*> remaining = {&a, &b, &c, &e};
    std::map<uint16_t, uint32_t> transmissions_per_frame;
    uint32_t injected = 0;
    uint32_t transmissions = 0;
    uint32_t airtime_ms = 0;
    uint32_t last_superframe_with_route = 0;
    uint32_t last_superframe_with_entry = 0;
    int highest_hop_count = 0;
    uint32_t superframes_with_table_loop = 0;
    uint32_t last_superframe_with_table_loop = 0;
    uint32_t longest_superframe_ms = superframe_ms;

    const uint32_t observed_superframes =
        14 * route_timeout_ms / superframe_ms + 20;
    for (uint32_t frame = 1; frame <= observed_superframes; frame++) {
        if (GetNextHop(e, d.address) != 0) {
            const uint16_t id = static_cast<uint16_t>(frame);
            ASSERT_TRUE(SendMessage(e, d,
                                    {0xC7, 0x1F, static_cast<uint8_t>(id >> 8),
                                     static_cast<uint8_t>(id & 0xFF)}));
            injected++;
        }
        AdvanceTime(superframe_ms, superframe_ms, 50u);

        for (auto* node : remaining) {
            for (const auto& bytes :
                 virtual_network_.GetSentMessages(node->address)) {
                auto message = BaseMessage::CreateFromSerialized(bytes);
                if (!message.has_value() ||
                    message->GetType() != MessageType::DATA ||
                    message->GetDestination() != d.address ||
                    bytes.size() < 2) {
                    continue;
                }
                const uint16_t id = static_cast<uint16_t>(
                    (bytes[bytes.size() - 2] << 8) | bytes[bytes.size() - 1]);
                transmissions_per_frame[id]++;
                transmissions++;
                airtime_ms += AirtimeMs(*node, bytes.size());
            }
            for (const auto& route : node->protocol->GetNetworkNodes()) {
                if (route.routing_entry.destination != d.address) {
                    continue;
                }
                last_superframe_with_entry = frame;
                if (route.is_active) {
                    last_superframe_with_route = frame;
                    highest_hop_count = std::max<int>(
                        highest_hop_count, route.routing_entry.hop_count);
                }
            }
        }
        // Follow the next hops from E towards D
        std::vector<AddressType> visited = {e.address};
        AddressType at = e.address;
        bool table_loop = false;
        for (int step = 0; step < 2 * max_hops && !table_loop; step++) {
            TestNode* here = nullptr;
            for (auto* node : remaining) {
                if (node->address == at) {
                    here = node;
                }
            }
            if (here == nullptr) {
                break;
            }
            at = GetNextHop(*here, d.address);
            if (at == 0) {
                break;
            }
            table_loop =
                std::find(visited.begin(), visited.end(), at) != visited.end();
            visited.push_back(at);
        }
        if (table_loop) {
            superframes_with_table_loop++;
            last_superframe_with_table_loop = frame;
        }
        virtual_network_.ClearAllSentMessages();
        longest_superframe_ms =
            std::max(longest_superframe_ms, GetSuperframeDuration(a));
        if (last_superframe_with_entry + 10 < frame) {
            break;
        }
    }

    uint32_t most_transmissions = 0;
    uint32_t frames_in_a_loop = 0;
    for (const auto& [id, count] : transmissions_per_frame) {
        most_transmissions = std::max(most_transmissions, count);
        // E to B, B to A, then A to D: more than that is a lap
        if (count > 3) {
            frames_in_a_loop++;
        }
    }
    std::cout << "departure on the mesh: superframe " << superframe_ms
              << " ms, route timeout " << route_timeout_ms << " ms ("
              << route_timeout_ms / superframe_ms << " superframes), max_hops "
              << static_cast<int>(max_hops) << "\n"
              << "  last superframe with an active route to D: "
              << last_superframe_with_route << " ("
              << last_superframe_with_route * superframe_ms / 1000 << " s)\n"
              << "  last superframe with any entry for D: "
              << last_superframe_with_entry << "\n"
              << "  superframes in which the next hops towards D form a loop: "
              << superframes_with_table_loop << ", last "
              << last_superframe_with_table_loop << "\n"
              << "  highest hop count installed: " << highest_hop_count << "\n"
              << "  longest superframe of the manager: "
              << longest_superframe_ms << " ms\n"
              << "  frames sent by E: " << injected
              << ", transmissions: " << transmissions
              << ", airtime: " << airtime_ms << " ms\n"
              << "  frames transmitted more than three times: "
              << frames_in_a_loop
              << ", most transmissions of one frame: " << most_transmissions
              << std::endl;

    EXPECT_EQ(frames_in_a_loop, 0u)
        << frames_in_a_loop << " of " << injected
        << " frames for the node that left went round a loop, one of them "
        << most_transmissions << " transmissions";
    EXPECT_LE(last_superframe_with_route * superframe_ms,
              2 * route_timeout_ms + 2 * 60000)
        << "a route to the node that left was active "
        << last_superframe_with_route * superframe_ms / 1000
        << " s after the departure";
}

}  // namespace test
}  // namespace loramesher
