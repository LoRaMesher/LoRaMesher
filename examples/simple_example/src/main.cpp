/**
 * @file main.cpp
 * @brief Simple example demonstrating LoRaMesher mesh networking
 *
 * This example shows how to set up a LoRa mesh network node that:
 * - Auto-discovers and joins existing networks
 * - Sends periodic "Hello" messages to peers
 * - Displays routing table and network status
 *
 * Prints with Serial.printf, which keeps the C++ stream library out of the
 * firmware image.
 */

#include <Arduino.h>

#include "loramesher.hpp"

using namespace loramesher;

// =============================================================================
// Hardware Pin Configuration
// =============================================================================
// Configure these pins for your board. Common configurations:
//   TTGO T-Beam v1.x:    CS=18, RST=23, IRQ=26, IO1=33  (SX1276)
//   TTGO LoRa32 v1:      CS=18, RST=14, IRQ=26, IO1=33  (SX1278)
//   LILYGO T3 S3 v1.x:   CS=7,  RST=8,  IRQ=9,  IO1=33  (SX1278)
//   Heltec WiFi LoRa:    CS=18, RST=14, IRQ=26, IO1=35  (SX1276)
//   Heltec WiFi LoRa V3: CS=8,  RST=12, IRQ=14, IO1=13  (SX1262)
//     SPI pins: SCK=9, MISO=11, MOSI=10
//     Requires: radioConfig.setTcxoVoltage(1.8F)

#define LORA_CS 18   // SPI Chip Select (NSS)
#define LORA_RST 23  // Radio Reset pin
#define LORA_IRQ 26  // DIO0 - Primary interrupt
#define LORA_IO1 33  // DIO1 - Secondary interrupt

// =============================================================================
// Radio Configuration
// =============================================================================
// Frequency: Use appropriate band for your region (EU868, US915, etc.)
// SF7 + 125kHz: Good balance of range and speed
// Power: Start low (6 dBm) for testing, increase for longer range

#define LORA_RADIO_TYPE RadioType::kSx1276
#define LORA_FREQUENCY 869.900F   // MHz - EU868 band
#define LORA_SPREADING_FACTOR 7U  // SF7-SF12: higher = more range, slower
#define LORA_BANDWITH 125.0       // kHz - 125/250/500
#define LORA_CODING_RATE 7U       // 5-8: higher = more error correction
#define LORA_POWER 6              // dBm - transmit power
#define LORA_SYNC_WORD 20U        // Network identifier (0-255)
#define LORA_CRC true             // Enable CRC checking
#define LORA_PREAMBLE_LENGTH 8U   // Preamble symbols

// The node with this address is the Network Manager; all others only join
#define NODE_MANAGER_ADDRESS 0x3ADF

// =============================================================================
// Task Watchdog (optional)
// =============================================================================
// Build with -DLORAMESHER_EXAMPLE_TASK_WATCHDOG to put the library's tasks
// under the ESP-IDF task watchdog: a library task that stops running its loop
// then restarts the node. The watchdog's timeout belongs to the application.
// The Arduino core starts it with 5 s, which covers the radio settings of
// this example. Slower settings need more, and Start() fails with a message
// that names the value when the timeout is too short.
#if defined(LORAMESHER_EXAMPLE_TASK_WATCHDOG) && defined(ARDUINO_ARCH_ESP32)
#include <esp_idf_version.h>
#include <esp_task_wdt.h>

constexpr uint32_t kTaskWatchdogTimeoutMs = 10000;

/** @brief Gives the task watchdog the timeout this application wants */
void ConfigureTaskWatchdog() {
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
    // Arduino core 3.x. Keep watching the idle task of core 0, as the core
    // does, and restart on a trip
    esp_task_wdt_config_t config = {};
    config.timeout_ms = kTaskWatchdogTimeoutMs;
    config.idle_core_mask = 1U << 0;
    config.trigger_panic = true;
    esp_task_wdt_reconfigure(&config);
#else
    // Arduino core 2.x
    esp_task_wdt_init(kTaskWatchdogTimeoutMs / 1000, true);
#endif
}
#endif

