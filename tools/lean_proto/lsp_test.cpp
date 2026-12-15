/**
 * @file lsp_test.cpp
 * @brief Conformance of the exported Lean LSP functions, the replay of the
 * Lean reference run of LSP by the generic network runner on the physical
 * channel, and the measured LSP scenario designs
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
#include "lsp_designs.hpp"
#include "lsp_node.hpp"
#include "network_scenario.hpp"

#ifndef LORAMESHER_LEAN_LSP_VECTORS
#error "LORAMESHER_LEAN_LSP_VECTORS must name the LSP vector file"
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

/// "a:b,c:d" (or "-") as entries
std::vector<std::pair<uint64_t, uint64_t>> Entries(const std::string& text) {
    std::vector<std::pair<uint64_t, uint64_t>> entries;
    if (text == "-") {
        return entries;
    }
    std::istringstream in(text);
    for (std::string item; std::getline(in, item, ',');) {
        const size_t colon = item.find(':');
        entries.emplace_back(std::stoull(item.substr(0, colon)),
                             std::stoull(item.substr(colon + 1)));
    }
    return entries;
}

/// The vector file of MeshProto/LSP/VecMain.lean: parameters, calls and the
/// reference run of a 6-node line (100 ms slots on the physical channel)
struct LspVectorFile {
    LspParams params;
    Bytes param_bytes;
    std::vector<std::vector<std::string>> calls;
    NetworkScenario scenario;
    std::vector<bool> alarm;  ///< per message
    std::vector<uint64_t> requested;
    std::vector<TxRecord> transmissions;
    std::vector<LearnRecord> learns;
    std::vector<FreezeRecord> freezes;
    std::vector<DeliveryRecord> deliveries;
    std::map<uint32_t, std::pair<uint64_t, uint64_t>> listening;

    static LspVectorFile Load() {
        LspVectorFile file;
        for (const auto& r : ReadRecords(LORAMESHER_LEAN_LSP_VECTORS)) {
            const std::string& kind = r[0];
            if (kind == "cfg") {
                Words words;
                for (size_t i = 1; i < r.size(); ++i) {
                    words.push_back(Num(r, i));
                }
                file.param_bytes = ToBytes(words);
                LspParams& p = file.params;
                p = LspParams{
                    words.at(0),  words.at(1),  words.at(2),  words.at(3),
                    words.at(4),  words.at(5),  words.at(6),  words.at(7),
                    words.at(8),  words.at(9),  words.at(10), words.at(11),
                    words.at(12), words.at(13), words.at(14), words.at(15),
                    words.at(16), words.at(17), words.at(18)};
            } else if (kind == "init" || kind == "initbad" || kind == "act" ||
                       kind == "recv") {
                file.calls.push_back(r);
            } else if (kind == "node") {
                file.scenario.boot_slots.resize(Num(r, 1) + 1);
                file.scenario.boot_slots[Num(r, 1)] = Num(r, 2);
            } else if (kind == "msg") {
                const size_t i = Num(r, 1);
                file.scenario.messages.resize(i + 1);
                file.scenario.messages[i] = {Num(r, 2),
                                             static_cast<uint32_t>(Num(r, 3)),
                                             static_cast<uint32_t>(Num(r, 4))};
                file.alarm.resize(i + 1);
                file.alarm[i] = r.at(5) == "alarm";
                file.requested.resize(i + 1);
                file.requested[i] = Num(r, 6);
            } else if (kind == "horizon") {
                file.scenario.horizon_slots = Num(r, 1);
            } else if (kind == "tx") {
                const bool beacon = r.at(3) == "beacon";
                TxRecord tx{
                    Num(r, 1),
                    static_cast<uint32_t>(Num(r, 2)),
                    beacon ? kBeaconMessage : static_cast<uint32_t>(Num(r, 3)),
                    beacon ? 0 : Num(r, 4),
                    Num(r, 5),
                    Num(r, 6)};
                tx.seq = beacon ? 0 : Num(r, 7);
                tx.entries = Entries(r.at(8));
                file.transmissions.push_back(tx);
            } else if (kind == "learn") {
                file.learns.push_back({Num(r, 1),
                                       static_cast<uint32_t>(Num(r, 2)),
                                       Num(r, 3), Num(r, 4)});
            } else if (kind == "freeze") {
                file.freezes.push_back(
                    {Num(r, 1), static_cast<uint32_t>(Num(r, 2)), Num(r, 3)});
            } else if (kind == "deliver") {
                file.deliveries.push_back({Num(r, 1),
                                           static_cast<uint32_t>(Num(r, 2)),
                                           static_cast<uint32_t>(Num(r, 3))});
            } else if (kind == "listen") {
                file.listening[static_cast<uint32_t>(Num(r, 1))] = {Num(r, 2),
                                                                    Num(r, 3)};
            }
        }
        file.scenario.name = "lean-lsp-reference";
        file.scenario.topology = Topology::Line(
            static_cast<uint32_t>(file.scenario.boot_slots.size()));
        file.scenario.timing.slot_ms = 100;
        file.scenario.payload_bytes = 10;
        file.scenario.duty_cycle_budget = 0.10;
        std::sort(file.transmissions.begin(), file.transmissions.end());
        std::sort(file.learns.begin(), file.learns.end());
        std::sort(file.freezes.begin(), file.freezes.end());
        std::sort(file.deliveries.begin(), file.deliveries.end());
        return file;
    }
};

// -- Conformance --------------------------------------------------------------

TEST(LeanLspConformanceTest, ExportedFunctionsMatchLeanVectors) {
    const LspVectorFile file = LspVectorFile::Load();
    EXPECT_EQ(file.params.ToWords(), *ToWords(file.param_bytes));
    size_t init = 0;
    size_t act = 0;
    size_t recv = 0;
    size_t malformed = 0;
    for (const auto& r : file.calls) {
        if (r[0] == "init") {
            ++init;
            EXPECT_EQ(LspInitBytes(Num(r, 1), file.param_bytes),
                      FromHex(r.at(2)))
                << "init " << r[1];
            continue;
        }
        if (r[0] == "initbad") {
            ++malformed;
            EXPECT_EQ(LspInitBytes(Num(r, 1), FromHex(r.at(2))),
                      FromHex(r.at(3)));
            continue;
        }
        const uint64_t k = Num(r, 2);
        const Bytes expected = FromHex(r.at(4));
        malformed += expected.empty() ? 1 : 0;
        if (r[0] == "act") {
            ++act;
            EXPECT_EQ(LspActBytes(FromHex(r.at(1)), k, FromHex(r.at(3))),
                      expected)
                << "act at k=" << k << " state " << r[1];
        } else {
            ++recv;
            EXPECT_EQ(LspRecvBytes(FromHex(r.at(1)), k, FromHex(r.at(3))),
                      expected)
                << "recv at k=" << k << " state " << r[1];
        }
    }
    EXPECT_EQ(init, 6u);
    EXPECT_GE(act, 20u);
    EXPECT_GE(recv, 250u);
    EXPECT_EQ(malformed, 3u);
}

TEST(LeanLspConformanceTest, StateWrapperFollowsTheClassConvention) {
    const LspVectorFile file = LspVectorFile::Load();
    LspParams params = file.params;
    params.switch_slot = 4;  // short mode from local slot 4
    params.freeze_slot = 4;
    LspState state(3, params);
    EXPECT_FALSE(state.FrozenResidue().has_value());
    // Local slot 0 (even): an alarm; local slot 1 (odd): telemetry
    state.Act(0, {5});
    state.Recv(0, std::nullopt);
    state.Act(1, {6});
    state.Recv(1, std::nullopt);
    std::vector<LspHeader> sent;
    for (uint64_t k = 2; k < 40; ++k) {
        const LspAction action = state.Act(k, {});
        if (action.kind == C1ActKind::kTransmit && action.header.data) {
            sent.push_back(action.header);
        }
        state.Recv(k, std::nullopt);
    }
    ASSERT_TRUE(state.FrozenResidue().has_value());
    EXPECT_EQ(*state.FrozenResidue(), 0u);  // no known node: residue 0
    // Priority: the alarm first, then the telemetry message, one per frame
    ASSERT_EQ(sent.size(), 2u);
    EXPECT_EQ(sent[0].data->dst, 5u);
    EXPECT_TRUE(LspIsAlarmSeq(sent[0].data->seq));
    EXPECT_EQ(sent[1].data->dst, 6u);
    EXPECT_FALSE(LspIsAlarmSeq(sent[1].data->seq));
    EXPECT_TRUE(LspHeaderConforms(sent[0], params));

    // The hand-over slot of each class
    EXPECT_EQ(LspHandOverSlot(100, 10, true), 100u);
    EXPECT_EQ(LspHandOverSlot(100, 10, false), 101u);
    EXPECT_EQ(LspHandOverSlot(101, 10, true), 102u);
    EXPECT_EQ(LspHandOverSlot(5, 10, false), 11u);
}

TEST(LeanLspConformanceTest, FrameCodecRoundTrips) {
    LspHeader data;
    data.data = C1Header{12, 24, 17, 7499};
    data.sender = 13;
    data.phase = 288;
    data.entries = {{7, 16}, {8, 0}, {12, 3}, {18, 9}};
    const Bytes payload{1, 2, 3, 4, 5, 6, 7, 8};
    const Bytes frame = EncodeLspFrame(data, payload);
    EXPECT_EQ(frame.size(), kLspDataHeaderBytes + 8 + payload.size());
    EXPECT_EQ(frame[4], kLspDataFrameType);
    auto decoded = DecodeLspFrame(frame);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->first, data);
    EXPECT_EQ(decoded->second, payload);

    LspHeader beacon;
    beacon.sender = 24;
    beacon.phase = 100;
    beacon.entries = {{19, 2}};
    const Bytes beacon_frame = EncodeLspFrame(beacon, {});
    EXPECT_EQ(beacon_frame.size(), kLspBeaconHeaderBytes + 2);
    auto decoded_beacon = DecodeLspFrame(beacon_frame);
    ASSERT_TRUE(decoded_beacon.has_value());
    EXPECT_EQ(decoded_beacon->first, beacon);
    EXPECT_TRUE(decoded_beacon->second.empty());

    // Truncated, C1 and C2 frames are not LSP frames, and the other way round
    EXPECT_FALSE(DecodeLspFrame(Bytes(frame.begin(), frame.begin() + 15)));
    EXPECT_FALSE(DecodeLspFrame(EncodeC1Frame(C1Header{1, 2, 3, 4}, payload)));
    C2Header c2;
    c2.sender = 3;
    EXPECT_FALSE(DecodeLspFrame(EncodeC2Frame(c2, {})));
    EXPECT_FALSE(DecodeC1Frame(frame));
    EXPECT_FALSE(DecodeC2Frame(frame));
    EXPECT_FALSE(DecodeC2Frame(beacon_frame));

    // Conformance to the frame fields
    const LspParams params;
    EXPECT_TRUE(LspHeaderConforms(data, params));
    LspHeader wide = data;
    wide.phase = 512;  // 9 bits
    EXPECT_FALSE(LspHeaderConforms(wide, params));
    wide = data;
    wide.entries.push_back({1, 1});  // chunk 4
    EXPECT_FALSE(LspHeaderConforms(wide, params));
}

// -- Reference run ------------------------------------------------------------

TEST(LeanLspNetworkTest, PhysicalChannelReproducesTheLeanReferenceRun) {
    const LspVectorFile file = LspVectorFile::Load();
    const NetworkResult result =
        RunNetwork<LspProtocol>(file.scenario, file.params);
    std::cout << result.Report(file.scenario);

    EXPECT_EQ(result.transmissions, file.transmissions);
    EXPECT_EQ(result.learns, file.learns);
    EXPECT_EQ(result.freezes, file.freezes);
    EXPECT_EQ(result.deliveries, file.deliveries);
    EXPECT_EQ(result.nonconforming_frames, 0u);
    ASSERT_EQ(result.nodes.size(), file.listening.size());
    for (const NodeOutcome& node : result.nodes) {
        const auto& [rx, slots] = file.listening.at(node.node);
        EXPECT_EQ(node.rx_slots, rx) << "node " << node.node;
        EXPECT_EQ(node.slots, slots) << "node " << node.node;
        EXPECT_EQ(node.sleep_slots, 0u) << "node " << node.node;
        EXPECT_EQ(node.extra_frames, 0u) << "node " << node.node;
        EXPECT_EQ(node.learned_non_neighbours, 0u) << "node " << node.node;
        EXPECT_EQ(node.receive_us, node.rx_slots * 100'000u)
            << "node " << node.node;
        EXPECT_LE(node.max_tx_per_message, 1u) << "node " << node.node;
    }
    // The class of every data frame is the class of its message
    for (const TxRecord& tx : result.transmissions) {
        if (tx.message != kBeaconMessage) {
            EXPECT_EQ(LspIsAlarmSeq(tx.seq), file.alarm.at(tx.message))
                << "message " << tx.message;
        }
    }
    // Hand-over slots follow the class convention
    for (size_t m = 0; m < file.scenario.messages.size(); ++m) {
        const ScenarioMessage& message = file.scenario.messages[m];
        EXPECT_EQ(message.slot,
                  LspHandOverSlot(file.requested[m],
                                  file.scenario.boot_slots[message.src],
                                  file.alarm[m]))
            << "message " << m;
    }
}

TEST(LeanLspNetworkTest, TwoRunsAreIdentical) {
    const LspVectorFile file = LspVectorFile::Load();
    NetworkScenario scenario = file.scenario;
    std::mt19937 random(11);
    std::uniform_int_distribution<uint64_t> boot(0, 109);
    for (uint64_t& slot : scenario.boot_slots) {
        slot = boot(random);
    }
    for (ScenarioMessage& message : scenario.messages) {
        message.slot = std::max(message.slot, uint64_t{110});
    }
    const NetworkResult first = RunNetwork<LspProtocol>(scenario, file.params);
    const NetworkResult second = RunNetwork<LspProtocol>(scenario, file.params);
    EXPECT_TRUE(first.SameAs(second));
    EXPECT_EQ(first.Report(scenario), second.Report(scenario));
    EXPECT_EQ(first.freezes.size(), scenario.boot_slots.size());
}

// -- Measured scenarios -------------------------------------------------------

TEST(LeanLspDesignTest, ConstantsMatchTheLeanBoundsEvaluator) {
    // Values printed by MeshProto/LSP/SimBounds.lean for the same designs
    const LspParams line = LspParamsOf(LspLineDesign());
    EXPECT_EQ(line.Period(), 272u);
    EXPECT_EQ(LspBootSkew(line), 543u);
    EXPECT_EQ(line.forget_time, 274u);
    EXPECT_EQ(line.freeze_slot, 7655u);
    EXPECT_EQ(line.switch_slot, 8198u);
    EXPECT_EQ(line.alarm_deadline, 750u);
    EXPECT_EQ(line.telemetry_deadline, 7500u);
    for (const LspDesign& design : {LspGridDesign(), LspHiddenGridDesign()}) {
        const LspParams grid = LspParamsOf(design);
        EXPECT_EQ(grid.freeze_slot, 15860u);
        EXPECT_EQ(grid.switch_slot, 16403u);
        EXPECT_EQ(grid.schedule, 17u);
        EXPECT_EQ(grid.chunk, 4u);
    }
}

/// Most entries of @p slots in any window of @p window slots
uint64_t MostInWindow(std::vector<uint64_t> slots, uint64_t window) {
    std::sort(slots.begin(), slots.end());
    uint64_t best = 0;
    size_t first = 0;
    for (size_t i = 0; i < slots.size(); ++i) {
        while (slots[i] >= slots[first] + window) {
            ++first;
        }
        best = std::max<uint64_t>(best, i - first + 1);
    }
    return best;
}

TEST(LeanLspDesignTest, TrafficMeetsTheLoadsOfTheBounds) {
    for (const LspDesign& design :
         {LspLineDesign(), LspGridDesign(), LspHiddenGridDesign()}) {
        const LspParams params = LspParamsOf(design);
        const uint64_t Da = params.alarm_deadline;
        const uint64_t Dt = params.telemetry_deadline;
        for (uint32_t seed : {1u, 2u}) {
            const LspDesignedScenario designed = LspScenarioOf(design, seed);
            const auto& boots = designed.scenario.boot_slots;
            const uint64_t first =
                *std::min_element(boots.begin(), boots.end());
            const uint64_t last = *std::max_element(boots.begin(), boots.end());
            EXPECT_LE(last - first, LspBootSkew(params));
            const auto hops = design.topology.HopsTo(design.sink);
            std::vector<uint64_t> alarms;
            std::vector<uint64_t> telemetry;
            std::map<uint32_t, std::vector<uint64_t>> alarms_of;
            std::map<uint32_t, std::vector<uint64_t>> telemetry_of;
            for (size_t m = 0; m < designed.scenario.messages.size(); ++m) {
                const ScenarioMessage& message = designed.scenario.messages[m];
                const bool alarm = designed.kinds[m] == "alarm";
                // Created after agreement (T1 = last boot), before the horizon
                EXPECT_GE(message.slot, last + params.switch_slot);
                EXPECT_LT(message.slot + Dt, design.horizon);
                EXPECT_NE(message.src, message.dst);
                EXPECT_LE(hops[message.src], design.hmax);
                // The class convention
                EXPECT_EQ((message.slot - boots[message.src]) % 2 == 0, alarm);
                EXPECT_LE(message.slot, designed.requested[m] + 1);
                (alarm ? alarms : telemetry).push_back(message.slot);
                (alarm ? alarms_of : telemetry_of)[message.src].push_back(
                    message.slot);
            }
            EXPECT_EQ(alarms.size(), 2u * design.lambda_a);
            EXPECT_LE(MostInWindow(alarms, Da + 1), design.lambda_a);
            EXPECT_LE(MostInWindow(telemetry, Dt + 1), design.lambda_t);
            EXPECT_LE(MostInWindow(alarms, Da + Dt + 1), design.lambda_at);
            for (const auto& [source, slots] : alarms_of) {
                EXPECT_LE(MostInWindow(slots, Da + 1), design.rho_a);
            }
            for (const auto& [source, slots] : telemetry_of) {
                EXPECT_LE(MostInWindow(slots, Dt + 1), design.rho_t);
            }
        }
        for (const auto& neighbours : design.topology.Neighbours()) {
            EXPECT_LE(neighbours.size(), design.delta);
        }
        const auto hops = design.topology.HopsTo(design.sink);
        EXPECT_EQ(*std::max_element(hops.begin(), hops.end()), design.hmax);
    }
}

}  // namespace
}  // namespace lean_proto
}  // namespace loramesher
