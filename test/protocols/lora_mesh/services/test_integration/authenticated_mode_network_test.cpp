/**
 * @file authenticated_mode_network_test.cpp
 * @brief Networks of nodes in authenticated mode, and nodes of both modes on
 * one channel
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "lora_mesh_test_fixture.hpp"
#include "security/build_options.hpp"
#include "security/frame_tag.hpp"
#include "security/memory_security_store.hpp"
#include "security/security_events.hpp"
#include "types/messages/loramesher/data_header.hpp"
#include "types/messages/loramesher/data_message.hpp"
#include "types/messages/loramesher/join_request_message.hpp"
#include "types/messages/loramesher/routing_table_message.hpp"

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE

namespace loramesher {
namespace test {

using ProtocolState = protocols::lora_mesh::INetworkService::ProtocolState;
using security::SecurityEvent;

namespace {

constexpr security::Key128 kNetworkKey = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05,
                                          0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B,
                                          0x0C, 0x0D, 0x0E, 0x0F};

constexpr security::Key128 kOtherKey = {0xF0, 0xE1, 0xD2, 0xC3, 0xB4, 0xA5,
                                        0x96, 0x87, 0x78, 0x69, 0x5A, 0x4B,
                                        0x3C, 0x2D, 0x1E, 0x0F};

}  // namespace

class AuthenticatedModeNetworkTests : public LoRaMeshTestFixture {
   protected:
    /// A node in authenticated mode. Its store outlives a reboot.
    TestNode& CreateAuthenticatedNode(
        const std::string& name, AddressType address, NodeRole role,
        const security::Key128& key = kNetworkKey) {
        auto store = std::make_shared<security::MemorySecurityStore>();
        stores_[address] = store;
        TestNode& node =
            CreateNode(name, address, role, PinConfig(), RadioConfig(),
                       [key, store, listen_windows = listen_windows_](
                           LoRaMeshProtocolConfig& config) {
                           config.setNetworkKey(key);
                           config.setSecurityStore(store);
                           config.setShortListenWindow(listen_windows);
                       });
        WatchEvents(node);
        return node;
    }

    /// Collects the events of the authenticated mode of @p node
    void WatchEvents(TestNode& node) {
        if (!node.protocol) {
            return;
        }
        const AddressType address = node.address;
        node.protocol->SetSecurityEventCallback(
            [this, address](SecurityEvent event, uint32_t /*value*/) {
                std::lock_guard<std::mutex> lock(events_mutex_);
                events_[address].push_back(event);
            });
    }

    size_t CountEvents(const TestNode& node, SecurityEvent event) {
        std::lock_guard<std::mutex> lock(events_mutex_);
        size_t count = 0;
        for (const SecurityEvent seen : events_[node.address]) {
            if (seen == event) {
                ++count;
            }
        }
        return count;
    }

    void StartUntilManager(TestNode& node) {
        ASSERT_TRUE(StartNode(node));
        uint32_t timeout = GetDiscoveryTimeout(node) * 2 + 500;
        ASSERT_TRUE(AdvanceTime(timeout, timeout, 15, 0,
                                [&]() {
                                    return node.protocol->GetState() ==
                                           ProtocolState::NETWORK_MANAGER;
                                }))
            << node.name << " did not become network manager";
    }

    bool WaitUntilJoined(TestNode& node, TestNode& manager,
                         uint32_t extra_superframes = 0) {
        uint32_t timeout =
            GetDiscoveryTimeout(node) * 4 +
            GetSuperframeDuration(manager) * (6 + extra_superframes) + 2000;
        return AdvanceTime(timeout, timeout, 15, 0, [&]() {
            return node.protocol->GetState() ==
                       ProtocolState::NORMAL_OPERATION &&
                   node.protocol->GetNetworkManager() == manager.address;
        });
    }

    void ExpectDelivery(TestNode& from, TestNode& to) {
        to.received_messages.clear();
        uint32_t ready_timeout = GetSuperframeDuration(from) * 6 + 2000;
        ASSERT_TRUE(
            AdvanceTime(ready_timeout, ready_timeout, 15, 0,
                        [&]() {
                            return static_cast<bool>(
                                from.protocol->IsReadyToSend(to.address));
                        }))
            << from.name << " never became ready to send to " << to.name;
        ASSERT_TRUE(SendMessage(from, to, {0xC0, 0xFF, 0xEE}));
        uint32_t timeout = GetSuperframeDuration(from) * 6 + 2000;
        EXPECT_TRUE(AdvanceTime(
            timeout, timeout, 15, 0,
            [&]() { return HasReceivedMessageFrom(to, from.address); }))
            << to.name << " did not receive data from " << from.name;
    }

    /// Frames a node sent, split by the protected bit of the type
    std::pair<size_t, size_t> CountSentFrames(const TestNode& node) {
        size_t tagged = 0;
        size_t plain = 0;
        for (const auto& frame :
             virtual_network_.GetSentMessages(node.address)) {
            if (frame.size() > 4 && (frame[4] & 0x80) != 0) {
                ++tagged;
            } else {
                ++plain;
            }
        }
        return {tagged, plain};
    }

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

    /// Sync beacons @p node sent, as they went on the air
    std::vector<std::vector<uint8_t>> BeaconsOf(const TestNode& node) {
        std::vector<std::vector<uint8_t>> beacons;
        for (const auto& frame :
             virtual_network_.GetSentMessages(node.address)) {
            if (frame.size() == 36 && frame[4] == 0xC9) {
                beacons.push_back(frame);
            }
        }
        return beacons;
    }

    void Step(uint32_t ms) {
        AdvanceTime(ms, ms, ms, 0, []() { return false; });
    }

    /// Waits for the next beacon of @p manager, lets it end, and sends it
    /// again from @p repeater @p copies times
    bool RepeatNextBeacon(TestNode& manager, const TestNode& repeater,
                          int copies) {
        const size_t count = BeaconsOf(manager).size();
        const uint32_t limit = GetSuperframeDuration(manager) * 2;
        uint32_t waited = 0;
        while (BeaconsOf(manager).size() == count && waited < limit) {
            Step(1);
            waited += 1;
        }
        if (BeaconsOf(manager).size() == count) {
            return false;
        }
        const std::vector<uint8_t> recorded = BeaconsOf(manager).back();
        const uint32_t airtime = GetTimeOnAirOverhead(36);
        // It has to be heard in full before it can be sent again
        Step(airtime + 2);
        for (int copy = 0; copy < copies; ++copy) {
            virtual_network_.TransmitMessage(repeater.address, recorded);
            Step(airtime + 4);
        }
        return true;
    }

    /// The first slot of the given type in the table of @p node, -1 if none
    int FirstSlotOfType(
        const TestNode& node,
        types::protocols::lora_mesh::SlotAllocation::SlotType type) {
        const auto table = node.protocol->GetSlotTable();
        for (size_t i = 0; i < table.size(); ++i) {
            if (table[i].type == type) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    /// Steps to the next start of @p slot in the schedule of @p node
    bool WaitForSlotStart(TestNode& node, int slot) {
        const uint32_t limit = GetSuperframeDuration(node) * 2;
        uint32_t waited = 0;
        while (node.protocol->GetCurrentSlot() == slot && waited < limit) {
            Step(2);
            waited += 2;
        }
        while (node.protocol->GetCurrentSlot() != slot && waited < limit) {
            Step(2);
            waited += 2;
        }
        return node.protocol->GetCurrentSlot() == slot;
    }

    /// The frame as a node in the mode would send it, with a tag that is
    /// not the right one
    static std::vector<uint8_t> WithWrongTag(std::vector<uint8_t> plain) {
        plain[4] |= 0x88;
        plain[5] = static_cast<uint8_t>(plain[5] + 4);
        for (const uint8_t byte : {0xDE, 0xAD, 0xBE, 0xEF}) {
            plain.push_back(byte);
        }
        return plain;
    }

    /// The frame as firmware that tags and does not encrypt would send it:
    /// bit 7 of the type without bit 3
    static std::vector<uint8_t> WithTagOnlyLayout(std::vector<uint8_t> plain) {
        plain = WithWrongTag(std::move(plain));
        plain[4] = static_cast<uint8_t>(plain[4] & ~0x08);
        return plain;
    }

    /// A tagger with @p key, for what a holder of the key reads off the air
    static const security::FrameTagger& TaggerOf(const security::Key128& key) {
        static std::map<security::Key128,
                        std::unique_ptr<security::FrameTagger>>
            taggers;
        auto& tagger = taggers[key];
        if (!tagger) {
            tagger = std::make_unique<security::FrameTagger>();
            EXPECT_TRUE(tagger->SetNetworkKey(key));
        }
        return *tagger;
    }

    /// A sync beacon off the air with nothing encrypted, as a holder of
    /// @p key reads it. It needs the beacon and the key and nothing else.
    static std::vector<uint8_t> ClearBeacon(
        std::vector<uint8_t> beacon,
        const security::Key128& key = kNetworkKey) {
        security::TagContext context;
        context.domain = security::TagDomain::kBeacon;
        EXPECT_TRUE(
            TaggerOf(key).Crypt(context, beacon, security::kBeaconTagSize));
        return beacon;
    }

    /// Network time of a sync beacon off the air
    static uint32_t BeaconNetTime(const std::vector<uint8_t>& beacon) {
        const std::vector<uint8_t> clear = ClearBeacon(beacon);
        return static_cast<uint32_t>(clear[24]) |
               (static_cast<uint32_t>(clear[25]) << 8) |
               (static_cast<uint32_t>(clear[26]) << 16) |
               (static_cast<uint32_t>(clear[27]) << 24);
    }

    /// The log of the test so far
    std::string ReadLog() {
        if (file_log_handler_ == nullptr) {
            ADD_FAILURE() << "the test has no log file";
            return {};
        }
        LOG_FLUSH();
        std::ifstream file(file_log_handler_->GetFilename(), std::ios::binary);
        EXPECT_TRUE(file.is_open());
        return std::string((std::istreambuf_iterator<char>(file)),
                           std::istreambuf_iterator<char>());
    }

    /// One PKT_TX or PKT_RX line of the log
    struct PacketLine {
        bool received = false;
        unsigned node = 0;  ///< The node that wrote the line
        unsigned destination = 0;
        unsigned source = 0;
        unsigned type = 0;
        unsigned size = 0;
    };

    /// The PKT_TX and PKT_RX lines of @p log, in order
    static std::vector<PacketLine> PacketLines(const std::string& log) {
        std::vector<PacketLine> lines;
        size_t at = 0;
        while ((at = log.find("PKT_", at)) != std::string::npos) {
            PacketLine line;
            const char* text = log.c_str() + at;
            // The line starts with the address of the node: "[0x1001] PKT_"
            if (at < 9 || std::sscanf(text - 9, "[0x%4X] ", &line.node) != 1) {
                at += 4;
                continue;
            }
            if (std::sscanf(text,
                            "PKT_TX dst=0x%4X src=0x%4X type=0x%2X size=%u",
                            &line.destination, &line.source, &line.type,
                            &line.size) == 4) {
                lines.push_back(line);
            } else if (std::sscanf(
                           text,
                           "PKT_RX src=0x%4X dst=0x%4X type=0x%2X size=%u",
                           &line.source, &line.destination, &line.type,
                           &line.size) == 4) {
                line.received = true;
                lines.push_back(line);
            }
            at += 4;
        }
        return lines;
    }

    /// Sends from the task context of @p from
    template <typename Send>
    auto SendAs(TestNode& from, Send send) {
        char addr_str[8];
        snprintf(addr_str, sizeof(addr_str), "0x%04X", from.address);
        GetRTOS().SetCurrentTaskNodeAddress(addr_str);
        auto result = send();
        GetRTOS().SetCurrentTaskNodeAddress("0xFFFF");
        return result;
    }

    /// Whether @p to got a message from @p from that holds @p payload
    static bool GotPayload(const TestNode& to, AddressType from,
                           const std::vector<uint8_t>& payload) {
        for (const auto& message : to.received_messages) {
            const auto data = message.GetPayload();
            if (message.GetSource() == from &&
                std::search(data.begin(), data.end(), payload.begin(),
                            payload.end()) != data.end()) {
                return true;
            }
        }
        return false;
    }

    std::map<AddressType, std::shared_ptr<security::MemorySecurityStore>>
        stores_;
    /// False for nodes that listen to whole slots
    bool listen_windows_ = true;
    std::mutex events_mutex_;
    std::map<AddressType, std::vector<SecurityEvent>> events_;
};

/**
 * @brief Manager, relay and leaf in a line form a network in authenticated
 * mode. The leaf joins through the relay, the relay forwards the beacons and
 * data crosses both hops. Section 13 test 24 (not modelled): the multi-hop
 * network synchronises and stays in normal operation.
 */
TEST_F(AuthenticatedModeNetworkTests, LineNetworkFormsAndDelivers) {
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& relay = CreateAuthenticatedNode("Relay", 0x1002, NodeRole::NODE_ONLY);
    auto& leaf = CreateAuthenticatedNode("Leaf", 0x1003, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, relay, true);
    SetLinkStatus(relay, leaf, true);
    SetLinkStatus(manager, leaf, false);

    EXPECT_EQ(manager.protocol->GetSecurityMode(),
              security::SecurityMode::kAuthenticated);

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(relay));
    ASSERT_TRUE(WaitUntilJoined(relay, manager)) << "relay did not join";
    ASSERT_TRUE(StartNode(leaf));
    ASSERT_TRUE(WaitUntilJoined(leaf, manager, 6)) << "leaf did not join";

    ExpectDelivery(leaf, manager);
    ExpectDelivery(manager, leaf);

    // Every frame on the air carries the protected bit
    for (const TestNode* node : {&manager, &relay, &leaf}) {
        const auto [tagged, plain] = CountSentFrames(*node);
        EXPECT_GT(tagged, 0u) << node->name;
        EXPECT_EQ(plain, 0u) << node->name;
    }
    // Beacons are the 36-byte protected layout, from manager and relay
    for (const TestNode* node : {&manager, &relay}) {
        size_t beacons = 0;
        for (const auto& frame :
             virtual_network_.GetSentMessages(node->address)) {
            if (frame.size() > 6 && frame[4] == 0xC9) {
                ++beacons;
                EXPECT_EQ(frame.size(), 36u);
                EXPECT_EQ(frame[5], 30);
                EXPECT_EQ(frame[6] & 0x1F, 0x0E);
            }
        }
        EXPECT_GT(beacons, 0u) << node->name;
    }

    // The nodes stay synchronised over the following superframes
    const uint32_t settle = GetSuperframeDuration(manager) * 6;
    AdvanceTime(settle, settle, 15, 0, []() { return false; });
    EXPECT_EQ(relay.protocol->GetState(), ProtocolState::NORMAL_OPERATION);
    EXPECT_EQ(leaf.protocol->GetState(), ProtocolState::NORMAL_OPERATION);

    // Rule S1 on the air: no node sent the same bytes twice, so no stamp
    // was used for two frames
    for (const TestNode* node : {&manager, &relay, &leaf}) {
        auto frames = virtual_network_.GetSentMessages(node->address);
        std::sort(frames.begin(), frames.end());
        EXPECT_EQ(std::adjacent_find(frames.begin(), frames.end()),
                  frames.end())
            << node->name << " sent one frame twice";
    }

    // Section 13 test 24: over two hops every sender and receiver computed
    // the same slot for every frame, so no tag check failed
    for (const TestNode* node : {&manager, &relay, &leaf}) {
        const security::SecurityStats stats =
            node->protocol->GetSecurityStats();
        EXPECT_GT(stats.tx_sealed, 0u) << node->name;
        EXPECT_GT(stats.rx_accepted, 0u) << node->name;
        EXPECT_EQ(stats.rx_auth_failed, 0u) << node->name;
        EXPECT_EQ(stats.rx_plain_dropped, 0u) << node->name;
        EXPECT_EQ(stats.fail_count, 0u) << node->name;
        EXPECT_EQ(stats.terms_used,
                  manager.protocol->GetSecurityStats().terms_used)
            << node->name;
    }
}