// =============================================================================
// Global Variables
// =============================================================================

std::unique_ptr<LoraMesher> mesher = nullptr;
uint8_t counter_address = 0;  // Cycles through routing table destinations

/// Time between iterations of loop(). A node's TX data slots also carry the
/// messages it forwards for other nodes, so in larger or deeper networks keep
/// this well above the superframe duration.
constexpr uint32_t kLoopIntervalMs = 10000;

// =============================================================================
// Callbacks
// =============================================================================

/**
 * @brief Called when data is received from another node
 *
 * This callback runs in the protocol context. For production code,
 * forward data to a separate task for processing to avoid blocking.
 *
 * @param source Address of the sending node
 * @param data   Received payload bytes
 */
void OnDataReceived(AddressType source, const std::vector<uint8_t>& data) {
    Serial.printf("Received data from: 0x%x (%u bytes)\n", source,
                  static_cast<unsigned>(data.size()));

    for (size_t i = 0; i < data.size(); ++i) {
        Serial.printf("%x ", data[i]);
    }
    Serial.printf("%s\n", data.empty() ? "(no data)" : "");
}

// =============================================================================
// Helper Functions
// =============================================================================

/** @brief Prints all entries in the routing table */
void printRoutingTable() {
    auto routes = mesher->GetRoutingTable();
    Serial.printf("Routing table has %u entries:\n",
                  static_cast<unsigned>(routes.size()));
    for (const auto& route : routes) {
        Serial.printf(
            "  Destination: 0x%x, Next hop: 0x%x, Hops: %u, Valid: %s\n",
            route.destination, route.next_hop, route.hop_count,
            route.is_valid ? "yes" : "no");
    }
}

/** @brief Prints network synchronization status */
void printNetworkStatus() {
    auto status = mesher->GetNetworkStatus();
    Serial.printf("Network status: State=%d, Manager=0x%x, Slot=%u, Nodes=%u\n",
                  static_cast<int>(status.current_state),
                  status.network_manager, status.current_slot,
                  static_cast<unsigned>(status.connected_nodes));

    if (status.is_synchronized) {
        Serial.printf(
            "Node is synchronized, last sync %lu ms ago.\n",
            static_cast<unsigned long>(status.time_since_last_sync_ms));
    } else {
        Serial.printf("Node is not synchronized.\n");
    }
}

/**
 * @brief Sends a test message to the next peer in the routing table
 * @return true if message was sent, false otherwise
 */
bool sendTestMessage() {
    auto routes = mesher->GetRoutingTable();
    if (routes.empty()) {
        return false;
    }

    AddressType dest = routes[counter_address % routes.size()].destination;

    if (dest == mesher->GetNodeAddress()) {
        counter_address++;
        return false;
    }

    Result ready = mesher->IsReadyToSend(dest);
    if (!ready) {
        Serial.printf("Not ready to send to 0x%x: %s\n", dest,
                      ready.GetErrorMessage().c_str());
        return false;
    }

    std::string message = "Hello from node!";
    Result result = mesher->Send(
        dest, std::vector<uint8_t>(message.begin(), message.end()));

    if (result) {
        Serial.printf("Sent message to 0x%x\n", dest);
        counter_address++;
        return true;
    }

    Serial.printf("Failed to send message: %s\n",
                  result.GetErrorMessage().c_str());
    return false;
}

// =============================================================================
// Initialization
// =============================================================================

