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
 * A preset sets the spreading factor, the bandwidth, the largest packet and
 * the layout of the superframe. All nodes of a network must use the same
 * preset and the same spreading factor.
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
 * Each preset names the centre frequency in the 863 to 870 MHz band its
 * bandwidth and duty cycle were chosen for. This is no statement of legal
 * compliance: the rules of the place of use, the transmit power included,
 * are the responsibility of the user.
 */
enum class NetworkPreset : uint8_t {
    /**
     * The library defaults: SF7, 125 kHz, 2 data slots per node. Chosen for
     * 869.9 MHz, in the 869.7 to 870.0 MHz sub-band (1 %).
     *
     * Superframe 99.0 s (198 slots of 500 ms), up to 99 s per hop, 72 messages
     * of 232 bytes per node and hour, radio on 13.6 %, duty cycle 1.00 %, up
     * to 50 nodes (superframe 121.5 s).
     *
     * For a mixed network on mains or large batteries. Wrong for a coin
     * cell, for control loops and for spreading factors above 9 (too many
     * nodes for the largest superframe: use LONG_RANGE).
     */
    BALANCED,

    /**
     * A few small readings per hour on battery: SF7, 125 kHz, packets of
     * 100 bytes, 1 data slot per node, superframe never under 300 slots.
     * Chosen for 869.9 MHz, in the 869.7 to 870.0 MHz sub-band (1 %).
     *
     * Superframe 90.0 s (300 slots of 300 ms), up to 90 s per hop, 40 messages
     * of 90 bytes per node and hour, radio on 8.0 %, duty cycle 0.45 %, up to
     * 50 nodes (superframe 90.0 s).
     *
     * For sensors that report every few minutes or less often. Wrong for
     * commands that must arrive in seconds and for payloads above 90 bytes.
     */
    BATTERY_SENSOR,

    /**
     * Commands and alarms in seconds: SF7, 500 kHz, packets of 128 bytes,
     * 1 data slot per node, no sleep floor. Chosen for 868.3 MHz, the only
     * centre at which 500 kHz fits the 868.0 to 868.6 MHz sub-band (1 %). It
     * does not fit at the library default of 869.9 MHz.
     *
     * Superframe 11.2 s (56 slots of 200 ms), up to 11 s per hop, 321 messages
     * of 118 bytes per node and hour, radio on 42.9 %, duty cycle 1.00 %, up
     * to 16 nodes (superframe 13.6 s).
     *
     * For small networks on mains power with short links. Wrong on battery
     * and for long links: 500 kHz loses about 6 dB of link budget.
     */
    LOW_LATENCY,

    /**
     * Images and logs: SF7, 250 kHz, the largest packet, 4 data slots per
     * node. Chosen for 868.3 MHz, in the 868.0 to 868.6 MHz sub-band (1 %).
     * A 250 kHz channel at the library default of 869.9 MHz crosses the band
     * edge at 870.0 MHz.
     *
     * Superframe 91.5 s (305 slots of 300 ms), up to 92 s per hop, 157 messages
     * of 245 bytes per node and hour, radio on 10.8 %, duty cycle 1.00 %, up
     * to 25 nodes (superframe 102.6 s).
     *
     * For camera traps and data loggers. Wrong for long links (250 kHz loses
     * about 3 dB), for more than 25 nodes and for spreading factors above 9.
     */
    HIGH_THROUGHPUT,

    /**
     * Few nodes far apart: SF12, 125 kHz, 1 data slot per node. Chosen for
     * 869.9 MHz, in the 869.7 to 870.0 MHz sub-band (1 %).
     *
     * Superframe 806 s (310 slots of 2600 ms), up to 13.4 min per hop, 4
     * messages of 41 bytes per node and hour, radio on 7.7 %, duty cycle
     * 1.00 %, up to 20 nodes (superframe 18.9 min).
     *
     * For sparse networks where range matters more than time. Wrong for
     * anything that must arrive within minutes: joining takes one to two
     * superframes.
     */
    LONG_RANGE,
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

/**
 * @brief Centre frequency a preset was chosen for
 *
 * @param preset The preset
 * @return float Frequency in MHz, inside the 863 to 870 MHz band
 */
float NetworkPresetFrequencyMhz(NetworkPreset preset);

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
    /// Time on air the Network Manager plans for itself (0.01 = 1 %)
    float manager_duty_cycle = 0.0F;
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
     * @brief Configuration of a preset at the frequency it was chosen for
     *
     * @param preset What the network is for
     * @param spreading_factor Spreading factor (7 to 12), or
     *        kPresetSpreadingFactor for the one the preset is designed for
     * @return NetworkPresetConfig The configuration, with the default radio
     *         type and NetworkPresetFrequencyMhz() as frequency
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
     *        bandwidth and keeps the frequency
     * @param spreading_factor Spreading factor (7 to 12), or
     *        kPresetSpreadingFactor for the one the preset is designed for
     * @return NetworkPresetConfig The configuration. Check it with Validate():
     *         some presets cannot keep their duty cycle at a high spreading
     *         factor, and a wide channel does not fit every frequency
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
     * channel must also lie inside one sub-band whose duty cycle limit is not
     * under the target. Other frequencies and the transmit power are not
     * checked.
     *
     * @return std::string Empty string if valid, otherwise what to change
     */
    std::string Validate() const;
};

}  // namespace loramesher
