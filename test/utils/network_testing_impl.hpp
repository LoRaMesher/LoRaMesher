/**
 * @file network_testing_impl.hpp
 * @brief Combined implementation of testing infrastructure for LoRaMesh protocol
 */
#pragma once

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "hardware/SPIMock.hpp"
#include "mock_radio.hpp"
#include "os/os_port.hpp"
#include "protocols/lora_mesh_protocol.hpp"
#include "types/error_codes/result.hpp"
#include "types/radio/radio_state.hpp"

// Forward declaration for RadioLibRadio
/**
 * @brief Ends the test program on a misuse of the test tools
 *
 * Throws std::runtime_error when exceptions are enabled, so GoogleTest reports
 * the case. Without exceptions it prints the message and aborts.
 */
[[noreturn]] inline void FailTestProgram(const char* message) {
#if defined(__cpp_exceptions)
    throw std::runtime_error(message);
#else
    std::fprintf(stderr, "%s\n", message);
    std::abort();
#endif
}

namespace loramesher {
namespace radio {
class RadioLibRadio;
}
}  // namespace loramesher

using ::testing::A;

namespace loramesher {
namespace test {

/// Seed used by the test harness when LORAMESHER_TEST_SEED is not set
inline constexpr uint32_t kDefaultTestSeed = 42;

/**
 * @brief Parse a LORAMESHER_TEST_SEED value
 *
 * Accepts decimal, hexadecimal (0x) or octal (0) integers that fit in 32 bits.
 *
 * @param value Environment variable value, or nullptr when unset
 * @return The parsed seed, or kDefaultTestSeed when unset or invalid
 */
inline uint32_t TestSeedFromEnvironmentValue(const char* value) {
    if (value == nullptr || value[0] == '\0') {
        return kDefaultTestSeed;
    }
    char* end = nullptr;
    errno = 0;
    unsigned long long parsed = std::strtoull(value, &end, 0);
    if (errno != 0 || end == value || *end != '\0' || parsed > UINT32_MAX) {
        return kDefaultTestSeed;
    }
    return static_cast<uint32_t>(parsed);
}

/**
 * @brief Seed selected by the LORAMESHER_TEST_SEED environment variable
 */
inline uint32_t TestSeedFromEnvironment() {
    return TestSeedFromEnvironmentValue(std::getenv("LORAMESHER_TEST_SEED"));
}

/**
 * @brief Directory for per-test log files
 *
 * LORAMESHER_TEST_LOG_DIR when set, otherwise "test_logs" relative to the
 * current directory.
 */
inline std::string TestLogDirectoryFromEnvironment() {
    const char* value = std::getenv("LORAMESHER_TEST_LOG_DIR");
    return (value != nullptr && value[0] != '\0') ? value : "test_logs";
}

/**
 * @brief Calculate Time-on-Air for LoRa transmission
 * 
 * @param payload_length Length of payload in bytes
 * @param sf Spreading Factor (7-12)
 * @param bw Bandwidth in Hz (125000, 250000, 500000)
 * @param cr Coding Rate (5-8 for 4/5 to 4/8)
 * @param preamble_length Preamble length in symbols (default: 8)
 * @param header_enabled Whether explicit header is enabled (default: true)
 * @param crc_enabled Whether CRC is enabled (default: true)
 * @return Time-on-Air in milliseconds
 */
inline uint32_t CalculateLoRaTimeOnAir(
    uint8_t payload_length, uint8_t sf = 7, uint32_t bw = 125000,
    uint8_t cr = 5,  // 5=4/5, 6=4/6, 7=4/7, 8=4/8
    uint8_t preamble_length = 8, bool header_enabled = true,
    bool crc_enabled = true) {
    // Symbol duration in seconds
    double symbol_duration = (1 << sf) / static_cast<double>(bw);

    // Preamble duration in seconds
    double preamble_duration = (preamble_length + 4.25) * symbol_duration;

    double payload_symbols = 0;
    if (payload_length > 0) {
        // Standard Semtech formula (SX1276 datasheet §4.1.1.6)
        // LDRO (DE=1) required when symbol time > 16 ms (SF11/12 at 125kHz)
        int de = (symbol_duration > 0.016) ? 1 : 0;
        int ih = header_enabled ? 0 : 1;  // IH=1 for implicit header
        int crc = crc_enabled ? 1 : 0;
        // Library cr=5..8 equals (CR_raw+4) directly
        int cr_mult = cr;

        int numerator = 8 * payload_length - 4 * sf + 28 + 16 * crc - 20 * ih;
        int denominator = 4 * (sf - 2 * de);
        int ceil_val = std::max(0, (numerator + denominator - 1) / denominator);

        double sym = 8.0 + static_cast<double>(ceil_val) * cr_mult;
        payload_symbols = sym * symbol_duration;
    }

    // Total time in seconds
    double total_time = preamble_duration + payload_symbols;

    // Convert to milliseconds and round up
    return static_cast<uint32_t>(std::ceil(total_time * 1000));
}

/**
 * @brief Get Time-on-Air overhead for virtual network simulation
 * 
 * Uses realistic LoRa parameters for testing:
 * - SF7, BW125kHz, CR4/5, 8 symbol preamble
 * 
 * @param payload_length Length of payload in bytes
 * @return Time-on-Air in milliseconds
 */
inline uint32_t GetTimeOnAirOverhead(uint8_t payload_length) {
    return CalculateLoRaTimeOnAir(payload_length, 7, 125000, 5, 8, true, true);
}

/**
 * @brief Interface for radio receivers in the virtual network
 */
class IRadioReceiver {
   public:
    /**
     * @brief Virtual destructor
     */
    virtual ~IRadioReceiver() = default;

    /**
     * @brief Receive a message from the virtual network
     * 
     * @param data Message data
     * @param rssi Signal strength (-dBm)
     * @param snr Signal-to-noise ratio (dB)
     */
    virtual void ReceiveMessage(const std::vector<uint8_t>& data, float rssi,
                                float snr) = 0;

    /**
     * @brief Check if the radio can currently receive messages
     * 
     * @return true if radio is in receive mode, false otherwise
     */
    virtual bool CanReceive() const = 0;

    /**
     * @brief Check if the radio has been in receive mode since @p time_ms
     *
     * A radio that entered receive mode after the preamble of a frame
     * cannot receive that frame.
     *
     * @param time_ms Virtual time in milliseconds
     * @return true if the radio was in receive mode at @p time_ms and has
     *         stayed in it
     */
    virtual bool ListeningSince(uint32_t /* time_ms */) const { return true; }

    /**
     * @brief Get current radio state for debugging
     * 
     * @return Current radio state
     */
    virtual loramesher::radio::RadioState GetRadioState() const = 0;

    /**
     * @brief The frame this radio started has left the air
     *
     * Called at the end of the time on air of a transmission made with
     * VirtualNetwork::TransmitMessage() and report_done.
     */
    virtual void TransmitDone() {}
};

/**
 * @brief A virtual network for simulating LoRa radio communication between nodes
 */
class VirtualNetwork {
   public:
    /**
     * @brief Constructor
     */
    VirtualNetwork() : current_time_(0), packet_loss_rate_(0.0f) {}

    /// Seed used by the global packet-loss decisions until SetSeed() is called
    static constexpr uint32_t kDefaultSeed = 42;

    /**
     * @brief Set the seed of the global packet-loss decisions
     *
     * The same seed, topology and transmission sequence always drop the same
     * packets.
     *
     * @param seed Seed value
     */
    void SetSeed(uint32_t seed) {
        std::lock_guard<std::mutex> lock(nodes_mutex_);
        seed_ = seed;
    }

    /**
     * @brief Drive the network clock from an external time source
     *
     * With a source set (e.g. the RTOS virtual clock), transmissions are
     * stamped with the sender's current time and AdvanceTime() no longer moves
     * the clock. Pass nullptr to return to the internal clock.
     *
     * @param source Function returning the current time in milliseconds
     */
    void SetTimeSource(std::function<uint32_t()> source) {
        time_source_ = std::move(source);
    }

