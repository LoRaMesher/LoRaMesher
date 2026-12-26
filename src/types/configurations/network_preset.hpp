/**
 * @file network_preset.hpp
 * @brief Ready-made network configurations chosen by what the network is for
 */
#pragma once

#include <cstdint>
#include <string>

#include "types/configurations/protocol_configuration.hpp"
#include "types/configurations/radio_configuration.hpp"
#include "types/configurations/slot_config.hpp"

namespace loramesher {

/**
 * @brief What a network is for
 *
 * A preset sets the spreading factor, the bandwidth (125 kHz), the largest
 * packet and the layout of the superframe. All nodes of a network must use
 * the same preset and the same spreading factor.
 *
 * The slot is as long as the largest packet, so most presets use a small
 * packet: a shorter slot turns listening time into sleep.
 *
 * The figures of each preset are for a network of 10 nodes, 3 hops deep, at
 * the preset's own spreading factor, with coding rate 4/5 and an 8 symbol
 * preamble. They come from the code that sizes the superframe, see
 * NetworkPresetConfig::Estimate(). A message waits for the next data slot of
 * its sender, so each hop towards the Network Manager can cost up to one
 * superframe. "Radio on" is the share of slots in which an idle leaf that
 * hears 2 neighbours is not asleep. The duty cycle is the time on air the
 * Network Manager plans for itself. Every preset plans for a 1 % duty cycle.
 *
 * The values were chosen for a 125 kHz channel centred at 869.9 MHz, in the
 * 869.7 to 870.0 MHz sub-band of the European 863 to 870 MHz band (1 % duty
 * cycle, 14 dBm). This is no statement of legal compliance: the rules of the
 * place of use are the responsibility of the user.
 */
enum class NetworkPreset : uint8_t {
    /**
     * Mains relays with battery leaves: SF7, packets of 85 bytes, 3 data
     * slots per node.
     *
     * Superframe 62.8 s (251 slots of 250 ms), up to 63 s per hop, 172
     * messages of 75 bytes per node and hour, radio on 12.7 %, duty cycle
     * 1.00 %, up to 33 nodes (superframe 62.8 s).
     *
     * For a mixed network whose relays have power. Wrong for relays on small
     * batteries and for payloads above 75 bytes.
     */
    BALANCED,

    /**
     * A few small readings per hour on battery: SF7, packets of 54 bytes,
     * 1 data slot per node, superframe never under 288 slots.
     *
     * Superframe 72.0 s (288 slots of 250 ms), up to 72 s per hop, 50 messages
     * of 44 bytes per node and hour, radio on 9.0 %, duty cycle 0.37 %, up to
     * 50 nodes (superframe 72.0 s).
     *
     * For sensors that report every few minutes or less often. Wrong for
     * commands that must arrive in seconds and for payloads above 44 bytes.
     */
    BATTERY_SENSOR,

    /**
     * Commands and alarms at the default range: SF7, packets of 54 bytes,
     * 1 data slot per node, the shortest superframe the duty cycle allows.
     *
     * Superframe 27.0 s (108 slots of 250 ms), up to 27 s per hop, 133
     * messages of 44 bytes per node and hour, radio on 24.1 %, duty cycle
     * 0.99 %, up to 16 nodes (superframe 27.0 s).
     *
     * For small networks that must react within a minute. Wrong for battery
     * leaves, for payloads above 44 bytes and for anything that needs an
     * answer within seconds: at a 1 % duty cycle the superframe cannot be
     * shorter.
     */
    LOW_LATENCY,

    /**
     * Images and files: SF7, the largest packet (242 bytes), 6 data slots
     * per node.
     *
     * Superframe 253.0 s (506 slots of 500 ms), up to 4.2 min per hop, 85
     * messages of 232 bytes per node and hour (475 kB per day), radio on
     * 7.7 %, duty cycle 1.00 %, up to 12 nodes (superframe 256.0 s). With a
     * network key the frames are longer, the plan keeps a share for renewal
     * answers and the limit is 9 nodes.
     *
     * For camera traps and data loggers. Wrong for commands, for more than
     * 12 nodes and for any other spreading factor: only SF7 keeps the duty
     * cycle with 6 data slots.
     */
    HIGH_THROUGHPUT,

    /**
     * Few nodes far apart: SF12, packets of 30 bytes, 1 data slot per node.
     * At SF11, SF10 and SF9 the packet is 31, 34 and 39 bytes.
     *
     * Superframe 462.0 s (264 slots of 1750 ms), up to 7.7 min per hop, 8
     * messages of 20 bytes per node and hour, radio on 10.6 %, duty cycle
     * 1.00 %, up to 15 nodes (superframe 7.7 min).
     *
     * For sparse networks where range matters more than time. Wrong for
     * payloads above 20 bytes and for anything that must arrive within
     * minutes: joining takes one to two superframes.
     */
    LONG_RANGE,

