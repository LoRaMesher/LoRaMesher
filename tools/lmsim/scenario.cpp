/**
 * @file scenario.cpp
 * @brief lmsim scenario reader, topology generators and setting overrides
 */
#include "scenario.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <queue>
#include <random>
#include <set>

namespace loramesher {
namespace lmsim {
namespace {

/**
 * @brief Reads the keys of one JSON object and rejects the ones never read
 */
class ObjectReader {
   public:
    ObjectReader(const json::Value& value, std::string path)
        : object_(value.AsObject(path)), path_(std::move(path)) {}

    ~ObjectReader() noexcept(false) {
        if (std::uncaught_exceptions() > 0) {
            return;
        }
        for (const auto& [key, unused] : object_) {
            if (used_.count(key) == 0) {
                throw json::Error(Path(key) + ": unknown key");
            }
        }
    }

    ObjectReader(const ObjectReader&) = delete;
    ObjectReader& operator=(const ObjectReader&) = delete;

    std::string Path(const std::string& key) const {
        return path_.empty() ? key : path_ + "." + key;
    }

    const json::Value* Find(const std::string& key) {
        used_.insert(key);
        auto it = object_.find(key);
        if (it == object_.end() || it->second.IsNull()) {
            return nullptr;
        }
        return &it->second;
    }

    double Number(const std::string& key, double fallback, double min,
                  double max) {
        const json::Value* v = Find(key);
        if (v == nullptr) {
            return fallback;
        }
        double d = v->AsNumber(Path(key));
        if (d < min || d > max) {
            throw json::Error(Path(key) + ": must be between " +
                              json::FormatNumber(min) + " and " +
                              json::FormatNumber(max));
        }
        return d;
    }

    int Integer(const std::string& key, int fallback, int min, int max) {
        double d = Number(key, fallback, min, max);
        if (d != std::floor(d)) {
            throw json::Error(Path(key) + ": must be an integer");
        }
        return static_cast<int>(d);
    }

    bool Bool(const std::string& key, bool fallback) {
        const json::Value* v = Find(key);
        return v == nullptr ? fallback : v->AsBool(Path(key));
    }

    std::string String(const std::string& key, const std::string& fallback) {
        const json::Value* v = Find(key);
        return v == nullptr ? fallback : v->AsString(Path(key));
    }

    std::vector<int> IntList(const std::string& key, int max) {
        std::vector<int> out;
        const json::Value* v = Find(key);
        if (v == nullptr) {
            return out;
        }
        for (const json::Value& item : v->AsArray(Path(key))) {
            double d = item.AsNumber(Path(key));
            if (d < 0 || d >= max || d != std::floor(d)) {
                throw json::Error(Path(key) + ": node index out of range");
            }
            out.push_back(static_cast<int>(d));
        }
        return out;
    }