    /**
     * @brief Register a node with the network
     * 
     * @param address Address of the node
     * @param radio Pointer to the node's radio receiver interface
     */
    void RegisterNode(uint32_t address, IRadioReceiver* radio) {
        RegisterNode(address, radio, RadioConfig());
    }

    void RegisterNode(uint32_t address, IRadioReceiver* radio,
                      const RadioConfig& config) {
        std::lock_guard<std::mutex> lock(nodes_mutex_);
        if (nodes_.find(address) != nodes_.end()) {
            std::cerr << "Node with address " << address
                      << " already registered" << std::endl;
            return;
        }

        NodeInfo node_info;
        node_info.radio = radio;
        node_info.radio_config = config;
        nodes_[address] = node_info;
    }

    /**
     * @brief Check whether a node is registered
     *
     * @param address Address of the node
     * @return true if the node is registered
     */
    bool IsNodeRegistered(uint32_t address) const {
        std::lock_guard<std::mutex> lock(nodes_mutex_);
        return nodes_.find(address) != nodes_.end();
    }

    /**
     * @brief Replace the radio of a registered node
     *
     * The node keeps its links, delays and loss settings, so a node can be
     * powered off and rebooted with a new radio without rebuilding the
     * topology.
     *
     * @param address Address of the node
     * @param radio New radio receiver of the node
     * @return true if the node was registered and its radio replaced
     */
    bool ReplaceRadio(uint32_t address, IRadioReceiver* radio) {
        std::lock_guard<std::mutex> lock(nodes_mutex_);
        auto it = nodes_.find(address);
        if (it == nodes_.end()) {
            return false;
        }
        it->second.radio = radio;
        return true;
    }

    /**
     * @brief Unregister a node from the network
     *
     * @param address Address of the node to remove
     */
    void UnregisterNode(uint32_t address) {
        {
            std::lock_guard<std::mutex> lock(nodes_mutex_);
            nodes_.erase(address);
        }
        std::lock_guard<std::mutex> lock(sent_messages_mutex_);
        sent_messages_.erase(address);
    }

    /**
     * @brief Unregister a node only while @p radio is still its radio
     *
     * Lets a radio that was replaced by ReplaceRadio() detach without
     * removing the node that now uses its address.
     *
     * @param address Address of the node to remove
     * @param radio Radio expected to be registered for @p address
     */
    void UnregisterNode(uint32_t address, const IRadioReceiver* radio) {
        {
            std::lock_guard<std::mutex> lock(nodes_mutex_);
            auto it = nodes_.find(address);
            if (it == nodes_.end() || it->second.radio != radio) {
                return;
            }
        }
        UnregisterNode(address);
    }

    /**
     * @brief Transmit a message from a source node to all nodes within range
     * 
     * @param source Source node address
     * @param data Message data
     * @param rssi Signal strength to simulate (-dBm)
     * @param snr Signal-to-noise ratio to simulate (dB)
     * @param report_done Call TransmitDone() on the radio of the source
     *        when the time on air of the frame has passed
     */
    void TransmitMessage(uint32_t source, const std::vector<uint8_t>& data,
                         float rssi = -65.0f, float snr = 8.0f,
                         bool report_done = false) {
        // Store the sent message for testing purposes
        {
            std::lock_guard<std::mutex> lock(sent_messages_mutex_);
            sent_messages_[source].push_back(data);
        }

        std::string hex_data;
        if (data.size() > 0) {
            char hex_byte[4];  // Extra space for the format
            for (uint8_t byte : data) {
                snprintf(hex_byte, sizeof(hex_byte), "%02X ", byte);
                hex_data += hex_byte;
            }
        }

        LOG_DEBUG("Transmitting message from 0x%04X, hex: %s", source,
                  hex_data.c_str());

        std::unique_lock<std::mutex> nodes_lock(nodes_mutex_);
        auto src_it = nodes_.find(source);
        if (src_it == nodes_.end()) {
            nodes_lock.unlock();
            std::cerr << "Source node " << source << " not found in network"
                      << std::endl;
            return;
        }
        const RadioConfig& src_config = src_it->second.radio_config;
        uint32_t toa = CalculateLoRaTimeOnAir(
            static_cast<uint8_t>(data.size()), src_config.getSpreadingFactor(),
            static_cast<uint32_t>(src_config.getBandwidth() * 1000),
            src_config.getCodingRate(), src_config.getPreambleLength(), true,
            src_config.getCRC());
        const uint32_t preamble_ms = PreambleTimeMs(src_config);
        const uint32_t now = GetCurrentTime();
        std::vector<PendingMessage> arrivals;

        // Determine which nodes should receive the message
        for (auto& node_pair : nodes_) {
            uint32_t dest_address = node_pair.first;

            // Skip the source node
            if (dest_address == source) {
                continue;
            }

            // Check if link is active
            if (!IsLinkActiveLocked(source, dest_address)) {
                continue;
            }

            // Check for per-link packet loss
            if (ShouldDropPacketForLink(source, dest_address)) {
                continue;
            }

            // Check for global packet loss
            if (ShouldDropPacket(source, dest_address)) {
                continue;
            }

            if (drop_filter_ && drop_filter_(source, dest_address, data)) {
                continue;
            }

            PendingMessage msg;
            msg.source = source;
            msg.destination = dest_address;
            msg.data = data;
            msg.transmission_start_time = now;
            msg.time_on_air = toa;
            msg.arrival_start = now + GetLinkDelay(source, dest_address);
            msg.delivery_time = msg.arrival_start + toa;
            msg.preamble_ms = preamble_ms;
            msg.header_ms = HeaderTimeMs(src_config);
            msg.rssi = rssi;
            msg.snr = snr;
            arrivals.push_back(std::move(msg));
        }
        if (report_done) {
            // The end of the frame at its sender, due with the arrivals
            PendingMessage done;
            done.source = source;
            done.destination = source;
            done.transmit_done = true;
            done.transmission_start_time = now;
            done.time_on_air = toa;
            done.arrival_start = now;
            done.delivery_time = now + toa;
            arrivals.push_back(std::move(done));
        }
        TransmitObserver observer = transmit_observer_;
        AddToAirDigest(source, now, data);
        nodes_lock.unlock();

        if (observer) {
            observer(source, now, toa, data);
        }

        LOG_DEBUG("Time-on-Air for message: %u ms", toa);
        QueueTransmission(source, now, toa, std::move(arrivals));
    }

    /**
     * @brief Get all sent messages from a specific node
     * 
     * @param node_address Address of the node
     * @return Vector containing all messages sent by the node
     */
    std::vector<std::vector<uint8_t>> GetSentMessages(
        uint32_t node_address) const {
        std::lock_guard<std::mutex> lock(sent_messages_mutex_);
        auto it = sent_messages_.find(node_address);
        if (it != sent_messages_.end()) {
            return it->second;
        }
        return std::vector<std::vector<uint8_t>>();
    }

    /**
     * @brief Get the last N messages sent by a specific node
     * 
     * @param node_address Address of the node
     * @param count Number of messages to retrieve (from most recent)
     * @return Vector containing the last N messages sent by the node
     */
    std::vector<std::vector<uint8_t>> GetLastSentMessages(uint32_t node_address,
                                                          size_t count) const {
        std::lock_guard<std::mutex> lock(sent_messages_mutex_);
        auto it = sent_messages_.find(node_address);
        if (it == sent_messages_.end() || it->second.empty()) {
            return std::vector<std::vector<uint8_t>>();
        }

        const auto& messages = it->second;
        size_t start_index =
            (count >= messages.size()) ? 0 : messages.size() - count;

        return std::vector<std::vector<uint8_t>>(messages.begin() + start_index,
                                                 messages.end());
    }

