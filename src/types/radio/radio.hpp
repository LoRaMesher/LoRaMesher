// src/types/radio/radio.hpp
#pragma once

#include <functional>
#include <memory>
#include <vector>

#include "radio_event.hpp"
#include "radio_state.hpp"
#include "types/configurations/radio_configuration.hpp"
#include "types/error_codes/result.hpp"
#include "types/messages/base_header.hpp"

namespace loramesher {

class MessagePool;

namespace radio {

/**
 * @brief Frames a radio dropped before they reached the protocol, by the
 * protected bit of their type byte
 */
struct ProtectedFrameDrops {
    /// Protected frames dropped while such frames are not accepted
    uint32_t refused = 0;
    /// Protected frames of a wrong length or with a reserved bit, dropped
    /// while such frames are accepted
    uint32_t malformed = 0;
    /// Frames of a type reserved for a later release
    /// (message_type::IsReservedBulkType), plain or with a tag. They are
    /// not part of the two counts above.
    uint32_t reserved_type = 0;
};

/**
 * @brief Counters of the transmissions started with IRadio::StartSend()
 */
struct TransmitStats {
    uint32_t started = 0;    ///< Transmissions started
    uint32_t completed = 0;  ///< Ended by the interrupt of the radio
    uint32_t timed_out = 0;  ///< Ended by the timeout, no interrupt came
};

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
     * @brief Give the radio the pool its received frames and events come from
     *
     * A radio without a pool takes them from the heap.
     *
     * @param pool Pool of the node, nullptr to use the heap
     */
    virtual void SetMessagePool(std::shared_ptr<MessagePool> pool) {
        (void)pool;
    }

    /**
     * @brief Start a transmission and return while the frame is in the air
     *
     * The frame is copied to the radio before the call returns. The end of
     * the transmission is reported later: a radio module raises the action
     * set with setActionSent(), a complete radio delivers a kTransmitted
     * event to its event callback, or a kTransmittedTimeout event when the
     * interrupt of the radio did not come in time.
     *
     * @param data Frame to send
     * @param len Length of the frame in bytes
     * @return Result Success when the transmission started, kBusyError while
     *         another one is in the air, kNotImplemented for a radio that
     *         can only send with Send()
     */
    virtual Result StartSend(const uint8_t* data, size_t len) {
        (void)data;
        (void)len;
        return Result::Error(LoraMesherErrorCode::kNotImplemented);
    }

    /**
     * @brief Whether the radio can send with StartSend() and report the end
     *        of the frame with an interrupt
     *
     * False for a radio that can only send with Send(), and for a radio
     * module whose interrupt line is not connected.
     *
     * @return bool True if StartSend() can be used
     */
    virtual bool SupportsStartSend() { return false; }

    /**
     * @brief Whether the frame started with StartSend() has left the radio
     *
     * Reads the interrupt flags of the radio.
     *
     * @return bool True if the radio reports the end of the frame, or
     *         cannot tell
     */
    virtual bool IsSendDone() { return true; }

    /**
     * @brief Leave the transmit mode after a transmission started with
     *        StartSend()
     *
     * Clears the interrupt flags of the radio and puts it in standby.
     *
     * @return Result Success if the radio is in standby
     */
    virtual Result FinishSend() { return Result::Success(); }

    /**
     * @brief Set the function the radio module calls from its interrupt when
     *        a frame has left
     *
     * @param callback Interrupt handler
     * @return Result Success if the action was set
     */
    virtual Result setActionSent(void (*callback)(void)) {
        (void)callback;
        return Result::Success();
    }

    /**
     * @brief Remove the action set with setActionSent()
     *
     * @return Result Success if the action was removed
     */
    virtual Result ClearActionSent() { return Result::Success(); }

    /**
     * @brief Time until the frame started with StartSend() has left the air
     *
     * From the time on air of the frame, not from the radio.
     *
     * @return uint32_t Milliseconds left, 0 with no frame in the air or
     *         with one that should have ended
     */
    virtual uint32_t GetTransmitRemainingMs() { return 0; }

    /**
     * @brief Counters of the transmissions started with StartSend()
     *
     * @return TransmitStats Started, completed and timed out transmissions
     */
    virtual TransmitStats GetTransmitStats() const { return {}; }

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
        std::function<void(RadioEventPtr)> callback) = 0;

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
     * @brief Latency of a frame between two nodes with this radio that is
     * safe to take off a receive tick, in milliseconds
     *
     * A lower bound of the time from the tick the sender takes before a
     * transmission to the first symbol, plus from the last symbol to the
     * tick of the receive event. 0 for a radio that reports a frame at
     * its end, such as a simulated one.
     */
    virtual uint32_t getFrameLatencyMs() { return 0; }

    /**
     * @brief Whether received frames with an authentication tag are passed on
     *
     * Off by default: such a frame is dropped at the type check and counted.
     */
    virtual void SetAcceptProtectedFrames(bool /*accept*/) {}

    /// Frames dropped on reception because of the protected bit, see
    /// ProtectedFrameDrops
    virtual ProtectedFrameDrops GetProtectedFrameDrops() const { return {}; }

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

    /**
     * @brief Whether a frame is arriving while the radio is in receive mode
     *
     * Non-pure: a radio that cannot tell reports kUnsupported, and its user
     * then listens without this information.
     *
     * @return ReceiveActivity kFrame from the preamble of a frame until the
     *         frame was read, kIdle otherwise
     */
    virtual ReceiveActivity getReceiveActivity() {
        return ReceiveActivity::kUnsupported;
    }
};

}  // namespace radio
}  // namespace loramesher