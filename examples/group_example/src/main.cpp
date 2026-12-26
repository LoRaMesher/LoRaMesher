/**
 * @file main.cpp
 * @brief Group (multicast) messaging with LoRaMesher
 *
 * This example shows how a node:
 * - Joins a group with JoinGroup()
 * - Sends one message to every member with SendGroup(), asking the members to
 *   acknowledge it
 * - Follows the acknowledgements with SetDeliveryCallback()
 * - Tells group messages from unicast messages in SetDataCallbackEx()
 *
 * Flash it on two or more boards. Every node joins kGroup and sends group
 * messages one at a time: the next one goes out only after the previous
 * acknowledgement window has closed. The other members receive and
 * acknowledge each message.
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
// Group Configuration
// =============================================================================
// Group addresses range from kGroupAddressMin (0x8000) to kGroupAddressMax
// (0xFFFE). A node can belong to up to 8 groups. Sending to a group does not
// require being a member of it.

constexpr AddressType kGroup = 0x8001;

// =============================================================================
// Send Pacing
// =============================================================================
// A node's TX data slots (GetDataSlotsPerSuperframe() per superframe) carry
// its own messages, the messages it forwards for other nodes and the ACKs it
// returns. A group message is flooded, so it costs about one transmission per
// node, plus one ACK per member travelling back over its hop distance. Rather
// than a fixed delay, the loop sends the next message only when the previous
// acknowledgement window has closed and the TX queue is empty, so the rate
// follows the network size, the topology and the load.

constexpr uint32_t kMinSendIntervalMs = 20000;  // Lower bound between sends
constexpr uint32_t kPollIntervalMs = 1000;      // How often loop() re-checks

// =============================================================================
// Global Variables
// =============================================================================

std::unique_ptr<LoraMesher> mesher = nullptr;
uint32_t message_number = 0;  // Included in the payload text
uint32_t last_send_ms = 0;    // millis() of the last send attempt

/// True from SendGroup() until its acknowledgement window closes (set by the
/// loop, cleared on the protocol task).
std::atomic<bool> awaiting_window{false};

// =============================================================================
// Callbacks
// =============================================================================
// Both callbacks run on the protocol task. Keep them short; for heavier work,
// hand the data to your own task (see examples/queued_receive_example).

/**
 * @brief Called with the progress of every acknowledged SendGroup()
 *
 * A group send reports Delivered once per member that acknowledges, then
 * GroupWindowClosed when its acknowledgement window ends. GroupWindowClosed and
 * Failed end the send and let the loop send the next message.
 *
 * @param result Message id, outcome, acknowledging member and member count
 */
void OnDeliveryResult(const LoraMesher::DeliveryResult& result) {
    using protocols::reliability::Outcome;

    switch (result.outcome) {
        case Outcome::Delivered:
            Serial.printf(
                "Group 0x%x seq=%u: member 0x%x acknowledged (RTT %lu ms)\n",
                result.id.dest, result.id.seq, result.by,
                static_cast<unsigned long>(result.rtt_ms));
            return;
        case Outcome::GroupWindowClosed:
            Serial.printf("Group 0x%x seq=%u: %u member(s) acknowledged\n",
                          result.id.dest, result.id.seq, result.ack_count);
            break;
        case Outcome::Failed:
            Serial.printf("Group 0x%x seq=%u: send failed\n", result.id.dest,
                          result.id.seq);
            break;
    }
    awaiting_window = false;
}

/**
 * @brief Called when a message for this node or one of its groups arrives
 *
 * @param message Source, destination, sequence, hops and payload. The payload
 *                is only valid during this call.
 */
void OnDataReceived(const ReceivedData& message) {
    std::string text(message.payload.begin(), message.payload.end());

    if (IsGroupAddress(message.dest)) {
        Serial.printf("Group 0x%x message from 0x%x (hops=%u): %s\n",
                      message.dest, message.source, message.hops, text.c_str());
    } else {
        Serial.printf("Unicast message from 0x%x: %s\n", message.source,
                      text.c_str());
    }
}

// =============================================================================
// Helper Functions
// =============================================================================

/**
 * @brief Sends an acknowledged message to every member of kGroup
 * @return true if the message was accepted for sending
 */
bool sendGroupMessage() {
    std::string text = "Group hello #" + std::to_string(++message_number);
    std::vector<uint8_t> payload(text.begin(), text.end());

    GroupSendOptions options;
    options.request_acks = true;  // Members acknowledge; see OnDeliveryResult
    options.max_retries = 1;      // Re-floods inside the window
    // options.window_ms is left at 0: the acknowledgement window is derived
    // from the network depth and the superframe duration.

    // Set before sending: a send that fails at once reports its outcome
    // before SendGroup() returns.
    awaiting_window = true;
    LoraMesher::MessageId id = mesher->SendGroup(kGroup, payload, options);
    if (id.source == 0) {
        awaiting_window = false;
        // Rejected, e.g. the node has not joined a network yet.
        Serial.printf("Group send not accepted yet\n");
        return false;
    }

    Serial.printf("Sent \"%s\" to group 0x%x (seq=%u)\n", text.c_str(), kGroup,
                  id.seq);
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
        return;
    }

    // Membership is kept across network re-joins.
    Result join_result = mesher->JoinGroup(kGroup);
    if (!join_result) {
        Serial.printf("Failed to join group: %s\n",
                      join_result.GetErrorMessage().c_str());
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
    if (interval_elapsed && !awaiting_window && mesher->GetTxQueueSize() == 0) {
        // Transmit in this node's next TX data slot.
        delay(mesher->GetTimeUntilNextDataSlot());
        sendGroupMessage();
        last_send_ms = millis();
    }
    delay(kPollIntervalMs);
}
#endif