    /**
     * @brief Get filtered sent messages from a specific node
     * 
     * @param node_address Address of the node
     * @param filter Predicate function to filter messages
     * @return Vector containing messages that match the filter criteria
     */
    std::vector<std::vector<uint8_t>> GetFilteredSentMessages(
        uint32_t node_address,
        std::function<bool(const std::vector<uint8_t>&)> filter) const {
        std::lock_guard<std::mutex> lock(sent_messages_mutex_);
        auto it = sent_messages_.find(node_address);
        if (it == sent_messages_.end()) {
            return std::vector<std::vector<uint8_t>>();
        }

        std::vector<std::vector<uint8_t>> filtered_messages;
        for (const auto& message : it->second) {
            if (filter(message)) {
                filtered_messages.push_back(message);
            }
        }

        return filtered_messages;
    }

    /**
     * @brief Clear all sent messages for a specific node
     * 
     * @param node_address Address of the node
     */
    void ClearSentMessages(uint32_t node_address) {
        std::lock_guard<std::mutex> lock(sent_messages_mutex_);
        auto it = sent_messages_.find(node_address);
        if (it != sent_messages_.end()) {
            it->second.clear();
        }
    }

    /**
     * @brief Clear all sent messages for all nodes
     */
    void ClearAllSentMessages() {
        std::lock_guard<std::mutex> lock(sent_messages_mutex_);
        sent_messages_.clear();
    }

    /**
     * @brief Get the number of messages sent by a specific node
     *
     * @param node_address Address of the node
     * @return Number of messages sent by the node
     */
    size_t GetSentMessageCount(uint32_t node_address) const {
        std::lock_guard<std::mutex> lock(sent_messages_mutex_);
        auto it = sent_messages_.find(node_address);
        if (it != sent_messages_.end()) {
            return it->second.size();
        }
        return 0;
    }

    /**
     * @brief Control link status between two nodes
     * 
     * @param node1 First node address
     * @param node2 Second node address
     * @param active Whether the link should be active
     */
    void SetLinkStatus(uint32_t node1, uint32_t node2, bool active) {
        std::lock_guard<std::mutex> lock(nodes_mutex_);
        // Ensure bidirectional link update
        if (nodes_.find(node1) != nodes_.end()) {
            nodes_[node1].active_links[node2] = active;
        }
        if (nodes_.find(node2) != nodes_.end()) {
            nodes_[node2].active_links[node1] = active;
        }
    }

    /**
     * @brief Set a unidirectional link status between two nodes
     *
     * Only affects packets transmitted by 'from'. When active=true,
     * 'to' will receive transmissions from 'from'. Does not affect
     * the reverse direction.
     */
    void SetDirectionalLink(uint32_t from, uint32_t to, bool active) {
        std::lock_guard<std::mutex> lock(nodes_mutex_);
        if (nodes_.find(from) != nodes_.end()) {
            nodes_[from].active_links[to] = active;
        }
    }

    /**
     * @brief Check if a link between two nodes is active
     *
     * @param node1 First node address
     * @param node2 Second node address
     * @return true if link is active, false otherwise
     */
    bool IsLinkActive(uint32_t node1, uint32_t node2) const {
        std::lock_guard<std::mutex> lock(nodes_mutex_);
        return IsLinkActiveLocked(node1, node2);
    }

    /**
     * @brief Set message propagation delay between nodes
     * 
     * @param node1 First node address
     * @param node2 Second node address
     * @param delay_ms Delay in milliseconds
     */
    void SetMessageDelay(uint32_t node1, uint32_t node2,
                         uint32_t delay_ms = 50) {
        std::lock_guard<std::mutex> lock(nodes_mutex_);
        // Ensure bidirectional delay update
        if (nodes_.find(node1) != nodes_.end()) {
            nodes_[node1].link_delays[node2] = delay_ms;
        }
        if (nodes_.find(node2) != nodes_.end()) {
            nodes_[node2].link_delays[node1] = delay_ms;
        }
    }

    /**
     * @brief Set packet loss rate for the network
     * 
     * @param rate Loss rate (0.0 = no loss, 1.0 = all packets lost)
     */
    void SetPacketLossRate(float rate) {
        std::lock_guard<std::mutex> lock(nodes_mutex_);
        packet_loss_rate_ = std::min(1.0f, std::max(0.0f, rate));
    }

    /**
     * @brief Set per-link packet loss rate (one direction)
     *
     * @param from_addr Source node address
     * @param to_addr Destination node address
     * @param rate Loss rate (0.0 = no loss, 1.0 = all packets lost)
     */
    void SetDirectionalLinkLoss(uint32_t from_addr, uint32_t to_addr,
                                float rate) {
        std::lock_guard<std::mutex> lock(nodes_mutex_);
        auto it = nodes_.find(from_addr);
        if (it != nodes_.end()) {
            it->second.link_loss_rates[to_addr] =
                std::min(1.0f, std::max(0.0f, rate));
        }
    }

    /**
     * @brief Set per-link packet loss rate (both directions)
     */
    void SetLinkLoss(uint32_t node1, uint32_t node2, float rate) {
        SetDirectionalLinkLoss(node1, node2, rate);
        SetDirectionalLinkLoss(node2, node1, rate);
    }

    /// Decides for one copy of a transmission (source, receiver, frame)
    /// whether it is lost
    using DropFilter = std::function<bool(uint32_t from, uint32_t to,
                                          const std::vector<uint8_t>& data)>;

    /**
     * @brief Lose the packets @p filter selects (empty: none)
     *
     * The filter runs on the transmitting thread with the network locked, so
     * it must not call the network.
     */
    void SetDropFilter(DropFilter filter) {
        std::lock_guard<std::mutex> lock(nodes_mutex_);
        drop_filter_ = std::move(filter);
    }

    /// Told about every transmission: source, start time, time on air, frame
    using TransmitObserver =
        std::function<void(uint32_t source, uint32_t start_ms, uint32_t toa_ms,
                           const std::vector<uint8_t>& data)>;

    /**
     * @brief Report every transmission to @p observer (empty: none)
     *
     * The observer runs on the transmitting thread with the network
     * unlocked, before the receivers are served.
     */
    void SetTransmitObserver(TransmitObserver observer) {
        std::lock_guard<std::mutex> lock(nodes_mutex_);
        transmit_observer_ = std::move(observer);
    }

    /**
     * @brief Digest of every frame put on the air so far
     *
     * Covers the sender, the start time and the bytes of each frame, in
     * order. Two runs of a test with the same digest and the same count put
     * the same frames on the air at the same times.
     */
    uint64_t GetAirDigest() const {
        std::lock_guard<std::mutex> lock(nodes_mutex_);
        return air_digest_;
    }

    /**
     * @brief Number of frames put on the air so far
     */
    uint64_t GetAirFrameCount() const {
        std::lock_guard<std::mutex> lock(nodes_mutex_);
        return air_frame_count_;
    }

    /**
     * @brief Advance the network simulation time
     * 
     * @param time_ms Time to advance in milliseconds
     */
    bool AdvanceTime(uint32_t time_ms) {
        current_time_ += time_ms;
        return ProcessPendingMessages() > 0;
    }

    /**
     * @brief Delivery time of the earliest pending message, if any
     */
    std::optional<uint32_t> NextDeliveryTime() const {
        std::lock_guard<std::mutex> lock(pending_messages_mutex_);
        std::optional<uint32_t> next;
        for (const auto& msg : pending_messages_) {
            if (!next || msg.delivery_time < *next) {
                next = msg.delivery_time;
            }
        }
        return next;
    }

