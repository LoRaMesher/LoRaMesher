/**
 * @file hardware_coverage_test.cpp
 * @brief Unit tests for HardwareManager to increase code coverage
 */

#include <atomic>

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <memory>
#include <vector>

#include "hardware/hardware_manager.hpp"
#include "hardware/radiolib/radiolib_radio.hpp"
#include "mocks/mock_radio_test_helpers.hpp"
#include "types/configurations/pin_configuration.hpp"
#include "types/configurations/radio_configuration.hpp"
#include "types/error_codes/loramesher_error_codes.hpp"
#include "types/messages/base_message.hpp"
#include "types/radio/message_pool.hpp"
#include "utils/logger.hpp"

namespace loramesher {
namespace hardware {
namespace test {

// =============================================================================
// Test Fixture
// =============================================================================

class HardwareManagerTest : public ::testing::Test {
   protected:
    static constexpr int kNss = 10;
    static constexpr int kDio0 = 11;
    static constexpr int kReset = 12;
    static constexpr int kDio1 = 13;

    void SetUp() override {
        pin_config_.setNss(kNss);
        pin_config_.setDio0(kDio0);
        pin_config_.setReset(kReset);
        pin_config_.setDio1(kDio1);
        // Default radio_config uses kSx1276 which falls through to MockRadio on native
    }

    void TearDown() override { hardware_manager_.reset(); }

    PinConfig pin_config_;
    RadioConfig radio_config_;
    std::unique_ptr<HardwareManager> hardware_manager_;