/**
 * @brief A keyed node that names a member as its sponsor while the manager
 * hears it too joins with its first request
 *
 * The manager hears the request on its first hop and leaves it to the
 * sponsor. It answers the copy the sponsor sends on, so the sponsor is
 * listening when the answer comes and builds the final answer with the
 * timing echo, the only one the joiner takes. Lean: not modelled.
 */
TEST_F(AuthenticatedModeNetworkTests, ManagerInRangeLeavesTheJoinToTheSponsor) {
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& sponsor =
        CreateAuthenticatedNode("Sponsor", 0x1002, NodeRole::NODE_ONLY);
    auto& joiner =
        CreateAuthenticatedNode("Joiner", 0x1003, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, sponsor, true);
    SetLinkStatus(sponsor, joiner, true);
    SetLinkStatus(manager, joiner, false);

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(sponsor));
    ASSERT_TRUE(WaitUntilJoined(sponsor, manager)) << "sponsor did not join";
    const uint32_t superframe = GetSuperframeDuration(manager);
    AdvanceTime(3 * superframe, 3 * superframe, 15, 0, []() { return false; });

    // The joiner hears only the member until it has chosen its sponsor
    ASSERT_TRUE(StartNode(joiner));
    const uint32_t timeout = GetDiscoveryTimeout(joiner) * 4;
    ASSERT_TRUE(AdvanceTime(timeout, timeout, 15, 0, [&]() {
        return joiner.protocol->GetState() == ProtocolState::JOINING;
    }));
    SetLinkStatus(manager, joiner, true);

    const uint8_t kJoinRequest = 0xCA;
    const uint8_t kJoinResponse = 0xCB;
    const size_t answers_before = CountSentOfType(manager, kJoinResponse);
    const size_t forwards_before = CountSentOfType(sponsor, kJoinRequest);
    const uint32_t bound = 3 * superframe;
    ASSERT_TRUE(AdvanceTime(bound, bound, 15, 0, [&]() {
        return CountSentOfType(manager, kJoinResponse) > answers_before;
    }));
    EXPECT_GT(CountSentOfType(sponsor, kJoinRequest), forwards_before)
        << "the manager answered the copy it heard on its first hop";
    EXPECT_TRUE(AdvanceTime(bound, bound, 15, 0, [&]() {
        return joiner.protocol->GetState() == ProtocolState::NORMAL_OPERATION;
    })) << "the joiner did not join with its first request";
    EXPECT_EQ(CountSentOfType(manager, kJoinResponse), answers_before + 1);
}

/**
 * @brief Section 13 test 22, section 8. A node in authenticated mode and a
 * plain network ignore each other and both report it. The node then creates
 * its own network. Lean: safe_mixed_accept_only_own_kind.
 */
TEST_F(AuthenticatedModeNetworkTests, PlainAndAuthenticatedNodesStayApart) {
    auto& plain_manager = CreateManagerNode("PlainManager", 0x1001);
    WatchEvents(plain_manager);
    auto& node =
        CreateAuthenticatedNode("Authenticated", 0x1002, NodeRole::AUTO);
    SetLinkStatus(plain_manager, node, true);

    StartUntilManager(plain_manager);
    ASSERT_TRUE(StartNode(node));
    EXPECT_FALSE(WaitUntilJoined(node, plain_manager));

    // The authenticated node made its own network next to the plain one
    EXPECT_EQ(node.protocol->GetState(), ProtocolState::NETWORK_MANAGER);
    EXPECT_NE(node.protocol->GetNetworkManager(), plain_manager.address);
    EXPECT_EQ(plain_manager.protocol->GetNetworkNodes().size(), 0u);

    const uint32_t more = GetSuperframeDuration(plain_manager) * 6;
    AdvanceTime(more, more, 15, 0, []() { return false; });

    // The two schedules keep their distance, so whether the plain manager
    // listens while the other network sends is a matter of where they
    // started. A beacon of the node's network is put into a slot in which
    // the plain manager listens.
    {
        using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
        int listen_slot =
            FirstSlotOfType(plain_manager, SlotType::DISCOVERY_RX);
        if (listen_slot < 0) {
            listen_slot = FirstSlotOfType(plain_manager, SlotType::CONTROL_RX);
        }
        ASSERT_GE(listen_slot, 0) << "the plain manager never listens";
        const std::vector<std::vector<uint8_t>> beacons = BeaconsOf(node);
        ASSERT_FALSE(beacons.empty());
        // The event comes after frames of the other kind in several
        // superframes in a row
        for (int superframe = 0; superframe < 5; ++superframe) {
            ASSERT_TRUE(WaitForSlotStart(plain_manager, listen_slot));
            Step(12);
            virtual_network_.TransmitMessage(node.address, beacons.back());
            Step(GetTimeOnAirOverhead(36) + 12);
        }
        Step(GetSuperframeDuration(plain_manager));
    }

    const security::SecurityStats node_stats =
        node.protocol->GetSecurityStats();
    EXPECT_GT(node_stats.rx_plain_dropped, 0u);
    EXPECT_EQ(node_stats.rx_accepted, 0u);
    EXPECT_EQ(CountEvents(node, SecurityEvent::kPlainNetworkOnChannel), 1u);

    const security::SecurityStats plain_stats =
        plain_manager.protocol->GetSecurityStats();
    EXPECT_GT(plain_stats.rx_protected_dropped, 0u);
    EXPECT_EQ(plain_stats.tx_sealed, 0u);
    EXPECT_EQ(
        CountEvents(plain_manager, SecurityEvent::kProtectedNetworkOnChannel),
        1u);
    EXPECT_EQ(plain_manager.protocol->GetSecurityMode(),
              security::SecurityMode::kDisabled);
}

/**
 * @brief Section 13 test 22, section 8.4. Two networks with different keys
 * stay apart and count each other's frames as failed checks.
 */
TEST_F(AuthenticatedModeNetworkTests, TwoKeysStayApart) {
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& stranger = CreateAuthenticatedNode("Stranger", 0x1002,
                                             NodeRole::NODE_ONLY, kOtherKey);
    SetLinkStatus(manager, stranger, true);

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(stranger));
    EXPECT_FALSE(WaitUntilJoined(stranger, manager));

    EXPECT_EQ(stranger.protocol->GetState(), ProtocolState::DISCOVERY);
    const security::SecurityStats stats = stranger.protocol->GetSecurityStats();
    EXPECT_GT(stats.rx_auth_failed, 0u);
    EXPECT_EQ(stats.fail_count, stats.rx_auth_failed);
    EXPECT_EQ(stats.rx_accepted, 0u);
    EXPECT_EQ(stats.tx_sealed, 0u);
    EXPECT_EQ(manager.protocol->GetNetworkNodes().size(), 0u);
}

/**
 * @brief Section 13 test 21. With the mode off a network forms as before:
 * no frame carries the protected bit and the tag code is never called.
 * Lean: safe_off_is_transparent.
 */
TEST_F(AuthenticatedModeNetworkTests, ModeOffRunsNoTagCode) {
    const uint32_t cmac_calls = security::FrameTagger::TotalCmacCalls();
    auto& manager = CreateManagerNode("Manager", 0x1001);
    auto& node = CreateNode("Node", 0x1002, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, node, true);

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(node));
    ASSERT_TRUE(WaitUntilJoined(node, manager));
    ExpectDelivery(node, manager);

    EXPECT_EQ(security::FrameTagger::TotalCmacCalls(), cmac_calls);
    for (const TestNode* each : {&manager, &node}) {
        const auto [tagged, plain] = CountSentFrames(*each);
        EXPECT_EQ(tagged, 0u) << each->name;
        EXPECT_GT(plain, 0u) << each->name;
        EXPECT_EQ(each->protocol->GetSecurityMode(),
                  security::SecurityMode::kDisabled);
        const security::SecurityStats stats =
            each->protocol->GetSecurityStats();
        EXPECT_EQ(stats.tx_sealed, 0u);
        EXPECT_EQ(stats.rx_accepted, 0u);
        EXPECT_EQ(stats.rx_protected_dropped, 0u);
    }
}

/**
 * @brief Section 10. The payload limit a node reports is 4 bytes lower in
 * authenticated mode. A payload at the limit is delivered in a frame that
 * is as long on the air as the longest plain frame, and one byte more is
 * refused. Lean: cost_max_payload.
 */
TEST_F(AuthenticatedModeNetworkTests, LargestPayloadFillsThePacket) {
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& node = CreateAuthenticatedNode("Node", 0x1002, NodeRole::NODE_ONLY);
    auto& plain = CreateNode("Plain", 0x1003, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, node, true);
    SetLinkStatus(manager, plain, false);
    SetLinkStatus(node, plain, false);

    const size_t limit = node.protocol->GetMaxDataPayloadSize();
    const size_t plain_limit = plain.protocol->GetMaxDataPayloadSize();
    ASSERT_GT(limit, 0u);
    EXPECT_EQ(limit + 4, plain_limit);

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(node));
    ASSERT_TRUE(WaitUntilJoined(node, manager));
    ExpectDelivery(node, manager);

    EXPECT_FALSE(
        SendMessage(node, manager, std::vector<uint8_t>(limit + 1, 0x5A)));
    manager.received_messages.clear();
    ASSERT_TRUE(SendMessage(node, manager, std::vector<uint8_t>(limit, 0x5A)));
    const uint32_t timeout = GetSuperframeDuration(node) * 6 + 2000;
    EXPECT_TRUE(AdvanceTime(timeout, timeout, 15, 0, [&]() {
        return HasReceivedMessageFrom(manager, node.address);
    }));

    size_t longest = 0;
    for (const auto& frame : virtual_network_.GetSentMessages(node.address)) {
        longest = std::max(longest, frame.size());
    }
    const size_t plain_overhead =
        BaseHeader::Size() + DataHeader::DataFieldsSize();
    EXPECT_EQ(longest, plain_overhead + plain_limit);
    EXPECT_EQ(longest, plain_overhead + limit + 4);
}

/**
 * @brief The reliable prefix of 6 bytes and the tag share the packet with
 * the payload. The largest reliable message fills the packet exactly, is
 * acknowledged, and one byte more is refused. A message for a destination
 * without a route is refused before any frame is made for it.
 */
TEST_F(AuthenticatedModeNetworkTests, LargestReliableMessageFillsThePacket) {
    using protocols::reliability::Outcome;
    using protocols::reliability::ReliablePrefix;
    constexpr AddressType kNobody = 0x1444;

    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& node = CreateAuthenticatedNode("Node", 0x1002, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, node, true);

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(node));
    ASSERT_TRUE(WaitUntilJoined(node, manager));
    ExpectDelivery(node, manager);

    ASSERT_EQ(ReliablePrefix::kSize, 6u);
    const size_t limit =
        node.protocol->GetMaxDataPayloadSize() - ReliablePrefix::kSize;
    const auto send_reliable = [&](AddressType destination, size_t size) {
        char addr_str[8];
        snprintf(addr_str, sizeof(addr_str), "0x%04X", node.address);
        GetRTOS().SetCurrentTaskNodeAddress(addr_str);
        const auto id = node.protocol->SendReliable(
            destination, std::vector<uint8_t>(size, 0x5A), 3);
        GetRTOS().SetCurrentTaskNodeAddress("0xFFFF");
        return id;
    };

    // No route: nothing is queued, sealed or reported
    const size_t reliable_before = CountSentOfType(node, 0x9B);
    EXPECT_EQ(send_reliable(kNobody, 8).source, 0u);
    EXPECT_FALSE(
        node.protocol->SendData(kNobody, std::vector<uint8_t>{0x01, 0x02}));
    EXPECT_EQ(send_reliable(manager.address, limit + 1).source, 0u);

    node.delivery_outcomes.clear();
    const auto id = send_reliable(manager.address, limit);
    ASSERT_EQ(id.source, node.address);
    const uint32_t timeout = GetSuperframeDuration(node) * 6 + 2000;
    ASSERT_TRUE(AdvanceTime(timeout, timeout, 15, 0, [&]() {
        return !node.delivery_outcomes.empty();
    })) << "the reliable message was not acknowledged";
    EXPECT_EQ(node.delivery_outcomes.front().outcome, Outcome::Delivered);
    EXPECT_EQ(node.delivery_outcomes.front().by, manager.address);

    // One tagged frame of the full packet size, and no frame for the
    // refused sends
    EXPECT_EQ(CountSentOfType(node, 0x9B), reliable_before + 1);
    EXPECT_EQ(CountSentOfType(node, 0x13), 0u);
    size_t longest = 0;
    for (const auto& frame : virtual_network_.GetSentMessages(node.address)) {
        if (frame.size() > 4 && frame[4] == 0x9B) {
            longest = std::max(longest, frame.size());
        }
    }
    // As long as the largest plain data frame of a node with the mode off
    EXPECT_EQ(longest, BaseHeader::Size() + DataHeader::DataFieldsSize() +
                           ReliablePrefix::kSize + limit + 4);
    EXPECT_EQ(longest, BaseHeader::Size() + DataHeader::DataFieldsSize() +
                           node.protocol->GetMaxDataPayloadSize() + 4);
    EXPECT_EQ(node.protocol->GetSecurityStats().rx_auth_failed, 0u);
    EXPECT_EQ(manager.protocol->GetSecurityStats().rx_auth_failed, 0u);
}