    /**
     * @brief Resolve the earliest due message: deliver it, or drop it when it
     * collided or its receiver cannot take it
     *
     * Due messages are resolved in (delivery time, transmission start,
     * source, destination) order. A message collides when another arrival at
     * the same receiver overlaps its on-air interval, whichever step either
     * was delivered in. It is dropped when the receiver was itself
     * transmitting during the arrival (half duplex) or its radio is not
     * receiving at delivery time.
     *
     * @return true if the message was accepted by its receiver
     */
    bool DeliverNextMessage() {
        PendingMessage msg;
        bool collided = false;
        bool receiver_transmitting = false;
        {
            std::lock_guard<std::mutex> lock(pending_messages_mutex_);
            const uint32_t now = GetCurrentTime();
            auto next = pending_messages_.end();
            for (auto it = pending_messages_.begin();
                 it != pending_messages_.end(); ++it) {
                if (it->delivery_time <= now &&
                    (next == pending_messages_.end() ||
                     DeliversBefore(*it, *next))) {
                    next = it;
                }
            }
            if (next == pending_messages_.end()) {
                return false;
            }
            msg = std::move(*next);
            pending_messages_.erase(next);

            for (const auto& other : arrivals_[msg.destination]) {
                if (other.packet_id != msg.packet_id &&
                    Overlaps(other, msg.arrival_start, msg.delivery_time)) {
                    collided = true;
                    LOG_WARNING(
                        "[COLLISION] Messages from 0x%04X and 0x%04X collided "
                        "at destination 0x%04X (windows: [%u-%u] vs [%u-%u])",
                        msg.source, other.source, msg.destination,
                        msg.arrival_start, msg.delivery_time, other.start,
                        other.end);
                    break;
                }
            }
            for (const auto& own : transmissions_[msg.destination]) {
                if (Overlaps(own, msg.arrival_start, msg.delivery_time)) {
                    receiver_transmitting = true;
                    break;
                }
            }
            PruneAirLog(now);
        }

        // The end of a frame at its own sender is not a reception
        if (msg.transmit_done) {
            return DeliverTransmitDone(msg);
        }

        if (collided) {
            LOG_DEBUG(
                "[COLLISION] Dropping message from 0x%04X to 0x%04X due to "
                "collision",
                msg.source, msg.destination);
            std::lock_guard<std::mutex> lock(collided_by_dest_mutex_);
            collided_by_dest_[msg.destination]++;
            return false;
        }
        if (receiver_transmitting) {
            LOG_DEBUG(
                "[%u ms] Message from 0x%04X dropped at 0x%04X - receiver "
                "was transmitting",
                GetCurrentTime(), msg.source, msg.destination);
            RecordReceiverDrop(msg.destination);
            return false;
        }
        return DeliverMessage(msg);
    }

    /**
     * @brief Get current simulation time
     * 
     * @return Current time in milliseconds
     */
    uint32_t GetCurrentTime() const {
        return time_source_ ? time_source_() : current_time_.load();
    }

    uint32_t GetDroppedMessageCount() const {
        return dropped_message_count_.load();
    }

    /**
     * @brief Duration of the preamble and sync word of a frame
     */
    static uint32_t PreambleTimeMs(const RadioConfig& config) {
        const double symbol_ms =
            static_cast<double>(1UL << config.getSpreadingFactor()) /
            config.getBandwidth();
        return static_cast<uint32_t>(
            std::ceil((config.getPreambleLength() + 4.25) * symbol_ms));
    }

    /**
     * @brief Duration of the explicit header of a frame (8 symbols)
     */
    static uint32_t HeaderTimeMs(const RadioConfig& config) {
        const double symbol_ms =
            static_cast<double>(1UL << config.getSpreadingFactor()) /
            config.getBandwidth();
        return static_cast<uint32_t>(std::ceil(8.0 * symbol_ms));
    }

    /**
     * @brief Choose from when a radio sees a frame arriving
     *
     * @param from_header_end True: from the end of the header of the frame.
     *        False: from the end of its preamble.
     */
    void SetActivityReportedFromHeaderEnd(bool from_header_end) {
        activity_from_header_end_.store(from_header_end);
    }

    /**
     * @brief Whether a radio in receive mode sees a frame arriving now
     *
     * A frame is seen from the end of its preamble, or of its header (see
     * SetActivityReportedFromHeaderEnd), until it is delivered, by a radio
     * that was in receive mode before the preamble ended.
     *
     * @param address Receiving node
     * @param listening_since Time the radio entered receive mode
     * @param delivered_now True if a frame was handed to the radio at the
     *        current time: a frame that ends now is that frame
     * @return true if such a frame is on the air towards @p address
     */
    bool IsFrameArriving(uint32_t address, uint32_t listening_since,
                         bool delivered_now) const {
        std::lock_guard<std::mutex> lock(pending_messages_mutex_);
        const uint32_t now = GetCurrentTime();
        const auto it = arrivals_.find(address);
        if (it == arrivals_.end()) {
            return false;
        }
        for (const auto& frame : it->second) {
            const uint32_t preamble_end = frame.start + frame.preamble_ms;
            const uint32_t reported_at =
                preamble_end +
                (activity_from_header_end_.load() ? frame.header_ms : 0);
            const bool on_air =
                now < frame.end || (now == frame.end && !delivered_now);
            if (reported_at <= now && on_air &&
                listening_since <= preamble_end) {
                return true;
            }
        }
        return false;
    }

    void ResetDroppedMessageCount() { dropped_message_count_ = 0; }

    /**
     * @brief Get the number of messages dropped at a specific destination
     *        because its radio was not in a receiving state.
     *
     * @param address Destination node address
     * @return Count of drops at that node
     */
    uint32_t GetDroppedMessageCount(uint32_t address) const {
        std::lock_guard<std::mutex> lock(dropped_by_dest_mutex_);
        auto it = dropped_by_dest_.find(address);
        return (it == dropped_by_dest_.end()) ? 0u : it->second;
    }

    /**
     * @brief Reset the per-destination dropped counter for a node.
     */
    void ResetDroppedMessageCount(uint32_t address) {
        std::lock_guard<std::mutex> lock(dropped_by_dest_mutex_);
        dropped_by_dest_[address] = 0;
    }

    /**
     * @brief Get the number of messages a node has actually accepted
     *        (delivered while its radio was receiving).
     */
    uint32_t GetReceivedMessageCount(uint32_t address) const {
        std::lock_guard<std::mutex> lock(received_by_dest_mutex_);
        auto it = received_by_dest_.find(address);
        return (it == received_by_dest_.end()) ? 0u : it->second;
    }

    /**
     * @brief Reset the per-destination received counter for a node.
     */
    void ResetReceivedMessageCount(uint32_t address) {
        std::lock_guard<std::mutex> lock(received_by_dest_mutex_);
        received_by_dest_[address] = 0;
    }

    /**
     * @brief Get the number of messages dropped at a specific destination
     *        because their on-air windows collided with another transmission.
     *
     * @param address Destination node address
     * @return Count of collision drops at that node
     */
    uint32_t GetCollisionCount(uint32_t address) const {
        std::lock_guard<std::mutex> lock(collided_by_dest_mutex_);
        auto it = collided_by_dest_.find(address);
        return (it == collided_by_dest_.end()) ? 0u : it->second;
    }

    /**
     * @brief Reset the per-destination collision counter for a node.
     */
    void ResetCollisionCount(uint32_t address) {
        std::lock_guard<std::mutex> lock(collided_by_dest_mutex_);
        collided_by_dest_[address] = 0;
    }

    /**
     * @brief Get a node's current radio state (test introspection)
     *
     * @param address Node address
     * @return Radio state, or kSleep if the node/radio is unknown
     */
    loramesher::radio::RadioState GetNodeRadioState(uint32_t address) const {
        std::lock_guard<std::mutex> lock(nodes_mutex_);
        auto it = nodes_.find(address);
        if (it == nodes_.end() || it->second.radio == nullptr) {
            return loramesher::radio::RadioState::kSleep;
        }
        return it->second.radio->GetRadioState();
    }

   private:
    /**
     * @brief Information about a node in the network
     */
    struct NodeInfo {
        IRadioReceiver* radio;
        std::map<uint32_t, bool> active_links;
        std::map<uint32_t, uint32_t> link_delays;
        std::map<uint32_t, float> link_loss_rates;
        /// Per-destination transmit counter driving the deterministic
        /// error-diffusion drop pattern.
        std::map<uint32_t, uint32_t> link_tx_counts;
        /// Per-destination transmit counter driving the global-loss decisions
        std::map<uint32_t, uint32_t> global_loss_counts;
        RadioConfig radio_config;
    };

