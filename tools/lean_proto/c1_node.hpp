/**
 * @file c1_node.hpp
 * @brief Simulated node that runs the Lean C1 step function on the virtual
 * network
 *
 * Each node is a task of the fiber RTOS. Global slot t starts at
 * epoch + t * slot_ms of virtual time; the node boots at slot boot_slot and
 * its local slot is k = t - boot_slot. At the start of every local slot it
 * runs recv for the previous slot with the frame its radio decoded then,
 * delivers the returned handle to the application, and runs act with the
 * destinations of the messages its application creates in this slot. A
 * transmission starts guard_ms into the slot; the slot must hold the guard
 * and the time on air of the longest frame.
 */
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "lean_c1.hpp"
#include "utils/network_testing_impl.hpp"

namespace loramesher {
namespace lean_proto {

/// Message type byte of C1 data frames (data range 0x1x of the accounting)
constexpr uint8_t kC1FrameType = 0x1C;
/// Header bytes of a C1 frame: dst, src, type, seq, age
constexpr size_t kC1HeaderBytes = 9;

/// Slot timing of the simulation
struct SlotTiming {
    uint32_t slot_ms = 100;
    uint32_t guard_ms = 10;
    /// Virtual time of global slot 0
    uint64_t epoch_ms = 0;
};

/// Frame bytes of a C1 header and payload
Bytes EncodeC1Frame(const C1Header& header, const Bytes& payload);
/// Header and payload of a C1 frame, std::nullopt if it is not one
std::optional<std::pair<C1Header, Bytes>> DecodeC1Frame(const Bytes& frame);

/// A payload handed to the application
struct Delivery {
    uint64_t global_slot = 0;  ///< Slot in which the frame was decoded
    Bytes payload;
};

/// A transmission chosen by the step function
struct Transmission {
    uint64_t global_slot = 0;
    C1Header header;
    Bytes payload;
};

class C1Node : public test::IRadioReceiver {
   public:
    /**
     * @param network Network the node's radio joins (registered as sleeping
     *        until it boots)
     * @param id Node ID known to the protocol; the network address is id + 1
     * @param params C1 constants
     * @param timing Slot timing
     * @param boot_slot Global slot at which the node boots
     * @param radio_config Radio settings of the node
     */
    C1Node(test::VirtualNetwork& network, uint32_t id, const C1Params& params,
           const SlotTiming& timing, uint64_t boot_slot,
           const RadioConfig& radio_config);
    ~C1Node() override;

    C1Node(const C1Node&) = delete;
    C1Node& operator=(const C1Node&) = delete;

    /// Queue an application message created at global slot @p global_slot
    void Inject(uint64_t global_slot, uint32_t destination, Bytes payload);

    /// Create the node's task
    void Start();
    /// Delete the node's task
    void Stop();

    uint32_t id() const { return id_; }

    uint32_t address() const { return id_ + 1; }

    uint64_t boot_slot() const { return boot_slot_; }

    const std::vector<Delivery>& deliveries() const { return deliveries_; }

    const std::vector<Transmission>& transmissions() const {
        return transmissions_;
    }

    /// Frames decoded in a slot after the first one (should stay 0)
    uint64_t extra_frames() const { return extra_frames_; }

    void ReceiveMessage(const std::vector<uint8_t>& data, float rssi,
                        float snr) override;
    bool CanReceive() const override;

    radio::RadioState GetRadioState() const override { return radio_state_; }

   private:
    struct PendingMessage {
        uint32_t destination;
        Bytes payload;
    };

    void Run();
    void RunSlot(uint64_t k);
    void WaitUntil(uint64_t time_ms);
    void SetRadioState(radio::RadioState state);

    test::VirtualNetwork& network_;
    const uint32_t id_;
    const SlotTiming timing_;
    const uint64_t boot_slot_;
    C1State state_;

    radio::RadioState radio_state_ = radio::RadioState::kSleep;
    std::optional<std::pair<C1Header, Bytes>> decoded_;
    uint64_t extra_frames_ = 0;

    std::map<uint64_t, std::vector<PendingMessage>> app_messages_;
    std::map<C1Handle, Bytes> payloads_;
    std::vector<Delivery> deliveries_;
    std::vector<Transmission> transmissions_;

    os::TaskHandle_t task_ = nullptr;
    std::string task_name_;
};

}  // namespace lean_proto
}  // namespace loramesher