    /**
     * Up to 50 nodes: SF7, packets of 106 bytes, 3 data slots per node, a
     * data band of up to 255 slots.
     *
     * Superframe 76.8 s (256 slots of 300 ms), up to 77 s per hop, 141
     * messages of 96 bytes per node and hour, radio on 12.5 %, duty cycle
     * 1.00 %, up to 50 nodes (superframe 95.7 s, radio on 26 %).
     *
     * For large networks on mains power or large batteries. Wrong for small
     * batteries (every node listens to the control slot of every other
     * node).
     */
    LARGE_NETWORK,
};

/// Spreading factor argument that keeps the one the preset is designed for
inline constexpr uint8_t kPresetSpreadingFactor = 0;

/**
 * @brief Name of a preset
 *
 * @param preset The preset
 * @return const char* Its name, as written in the enum
 */
const char* NetworkPresetName(NetworkPreset preset);

/// Centre frequency the presets were chosen for (MHz)
inline constexpr float kPresetFrequencyMhz = 869.9F;

/// Bandwidth every preset sets (kHz)
inline constexpr float kPresetBandwidthKhz = 125.0F;

/// Transmit power the presets were chosen for (dBm)
inline constexpr int8_t kPresetPowerDbm = 14;

/**
 * @brief What a configuration gives a network of a given size
 */
struct NetworkFigures {
    /// Nodes of the network, limited to the configured maximum
    uint8_t node_count = 0;
    /// Hops from the Network Manager to the farthest node
    uint8_t network_depth = 0;
    /// Largest packet on air (bytes)
    uint8_t max_packet_size = 0;
    /// Largest payload of one message (bytes)
    uint8_t max_payload_bytes = 0;
    /// Duration of a slot (ms)
    uint32_t slot_duration_ms = 0;
    /// Slots of the superframe the Network Manager announces
    SlotCount superframe_slots = 0;
    /// Duration of the superframe (ms)
    uint32_t superframe_ms = 0;
    /// Longest wait of a message for the next data slot of its sender (ms)
    uint32_t max_delay_per_hop_ms = 0;
    /// Messages a node can send per hour
    float messages_per_hour = 0.0F;
    /// Share of slots in which an idle leaf is not asleep (0.0 to 1.0)
    float radio_on_fraction = 0.0F;
    /// Time on air the Network Manager plans for itself (0.01 = 1 %), the
    /// share of renewal_duty_cycle included
    float manager_duty_cycle = 0.0F;
    /// The part of manager_duty_cycle kept for the answers to members that
    /// renew their timing proof. 0 without a network key.
    float renewal_duty_cycle = 0.0F;
    /// True when the superframe is long enough for the target duty cycle
    bool duty_cycle_target_met = false;
    /// True when the slots of every node fit in the superframe
    bool active_band_fits = false;
};

/**
 * @brief Radio and protocol configuration of a network
 *
 * Create() fills both from a preset. They stay ordinary configurations: set
 * the node role, the address or any other value afterwards, and call
 * Validate() again when a value that shapes the superframe changed.
 */
struct NetworkPresetConfig {
    /// Radio settings, to pass to Builder::withRadioConfig()
    RadioConfig radio;
    /// Protocol settings, to pass to Builder::withLoRaMeshProtocol()
    LoRaMeshProtocolConfig protocol;

    /**
     * @brief Configuration of a preset at the frequency and power it was
     *        chosen for
     *
     * @param preset What the network is for
     * @param spreading_factor Spreading factor (7 to 12), or
     *        kPresetSpreadingFactor for the one the preset is designed for
     * @return NetworkPresetConfig The configuration, with the default radio
     *         type, kPresetFrequencyMhz and kPresetPowerDbm
     */
    static NetworkPresetConfig Create(
        NetworkPreset preset,
        uint8_t spreading_factor = kPresetSpreadingFactor);

    /**
     * @brief Configuration of a preset for the radio of a board
     *
     * @param preset What the network is for
     * @param radio Radio settings of the board: type, frequency, power,
     *        coding rate. The preset replaces its spreading factor and
     *        bandwidth and keeps the rest
     * @param spreading_factor Spreading factor (7 to 12), or
     *        kPresetSpreadingFactor for the one the preset is designed for
     * @return NetworkPresetConfig The configuration. Check it with Validate():
     *         some presets cannot keep their duty cycle at a high spreading
     *         factor, and the frequency and the power of the board must suit
     *         the sub-band
     * @throws std::invalid_argument If RadioConfig rejects the spreading
     *         factor
     */
    static NetworkPresetConfig Create(
        NetworkPreset preset, const RadioConfig& radio,
        uint8_t spreading_factor = kPresetSpreadingFactor);

    /**
     * @brief What this configuration gives a network of a given size
     *
     * Uses the same sizing code as the Network Manager, with the time on
     * air of the LoRa formula. A radio driver that rounds the time on air
     * differently can move the superframe of a live network by one slot.
     *
     * @param node_count Nodes of the network, the manager included
     * @param network_depth Hops from the manager to the farthest node
     * @param heard_neighbours Nodes the leaf of radio_on_fraction hears
     * @return NetworkFigures Superframe, delay, capacity and radio time
     */
    NetworkFigures Estimate(uint8_t node_count, uint8_t network_depth,
                            uint8_t heard_neighbours = 2) const;

    /**
     * @brief Check if the configuration can work
     *
     * @return bool True if Validate() finds no error
     */
    bool IsValid() const { return Validate().empty(); }

    /**
     * @brief Validate the configuration for a network of the maximum size
     *
     * Beyond the checks of RadioConfig and LoRaMeshProtocolConfig: every node
     * owns its data slots, a routing table frame fits in a slot, and the
     * largest superframe keeps the Network Manager within the target duty
     * cycle with the maximum number of nodes. Between 863 and 870 MHz the
     * channel must also lie inside one sub-band, and the configured power
     * and the target duty cycle must not exceed the limits of that sub-band.
     * The power is compared as configured: antenna gain and cable loss are
     * not known here. Other frequencies are not checked.
     *
     * @return std::string Empty string if valid, otherwise what to change
     */
    std::string Validate() const;
};

}  // namespace loramesher
