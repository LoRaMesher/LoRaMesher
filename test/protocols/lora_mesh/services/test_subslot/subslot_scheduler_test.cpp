/**
 * @file subslot_scheduler_test.cpp
 * @brief Unit tests for SubslotScheduler utility class
 */

#include <gtest/gtest.h>

#include "protocols/lora_mesh/services/slot_tx_budget.hpp"
#include "protocols/lora_mesh/services/subslot_scheduler.hpp"
#include "types/messages/loramesher/sync_beacon_header.hpp"
#include "utils/lora_airtime.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace {

using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

// ============================================================================
// ComputeTiming - Basic Functionality
// ============================================================================

TEST(SubslotSchedulerTest, ComputeTimingSubslot0) {
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 10;
    config.strategy = SubslotAssignment::ADDRESS_MODULO;

    auto timing = SubslotScheduler::ComputeTiming(1000, config, 0);

    EXPECT_TRUE(timing.is_valid);
    EXPECT_EQ(timing.assigned_subslot, 0);
    // tx_start = 0 * subslot_duration + guard_time = guard_time
    EXPECT_EQ(timing.tx_start_offset_ms, 10);
}

TEST(SubslotSchedulerTest, ComputeTimingSubslot1) {
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 10;
    config.strategy = SubslotAssignment::ADDRESS_MODULO;

    auto timing = SubslotScheduler::ComputeTiming(1000, config, 1);

    EXPECT_TRUE(timing.is_valid);
    EXPECT_EQ(timing.assigned_subslot, 1);
    // Each subslot = guard(10) + tx_window
    // Total guard = 5 * 10 = 50 ms
    // Trailing guard = min(30, 1000/10) = 30 ms
    // Available TX = 1000 - 50 - 30 = 920 ms
    // tx_window = 920 / 5 = 184 ms
    // subslot_duration = 10 + 184 = 194 ms
    // tx_start = 1 * 194 + 10 = 204 ms
    EXPECT_EQ(timing.tx_window_ms, 184u);
    EXPECT_EQ(timing.subslot_duration_ms, 194u);
    EXPECT_EQ(timing.tx_start_offset_ms, 204u);
}

TEST(SubslotSchedulerTest, ComputeTimingAddressModulo) {
    SubslotConfig config;
    config.num_subslots = 4;
    config.guard_time_ms = 10;
    config.strategy = SubslotAssignment::ADDRESS_MODULO;

    // Node address 0x1234 = 4660, 4660 % 4 = 0
    auto timing0 = SubslotScheduler::ComputeTiming(1000, config, 0x1234);
    EXPECT_TRUE(timing0.is_valid);
    EXPECT_EQ(timing0.assigned_subslot, 0);

    // Node address 0x1235 = 4661, 4661 % 4 = 1
    auto timing1 = SubslotScheduler::ComputeTiming(1000, config, 0x1235);
    EXPECT_TRUE(timing1.is_valid);
    EXPECT_EQ(timing1.assigned_subslot, 1);

    // Node address 0x1237 = 4663, 4663 % 4 = 3
    auto timing3 = SubslotScheduler::ComputeTiming(1000, config, 0x1237);
    EXPECT_TRUE(timing3.is_valid);
    EXPECT_EQ(timing3.assigned_subslot, 3);
}

TEST(SubslotSchedulerTest, DifferentSubslotsDoNotOverlap) {
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 10;
    config.strategy = SubslotAssignment::ADDRESS_MODULO;

    for (uint16_t i = 0; i < config.num_subslots; ++i) {
        auto timing_i = SubslotScheduler::ComputeTiming(1000, config, i);
        ASSERT_TRUE(timing_i.is_valid);

        uint32_t end_i = timing_i.tx_start_offset_ms + timing_i.tx_window_ms;

        for (uint16_t j = i + 1; j < config.num_subslots; ++j) {
            auto timing_j = SubslotScheduler::ComputeTiming(1000, config, j);
            ASSERT_TRUE(timing_j.is_valid);

            // j starts after i ends (with guard)
            EXPECT_GT(timing_j.tx_start_offset_ms, end_i)
                << "Subslot " << j << " overlaps with subslot " << i;
        }
    }
}

