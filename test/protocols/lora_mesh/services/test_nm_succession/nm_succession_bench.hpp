/**
 * @file nm_succession_bench.hpp
 * @brief Scenario runner that measures the loss of the Network Manager
 *
 * Runs one scenario on the virtual network with ranked succession off or on
 * and returns the same measurements for both, so the two can be compared.
 */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../test_routing/routing_test_fixture.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"

namespace loramesher {
namespace test {

/**
 * @brief What happens to the network in a scenario
 */
enum class FailureKind {
    kManagerDies,            ///< The manager is powered off
    kManagerAndFirstRank,    ///< Manager and control slot index 1 powered off
    kOneWayNextToFirstRank,  ///< Manager off, index 2 stops hearing index 1
    kManagerReturnsLinks,    ///< Manager isolated, then in range again
    kManagerReturnsReboot,   ///< Manager powered off, then booted again
    kSplit,                  ///< One link cut, both halves keep running
    kNone,                   ///< Nothing fails (cost in normal operation)
};

/**
 * @brief One scenario: a topology and what fails in it
 *
 * Node 0 creates the network. The other nodes join in breadth-first order
 * from node 0, so control slot index i belongs to the i-th node of that
 * order.
 */
struct Scenario {
    std::string name;
    int nodes = 0;
    std::vector<std::pair<int, int>> edges;
    FailureKind kind = FailureKind::kManagerDies;
    /// Superframes observed after the failure
    int window_superframes = 30;
    /// Frame loss on every link, applied three superframes before the failure
    float loss = 0.0f;
    /// Node that starts joining just before the failure (-1: none)
    int late_joiner = -1;
    /// Superframes from the failure to the second event (return or heal)
    int second_event_superframes = 0;
    /// kSplit: the link that is cut
    std::pair<int, int> split_link = {0, 0};
    /// Hop limit of every node (0: the default of the test fixture)
    uint8_t max_hops = 0;
};

/**
 * @brief Measurements of one run. Times are counted from the failure.
 */
struct Metrics {
    bool formed = false;
    uint32_t superframe_ms = 0;
    int alive = 0;
    /// A node other than the old manager first manages (superframes, -1: never)
    double first_manager_sf = -1;
    /// Every group has one manager that all its nodes follow, until the
    /// second event or the end (superframes, -1: not reached)
    double settle_sf = -1;
    /// The same, counted from the second event (-1: not reached, -2: no event)
    double settle_after_event_sf = -2;
    /// End of the last probe round in which a pair lost two probes in a row
    double data_restored_sf = 0;
    int probes_sent = 0;
    int probes_delivered = 0;
    int frames = 0;
    int control_frames = 0;
    uint64_t bytes = 0;
    uint64_t airtime_ms = 0;
    double max_node_duty_pct = 0;
    /// Time with two or more managers inside one group (superframes)
    double dual_manager_sf = 0;
    /// (node, superframe) pairs in which the node was reached by sync
    /// beacons naming two different managers
    int dual_beacon_events = 0;
    int collisions = 0;
    /// Nodes that went through DISCOVERY, JOINING, FAULT_RECOVERY or
    /// NM_ELECTION
    int nodes_left_schedule = 0;
    /// Nodes whose control slot index changed
    int control_index_changed = 0;
    int final_managers = 0;
    bool final_settled = false;
    AddressType final_manager = 0;
    /// Control slot index of the node that manages at the end (0xFF: none)
    int final_manager_index = 0xFF;
    /// Slots of a receiver in which control or data frames of two or more
    /// transmitters in its range started
    int two_tx_slots = 0;
    /// Control or data frames that reached a receiver in a slot its own
    /// table gives to another node, or to the receiver itself
    int wrong_owner_frames = 0;
};

class SuccessionBenchFixture : public RoutingTestFixture {
   public:
    // --- Topologies ---------------------------------------------------------

    static std::vector<std::pair<int, int>> Line(int n) {
        std::vector<std::pair<int, int>> edges;
        for (int i = 0; i + 1 < n; i++) {
            edges.push_back({i, i + 1});
        }
        return edges;
    }

    static std::vector<std::pair<int, int>> Ring(int n) {
        auto edges = Line(n);
        edges.push_back({n - 1, 0});
        return edges;
    }

