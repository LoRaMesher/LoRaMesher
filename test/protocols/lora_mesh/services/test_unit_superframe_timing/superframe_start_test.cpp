/**
 * @file superframe_start_test.cpp
 * @brief Tests of the slots reported when a superframe starts
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"

#ifdef ARDUINO

TEST(SuperframeStartTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

#include "os/rtos_mock.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

class SuperframeStartTest : public ::testing::Test {
   protected:
    static constexpr uint16_t kSlots = 10;
    static constexpr uint32_t kSlotMs = 100;

    /// One call of the superframe callback
    struct Report {
        uint16_t slot;
        bool new_superframe;
        uint32_t time_ms;
        uint32_t epoch;

        bool operator==(const Report&) const = default;
    };

    void SetUp() override {
        mock_ = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        ASSERT_NE(mock_, nullptr);
        mock_->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);
        service_ = std::make_shared<SuperframeService>(kSlots, kSlotMs);
        service_->SetSuperframeCallback([this](uint16_t slot,
                                               bool new_superframe) {
            std::lock_guard<std::mutex> lock(mutex_);
            reports_.push_back({slot, new_superframe, GetRTOS().getTickCount(),
                                service_->GetScheduleEpoch()});
        });
    }

    void TearDown() override {
        if (service_->IsRunning()) {
            service_->StopSuperframe();
        }
        service_.reset();
        mock_->ResetNodeClocks();
        mock_->setTimeMode(os::RTOSMock::TimeMode::kRealTime);
    }

    std::vector<Report> Reports() {
        std::lock_guard<std::mutex> lock(mutex_);
        return reports_;
    }

    os::RTOSMock* mock_ = nullptr;
    std::shared_ptr<SuperframeService> service_;
    std::mutex mutex_;
    std::vector<Report> reports_;
};

TEST_F(SuperframeStartTest, StartOnOwnTimeBaseReportsSlotZeroOnce) {
    const uint32_t epoch_before = service_->GetScheduleEpoch();
    const uint32_t start = GetRTOS().getTickCount();
    ASSERT_TRUE(service_->StartSuperframe());

    // Slot 0 is reported by the start itself, as a new superframe
    ASSERT_EQ(Reports().size(), 1u);
    EXPECT_EQ(Reports()[0],
              (Report{0, true, start, service_->GetScheduleEpoch()}));
    EXPECT_NE(service_->GetScheduleEpoch(), epoch_before);
    EXPECT_EQ(service_->GetCurrentSlot(), 0u);

    // Nothing more during slot 0, then slot 1 on its boundary
    mock_->advanceTime(kSlotMs - 5);
    EXPECT_EQ(Reports().size(), 1u);
    mock_->advanceTime(10);
    ASSERT_EQ(Reports().size(), 2u);
    EXPECT_EQ(Reports()[1].slot, 1u);
    EXPECT_FALSE(Reports()[1].new_superframe);
    EXPECT_EQ(Reports()[1].time_ms - start, kSlotMs);
}

TEST_F(SuperframeStartTest, SuperframeAfterTheFirstStartsOneSuperframeLater) {
    const uint32_t start = GetRTOS().getTickCount();
    ASSERT_TRUE(service_->StartSuperframe());
    mock_->advanceTime(kSlots * kSlotMs + 5);

    const auto reports = Reports();
    ASSERT_EQ(reports.size(), kSlots + 1u);
    for (uint16_t slot = 0; slot < kSlots; ++slot) {
        EXPECT_EQ(reports[slot].slot, slot);
        EXPECT_EQ(reports[slot].time_ms - start, slot * kSlotMs);
    }
    EXPECT_EQ(reports[kSlots].slot, 0u);
    EXPECT_TRUE(reports[kSlots].new_superframe);
    EXPECT_EQ(reports[kSlots].time_ms - start, kSlots * kSlotMs);
    // The schedule epoch only changes when the superframe is put at slot 0
    // on request
    EXPECT_EQ(reports[kSlots].epoch, reports[0].epoch);
}

TEST_F(SuperframeStartTest, RestartOnOwnTimeBaseReportsSlotZeroAgain) {
    ASSERT_TRUE(service_->StartSuperframe());
    mock_->advanceTime(250);
    ASSERT_EQ(Reports().size(), 3u);
    const uint32_t first_epoch = service_->GetScheduleEpoch();

    ASSERT_TRUE(service_->StopSuperframe());
    const uint32_t restart = GetRTOS().getTickCount();
    ASSERT_TRUE(service_->StartSuperframe());

    ASSERT_EQ(Reports().size(), 4u);
    EXPECT_EQ(Reports()[3],
              (Report{0, true, restart, service_->GetScheduleEpoch()}));
    EXPECT_NE(service_->GetScheduleEpoch(), first_epoch);

    mock_->advanceTime(kSlotMs + 5);
    ASSERT_EQ(Reports().size(), 5u);
    EXPECT_EQ(Reports()[4].slot, 1u);
    EXPECT_EQ(Reports()[4].time_ms - restart, kSlotMs);
}

TEST_F(SuperframeStartTest, RestartOnASynchronizedScheduleReportsNoSlotZero) {
    ASSERT_TRUE(service_->StartSuperframe());
    mock_->advanceTime(250);
    ASSERT_EQ(Reports().size(), 3u);
    const uint32_t epoch = service_->GetScheduleEpoch();

    // The node takes the schedule of a network whose superframe began 30 ms
    // ago, as after a received sync beacon
    ASSERT_TRUE(service_->StopSuperframe());
    const uint32_t network_start = GetRTOS().getTickCount() - 30;
    ASSERT_TRUE(service_->SynchronizeWith(network_start, 0));
    ASSERT_TRUE(service_->DoNotUpdateStartTimeOnNewSuperframe());
    ASSERT_TRUE(service_->StartSuperframe());

    EXPECT_EQ(Reports().size(), 3u);
    EXPECT_EQ(service_->GetScheduleEpoch(), epoch);

    // The next report is slot 1 of the network's schedule
    mock_->advanceTime(75);
    ASSERT_EQ(Reports().size(), 4u);
    EXPECT_EQ(Reports()[3].slot, 1u);
    EXPECT_EQ(Reports()[3].time_ms - network_start, kSlotMs);
    EXPECT_EQ(Reports()[3].epoch, epoch);
}

TEST_F(SuperframeStartTest, ConfigurationRestartBeginsANewScheduleEpoch) {
    ASSERT_TRUE(service_->StartSuperframe());
    const uint32_t start_epoch = service_->GetScheduleEpoch();
    mock_->advanceTime(150);

    const uint32_t restart = GetRTOS().getTickCount();
    ASSERT_TRUE(service_->UpdateSuperframeConfig(4, 200, true));

    const auto reports = Reports();
    ASSERT_EQ(reports.size(), 3u);
    EXPECT_NE(service_->GetScheduleEpoch(), start_epoch);
    EXPECT_EQ(reports[2],
              (Report{0, true, restart, service_->GetScheduleEpoch()}));

    // A configuration change that keeps the running superframe keeps the
    // epoch
    const uint32_t epoch = service_->GetScheduleEpoch();
    ASSERT_TRUE(service_->UpdateSuperframeConfig(5, 200, false));
    EXPECT_EQ(service_->GetScheduleEpoch(), epoch);
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
