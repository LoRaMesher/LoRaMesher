/**
 * @file slot_lookup_test.cpp
 * @brief Unit tests for finding the allocation of one slot in the slot table.
 *
 * Every layout the scheduler produces is checked slot by slot: the entry of
 * slot N sits at position N of the table, and a search of the whole table by
 * slot number returns that entry.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <vector>

#include "protocols/lora_mesh/services/slot_scheduler.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace {

using SlotAllocation = types::protocols::lora_mesh::SlotAllocation;
using SlotType = SlotAllocation::SlotType;
using NetworkNodeRoute = types::protocols::lora_mesh::NetworkNodeRoute;

/// Type of a slot and its position among the discovery slots.
struct SlotLookup {
    SlotType type = SlotType::SLEEP;
    uint8_t discovery_index = 0;
};

/**
 * @brief Search the whole table for @p current_slot by slot number.
 *
 * Counts, on the way, the discovery slots numbered below @p current_slot.
 */
SlotLookup SearchTable(const SlotScheduler& scheduler, uint16_t current_slot) {
    SlotLookup found;
    scheduler.ForEachSlot([&](const SlotAllocation& allocation) {
        if (allocation.slot_number == current_slot) {
            found.type = allocation.type;
        } else if (allocation.slot_number < current_slot &&
                   allocation.IsDiscoverySlot()) {
            found.discovery_index++;
        }
    });
    return found;
}

/// Slots to look up: every slot of the table, then slots past its end.
std::vector<uint16_t> SlotsToLookUp(size_t table_size) {
    std::vector<uint16_t> slots;
    for (size_t slot = 0; slot < table_size + 4; ++slot) {
        slots.push_back(static_cast<uint16_t>(slot));
    }
    for (uint16_t slot : {uint16_t{255}, uint16_t{256}, uint16_t{511},
                          uint16_t{512}, uint16_t{513}, uint16_t{0xFFFF}}) {
        slots.push_back(slot);
    }
    return slots;
}

/**
 * @brief Check the lookup of every slot of @p scheduler's table.
 *
 * The table is ordered by slot number, a slot past its end is SLEEP, and the
 * discovery index of a slot is the number of discovery slots before it,
 * counted in 8 bits.
 */
void ExpectTableIndexedBySlot(const SlotScheduler& scheduler) {
    const std::vector<SlotAllocation> table = scheduler.GetSlotTable();
    ASSERT_EQ(table.size(), scheduler.GetSlotCount());
    for (size_t i = 0; i < table.size(); ++i) {
        ASSERT_EQ(table[i].slot_number, i) << "position " << i;
    }

    for (uint16_t slot : SlotsToLookUp(table.size())) {
        const SlotLookup searched = SearchTable(scheduler, slot);

        const bool in_table = slot < table.size();
        const SlotType expected_type =
            in_table ? table[slot].type : SlotType::SLEEP;
        const size_t before = std::min<size_t>(slot, table.size());
        const auto discovery_before = std::count_if(
            table.begin(), table.begin() + static_cast<std::ptrdiff_t>(before),
            [](const SlotAllocation& allocation) {
                return allocation.IsDiscoverySlot();
            });

        ASSERT_EQ(searched.type, expected_type) << "slot " << slot;
        ASSERT_EQ(searched.discovery_index,
                  static_cast<uint8_t>(discovery_before))
            << "slot " << slot;

        const SlotScheduler::SlotLookup direct = scheduler.LookUpSlot(slot);
        ASSERT_EQ(direct.type, searched.type) << "slot " << slot;
        const bool discovery_slot = searched.type == SlotType::DISCOVERY_RX ||
                                    searched.type == SlotType::DISCOVERY_TX;
        ASSERT_EQ(direct.discovery_index,
                  discovery_slot ? searched.discovery_index : 0)
            << "slot " << slot;
    }
}

size_t CountType(const SlotScheduler& scheduler, SlotType type) {
    const auto table = scheduler.GetSlotTable();
    return static_cast<size_t>(std::count_if(
        table.begin(), table.end(),
        [type](const SlotAllocation& slot) { return slot.type == type; }));
}

class SlotLookupTest : public ::testing::Test {
   protected:
    void SetUp() override { scheduler_ = MakeScheduler(); }

    std::unique_ptr<SlotScheduler> MakeScheduler() {
        SlotScheduler::Host host;
        host.get_routing_nodes = [this]() {
            return nodes_;
        };
        host.get_hop_distance_to_nm = [this]() {
            return hop_distance_;
        };
        host.get_slot_duration = []() -> uint32_t {
            return 1000;
        };
        host.calculate_nm_tx_time = [this](uint8_t, uint8_t) {
            return nm_tx_time_ms_;
        };
        host.notify_superframe = [](uint16_t) -> Result {
            return Result::Success();
        };
        return std::make_unique<SlotScheduler>(std::move(host));
    }

