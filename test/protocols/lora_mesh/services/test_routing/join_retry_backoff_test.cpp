/**
 * @file join_retry_backoff_test.cpp
 * @brief A node that a network never admits asks less and less, then stops
 *
 * Two situations are measured over many join rounds, with the node that asks
 * in role AUTO and in role NODE_ONLY:
 *  - the network has no data slot left and answers every request REJECTED
 *  - the node hears the manager and the manager does not hear the node
 *
 * Each test counts the join frames of an early and of a late window of equal
 * length and expects the late window to hold at most half of them. At the
 * end an AUTO node manages a network of its own and a NODE_ONLY node reports
 * that it gave the network up. The measured rates are printed and recorded
 * as test properties.
 */

#include <gtest/gtest.h>

#include <iostream>
#include <string>
#include <vector>

#include "routing_test_fixture.hpp"
#include "types/messages/loramesher/join_response_message.hpp"

namespace loramesher {
namespace test {

namespace {
using ProtocolState = protocols::lora_mesh::INetworkService::ProtocolState;

constexpr uint32_t kMsPerHour = 3600000;
constexpr uint8_t kDataSlotsPerNode = 2;

/// Join frames of one node within one measurement window
struct JoinFrames {
    uint32_t requests = 0;        ///< JOIN_REQUEST frames sent
    uint32_t responses = 0;       ///< JOIN_RESPONSE frames sent
    uint32_t rejections = 0;      ///< JOIN_RESPONSE frames with status REJECTED
    uint32_t time_on_air_ms = 0;  ///< Air time of the join frames
};

/// What the asking node did within one measurement window
struct WindowResult {
    uint32_t duration_ms = 0;
    uint32_t join_rounds = 0;  ///< Entries into the JOINING state
    bool managed_a_network = false;
    bool joined = false;
    JoinFrames asker;
    JoinFrames manager;
};

uint32_t PerHour(uint32_t count, uint32_t duration_ms) {
    return static_cast<uint32_t>(static_cast<uint64_t>(count) * kMsPerHour /
                                 duration_ms);
}
}  // namespace

class JoinRetryBackoffTests : public RoutingTestFixture,
                              public ::testing::WithParamInterface<NodeRole> {
   protected:
    /// Join frames among the frames @p node sent since the last call
    JoinFrames TakeJoinFrames(TestNode& node) {
        JoinFrames frames;
        for (const auto& bytes :
             virtual_network_.GetSentMessages(node.address)) {
            auto message = BaseMessage::CreateFromSerialized(bytes);
            if (!message) {
                continue;
            }
            const uint32_t time_on_air_ms = node.hardware_manager->getTimeOnAir(
                static_cast<uint8_t>(bytes.size()));
            if (message->GetType() == MessageType::JOIN_REQUEST) {
                frames.requests++;
                frames.time_on_air_ms += time_on_air_ms;
            } else if (message->GetType() == MessageType::JOIN_RESPONSE) {
                frames.responses++;
                frames.time_on_air_ms += time_on_air_ms;
                auto response =
                    JoinResponseMessage::CreateFromBaseMessage(*message);
                if (response &&
                    response->GetStatus() == JoinResponseHeader::REJECTED) {
                    frames.rejections++;
                }
            }
        }
        virtual_network_.ClearSentMessages(node.address);
        return frames;
    }

    /// Run @p duration_ms and report what @p asker and @p manager did
    WindowResult Measure(TestNode& asker, TestNode& manager,
                         uint32_t duration_ms) {
        WindowResult result;
        result.duration_ms = duration_ms;
        TakeJoinFrames(asker);
        TakeJoinFrames(manager);

        ProtocolState previous = asker.protocol->GetState();
        AdvanceTime(duration_ms, duration_ms, 50u, 0, [&]() {
            const ProtocolState state = asker.protocol->GetState();
            if (state != previous && state == ProtocolState::JOINING) {
                result.join_rounds++;
            }
            result.managed_a_network |= state == ProtocolState::NETWORK_MANAGER;
            result.joined |= state == ProtocolState::NORMAL_OPERATION;
            previous = state;
            return false;
        });

        result.asker = TakeJoinFrames(asker);
        result.manager = TakeJoinFrames(manager);
        return result;
    }

    void Report(const std::string& window, const WindowResult& result,
                uint32_t superframe_ms) {
        const uint32_t requests_per_hour =
            PerHour(result.asker.requests, result.duration_ms);
        const uint32_t responses_per_hour =
            PerHour(result.manager.responses, result.duration_ms);
        const uint32_t asker_air_ms_per_hour =
            PerHour(result.asker.time_on_air_ms, result.duration_ms);
        const uint32_t manager_air_ms_per_hour =
            PerHour(result.manager.time_on_air_ms, result.duration_ms);
        std::cout << "join rounds: " << window << " window "
                  << result.duration_ms << " ms ("
                  << result.duration_ms / superframe_ms << " superframes of "
                  << superframe_ms << " ms): join rounds " << result.join_rounds
                  << ", JOIN_REQUEST " << result.asker.requests << " ("
                  << requests_per_hour << "/h, " << asker_air_ms_per_hour
                  << " ms on air/h), manager JOIN_RESPONSE "
                  << result.manager.responses << " of which REJECTED "
                  << result.manager.rejections << " (" << responses_per_hour
                  << "/h, " << manager_air_ms_per_hour
                  << " ms on air/h), asker joined "
                  << (result.joined ? "yes" : "no")
                  << ", asker managed a network "
                  << (result.managed_a_network ? "yes" : "no") << std::endl;
        RecordProperty(window + "_join_rounds",
                       static_cast<int>(result.join_rounds));
        RecordProperty(window + "_join_requests_per_hour",
                       static_cast<int>(requests_per_hour));
        RecordProperty(window + "_join_responses_per_hour",
                       static_cast<int>(responses_per_hour));
        RecordProperty(window + "_asker_air_ms_per_hour",
                       static_cast<int>(asker_air_ms_per_hour));
        RecordProperty(window + "_manager_air_ms_per_hour",
                       static_cast<int>(manager_air_ms_per_hour));
    }

    /// What the node that was never admitted ended up doing
    void ExpectGaveUp(TestNode& asker, TestNode& manager,
                      const WindowResult& early, const WindowResult& late) {
        if (GetParam() == NodeRole::NODE_ONLY) {
            EXPECT_TRUE(asker.protocol->IsJoinSuspended())
                << "the node does not report that it gave the network up";
            EXPECT_EQ(asker.protocol->GetState(), ProtocolState::DISCOVERY);
            return;
        }
        EXPECT_TRUE(early.managed_a_network || late.managed_a_network)
            << "the AUTO node never formed a network of its own";
        EXPECT_EQ(asker.protocol->GetState(), ProtocolState::NETWORK_MANAGER);
        EXPECT_NE(asker.protocol->GetNetworkId(),
                  manager.protocol->GetNetworkId())
            << "the node took the id of the network that did not admit it";
        EXPECT_FALSE(asker.protocol->IsJoinSuspended());
    }

    bool WaitForState(TestNode& node, ProtocolState state,
                      uint32_t timeout_ms) {
        return AdvanceTime(timeout_ms, timeout_ms, 50u, 0, [&]() {
            return node.protocol->GetState() == state;
        });
    }
};

TEST_P(JoinRetryBackoffTests, RejectedNodeAsksLessOftenOverTime) {
    constexpr uint32_t kWindowSuperframes = 20;

    // Four data slots: the manager and one member use all of them
    auto full_network = [](LoRaMeshProtocolConfig& config) {
        config.setDefaultDataSlots(kDataSlotsPerNode);
        config.setMaxDataSlots(2 * kDataSlotsPerNode);
    };
    auto& manager = CreateNode("Manager", 0x1000, NodeRole::NETWORK_MANAGER,
                               PinConfig(), RadioConfig(), full_network);
    auto& member = CreateNode("Member", 0x1001, NodeRole::NODE_ONLY,
                              PinConfig(), RadioConfig(), full_network);
    auto& asker = CreateNode("Asker", 0x1002, GetParam(), PinConfig(),
                             RadioConfig(), full_network);
    SetLinkStatus(manager, member, true);
    SetLinkStatus(manager, asker, true);
    SetLinkStatus(member, asker, true);

    ASSERT_TRUE(StartNode(manager));
    ASSERT_TRUE(StartNode(member));
    ASSERT_TRUE(WaitForState(member, ProtocolState::NORMAL_OPERATION,
                             GetDiscoveryTimeout(member) * 6));

    ASSERT_TRUE(StartNode(asker));
    const uint32_t superframe_ms = GetSuperframeDuration(manager);
    const uint32_t window_ms = kWindowSuperframes * superframe_ms;

    const WindowResult early = Measure(asker, manager, window_ms);
    const WindowResult late = Measure(asker, manager, window_ms);
    Report("early", early, superframe_ms);
    Report("late", late, superframe_ms);

    // The network is full for the whole run
    ASSERT_GT(early.manager.rejections, 0u);
    ASSERT_FALSE(early.joined || late.joined);

    EXPECT_LE(2 * late.asker.requests, early.asker.requests)
        << "The rejected node sent " << late.asker.requests
        << " JOIN_REQUEST frames in the late window and "
        << early.asker.requests << " in the early one";
    EXPECT_LE(2 * late.manager.rejections, early.manager.rejections)
        << "The manager sent " << late.manager.rejections
        << " REJECTED answers in the late window and "
        << early.manager.rejections << " in the early one";
    ExpectGaveUp(asker, manager, early, late);
}

TEST_P(JoinRetryBackoffTests, UnansweredNodeAsksLessOftenOverTime) {
    constexpr uint32_t kWindowSuperframes = 39;

    auto& manager = CreateNode("Manager", 0x1000, NodeRole::NETWORK_MANAGER);
    auto& asker = CreateNode("Asker", 0x1002, GetParam());
    // The node hears the manager; the manager does not hear the node
    SetLinkStatus(manager, asker, true);
    SetDirectionalLink(asker, manager, false);

    ASSERT_TRUE(StartNode(manager));
    ASSERT_TRUE(WaitForState(manager, ProtocolState::NETWORK_MANAGER,
                             GetDiscoveryTimeout(manager)));
    ASSERT_TRUE(StartNode(asker));
    const uint32_t superframe_ms = GetSuperframeDuration(manager);
    const uint32_t window_ms = kWindowSuperframes * superframe_ms;

    const WindowResult early = Measure(asker, manager, window_ms);
    const WindowResult late = Measure(asker, manager, window_ms);
    Report("early", early, superframe_ms);
    Report("late", late, superframe_ms);

    // No request reaches the manager for the whole run
    ASSERT_GT(early.asker.requests, 0u);
    ASSERT_EQ(early.manager.responses + late.manager.responses, 0u);
    ASSERT_FALSE(early.joined || late.joined);

    EXPECT_LE(2 * late.asker.requests, early.asker.requests)
        << "The unanswered node sent " << late.asker.requests
        << " JOIN_REQUEST frames in the late window and "
        << early.asker.requests << " in the early one";
    ExpectGaveUp(asker, manager, early, late);
}

INSTANTIATE_TEST_SUITE_P(AskerRoles, JoinRetryBackoffTests,
                         ::testing::Values(NodeRole::AUTO, NodeRole::NODE_ONLY),
                         [](const ::testing::TestParamInfo<NodeRole>& info) {
                             return std::string(info.param == NodeRole::AUTO
                                                    ? "Auto"
                                                    : "NodeOnly");
                         });

}  // namespace test
}  // namespace loramesher
