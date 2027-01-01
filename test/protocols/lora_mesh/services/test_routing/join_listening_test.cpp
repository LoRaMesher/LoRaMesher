/**
 * @file join_listening_test.cpp
 * @brief Tests that the members next to a new node listen to its data slots
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <set>
#include <vector>

#include "routing_test_fixture.hpp"

namespace loramesher {
namespace test {

class JoinListeningTests : public RoutingTestFixture {
   protected:
    using ProtocolState = protocols::lora_mesh::INetworkService::ProtocolState;
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

    static constexpr uint32_t kStepMs = 10;

    bool InNetwork(TestNode& node) {
        const auto state = node.protocol->GetState();
        return state == ProtocolState::NORMAL_OPERATION ||
               state == ProtocolState::NETWORK_MANAGER;
    }

    /// Data TX slots of @p sender that @p listener does not listen to
    int ListeningGaps(TestNode& sender, TestNode& listener) {
        const auto tx = sender.protocol->GetSlotTable();
        const auto rx = listener.protocol->GetSlotTable();
        int gaps = 0;
        for (size_t slot = 0; slot < tx.size(); slot++) {
            if (tx[slot].type == SlotType::TX &&
                (slot >= rx.size() || rx[slot].type != SlotType::RX ||
                 rx[slot].target_address != sender.address)) {
                gaps++;
            }
        }
        return gaps;
    }
};

/**
 * @brief The sponsor of a joined node listens to its first data slots
 *
 * Topology: manager - sponsor - joiner. The joiner sends one message to its
 * sponsor per superframe, from the moment IsReadyToSend() allows it.
 */
TEST_F(JoinListeningTests, SponsorListensToJoinerFromItsFirstDataSlot) {
    auto& manager = CreateManagerNode("Manager", 0x1000);
    auto& sponsor = CreateJoiningNode("Sponsor", 0x1001);
    auto& joiner = CreateJoiningNode("Joiner", 0x1002);
    SetLinkStatus(manager, sponsor, true);
    SetLinkStatus(sponsor, joiner, true);
    SetLinkStatus(manager, joiner, false);

    std::set<uint8_t> received;
    sponsor.protocol->SetDataReceivedCallback(
        [&received](AddressType, const std::vector<uint8_t>& data) {
            if (!data.empty()) {
                received.insert(data[0]);
            }
        });

    ASSERT_TRUE(StartNode(manager));
    ASSERT_TRUE(StartNode(sponsor));
    const uint32_t timeout = GetDiscoveryTimeout(manager) * 10;
    ASSERT_TRUE(AdvanceTime(timeout, timeout, kStepMs, 0, [&]() {
        return InNetwork(sponsor) && HasRouteTo(manager, sponsor.address) &&
               ListeningGaps(sponsor, manager) == 0 &&
               ListeningGaps(manager, sponsor) == 0;
    }));
    const uint32_t settle = 3 * GetSuperframeDuration(manager);
    AdvanceTime(settle, settle, kStepMs);

    ASSERT_TRUE(StartNode(joiner));
    ASSERT_TRUE(AdvanceTime(timeout, timeout, kStepMs, 0,
                            [&]() { return InNetwork(joiner); }));

    uint32_t unheard_ms = 0;
    uint8_t sent = 0;
    uint32_t last_sent_at = 0;
    const uint32_t superframe = GetSuperframeDuration(manager);
    for (uint32_t elapsed = 0; elapsed < 6 * superframe; elapsed += kStepMs) {
        const uint32_t now = GetRTOS().getTickCount();
        if ((sent == 0 || now - last_sent_at >= superframe) &&
            joiner.protocol->IsReadyToSend(sponsor.address)) {
            ASSERT_TRUE(SendMessage(joiner, sponsor, {sent, 0xA5}));
            sent++;
            last_sent_at = now;
        }
        if (ListeningGaps(joiner, sponsor) > 0) {
            unheard_ms += kStepMs;
        }
        AdvanceTime(kStepMs, kStepMs, kStepMs);
    }
    const uint32_t drain = 2 * superframe;
    AdvanceTime(drain, drain, kStepMs);

    EXPECT_EQ(unheard_ms, 0u)
        << "time the joiner held data TX slots its sponsor did not listen to";
    ASSERT_GE(sent, 4);
    for (uint8_t id = 0; id < sent; id++) {
        EXPECT_TRUE(received.count(id) > 0)
            << "message " << static_cast<int>(id)
            << " was accepted by the joiner and never reached the sponsor";
    }
}

}  // namespace test
}  // namespace loramesher
