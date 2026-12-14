/**
 * @file runner.cpp
 * @brief lmsim scenario execution and measurement
 *
 * The run has three phases on one virtual clock:
 *   1. Formation: every node boots; the network converges when exactly one
 *      node is network manager, all others are in normal operation, and the
 *      sink and every node have an active route to each other.
 *   2. Measured window (duration_s): application traffic and timed events.
 *   3. Drain (drain_s): no new traffic; in-flight messages may still arrive.
 *
 * Application metrics come from the receive and delivery callbacks; link
 * metrics come from the frames each node handed to the virtual network.
 */
#include "runner.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <queue>
#include <random>
#include <set>
#include <sstream>

#include "protocols/lora_mesh/services/test_network_stress/stress_metrics.hpp"
#include "protocols/lora_mesh/services/test_routing/routing_test_fixture.hpp"

namespace loramesher {
namespace lmsim {
namespace {

using test::Percentile;
using test::Ratio;
using ProtocolState = protocols::lora_mesh::INetworkService::ProtocolState;
using DeliveryResult = protocols::reliability::DeliveryResult;
using Outcome = protocols::reliability::Outcome;

/// Application traffic classes, reported separately
enum Cls : uint8_t { kTelemetry = 0, kAlarm = 1, kDownlink = 2, kClassCount };

constexpr std::array<const char*, kClassCount> kClassNames = {
    "telemetry", "alarm", "downlink"};

/// Frame categories by the high nibble of the message type
enum FrameCat : uint8_t {
    kData = 0,
    kAck = 1,      ///< ACK, PING, PONG
    kRouting = 2,  ///< HELLO, ROUTE_TABLE
    kSystem = 3,   ///< Sync, join, slot and election messages
    kOther = 4,
    kCatCount
};

constexpr std::array<const char*, kCatCount> kCatNames = {
    "data", "ack", "routing", "system", "other"};

/// Offset of the message type byte in a frame (destination, source, type)
constexpr size_t kTypeOffset = 4;

/**
 * @brief Self-describing application payload header, padded to the size the
 *        scenario asks for
 *
 *   [0] magic, [1] class, [2..3] sender, [4..5] destination,
 *   [6..9] sequence, [10..13] send time in virtual ms (all big-endian)
 */
struct AppPayload {
    static constexpr uint8_t kMagic = 0xB7;
    static constexpr size_t kHeaderSize = 14;

    Cls cls = kTelemetry;
    AddressType sender = 0;
    AddressType dest = 0;
    uint32_t seq = 0;
    uint32_t send_ms = 0;

    std::vector<uint8_t> Encode(size_t size) const {
        std::vector<uint8_t> p(std::max(size, kHeaderSize), 0);
        p[0] = kMagic;
        p[1] = cls;
        Put16(p, 2, sender);
        Put16(p, 4, dest);
        Put32(p, 6, seq);
        Put32(p, 10, send_ms);
        return p;
    }

    static std::optional<AppPayload> Decode(std::span<const uint8_t> p) {
        if (p.size() < kHeaderSize || p[0] != kMagic || p[1] >= kClassCount) {
            return std::nullopt;
        }
        AppPayload out;
        out.cls = static_cast<Cls>(p[1]);
        out.sender = static_cast<AddressType>((p[2] << 8) | p[3]);
        out.dest = static_cast<AddressType>((p[4] << 8) | p[5]);
        out.seq = Get32(p, 6);
        out.send_ms = Get32(p, 10);
        return out;
    }

   private:
    static void Put16(std::vector<uint8_t>& p, size_t at, uint16_t v) {
        p[at] = static_cast<uint8_t>(v >> 8);
        p[at + 1] = static_cast<uint8_t>(v);
    }

    static void Put32(std::vector<uint8_t>& p, size_t at, uint32_t v) {
        for (int i = 0; i < 4; i++) {
            p[at + i] = static_cast<uint8_t>(v >> (24 - 8 * i));
        }
    }

    static uint32_t Get32(std::span<const uint8_t> p, size_t at) {
        uint32_t v = 0;
        for (int i = 0; i < 4; i++) {
            v = (v << 8) | p[at + i];
        }
        return v;
    }
};

/// Delivery and latency counters of one traffic class
struct ClassStats {
    uint64_t generated = 0;    ///< Send attempts while the source was up
    uint64_t rejected = 0;     ///< Refused by the sender's stack
    uint64_t source_down = 0;  ///< Not generated: source powered off
    uint64_t delivered = 0;    ///< Distinct messages at their destination
    uint64_t duplicates = 0;   ///< Repeated application deliveries
    uint64_t acked = 0;        ///< Reliable: Delivered outcome at sender
    uint64_t failed = 0;       ///< Reliable: Failed outcome at sender
    std::vector<uint32_t> latency_ms;  ///< One-way, first delivery
    std::vector<uint32_t> rtt_ms;      ///< Reliable round trips
};

/// Link-level counters of one node over one phase
struct FrameStats {
    std::array<uint64_t, kCatCount> frames{};
    std::array<double, kCatCount> airtime_ms{};
    uint64_t bytes = 0;

    uint64_t Frames() const {
        uint64_t n = 0;
        for (uint64_t f : frames) {
            n += f;
        }
        return n;
    }

    double Airtime() const {
        double t = 0;
        for (double a : airtime_ms) {
            t += a;
        }
        return t;
    }

