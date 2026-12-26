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
#include "types/messages/wire_version.hpp"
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
    // Bytes for entries: full ones, and refresh entries in what is left
    const size_t entry_bytes = service_->ComputeBroadcastEntryBytes();
    const size_t largest_frame = FrameSize(0) + entry_bytes;
    const uint32_t largest_toa =
        hardware_->getTimeOnAir(static_cast<uint8_t>(largest_frame));
    // The largest frame of a node that starts as late as the budget allows
    const uint32_t latest_end_ms =
        kTxStartLatencyBudgetMs + guard_ms_ + largest_toa;
    printf(
        "[SLICE] case=%s packet=%u slot_ms=%u superframe_ms=%u "
        "by_packet_size=%zu entries=%zu entry_bytes=%zu refresh_only=%zu "
        "one_full_plus_refresh=%zu largest_frame_bytes=%zu toa_ms=%u "
        "latest_end_ms=%u free_ms=%u rotation_superframes=%zu "
        "route_timeout_s=%u node_removal_s=%u\n",
        GetParam().name, packet_size_, slot_ms_, superframe_ms, by_packet_size,
        capacity, entry_bytes, entry_bytes / RoutingRefreshEntry::Size(),
        (entry_bytes - RoutingTableEntry::Size()) / RoutingRefreshEntry::Size(),
        largest_frame, largest_toa, latest_end_ms, slot_ms_ - latest_end_ms,
        rotation, route_timeout_ms / 1000, (route_timeout_ms + 120000) / 1000);
    fflush(stdout);

    EXPECT_EQ(capacity, GetParam().expected);
    EXPECT_EQ(capacity, entry_bytes / RoutingTableEntry::Size());
    // The frame ends before the slot does, with the receiver's margin left
    EXPECT_LE(latest_end_ms + kRxProcessingMarginMs, slot_ms_);
    // A frame at the size limit of the packet takes no more of the slot
    // than the largest data packet, which the slot is sized for
    EXPECT_LE(largest_toa, hardware_->getTimeOnAir(packet_size_));
    EXPECT_LE(largest_frame, packet_size_);
}

// The manager plans its time on air per superframe from the largest routing
// table frame a node can send. The test builds the frames of a node that
// knows every other node of a network, with and without the bytes of
// authenticated mode, and checks that no frame is larger than the plan says
// and that the planned time covers the beacon, the largest frame built and
// the data slots.
TEST_P(RoutingSliceCapacityTest, DutyPlanCoversTheLargestFrameANodeBuilds) {
    const NetworkPresetConfig& config = GetParam().config;
    const uint8_t data_slots =
        config.protocol.getSlotConfig().default_data_slots;
    const auto time_on_air = [this](uint8_t size) {
        return hardware_->getTimeOnAir(size);
    };
    for (const size_t overhead : {size_t{0}, size_t{4}}) {
        for (const int nodes : {2, 3, 5, 9, 16, 30, 50}) {
            SCOPED_TRACE(testing::Message()
                         << "overhead " << overhead << ", nodes " << nodes);
            auto queue = std::make_shared<MessageQueueService>(10);
            auto superframe = std::make_shared<SuperframeService>(
                superframe_slots_, slot_ms_);
            NetworkService service(kNodeAddress, queue, superframe, hardware_);
            INetworkService::NetworkConfig cfg;
            cfg.node_address = kNodeAddress;
            cfg.max_hops = 5;
            cfg.max_packet_size = packet_size_;
            cfg.guard_time_ms = guard_ms_;
            cfg.route_timeout_ms = config.protocol.getRouteTimeout();
            cfg.slots.default_data_slots = 1;
            cfg.slots.max_network_nodes = 50;
            cfg.frame_overhead = static_cast<uint8_t>(overhead);
            ASSERT_TRUE(service.Configure(cfg));

            // Every other node is a neighbour that sends a routing frame
            // before each frame of this node, so entries of every kind
            // appear: full ones, refresh ones and the mix
            size_t largest_on_air = 0;
            for (uint8_t round = 1; round <= 40; ++round) {
                for (int i = 1; i < nodes; ++i) {
                    auto heard = RoutingTableMessage::Create(
                        0xFFFF, static_cast<AddressType>(0x2000 + i), 0, round,
                        {}, 0, 1, static_cast<uint8_t>(i));
                    ASSERT_TRUE(heard.has_value());
                    ASSERT_TRUE(service.ProcessReceivedMessage(
                        heard->ToBaseMessage(), GetRTOS().getTickCount()));
                }
                auto frame = service.CreateRoutingTableMessage();
                ASSERT_NE(frame, nullptr);
                BaseMessage built = frame->ToBaseMessage();
                ASSERT_TRUE(built.InvokePreSendCallback());
                largest_on_air =
                    std::max(largest_on_air, built.GetTotalSize() + overhead);
            }

            const uint8_t planned_frame = LargestRoutingFrameSize(
                static_cast<uint8_t>(nodes), packet_size_, overhead, guard_ms_,
                slot_ms_, time_on_air);
            const size_t beacon_extra =
                overhead != 0 ? wire::kAuthenticatedBeaconExtra : 0;
            const uint32_t planned_ms = ComputeManagerTxTimeMs(
                static_cast<uint8_t>(nodes), data_slots, packet_size_,
                guard_ms_, slot_ms_, time_on_air, beacon_extra, overhead);
            const uint32_t sent_ms =
                time_on_air(static_cast<uint8_t>(24 + beacon_extra)) +
                time_on_air(static_cast<uint8_t>(largest_on_air)) +
                data_slots * time_on_air(packet_size_);
            if (nodes == 16 || nodes == 50) {
                printf(
                    "[DUTY] case=%s overhead=%zu nodes=%d packet=%u "
                    "largest_frame_built=%zu planned_frame=%u "
                    "planned_ms=%u sent_ms=%u\n",
                    GetParam().name, overhead, nodes, packet_size_,
                    largest_on_air, planned_frame, planned_ms, sent_ms);
                fflush(stdout);
            }
            EXPECT_LE(largest_on_air, planned_frame);
            EXPECT_LE(largest_on_air, packet_size_);
            EXPECT_GE(planned_ms, sent_ms);
        }
    }
}

