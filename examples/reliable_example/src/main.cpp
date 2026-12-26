/**
 * @file main.cpp
 * @brief Reliable (acknowledged) unicast with LoRaMesher
 *
 * This example shows how a node:
 * - Sends acknowledged messages to its peers with SendReliable()
 * - Learns whether each message arrived with SetDeliveryCallback()
 * - Receives messages together with their metadata (hops travelled, sender
 *   sequence number) with SetDataCallbackEx()
 *
 * Flash it on two or more boards. Every node sends a reliable message to the
 * next peer in its routing table, one at a time: the next message goes out
 * only after the previous one has been delivered or has failed.
 */

#include <Arduino.h>

#include <atomic>
#include <string>

#include "loramesher.hpp"

using namespace loramesher;

// =============================================================================
// Hardware Pin Configuration
// =============================================================================
// Configure these pins for your board (see examples/simple_example for more
// boards):
//   TTGO T-Beam v1.x:    CS=18, RST=23, IRQ=26, IO1=33  (SX1276)
//   TTGO LoRa32 v1:      CS=18, RST=14, IRQ=26, IO1=33  (SX1278)

#define LORA_CS 18   // SPI Chip Select (NSS)
#define LORA_RST 23  // Radio Reset pin
#define LORA_IRQ 26  // DIO0 - Primary interrupt
#define LORA_IO1 33  // DIO1 - Secondary interrupt

// =============================================================================
// Radio Configuration
// =============================================================================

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
// Send Pacing
// =============================================================================
// A node's TX data slots (GetDataSlotsPerSuperframe() per superframe) carry
// its own messages, the messages it forwards for other nodes and the ACKs it
// returns. A reliable message over h hops costs about 2h transmissions, more
// with retries. Rather than a fixed delay, the loop sends the next message only
// when the previous one has an outcome and the TX queue is empty, so the rate
// follows the hop count, the network size and the load.

constexpr uint32_t kMinSendIntervalMs = 10000;  // Lower bound between sends
constexpr uint32_t kPollIntervalMs = 1000;      // How often loop() re-checks

// =============================================================================
// Global Variables
// =============================================================================

std::unique_ptr<LoraMesher> mesher = nullptr;
uint8_t peer_index = 0;       // Cycles through routing table destinations
uint32_t message_number = 0;  // Included in the payload text
uint32_t last_send_ms = 0;    // millis() of the last send attempt

/// True from SendReliable() until its outcome arrives (set by the loop,
/// cleared on the protocol task).
std::atomic<bool> awaiting_outcome{false};

// =============================================================================
// Callbacks
// =============================================================================
// Both callbacks run on the protocol task. Keep them short; for heavier work,
// hand the data to your own task (see examples/queued_receive_example).

/**
 * @brief Called with the outcome of every SendReliable()
 *
 * Each outcome ends the send and lets the loop send the next message.
 *
 * @param result Message id, outcome, acknowledging node and round-trip time
 */
void OnDeliveryResult(const LoraMesher::DeliveryResult& result) {
    using protocols::reliability::Outcome;

    switch (result.outcome) {
        case Outcome::Delivered:
            Serial.printf(
                "Message seq=%u to 0x%x delivered (acknowledged by 0x%x, "
                "RTT %lu ms)\n",
                result.id.seq, result.id.dest, result.by,
                static_cast<unsigned long>(result.rtt_ms));
            break;
        case Outcome::Failed:
            Serial.printf(
                "Message seq=%u to 0x%x failed: no acknowledgement after all "
                "retries\n",
                result.id.seq, result.id.dest);
            break;
        case Outcome::GroupWindowClosed:
            // Reported only for group sends.
            return;
    }
    awaiting_outcome = false;
}

/**
 * @brief Called when a message addressed to this node arrives
 *
 * @param message Source, destination, sequence, hops and payload. The payload
 *                is only valid during this call.
 */
void OnDataReceived(const ReceivedData& message) {
    std::string text(message.payload.begin(), message.payload.end());
    Serial.printf("Received from 0x%x (seq=%u, hops=%u): %s\n", message.source,
                  message.seq, message.hops, text.c_str());
}

// =============================================================================
// Helper Functions
// =============================================================================

/**
 * @brief Sends a reliable message to the next peer in the routing table
 * @return true if the message was accepted for sending
 */
bool sendReliableMessage() {
    auto routes = mesher->GetRoutingTable();
    if (routes.empty()) {
        Serial.printf("No peers known yet\n");
        return false;
    }

    AddressType dest = routes[peer_index % routes.size()].destination;
    peer_index++;
    if (dest == mesher->GetNodeAddress()) {
        return false;
    }

    Result ready = mesher->IsReadyToSend(dest);
    if (!ready) {
        Serial.printf("Not ready to send to 0x%x: %s\n", dest,
                      ready.GetErrorMessage().c_str());
        return false;
    }

    std::string text = "Reliable hello #" + std::to_string(++message_number);
    std::vector<uint8_t> payload(text.begin(), text.end());

    ReliableOptions options;
    options.max_retries = 3;  // Retransmissions after the first attempt
    options.timeout_ms = 0;   // 0 = derive from hop count and superframe

    // Set before sending: a send that fails at once reports its outcome
    // before SendReliable() returns.
    awaiting_outcome = true;
    LoraMesher::MessageId id = mesher->SendReliable(dest, payload, options);
    if (id.source == 0) {
        awaiting_outcome = false;
        Serial.printf("SendReliable to 0x%x was rejected\n", dest);
        return false;
    }

    // The outcome arrives later through OnDeliveryResult with this id.
    Serial.printf("Sent \"%s\" to 0x%x (seq=%u)\n", text.c_str(), dest, id.seq);
    return true;
}

// =============================================================================
// Initialization
// =============================================================================

void ConfigureAndUseLoraMesher() {
    PinConfig pinConfig(LORA_CS, LORA_RST, LORA_IRQ, LORA_IO1);

    RadioConfig radioConfig(LORA_RADIO_TYPE, LORA_FREQUENCY,
                            LORA_SPREADING_FACTOR, LORA_BANDWITH,
                            LORA_CODING_RATE, LORA_POWER, LORA_SYNC_WORD,
                            LORA_CRC, LORA_PREAMBLE_LENGTH);

    LoRaMeshProtocolConfig mesh_config;
    if (LoraMesher::GenerateAddressFromHardware() == NODE_MANAGER_ADDRESS) {
        mesh_config.setNodeRole(NodeRole::NETWORK_MANAGER);
    } else {
        mesh_config.setNodeRole(NodeRole::NODE_ONLY);
    }

    mesher = LoraMesher::Builder()
                 .withRadioConfig(radioConfig)
                 .withPinConfig(pinConfig)
                 .withLoRaMeshProtocol(mesh_config)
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

    mesher->SetDataCallbackEx(OnDataReceived);
    mesher->SetDeliveryCallback(OnDeliveryResult);

    Result start_result = mesher->Start();
    if (!start_result) {
        Serial.printf("Failed to start LoraMesher: %s\n",
                      start_result.GetErrorMessage().c_str());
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
    const bool interval_elapsed = millis() - last_send_ms >= kMinSendIntervalMs;
    if (interval_elapsed && !awaiting_outcome &&
        mesher->GetTxQueueSize() == 0) {
        // Transmit in this node's next TX data slot.
        delay(mesher->GetTimeUntilNextDataSlot());
        sendReliableMessage();
        last_send_ms = millis();
    }
    delay(kPollIntervalMs);
}
#endif