    /// Network upkeep: everything but application data and acknowledgements
    uint64_t ControlFrames() const {
        return Frames() - frames[kData] - frames[kAck];
    }

    double ControlAirtime() const {
        return Airtime() - airtime_ms[kData] - airtime_ms[kAck];
    }
};

struct NodeStats {
    FrameStats formation;
    FrameStats measured;
    std::vector<double> airtime_buckets;  ///< Measured airtime per sample tick
    uint32_t queue_max = 0;
    uint64_t queue_sum = 0;
    uint64_t queue_samples = 0;
    std::array<uint64_t, kClassCount> generated{};
    std::array<uint64_t, kClassCount> delivered{};
    uint64_t received = 0;  ///< Frames the network delivered to the node
    uint64_t dropped = 0;
    uint64_t collisions = 0;
    int resets = 0;
};

/// Timing of one reset event, relative to the boot unless stated
struct ResetRecord {
    int node = 0;
    uint64_t reset_at_ms = 0;  ///< From the start of the measured window
    uint64_t boot_abs_ms = 0;  ///< Virtual time of the boot
    bool booted = false;
    std::optional<uint64_t> rejoin_ms;
    std::optional<uint64_t> route_ms;
    std::optional<uint64_t> first_delivery_ms;
};

/// Name of a message type for the per-type frame counts
std::string TypeName(uint8_t type) {
    switch (static_cast<MessageType>(type)) {
        case MessageType::DATA:
            return "DATA";
        case MessageType::DATA_BROADCAST:
            return "DATA_BROADCAST";
        case MessageType::DATA_RELIABLE:
            return "DATA_RELIABLE";
        case MessageType::DATA_GROUP:
            return "DATA_GROUP";
        case MessageType::ACK:
            return "ACK";
        case MessageType::PING:
            return "PING";
        case MessageType::PONG:
            return "PONG";
        case MessageType::HELLO:
            return "HELLO";
        case MessageType::ROUTE_TABLE:
            return "ROUTE_TABLE";
        case MessageType::SYNC:
            return "SYNC";
        case MessageType::JOIN_REQUEST:
            return "JOIN_REQUEST";
        case MessageType::JOIN_RESPONSE:
            return "JOIN_RESPONSE";
        case MessageType::SLOT_REQUEST:
            return "SLOT_REQUEST";
        case MessageType::SLOT_ALLOCATION:
            return "SLOT_ALLOCATION";
        case MessageType::SYNC_BEACON:
            return "SYNC_BEACON";
        case MessageType::NM_CLAIM:
            return "NM_CLAIM";
        default: {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "0x%02X", type);
            return buf;
        }
    }
}

FrameCat CategoryOf(uint8_t type) {
    switch (type & 0xF0) {
        case 0x10:
            return kData;
        case 0x20:
            return kAck;
        case 0x30:
            return kRouting;
        case 0x40:
            return kSystem;
        default:
            return kOther;
    }
}

void WriteLatency(json::Writer& w, const std::string& key,
                  const std::vector<uint32_t>& v) {
    w.Key(key).BeginObject();
    if (v.empty()) {
        w.Key("p50").Null().Key("p95").Null().Key("p99").Null();
        w.Key("max").Null().Key("mean").Null();
    } else {
        double sum = 0;
        for (uint32_t x : v) {
            sum += x;
        }
        w.Field("p50", Percentile(v, 0.50));
        w.Field("p95", Percentile(v, 0.95));
        w.Field("p99", Percentile(v, 0.99));
        w.Field("max", Percentile(v, 1.0));
        w.Field("mean", sum / static_cast<double>(v.size()));
    }
    w.EndObject();
}

void WriteOptional(json::Writer& w, const std::string& key,
                   const std::optional<uint64_t>& v) {
    w.Key(key);
    if (v) {
        w.Number(static_cast<double>(*v));
    } else {
        w.Null();
    }
}

/**
 * @brief One scenario run, executed as a GoogleTest test body
 */
class ScenarioRunner : public test::RoutingTestFixture {
   public:
    ScenarioRunner(const Scenario& scenario, RunOutput* output)
        : s_(scenario), out_(output), traffic_rng_(scenario.seed ^ 0x5EEDu) {}

    void TestBody() override {
        UseTestSeed(s_.seed);
        stats_.resize(s_.nodes);
        BuildNodes();
        if (HasFatalFailure() || static_cast<int>(topo_.size()) != s_.nodes) {
            ADD_FAILURE() << "Could not build the nodes";
            return;
        }
        base_ms_ = Now();
        ScheduleBoots();
        if (s_.measure_start_s) {
            Schedule(ToMs(*s_.measure_start_s), [this] { StartMeasurement(); });
        }
        Schedule(static_cast<uint64_t>(s_.poll_ms),
                 [this] { PollConvergence(); });
        Run();
        if (!done_) {
            ADD_FAILURE() << "The run ended before the measured window closed";
            return;
        }
        out_->result = BuildResult();
        out_->node_csv = BuildCsv();
        out_->finished = true;
    }

   private:
    // -- Clock and action queue --------------------------------------------

    struct Action {
        uint64_t at_ms;  ///< Relative to base_ms_
        uint64_t seq;
        std::function<void()> fn;

        bool operator>(const Action& other) const {
            return at_ms != other.at_ms ? at_ms > other.at_ms : seq > other.seq;
        }
    };

