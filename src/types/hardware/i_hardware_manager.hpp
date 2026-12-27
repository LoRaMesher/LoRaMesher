/**
 * @file src/types/hardware/i_hardware_manager.hpp
 * @brief Interface hardware abstraction layer for radio communication
 */
#pragma once

#include "types/configurations/duty_cycle_config.hpp"
#include "types/error_codes/result.hpp"
#include "types/radio/radio.hpp"
#include "types/radio/radio_state.hpp"

namespace loramesher {

namespace hal {
class IHal;
}

namespace hardware {

/**
 * @brief Interface for hardware manager providing platform abstraction for LoRa radio control
 * 
 * This interface provides the primary abstraction layer between the LoRaMesher protocol 
 * and platform-specific hardware implementations. It enables cross-platform compatibility
 * by abstracting radio control, timing, and event handling.
 * 
 * ## Implementation Guidelines
 * 
 * ### Thread Safety Requirements
 * - All methods MUST be thread-safe as they may be called from multiple RTOS tasks
 * - Use platform-appropriate synchronization primitives (mutexes, semaphores)
 * - Ensure atomic access to radio state and configuration
 * 
 * ### State Management Pattern
 * Implementations should follow this state machine:
 * ```
 * [UNINITIALIZED] -> Initialize() -> [INITIALIZED] -> Start() -> [RUNNING]
 *                                                              <-> setState()
 *                                    [INITIALIZED] <- Stop() <- [RUNNING]
 * ```
 * 
 * ### Platform Implementations
 * - **ESP32**: Use Arduino framework with RadioLib integration
 * - **Desktop/Testing**: Mock implementation with virtual radio simulation
 * - **Custom Platform**: Implement radio driver interface for your hardware
 * 
 * ### Error Handling Pattern
 * - Return Result::Success for successful operations
 * - Return appropriate error codes for failures (hardware errors, invalid state, etc.)
 * - Log errors appropriately for debugging
 * - Never throw exceptions from interface methods
 * 
 * ### Event Callback Requirements
 * - Callbacks MUST be called from ISR-safe context or deferred to task context
 * - Event objects are moved to callback (unique_ptr ownership transfer)
 * - Callbacks should not block for extended periods
 * - Consider event queue for high-frequency events
 * 
 * ### Performance Considerations
 * - `getTimeOnAir()` should be optimized for frequent calls (consider caching)
 * - `SendMessage()` should be non-blocking or have configurable timeout
 * - State changes should be efficient (<1ms for typical operations)
 * 
 * @see HardwareManager for ESP32 implementation example
 * @see MockHardwareManager for testing implementation
 */
class IHardwareManager {
   public:
    /**
      * @brief Callback type for radio events
      */
    using EventCallback = std::function<void(radio::RadioEventPtr)>;

    /**
      * @brief Virtual destructor
      */
    virtual ~IHardwareManager() = default;

    /**
      * @brief Initialize the hardware and radio modules
      * 
      * Performs platform-specific hardware initialization including:
      * - SPI bus configuration (if applicable)
      * - GPIO pin setup for radio control
      * - Radio module reset and basic configuration
      * - Internal state initialization
      * 
      * Implementation Notes:
      * - Must be called before any other methods
      * - Should validate all hardware connections
      * - Initialize internal mutexes/synchronization primitives
      * - Set radio to a known state (typically IDLE)
      * 
      * @return Result::Success if initialization successful
      * @return Result::HardwareError if radio module not found/responsive
      * @return Result::InvalidState if already initialized
      * 
      * @note This method should be idempotent - safe to call multiple times
      */
    virtual Result Initialize() = 0;

