/**
 * @file slot_node.hpp
 * @brief Simulated node that runs a slotted step function compiled from Lean
 * on the virtual network
 *
 * Each node is a task of the fiber RTOS. Global slot t starts at
 * epoch + t * slot_ms of virtual time; the node boots at slot boot_slot and
 * its local slot is k = t - boot_slot. At the start of every local slot it
 * runs recv for the previous slot with the frame its radio decoded then,
 * delivers the returned handle to the application, and runs act with the
 * destinations of the messages its application creates in this slot. It
 * then puts the radio in RX or to sleep, or transmits guard_ms into the slot
 * (the radio is idle before and after the frame). The slot must hold the
 * guard and the time on air of the longest frame.
 *
 * The protocol is a traits type with Params, Header, State (Act/Recv as in
 * lean_c1.hpp), Encode/Decode of frames and CarriesPayload(header). A state
 * with FrozenResidue() (LSP) has the slot at which it froze recorded.
 */
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "lean_c1.hpp"
#include "utils/network_testing_impl.hpp"

namespace loramesher {
namespace lean_proto {

/// Slot timing of the simulation
struct SlotTiming {
    uint32_t slot_ms = 100;
    uint32_t guard_ms = 10;
    /// Virtual time of global slot 0
    uint64_t epoch_ms = 0;
};

/// A payload handed to the application
struct Delivery {
    uint64_t global_slot = 0;  ///< Slot in which the frame was decoded
    Bytes payload;
};

/// A transmission chosen by the step function
template <typename Header>
struct TransmissionOf {
    uint64_t global_slot = 0;
    Header header;
    Bytes payload;
};

/// A data frame decoded in global_slot, with its payload
struct DataReception {
    uint64_t global_slot = 0;
    Bytes payload;
};

/// The residue frozen by act in global_slot (protocols that freeze one)
struct FreezeEvent {
    uint64_t global_slot = 0;
    uint64_t residue = 0;
};

/// A neighbour entered the table from a frame decoded in global_slot
struct LearnEvent {
    uint64_t global_slot = 0;
    uint64_t neighbour = 0;
    uint64_t offset = 0;

    auto operator<=>(const LearnEvent&) const = default;
};

template <typename Protocol>
class SlotNode : public test::IRadioReceiver {
   public:
    using Params = typename Protocol::Params;
    using Header = typename Protocol::Header;
    using State = typename Protocol::State;
    using Transmission = TransmissionOf<Header>;

    /**
     * @param network Network the node's radio joins (registered as sleeping
     *        until it boots)
     * @param id Node ID known to the protocol; the network address is id + 1
     * @param params Protocol constants
     * @param timing Slot timing
     * @param boot_slot Global slot at which the node boots
     * @param radio_config Radio settings of the node
     */
    SlotNode(test::VirtualNetwork& network, uint32_t id, const Params& params,
             const SlotTiming& timing, uint64_t boot_slot,
             const RadioConfig& radio_config)
        : network_(network),
          id_(id),
          timing_(timing),
          boot_slot_(boot_slot),
          state_(id, params),
          task_name_(std::string(Protocol::kName) + "-node-" +
                     std::to_string(1000 + id)) {
        network_.RegisterNode(address(), this, radio_config);
    }

    ~SlotNode() override {
        Stop();
        network_.UnregisterNode(address(), this);
    }

    SlotNode(const SlotNode&) = delete;
    SlotNode& operator=(const SlotNode&) = delete;

    /// Queue an application message created at global slot @p global_slot
    void Inject(uint64_t global_slot, uint32_t destination, Bytes payload) {
        if (global_slot < boot_slot_) {
            throw std::invalid_argument(
                "message created before the node boots");
        }
        app_messages_[global_slot].push_back({destination, std::move(payload)});
    }

    /// Create the node's task
    void Start() {
        GetRTOS().CreateTask([this](void*) { Run(); }, task_name_.c_str(),
                             kTaskStackBytes, nullptr, 1, &task_);
    }

    /// Delete the node's task
    void Stop() {
        if (task_ != nullptr) {
            GetRTOS().DeleteTask(task_);
            task_ = nullptr;
        }
    }

    uint32_t id() const { return id_; }

    uint32_t address() const { return id_ + 1; }

    uint64_t boot_slot() const { return boot_slot_; }

    const std::vector<Delivery>& deliveries() const { return deliveries_; }

    const std::vector<Transmission>& transmissions() const {
        return transmissions_;
    }

    /// Radio action of every local slot run so far
    const std::vector<C1ActKind>& actions() const { return actions_; }

    /// Neighbours that entered the table (protocols with a table only)
    const std::vector<LearnEvent>& learns() const { return learns_; }

    /// Every data frame handed to recv, with its payload
    const std::vector<DataReception>& data_receptions() const {
        return data_receptions_;
    }

    /// When and which residue the state froze (protocols that freeze one)
    const std::optional<FreezeEvent>& freeze() const { return freeze_; }

    /// Frames handed to recv
    uint64_t frames_decoded() const { return frames_decoded_; }

    /// Frames decoded in a slot after the first one (should stay 0)
    uint64_t extra_frames() const { return extra_frames_; }