    /// Context of the Network Manager (node 1) that created the network.
    SlotScheduler::Context NmContext() const {
        SlotScheduler::Context ctx;
        ctx.node_address = 1;
        ctx.network_manager = 1;
        ctx.in_network_manager_state = true;
        ctx.network_creator = true;
        ctx.my_control_slot_index = 0;
        return ctx;
    }

    /// Context of a member following the superframe the beacon announces.
    SlotScheduler::Context MemberContext(uint8_t control_index,
                                         uint8_t node_count, uint8_t depth,
                                         SlotCount announced_slots) const {
        SlotScheduler::Context ctx;
        ctx.node_address = static_cast<AddressType>(0x100 + control_index);
        ctx.network_manager = 0x100;
        ctx.current_network_depth = depth;
        ctx.number_of_slots_per_superframe = announced_slots;
        ctx.beacon_node_count = node_count;
        ctx.my_control_slot_index = control_index;
        return ctx;
    }

    /// Add a direct neighbour holding @p control_index.
    void AddNeighbour(uint8_t control_index) {
        NetworkNodeRoute node(static_cast<AddressType>(0x100 + control_index),
                              /*time=*/0, /*is_manager=*/control_index == 0,
                              /*caps=*/0, /*slots=*/2, /*hops=*/1);
        node.is_active = true;
        node.control_slot_index = control_index;
        nodes_.push_back(node);
    }

    void Build(const SlotScheduler::Context& ctx) {
        ASSERT_TRUE(scheduler_->UpdateSlotTableIfDirty(ctx, true).IsSuccess());
    }

    std::unique_ptr<SlotScheduler> scheduler_;
    std::vector<NetworkNodeRoute> nodes_;
    uint8_t hop_distance_ = 0;
    uint32_t nm_tx_time_ms_ = 10;
};

TEST_F(SlotLookupTest, EmptyTable) {
    EXPECT_EQ(scheduler_->GetSlotCount(), 0u);
    ExpectTableIndexedBySlot(*scheduler_);
}

TEST_F(SlotLookupTest, TableClearedByReset) {
    Build(NmContext());
    ASSERT_GT(scheduler_->GetSlotCount(), 0u);

    scheduler_->Reset();

    EXPECT_EQ(scheduler_->GetSlotCount(), 0u);
    ExpectTableIndexedBySlot(*scheduler_);
}

TEST_F(SlotLookupTest, SmallManagerTable) {
    Build(NmContext());

    EXPECT_EQ(scheduler_->GetSlotCount(), kMinSuperframeSlots);
    EXPECT_EQ(CountType(*scheduler_, SlotType::DISCOVERY_RX), 2u);
    ExpectTableIndexedBySlot(*scheduler_);
}

TEST_F(SlotLookupTest, MidSizeMemberTable) {
    // 10 nodes, 3 hops deep, 198 slots: the member at control index 4 is two
    // hops from the manager and hears three neighbours
    hop_distance_ = 2;
    AddNeighbour(1);
    AddNeighbour(5);
    AddNeighbour(7);

    Build(MemberContext(/*control_index=*/4, /*node_count=*/10, /*depth=*/3,
                        /*announced_slots=*/198));

    EXPECT_EQ(scheduler_->GetSlotCount(), 198u);
    EXPECT_EQ(CountType(*scheduler_, SlotType::CONTROL_TX), 1u);
    EXPECT_EQ(CountType(*scheduler_, SlotType::TX), 2u);
    EXPECT_EQ(CountType(*scheduler_, SlotType::RX), 6u);
    EXPECT_EQ(CountType(*scheduler_, SlotType::DISCOVERY_RX), 8u);
    ExpectTableIndexedBySlot(*scheduler_);
}

TEST_F(SlotLookupTest, LargestManagerTable) {
    // A full network whose duty cycle asks for more slots than a table holds
    nm_tx_time_ms_ = 6000;
    for (uint8_t index = 1; index < 50; ++index) {
        AddNeighbour(index);
    }
    SlotScheduler::Context ctx = NmContext();
    ctx.current_network_depth = 3;

    Build(ctx);

    EXPECT_EQ(scheduler_->GetSlotCount(), kMaxSuperframeSlots);
    EXPECT_EQ(scheduler_->GetAllocatedControlSlots(), 50u);
    EXPECT_EQ(CountType(*scheduler_, SlotType::RX), 98u);
    EXPECT_EQ(CountType(*scheduler_, SlotType::DISCOVERY_RX), 8u);
    ExpectTableIndexedBySlot(*scheduler_);
}

TEST_F(SlotLookupTest, AnnouncedSuperframeBeyondTheTable) {
    hop_distance_ = 1;
    AddNeighbour(0);

    Build(MemberContext(/*control_index=*/1, /*node_count=*/2, /*depth=*/1,
                        /*announced_slots=*/0xFFFF));

    EXPECT_EQ(scheduler_->GetSlotCount(), kMaxSuperframeSlots);
    ExpectTableIndexedBySlot(*scheduler_);
}

