/**
 * @file scenario.hpp
 * @brief lmsim scenario description and its JSON reader
 *
 * A scenario names the nodes and their links, the protocol settings, the
 * application traffic, timed events and the length of the measured window.
 * The file format is documented in tools/lmsim/README.md.
 */
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "json.hpp"
#include "types/configurations/protocol_configuration.hpp"
#include "types/configurations/radio_configuration.hpp"

namespace loramesher {
namespace lmsim {

/**
 * @brief One undirected radio link between two node indices
 */
struct Link {
    int a = 0;
    int b = 0;
    float loss = 0.0f;  ///< Packet loss probability in each direction
};

/**
 * @brief Periodic traffic of one application class
 */
struct TrafficClassSpec {
    bool enabled = false;
    double period_s = 0;  ///< Interval between messages of one source
    double jitter_s = 0;  ///< Uniform jitter added to every interval, +/-
    int size = 20;        ///< Application payload bytes
    bool reliable = false;
    int retries = 3;         ///< Retransmissions of a reliable message
    std::vector<int> nodes;  ///< Sources (uplink) or destinations
                             ///< (downlink); empty means all but sink
};

/**
 * @brief A timed disturbance
 */
struct Event {
    enum class Type { kReset, kLinkDown, kLinkUp };
    Type type = Type::kReset;
    double at_s = 0;    ///< Seconds after the start of the measured window
    int node = -1;      ///< Reset: node index
    double down_s = 0;  ///< Reset: time the node stays powered off
    int a = -1;         ///< Link events: node indices
    int b = -1;
    std::optional<double> until_s;  ///< Link events: revert at this time
};

/**
 * @brief Everything lmsim needs to run one simulation
 */
struct Scenario {
    std::string name = "scenario";
    uint32_t seed = 1;

    // Topology
    int nodes = 0;
    std::string topology = "line";  ///< line, grid, random, links
    int grid_cols = 0;              ///< grid: 0 means a square grid
    bool grid_diagonal = false;     ///< grid: also link diagonal neighbours
    double radius = 0;              ///< random: link range in area units
    double area = 1.0;              ///< random: side of the square
    float link_loss = 0.0f;         ///< Loss on every generated link
    std::vector<Link> links;        ///< Resolved link list
    std::vector<std::pair<double, double>> positions;  ///< random: placement
    bool connected =
        true;  ///< random: whether the generated graph is connected

    int sink = 0;     ///< Destination of uplink traffic
    int manager = 0;  ///< Network manager index, -1 = all AUTO role
    AddressType base_address = 0x1000;

    // Protocol and radio settings, applied to every node
    json::Object protocol;
    json::Object radio;

    // Traffic
    TrafficClassSpec telemetry;  ///< Uplink, every source to the sink
    TrafficClassSpec alarm;      ///< Uplink, every source to the sink
    TrafficClassSpec downlink;   ///< Sink to every destination

    std::vector<Event> events;

    // Timing (seconds of virtual time)
    double duration_s = 600;           ///< Measured window
    double drain_s = 60;               ///< Collection time after the window
    double converge_timeout_s = 1800;  ///< Upper bound on formation
    std::optional<double> measure_start_s;  ///< Fixed start, else convergence
    double poll_ms = 100;      ///< Convergence and recovery polling
    double sample_s = 10;      ///< Queue and frame sampling period
    double boot_spread_s = 0;  ///< Nodes boot uniformly in [0, x]
};

/**
 * @brief Read a scenario from its JSON tree
 *
 * Unknown keys and invalid values are errors, so that a misspelt parameter
 * never silently runs the default.
 *
 * @throws json::Error describing the first problem
 */
Scenario ParseScenario(const json::Value& root);

/**
 * @brief Apply "path.to.key=value" overrides to a scenario tree
 *
 * The value is parsed as JSON; when that fails it is taken as a string.
 */
void ApplyOverride(json::Value& root, const std::string& assignment);

/**
 * @brief Apply the scenario's protocol overrides to one node configuration
 * @throws json::Error on an unknown key or a value out of range
 */
void ApplyProtocolOverrides(const json::Object& overrides,
                            LoRaMeshProtocolConfig& config);

/**
 * @brief Apply the scenario's radio overrides to a radio configuration
 * @throws json::Error on an unknown key or a value out of range
 */
void ApplyRadioOverrides(const json::Object& overrides, RadioConfig& config);

}  // namespace lmsim
}  // namespace loramesher
