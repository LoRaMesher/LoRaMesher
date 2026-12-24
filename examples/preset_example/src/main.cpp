/**
 * @file main.cpp
 * @brief Example that configures a LoRaMesher node from a network preset
 *
 * A preset is chosen by what the network is for. It sets the spreading
 * factor, the bandwidth, the packet size and the superframe layout, so the
 * sketch only gives the pins and the radio of the board. All nodes of a
 * network must use the same preset and the same spreading factor.
 */

#include <iostream>

#include "loramesher.hpp"

using namespace loramesher;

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
    std::cout << "Received " << data.size() << " bytes from 0x" << std::hex
              << source << std::dec << std::endl;
}

/** @brief Prints what the preset gives a network of the given size */
void PrintFigures(const NetworkPresetConfig& config, uint8_t node_count,
                  uint8_t network_depth) {
    const NetworkFigures figures = config.Estimate(node_count, network_depth);
    std::cout << "With " << static_cast<int>(figures.node_count) << " nodes, "
              << static_cast<int>(figures.network_depth)
              << " hops deep: superframe " << figures.superframe_ms / 1000.0F
              << " s (" << figures.superframe_slots << " slots of "
              << figures.slot_duration_ms << " ms), up to "
              << figures.max_delay_per_hop_ms / 1000.0F << " s per hop, "
              << figures.messages_per_hour << " messages of "
              << static_cast<int>(figures.max_payload_bytes)
              << " bytes per node and hour, radio on "
              << figures.radio_on_fraction * 100.0F << " %, manager duty cycle "
              << figures.manager_duty_cycle * 100.0F << " %" << std::endl;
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
        std::cerr << "Preset " << NetworkPresetName(NETWORK_PRESET)
                  << " cannot be used: " << error << std::endl;
        return;
    }
    std::cout << "Preset " << NetworkPresetName(NETWORK_PRESET) << " at SF"
              << static_cast<int>(config.radio.getSpreadingFactor()) << ", "
              << config.radio.getBandwidth() << " kHz, up to "
              << static_cast<int>(config.protocol.getMaxNetworkNodes())
              << " nodes" << std::endl;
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
    mesher->SetDataCallback(OnDataReceived);

    Result start_result = mesher->Start();
    if (!start_result) {
        std::cerr << "Failed to start LoraMesher: "
                  << start_result.GetErrorMessage() << std::endl;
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
        std::cerr << "Not ready to send: " << ready.GetErrorMessage()
                  << std::endl;
        return;
    }
    const std::string reading = "temperature=21.5";
    Result result = mesher->Send(
        manager, std::vector<uint8_t>(reading.begin(), reading.end()));
    if (!result) {
        std::cerr << "Failed to send: " << result.GetErrorMessage()
                  << std::endl;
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