    static uint64_t ToMs(double seconds) {
        return static_cast<uint64_t>(std::llround(seconds * 1000.0));
    }

    uint32_t Now() const { return GetRTOS().getTickCount(); }

    /// Virtual ms since the run started
    uint64_t Elapsed() const { return Now() - base_ms_; }

    void Schedule(uint64_t at_ms, std::function<void()> fn) {
        actions_.push(Action{at_ms, next_action_seq_++, std::move(fn)});
    }

    void Run() {
        while (!actions_.empty() && !done_) {
            Action next = actions_.top();
            actions_.pop();
            uint64_t now = Elapsed();
            if (next.at_ms > now) {
                uint64_t step = next.at_ms - now;
                while (step > 0) {
                    uint32_t chunk = static_cast<uint32_t>(
                        std::min<uint64_t>(step, 0x40000000u));
                    time_controller_.AdvanceTime(chunk);
                    step -= chunk;
                }
            }
            next.fn();
        }
    }

    // -- Nodes ---------------------------------------------------------------

    void BuildNodes() {
        RadioConfig radio;
        ApplyRadioOverrides(s_.radio, radio);
        const json::Object protocol = s_.protocol;
        for (int i = 0; i < s_.nodes; i++) {
            NodeRole role = NodeRole::AUTO;
            if (s_.manager >= 0) {
                role = i == s_.manager ? NodeRole::NETWORK_MANAGER
                                       : NodeRole::NODE_ONLY;
            }
            AddressType addr = Addr(i);
            CreateNode("N" + std::to_string(i), addr, role, PinConfig(), radio,
                       [protocol](LoRaMeshProtocolConfig& c) {
                           ApplyProtocolOverrides(protocol, c);
                       });
            for (auto& np : nodes_) {
                if (np->address == addr && np->protocol) {
                    topo_.push_back(np.get());
                    break;
                }
            }
        }
        if (static_cast<int>(topo_.size()) != s_.nodes) {
            return;
        }
        for (const Link& l : s_.links) {
            SetLinkStatus(*topo_[l.a], *topo_[l.b], true);
            if (l.loss > 0.0f) {
                SetLinkLoss(*topo_[l.a], *topo_[l.b], l.loss);
            }
        }
        for (int i = 0; i < s_.nodes; i++) {
            WireNode(i);
        }
        up_.assign(s_.nodes, false);
    }

    AddressType Addr(int i) const {
        return static_cast<AddressType>(s_.base_address + i);
    }

    int IndexOf(AddressType addr) const {
        int i = static_cast<int>(addr) - static_cast<int>(s_.base_address);
        return (i >= 0 && i < s_.nodes) ? i : -1;
    }

    protocols::lora_mesh::NetworkService* Net(int i) {
        return topo_[i]->protocol->GetNetworkServiceForTest();
    }

    void WireNode(int i) {
        Net(i)->SetDataReceivedExCallback(
            [this, i](const ReceivedData& msg) { OnReceive(i, msg); });
        Net(i)->SetDeliveryCallback(
            [this](const DeliveryResult& r) { OnOutcome(r); });
    }

    void ScheduleBoots() {
        std::mt19937 boot_rng(s_.seed ^ 0xB007u);
        for (int i = 0; i < s_.nodes; i++) {
            uint64_t at = 0;
            if (s_.boot_spread_s > 0) {
                double u = static_cast<double>(boot_rng()) / 4294967296.0;
                at = ToMs(u * s_.boot_spread_s);
            }
            Schedule(at, [this, i] {
                Result r = StartNode(*topo_[i]);
                if (!r) {
                    ADD_FAILURE() << "Starting node " << i
                                  << " failed: " << r.GetErrorMessage();
                }
                up_[i] = true;
            });
        }
    }

    bool IsJoined(int i) {
        if (!up_[i]) {
            return false;
        }
        ProtocolState st = topo_[i]->protocol->GetState();
        return st == ProtocolState::NORMAL_OPERATION ||
               st == ProtocolState::NETWORK_MANAGER;
    }

    bool HasRoute(int from, int to) {
        if (!up_[from]) {
            return false;
        }
        AddressType dest = Addr(to);
        for (const auto& route : topo_[from]->protocol->GetNetworkNodes()) {
            if (route.routing_entry.destination == dest && route.is_active) {
                return true;
            }
        }
        return false;
    }

    // -- Formation -----------------------------------------------------------

    bool NetworkConverged() {
        int managers = 0;
        for (int i = 0; i < s_.nodes; i++) {
            if (!up_[i]) {
                return false;
            }
            ProtocolState st = topo_[i]->protocol->GetState();
            if (st == ProtocolState::NETWORK_MANAGER) {
                managers++;
            } else if (st != ProtocolState::NORMAL_OPERATION) {
                return false;
            }
        }
        if (managers != 1) {
            return false;
        }
        for (int i = 0; i < s_.nodes; i++) {
            if (i != s_.sink &&
                (!HasRoute(i, s_.sink) || !HasRoute(s_.sink, i))) {
                return false;
            }
        }
        return true;
    }