   private:
    const json::Object& object_;
    std::string path_;
    std::set<std::string> used_;
};

/// Uniform double in [0, 1) from a 32-bit generator, the same on every platform
double Uniform(std::mt19937& rng) {
    return static_cast<double>(rng()) / 4294967296.0;
}

bool IsConnected(int nodes, const std::vector<Link>& links) {
    if (nodes <= 1) {
        return true;
    }
    std::vector<std::vector<int>> adj(nodes);
    for (const Link& l : links) {
        adj[l.a].push_back(l.b);
        adj[l.b].push_back(l.a);
    }
    std::vector<bool> seen(nodes, false);
    std::queue<int> todo;
    todo.push(0);
    seen[0] = true;
    int count = 1;
    while (!todo.empty()) {
        int n = todo.front();
        todo.pop();
        for (int m : adj[n]) {
            if (!seen[m]) {
                seen[m] = true;
                count++;
                todo.push(m);
            }
        }
    }
    return count == nodes;
}

void BuildLine(Scenario& s) {
    for (int i = 0; i + 1 < s.nodes; i++) {
        s.links.push_back({i, i + 1, s.link_loss});
    }
}

void BuildGrid(Scenario& s) {
    int cols = s.grid_cols > 0
                   ? s.grid_cols
                   : static_cast<int>(std::ceil(std::sqrt(s.nodes)));
    s.grid_cols = cols;
    for (int i = 0; i < s.nodes; i++) {
        int r = i / cols;
        int c = i % cols;
        s.positions.emplace_back(c, r);
        auto add = [&](int rr, int cc) {
            if (cc < 0 || cc >= cols) {
                return;
            }
            int j = rr * cols + cc;
            if (j < s.nodes && j > i) {
                s.links.push_back({i, j, s.link_loss});
            }
        };
        add(r, c + 1);
        add(r + 1, c);
        if (s.grid_diagonal) {
            add(r + 1, c + 1);
            add(r + 1, c - 1);
        }
    }
}

void BuildRandom(Scenario& s) {
    if (s.radius <= 0) {
        throw json::Error("topology.radius: must be positive for random");
    }
    // A separate stream per topology seed keeps the placement independent of
    // the protocol's random streams.
    std::mt19937 rng(s.seed ^ 0x9E3779B9u);
    constexpr int kAttempts = 200;
    for (int attempt = 0; attempt < kAttempts; attempt++) {
        s.positions.clear();
        s.links.clear();
        for (int i = 0; i < s.nodes; i++) {
            double x = Uniform(rng) * s.area;
            double y = Uniform(rng) * s.area;
            s.positions.emplace_back(x, y);
        }
        for (int i = 0; i < s.nodes; i++) {
            for (int j = i + 1; j < s.nodes; j++) {
                double dx = s.positions[i].first - s.positions[j].first;
                double dy = s.positions[i].second - s.positions[j].second;
                if (std::sqrt(dx * dx + dy * dy) <= s.radius) {
                    s.links.push_back({i, j, s.link_loss});
                }
            }
        }
        s.connected = IsConnected(s.nodes, s.links);
        if (s.connected) {
            return;
        }
    }
}

void BuildExplicit(Scenario& s, const json::Value& list,
                   const std::string& path) {
    std::set<std::pair<int, int>> seen;
    for (const json::Value& item : list.AsArray(path)) {
        const json::Array& pair = item.AsArray(path);
        if (pair.size() < 2 || pair.size() > 3) {
            throw json::Error(path + ": each link is [a, b] or [a, b, loss]");
        }
        Link l;
        double a = pair[0].AsNumber(path);
        double b = pair[1].AsNumber(path);
        if (a < 0 || b < 0 || a >= s.nodes || b >= s.nodes || a == b ||
            a != std::floor(a) || b != std::floor(b)) {
            throw json::Error(path + ": invalid node index in a link");
        }
        l.a = static_cast<int>(std::min(a, b));
        l.b = static_cast<int>(std::max(a, b));
        l.loss = pair.size() == 3 ? static_cast<float>(pair[2].AsNumber(path))
                                  : s.link_loss;
        if (l.loss < 0.0f || l.loss > 1.0f) {
            throw json::Error(path + ": loss must be between 0 and 1");
        }
        if (!seen.insert({l.a, l.b}).second) {
            throw json::Error(path + ": duplicate link");
        }
        s.links.push_back(l);
    }
    s.connected = IsConnected(s.nodes, s.links);
}

void ParseTopology(Scenario& s, const json::Value& value) {
    ObjectReader r(value, "topology");
    s.topology = r.String("type", "line");
    s.link_loss = static_cast<float>(r.Number("loss", 0.0, 0.0, 1.0));
    s.grid_cols = r.Integer("cols", 0, 0, 1000);
    s.grid_diagonal = r.Bool("diagonal", false);
    s.radius = r.Number("radius", 0.0, 0.0, 1e9);
    s.area = r.Number("area", 1.0, 1e-9, 1e9);
    const json::Value* links = r.Find("links");
    if (s.topology == "line") {
        BuildLine(s);
    } else if (s.topology == "grid") {
        BuildGrid(s);
    } else if (s.topology == "random") {
        BuildRandom(s);
    } else if (s.topology == "links") {
        if (links == nullptr) {
            throw json::Error("topology.links: required for type \"links\"");
        }
        BuildExplicit(s, *links, "topology.links");
        return;
    } else {
        throw json::Error("topology.type: one of line, grid, random, links");
    }
    if (links != nullptr) {
        throw json::Error("topology.links: only for type \"links\"");
    }
}

TrafficClassSpec ParseTraffic(const json::Value* value, const std::string& path,
                              int nodes, bool reliable_default) {
    TrafficClassSpec t;
    if (value == nullptr) {
        return t;
    }
    ObjectReader r(*value, path);
    t.enabled = r.Bool("enabled", true);
    t.period_s = r.Number("period_s", 60.0, 0.001, 1e7);
    t.jitter_s = r.Number("jitter_s", 0.0, 0.0, 1e7);
    if (t.jitter_s >= t.period_s) {
        throw json::Error(path + ".jitter_s: must be below period_s");
    }
    t.size = r.Integer("size", 20, 0, 255);
    t.reliable = r.Bool("reliable", reliable_default);
    t.retries = r.Integer("retries", 3, 0, 15);
    t.nodes = r.IntList("nodes", nodes);
    return t;
}

Event ParseEvent(const json::Value& value, const std::string& path, int nodes) {
    ObjectReader r(value, path);
    Event e;
    std::string type = r.String("type", "");
    e.at_s = r.Number("at_s", 0.0, 0.0, 1e9);
    if (type == "reset") {
        e.type = Event::Type::kReset;
        e.node = r.Integer("node", -1, 0, nodes - 1);
        if (e.node < 0) {
            throw json::Error(path + ".node: required");
        }
        e.down_s = r.Number("down_s", 5.0, 0.0, 1e9);
    } else if (type == "link_down" || type == "link_up") {
        e.type =
            type == "link_down" ? Event::Type::kLinkDown : Event::Type::kLinkUp;
        e.a = r.Integer("a", -1, 0, nodes - 1);
        e.b = r.Integer("b", -1, 0, nodes - 1);
        if (e.a < 0 || e.b < 0 || e.a == e.b) {
            throw json::Error(path + ": a and b must be two node indices");
        }
        if (const json::Value* until = r.Find("until_s")) {
            e.until_s = until->AsNumber(path + ".until_s");
            if (*e.until_s <= e.at_s) {
                throw json::Error(path + ".until_s: must be after at_s");
            }
        }
    } else {
        throw json::Error(path + ".type: one of reset, link_down, link_up");
    }
    return e;
}

uint32_t ToUint(const json::Value& v, const std::string& path, double max) {
    double d = v.AsNumber(path);
    if (d < 0 || d > max || d != std::floor(d)) {
        throw json::Error(path + ": must be an integer between 0 and " +
                          json::FormatNumber(max));
    }
    return static_cast<uint32_t>(d);
}

float ToFloat(const json::Value& v, const std::string& path, double min,
              double max) {
    double d = v.AsNumber(path);
    if (d < min || d > max) {
        throw json::Error(path + ": must be between " +
                          json::FormatNumber(min) + " and " +
                          json::FormatNumber(max));
    }
    return static_cast<float>(d);
}

types::protocols::lora_mesh::SubslotConfig ToSubslots(
    const json::Value& v, const std::string& path,
    types::protocols::lora_mesh::SubslotConfig config) {
    ObjectReader r(v, path);
    config.num_subslots =
        static_cast<uint8_t>(r.Integer("num_subslots", config.num_subslots, 1,
                                       std::numeric_limits<uint8_t>::max()));
    config.guard_time_ms = static_cast<uint32_t>(r.Integer(
        "guard_time_ms", static_cast<int>(config.guard_time_ms), 0, 100000));
    return config;
}

}  // namespace

void ApplyProtocolOverrides(const json::Object& overrides,
                            LoRaMeshProtocolConfig& c) {
    constexpr double kU8 = std::numeric_limits<uint8_t>::max();
    constexpr double kU32 = std::numeric_limits<uint32_t>::max();
    using Setter = std::function<void(const json::Value&, const std::string&)>;
    const std::map<std::string, Setter> setters = {
        {"hello_interval_ms",
         [&](const json::Value& v, const std::string& p) {
             c.setHelloInterval(ToUint(v, p, kU32));
         }},
        {"route_timeout_ms",
         [&](const json::Value& v, const std::string& p) {
             c.setRouteTimeout(ToUint(v, p, kU32));
         }},
        {"max_hops",
         [&](const json::Value& v, const std::string& p) {
             c.setMaxHops(static_cast<uint8_t>(ToUint(v, p, kU8)));
         }},
        {"max_packet_size",
         [&](const json::Value& v, const std::string& p) {
             c.setMaxPacketSize(static_cast<uint8_t>(ToUint(v, p, kU8)));
         }},
        {"default_data_slots",
         [&](const json::Value& v, const std::string& p) {
             c.setDefaultDataSlots(static_cast<uint8_t>(ToUint(v, p, kU8)));
         }},
        {"max_data_slots",
         [&](const json::Value& v, const std::string& p) {
             c.setMaxDataSlots(static_cast<uint8_t>(ToUint(v, p, kU8)));
         }},
        {"joining_timeout_ms",
         [&](const json::Value& v, const std::string& p) {
             c.setJoiningTimeout(ToUint(v, p, kU32));
         }},
        {"max_network_nodes",
         [&](const json::Value& v, const std::string& p) {
             c.setMaxNetworkNodes(static_cast<uint8_t>(ToUint(v, p, kU8)));
         }},
        {"guard_time_ms",
         [&](const json::Value& v, const std::string& p) {
             c.setGuardTime(ToUint(v, p, kU32));
         }},
        {"wake_up_guard_ms",
         [&](const json::Value& v, const std::string& p) {
             c.setWakeUpGuardTime(ToUint(v, p, kU32));
         }},
        {"target_duty_cycle",
         [&](const json::Value& v, const std::string& p) {
             c.setTargetDutyCycle(ToFloat(v, p, 0.0001, 1.0));
         }},
        {"min_sleep_fraction",
         [&](const json::Value& v, const std::string& p) {
             c.setMinSleepFraction(ToFloat(v, p, 0.0, 1.0));
         }},
        {"churn_margin_slots",
         [&](const json::Value& v, const std::string& p) {
             c.setChurnMarginSlots(static_cast<uint8_t>(ToUint(v, p, kU8)));
         }},
        {"link_quality_ewma_alpha",
         [&](const json::Value& v, const std::string& p) {
             c.setLinkQualityEwmaAlpha(ToFloat(v, p, 0.0, 1.0));
         }},
        {"consecutive_missed_for_inactivation",
         [&](const json::Value& v, const std::string& p) {
             c.setConsecutiveMissedForInactivation(
                 static_cast<uint8_t>(ToUint(v, p, kU8)));
         }},
        {"min_consecutive_for_reactivation",
         [&](const json::Value& v, const std::string& p) {
             c.setMinConsecutiveForReactivation(
                 static_cast<uint8_t>(ToUint(v, p, kU8)));
         }},
        {"sync_beacon_subslots",
         [&](const json::Value& v, const std::string& p) {
             c.setSyncBeaconSubslotConfig(
                 ToSubslots(v, p, c.getSyncBeaconSubslotConfig()));
         }},
        {"discovery_subslots",
         [&](const json::Value& v, const std::string& p) {
             c.setDiscoverySubslotConfig(
                 ToSubslots(v, p, c.getDiscoverySubslotConfig()));
         }},
    };
    for (const auto& [key, value] : overrides) {
        auto it = setters.find(key);
        if (it == setters.end()) {
            throw json::Error("protocol." + key + ": unknown setting");
        }
        it->second(value, "protocol." + key);
    }
    std::string problem = c.Validate();
    if (!problem.empty()) {
        throw json::Error("protocol: " + problem);
    }
}

void ApplyRadioOverrides(const json::Object& overrides, RadioConfig& config) {
    for (const auto& [key, value] : overrides) {
        std::string path = "radio." + key;
        if (key == "sf") {
            double sf = value.AsNumber(path);
            if (sf < 6 || sf > 12 || sf != std::floor(sf)) {
                throw json::Error(path + ": must be an integer from 6 to 12");
            }
            config.setSpreadingFactor(static_cast<uint8_t>(sf));
        } else if (key == "bw_khz") {
            config.setBandwidth(ToFloat(value, path, 7.8, 500.0));
        } else if (key == "cr") {
            double cr = value.AsNumber(path);
            if (cr < 5 || cr > 8 || cr != std::floor(cr)) {
                throw json::Error(path + ": 5 to 8 (coding rate 4/5 to 4/8)");
            }
            config.setCodingRate(static_cast<uint8_t>(cr));
        } else if (key == "preamble") {
            Result r = config.setPreambleLength(
                static_cast<uint16_t>(ToUint(value, path, 65535)));
            if (!r) {
                throw json::Error(path + ": " + r.GetErrorMessage());
            }
        } else {
            throw json::Error(path +
                              ": unknown setting (sf, bw_khz, cr, "
                              "preamble)");
        }
    }
}

Scenario ParseScenario(const json::Value& root) {
    Scenario s;
    ObjectReader r(root, "");
    s.name = r.String("name", s.name);
    s.seed = static_cast<uint32_t>(
        r.Number("seed", 1.0, 0.0, std::numeric_limits<uint32_t>::max()));
    s.nodes = r.Integer("nodes", 0, 1, 200);
    if (s.nodes < 1) {
        throw json::Error("nodes: required");
    }
    if (const json::Value* topo = r.Find("topology")) {
        ParseTopology(s, *topo);
    } else {
        BuildLine(s);
    }
    s.sink = r.Integer("sink", 0, 0, s.nodes - 1);
    s.manager = r.Integer("manager", s.sink, -1, s.nodes - 1);
    s.base_address =
        static_cast<AddressType>(r.Integer("base_address", 0x1000, 1, 0x7F00));
    if (s.base_address + s.nodes > 0x7FFF) {
        throw json::Error("base_address: addresses must stay unicast");
    }

    if (const json::Value* p = r.Find("protocol")) {
        s.protocol = p->AsObject("protocol");
        LoRaMeshProtocolConfig probe(s.base_address);
        ApplyProtocolOverrides(s.protocol, probe);
    }
    if (const json::Value* radio = r.Find("radio")) {
        s.radio = radio->AsObject("radio");
        RadioConfig probe;
        ApplyRadioOverrides(s.radio, probe);
    }

    if (const json::Value* traffic = r.Find("traffic")) {
        ObjectReader t(*traffic, "traffic");
        s.telemetry = ParseTraffic(t.Find("telemetry"), "traffic.telemetry",
                                   s.nodes, false);
        s.alarm = ParseTraffic(t.Find("alarm"), "traffic.alarm", s.nodes, true);
        s.downlink = ParseTraffic(t.Find("downlink"), "traffic.downlink",
                                  s.nodes, false);
    }

    if (const json::Value* events = r.Find("events")) {
        const json::Array& list = events->AsArray("events");
        for (size_t i = 0; i < list.size(); i++) {
            s.events.push_back(ParseEvent(
                list[i], "events[" + std::to_string(i) + "]", s.nodes));
        }
    }

    s.duration_s = r.Number("duration_s", s.duration_s, 1.0, 1e7);
    s.drain_s = r.Number("drain_s", s.drain_s, 0.0, 1e7);
    s.converge_timeout_s =
        r.Number("converge_timeout_s", s.converge_timeout_s, 1.0, 1e7);
    if (const json::Value* start = r.Find("measure_start_s")) {
        s.measure_start_s = start->AsNumber("measure_start_s");
        if (*s.measure_start_s < 0) {
            throw json::Error("measure_start_s: must not be negative");
        }
    }
    s.poll_ms = r.Number("poll_ms", s.poll_ms, 1.0, 60000.0);
    s.sample_s = r.Number("sample_s", s.sample_s, 0.1, 3600.0);
    s.boot_spread_s = r.Number("boot_spread_s", s.boot_spread_s, 0.0, 1e6);
    return s;
}

void ApplyOverride(json::Value& root, const std::string& assignment) {
    size_t eq = assignment.find('=');
    if (eq == std::string::npos || eq == 0) {
        throw json::Error("--set " + assignment + ": expected path=value");
    }
    std::string path = assignment.substr(0, eq);
    std::string text = assignment.substr(eq + 1);
    json::Value value;
    try {
        value = json::Parse(text);
    } catch (const json::Error&) {
        value = json::Value(text);
    }

    json::Value* node = &root;
    size_t start = 0;
    while (true) {
        size_t dot = path.find('.', start);
        std::string key = path.substr(start, dot - start);
        if (key.empty()) {
            throw json::Error("--set " + assignment + ": empty path element");
        }
        json::Object& obj = node->MutableObject("--set " + path);
        if (dot == std::string::npos) {
            obj[key] = value;
            return;
        }
        node = &obj[key];
        start = dot + 1;
    }
}

}  // namespace lmsim
}  // namespace loramesher