    /**
      * @brief Start active radio operation and enable receive mode
      * 
      * Transitions the hardware from initialized state to active operation:
      * - Configure radio for receive mode
      * - Enable interrupt handling for radio events
      * - Start any platform-specific timer services
      * - Begin listening for incoming messages
      * 
      * Implementation Notes:
      * - Must call Initialize() successfully first
      * - Enable radio interrupts and configure callback routing
      * - Set appropriate receive timeout (if applicable)
      * - Initialize receive buffers
      * 
      * @return Result::Success if start successful
      * @return Result::InvalidState if not initialized or already started
      * @return Result::HardwareError if radio configuration failed
      */
    virtual Result Start() = 0;

    /**
      * @brief Stop radio operation and disable hardware
      * 
      * Gracefully shuts down radio operation:
      * - Disable radio interrupts
      * - Cancel any pending transmissions
      * - Clear receive buffers
      * - Set radio to sleep/idle mode for power savings
      * 
      * Implementation Notes:
      * - Should be safe to call from any state
      * - Clean up all pending operations
      * - Disable interrupt handlers to prevent callbacks
      * - Preserve configuration for potential restart
      * 
      * @return Result::Success if stop successful
      * @return Result::HardwareError if radio state change failed
      */
    virtual Result Stop() = 0;

    /**
      * @brief Register callback function for radio receive events
      * 
      * Sets the callback function that will be invoked when radio events occur.
      * Events include message reception, transmission completion, and errors.
      * 
      * Implementation Notes:
      * - Callback ownership: Interface takes ownership of callback function
      * - Thread safety: Callbacks may be called from ISR context - defer heavy work
      * - Event ownership: RadioEvent objects passed via unique_ptr (move semantics)
      * - Error handling: Callbacks should not throw exceptions
      * 
      * Threading Considerations:
      * - Callbacks must not block for extended periods
      * - Consider using event queue for complex processing
      * - Use appropriate synchronization if accessing shared data
      * 
      * @param callback Function to invoke for radio events (moved into interface)
      * @return Result::Success if callback registered successfully
      * @return Result::InvalidParameter if callback is null/invalid
      * 
      * @note Only one callback can be active at a time
      */
    virtual Result setActionReceive(EventCallback callback) = 0;

    /**
      * @brief Transmit a message via the radio
      * 
      * Serializes and transmits the provided message using the configured radio.
      * Handles message serialization, radio state management, and transmission.
      * 
      * Implementation Notes:
      * - Message serialization: Convert BaseMessage to byte array
      * - State management: Temporarily switch from RX to TX mode if needed
      * - Timing: Should be non-blocking or have reasonable timeout
      * - Error recovery: Return to receive mode after transmission
      * 
      * Transmission Flow:
      * 1. Serialize message to bytes
      * 2. Validate message size against radio limits
      * 3. Switch radio to transmit mode
      * 4. Send message data
      * 5. Wait for transmission completion
      * 6. Return to receive mode
      * 
      * @param message The message object to transmit
      * @return Result::Success if transmission initiated successfully
      * @return Result::MessageTooLarge if message exceeds radio payload limits
      * @return Result::InvalidState if radio not in operational state
      * @return Result::HardwareError if radio transmission failed
      * 
      * @note Method should handle radio state transitions automatically
      */
    virtual Result SendMessage(const BaseMessage& message) = 0;

    /**
     * @brief Calculate transmission time for given message length
     * 
     * Computes the time-on-air for a message of specified length using current
     * radio configuration (spreading factor, bandwidth, coding rate).
     * 
     * Implementation Notes:
     * - Use radio-specific calculation formulas (e.g., LoRa time-on-air formula)
     * - Cache results for commonly used lengths to improve performance
     * - Include protocol overhead (headers, CRC) in calculation
     * - Account for preamble and sync word transmission time
     * 
     * LoRa Time-on-Air Formula:
     * - Tpreamble = (Npreamble + 4.25) * Tsymbol
     * - Tpayload = Npayload * Tsymbol  
     * - Ttotal = Tpreamble + Tpayload
     * 
     * @param length Message payload length in bytes (excluding radio headers)
     * @return Time-on-air in milliseconds
     * 
     * @note This method should be optimized for frequent calls
     * @note Returned time should include all transmission overhead
     */
    virtual uint32_t getTimeOnAir(uint8_t length) = 0;

