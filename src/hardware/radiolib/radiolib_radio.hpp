#pragma once

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <queue>

#include "config/system_config.hpp"

#include "hardware/SPIMock.hpp"
#include "os/rtos.hpp"
#include "os/task_progress.hpp"
#include "types/configurations/radio_configuration.hpp"
#include "types/configurations/task_watchdog_config.hpp"
#include "types/messages/base_message.hpp"
#include "types/radio/radio.hpp"

#ifdef DEBUG
#include "../test/utils/mock_radio.hpp"
#endif  // DEBUG

namespace loramesher {
namespace radio {

/**
 * @brief Implementation of IRadio interface using RadioLib
 * 
 * This class provides a concrete implementation of the IRadio interface using
 * the RadioLib library. It supports multiple radio modules and implements
 * non-blocking message reception using an internal queue.
 */
class RadioLibRadio : public IRadio {
   public:
    /**
     * @brief Construct a new RadioLib Radio object
     * 
     * @param cs_pin SPI Chip Select pin
     * @param di0_pin DIO0/IRQ pin for interrupts
     * @param rst_pin Reset pin
     * @param busy_pin Busy state pin
     * @param spi Reference to SPI interface
     */
    RadioLibRadio(int cs_pin, int di0_pin, int rst_pin, int busy_pin,
                  SPIClass& spi);

    /**
     * @brief Destroy the RadioLib Radio object
     */
    ~RadioLibRadio() override;

    // Prevent copying
    RadioLibRadio(const RadioLibRadio&) = delete;
    RadioLibRadio& operator=(const RadioLibRadio&) = delete;

    // Prevent moving
    RadioLibRadio(RadioLibRadio&&) = delete;
    RadioLibRadio& operator=(RadioLibRadio&&) = delete;

    /**
     * @brief Configure the radio with specified parameters
     * 
     * @param config Configuration parameters
     * @return Result Success if configuration was successful
     */
    Result Configure(const RadioConfig& config) override;

    /**
     * @brief Begin radio operation
     * 
     * @param config Configuration parameters
     * @return Result Success if radio was started successfully
     * @note This function must be called after Configure
     * @see Configure
     * 
     */
    Result Begin(const RadioConfig& config) override;

    /**
     * @brief Send data over the radio
     * 
     * @param data Pointer to data buffer
     * @param len Length of data in bytes
     * @return Result Success if transmission started successfully
     */
    Result Send(const uint8_t* data, size_t len) override;

    /**
     * @brief Start a transmission and return while the frame is in the air
     *
     * The event callback gets a kTransmitted event from the radio task when
     * the interrupt of the radio reports the end of the frame. When the
     * interrupt does not come within the time on air plus
     * kTransmitDoneMarginMs, the radio is put in standby and the callback
     * gets a kTransmittedTimeout event. Until one of the two, the radio is
     * transmitting: another StartSend() or Send() returns kBusyError, and a
     * StartReceive() or Sleep() is kept and applied when the frame has left.
     *
     * @param data Pointer to data buffer
     * @param len Length of data in bytes
     * @return Result Success if the transmission started
     */
    Result StartSend(const uint8_t* data, size_t len) override;

    /**
     * @brief Whether the radio module in use can end a transmission by
     *        interrupt
     *
     * @return bool True once a module that supports it is configured
     */
    bool SupportsStartSend() override;

    uint32_t GetTransmitRemainingMs() override;

    TransmitStats GetTransmitStats() const override;

    /// Time allowed after the time on air of a frame for the interrupt of
    /// the radio to report its end
    static constexpr uint32_t kTransmitDoneMarginMs = 100;

    /**
     * @brief Start the radio in receive mode
     * 
     * @return Result Success if receive mode was started successfully
     */
    Result StartReceive() override;

    /**
     * @brief Put the radio into sleep mode
     * 
     * @return Result Success if sleep mode was entered successfully
     */
    Result Sleep() override;

    /**
     * @brief Get the current radio state
     * @return RadioState Current state of the radio
     */
    RadioState getState() override;

    /**
     * @brief Whether a frame is arriving
     * @return ReceiveActivity kIdle when the radio is not in receive mode,
     *         the answer of the radio module otherwise
     */
    ReceiveActivity getReceiveActivity() override;

    /**
     * @brief Get the current RSSI value
     * 
     * @return float RSSI in dBm, or -255.0f if radio not initialized
     */
    float getRSSI() override;

