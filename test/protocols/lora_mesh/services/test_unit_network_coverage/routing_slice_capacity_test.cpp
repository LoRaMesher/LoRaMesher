/**
 * @file routing_slice_capacity_test.cpp
 * @brief Entries a routing table frame carries with the radio settings of
 *        each network preset and of a 16 node network at SF10
 *
 * A routing frame holds as many entries as the largest packet has room for,
 * and no more than end inside the control slot when the node starts late.
 * Each case builds a NetworkService with the time on air of the radio
 * settings and prints one `[SLICE]` line: entries per frame, when the frame
 * ends in the slot, and the rotation, route timeout and node removal time of
 * a network of 16 nodes.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <string>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/slot_plan.hpp"
#include "protocols/lora_mesh/services/slot_tx_budget.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/configurations/network_preset.hpp"
#include "types/messages/loramesher/routing_table_message.hpp"
#include "utils/lora_airtime.hpp"

#ifdef ARDUINO

TEST(RoutingSliceCapacityTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

/// Hardware that only knows the time on air of a radio configuration
class AirtimeOnlyHardware : public hardware::IHardwareManager {
   public:
    explicit AirtimeOnlyHardware(const RadioConfig& radio) : radio_(radio) {}

    Result Initialize() override { return Result::Success(); }

    Result Start() override { return Result::Success(); }

    Result Stop() override { return Result::Success(); }

    Result setActionReceive(EventCallback /*callback*/) override {
        return Result::Success();
    }

    Result SendMessage(const BaseMessage& /*message*/) override {
        return Result::Success();
    }

    uint32_t getTimeOnAir(uint8_t length) override {
        return airtime::CalculateTimeOnAirMs(
            radio_.getSpreadingFactor(), radio_.getBandwidth(),
            radio_.getCodingRate(), length, radio_.getPreambleLength(),
            radio_.getCRC(), /*explicit_header=*/true,
            airtime::ShouldEnableLdro(radio_.getSpreadingFactor(),
                                      radio_.getBandwidth()));
    }

    Result setState(radio::RadioState /*state*/) override {
        return Result::Success();
    }

    hal::IHal* getHal() override { return nullptr; }

    void SetLocalAddress(AddressType /*address*/) override {}

   private:
    RadioConfig radio_;
};

struct SliceCase {
    const char* name;
    NetworkPresetConfig config;
    /// Superframe of 16 nodes in slots, 0 to take it from Estimate()
    uint16_t superframe_slots;
    /// Entries the largest packet has room for
    size_t by_packet_size;
    /// Entries a frame carries
    size_t expected;
};

inline std::ostream& operator<<(std::ostream& os, const SliceCase& slice_case) {
    return os << slice_case.name;
}

/// Sixteen boards at SF10, 125 kHz, coding rate 4/7 with the default
/// protocol configuration: 51 byte packets, 900 ms slots, 43 slots
NetworkPresetConfig TestbedConfig() {
    NetworkPresetConfig config;
    config.radio = RadioConfig(RadioType::kSx1276, 869.9F, 10, 125.0F, 7);
    config.protocol = LoRaMeshProtocolConfig();
    config.protocol.ApplySfDerivedDefaults(10, 125.0F);
    return config;
}

class RoutingSliceCapacityTest : public ::testing::TestWithParam<SliceCase> {
   protected:
    static constexpr AddressType kNodeAddress = 0x1001;
    static constexpr int kNodes = 16;

    void SetUp() override {
        const NetworkPresetConfig& config = GetParam().config;
        hardware_ = std::make_shared<AirtimeOnlyHardware>(config.radio);
        packet_size_ = config.protocol.getMaxPacketSize();
        guard_ms_ = config.protocol.getGuardTime();
        slot_ms_ = ComputeSlotDurationMs(hardware_->getTimeOnAir(packet_size_),
                                         guard_ms_);
        superframe_slots_ = GetParam().superframe_slots;
        if (superframe_slots_ == 0) {
            const NetworkFigures figures = config.Estimate(kNodes, 3);
            ASSERT_EQ(figures.slot_duration_ms, slot_ms_);
            superframe_slots_ = figures.superframe_slots;
        }

        queue_ = std::make_shared<MessageQueueService>(10);
        superframe_ =
            std::make_shared<SuperframeService>(superframe_slots_, slot_ms_);
        service_ = std::make_unique<NetworkService>(kNodeAddress, queue_,
                                                    superframe_, hardware_);
        INetworkService::NetworkConfig cfg;
        cfg.node_address = kNodeAddress;
        cfg.max_hops = 5;
        cfg.max_packet_size = packet_size_;
        cfg.guard_time_ms = guard_ms_;
        cfg.route_timeout_ms = config.protocol.getRouteTimeout();
        cfg.slots.default_data_slots = 1;
        cfg.slots.max_network_nodes = 50;
        ASSERT_TRUE(service_->Configure(cfg));
        for (AddressType i = 1; i < kNodes; ++i) {
            const auto neighbour = static_cast<AddressType>(0x2000 + i);
            service_->UpdateRouteEntry(neighbour, neighbour, 0, 200, 1, 0);
        }
    }