    /// Whether received frames with an authentication tag are passed on.
    /// See radio::IRadio::SetAcceptProtectedFrames().
    virtual void SetAcceptProtectedFrames(bool /*accept*/) {}

    /// Frames the radio dropped because of the protected bit
    virtual radio::ProtectedFrameDrops GetProtectedFrameDrops() const {
        return {};
    }

    /**
     * @brief Change the radio operational state
     *
     * Controls the radio module state for power management and operational control.
     * Common states include RX (receive), TX (transmit), IDLE, and SLEEP.
     *
     * Implementation Notes:
     * - State transitions should be atomic and thread-safe
     * - Validate state transition is legal for current radio state
     * - Update internal state tracking before returning success
     * - Handle timing requirements for state transitions
     *
     * State Transition Requirements:
     * - IDLE <-> RX: Should be immediate (<1ms)
     * - IDLE <-> TX: Should be immediate (<1ms)
     * - RX <-> TX: May require brief idle state
     * - Any -> SLEEP: Should disable radio and save power
     * - SLEEP -> Any: May require initialization delay
     *
     * @param state Target radio state (RX, TX, IDLE, SLEEP)
     * @return Result::Success if state change successful
     * @return Result::InvalidParameter if state transition not supported
     * @return Result::HardwareError if radio state change failed
     * @return Result::InvalidState if current state doesn't allow transition
     */
    virtual Result setState(radio::RadioState state) = 0;

    /**
     * @brief Get pointer to HAL interface
     *
     * Provides access to the Hardware Abstraction Layer interface for
     * platform-specific operations like hardware unique ID retrieval.
     *
     * @return hal::IHal* Pointer to HAL interface, nullptr if not initialized
     */
    virtual hal::IHal* getHal() = 0;

    /**
     * @brief Propagate local node address to the radio for log identification
     * @param address Local node address
     */
    virtual void SetLocalAddress(AddressType address) = 0;

    /**
     * @brief Give the hardware the pool its messages and radio events come
     *        from
     *
     * Hardware without a pool takes them from the heap.
     *
     * @param pool Pool of the node, nullptr to use the heap
     */
    virtual void SetMessagePool(std::shared_ptr<MessagePool> pool) {
        (void)pool;
    }

    /**
     * @brief Choose how SendMessage() transmits
     *
     * Off, the state of new hardware: SendMessage() returns when the frame
     * has left the radio and has delivered the kTransmitted event. On, set
     * by the protocol when the radio can do it: SendMessage()
     * returns when the transmission has started, and the radio delivers
     * kTransmitted, or kTransmittedTimeout, when it has ended.
     *
     * @param enabled True to return while the frame is in the air
     */
    virtual void SetInterruptDrivenTransmit(bool enabled) { (void)enabled; }

    /**
     * @brief Whether the radio can end a transmission by interrupt
     *
     * @return bool True if SetInterruptDrivenTransmit(true) can be used,
     *         false if the hardware can only send and wait
     */
    virtual bool SupportsInterruptDrivenTransmit() { return false; }

    /**
     * @brief Whether a frame is in the air
     *
     * @return bool True from the start of a transmission to its end
     */
    virtual bool IsTransmitting() { return false; }

    /**
     * @brief Time until the frame in the air has left it
     *
     * @return uint32_t Milliseconds left by the time on air of the frame, 0
     *         with no frame in the air
     */
    virtual uint32_t GetTransmitRemainingMs() { return 0; }

    /**
     * @brief Counters of the transmissions that returned while the frame was
     *        in the air
     *
     * @return radio::TransmitStats Started, completed and timed out
     */
    virtual radio::TransmitStats GetTransmitStats() const { return {}; }