    /**
     * @brief Get the current SNR value
     *
     * @return float SNR in dB, or -128.0f if radio not initialized
     */
    float getSNR() override;

    /**
     * @brief Get the RSSI of the last received packet
     * @return float Last packet RSSI in dBm
     */
    float getLastPacketRSSI() override;

    /**
     * @brief Get the SNR of the last received packet
     * @return float Last packet SNR in dB
     */
    float getLastPacketSNR() override;

    /**
     * @brief Check if the radio is currently transmitting
     * @return bool True if radio is transmitting
     */
    bool IsTransmitting() override;

    /**
     * @brief Get the current radio frequency
     * @return float Current frequency in MHz
     */
    float getFrequency() override;

    /**
     * @brief Get the current spreading factor
     * @return uint8_t Current spreading factor
     */
    uint8_t getSpreadingFactor() override;

    /**
     * @brief Get the current signal bandwidth
     * @return float Current bandwidth in kHz
     */
    float getBandwidth() override;

    /**
     * @brief Get the current coding rate
     * @return uint8_t Current coding rate
     */
    uint8_t getCodingRate() override;

    /**
     * @brief Get the current transmission power
     * @return uint8_t Current output power in dBm
     */
    uint8_t getPower() override;

    /**
     * @brief Get time on air for a given packet length
     * @param length Length of the packet in bytes
     * 
     * @return uint32_t Time on air in milliseconds
     */
    uint32_t getTimeOnAir(uint8_t length) override;

    uint32_t getFrameLatencyMs() override { return frame_latency_ms_; }

    void SetAcceptProtectedFrames(bool accept) override {
        accept_protected_frames_ = accept;
    }

    ProtectedFrameDrops GetProtectedFrameDrops() const override {
        return {protected_refused_.load(), protected_malformed_.load(),
                reserved_type_dropped_.load()};
    }

    /**
     * @brief Set the radio frequency
     * @param frequency Target frequency in MHz
     * @return Result Success if frequency was set successfully
     */
    Result setFrequency(float frequency) override;

    /**
     * @brief Set the spreading factor for LoRa modulation
     * @param sf Spreading factor (6-12)
     * @return Result Success if spreading factor was set successfully
     */
    Result setSpreadingFactor(uint8_t sf) override;

    /**
     * @brief Set the signal bandwidth
     * @param bandwidth Bandwidth in kHz
     * @return Result Success if bandwidth was set successfully
     */
    Result setBandwidth(float bandwidth) override;

    /**
     * @brief Set the coding rate for error correction
     * @param coding_rate Coding rate (5-8, representing 4/5 to 4/8)
     * @return Result Success if coding rate was set successfully
     */
    Result setCodingRate(uint8_t coding_rate) override;

    /**
     * @brief Set the transmission power
     * @param power Output power in dBm
     * @return Result Success if power was set successfully
     */
    Result setPower(int8_t power) override;

    /**
     * @brief Set the sync word for packet recognition
     * @param sync_word Sync word value
     * @return Result Success if sync word was set successfully
     */
    Result setSyncWord(uint8_t sync_word) override;

    /**
     * @brief Enable or disable CRC checking
     * @param enable True to enable CRC, false to disable
     * @return Result Success if CRC setting was changed successfully
     */
    Result setCRC(bool enable) override;

    /**
     * @brief Set the preamble length
     * @param length Preamble length in symbols
     * @return Result Success if preamble length was set successfully
     */
    Result setPreambleLength(uint16_t length) override;

    /**
     * @brief Set the OCP current limit
     * @param current_limit_ma Current limit in mA
     * @return Result Success if current limit was set successfully
     */
    Result setCurrentLimit(float current_limit_ma) override;

    /**
     * @brief Make the event task wait for an interrupt with a timeout
     *
     * From this call on the event task wakes at least every
     * TaskWatchdogConfig::kRadioEventWaitMs, also when no interrupt arrives,
     * so that it can feed the watchdog.
     */
    void PrepareTaskWatchdog() override;

    /**
     * @brief Put the event task under the task watchdog, or take it out
     *
     * The task is out of the watchdog while it is suspended, which it is
     * whenever the radio sleeps.
     */
    void SetTaskWatchdogEnabled(bool enabled) override {
        event_task_progress_.SetWatchdogEnabled(enabled &&
                                                bounded_event_wait_.load());
    }

    uint32_t GetEventTaskLoopCount() const override {
        return event_task_progress_.GetLoopCount();
    }