void ConfigureAndUseLoraMesher() {
    // Step 1: Configure hardware pins
    PinConfig pinConfig(LORA_CS, LORA_RST, LORA_IRQ, LORA_IO1);

    // Step 2: Configure radio parameters
    RadioConfig radioConfig(LORA_RADIO_TYPE, LORA_FREQUENCY,
                            LORA_SPREADING_FACTOR, LORA_BANDWITH,
                            LORA_CODING_RATE, LORA_POWER, LORA_SYNC_WORD,
                            LORA_CRC, LORA_PREAMBLE_LENGTH);

    // --- Heltec WiFi LoRa V3 configuration ---
    // PinConfig pinConfig(8, 12, 14, 13, 9, 11, 10);  // CS, RST, IRQ, IO1, SCK, MISO, MOSI
    // RadioConfig radioConfig(RadioType::kSx1262, 868.0F, 7U, 125.0, 7U, 14, 20U, true, 8U);
    // radioConfig.setTcxoVoltage(1.8F);

    // Step 3: Create protocol configuration: one Network Manager, the other
    // nodes join its network
    LoRaMeshProtocolConfig mesh_config;
    if (LoraMesher::GenerateAddressFromHardware() == NODE_MANAGER_ADDRESS) {
        mesh_config.setNodeRole(NodeRole::NETWORK_MANAGER);
    } else {
        mesh_config.setNodeRole(NodeRole::NODE_ONLY);
    }

#if defined(LORAMESHER_EXAMPLE_TASK_WATCHDOG) && defined(ARDUINO_ARCH_ESP32)
    // Same as Builder::withTaskWatchdog(kTaskWatchdogTimeoutMs)
    ConfigureTaskWatchdog();
    TaskWatchdogConfig task_watchdog;
    task_watchdog.enabled = true;
    task_watchdog.platform_timeout_ms = kTaskWatchdogTimeoutMs;
    mesh_config.setTaskWatchdog(task_watchdog);
#endif

    // Step 4: Build and configure LoraMesher instance
    mesher = LoraMesher::Builder()
                 .withRadioConfig(radioConfig)
                 .withPinConfig(pinConfig)
                 .withLoRaMeshProtocol(mesh_config)
                 // The duty cycle limit is 1 % by default. A network in a
                 // 10 % sub-band sets it with:
                 // .withDutyCycleLimit(0.10f)
                 .Build();
    if (!mesher) {
        // Build() gives no instance when a setting was refused. The log
        // line of the library names the setting.
        Serial.printf("LoraMesher was not built: configuration refused\n");
        return;
    }

    // An invalid configuration gives no instance. Build() wrote the reason
    // to the log.
    if (!mesher) {
        Serial.printf("Invalid LoraMesher configuration\n");
        while (true) {
            delay(1000);
        }
    }

    // Step 5: Register data callback
    mesher->SetDataCallback(OnDataReceived);

    // Step 6: Start the mesh network
    Result init_result = mesher->Start();
    if (!init_result) {
        Serial.printf("Failed to start LoraMesher: %s\n",
                      init_result.GetErrorMessage().c_str());
        return;
    }

    // Step 7: Set up route update notifications (optional)
    auto mesh_protocol = mesher->GetLoRaMeshProtocol();
    if (mesh_protocol) {
        mesh_protocol->SetRouteUpdateCallback(
            [](bool route_updated, AddressType destination,
               AddressType next_hop, uint8_t hop_count) {
                if (route_updated) {
                    Serial.printf(
                        "Route updated - Destination: 0x%x, Next hop: 0x%x, "
                        "Hops: %u\n",
                        destination, next_hop, hop_count);
                } else {
                    Serial.printf("Route removed for destination: 0x%x\n",
                                  destination);
                }
            });
    }
}

// =============================================================================
// Arduino Entry Points
// =============================================================================

#ifdef ARDUINO
void setup() {
    Serial.begin(115200);
    ConfigureAndUseLoraMesher();
}

void loop() {
    printRoutingTable();
    printNetworkStatus();

    // Send only once the previous message, and any messages this node
    // forwards, have left the TX queue; then transmit in the next TX data slot.
    if (mesher->GetTxQueueSize() == 0) {
        delay(mesher->GetTimeUntilNextDataSlot());
        sendTestMessage();
    }

    delay(kLoopIntervalMs);
}
#endif
