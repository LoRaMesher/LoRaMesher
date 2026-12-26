/**
 * @file heap_steady_state_test.cpp
 * @brief Heap allocations of a running five-node network
 *
 * Five nodes in a line form a network and exchange traffic: unicast data
 * across four hops in both directions, a reliable message with its
 * acknowledgement, and a broadcast. Every heap allocation made in a window
 * of superframes is recorded with its call stack and attributed to the
 * library or to the test harness. With the message pool, the library must
 * allocate nothing in the window.
 */

#include <gtest/gtest.h>

#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

#include "../test_routing/routing_test_fixture.hpp"
#include "utils/alloc_trace.hpp"

namespace loramesher {
namespace test {

class HeapSteadyStateTests : public RoutingTestFixture,
                             public ::testing::WithParamInterface<bool> {
   protected:
    static constexpr int kNodeCount = 5;
    static constexpr uint32_t kStepMs = 15;
    /// Superframes of traffic before the window, so every buffer that grows
    /// to a fixed capacity has grown
    static constexpr int kWarmUpSuperframes = 6;
    static constexpr int kIdleSuperframes = 4;
    static constexpr int kTrafficSuperframes = 6;

    /// One frame on the air: when, from which node, and its bytes
    struct AirFrame {
        uint32_t start_ms;
        uint32_t source;
        std::vector<uint8_t> bytes;

        bool operator==(const AirFrame& other) const {
            return start_ms == other.start_ms && source == other.source &&
                   bytes == other.bytes;
        }
    };

    /// Frames of the run without the pool, kept for the run with it
    static std::vector<AirFrame> frames_without_pool_;

    std::vector<TestNode*> line_;
    std::vector<uint8_t> payload_ = std::vector<uint8_t>(20, 0xA5);
    std::mutex frames_mutex_;
    std::vector<AirFrame> frames_;

    void TearDown() override {
        virtual_network_.SetTransmitObserver(nullptr);
        RoutingTestFixture::TearDown();
    }

    /// Records every frame the nodes put on the air from now on
    void RecordFrames() {
        frames_.reserve(4096);
        virtual_network_.SetTransmitObserver(
            [this](uint32_t source, uint32_t start_ms, uint32_t /*toa_ms*/,
                   const std::vector<uint8_t>& data) {
                std::lock_guard<std::mutex> lock(frames_mutex_);
                frames_.push_back(AirFrame{start_ms, source, data});
            });
    }

    void CreateLine(bool message_pool) {
        for (int i = 0; i < kNodeCount; i++) {
            const AddressType address = static_cast<AddressType>(0x1000 + i);
            TestNode& node = CreateNode(
                "N" + std::to_string(i + 1), address,
                i == 0 ? NodeRole::NETWORK_MANAGER : NodeRole::NODE_ONLY,
                PinConfig(), RadioConfig(),
                [message_pool](LoRaMeshProtocolConfig& config) {
                    config.setMessagePoolEnabled(message_pool);
                });
            line_.push_back(&node);
        }
        for (int i = 0; i < kNodeCount; i++) {
            for (int j = i + 1; j < kNodeCount; j++) {
                SetLinkStatus(*line_[i], *line_[j], j == i + 1);
            }
        }
    }

    /// One superframe of application traffic, then the superframe itself
    void RunTrafficSuperframe(int index, uint32_t superframe_ms) {
        TestNode& first = *line_.front();
        TestNode& last = *line_.back();
        first.protocol->SendData(last.address, payload_);
        last.protocol->SendData(first.address, payload_);
        if (index % 2 == 0) {
            line_[1]->protocol->SendReliable(last.address, payload_, 3, 0);
        } else {
            line_[2]->protocol->SendBroadcast(payload_);
        }
        AdvanceTime(superframe_ms, 0, kStepMs);
    }

    size_t ReceivedTotal() const {
        size_t total = 0;
        for (const TestNode* node : line_) {
            total += node->received_messages.size();
        }
        return total;
    }
};

TEST_P(HeapSteadyStateTests, FiveNodeLineWithTraffic) {
#if !defined(__linux__)
    GTEST_SKIP() << "Call stacks are attributed on Linux only";
#else
    const bool message_pool = GetParam();
    alloc_trace::SymbolTable symbols;
    ASSERT_TRUE(symbols.IsLoaded())
        << "The test program has no symbol table to attribute call stacks";

    CreateLine(message_pool);
    RecordFrames();
    for (TestNode* node : line_) {
        ASSERT_TRUE(StartNode(*node)) << "Failed to start " << node->name;
    }
    bool formed = false;
    for (int attempt = 0; attempt < 6 && !formed; attempt++) {
        formed = WaitForNetworkFormation(line_, kNodeCount - 1);
    }
    ASSERT_TRUE(formed) << "Network did not form";
    bool converged = false;
    for (int attempt = 0; attempt < 6 && !converged; attempt++) {
        converged = WaitForRoutingStabilization(line_);
    }
    ASSERT_TRUE(converged) << "Routing did not converge";
    ASSERT_EQ(GetHopCount(*line_.front(), line_.back()->address),
              kNodeCount - 1);

    const uint32_t superframe_ms = GetSuperframeDuration(*line_.front());
    for (int i = 0; i < kWarmUpSuperframes; i++) {
        RunTrafficSuperframe(i, superframe_ms);
    }
    // The harness stores every delivered message. Keep that storage from
    // counting as a peak of the window.
    for (TestNode* node : line_) {
        node->received_messages.clear();
        node->received_messages.reserve(256);
        node->delivery_outcomes.clear();
        node->delivery_outcomes.reserve(64);
    }
    const size_t received_before = ReceivedTotal();
    alloc_trace::ResetPeak();
    const alloc_trace::HeapSample before = alloc_trace::Sample();

    alloc_trace::StartWindow();
    AdvanceTime(superframe_ms * kIdleSuperframes, 0, kStepMs);
    for (int i = 0; i < kTrafficSuperframes; i++) {
        RunTrafficSuperframe(i, superframe_ms);
    }
    alloc_trace::StopWindow();
    const alloc_trace::HeapSample after = alloc_trace::Sample();

    const size_t delivered = ReceivedTotal() - received_before;
    static alloc_trace::WindowReport report;
    alloc_trace::BuildReport(symbols, report);
    const int superframes = kIdleSuperframes + kTrafficSuperframes;
    const double per_node_superframe =
        static_cast<double>(report.library_allocations) /
        (kNodeCount * superframes);
    std::printf(
        "HEAP message_pool=%d superframes=%d library_allocations=%llu "
        "library_bytes=%llu per_node_per_superframe=%.2f "
        "harness_allocations=%llu lost=%llu delivered=%zu\n",
        message_pool ? 1 : 0, superframes,
        static_cast<unsigned long long>(report.library_allocations),
        static_cast<unsigned long long>(report.library_bytes),
        per_node_superframe,
        static_cast<unsigned long long>(report.harness_allocations),
        static_cast<unsigned long long>(report.lost), delivered);
    alloc_trace::PrintReport(symbols, report, 60, 6);
    for (const TestNode* node : line_) {
        const MessagePoolStats stats = node->protocol->GetMessagePoolStats();
        std::printf(
            "HEAP %s pool: messages %zu of %zu at most, events %zu of %zu "
            "at most, refused %u and %u, storage %zu bytes\n",
            node->name.c_str(), stats.messages.high_water_mark,
            stats.messages.capacity, stats.events.high_water_mark,
            stats.events.capacity,
            static_cast<unsigned>(stats.messages.exhausted_count),
            static_cast<unsigned>(stats.events.exhausted_count),
            stats.storage_bytes);
        EXPECT_EQ(stats.messages.exhausted_count, 0u);
        EXPECT_EQ(stats.events.exhausted_count, 0u);
        EXPECT_EQ(stats.messages.invalid_release_count, 0u);
        EXPECT_EQ(stats.events.invalid_release_count, 0u);
        EXPECT_EQ(stats.messages.capacity > 0, message_pool);
    }
    RecordProperty("library_allocations",
                   static_cast<int>(report.library_allocations));
    // Heap of the whole test program, the five nodes and the harness: bytes
    // in use when the window opens, and how far above that the window went
    std::printf(
        "HEAP message_pool=%d live_bytes_at_start=%lld "
        "peak_above_start=%lld live_bytes_at_end=%lld\n",
        message_pool ? 1 : 0, static_cast<long long>(before.live_bytes),
        static_cast<long long>(after.peak_bytes - before.live_bytes),
        static_cast<long long>(after.live_bytes));

    // The pool changes where a frame is stored, not the frame: the same
    // bytes leave the same node at the same time with and without it
    virtual_network_.SetTransmitObserver(nullptr);
    std::printf("HEAP message_pool=%d frames_on_air=%zu\n",
                message_pool ? 1 : 0, frames_.size());
    EXPECT_GT(frames_.size(), 100u);
    if (!message_pool) {
        frames_without_pool_ = frames_;
    } else if (!frames_without_pool_.empty()) {
        ASSERT_EQ(frames_.size(), frames_without_pool_.size());
        size_t different = 0;
        for (size_t i = 0; i < frames_.size(); i++) {
            if (!(frames_[i] == frames_without_pool_[i])) {
                if (different == 0) {
                    ADD_FAILURE()
                        << "Frame " << i << " differs: at "
                        << frames_[i].start_ms << " ms from "
                        << frames_[i].source << " with the pool, at "
                        << frames_without_pool_[i].start_ms << " ms from "
                        << frames_without_pool_[i].source << " without it";
                }
                different++;
            }
        }
        EXPECT_EQ(different, 0u);
    }

    EXPECT_EQ(report.lost, 0u) << "The call stack table overflowed";
    // The traffic of the window reached its destinations: the unicast and
    // reliable messages end to end, the broadcast at the other nodes
    EXPECT_GE(delivered, static_cast<size_t>(2 * kTrafficSuperframes));
    if (message_pool) {
        EXPECT_EQ(report.library_allocations, 0u)
            << "The library allocated from the heap in steady state. The "
               "call stacks are printed above.";
    } else {
        EXPECT_GT(report.library_allocations, 0u)
            << "Without the pool every frame is expected on the heap";
    }
#endif
}

std::vector<HeapSteadyStateTests::AirFrame>
    HeapSteadyStateTests::frames_without_pool_;

INSTANTIATE_TEST_SUITE_P(MessagePool, HeapSteadyStateTests, ::testing::Bool(),
                         [](const ::testing::TestParamInfo<bool>& info) {
                             return info.param ? "On" : "Off";
                         });

/**
 * @brief Lists what the library allocates when the network changes
 *
 * A node joins a formed network, and later a node goes silent until its
 * routes are removed. The library allocations of each window are printed
 * with their call stacks. With the message pool and the working memory
 * reserved at start, neither change takes memory from the heap.
 */
class HeapNetworkChangeTests : public HeapSteadyStateTests {};

TEST_F(HeapNetworkChangeTests, JoinAndLeaveAllocateNothing) {
#if !defined(__linux__)
    GTEST_SKIP() << "Call stacks are attributed on Linux only";
#else
    alloc_trace::SymbolTable symbols;
    ASSERT_TRUE(symbols.IsLoaded());

    CreateLine(/*message_pool=*/true);
    // One more node, in range of the last one, started alone before the
    // window so that its own start is not counted
    TestNode& late =
        CreateNode("N6", 0x1005, NodeRole::NODE_ONLY, PinConfig(),
                   RadioConfig(), [](LoRaMeshProtocolConfig& config) {
                       config.setMessagePoolEnabled(true);
                   });
    for (TestNode* node : line_) {
        SetLinkStatus(*node, late, false);
    }
    for (TestNode* node : line_) {
        ASSERT_TRUE(StartNode(*node));
    }
    bool formed = false;
    for (int attempt = 0; attempt < 6 && !formed; attempt++) {
        formed = WaitForNetworkFormation(line_, kNodeCount - 1);
    }
    ASSERT_TRUE(formed);
    bool converged = false;
    for (int attempt = 0; attempt < 6 && !converged; attempt++) {
        converged = WaitForRoutingStabilization(line_);
    }
    ASSERT_TRUE(converged);
    ASSERT_TRUE(StartNode(late));
    const uint32_t superframe_ms = GetSuperframeDuration(*line_.front());
    AdvanceTime(superframe_ms * 4, 0, kStepMs);

    static alloc_trace::WindowReport join_report;
    alloc_trace::StartWindow();
    SetLinkStatus(*line_.back(), late, true);
    std::vector<TestNode*> all = line_;
    all.push_back(&late);
    bool joined = false;
    for (int attempt = 0; attempt < 10 && !joined; attempt++) {
        joined = WaitForNetworkFormation(all, kNodeCount);
    }
    for (int i = 0; i < 8; i++) {
        AdvanceTime(superframe_ms, 0, kStepMs);
    }
    alloc_trace::StopWindow();
    alloc_trace::BuildReport(symbols, join_report);
    std::printf(
        "HEAPCHANGE join joined=%d library_allocations=%llu "
        "library_bytes=%llu\n",
        joined ? 1 : 0,
        static_cast<unsigned long long>(join_report.library_allocations),
        static_cast<unsigned long long>(join_report.library_bytes));
    alloc_trace::PrintReport(symbols, join_report, 60, 7);
    ASSERT_TRUE(joined);
    EXPECT_EQ(GetHopCount(*line_.front(), late.address), kNodeCount);
    EXPECT_EQ(join_report.lost, 0u);
    EXPECT_EQ(join_report.library_allocations, 0u)
        << "The library allocated from the heap while a node joined";

    static alloc_trace::WindowReport leave_report;
    alloc_trace::StartWindow();
    SetLinkStatus(*line_.back(), late, false);
    // Long enough for the routes to the silent node to time out at its
    // neighbour and for the withdrawal to travel the whole line, twice
    // over. The table is not read meanwhile: reading it through the public
    // API copies it.
    const uint32_t route_timeout_ms = line_.front()
                                          ->protocol->GetServiceConfiguration()
                                          .network_config.route_timeout_ms;
    const int leave_superframes =
        2 *
        (static_cast<int>((route_timeout_ms + 150000) / superframe_ms) + 30);
    std::printf("HEAPCHANGE leave superframes=%d superframe_ms=%u\n",
                leave_superframes, static_cast<unsigned>(superframe_ms));
    for (int i = 0; i < leave_superframes; i++) {
        AdvanceTime(superframe_ms, 0, kStepMs);
    }
    alloc_trace::StopWindow();
    alloc_trace::BuildReport(symbols, leave_report);
    std::printf(
        "HEAPCHANGE leave library_allocations=%llu library_bytes=%llu\n",
        static_cast<unsigned long long>(leave_report.library_allocations),
        static_cast<unsigned long long>(leave_report.library_bytes));
    alloc_trace::PrintReport(symbols, leave_report, 60, 7);
    // The node that went silent is no longer a destination
    EXPECT_EQ(GetHopCount(*line_.front(), late.address), UINT8_MAX);
    EXPECT_EQ(GetHopCount(*line_.back(), late.address), UINT8_MAX);
    EXPECT_EQ(leave_report.lost, 0u);
    EXPECT_EQ(leave_report.library_allocations, 0u)
        << "The library allocated from the heap while a node left";
#endif
}

/**
 * From Start() on: discovery, the election of the manager, joining and the
 * first routing tables of five nodes that start together. The table is not
 * read while the window is open, the clock just runs.
 */
TEST_F(HeapNetworkChangeTests, FormationAfterStartAllocatesNothing) {
#if !defined(__linux__)
    GTEST_SKIP() << "Call stacks are attributed on Linux only";
#else
    alloc_trace::SymbolTable symbols;
    ASSERT_TRUE(symbols.IsLoaded());

    CreateLine(/*message_pool=*/true);
    for (TestNode* node : line_) {
        ASSERT_TRUE(StartNode(*node));
    }

    alloc_trace::StartWindow();
    AdvanceTime(20 * 60 * 1000, 0, kStepMs);
    alloc_trace::StopWindow();
    alloc_trace::WindowReport report;
    alloc_trace::BuildReport(symbols, report);
    std::printf(
        "HEAPCHANGE formation library_allocations=%llu "
        "library_bytes=%llu\n",
        static_cast<unsigned long long>(report.library_allocations),
        static_cast<unsigned long long>(report.library_bytes));
    alloc_trace::PrintReport(symbols, report, 60, 7);

    EXPECT_EQ(GetHopCount(*line_.front(), line_.back()->address),
              kNodeCount - 1);
    EXPECT_EQ(GetHopCount(*line_.back(), line_.front()->address),
              kNodeCount - 1);
    EXPECT_EQ(report.lost, 0u);
    EXPECT_EQ(report.library_allocations, 0u)
        << "The library allocated from the heap while the network formed";
#endif
}

/**
 * A node whose packets are short takes a smaller pool. A longer frame of a
 * neighbour that allows more does not fit one of its message blocks: it
 * takes one of the full-size blocks of the pool and is delivered.
 */
TEST_F(HeapNetworkChangeTests, AShortPacketLimitMakesASmallerPool) {
    TestNode& wide =
        CreateNode("Wide", 0x1000, NodeRole::NETWORK_MANAGER, PinConfig(),
                   RadioConfig(), [](LoRaMeshProtocolConfig& config) {
                       config.setMessagePoolEnabled(true);
                   });
    TestNode& narrow =
        CreateNode("Narrow", 0x1001, NodeRole::NODE_ONLY, PinConfig(),
                   RadioConfig(), [](LoRaMeshProtocolConfig& config) {
                       config.setMessagePoolEnabled(true);
                       config.setMaxPacketSize(51);
                   });
    SetLinkStatus(wide, narrow, true);
    ASSERT_TRUE(StartNode(wide));
    ASSERT_TRUE(StartNode(narrow));

    const MessagePoolStats wide_pool = wide.protocol->GetMessagePoolStats();
    const MessagePoolStats narrow_pool = narrow.protocol->GetMessagePoolStats();
    std::printf("HEAPSHORT storage wide=%zu narrow=%zu blocks=%zu\n",
                wide_pool.storage_bytes, narrow_pool.storage_bytes,
                narrow_pool.messages.capacity);
    EXPECT_EQ(wide_pool.messages.capacity, narrow_pool.messages.capacity);
    EXPECT_LT(2 * narrow_pool.storage_bytes, wide_pool.storage_bytes);

    std::vector<TestNode*> both = {&wide, &narrow};
    bool formed = false;
    for (int attempt = 0; attempt < 8 && !formed; attempt++) {
        formed = WaitForNetworkFormation(both, 1);
    }
    ASSERT_TRUE(formed);
    const uint32_t superframe_ms = GetSuperframeDuration(wide);
    EXPECT_EQ(
        narrow.protocol->GetMessagePoolStats().long_messages.high_water_mark,
        0u);

    // 100 bytes of payload fit the wide node's packets, not a message block
    // of the narrow node
    narrow.received_messages.clear();
    ASSERT_TRUE(wide.protocol->SendData(narrow.address,
                                        std::vector<uint8_t>(100, 0x5A)));
    for (int i = 0; i < 3; i++) {
        AdvanceTime(superframe_ms, 0, kStepMs);
    }
    ASSERT_EQ(narrow.received_messages.size(), 1u);
    EXPECT_EQ(narrow.received_messages[0].GetPayload().size(), 100u);
    MessagePoolStats after_long = narrow.protocol->GetMessagePoolStats();
    EXPECT_GE(after_long.long_messages.high_water_mark, 1u);
    EXPECT_EQ(after_long.long_messages.exhausted_count, 0u);
    EXPECT_EQ(after_long.long_messages.in_use, 0u);

    ASSERT_TRUE(wide.protocol->SendData(narrow.address,
                                        std::vector<uint8_t>(20, 0x5A)));
    for (int i = 0; i < 3; i++) {
        AdvanceTime(superframe_ms, 0, kStepMs);
    }
    EXPECT_EQ(narrow.received_messages.size(), 2u);
    EXPECT_EQ(narrow.protocol->GetMessagePoolStats().messages.in_use, 0u);
}

}  // namespace test
}  // namespace loramesher