/**
 * @brief Rule S5, section 13 test 5 at the level of the protocol. A frame
 * that the node may not seal yet stays in the queue and leaves later, once.
 * Here three messages are queued while the node hears no beacon: more than
 * one superframe after the last beacon it followed, a member seals no data
 * frame. They leave when the beacons are back, once each and in their order.
 * Lean: safe_two_marks_seal_unique.
 */
TEST_F(AuthenticatedModeNetworkTests, FrameThatIsNotSealedStaysInTheQueue) {
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& node = CreateAuthenticatedNode("Node", 0x1002, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, node, true);

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(node));
    ASSERT_TRUE(WaitUntilJoined(node, manager));
    const uint32_t superframe = GetSuperframeDuration(node);
    const uint32_t ready_timeout = superframe * 6;
    ASSERT_TRUE(AdvanceTime(ready_timeout, ready_timeout, 15, 0, [&]() {
        return static_cast<bool>(node.protocol->IsReadyToSend(manager.address));
    }));

    // Two beacons are missed before the messages are queued
    SetLinkStatus(manager, node, false);
    AdvanceTime(superframe * 3, superframe * 3, 15, 0, []() { return false; });
    ASSERT_EQ(node.protocol->GetState(), ProtocolState::NORMAL_OPERATION);
    const size_t data_before = CountSentOfType(node, 0x99);
    const uint32_t refused_before =
        node.protocol->GetSecurityStats().tx_seal_refused;

    manager.received_messages.clear();
    ASSERT_TRUE(SendMessage(node, manager, {0x51, 0x01}));
    ASSERT_TRUE(SendMessage(node, manager, {0x51, 0x02}));
    ASSERT_TRUE(SendMessage(node, manager, {0x51, 0x03}));
    AdvanceTime(superframe, superframe, 15, 0, []() { return false; });
    EXPECT_EQ(CountSentOfType(node, 0x99), data_before)
        << "a data frame left while the node heard no beacon";
    EXPECT_GT(node.protocol->GetSecurityStats().tx_seal_refused,
              refused_before);
    ASSERT_EQ(node.protocol->GetState(), ProtocolState::NORMAL_OPERATION);

    SetLinkStatus(manager, node, true);
    const auto from_node = [&]() {
        std::vector<uint8_t> order;
        for (const auto& message : manager.received_messages) {
            const auto payload = message.GetPayload();
            if (message.GetSource() == node.address && payload.size() == 2 &&
                payload[0] == 0x51) {
                order.push_back(payload[1]);
            }
        }
        return order;
    };
    const uint32_t timeout = superframe * 10 + 2000;
    ASSERT_TRUE(AdvanceTime(timeout, timeout, 15, 0,
                            [&]() { return from_node().size() >= 3; }));

    // Every frame went out once, in the order it was queued
    const uint32_t more = superframe * 3;
    AdvanceTime(more, more, 15, 0, []() { return false; });
    EXPECT_EQ(from_node(), (std::vector<uint8_t>{0x01, 0x02, 0x03}));
    EXPECT_EQ(CountSentOfType(node, 0x99), data_before + 3);
}

/**
 * @brief Rule J5 with the wait after a join. A new member reports that it
 * is ready to send from its second beacon as a member. That is the
 * superframe of its floor, so the first message it queues then is sealed
 * and arrives within that superframe.
 */
TEST_F(AuthenticatedModeNetworkTests, ReadyToSendComesWithTheFloor) {
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& node = CreateAuthenticatedNode("Node", 0x1002, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, node, true);

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(node));
    ASSERT_TRUE(WaitUntilJoined(node, manager));
    EXPECT_FALSE(node.protocol->IsReadyToSend(manager.address));

    const uint32_t superframe = GetSuperframeDuration(node);
    const uint32_t ready_timeout = superframe * 4;
    ASSERT_TRUE(AdvanceTime(ready_timeout, ready_timeout, 15, 0, [&]() {
        return static_cast<bool>(node.protocol->IsReadyToSend(manager.address));
    }));

    const size_t data_before = CountSentOfType(node, 0x99);
    manager.received_messages.clear();
    ASSERT_TRUE(SendMessage(node, manager, {0x52, 0x01}));
    EXPECT_TRUE(AdvanceTime(superframe, superframe, 15, 0, [&]() {
        return HasReceivedMessageFrom(manager, node.address);
    })) << "the first message after IsReadyToSend() waited for the floor";
    EXPECT_EQ(CountSentOfType(node, 0x99), data_before + 1);
}

/**
 * @brief A manager that loses power starts a new network in a new term taken
 * from its flash record. Its member loses the old network, joins the new one
 * and data flows again. No beacon time is sent twice. Section 13 test 14.
 * Lean: safe_manager_time_unique.
 */
TEST_F(AuthenticatedModeNetworkTests, ManagerRestartStartsANewTerm) {
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& node = CreateAuthenticatedNode("Node", 0x1002, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, node, true);

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(node));
    ASSERT_TRUE(WaitUntilJoined(node, manager));
    ExpectDelivery(node, manager);
    // The first term of a manager with a new record lies at a random place
    const uint32_t first_term = manager.protocol->GetSecurityStats().terms_used;
    EXPECT_GT(first_term, 0u);

    ShutdownNode(manager);
    ASSERT_TRUE(BootNode(manager));
    WatchEvents(manager);
    const uint32_t timeout = GetDiscoveryTimeout(manager) * 2 + 500;
    ASSERT_TRUE(AdvanceTime(timeout, timeout, 15, 0, [&]() {
        return manager.protocol->GetState() == ProtocolState::NETWORK_MANAGER;
    }));
    EXPECT_EQ(manager.protocol->GetSecurityStats().terms_used, first_term + 1);

    // The member joins the network of the restarted manager
    const uint32_t rejoin_timeout =
        GetDiscoveryTimeout(node) * 4 + GetSuperframeDuration(manager) * 40;
    ASSERT_TRUE(AdvanceTime(rejoin_timeout, rejoin_timeout, 15, 0, [&]() {
        return node.protocol->GetState() == ProtocolState::NORMAL_OPERATION &&
               !manager.protocol->GetNetworkNodes().empty();
    })) << "node did not return";
    // A member exchanges data from the second superframe after its join
    const uint32_t settle = GetSuperframeDuration(manager) * 3;
    AdvanceTime(settle, settle, 15, 0, []() { return false; });
    ExpectDelivery(node, manager);
    ExpectDelivery(manager, node);
    EXPECT_EQ(node.protocol->GetSecurityStats().terms_used, first_term + 1);

    // No beacon time was sent twice
    std::vector<uint32_t> times;
    for (const auto& frame :
         virtual_network_.GetSentMessages(manager.address)) {
        if (frame.size() == 36 && frame[4] == 0xC9) {
            times.push_back(BeaconNetTime(frame));
        }
    }
    ASSERT_GT(times.size(), 4u);
    for (size_t i = 1; i < times.size(); ++i) {
        EXPECT_GT(times[i], times[i - 1]) << "beacon " << i;
    }
}

/**
 * @brief Section 13 tests 10 and 17 at the level of the protocol. Three
 * nodes that choose their role themselves form a network. The manager goes
 * away, one of the others wins the election with a sealed NM_CLAIM and
 * starts a new term, the third node follows it, and data crosses again.
 * Lean: tradeoff_window_one_blocks_election, safe_manager_time_unique.
 */
TEST_F(AuthenticatedModeNetworkTests, ElectionGivesANewManagerAndANewTerm) {
    auto& first = CreateAuthenticatedNode("First", 0x1001, NodeRole::AUTO);
    auto& second = CreateAuthenticatedNode("Second", 0x1002, NodeRole::AUTO);
    // The address part of the election backoff puts the two claims more
    // than two slots apart, whatever the jitter: the node that claims later
    // hears the first claim
    auto& third = CreateAuthenticatedNode("Third", 0x10F0, NodeRole::AUTO);
    SetLinkStatus(first, second, true);
    SetLinkStatus(first, third, true);
    SetLinkStatus(second, third, true);

    StartUntilManager(first);
    ASSERT_TRUE(StartNode(second));
    ASSERT_TRUE(WaitUntilJoined(second, first));
    ASSERT_TRUE(StartNode(third));
    ASSERT_TRUE(WaitUntilJoined(third, first));
    ExpectDelivery(second, third);
    const uint32_t first_term = first.protocol->GetSecurityStats().terms_used;
    EXPECT_EQ(second.protocol->GetSecurityStats().terms_used, first_term);

    // A node takes part in an election from the 17th superframe after its
    // join
    const uint32_t age = GetSuperframeDuration(first) * 20;
    AdvanceTime(age, age, 15, 0, []() { return false; });
    const size_t claims_before =
        CountSentOfType(second, 0xCF) + CountSentOfType(third, 0xCF);
    const uint32_t rejoins_before =
        second.protocol->GetSecurityStats().late_beacon_rejoins +
        third.protocol->GetSecurityStats().late_beacon_rejoins;

    ShutdownNode(first);
    const uint32_t timeout = GetSuperframeDuration(second) * 60;
    ASSERT_TRUE(AdvanceTime(timeout, timeout, 15, 0, [&]() {
        const auto second_state = second.protocol->GetState();
        const auto third_state = third.protocol->GetState();
        return (second_state == ProtocolState::NETWORK_MANAGER &&
                third_state == ProtocolState::NORMAL_OPERATION &&
                third.protocol->GetNetworkManager() == second.address) ||
               (third_state == ProtocolState::NETWORK_MANAGER &&
                second_state == ProtocolState::NORMAL_OPERATION &&
                second.protocol->GetNetworkManager() == third.address);
    })) << "no new manager with the other node as its member";

    TestNode& winner =
        second.protocol->GetState() == ProtocolState::NETWORK_MANAGER ? second
                                                                      : third;
    TestNode& member = &winner == &second ? third : second;

    // The claim went out sealed, and the winner runs a new term
    EXPECT_GT(CountSentOfType(second, 0xCF) + CountSentOfType(third, 0xCF),
              claims_before);
    EXPECT_EQ(CountSentOfType(second, 0x47) + CountSentOfType(third, 0x47), 0u);
    // The next term of the network, whatever random place the winner's
    // own record would give a network it creates
    EXPECT_EQ(winner.protocol->GetSecurityStats().terms_used, first_term + 1);
    EXPECT_EQ(second.protocol->GetSecurityStats().late_beacon_rejoins +
                  third.protocol->GetSecurityStats().late_beacon_rejoins,
              rejoins_before);

    const uint32_t settle = GetSuperframeDuration(winner) * 4;
    AdvanceTime(settle, settle, 15, 0, []() { return false; });
    ExpectDelivery(member, winner);
    ExpectDelivery(winner, member);
    EXPECT_EQ(member.protocol->GetSecurityStats().terms_used, first_term + 1);

    // Every frame the two heard from each other verified
    EXPECT_EQ(winner.protocol->GetSecurityStats().rx_auth_failed, 0u);
    EXPECT_EQ(member.protocol->GetSecurityStats().rx_auth_failed, 0u);
}

/**
 * @brief Rule T4 at the level of the protocol. A node that has no term left
 * under its key takes no part in an election: it sends no NM_CLAIM, so it
 * silences no node that could become the manager, and it joins the network
 * of the node that wins. It reports the missing term once.
 * Lean: safe_exhausted_node_refuses_role.
 */
TEST_F(AuthenticatedModeNetworkTests, NodeWithoutATermClaimsNothing) {
    auto& first = CreateAuthenticatedNode("First", 0x1001, NodeRole::AUTO);
    // The lower address gives the shorter election backoff: with a term
    // this node would claim first
    auto& spent = CreateAuthenticatedNode("Spent", 0x1002, NodeRole::AUTO);
    auto& third = CreateAuthenticatedNode("Third", 0x10F0, NodeRole::AUTO);
    SetLinkStatus(first, spent, true);
    SetLinkStatus(first, third, true);
    SetLinkStatus(spent, third, true);

    StartUntilManager(first);
    ASSERT_TRUE(StartNode(spent));
    ASSERT_TRUE(WaitUntilJoined(spent, first));
    ASSERT_TRUE(StartNode(third));
    ASSERT_TRUE(WaitUntilJoined(third, first));

    // The node restarts with a record that holds no further term
    ShutdownNode(spent);
    security::SecurityRecord record;
    ASSERT_TRUE(stores_[spent.address]->Load(record));
    record.reserved_term = security::kTermMax;
    ASSERT_TRUE(stores_[spent.address]->Store(record));
    ASSERT_TRUE(BootNode(spent));
    WatchEvents(spent);
    ASSERT_TRUE(WaitUntilJoined(spent, first, 20));

    const uint32_t age = GetSuperframeDuration(first) * 20;
    AdvanceTime(age, age, 15, 0, []() { return false; });
    const size_t claims_before = CountSentOfType(spent, 0xCF);

    ShutdownNode(first);
    const uint32_t timeout = GetSuperframeDuration(third) * 80;
    ASSERT_TRUE(AdvanceTime(timeout, timeout, 15, 0, [&]() {
        return third.protocol->GetState() == ProtocolState::NETWORK_MANAGER &&
               spent.protocol->GetState() == ProtocolState::NORMAL_OPERATION &&
               spent.protocol->GetNetworkManager() == third.address;
    })) << "the node with a term did not become the manager of both";

    EXPECT_EQ(CountSentOfType(spent, 0xCF), claims_before);
    EXPECT_EQ(CountEvents(spent, SecurityEvent::kTermSpaceExhausted), 1u);
    ExpectDelivery(spent, third);
}

/**
 * @brief Rules R2.3 and F5 at the level of the protocol. In a slot that
 * allows two tag checks a member checks two forged frames and drops the
 * third without a tag check. The count starts again with the next slot.
 */