    static size_t FrameSize(size_t entries) {
        return BaseHeader::Size() +
               RoutingTableHeader::RoutingTableFieldsSize() +
               entries * RoutingTableEntry::Size();
    }

    uint32_t FrameToa(size_t entries) {
        return hardware_->getTimeOnAir(
            static_cast<uint8_t>(FrameSize(entries)));
    }

    std::shared_ptr<AirtimeOnlyHardware> hardware_;
    std::shared_ptr<MessageQueueService> queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
    uint8_t packet_size_ = 0;
    uint32_t guard_ms_ = 0;
    uint32_t slot_ms_ = 0;
    uint16_t superframe_slots_ = 0;
};

TEST_P(RoutingSliceCapacityTest, FrameCarriesWhatItsSlotHasRoomFor) {
    const size_t by_packet_size = std::min<size_t>(
        (packet_size_ - FrameSize(0)) / RoutingTableEntry::Size(),
        RoutingTableMessage::kMaxRoutingEntries);
    ASSERT_EQ(by_packet_size, GetParam().by_packet_size);

    const size_t capacity = service_->ComputeBroadcastSliceCapacity();
    const size_t rotation = service_->ComputeRotationSteps();
    const uint32_t superframe_ms = superframe_slots_ * slot_ms_;
    const uint32_t route_timeout_ms = std::max<uint32_t>(
        service_->GetConfig().route_timeout_ms,
        kRouteAgingRotations * static_cast<uint32_t>(rotation) * superframe_ms);
    // The frame of a node that starts as late as the budget allows
    const uint32_t latest_end_ms =
        kTxStartLatencyBudgetMs + guard_ms_ + FrameToa(capacity);
    printf(
        "[SLICE] case=%s packet=%u slot_ms=%u superframe_ms=%u "
        "by_packet_size=%zu entries=%zu frame_bytes=%zu toa_ms=%u "
        "latest_end_ms=%u free_ms=%u rotation_superframes=%zu "
        "route_timeout_s=%u node_removal_s=%u\n",
        GetParam().name, packet_size_, slot_ms_, superframe_ms, by_packet_size,
        capacity, FrameSize(capacity), FrameToa(capacity), latest_end_ms,
        slot_ms_ - latest_end_ms, rotation, route_timeout_ms / 1000,
        (route_timeout_ms + 120000) / 1000);
    fflush(stdout);

    EXPECT_EQ(capacity, GetParam().expected);
    // The frame ends before the slot does, with the receiver's margin left
    EXPECT_LE(latest_end_ms + kRxProcessingMarginMs, slot_ms_);
    // A frame at the size limit of the packet takes no more of the slot
    // than the largest data packet, which the slot is sized for
    EXPECT_LE(FrameToa(capacity), hardware_->getTimeOnAir(packet_size_));
}

INSTANTIATE_TEST_SUITE_P(
    Settings, RoutingSliceCapacityTest,
    ::testing::Values(
        SliceCase{"testbed_sf10_cr7", TestbedConfig(), 43, 3, 3},
        SliceCase{"BALANCED",
                  NetworkPresetConfig::Create(NetworkPreset::BALANCED), 0, 7,
                  5},
        SliceCase{"BATTERY_SENSOR",
                  NetworkPresetConfig::Create(NetworkPreset::BATTERY_SENSOR), 0,
                  4, 4},
        SliceCase{"LOW_LATENCY",
                  NetworkPresetConfig::Create(NetworkPreset::LOW_LATENCY), 0, 4,
                  4},
        SliceCase{"HIGH_THROUGHPUT",
                  NetworkPresetConfig::Create(NetworkPreset::HIGH_THROUGHPUT),
                  0, 22, 22},
        SliceCase{"LONG_RANGE",
                  NetworkPresetConfig::Create(NetworkPreset::LONG_RANGE), 0, 1,
                  1},
        SliceCase{"LARGE_NETWORK",
                  NetworkPresetConfig::Create(NetworkPreset::LARGE_NETWORK), 0,
                  9, 8}),
    [](const ::testing::TestParamInfo<SliceCase>& info) {
        return std::string(info.param.name);
    });

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