TEST(SubslotSchedulerTest, AllSubslotsFitWithinSlot) {
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 10;
    config.strategy = SubslotAssignment::ADDRESS_MODULO;

    uint32_t slot_duration = 1000;

    for (uint16_t i = 0; i < config.num_subslots; ++i) {
        auto timing = SubslotScheduler::ComputeTiming(slot_duration, config, i);
        ASSERT_TRUE(timing.is_valid);
        uint32_t end = timing.tx_start_offset_ms + timing.tx_window_ms;
        EXPECT_LE(end, slot_duration)
            << "Subslot " << i << " exceeds slot duration";
    }
}

TEST(SubslotSchedulerTest, IdentifierWrapsAround) {
    SubslotConfig config;
    config.num_subslots = 3;
    config.guard_time_ms = 10;
    config.strategy = SubslotAssignment::ADDRESS_MODULO;

    // Identifier 3 wraps to subslot 0
    auto timing3 = SubslotScheduler::ComputeTiming(1000, config, 3);
    auto timing0 = SubslotScheduler::ComputeTiming(1000, config, 0);

    EXPECT_TRUE(timing3.is_valid);
    EXPECT_TRUE(timing0.is_valid);
    EXPECT_EQ(timing3.assigned_subslot, timing0.assigned_subslot);
    EXPECT_EQ(timing3.tx_start_offset_ms, timing0.tx_start_offset_ms);
}

// ============================================================================
// ComputeTiming - Edge Cases
// ============================================================================

TEST(SubslotSchedulerTest, ComputeTimingZeroSubslotsReturnsInvalid) {
    SubslotConfig config;
    config.num_subslots = 0;

    auto timing = SubslotScheduler::ComputeTiming(1000, config, 0);
    EXPECT_FALSE(timing.is_valid);
}

TEST(SubslotSchedulerTest, ComputeTimingZeroSlotDurationReturnsInvalid) {
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 10;

    auto timing = SubslotScheduler::ComputeTiming(0, config, 0);
    EXPECT_FALSE(timing.is_valid);
}

TEST(SubslotSchedulerTest, ComputeTimingGuardExceedsSlotReturnsInvalid) {
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 300;  // 5 * 300 = 1500 > 1000

    auto timing = SubslotScheduler::ComputeTiming(1000, config, 0);
    EXPECT_FALSE(timing.is_valid);
}

TEST(SubslotSchedulerTest, ComputeTimingSingleSubslot) {
    SubslotConfig config;
    config.num_subslots = 1;
    config.guard_time_ms = 10;
    config.strategy = SubslotAssignment::ADDRESS_MODULO;

    auto timing = SubslotScheduler::ComputeTiming(1000, config, 0);

    EXPECT_TRUE(timing.is_valid);
    EXPECT_EQ(timing.assigned_subslot, 0);
    EXPECT_EQ(timing.tx_start_offset_ms, 10u);
    // Trailing guard = min(30, 1000/10) = 30 ms; available = 1000 - 10 - 30 = 960 ms
    EXPECT_EQ(timing.tx_window_ms, 960u);
}

TEST(SubslotSchedulerTest, ComputeTimingLargeSlotDuration) {
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 50;
    config.strategy = SubslotAssignment::ADDRESS_MODULO;

    auto timing = SubslotScheduler::ComputeTiming(5000, config, 2);

    EXPECT_TRUE(timing.is_valid);
    EXPECT_EQ(timing.assigned_subslot, 2);
    // Total guard = 250 ms, trailing guard = min(30, 500) = 30 ms
    // Available TX = 5000 - 250 - 30 = 4720 ms, tx_window = 4720 / 5 = 944 ms
    // subslot_duration = 50 + 944 = 994 ms
    // tx_start = 2 * 994 + 50 = 2038 ms
    EXPECT_EQ(timing.tx_window_ms, 944u);
    EXPECT_EQ(timing.tx_start_offset_ms, 2038u);
}

// ============================================================================
// ComputeTiming - ToA-aware (message-sized) subslots
// ============================================================================

TEST(SubslotSchedulerTest, HighToaCollapsesToSingleSubslot) {
    // SF12: a 2850 ms slot can hold only one ~2107 ms transmission, so the
    // 5-subslot config must collapse to a single subslot at slot start.
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 10;
    config.strategy = SubslotAssignment::ADDRESS_MODULO;

    // Two different addresses both land in the only feasible subslot (0).
    auto a = SubslotScheduler::ComputeTiming(2850, config, 0x006C, 2107);
    auto b = SubslotScheduler::ComputeTiming(2850, config, 0x1484, 2107);

    EXPECT_TRUE(a.is_valid);
    EXPECT_EQ(a.assigned_subslot, 0);
    EXPECT_EQ(a.tx_start_offset_ms, config.guard_time_ms);
    EXPECT_TRUE(b.is_valid);
    EXPECT_EQ(b.assigned_subslot, 0);
    EXPECT_EQ(b.tx_start_offset_ms, config.guard_time_ms);
    // The transmission completes within the slot.
    EXPECT_LE(a.tx_start_offset_ms + 2107u, 2850u);
}