    void PollConvergence() {
        if (convergence_ms_ || measuring_) {
            return;
        }
        if (!formation_ms_) {
            bool formed = true;
            int managers = 0;
            for (int i = 0; i < s_.nodes && formed; i++) {
                formed = IsJoined(i);
                if (formed && topo_[i]->protocol->GetState() ==
                                  ProtocolState::NETWORK_MANAGER) {
                    managers++;
                }
            }
            if (formed && managers == 1) {
                formation_ms_ = Elapsed();
            }
        }
        if (NetworkConverged()) {
            convergence_ms_ = Elapsed();
            if (!s_.measure_start_s) {
                StartMeasurement();
            }
            return;
        }
        if (Elapsed() >= ToMs(s_.converge_timeout_s)) {
            if (!s_.measure_start_s) {
                StartMeasurement();
            }
            return;
        }
        Schedule(Elapsed() + static_cast<uint64_t>(s_.poll_ms),
                 [this] { PollConvergence(); });
    }

    // -- Measured window -----------------------------------------------------

    void StartMeasurement() {
        if (measuring_) {
            return;
        }
        HarvestFrames();
        measuring_ = true;
        measure_start_ms_ = Elapsed();
        for (int i = 0; i < s_.nodes; i++) {
            virtual_network_.ResetReceivedMessageCount(Addr(i));
            virtual_network_.ResetDroppedMessageCount(Addr(i));
            virtual_network_.ResetCollisionCount(Addr(i));
        }
        if (up_[s_.sink] && topo_[s_.sink]->protocol) {
            superframe_ms_ = GetSuperframeDuration(*topo_[s_.sink]);
            slot_ms_ = GetSlotDuration(*topo_[s_.sink]);
        }
        traffic_end_ms_ = measure_start_ms_ + ToMs(s_.duration_s);
        end_ms_ = traffic_end_ms_ + ToMs(s_.drain_s);

        ScheduleTraffic(kTelemetry, s_.telemetry, /*uplink=*/true);
        ScheduleTraffic(kAlarm, s_.alarm, /*uplink=*/true);
        ScheduleTraffic(kDownlink, s_.downlink, /*uplink=*/false);
        for (const Event& e : s_.events) {
            ScheduleEvent(e);
        }
        uint64_t sample = std::max<uint64_t>(1, ToMs(s_.sample_s));
        for (uint64_t t = measure_start_ms_ + sample; t < end_ms_;
             t += sample) {
            Schedule(t, [this] { Sample(); });
        }
        Schedule(end_ms_, [this] { Finish(); });
    }

    double UniformTraffic() {
        return static_cast<double>(traffic_rng_()) / 4294967296.0;
    }

    void ScheduleTraffic(Cls cls, const TrafficClassSpec& spec, bool uplink) {
        if (!spec.enabled) {
            return;
        }
        std::vector<int> peers = spec.nodes;
        if (peers.empty()) {
            for (int i = 0; i < s_.nodes; i++) {
                if (i != s_.sink) {
                    peers.push_back(i);
                }
            }
        }
        for (int peer : peers) {
            if (peer == s_.sink) {
                continue;
            }
            int from = uplink ? peer : s_.sink;
            int to = uplink ? s_.sink : peer;
            uint64_t first =
                measure_start_ms_ + ToMs(UniformTraffic() * spec.period_s);
            ScheduleSend(cls, spec, from, to, first);
        }
    }

    void ScheduleSend(Cls cls, const TrafficClassSpec& spec, int from, int to,
                      uint64_t at_ms) {
        if (at_ms >= traffic_end_ms_) {
            return;
        }
        Schedule(at_ms, [this, cls, &spec, from, to, at_ms] {
            Send(cls, spec, from, to);
            double jitter = spec.jitter_s * (2.0 * UniformTraffic() - 1.0);
            uint64_t next =
                at_ms + ToMs(std::max(0.001, spec.period_s + jitter));
            ScheduleSend(cls, spec, from, to, next);
        });
    }

    void Send(Cls cls, const TrafficClassSpec& spec, int from, int to) {
        ClassStats& cs = classes_[cls];
        if (!up_[from] || !topo_[from]->protocol) {
            cs.source_down++;
            return;
        }
        AppPayload pl;
        pl.cls = cls;
        pl.sender = Addr(from);
        pl.dest = Addr(to);
        pl.seq = ++app_seq_;
        pl.send_ms = Now();
        std::vector<uint8_t> payload =
            pl.Encode(static_cast<size_t>(spec.size));

        char addr_str[8];
        std::snprintf(addr_str, sizeof(addr_str), "0x%04X", Addr(from));
        GetRTOS().SetCurrentTaskNodeAddress(addr_str);
        bool accepted = false;
        if (spec.reliable) {
            auto id = Net(from)->SendReliable(
                Addr(to), payload, static_cast<uint8_t>(spec.retries));
            accepted = id.source != 0;
            if (accepted) {
                std::lock_guard<std::mutex> lock(mu_);
                reliable_ids_[id.value()] = cls;
            }
        } else {
            accepted = static_cast<bool>(
                topo_[from]->protocol->SendData(Addr(to), payload));
        }
        GetRTOS().SetCurrentTaskNodeAddress("0xFFFF");

        std::lock_guard<std::mutex> lock(mu_);
        cs.generated++;
        stats_[from].generated[cls]++;
        if (!accepted) {
            cs.rejected++;
        }
    }