    /// Node 1 is the hub, node 0 (the manager) one of its leaves
    static std::vector<std::pair<int, int>> StarManagerLeaf(int n) {
        std::vector<std::pair<int, int>> edges;
        for (int i = 0; i < n; i++) {
            if (i != 1) {
                edges.push_back({1, i});
            }
        }
        return edges;
    }

    /// Node 0 (the manager) is the hub
    static std::vector<std::pair<int, int>> StarManagerHub(int n) {
        std::vector<std::pair<int, int>> edges;
        for (int i = 1; i < n; i++) {
            edges.push_back({0, i});
        }
        return edges;
    }

    /// Binary tree rooted at node 1, with node 0 (the manager) attached to
    /// the root
    static std::vector<std::pair<int, int>> Tree(int n) {
        std::vector<std::pair<int, int>> edges = {{0, 1}};
        for (int child = 2; child < n; child++) {
            edges.push_back({child / 2, child});
        }
        return edges;
    }

    static std::vector<std::pair<int, int>> Mesh(int n) {
        std::vector<std::pair<int, int>> edges;
        for (int i = 0; i < n; i++) {
            for (int j = i + 1; j < n; j++) {
                edges.push_back({i, j});
            }
        }
        return edges;
    }

   protected:
    using ProtocolState = protocols::lora_mesh::INetworkService::ProtocolState;
    static constexpr uint32_t kStepMs = 50;
    static constexpr uint8_t kProbeTag = 0xB5;

    // --- Run ----------------------------------------------------------------

    Metrics RunScenario(const Scenario& sc, bool succession) {
        Metrics m;
        sc_ = &sc;
        BuildNodes(sc, succession);
        if (!FormNetwork(sc)) {
            return m;
        }
        m.formed = true;

        const uint32_t sf = GetSuperframeDuration(*node_[0]);
        m.superframe_ms = sf;

        if (sc.loss > 0.0f) {
            SetPacketLossRate(sc.loss);
            Run(3 * sf);
        }
        if (sc.late_joiner >= 0) {
            EXPECT_TRUE(StartNode(*node_[sc.late_joiner]));
            alive_[sc.late_joiner] = true;
            // The failure comes while the node is joining, or at the latest
            // three superframes after it started
            RunUntil(3 * sf, [&]() {
                return State(sc.late_joiner) == ProtocolState::JOINING;
            });
        }

        RecordControlIndices();
        ApplyFailure(sc);
        BeginObservation(sf);

        const uint32_t window =
            static_cast<uint32_t>(sc.window_superframes) * sf;
        const uint32_t event_at =
            static_cast<uint32_t>(sc.second_event_superframes) * sf;
        bool event_done = sc.second_event_superframes == 0;
        while (Elapsed() < window) {
            if (!event_done && Elapsed() >= event_at) {
                ClosePhase(m);
                ApplySecondEvent(sc);
                event_done = true;
                phase_start_ = Elapsed();
                last_unsettled_ = Elapsed();
                ever_settled_ = false;
            }
            Step();
        }
        Finish(sc, m);
        return m;
    }

    static std::string Csv(const Scenario& sc, bool succession, uint32_t seed,
                           const Metrics& m) {
        char line[512];
        snprintf(line, sizeof(line),
                 "BENCH,%s,%s,%u,%d,%u,%d,%.2f,%.2f,%.2f,%.2f,%d,%d,%d,%d,%llu,"
                 "%llu,%.3f,%.2f,%d,%d,%d,%d,%d,%d,0x%04X,%d,%d,%d",
                 sc.name.c_str(), succession ? "on" : "off", seed,
                 m.formed ? 1 : 0, m.superframe_ms, m.alive, m.first_manager_sf,
                 m.settle_sf, m.settle_after_event_sf, m.data_restored_sf,
                 m.probes_sent, m.probes_delivered, m.frames, m.control_frames,
                 static_cast<unsigned long long>(m.bytes),
                 static_cast<unsigned long long>(m.airtime_ms),
                 m.max_node_duty_pct, m.dual_manager_sf, m.dual_beacon_events,
                 m.collisions, m.nodes_left_schedule, m.control_index_changed,
                 m.final_managers, m.final_settled ? 1 : 0, m.final_manager,
                 m.final_manager_index, m.two_tx_slots, m.wrong_owner_frames);
        return line;
    }