TEST_F(AuthenticatedModeNetworkTests, ThirdForgedFrameOfASlotCostsNoTagCheck) {
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& node = CreateAuthenticatedNode("Node", 0x1002, NodeRole::NODE_ONLY);
    // A transmitter without the key that only the member hears
    auto& forger = CreateNode("Forger", 0x1009, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, node, true);
    SetLinkStatus(forger, node, true);
    SetLinkStatus(forger, manager, false);

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(node));
    ASSERT_TRUE(WaitUntilJoined(node, manager));
    ExpectDelivery(node, manager);

    // A slot in which the member listens for the manager's control frame
    const auto table = node.protocol->GetSlotTable();
    int listen_slot = -1;
    for (size_t i = 0; i < table.size(); ++i) {
        if (table[i].type == SlotType::CONTROL_RX) {
            listen_slot = static_cast<int>(i);
            break;
        }
    }
    ASSERT_GE(listen_slot, 0) << "the member has no control receive slot";

    // A DATA frame for the member with a tag that is not the right one
    const auto forged = [&](uint8_t salt) {
        std::vector<uint8_t> frame = {
            static_cast<uint8_t>(node.address & 0xFF),
            static_cast<uint8_t>(node.address >> 8),
            static_cast<uint8_t>(manager.address & 0xFF),
            static_cast<uint8_t>(manager.address >> 8),
            0x99,
            0x0A,
            static_cast<uint8_t>(node.address & 0xFF),
            static_cast<uint8_t>(node.address >> 8),
            0x05,
            salt,
            0x68,
            0x69,
            0xDE,
            0xAD,
            0xBE,
            salt};
        return frame;
    };
    const uint32_t airtime = GetTimeOnAirOverhead(16);
    const uint32_t gap = airtime + 6;
    ASSERT_GT(GetSlotDuration(node), 3 * gap + 20)
        << "three frames do not fit one slot";

    const auto step = [&](uint32_t ms) {
        AdvanceTime(ms, ms, ms, 0, []() { return false; });
    };
    const auto wait_for_slot_start = [&]() {
        const uint32_t limit = GetSuperframeDuration(node) * 2;
        uint32_t waited = 0;
        while (node.protocol->GetCurrentSlot() == listen_slot &&
               waited < limit) {
            step(2);
            waited += 2;
        }
        while (node.protocol->GetCurrentSlot() != listen_slot &&
               waited < limit) {
            step(2);
            waited += 2;
        }
        return node.protocol->GetCurrentSlot() == listen_slot;
    };

    // Only the forger is heard during the slot
    ASSERT_TRUE(wait_for_slot_start());
    SetLinkStatus(manager, node, false);
    security::SecurityStats before = node.protocol->GetSecurityStats();
    for (uint8_t i = 0; i < 3; ++i) {
        virtual_network_.TransmitMessage(forger.address, forged(i));
        step(gap);
    }
    ASSERT_EQ(node.protocol->GetCurrentSlot(), listen_slot)
        << "the frames ran into the next slot";
    step(10);
    SetLinkStatus(manager, node, true);
    security::SecurityStats after = node.protocol->GetSecurityStats();
    EXPECT_EQ(after.rx_auth_failed - before.rx_auth_failed, 2u);
    EXPECT_EQ(after.rx_check_cap - before.rx_check_cap, 1u);
    EXPECT_EQ(after.rx_accepted, before.rx_accepted);

    // The same slot of the next superframe allows two checks again
    ASSERT_TRUE(wait_for_slot_start());
    SetLinkStatus(manager, node, false);
    before = node.protocol->GetSecurityStats();
    virtual_network_.TransmitMessage(forger.address, forged(7));
    step(gap + 10);
    SetLinkStatus(manager, node, true);
    after = node.protocol->GetSecurityStats();
    EXPECT_EQ(after.rx_auth_failed - before.rx_auth_failed, 1u);
    EXPECT_EQ(after.rx_check_cap, before.rx_check_cap);

    // The member is still in its network
    ExpectDelivery(node, manager);
}

/**
 * @brief A beacon without a valid tag and a recorded beacon change nothing
 * on a member: not its clock, not the start of its superframe and not its
 * slot table. The forged beacon announces another superframe layout and a
 * later network time. The recorded one is a true beacon of the manager,
 * sent again in the middle of the superframe and in the sync slot of the
 * next one.
 */
TEST_F(AuthenticatedModeNetworkTests, ForgedAndRecordedBeaconsMoveNothing) {
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& node = CreateAuthenticatedNode("Node", 0x1002, NodeRole::NODE_ONLY);
    // A transmitter without the key that only the member hears
    auto& forger = CreateNode("Forger", 0x1009, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, node, true);
    SetLinkStatus(forger, node, true);
    SetLinkStatus(forger, manager, false);

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(node));
    ASSERT_TRUE(WaitUntilJoined(node, manager));
    ExpectDelivery(node, manager);

    const auto step = [&](uint32_t ms) {
        AdvanceTime(ms, ms, ms, 0, []() { return false; });
    };
    const auto wait_for_slot = [&](uint16_t slot) {
        const uint32_t limit = GetSuperframeDuration(node) * 2;
        uint32_t waited = 0;
        while (node.protocol->GetCurrentSlot() == slot && waited < limit) {
            step(2);
            waited += 2;
        }
        while (node.protocol->GetCurrentSlot() != slot && waited < limit) {
            step(2);
            waited += 2;
        }
        return node.protocol->GetCurrentSlot() == slot;
    };
    const auto last_beacon = [&]() {
        std::vector<uint8_t> beacon;
        for (const auto& frame :
             virtual_network_.GetSentMessages(manager.address)) {
            if (frame.size() == 36 && frame[4] == 0xC9) {
                beacon = frame;
            }
        }
        return beacon;
    };
    const auto layout = [&]() {
        std::vector<std::pair<uint16_t, int>> slots;
        for (const auto& slot : node.protocol->GetSlotTable()) {
            slots.emplace_back(slot.slot_number, static_cast<int>(slot.type));
        }
        return slots;
    };
    auto* superframe = node.protocol->GetSuperframeServiceForTest();
    ASSERT_NE(superframe, nullptr);
    const uint16_t total_slots = superframe->GetTotalSlots();

    // A slot after the sync slots in which the member listens, in a
    // superframe in which it followed the beacon
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
    int listen_slot = -1;
    {
        const auto table = node.protocol->GetSlotTable();
        for (size_t i = 0; i < table.size(); ++i) {
            if (table[i].type == SlotType::CONTROL_RX) {
                listen_slot = static_cast<int>(i);
                break;
            }
        }
    }
    ASSERT_GE(listen_slot, 0) << "the member has no control receive slot";
    ASSERT_TRUE(wait_for_slot(static_cast<uint16_t>(listen_slot)));
    SetLinkStatus(manager, node, false);
    const std::vector<uint8_t> recorded = last_beacon();
    ASSERT_EQ(recorded.size(), 36u);
    const auto slots_before = layout();
    const uint32_t start_before = superframe->GetSlotStartTime(0);
    const uint32_t slot_ms_before = GetSlotDuration(node);
    security::SecurityStats before = node.protocol->GetSecurityStats();

    // Forged: other bytes where the encrypted slot count, slot duration
    // and network time are
    std::vector<uint8_t> forged = recorded;
    forged[10] = static_cast<uint8_t>(forged[10] ^ 0x01);
    forged[12] = static_cast<uint8_t>(forged[12] + 40);
    forged[24] = static_cast<uint8_t>(forged[24] + 1);
    const uint32_t gap = GetTimeOnAirOverhead(36) + 6;
    virtual_network_.TransmitMessage(forger.address, forged);
    step(gap);
    security::SecurityStats after = node.protocol->GetSecurityStats();
    EXPECT_EQ(after.rx_auth_failed - before.rx_auth_failed, 1u);
    EXPECT_EQ(after.rx_accepted, before.rx_accepted);
    virtual_network_.TransmitMessage(forger.address, recorded);
    step(gap + 10);
    SetLinkStatus(manager, node, true);

    EXPECT_EQ(superframe->GetSlotStartTime(0), start_before);
    EXPECT_EQ(superframe->GetTotalSlots(), total_slots);
    EXPECT_EQ(GetSlotDuration(node), slot_ms_before);
    EXPECT_EQ(layout(), slots_before);
    EXPECT_EQ(node.protocol->GetState(), ProtocolState::NORMAL_OPERATION);

    // The recorded beacon in the sync slot of the next superframe, while
    // the true one does not reach the member
    ASSERT_TRUE(wait_for_slot(static_cast<uint16_t>(total_slots - 1)));
    SetLinkStatus(manager, node, false);
    ASSERT_TRUE(wait_for_slot(0));
    const uint32_t next_start = superframe->GetSlotStartTime(0);
    step(GetSlotDuration(node) / 4);
    virtual_network_.TransmitMessage(forger.address, recorded);
    step(gap + 10);
    EXPECT_FALSE(
        node.protocol->GetNetworkServiceForTest()->ReceivedSyncBeaconWithin(0));
    EXPECT_EQ(superframe->GetSlotStartTime(0), next_start);
    EXPECT_EQ(layout(), slots_before);
    SetLinkStatus(manager, node, true);

    // The member is still in its network
    ExpectDelivery(node, manager);
    EXPECT_EQ(layout(), slots_before);
}

/**
 * @brief Rule B7 over two hops. Manager, relay and leaf in a line. A
 * transmitter without the key hears the manager and is heard by the leaf.
 * It sends the manager's beacon of every superframe to the leaf twice,
 * before the relay forwards it: a beacon the leaf has not seen yet, with a
 * valid tag, at a time no schedule allows. Each superframe that is one
 * late beacon, however often it is heard, and the relay's true copy ends
 * the row. The leaf stays in its network and data crosses both hops.
 * Lean: not modelled.
 */
TEST_F(AuthenticatedModeNetworkTests, RepeatedBeaconOfTheManagerKeepsTheLeaf) {
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& relay = CreateAuthenticatedNode("Relay", 0x1002, NodeRole::NODE_ONLY);
    auto& leaf = CreateAuthenticatedNode("Leaf", 0x1003, NodeRole::NODE_ONLY);
    auto& repeater = CreateNode("Repeater", 0x1009, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, relay, true);
    SetLinkStatus(relay, leaf, true);
    SetLinkStatus(manager, leaf, false);
    SetLinkStatus(repeater, leaf, true);
    SetLinkStatus(repeater, manager, false);
    SetLinkStatus(repeater, relay, false);

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(relay));
    ASSERT_TRUE(WaitUntilJoined(relay, manager)) << "relay did not join";
    ASSERT_TRUE(StartNode(leaf));
    ASSERT_TRUE(WaitUntilJoined(leaf, manager, 6)) << "leaf did not join";
    ExpectDelivery(leaf, manager);
    Step(GetSuperframeDuration(manager) * 3);
    ASSERT_EQ(leaf.protocol->GetState(), ProtocolState::NORMAL_OPERATION);

    const security::SecurityStats before = leaf.protocol->GetSecurityStats();
    constexpr int kRounds = 8;
    for (int round = 0; round < kRounds; ++round) {
        SCOPED_TRACE(round);
        ASSERT_TRUE(RepeatNextBeacon(manager, repeater, 2));
        ASSERT_EQ(leaf.protocol->GetState(), ProtocolState::NORMAL_OPERATION);
    }
    Step(GetSuperframeDuration(manager));
    const security::SecurityStats after = leaf.protocol->GetSecurityStats();
    EXPECT_EQ(leaf.protocol->GetState(), ProtocolState::NORMAL_OPERATION);
    EXPECT_EQ(after.late_beacon_rejoins, before.late_beacon_rejoins);
    EXPECT_EQ(CountEvents(leaf, SecurityEvent::kBeaconsTooLate), 0u);
    // The copies reached the leaf and were judged: one late beacon for
    // each superframe, not two
    EXPECT_GE(after.beacon_late - before.beacon_late,
              static_cast<uint32_t>(kRounds - 1));
    EXPECT_LE(after.beacon_late - before.beacon_late,
              static_cast<uint32_t>(kRounds));
    EXPECT_EQ(after.rx_auth_failed, before.rx_auth_failed);

    // The leaf still takes the true frames of its network
    ExpectDelivery(leaf, manager);
    ExpectDelivery(manager, leaf);
}

/**
 * @brief The same transmitter for 120 superframes, against a leaf that may
 * become manager. The leaf is in normal operation in every one of them,
 * under its manager, and claims no network.
 * Lean: not modelled.
 */
TEST_F(AuthenticatedModeNetworkTests, RepeatedBeaconsForManySuperframes) {
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& relay = CreateAuthenticatedNode("Relay", 0x1002, NodeRole::NODE_ONLY);
    auto& leaf = CreateAuthenticatedNode("Leaf", 0x1003, NodeRole::AUTO);
    auto& repeater = CreateNode("Repeater", 0x1009, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, relay, true);
    SetLinkStatus(relay, leaf, true);
    SetLinkStatus(manager, leaf, false);
    SetLinkStatus(repeater, leaf, true);
    SetLinkStatus(repeater, manager, false);
    SetLinkStatus(repeater, relay, false);

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(relay));
    ASSERT_TRUE(WaitUntilJoined(relay, manager)) << "relay did not join";
    ASSERT_TRUE(StartNode(leaf));
    ASSERT_TRUE(WaitUntilJoined(leaf, manager, 6)) << "leaf did not join";
    ExpectDelivery(leaf, manager);
    Step(GetSuperframeDuration(manager) * 3);
    ASSERT_EQ(leaf.protocol->GetState(), ProtocolState::NORMAL_OPERATION);

    const security::SecurityStats before = leaf.protocol->GetSecurityStats();
    constexpr int kRounds = 120;
    int normal = 0;
    for (int round = 0; round < kRounds; ++round) {
        ASSERT_TRUE(RepeatNextBeacon(manager, repeater, 2));
        // Look at the leaf in the middle of the superframe
        Step(GetSuperframeDuration(manager) / 2);
        if (leaf.protocol->GetState() == ProtocolState::NORMAL_OPERATION &&
            leaf.protocol->GetNetworkManager() == manager.address) {
            ++normal;
        }
    }
    const security::SecurityStats after = leaf.protocol->GetSecurityStats();
    EXPECT_EQ(normal, kRounds);
    EXPECT_EQ(after.late_beacon_rejoins, before.late_beacon_rejoins);
    EXPECT_GT(after.beacon_late, before.beacon_late);
    EXPECT_EQ(CountSentOfType(leaf, 0xCF), 0u);
    EXPECT_EQ(relay.protocol->GetSecurityStats().join_no_challenge, 0u);
    ExpectDelivery(leaf, manager);
}

/**
 * @brief A node that is in no network yet, behind a relay, with the same
 * transmitter at its side from the start. The first beacon it hears is the
 * repeated one of the manager, which names a sender the node cannot reach.
 * A round through that sender gets no answer. The node then passes its
 * beacons over, asks the relay, and joins.
 * Lean: not modelled.
 */