    void OnReceive(int at, const ReceivedData& msg) {
        auto pl = AppPayload::Decode(msg.payload);
        if (!pl || pl->dest != Addr(at)) {
            return;
        }
        uint32_t now = Now();
        std::lock_guard<std::mutex> lock(mu_);
        if (!measuring_) {
            return;
        }
        ClassStats& cs = classes_[pl->cls];
        if (!delivered_seqs_.insert(pl->seq).second) {
            cs.duplicates++;
            return;
        }
        cs.delivered++;
        cs.latency_ms.push_back(now >= pl->send_ms ? now - pl->send_ms : 0);
        int sender = IndexOf(pl->sender);
        if (sender >= 0) {
            stats_[sender].delivered[pl->cls]++;
        }
        for (ResetRecord& rec : resets_) {
            if (!rec.booted || rec.first_delivery_ms ||
                pl->send_ms < rec.boot_abs_ms) {
                continue;
            }
            bool involved = rec.node == s_.sink ||
                            pl->sender == Addr(rec.node) ||
                            pl->dest == Addr(rec.node);
            if (involved) {
                rec.first_delivery_ms = now - rec.boot_abs_ms;
            }
        }
    }

    void OnOutcome(const DeliveryResult& r) {
        std::lock_guard<std::mutex> lock(mu_);
        auto it = reliable_ids_.find(r.id.value());
        if (it == reliable_ids_.end()) {
            return;
        }
        ClassStats& cs = classes_[it->second];
        if (r.outcome == Outcome::Delivered) {
            cs.acked++;
            cs.rtt_ms.push_back(r.rtt_ms);
            reliable_ids_.erase(it);
        } else if (r.outcome == Outcome::Failed) {
            cs.failed++;
            reliable_ids_.erase(it);
        }
    }

    // -- Events --------------------------------------------------------------

    void ScheduleEvent(const Event& e) {
        uint64_t at = measure_start_ms_ + ToMs(e.at_s);
        if (at >= end_ms_) {
            return;
        }
        switch (e.type) {
            case Event::Type::kReset:
                Schedule(at, [this, e] { ResetNode(e); });
                break;
            case Event::Type::kLinkDown:
            case Event::Type::kLinkUp: {
                bool active = e.type == Event::Type::kLinkUp;
                Schedule(at, [this, e, active] {
                    SetLinkStatus(*topo_[e.a], *topo_[e.b], active);
                });
                if (e.until_s) {
                    uint64_t revert = measure_start_ms_ + ToMs(*e.until_s);
                    if (revert < end_ms_) {
                        Schedule(revert, [this, e, active] {
                            SetLinkStatus(*topo_[e.a], *topo_[e.b], !active);
                        });
                    }
                }
                break;
            }
        }
    }

    void ResetNode(const Event& e) {
        int i = e.node;
        if (!up_[i]) {
            return;
        }
        HarvestFrames();
        ShutdownNode(*topo_[i]);
        up_[i] = false;
        stats_[i].resets++;
        size_t index = resets_.size();
        ResetRecord rec;
        rec.node = i;
        rec.reset_at_ms = Elapsed() - measure_start_ms_;
        resets_.push_back(rec);
        Schedule(Elapsed() + ToMs(e.down_s), [this, i, index] {
            if (!BuildStack(*topo_[i])) {
                ADD_FAILURE() << "Rebuilding node " << i << " failed";
                return;
            }
            WireNode(i);
            Result r = StartNode(*topo_[i]);
            if (!r) {
                ADD_FAILURE() << "Restarting node " << i
                              << " failed: " << r.GetErrorMessage();
                return;
            }
            up_[i] = true;
            {
                std::lock_guard<std::mutex> lock(mu_);
                resets_[index].booted = true;
                resets_[index].boot_abs_ms = Now();
            }
            PollRecovery(index);
        });
    }

    void PollRecovery(size_t index) {
        ResetRecord& rec = resets_[index];
        int i = rec.node;
        if (!up_[i]) {
            return;
        }
        uint64_t since_boot = Now() - rec.boot_abs_ms;
        if (!rec.rejoin_ms && IsJoined(i)) {
            rec.rejoin_ms = since_boot;
        }
        // Routes are judged only once the node is back in the network, since
        // the others may still hold the node's routes from before the reset
        if (rec.rejoin_ms && !rec.route_ms) {
            bool routed = true;
            if (i == s_.sink) {
                for (int n = 0; n < s_.nodes && routed; n++) {
                    routed = n == s_.sink || !up_[n] || HasRoute(n, s_.sink);
                }
            } else {
                routed = HasRoute(i, s_.sink) && HasRoute(s_.sink, i);
            }
            if (routed) {
                rec.route_ms = since_boot;
            }
        }
        if (!rec.rejoin_ms || !rec.route_ms) {
            Schedule(Elapsed() + static_cast<uint64_t>(s_.poll_ms),
                     [this, index] { PollRecovery(index); });
        }
    }

    // -- Sampling ------------------------------------------------------------

