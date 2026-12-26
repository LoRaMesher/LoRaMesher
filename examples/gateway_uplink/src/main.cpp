/**
 * @file main.cpp
 * @brief Gateway that forwards mesh data to a second link in silent windows
 *
 * One node is the gateway (and the Network Manager). It announces the
 * GATEWAY capability, keeps what it receives from the mesh in a fixed queue
 * and forwards it to a second link while the mesh schedule leaves the node
 * silent: LoraMesher::GetNextSilentWindow() tells when that is.
 *
 * Every other node sends a small reading to the closest gateway.
 *
 * The second link is a stub (uplink_link.hpp) that prints the frames, so
 * the example needs no hardware beyond the LoRa boards.
 */

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

#include "loramesher.hpp"
#include "uplink_link.hpp"

using namespace loramesher;

// =============================================================================
// Hardware Pin Configuration
// =============================================================================
// Configure these pins for your board. Common configurations:
//   TTGO T-Beam v1.x:    CS=18, RST=23, IRQ=26, IO1=33  (SX1276)
//   TTGO LoRa32 v1:      CS=18, RST=14, IRQ=26, IO1=33  (SX1278)
//   Heltec WiFi LoRa:    CS=18, RST=14, IRQ=26, IO1=35  (SX1276)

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

// The node with this address is the gateway and the Network Manager; all
// other nodes join its network and send their readings to it
#define GATEWAY_ADDRESS 0x3ADF

// =============================================================================
// Uplink settings
// =============================================================================

/// Margin kept clear between the node's mesh slots and the uplink (ms)
constexpr uint32_t kUplinkGuardMs = 100;

/// false: use any window in which this node is silent on the mesh.
/// true: only the sleep band, in which no node of the network transmits.
/// Choose true when the second link shares the band of the mesh.
constexpr bool kOnlyNetworkWideWindows = false;

/// Longest wait in one pass of loop() before the window is asked for again
constexpr uint32_t kMaxWaitMs = 500;

/// Wait after a window or a frame was refused (ms)
constexpr uint32_t kRetryMs = 20;

/// Time between two readings of a sensor node
constexpr uint32_t kReadingIntervalMs = 30000;

// =============================================================================
// Fixed queue between the mesh and the uplink
// =============================================================================

/// Largest mesh payload the gateway keeps
constexpr size_t kMaxRecordBytes = 64;
/// Number of records the gateway holds while it waits for a window
constexpr size_t kQueueLength = 16;

/// One message from the mesh as it goes to the uplink: the source address
/// followed by the payload
struct UplinkRecord {
    uint8_t length = 0;
    uint8_t bytes[sizeof(AddressType) + kMaxRecordBytes] = {};
};

/**
 * @brief Ring of records with fixed storage
 *
 * Filled from the data callback, emptied from loop(). When it is full the
 * oldest record makes room for the newest.
 */
class UplinkQueue {
   public:
    /** @brief Add a message received from @p source */
    void Push(AddressType source, const std::vector<uint8_t>& data) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (count_ == kQueueLength) {
            head_ = (head_ + 1) % kQueueLength;
            --count_;
            ++dropped_;
        }
        UplinkRecord& record = records_[(head_ + count_) % kQueueLength];
        const size_t payload = std::min(data.size(), kMaxRecordBytes);
        std::memcpy(record.bytes, &source, sizeof(source));
        if (payload > 0) {
            std::memcpy(record.bytes + sizeof(source), data.data(), payload);
        }
        record.length = static_cast<uint8_t>(sizeof(source) + payload);
        ++count_;
    }

    /** @brief Copy the oldest record; false if the queue is empty */
    bool Peek(UplinkRecord& record) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (count_ == 0) {
            return false;
        }
        record = records_[head_];
        return true;
    }

    /** @brief Remove the oldest record */
    void Pop() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (count_ > 0) {
            head_ = (head_ + 1) % kQueueLength;
            --count_;
        }
    }

    /** @brief Records dropped because the queue was full */
    uint32_t dropped() {
        std::lock_guard<std::mutex> lock(mutex_);
        return dropped_;
    }

   private:
    std::mutex mutex_;
    std::array<UplinkRecord, kQueueLength> records_;
    size_t head_ = 0;
    size_t count_ = 0;
    uint32_t dropped_ = 0;
};

// =============================================================================
// Global Variables
// =============================================================================

std::unique_ptr<LoraMesher> mesher = nullptr;
UplinkQueue uplink_queue;
// A link that needs 400 ms to start and 8 ms per byte
PrintingUplinkLink uplink(400, 8);
bool is_gateway = false;
uint32_t reading = 0;