TEST(SubslotSchedulerTest, LowToaKeepsAllSubslots) {
    // Small message relative to the slot: all 5 subslots remain usable and
    // spread the transmissions, matching the original equal-division layout.
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 10;
    config.strategy = SubslotAssignment::ADDRESS_MODULO;

    auto with_toa = SubslotScheduler::ComputeTiming(1000, config, 4, 100);
    auto without_toa = SubslotScheduler::ComputeTiming(1000, config, 4);

    EXPECT_TRUE(with_toa.is_valid);
    EXPECT_EQ(with_toa.assigned_subslot, 4);
    EXPECT_EQ(with_toa.tx_start_offset_ms, without_toa.tx_start_offset_ms);
    EXPECT_EQ(with_toa.tx_window_ms, without_toa.tx_window_ms);
    // Each subslot window holds the message.
    EXPECT_GE(with_toa.tx_window_ms, 100u);
}

TEST(SubslotSchedulerTest, ToaLargerThanSlotIsInfeasible) {
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 10;

    // A 1200 ms message cannot fit a 1000 ms slot at all.
    auto timing = SubslotScheduler::ComputeTiming(1000, config, 0, 1200);
    EXPECT_FALSE(timing.is_valid);
}

TEST(SubslotSchedulerTest, ModerateToaCapsSubslotCount) {
    // Slot fits ~3 message-sized windows: count collapses from 5 to 3 and the
    // assignment wraps within the feasible window count.
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 10;
    config.strategy = SubslotAssignment::ADDRESS_MODULO;

    // toa=300, guard=10 => per-subslot 310; (1000-30)/310 = 3 windows.
    auto t0 = SubslotScheduler::ComputeTiming(1000, config, 0, 300);
    auto t3 = SubslotScheduler::ComputeTiming(1000, config, 3, 300);

    ASSERT_TRUE(t0.is_valid);
    ASSERT_TRUE(t3.is_valid);
    // identifier 3 % 3 effective subslots == 0 -> same subslot as identifier 0.
    EXPECT_EQ(t3.assigned_subslot, t0.assigned_subslot);
    EXPECT_GE(t0.tx_window_ms, 300u);
}

TEST(SubslotSchedulerTest, ToaAboveEqualDivisionWindowReducesSubslotCount) {
    // Five subslots give a 184 ms window. A 200 ms message does not fit it,
    // so the count drops until the window holds the message.
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 10;
    config.strategy = SubslotAssignment::ADDRESS_MODULO;

    const uint32_t toa_ms = 200;

    auto first = SubslotScheduler::ComputeTiming(1000, config, 0, toa_ms);
    ASSERT_TRUE(first.is_valid);
    EXPECT_GE(first.tx_window_ms, toa_ms);

    // A transmission ends before the guard of the following subslot starts.
    for (uint16_t id = 0; id < config.num_subslots; ++id) {
        auto a = SubslotScheduler::ComputeTiming(1000, config, id, toa_ms);
        ASSERT_TRUE(a.is_valid);
        for (uint16_t other = 0; other < config.num_subslots; ++other) {
            auto b =
                SubslotScheduler::ComputeTiming(1000, config, other, toa_ms);
            ASSERT_TRUE(b.is_valid);
            if (b.assigned_subslot <= a.assigned_subslot)
                continue;
            EXPECT_LE(a.tx_start_offset_ms + toa_ms + config.guard_time_ms,
                      b.tx_start_offset_ms)
                << "Subslot " << static_cast<int>(a.assigned_subslot)
                << " TX runs into subslot "
                << static_cast<int>(b.assigned_subslot);
        }
    }
}