    /**
     * @brief Get the configured LoRa spreading factor
     *
     * Non-pure to keep test mocks minimal: returns a sensible default (SF7)
     * when not overridden. Concrete hardware managers should forward to the
     * live radio configuration.
     *
     * @return uint8_t Spreading factor (6–12)
     */
    virtual uint8_t getSpreadingFactor() const { return 7; }

    /**
     * @brief Get the configured LoRa bandwidth in kHz
     *
     * Non-pure to keep test mocks minimal: returns a sensible default
     * (125 kHz) when not overridden. Concrete hardware managers should
     * forward to the live radio configuration.
     *
     * @return float Bandwidth in kHz
     */
    virtual float getBandwidth() const { return 125.0F; }

    /**
     * @brief Read the duty cycle ledger of this node's transmissions
     *
     * Non-pure to keep test mocks minimal: a hardware manager without a
     * ledger reports an empty status.
     *
     * @return DutyCycleStatus Airtime used in the sliding window and its
     *         share of the configured limit
     */
    virtual DutyCycleStatus GetDutyCycleStatus() { return {}; }

    /**
     * @brief Make the radio's event task able to feed the task watchdog
     *
     * From this call on the event task wakes at regular intervals, also
     * when no interrupt arrives. Called before Start(). Non-pure to keep
     * test mocks minimal: a hardware manager without a radio event task
     * ignores the call.
     */
    virtual void PrepareTaskWatchdog() {}

    /**
     * @brief Put the radio's event task under the task watchdog, or take it
     * out
     *
     * Takes effect at the event task's next loop pass.
     *
     * @param enabled Whether the event task is to be watched
     */
    virtual void SetTaskWatchdogEnabled(bool enabled) { (void)enabled; }

    /**
     * @brief Loop passes of the radio's event task so far
     *
     * @return uint32_t Count that wraps at 2^32, 0 without an event task
     */
    virtual uint32_t GetRadioTaskLoopCount() const { return 0; }

    /**
     * @brief Whether the radio's event task was under the task watchdog at
     * its last loop pass
     */
    virtual bool IsRadioTaskWatched() const { return false; }

    /**
     * @brief Time until a frame of @p length bytes fits the duty cycle limit
     *
     * SendMessage() never waits for it. The protocol asks it before it
     * sends a frame of a discovery slot.
     *
     * @param length Frame length in bytes, as given to getTimeOnAir()
     * @return 0 if the frame fits now (also without a ledger), the wait in
     *         milliseconds otherwise, UINT32_MAX if the frame alone exceeds
     *         the budget of a window
     */
    virtual uint32_t GetTimeUntilFrameAllowed(uint8_t /* length */) {
        return 0;
    }

    /**
     * @brief Whether a frame is arriving while the radio is in receive mode
     *
     * Non-pure to keep test mocks minimal: a hardware manager that cannot
     * tell reports kUnsupported.
     *
     * @return radio::ReceiveActivity kFrame from the preamble of a frame
     *         until the frame was read, kIdle otherwise
     */
    virtual radio::ReceiveActivity GetReceiveActivity() {
        return radio::ReceiveActivity::kUnsupported;
    }

    /**
     * @brief Get the configured LoRa preamble length in symbols
     *
     * Non-pure to keep test mocks minimal: returns the LoRa default when not
     * overridden.
     *
     * @return uint16_t Preamble length in symbols
     */
    virtual uint16_t getPreambleLength() const { return 8; }

    /**
     * @brief Latency of a frame between two nodes that is safe to take off
     * a receive tick
     *
     * A lower bound of the time from the tick the sender takes before a
     * transmission to the first symbol, plus from the last symbol to the
     * tick of the receive event. The protocol takes it off the receive
     * tick of every frame.
     *
     * Non-pure to keep test mocks minimal: without a radio that knows its
     * latency there is none.
     *
     * @return The latency in milliseconds
     */
    virtual uint32_t getFrameLatencyMs() { return 0; }
};

}  // namespace hardware

}  // namespace loramesher