TEST_F(AuthenticatedModeNetworkTests, JoinerBesideARepeaterStillJoins) {
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& relay = CreateAuthenticatedNode("Relay", 0x1002, NodeRole::NODE_ONLY);
    auto& leaf = CreateAuthenticatedNode("Leaf", 0x1003, NodeRole::NODE_ONLY);
    auto& repeater = CreateNode("Repeater", 0x1009, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, relay, true);
    SetLinkStatus(relay, leaf, true);
    SetLinkStatus(manager, leaf, false);
    SetLinkStatus(repeater, leaf, true);
    SetLinkStatus(repeater, manager, false);
    SetLinkStatus(repeater, relay, false);

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(relay));
    ASSERT_TRUE(WaitUntilJoined(relay, manager)) << "relay did not join";
    Step(GetSuperframeDuration(manager) * 3);

    ASSERT_TRUE(StartNode(leaf));
    constexpr int kRounds = 90;
    int joined_after = -1;
    for (int round = 0; round < kRounds && joined_after < 0; ++round) {
        ASSERT_TRUE(RepeatNextBeacon(manager, repeater, 1));
        Step(GetSuperframeDuration(manager) / 2);
        if (leaf.protocol->GetState() == ProtocolState::NORMAL_OPERATION &&
            leaf.protocol->GetNetworkManager() == manager.address) {
            joined_after = round;
        }
    }
    std::cout << "[ JOINER   ] leaf joined after " << joined_after
              << " superframes beside the repeater" << std::endl;
    ASSERT_GE(joined_after, 0) << "the leaf never joined";
    // And it stays, with the repeater still at work
    for (int round = 0; round < 10; ++round) {
        ASSERT_TRUE(RepeatNextBeacon(manager, repeater, 1));
        ASSERT_EQ(leaf.protocol->GetState(), ProtocolState::NORMAL_OPERATION);
    }
    ExpectDelivery(leaf, manager);
}

/**
 * @brief Section 5.1 at the level of the protocol. A manager whose store is
 * empty takes a boot number and a first term from the random source of the
 * platform. The same node with its store erased starts at other places, so
 * the frames of its first life are not those of its second.
 * Lean: not modelled.
 */
TEST_F(AuthenticatedModeNetworkTests, ErasedStoreStartsAtOtherPlaces) {
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    StartUntilManager(manager);
    security::SecurityRecord first;
    ASSERT_TRUE(stores_[manager.address]->Load(first));
    const uint32_t first_term = manager.protocol->GetSecurityStats().terms_used;
    EXPECT_EQ(first.reserved_term, first_term);
    EXPECT_GT(first_term, 1u);
    EXPECT_LE(first_term, (security::kTermMax >> 1) + 1);
    EXPECT_GT(first.boot_number, 0u);
    EXPECT_LE(first.boot_number, 0x007FFFFFu);
    Step(GetSuperframeDuration(manager) * 2);
    const std::vector<std::vector<uint8_t>> first_beacons = BeaconsOf(manager);
    ASSERT_FALSE(first_beacons.empty());

    // The store loses its record, as after an erase of the flash
    ShutdownNode(manager);
    *stores_[manager.address] = security::MemorySecurityStore();
    ASSERT_TRUE(BootNode(manager));
    WatchEvents(manager);
    const uint32_t timeout = GetDiscoveryTimeout(manager) * 2 + 500;
    ASSERT_TRUE(AdvanceTime(timeout, timeout, 15, 0, [&]() {
        return manager.protocol->GetState() == ProtocolState::NETWORK_MANAGER;
    }));
    security::SecurityRecord second;
    ASSERT_TRUE(stores_[manager.address]->Load(second));
    EXPECT_NE(second.reserved_term, first.reserved_term);
    EXPECT_NE(second.boot_number, first.boot_number);
    Step(GetSuperframeDuration(manager) * 2);
    // No beacon of the second life carries a network time of the first
    std::set<uint32_t> first_times;
    const auto time_of = [](const std::vector<uint8_t>& frame) {
        return BeaconNetTime(frame);
    };
    for (const auto& frame : first_beacons) {
        first_times.insert(time_of(frame));
    }
    const std::vector<std::vector<uint8_t>> all = BeaconsOf(manager);
    ASSERT_GT(all.size(), first_beacons.size());
    for (size_t i = first_beacons.size(); i < all.size(); ++i) {
        EXPECT_EQ(first_times.count(time_of(all[i])), 0u) << i;
    }
}

/**
 * @brief Rule B8, the sponsor table, in a network. Five nodes join at the
 * same time. Four of them hear the manager and ask it. The relay hears all
 * four requests, which name another sponsor. The fifth node hears only the
 * relay, and its request is the one the relay keeps: the answer leaves the
 * relay with the timing proof and the node joins.
 * Lean: not modelled.
 */
TEST_F(AuthenticatedModeNetworkTests,
       OverheardRequestsDoNotCostTheSponsorItsOwn) {
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& relay = CreateAuthenticatedNode("Relay", 0x1002, NodeRole::NODE_ONLY);
    auto& leaf = CreateAuthenticatedNode("Leaf", 0x1003, NodeRole::NODE_ONLY);
    std::vector<TestNode*> crowd;
    for (uint16_t i = 0; i < 4; ++i) {
        crowd.push_back(&CreateAuthenticatedNode(
            "Crowd" + std::to_string(i), static_cast<AddressType>(0x1010 + i),
            NodeRole::NODE_ONLY));
    }
    SetLinkStatus(manager, relay, true);
    SetLinkStatus(relay, leaf, true);
    SetLinkStatus(manager, leaf, false);
    for (TestNode* node : crowd) {
        SetLinkStatus(manager, *node, true);
        SetLinkStatus(relay, *node, true);
        SetLinkStatus(leaf, *node, false);
        for (TestNode* other : crowd) {
            if (other != node) {
                SetLinkStatus(*node, *other, true);
            }
        }
    }

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(relay));
    ASSERT_TRUE(WaitUntilJoined(relay, manager)) << "relay did not join";
    Step(GetSuperframeDuration(manager) * 3);

    ASSERT_TRUE(StartNode(leaf));
    for (TestNode* node : crowd) {
        ASSERT_TRUE(StartNode(*node));
    }
    const uint32_t timeout = GetSuperframeDuration(manager) * 80;
    EXPECT_TRUE(AdvanceTime(timeout, timeout, 15, 0, [&]() {
        const auto joined = [&](const TestNode& node) {
            return node.protocol->GetState() ==
                       ProtocolState::NORMAL_OPERATION &&
                   node.protocol->GetNetworkManager() == manager.address;
        };
        return joined(leaf) &&
               std::all_of(crowd.begin(), crowd.end(),
                           [&](TestNode* node) { return joined(*node); });
    })) << "not every node joined";
    // No answer left the relay or the manager without its timing proof
    EXPECT_EQ(relay.protocol->GetSecurityStats().join_no_challenge, 0u);
    EXPECT_EQ(manager.protocol->GetSecurityStats().join_no_challenge, 0u);
    EXPECT_EQ(leaf.protocol->GetSecurityStats().timing_proof_refused, 0u);
}

/**
 * @brief The two properties every later change of the send and receive
 * paths must keep, checked on the radio and at the application only.
 *
 * First: every frame a node with a key puts on the air is a tagged one.
 * The frame types seen include beacon, routing table, join request, join
 * response and data, so no path to the radio goes around the seal.
 */
TEST_F(AuthenticatedModeNetworkTests, GuardEveryFrameOfAKeyedNodeIsTagged) {
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& relay = CreateAuthenticatedNode("Relay", 0x1002, NodeRole::NODE_ONLY);
    auto& leaf = CreateAuthenticatedNode("Leaf", 0x1003, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, relay, true);
    SetLinkStatus(relay, leaf, true);
    SetLinkStatus(manager, leaf, false);

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(relay));
    ASSERT_TRUE(WaitUntilJoined(relay, manager)) << "relay did not join";
    ASSERT_TRUE(StartNode(leaf));
    ASSERT_TRUE(WaitUntilJoined(leaf, manager, 6)) << "leaf did not join";
    ExpectDelivery(leaf, manager);
    ExpectDelivery(manager, leaf);
    Step(GetSuperframeDuration(manager) * 4);

    std::set<uint8_t> types;
    for (const TestNode* node : {&manager, &relay, &leaf}) {
        size_t frames = 0;
        for (const auto& frame :
             virtual_network_.GetSentMessages(node->address)) {
            ++frames;
            // Header of 6 bytes and at least the 4-byte tag
            ASSERT_GE(frame.size(), 10u) << node->name;
            ASSERT_EQ(frame[4] & 0x88, 0x88)
                << node->name
                << " sent a frame without a tag or not encrypted, type 0x"
                << std::hex << static_cast<int>(frame[4]);
            // The size field counts the tag
            ASSERT_EQ(frame.size(), 6u + frame[5]) << node->name;
            ASSERT_GE(frame[5], frame[4] == 0xC9 ? 8 : 4) << node->name;
            types.insert(frame[4] & 0x77);
        }
        EXPECT_GT(frames, 10u) << node->name;
    }
    for (const uint8_t type : {0x41, 0x42, 0x43}) {
        EXPECT_EQ(types.count(type), 1u)
            << "no frame of type 0x" << std::hex << static_cast<int>(type);
    }
    // Data and routing frames
    EXPECT_GE(types.size(), 5u);
    // What a node took from the air verified: a seal the receiver cannot
    // check would show here
    for (const TestNode* node : {&manager, &relay, &leaf}) {
        const security::SecurityStats stats =
            node->protocol->GetSecurityStats();
        EXPECT_GT(stats.rx_accepted, 10u) << node->name;
        EXPECT_EQ(stats.rx_auth_failed, 0u) << node->name;
    }
}

/**
 * @brief Second: no frame without a valid tag reaches the services of a
 * node with a key. A transmitter without the key sends well-formed data,
 * routing and join frames to a member while it listens, each once in plain,
 * once with the layout of the mode and a wrong tag, and once with a tag and
 * without the encryption bit. The application gets no data, the routing
 * table gets no route, no join request is passed on and none is answered.
 */
TEST_F(AuthenticatedModeNetworkTests, GuardNoFrameWithoutAValidTagIsUsed) {
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& node = CreateAuthenticatedNode("Node", 0x1002, NodeRole::NODE_ONLY);
    auto& forger = CreateNode("Forger", 0x1009, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, node, true);
    SetLinkStatus(forger, node, true);
    SetLinkStatus(forger, manager, false);

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(node));
    ASSERT_TRUE(WaitUntilJoined(node, manager));
    ExpectDelivery(node, manager);
    ExpectDelivery(manager, node);
    Step(GetSuperframeDuration(manager) * 2);

    // Frames a plain node would take: data from the manager, a routing
    // table of the forger that offers a route to a new node, and a join
    // request that names the member as sponsor
    std::vector<std::vector<uint8_t>> plain_frames;
    auto data = DataMessage::Create(node.address, manager.address, node.address,
                                    {0xF0, 0x0D, 0xF0, 0x0D});
    ASSERT_TRUE(data.has_value());
    plain_frames.push_back(*data->ToBaseMessage().Serialize());
    auto forged_origin = DataMessage::Create(node.address, forger.address,
                                             node.address, {0xBA, 0xD0});
    ASSERT_TRUE(forged_origin.has_value());
    plain_frames.push_back(*forged_origin->ToBaseMessage().Serialize());
    auto routes =
        RoutingTableMessage::Create(0xFFFF, forger.address, manager.address, 1,
                                    {RoutingTableEntry(0x1077, 1, 255, 1)});
    ASSERT_TRUE(routes.has_value());
    plain_frames.push_back(*routes->ToBaseMessage().Serialize());
    auto request = JoinRequestMessage::Create(
        manager.address, forger.address, 1, {}, node.address, node.address);
    ASSERT_TRUE(request.has_value());
    plain_frames.push_back(*request->ToBaseMessage().Serialize());

    std::vector<std::vector<uint8_t>> frames;
    for (const auto& plain : plain_frames) {
        ASSERT_GT(plain.size(), 6u);
        ASSERT_EQ(plain[4] & 0x80, 0);
        frames.push_back(plain);
        frames.push_back(WithWrongTag(plain));
        frames.push_back(WithTagOnlyLayout(plain));
    }

    const int listen_slot = FirstSlotOfType(node, SlotType::CONTROL_RX);
    ASSERT_GE(listen_slot, 0) << "the member has no control receive slot";
    const size_t requests_before = CountSentOfType(node, 0xCA);
    const size_t answers_before =
        CountSentOfType(node, 0xCB) + CountSentOfType(manager, 0xCB);
    node.received_messages.clear();
    const security::SecurityStats before = node.protocol->GetSecurityStats();

    // One frame in each listening slot, with only the forger in range
    for (const auto& frame : frames) {
        ASSERT_TRUE(WaitForSlotStart(node, listen_slot));
        SetLinkStatus(manager, node, false);
        const uint32_t accepted = node.protocol->GetSecurityStats().rx_accepted;
        Step(12);
        virtual_network_.TransmitMessage(forger.address, frame);
        Step(GetTimeOnAirOverhead(static_cast<uint8_t>(frame.size())) + 12);
        ASSERT_EQ(node.protocol->GetCurrentSlot(), listen_slot)
            << "the frame ran into the next slot";
        EXPECT_EQ(node.protocol->GetSecurityStats().rx_accepted, accepted);
        SetLinkStatus(manager, node, true);
    }
    Step(GetSuperframeDuration(manager) * 3);

    // Nothing of it was used
    EXPECT_TRUE(node.received_messages.empty())
        << "the application got data that carried no valid tag";
    EXPECT_FALSE(node.protocol->IsReadyToSend(0x1077));
    EXPECT_FALSE(node.protocol->IsReadyToSend(forger.address));
    for (const auto& route : node.protocol->GetNetworkNodes()) {
        EXPECT_NE(route.GetAddress(), 0x1077);
        EXPECT_NE(route.GetAddress(), forger.address);
    }
    for (const auto& route : manager.protocol->GetNetworkNodes()) {
        EXPECT_NE(route.GetAddress(), 0x1077);
        EXPECT_NE(route.GetAddress(), forger.address);
    }
    EXPECT_EQ(CountSentOfType(node, 0xCA), requests_before);
    EXPECT_EQ(CountSentOfType(node, 0xCB) + CountSentOfType(manager, 0xCB),
              answers_before);
    const security::SecurityStats after = node.protocol->GetSecurityStats();
    // Each of the four plain frames was counted as dropped. Each of the
    // four in the layout of the mode was refused, at the tag check or
    // before it. Each of the four with a tag and without the encryption bit
    // was refused by its type byte.
    EXPECT_EQ(after.rx_plain_dropped - before.rx_plain_dropped, 4u);
    EXPECT_GE(after.rx_auth_failed - before.rx_auth_failed, 1u);
    EXPECT_GE(after.rx_malformed - before.rx_malformed, 4u);
    EXPECT_EQ((after.rx_auth_failed - before.rx_auth_failed) +
                  (after.rx_gate_refused - before.rx_gate_refused) +
                  (after.rx_malformed - before.rx_malformed),
              8u);

    // The member still works with its manager
    ExpectDelivery(node, manager);
    ExpectDelivery(manager, node);
}