TEST(SubslotSchedulerTest, ToaAboveWindowKeepsTrailingGuard) {
    // Five subslots with a 50 ms guard give a 144 ms window. A 170 ms message
    // needs fewer subslots, and every subslot then ends its transmission
    // before the trailing guard.
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 50;
    config.strategy = SubslotAssignment::ADDRESS_MODULO;

    const uint32_t slot_ms = 1000;
    const uint32_t toa_ms = 170;

    for (uint16_t id = 0; id < config.num_subslots; ++id) {
        auto timing =
            SubslotScheduler::ComputeTiming(slot_ms, config, id, toa_ms);
        ASSERT_TRUE(timing.is_valid);
        EXPECT_GE(timing.tx_window_ms, toa_ms);
        EXPECT_LE(timing.tx_start_offset_ms + toa_ms,
                  slot_ms - SubslotScheduler::kTrailingGuardMs)
            << "Subslot " << static_cast<int>(timing.assigned_subslot)
            << " TX ends inside the trailing guard";
    }
}

TEST(SubslotSchedulerTest, DefaultRadioSyncBeaconFitsEverySubslot) {
    // Default radio settings (SF7, 125 kHz, CR 4/5, 242-byte packets) give a
    // 500 ms slot and a 57 ms sync beacon. Every subslot handed out leaves
    // room for the beacon and the receiver's processing margin.
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 50;
    config.strategy = SubslotAssignment::ADDRESS_MODULO;

    const uint32_t slot_ms = 500;
    const uint32_t toa_ms = 57;

    for (uint16_t id = 0; id < config.num_subslots; ++id) {
        auto timing =
            SubslotScheduler::ComputeTiming(slot_ms, config, id, toa_ms);
        ASSERT_TRUE(timing.is_valid);
        EXPECT_GE(timing.tx_window_ms, toa_ms);
        EXPECT_TRUE(FitsInSlot(timing.tx_start_offset_ms, 0, toa_ms, slot_ms))
            << "Subslot " << static_cast<int>(timing.assigned_subslot) << " at "
            << timing.tx_start_offset_ms << " ms leaves no processing margin";
    }
}

TEST(SubslotSchedulerTest,
     SyncBeaconFrameFitsItsSubslotAtEverySpreadingFactor) {
    // 125 kHz, CR 4/5, 8-symbol preamble. The slot is sized for a 255-byte
    // packet and the sync beacon slot is laid out for the beacon frame, so
    // every beacon ends inside its own subslot window and leaves the
    // receiver's processing margin, whatever the spreading factor.
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 50;
    config.strategy = SubslotAssignment::ADDRESS_MODULO;

    const size_t beacon_size =
        BaseHeader::Size() + SyncBeaconHeader::SyncBeaconFieldsSize();
    ASSERT_EQ(beacon_size, 21u);

    for (uint8_t sf = 7; sf <= 12; ++sf) {
        const bool ldro = airtime::ShouldEnableLdro(sf, 125.0f);
        const uint32_t max_packet_toa_ms = airtime::CalculateTimeOnAirMs(
            sf, 125.0f, 5, 255, 8, true, true, ldro);
        const uint32_t beacon_toa_ms = airtime::CalculateTimeOnAirMs(
            sf, 125.0f, 5, static_cast<uint16_t>(beacon_size), 8, true, true,
            ldro);
        const uint32_t slot_ms =
            ((max_packet_toa_ms + config.guard_time_ms + 50 + 49) / 50) * 50;

        uint32_t previous_tx_end_ms = 0;
        uint8_t previous_subslot = 0;
        for (uint16_t id = 0; id < config.num_subslots; ++id) {
            auto timing = SubslotScheduler::ComputeTiming(slot_ms, config, id,
                                                          beacon_toa_ms);
            ASSERT_TRUE(timing.is_valid) << "SF" << static_cast<int>(sf);
            EXPECT_GE(timing.tx_window_ms, beacon_toa_ms)
                << "SF" << static_cast<int>(sf);
            EXPECT_TRUE(FitsInSlot(timing.tx_start_offset_ms, 0, beacon_toa_ms,
                                   slot_ms))
                << "SF" << static_cast<int>(sf) << " subslot "
                << static_cast<int>(timing.assigned_subslot);
            if (id > 0 && timing.assigned_subslot > previous_subslot) {
                EXPECT_LE(previous_tx_end_ms, timing.tx_start_offset_ms)
                    << "SF" << static_cast<int>(sf) << " subslot "
                    << static_cast<int>(timing.assigned_subslot);
            }
            previous_subslot = timing.assigned_subslot;
            previous_tx_end_ms = timing.tx_start_offset_ms + beacon_toa_ms;
        }
    }
}