    void ReceiveMessage(const std::vector<uint8_t>& data, float /*rssi*/,
                        float /*snr*/) override {
        std::optional<std::pair<Header, Bytes>> frame = Protocol::Decode(data);
        if (!frame) {
            return;
        }
        if (decoded_) {
            ++extra_frames_;
            return;
        }
        decoded_ = std::move(frame);
    }

    bool CanReceive() const override {
        return radio_state_ == radio::RadioState::kReceive;
    }

    radio::RadioState GetRadioState() const override { return radio_state_; }

   private:
    static constexpr uint32_t kTaskStackBytes = 64 * 1024;

    struct PendingMessage {
        uint32_t destination;
        Bytes payload;
    };

    static uint64_t NowMs() { return GetRTOS().getTickCount(); }

    void WaitUntil(uint64_t time_ms) {
        const uint64_t now = NowMs();
        if (time_ms > now) {
            GetRTOS().delay(static_cast<uint32_t>(time_ms - now));
        }
    }

    void SetRadioState(radio::RadioState state) {
        radio_state_ = state;
        network_.NotifyRadioState(address(), state);
    }

    void Run() {
        for (uint64_t k = 0;; ++k) {
            WaitUntil(timing_.epoch_ms + (boot_slot_ + k) * timing_.slot_ms);
            RunSlot(k);
        }
    }

    /// Whether @p sender is in the neighbour table (protocols with a table)
    bool KnowsNeighbour(uint64_t sender) const {
        for (const auto& entry : state_.Neighbours()) {
            if (entry.id == sender) {
                return true;
            }
        }
        return false;
    }

    void ReceivePrevious(uint64_t k, uint64_t global_slot) {
        std::optional<Header> header;
        if (decoded_) {
            header = decoded_->first;
            ++frames_decoded_;
            if (Protocol::CarriesPayload(*header)) {
                data_receptions_.push_back({global_slot - 1, decoded_->second});
                payloads_[C1Handle{k - 1, 0}] = std::move(decoded_->second);
            }
        }
        decoded_.reset();

        std::optional<uint64_t> new_sender;
        if constexpr (Protocol::kLearnsNeighbours) {
            if (header && !KnowsNeighbour(header->sender)) {
                new_sender = header->sender;
            }
        }
        const std::optional<C1Handle> handle = state_.Recv(k - 1, header);
        if constexpr (Protocol::kLearnsNeighbours) {
            if (new_sender) {
                for (const auto& entry : state_.Neighbours()) {
                    if (entry.id == *new_sender) {
                        learns_.push_back(
                            {global_slot - 1, entry.id, entry.offset});
                    }
                }
            }
        }
        if (handle) {
            deliveries_.push_back({global_slot - 1, payloads_.at(*handle)});
        }
    }

    void RunSlot(uint64_t k) {
        const uint64_t global_slot = boot_slot_ + k;
        if (k > 0) {
            ReceivePrevious(k, global_slot);
        }

        std::vector<uint64_t> destinations;
        if (auto it = app_messages_.find(global_slot);
            it != app_messages_.end()) {
            for (size_t j = 0; j < it->second.size(); ++j) {
                destinations.push_back(it->second[j].destination);
                payloads_[C1Handle{k, j + 1}] =
                    std::move(it->second[j].payload);
            }
            app_messages_.erase(it);
        }

        const auto action = state_.Act(k, destinations);
        actions_.push_back(action.kind);
        if constexpr (requires(const State& s) { s.FrozenResidue(); }) {
            if (!freeze_) {
                if (const auto residue = state_.FrozenResidue()) {
                    freeze_ = FreezeEvent{global_slot, *residue};
                }
            }
        }
        switch (action.kind) {
            case C1ActKind::kSleep:
                SetRadioState(radio::RadioState::kSleep);
                break;
            case C1ActKind::kReceive:
                SetRadioState(radio::RadioState::kReceive);
                break;
            case C1ActKind::kTransmit: {
                SetRadioState(radio::RadioState::kIdle);
                const Bytes payload =
                    action.item ? payloads_.at(*action.item) : Bytes{};
                transmissions_.push_back({global_slot, action.header, payload});
                WaitUntil(timing_.epoch_ms + global_slot * timing_.slot_ms +
                          timing_.guard_ms);
                network_.TransmitMessage(
                    address(), Protocol::Encode(action.header, payload));
                // Applied by the network when the frame ends
                SetRadioState(radio::RadioState::kIdle);
                break;
            }
        }
    }

    test::VirtualNetwork& network_;
    const uint32_t id_;
    const SlotTiming timing_;
    const uint64_t boot_slot_;
    State state_;

    radio::RadioState radio_state_ = radio::RadioState::kSleep;
    std::optional<std::pair<Header, Bytes>> decoded_;
    uint64_t frames_decoded_ = 0;
    uint64_t extra_frames_ = 0;

    std::map<uint64_t, std::vector<PendingMessage>> app_messages_;
    std::map<C1Handle, Bytes> payloads_;
    std::vector<Delivery> deliveries_;
    std::vector<Transmission> transmissions_;
    std::vector<C1ActKind> actions_;
    std::vector<LearnEvent> learns_;
    std::vector<DataReception> data_receptions_;
    std::optional<FreezeEvent> freeze_;

    os::TaskHandle_t task_ = nullptr;
    std::string task_name_;
};

}  // namespace lean_proto
}  // namespace loramesher
