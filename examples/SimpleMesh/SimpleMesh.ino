/**
 * @file SimpleMesh.ino
 * @brief The smallest LoRaMesher node
 *
 * Every board joins one mesh network, says "Hello" to the others every
 * minute and prints the messages it receives.
 *
 * Requires the ESP32 Arduino core 3.x or newer (C++20). Install the RadioLib
 * dependency from the Library Manager before compiling.
 */

#include "loramesher.hpp"

using namespace loramesher;

// Set to true on ONE board of the network and to false on all the others.
// That board, the network manager, creates the network the others join.
constexpr bool kIsNetworkManager = true;

// Pins of a TTGO T-Beam v1.x: CS, RST, DIO0, DIO1.
// The README has the pins of other boards.
const PinConfig kPins(18, 23, 26, 33);

// Radio chip, and a frequency in MHz that is allowed in your region.
// Every board of the network needs the same frequency.
constexpr RadioType kRadioChip = RadioType::kSx1276;
constexpr float kFrequencyMhz = 869.9F;
constexpr int8_t kPowerDbm = 6;

constexpr uint32_t kSendIntervalMs = 60000;

std::unique_ptr<LoraMesher> mesher;

// Called for every message this board receives. Keep it short: the mesh
// waits until it returns.
void OnDataReceived(AddressType source, const std::vector<uint8_t>& data) {
    std::string text(data.begin(), data.end());
    Serial.printf("Message from 0x%04X: %s\n", source, text.c_str());
}

// Prints the reason and stops here
void StopWithError(const char* reason) {
    while (true) {
        Serial.printf("LoRaMesher did not start: %s\n", reason);
        delay(5000);
    }
}

void setup() {
    Serial.begin(115200);

    RadioConfig radio(kRadioChip, kFrequencyMhz);
    radio.setPower(kPowerDbm);

    LoRaMeshProtocolConfig mesh;
    mesh.setNodeRole(kIsNetworkManager ? NodeRole::NETWORK_MANAGER
                                       : NodeRole::NODE_ONLY);
    // Short messages give each board its turn to send more often.
    // The same value on every board.
    mesh.setMaxPacketSize(32);

    mesher = LoraMesher::Builder()
                 .withPinConfig(kPins)
                 .withRadioConfig(radio)
                 .withLoRaMeshProtocol(mesh)
                 .Build();
    if (!mesher) {
        StopWithError("a setting is not valid");
    }

    mesher->SetDataCallback(OnDataReceived);

    Result started = mesher->Start();
    if (!started) {
        StopWithError(started.GetErrorMessage().c_str());
    }

    Serial.printf("This board is 0x%04X\n", mesher->GetNodeAddress());
}

void loop() {
    delay(kSendIntervalMs);

    // Boards also pass on the messages of others. Let those go first.
    if (mesher->GetTxQueueSize() > 0) {
        return;
    }

    // To every board of the network. Send() sends to one address.
    const std::vector<uint8_t> message = {'H', 'e', 'l', 'l', 'o'};
    Result sent = mesher->SendBroadcast(message);
    if (sent) {
        Serial.printf("Sent Hello\n");
    } else {
        // Normal until the board has joined the network
        Serial.printf("Not sent: %s\n", sent.GetErrorMessage().c_str());
    }
}