    static const char* CsvHeader() {
        return "BENCHHDR,scenario,mode,seed,formed,superframe_ms,alive,"
               "first_manager_sf,settle_sf,settle_after_event_sf,"
               "data_restored_sf,probes_sent,probes_delivered,frames,"
               "control_frames,bytes,airtime_ms,max_node_duty_pct,"
               "dual_manager_sf,dual_beacon_events,collisions,"
               "nodes_left_schedule,control_index_changed,final_managers,"
               "final_settled,final_manager,final_manager_index,"
               "two_tx_slots,wrong_owner_frames";
    }

    // --- Building blocks, also used by the tests ----------------------------

    void BuildNodes(const Scenario& sc, bool succession) {
        node_.clear();
        for (int i = 0; i < sc.nodes; i++) {
            const AddressType address = static_cast<AddressType>(0x1001 + i);
            auto& node = CreateNode(
                "N" + std::to_string(i), address,
                i == 0 ? NodeRole::NETWORK_MANAGER : NodeRole::NODE_ONLY,
                PinConfig(), RadioConfig(),
                [succession,
                 max_hops = sc.max_hops](LoRaMeshProtocolConfig& config) {
                    config.setSuccessionEnabled(succession);
                    if (max_hops != 0) {
                        config.setMaxHops(max_hops);
                    }
                });
            node_.push_back(&node);
        }
        alive_.assign(sc.nodes, false);
        group_.assign(sc.nodes, 0);
        adjacency_.assign(sc.nodes, {});
        for (const auto& [a, b] : sc.edges) {
            SetLinkStatus(*node_[a], *node_[b], true);
            adjacency_[a].push_back(b);
            adjacency_[b].push_back(a);
        }
    }

    /// Nodes join one at a time, in breadth-first order from node 0, then
    /// every member becomes AUTO so that it may manage the network
    bool FormNetwork(const Scenario& sc) {
        constexpr uint32_t kCapMs = 20 * 60 * 1000;
        if (!StartNode(*node_[0])) {
            return false;
        }
        alive_[0] = true;
        if (!RunUntil(kCapMs, [&]() {
                return State(0) == ProtocolState::NETWORK_MANAGER;
            })) {
            ADD_FAILURE() << "node 0 did not create the network";
            return false;
        }

        std::vector<bool> queued(sc.nodes, false);
        std::deque<int> order = {0};
        queued[0] = true;
        while (!order.empty()) {
            const int current = order.front();
            order.pop_front();
            for (int next : adjacency_[current]) {
                if (queued[next] || next == sc.late_joiner) {
                    continue;
                }
                queued[next] = true;
                order.push_back(next);
                if (!StartNode(*node_[next])) {
                    return false;
                }
                alive_[next] = true;
                if (!RunUntil(kCapMs, [&]() {
                        return State(next) == ProtocolState::NORMAL_OPERATION;
                    })) {
                    ADD_FAILURE() << "node " << next << " did not join";
                    return false;
                }
            }
        }

        // Routes and control slot indices spread over the whole network
        const int members =
            static_cast<int>(std::count(alive_.begin(), alive_.end(), true));
        if (!RunUntil(kCapMs, [&]() {
                for (int i = 0; i < sc.nodes; i++) {
                    if (alive_[i] &&
                        static_cast<int>(
                            node_[i]->protocol->GetNetworkNodes().size()) <
                            members - 1) {
                        return false;
                    }
                }
                return true;
            })) {
            ADD_FAILURE() << "routes did not converge";
            return false;
        }

        for (int i = 1; i < sc.nodes; i++) {
            node_[i]->node_role = NodeRole::AUTO;
            if (alive_[i]) {
                EXPECT_TRUE(
                    node_[i]->protocol->RequestNodeRoleChange(NodeRole::AUTO));
            }
        }
        const uint32_t superframe = GetSuperframeDuration(*node_[0]);
        Run(4 * superframe);

        // The failure is applied to a network in which every node is a member
        const bool all_members = RunUntil(20 * superframe, [&]() {
            for (int i = 1; i < sc.nodes; i++) {
                if (alive_[i] && State(i) != ProtocolState::NORMAL_OPERATION) {
                    return false;
                }
            }
            return State(0) == ProtocolState::NETWORK_MANAGER;
        });
        if (!all_members) {
            ADD_FAILURE() << "a node left the network before the failure";
        }
        return all_members;
    }

