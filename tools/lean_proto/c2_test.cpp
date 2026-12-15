/**
 * @file c2_test.cpp
 * @brief Conformance of the exported Lean C2 functions, and the replay of the
 * Lean reference runs of C2 and C1 by the generic network runner on the
 * physical channel
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "c1_node.hpp"
#include "c2_node.hpp"
#include "network_scenario.hpp"
#include "sim_designs.hpp"

#ifndef LORAMESHER_LEAN_C1_VECTORS
#error "LORAMESHER_LEAN_C1_VECTORS must name the C1 vector file"
#endif
#ifndef LORAMESHER_LEAN_C2_VECTORS
#error "LORAMESHER_LEAN_C2_VECTORS must name the C2 vector file"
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

std::vector<std::vector<std::string>> ReadRecords(const char* path) {
    std::ifstream input(path);
    if (!input) {
        throw std::runtime_error(std::string("cannot open ") + path);
    }
    std::vector<std::vector<std::string>> records;
    std::string line;
    while (std::getline(input, line)) {
        std::istringstream fields(line);
        std::vector<std::string> record;
        for (std::string field; fields >> field;) {
            record.push_back(field);
        }
        if (!record.empty()) {
            records.push_back(record);
        }
    }
    return records;
}

uint64_t Num(const std::vector<std::string>& r, size_t i) {
    return std::stoull(r.at(i));
}

/// The reference run of a vector file: a line whose neighbours hear each
/// other, 100 ms slots
struct ReferenceRun {
    NetworkScenario scenario;
    std::vector<DeliveryRecord> deliveries;
    std::vector<TxRecord> transmissions;
    std::vector<LearnRecord> learns;
    /// node -> (RX slots, slots since boot) over the horizon
    std::map<uint32_t, std::pair<uint64_t, uint64_t>> listening;

    void Add(const std::vector<std::string>& r, bool c2) {
        const std::string& kind = r[0];
        if (kind == "node") {
            scenario.boot_slots.resize(Num(r, 1) + 1);
            scenario.boot_slots[Num(r, 1)] = Num(r, 2);
        } else if (kind == "msg") {
            scenario.messages.resize(Num(r, 1) + 1);
            scenario.messages[Num(r, 1)] = {Num(r, 2),
                                            static_cast<uint32_t>(Num(r, 3)),
                                            static_cast<uint32_t>(Num(r, 4))};
        } else if (kind == "horizon") {
            scenario.horizon_slots = Num(r, 1);
        } else if (kind == "deliver") {
            deliveries.push_back({Num(r, 1), static_cast<uint32_t>(Num(r, 2)),
                                  static_cast<uint32_t>(Num(r, 3))});
        } else if (kind == "tx" && c2) {
            const bool beacon = r.at(3) == "beacon";
            transmissions.push_back(
                {Num(r, 1), static_cast<uint32_t>(Num(r, 2)),
                 beacon ? kBeaconMessage : static_cast<uint32_t>(Num(r, 3)),
                 beacon ? 0 : Num(r, 4), Num(r, 5), Num(r, 6)});
        } else if (kind == "tx") {
            const uint32_t node = static_cast<uint32_t>(Num(r, 2));
            transmissions.push_back({Num(r, 1), node,
                                     static_cast<uint32_t>(Num(r, 3)),
                                     Num(r, 4), node, 0});
        } else if (kind == "learn") {
            learns.push_back({Num(r, 1), static_cast<uint32_t>(Num(r, 2)),
                              Num(r, 3), Num(r, 4)});
        } else if (kind == "listen") {
            listening[static_cast<uint32_t>(Num(r, 1))] = {Num(r, 2),
                                                           Num(r, 3)};
        }
    }

    void Finish() {
        scenario.name = "lean-reference";
        scenario.topology =
            Topology::Line(static_cast<uint32_t>(scenario.boot_slots.size()));
        scenario.timing.slot_ms = 100;
        scenario.payload_bytes = 10;
        std::sort(transmissions.begin(), transmissions.end());
        std::sort(deliveries.begin(), deliveries.end());
        std::sort(learns.begin(), learns.end());
    }
};

struct C2VectorFile {
    C2Params params;
    std::vector<std::vector<std::string>> calls;
    ReferenceRun run;

    static C2VectorFile Load() {
        C2VectorFile file;
        for (const auto& r : ReadRecords(LORAMESHER_LEAN_C2_VECTORS)) {
            if (r[0] == "cfg") {
                file.params.core =
                    C1Params{Num(r, 1), Num(r, 2), Num(r, 3), Num(r, 4),
                             Num(r, 5), Num(r, 6), Num(r, 7), Num(r, 8)};
                file.params.sender_bits = Num(r, 9);
                file.params.phase_bits = Num(r, 10);
                file.params.beacon_period = Num(r, 11);
                file.params.discovery_period = Num(r, 12);
                file.params.forget_time = Num(r, 13);
                file.params.listen_blocks = Num(r, 14);
            } else if (r[0] == "init" || r[0] == "act" || r[0] == "recv") {
                file.calls.push_back(r);
            } else {
                file.run.Add(r, true);
            }
        }
        file.run.Finish();
        return file;
    }
};

// -- Conformance --------------------------------------------------------------

TEST(LeanC2ConformanceTest, ExportedFunctionsMatchLeanVectors) {
    const C2VectorFile file = C2VectorFile::Load();
    size_t init = 0;
    size_t act = 0;
    size_t recv = 0;
    size_t malformed = 0;
    for (const auto& r : file.calls) {
        if (r[0] == "init") {
            ++init;
            EXPECT_EQ(C2InitBytes(Num(r, 1), file.params), FromHex(r.at(2)))
                << "init " << r[1];
            continue;
        }
        const uint64_t k = Num(r, 2);
        const Bytes expected = FromHex(r.at(4));
        malformed += expected.empty() ? 1 : 0;
        if (r[0] == "act") {
            ++act;
            EXPECT_EQ(C2ActBytes(FromHex(r.at(1)), k, FromHex(r.at(3))),
                      expected)
                << "act at k=" << k << " state " << r[1];
        } else {
            ++recv;
            EXPECT_EQ(C2RecvBytes(FromHex(r.at(1)), k, FromHex(r.at(3))),
                      expected)
                << "recv at k=" << k << " state " << r[1];
        }
    }
    EXPECT_EQ(init, 6u);
    EXPECT_GE(act, 40u);
    EXPECT_GE(recv, 250u);
    EXPECT_EQ(malformed, 2u);
}

TEST(LeanC2ConformanceTest, StateWrapperLearnsANeighbourFromABeacon) {
    const C2VectorFile file = C2VectorFile::Load();
    C2State state(3, file.params);
    // A beacon in local slot 0 (record "tx 13 3 beacon - 3 0" of the
    // reference run, node 3 boots at 13)
    const C2Action first = state.Act(0, {});
    ASSERT_EQ(first.kind, C1ActKind::kTransmit);
    EXPECT_FALSE(first.header.data.has_value());
    EXPECT_EQ(first.header.sender, 3u);
    EXPECT_EQ(first.header.phase, 0u);
    EXPECT_FALSE(first.item.has_value());
    EXPECT_TRUE(state.Neighbours().empty());

    // Node 2's first beacon, decoded at node 3's local slot 38: offset 83
    // (record "learn 51 3 2 83" of the reference run, node 3 boots at 13)
    for (uint64_t k = 1; k <= 38; ++k) {
        state.Recv(k - 1, std::nullopt);
        state.Act(k, {});
    }
    C2Header beacon;
    beacon.sender = 2;
    beacon.phase = 0;
    EXPECT_EQ(state.Recv(38, beacon), std::nullopt);
    const std::vector<C2Neighbour> table = state.Neighbours();
    ASSERT_EQ(table.size(), 1u);
    EXPECT_EQ(table[0], (C2Neighbour{2, 83, 38}));
}

TEST(LeanC2ConformanceTest, FrameCodecRoundTrips) {
    C2Header data;
    data.data = C1Header{7, 2, 513, 1148230};
    data.sender = 4;
    data.phase = 42;
    const Bytes payload{1, 2, 3};
    const Bytes frame = EncodeC2Frame(data, payload);
    EXPECT_EQ(frame.size(), kC2DataHeaderBytes + payload.size());
    EXPECT_EQ(frame[4], kC2DataFrameType);
    auto decoded = DecodeC2Frame(frame);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->first, data);
    EXPECT_EQ(decoded->second, payload);

    C2Header beacon;
    beacon.sender = 24;
    beacon.phase = 42;
    const Bytes beacon_frame = EncodeC2Frame(beacon, {});
    EXPECT_EQ(beacon_frame.size(), kC2BeaconBytes);
    auto decoded_beacon = DecodeC2Frame(beacon_frame);
    ASSERT_TRUE(decoded_beacon.has_value());
    EXPECT_EQ(decoded_beacon->first, beacon);
    EXPECT_TRUE(decoded_beacon->second.empty());

    // A C1 frame is not a C2 frame and the other way round
    EXPECT_FALSE(DecodeC2Frame(EncodeC1Frame(C1Header{1, 2, 3, 4}, payload)));
    EXPECT_FALSE(DecodeC1Frame(frame));
}

// -- Reference runs -----------------------------------------------------------

TEST(LeanC2NetworkTest, PhysicalChannelReproducesTheLeanReferenceRun) {
    const C2VectorFile file = C2VectorFile::Load();
    const ReferenceRun& reference = file.run;
    const NetworkResult result =
        RunNetwork<C2Protocol>(reference.scenario, file.params);
    std::cout << result.Report(reference.scenario);

    EXPECT_EQ(result.transmissions, reference.transmissions);
    EXPECT_EQ(result.learns, reference.learns);
    EXPECT_EQ(result.deliveries, reference.deliveries);
    ASSERT_EQ(result.nodes.size(), reference.listening.size());
    for (const NodeOutcome& node : result.nodes) {
        const auto& [rx, slots] = reference.listening.at(node.node);
        EXPECT_EQ(node.rx_slots, rx) << "node " << node.node;
        EXPECT_EQ(node.slots, slots) << "node " << node.node;
        EXPECT_EQ(node.extra_frames, 0u) << "node " << node.node;
        EXPECT_EQ(node.learned_non_neighbours, 0u) << "node " << node.node;
        // Listening in the slot model and in the radio accounting agree
        EXPECT_EQ(node.receive_us, node.rx_slots * 100'000u)
            << "node " << node.node;
    }
    for (const MessageOutcome& message : result.messages) {
        EXPECT_TRUE(message.delivered) << "message " << message.message;
        EXPECT_EQ(message.deliveries, 1u) << "message " << message.message;
        EXPECT_EQ(message.misdeliveries, 0u) << "message " << message.message;
    }
}

TEST(LeanC1NetworkTest, GenericRunnerReproducesTheLeanC1ReferenceRun) {
    C1Params params;
    ReferenceRun reference;
    for (const auto& r : ReadRecords(LORAMESHER_LEAN_C1_VECTORS)) {
        if (r[0] == "cfg") {
            params = C1Params{Num(r, 1), Num(r, 2), Num(r, 3), Num(r, 4),
                              Num(r, 5), Num(r, 6), Num(r, 7), Num(r, 8)};
        } else if (r[0] != "init" && r[0] != "act" && r[0] != "recv") {
            reference.Add(r, false);
        }
    }
    reference.Finish();
    const NetworkResult result =
        RunNetwork<C1Protocol>(reference.scenario, params);
    std::cout << result.Report(reference.scenario);

    EXPECT_EQ(result.transmissions, reference.transmissions);
    EXPECT_EQ(result.deliveries, reference.deliveries);
    for (const NodeOutcome& node : result.nodes) {
        // C1 never sleeps after boot
        EXPECT_EQ(node.sleep_slots, 0u) << "node " << node.node;
        EXPECT_EQ(node.rx_slots + node.tx_slots, node.slots)
            << "node " << node.node;
        EXPECT_EQ(node.receive_us, node.rx_slots * 100'000u)
            << "node " << node.node;
    }
}

// -- Measured scenarios -------------------------------------------------------

TEST(LeanScenarioDesignTest, ConstantsMatchTheLeanBoundsEvaluator) {
    // Values printed by MeshProto/C2/SimBounds.lean for the same designs
    const Design line = LineDesign();
    EXPECT_EQ(line.Period(), 961u);
    EXPECT_EQ(line.DiscoveryTime(), 12493u);
    EXPECT_EQ(line.Live(), 30u);
    EXPECT_EQ(line.Hop(), 29791u);
    EXPECT_EQ(line.Deadline(), 280613u);
    const Design grid = GridDesign();
    EXPECT_EQ(grid.Period(), 1849u);
    EXPECT_EQ(grid.DiscoveryTime(), 24037u);
    EXPECT_EQ(grid.Live(), 75u);
    EXPECT_EQ(grid.Hop(), 140524u);
    EXPECT_EQ(grid.Deadline(), 1148230u);
    EXPECT_EQ(grid.topology.Neighbours()[12].size(), 4u);
    EXPECT_EQ(grid.topology.HopsTo(0)[24], 8u);
}

TEST(LeanScenarioDesignTest, TrafficMeetsTheLoadOfTheBounds) {
    for (const Design& design : {LineDesign(), GridDesign()}) {
        const DesignedScenario designed = ScenarioOf(design, 1);
        const uint64_t last_boot =
            *std::max_element(designed.scenario.boot_slots.begin(),
                              designed.scenario.boot_slots.end());
        std::map<uint32_t, uint32_t> per_source;
        for (const ScenarioMessage& message : designed.scenario.messages) {
            EXPECT_GT(message.slot, last_boot);
            EXPECT_LT(message.slot, design.horizon);
            EXPECT_NE(message.src, message.dst);
            ++per_source[message.src];
        }
        for (const auto& [source, count] : per_source) {
            EXPECT_LE(count, design.rho) << design.name << " node " << source;
        }
        // Delta bounds the neighbours of every receiver
        for (const auto& neighbours : design.topology.Neighbours()) {
            EXPECT_LE(neighbours.size(), design.delta);
        }
        const auto hops = design.topology.HopsTo(design.sink);
        EXPECT_EQ(*std::max_element(hops.begin(), hops.end()), design.hmax);
    }
}

TEST(LeanC2NetworkTest, TwoRunsAreIdentical) {
    C2VectorFile file = C2VectorFile::Load();
    NetworkScenario scenario = file.run.scenario;
    std::mt19937 random(11);
    std::uniform_int_distribution<uint64_t> boot(0, 241);
    for (uint64_t& slot : scenario.boot_slots) {
        slot = boot(random);
    }
    scenario.horizon_slots = 4000;
    const NetworkResult first = RunNetwork<C2Protocol>(scenario, file.params);
    const NetworkResult second = RunNetwork<C2Protocol>(scenario, file.params);
    EXPECT_TRUE(first.SameAs(second));
    EXPECT_EQ(first.Report(scenario), second.Report(scenario));
    EXPECT_FALSE(first.learns.empty());
}

}  // namespace
}  // namespace lean_proto
}  // namespace loramesher
