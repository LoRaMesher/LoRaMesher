/**
 * @file main.cpp
 * @brief Example that configures a LoRaMesher node from a network preset
 *
 * A preset is chosen by what the network is for. It sets the spreading
 * factor, the bandwidth, the packet size and the superframe layout, so the
 * sketch only gives the pins and the radio of the board. All nodes of a
 * network must use the same preset and the same spreading factor.
 */

#include <cstdio>

#include "loramesher.hpp"

using namespace loramesher;

// The example also runs on a desktop, where it prints to the standard output
#ifdef ARDUINO
#define PRINTF(...) Serial.printf(__VA_ARGS__)
#else
#define PRINTF(...) std::printf(__VA_ARGS__)
#endif

// =============================================================================
// What the network is for
// =============================================================================
//   BALANCED         mains relays with battery leaves, up to 75 bytes
//   BATTERY_SENSOR   a few small readings per hour on battery, up to 44 bytes
//   LOW_LATENCY      commands and alarms in a small network
//   HIGH_THROUGHPUT  images and files (camera traps, data loggers)
//   LONG_RANGE       few nodes far apart, SF12, up to 20 bytes
//   LARGE_NETWORK    up to 50 nodes on mains or large batteries

#define NETWORK_PRESET NetworkPreset::BATTERY_SENSOR

// Spreading factor (7 to 12), or kPresetSpreadingFactor for the one the
// preset is designed for
#define NETWORK_SPREADING_FACTOR kPresetSpreadingFactor

// =============================================================================
// Board
// =============================================================================
// TTGO T-Beam v1.x. See the simple example for other boards.

#define LORA_CS 18
#define LORA_RST 23
#define LORA_IRQ 26
#define LORA_IO1 33

#define LORA_RADIO_TYPE RadioType::kSx1276
#define LORA_POWER 6  // dBm

// Centre frequency in MHz. kPresetFrequencyMhz (869.9) is the frequency in
// the European 863 to 870 MHz band the presets were chosen for. Use the
// frequency and the power your region allows: between 863 and 870 MHz
// Validate() refuses a channel that leaves its sub-band and a power above
// that of the sub-band, other frequencies are not checked. The rules that
// apply where the network runs are your responsibility.
#define LORA_FREQUENCY kPresetFrequencyMhz

// The node with this address is the Network Manager; all others only join
#define NODE_MANAGER_ADDRESS 0x3ADF

std::unique_ptr<LoraMesher> mesher = nullptr;

/// Time between two readings (ms)
constexpr uint32_t kReportIntervalMs = 15UL * 60UL * 1000UL;

void OnDataReceived(AddressType source, const std::vector<uint8_t>& data) {
    PRINTF("Received %u bytes from 0x%x\n", static_cast<unsigned>(data.size()),
           source);
}

/** @brief Prints what the preset gives a network of the given size */
void PrintFigures(const NetworkPresetConfig& config, uint8_t node_count,
                  uint8_t network_depth) {
    const NetworkFigures figures = config.Estimate(node_count, network_depth);
    PRINTF(
        "With %u nodes, %u hops deep: superframe %.1f s (%u slots of %u ms), "
        "up to %.1f s per hop, %.0f messages of %u bytes per node and hour, "
        "radio on %.1f %%, manager duty cycle %.2f %%\n",
        figures.node_count, figures.network_depth,
        figures.superframe_ms / 1000.0F,
        static_cast<unsigned>(figures.superframe_slots),
        static_cast<unsigned>(figures.slot_duration_ms),
        figures.max_delay_per_hop_ms / 1000.0F, figures.messages_per_hour,
        figures.max_payload_bytes, figures.radio_on_fraction * 100.0F,
        figures.manager_duty_cycle * 100.0F);
}

void ConfigureAndUseLoraMesher() {
    // Step 1: Pins and radio of the board. The preset replaces the
    // spreading factor and the bandwidth.
    PinConfig pin_config(LORA_CS, LORA_RST, LORA_IRQ, LORA_IO1);
    RadioConfig board_radio(LORA_RADIO_TYPE, LORA_FREQUENCY);
    board_radio.setPower(LORA_POWER);

    // Step 2: Take the configuration of the preset and check it
    NetworkPresetConfig config = NetworkPresetConfig::Create(
        NETWORK_PRESET, board_radio, NETWORK_SPREADING_FACTOR);
    const std::string error = config.Validate();
    if (!error.empty()) {
        PRINTF("Preset %s cannot be used: %s\n",
               NetworkPresetName(NETWORK_PRESET), error.c_str());
        return;
    }
    PRINTF("Preset %s at SF%u, %.0f kHz, up to %u nodes\n",
           NetworkPresetName(NETWORK_PRESET), config.radio.getSpreadingFactor(),
           config.radio.getBandwidth(), config.protocol.getMaxNetworkNodes());
    PrintFigures(config, 10, 3);

    // Step 3: What belongs to this node: its role
    if (LoraMesher::GenerateAddressFromHardware() == NODE_MANAGER_ADDRESS) {
        config.protocol.setNodeRole(NodeRole::NETWORK_MANAGER);
    } else {
        config.protocol.setNodeRole(NodeRole::NODE_ONLY);
    }

    // Step 4: Build and start
    mesher = LoraMesher::Builder()
                 .withRadioConfig(config.radio)
                 .withPinConfig(pin_config)
                 .withLoRaMeshProtocol(config.protocol)
                 .Build();
    if (!mesher) {
        // Build() gives no instance when a setting was refused. The log
        // line of the library names the setting.
        PRINTF("LoraMesher was not built: configuration refused\n");
        return;
    }
    mesher->SetDataCallback(OnDataReceived);

    Result start_result = mesher->Start();
    if (!start_result) {
        PRINTF("Failed to start LoraMesher: %s\n",
               start_result.GetErrorMessage().c_str());
    }
}

/** @brief Sends one reading to the Network Manager */
void SendReading() {
    const AddressType manager = mesher->GetNetworkStatus().network_manager;
    if (manager == 0 || manager == mesher->GetNodeAddress()) {
        return;
    }
    Result ready = mesher->IsReadyToSend(manager);
    if (!ready) {
        PRINTF("Not ready to send: %s\n", ready.GetErrorMessage().c_str());
        return;
    }
    const std::string reading = "temperature=21.5";
    Result result = mesher->Send(
        manager, std::vector<uint8_t>(reading.begin(), reading.end()));
    if (!result) {
        PRINTF("Failed to send: %s\n", result.GetErrorMessage().c_str());
    }
}

#ifdef ARDUINO
void setup() {
    Serial.begin(115200);
    ConfigureAndUseLoraMesher();
}

void loop() {
    if (mesher) {
        SendReading();
    }
    delay(kReportIntervalMs);
}
#endif

#ifndef ARDUINO
int main() {
    ConfigureAndUseLoraMesher();
    return 0;
}
#endif