    bool IsEventTaskWatched() const override {
        return event_task_progress_.IsWatched();
    }

    /**
     * @brief Set callback for received messages
     * 
     * The callback will be invoked for each received message. Messages are
     * queued internally to prevent blocking the radio during processing.
     * 
     * @param callback Function to call for each received message
     */
    Result setActionReceive(
        std::function<void(RadioEventPtr)> callback) override;

    /**
     * @brief Set the current radio state
     * @param state Desired radio state
     * @return Result Success if state was changed successfully
     */
    Result setState(RadioState state) override;

    /* Operations of the module interface that RadioLibRadio does not offer.
     * A Result operation returns kNotImplemented, getPacketLength returns 0. */

    /**
     * @brief Sets the callback function for packet reception
     * 
     * @param callback Function pointer to the callback that will be executed when a packet is received
     * @return true If the callback was set successfully
     * @return false If there was an error setting the callback
     */
    Result setActionReceive(void (*callback)(void)) override {
        // Prevent unused parameter warnings
        (void)callback;
        return Result::Error(LoraMesherErrorCode::kNotImplemented);
    }

    uint8_t getPacketLength() override { return 0; }

    Result readData(uint8_t* data, size_t len) override {
        // Prevent unused parameter warnings
        (void)data;
        (void)len;

        return Result::Error(LoraMesherErrorCode::kNotImplemented);
    }

    Result ClearActionReceive() override {
        return Result::Error(LoraMesherErrorCode::kNotImplemented);
    }

    void SetLocalAddress(AddressType address) override {
        local_address_ = address;
    }

    void SetMessagePool(std::shared_ptr<MessagePool> pool) override;

#ifdef DEBUG
    /**
     * @brief Get the mock radio from RadioLibRadio for testing purposes
     * 
     * This function allows tests to access the mock radio inside RadioLibRadio
     * to set expectations.
     * 
     * @param radio The RadioLibRadio instance
     * @return test::MockRadio& Reference to the mock radio for setting expectations
     * @throws std::runtime_error if the current module is not a MockRadio
     */
    friend test::MockRadio& GetRadioLibMockForTesting(RadioLibRadio& radio);

    friend void test::MockRadio::NotifyProcessingTask();
#endif  // DEBUG

   protected:
    /**
     * @brief Create appropriate radio module based on type
     * 
     * @param type Type of radio module to create
     * @return bool True if module was created successfully
     */
    bool CreateRadioModule(RadioType type);

    /**
     * @brief Static ISR callback for radio events
     * 
     * Static wrapper for the interrupt handler. Required because attachInterrupt
     * only accepts static functions or plain C-style function pointers.
     */
    static ISR_ATTR HandleInterruptStatic();

    /**
     * @brief Handle interrupt from radio module
     * 
     * This method is called when data is received. It reads the data,
     * creates a RadioEvent, and adds it to the receive queue.
     */
    void HandleInterrupt();

    /**
     * @brief Ends a transmission whose interrupt did not come in time
     *
     * Called by the radio task when its wait ends without an interrupt.
     * Does nothing while no transmission is in the air or before its
     * deadline.
     */
    void HandleTransmitTimeout();

    /**
     * @brief Time the radio task waits for the next interrupt
     *
     * @return uint32_t Milliseconds to the deadline of the transmission in
     *         the air, MAX_DELAY when there is none
     */
    uint32_t InterruptWaitMs() const;

    /**
     * @brief Leaves the transmit mode and reports the end of the frame
     *
     * The caller holds radio_mutex_.
     *
     * @param timed_out True when no interrupt reported the end
     */
    void CompleteTransmitLocked(bool timed_out);

    /**
     * @brief Process radio events in a separate task
     * 
     * Task function to process radio events in a separate task to avoid blocking
     * the main loop. This function reads events from the event queue and calls the
     * receive callback for each event.
     * 
     * @param parameters Pointer to the RadioLibRadio instance
     */
    static void ProcessEvents(void* parameters);

    /**
     * @brief Pointer to the current instance for interrupt handling
     * 
     * Used by the static interrupt handler to call the member function
     * of the correct instance.
     */
    static RadioLibRadio* instance_;

    // Hardware configuration
    const int cs_pin_;    ///< SPI Chip Select pin
    const int di0_pin_;   ///< DIO0/IRQ pin
    const int rst_pin_;   ///< Reset pin
    const int busy_pin_;  ///< Busy pin
    SPIClass& spi_;       ///< SPI interface reference