// =============================================================================
// Gateway: mesh to uplink
// =============================================================================

/**
 * @brief Called when data arrives from the mesh
 *
 * Runs in the protocol context, so it only stores the message. The uplink
 * is used from loop().
 */
void OnDataReceived(AddressType source, const std::vector<uint8_t>& data) {
    if (is_gateway) {
        uplink_queue.Push(source, data);
    }
}

/**
 * @brief How long to wait before a silent window is asked for again
 *
 * A window that lies ahead may have moved by the time it starts, because
 * the slot table was rebuilt or the node resynchronized. Waiting in short
 * steps and asking again covers both.
 */
uint32_t WaitBeforeWindow(const SilentWindow& window) {
    return std::min(window.time_until_start_ms, kMaxWaitMs);
}

/**
 * @brief Forward the oldest queued record if a silent window is open
 *
 * @return Time to wait before the next call (ms)
 */
uint32_t ForwardInSilentWindow() {
    UplinkRecord record;
    if (!uplink_queue.Peek(record)) {
        return kMaxWaitMs;
    }

    // Ask for a window that holds this frame on the uplink
    const uint32_t busy_ms = uplink.BusyTimeMs(record.length);
    const auto window = mesher->GetNextSilentWindow(busy_ms, kUplinkGuardMs,
                                                    kOnlyNetworkWideWindows);
    if (!window) {
        // Not a synchronized member yet, or the schedule has no run of
        // SLEEP slots this long
        return kMaxWaitMs;
    }
    if (window->time_until_start_ms > 0) {
        return WaitBeforeWindow(*window);
    }

    // The window is open and holds the frame: the uplink has the air until
    // the window ends. Send() returns within busy_ms, and the window was
    // chosen so that this is before the node's next mesh slot.
    if (!mesher->IsSilentWindowValid(*window)) {
        return kRetryMs;
    }
    if (uplink.Send(record.bytes, record.length)) {
        uplink_queue.Pop();
        return 0;
    }
    return kRetryMs;
}

// =============================================================================
// Sensor node: reading to the closest gateway
// =============================================================================

void SendReadingToGateway() {
    const auto gateway = mesher->GetClosestGateway();
    if (!gateway) {
        Serial.printf("No gateway known yet\n");
        return;
    }
    Result ready = mesher->IsReadyToSend(gateway->destination);
    if (!ready) {
        Serial.printf("Not ready to send: %s\n",
                      ready.GetErrorMessage().c_str());
        return;
    }
    ++reading;
    std::vector<uint8_t> payload(sizeof(reading));
    std::memcpy(payload.data(), &reading, sizeof(reading));
    Result result = mesher->Send(gateway->destination, payload);
    if (result) {
        Serial.printf("Reading %u sent to gateway 0x%x\n",
                      static_cast<unsigned>(reading), gateway->destination);
    } else {
        Serial.printf("Send failed: %s\n", result.GetErrorMessage().c_str());
    }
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

    is_gateway = (LoraMesher::GenerateAddressFromHardware() == GATEWAY_ADDRESS);

    LoRaMeshProtocolConfig mesh_config;
    mesh_config.setNodeRole(is_gateway ? NodeRole::NETWORK_MANAGER
                                       : NodeRole::NODE_ONLY);

    // The gateway announces its capability, so that the other nodes find it
    // with GetClosestGateway()
    mesher = LoraMesher::Builder()
                 .withRadioConfig(radioConfig)
                 .withPinConfig(pinConfig)
                 .withLoRaMeshProtocol(mesh_config)
                 .withNodeCapabilities(is_gateway ? NodeCapabilities::GATEWAY
                                                  : NodeCapabilities::NONE)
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

    mesher->SetDataCallback(OnDataReceived);

    if (is_gateway && !uplink.Begin()) {
        Serial.printf("Uplink not available\n");
    }

    Result init_result = mesher->Start();
    if (!init_result) {
        Serial.printf("Failed to start LoraMesher: %s\n",
                      init_result.GetErrorMessage().c_str());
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
    if (is_gateway) {
        delay(ForwardInSilentWindow());
        return;
    }

    // Send only once the previous reading has left the TX queue, in the
    // node's next TX data slot
    if (mesher->GetTxQueueSize() == 0) {
        delay(mesher->GetTimeUntilNextDataSlot());
        SendReadingToGateway();
    }
    delay(kReadingIntervalMs);
}
#endif