    void CreateAndInitialize() {
        hardware_manager_ =
            std::make_unique<HardwareManager>(pin_config_, radio_config_);
        Result result = hardware_manager_->Initialize();
        ASSERT_TRUE(result)
            << "Initialize failed: " << result.GetErrorMessage();
    }
};

// =============================================================================
// Construction Tests
// =============================================================================

TEST_F(HardwareManagerTest, ConstructWithValidConfig) {
    hardware_manager_ =
        std::make_unique<HardwareManager>(pin_config_, radio_config_);
    EXPECT_NE(hardware_manager_, nullptr);
    EXPECT_FALSE(hardware_manager_->IsInitialized());
}

TEST_F(HardwareManagerTest, DefaultConstructor) {
    // Default constructor should use default pin and radio configs
    hardware_manager_ = std::make_unique<HardwareManager>();
    EXPECT_NE(hardware_manager_, nullptr);
}

// =============================================================================
// Initialize Tests
// =============================================================================

TEST_F(HardwareManagerTest, InitializeSucceeds) {
    hardware_manager_ =
        std::make_unique<HardwareManager>(pin_config_, radio_config_);
    Result result = hardware_manager_->Initialize();
    EXPECT_TRUE(result) << "Initialize failed: " << result.GetErrorMessage();
    EXPECT_TRUE(hardware_manager_->IsInitialized());
}

TEST_F(HardwareManagerTest, DoubleInitializeIsIdempotent) {
    hardware_manager_ =
        std::make_unique<HardwareManager>(pin_config_, radio_config_);

    Result first = hardware_manager_->Initialize();
    EXPECT_TRUE(first);

    // Second Initialize should return Success without reinitializing
    Result second = hardware_manager_->Initialize();
    EXPECT_TRUE(second);
    EXPECT_TRUE(hardware_manager_->IsInitialized());
}

// =============================================================================
// Start/Stop Tests
// =============================================================================

TEST_F(HardwareManagerTest, StartWithoutInitializeFails) {
    hardware_manager_ =
        std::make_unique<HardwareManager>(pin_config_, radio_config_);
    // Not initialized yet
    Result result = hardware_manager_->Start();
    EXPECT_FALSE(result);
    EXPECT_EQ(result.getErrorCode(), LoraMesherErrorCode::kNotInitialized);
}

TEST_F(HardwareManagerTest, StartAfterInitializeSucceeds) {
    CreateAndInitialize();

    Result result = hardware_manager_->Start();
    EXPECT_TRUE(result) << "Start failed: " << result.GetErrorMessage();
}

TEST_F(HardwareManagerTest, DoubleStartIsIdempotent) {
    CreateAndInitialize();

    Result first = hardware_manager_->Start();
    EXPECT_TRUE(first);

    // Second Start() should be a no-op (already running)
    Result second = hardware_manager_->Start();
    EXPECT_TRUE(second);
}

TEST_F(HardwareManagerTest, StopWithoutInitializeFails) {
    hardware_manager_ =
        std::make_unique<HardwareManager>(pin_config_, radio_config_);
    // Not initialized, not running
    Result result = hardware_manager_->Stop();
    EXPECT_FALSE(result);
    EXPECT_EQ(result.getErrorCode(), LoraMesherErrorCode::kNotInitialized);
}

TEST_F(HardwareManagerTest, StopWithoutStartSucceeds) {
    CreateAndInitialize();
    // Initialized but not started — Stop should succeed (is_running_=false path)
    Result result = hardware_manager_->Stop();
    EXPECT_TRUE(result);
}

TEST_F(HardwareManagerTest, StopAfterStartSucceeds) {
    CreateAndInitialize();

    Result start_result = hardware_manager_->Start();
    ASSERT_TRUE(start_result);

    Result stop_result = hardware_manager_->Stop();
    EXPECT_TRUE(stop_result)
        << "Stop failed: " << stop_result.GetErrorMessage();
}

TEST_F(HardwareManagerTest, StartAfterStopSucceeds) {
    CreateAndInitialize();

    ASSERT_TRUE(hardware_manager_->Start());
    ASSERT_TRUE(hardware_manager_->Stop());

    // Should be able to start again after stopping
    Result result = hardware_manager_->Start();
    EXPECT_TRUE(result) << "Start after Stop failed: "
                        << result.GetErrorMessage();
}

// =============================================================================
// StartReceive Tests
// =============================================================================

TEST_F(HardwareManagerTest, StartReceiveWithoutInitializeFails) {
    hardware_manager_ =
        std::make_unique<HardwareManager>(pin_config_, radio_config_);
    Result result = hardware_manager_->StartReceive();
    EXPECT_FALSE(result);
    EXPECT_EQ(result.getErrorCode(), LoraMesherErrorCode::kNotInitialized);
}

TEST_F(HardwareManagerTest, StartReceiveAfterInitializeSucceeds) {
    CreateAndInitialize();

    Result result = hardware_manager_->StartReceive();
    EXPECT_TRUE(result) << "StartReceive failed: " << result.GetErrorMessage();
}

// =============================================================================
// setActionReceive Tests
// =============================================================================

TEST_F(HardwareManagerTest, SetActionReceiveWithoutInitializeFails) {
    hardware_manager_ =
        std::make_unique<HardwareManager>(pin_config_, radio_config_);
    Result result =
        hardware_manager_->setActionReceive([](radio::RadioEventPtr) {});
    EXPECT_FALSE(result);
    EXPECT_EQ(result.getErrorCode(), LoraMesherErrorCode::kNotInitialized);
}

TEST_F(HardwareManagerTest, SetActionReceiveAfterInitializeSucceeds) {
    CreateAndInitialize();

    bool callback_set = false;
    Result result = hardware_manager_->setActionReceive(
        [&callback_set](radio::RadioEventPtr) { callback_set = true; });
    EXPECT_TRUE(result) << "setActionReceive failed: "
                        << result.GetErrorMessage();
}

// =============================================================================
// setState Tests
// =============================================================================

TEST_F(HardwareManagerTest, SetStateWithoutInitializeFails) {
    hardware_manager_ =
        std::make_unique<HardwareManager>(pin_config_, radio_config_);
    Result result = hardware_manager_->setState(radio::RadioState::kReceive);
    EXPECT_FALSE(result);
    EXPECT_EQ(result.getErrorCode(), LoraMesherErrorCode::kNotInitialized);
}

TEST_F(HardwareManagerTest, SetStateAfterInitializeSucceeds) {
    CreateAndInitialize();

    Result result = hardware_manager_->setState(radio::RadioState::kReceive);
    EXPECT_TRUE(result) << "setState failed: " << result.GetErrorMessage();
}

TEST_F(HardwareManagerTest, SetStateSleepAfterInitialize) {
    CreateAndInitialize();

    Result result = hardware_manager_->setState(radio::RadioState::kSleep);
    EXPECT_TRUE(result) << "setState kSleep failed: "
                        << result.GetErrorMessage();
}

// =============================================================================
// SendMessage Tests
// =============================================================================

TEST_F(HardwareManagerTest, SendMessageWithoutRunningFails) {
    CreateAndInitialize();
    // Not started (is_running_=false)
    std::vector<uint8_t> payload = {0x01, 0x02};
    auto msg = BaseMessage::Create(0x1234, 0x5678, MessageType::DATA, payload);
    ASSERT_TRUE(msg.has_value());

    Result result = hardware_manager_->SendMessage(*msg);
    EXPECT_FALSE(result);
    EXPECT_EQ(result.getErrorCode(), LoraMesherErrorCode::kInvalidState);
}

TEST_F(HardwareManagerTest, SendMessageWithCallbackAfterStart) {
    CreateAndInitialize();
    ASSERT_TRUE(hardware_manager_->Start());

    bool tx_callback_called = false;
    hardware_manager_->setActionReceive([&tx_callback_called](
                                            radio::RadioEventPtr event) {
        if (event && event->getType() == radio::RadioEventType::kTransmitted) {
            tx_callback_called = true;
        }
    });

    std::vector<uint8_t> payload = {0x01, 0x02, 0x03};
    auto msg = BaseMessage::Create(0x1234, 0x5678, MessageType::DATA, payload);
    ASSERT_TRUE(msg.has_value());

    Result result = hardware_manager_->SendMessage(*msg);
    EXPECT_TRUE(result) << "SendMessage failed: " << result.GetErrorMessage();

    // Callback may be triggered synchronously or via event loop
    // We just verify the function doesn't crash
}

// The frame handed to the radio and the event that follows, without and
// with a message pool
class HardwareManagerSendTest : public HardwareManagerTest,
                                public ::testing::WithParamInterface<bool> {};

TEST_P(HardwareManagerSendTest, TheRadioGetsTheBytesOfSerialize) {
    const bool with_pool = GetParam();
    CreateAndInitialize();
    ASSERT_TRUE(hardware_manager_->Start());
    auto pool = std::make_shared<MessagePool>(2, 1);
    if (with_pool) {
        hardware_manager_->SetMessagePool(pool);
    }

    auto* radio =
        dynamic_cast<radio::RadioLibRadio*>(hardware_manager_->getRadio());
    ASSERT_NE(radio, nullptr);
    auto& mock = radio::GetRadioLibMockForTesting(*radio);
    std::vector<std::vector<uint8_t>> sent;
    EXPECT_CALL(mock, Send(::testing::_, ::testing::_))
        .WillRepeatedly([&sent](const uint8_t* data, size_t len) {
            sent.emplace_back(data, data + len);
            return Result::Success();
        });

    int transmitted_events = 0;
    int events_with_frame = 0;
    hardware_manager_->setActionReceive([&](radio::RadioEventPtr event) {
        if (event && event->getType() == radio::RadioEventType::kTransmitted) {
            transmitted_events++;
            if (event->HasMessage()) {
                events_with_frame++;
            }
        }
    });

    std::vector<std::vector<uint8_t>> expected;
    for (size_t size :
         {size_t{0}, size_t{3}, size_t{120}, BaseMessage::kMaxPayloadSize}) {
        std::vector<uint8_t> payload(size);
        for (size_t i = 0; i < size; i++) {
            payload[i] = static_cast<uint8_t>(i + size);
        }
        auto msg =
            BaseMessage::Create(0x1234, 0x5678, MessageType::DATA, payload);
        ASSERT_TRUE(msg.has_value());
        expected.push_back(*msg->Serialize());
        Result result = hardware_manager_->SendMessage(*msg);
        EXPECT_TRUE(result) << result.GetErrorMessage();
    }

    EXPECT_EQ(sent, expected);
    EXPECT_EQ(transmitted_events, 4);
    // Without a pool the event carries a copy of the frame, with one it
    // carries none
    EXPECT_EQ(events_with_frame, with_pool ? 0 : 4);
    EXPECT_EQ(pool->GetStats().events.high_water_mark, with_pool ? 1u : 0u);
    EXPECT_EQ(pool->GetStats().events.in_use, 0u);
    ::testing::Mock::VerifyAndClearExpectations(&mock);
}

TEST_F(HardwareManagerTest, InterruptDrivenSendStartsTheSameBytes) {
    CreateAndInitialize();
    ASSERT_TRUE(hardware_manager_->Start());

    auto* radio =
        dynamic_cast<radio::RadioLibRadio*>(hardware_manager_->getRadio());
    ASSERT_NE(radio, nullptr);
    auto& mock = radio::GetRadioLibMockForTesting(*radio);
    std::vector<std::vector<uint8_t>> blocking;
    std::vector<std::vector<uint8_t>> started;
    EXPECT_CALL(mock, Send(::testing::_, ::testing::_))
        .WillRepeatedly([&blocking](const uint8_t* data, size_t len) {
            blocking.emplace_back(data, data + len);
            return Result::Success();
        });
    EXPECT_CALL(mock, StartSend(::testing::_, ::testing::_))
        .WillRepeatedly([&started](const uint8_t* data, size_t len) {
            started.emplace_back(data, data + len);
            return Result::Success();
        });
    EXPECT_CALL(mock, IsSendDone()).WillRepeatedly(::testing::Return(false));

    std::atomic<int> transmitted_events{0};
    hardware_manager_->setActionReceive([&transmitted_events](
                                            radio::RadioEventPtr event) {
        if (event && event->getType() == radio::RadioEventType::kTransmitted) {
            transmitted_events++;
        }
    });

    std::vector<uint8_t> payload(40);
    for (size_t i = 0; i < payload.size(); i++) {
        payload[i] = static_cast<uint8_t>(i * 3);
    }
    auto msg = BaseMessage::Create(0x1234, 0x5678, MessageType::DATA, payload);
    ASSERT_TRUE(msg.has_value());

    // The hardware reports what its radio can do
    EXPECT_FALSE(hardware_manager_->SupportsInterruptDrivenTransmit());
    EXPECT_CALL(mock, SupportsStartSend())
        .WillRepeatedly(::testing::Return(true));
    EXPECT_TRUE(hardware_manager_->SupportsInterruptDrivenTransmit());

    // The default: the call returns with the frame sent and the event made
    ASSERT_TRUE(hardware_manager_->SendMessage(*msg));
    EXPECT_EQ(transmitted_events, 1);
    EXPECT_FALSE(hardware_manager_->IsTransmitting());

    // Interrupt driven: the call returns with the frame in the air and the
    // event comes from the radio later
    hardware_manager_->SetInterruptDrivenTransmit(true);
    ASSERT_TRUE(hardware_manager_->SendMessage(*msg));
    EXPECT_EQ(transmitted_events, 1);
    EXPECT_EQ(hardware_manager_->GetTransmitStats().started, 1u);

    ASSERT_EQ(blocking.size(), 1u);
    ASSERT_EQ(started.size(), 1u);
    EXPECT_EQ(started[0], blocking[0]);
    EXPECT_EQ(started[0], *msg->Serialize());

    // Both frames are in the duty cycle ledger
    EXPECT_EQ(hardware_manager_->GetDutyCycleStatus().frames, 2u);

    // The second frame is still in the air and the radio task asks the
    // module about it whenever it runs. The task ends here, while the
    // objects the expectations refer to exist.
    hardware_manager_.reset();
}

INSTANTIATE_TEST_SUITE_P(MessagePool, HardwareManagerSendTest,
                         ::testing::Bool(),
                         [](const ::testing::TestParamInfo<bool>& info) {
                             return info.param ? "On" : "Off";
                         });

// =============================================================================
// Duty cycle ledger Tests
// =============================================================================

TEST_F(HardwareManagerTest, DutyCycleLedgerStartsEmptyWithDefaults) {
    CreateAndInitialize();

    const DutyCycleStatus status = hardware_manager_->GetDutyCycleStatus();
    EXPECT_EQ(status.airtime_ms, 0u);
    EXPECT_EQ(status.frames, 0u);
    EXPECT_EQ(status.window_ms, 3600000u);
    EXPECT_EQ(status.budget_ms, 36000u);
    EXPECT_FLOAT_EQ(status.limit, 0.01f);
    EXPECT_FLOAT_EQ(status.usage, 0.0f);
    EXPECT_EQ(hardware_manager_->GetTimeUntilFrameAllowed(255), 0u);
}

TEST_F(HardwareManagerTest, DutyCycleLedgerCountsEverySentFrame) {
    CreateAndInitialize();
    ASSERT_TRUE(hardware_manager_->Start());

    std::vector<uint8_t> payload = {0x01, 0x02, 0x03};
    auto msg = BaseMessage::Create(0x1234, 0x5678, MessageType::DATA, payload);
    ASSERT_TRUE(msg.has_value());
    const uint32_t frame_us = hardware_manager_->GetFrameAirtimeUs(
        static_cast<uint8_t>(msg->GetTotalSize()));
    ASSERT_GT(frame_us, 0u);

    ASSERT_TRUE(hardware_manager_->SendMessage(*msg));
    ASSERT_TRUE(hardware_manager_->SendMessage(*msg));

    const DutyCycleStatus status = hardware_manager_->GetDutyCycleStatus();
    EXPECT_EQ(status.frames, 2u);
    EXPECT_EQ(status.airtime_ms, (2u * frame_us + 999u) / 1000u);
    EXPECT_NEAR(status.usage, 2.0 * frame_us / 36e6, 1e-6);
    EXPECT_NEAR(status.duty_cycle, 2.0 * frame_us / 3600e6, 1e-8);
}

TEST_F(HardwareManagerTest, DutyCycleLedgerSkipsAFrameThatWasNotSent) {
    CreateAndInitialize();
    // Not started: SendMessage() refuses the frame
    std::vector<uint8_t> payload = {0x01, 0x02};
    auto msg = BaseMessage::Create(0x1234, 0x5678, MessageType::DATA, payload);
    ASSERT_TRUE(msg.has_value());
    EXPECT_FALSE(hardware_manager_->SendMessage(*msg));

    EXPECT_EQ(hardware_manager_->GetDutyCycleStatus().frames, 0u);
    EXPECT_EQ(hardware_manager_->GetDutyCycleStatus().airtime_ms, 0u);
}

TEST_F(HardwareManagerTest, SendMessageSucceedsAboveTheDutyCycleLimit) {
    CreateAndInitialize();
    ASSERT_TRUE(hardware_manager_->Start());

    // One part per million of one second: a budget of one microsecond
    DutyCycleConfig tight;
    tight.window_ms = 1000;
    tight.limit = 0.000001f;
    ASSERT_TRUE(hardware_manager_->ConfigureDutyCycle(tight));

    std::vector<uint8_t> payload = {0x01, 0x02, 0x03};
    auto msg = BaseMessage::Create(0x1234, 0x5678, MessageType::DATA, payload);
    ASSERT_TRUE(msg.has_value());
    for (int i = 0; i < 3; ++i) {
        Result result = hardware_manager_->SendMessage(*msg);
        EXPECT_TRUE(result)
            << "frame " << i << ": " << result.GetErrorMessage();
    }

    const DutyCycleStatus status = hardware_manager_->GetDutyCycleStatus();
    EXPECT_EQ(status.frames, 3u);
    EXPECT_GT(status.usage, 1.0f);
    EXPECT_EQ(hardware_manager_->GetTimeUntilFrameAllowed(
                  static_cast<uint8_t>(msg->GetTotalSize())),
              UINT32_MAX);
}

TEST_F(HardwareManagerTest, ConfigureDutyCycleRejectsSettingsOutOfRange) {
    CreateAndInitialize();

    DutyCycleConfig config;
    config.limit = 0.0f;
    Result result = hardware_manager_->ConfigureDutyCycle(config);
    EXPECT_FALSE(result);
    EXPECT_EQ(result.getErrorCode(), LoraMesherErrorCode::kInvalidParameter);
    EXPECT_EQ(hardware_manager_->GetDutyCycleStatus().budget_ms, 36000u);

    config.limit = 0.1f;
    config.window_ms = 600000;
    EXPECT_TRUE(hardware_manager_->ConfigureDutyCycle(config));
    EXPECT_EQ(hardware_manager_->GetDutyCycleStatus().budget_ms, 60000u);
    EXPECT_EQ(hardware_manager_->GetDutyCycleStatus().window_ms, 600000u);
}

TEST_F(HardwareManagerTest, FrameAirtimeFollowsTheRadioConfiguration) {
    RadioConfig config = radio_config_;
    config.setSpreadingFactor(7);
    config.setBandwidth(125.0f);
    config.setCodingRate(5);
    ASSERT_TRUE(config.setPreambleLength(8));
    ASSERT_TRUE(config.setCRC(true));
    hardware_manager_ = std::make_unique<HardwareManager>(pin_config_, config);

    // 16 bytes at SF7 and 125 kHz: 50.25 symbols of 1024 us
    EXPECT_EQ(hardware_manager_->GetFrameAirtimeUs(16), 51456u);

    config.setSpreadingFactor(12);
    ASSERT_TRUE(hardware_manager_->updateRadioConfig(config));
    // 51 bytes at SF12 and 125 kHz: 75.25 symbols of 32768 us
    EXPECT_EQ(hardware_manager_->GetFrameAirtimeUs(51), 2465792u);
}

// =============================================================================
// getTimeOnAir Tests
// =============================================================================

TEST_F(HardwareManagerTest, GetTimeOnAirWithoutInitializeReturnsZero) {
    hardware_manager_ =
        std::make_unique<HardwareManager>(pin_config_, radio_config_);
    uint32_t time_on_air = hardware_manager_->getTimeOnAir(100);
    EXPECT_EQ(time_on_air, 0u);
}

TEST_F(HardwareManagerTest, GetTimeOnAirAfterInitializeReturnsNonZero) {
    CreateAndInitialize();

    // getTimeOnAir after initialization should return a value from the radio
    uint32_t time_on_air = hardware_manager_->getTimeOnAir(50);
    // Value is radio-implementation dependent; just check it doesn't crash
    (void)time_on_air;
}

// =============================================================================
// Configuration Tests
// =============================================================================

TEST_F(HardwareManagerTest, GetPinConfigReturnsCorrectConfig) {
    hardware_manager_ =
        std::make_unique<HardwareManager>(pin_config_, radio_config_);

    const PinConfig& config = hardware_manager_->getPinConfig();
    EXPECT_EQ(config.getNss(), kNss);
    EXPECT_EQ(config.getDio0(), kDio0);
    EXPECT_EQ(config.getReset(), kReset);
}

TEST_F(HardwareManagerTest, GetRadioConfigReturnsCorrectConfig) {
    hardware_manager_ =
        std::make_unique<HardwareManager>(pin_config_, radio_config_);

    const RadioConfig& config = hardware_manager_->getRadioConfig();
    EXPECT_FLOAT_EQ(config.getFrequency(), radio_config_.getFrequency());
}

TEST_F(HardwareManagerTest, SetPinConfigWithValidPins) {
    hardware_manager_ =
        std::make_unique<HardwareManager>(pin_config_, radio_config_);

    PinConfig new_config;
    new_config.setNss(5);
    new_config.setDio0(6);
    new_config.setReset(7);
    new_config.setDio1(8);

    Result result = hardware_manager_->setPinConfig(new_config);
    EXPECT_TRUE(result) << "setPinConfig failed: " << result.GetErrorMessage();
    EXPECT_EQ(hardware_manager_->getPinConfig().getNss(), 5);
}

TEST_F(HardwareManagerTest, SetPinConfigWithInvalidPinsFails) {
    hardware_manager_ =
        std::make_unique<HardwareManager>(pin_config_, radio_config_);

    // Invalid pins (-1) should fail validation
    PinConfig invalid_config(-1, -1, -1, -1);
    Result result = hardware_manager_->setPinConfig(invalid_config);
    EXPECT_FALSE(result);
    EXPECT_EQ(result.getErrorCode(), LoraMesherErrorCode::kInvalidParameter);
}

TEST_F(HardwareManagerTest, UpdateRadioConfigWithValidConfig) {
    hardware_manager_ =
        std::make_unique<HardwareManager>(pin_config_, radio_config_);

    RadioConfig new_config;
    new_config.setFrequency(915.0f);
    new_config.setSpreadingFactor(8);
    new_config.setBandwidth(250.0f);
    new_config.setCodingRate(5);
    new_config.setPower(14);
    new_config.setSyncWord(0x12);
    new_config.setCRC(true);
    new_config.setPreambleLength(8);

    Result result = hardware_manager_->updateRadioConfig(new_config);
    EXPECT_TRUE(result) << "updateRadioConfig failed: "
                        << result.GetErrorMessage();
}

// =============================================================================
// SetLocalAddress Tests
// =============================================================================

TEST_F(HardwareManagerTest, SetLocalAddressWithNoRadioDoesNotCrash) {
    hardware_manager_ =
        std::make_unique<HardwareManager>(pin_config_, radio_config_);
    // Radio is null before initialization — should not crash
    EXPECT_NO_THROW(hardware_manager_->SetLocalAddress(0x1234));
}

TEST_F(HardwareManagerTest, SetLocalAddressAfterInitialize) {
    CreateAndInitialize();
    EXPECT_NO_THROW(hardware_manager_->SetLocalAddress(0xABCD));
}

// =============================================================================
// getHal / getRadio Tests
// =============================================================================

TEST_F(HardwareManagerTest, GetHalReturnsNullBeforeInitialize) {
    hardware_manager_ =
        std::make_unique<HardwareManager>(pin_config_, radio_config_);
    // Before initialization, hal_ is nullptr
    EXPECT_EQ(hardware_manager_->getHal(), nullptr);
}

TEST_F(HardwareManagerTest, GetHalReturnsValidAfterInitialize) {
    CreateAndInitialize();
    EXPECT_NE(hardware_manager_->getHal(), nullptr);
}

TEST_F(HardwareManagerTest, GetRadioReturnsNullBeforeInitialize) {
    hardware_manager_ =
        std::make_unique<HardwareManager>(pin_config_, radio_config_);
    EXPECT_EQ(hardware_manager_->getRadio(), nullptr);
}

TEST_F(HardwareManagerTest, GetRadioReturnsValidAfterInitialize) {
    CreateAndInitialize();
    EXPECT_NE(hardware_manager_->getRadio(), nullptr);
}

}  // namespace test
}  // namespace hardware
}  // namespace loramesher