/**
 * @brief Third: nothing a listener could read leaves a node with a key.
 * Four nodes in a line send application data of every kind over three
 * hops: a message to one node (twice, with the same bytes), a broadcast, a
 * reliable message and a group message. Every frame any of them sent is
 * searched for the payloads, for the addresses in the header and, in the
 * beacons, for the network id and the manager. The frames of the same
 * message on the three hops, and of the same payload sent twice, share no
 * bytes. The log of the run holds none of the payloads. Lean: not
 * modelled.
 */
TEST_F(AuthenticatedModeNetworkTests, GuardNoReadableContentLeavesAKeyedNode) {
    constexpr AddressType kGroup = 0x8001;
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& near = CreateAuthenticatedNode("Near", 0x1002, NodeRole::NODE_ONLY);
    auto& far = CreateAuthenticatedNode("Far", 0x1003, NodeRole::NODE_ONLY);
    auto& leaf = CreateAuthenticatedNode("Leaf", 0x1004, NodeRole::NODE_ONLY);
    const std::vector<TestNode*> all = {&manager, &near, &far, &leaf};
    for (TestNode* first : all) {
        for (TestNode* second : all) {
            if (first->address < second->address) {
                SetLinkStatus(*first, *second,
                              second->address - first->address == 1);
            }
        }
    }
    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(near));
    ASSERT_TRUE(WaitUntilJoined(near, manager)) << "near did not join";
    ASSERT_TRUE(StartNode(far));
    ASSERT_TRUE(WaitUntilJoined(far, manager, 6)) << "far did not join";
    ASSERT_TRUE(StartNode(leaf));
    ASSERT_TRUE(WaitUntilJoined(leaf, manager, 12)) << "leaf did not join";
    // Routes over three hops take some superframes
    const uint32_t routes_timeout = GetSuperframeDuration(manager) * 30;
    ASSERT_TRUE(AdvanceTime(
        routes_timeout, routes_timeout, 15, 0,
        [&]() {
            return static_cast<bool>(
                       leaf.protocol->IsReadyToSend(manager.address)) &&
                   static_cast<bool>(
                       manager.protocol->IsReadyToSend(leaf.address));
        }))
        << "leaf to manager: "
        << leaf.protocol->IsReadyToSend(manager.address).GetErrorMessage()
        << ", manager to leaf: "
        << manager.protocol->IsReadyToSend(leaf.address).GetErrorMessage();
    ExpectDelivery(leaf, manager);
    ExpectDelivery(manager, leaf);

    const std::vector<uint8_t> to_one = {0x7B, 0x1E, 0xD4, 0x53, 0xA9, 0x0C,
                                         0xE7, 0x62, 0x38, 0xBF, 0x95, 0x4A};
    const std::vector<uint8_t> to_all = {0xC6, 0x2F, 0x81, 0xDA, 0x17, 0x6E,
                                         0xB3, 0x09, 0xF4, 0x5D, 0xA2, 0x7C};
    const std::vector<uint8_t> reliable = {0x39, 0xE2, 0x8D, 0x46, 0xFB, 0x10,
                                           0x65, 0xCE, 0x97, 0x2A, 0xD1, 0x7F};
    const std::vector<uint8_t> to_group = {0x84, 0x3D, 0xF6, 0x1B, 0xC0, 0x59,
                                           0xAE, 0x72, 0x07, 0xEB, 0x90, 0x35};
    const uint32_t timeout = GetSuperframeDuration(manager) * 10 + 2000;
    const auto wait_for = [&](const TestNode& to, const TestNode& from,
                              const std::vector<uint8_t>& payload) {
        return AdvanceTime(timeout, timeout, 15, 0, [&]() {
            return GotPayload(to, from.address, payload);
        });
    };

    // To one node over three hops, twice with the same bytes
    for (int round = 0; round < 2; ++round) {
        manager.received_messages.clear();
        ASSERT_TRUE(SendMessage(leaf, manager, to_one));
        ASSERT_TRUE(wait_for(manager, leaf, to_one)) << "round " << round;
    }
    // A broadcast, heard by the neighbour
    far.received_messages.clear();
    ASSERT_TRUE(
        SendAs(leaf, [&]() { return leaf.protocol->SendBroadcast(to_all); }));
    EXPECT_TRUE(wait_for(far, leaf, to_all)) << "broadcast";
    // A reliable message over three hops
    manager.received_messages.clear();
    leaf.delivery_outcomes.clear();
    ASSERT_EQ(SendAs(leaf,
                     [&]() {
                         return leaf.protocol->SendReliable(manager.address,
                                                            reliable, 3);
                     })
                  .source,
              leaf.address);
    EXPECT_TRUE(wait_for(manager, leaf, reliable)) << "reliable";
    AdvanceTime(timeout, timeout, 15, 0,
                [&]() { return !leaf.delivery_outcomes.empty(); });
    // A group message to a member three hops away
    ASSERT_TRUE(
        SendAs(manager, [&]() { return manager.protocol->JoinGroup(kGroup); }));
    Step(GetSuperframeDuration(manager) * 4);
    manager.received_messages.clear();
    ASSERT_TRUE(SendAs(
        leaf, [&]() { return leaf.protocol->SendGroup(kGroup, to_group); }));
    EXPECT_TRUE(wait_for(manager, leaf, to_group)) << "group";
    Step(GetSuperframeDuration(manager) * 2);

    // Every frame on the air
    const std::vector<const std::vector<uint8_t>*> payloads = {
        &to_one, &to_all, &reliable, &to_group};
    const std::set<uint16_t> addresses = {0x1001, 0x1002, 0x1003,
                                          0x1004, 0xFFFF, kGroup};
    std::set<uint8_t> types;
    size_t frames = 0;
    size_t header_looks_plain = 0;
    size_t beacons = 0;
    size_t beacon_looks_plain = 0;
    for (const TestNode* node : all) {
        for (const auto& frame :
             virtual_network_.GetSentMessages(node->address)) {
            ++frames;
            ASSERT_GE(frame.size(), 10u) << node->name;
            ASSERT_EQ(frame[4] & 0x88, 0x88)
                << node->name << " sent a frame that is not encrypted";
            types.insert(frame[4]);
            for (const auto* payload : payloads) {
                for (size_t at = 0; at + 4 <= payload->size(); ++at) {
                    ASSERT_EQ(std::search(frame.begin(), frame.end(),
                                          payload->begin() + at,
                                          payload->begin() + at + 4),
                              frame.end())
                        << node->name << " sent payload bytes in clear, type 0x"
                        << std::hex << static_cast<int>(frame[4]);
                }
            }
            const uint16_t destination =
                static_cast<uint16_t>(frame[0] | (frame[1] << 8));
            const uint16_t source =
                static_cast<uint16_t>(frame[2] | (frame[3] << 8));
            if (addresses.count(destination) != 0 ||
                addresses.count(source) != 0) {
                ++header_looks_plain;
            }
            if (frame[4] == 0xC9 && frame.size() == 36) {
                ++beacons;
                const std::vector<uint8_t> clear = ClearBeacon(frame);
                // Network id and manager address, as a key holder reads them
                EXPECT_EQ(clear[14] | (clear[15] << 8), manager.address);
                if ((frame[8] == clear[8] && frame[9] == clear[9]) ||
                    (frame[14] == clear[14] && frame[15] == clear[15])) {
                    ++beacon_looks_plain;
                }
                // The version byte is the one field that is not encrypted
                EXPECT_EQ(frame[6], clear[6]);
                EXPECT_EQ(frame[6] & 0x1F, 0x0E);
            }
        }
    }
    EXPECT_GT(frames, 200u);
    EXPECT_GT(beacons, 20u);
    // 6 values in 2 places of 65,536: a few frames in ten thousand look
    // like a plain header by chance
    EXPECT_LE(header_looks_plain, 3u) << "of " << frames << " frames";
    EXPECT_LE(beacon_looks_plain, 1u) << "of " << beacons << " beacons";
    // Beacon, join request, both join answers, routing, the four kinds of
    // data and the acknowledgement of the reliable message
    for (const uint8_t type :
         {0xC9, 0xCA, 0xCB, 0xBA, 0x99, 0x9A, 0x9B, 0x9C, 0xA9}) {
        EXPECT_EQ(types.count(type), 1u)
            << "no frame of type 0x" << std::hex << static_cast<int>(type);
    }

    // The message to one node: 6 header bytes, 4 of routing, 12 of payload
    // and the tag. It was sent twice and crossed three hops, so each of
    // the three senders sent it at least twice, and no two of those frames
    // share their bytes.
    std::vector<std::vector<uint8_t>> copies;
    for (const TestNode* node : {&leaf, &far, &near}) {
        size_t own = 0;
        for (const auto& frame :
             virtual_network_.GetSentMessages(node->address)) {
            if (frame.size() == 26 && frame[4] == 0x99) {
                copies.push_back(frame);
                ++own;
            }
        }
        EXPECT_GE(own, 2u) << node->name;
    }
    for (size_t i = 0; i < copies.size(); ++i) {
        for (size_t j = i + 1; j < copies.size(); ++j) {
            size_t same = 0;
            for (size_t at = 0; at < 26; ++at) {
                if (at != 4 && at != 5 && copies[i][at] == copies[j][at]) {
                    ++same;
                }
            }
            EXPECT_LE(same, 3u) << "copies " << i << " and " << j;
        }
    }

    // Every node opened what it heard
    for (const TestNode* node : all) {
        const security::SecurityStats stats =
            node->protocol->GetSecurityStats();
        EXPECT_GT(stats.rx_accepted, 10u) << node->name;
        EXPECT_EQ(stats.rx_auth_failed, 0u) << node->name;
    }

    // The log, with the lines in which the radio channel of the test
    // prints every frame as it is on the air, holds none of the payloads
    std::string log = ReadLog();
    ASSERT_GT(log.size(), 10000u) << "the log is not being written";
    ASSERT_NE(log.find("Transmitting message from"), std::string::npos);
    std::transform(log.begin(), log.end(), log.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    for (const auto* payload : payloads) {
        for (size_t at = 0; at + 4 <= payload->size(); ++at) {
            for (const char* format : {"%02x", "%02x ", "%02x:", "%02x,",
                                       "0x%02x,", "0x%02x, ", "0x%02x "}) {
                std::string text;
                for (size_t i = 0; i < 4; ++i) {
                    char part[8];
                    std::snprintf(part, sizeof(part), format,
                                  (*payload)[at + i]);
                    text += part;
                }
                while (!text.empty() &&
                       (text.back() == ' ' || text.back() == ':' ||
                        text.back() == ',')) {
                    text.pop_back();
                }
                EXPECT_EQ(log.find(text), std::string::npos)
                    << "payload bytes from " << at << " as \"" << text << "\"";
            }
        }
    }
}

/**
 * @brief The packet lines in the log of a network with a key are those of
 * a network without one. Two networks of three nodes in a line, one plain
 * and one with a key, form and exchange the same data on one channel,
 * out of range of each other. A PKT_TX line names the destination and the
 * source of a frame before it is encrypted, so the lines of the two
 * networks name the same frames between the same nodes. They differ in
 * the two bits of the type byte and in the size. Every PKT_RX line of the
 * network with a key matches a frame that one of its nodes sent, and names
 * a frame that the plain network logs as received as well. Lean: not
 * modelled.
 */
TEST_F(AuthenticatedModeNetworkTests,
       PacketLinesOfAKeyedNetworkNameTheSameFrames) {
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& relay = CreateAuthenticatedNode("Relay", 0x1002, NodeRole::NODE_ONLY);
    auto& leaf = CreateAuthenticatedNode("Leaf", 0x1003, NodeRole::NODE_ONLY);
    auto& plain_manager =
        CreateNode("PlainManager", 0x2001, NodeRole::NETWORK_MANAGER);
    auto& plain_relay = CreateNode("PlainRelay", 0x2002, NodeRole::NODE_ONLY);
    auto& plain_leaf = CreateNode("PlainLeaf", 0x2003, NodeRole::NODE_ONLY);
    const std::vector<TestNode*> all = {
        &manager, &relay, &leaf, &plain_manager, &plain_relay, &plain_leaf};
    for (TestNode* first : all) {
        for (TestNode* second : all) {
            if (first->address < second->address) {
                SetLinkStatus(*first, *second,
                              second->address - first->address == 1);
            }
        }
    }
    for (TestNode* head : {&manager, &plain_manager}) {
        StartUntilManager(*head);
    }
    ASSERT_TRUE(StartNode(relay));
    ASSERT_TRUE(StartNode(plain_relay));
    ASSERT_TRUE(WaitUntilJoined(relay, manager));
    ASSERT_TRUE(WaitUntilJoined(plain_relay, plain_manager));
    ASSERT_TRUE(StartNode(leaf));
    ASSERT_TRUE(StartNode(plain_leaf));
    ASSERT_TRUE(WaitUntilJoined(leaf, manager, 6));
    ASSERT_TRUE(WaitUntilJoined(plain_leaf, plain_manager, 6));
    ExpectDelivery(leaf, manager);
    ExpectDelivery(manager, leaf);
    ExpectDelivery(plain_leaf, plain_manager);
    ExpectDelivery(plain_manager, plain_leaf);
    Step(GetSuperframeDuration(manager) * 2);

    const std::vector<PacketLine> lines = PacketLines(ReadLog());
    // A frame as its line names it: the node that wrote the line,
    // destination, source and plain type, with the addresses of the plain
    // network moved onto the other one
    using Named = std::tuple<unsigned, unsigned, unsigned, unsigned>;
    const auto moved = [](unsigned address) {
        return address >= 0x2000 && address < 0x3000 ? address - 0x1000
                                                     : address;
    };
    std::set<Named> keyed_sent;
    std::set<Named> plain_sent;
    std::set<Named> keyed_received;
    std::set<Named> plain_received;
    std::set<std::tuple<unsigned, unsigned, unsigned, unsigned>> keyed_exact;
    size_t keyed_sent_lines = 0;
    size_t keyed_received_lines = 0;
    const std::set<unsigned> keyed_addresses = {0x1001, 0x1002, 0x1003};
    for (const PacketLine& line : lines) {
        const bool keyed = keyed_addresses.count(line.node) == 1;
        if (!keyed) {
            ASSERT_EQ(line.type & 0x80, 0u)
                << "node 0x" << std::hex << line.node;
            (line.received ? plain_received : plain_sent)
                .insert({moved(line.node), moved(line.destination),
                         moved(line.source), line.type});
            continue;
        }
        // The type byte is the one on the air, with both bits
        ASSERT_EQ(line.type & 0x88, 0x88u);
        // The addresses are those of the nodes, not encrypted bytes
        ASSERT_EQ(keyed_addresses.count(line.source), 1u)
            << "source 0x" << std::hex << line.source;
        ASSERT_TRUE(keyed_addresses.count(line.destination) == 1 ||
                    line.destination == 0xFFFF)
            << "destination 0x" << std::hex << line.destination;
        const Named named = {line.node, line.destination, line.source,
                             line.type & ~0x88u};
        if (line.received) {
            ++keyed_received_lines;
            keyed_received.insert(named);
            EXPECT_EQ(keyed_exact.count({line.destination, line.source,
                                         line.type, line.size}),
                      1u)
                << "a received frame that no line names as sent, type 0x"
                << std::hex << line.type;
        } else {
            ++keyed_sent_lines;
            keyed_sent.insert(named);
            keyed_exact.insert(
                {line.destination, line.source, line.type, line.size});
        }
    }
    // One line per frame sent
    size_t keyed_frames = 0;
    for (const TestNode* node : {&manager, &relay, &leaf}) {
        keyed_frames += virtual_network_.GetSentMessages(node->address).size();
    }
    EXPECT_EQ(keyed_sent_lines, keyed_frames);
    EXPECT_GT(keyed_received_lines, 20u);
    EXPECT_GT(keyed_sent.size(), 8u);
    const auto describe = [](const std::set<Named>& frames) {
        std::string text;
        for (const Named& frame : frames) {
            char part[64];
            std::snprintf(part, sizeof(part),
                          "[%04X: dst %04X src %04X type %02X] ",
                          std::get<0>(frame), std::get<1>(frame),
                          std::get<2>(frame), std::get<3>(frame));
            text += part;
        }
        return text;
    };
    EXPECT_EQ(keyed_sent, plain_sent) << "keyed: " << describe(keyed_sent)
                                      << "\nplain: " << describe(plain_sent);
    // A node with a key writes a PKT_RX line for a frame it opened. The
    // radio of a plain node writes one for every frame it hears. The two
    // differ in the frames a node with a key refuses without decrypting
    // them: here join frames that are for another node or that it hears
    // before it is a member. Those have a PKT_RX_REFUSED line, which has
    // no addresses.
    std::set<Named> only_plain;
    for (const Named& frame : plain_received) {
        if (keyed_received.count(frame) == 0) {
            only_plain.insert(frame);
        }
    }
    for (const Named& frame : keyed_received) {
        EXPECT_EQ(plain_received.count(frame), 1u)
            << "keyed: " << describe(keyed_received)
            << "\nplain: " << describe(plain_received);
    }
    for (const Named& frame : only_plain) {
        EXPECT_TRUE(std::get<3>(frame) == 0x42 || std::get<3>(frame) == 0x43)
            << describe(only_plain);
    }
    EXPECT_LE(only_plain.size(), 4u) << describe(only_plain);
    const std::string log = ReadLog();
    size_t refused = 0;
    for (size_t at = log.find("PKT_RX_REFUSED"); at != std::string::npos;
         at = log.find("PKT_RX_REFUSED", at + 1)) {
        ++refused;
        const std::string line = log.substr(at, log.find('\n', at) - at);
        EXPECT_EQ(line.find("src="), std::string::npos) << line;
        EXPECT_EQ(line.find("dst="), std::string::npos) << line;
        EXPECT_EQ(line.rfind("PKT_RX_REFUSED type=0x", 0), 0u) << line;
        // The reason is a word
        const size_t reason = line.find(" reason=");
        ASSERT_NE(reason, std::string::npos) << line;
        EXPECT_TRUE(std::isalpha(static_cast<unsigned char>(line[reason + 8])))
            << line;
    }
    EXPECT_GT(refused, 0u);
}

