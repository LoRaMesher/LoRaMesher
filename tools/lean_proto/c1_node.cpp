/**
 * @file c1_node.cpp
 * @brief Simulated node running the Lean C1 step function
 */
#include "c1_node.hpp"

#include <stdexcept>
#include <utility>

namespace loramesher {
namespace lean_proto {

namespace {

constexpr uint32_t kTaskStackBytes = 64 * 1024;

void PutU16(Bytes& out, uint64_t value) {
    if (value > 0xFFFF) {
        throw std::out_of_range("C1 frame field does not fit 16 bits");
    }
    out.push_back(static_cast<uint8_t>(value >> 8));
    out.push_back(static_cast<uint8_t>(value));
}

uint64_t GetU16(const Bytes& in, size_t at) {
    return (uint64_t{in[at]} << 8) | in[at + 1];
}

uint64_t BaseTimeMs() {
    return GetRTOS().getTickCount();
}

}  // namespace

Bytes EncodeC1Frame(const C1Header& header, const Bytes& payload) {
    Bytes frame;
    frame.reserve(kC1HeaderBytes + payload.size());
    PutU16(frame, header.dst);
    PutU16(frame, header.src);
    frame.push_back(kC1FrameType);
    PutU16(frame, header.seq);
    PutU16(frame, header.age);
    frame.insert(frame.end(), payload.begin(), payload.end());
    return frame;
}

std::optional<std::pair<C1Header, Bytes>> DecodeC1Frame(const Bytes& frame) {
    if (frame.size() < kC1HeaderBytes || frame[4] != kC1FrameType) {
        return std::nullopt;
    }
    C1Header header{GetU16(frame, 0), GetU16(frame, 2), GetU16(frame, 5),
                    GetU16(frame, 7)};
    return std::make_pair(header,
                          Bytes(frame.begin() + kC1HeaderBytes, frame.end()));
}

C1Node::C1Node(test::VirtualNetwork& network, uint32_t id,
               const C1Params& params, const SlotTiming& timing,
               uint64_t boot_slot, const RadioConfig& radio_config)
    : network_(network),
      id_(id),
      timing_(timing),
      boot_slot_(boot_slot),
      state_(id, params),
      task_name_("c1-node-" + std::to_string(1000 + id)) {
    network_.RegisterNode(address(), this, radio_config);
}

C1Node::~C1Node() {
    Stop();
    network_.UnregisterNode(address(), this);
}

void C1Node::Inject(uint64_t global_slot, uint32_t destination, Bytes payload) {
    if (global_slot < boot_slot_) {
        throw std::invalid_argument("message created before the node boots");
    }
    app_messages_[global_slot].push_back({destination, std::move(payload)});
}

void C1Node::Start() {
    GetRTOS().CreateTask([this](void*) { Run(); }, task_name_.c_str(),
                         kTaskStackBytes, nullptr, 1, &task_);
}

void C1Node::Stop() {
    if (task_ != nullptr) {
        GetRTOS().DeleteTask(task_);
        task_ = nullptr;
    }
}

void C1Node::WaitUntil(uint64_t time_ms) {
    const uint64_t now = BaseTimeMs();
    if (time_ms > now) {
        GetRTOS().delay(static_cast<uint32_t>(time_ms - now));
    }
}

void C1Node::SetRadioState(radio::RadioState state) {
    radio_state_ = state;
    network_.NotifyRadioState(address(), state);
}

void C1Node::Run() {
    for (uint64_t k = 0;; ++k) {
        WaitUntil(timing_.epoch_ms + (boot_slot_ + k) * timing_.slot_ms);
        RunSlot(k);
    }
}

void C1Node::RunSlot(uint64_t k) {
    const uint64_t global_slot = boot_slot_ + k;

    if (k > 0) {
        std::optional<C1Header> header;
        if (decoded_) {
            header = decoded_->first;
            payloads_[C1Handle{k - 1, 0}] = std::move(decoded_->second);
        }
        decoded_.reset();
        if (std::optional<C1Handle> handle = state_.Recv(k - 1, header)) {
            deliveries_.push_back({global_slot - 1, payloads_.at(*handle)});
        }
    }

    std::vector<uint64_t> destinations;
    if (auto it = app_messages_.find(global_slot); it != app_messages_.end()) {
        for (size_t j = 0; j < it->second.size(); ++j) {
            destinations.push_back(it->second[j].destination);
            payloads_[C1Handle{k, j + 1}] = std::move(it->second[j].payload);
        }
        app_messages_.erase(it);
    }

    const C1Action action = state_.Act(k, destinations);
    switch (action.kind) {
        case C1ActKind::kSleep:
            SetRadioState(radio::RadioState::kSleep);
            break;
        case C1ActKind::kReceive:
            SetRadioState(radio::RadioState::kReceive);
            break;
        case C1ActKind::kTransmit: {
            SetRadioState(radio::RadioState::kIdle);
            const Bytes& payload =
                action.item ? payloads_.at(*action.item) : Bytes{};
            transmissions_.push_back({global_slot, action.header, payload});
            WaitUntil(timing_.epoch_ms + global_slot * timing_.slot_ms +
                      timing_.guard_ms);
            network_.TransmitMessage(address(),
                                     EncodeC1Frame(action.header, payload));
            // Applied by the network when the frame ends
            SetRadioState(radio::RadioState::kReceive);
            break;
        }
    }
}

void C1Node::ReceiveMessage(const std::vector<uint8_t>& data, float /*rssi*/,
                            float /*snr*/) {
    std::optional<std::pair<C1Header, Bytes>> frame = DecodeC1Frame(data);
    if (!frame) {
        return;
    }
    if (decoded_) {
        ++extra_frames_;
        return;
    }
    decoded_ = std::move(frame);
}

bool C1Node::CanReceive() const {
    return radio_state_ == radio::RadioState::kReceive;
}

}  // namespace lean_proto
}  // namespace loramesher