TEST_F(SlotLookupTest, ActiveBandsLongerThanTheSuperframe) {
    // 6 sync, 30 control and 60 data slots do not fit in 40 slots
    hop_distance_ = 5;
    AddNeighbour(3);

    Build(MemberContext(/*control_index=*/2, /*node_count=*/30, /*depth=*/5,
                        /*announced_slots=*/40));

    EXPECT_EQ(scheduler_->GetSlotCount(), 40u);
    ExpectTableIndexedBySlot(*scheduler_);
}

TEST_F(SlotLookupTest, DiscoveryTable) {
    ASSERT_TRUE(scheduler_->SetDiscoverySlots().IsSuccess());

    EXPECT_EQ(scheduler_->GetSlotCount(), 10u);
    EXPECT_EQ(CountType(*scheduler_, SlotType::DISCOVERY_RX), 10u);
    ExpectTableIndexedBySlot(*scheduler_);
}

TEST_F(SlotLookupTest, DiscoveryTableWithForwardingSlot) {
    ASSERT_TRUE(scheduler_->SetDiscoverySlots().IsSuccess());
    ASSERT_TRUE(scheduler_->ScheduleDiscoverySlotForwarding(0x0100));

    EXPECT_EQ(CountType(*scheduler_, SlotType::DISCOVERY_TX), 1u);
    ExpectTableIndexedBySlot(*scheduler_);
}

TEST_F(SlotLookupTest, DiscoveryTableAfterALargeSuperframe) {
    // The discovery table keeps the size of the superframe it replaces, so
    // it can hold more discovery slots than an 8-bit index counts
    nm_tx_time_ms_ = 3000;
    Build(NmContext());
    ASSERT_EQ(scheduler_->GetSlotCount(), 300u);

    ASSERT_TRUE(scheduler_->SetDiscoverySlots().IsSuccess());

    EXPECT_EQ(scheduler_->GetSlotCount(), 300u);
    EXPECT_EQ(CountType(*scheduler_, SlotType::DISCOVERY_RX), 300u);
    EXPECT_EQ(SearchTable(*scheduler_, 299).discovery_index, 299 - 256);
    ExpectTableIndexedBySlot(*scheduler_);
}

TEST_F(SlotLookupTest, JoiningTable) {
    hop_distance_ = 2;
    AddNeighbour(1);

    ASSERT_TRUE(scheduler_
                    ->SetJoiningSlots(MemberContext(
                        /*control_index=*/0xFF, /*node_count=*/10, /*depth=*/3,
                        /*announced_slots=*/198))
                    .IsSuccess());

    EXPECT_EQ(scheduler_->GetSlotCount(), 198u);
    EXPECT_EQ(CountType(*scheduler_, SlotType::DISCOVERY_TX), 1u);
    EXPECT_EQ(CountType(*scheduler_, SlotType::DISCOVERY_RX), 7u);
    ExpectTableIndexedBySlot(*scheduler_);
}

TEST_F(SlotLookupTest, TableWithExpandedSyncListening) {
    hop_distance_ = 2;
    SlotScheduler::Context ctx = MemberContext(
        /*control_index=*/4, /*node_count=*/10, /*depth=*/3,
        /*announced_slots=*/198);
    Build(ctx);

    ctx.no_received_sync_beacon_count = kExpandListeningThreshold;
    scheduler_->ExpandSyncBeaconListening(ctx);

    EXPECT_EQ(CountType(*scheduler_, SlotType::SYNC_BEACON_RX), 4u);
    ExpectTableIndexedBySlot(*scheduler_);
}

TEST_F(SlotLookupTest, RestoredSchedule) {
    hop_distance_ = 2;
    AddNeighbour(1);
    AddNeighbour(5);
    Build(MemberContext(/*control_index=*/4, /*node_count=*/10, /*depth=*/3,
                        /*announced_slots=*/198));
    const storage::SlotSchedule saved = scheduler_->GetSchedule();

    auto restored = MakeScheduler();
    ASSERT_TRUE(restored->RestoreSchedule(saved));

    EXPECT_EQ(restored->GetSlotTable(), scheduler_->GetSlotTable());
    ExpectTableIndexedBySlot(*restored);
}

TEST_F(SlotLookupTest, RestoredLargestSchedule) {
    Build(MemberContext(/*control_index=*/1, /*node_count=*/2, /*depth=*/1,
                        /*announced_slots=*/0xFFFF));
    const storage::SlotSchedule saved = scheduler_->GetSchedule();
    ASSERT_EQ(saved.slots.size(), kMaxSuperframeSlots);

    auto restored = MakeScheduler();
    ASSERT_TRUE(restored->RestoreSchedule(saved));

    ExpectTableIndexedBySlot(*restored);
}

}  // namespace
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
