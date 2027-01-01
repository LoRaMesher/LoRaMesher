/**
 * @file main.cpp
 * @warning As said by XPowerLib: ⚠️ Please do not run the example without knowing the external load voltage of the PMU,
 * it may burn your external load, please check the voltage setting before running the example,
 * if there is any loss,please bear it by yourself ⚠️
 * 
 * @brief Battery-optimized LoRaMesher example for TTGO T-Beam
 *
 * Demonstrates LoRa mesh networking with power management:
 * - Automatic PMU detection (AXP192/AXP2101)
 * - Sleep/wake callbacks for power optimization
 * - Periodic message sending with routing table display, paced by millis()
 *   because delay() stands still while the MCU light-sleeps
 * - Warm restart: the mesh state is kept in flash across restarts (send 'r'
 *   on the serial port to restart the node as an OTA update would)
 * - Optional deep sleep (ENABLE_DEEP_SLEEP): members deep-sleep through long
 *   SLEEP runs and resume their place in the mesh when they wake
 */

#include <Arduino.h>

#include "initDevices.h"
#include "loramesher.hpp"

using namespace loramesher;

// ============================================================================
// Configuration
// ============================================================================

// Radio hardware pins (active - not commented out)
#define LORA_CS 18
#define LORA_RST 23
#define LORA_IRQ 26
#define LORA_IO1 33

// Radio parameters
#define LORA_RADIO_TYPE RadioType::kSx1276
#define LORA_FREQUENCY 869.900F
#define LORA_SPREADING_FACTOR 7U
#define LORA_BANDWITH 125.0
#define LORA_CODING_RATE 7U
#define LORA_POWER 6
#define LORA_SYNC_WORD 20U
#define LORA_CRC true
#define LORA_PREAMBLE_LENGTH 8U

// Set to true on ONE board of the network, the Network Manager, and to false
// on all the others, which join its network
constexpr bool kIsNetworkManager = true;

// Members deep-sleep through SLEEP runs of 30 s or more (low duty cycles)
#ifndef ENABLE_DEEP_SLEEP
#define ENABLE_DEEP_SLEEP 0
#endif

// ============================================================================
// Global State
// ============================================================================

std::unique_ptr<LoraMesher> mesher = nullptr;
uint8_t message_counter = 0;
/// Retry interval while the node waits to become ready to send (ms)
constexpr uint32_t kNotReadyRetryMs = 500;
/// Interval between two messages, per known route (ms)
constexpr uint32_t kSendIntervalPerRouteMs = 10000;
/// Longest single delay() of the loop (ms)
constexpr uint32_t kWaitStepMs = 100;
/// millis() at which the loop sends its next message
uint32_t next_send_ms = 0;

// ============================================================================
// Power Management Callbacks
// ============================================================================

using namespace loramesher::power;

SleepResult OnSleep(const SleepContext& ctx) {
    if (!InitDevices::prepareSleep(ctx.sleep_duration_ms)) {
        Serial.println("Error: Failed to prepare sleep");
        return power::SleepResult{false};  // veto: peripheral state unknown
    }
    // After returning true, the protocol puts the radio and MCU to sleep
    // until shortly before the next active slot. A light sleep ends with
    // OnWakeUp; a deep sleep ends with a reboot, where setup() powers the
    // peripherals again.
    if (ctx.requested_state == PowerState::DEEP_SLEEP) {
        Serial.flush();
    }
    return power::SleepResult{true};
}

void OnWakeUp(PowerState previous_state) {
    InitDevices::wakeUp();
}

// ============================================================================
// Data Callback
// ============================================================================

void OnDataReceived(AddressType source, const std::vector<uint8_t>& data) {
    // The nodes of this example send text, so the payload prints as text
    Serial.printf("Received from 0x%x (%u bytes): %.*s\n", source,
                  static_cast<unsigned>(data.size()),
                  static_cast<int>(data.size()),
                  reinterpret_cast<const char*>(data.data()));
}

// ============================================================================
// Helper Functions
// ============================================================================

/**
 * @brief Restart the node without losing its place in the mesh
 *
 * Call this right before any planned reset (e.g. after an OTA image has been
 * written). For deep sleep, use an RtcStateStore and esp_deep_sleep_start().
 */
void restartPreservingMeshState() {
    Result result = mesher->SaveState();
    if (!result) {
        Serial.printf("Mesh state not saved: %s\n",
                      result.GetErrorMessage().c_str());
    }
    esp_restart();
}

void printRoutingTable() {
    auto routes = mesher->GetRoutingTable();
    Serial.printf("Routes: %u\n", static_cast<unsigned>(routes.size()));
    for (const auto& route : routes) {
        Serial.printf("  0x%x via 0x%x (%u hops)\n", route.destination,
                      route.next_hop, route.hop_count);
    }
}

void printNetworkStatus() {
    auto status = mesher->GetNetworkStatus();
    Serial.printf("Network: nodes=%u, manager=0x%x, sync=%s\n",
                  static_cast<unsigned>(status.connected_nodes),
                  status.network_manager,
                  status.is_synchronized ? "yes" : "no");
}