    /// Move every frame the nodes transmitted since the last call into the
    /// per-node counters of the current phase
    void HarvestFrames() {
        for (int i = 0; i < s_.nodes; i++) {
            AddressType addr = Addr(i);
            auto frames = virtual_network_.GetSentMessages(addr);
            virtual_network_.ClearSentMessages(addr);
            const RadioConfig& rc = topo_[i]->radio_config;
            FrameStats& fs =
                measuring_ ? stats_[i].measured : stats_[i].formation;
            double bucket = 0;
            for (const auto& f : frames) {
                uint8_t type = f.size() > kTypeOffset ? f[kTypeOffset] : 0;
                FrameCat cat = CategoryOf(type);
                double toa = test::CalculateLoRaTimeOnAir(
                    static_cast<uint8_t>(f.size()), rc.getSpreadingFactor(),
                    static_cast<uint32_t>(rc.getBandwidth() * 1000),
                    rc.getCodingRate(), rc.getPreambleLength(), true,
                    rc.getCRC());
                fs.frames[cat]++;
                fs.airtime_ms[cat] += toa;
                fs.bytes += f.size();
                bucket += toa;
                if (measuring_) {
                    tx_by_type_[TypeName(type)]++;
                }
            }
            if (measuring_) {
                stats_[i].airtime_buckets.push_back(bucket);
            }
        }
        if (measuring_) {
            bucket_end_ms_.push_back(Elapsed());
        }
    }

    void Sample() {
        HarvestFrames();
        uint64_t total = 0;
        for (int i = 0; i < s_.nodes; i++) {
            if (!up_[i] || !topo_[i]->protocol) {
                continue;
            }
            uint32_t q =
                static_cast<uint32_t>(topo_[i]->protocol->GetTxQueueSize());
            NodeStats& ns = stats_[i];
            ns.queue_max = std::max(ns.queue_max, q);
            ns.queue_sum += q;
            ns.queue_samples++;
            total += q;
        }
        queue_totals_.push_back(total);
    }

    void Finish() {
        Sample();
        for (int i = 0; i < s_.nodes; i++) {
            stats_[i].received =
                virtual_network_.GetReceivedMessageCount(Addr(i));
            stats_[i].dropped =
                virtual_network_.GetDroppedMessageCount(Addr(i));
            stats_[i].collisions = virtual_network_.GetCollisionCount(Addr(i));
        }
        reliable_pending_ = 0;
        for (int i = 0; i < s_.nodes; i++) {
            if (up_[i] && topo_[i]->protocol) {
                reliable_pending_ += Net(i)->GetReliablePendingCount();
            }
        }
        final_ms_ = Elapsed();
        {
            std::lock_guard<std::mutex> lock(mu_);
            measuring_ = false;
        }
        done_ = true;
    }

    // -- Results -------------------------------------------------------------

    double MeasuredSeconds() const {
        return static_cast<double>(end_ms_ - measure_start_ms_) / 1000.0;
    }

    /// Highest airtime of the node within any window of up to one hour,
    /// as a fraction of that window
    double MaxHourDuty(const NodeStats& ns) const {
        double window_ms = std::min(3600000.0, MeasuredSeconds() * 1000.0);
        double best = 0;
        size_t n = std::min(ns.airtime_buckets.size(), bucket_end_ms_.size());
        size_t lo = 0;
        double sum = 0;
        for (size_t hi = 0; hi < n; hi++) {
            sum += ns.airtime_buckets[hi];
            while (lo < hi &&
                   static_cast<double>(bucket_end_ms_[hi] -
                                       bucket_end_ms_[lo]) >= window_ms) {
                sum -= ns.airtime_buckets[lo];
                lo++;
            }
            best = std::max(best, sum);
        }
        return window_ms > 0 ? best / window_ms : 0.0;
    }

    void WriteClass(json::Writer& w, Cls cls) {
        const ClassStats& cs = classes_[cls];
        w.Key(kClassNames[cls]).BeginObject();
        w.Field("generated", static_cast<double>(cs.generated));
        w.Field("delivered", static_cast<double>(cs.delivered));
        w.Key("pdr");
        if (cs.generated > 0) {
            w.Number(Ratio(cs.delivered, cs.generated));
        } else {
            w.Null();
        }
        w.Field("rejected", static_cast<double>(cs.rejected));
        w.Field("source_down", static_cast<double>(cs.source_down));
        w.Field("duplicates", static_cast<double>(cs.duplicates));
        w.Field("acked", static_cast<double>(cs.acked));
        w.Field("failed", static_cast<double>(cs.failed));
        WriteLatency(w, "latency_ms", cs.latency_ms);
        WriteLatency(w, "rtt_ms", cs.rtt_ms);
        w.EndObject();
    }

