// src/hardware/hardware_manager.hpp
#pragma once

#include <array>
#include <memory>

#include "config/system_config.hpp"
#include "hal.hpp"
#include "types/configurations/pin_configuration.hpp"
#include "types/configurations/radio_configuration.hpp"
#include "types/error_codes/result.hpp"
#include "types/hardware/i_hardware_manager.hpp"
#include "types/radio/message_pool.hpp"
#include "types/radio/radio.hpp"
#include "types/radio/radio_event.hpp"
#include "utils/duty_cycle_ledger.hpp"

namespace loramesher {
namespace hardware {

/**
 * @brief Hardware Abstraction Layer for LoraMesher
 * 
 * This class provides platform-specific initialization and management
 * of hardware resources required by LoraMesher. It manages both pin
 * and radio configurations along with the HAL interface initialization.
 */
class HardwareManager : public IHardwareManager {
   public:
    /**
     * @brief Construct a new Hardware Manager object
     * 
     * @param pin_config Pin configuration for the radio module
     * @param radio_config Radio configuration parameters
     * @param duty_cycle_config Window and limit of the duty cycle ledger
     */
    explicit HardwareManager(
        const PinConfig& pin_config = PinConfig::CreateDefault(),
        const RadioConfig& radio_config = RadioConfig::CreateDefaultSx1276(),
        const DutyCycleConfig& duty_cycle_config = DutyCycleConfig{});

    /**
     * @brief Destroy the Hardware Manager object
     */
    ~HardwareManager() = default;

    /**
     * @brief Initialize the HAL and hardware resources
     * 
     * @return Result Success if initialization was successful, error code otherwise
     */
    Result Initialize() override;

    /**
     * @brief Start the hardware operation
     * 
     * @return Result Success if start was successful
     */
    Result Start() override;

    /**
     * @brief Stop the hardware operation
     * 
     * @return Result Success if stop was successful
     */
    Result Stop() override;

    /**
     * @brief Start receiving messages
     * 
     * @return Result Success if receiving was started successfully
     * 
     */
    Result StartReceive();

    /**
     * @brief Get pointer to HAL interface
     *
     * @return IHal* Pointer to HAL interface
     */
    hal::IHal* getHal() override { return hal_.get(); }

    /**
     * @brief Get pointer to radio module interface
     * 
     * @return IRadio* Pointer to radio module interface
     */
    radio::IRadio* getRadio() { return radio_.get(); }

    /**
     * @brief Set callback for radio events
     * 
     * @param callback Function to call for each radio event
     * @return Result Success if callback was set successfully
     */
    Result setActionReceive(EventCallback callback) override;

    /**
     * @brief Send a message
     * 
     * @param message The message to send
     * @return Result Success if message was sent
     */
    Result SendMessage(const BaseMessage& message) override;

    /**
     * @brief Get time on air for a given length and configuration
     * 
     * @param length Length of the message in bytes
     * @return uint32_t Time on air in milliseconds
     */
    uint32_t getTimeOnAir(uint8_t length) override;

    uint32_t getFrameLatencyMs() override;

    void SetAcceptProtectedFrames(bool accept) override;

    radio::ProtectedFrameDrops GetProtectedFrameDrops() const override;

    /**
     * @brief Read the duty cycle ledger
     *
     * The ledger holds the time on air of every frame SendMessage() handed
     * to the radio successfully, computed from the radio configuration.
     *
     * @return DutyCycleStatus Airtime used in the sliding window and its
     *         share of the configured limit
     */
    DutyCycleStatus GetDutyCycleStatus() override;

    /**
     * @brief Time until a frame of @p length bytes fits the duty cycle limit
     *
     * @param length Frame length in bytes
     * @return 0 if the frame fits now, the wait in milliseconds otherwise,
     *         UINT32_MAX if the frame alone exceeds the budget of a window
     */
    uint32_t GetTimeUntilFrameAllowed(uint8_t length) override;

    /**
     * @brief Set the window and limit of the duty cycle ledger
     *
     * Clears the recorded airtime.
     *
     * @param config New window and limit
     * @return Result Success, or kInvalidParameter (ledger unchanged) when
     *         the settings are out of range
     */
    Result ConfigureDutyCycle(const DutyCycleConfig& config);

    /**
     * @brief Time on air of a frame with the current radio configuration
     *
     * Computed from the configuration alone, without reading the radio.
     *
     * @param length Frame length in bytes
     * @return uint32_t Time on air in microseconds, rounded up
     */
    uint32_t GetFrameAirtimeUs(uint8_t length) const;

    /**
     * @brief Check if HAL is initialized
     * 
     * @return bool True if HAL is initialized
     */
    bool IsInitialized() const { return is_initialized_; }

    /**
     * @brief Get the current pin configuration
     * 
     * @return const PinConfig& Reference to current pin configuration
     */
    const PinConfig& getPinConfig() const { return pin_config_; }

    /**
     * @brief Get the current radio configuration
     *
     * @return const RadioConfig& Reference to current radio configuration
     */
    const RadioConfig& getRadioConfig() const { return radio_config_; }