    ProtocolState State(int i) const { return node_[i]->protocol->GetState(); }

    uint8_t ControlIndex(int i) const {
        return node_[i]
            ->protocol->GetNetworkServiceForTest()
            ->GetMyControlSlotIndex();
    }

    /// Node holding control slot @p index (-1: none)
    int NodeWithControlIndex(uint8_t index) const {
        for (size_t i = 0; i < node_.size(); i++) {
            if (alive_[i] && ControlIndex(static_cast<int>(i)) == index) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    void Run(uint32_t ms) {
        for (uint32_t t = 0; t < ms; t += kStepMs) {
            AdvanceTime(kStepMs, 0, kStepMs);
        }
    }

    bool RunUntil(uint32_t cap_ms, const std::function<bool()>& done) {
        for (uint32_t t = 0; t < cap_ms; t += kStepMs) {
            if (done()) {
                return true;
            }
            AdvanceTime(kStepMs, 0, kStepMs);
        }
        return done();
    }

    void PowerOff(int i) {
        ShutdownNode(*node_[i]);
        alive_[i] = false;
    }

    std::vector<TestNode*> node_;
    std::vector<bool> alive_;
    /// Nodes with the same number can reach each other
    std::vector<int> group_;
    std::vector<std::vector<int>> adjacency_;

   private:
    struct Probe {
        int from = 0;
        int to = 0;
        uint32_t sent_at = 0;
        bool queued = false;
        bool delivered = false;
        uint32_t delivered_at = 0;
    };

    struct BeaconSeen {
        uint32_t at;
        uint32_t receiver;
        std::vector<uint8_t> frame;
    };

    /// One copy of a control or data frame on its way to one receiver
    struct FrameSeen {
        uint32_t at;
        uint32_t transmitter;
        uint32_t receiver;
    };

    /// One slot of a node's own schedule, as the node ran it
    struct SlotSeen {
        uint32_t start = 0;
        uint16_t slot = 0;
        /// Node the table of this node gives the slot to (0: nobody known)
        AddressType owner = 0;
    };

    uint32_t Now() const { return GetRTOS().getTickCount(); }

    uint32_t Elapsed() const { return Now() - t0_; }

    void RecordControlIndices() {
        index_before_.assign(node_.size(), 0xFF);
        for (size_t i = 0; i < node_.size(); i++) {
            if (alive_[i]) {
                index_before_[i] = ControlIndex(static_cast<int>(i));
            }
        }
    }

    void ApplyFailure(const Scenario& sc) {
        switch (sc.kind) {
            case FailureKind::kManagerDies:
            case FailureKind::kManagerReturnsReboot:
                PowerOff(0);
                break;
            case FailureKind::kManagerAndFirstRank: {
                const int first_rank = NodeWithControlIndex(1);
                PowerOff(0);
                if (first_rank > 0) {
                    PowerOff(first_rank);
                }
                break;
            }
            case FailureKind::kOneWayNextToFirstRank: {
                const int first_rank = NodeWithControlIndex(1);
                const int second_rank = NodeWithControlIndex(2);
                PowerOff(0);
                if (first_rank > 0 && second_rank > 0) {
                    SetDirectionalLink(*node_[first_rank], *node_[second_rank],
                                       false);
                    one_way_ = {first_rank, second_rank};
                }
                break;
            }
            case FailureKind::kManagerReturnsLinks:
                SimulateNodeFailure(*node_[0]);
                group_[0] = 1;
                break;
            case FailureKind::kSplit: {
                SetLinkStatus(*node_[sc.split_link.first],
                              *node_[sc.split_link.second], false);
                // Label the two sides of the cut
                std::vector<bool> seen(node_.size(), false);
                std::deque<int> todo = {sc.split_link.second};
                seen[sc.split_link.second] = true;
                while (!todo.empty()) {
                    const int current = todo.front();
                    todo.pop_front();
                    group_[current] = 1;
                    for (int next : adjacency_[current]) {
                        const bool cut = (current == sc.split_link.first &&
                                          next == sc.split_link.second) ||
                                         (current == sc.split_link.second &&
                                          next == sc.split_link.first);
                        if (!cut && !seen[next]) {
                            seen[next] = true;
                            todo.push_back(next);
                        }
                    }
                }
                break;
            }
            case FailureKind::kNone:
                break;
        }
    }

    void ApplySecondEvent(const Scenario& sc) {
        switch (sc.kind) {
            case FailureKind::kManagerReturnsLinks:
                for (int neighbour : adjacency_[0]) {
                    SetLinkStatus(*node_[0], *node_[neighbour], true);
                }
                group_[0] = 0;
                break;
            case FailureKind::kManagerReturnsReboot: {
                node_[0]->node_role = NodeRole::AUTO;
                Result booted = BootNode(*node_[0]);
                EXPECT_TRUE(booted) << booted.GetErrorMessage();
                alive_[0] = true;
                seen_received_[0] = node_[0]->received_messages.size();
                break;
            }
            case FailureKind::kSplit:
                SetLinkStatus(*node_[sc.split_link.first],
                              *node_[sc.split_link.second], true);
                std::fill(group_.begin(), group_.end(), 0);
                break;
            default:
                break;
        }
    }

    void BeginObservation(uint32_t superframe_ms) {
        sf_ = superframe_ms;
        t0_ = Now();
        phase_start_ = 0;
        last_unsettled_ = 0;
        ever_settled_ = false;
        dual_manager_ms_ = 0;
        first_manager_ms_ = -1;
        next_probe_at_ = 0;
        probes_.clear();
        left_schedule_.assign(node_.size(), false);
        seen_received_.assign(node_.size(), 0);
        for (size_t i = 0; i < node_.size(); i++) {
            seen_received_[i] = node_[i]->received_messages.size();
        }
        old_manager_ = node_[0]->address;
        {
            std::lock_guard<std::mutex> lock(beacons_mutex_);
            beacons_.clear();
            frames_.clear();
        }
        slots_.assign(node_.size(), {});
        virtual_network_.SetDropFilter(
            [this](uint32_t from, uint32_t to,
                   const std::vector<uint8_t>& data) {
                if (data.size() <= 4) {
                    return false;
                }
                const auto type = static_cast<MessageType>(data[4]);
                std::lock_guard<std::mutex> lock(beacons_mutex_);
                if (type == MessageType::SYNC_BEACON) {
                    beacons_.push_back({GetRTOS().getTickCount(), to, data});
                } else if (IsScheduledFrame(type)) {
                    frames_.push_back({GetRTOS().getTickCount(), from, to});
                }
                return false;
            });
        virtual_network_.ClearAllSentMessages();
        for (auto* node : node_) {
            virtual_network_.ResetCollisionCount(node->address);
        }
    }

    /// The network of one group has one manager that every node follows
    bool GroupSettled(int group, int* managers_out) const {
        int managers = 0;
        AddressType manager = 0;
        for (size_t i = 0; i < node_.size(); i++) {
            if (alive_[i] && group_[i] == group &&
                State(static_cast<int>(i)) == ProtocolState::NETWORK_MANAGER) {
                managers++;
                manager = node_[i]->address;
            }
        }
        if (managers_out != nullptr) {
            *managers_out = managers;
        }
        if (managers != 1) {
            return false;
        }
        for (size_t i = 0; i < node_.size(); i++) {
            if (!alive_[i] || group_[i] != group ||
                node_[i]->address == manager) {
                continue;
            }
            if (State(static_cast<int>(i)) != ProtocolState::NORMAL_OPERATION ||
                node_[i]->protocol->GetNetworkManager() != manager) {
                return false;
            }
        }
        return true;
    }

    bool AllSettled(bool* dual) const {
        bool settled = true;
        *dual = false;
        std::set<int> groups;
        for (size_t i = 0; i < node_.size(); i++) {
            if (alive_[i]) {
                groups.insert(group_[i]);
            }
        }
        for (int group : groups) {
            int managers = 0;
            if (!GroupSettled(group, &managers)) {
                settled = false;
            }
            if (managers > 1) {
                *dual = true;
            }
        }
        return settled;
    }

    void Step() {
        AdvanceTime(kStepMs, 0, kStepMs);
        const uint32_t now = Elapsed();

        bool dual = false;
        if (AllSettled(&dual)) {
            ever_settled_ = true;
        } else {
            last_unsettled_ = now;
            ever_settled_ = false;
        }
        if (dual) {
            dual_manager_ms_ += kStepMs;
        }

        for (size_t i = 0; i < node_.size(); i++) {
            if (!alive_[i]) {
                continue;
            }
            const ProtocolState state = State(static_cast<int>(i));
            if (state == ProtocolState::NETWORK_MANAGER &&
                node_[i]->address != old_manager_ && first_manager_ms_ < 0) {
                first_manager_ms_ = now;
            }
            if (state != ProtocolState::NETWORK_MANAGER &&
                state != ProtocolState::NORMAL_OPERATION &&
                static_cast<int>(i) != sc_->late_joiner &&
                !(i == 0 && sc_->kind == FailureKind::kManagerReturnsReboot)) {
                left_schedule_[i] = true;
            }
        }

        RecordSlots();
        CollectDeliveries(now);
        if (now >= next_probe_at_) {
            next_probe_at_ += sf_;
            if (trace_) {
                PrintTrace(now);
            }
            SendProbes(now);
        }
    }

    /// Frames that a node sends in a control or data slot of its schedule
    static bool IsScheduledFrame(MessageType type) {
        return type != MessageType::SYNC_BEACON &&
               type != MessageType::JOIN_REQUEST &&
               type != MessageType::JOIN_RESPONSE &&
               type != MessageType::NM_CLAIM;
    }

    /// Node of the same group that holds control slot @p index (0: none)
    AddressType OwnerOfControlIndex(int group, uint8_t index) const {
        for (size_t i = 0; i < node_.size(); i++) {
            if (alive_[i] && group_[i] == group &&
                ControlIndex(static_cast<int>(i)) == index) {
                return node_[i]->address;
            }
        }
        return 0;
    }

    /// Note the slot every node is in, with the owner its table gives it
    void RecordSlots() {
        using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
        const uint32_t now = Now();
        for (size_t i = 0; i < node_.size(); i++) {
            if (!alive_[i]) {
                continue;
            }
            auto* superframe =
                node_[i]->protocol->GetSuperframeServiceForTest();
            const uint32_t slot_ms = superframe->GetSlotDuration();
            if (slot_ms == 0) {
                continue;
            }
            const uint32_t start =
                now - superframe->GetTimeSinceSuperframeStart() % slot_ms;
            auto& seen = slots_[i];
            if (!seen.empty() && seen.back().start == start) {
                continue;
            }
            SlotSeen slot;
            slot.start = start;
            slot.slot = node_[i]->protocol->GetCurrentSlot();
            const auto table = node_[i]->protocol->GetSlotTable();
            if (slot.slot < table.size()) {
                const auto& entry = table[slot.slot];
                if (entry.type == SlotType::TX ||
                    entry.type == SlotType::CONTROL_TX) {
                    slot.owner = node_[i]->address;
                } else if (entry.type == SlotType::RX) {
                    slot.owner = entry.target_address;
                } else if (entry.type == SlotType::CONTROL_RX) {
                    size_t first_control = 0;
                    while (first_control < table.size() &&
                           table[first_control].type != SlotType::CONTROL_RX &&
                           table[first_control].type != SlotType::CONTROL_TX) {
                        first_control++;
                    }
                    slot.owner = OwnerOfControlIndex(
                        group_[i],
                        static_cast<uint8_t>(slot.slot - first_control));
                }
            }
            seen.push_back(slot);
        }
    }

    /// Count the slots with two transmitters and the frames in a slot of
    /// another owner
    void CountSlotConflicts(Metrics& m) {
        std::map<std::pair<uint32_t, size_t>, std::set<uint32_t>> transmitters;
        std::lock_guard<std::mutex> lock(beacons_mutex_);
        for (const auto& frame : frames_) {
            const size_t receiver = frame.receiver - node_[0]->address;
            if (receiver >= slots_.size()) {
                continue;
            }
            const auto& seen = slots_[receiver];
            auto after =
                std::upper_bound(seen.begin(), seen.end(), frame.at,
                                 [](uint32_t at, const SlotSeen& slot) {
                                     return at < slot.start;
                                 });
            if (after == seen.begin()) {
                continue;
            }
            const auto slot = after - 1;
            transmitters[{frame.receiver,
                          static_cast<size_t>(slot - seen.begin())}]
                .insert(frame.transmitter);
            if (slot->owner != 0 && slot->owner != frame.transmitter) {
                m.wrong_owner_frames++;
            }
        }
        for (const auto& [key, who] : transmitters) {
            if (who.size() > 1) {
                m.two_tx_slots++;
            }
        }
    }

    /// Every node sends one unreliable message to its lowest-numbered
    /// neighbour that it can reach
    void SendProbes(uint32_t now) {
        for (size_t i = 0; i < node_.size(); i++) {
            const int from = static_cast<int>(i);
            if (!alive_[i] || from == sc_->late_joiner) {
                continue;
            }
            int to = -1;
            for (int neighbour : adjacency_[i]) {
                if (alive_[neighbour] && group_[neighbour] == group_[i] &&
                    neighbour != sc_->late_joiner &&
                    !(one_way_.first == from && one_way_.second == neighbour) &&
                    !(one_way_.first == neighbour && one_way_.second == from) &&
                    (to < 0 || neighbour < to)) {
                    to = neighbour;
                }
            }
            if (to < 0) {
                continue;
            }
            const uint16_t id = static_cast<uint16_t>(probes_.size());
            Probe probe;
            probe.from = from;
            probe.to = to;
            probe.sent_at = now;
            probe.queued = static_cast<bool>(
                SendMessage(*node_[from], *node_[to],
                            {kProbeTag, static_cast<uint8_t>(id >> 8),
                             static_cast<uint8_t>(id & 0xFF)}));
            probes_.push_back(probe);
        }
    }

    void CollectDeliveries(uint32_t now) {
        for (size_t i = 0; i < node_.size(); i++) {
            const auto& received = node_[i]->received_messages;
            for (size_t k = seen_received_[i]; k < received.size(); k++) {
                const auto payload = received[k].GetPayload();
                if (payload.size() != 3 || payload[0] != kProbeTag) {
                    continue;
                }
                const size_t id =
                    (static_cast<size_t>(payload[1]) << 8) | payload[2];
                if (id < probes_.size() && !probes_[id].delivered) {
                    probes_[id].delivered = true;
                    probes_[id].delivered_at = now;
                }
            }
            seen_received_[i] = received.size();
        }
    }

    /// One line per superframe: state, manager, term and missed beacons of
    /// every node (set SUCCESSION_TRACE=1)
    void PrintTrace(uint32_t now) {
        std::cout << "TRACE sf=" << now / sf_;
        for (size_t i = 0; i < node_.size(); i++) {
            if (!alive_[i]) {
                std::cout << " | --";
                continue;
            }
            auto* service = node_[i]->protocol->GetNetworkServiceForTest();
            char cell[48];
            snprintf(cell, sizeof(cell), " | s%d m%04X t%d x%d",
                     static_cast<int>(State(static_cast<int>(i))),
                     node_[i]->protocol->GetNetworkManager(),
                     service->IsNmTermKnown() ? service->GetNmTerm() : -1,
                     service->GetMissedSyncBeaconCount());
            std::cout << cell;
        }
        std::cout << std::endl;
    }

    double ToSuperframes(double ms) const { return ms / sf_; }

    /// Settle time of the phase that ends now
    double PhaseSettle() const {
        if (!ever_settled_) {
            return -1;
        }
        return ToSuperframes(static_cast<double>(last_unsettled_) -
                             phase_start_);
    }

    void ClosePhase(Metrics& m) { m.settle_sf = PhaseSettle(); }

    void Finish(const Scenario& sc, Metrics& m) {
        virtual_network_.SetDropFilter(nullptr);
        const uint32_t window = Elapsed();

        if (sc.second_event_superframes == 0) {
            m.settle_sf = PhaseSettle();
        } else {
            m.settle_after_event_sf = PhaseSettle();
        }
        m.first_manager_sf =
            first_manager_ms_ < 0 ? -1 : ToSuperframes(first_manager_ms_);
        m.dual_manager_sf = ToSuperframes(dual_manager_ms_);

        // Probes: on time means within two superframes
        std::map<std::pair<int, int>, bool> previous_lost;
        uint32_t last_down = 0;
        for (const auto& probe : probes_) {
            if (probe.sent_at + 2 * sf_ > window) {
                continue;  // Not enough time left to judge it
            }
            const bool ok = probe.delivered &&
                            probe.delivered_at - probe.sent_at <= 2 * sf_;
            m.probes_sent++;
            m.probes_delivered += ok ? 1 : 0;
            const auto pair = std::make_pair(probe.from, probe.to);
            if (!ok && previous_lost[pair]) {
                last_down = std::max(last_down, probe.sent_at + sf_);
            }
            previous_lost[pair] = !ok;
        }
        m.data_restored_sf = ToSuperframes(last_down);

        // Frames sent by the nodes that are alive at the end
        for (size_t i = 0; i < node_.size(); i++) {
            if (!alive_[i]) {
                continue;
            }
            m.alive++;
            const auto& config = node_[i]->radio_config;
            uint64_t node_airtime = 0;
            for (const auto& frame :
                 virtual_network_.GetSentMessages(node_[i]->address)) {
                m.frames++;
                m.bytes += frame.size();
                if (frame.size() > 4 &&
                    frame[4] != static_cast<uint8_t>(MessageType::DATA)) {
                    m.control_frames++;
                }
                node_airtime += CalculateLoRaTimeOnAir(
                    static_cast<uint8_t>(frame.size()),
                    config.getSpreadingFactor(),
                    static_cast<uint32_t>(config.getBandwidth() * 1000),
                    config.getCodingRate(), config.getPreambleLength(), true,
                    config.getCRC());
            }
            m.airtime_ms += node_airtime;
            m.max_node_duty_pct =
                std::max(m.max_node_duty_pct, 100.0 * node_airtime / window);
            m.collisions +=
                virtual_network_.GetCollisionCount(node_[i]->address);
            if (left_schedule_[i]) {
                m.nodes_left_schedule++;
            }
            if (index_before_[i] != 0xFF &&
                ControlIndex(static_cast<int>(i)) != index_before_[i]) {
                m.control_index_changed++;
            }
            if (State(static_cast<int>(i)) == ProtocolState::NETWORK_MANAGER) {
                m.final_managers++;
                m.final_manager = node_[i]->address;
                m.final_manager_index = index_before_[i];
            }
        }
        bool dual = false;
        m.final_settled = AllSettled(&dual);
        CountSlotConflicts(m);

        // Sync beacons of two managers reaching one node in one superframe
        std::map<std::pair<uint32_t, uint32_t>, std::set<AddressType>> named;
        {
            std::lock_guard<std::mutex> lock(beacons_mutex_);
            for (const auto& seen : beacons_) {
                auto base = BaseMessage::CreateFromSerialized(seen.frame);
                if (!base) {
                    continue;
                }
                auto beacon = SyncBeaconMessage::CreateFromBaseMessage(*base);
                if (!beacon) {
                    continue;
                }
                named[{seen.receiver, (seen.at - t0_) / sf_}].insert(
                    beacon->GetNetworkManager());
            }
        }
        for (const auto& [key, managers] : named) {
            if (managers.size() > 1) {
                m.dual_beacon_events++;
            }
        }
    }

    const Scenario* sc_ = nullptr;
    bool trace_ = std::getenv("SUCCESSION_TRACE") != nullptr;
    uint32_t sf_ = 1;
    uint32_t t0_ = 0;
    uint32_t phase_start_ = 0;
    uint32_t last_unsettled_ = 0;
    bool ever_settled_ = false;
    uint32_t dual_manager_ms_ = 0;
    double first_manager_ms_ = -1;
    uint32_t next_probe_at_ = 0;
    AddressType old_manager_ = 0;
    std::pair<int, int> one_way_ = {-1, -1};
    std::vector<Probe> probes_;
    std::vector<size_t> seen_received_;
    std::vector<bool> left_schedule_;
    std::vector<uint8_t> index_before_;
    /// Guards beacons_ and frames_
    std::mutex beacons_mutex_;
    std::vector<BeaconSeen> beacons_;
    std::vector<FrameSeen> frames_;
    /// Slots each node went through, in time order
    std::vector<std::vector<SlotSeen>> slots_;
};

}  // namespace test
}  // namespace loramesher