    // Radio module and state
    std::unique_ptr<IRadio> current_module_;  ///< Current radio module
    std::function<void(RadioEventPtr)>
        receive_callback_;  ///< Callback for received data, this callback
                            ///< should move the event to a queue and
                            ///< process it in other tasks

    RadioState current_state_{RadioState::kIdle};  ///< Current radio state
    RadioConfig current_config_;  ///< Current radio configuration

    float last_packet_rssi_{0.0f};  ///< RSSI of last received packet
    float last_packet_snr_{0.0f};   ///< SNR of last received packet

    /// Whether received frames with an authentication tag are passed on
    std::atomic<bool> accept_protected_frames_{false};
    /// Protected frames dropped while they are not accepted
    std::atomic<uint32_t> protected_refused_{0};
    /// Protected frames of a wrong length dropped while they are accepted
    std::atomic<uint32_t> protected_malformed_{0};
    /// Frames of a type reserved for a later release, dropped
    std::atomic<uint32_t> reserved_type_dropped_{0};

    // Message queue for received data
    os::QueueHandle_t receive_queue_{nullptr};  // Queue for radio events
    os::TaskHandle_t processing_task_{
        nullptr};  // Handle to the event processing task

    /// Pool of the node, nullptr while messages and events use the heap
    std::shared_ptr<MessagePool> message_pool_;

    /// Reusable receive buffer — eliminates per-packet heap allocation
    static constexpr size_t kRxBufferSize = 256;
    uint8_t rx_buffer_[kRxBufferSize]{};

    /// Loop counter and watchdog subscription of the event task
    os::TaskProgress event_task_progress_;
    /// Whether the event task waits for an interrupt with a timeout
    std::atomic<bool> bounded_event_wait_{false};
    /// Set with the notification that only makes the event task read
    /// bounded_event_wait_ again
    std::atomic<bool> event_wait_changed_{false};

    /**
     * @brief Suspend the event task and take it out of the task watchdog
     */
    void SuspendEventTask();

    /**
     * @brief Resume the event task; it subscribes again at its next loop
     * pass
     */
    void ResumeEventTask();

    // Mutex for thread safety
    std::mutex radio_mutex_;

    /// True from StartSend() until the frame has left or timed out
    std::atomic<bool> transmit_in_air_{false};
    /// Time by which the interrupt of the transmission in the air is due
    std::atomic<uint32_t> transmit_deadline_ms_{0};
    /// State asked for while a frame was in the air. Requires radio_mutex_.
    RadioState state_after_transmit_{RadioState::kIdle};
    /// Whether state_after_transmit_ holds a request. Requires radio_mutex_.
    bool has_state_after_transmit_{false};
    /// A transmission ended and no state was asked for since. A wake of the
    /// radio task in that time may belong to the frame that ended. Cleared
    /// by StartReceive(), Sleep() and StartSend().
    bool wake_after_transmit_ = false;
    std::atomic<uint32_t> transmits_started_{0};
    std::atomic<uint32_t> transmits_completed_{0};
    std::atomic<uint32_t> transmits_timed_out_{0};

    AddressType local_address_{
        0};  ///< Local node address for task identification

    /// Cached ToA indexed by packet size so getTimeOnAir() never touches SPI.
    std::array<uint32_t, 256> toa_cache_ms_{};

    /// Latency of a frame with the current modulation, kept with the cache
    uint32_t frame_latency_ms_ = 0;

    void RefreshToACache();

    /// Warn if the driver's cached time-on-air is shorter than the Semtech
    /// reference for the current configuration (e.g. a stale LDRO state).
    void CheckTimeOnAirConsistency() const;
};

/**
 * @brief Create a new RadioLib radio instance
 * 
 * Factory function to create a new RadioLibRadio instance.
 * 
 * @param cs_pin SPI Chip Select pin
 * @param di0_pin DIO0/IRQ pin
 * @param rst_pin Reset pin
 * @param busy_pin Busy pin
 * @param spi Reference to SPI interface
 * @return std::unique_ptr<IRadio> New radio instance
 */
inline std::unique_ptr<IRadio> CreateRadio(int cs_pin, int di0_pin, int rst_pin,
                                           int busy_pin, SPIClass& spi) {
    return std::make_unique<RadioLibRadio>(cs_pin, di0_pin, rst_pin, busy_pin,
                                           spi);
}

}  // namespace radio
}  // namespace loramesher