    std::string BuildResult() {
        json::Writer w;
        const double seconds = MeasuredSeconds();
        const double hours = seconds / 3600.0;

        w.BeginObject();
        w.Field("lmsim", 1.0);
        w.Field("scenario", s_.name);
        w.Field("seed", static_cast<double>(s_.seed));
        w.Field("nodes", static_cast<double>(s_.nodes));
        w.Field("topology", s_.topology);
        w.Field("links", static_cast<double>(s_.links.size()));
        w.Field("graph_connected", s_.connected);
        w.Field("protocol_family", "loramesh");

        w.Field("converged", convergence_ms_.has_value());
        WriteOptional(w, "formation_ms", formation_ms_);
        WriteOptional(w, "convergence_ms", convergence_ms_);
        w.Field("measure_start_ms", static_cast<double>(measure_start_ms_));
        w.Field("measured_s", seconds);
        w.Field("superframe_ms", static_cast<double>(superframe_ms_));
        w.Field("slot_ms", static_cast<double>(slot_ms_));

        // U2: delivery and latency per traffic class
        w.Key("classes").BeginObject();
        for (int c = 0; c < kClassCount; c++) {
            WriteClass(w, static_cast<Cls>(c));
        }
        w.EndObject();
        w.Field("reliable_pending_at_end",
                static_cast<double>(reliable_pending_));

        // U5: recovery after each reset
        w.Key("recovery").BeginArray();
        for (const ResetRecord& rec : resets_) {
            w.BeginObject();
            w.Field("node", static_cast<double>(rec.node));
            w.Field("reset_at_ms", static_cast<double>(rec.reset_at_ms));
            w.Field("booted", rec.booted);
            WriteOptional(w, "rejoin_ms", rec.rejoin_ms);
            WriteOptional(w, "route_ms", rec.route_ms);
            WriteOptional(w, "first_delivery_ms", rec.first_delivery_ms);
            w.EndObject();
        }
        w.EndArray();

        // Link plane over the measured window and the drain
        FrameStats total;
        FrameStats formation;
        uint64_t received = 0, dropped = 0, collisions = 0;
        uint32_t queue_max = 0;
        std::vector<double> node_airtime, node_duty, node_duty_hour;
        std::vector<uint64_t> node_frames, node_data, node_ctrl, node_queue_max;
        double duty_max = 0, duty_hour_max = 0, airtime_max = 0;
        for (const NodeStats& ns : stats_) {
            for (int c = 0; c < kCatCount; c++) {
                total.frames[c] += ns.measured.frames[c];
                total.airtime_ms[c] += ns.measured.airtime_ms[c];
                formation.frames[c] += ns.formation.frames[c];
                formation.airtime_ms[c] += ns.formation.airtime_ms[c];
            }
            total.bytes += ns.measured.bytes;
            received += ns.received;
            dropped += ns.dropped;
            collisions += ns.collisions;
            queue_max = std::max(queue_max, ns.queue_max);
            double air = ns.measured.Airtime();
            double duty = seconds > 0 ? air / (seconds * 1000.0) : 0.0;
            double duty_hour = MaxHourDuty(ns);
            node_airtime.push_back(air);
            node_duty.push_back(duty);
            node_duty_hour.push_back(duty_hour);
            node_frames.push_back(ns.measured.Frames());
            node_data.push_back(ns.measured.frames[kData]);
            node_ctrl.push_back(ns.measured.ControlFrames());
            node_queue_max.push_back(ns.queue_max);
            duty_max = std::max(duty_max, duty);
            duty_hour_max = std::max(duty_hour_max, duty_hour);
            airtime_max = std::max(airtime_max, air);
        }

        uint64_t generated = 0, delivered = 0;
        for (const ClassStats& cs : classes_) {
            generated += cs.generated;
            delivered += cs.delivered;
        }
        const uint64_t ctrl_frames = total.ControlFrames();
        const double ctrl_air = total.ControlAirtime();

        w.Key("tx").BeginObject();
        w.Field("frames", static_cast<double>(total.Frames()));
        w.Field("bytes", static_cast<double>(total.bytes));
        w.Key("frames_by_category").BeginObject();
        for (int c = 0; c < kCatCount; c++) {
            w.Field(kCatNames[c], static_cast<double>(total.frames[c]));
        }
        w.EndObject();
        w.Key("airtime_ms_by_category").BeginObject();
        for (int c = 0; c < kCatCount; c++) {
            w.Field(kCatNames[c], total.airtime_ms[c]);
        }
        w.EndObject();
        w.Key("frames_by_type").BeginObject();
        for (const auto& [name, count] : tx_by_type_) {
            w.Field(name, static_cast<double>(count));
        }
        w.EndObject();
        // U1: airtime per node (estimated from frame lengths until the
        // network model reports transmitted airtime itself)
        w.Field("airtime_source", "frame_length_estimate");
        w.Field("airtime_ms_total", total.Airtime());
        w.Field("airtime_ms_node_max", airtime_max);
        w.Field("duty_cycle_node_max", duty_max);
        w.Field("duty_cycle_1h_node_max", duty_hour_max);
        // U6 and E2: cost per application message
        w.Key("data_frames_per_message");
        generated > 0 ? w.Number(Ratio(total.frames[kData], generated))
                      : w.Null();
        w.Key("frames_per_delivered");
        delivered > 0 ? w.Number(Ratio(total.Frames(), delivered)) : w.Null();
        w.Key("airtime_ms_per_delivered");
        delivered > 0
            ? w.Number(total.Airtime() / static_cast<double>(delivered))
            : w.Null();
        // E4: control traffic (routing, synchronisation, join, slots)
        w.Field("control_frames", static_cast<double>(ctrl_frames));
        w.Field("control_airtime_ms", ctrl_air);
        w.Key("control_frames_per_node_hour");
        hours > 0
            ? w.Number(static_cast<double>(ctrl_frames) / s_.nodes / hours)
            : w.Null();
        w.Key("control_airtime_ms_per_node_hour");
        hours > 0 ? w.Number(ctrl_air / s_.nodes / hours) : w.Null();
        w.Field("formation_frames", static_cast<double>(formation.Frames()));
        w.Field("formation_airtime_ms", formation.Airtime());
        w.EndObject();

        w.Key("link").BeginObject();
        w.Field("received", static_cast<double>(received));
        w.Field("dropped", static_cast<double>(dropped));
        w.Field("collisions", static_cast<double>(collisions));
        w.Field("collision_rate",
                Ratio(collisions, received + dropped + collisions));
        w.EndObject();

        double queue_mean = 0;
        for (uint64_t q : queue_totals_) {
            queue_mean += static_cast<double>(q);
        }
        double final_quarter = 0;
        size_t start = queue_totals_.size() * 3 / 4;
        for (size_t k = start; k < queue_totals_.size(); k++) {
            final_quarter += static_cast<double>(queue_totals_[k]);
        }
        w.Key("queue").BeginObject();
        w.Field("node_max", static_cast<double>(queue_max));
        w.Field("network_mean", queue_totals_.empty()
                                    ? 0.0
                                    : queue_mean / queue_totals_.size());
        w.Field("network_final_quarter_mean",
                queue_totals_.size() > start
                    ? final_quarter /
                          static_cast<double>(queue_totals_.size() - start)
                    : 0.0);
        w.Field("samples", static_cast<double>(queue_totals_.size()));
        w.EndObject();

        // Physical-channel and energy accounting (U4, per-SF airtime,
        // capture, interference) are null until the network model reports
        // them; see tools/lmsim/README.md.
        w.Key("channel").Null();
        w.Key("energy").Null();

        w.Key("per_node").BeginObject();
        w.NumberArray("tx_frames", node_frames);
        w.NumberArray("data_frames", node_data);
        w.NumberArray("control_frames", node_ctrl);
        w.NumberArray("airtime_ms", node_airtime);
        w.NumberArray("duty_cycle", node_duty);
        w.NumberArray("duty_cycle_1h", node_duty_hour);
        w.NumberArray("queue_max", node_queue_max);
        w.EndObject();

        w.Field("sim_end_ms", static_cast<double>(final_ms_));
        w.EndObject();
        return w.str();
    }

