// src/types/radio/radio.hpp
#pragma once

#include <functional>
#include <vector>

#include "radio_event.hpp"
#include "radio_state.hpp"
#include "types/configurations/radio_configuration.hpp"
#include "types/error_codes/result.hpp"
#include "types/messages/base_header.hpp"

namespace loramesher {
namespace radio {

/**
 * @brief Interface for radio implementations
 * 
 * This interface defines the standard operations that any radio implementation
 * must support. It provides methods for configuration, transmission, reception,
 * and status monitoring of radio modules.
 */
class IRadio {
   public:
    /** @brief Virtual destructor */
    virtual ~IRadio() = default;

    //////////////////
    // Core Operations
    //////////////////

    /**
     * @brief Configure the radio with all parameters at once
     * 
     * @param config Complete radio configuration
     * @return Result Success if configuration was successful
     */
    virtual Result Configure(const RadioConfig& config) = 0;

    /**
   * @brief Initialize the radio module
   * @param config Initial configuration parameters
   * @return true if initialization was successful, false otherwise
   */
    virtual Result Begin(const RadioConfig& config) = 0;

    /**
     * @brief Send data over the radio
     * 
     * @param data Pointer to data buffer to transmit
     * @param len Length of data in bytes
     * @return Result Success if transmission started successfully
     */
    virtual Result Send(const uint8_t* data, size_t len) = 0;

    /**
     * @brief Start the radio in receive mode
     * 
     * @return Result Success if receive mode was started successfully
     */
    virtual Result StartReceive() = 0;

    /**
     * @brief Put the radio into sleep mode
     * 
     * @return Result Success if sleep mode was entered successfully
     */
    virtual Result Sleep() = 0;

    virtual Result Standby() { return Result::Success(); }

    ///////////////////////
    // Parameter Configuration
    ///////////////////////

    /**
     * @brief Set the radio frequency
     * 
     * @param frequency Frequency in MHz
     * @return Result Success if frequency was set successfully
     */
    virtual Result setFrequency(float frequency) = 0;

    /**
     * @brief Set the spreading factor
     * 
     * @param sf Spreading factor (6-12)
     * @return Result Success if spreading factor was set successfully
     */
    virtual Result setSpreadingFactor(uint8_t sf) = 0;

    /**
     * @brief Set the signal bandwidth
     * 
     * @param bandwidth Bandwidth in kHz
     * @return Result Success if bandwidth was set successfully
     */
    virtual Result setBandwidth(float bandwidth) = 0;

    /**
     * @brief Set the coding rate
     * 
     * @param codingRate Coding rate (5-8, representing 4/5 to 4/8)
     * @return Result Success if coding rate was set successfully
     */
    virtual Result setCodingRate(uint8_t codingRate) = 0;

    /**
     * @brief Set the transmission power
     * 
     * @param power Output power in dBm
     * @return Result Success if power was set successfully
     */
    virtual Result setPower(int8_t power) = 0;

    /**
     * @brief Set the sync word
     * 
     * @param syncWord Sync word value
     * @return Result Success if sync word was set successfully
     */
    virtual Result setSyncWord(uint8_t syncWord) = 0;

    /**
     * @brief Enable or disable CRC checking
     * 
     * @param enable True to enable CRC, false to disable
     * @return Result Success if CRC setting was changed successfully
     */
    virtual Result setCRC(bool enable) = 0;

    /**
     * @brief Set the preamble length
     *
     * @param length Preamble length in symbols
     * @return Result Success if preamble length was set successfully
     */
    virtual Result setPreambleLength(uint16_t length) = 0;

    /**
     * @brief Set the OCP (over-current protection) limit
     *
     * @param current_limit_ma Current limit in mA
     * @return Result Success if current limit was set successfully
     */
    virtual Result setCurrentLimit(float current_limit_ma) {
        (void)current_limit_ma;
        return Result::Success();
    }

    /**
     * @brief Set the local node address for task identification in logs
     *
     * @param address Local node address
     */
    virtual void SetLocalAddress(AddressType address) { (void)address; }

    /**
     * @brief Make the radio's event task able to feed the task watchdog
     *
     * From this call on the event task wakes at regular intervals, also
     * when no interrupt arrives. Called before the radio starts to receive.
     * A radio without an event task ignores the call.
     */
    virtual void PrepareTaskWatchdog() {}

