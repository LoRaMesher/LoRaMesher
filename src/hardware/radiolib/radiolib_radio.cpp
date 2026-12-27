#include "radiolib_radio.hpp"

#include <queue>

#include "config/system_config.hpp"
#include "config/task_config.hpp"
#include "radiolib_modules/radio_lib_code_errors.hpp"
#include "types/radio/message_pool.hpp"
#include "utils/compat/span.hpp"
#include "utils/logger.hpp"
#include "utils/lora_airtime.hpp"
#include "utils/task_monitor.hpp"
#include "utils/time_utils.hpp"

#ifdef DEBUG
#include "mocks/mock_radio.hpp"
#endif  // DEBUG

#include "radiolib_modules/sx1262.hpp"
#include "radiolib_modules/sx1268.hpp"
#include "radiolib_modules/sx1276.hpp"
#include "radiolib_modules/sx1278.hpp"

namespace loramesher {
namespace radio {

// Initialize static member
RadioLibRadio* RadioLibRadio::instance_ = nullptr;

// Constants for internal queue management
constexpr size_t kMaxQueueSize = 32;

RadioLibRadio::RadioLibRadio(int cs_pin, int di0_pin, int rst_pin, int busy_pin,
                             SPIClass& spi)
    : cs_pin_(cs_pin),
      di0_pin_(di0_pin),
      rst_pin_(rst_pin),
      busy_pin_(busy_pin),
      spi_(spi),
      current_module_(nullptr),
      receive_callback_(nullptr),
      receive_queue_(),
      radio_mutex_() {
    instance_ = this;
}

RadioLibRadio::~RadioLibRadio() {
    // Stop any processing tasks first
    if (processing_task_ != nullptr) {
        GetRTOS().DeleteTask(processing_task_);
        processing_task_ = nullptr;
    }

    // Delete queues (with mutex protection)
    {
        std::lock_guard<std::mutex> lock(radio_mutex_);

        if (receive_queue_ != nullptr) {
            GetRTOS().DeleteQueue(receive_queue_);
            receive_queue_ = nullptr;
        }
    }

    // Note: Sleep() not called in destructor to avoid virtual function call during destruction
}

Result RadioLibRadio::Configure(const RadioConfig& config) {
    std::lock_guard<std::mutex> lock(radio_mutex_);

    // Create event queue with size based on analysis
    receive_queue_ = GetRTOS().CreateQueue(kMaxQueueSize, sizeof(uint8_t));

    if (!receive_queue_) {
        return Result::Error(LoraMesherErrorCode::kMemoryError);
    }

    std::string taskName = config.getRadioTypeString();

    // Create processing task with monitored configuration
    bool task_created = GetRTOS().CreateTask(
        ProcessEvents, taskName.c_str(),
        config::TaskConfig::kRadioEventStackSize, this,
        config::TaskPriorities::kRadioEventPriority, &processing_task_);

    if (!task_created) {
        GetRTOS().DeleteQueue(receive_queue_);
        return Result::Error(LoraMesherErrorCode::kMemoryError);
    }

    if (processing_task_ == nullptr) {
        return Result(LoraMesherErrorCode::kUnknownError,
                      "Processing task not created");
    }

    // Create appropriate radio module based on type
    if (!CreateRadioModule(config.getRadioType())) {
        return Result::Error(LoraMesherErrorCode::kConfigurationError);
    }

    // Copy the configuration
    current_config_ = config;

    // Suspend the processing task until we are fully configured
    SuspendEventTask();

    LOG_DEBUG("RadioLib configurations set");

    return Result::Success();
}

Result RadioLibRadio::Begin(const RadioConfig& config) {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    if (!current_module_) {
        return Result::Error(LoraMesherErrorCode::kNotInitialized);
    }

    // Copy the configuration
    current_config_ = config;

    LOG_DEBUG("Begin radio operation");

    // Begin radio operation
    Result result = current_module_->Begin(current_config_);
    if (!result) {
        return result;
    }

    // Cache ToA while the radio is awake so getTimeOnAir() never
    // touches SPI during sleep (avoids accidental SX1262 wake-ups).
    RefreshToACache();

    CheckTimeOnAirConsistency();

    return Result::Success();
}

void RadioLibRadio::CheckTimeOnAirConsistency() const {
    // TODO: airtime::CalculateTimeOnAirMs() now computes the time-on-air
    // independently of the driver. Make it the single source of truth and
    // retire the driver's getTimeOnAir() path so toa_cache_ms_ holds our own
    // calculation, collapsing the double calculation into one.
    const bool ldro = airtime::ShouldEnableLdro(
        current_config_.getSpreadingFactor(), current_config_.getBandwidth());

    // Compare the driver's time-on-air against the Semtech reference at a few
    // payload sizes. A driver that reports a shorter airtime than the
    // LDRO-correct reference desynchronizes the TDMA slot timing.
    static constexpr uint8_t kProbeSizes[] = {16, 32, 48};
    for (uint8_t size : kProbeSizes) {
        uint32_t measured = toa_cache_ms_[size];
        if (measured == 0) {
            continue;
        }
        uint32_t expected = airtime::CalculateTimeOnAirMs(
            current_config_.getSpreadingFactor(),
            current_config_.getBandwidth(), current_config_.getCodingRate(),
            size, current_config_.getPreambleLength(), current_config_.getCRC(),
            /*explicit_header=*/true, ldro);
        if (expected == 0) {
            continue;
        }

        // Tolerate sub-symbol rounding differences; a stale LDRO state shifts
        // the airtime by a whole code block (well above this threshold).
        uint32_t allowed = expected / 20;  // 5%
        if (measured + allowed < expected) {
            LOG_WARNING(
                "Time-on-air looks wrong for %u bytes (LDRO mismatch?): "
                "driver=%" PRIu32 " ms expected>=%" PRIu32 " ms (SF%u BW%.0f)",
                size, measured, expected, current_config_.getSpreadingFactor(),
                current_config_.getBandwidth());
        }
    }
}

Result RadioLibRadio::Send(const uint8_t* data, size_t len) {
    Result status = Result::Success();

    {
        std::lock_guard<std::mutex> lock(radio_mutex_);

        if (!current_module_) {
            return Result::Error(LoraMesherErrorCode::kNotInitialized);
        }

        // Check if radio is already transmitting
        if (current_state_ == RadioState::kTransmit) {
            return Result::Error(LoraMesherErrorCode::kBusyError);
        }

        status = current_module_->ClearActionReceive();
        if (!status) {
            return status;
        }

        // Attempt to transmit data
        status = current_module_->Send(data, len);
        if (status) {
            current_state_ = RadioState::kTransmit;
        }
    }

    // TODO: What to do here?
    // Result start_receive_result = StartReceive();
    // status.MergeErrors(start_receive_result);
    Result start_receive_result = Sleep();
    status.MergeErrors(start_receive_result);

    return status;
}

Result RadioLibRadio::StartSend(const uint8_t* data, size_t len) {
    std::lock_guard<std::mutex> lock(radio_mutex_);

    if (!current_module_) {
        return Result::Error(LoraMesherErrorCode::kNotInitialized);
    }
    if (len == 0 || len >= toa_cache_ms_.size()) {
        return Result::Error(LoraMesherErrorCode::kInvalidParameter);
    }

    // One frame at a time
    if (current_state_ == RadioState::kTransmit) {
        return Result::Error(LoraMesherErrorCode::kBusyError);
    }

    Result status = current_module_->ClearActionReceive();
    if (!status) {
        return status;
    }
    status = current_module_->setActionSent(HandleInterruptStatic);
    if (!status) {
        return status;
    }

    // The radio module copies the frame and starts. The call returns while
    // the frame is in the air.
    status = current_module_->StartSend(data, len);
    if (!status) {
        // The module is in standby and neither sends nor receives
        current_module_->ClearActionSent();
        current_state_ = RadioState::kIdle;
        return status;
    }

    current_state_ = RadioState::kTransmit;
    has_state_after_transmit_ = false;
    wake_after_transmit_ = false;
    transmit_deadline_ms_.store(
        GetRTOS().getTickCount() + toa_cache_ms_[len] + kTransmitDoneMarginMs,
        std::memory_order_release);
    transmit_in_air_.store(true, std::memory_order_release);
    transmits_started_.fetch_add(1, std::memory_order_relaxed);

    // The radio task may be suspended (radio asleep) or waiting without a
    // timeout. Wake it so that it waits for the interrupt until the deadline.
    if (processing_task_) {
        GetRTOS().ResumeTask(processing_task_);
        GetRTOS().NotifyTask(processing_task_, 0);
    }

    return Result::Success();
}

bool RadioLibRadio::SupportsStartSend() {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    // The radio task waits for the interrupt, so it has to exist
    return current_module_ && current_module_->SupportsStartSend();
}

uint32_t RadioLibRadio::GetTransmitRemainingMs() {
    if (!transmit_in_air_.load(std::memory_order_acquire)) {
        return 0;
    }
    // The deadline is the end of the frame plus the margin for the
    // interrupt
    const int32_t remaining = static_cast<int32_t>(
        transmit_deadline_ms_.load(std::memory_order_acquire) -
        kTransmitDoneMarginMs - GetRTOS().getTickCount());
    return remaining > 0 ? static_cast<uint32_t>(remaining) : 0;
}

TransmitStats RadioLibRadio::GetTransmitStats() const {
    TransmitStats stats;
    stats.started = transmits_started_.load(std::memory_order_relaxed);
    stats.completed = transmits_completed_.load(std::memory_order_relaxed);
    stats.timed_out = transmits_timed_out_.load(std::memory_order_relaxed);
    return stats;
}

Result RadioLibRadio::StartReceive() {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    if (!current_module_) {
        return Result::Error(LoraMesherErrorCode::kNotInitialized);
    }

    // A frame in the air is not cut short: receive starts when it has left
    if (transmit_in_air_.load(std::memory_order_acquire)) {
        state_after_transmit_ = RadioState::kReceive;
        has_state_after_transmit_ = true;
        return Result::Success();
    }
    wake_after_transmit_ = false;

    // Check if already in receive mode
    if (current_state_ == RadioState::kReceive) {
        // LOG_DEBUG("Already receiving messages");
        return Result::Success();
    }

    // We might need to suspend the processing task temporarily
    if (processing_task_) {
        SuspendEventTask();
    }

    // SX1262 can enter a corrupt state during sleep→active transitions
    // (RadioLib issues #575, #1207). Reset its state machine before
    // configuring DIO1.
    if (current_state_ == RadioState::kSleep) {
        current_module_->Standby();
    }

    if (current_state_ != RadioState::kIdle) {
        Result result = current_module_->ClearActionReceive();
        if (!result) {
            return result;
        }
    }

    Result result = current_module_->setActionReceive(HandleInterruptStatic);
    if (!result) {
        return result;
    }

    // Start continuous receive mode
    Result status = current_module_->StartReceive();
    if (status) {
        current_state_ = RadioState::kReceive;
        // Resume the processing task
        if (processing_task_) {
            ResumeEventTask();
        }
        return Result::Success();
    } else {
        LOG_ERROR("Start receiving failed");
    }

    // If we failed, still resume the task
    if (processing_task_) {
        ResumeEventTask();
    }

    return result;
}

Result RadioLibRadio::Sleep() {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    if (!current_module_) {
        return Result::Error(LoraMesherErrorCode::kNotInitialized);
    }

    // A frame in the air is not cut short: the radio sleeps when it has left
    if (transmit_in_air_.load(std::memory_order_acquire)) {
        state_after_transmit_ = RadioState::kSleep;
        has_state_after_transmit_ = true;
        return Result::Success();
    }
    wake_after_transmit_ = false;

    if (current_state_ == RadioState::kSleep) {
        LOG_DEBUG("Already Sleeping");
        return Result::Success();
    }

    // Suspend the processing task before sleep
    if (processing_task_) {
        SuspendEventTask();
    }

    Result status = current_module_->Sleep();
    if (status) {
        current_state_ = RadioState::kSleep;
        // Note: We don't resume the task in sleep mode
        return Result::Success();
    }

    // If sleep failed, resume the task
    if (processing_task_) {
        ResumeEventTask();
    }

    return status;
}

RadioState RadioLibRadio::getState() {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    return current_state_;
}

ReceiveActivity RadioLibRadio::getReceiveActivity() {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    if (!current_module_) {
        return ReceiveActivity::kUnsupported;
    }
    if (current_state_ != RadioState::kReceive) {
        return ReceiveActivity::kIdle;
    }
    return current_module_->getReceiveActivity();
}

float RadioLibRadio::getRSSI() {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    if (!current_module_) {
        return -255.0f;
    }
    return current_module_->getRSSI();
}

float RadioLibRadio::getSNR() {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    if (!current_module_) {
        return -128.0f;
    }
    return current_module_->getSNR();
}

float RadioLibRadio::getLastPacketRSSI() {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    return last_packet_rssi_;
}

float RadioLibRadio::getLastPacketSNR() {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    return last_packet_snr_;
}

bool RadioLibRadio::IsTransmitting() {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    return current_state_ == RadioState::kTransmit;
}

float RadioLibRadio::getFrequency() {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    return current_config_.getFrequency();
}

uint8_t RadioLibRadio::getSpreadingFactor() {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    return current_config_.getSpreadingFactor();
}

float RadioLibRadio::getBandwidth() {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    return current_config_.getBandwidth();
}

uint8_t RadioLibRadio::getCodingRate() {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    return current_config_.getCodingRate();
}

uint8_t RadioLibRadio::getPower() {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    return current_config_.getPower();
}

uint32_t RadioLibRadio::getTimeOnAir(uint8_t length) {
    // Return cached value to avoid SPI access while the radio may be sleeping.
    // The cache is populated once in Begin() when the radio is awake.
    return toa_cache_ms_[length];
}

Result RadioLibRadio::setFrequency(float frequency) {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    current_config_.setFrequency(frequency);
    return current_module_->setFrequency(frequency);
}

Result RadioLibRadio::setSpreadingFactor(uint8_t sf) {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    current_config_.setSpreadingFactor(sf);
    Result result = current_module_->setSpreadingFactor(sf);
    if (result) {
        RefreshToACache();
    }
    return result;
}

Result RadioLibRadio::setBandwidth(float bandwidth) {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    current_config_.setBandwidth(bandwidth);
    Result result = current_module_->setBandwidth(bandwidth);
    if (result) {
        RefreshToACache();
    }
    return result;
}

Result RadioLibRadio::setCodingRate(uint8_t coding_rate) {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    current_config_.setCodingRate(coding_rate);
    Result result = current_module_->setCodingRate(coding_rate);
    if (result) {
        RefreshToACache();
    }
    return result;
}

Result RadioLibRadio::setPower(int8_t power) {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    current_config_.setPower(power);
    return current_module_->setPower(power);
}

Result RadioLibRadio::setSyncWord(uint8_t sync_word) {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    Result result = current_config_.setSyncWord(sync_word);
    if (!result) {
        return result;
    }
    return current_module_->setSyncWord(sync_word);
}

Result RadioLibRadio::setCRC(bool enable) {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    Result result = current_config_.setCRC(enable);
    if (!result) {
        return result;
    }
    result = current_module_->setCRC(enable);
    if (result) {
        RefreshToACache();
    }
    return result;
}

Result RadioLibRadio::setPreambleLength(uint16_t length) {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    Result result = current_config_.setPreambleLength(length);
    if (!result) {
        return result;
    }
    result = current_module_->setPreambleLength(length);
    if (result) {
        RefreshToACache();
    }
    return result;
}

Result RadioLibRadio::setCurrentLimit(float current_limit_ma) {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    current_config_.setCurrentLimit(current_limit_ma);
    return current_module_->setCurrentLimit(current_limit_ma);
}

Result RadioLibRadio::setActionReceive(
    std::function<void(RadioEventPtr)> callback) {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    receive_callback_ = std::move(callback);

    return Result::Success();
}

void RadioLibRadio::SetMessagePool(std::shared_ptr<MessagePool> pool) {
    std::lock_guard<std::mutex> lock(radio_mutex_);
    message_pool_ = std::move(pool);
}

Result RadioLibRadio::setState(RadioState state) {
    switch (state) {
        case RadioState::kReceive:
            return StartReceive();
        case RadioState::kSleep:
            return Sleep();
        case RadioState::kIdle: {
            return Sleep();
        }
        default:
            return Result::Error(LoraMesherErrorCode::kInvalidParameter);
    }
}

bool RadioLibRadio::CreateRadioModule(RadioType type) {
    // Create new module based on type
    switch (type) {
        case RadioType::kSx1276:
#ifdef LORAMESHER_BUILD_ARDUINO
            current_module_ = std::make_unique<LoraMesherSX1276>(
                cs_pin_, di0_pin_, rst_pin_, busy_pin_, spi_);
            break;
#endif  // LORAMESHER_BUILD_ARDUINO
        case RadioType::kSx1278:
#ifdef LORAMESHER_BUILD_ARDUINO
            current_module_ = std::make_unique<LoraMesherSX1278>(
                cs_pin_, di0_pin_, rst_pin_, busy_pin_, spi_);
            break;
#endif  // LORAMESHER_BUILD_ARDUINO
        case RadioType::kSx1262:
#ifdef LORAMESHER_BUILD_ARDUINO
            current_module_ = std::make_unique<LoraMesherSX1262>(
                cs_pin_, di0_pin_, rst_pin_, busy_pin_, spi_);
            break;
#endif  // LORAMESHER_BUILD_ARDUINO
        case RadioType::kSx1268:
#ifdef LORAMESHER_BUILD_ARDUINO
            current_module_ = std::make_unique<LoraMesherSX1268>(
                cs_pin_, di0_pin_, rst_pin_, busy_pin_, spi_);
            break;
#endif  // LORAMESHER_BUILD_ARDUINO
#ifdef DEBUG
        case RadioType::kMockRadio:
            current_module_ = std::make_unique<MockRadio>();
            break;
#endif  // DEBUG
        default:
            LOG_ERROR("Unsupported radio type");
            return false;
    }

    if (!current_module_) {
        LOG_ERROR("Failed to create radio module");
        return false;
    }

    return true;
}

ISR_ATTR RadioLibRadio::HandleInterruptStatic() {
    if (instance_ && instance_->receive_queue_) {
        GetRTOS().NotifyTaskFromISR(instance_->processing_task_);
    }
}

void RadioLibRadio::HandleInterrupt() {
    std::unique_lock<std::mutex> lock(radio_mutex_);
    if (!current_module_) {
        LOG_ERROR("No radio module initialized");
        lock.unlock();
        return;
    }

    // While a frame is in the air the radio raises one interrupt, at its
    // end. This task is also woken when the transmission starts, so the
    // radio is asked whether the frame has left.
    if (transmit_in_air_.load(std::memory_order_acquire)) {
        if (current_module_->IsSendDone()) {
            CompleteTransmitLocked(/*timed_out=*/false);
        }
        return;
    }

    // The interrupt of a frame that was already ended (by the check at its
    // start or by the timeout) can wake this task once more. Until the
    // owner of the radio asks for a state, such a wake reads nothing
    // outside receive.
    const bool after_transmit = wake_after_transmit_;
    if (after_transmit && current_state_ != RadioState::kReceive) {
        return;
    }

    // Check if we received data
    uint8_t length = current_module_->getPacketLength();
    if (length == 0) {
        if (after_transmit) {
            // Receive was started when the frame ended and goes on
            return;
        }
        LOG_DEBUG("No data received");
        current_module_->StartReceive();
        lock.unlock();
        return;
    }

    Result result = current_module_->readData(rx_buffer_, length);
    if (!result) {
        LOG_WARNING("%s", result.GetErrorMessage().c_str());
        current_module_->StartReceive();
        lock.unlock();
        return;
    }

    // LOG_DEBUG("Received data with length %d", length);

    // // Print buffer contents for debugging
    // if (length > 0) {
    //     std::string hex_data;
    //     char hex_byte[4];  // Extra space for the format
    //     for (size_t i = 0; i < length; i++) {
    //         snprintf(hex_byte, sizeof(hex_byte), "%02X ", buffer[i]);
    //         hex_data += hex_byte;
    //     }
    //     LOG_DEBUG("Buffer data (hex): %s", hex_data.c_str());
    // }

    // Update last packet info
    last_packet_rssi_ = current_module_->getRSSI();
    last_packet_snr_ = current_module_->getSNR();

    // A frame with an authentication tag is refused before any parsing
    // unless the protocol asked for such frames
    constexpr size_t kTypeOffset = 4;
    const bool accept_protected = accept_protected_frames_.load();
    const bool is_protected =
        static_cast<size_t>(length) > kTypeOffset &&
        message_type::IsProtectedType(rx_buffer_[kTypeOffset]);
    // A frame of a type a later release will use is dropped here, so it
    // never reaches the protocol and is never forwarded
    if (static_cast<size_t>(length) > kTypeOffset &&
        message_type::IsReservedBulkType(rx_buffer_[kTypeOffset])) {
        ++reserved_type_dropped_;
        LOG_DEBUG("Dropped a frame of the reserved type 0x%02X",
                  rx_buffer_[kTypeOffset]);
        current_module_->StartReceive();
        lock.unlock();
        return;
    }
    if (is_protected && !accept_protected) {
        ++protected_refused_;
        LOG_DEBUG("Dropped a frame with an authentication tag");
        current_module_->StartReceive();
        lock.unlock();
        return;
    }

    // Try to deserialize the received data into a message (zero-copy span)
    std::optional<BaseMessage> message_optional =
        BaseMessage::CreateFromSerialized(
            std::span<const uint8_t>(rx_buffer_, length), accept_protected);
    if (!message_optional) {
        if (is_protected) {
            ++protected_malformed_;
        }
        LOG_ERROR("Failed to deserialize message");
        current_module_->StartReceive();
        lock.unlock();
        return;
    }

    // Add to queue if there's space
    if (GetRTOS().getQueueMessagesWaiting(receive_queue_) >= kMaxQueueSize) {
        LOG_ERROR("Receive queue full");
        current_module_->StartReceive();
        lock.unlock();
        return;
    }

    // A frame that finds no free block in the pool is dropped. The pool
    // counts it.
    RadioEventPtr event;
    MessagePtr message =
        NewMessage(message_pool_.get(), std::move(*message_optional));
    if (message) {
        event = NewRadioEvent(message_pool_.get(), RadioEventType::kReceived,
                              std::move(message));
    }
    if (event && receive_callback_) {
        event->setRssi(last_packet_rssi_);
        event->setSnr(last_packet_snr_);
        receive_callback_(std::move(event));
    }

    // Restart receive mode under lock to prevent SuspendTask() in Sleep()
    // from freezing this task mid-SPI-transfer (SPI bus mutex deadlock)
    current_module_->StartReceive();
    lock.unlock();
}

void RadioLibRadio::HandleTransmitTimeout() {
    if (!transmit_in_air_.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> lock(radio_mutex_);
    // The wait also ends when the task is resumed: only the clock decides
    if (!current_module_ || !transmit_in_air_.load(std::memory_order_acquire) ||
        !utils::TimeReached(
            GetRTOS().getTickCount(),
            transmit_deadline_ms_.load(std::memory_order_acquire))) {
        return;
    }
    CompleteTransmitLocked(/*timed_out=*/true);
}

uint32_t RadioLibRadio::InterruptWaitMs() const {
    if (!transmit_in_air_.load(std::memory_order_acquire)) {
        return MAX_DELAY;
    }
    const int32_t remaining = static_cast<int32_t>(
        transmit_deadline_ms_.load(std::memory_order_acquire) -
        GetRTOS().getTickCount());
    return remaining > 0 ? static_cast<uint32_t>(remaining) : 1;
}

void RadioLibRadio::CompleteTransmitLocked(bool timed_out) {
    // Standby with the interrupt flags cleared, whether the frame left or
    // the radio never reported it
    current_module_->ClearActionSent();
    current_module_->FinishSend();
    current_state_ = RadioState::kIdle;
    transmit_in_air_.store(false, std::memory_order_release);
    if (timed_out) {
        transmits_timed_out_.fetch_add(1, std::memory_order_relaxed);
    } else {
        transmits_completed_.fetch_add(1, std::memory_order_relaxed);
    }

    // A state asked for while the frame was in the air is applied now. This
    // is the radio task, so it is not suspended for it.
    if (has_state_after_transmit_) {
        has_state_after_transmit_ = false;
        if (state_after_transmit_ == RadioState::kReceive) {
            if (current_module_->setActionReceive(HandleInterruptStatic) &&
                current_module_->StartReceive()) {
                current_state_ = RadioState::kReceive;
            }
        } else if (current_module_->Sleep()) {
            current_state_ = RadioState::kSleep;
        }
    }
    wake_after_transmit_ = true;

    // An event that finds no free block in the pool is dropped. The pool
    // counts it.
    RadioEventPtr event = NewRadioEvent(
        message_pool_.get(), timed_out ? RadioEventType::kTransmittedTimeout
                                       : RadioEventType::kTransmitted);
    if (event && receive_callback_) {
        receive_callback_(std::move(event));
    }
}

void RadioLibRadio::ProcessEvents(void* parameters) {
    auto* radio = static_cast<RadioLibRadio*>(parameters);
    if (!radio || !radio->receive_queue_) {
        GetRTOS().DeleteTask(nullptr);
        return;
    }

    char address_str[8];
    snprintf(address_str, sizeof(address_str), "0x%04X", radio->local_address_);
    GetRTOS().SetCurrentTaskNodeAddress(address_str);

    utils::TaskMonitor::RegisterCurrentTask(
        "RadioEvent", config::TaskConfig::kRadioEventStackSize);

    // LOG_DEBUG("Processing events for radio %p", static_cast<void*>(radio));
    while (!GetRTOS().ShouldStopOrPause() && radio->processing_task_) {
        radio->event_task_progress_.LoopPass();
        // The wait ends at the deadline of a frame in the air, and at the
        // watchdog interval when the task is supervised
        const uint32_t watchdog_wait_ms =
            radio->bounded_event_wait_.load()
                ? TaskWatchdogConfig::kRadioEventWaitMs
                : MAX_DELAY;
        os::QueueResult result = GetRTOS().WaitForNotify(
            std::min<uint32_t>(radio->InterruptWaitMs(), watchdog_wait_ms));
        if (result == os::QueueResult::kOk &&
            !radio->event_wait_changed_.exchange(false)) {
            radio->HandleInterrupt();
        } else {
            radio->HandleTransmitTimeout();
        }

        GetRTOS().YieldTask();
    }

    radio->event_task_progress_.Leave();
    LOG_DEBUG("RadioLibRadio event processing task ending");
}

void RadioLibRadio::PrepareTaskWatchdog() {
    // A task that already waits without a timeout is woken once, so that it
    // waits with one from now on. The call comes before the radio starts to
    // receive, so the wake-up cannot stand for an interrupt.
    if (!bounded_event_wait_.exchange(true) && processing_task_) {
        event_wait_changed_.store(true);
        GetRTOS().NotifyTask(processing_task_, 0);
    }
}

void RadioLibRadio::SuspendEventTask() {
    event_task_progress_.BeginHold();
    GetRTOS().SuspendTask(processing_task_);
    event_task_progress_.HoldSuspended(processing_task_);
}

void RadioLibRadio::ResumeEventTask() {
    event_task_progress_.EndHold();
    GetRTOS().ResumeTask(processing_task_);
}

void RadioLibRadio::RefreshToACache() {
    for (size_t i = 0; i < toa_cache_ms_.size(); ++i) {
        toa_cache_ms_[i] =
            current_module_->getTimeOnAir(static_cast<uint8_t>(i));
    }
    // A simulated radio reports a frame at its end
    frame_latency_ms_ =
        current_config_.getRadioType() == RadioType::kMockRadio
            ? 0
            : airtime::FrameLatencyMs(current_config_.getSpreadingFactor(),
                                      current_config_.getBandwidth());
}

}  // namespace radio
}  // namespace loramesher