/**
 * @file slot_duration_budget_test.cpp
 * @brief Tests that the automatic slot duration leaves room for the largest
 *        frame when the node gets to transmit late in the slot
 */

#include <gtest/gtest.h>

#include <memory>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/slot_tx_budget.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"

#ifdef ARDUINO

TEST(SlotDurationBudgetTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

#include "os/rtos_mock.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

class SlotDurationBudgetTest : public ::testing::Test {
   protected:
    static constexpr AddressType kNodeAddress = 0x1001;
    static constexpr uint16_t kSlots = 20;
    static constexpr uint32_t kGuardMs = 50;
    static constexpr uint8_t kMaxPacketSize = 255;
    /// Time on air of the network service without a radio (ms per byte)
    static constexpr uint32_t kToaPerByteMs = 10;

    void SetUp() override {
        queue_ = std::make_shared<MessageQueueService>(10);
        superframe_ = std::make_shared<SuperframeService>(kSlots, 1000);
        service_ = std::make_unique<NetworkService>(kNodeAddress, queue_,
                                                    superframe_, nullptr);
        INetworkService::NetworkConfig cfg;
        cfg.node_address = kNodeAddress;
        cfg.max_hops = 5;
        cfg.max_packet_size = kMaxPacketSize;
        cfg.guard_time_ms = kGuardMs;
        cfg.default_data_slots = 1;
        cfg.max_network_nodes = 30;
        ASSERT_TRUE(service_->Configure(cfg));
    }

    void TearDown() override { superframe_->StopSuperframe(); }

    std::shared_ptr<MessageQueueService> queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
};

TEST_F(SlotDurationBudgetTest, LargestFrameFitsAfterTheStartLatencyBudget) {
    ASSERT_TRUE(superframe_->StartSuperframe());
    service_->SetState(INetworkService::ProtocolState::INITIALIZING);
    ASSERT_TRUE(service_->CreateNetwork());

    // The manager sized the slot for the largest frame
    const uint32_t slot_ms = superframe_->GetSlotDuration();
    const uint32_t largest_toa_ms = kMaxPacketSize * kToaPerByteMs;
    ASSERT_GT(slot_ms, largest_toa_ms + kGuardMs);

    // A frame of max_packet_size must still fit when the node reaches its
    // slot as late as the start latency the protocol budgets for
    EXPECT_TRUE(
        FitsInSlot(kTxStartLatencyBudgetMs, kGuardMs, largest_toa_ms, slot_ms))
        << "slot " << slot_ms << " ms, largest frame " << largest_toa_ms
        << " ms, latest start that fits "
        << (slot_ms - kGuardMs - largest_toa_ms - kRxProcessingMarginMs)
        << " ms, budget " << kTxStartLatencyBudgetMs << " ms";
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