    std::string BuildCsv() {
        std::ostringstream csv;
        const double seconds = MeasuredSeconds();
        csv << "node,address,role,resets,tx_frames";
        for (const char* cat : kCatNames) {
            csv << "," << cat << "_frames";
        }
        csv << ",airtime_ms,duty_cycle,duty_cycle_1h,queue_max,queue_mean";
        for (const char* cls : kClassNames) {
            csv << "," << cls << "_generated," << cls << "_delivered";
        }
        csv << ",link_received,link_dropped,link_collisions"
            << ",formation_frames,formation_airtime_ms\n";
        for (int i = 0; i < s_.nodes; i++) {
            const NodeStats& ns = stats_[i];
            const char* role = i == s_.sink ? "sink" : "node";
            if (i == s_.manager) {
                role = i == s_.sink ? "sink+manager" : "manager";
            }
            double air = ns.measured.Airtime();
            csv << i << "," << json::FormatNumber(Addr(i)) << "," << role << ","
                << ns.resets << "," << ns.measured.Frames();
            for (int c = 0; c < kCatCount; c++) {
                csv << "," << ns.measured.frames[c];
            }
            csv << "," << json::FormatNumber(air) << ","
                << json::FormatNumber(seconds > 0 ? air / (seconds * 1000.0)
                                                  : 0)
                << "," << json::FormatNumber(MaxHourDuty(ns)) << ","
                << ns.queue_max << ","
                << json::FormatNumber(ns.queue_samples > 0
                                          ? static_cast<double>(ns.queue_sum) /
                                                ns.queue_samples
                                          : 0.0);
            for (int c = 0; c < kClassCount; c++) {
                csv << "," << ns.generated[c] << "," << ns.delivered[c];
            }
            csv << "," << ns.received << "," << ns.dropped << ","
                << ns.collisions << "," << ns.formation.Frames() << ","
                << json::FormatNumber(ns.formation.Airtime()) << "\n";
        }
        return csv.str();
    }

    const Scenario& s_;
    RunOutput* out_;
    std::mt19937 traffic_rng_;

    std::vector<TestNode*> topo_;
    std::vector<bool> up_;
    std::priority_queue<Action, std::vector<Action>, std::greater<Action>>
        actions_;
    uint64_t next_action_seq_ = 0;
    uint32_t base_ms_ = 0;
    bool done_ = false;

    std::optional<uint64_t> formation_ms_;
    std::optional<uint64_t> convergence_ms_;
    bool measuring_ = false;
    uint64_t measure_start_ms_ = 0;
    uint64_t traffic_end_ms_ = 0;
    uint64_t end_ms_ = 0;
    uint64_t final_ms_ = 0;
    uint32_t superframe_ms_ = 0;
    uint32_t slot_ms_ = 0;

    std::mutex mu_;
    uint32_t app_seq_ = 0;
    std::array<ClassStats, kClassCount> classes_{};
    std::set<uint32_t> delivered_seqs_;
    std::map<uint64_t, Cls> reliable_ids_;
    std::vector<NodeStats> stats_;
    std::vector<ResetRecord> resets_;
    std::vector<uint64_t> bucket_end_ms_;
    std::vector<uint64_t> queue_totals_;
    std::map<std::string, uint64_t> tx_by_type_;
    size_t reliable_pending_ = 0;
};

}  // namespace

void RegisterScenario(const Scenario& scenario, RunOutput* output) {
    ::testing::RegisterTest("Lmsim", "Scenario", nullptr, nullptr, __FILE__,
                            __LINE__,
                            [&scenario, output]() -> test::RoutingTestFixture* {
                                return new ScenarioRunner(scenario, output);
                            });
}

}  // namespace lmsim
}  // namespace loramesher