    /**
     * @brief Information about a pending message
     */
    struct PendingMessage {
        uint64_t packet_id = 0;  ///< Shared by all copies of one transmission
        uint32_t source = 0;
        uint32_t destination = 0;
        std::vector<uint8_t> data;
        uint32_t transmission_start_time = 0;  ///< When transmission started
        uint32_t time_on_air = 0;    ///< Duration of transmission in ms
        uint32_t arrival_start = 0;  ///< transmission_start + link delay
        uint32_t delivery_time = 0;  ///< arrival_start + time_on_air
        uint32_t preamble_ms = 0;    ///< Duration of the preamble
        uint32_t header_ms = 0;      ///< Duration of the header
        float rssi = 0.0f;
        float snr = 0.0f;
        /// Not a frame: the end of the transmission at its sender
        bool transmit_done = false;
    };

    /**
     * @brief A packet's on-air interval [start, end) at one node
     */
    struct AirInterval {
        uint64_t packet_id;
        uint32_t source;
        uint32_t start;
        uint32_t end;
        uint32_t preamble_ms = 0;  ///< Duration of the preamble
        uint32_t header_ms = 0;    ///< Duration of the header
    };

    /// How long past its end an air interval is kept for overlap checks
    static constexpr uint32_t kAirLogRetentionMs = 60000;

    /// Guards nodes_ (links, delays, loss settings and counters), the loss
    /// rate and the seed; transmit threads and the test thread share them
    mutable std::mutex nodes_mutex_;
    std::map<uint32_t, NodeInfo> nodes_;
    std::vector<PendingMessage> pending_messages_;
    /// Arrivals per receiver, including those already delivered or dropped
    std::map<uint32_t, std::vector<AirInterval>> arrivals_;
    /// Own transmissions per node
    std::map<uint32_t, std::vector<AirInterval>> transmissions_;
    uint64_t next_packet_id_ = 0;
    mutable std::mutex
        pending_messages_mutex_;  ///< Guards pending_messages_ and the air logs
    std::map<uint32_t, std::vector<std::vector<uint8_t>>>
        sent_messages_;  ///< Store sent messages per node
    mutable std::mutex
        sent_messages_mutex_;  ///< Mutex for thread-safe access to sent_messages_
    std::atomic<uint32_t> current_time_;
    std::function<uint32_t()> time_source_;
    float packet_loss_rate_;
    DropFilter drop_filter_;
    TransmitObserver transmit_observer_;
    uint64_t air_digest_ = 14695981039346656037ull;  ///< FNV-1a, 64 bits
    uint64_t air_frame_count_ = 0;

    /// Adds one frame to the digest. Requires nodes_mutex_.
    void AddToAirDigest(uint32_t source, uint32_t start_ms,
                        const std::vector<uint8_t>& data) {
        auto add = [this](uint8_t byte) {
            air_digest_ = (air_digest_ ^ byte) * 1099511628211ull;
        };
        for (int shift = 0; shift < 32; shift += 8) {
            add(static_cast<uint8_t>(source >> shift));
            add(static_cast<uint8_t>(start_ms >> shift));
        }
        add(static_cast<uint8_t>(data.size()));
        for (uint8_t byte : data) {
            add(byte);
        }
        air_frame_count_++;
    }

    uint32_t seed_ = kDefaultSeed;
    std::atomic<uint32_t> dropped_message_count_{0};
    /// True: a radio sees a frame arriving from the end of its header
    std::atomic<bool> activity_from_header_end_{false};
    std::map<uint32_t, uint32_t>
        dropped_by_dest_;  ///< Drops per destination (radio not receiving)
    mutable std::mutex dropped_by_dest_mutex_;
    std::map<uint32_t, uint32_t>
        received_by_dest_;  ///< Accepted deliveries per destination
    mutable std::mutex received_by_dest_mutex_;
    std::map<uint32_t, uint32_t>
        collided_by_dest_;  ///< Collision drops per destination
    mutable std::mutex collided_by_dest_mutex_;

    /**
     * @brief Check if a link is active; caller holds nodes_mutex_
     */
    bool IsLinkActiveLocked(uint32_t node1, uint32_t node2) const {
        auto it1 = nodes_.find(node1);
        if (it1 == nodes_.end())
            return false;

        auto& links = it1->second.active_links;
        auto it2 = links.find(node2);

        // If explicit link status not set, default to inactive
        if (it2 == links.end()) {
            return false;
        }

        return it2->second;
    }

    /**
     * @brief Get delay between two nodes; caller holds nodes_mutex_
     */
    uint32_t GetLinkDelay(uint32_t node1, uint32_t node2) const {
        auto it1 = nodes_.find(node1);
        if (it1 == nodes_.end())
            return 0;

        auto& delays = it1->second.link_delays;
        auto it2 = delays.find(node2);

        // If delay not set, default to 0
        if (it2 == delays.end())
            return 0;

        return it2->second;
    }

    /**
     * @brief Check if packet should be dropped based on per-link loss rate
     *
     * Deterministic but decorrelated drop decision: the per-(link, packet
     * index) tuple is avalanche-hashed to a pseudo-random value and compared
     * against the loss rate. This keeps the long-run fraction at r while
     * avoiding a regular pattern that would resonate with periodic traffic — a
     * fixed-phase drop sequence can otherwise always coincide with a node's
     * once-per-superframe routing broadcast, starving a neighbour of route
     * updates. The per-link counter advances only with the link's own
     * transmissions, so the decision is independent of thread scheduling.
     * Caller holds nodes_mutex_.
     */
    bool ShouldDropPacketForLink(uint32_t from_addr, uint32_t to_addr) {
        auto it = nodes_.find(from_addr);
        if (it == nodes_.end())
            return false;
        auto loss_it = it->second.link_loss_rates.find(to_addr);
        if (loss_it == it->second.link_loss_rates.end() ||
            loss_it->second <= 0.0f)
            return false;
        if (loss_it->second >= 1.0f)
            return true;
        uint32_t n = it->second.link_tx_counts[to_addr]++;
        uint32_t h = from_addr * 0x9E3779B1u ^ (to_addr * 0x85EBCA77u) ^
                     (n * 0xC2B2AE3Du);
        h ^= h >> 15;
        h *= 0x2545F491u;
        h ^= h >> 13;
        return (h & 0xFFFFFFu) <
               static_cast<uint32_t>(loss_it->second * 16777216.0f);
    }

    /**
     * @brief Check if packet should be dropped based on global loss rate
     *
     * The decision hashes (seed, link, per-link packet index), so it depends
     * only on the seed and on the sequence of packets sent over the link.
     */
    bool ShouldDropPacket(uint32_t from_addr, uint32_t to_addr) {
        if (packet_loss_rate_ <= 0.0f)
            return false;
        if (packet_loss_rate_ >= 1.0f)
            return true;

        auto it = nodes_.find(from_addr);
        if (it == nodes_.end())
            return false;
        uint32_t n = it->second.global_loss_counts[to_addr]++;
        uint64_t x = (static_cast<uint64_t>(seed_) << 32) ^
                     (static_cast<uint64_t>(from_addr) << 16) ^ to_addr;
        x ^= static_cast<uint64_t>(n) * 0x9E3779B97F4A7C15ull;
        x ^= x >> 30;
        x *= 0xBF58476D1CE4E5B9ull;
        x ^= x >> 27;
        x *= 0x94D049BB133111EBull;
        x ^= x >> 31;
        return (x & 0xFFFFFFu) <
               static_cast<uint32_t>(packet_loss_rate_ * 16777216.0f);
    }

