/**
 * @file main.cpp
 * @brief A small complete application: sensors that report to one board
 *
 * Every sensor board sends its temperature and battery to the network
 * manager every 5 minutes. The manager prints a table with the last reading
 * of each board.
 *
 * Ordinary readings are sent without acknowledgement: when one is lost, the
 * next one replaces it. Only an alarm asks for an acknowledgement. The README
 * explains why, and how often a network can send.
 */

#include <Arduino.h>

#include <map>
#include <mutex>

#include "loramesher.hpp"

using namespace loramesher;

// Set to true on ONE board, the one that collects the readings, and to
// false on all the others
constexpr bool kIsNetworkManager = true;

// Board and radio. The README of simple_example has the values of other
// boards. The frequency must be allowed in your region.
const PinConfig kPins(18, 23, 26, 33);  // TTGO T-Beam v1.x
constexpr RadioType kRadioChip = RadioType::kSx1276;
constexpr float kFrequencyMhz = 869.9F;
constexpr int8_t kPowerDbm = 6;

// See "How often can I send?" in the README before you lower this
constexpr uint32_t kReadingIntervalMs = 5 * 60 * 1000;
constexpr uint32_t kRetryIntervalMs = 5000;
constexpr uint32_t kTableIntervalMs = 60 * 1000;

// A reading at or above this is an alarm, in tenths of a degree Celsius
constexpr int16_t kAlarmTenths = 290;

struct Reading {
    int16_t temperature_tenths;  // 215 is 21.5 degrees Celsius
    uint16_t battery_mv;
};

struct NodeInfo {
    Reading reading;
    uint8_t hops;
    uint32_t received_ms;
};

std::unique_ptr<LoraMesher> mesher;

// Last reading of each board. The library writes it from its own task and
// loop() reads it, so both take the mutex.
std::map<AddressType, NodeInfo> nodes;
std::mutex nodes_mutex;

bool alarm_active = false;

// -----------------------------------------------------------------------------
// The sensor and its message
// -----------------------------------------------------------------------------

// Invented values. Read your sensor here.
Reading ReadSensor() {
    Reading reading;
    reading.temperature_tenths = static_cast<int16_t>(random(200, 300));
    reading.battery_mv = static_cast<uint16_t>(random(3600, 4200));
    return reading;
}

// A reading travels as 4 bytes, low byte first. Text would take more.
std::vector<uint8_t> Encode(const Reading& reading) {
    const auto temperature = static_cast<uint16_t>(reading.temperature_tenths);
    return {static_cast<uint8_t>(temperature & 0xFF),
            static_cast<uint8_t>(temperature >> 8),
            static_cast<uint8_t>(reading.battery_mv & 0xFF),
            static_cast<uint8_t>(reading.battery_mv >> 8)};
}

bool Decode(std::span<const uint8_t> data, Reading& reading) {
    if (data.size() != 4) {
        return false;
    }
    reading.temperature_tenths = static_cast<int16_t>(data[0] | data[1] << 8);
    reading.battery_mv = static_cast<uint16_t>(data[2] | data[3] << 8);
    return true;
}

// -----------------------------------------------------------------------------
// Called by the library. Keep them short: the mesh waits until they return.
// -----------------------------------------------------------------------------

void OnDataReceived(const ReceivedData& message) {
    Reading reading;
    if (!Decode(message.payload, reading)) {
        return;
    }
    std::lock_guard<std::mutex> lock(nodes_mutex);
    nodes[message.source] = {reading, message.hops, millis()};
}

void OnDelivery(const LoraMesher::DeliveryResult& result) {
    using protocols::reliability::Outcome;
    const bool delivered = result.outcome == Outcome::Delivered;
    Serial.printf("Alarm %s\n", delivered ? "delivered" : "NOT delivered");
}

// -----------------------------------------------------------------------------
// What each kind of board does
// -----------------------------------------------------------------------------

void PrintTable() {
    std::lock_guard<std::mutex> lock(nodes_mutex);
    Serial.printf("%u boards have reported\n",
                  static_cast<unsigned>(nodes.size()));
    for (const auto& [address, node] : nodes) {
        Serial.printf(
            "  0x%04X  %.1f C  %u mV  %u hops  %lu s ago\n", address,
            node.reading.temperature_tenths / 10.0F, node.reading.battery_mv,
            node.hops,
            static_cast<unsigned long>((millis() - node.received_ms) / 1000));
    }
}

// Returns the time to wait before the next call
uint32_t SendReading() {
    const AddressType manager = mesher->GetNetworkStatus().network_manager;
    Result ready = mesher->IsReadyToSend(manager);
    if (!ready) {
        Serial.printf("Waiting for the network: %s\n",
                      ready.GetErrorMessage().c_str());
        return kRetryIntervalMs;
    }
    // This board also passes on the messages of others. Let those go first.
    if (mesher->GetTxQueueSize() > 0) {
        return kRetryIntervalMs;
    }

    const Reading reading = ReadSensor();
    const bool is_hot = reading.temperature_tenths >= kAlarmTenths;
    const bool is_new_alarm = is_hot && !alarm_active;

    bool sent;
    if (is_new_alarm) {
        // The library repeats it until the manager acknowledges it, up to 3
        // times. OnDelivery() tells how it ended.
        sent = mesher->SendReliable(manager, Encode(reading), {}).source != 0;
    } else {
        sent = static_cast<bool>(mesher->Send(manager, Encode(reading)));
    }
    if (!sent) {
        Serial.printf("Not sent, trying again\n");
        return kRetryIntervalMs;
    }

    alarm_active = is_hot;
    Serial.printf("Sent %s%.1f C\n", is_new_alarm ? "ALARM " : "",
                  reading.temperature_tenths / 10.0F);
    return kReadingIntervalMs;
}

// -----------------------------------------------------------------------------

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

    mesher->SetDataCallbackEx(OnDataReceived);
    mesher->SetDeliveryCallback(OnDelivery);

    Result started = mesher->Start();
    if (!started) {
        StopWithError(started.GetErrorMessage().c_str());
    }
    Serial.printf("This board is 0x%04X\n", mesher->GetNodeAddress());
}

void loop() {
    if (kIsNetworkManager) {
        PrintTable();
        delay(kTableIntervalMs);
    } else {
        delay(SendReading());
    }
}
