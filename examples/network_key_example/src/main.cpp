/**
 * @file main.cpp
 * @brief A mesh node with a network key (authenticated mode)
 *
 * The node joins or creates a network whose frames carry an authentication
 * tag and are encrypted with a 16-byte network key. It sends a small message
 * to the nodes it knows and prints what it receives.
 *
 * See the README of this example.
 */

#include <Arduino.h>

#include "loramesher.hpp"

using namespace loramesher;

// =============================================================================
// Network Key
// =============================================================================
// PLACEHOLDER, NOT A REAL KEY: the 16 characters "PLACEHOLDER_KEY!".
// Every node of the network needs the same 16 bytes. A real project makes
// its own random key, loads it from its own storage (for example NVS written
// at provisioning) and never commits it to a repository.
const security::Key128 kNetworkKey = {'P', 'L', 'A', 'C', 'E', 'H', 'O', 'L',
                                      'D', 'E', 'R', '_', 'K', 'E', 'Y', '!'};

// =============================================================================
// Hardware and Radio Configuration
// =============================================================================
// Pins of a TTGO T-Beam v1.x. See simple_example for other boards.
#define LORA_CS 18
#define LORA_RST 23
#define LORA_IRQ 26
#define LORA_IO1 33

#define LORA_RADIO_TYPE RadioType::kSx1276
#define LORA_FREQUENCY 869.900F   // MHz - EU868 band
#define LORA_SPREADING_FACTOR 7U  // SF7-SF12: higher = more range, slower
#define LORA_BANDWIDTH 125.0      // kHz
#define LORA_CODING_RATE 7U       // 5-8: higher = more error correction
#define LORA_POWER 6              // dBm - transmit power
#define LORA_SYNC_WORD 20U        // Network identifier (0-255)
#define LORA_CRC true             // Enable CRC checking
#define LORA_PREAMBLE_LENGTH 8U   // Preamble symbols

// Set to true on ONE board of the network, the Network Manager, and to false
// on all the others, which join its network
constexpr bool kIsNetworkManager = true;

std::unique_ptr<LoraMesher> mesher = nullptr;

/// Time between iterations of loop()
constexpr uint32_t kLoopIntervalMs = 10000;

/** @brief Prints a message another node sent. Runs in the protocol task. */
void OnDataReceived(AddressType source, const std::vector<uint8_t>& data) {
    Serial.printf("Received from 0x%x: %.*s\n", source,
                  static_cast<int>(data.size()),
                  reinterpret_cast<const char*>(data.data()));
}

void ConfigureAndStart() {
    PinConfig pin_config(LORA_CS, LORA_RST, LORA_IRQ, LORA_IO1);
    RadioConfig radio_config(LORA_RADIO_TYPE, LORA_FREQUENCY,
                             LORA_SPREADING_FACTOR, LORA_BANDWIDTH,
                             LORA_CODING_RATE, LORA_POWER, LORA_SYNC_WORD,
                             LORA_CRC, LORA_PREAMBLE_LENGTH);

    LoRaMeshProtocolConfig mesh_config;
    if (kIsNetworkManager) {
        mesh_config.setNodeRole(NodeRole::NETWORK_MANAGER);
    } else {
        mesh_config.setNodeRole(NodeRole::NODE_ONLY);
    }

    // withNetworkKey() is the one call that turns the mode on. It must
    // follow withLoRaMeshProtocol(). On ESP32 the library keeps the small
    // record of the mode in NVS by itself.
    mesher = LoraMesher::Builder()
                 .withRadioConfig(radio_config)
                 .withPinConfig(pin_config)
                 .withLoRaMeshProtocol(mesh_config)
                 .withNetworkKey(kNetworkKey)
                 .Build();
    if (!mesher) {
        // Build() gives no instance when a setting was refused, for example
        // a guard time below the 50 ms the mode needs. The log line of the
        // library names the setting.
        Serial.printf("LoraMesher was not built: configuration refused\n");
        return;
    }

    mesher->SetDataCallback(OnDataReceived);

    // A node that was given a key never runs without it: when the mode
    // cannot start, Start() returns the error and the node sends nothing
    Result start_result = mesher->Start();
    if (!start_result) {
        Serial.printf("Failed to start LoraMesher: %s\n",
                      start_result.GetErrorMessage().c_str());
        mesher.reset();
        return;
    }

    Serial.printf("Started with a network key. Node address: 0x%x\n",
                  mesher->GetNodeAddress());
}

/** @brief Sends "Hello" to the first other node of the routing table */
void SendHello() {
    // This node also passes on the messages of others. Let those go first.
    if (mesher->GetTxQueueSize() > 0) {
        return;
    }
    for (const auto& route : mesher->GetRoutingTable()) {
        if (route.destination == mesher->GetNodeAddress() ||
            !mesher->IsReadyToSend(route.destination)) {
            continue;
        }
        const std::string hello = "Hello";
        Result sent =
            mesher->Send(route.destination,
                         std::vector<uint8_t>(hello.begin(), hello.end()));
        Serial.printf("Send to 0x%x: %s\n", route.destination,
                      sent ? "queued" : sent.GetErrorMessage().c_str());
        return;
    }
}

void setup() {
    Serial.begin(115200);
    ConfigureAndStart();
}

void loop() {
    delay(kLoopIntervalMs);
    if (!mesher) {
        return;
    }

    // rx_accepted counts the frames whose tag verified, rx_auth_failed the
    // ones whose tag did not. A node with another key than the network stays
    // unsynchronized, accepts nothing and sees rx_auth_failed grow with
    // every beacon it hears.
    const auto status = mesher->GetNetworkStatus();
    const security::SecurityStats stats = mesher->GetSecurityStats();
    Serial.printf("Synchronized: %s, nodes: %u, accepted: %lu, bad tag: %lu\n",
                  status.is_synchronized ? "yes" : "no",
                  static_cast<unsigned>(status.connected_nodes),
                  static_cast<unsigned long>(stats.rx_accepted),
                  static_cast<unsigned long>(stats.rx_auth_failed));

    SendHello();
}