    /**
     * @brief Record a transmission and queue its arrivals for delivery
     */
    void QueueTransmission(uint32_t source, uint32_t start, uint32_t toa,
                           std::vector<PendingMessage> arrivals) {
        std::lock_guard<std::mutex> lock(pending_messages_mutex_);
        const uint64_t packet_id = ++next_packet_id_;
        transmissions_[source].push_back(
            AirInterval{packet_id, source, start, start + toa, 0});
        for (auto& msg : arrivals) {
            msg.packet_id = packet_id;
            if (msg.transmit_done) {
                pending_messages_.push_back(std::move(msg));
                continue;
            }
            arrivals_[msg.destination].push_back(
                AirInterval{packet_id, source, msg.arrival_start,
                            msg.delivery_time, msg.preamble_ms, msg.header_ms});
            LOG_DEBUG(
                "[%u ms] - Queued message from 0x%04X to 0x%04X for delivery "
                "at %u ms (tx_start: %u, toa: %u)",
                start, source, msg.destination, msg.delivery_time, start, toa);
            pending_messages_.push_back(std::move(msg));
        }
    }

    static bool DeliversBefore(const PendingMessage& a,
                               const PendingMessage& b) {
        if (a.delivery_time != b.delivery_time)
            return a.delivery_time < b.delivery_time;
        if (a.transmission_start_time != b.transmission_start_time)
            return a.transmission_start_time < b.transmission_start_time;
        if (a.source != b.source)
            return a.source < b.source;
        return a.destination < b.destination;
    }

    static bool Overlaps(const AirInterval& interval, uint32_t start,
                         uint32_t end) {
        return interval.start < end && start < interval.end;
    }

    /**
     * @brief Drop air intervals that can no longer overlap a pending
     * message; caller holds pending_messages_mutex_
     */
    void PruneAirLog(uint32_t now) {
        auto prune = [now](std::map<uint32_t, std::vector<AirInterval>>& log) {
            for (auto& [address, intervals] : log) {
                std::erase_if(intervals, [now](const AirInterval& interval) {
                    return interval.end + kAirLogRetentionMs < now;
                });
            }
        };
        prune(arrivals_);
        prune(transmissions_);
    }

    void RecordReceiverDrop(uint32_t destination) {
        ++dropped_message_count_;
        std::lock_guard<std::mutex> lock(dropped_by_dest_mutex_);
        ++dropped_by_dest_[destination];
    }

    /**
     * @brief Resolve every pending message whose delivery time has passed
     *
     * @return Number of messages accepted by their receivers
     */
    size_t ProcessPendingMessages() {
        size_t delivered = 0;
        for (auto next = NextDeliveryTime(); next && *next <= GetCurrentTime();
             next = NextDeliveryTime()) {
            if (DeliverNextMessage()) {
                ++delivered;
            }
        }
        return delivered;
    }

    /**
     * @brief Tell the radio of a sender that its frame has left the air
     *
     * @return false: no message was accepted by a receiver
     */
    bool DeliverTransmitDone(const PendingMessage& msg) {
        IRadioReceiver* radio = nullptr;
        {
            std::lock_guard<std::mutex> lock(nodes_mutex_);
            auto it = nodes_.find(msg.source);
            if (it != nodes_.end()) {
                radio = it->second.radio;
            }
        }
        if (radio) {
            radio->TransmitDone();
        }
        return false;
    }

    /**
     * @brief Deliver a message to its destination
     *
     * @return true if the message was accepted by the radio, false if the
     *         radio was busy (message dropped)
     */
    bool DeliverMessage(const PendingMessage& msg) {
        // Set thread address to destination node for correct log attribution
        char addr_str[8];
        snprintf(addr_str, sizeof(addr_str), "0x%04X", msg.destination);
        GetRTOS().SetCurrentTaskNodeAddress(addr_str);

        IRadioReceiver* radio = nullptr;
        bool known = false;
        {
            std::lock_guard<std::mutex> lock(nodes_mutex_);
            auto it = nodes_.find(msg.destination);
            if (it != nodes_.end()) {
                known = true;
                radio = it->second.radio;
            }
        }
        if (!known) {
            LOG_ERROR(
                "Message delivery failed - Node 0x%04X not found in network",
                msg.destination);
            GetRTOS().SetCurrentTaskNodeAddress("0xFFFF");
            return false;
        }

        if (!radio) {
            LOG_ERROR("Message delivery failed - Node 0x%04X radio not found",
                      msg.destination);
            GetRTOS().SetCurrentTaskNodeAddress("0xFFFF");
            return false;
        }

        // Drop message if receiver can't accept it — matches real LoRa PHY
        // where packets arriving while the radio is off/busy are lost
        if (!radio->CanReceive() ||
            !radio->ListeningSince(msg.arrival_start + msg.preamble_ms)) {
            LOG_DEBUG(
                "[%u ms] Message from 0x%04X dropped at 0x%04X - receiver "
                "unavailable (state=%d)",
                GetCurrentTime(), msg.source, msg.destination,
                static_cast<int>(radio->GetRadioState()));
            RecordReceiverDrop(msg.destination);
            GetRTOS().SetCurrentTaskNodeAddress("0xFFFF");
            return false;
        }

        radio->ReceiveMessage(msg.data, msg.rssi, msg.snr);
        {
            std::lock_guard<std::mutex> lock(received_by_dest_mutex_);
            ++received_by_dest_[msg.destination];
        }
        GetRTOS().SetCurrentTaskNodeAddress("0xFFFF");
        return true;
    }
};

/**
 * @brief Controller for virtual time in tests
 */
class VirtualTimeController {
   public:
    /**
     * @brief Constructor
     * 
     * @param network Reference to the virtual network
     */
    VirtualTimeController(VirtualNetwork& network)
        : network_(network),
          current_time_(0)
#ifdef LORAMESHER_BUILD_NATIVE
          ,
          network_events_(network)
#endif
    {
        // Register this instance as the global singleton
        instance_ = this;

#ifdef LORAMESHER_BUILD_NATIVE
        os::RTOSMock* rtos_mock = dynamic_cast<os::RTOSMock*>(&GetRTOS());

        if (rtos_mock) {
            LOG_DEBUG("Setting RTOSMock to virtual time mode");
            rtos_mock->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);
            network_.SetTimeSource([rtos_mock]() {
                return static_cast<uint32_t>(rtos_mock->getVirtualTime());
            });
        } else {
            FailTestProgram("RTOS is not an RTOSMock instance");
        }
#endif  // LORAMESHER_BUILD_NATIVE
    }

    /**
     * @brief Destructor
     */
    ~VirtualTimeController() {
        if (instance_ == this)
            instance_ = nullptr;
#ifdef LORAMESHER_BUILD_NATIVE
        network_.SetTimeSource(nullptr);
        os::RTOSMock* rtos_mock = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        if (rtos_mock) {
            rtos_mock->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
        }
#endif
    }

    /**
     * @brief Get current virtual time
     * 
     * @return Current time in milliseconds
     */
    static uint32_t GetCurrentTime() {
        if (!instance_) {
            FailTestProgram("VirtualTimeController not initialized");
        }
        return instance_->current_time_;
    }

    /**
     * @brief Advance time by a specific amount
     * 
     * @param time_ms Time to advance in milliseconds
     */
    void AdvanceTime(uint32_t time_ms) {
        // LOG_DEBUG("Advancing time by %u ms", time_ms);
        current_time_ += time_ms;

        ProcessTimeDependentEvents();

#ifdef LORAMESHER_BUILD_NATIVE
        os::RTOSMock* rtos_mock = dynamic_cast<os::RTOSMock*>(&GetRTOS());

        if (!rtos_mock) {
            FailTestProgram("RTOS is not an RTOSMock instance");
        }
        rtos_mock->advanceTime(time_ms, &network_events_);
#else
        network_.AdvanceTime(time_ms);
#endif  // LORAMESHER_BUILD_NATIVE
    }

    /**
     * @brief Schedule a function to be called at a specific time
     * 
     * @param time Absolute time to trigger the callback
     * @param callback Function to call
     */
    void ScheduleAt(uint32_t time, std::function<void()> callback) {
        scheduled_events_.push_back({time, std::move(callback)});
    }

    /**
     * @brief Schedule a function to be called after a delay
     * 
     * @param delay_ms Delay in milliseconds
     * @param callback Function to call
     */
    void ScheduleAfter(uint32_t delay_ms, std::function<void()> callback) {
        scheduled_events_.push_back(
            {current_time_ + delay_ms, std::move(callback)});
    }

