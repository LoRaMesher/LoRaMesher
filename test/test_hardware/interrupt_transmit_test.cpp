/**
 * @file interrupt_transmit_test.cpp
 * @brief RadioLibRadio::StartSend(): a transmission that returns while the
 *        frame is in the air and ends with an interrupt or a timeout
 *
 * The mock radio module starts a frame and returns at once, like RadioLib's
 * startTransmit. The test plays the radio: it raises the flag of the end of
 * the frame and calls the interrupt handler, or does neither.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "hardware/SPIMock.hpp"
#include "hardware/radiolib/radiolib_radio.hpp"
#include "os/os_port.hpp"
#include "types/messages/base_message.hpp"
#include "types/radio/radio_event.hpp"
#include "utils/logger.hpp"

#include "../test/utils/mock_radio.hpp"
#include "mocks/mock_radio_test_helpers.hpp"

using ::testing::_;
using ::testing::A;
using ::testing::DoAll;
using ::testing::Invoke;
using ::testing::Return;
using ::testing::SaveArg;

namespace loramesher {
namespace radio {
namespace test {

class InterruptTransmitTest : public ::testing::Test {
   protected:
    /// Time on air the mock radio reports for every frame. It is long, so
    /// that a test on a loaded machine never reaches the timeout by chance.
    virtual uint32_t TimeOnAirMs() const { return 5000; }

    std::unique_ptr<SPIClass> spi_;
    std::unique_ptr<RadioLibRadio> radio_;
    RadioConfig config_;

    void (*receive_action_)(void) = nullptr;
    void (*sent_action_)(void) = nullptr;

    /// The flag of the end of a frame, as the radio holds it
    std::atomic<bool> sent_flag_{false};
    std::atomic<int> module_start_send_calls_{0};
    std::atomic<int> module_blocking_send_calls_{0};
    std::atomic<int> module_finish_send_calls_{0};
    std::atomic<int> module_start_receive_calls_{0};
    std::atomic<int> module_sleep_calls_{0};

    std::mutex mutex_;
    std::vector<std::vector<uint8_t>> started_frames_;
    std::vector<RadioEventType> events_;
    std::vector<std::vector<uint8_t>> received_frames_;

    void SetUp() override {
        spi_ = std::make_unique<SPIClass>();
        config_.setRadioType(RadioType::kMockRadio);
        config_.setFrequency(868.0f);
        config_.setSpreadingFactor(7);
        config_.setBandwidth(125.0f);
        config_.setCodingRate(5);
        config_.setPower(17);
        config_.setSyncWord(0x12);
        config_.setCRC(true);
        config_.setPreambleLength(8);

        radio_ = std::make_unique<RadioLibRadio>(5, 4, 14, 15, *spi_);
        ASSERT_TRUE(radio_->Configure(config_));
        auto& mock = GetRadioLibMockForTesting(*radio_);

        EXPECT_CALL(mock, Begin(_)).WillOnce(Return(Result::Success()));
        ON_CALL(mock, getTimeOnAir(_)).WillByDefault(Return(TimeOnAirMs()));
        EXPECT_CALL(mock, Sleep()).WillRepeatedly(Invoke([this]() {
            module_sleep_calls_++;
            return Result::Success();
        }));
        EXPECT_CALL(mock, setActionReceive(A<void (*)(void)>()))
            .WillRepeatedly(
                DoAll(SaveArg<0>(&receive_action_), Return(Result::Success())));
        EXPECT_CALL(mock, ClearActionReceive())
            .WillRepeatedly(Return(Result::Success()));
        EXPECT_CALL(mock, StartReceive()).WillRepeatedly(Invoke([this]() {
            module_start_receive_calls_++;
            return Result::Success();
        }));
        EXPECT_CALL(mock, setActionSent(_))
            .WillRepeatedly(
                DoAll(SaveArg<0>(&sent_action_), Return(Result::Success())));
        EXPECT_CALL(mock, ClearActionSent())
            .WillRepeatedly(Return(Result::Success()));
        EXPECT_CALL(mock, StartSend(_, _))
            .WillRepeatedly(Invoke([this](const uint8_t* data, size_t len) {
                module_start_send_calls_++;
                sent_flag_ = false;
                std::lock_guard<std::mutex> lock(mutex_);
                started_frames_.emplace_back(data, data + len);
                return Result::Success();
            }));
        EXPECT_CALL(mock, Send(_, _))
            .WillRepeatedly(Invoke([this](const uint8_t*, size_t) {
                module_blocking_send_calls_++;
                return Result::Success();
            }));
        EXPECT_CALL(mock, IsSendDone()).WillRepeatedly(Invoke([this]() {
            return sent_flag_.load();
        }));
        EXPECT_CALL(mock, FinishSend()).WillRepeatedly(Invoke([this]() {
            module_finish_send_calls_++;
            sent_flag_ = false;
            return Result::Success();
        }));

        ASSERT_TRUE(radio_->Begin(config_));
        ASSERT_TRUE(radio_->setActionReceive([this](RadioEventPtr event) {
            std::lock_guard<std::mutex> lock(mutex_);
            events_.push_back(event->getType());
            if (event->HasMessage()) {
                received_frames_.push_back(*event->getMessage()->Serialize());
            }
        }));
    }

    void TearDown() override {
        LOG_FLUSH();
        radio_.reset();
        spi_.reset();
    }

    /// The radio reports the end of the frame: flag and interrupt
    void RaiseSentInterrupt() {
        sent_flag_ = true;
        ASSERT_NE(sent_action_, nullptr);
        sent_action_();
    }

    size_t EventCount() {
        std::lock_guard<std::mutex> lock(mutex_);
        return events_.size();
    }

    RadioEventType EventAt(size_t index) {
        std::lock_guard<std::mutex> lock(mutex_);
        return events_.at(index);
    }

    /// Waits until the radio task has delivered @p count events
    bool WaitForEvents(size_t count, uint32_t timeout_ms = 2000) {
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(timeout_ms);
        while (std::chrono::steady_clock::now() < deadline) {
            if (EventCount() >= count) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return EventCount() >= count;
    }

    static std::vector<uint8_t> Frame(uint8_t seed = 1, size_t size = 24) {
        std::vector<uint8_t> frame(size);
        for (size_t i = 0; i < size; i++) {
            frame[i] = static_cast<uint8_t>(seed + i);
        }
        return frame;
    }
};

TEST_F(InterruptTransmitTest, StartSendReturnsWhileTheFrameIsInTheAir) {
    const std::vector<uint8_t> frame = Frame();
    ASSERT_TRUE(radio_->StartSend(frame.data(), frame.size()));

    // The call is back and the frame has not left: the caller goes on
    EXPECT_TRUE(radio_->IsTransmitting());
    EXPECT_EQ(radio_->getState(), RadioState::kTransmit);
    EXPECT_EQ(EventCount(), 0u);
    EXPECT_EQ(module_start_send_calls_, 1);
    EXPECT_EQ(module_blocking_send_calls_, 0);
    EXPECT_EQ(module_finish_send_calls_, 0);
    ASSERT_EQ(started_frames_.size(), 1u);
    EXPECT_EQ(started_frames_[0], frame);

    // The caller uses the radio object while the frame is in the air
    EXPECT_EQ(radio_->getTimeOnAir(24), TimeOnAirMs());
    EXPECT_EQ(radio_->GetTransmitStats().started, 1u);
    EXPECT_EQ(radio_->GetTransmitStats().completed, 0u);
    EXPECT_EQ(EventCount(), 0u);
    EXPECT_TRUE(radio_->IsTransmitting());

    RaiseSentInterrupt();
    ASSERT_TRUE(WaitForEvents(1));
}

TEST_F(InterruptTransmitTest, TheInterruptOfTheRadioDeliversTheEvent) {
    const std::vector<uint8_t> frame = Frame();
    ASSERT_TRUE(radio_->StartSend(frame.data(), frame.size()));

    RaiseSentInterrupt();
    ASSERT_TRUE(WaitForEvents(1));

    EXPECT_EQ(EventAt(0), RadioEventType::kTransmitted);
    EXPECT_FALSE(radio_->IsTransmitting());
    EXPECT_EQ(radio_->getState(), RadioState::kIdle);
    EXPECT_EQ(module_finish_send_calls_, 1);
    const TransmitStats stats = radio_->GetTransmitStats();
    EXPECT_EQ(stats.started, 1u);
    EXPECT_EQ(stats.completed, 1u);
    EXPECT_EQ(stats.timed_out, 0u);
}

TEST_F(InterruptTransmitTest, AWakeWithoutTheFlagDoesNotEndTheFrame) {
    const std::vector<uint8_t> frame = Frame();
    ASSERT_TRUE(radio_->StartSend(frame.data(), frame.size()));

    // An interrupt line that rises while the radio still sends
    ASSERT_NE(sent_action_, nullptr);
    sent_action_();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));

    EXPECT_EQ(EventCount(), 0u);
    EXPECT_TRUE(radio_->IsTransmitting());
    EXPECT_EQ(module_finish_send_calls_, 0);

    RaiseSentInterrupt();
    ASSERT_TRUE(WaitForEvents(1));
    EXPECT_EQ(EventAt(0), RadioEventType::kTransmitted);
}

/// A short frame, for the tests that wait for the timeout
class InterruptTransmitTimeoutTest : public InterruptTransmitTest {
   protected:
    uint32_t TimeOnAirMs() const override { return 150; }
};

TEST_F(InterruptTransmitTimeoutTest,
       AFrameWithoutInterruptIsEndedByTheTimeout) {
    const std::vector<uint8_t> frame = Frame();
    const auto start = std::chrono::steady_clock::now();
    ASSERT_TRUE(radio_->StartSend(frame.data(), frame.size()));

    // The interrupt never comes
    ASSERT_TRUE(WaitForEvents(1, 3000));
    const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start);

    EXPECT_EQ(EventAt(0), RadioEventType::kTransmittedTimeout);
    // Not before the time on air plus the margin
    EXPECT_GE(waited.count(), static_cast<long>(TimeOnAirMs()));
    EXPECT_FALSE(radio_->IsTransmitting());
    EXPECT_EQ(radio_->getState(), RadioState::kIdle);
    EXPECT_EQ(module_finish_send_calls_, 1);
    const TransmitStats stats = radio_->GetTransmitStats();
    EXPECT_EQ(stats.started, 1u);
    EXPECT_EQ(stats.completed, 0u);
    EXPECT_EQ(stats.timed_out, 1u);

    // No second event follows from the same frame
    std::this_thread::sleep_for(std::chrono::milliseconds(
        TimeOnAirMs() + RadioLibRadio::kTransmitDoneMarginMs + 80));
    EXPECT_EQ(EventCount(), 1u);

    // The radio transmits and receives again. The frame is short, so on a
    // loaded machine its timeout can come before the test raises the
    // interrupt: the test then sends another one.
    bool ended_by_interrupt = false;
    for (size_t attempt = 0; attempt < 10 && !ended_by_interrupt; attempt++) {
        const size_t events_before = EventCount();
        ASSERT_TRUE(radio_->StartSend(frame.data(), frame.size()));
        RaiseSentInterrupt();
        ASSERT_TRUE(WaitForEvents(events_before + 1));
        ended_by_interrupt =
            EventAt(events_before) == RadioEventType::kTransmitted;
    }
    EXPECT_TRUE(ended_by_interrupt);
    ASSERT_TRUE(radio_->StartReceive());
    EXPECT_EQ(radio_->getState(), RadioState::kReceive);
}

TEST_F(InterruptTransmitTest, ASecondFrameWhileOneIsInTheAirIsRefused) {
    const std::vector<uint8_t> frame = Frame();
    ASSERT_TRUE(radio_->StartSend(frame.data(), frame.size()));

    Result second = radio_->StartSend(frame.data(), frame.size());
    EXPECT_EQ(second.getErrorCode(), LoraMesherErrorCode::kBusyError);
    Result blocking = radio_->Send(frame.data(), frame.size());
    EXPECT_EQ(blocking.getErrorCode(), LoraMesherErrorCode::kBusyError);
    EXPECT_EQ(module_start_send_calls_, 1);
    EXPECT_EQ(module_blocking_send_calls_, 0);
    EXPECT_TRUE(radio_->IsTransmitting());

    RaiseSentInterrupt();
    ASSERT_TRUE(WaitForEvents(1));
    EXPECT_TRUE(radio_->StartSend(frame.data(), frame.size()));
    RaiseSentInterrupt();
    ASSERT_TRUE(WaitForEvents(2));
}

TEST_F(InterruptTransmitTest, ReceiveAskedDuringAFrameStartsWhenItHasLeft) {
    const std::vector<uint8_t> frame = Frame();
    ASSERT_TRUE(radio_->StartSend(frame.data(), frame.size()));
    const int receive_calls_before = module_start_receive_calls_;

    // The slot ended and the next one listens: the frame is not cut short
    ASSERT_TRUE(radio_->StartReceive());
    EXPECT_EQ(module_start_receive_calls_, receive_calls_before);
    EXPECT_EQ(radio_->getState(), RadioState::kTransmit);
    EXPECT_EQ(module_finish_send_calls_, 0);

    RaiseSentInterrupt();
    ASSERT_TRUE(WaitForEvents(1));
    EXPECT_EQ(EventAt(0), RadioEventType::kTransmitted);
    EXPECT_EQ(module_start_receive_calls_, receive_calls_before + 1);
    EXPECT_EQ(radio_->getState(), RadioState::kReceive);
    EXPECT_NE(receive_action_, nullptr);
}

TEST_F(InterruptTransmitTest, SleepAskedDuringAFrameIsAppliedWhenItHasLeft) {
    const std::vector<uint8_t> frame = Frame();
    ASSERT_TRUE(radio_->StartSend(frame.data(), frame.size()));
    const int sleep_calls_before = module_sleep_calls_;

    ASSERT_TRUE(radio_->Sleep());
    EXPECT_EQ(module_sleep_calls_, sleep_calls_before);
    EXPECT_EQ(radio_->getState(), RadioState::kTransmit);

    RaiseSentInterrupt();
    ASSERT_TRUE(WaitForEvents(1));
    EXPECT_EQ(module_sleep_calls_, sleep_calls_before + 1);
    EXPECT_EQ(radio_->getState(), RadioState::kSleep);

    // The sleeping radio wakes for the next frame and for receive
    ASSERT_TRUE(radio_->StartSend(frame.data(), frame.size()));
    RaiseSentInterrupt();
    ASSERT_TRUE(WaitForEvents(2));
    ASSERT_TRUE(radio_->StartReceive());
    EXPECT_EQ(radio_->getState(), RadioState::kReceive);
}

TEST_F(InterruptTransmitTest, AFrameIsReceivedRightAfterATransmit) {
    const std::vector<uint8_t> payload{1, 2, 3, 4};
    auto incoming =
        BaseMessage::Create(0x1234, 0x5678, MessageType::DATA, payload);
    ASSERT_TRUE(incoming.has_value());
    const std::vector<uint8_t> incoming_bytes = *incoming->Serialize();

    // The radio holds one frame from the moment the test says so until it
    // is read
    std::atomic<bool> frame_waiting{false};
    auto& mock = GetRadioLibMockForTesting(*radio_);
    EXPECT_CALL(mock, getPacketLength())
        .WillRepeatedly(Invoke([&incoming_bytes, &frame_waiting]() {
            return frame_waiting.load()
                       ? static_cast<uint8_t>(incoming_bytes.size())
                       : uint8_t{0};
        }));
    EXPECT_CALL(mock, readData(_, _))
        .WillRepeatedly(Invoke(
            [&incoming_bytes, &frame_waiting](uint8_t* data, size_t len) {
                if (len < incoming_bytes.size()) {
                    return Result::Error(LoraMesherErrorCode::kBufferOverflow);
                }
                std::copy(incoming_bytes.begin(), incoming_bytes.end(), data);
                frame_waiting = false;
                return Result::Success();
            }));

    // Transmit from a sleeping radio, as in a transmit slot
    ASSERT_TRUE(radio_->Sleep());
    const std::vector<uint8_t> frame = Frame();
    ASSERT_TRUE(radio_->StartSend(frame.data(), frame.size()));
    RaiseSentInterrupt();
    ASSERT_TRUE(WaitForEvents(1));
    EXPECT_EQ(EventAt(0), RadioEventType::kTransmitted);

    // The next slot listens and a frame arrives
    ASSERT_TRUE(radio_->StartReceive());
    ASSERT_NE(receive_action_, nullptr);
    frame_waiting = true;
    receive_action_();
    ASSERT_TRUE(WaitForEvents(2));
    EXPECT_EQ(EventAt(1), RadioEventType::kReceived);
    ASSERT_EQ(received_frames_.size(), 1u);
    EXPECT_EQ(received_frames_[0], incoming_bytes);
    EXPECT_EQ(radio_->getState(), RadioState::kReceive);

    // The radio task ends here, while the objects the expectations refer to
    // exist
    radio_.reset();
}

TEST_F(InterruptTransmitTest, ALateWakeOfAnEndedFrameChangesNothing) {
    const std::vector<uint8_t> frame = Frame();
    auto& mock = GetRadioLibMockForTesting(*radio_);
    EXPECT_CALL(mock, getPacketLength()).Times(0);
    EXPECT_CALL(mock, readData(_, _)).Times(0);

    ASSERT_TRUE(radio_->StartSend(frame.data(), frame.size()));
    RaiseSentInterrupt();
    ASSERT_TRUE(WaitForEvents(1));
    ASSERT_EQ(radio_->getState(), RadioState::kIdle);
    const int receive_calls_before = module_start_receive_calls_;

    // The interrupt line of the ended frame wakes the radio task again. The
    // radio is not receiving, so nothing is read and receive is not started.
    ASSERT_NE(sent_action_, nullptr);
    sent_action_();
    std::this_thread::sleep_for(std::chrono::milliseconds(30));

    EXPECT_EQ(EventCount(), 1u);
    EXPECT_EQ(module_start_receive_calls_, receive_calls_before);
    EXPECT_EQ(radio_->getState(), RadioState::kIdle);
}

TEST_F(InterruptTransmitTest, AFrameThatCannotStartLeavesTheRadioUsable) {
    auto& mock = GetRadioLibMockForTesting(*radio_);
    EXPECT_CALL(mock, StartSend(_, _))
        .WillOnce(Return(Result::Error(LoraMesherErrorCode::kHardwareError)))
        .WillRepeatedly(Return(Result::Success()));

    ASSERT_TRUE(radio_->StartReceive());
    const std::vector<uint8_t> frame = Frame();
    Result failed = radio_->StartSend(frame.data(), frame.size());
    EXPECT_EQ(failed.getErrorCode(), LoraMesherErrorCode::kHardwareError);
    EXPECT_FALSE(radio_->IsTransmitting());
    EXPECT_EQ(radio_->GetTransmitStats().started, 0u);

    // Receive is armed again when asked for, and the next frame starts
    const int receive_calls_before = module_start_receive_calls_;
    ASSERT_TRUE(radio_->StartReceive());
    EXPECT_EQ(module_start_receive_calls_, receive_calls_before + 1);
    EXPECT_TRUE(radio_->StartSend(frame.data(), frame.size()));
    RaiseSentInterrupt();
    ASSERT_TRUE(WaitForEvents(1));

    // No event came for the frame that did not start
    EXPECT_EQ(EventCount(), 1u);
}

TEST_F(InterruptTransmitTest, TheRadioReportsWhatItsModuleCanDo) {
    auto& mock = GetRadioLibMockForTesting(*radio_);

    // A module that says nothing can only send and wait
    EXPECT_FALSE(radio_->SupportsStartSend());

    EXPECT_CALL(mock, SupportsStartSend()).WillRepeatedly(Return(true));
    EXPECT_TRUE(radio_->SupportsStartSend());
}

TEST_F(InterruptTransmitTest, AnEmptyFrameIsRefused) {
    const std::vector<uint8_t> frame = Frame();
    Result empty = radio_->StartSend(frame.data(), 0);
    EXPECT_EQ(empty.getErrorCode(), LoraMesherErrorCode::kInvalidParameter);
    EXPECT_FALSE(radio_->IsTransmitting());
    EXPECT_EQ(module_start_send_calls_, 0);
}

}  // namespace test
}  // namespace radio
}  // namespace loramesher