/**
 * @brief Nothing the library writes to its log holds the network key or the
 * tag of a frame. The log of a network that forms, delivers data over two
 * hops and refuses a forged frame is searched for the key and for the tag
 * of every frame sent, in the usual spellings of bytes.
 */
TEST_F(AuthenticatedModeNetworkTests, LogCarriesNoKeyAndNoTag) {
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& relay = CreateAuthenticatedNode("Relay", 0x1002, NodeRole::NODE_ONLY);
    auto& leaf = CreateAuthenticatedNode("Leaf", 0x1003, NodeRole::NODE_ONLY);
    auto& forger = CreateNode("Forger", 0x1009, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, relay, true);
    SetLinkStatus(relay, leaf, true);
    SetLinkStatus(manager, leaf, false);
    SetLinkStatus(forger, relay, true);
    SetLinkStatus(forger, manager, false);
    SetLinkStatus(forger, leaf, false);

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(relay));
    ASSERT_TRUE(WaitUntilJoined(relay, manager)) << "relay did not join";
    ASSERT_TRUE(StartNode(leaf));
    ASSERT_TRUE(WaitUntilJoined(leaf, manager, 6)) << "leaf did not join";
    ExpectDelivery(leaf, manager);
    ExpectDelivery(manager, leaf);
    // A frame with a wrong tag, so the refusal is in the log as well
    std::vector<uint8_t> forged;
    for (const auto& frame : virtual_network_.GetSentMessages(leaf.address)) {
        if (frame.size() > 10 && frame[4] == 0x99) {
            forged = frame;
        }
    }
    ASSERT_FALSE(forged.empty());
    forged.back() ^= 0x5A;
    virtual_network_.TransmitMessage(forger.address, forged);
    const uint32_t settle = GetSuperframeDuration(manager) * 2;
    AdvanceTime(settle, settle, 15, 0, []() { return false; });

    ASSERT_NE(file_log_handler_, nullptr);
    LOG_FLUSH();
    std::ifstream file(file_log_handler_->GetFilename(), std::ios::binary);
    ASSERT_TRUE(file.is_open());
    std::string log((std::istreambuf_iterator<char>(file)),
                    std::istreambuf_iterator<char>());
    ASSERT_GT(log.size(), 10000u) << "the log is not being written";
    // The radio channel of the test prints every frame on the air, which
    // anyone can read anyway. Those lines are not written by the library.
    {
        std::string kept;
        size_t line_start = 0;
        size_t dumps = 0;
        while (line_start < log.size()) {
            size_t line_end = log.find('\n', line_start);
            if (line_end == std::string::npos) {
                line_end = log.size();
            }
            const std::string line =
                log.substr(line_start, line_end - line_start);
            if (line.find("Transmitting message from") == std::string::npos) {
                kept += line;
                kept += '\n';
            } else {
                ++dumps;
            }
            line_start = line_end + 1;
        }
        ASSERT_GT(dumps, 0u);
        log = kept;
    }
    std::transform(log.begin(), log.end(), log.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });

    // Bytes as text: joined, and with the separators a dump may use
    const auto spellings = [](const uint8_t* bytes, size_t count) {
        std::vector<std::string> out;
        for (const char* format : {"%02x", "%02x ", "%02x:", "%02x,", "0x%02x,",
                                   "0x%02x, ", "0x%02x "}) {
            std::string text;
            for (size_t i = 0; i < count; ++i) {
                char part[8];
                std::snprintf(part, sizeof(part), format, bytes[i]);
                text += part;
            }
            // The separator after the last byte is no part of the match
            while (!text.empty() && (text.back() == ' ' || text.back() == ':' ||
                                     text.back() == ',')) {
                text.pop_back();
            }
            out.push_back(text);
        }
        return out;
    };

    // Any 6 bytes in a row of the key
    for (size_t at = 0; at + 6 <= kNetworkKey.size(); ++at) {
        for (const std::string& text : spellings(&kNetworkKey[at], 6)) {
            EXPECT_EQ(log.find(text), std::string::npos)
                << "key bytes from " << at << " as \"" << text << "\"";
        }
    }

    // The tag of every frame, as bytes in both orders
    size_t tags = 0;
    for (const TestNode* node : {&manager, &relay, &leaf}) {
        for (const auto& frame :
             virtual_network_.GetSentMessages(node->address)) {
            if (frame.size() < 10 || (frame[4] & 0x80) == 0) {
                continue;
            }
            ++tags;
            std::array<uint8_t, 4> tag{};
            std::copy(frame.end() - 4, frame.end(), tag.begin());
            std::array<uint8_t, 4> reversed = tag;
            std::reverse(reversed.begin(), reversed.end());
            for (const auto& bytes : {tag, reversed}) {
                for (const std::string& text : spellings(bytes.data(), 4)) {
                    EXPECT_EQ(log.find(text), std::string::npos)
                        << "tag of a frame of " << node->name << " as \""
                        << text << "\"";
                }
            }
        }
    }
    EXPECT_GT(tags, 20u);
}

/**
 * @brief A member that loses power joins again with a new challenge.
 * Section 13 test 13 at the level of the protocol.
 */
TEST_F(AuthenticatedModeNetworkTests, MemberRestartJoinsAgain) {
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& node = CreateAuthenticatedNode("Node", 0x1002, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, node, true);

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(node));
    ASSERT_TRUE(WaitUntilJoined(node, manager));
    security::SecurityRecord first;
    ASSERT_TRUE(stores_[node.address]->Load(first));
    // The count of a new record starts at a random place
    EXPECT_GT(first.boot_number, 0u);

    ShutdownNode(node);
    ASSERT_TRUE(BootNode(node));
    ASSERT_TRUE(WaitUntilJoined(node, manager, 20));
    security::SecurityRecord second;
    ASSERT_TRUE(stores_[node.address]->Load(second));
    EXPECT_EQ(second.boot_number, first.boot_number + 1);
    ExpectDelivery(node, manager);
}

/**
 * @brief Rule B7, the start limit on the sending side. The application of
 * a member is slow in its data callback, so the protocol task gets to the
 * member's next data slot 180 ms after the slot start. A receiver would
 * refuse a frame that starts a guard time after that, so the member sends
 * nothing in this slot, counts it, and sends the queued message in a later
 * data slot.
 * Lean: not modelled.
 */
TEST_F(AuthenticatedModeNetworkTests, SenderLateInItsSlotKeepsTheFrameQueued) {
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& node = CreateAuthenticatedNode("Node", 0x1002, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, node, true);
    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(node));
    ASSERT_TRUE(WaitUntilJoined(node, manager));
    ExpectDelivery(node, manager);
    ExpectDelivery(manager, node);
    ASSERT_FALSE(HasFatalFailure());
    Step(GetSuperframeDuration(manager) * 2);

    const int tx_slot = FirstSlotOfType(node, SlotType::TX);
    ASSERT_GE(tx_slot, 0) << "the member has no data slot";
    const uint32_t guard_ms = GetGuardTime(node);
    const uint32_t slot_ms = node.protocol->GetSlotDuration();
    const uint32_t superframe_ms = GetSuperframeDuration(node);
    constexpr uint32_t kLateMs = 180;
    ASSERT_GT(slot_ms, 2 * guard_ms + 100) << "the slot has no start limit";
    ASSERT_GT(kLateMs, 100u);

    // The data callback of the member returns kLateMs after the start of
    // the member's next data slot
    std::atomic<bool> in_callback{false};
    std::atomic<uint32_t> wake_at{0};
    auto* superframe = node.protocol->GetSuperframeServiceForTest();
    ASSERT_NE(superframe, nullptr);
    node.protocol->SetDataReceivedCallback(
        [&](AddressType, const std::vector<uint8_t>&) {
            const uint32_t now = GetRTOS().getTickCount();
            uint32_t start =
                superframe->GetSlotStartTime(static_cast<uint16_t>(tx_slot));
            while (static_cast<int32_t>(start - now) <= 0) {
                start += superframe_ms;
            }
            wake_at = start + kLateMs;
            in_callback = true;
            GetRTOS().delay(start + kLateMs - now);
        });
    manager.received_messages.clear();
    ASSERT_TRUE(SendMessage(manager, node, {0x5A, 0x00}));
    uint32_t waited = 0;
    while (!in_callback && waited < superframe_ms * 3) {
        Step(1);
        waited += 1;
    }
    ASSERT_TRUE(in_callback) << "the member got no data";

    // While the callback holds the task, the application queues a message
    const security::SecurityStats before = node.protocol->GetSecurityStats();
    const size_t data_before = CountSentOfType(node, 0x99);
    ASSERT_TRUE(SendMessage(node, manager, {0x5A, 0x01}));
    while (static_cast<int32_t>(GetRTOS().getTickCount() - wake_at) <
           static_cast<int32_t>(guard_ms + 20)) {
        Step(1);
    }
    EXPECT_EQ(node.protocol->GetCurrentSlot(), tx_slot);
    EXPECT_EQ(node.protocol->GetSecurityStats().tx_late_start,
              before.tx_late_start + 1);
    EXPECT_EQ(CountSentOfType(node, 0x99), data_before)
        << "a frame was sent later than a receiver accepts";
    EXPECT_FALSE(HasReceivedMessageFrom(manager, node.address));

    // A later data slot takes it
    const uint32_t timeout = superframe_ms * 3;
    EXPECT_TRUE(AdvanceTime(timeout, timeout, 15, 0, [&]() {
        return HasReceivedMessageFrom(manager, node.address);
    })) << "the message that waited never arrived";
    EXPECT_EQ(node.protocol->GetSecurityStats().tx_late_start,
              before.tx_late_start + 1);
    EXPECT_EQ(manager.protocol->GetSecurityStats().rx_late_start, 0u);
    // The callback captures locals of this test
    node.protocol->SetDataReceivedCallback(nullptr);
}

/**
 * @brief Rule B7, the start limit on the receiving side. A frame that
 * starts on the air late in a data receive slot of the member is refused before
 * its tag is checked and counted as a late start. The same frame at the
 * start of the slot gets to the tag check. The nodes listen to whole
 * slots.
 * Lean: not modelled.
 */