    /**
     * @brief Get time provider function for injection
     * 
     * @return Function that returns the current virtual time
     */
    std::function<uint32_t()> GetTimeProvider() {
        return []() {
            return GetCurrentTime();
        };
    }

   private:
#ifdef LORAMESHER_BUILD_NATIVE
    /**
     * @brief Feeds the network's message deliveries into the RTOS event loop
     */
    class NetworkEventSource : public os::RTOSMock::VirtualEventSource {
       public:
        explicit NetworkEventSource(VirtualNetwork& network)
            : network_(network) {}

        std::optional<uint64_t> NextEventTime() override {
            std::optional<uint32_t> next = network_.NextDeliveryTime();
            if (!next) {
                return std::nullopt;
            }
            return *next;
        }

        void ProcessNextEvent(uint64_t /*now*/) override {
            network_.DeliverNextMessage();
        }

       private:
        VirtualNetwork& network_;
    };
#endif  // LORAMESHER_BUILD_NATIVE

    // Singleton instance for static access
    static VirtualTimeController* instance_;

    VirtualNetwork& network_;
    uint32_t current_time_;
#ifdef LORAMESHER_BUILD_NATIVE
    NetworkEventSource network_events_;
#endif

    /**
     * @brief Scheduled event structure
     */
    struct ScheduledEvent {
        uint32_t trigger_time;
        std::function<void()> callback;
    };

    std::vector<ScheduledEvent> scheduled_events_;

    /**
     * @brief Process any events that are due to run
     */
    void ProcessTimeDependentEvents() {
        auto it = scheduled_events_.begin();
        while (it != scheduled_events_.end()) {
            if (it->trigger_time <= current_time_) {
                it->callback();
                it = scheduled_events_.erase(it);
            } else {
                ++it;
            }
        }
    }
};

// Initialize static member
inline VirtualTimeController* VirtualTimeController::instance_ = nullptr;

/**
 * @brief Receiver of a powered-off node
 *
 * Installed with VirtualNetwork::ReplaceRadio() while a node is down: every
 * packet addressed to it is dropped as if its radio were off, and the node's
 * links stay configured for when it boots again.
 */
class PoweredOffReceiver : public IRadioReceiver {
   public:
    void ReceiveMessage(const std::vector<uint8_t>& /* data */,
                        float /* rssi */, float /* snr */) override {}

    bool CanReceive() const override { return false; }

    loramesher::radio::RadioState GetRadioState() const override {
        return loramesher::radio::RadioState::kSleep;
    }
};

/**
 * @brief Adapter class to connect MockRadio to VirtualNetwork
 */
class RadioToNetworkAdapter : public IRadioReceiver {
   public:
    RadioToNetworkAdapter(radio::test::MockRadio* radio,
                          VirtualNetwork& network, AddressType address,
                          radio::RadioLibRadio* radio_lib_instance)
        : radio_(radio), network_(network), address_(address) {

        // Set the RadioLibRadio instance on the MockRadio for instance-aware notifications
        radio_->SetRadioLibInstance(radio_lib_instance);
        LOG_DEBUG(
            "RadioToNetworkAdapter: Set RadioLibRadio instance %p on "
            "MockRadio %p",
            static_cast<void*>(radio_lib_instance), static_cast<void*>(radio_));

        // Set up original callback saving
        EXPECT_CALL(*radio_, setActionReceive(A<void (*)(void)>()))
            .WillRepeatedly(
                testing::DoAll(testing::SaveArg<0>(&original_callback_),
                               testing::Return(Result::Success())));

        // Set up packet data storage
        EXPECT_CALL(*radio_, getPacketLength())
            .WillRepeatedly(testing::Invoke([this]() -> size_t {
                std::lock_guard<std::mutex> lock(queue_mutex_);
                if (message_queue_.empty()) {
                    LOG_ERROR(
                        "MockRadio: getPacketLength() - No messages "
                        "in queue (queue empty)");
                    return 0;
                }
                size_t packet_size = message_queue_.front().data.size();
                LOG_DEBUG(
                    "MockRadio: getPacketLength() - Queue size: %zu, "
                    "packet size: %zu",
                    message_queue_.size(), packet_size);
                return packet_size;
            }));

        EXPECT_CALL(*radio_, getRSSI())
            .WillRepeatedly(testing::Invoke([this]() -> int8_t {
                std::lock_guard<std::mutex> lock(queue_mutex_);
                if (message_queue_.empty()) {
                    return -100;  // Default RSSI value when no message
                }
                return message_queue_.front().rssi;
            }));

        EXPECT_CALL(*radio_, getSNR())
            .WillRepeatedly(testing::Invoke([this]() -> int8_t {
                std::lock_guard<std::mutex> lock(queue_mutex_);
                if (message_queue_.empty()) {
                    return 0;  // Default SNR value when no message
                }
                return message_queue_.front().snr;
            }));

        EXPECT_CALL(*radio_, readData(testing::_, testing::_))
            .WillRepeatedly(
                testing::Invoke([this](uint8_t* data, size_t len) -> Result {
                    std::lock_guard<std::mutex> lock(queue_mutex_);
                    if (message_queue_.empty()) {
                        LOG_ERROR("MockRadio: readData() - No data received");
                        return Result(LoraMesherErrorCode::kHardwareError,
                                      "No data received");
                    }

                    auto current_message = message_queue_.front();
                    message_queue_.pop();
                    LOG_DEBUG(
                        "MockRadio: readData() - Consumed message, "
                        "queue size after pop: %zu",
                        message_queue_.size());

                    if (len < current_message.data.size()) {
                        LOG_ERROR(
                            "MockRadio: readData() - Buffer too small "
                            "for received message: "
                            "expected %zu, got %zu",
                            current_message.data.size(), len);
                        return Result(LoraMesherErrorCode::kBufferOverflow,
                                      "Buffer too small");
                    }

                    std::copy(current_message.data.begin(),
                              current_message.data.end(), data);
                    return Result::Success();
                }));
        EXPECT_CALL(*radio_, getTimeOnAir(testing::_))
            .WillRepeatedly(testing::Invoke([this](uint8_t length) -> uint32_t {
                // Use the stored radio configuration for ToA calculation
                return CalculateLoRaTimeOnAir(
                    length, radio_config_.getSpreadingFactor(),
                    static_cast<uint32_t>(radio_config_.getBandwidth() *
                                          1000),  // Convert kHz to Hz
                    radio_config_.getCodingRate(),
                    radio_config_.getPreambleLength(),
                    true,  // header enabled
                    radio_config_.getCRC());
            }));
        EXPECT_CALL(*radio_, ClearActionReceive())
            .WillRepeatedly(testing::Return(Result::Success()));
        EXPECT_CALL(*radio_, Sleep())
            .WillRepeatedly(testing::DoAll(
                testing::Invoke([this]() {
                    SetRadioState(loramesher::radio::RadioState::kSleep);
                }),
                testing::Return(Result::Success())));

        EXPECT_CALL(*radio_, StartReceive())
            .WillRepeatedly(testing::DoAll(
                testing::Invoke([this]() {
                    SetRadioState(loramesher::radio::RadioState::kReceive);
                }),
                testing::Return(Result::Success())));
        EXPECT_CALL(*radio_, Begin(testing::_))
            .WillRepeatedly(testing::DoAll(
                testing::Invoke([this](const RadioConfig&) {
                    SetRadioState(loramesher::radio::RadioState::kIdle);
                }),
                testing::Return(Result::Success())));

        EXPECT_CALL(*radio_, getReceiveActivity())
            .WillRepeatedly(
                testing::Invoke([this]() -> loramesher::radio::ReceiveActivity {
                    using loramesher::radio::ReceiveActivity;
                    if (!reports_receive_activity_) {
                        return ReceiveActivity::kUnsupported;
                    }
                    const bool delivered_now =
                        has_delivery_ &&
                        last_delivery_ms_ == network_.GetCurrentTime();
                    return network_.IsFrameArriving(address_, receive_since_ms_,
                                                    delivered_now)
                               ? ReceiveActivity::kFrame
                               : ReceiveActivity::kIdle;
                }));

        EXPECT_CALL(*radio_, getState())
            .WillRepeatedly(
                testing::Invoke([this]() -> loramesher::radio::RadioState {
                    return current_radio_state_;
                }));

        // Set up expectations for the mock radio
        EXPECT_CALL(*radio_, Send(testing::_, testing::_))
            .WillRepeatedly(testing::Invoke(
                [this, address](const uint8_t* data, size_t len) -> Result {
                    SetRadioState(loramesher::radio::RadioState::kTransmit);

                    // Convert data to vector for convenience
                    std::vector<uint8_t> packet(data, data + len);

                    // Transmit via the virtual network
                    network_.TransmitMessage(address, packet);

                    // After sending, reset the radio state
                    // to receive mode
                    SetRadioState(loramesher::radio::RadioState::kReceive);

                    return Result::Success();
                }));

        // A transmission that returns while the frame is in the air: the
        // network delivers the frame and, one time on air later, the
        // interrupt of its end
        EXPECT_CALL(*radio_, StartSend(testing::_, testing::_))
            .WillRepeatedly(testing::Invoke(
                [this, address](const uint8_t* data, size_t len) -> Result {
                    SetRadioState(loramesher::radio::RadioState::kTransmit);
                    transmit_done_flag_ = false;
                    std::vector<uint8_t> packet(data, data + len);
                    network_.TransmitMessage(address, packet, -65.0f, 8.0f,
                                             /*report_done=*/true);
                    return Result::Success();
                }));
        EXPECT_CALL(*radio_, SupportsStartSend())
            .WillRepeatedly(testing::Invoke(
                [this]() -> bool { return supports_start_send_.load(); }));
        EXPECT_CALL(*radio_, IsSendDone())
            .WillRepeatedly(testing::Invoke(
                [this]() -> bool { return transmit_done_flag_.load(); }));
        EXPECT_CALL(*radio_, FinishSend())
            .WillRepeatedly(testing::Invoke([this]() -> Result {
                transmit_done_flag_ = false;
                SetRadioState(loramesher::radio::RadioState::kIdle);
                return Result::Success();
            }));
        EXPECT_CALL(*radio_, setActionSent(testing::_))
            .WillRepeatedly(testing::Return(Result::Success()));
        EXPECT_CALL(*radio_, ClearActionSent())
            .WillRepeatedly(testing::Return(Result::Success()));
    }

