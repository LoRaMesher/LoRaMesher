/**
 * @file c1_test.cpp
 * @brief Conformance of the exported Lean C1 functions, and C1 line networks
 * on the physical channel
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "c1_scenario.hpp"

#ifndef LORAMESHER_LEAN_C1_VECTORS
#error "LORAMESHER_LEAN_C1_VECTORS must name the vector file"
#endif

namespace loramesher {
namespace lean_proto {
namespace {

Bytes FromHex(const std::string& text) {
    Bytes bytes;
    if (text == "-") {
        return bytes;
    }
    for (size_t i = 0; i + 1 < text.size(); i += 2) {
        bytes.push_back(
            static_cast<uint8_t>(std::stoul(text.substr(i, 2), nullptr, 16)));
    }
    return bytes;
}

/// The vector file written by MeshProto/Export/VecMain.lean
struct VectorFile {
    C1Params params;
    std::vector<std::vector<std::string>> records;
    LineScenario scenario;
    std::vector<DeliveryRecord> deliveries;
    std::vector<TransmissionRecord> transmissions;

    static VectorFile Load() {
        std::ifstream input(LORAMESHER_LEAN_C1_VECTORS);
        if (!input) {
            throw std::runtime_error("cannot open " +
                                     std::string(LORAMESHER_LEAN_C1_VECTORS));
        }
        VectorFile file;
        std::string line;
        while (std::getline(input, line)) {
            std::istringstream fields(line);
            std::vector<std::string> record;
            for (std::string field; fields >> field;) {
                record.push_back(field);
            }
            if (record.empty()) {
                continue;
            }
            file.Add(record);
        }
        file.scenario.params = file.params;
        return file;
    }

    void Add(const std::vector<std::string>& r) {
        auto num = [&](size_t i) {
            return std::stoull(r.at(i));
        };
        const std::string& kind = r[0];
        if (kind == "cfg") {
            params = C1Params{num(1), num(2), num(3), num(4),
                              num(5), num(6), num(7), num(8)};
        } else if (kind == "init" || kind == "act" || kind == "recv") {
            records.push_back(r);
        } else if (kind == "node") {
            scenario.boot_slots.resize(num(1) + 1);
            scenario.boot_slots[num(1)] = num(2);
        } else if (kind == "msg") {
            scenario.messages.resize(num(1) + 1);
            scenario.messages[num(1)] = {num(2), static_cast<uint32_t>(num(3)),
                                         static_cast<uint32_t>(num(4))};
        } else if (kind == "horizon") {
            scenario.horizon_slots = num(1);
        } else if (kind == "deliver") {
            deliveries.push_back({num(1), static_cast<uint32_t>(num(2)),
                                  static_cast<uint32_t>(num(3))});
        } else if (kind == "tx") {
            transmissions.push_back({num(1), static_cast<uint32_t>(num(2)),
                                     static_cast<uint32_t>(num(3)), num(4)});
        } else {
            throw std::runtime_error("unknown vector record " + kind);
        }
    }
};

// -- Conformance ----------------------------------------------------------------

TEST(LeanC1ConformanceTest, ExportedFunctionsMatchLeanVectors) {
    const VectorFile file = VectorFile::Load();
    size_t init = 0;
    size_t act = 0;
    size_t recv = 0;
    for (const auto& r : file.records) {
        const uint64_t k = r[0] == "init" ? 0 : std::stoull(r.at(2));
        if (r[0] == "init") {
            ++init;
            const C1Params& c = file.params;
            EXPECT_EQ(
                C1InitBytes(std::stoull(r.at(1)), c.p, c.d, c.w, c.deadline,
                            c.dst_bits, c.src_bits, c.seq_bits, c.age_bits),
                FromHex(r.at(2)))
                << "init " << r[1];
        } else if (r[0] == "act") {
            ++act;
            EXPECT_EQ(C1ActBytes(FromHex(r.at(1)), k, FromHex(r.at(3))),
                      FromHex(r.at(4)))
                << "act at k=" << k << " state " << r[1];
        } else {
            ++recv;
            EXPECT_EQ(C1RecvBytes(FromHex(r.at(1)), k, FromHex(r.at(3))),
                      FromHex(r.at(4)))
                << "recv at k=" << k << " state " << r[1];
        }
    }
    EXPECT_GE(init, 8u);
    EXPECT_GE(act, 100u);
    EXPECT_GE(recv, 100u);
}

TEST(LeanC1ConformanceTest, WordsRoundTripThroughTheStateWrapper) {
    C1Params params;
    C1State state(3, params);
    const C1Action first = state.Act(0, {5, 3});
    ASSERT_EQ(first.kind, C1ActKind::kTransmit);
    EXPECT_EQ(first.header, (C1Header{5, 3, 0, 0}));
    ASSERT_TRUE(first.item.has_value());
    EXPECT_EQ(*first.item, (C1Handle{0, 1}));
    // The self-addressed message is delivered by the next recv
    EXPECT_EQ(state.Recv(0, std::nullopt), (C1Handle{0, 2}));
    EXPECT_EQ(state.Recv(1, std::nullopt), std::nullopt);
}

TEST(LeanC1ConformanceTest, FrameCodecRoundTrips) {
    const C1Header header{7, 2, 513, 4000};
    const Bytes payload{1, 2, 3};
    const Bytes frame = EncodeC1Frame(header, payload);
    EXPECT_EQ(frame.size(), kC1HeaderBytes + payload.size());
    EXPECT_EQ(frame[4], kC1FrameType);
    auto decoded = DecodeC1Frame(frame);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->first, header);
    EXPECT_EQ(decoded->second, payload);
}

// -- Line networks ------------------------------------------------------------------

TEST(LeanC1LineTest, PhysicalChannelReproducesTheLeanReferenceRun) {
    const VectorFile file = VectorFile::Load();
    const LineResult result = RunLine(file.scenario);
    std::cout << result.Report(file.scenario);

    EXPECT_EQ(result.deliveries, file.deliveries);
    EXPECT_EQ(result.transmissions, file.transmissions);
    for (const NodeReport& node : result.nodes) {
        EXPECT_EQ(node.extra_frames, 0u) << "node " << node.node;
    }
}

LineScenario RandomLine(uint32_t seed) {
    LineScenario scenario;
    const size_t count = 10;
    std::mt19937 random(seed);
    std::uniform_int_distribution<uint64_t> boot(
        0, 2 * scenario.params.Period() - 1);
    for (size_t i = 0; i < count; ++i) {
        scenario.boot_slots.push_back(boot(random));
    }
    scenario.messages = {{400, 0, 9},  {400, 9, 0},  {420, 4, 7},  {430, 6, 6},
                         {1000, 2, 8}, {1005, 8, 3}, {1010, 5, 1}, {1010, 5, 9},
                         {1600, 1, 9}, {1600, 7, 2}};
    scenario.horizon_slots = 3500;
    return scenario;
}

TEST(LeanC1LineTest, TenNodesWithRandomBootsDeliverEveryMessageOnce) {
    const LineScenario scenario = RandomLine(2026);
    const LineResult result = RunLine(scenario);
    std::cout << result.Report(scenario);

    ASSERT_EQ(result.deliveries.size(), scenario.messages.size());
    for (size_t m = 0; m < scenario.messages.size(); ++m) {
        const ScenarioMessage& message = scenario.messages[m];
        auto it = std::find_if(
            result.deliveries.begin(), result.deliveries.end(),
            [&](const DeliveryRecord& d) { return d.message == m; });
        ASSERT_NE(it, result.deliveries.end()) << "message " << m;
        EXPECT_EQ(it->node, message.dst) << "message " << m;
        EXPECT_LE(it->slot - message.slot, scenario.params.deadline)
            << "message " << m;
    }
    for (const NodeReport& node : result.nodes) {
        EXPECT_LE(node.max_tx_per_message, scenario.params.w)
            << "node " << node.node;
        EXPECT_EQ(node.duty_cycle_violations, 0u) << "node " << node.node;
        EXPECT_EQ(node.extra_frames, 0u) << "node " << node.node;
    }
    for (const TransmissionRecord& tx : result.transmissions) {
        EXPECT_LE(tx.age, scenario.params.deadline);
    }
}

TEST(LeanC1LineTest, TwoRunsAreIdentical) {
    const LineScenario scenario = RandomLine(7);
    const LineResult first = RunLine(scenario);
    const LineResult second = RunLine(scenario);
    EXPECT_EQ(first.deliveries, second.deliveries);
    EXPECT_EQ(first.transmissions, second.transmissions);
    EXPECT_EQ(first.Report(scenario), second.Report(scenario));
}

}  // namespace
}  // namespace lean_proto
}  // namespace loramesher
