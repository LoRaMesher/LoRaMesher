/**
 * @file data_band_bench_fixture.hpp
 * @brief Fixture that measures end-to-end delay and slot safety for the
 *        data band order
 */
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <functional>
#include <mutex>
#include <queue>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../test_routing/routing_test_fixture.hpp"
#include "types/messages/loramesher/data_header.hpp"

namespace loramesher {
namespace test {

/// One setting of the data band order under measurement
struct BenchVariant {
    const char* name;
    bool interleaved;
};

struct BenchParam {
    BenchVariant variant;
    uint32_t seed;
};

inline std::string BenchParamName(
    const ::testing::TestParamInfo<BenchParam>& info) {
    return std::string(info.param.variant.name) + "_s" +
           std::to_string(info.param.seed);
}

inline std::vector<BenchParam> AllBenchParams() {
    static const BenchVariant kVariants[] = {
        {"off", false},
        {"interleaved", true},
    };
    static const uint32_t kSeeds[] = {42, 7, 2024};
    std::vector<BenchParam> params;
    for (const auto& variant : kVariants) {
        for (uint32_t seed : kSeeds) {
            params.push_back({variant, seed});
        }
    }
    return params;
}

/**
 * @brief Builds a network for one variant and seed, sends traffic and prints
 *        the measured delays and safety counters
 *
 * Results are printed as `[SAMPLE]` lines (one per message) and one `[NET]`
 * line per test, to be aggregated over variants and seeds.
 */
class DataBandBenchFixture : public RoutingTestFixture,
                             public ::testing::WithParamInterface<BenchParam> {
   protected:
    using ProtocolState = protocols::lora_mesh::INetworkService::ProtocolState;
    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
    using Edge = std::pair<int, int>;

    struct Reception {
        uint32_t time_ms;
        AddressType source;
        uint32_t id;
    };

    struct Flow {
        std::string name;
        int from;
        int to;
    };

    static constexpr AddressType kBaseAddress = 0x1000;
    static constexpr uint32_t kStepMs = 10;

    /// Every scenario and seed runs only when LORAMESHER_BAND_BENCH_FULL=1
    static bool FullRun() {
        const char* value = std::getenv("LORAMESHER_BAND_BENCH_FULL");
        return value != nullptr && value[0] == '1';
    }

    void SetUp() override {
        RoutingTestFixture::SetUp();
        UseTestSeed(GetParam().seed);
        const std::string name =
            ::testing::UnitTest::GetInstance()->current_test_info()->name();
        const bool quick =
            name.rfind("Line3/", 0) == 0 && GetParam().seed == 42;
        if (!quick && !FullRun()) {
            GTEST_SKIP() << "Long-running benchmark; set "
                            "LORAMESHER_BAND_BENCH_FULL=1 to run it";
        }
    }

    void TearDown() override {
        virtual_network_.SetTransmitObserver(nullptr);
        virtual_network_.SetDropFilter(nullptr);
        on_step_ = nullptr;
        RoutingTestFixture::TearDown();
    }

    void OnTimeAdvanced() override {
        if (on_step_) {
            on_step_();
        }
    }

    // --- Topologies --------------------------------------------------------

    static std::vector<Edge> LineEdges(int n) {
        std::vector<Edge> edges;
        for (int i = 0; i + 1 < n; i++) {
            edges.push_back({i, i + 1});
        }
        return edges;
    }

    static std::vector<Edge> RingEdges(int n) {
        std::vector<Edge> edges = LineEdges(n);
        edges.push_back({n - 1, 0});
        return edges;
    }

    /// Binary tree: node i has children 2i + 1 and 2i + 2
    static std::vector<Edge> TreeEdges(int n) {
        std::vector<Edge> edges;
        for (int i = 1; i < n; i++) {
            edges.push_back({(i - 1) / 2, i});
        }
        return edges;
    }

    /// Line whose nodes stand in the given physical order
    static std::vector<Edge> PathEdges(const std::vector<int>& order) {
        std::vector<Edge> edges;
        for (size_t i = 0; i + 1 < order.size(); i++) {
            edges.push_back({order[i], order[i + 1]});
        }
        return edges;
    }

    // --- Network construction ----------------------------------------------

    /// Settings a derived fixture applies to every node Build() creates
    virtual void CustomizeNodeConfig(LoRaMeshProtocolConfig& /* config */) {}

    /// Radio settings of every node Build() creates
    virtual RadioConfig NodeRadioConfig() const { return RadioConfig(); }

    /**
     * @brief Create @p n nodes (node 0 is the manager) linked by @p edges
     */
    void Build(const std::string& scenario, int n,
               const std::vector<Edge>& edges) {
        scenario_ = scenario;
        const BenchVariant variant = GetParam().variant;
        const uint8_t max_hops = max_hops_;
        auto customizer = [this, variant, n,
                           max_hops](LoRaMeshProtocolConfig& config) {
            if (max_hops != 0) {
                config.setMaxHops(max_hops);
            } else if (n > config.getMaxHops()) {
                // A line of n nodes has routes of n - 1 hops
                config.setMaxHops(static_cast<uint8_t>(n));
            }
            config.setDataBandOrder(variant.interleaved
                                        ? DataBandOrder::INTERLEAVED
                                        : DataBandOrder::ASCENDING);
            CustomizeNodeConfig(config);
        };
        for (int i = 0; i < n; i++) {
            const AddressType address =
                static_cast<AddressType>(kBaseAddress + i);
            CreateNode("N" + std::to_string(i), address,
                       i == 0 ? NodeRole::NETWORK_MANAGER : NodeRole::NODE_ONLY,
                       PinConfig(), NodeRadioConfig(), customizer);
            net_.push_back(nodes_.back().get());
        }
        receptions_.assign(n, {});
        for (int i = 0; i < n; i++) {
            InstallReceiveCallback(i);
            for (int j = i + 1; j < n; j++) {
                SetLinkStatus(*net_[i], *net_[j], false);
            }
        }
        for (const auto& edge : edges) {
            Link(edge.first, edge.second, true);
        }
        virtual_network_.SetTransmitObserver(
            [this](uint32_t source, uint32_t start, uint32_t toa,
                   const std::vector<uint8_t>& data) {
                OnTransmit(source, start, toa, data);
            });
    }

    void InstallReceiveCallback(int index) {
        net_[index]->protocol->SetDataReceivedCallback(
            [this, index](AddressType source,
                          const std::vector<uint8_t>& data) {
                if (data.size() < 4) {
                    return;
                }
                const uint32_t id = static_cast<uint32_t>(data[0]) |
                                    static_cast<uint32_t>(data[1]) << 8 |
                                    static_cast<uint32_t>(data[2]) << 16 |
                                    static_cast<uint32_t>(data[3]) << 24;
                receptions_[index].push_back(
                    {GetRTOS().getTickCount(), source, id});
            });
    }

    void Link(int a, int b, bool active) {
        std::lock_guard<std::mutex> lock(air_mutex_);
        SetLinkStatus(*net_[a], *net_[b], active);
        const Edge edge{std::min(a, b), std::max(a, b)};
        if (active) {
            links_.insert(edge);
        } else {
            links_.erase(edge);
        }
    }

    bool Linked(int a, int b) const {
        return links_.count({std::min(a, b), std::max(a, b)}) > 0;
    }

    int Size() const { return static_cast<int>(net_.size()); }

    std::vector<std::vector<int>> Distances() const {
        const int n = Size();
        std::vector<std::vector<int>> dist(n, std::vector<int>(n, -1));
        for (int s = 0; s < n; s++) {
            std::queue<int> open;
            dist[s][s] = 0;
            open.push(s);
            while (!open.empty()) {
                const int u = open.front();
                open.pop();
                for (int v = 0; v < n; v++) {
                    if (dist[s][v] < 0 && Linked(u, v)) {
                        dist[s][v] = dist[s][u] + 1;
                        open.push(v);
                    }
                }
            }
        }
        return dist;
    }

    protocols::lora_mesh::NetworkService* Net(int index) {
        return net_[index]->protocol->GetNetworkServiceForTest();
    }

    bool InNetwork(int index) {
        const auto state = net_[index]->protocol->GetState();
        return state == ProtocolState::NORMAL_OPERATION ||
               state == ProtocolState::NETWORK_MANAGER;
    }

    uint32_t Now() { return GetRTOS().getTickCount(); }

    uint32_t SlotMs() { return GetSlotDuration(*net_[0]); }

    uint32_t SuperframeSlots() {
        return static_cast<uint32_t>(net_[0]->protocol->GetSlotTable().size());
    }

    uint32_t SuperframeMs() { return SuperframeSlots() * SlotMs(); }

    /// Advance until @p condition holds or @p superframes have passed
    bool RunUntil(uint32_t superframes, std::function<bool()> condition) {
        const uint32_t timeout = superframes * SuperframeMs();
        return AdvanceTime(timeout, timeout, kStepMs, 0, std::move(condition));
    }

    void RunSuperframes(uint32_t superframes) {
        RunUntil(superframes, []() { return false; });
    }

    /// Every pair of nodes holds a route with the hop count of the topology
    bool RoutesConverged() {
        const auto dist = Distances();
        for (int i = 0; i < Size(); i++) {
            if (!InNetwork(i)) {
                return false;
            }
            for (int j = 0; j < Size(); j++) {
                if (i != j && GetHopCount(*net_[i], net_[j]->address) !=
                                  static_cast<uint8_t>(dist[i][j])) {
                    return false;
                }
            }
        }
        return true;
    }

    bool WaitConverged(uint32_t superframes) {
        if (!RunUntil(superframes, [this]() {
                return RoutesConverged() && CountTableViolations() == 0 &&
                       CountListeningGaps() == 0;
            })) {
            return false;
        }
        RunSuperframes(2);
        return RoutesConverged() && CountListeningGaps() == 0;
    }

    /// Start every node at once and wait for routes to converge
    bool FormNaturally(bool wait_for_routes = true) {
        for (auto* node : net_) {
            if (!StartNode(*node)) {
                return false;
            }
        }
        if (!WaitForNetworkFormation(net_, Size() - 1)) {
            return false;
        }
        formed_at_ms_ = Now();
        return !wait_for_routes || WaitConverged(60);
    }

    /**
     * @brief Let the nodes join one at a time, in the order of their number
     *
     * A node that is not a neighbour of the manager joins through a
     * temporary link to it, removed once the node is in the network. Node i
     * joins i-th, so it gets control index i whatever its place in the
     * topology.
     */
    bool FormInIndexOrder() {
        if (!StartNode(*net_[0]) || !RunUntilState(0, 20000)) {
            return false;
        }
        for (int i = 1; i < Size(); i++) {
            const bool temporary = !Linked(0, i);
            if (temporary) {
                Link(0, i, true);
            }
            if (!StartNode(*net_[i])) {
                return false;
            }
            const uint32_t timeout = GetDiscoveryTimeout(*net_[i]) * 6;
            if (!RunUntilState(i, timeout)) {
                return false;
            }
            // The join is complete once the manager lists the node
            RunUntil(4, [this, i]() {
                return Net(0)->GetAllocatedControlSlots() >= i + 1;
            });
            if (temporary) {
                Link(0, i, false);
            }
        }
        formed_at_ms_ = Now();
        return WaitConverged(120);
    }

    bool RunUntilState(int index, uint32_t timeout_ms) {
        return AdvanceTime(timeout_ms, timeout_ms, kStepMs, 0,
                           [this, index]() { return InNetwork(index); });
    }

    // --- Traffic -----------------------------------------------------------

    size_t LargePayloadSize() {
        const size_t header = BaseHeader::Size() + DataHeader::DataFieldsSize();
        const size_t max_packet = net_[0]
                                      ->protocol->GetServiceConfiguration()
                                      .network_config.max_packet_size;
        // Leaves room for the larger header of reliable and broadcast data
        return max_packet - header - 8;
    }

    std::vector<uint8_t> MakePayload(uint32_t id, size_t size) {
        std::vector<uint8_t> payload(std::max<size_t>(size, 4), 0xA5);
        payload[0] = static_cast<uint8_t>(id);
        payload[1] = static_cast<uint8_t>(id >> 8);
        payload[2] = static_cast<uint8_t>(id >> 16);
        payload[3] = static_cast<uint8_t>(id >> 24);
        return payload;
    }

    const Reception* FindReception(int node, uint32_t id) const {
        for (const auto& reception : receptions_[node]) {
            if (reception.id == id) {
                return &reception;
            }
        }
        return nullptr;
    }

    /// Advance to the start of @p slot of the manager's superframe
    void WaitForSlot(uint16_t slot) {
        auto* manager = net_[0]->protocol.get();
        const uint32_t timeout = 2 * SuperframeMs();
        AdvanceTime(timeout, timeout, 5, 0, [manager, slot]() {
            return manager->GetCurrentSlot() != slot;
        });
        AdvanceTime(timeout, timeout, 5, 0, [manager, slot]() {
            return manager->GetCurrentSlot() == slot;
        });
    }

    /// First slot of the data band and its length, from the manager's table
    std::pair<uint16_t, uint16_t> DataBand() {
        const auto table = net_[0]->protocol->GetSlotTable();
        // The manager holds control index 0: its control TX slot opens the
        // control band
        uint16_t start = 0;
        while (start < table.size() &&
               table[start].type != SlotType::CONTROL_TX) {
            start++;
        }
        const uint16_t control = Net(0)->GetAllocatedControlSlots();
        start = static_cast<uint16_t>(start + control);
        const uint16_t length = static_cast<uint16_t>(2 * control);
        return {start, length};
    }

    /// Slot at which a message is handed to the sender, by phase number
    uint16_t PhaseSlot(int phase) {
        const auto [start, length] = DataBand();
        switch (phase) {
            case 0:
                return 0;
            case 1:
                return static_cast<uint16_t>(start + length / 4);
            case 2:
                return static_cast<uint16_t>(start + (3 * length) / 4);
            default:
                return static_cast<uint16_t>(start + length + 1);
        }
    }

    void PrintSample(const std::string& flow, const char* payload, int phase,
                     int hops, bool delivered, uint32_t delay_ms) {
        const BenchParam& param = GetParam();
        printf(
            "[SAMPLE] scenario=%s variant=%s seed=%u flow=%s payload=%s "
            "phase=%d hops=%d delivered=%d delay_ms=%u slot_ms=%u "
            "sf_slots=%u\n",
            scenario_.c_str(), param.variant.name, param.seed, flow.c_str(),
            payload, phase, hops, delivered ? 1 : 0, delay_ms, SlotMs(),
            SuperframeSlots());
        fflush(stdout);
        samples_++;
        delivered_ += delivered ? 1 : 0;
    }

    /**
     * @brief Send one message at the given phase and wait for its delivery
     *
     * @return true if the destination received it
     */
    bool MeasureUnicast(const Flow& flow, bool large, int phase) {
        const int hops = Distances()[flow.from][flow.to];
        WaitForSlot(PhaseSlot(phase));
        const uint32_t id = next_id_++;
        const uint32_t sent_at = Now();
        Result sent =
            SendMessage(*net_[flow.from], *net_[flow.to],
                        MakePayload(id, large ? LargePayloadSize() : 8));
        EXPECT_TRUE(sent) << sent.GetErrorMessage();
        const bool delivered = sent && RunUntil(hops + 4, [this, &flow, id]() {
                                   return FindReception(flow.to, id) != nullptr;
                               });
        const uint32_t delay =
            delivered ? FindReception(flow.to, id)->time_ms - sent_at : 0;
        PrintSample(flow.name, large ? "large" : "small", phase, hops,
                    delivered, delay);
        return delivered;
    }

    /**
     * @brief Send one small message in the middle of @p slot and wait for it
     *
     * The sample is printed with the slot number as its phase.
     */
    bool MeasureUnicastFromSlot(const Flow& flow, uint16_t slot) {
        const int hops = Distances()[flow.from][flow.to];
        WaitForSlot(slot);
        AdvanceTime(SlotMs() / 2, 0, 5);
        const uint32_t id = next_id_++;
        const uint32_t sent_at = Now();
        Result sent =
            SendMessage(*net_[flow.from], *net_[flow.to], MakePayload(id, 8));
        EXPECT_TRUE(sent) << sent.GetErrorMessage();
        const bool delivered = sent && RunUntil(hops + 4, [this, &flow, id]() {
                                   return FindReception(flow.to, id) != nullptr;
                               });
        PrintSample(
            flow.name, "small", slot, hops, delivered,
            delivered ? FindReception(flow.to, id)->time_ms - sent_at : 0);
        return delivered;
    }

    /**
     * @brief Send one reliable message and wait for its acknowledgement
     *
     * Prints the delay of the data (flow name) and of the acknowledgement
     * back at the sender (flow name + "-ack").
     */
    bool MeasureReliable(const Flow& flow, int phase) {
        const int hops = Distances()[flow.from][flow.to];
        WaitForSlot(PhaseSlot(phase));
        const uint32_t id = next_id_++;
        const uint32_t sent_at = Now();
        TestNode& sender = *net_[flow.from];
        const size_t outcomes_before = sender.delivery_outcomes.size();
        char addr_str[8];
        snprintf(addr_str, sizeof(addr_str), "0x%04X", sender.address);
        GetRTOS().SetCurrentTaskNodeAddress(addr_str);
        const auto message_id = sender.protocol->SendReliable(
            net_[flow.to]->address, MakePayload(id, 8), 3);
        GetRTOS().SetCurrentTaskNodeAddress("0xFFFF");
        if (message_id.source == 0) {
            // Refused by the sender, for instance with no route under loss
            PrintSample(flow.name, "small", phase, hops, false, 0);
            PrintSample(flow.name + "-ack", "small", phase, hops, false, 0);
            return false;
        }
        uint32_t acked_at = 0;
        const bool finished = RunUntil(8 * hops + 8, [&]() {
            if (sender.delivery_outcomes.size() > outcomes_before) {
                acked_at = Now();
                return true;
            }
            return false;
        });
        const Reception* reception = FindReception(flow.to, id);
        PrintSample(flow.name, "small", phase, hops, reception != nullptr,
                    reception ? reception->time_ms - sent_at : 0);
        const bool acked =
            finished && sender.delivery_outcomes.back().outcome ==
                            protocols::reliability::Outcome::Delivered;
        PrintSample(flow.name + "-ack", "small", phase, hops, acked,
                    acked ? acked_at - sent_at : 0);
        return acked;
    }

    /**
     * @brief Broadcast one message and wait until every other node has it
     *
     * The delay is the time until the last node received it.
     */
    bool MeasureBroadcast(const std::string& name, int from, int phase) {
        WaitForSlot(PhaseSlot(phase));
        const uint32_t id = next_id_++;
        const uint32_t sent_at = Now();
        TestNode& sender = *net_[from];
        char addr_str[8];
        snprintf(addr_str, sizeof(addr_str), "0x%04X", sender.address);
        GetRTOS().SetCurrentTaskNodeAddress(addr_str);
        const auto payload = MakePayload(id, 8);
        Result sent = sender.protocol->SendBroadcast(payload);
        GetRTOS().SetCurrentTaskNodeAddress("0xFFFF");
        EXPECT_TRUE(sent) << sent.GetErrorMessage();
        auto missing = [this, from, id]() {
            int count = 0;
            for (int i = 0; i < Size(); i++) {
                count += (i != from && FindReception(i, id) == nullptr) ? 1 : 0;
            }
            return count;
        };
        const auto dist = Distances();
        int depth = 0;
        for (int i = 0; i < Size(); i++) {
            depth = std::max(depth, dist[from][i]);
        }
        const bool delivered =
            RunUntil(depth + 4, [&]() { return missing() == 0; });
        uint32_t last = sent_at;
        for (int i = 0; i < Size(); i++) {
            if (const Reception* reception = FindReception(i, id)) {
                last = std::max(last, reception->time_ms);
            }
        }
        PrintSample(name, "small", phase, depth, delivered, last - sent_at);
        return delivered;
    }

    // --- Safety counters ---------------------------------------------------

    static bool IsDataBandType(uint8_t type) {
        return (type & 0xF0) == 0x10 ||
               type == static_cast<uint8_t>(MessageType::ACK);
    }

    static bool IsControlBandType(uint8_t type) {
        return type == static_cast<uint8_t>(MessageType::ROUTE_TABLE);
    }

    int IndexOf(uint32_t address) const {
        return static_cast<int>(address) - kBaseAddress;
    }

    /// Two transmitters reach one receiver, or each other
    bool ShareAReceiver(int a, int b) const {
        if (Linked(a, b)) {
            return true;
        }
        for (int r = 0; r < Size(); r++) {
            if (r != a && r != b && Linked(a, r) && Linked(b, r)) {
                return true;
            }
        }
        return false;
    }

    void OnTransmit(uint32_t source, uint32_t start, uint32_t toa,
                    const std::vector<uint8_t>& data) {
        std::lock_guard<std::mutex> lock(air_mutex_);
        const uint8_t type = data.size() > 4 ? data[4] : 0;
        const int index = IndexOf(source);
        while (!air_.empty() && air_.front().end + 10000 < start) {
            air_.pop_front();
        }
        for (const auto& other : air_) {
            if (other.source == index || other.end <= start ||
                other.start >= start + toa ||
                !ShareAReceiver(index, other.source)) {
                continue;
            }
            if (IsDataBandType(type) || IsDataBandType(other.type)) {
                data_overlaps_++;
                if (overlap_log_.size() < 6) {
                    char line[160];
                    snprintf(line, sizeof(line),
                             "t=%u N%d type 0x%02X over N%d type 0x%02X", start,
                             index, type, other.source, other.type);
                    overlap_log_.push_back(line);
                }
            } else if (IsControlBandType(type) ||
                       IsControlBandType(other.type)) {
                control_overlaps_++;
            }
        }
        air_.push_back({index, start, start + toa, type});
        if (IsDataBandType(type)) {
            data_frames_++;
        }
    }

    /**
     * @brief Number of disagreements between the slot tables of the nodes
     *
     * Counts tables of another length than the manager's, slots in which two
     * nodes hold a data or control TX slot, and data RX slots whose expected
     * sender does not transmit in that slot.
     */
    int CountTableViolations() {
        std::vector<int> members;
        std::vector<std::vector<types::protocols::lora_mesh::SlotAllocation>>
            tables(Size());
        for (int i = 0; i < Size(); i++) {
            if (InNetwork(i)) {
                tables[i] = net_[i]->protocol->GetSlotTable();
                members.push_back(i);
            }
        }
        int violations = 0;
        const size_t length = tables[0].size();
        for (int i : members) {
            if (tables[i].size() != length) {
                violations++;
            }
        }
        for (size_t slot = 0; slot < length; slot++) {
            int data_tx = 0;
            int control_tx = 0;
            for (int i : members) {
                if (slot >= tables[i].size()) {
                    continue;
                }
                const auto& entry = tables[i][slot];
                data_tx += entry.type == SlotType::TX ? 1 : 0;
                control_tx += entry.type == SlotType::CONTROL_TX ? 1 : 0;
                if (entry.type == SlotType::RX) {
                    const int sender = IndexOf(entry.target_address);
                    if (sender < 0 || sender >= Size() ||
                        slot >= tables[sender].size() ||
                        tables[sender][slot].type != SlotType::TX) {
                        violations++;
                    }
                }
            }
            violations += data_tx > 1 ? 1 : 0;
            violations += control_tx > 1 ? 1 : 0;
        }
        return violations;
    }

    /**
     * @brief Data TX slots a linked neighbour does not listen to
     *
     * A node listens to a neighbour once it holds an active direct route to
     * it, so gaps are expected while routes are still being learned.
     */
    int CountListeningGaps() {
        int gaps = 0;
        for (int a = 0; a < Size(); a++) {
            if (!InNetwork(a)) {
                continue;
            }
            const auto sender = net_[a]->protocol->GetSlotTable();
            for (int b = 0; b < Size(); b++) {
                if (a == b || !Linked(a, b) || !InNetwork(b)) {
                    continue;
                }
                const auto listener = net_[b]->protocol->GetSlotTable();
                for (size_t slot = 0; slot < sender.size(); slot++) {
                    if (sender[slot].type == SlotType::TX &&
                        (slot >= listener.size() ||
                         listener[slot].type != SlotType::RX ||
                         listener[slot].target_address != net_[a]->address)) {
                        gaps++;
                    }
                }
            }
        }
        return gaps;
    }

    std::string ControlIndices() {
        std::string text;
        for (int i = 0; i < Size(); i++) {
            text += (i ? "," : "") +
                    std::to_string(Net(i)->GetMyControlSlotIndex());
        }
        return text;
    }

    int ManagerCount() {
        int count = 0;
        for (auto* node : net_) {
            count +=
                node->protocol->GetState() == ProtocolState::NETWORK_MANAGER
                    ? 1
                    : 0;
        }
        return count;
    }

    int MemberCount() {
        int count = 0;
        for (int i = 0; i < Size(); i++) {
            count += InNetwork(i) ? 1 : 0;
        }
        return count;
    }

    /// Print the per-network summary line
    void PrintNetwork(int table_violations_seen = 0) {
        const BenchParam& param = GetParam();
        printf(
            "[NET] scenario=%s variant=%s seed=%u nodes=%d members=%d "
            "managers=%d indices=%s slot_ms=%u sf_slots=%u samples=%d "
            "delivered=%d data_frames=%u data_overlaps=%u control_overlaps=%u "
            "table_violations_end=%d table_violations_seen=%d "
            "listening_gaps_end=%d\n",
            scenario_.c_str(), param.variant.name, param.seed, Size(),
            MemberCount(), ManagerCount(), ControlIndices().c_str(), SlotMs(),
            SuperframeSlots(), samples_, delivered_, data_frames_.load(),
            data_overlaps_.load(), control_overlaps_.load(),
            CountTableViolations(), table_violations_seen,
            CountListeningGaps());
        for (const auto& line : overlap_log_) {
            printf("[OVERLAP] scenario=%s variant=%s seed=%u %s\n",
                   scenario_.c_str(), param.variant.name, param.seed,
                   line.c_str());
        }
        fflush(stdout);
    }

    /// Checks that hold for every variant in a network without disturbance
    void ExpectHealthyNetwork() {
        EXPECT_EQ(ManagerCount(), 1);
        EXPECT_EQ(MemberCount(), Size());
        EXPECT_EQ(CountTableViolations(), 0);
        EXPECT_EQ(CountListeningGaps(), 0);
        EXPECT_EQ(data_overlaps_.load(), 0u)
            << "two nodes in range of one receiver sent in one data slot";
    }

    struct AirRecord {
        int source;
        uint32_t start;
        uint32_t end;
        uint8_t type;
    };

    std::string scenario_;
    std::vector<TestNode*> net_;
    std::set<Edge> links_;
    std::vector<std::vector<Reception>> receptions_;
    std::function<void()> on_step_;
    /// Hop limit of every node (0 = the default, raised to the node count)
    uint8_t max_hops_ = 0;
    uint32_t next_id_ = 1;
    uint32_t formed_at_ms_ = 0;
    int samples_ = 0;
    int delivered_ = 0;

    std::mutex air_mutex_;
    std::deque<AirRecord> air_;
    std::vector<std::string> overlap_log_;
    std::atomic<uint32_t> data_frames_{0};
    std::atomic<uint32_t> data_overlaps_{0};
    std::atomic<uint32_t> control_overlaps_{0};
};

}  // namespace test
}  // namespace loramesher
