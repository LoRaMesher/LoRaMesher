/**
 * @file lsc_test.cpp
 * @brief Conformance of the exported Lean LSC functions, the replay of the
 * Lean reference run of LSC (a line with hidden interferers) by the generic
 * network runner on the physical channel, and the measured LSC scenario
 * designs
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

#include "lsc_designs.hpp"
#include "lsc_node.hpp"
#include "lsp_node.hpp"
#include "network_scenario.hpp"

#ifndef LORAMESHER_LEAN_LSC_VECTORS
#error "LORAMESHER_LEAN_LSC_VECTORS must name the LSC vector file"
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

/// The vector file of MeshProto/LSC/VecMain.lean: parameters, calls and the
/// reference run of a 6-node line whose nodes two apart are hidden
/// interferers (100 ms slots; links at -4 dB SNR, the pairs two apart at
/// -8 dB: below the SF7 sensitivity, within the 6 dB capture threshold)
struct LscVectorFile {
    LscParams params;
    Bytes param_bytes;
    std::vector<std::vector<std::string>> calls;
    NetworkScenario scenario;
    std::vector<bool> alarm;  ///< per message
    std::vector<uint64_t> requested;
    std::vector<TxRecord> transmissions;
    std::vector<LearnRecord> learns;
    std::vector<FreezeRecord> freezes;
    std::vector<DeliveryRecord> deliveries;
    size_t three_hop_events = 0;
    std::map<uint32_t, std::pair<uint64_t, uint64_t>> listening;

    static LscVectorFile Load() {
        LscVectorFile file;
        for (const auto& r : ReadRecords(LORAMESHER_LEAN_LSC_VECTORS)) {
            const std::string& kind = r[0];
            if (kind == "cfg") {
                Words words;
                for (size_t i = 1; i < r.size(); ++i) {
                    words.push_back(Num(r, i));
                }
                file.param_bytes = ToBytes(words);
                file.params.ls = LspParams{
                    words.at(0),  words.at(1),  words.at(2),  words.at(3),
                    words.at(4),  words.at(5),  words.at(6),  words.at(7),
                    words.at(8),  words.at(9),  words.at(10), words.at(11),
                    words.at(12), words.at(13), words.at(14), words.at(15),
                    words.at(16), words.at(17), words.at(18)};
                file.params.c1 = words.at(19);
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
            } else if (kind == "far3") {
                ++file.three_hop_events;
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
        file.scenario.name = "lean-lsc-reference";
        file.scenario.topology = Topology::Line(
            static_cast<uint32_t>(file.scenario.boot_slots.size()));
        file.scenario.timing.slot_ms = 100;
        file.scenario.payload_bytes = 10;
        file.scenario.duty_cycle_budget = 0.10;
        // Hidden interferers two apart, as in Lean's model
        file.scenario.link_snr_db = -4.0;
        file.scenario.weak_snr_db = -8.0;
        std::sort(file.transmissions.begin(), file.transmissions.end());
        std::sort(file.learns.begin(), file.learns.end());
        std::sort(file.freezes.begin(), file.freezes.end());
        std::sort(file.deliveries.begin(), file.deliveries.end());
        return file;
    }
};

uint64_t MaxFrameAirtimeUs(size_t entries, size_t payload_bytes) {
    return test::sim::TimeOnAirUs(
        static_cast<uint16_t>(kLspDataHeaderBytes + 2 * entries +
                              payload_bytes),
        7, 125000, 5, 8, true, true, false);
}

// -- Conformance --------------------------------------------------------------

TEST(LeanLscConformanceTest, ExportedFunctionsMatchLeanVectors) {
    const LscVectorFile file = LscVectorFile::Load();
    EXPECT_EQ(file.params.ToWords(), *ToWords(file.param_bytes));
    EXPECT_EQ(file.params.ToWords().size(), 20u);
    size_t init = 0;
    size_t act = 0;
    size_t recv = 0;
    size_t malformed = 0;
    for (const auto& r : file.calls) {
        if (r[0] == "init") {
            ++init;
            EXPECT_EQ(LscInitBytes(Num(r, 1), file.param_bytes),
                      FromHex(r.at(2)))
                << "init " << r[1];
            continue;
        }
        if (r[0] == "initbad") {
            ++malformed;
            EXPECT_EQ(LscInitBytes(Num(r, 1), FromHex(r.at(2))),
                      FromHex(r.at(3)));
            continue;
        }
        const uint64_t k = Num(r, 2);
        const Bytes expected = FromHex(r.at(4));
        malformed += expected.empty() ? 1 : 0;
        if (r[0] == "act") {
            ++act;
            EXPECT_EQ(LscActBytes(FromHex(r.at(1)), k, FromHex(r.at(3))),
                      expected)
                << "act at k=" << k << " state " << r[1];
        } else {
            ++recv;
            EXPECT_EQ(LscRecvBytes(FromHex(r.at(1)), k, FromHex(r.at(3))),
                      expected)
                << "recv at k=" << k << " state " << r[1];
        }
    }
    EXPECT_EQ(init, 6u);
    EXPECT_GE(act, 40u);
    EXPECT_GE(recv, 300u);
    EXPECT_EQ(malformed, 3u);
}

TEST(LeanLscConformanceTest, StateWrapperLearnsThreeHopsAndKeepsTheClasses) {
    const LscVectorFile file = LscVectorFile::Load();
    LscParams params = file.params;
    params.ls.switch_slot = 4;  // short mode from local slot 4
    params.ls.freeze_slot = 4;
    const uint64_t S = params.ls.schedule;

    // In learn mode, a frame of node 1 listing its neighbour 0 and, marked,
    // the two-hop node 4 gives a neighbour, a two-hop and a three-hop entry
    LscState learner(3, params);
    LspHeader heard;
    heard.sender = 1;
    heard.phase = 1 * S + 2;
    heard.entries = {{0, 2}, {4, S + 3}};
    learner.Recv(0, heard);
    ASSERT_EQ(learner.Neighbours().size(), 1u);
    EXPECT_EQ(learner.Neighbours()[0].id, 1u);
    ASSERT_EQ(learner.FarEntries().size(), 1u);
    EXPECT_EQ(learner.FarEntries()[0].id, 0u);
    EXPECT_EQ(learner.FarEntries()[0].via, 1u);
    ASSERT_EQ(learner.ThreeHopEntries().size(), 1u);
    EXPECT_EQ(learner.ThreeHopEntries()[0].id, 4u);
    EXPECT_EQ(learner.ThreeHopEntries()[0].relay, 1u);

    // The class convention and the priority, as LSP's
    LscState state(3, params);
    EXPECT_FALSE(state.FrozenResidue().has_value());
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
    ASSERT_EQ(sent.size(), 2u);
    EXPECT_EQ(sent[0].data->dst, 5u);
    EXPECT_TRUE(LspIsAlarmSeq(sent[0].data->seq));
    EXPECT_EQ(sent[1].data->dst, 6u);
    EXPECT_FALSE(LspIsAlarmSeq(sent[1].data->seq));
    EXPECT_TRUE(LscHeaderConforms(sent[0], params));
}

TEST(LeanLscConformanceTest, FrameCodecRoundTrips) {
    const LscParams params = LscParamsOf(LscHiddenGridDesign());
    const uint64_t S = params.ls.schedule;
    LspHeader data;
    data.data = C1Header{12, 24, 18, 4799};
    data.sender = 13;
    data.phase = S * S - 1;
    for (uint64_t i = 0; i < params.c1; ++i) {
        data.entries.push_back({i, i});
    }
    for (uint64_t i = 0; i < params.c1 * params.c1; ++i) {
        data.entries.push_back({8 + i, S + i});
    }
    const Bytes payload{1, 2, 3, 4, 5, 6, 7, 8};
    const Bytes frame = EncodeLscFrame(data, payload);
    // 20 entries: 61 bytes, 112.9 ms at SF7, within the 125 ms slot
    EXPECT_EQ(frame.size(), 61u);
    EXPECT_EQ(frame[4], kLscDataFrameType);
    EXPECT_EQ(MaxFrameAirtimeUs(20, 8), 112896u);
    EXPECT_LE(MaxFrameAirtimeUs(20, 8) + 10'000, 125'000u);
    auto decoded = DecodeLscFrame(frame);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->first, data);
    EXPECT_EQ(decoded->second, payload);
    EXPECT_TRUE(LscHeaderConforms(data, params));

    LspHeader beacon;
    beacon.sender = 24;
    beacon.phase = 100;
    beacon.entries = {{19, 2}, {14, S + 5}};
    const Bytes beacon_frame = EncodeLscFrame(beacon, {});
    EXPECT_EQ(beacon_frame.size(), kLspBeaconHeaderBytes + 4);
    auto decoded_beacon = DecodeLscFrame(beacon_frame);
    ASSERT_TRUE(decoded_beacon.has_value());
    EXPECT_EQ(decoded_beacon->first, beacon);

    // LSP frames are not LSC frames, and the other way round
    EXPECT_FALSE(DecodeLscFrame(EncodeLspFrame(data, payload)));
    EXPECT_FALSE(DecodeLscFrame(EncodeLspFrame(beacon, {})));
    EXPECT_FALSE(DecodeLspFrame(frame));
    EXPECT_FALSE(DecodeLspFrame(beacon_frame));
    EXPECT_FALSE(DecodeLscFrame(Bytes(frame.begin(), frame.begin() + 30)));

    // Conformance: at most c1 + c1 c1 entries, residues below 2^9
    LspHeader wide = data;
    wide.entries.push_back({1, 1});
    EXPECT_FALSE(LscHeaderConforms(wide, params));
    wide = data;
    wide.phase = 512;
    EXPECT_FALSE(LscHeaderConforms(wide, params));
}

// -- Reference run ------------------------------------------------------------

TEST(LeanLscNetworkTest, PhysicalChannelReproducesTheLeanReferenceRun) {
    const LscVectorFile file = LscVectorFile::Load();
    const NetworkResult result =
        RunNetwork<LscProtocol>(file.scenario, file.params);
    std::cout << result.Report(file.scenario);

    EXPECT_GE(file.three_hop_events, 10u);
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
    // Hidden interferers are active: frames are lost to collisions
    EXPECT_GT(result.losses
                  .lost[static_cast<size_t>(test::sim::LossCause::kCollision)],
              0u);
    // The class of every data frame is the class of its message
    for (const TxRecord& tx : result.transmissions) {
        if (tx.message != kBeaconMessage) {
            EXPECT_EQ(LspIsAlarmSeq(tx.seq), file.alarm.at(tx.message))
                << "message " << tx.message;
        }
    }
    for (size_t m = 0; m < file.scenario.messages.size(); ++m) {
        const ScenarioMessage& message = file.scenario.messages[m];
        EXPECT_EQ(message.slot,
                  LspHandOverSlot(file.requested[m],
                                  file.scenario.boot_slots[message.src],
                                  file.alarm[m]))
            << "message " << m;
    }
}

TEST(LeanLscNetworkTest, TwoRunsAreIdentical) {
    const LscVectorFile file = LscVectorFile::Load();
    NetworkScenario scenario = file.scenario;
    std::mt19937 random(11);
    std::uniform_int_distribution<uint64_t> boot(0, 341);
    for (uint64_t& slot : scenario.boot_slots) {
        slot = boot(random);
    }
    for (ScenarioMessage& message : scenario.messages) {
        message.slot = std::max(message.slot, uint64_t{342});
    }
    const NetworkResult first = RunNetwork<LscProtocol>(scenario, file.params);
    const NetworkResult second = RunNetwork<LscProtocol>(scenario, file.params);
    EXPECT_TRUE(first.SameAs(second));
    EXPECT_EQ(first.Report(scenario), second.Report(scenario));
    EXPECT_EQ(first.freezes.size(), scenario.boot_slots.size());
}

// -- Measured scenarios -------------------------------------------------------

TEST(LeanLscDesignTest, ConstantsMatchTheLeanBoundsEvaluator) {
    // Values printed by MeshProto/LSC/SimBounds.lean for the same designs
    const LscParams line = LscParamsOf(LscLineDesign());
    EXPECT_EQ(line.Period(), 406u);
    EXPECT_EQ(LscBootSkew(line), 811u);
    EXPECT_EQ(line.ls.forget_time, 408u);
    EXPECT_EQ(line.ls.freeze_slot, 16700u);
    EXPECT_EQ(line.ls.switch_slot, 17511u);
    EXPECT_EQ(line.ls.alarm_deadline, 480u);
    EXPECT_EQ(line.ls.telemetry_deadline, 4800u);
    EXPECT_EQ(LscFirstTraffic(LscLineDesign()), 18728u);
    EXPECT_EQ(LscHorizon(LscLineDesign()), 29328u);
    for (const LscDesign& design :
         {LscGridDesign(), LscHiddenGridFastDesign()}) {
        const LscParams grid = LscParamsOf(design);
        EXPECT_EQ(grid.ls.freeze_slot, 35030u);
        EXPECT_EQ(grid.ls.switch_slot, 35841u);
        EXPECT_EQ(LscHorizon(design), 47658u);
    }
    const LscParams hidden = LscParamsOf(LscHiddenGridDesign());
    EXPECT_EQ(hidden.Period(), 1640u);
    EXPECT_EQ(LscConvergeSlots(1640, 25), 137875u);  // LSC.Cost.tconv_ref
    EXPECT_EQ(hidden.ls.freeze_slot, 141154u);
    EXPECT_EQ(hidden.ls.switch_slot, 144433u);
    EXPECT_EQ(LscHorizon(LscHiddenGridDesign()), 159952u);
    for (const LscDesign& design :
         {LscLineDesign(), LscGridDesign(), LscHiddenGridDesign()}) {
        const LscParams params = LscParamsOf(design);
        EXPECT_EQ(params.ls.schedule, 21u);
        EXPECT_EQ(params.c1, 4u);
        EXPECT_EQ(params.ls.chunk, 20u);
        // The longest frame fits the slot with its guard
        EXPECT_LE(MaxFrameAirtimeUs(params.ls.chunk, design.payload_bytes) +
                      design.guard_ms * 1000,
                  design.slot_ms * 1000u);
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

TEST(LeanLscDesignTest, TrafficMeetsTheLoadsOfTheBounds) {
    for (const LscDesign& design :
         {LscLineDesign(), LscGridDesign(), LscHiddenGridDesign(),
          LscHiddenGridFastDesign()}) {
        const LscParams params = LscParamsOf(design);
        const uint64_t Da = params.ls.alarm_deadline;
        const uint64_t Dt = params.ls.telemetry_deadline;
        for (uint32_t seed : {1u, 2u}) {
            const LspDesignedScenario designed = LscScenarioOf(design, seed);
            const auto& boots = designed.scenario.boot_slots;
            const uint64_t first =
                *std::min_element(boots.begin(), boots.end());
            const uint64_t last = *std::max_element(boots.begin(), boots.end());
            EXPECT_LE(last - first, LscBootSkew(params));
            const auto hops = design.topology.HopsTo(design.sink);
            std::vector<uint64_t> alarms;
            std::vector<uint64_t> telemetry;
            std::map<uint32_t, std::vector<uint64_t>> alarms_of;
            std::map<uint32_t, std::vector<uint64_t>> telemetry_of;
            for (size_t m = 0; m < designed.scenario.messages.size(); ++m) {
                const ScenarioMessage& message = designed.scenario.messages[m];
                const bool alarm = designed.kinds[m] == "alarm";
                EXPECT_GE(message.slot, last + params.ls.switch_slot);
                EXPECT_LE(message.slot + (alarm ? Da : Dt),
                          designed.scenario.horizon_slots);
                EXPECT_NE(message.src, message.dst);
                EXPECT_LE(hops[message.src], design.hmax);
                EXPECT_EQ((message.slot - boots[message.src]) % 2 == 0, alarm);
                EXPECT_LE(message.slot, designed.requested[m] + 1);
                (alarm ? alarms : telemetry).push_back(message.slot);
                (alarm ? alarms_of : telemetry_of)[message.src].push_back(
                    message.slot);
            }
            EXPECT_EQ(alarms.size(), 2u * design.lambda_a);
            EXPECT_EQ(MostInWindow(alarms, Da + 1), design.lambda_a);
            EXPECT_EQ(MostInWindow(telemetry, Dt + 1), design.lambda_t);
            EXPECT_EQ(MostInWindow(alarms, Da + Dt + 1), design.lambda_at);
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
        // The latency condition of LSC.universal: Lambda_a is the largest
        EXPECT_LE(design.hmax * (design.lambda_a * params.ls.schedule + 1) + 1,
                  Da);
        EXPECT_GT(
            design.hmax * ((design.lambda_a + 1) * params.ls.schedule + 1) + 1,
            Da);
    }
}

}  // namespace
}  // namespace lean_proto
}  // namespace loramesher