    uint8_t getSpreadingFactor() const override {
        return radio_config_.getSpreadingFactor();
    }

    float getBandwidth() const override { return radio_config_.getBandwidth(); }

    uint16_t getPreambleLength() const override {
        return radio_config_.getPreambleLength();
    }

    radio::ReceiveActivity GetReceiveActivity() override;

    /**
     * @brief Make the radio's event task able to feed the task watchdog
     *
     * Called before Initialize(), the radio is told when it is created.
     */
    void PrepareTaskWatchdog() override {
        task_watchdog_prepared_ = true;
        if (radio_) {
            radio_->PrepareTaskWatchdog();
        }
    }

    void SetTaskWatchdogEnabled(bool enabled) override {
        if (radio_) {
            radio_->SetTaskWatchdogEnabled(enabled);
        }
    }

    uint32_t GetRadioTaskLoopCount() const override {
        return radio_ ? radio_->GetEventTaskLoopCount() : 0;
    }

    bool IsRadioTaskWatched() const override {
        return radio_ && radio_->IsEventTaskWatched();
    }

    /**
     * @brief Update the pin configuration
     * 
     * @param pin_config New pin configuration
     * @return Result Success if update was successful, error code otherwise
     */
    Result setPinConfig(const PinConfig& pin_config);

    /**
     * @brief Set the current radio state
     * @param state Desired radio state
     * @return Result Success if state was changed successfully
     */
    Result setState(radio::RadioState state) override;

    /**
     * @brief Propagate local node address to the radio for log identification
     * @param address Local node address
     */
    void SetLocalAddress(AddressType address) override;

    void SetMessagePool(std::shared_ptr<MessagePool> pool) override;

    void SetInterruptDrivenTransmit(bool enabled) override {
        interrupt_driven_transmit_ = enabled;
    }

    bool SupportsInterruptDrivenTransmit() override {
        return radio_ && radio_->SupportsStartSend();
    }

    bool IsTransmitting() override {
        return radio_ && radio_->IsTransmitting();
    }

    uint32_t GetTransmitRemainingMs() override {
        return radio_ ? radio_->GetTransmitRemainingMs() : 0;
    }

    radio::TransmitStats GetTransmitStats() const override {
        return radio_ ? radio_->GetTransmitStats() : radio::TransmitStats{};
    }

    /**
     * @brief Update the radio configuration
     * 
     * @param radio_config New radio configuration
     * @return Result Success if update was successful, error code otherwise
     */
    Result updateRadioConfig(const RadioConfig& radio_config);

    // Delete copy constructor and assignment operator
    HardwareManager(const HardwareManager&) = delete;
    HardwareManager& operator=(const HardwareManager&) = delete;

    // The duty cycle ledger holds a mutex
    HardwareManager(HardwareManager&&) = delete;
    HardwareManager& operator=(HardwareManager&&) = delete;

   private:
    /**
     * @brief Initialize hal modules
     * 
     * @return Result Success if hal modules were initialized successfully, error code otherwise
     */
    Result InitializeHalModules();

    /**
     * @brief Initialize radio module
     * 
     * @return Result Success if radio module was initialized successfully, error code otherwise
     */
    Result InitializeRadioModule();

    /**
     * @brief Validate current configuration
     * 
     * @return Result Success if both pin and radio configurations are valid, error code otherwise
     */
    Result ValidateConfiguration() const;

    /**
     * @brief Starts the transmission of a message and returns while it is
     *        in the air
     *
     * @param message Message to send
     * @return Result Success if the transmission started
     */
    Result StartMessage(const BaseMessage& message);

    // Hardware components
    std::unique_ptr<hal::IHal> hal_;  ///< Pointer to HAL interface
    std::unique_ptr<radio::IRadio>
        radio_;  ///< Pointer to radio module interface

    // Configuration
    PinConfig pin_config_;      ///< Current pin configuration
    RadioConfig radio_config_;  ///< Current radio configuration

    // State
    bool is_initialized_ = false;  ///< Whether hardware is initialized
    bool is_running_ = false;      ///< Whether hardware is running
    /// Whether the radio's event task has to be able to feed the watchdog
    bool task_watchdog_prepared_ = false;
    AddressType local_address_{
        0};  ///< Pending address for radio initialization

    // Callback
    EventCallback event_callback_ = nullptr;  ///< Callback for radio events

    /// Pool of the node, nullptr while messages and events use the heap
    std::shared_ptr<MessagePool> message_pool_;
    /// True when SendMessage() returns while the frame is in the air
    bool interrupt_driven_transmit_ = false;

    /// Serialized frame handed to the radio
    std::array<uint8_t, BaseHeader::Size() + BaseMessage::kMaxPayloadSize>
        tx_buffer_{};

    /// Time on air of the frames this node sent, in a sliding window
    utils::DutyCycleLedger duty_cycle_ledger_;
};

}  // namespace hardware
}  // namespace loramesher