INSTANTIATE_TEST_SUITE_P(
    Settings, RoutingSliceCapacityTest,
    ::testing::Values(
        SliceCase{"testbed_sf10_cr7", TestbedConfig(), 43, 3, 3},
        SliceCase{"BALANCED",
                  NetworkPresetConfig::Create(NetworkPreset::BALANCED), 0, 6,
                  4},
        SliceCase{"BATTERY_SENSOR",
                  NetworkPresetConfig::Create(NetworkPreset::BATTERY_SENSOR), 0,
                  3, 3},
        SliceCase{"LOW_LATENCY",
                  NetworkPresetConfig::Create(NetworkPreset::LOW_LATENCY), 0, 3,
                  3},
        SliceCase{"HIGH_THROUGHPUT",
                  NetworkPresetConfig::Create(NetworkPreset::HIGH_THROUGHPUT),
                  0, 20, 20},
        SliceCase{"LONG_RANGE",
                  NetworkPresetConfig::Create(NetworkPreset::LONG_RANGE), 0, 1,
                  1},
        SliceCase{"LARGE_NETWORK",
                  NetworkPresetConfig::Create(NetworkPreset::LARGE_NETWORK), 0,
                  8, 7}),
    [](const ::testing::TestParamInfo<SliceCase>& info) {
        return std::string(info.param.name);
    });

// ---------------------------------------------------------------------------
// Frame sizes the start latency budget admits
// ---------------------------------------------------------------------------

struct BudgetCase {
    uint8_t spreading_factor;
    uint8_t packet_size;
    /// Slot of that packet size with a 50 ms guard time
    uint32_t slot_ms;
    /// Largest frame that passes the fit rule
    uint8_t largest_frame;
    /// Whether that frame is still sent in its slot when the node reaches
    /// the slot 97 ms late, the latest start seen on 16 boards
    bool sent_after_97_ms;
};

class StartLatencyBudgetTest : public ::testing::TestWithParam<BudgetCase> {};

// 125 kHz, coding rate 4/7, guard time 50 ms: the slot follows from the
// largest packet, and a frame is admitted when it ends inside the slot
// after a start kTxStartLatencyBudgetMs late and the guard time
TEST_P(StartLatencyBudgetTest, LargestFrameTheBudgetAdmits) {
    static constexpr uint32_t kGuardMs = 50;
    const BudgetCase& budget_case = GetParam();
    AirtimeOnlyHardware radio(RadioConfig(
        RadioType::kSx1276, 869.9F, budget_case.spreading_factor, 125.0F, 7));
    const uint32_t slot_ms = ComputeSlotDurationMs(
        radio.getTimeOnAir(budget_case.packet_size), kGuardMs);
    uint8_t largest = 0;
    for (uint8_t size = 1; size <= budget_case.packet_size; ++size) {
        if (FitsInSlot(kTxStartLatencyBudgetMs, kGuardMs,
                       radio.getTimeOnAir(size), slot_ms)) {
            largest = size;
        }
        if (size == 255) {
            break;
        }
    }
    const uint32_t toa_ms = radio.getTimeOnAir(largest);
    printf(
        "[BUDGET] sf=%u packet=%u slot_ms=%u budget_ms=%u largest_frame=%u "
        "toa_ms=%u latest_start_covered_ms=%u\n",
        budget_case.spreading_factor, budget_case.packet_size, slot_ms,
        kTxStartLatencyBudgetMs, largest, toa_ms,
        slot_ms - kRxProcessingMarginMs - toa_ms - kGuardMs);
    fflush(stdout);

    EXPECT_EQ(kTxStartLatencyBudgetMs, 60u);
    EXPECT_EQ(slot_ms, budget_case.slot_ms);
    EXPECT_EQ(largest, budget_case.largest_frame);
    // The check before a transmission uses the real start: a frame that
    // would end after the slot minus the receiver margin is not sent
    EXPECT_EQ(FitsInSlot(97, kGuardMs, toa_ms, slot_ms),
              budget_case.sent_after_97_ms);
}

INSTANTIATE_TEST_SUITE_P(
    Settings, StartLatencyBudgetTest,
    ::testing::Values(BudgetCase{7, 51, 250, 43, false},
                      BudgetCase{7, 255, 700, 255, false},
                      BudgetCase{10, 51, 900, 49, false},
                      BudgetCase{10, 255, 3250, 254, false},
                      BudgetCase{12, 51, 3300, 50, true},
                      BudgetCase{12, 255, 12500, 255, false}),
    [](const ::testing::TestParamInfo<BudgetCase>& info) {
        return "sf" + std::to_string(info.param.spreading_factor) + "_packet" +
               std::to_string(info.param.packet_size);
    });

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