    /**
     * @brief Lose the interrupt at the end of the frames sent from now on
     *
     * The frames still go on the air. Only StartSend() transmissions have
     * such an interrupt.
     *
     * @param lose True to lose it
     */
    void SetLoseTransmitDone(bool lose) { lose_transmit_done_ = lose; }

    /**
     * @brief Make the radio one that can only send with Send()
     *
     * Read by the protocol when it starts.
     *
     * @param supported False for a radio without the interrupt at the end
     *        of a frame
     */
    void SetSupportsStartSend(bool supported) {
        supports_start_send_ = supported;
    }

    /**
     * @brief The frame started with StartSend() has left the air
     */
    void TransmitDone() override {
        if (lose_transmit_done_.load()) {
            return;
        }
        transmit_done_flag_ = true;
        radio_->NotifyProcessingTask();
    }

    ~RadioToNetworkAdapter() override {
        // Clear callback to prevent calls during destruction
        original_callback_ = nullptr;

        // Clear message queue to prevent access after destruction
        {
            std::lock_guard<std::mutex> lock(queue_mutex_);
            while (!message_queue_.empty()) {
                message_queue_.pop();
            }
        }

        // Unregister from network unless another radio took over the address
        network_.UnregisterNode(address_, this);
    }

    /**
     * @brief Address this adapter transmits from
     */
    AddressType GetAddress() const { return address_; }

    void ReceiveMessage(const std::vector<uint8_t>& data, float rssi,
                        float snr) override {
        last_delivery_ms_ = network_.GetCurrentTime();
        has_delivery_ = true;
        // Queue the message to prevent race conditions with multiple simultaneous messages
        QueuedMessage msg;
        msg.data = data;
        msg.rssi = rssi;
        msg.snr = snr;
        {
            std::lock_guard<std::mutex> lock(queue_mutex_);
            message_queue_.push(msg);
        }

        // Use instance-aware notification instead of static ISR callback
        LOG_DEBUG(
            "RadioToNetworkAdapter: Notifying processing task via "
            "MockRadio");
        radio_->NotifyProcessingTask();
    }

    /**
         * @brief Check if the radio can currently receive messages
         * 
         * @return true if radio is in receive mode, false otherwise
         */
    bool CanReceive() const override {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        return current_radio_state_ ==
                   loramesher::radio::RadioState::kReceive &&
               message_queue_.empty();
    }

    /**
         * @brief Get current radio state for debugging
         * 
         * @return Current radio state
         */
    loramesher::radio::RadioState GetRadioState() const override {
        return current_radio_state_;
    }

    bool ListeningSince(uint32_t time_ms) const override {
        return current_radio_state_ ==
                   loramesher::radio::RadioState::kReceive &&
               receive_since_ms_ <= time_ms;
    }

    /**
     * @brief Make the radio answer, or not, whether a frame is arriving
     *
     * @param reports False for a radio that cannot tell
     */
    void SetReportsReceiveActivity(bool reports) {
        reports_receive_activity_ = reports;
    }

    /**
     * @brief Total time this radio has spent in receive mode, in ms
     */
    uint32_t GetReceiveTimeMs() const {
        uint32_t total = receive_total_ms_;
        if (current_radio_state_ == loramesher::radio::RadioState::kReceive) {
            total += network_.GetCurrentTime() - receive_since_ms_;
        }
        return total;
    }

    /**
     * @brief Set radio configuration for ToA calculations
     * 
     * @param config Radio configuration with LoRa parameters
     */
    void SetRadioConfig(const RadioConfig& config) { radio_config_ = config; }

   private:
    struct QueuedMessage {
        std::vector<uint8_t> data;
        float rssi;
        float snr;
    };

    /// Change the radio state, keeping the time spent in receive mode
    void SetRadioState(loramesher::radio::RadioState state) {
        const bool was_receiving =
            current_radio_state_ == loramesher::radio::RadioState::kReceive;
        const bool receives = state == loramesher::radio::RadioState::kReceive;
        const uint32_t now = network_.GetCurrentTime();
        if (was_receiving && !receives) {
            receive_total_ms_ += now - receive_since_ms_;
        } else if (!was_receiving && receives) {
            receive_since_ms_ = now;
        }
        current_radio_state_ = state;
    }

    radio::test::MockRadio* radio_;
    VirtualNetwork& network_;
    AddressType address_;
    std::queue<QueuedMessage> message_queue_;
    mutable std::mutex queue_mutex_;
    std::function<void()> original_callback_ = nullptr;  ///< Original callback
    std::atomic<loramesher::radio::RadioState> current_radio_state_{
        loramesher::radio::RadioState::kIdle};  ///< Track current radio state
    RadioConfig radio_config_;  ///< Radio configuration for ToA calculations
    /// Virtual time the radio last entered receive mode
    std::atomic<uint32_t> receive_since_ms_{0};
    /// Time in receive mode before receive_since_ms_
    std::atomic<uint32_t> receive_total_ms_{0};
    /// False for a radio that cannot tell whether a frame is arriving
    std::atomic<bool> reports_receive_activity_{true};
    /// Virtual time a frame was last handed to this radio
    std::atomic<uint32_t> last_delivery_ms_{0};
    std::atomic<bool> has_delivery_{false};  ///< last_delivery_ms_ is valid
    /// The interrupt flag of the end of a frame, as the radio holds it
    std::atomic<bool> transmit_done_flag_{false};
    /// Test switch: the interrupt of the end of a frame never comes
    std::atomic<bool> lose_transmit_done_{false};
    std::atomic<bool> supports_start_send_{true};
};

}  // namespace test
}  // namespace loramesher