TEST(SubslotSchedulerTest, LongerMessageKeepsTheSharedLayout) {
    // SF7, 125 kHz: a 500 ms discovery slot is laid out for a 41 ms join
    // request. A 46 ms join response is longer than the 44 ms window but
    // fits every subslot, so it starts where a join request would.
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 50;
    config.strategy = SubslotAssignment::ADDRESS_MODULO;

    const uint32_t slot_ms = 500;
    const uint32_t layout_toa_ms = 41;
    const uint32_t message_toa_ms = 46;

    for (uint16_t id = 0; id < config.num_subslots; ++id) {
        auto request =
            SubslotScheduler::ComputeTiming(slot_ms, config, id, layout_toa_ms);
        auto response = SubslotScheduler::ComputeTiming(
            slot_ms, config, id, layout_toa_ms, message_toa_ms);
        ASSERT_TRUE(request.is_valid);
        ASSERT_TRUE(response.is_valid);
        EXPECT_EQ(response.assigned_subslot, id);
        EXPECT_EQ(response.tx_start_offset_ms, request.tx_start_offset_ms);
        EXPECT_EQ(response.subslot_duration_ms, request.subslot_duration_ms);
        EXPECT_TRUE(FitsInSlot(response.tx_start_offset_ms, 0, message_toa_ms,
                               slot_ms));
    }
}

TEST(SubslotSchedulerTest, LongerMessageUsesOnlySubslotsItFits) {
    // SF10, 125 kHz: a 750 ms discovery slot holds two 289 ms join requests.
    // A 330 ms join response does not fit the second subslot, so it always
    // takes the first one and ends before the second one starts.
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 50;
    config.strategy = SubslotAssignment::ADDRESS_MODULO;

    const uint32_t slot_ms = 750;
    const uint32_t layout_toa_ms = 289;
    const uint32_t message_toa_ms = 330;

    auto first =
        SubslotScheduler::ComputeTiming(slot_ms, config, 0, layout_toa_ms);
    auto second =
        SubslotScheduler::ComputeTiming(slot_ms, config, 1, layout_toa_ms);
    ASSERT_TRUE(first.is_valid);
    ASSERT_TRUE(second.is_valid);
    EXPECT_EQ(first.assigned_subslot, 0);
    EXPECT_EQ(second.assigned_subslot, 1);
    EXPECT_GE(first.tx_window_ms, layout_toa_ms);

    for (uint16_t id = 0; id < config.num_subslots; ++id) {
        auto response = SubslotScheduler::ComputeTiming(
            slot_ms, config, id, layout_toa_ms, message_toa_ms);
        ASSERT_TRUE(response.is_valid);
        EXPECT_EQ(response.assigned_subslot, 0);
        EXPECT_EQ(response.tx_start_offset_ms, first.tx_start_offset_ms);
        EXPECT_TRUE(FitsInSlot(response.tx_start_offset_ms, 0, message_toa_ms,
                               slot_ms));
        EXPECT_LE(response.tx_start_offset_ms + message_toa_ms,
                  second.tx_start_offset_ms);
    }
}

// ============================================================================
// ValidateConfig
// ============================================================================

TEST(SubslotSchedulerTest, ValidateConfigSuccess) {
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 10;

    auto result = SubslotScheduler::ValidateConfig(1000, config, 100);
    EXPECT_TRUE(result.IsSuccess());
}

TEST(SubslotSchedulerTest, ValidateConfigZeroSubslots) {
    SubslotConfig config;
    config.num_subslots = 0;

    auto result = SubslotScheduler::ValidateConfig(1000, config, 100);
    EXPECT_FALSE(result.IsSuccess());
}

TEST(SubslotSchedulerTest, ValidateConfigZeroSlotDuration) {
    SubslotConfig config;
    config.num_subslots = 5;

    auto result = SubslotScheduler::ValidateConfig(0, config, 100);
    EXPECT_FALSE(result.IsSuccess());
}

TEST(SubslotSchedulerTest, ValidateConfigGuardExceedsSlot) {
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 300;  // 1500 ms > 1000 ms

    auto result = SubslotScheduler::ValidateConfig(1000, config, 100);
    EXPECT_FALSE(result.IsSuccess());
}

TEST(SubslotSchedulerTest, ValidateConfigToaExceedsTxWindow) {
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 10;

    // tx_window = (1000 - 50 - 30) / 5 = 184 ms
    // ToA = 200 ms > 184 ms
    auto result = SubslotScheduler::ValidateConfig(1000, config, 200);
    EXPECT_FALSE(result.IsSuccess());
}