    /**
     * @brief Put the radio's event task under the task watchdog, or take it
     * out
     *
     * Takes effect at the event task's next loop pass. A radio without an
     * event task ignores the call.
     *
     * @param enabled Whether the event task is to be watched
     */
    virtual void SetTaskWatchdogEnabled(bool enabled) { (void)enabled; }

    /**
     * @brief Loop passes of the radio's event task so far
     *
     * @return uint32_t Count that wraps at 2^32, 0 for a radio without an
     *         event task
     */
    virtual uint32_t GetEventTaskLoopCount() const { return 0; }

    /**
     * @brief Whether the event task was under the task watchdog at its last
     * loop pass
     */
    virtual bool IsEventTaskWatched() const { return false; }

    /**
   * @brief Sets the callback function for packet reception
   * 
   * @param callback Function pointer to the callback that will be executed when a packet is received.
   * @warning Only used by the low level library. Do not use it in upper layers.
   * @return true If the callback was set successfully
   * @return false If there was an error setting the callback
   */
    virtual Result setActionReceive(void (*callback)(void)) = 0;

    /**
     * @brief Set the action to receive data
     * 
     * @param callback Function to call when data is received
     * @return Result Success if action was set successfully
     */
    virtual Result setActionReceive(
        std::function<void(std::unique_ptr<RadioEvent>)> callback) = 0;

    /**
     * @brief Clear the action receive. At this moment receiving will be disabled
     * 
     * @return Result Success if clearing action receive is successfully
     */
    virtual Result ClearActionReceive() = 0;

    ///////////////////////
    // Radio Status
    ///////////////////////

    /**
     * @brief Get the current RSSI value
     * 
     * @return float RSSI in dBm
     */
    virtual float getRSSI() = 0;

    /**
     * @brief Get the current SNR value
     *
     * @return float SNR in dB
     */
    virtual float getSNR() = 0;

    /**
     * @brief Get the last packet's RSSI
     *
     * @return float Last packet RSSI in dBm
     */
    virtual float getLastPacketRSSI() = 0;

    /**
     * @brief Get the last packet's SNR
     *
     * @return float Last packet SNR in dB
     */
    virtual float getLastPacketSNR() = 0;

    /**
     * @brief Check if the radio is currently transmitting
     * 
     * @return bool True if radio is transmitting
     */
    virtual bool IsTransmitting() = 0;

    /**
     * @brief Get the current radio frequency
     * 
     * @return float Current frequency in MHz
     */
    virtual float getFrequency() = 0;

    /**
     * @brief Get the current spreading factor
     * 
     * @return uint8_t Current spreading factor
     */
    virtual uint8_t getSpreadingFactor() = 0;

    /**
     * @brief Get the current signal bandwidth
     * 
     * @return float Current bandwidth in kHz
     */
    virtual float getBandwidth() = 0;

    /**
     * @brief Get the current coding rate
     * 
     * @return uint8_t Current coding rate
     */
    virtual uint8_t getCodingRate() = 0;

    /**
     * @brief Get the current transmission power
     * 
     * @return uint8_t Current output power in dBm
     */
    virtual uint8_t getPower() = 0;

    /**
     * @brief Get the length of the received packet
     * 
     * @return uint8_t Length of the received packet
     */
    virtual uint8_t getPacketLength() = 0;

    /**
     * @brief Get the time on air for a given length and configuration
     * 
     * @param length Length of the packet in bytes
     * @return uint32_t Time on air in milliseconds
     */
    virtual uint32_t getTimeOnAir(uint8_t length) = 0;

    /**
     * @brief Read the received data from the radio
     * 
     * @param data Buffer to store received data
     * @param len Length of data to read
     * @return Result Success if data was read successfully
     */
    virtual Result readData(uint8_t* data, size_t len) = 0;

    ///////////////////////
    // Event Handling
    ///////////////////////

    /**
     * @brief Set the current radio state
     * 
     * @param state Desired radio state
     * @return Result Success if state was changed successfully
     */
    virtual Result setState(RadioState state) = 0;

    /**
     * @brief Get the current radio state
     * 
     * @return RadioState Current state of the radio
     */
    virtual RadioState getState() = 0;
};

}  // namespace radio
}  // namespace loramesher