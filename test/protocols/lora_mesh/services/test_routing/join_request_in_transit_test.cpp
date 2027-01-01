/**
 * @file join_request_in_transit_test.cpp
 * @brief Tests of a join request that the manager hears on its way to the
 * sponsor
 */

#include <gtest/gtest.h>

#include <cstdint>

#include "routing_test_fixture.hpp"

namespace loramesher {
namespace test {

class JoinRequestInTransitTests : public RoutingTestFixture {
   protected:
    using ProtocolState = protocols::lora_mesh::INetworkService::ProtocolState;

    static constexpr uint32_t kStepMs = 10;

    static constexpr uint8_t kJoinRequest = 0x42;
    static constexpr uint8_t kJoinResponse = 0x43;

    /// Frames @p node sent whose type byte is @p type
    size_t CountSentOfType(const TestNode& node, uint8_t type) {
        size_t count = 0;
        for (const auto& frame :
             virtual_network_.GetSentMessages(node.address)) {
            if (frame.size() > 4 && frame[4] == type) {
                ++count;
            }
        }
        return count;
    }

    bool InNetwork(TestNode& node) {
        const auto state = node.protocol->GetState();
        return state == ProtocolState::NORMAL_OPERATION ||
               state == ProtocolState::NETWORK_MANAGER;
    }
};

/**
 * @brief A node that names a member as its sponsor and is also heard by
 * the manager joins with its first request
 *
 * The joiner hears the member and not the manager, so it takes the member
 * as sponsor and keeps it. The manager does hear the joiner, and so it
 * hears the request on its first hop. The request is on its way to the
 * sponsor, so the manager leaves it alone and answers the copy the sponsor
 * sends on. The answer then reaches a sponsor that is listening.
 */
TEST_F(JoinRequestInTransitTests, ManagerInRangeLeavesTheRequestToItsSponsor) {
    auto& manager = CreateManagerNode("Manager", 0x1000);
    auto& sponsor = CreateJoiningNode("Sponsor", 0x1001);
    auto& joiner = CreateJoiningNode("Joiner", 0x1002);
    SetLinkStatus(manager, sponsor, true);
    SetLinkStatus(sponsor, joiner, true);
    SetLinkStatus(manager, joiner, false);

    ASSERT_TRUE(StartNode(manager));
    ASSERT_TRUE(StartNode(sponsor));
    const uint32_t timeout = GetDiscoveryTimeout(manager) * 10;
    ASSERT_TRUE(AdvanceTime(timeout, timeout, kStepMs, 0, [&]() {
        return InNetwork(sponsor) && HasRouteTo(manager, sponsor.address);
    }));
    const uint32_t superframe = GetSuperframeDuration(manager);
    AdvanceTime(3 * superframe, 3 * superframe, kStepMs);

    // The joiner hears only the member until it has chosen its sponsor
    ASSERT_TRUE(StartNode(joiner));
    ASSERT_TRUE(AdvanceTime(timeout, timeout, kStepMs, 0, [&]() {
        return joiner.protocol->GetState() == ProtocolState::JOINING;
    }));
    // From here on the manager hears the joiner. The joiner still hears
    // only the member: a joiner that hears the manager asks it directly.
    SetDirectionalLink(joiner, manager, true);

    // The manager answers after the sponsor has sent the request on: the
    // sponsor is then done with its own frame and listens
    const size_t answers_before = CountSentOfType(manager, kJoinResponse);
    const size_t forwards_before = CountSentOfType(sponsor, kJoinRequest);
    const uint32_t bound = 3 * superframe;
    ASSERT_TRUE(AdvanceTime(bound, bound, kStepMs, 0, [&]() {
        return CountSentOfType(manager, kJoinResponse) > answers_before;
    }));
    EXPECT_GT(CountSentOfType(sponsor, kJoinRequest), forwards_before)
        << "the manager answered the copy it heard on its first hop";

    // One request, its forward, the answer to the sponsor and the answer of
    // the sponsor fit in the discovery slots of two superframes. A request
    // that is lost is repeated several superframes later.
    EXPECT_TRUE(AdvanceTime(bound, bound, kStepMs, 0, [&]() {
        return InNetwork(joiner);
    })) << "the joiner did not join with its first request";
    EXPECT_EQ(CountSentOfType(manager, kJoinResponse), answers_before + 1);
}

}  // namespace test
}  // namespace loramesher