TEST(SubslotSchedulerTest, ValidateConfigToaFitsExactly) {
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 10;

    // Trailing guard = 30 ms; tx_window = (1000 - 50 - 30) / 5 = 184 ms
    // ToA = 184 ms <= 184 ms
    auto result = SubslotScheduler::ValidateConfig(1000, config, 184);
    EXPECT_TRUE(result.IsSuccess());
}

// ============================================================================
// IsSubslottedSlotType
// ============================================================================

TEST(SubslotSchedulerTest, IsSubslottedSlotTypeSyncBeaconTx) {
    EXPECT_TRUE(
        SubslotScheduler::IsSubslottedSlotType(SlotType::SYNC_BEACON_TX));
}

TEST(SubslotSchedulerTest, IsSubslottedSlotTypeDiscoveryRx) {
    EXPECT_TRUE(SubslotScheduler::IsSubslottedSlotType(SlotType::DISCOVERY_RX));
}

TEST(SubslotSchedulerTest, IsSubslottedSlotTypeNonSubslotted) {
    EXPECT_FALSE(SubslotScheduler::IsSubslottedSlotType(SlotType::TX));
    EXPECT_FALSE(SubslotScheduler::IsSubslottedSlotType(SlotType::RX));
    EXPECT_FALSE(SubslotScheduler::IsSubslottedSlotType(SlotType::SLEEP));
    EXPECT_FALSE(SubslotScheduler::IsSubslottedSlotType(SlotType::CONTROL_RX));
    EXPECT_FALSE(SubslotScheduler::IsSubslottedSlotType(SlotType::CONTROL_TX));
    EXPECT_FALSE(
        SubslotScheduler::IsSubslottedSlotType(SlotType::SYNC_BEACON_RX));
}

// ============================================================================
// Consistency Checks
// ============================================================================

TEST(SubslotSchedulerTest, ConsistentTimingForSameInput) {
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 10;
    config.strategy = SubslotAssignment::ADDRESS_MODULO;

    auto t1 = SubslotScheduler::ComputeTiming(1000, config, 2);
    auto t2 = SubslotScheduler::ComputeTiming(1000, config, 2);

    EXPECT_EQ(t1.assigned_subslot, t2.assigned_subslot);
    EXPECT_EQ(t1.tx_start_offset_ms, t2.tx_start_offset_ms);
    EXPECT_EQ(t1.tx_window_ms, t2.tx_window_ms);
    EXPECT_EQ(t1.subslot_duration_ms, t2.subslot_duration_ms);
}

TEST(SubslotSchedulerTest, DifferentNodesGetDifferentOffsets) {
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 10;
    config.strategy = SubslotAssignment::ADDRESS_MODULO;

    auto t0 =
        SubslotScheduler::ComputeTiming(1000, config, 100);  // 100 % 5 = 0
    auto t1 =
        SubslotScheduler::ComputeTiming(1000, config, 101);  // 101 % 5 = 1
    auto t2 =
        SubslotScheduler::ComputeTiming(1000, config, 102);  // 102 % 5 = 2

    EXPECT_NE(t0.tx_start_offset_ms, t1.tx_start_offset_ms);
    EXPECT_NE(t1.tx_start_offset_ms, t2.tx_start_offset_ms);
    EXPECT_NE(t0.tx_start_offset_ms, t2.tx_start_offset_ms);
}

/**
 * Rule B7 of the authenticated mode, the sender's side of the start limit:
 * one guard time and the latency budget of 100 ms after the slot start. No
 * limit without a guard time, and none in a slot that ends before the
 * limit a receiver would use (two guard times and the budget).
 * Lean: not modelled.
 */
TEST(SlotTxBudgetTest, SenderStartLimitIsGuardPlusLatencyBudget) {
    EXPECT_EQ(SenderStartLimitMs(50, 1000), 150u);
    EXPECT_EQ(SenderStartLimitMs(10, 1000), 110u);
    EXPECT_EQ(SenderStartLimitMs(0, 1000), 0u);
    EXPECT_EQ(SenderStartLimitMs(50, 201), 150u);
    EXPECT_EQ(SenderStartLimitMs(50, 200), 0u);
    EXPECT_EQ(SenderStartLimitMs(500, 1000), 0u);
}

}  // namespace
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
