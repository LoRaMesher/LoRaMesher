// src/hardware/hardware_manager.cpp
#include "hardware_manager.hpp"

#include <stdexcept>

#include "hal_factory.hpp"
#include "os/os_port.hpp"
#include "radiolib/radiolib_radio.hpp"
#include "utils/logger.hpp"
#include "utils/lora_airtime.hpp"

namespace loramesher {
namespace hardware {

HardwareManager::HardwareManager(const PinConfig& pin_config,
                                 const RadioConfig& radio_config,
                                 const DutyCycleConfig& duty_cycle_config)
    : duty_cycle_ledger_(duty_cycle_config) {
    pin_config_ = pin_config;
    radio_config_ = radio_config;
}

Result HardwareManager::Initialize() {
    if (is_initialized_) {
        return Result::Success();
    }

    Result result = InitializeHalModules();
    if (!result) {
        return result;
    }

    // Create radio module
    result = InitializeRadioModule();
    if (!result) {
        return result;
    }

    is_initialized_ = true;
    return Result::Success();
}

Result HardwareManager::Start() {
    if (!is_initialized_) {
        return Result(LoraMesherErrorCode::kNotInitialized,
                      "Hardware not initialized");
    }

    if (is_running_) {
        return Result::Success();
    }

    LOG_INFO("Starting hardware");

    Result result = radio_->Begin(radio_config_);
    if (!result) {
        return result;
    }

    result = StartReceive();
    if (!result) {
        return result;
    }

    is_running_ = true;
    return Result::Success();
}

Result HardwareManager::StartReceive() {
    if (!is_initialized_) {
        return Result::Error(LoraMesherErrorCode::kNotInitialized);
    }

    Result result = radio_->StartReceive();
    if (!result) {
        return result;
    }

    return Result::Success();
}

Result HardwareManager::Stop() {
    if (!is_initialized_) {
        return Result::Error(LoraMesherErrorCode::kNotInitialized);
    }

    if (!is_running_) {
        return Result::Success();
    }

    LOG_INFO("Stopping hardware");

    Result result = radio_->Sleep();
    if (!result) {
        return result;
    }

    is_running_ = false;
    return Result::Success();
}

Result HardwareManager::setActionReceive(EventCallback callback) {
    if (!is_initialized_) {
        return Result(LoraMesherErrorCode::kNotInitialized,
                      "Hardware not initialized");
    }

    Result result = radio_->setActionReceive(callback);
    if (!result) {
        return result;
    }

    event_callback_ = callback;
    return Result::Success();
}

Result HardwareManager::SendMessage(const BaseMessage& message) {
    if (!is_running_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Hardware not running");
    }

    if (interrupt_driven_transmit_) {
        return StartMessage(message);
    }

    // The addresses of a frame with an authentication tag are encrypted.
    // The protocol writes the line of such a frame from the plain fields.
    if (!message_type::IsProtectedType(
            static_cast<uint8_t>(message.GetHeader().GetType()))) {
        LOG_INFO("PKT_TX dst=0x%04X src=0x%04X type=0x%02X size=%u",
                 message.GetHeader().GetDestination(),
                 message.GetHeader().GetSource(),
                 static_cast<unsigned>(message.GetHeader().GetType()),
                 static_cast<unsigned>(message.GetTotalSize()));
    }

    const size_t frame_size = message.SerializeInto(tx_buffer_);
    if (frame_size == 0) {
        return Result(LoraMesherErrorCode::kSerializationError,
                      "Serialization error when sending a message");
    }

    const uint32_t send_time_ms = GetRTOS().getTickCount();
    Result result = radio_->Send(tx_buffer_.data(), frame_size);
    if (!result) {
        return result;
    }

    duty_cycle_ledger_.Record(
        send_time_ms,
        GetFrameAirtimeUs(static_cast<uint8_t>(message.GetTotalSize())));

    if (event_callback_) {
        // With a pool the event carries no copy of the frame
        radio::RadioEventPtr event =
            message_pool_
                ? message_pool_->MakeEvent(radio::RadioEventType::kTransmitted)
                : radio::CreateTransmittedEvent(NewHeapMessage(message));
        if (event) {
            event_callback_(std::move(event));
        }
    }

    return Result::Success();
}

Result HardwareManager::StartMessage(const BaseMessage& message) {
    const size_t frame_size = message.SerializeInto(tx_buffer_);
    if (frame_size == 0) {
        return Result(LoraMesherErrorCode::kSerializationError,
                      "Serialization error when sending a message");
    }

    const uint32_t send_time_ms = GetRTOS().getTickCount();
    Result result = radio_->StartSend(tx_buffer_.data(), frame_size);

    if (!result) {
        return result;
    }

    // The line is written with the frame already in the air, so writing it
    // does not delay the start. The protocol writes the line of a frame
    // with an authentication tag, whose addresses are encrypted.
    if (!message_type::IsProtectedType(
            static_cast<uint8_t>(message.GetHeader().GetType()))) {
        LOG_INFO("PKT_TX dst=0x%04X src=0x%04X type=0x%02X size=%u",
                 message.GetHeader().GetDestination(),
                 message.GetHeader().GetSource(),
                 static_cast<unsigned>(message.GetHeader().GetType()),
                 static_cast<unsigned>(message.GetTotalSize()));
    }

    duty_cycle_ledger_.Record(
        send_time_ms,
        GetFrameAirtimeUs(static_cast<uint8_t>(message.GetTotalSize())));

    // The radio delivers the event of the end of the frame
    return Result::Success();
}

uint32_t HardwareManager::getTimeOnAir(uint8_t length) {
    if (!is_initialized_) {
        return 0;
    }

    return radio_->getTimeOnAir(length);
}

uint32_t HardwareManager::getFrameLatencyMs() {
    if (!is_initialized_) {
        return 0;
    }

    return radio_->getFrameLatencyMs();
}

uint32_t HardwareManager::GetFrameAirtimeUs(uint8_t length) const {
    return airtime::CalculateTimeOnAirUs(
        radio_config_.getSpreadingFactor(), radio_config_.getBandwidth(),
        radio_config_.getCodingRate(), length,
        radio_config_.getPreambleLength(), radio_config_.getCRC(),
        /*explicit_header=*/true,
        airtime::ShouldEnableLdro(radio_config_.getSpreadingFactor(),
                                  radio_config_.getBandwidth()));
}

DutyCycleStatus HardwareManager::GetDutyCycleStatus() {
    const uint64_t airtime_us =
        duty_cycle_ledger_.GetAirtimeUs(GetRTOS().getTickCount());
    const uint64_t budget_us = duty_cycle_ledger_.GetBudgetUs();

    DutyCycleStatus status;
    status.airtime_ms = static_cast<uint32_t>((airtime_us + 999u) / 1000u);
    status.budget_ms = static_cast<uint32_t>(budget_us / 1000u);
    status.window_ms = duty_cycle_ledger_.GetWindowMs();
    status.limit =
        static_cast<float>(duty_cycle_ledger_.GetLimitPpm()) / 1000000.0f;
    status.duty_cycle =
        static_cast<float>(static_cast<double>(airtime_us) /
                           (static_cast<double>(status.window_ms) * 1000.0));
    status.usage = static_cast<float>(static_cast<double>(airtime_us) /
                                      static_cast<double>(budget_us));
    status.frames = duty_cycle_ledger_.GetRecordedFrames();
    return status;
}

uint32_t HardwareManager::GetTimeUntilFrameAllowed(uint8_t length) {
    return duty_cycle_ledger_.GetTimeUntilAvailableMs(
        GetRTOS().getTickCount(), GetFrameAirtimeUs(length));
}

Result HardwareManager::ConfigureDutyCycle(const DutyCycleConfig& config) {
    if (!duty_cycle_ledger_.Configure(config)) {
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "Duty cycle window or limit out of range");
    }
    return Result::Success();
}

void HardwareManager::SetAcceptProtectedFrames(bool accept) {
    if (radio_) {
        radio_->SetAcceptProtectedFrames(accept);
    }
}

radio::ProtectedFrameDrops HardwareManager::GetProtectedFrameDrops() const {
    return radio_ ? radio_->GetProtectedFrameDrops()
                  : radio::ProtectedFrameDrops{};
}

Result HardwareManager::setPinConfig(const PinConfig& pin_config) {
    if (!pin_config.IsValid()) {
        return Result::Error(LoraMesherErrorCode::kInvalidParameter);
    }

    pin_config_ = pin_config;
    return Result::Success();
}

Result HardwareManager::setState(radio::RadioState state) {
    if (!is_initialized_) {
        return Result(LoraMesherErrorCode::kNotInitialized,
                      "Hardware not initialized");
    }

    Result result = radio_->setState(state);
    if (!result) {
        return result;
    }

    return Result::Success();
}

Result HardwareManager::updateRadioConfig(const RadioConfig& radio_config) {
    if (!radio_config.IsValid()) {
        return Result::Error(LoraMesherErrorCode::kInvalidParameter);
    }

    radio_config_ = radio_config;
    return Result::Success();
}

Result HardwareManager::InitializeHalModules() {
    // Create HAL module
    hal_ = hal::HalFactory::createHal(pin_config_);
    if (!hal_) {
        return Result(LoraMesherErrorCode::kHardwareError,
                      "Failed to create HAL module");
    }

    return Result::Success();
}

Result HardwareManager::InitializeRadioModule() {
    // Create radio module
    radio_ = radio::CreateRadio(pin_config_.getNss(), pin_config_.getDio0(),
                                pin_config_.getReset(), pin_config_.getDio1(),
                                hal_->getSPI());
    if (!radio_) {
        return Result(LoraMesherErrorCode::kHardwareError,
                      "Failed to create radio module");
    }

    if (local_address_ != 0)
        radio_->SetLocalAddress(local_address_);
    radio_->SetMessagePool(message_pool_);

    Result result = radio_->Configure(radio_config_);
    if (!result) {
        return result;
    }

    return Result::Success();
}

void HardwareManager::SetLocalAddress(AddressType address) {
    local_address_ = address;
    if (radio_)
        radio_->SetLocalAddress(address);
}

void HardwareManager::SetMessagePool(std::shared_ptr<MessagePool> pool) {
    message_pool_ = pool;
    if (radio_) {
        radio_->SetMessagePool(std::move(pool));
    }
}

Result HardwareManager::ValidateConfiguration() const {
    if (!pin_config_.IsValid()) {
        return Result::Error(LoraMesherErrorCode::kInvalidParameter);
    }

    if (!radio_config_.IsValid()) {
        return Result::Error(LoraMesherErrorCode::kInvalidParameter);
    }

    return Result::Success();
}

}  // namespace hardware
}  // namespace loramesher