/**
 * @brief Send one message to the next known node, if the node is ready
 *
 * @return true if the node is not ready yet for a reason that clears within
 *         a superframe (joining, or waiting for the beacon after a deep-sleep
 *         resume), so the caller should try again soon
 */
bool sendTestMessage() {
    auto routes = mesher->GetRoutingTable();
    if (routes.empty()) {
        return false;
    }

    AddressType dest = routes[message_counter % routes.size()].destination;
    if (dest == mesher->GetNodeAddress()) {
        message_counter++;
        return false;
    }

    Result ready = mesher->IsReadyToSend(dest);
    if (!ready) {
        Serial.printf("Not ready to send to 0x%x: %s\n", dest,
                      ready.GetErrorMessage().c_str());
        return ready.getErrorCode() == LoraMesherErrorCode::kInvalidState;
    }

    std::string msg = "Hello from node!";
    Result result =
        mesher->Send(dest, std::vector<uint8_t>(msg.begin(), msg.end()));

    if (result) {
        Serial.printf("Sent to 0x%x\n", dest);
        message_counter++;
    } else {
        Serial.printf("Send failed: %s\n", result.GetErrorMessage().c_str());
    }
    return false;
}

// ============================================================================
// LoraMesher Setup
// ============================================================================

void configureLoraMesher() {
    // 1. Hardware pin configuration
    PinConfig pin_config(LORA_CS, LORA_RST, LORA_IRQ, LORA_IO1);

    // 2. Radio configuration
    RadioConfig radio_config(LORA_RADIO_TYPE, LORA_FREQUENCY,
                             LORA_SPREADING_FACTOR, LORA_BANDWITH,
                             LORA_CODING_RATE, LORA_POWER, LORA_SYNC_WORD,
                             LORA_CRC, LORA_PREAMBLE_LENGTH);

    // 3. Mesh protocol configuration
    LoRaMeshProtocolConfig mesh_config(0, 60000, 180000, 10);

    if (kIsNetworkManager) {
        mesh_config.setNodeRole(NodeRole::NETWORK_MANAGER);
    } else {
        mesh_config.setNodeRole(NodeRole::NODE_ONLY);
    }

    // 4. Build LoraMesher with power callbacks and a state store that keeps
    //    the mesh state across restarts
    LoraMesher::Builder builder;
    builder.withRadioConfig(radio_config)
        .withPinConfig(pin_config)
        .withLoRaMeshProtocol(mesh_config)
        .withPrepareSleepCallback(OnSleep)
        .withWakeUpCallback(OnWakeUp);
    if (ENABLE_DEEP_SLEEP && !kIsNetworkManager) {
        // RTC memory survives deep sleep and takes a save before every sleep
        builder.withStateStore(std::make_shared<storage::RtcStateStore>())
            .withDeepSleep();
    } else {
        // Flash survives OTA updates and power loss
        builder.withStateStore(std::make_shared<storage::NvsStateStore>());
    }
    mesher = builder.Build();
    if (!mesher) {
        // Build() gives no instance when a setting was refused. The log
        // line of the library names the setting.
        Serial.printf("LoraMesher was not built: configuration refused\n");
        return;
    }

    // 5. Set data callback
    mesher->SetDataCallback(OnDataReceived);

    // 6. Start the mesh
    Result result = mesher->Start();
    if (!result) {
        Serial.printf("Failed to start: %s\n",
                      result.GetErrorMessage().c_str());
        return;
    }

    // 7. Set up route update callback
    auto protocol = mesher->GetLoRaMeshProtocol();
    if (protocol) {
        protocol->SetRouteUpdateCallback([](bool updated, AddressType dest,
                                            AddressType next_hop,
                                            uint8_t hops) {
            if (updated) {
                Serial.printf("Route: 0x%x via 0x%x (%u hops)\n", dest,
                              next_hop, hops);
            }
        });
    }
}

// ============================================================================
// Arduino Entry Points
// ============================================================================

void setup() {
    Serial.begin(115200);
    esp_log_level_set("*", ESP_LOG_INFO);
    // An idle CPU at 80 MHz draws about a third less than at 240 MHz
    setCpuFrequencyMhz(80);

    InitDevices::init();
    configureLoraMesher();
}

void loop() {
    if (Serial.available() > 0 && Serial.read() == 'r') {
        restartPreservingMeshState();
    }

    // The FreeRTOS tick count stands still while the MCU light-sleeps, so a
    // single delay(60000) would last a minute of awake time. millis() keeps
    // counting through the sleep: the send time is a millis() deadline, and
    // the loop waits for it in short delay() steps.
    if (static_cast<int32_t>(millis() - next_send_ms) < 0) {
        delay(kWaitStepMs);
        return;
    }

    // This node also passes on the messages of others. Let those go first.
    if (mesher->GetTxQueueSize() > 0) {
        delay(kWaitStepMs);
        return;
    }

    // A deep-sleeping member is awake for a few seconds per superframe: it
    // sends once per wake, as soon as the beacon confirms its schedule
    if (sendTestMessage()) {
        next_send_ms = millis() + kNotReadyRetryMs;
        return;
    }
    printRoutingTable();
    printNetworkStatus();

    const size_t routes = mesher->GetRoutingTable().size();
    next_send_ms = millis() + kSendIntervalPerRouteMs * (routes ? routes : 1);
}