TEST_F(AuthenticatedModeNetworkTests, FrameLateInAReceiveSlotIsRefused) {
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
    listen_windows_ = false;
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& node = CreateAuthenticatedNode("Node", 0x1002, NodeRole::NODE_ONLY);
    auto& forger = CreateNode("Forger", 0x1066, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, node, true);
    SetLinkStatus(forger, node, true);
    SetLinkStatus(forger, manager, false);
    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(node));
    ASSERT_TRUE(WaitUntilJoined(node, manager));
    ExpectDelivery(node, manager);
    ExpectDelivery(manager, node);
    ASSERT_FALSE(HasFatalFailure());

    const int rx_slot = FirstSlotOfType(node, SlotType::RX);
    ASSERT_GE(rx_slot, 0) << "the member has no data receive slot";
    auto data = DataMessage::Create(node.address, manager.address,
                                    manager.address, {0x0D, 0x0E});
    ASSERT_TRUE(data.has_value());
    const std::vector<uint8_t> frame =
        WithWrongTag(*data->ToBaseMessage().Serialize());
    const uint32_t airtime =
        GetTimeOnAirOverhead(static_cast<uint8_t>(frame.size()));
    const uint32_t guard_ms = GetGuardTime(node);
    const uint32_t slot_ms = node.protocol->GetSlotDuration();
    // Later than two guard times and the latency budget of 100 ms, with
    // room for the node's lateness bound, and it still ends in the slot
    const uint32_t late_ms = 2 * guard_ms + 100 + 100;
    ASSERT_LT(late_ms + airtime + 40, slot_ms) << "the slot is too short";

    // At the start of the slot the frame gets to the tag check
    ASSERT_TRUE(WaitForSlotStart(node, rx_slot));
    security::SecurityStats before = node.protocol->GetSecurityStats();
    Step(12);
    virtual_network_.TransmitMessage(forger.address, frame);
    Step(airtime + 12);
    ASSERT_EQ(node.protocol->GetCurrentSlot(), rx_slot);
    security::SecurityStats after = node.protocol->GetSecurityStats();
    EXPECT_EQ(after.rx_late_start, before.rx_late_start);
    EXPECT_EQ(after.rx_auth_failed, before.rx_auth_failed + 1);

    // Late in the slot it is refused before that
    ASSERT_TRUE(WaitForSlotStart(node, rx_slot));
    before = node.protocol->GetSecurityStats();
    Step(late_ms);
    virtual_network_.TransmitMessage(forger.address, frame);
    Step(airtime + 12);
    ASSERT_EQ(node.protocol->GetCurrentSlot(), rx_slot);
    after = node.protocol->GetSecurityStats();
    EXPECT_EQ(after.rx_late_start, before.rx_late_start + 1);
    EXPECT_EQ(after.rx_auth_failed, before.rx_auth_failed);
}

/**
 * @brief With listen windows the radio of the member sleeps when a frame
 * starts that late in its data receive slot: the frame reaches neither the
 * start limit nor the tag check. The same frame at the start of the slot
 * gets to the tag check.
 * Lean: not modelled.
 */
TEST_F(AuthenticatedModeNetworkTests,
       FrameLateInAReceiveSlotIsNotHeardWithListenWindows) {
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& node = CreateAuthenticatedNode("Node", 0x1002, NodeRole::NODE_ONLY);
    auto& forger = CreateNode("Forger", 0x1066, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, node, true);
    SetLinkStatus(forger, node, true);
    SetLinkStatus(forger, manager, false);
    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(node));
    ASSERT_TRUE(WaitUntilJoined(node, manager));
    ExpectDelivery(node, manager);
    ExpectDelivery(manager, node);
    ASSERT_FALSE(HasFatalFailure());
    // The member has heard sync beacons since its join
    Step(GetSuperframeDuration(manager) * 3);

    const int rx_slot = FirstSlotOfType(node, SlotType::RX);
    ASSERT_GE(rx_slot, 0) << "the member has no data receive slot";
    auto data = DataMessage::Create(node.address, manager.address,
                                    manager.address, {0x0D, 0x0E});
    ASSERT_TRUE(data.has_value());
    const std::vector<uint8_t> frame =
        WithWrongTag(*data->ToBaseMessage().Serialize());
    const uint32_t airtime =
        GetTimeOnAirOverhead(static_cast<uint8_t>(frame.size()));
    const uint32_t guard_ms = GetGuardTime(node);
    const uint32_t slot_ms = node.protocol->GetSlotDuration();
    const uint32_t late_ms = 2 * guard_ms + 100 + 100;
    ASSERT_LT(late_ms + airtime + 40, slot_ms) << "the slot is too short";

    ASSERT_TRUE(WaitForSlotStart(node, rx_slot));
    security::SecurityStats before = node.protocol->GetSecurityStats();
    Step(12);
    virtual_network_.TransmitMessage(forger.address, frame);
    Step(airtime + 12);
    ASSERT_EQ(node.protocol->GetCurrentSlot(), rx_slot);
    security::SecurityStats after = node.protocol->GetSecurityStats();
    EXPECT_EQ(after.rx_auth_failed, before.rx_auth_failed + 1);

    ASSERT_TRUE(WaitForSlotStart(node, rx_slot));
    before = node.protocol->GetSecurityStats();
    Step(late_ms);
    virtual_network_.TransmitMessage(forger.address, frame);
    Step(airtime + 12);
    ASSERT_EQ(node.protocol->GetCurrentSlot(), rx_slot);
    after = node.protocol->GetSecurityStats();
    EXPECT_EQ(after.rx_late_start, before.rx_late_start);
    EXPECT_EQ(after.rx_auth_failed, before.rx_auth_failed);
}

/**
 * @brief Rule F2, the write of the failed check count. A member that has
 * counted 1,023 failed checks sees one more. The count is written to its
 * store in a sleep slot, by the protocol task, and counted as a deferred
 * write.
 * Lean: not modelled.
 */
TEST_F(AuthenticatedModeNetworkTests, FailedCheckCountIsWrittenInASleepSlot) {
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& node = CreateAuthenticatedNode("Node", 0x1002, NodeRole::NODE_ONLY);
    auto& forger = CreateNode("Forger", 0x1066, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, node, true);
    SetLinkStatus(forger, node, true);
    SetLinkStatus(forger, manager, false);
    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(node));
    ASSERT_TRUE(WaitUntilJoined(node, manager));

    // The node restarts with 1,023 failed checks in its record
    ShutdownNode(node);
    security::SecurityRecord record;
    ASSERT_TRUE(stores_[node.address]->Load(record));
    record.fail_stored = 1023;
    ASSERT_TRUE(stores_[node.address]->Store(record));
    ASSERT_TRUE(BootNode(node));
    ASSERT_TRUE(WaitUntilJoined(node, manager, 20));
    ExpectDelivery(node, manager);
    ExpectDelivery(manager, node);
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_GE(FirstSlotOfType(node, SlotType::SLEEP), 0)
        << "the member has no sleep slot";
    const int listen_slot = FirstSlotOfType(node, SlotType::RX);
    ASSERT_GE(listen_slot, 0) << "the member has no data receive slot";
    ASSERT_EQ(node.protocol->GetSecurityStats().deferred_writes, 0u);
    ASSERT_EQ(node.protocol->GetSecurityStats().fail_count, 1023u);

    auto data = DataMessage::Create(node.address, manager.address,
                                    manager.address, {0x0D, 0x0E});
    ASSERT_TRUE(data.has_value());
    const std::vector<uint8_t> frame =
        WithWrongTag(*data->ToBaseMessage().Serialize());
    ASSERT_TRUE(WaitForSlotStart(node, listen_slot));
    Step(12);
    virtual_network_.TransmitMessage(forger.address, frame);
    Step(GetTimeOnAirOverhead(static_cast<uint8_t>(frame.size())) + 12);
    ASSERT_EQ(node.protocol->GetCurrentSlot(), listen_slot);
    // Not while the frame is handled
    ASSERT_EQ(node.protocol->GetSecurityStats().fail_count, 1024u);
    ASSERT_TRUE(stores_[node.address]->Load(record));
    EXPECT_EQ(record.fail_stored, 1023u);

    Step(GetSuperframeDuration(node) * 2);
    EXPECT_EQ(node.protocol->GetSecurityStats().deferred_writes, 1u);
    ASSERT_TRUE(stores_[node.address]->Load(record));
    EXPECT_EQ(record.fail_stored, 1024u);
}

/**
 * @brief Rule B7, the renewal of the timing budget. A relay between the
 * manager and a leaf renews its budget several times while one message a
 * superframe crosses it in each direction. The relay never leaves normal
 * operation, keeps its control slot and its data slots, the leaf behind it
 * stays in the network, and every message arrives: a renewal costs one
 * join request and one answer on the air and nothing else.
 */
TEST_F(AuthenticatedModeNetworkTests, BudgetRenewalKeepsSlotsAndRoutes) {
    auto& manager =
        CreateAuthenticatedNode("Manager", 0x1001, NodeRole::NETWORK_MANAGER);
    auto& relay = CreateAuthenticatedNode("Relay", 0x1002, NodeRole::NODE_ONLY);
    auto& leaf = CreateAuthenticatedNode("Leaf", 0x1003, NodeRole::NODE_ONLY);
    SetLinkStatus(manager, relay, true);
    SetLinkStatus(relay, leaf, true);
    SetLinkStatus(manager, leaf, false);

    StartUntilManager(manager);
    ASSERT_TRUE(StartNode(relay));
    ASSERT_TRUE(WaitUntilJoined(relay, manager)) << "relay did not join";
    ASSERT_TRUE(StartNode(leaf));
    ASSERT_TRUE(WaitUntilJoined(leaf, manager, 6)) << "leaf did not join";
    ExpectDelivery(leaf, manager);
    ExpectDelivery(manager, leaf);

    // The depth the network advertises settles some superframes after the
    // last join, and the superframe gets shorter with it. The test measures
    // on a layout that has been the same for 10 superframes.
    uint32_t superframes_at_rest = 0;
    uint32_t last_duration_ms = GetSuperframeDuration(manager);
    for (uint32_t i = 0; i < 60 && superframes_at_rest < 10; ++i) {
        AdvanceTime(last_duration_ms, last_duration_ms, 15, 0,
                    []() { return false; });
        const uint32_t duration_ms = GetSuperframeDuration(manager);
        const bool same = duration_ms == last_duration_ms &&
                          GetSuperframeDuration(relay) == duration_ms &&
                          GetSuperframeDuration(leaf) == duration_ms;
        superframes_at_rest = same ? superframes_at_rest + 1 : 0;
        last_duration_ms = duration_ms;
    }
    ASSERT_GE(superframes_at_rest, 10u) << "the layout kept changing";

    const uint32_t superframe_ms = GetSuperframeDuration(manager);
    const auto control_slot_of = [&](AddressType address) {
        uint8_t index = 0xFF;
        for (const auto& node : manager.protocol->GetNetworkNodes()) {
            if (node.GetAddress() == address) {
                index = node.control_slot_index;
            }
        }
        return index;
    };
    const auto tx_slots_of = [](TestNode& node) {
        std::vector<uint16_t> slots;
        for (const auto& slot : node.protocol->GetSlotTable()) {
            if (slot.type ==
                types::protocols::lora_mesh::SlotAllocation::SlotType::TX) {
                slots.push_back(slot.slot_number);
            }
        }
        return slots;
    };
    const uint8_t relay_control_slot = control_slot_of(relay.address);
    ASSERT_NE(relay_control_slot, 0xFF);
    const std::vector<uint16_t> relay_tx_slots = tx_slots_of(relay);
    const std::vector<uint16_t> leaf_tx_slots = tx_slots_of(leaf);
    ASSERT_FALSE(relay_tx_slots.empty());
    const size_t nodes_before = manager.protocol->GetNetworkNodes().size();

    // The relay's budget lasts about 8 superframes from now on
    auto* superframe = relay.protocol->GetSuperframeServiceForTest();
    ASSERT_NE(superframe, nullptr);
    const uint32_t total_slots = superframe->GetTotalSlots();
    relay.protocol->GetNetworkServiceForTest()->SetAwakeClockTolerancePpm(
        500000u / (8 * total_slots));
    const uint32_t writes_before = stores_[relay.address]->store_count();
    const size_t requests_before = CountSentOfType(relay, 0xCA);

    // One message a superframe in each direction across the relay
    constexpr uint32_t kRounds = 30;
    manager.received_messages.clear();
    leaf.received_messages.clear();
    uint32_t sent_up = 0;
    uint32_t sent_down = 0;
    uint32_t relay_left_normal = 0;
    uint32_t leaf_left_normal = 0;
    for (uint32_t round = 0; round < kRounds; ++round) {
        if (SendMessage(leaf, manager, {0xA0, static_cast<uint8_t>(round)})) {
            ++sent_up;
        }
        if (SendMessage(manager, leaf, {0xB0, static_cast<uint8_t>(round)})) {
            ++sent_down;
        }
        AdvanceTime(superframe_ms, superframe_ms, 15, 0, [&]() {
            if (relay.protocol->GetState() != ProtocolState::NORMAL_OPERATION) {
                ++relay_left_normal;
            }
            if (leaf.protocol->GetState() != ProtocolState::NORMAL_OPERATION) {
                ++leaf_left_normal;
            }
            return false;
        });
    }
    const uint32_t settle = superframe_ms * 4;
    AdvanceTime(settle, settle, 15, 0, []() { return false; });

    const security::SecurityStats stats = relay.protocol->GetSecurityStats();
    const size_t requests = CountSentOfType(relay, 0xCA) - requests_before;
    const size_t up = manager.received_messages.size();
    const size_t down = leaf.received_messages.size();
    std::cout << "[ RENEWAL  ] superframe " << superframe_ms << " ms of "
              << total_slots << " slots, renewals " << stats.timing_renewals
              << ", rejoins " << stats.timing_rejoins << ", join requests "
              << requests << ", late beacons " << stats.beacon_late << ", up "
              << up << "/" << sent_up << ", down " << down << "/" << sent_down
              << std::endl;

    // Three or more renewals in 34 superframes, each with one request
    EXPECT_GE(stats.timing_renewals, 3u);
    EXPECT_EQ(requests, stats.timing_renewals);
    // Every renewal was asked for, and at most one request is still open
    EXPECT_GE(stats.timing_renewals_asked, stats.timing_renewals);
    EXPECT_LE(stats.timing_renewals_asked, stats.timing_renewals + 1);
    // A renewal of a node that stayed awake writes nothing to flash: its
    // challenges come from the boot number it wrote at its start
    EXPECT_EQ(stores_[relay.address]->store_count(), writes_before);
    EXPECT_EQ(stats.timing_rejoins, 0u);
    EXPECT_EQ(CountEvents(relay, SecurityEvent::kTimingBudgetRenewal), 0u);
    EXPECT_EQ(stats.beacon_late, 0u);
    // The relay and the leaf behind it never left the network
    EXPECT_EQ(relay_left_normal, 0u);
    EXPECT_EQ(leaf_left_normal, 0u);
    // With the slots they had
    EXPECT_EQ(control_slot_of(relay.address), relay_control_slot);
    EXPECT_EQ(tx_slots_of(relay), relay_tx_slots);
    EXPECT_EQ(tx_slots_of(leaf), leaf_tx_slots);
    EXPECT_EQ(manager.protocol->GetNetworkNodes().size(), nodes_before);
    // And no message was lost
    EXPECT_EQ(sent_up, kRounds);
    EXPECT_EQ(sent_down, kRounds);
    EXPECT_EQ(up, sent_up);
    EXPECT_EQ(down, sent_down);
    for (const TestNode* node : {&manager, &relay, &leaf}) {
        EXPECT_EQ(node->protocol->GetSecurityStats().rx_auth_failed, 0u)
            << node->name;
    }
}

}  // namespace test
}  // namespace loramesher

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE
