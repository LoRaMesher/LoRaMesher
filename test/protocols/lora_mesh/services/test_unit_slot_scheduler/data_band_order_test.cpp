/**
 * @file data_band_order_test.cpp
 * @brief Unit tests for the order of the data band (ascending, interleaved)
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>
#include <vector>

#include "protocols/lora_mesh/services/slot_scheduler.hpp"
#include "types/configurations/slot_config.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace {

using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
using NetworkNodeRoute = types::protocols::lora_mesh::NetworkNodeRoute;
using SlotAllocation = types::protocols::lora_mesh::SlotAllocation;

SlotConfig OrderConfig(DataBandOrder order, uint8_t data_slots = 2) {
    SlotConfig config;
    config.default_data_slots = data_slots;
    config.data_band_order = order;
    return config;
}

std::vector<uint8_t> Owners(const SlotConfig& config, uint8_t control_slots) {
    std::vector<uint8_t> owners;
    const SlotCount band =
        static_cast<SlotCount>(control_slots) * config.default_data_slots;
    for (SlotCount k = 0; k < band; k++) {
        owners.push_back(DataSlotControlIndex(config, control_slots, k));
    }
    return owners;
}

TEST(DataBandOrderTest, AscendingGivesEachIndexConsecutiveSlots) {
    EXPECT_EQ(Owners(OrderConfig(DataBandOrder::ASCENDING), 4),
              (std::vector<uint8_t>{0, 0, 1, 1, 2, 2, 3, 3}));
}

TEST(DataBandOrderTest, InterleavedAlternatesAscendingAndDescendingOwners) {
    EXPECT_EQ(Owners(OrderConfig(DataBandOrder::INTERLEAVED), 4),
              (std::vector<uint8_t>{0, 3, 1, 2, 2, 1, 3, 0}));
}

TEST(DataBandOrderTest, InterleavedWithOddNodeCount) {
    EXPECT_EQ(Owners(OrderConfig(DataBandOrder::INTERLEAVED), 5),
              (std::vector<uint8_t>{0, 4, 1, 3, 2, 2, 3, 1, 4, 0}));
}

TEST(DataBandOrderTest, InterleavedWithThreeSlotsPerNode) {
    EXPECT_EQ(Owners(OrderConfig(DataBandOrder::INTERLEAVED, 3), 4),
              (std::vector<uint8_t>{0, 0, 3, 1, 1, 2, 2, 2, 1, 3, 3, 0}));
}

TEST(DataBandOrderTest, OneSlotPerNodeIsTheSameInBothOrders) {
    for (uint8_t nodes = 1; nodes <= 50; nodes++) {
        EXPECT_EQ(Owners(OrderConfig(DataBandOrder::INTERLEAVED, 1), nodes),
                  Owners(OrderConfig(DataBandOrder::ASCENDING, 1), nodes));
    }
}

TEST(DataBandOrderTest, NoDataSlotsPerNodeOwnsNothing) {
    EXPECT_EQ(
        DataSlotControlIndex(OrderConfig(DataBandOrder::INTERLEAVED, 0), 4, 3),
        0);
}

TEST(DataBandOrderTest, EveryIndexKeepsItsNumberOfSlots) {
    for (uint8_t per_node = 1; per_node <= 5; per_node++) {
        for (uint8_t nodes = 1; nodes <= 50; nodes++) {
            const auto owners = Owners(
                OrderConfig(DataBandOrder::INTERLEAVED, per_node), nodes);
            std::map<uint8_t, int> count;
            for (uint8_t owner : owners) {
                ASSERT_LT(owner, nodes);
                count[owner]++;
            }
            for (uint8_t index = 0; index < nodes; index++) {
                EXPECT_EQ(count[index], per_node)
                    << "index " << int(index) << " of " << int(nodes)
                    << " nodes, " << int(per_node) << " slots per node";
            }
        }
    }
}

TEST(DataBandOrderTest, InterleavedKeepsTheFirstSlotOfEveryIndex) {
    for (uint8_t nodes = 1; nodes <= 50; nodes++) {
        const auto ascending =
            Owners(OrderConfig(DataBandOrder::ASCENDING), nodes);
        const auto interleaved =
            Owners(OrderConfig(DataBandOrder::INTERLEAVED), nodes);
        for (size_t k = 0; k < ascending.size(); k += 2) {
            EXPECT_EQ(interleaved[k], ascending[k]);
        }
    }
}

TEST(DataBandOrderTest, UplinkAndDownlinkPassesBothExist) {
    // Positions of each index: the ascending-pass slot of index i comes
    // before the one of index i + 1, and the descending-pass slot of index
    // i + 1 comes before the one of index i, with a slot in between
    const uint8_t nodes = 8;
    const auto owners = Owners(OrderConfig(DataBandOrder::INTERLEAVED), nodes);
    std::vector<int> up(nodes, -1), down(nodes, -1);
    for (size_t k = 0; k < owners.size(); k++) {
        (k % 2 == 0 ? up : down)[owners[k]] = static_cast<int>(k);
    }
    for (uint8_t i = 0; i + 1 < nodes; i++) {
        EXPECT_EQ(up[i + 1] - up[i], 2);
        EXPECT_EQ(down[i] - down[i + 1], 2);
    }
}

/// One node's scheduler and its local view of the network
struct OrderRig {
    OrderRig(AddressType address, uint8_t control_index, DataBandOrder order,
             uint8_t node_count = kNodes, uint8_t depth = kDepth)
        : self(address),
          index(control_index),
          band_order(order),
          count(node_count),
          network_depth(depth) {
        SlotScheduler::Host host;
        host.get_routing_nodes = [this]() {
            return nodes;
        };
        host.get_hop_distance_to_nm = []() -> uint8_t {
            return 1;
        };
        host.get_slot_duration = []() -> uint32_t {
            return 1000;
        };
        host.calculate_nm_tx_time = [](uint8_t, uint8_t) -> uint32_t {
            return 10;
        };
        host.notify_superframe = [](uint16_t) -> Result {
            return Result::Success();
        };
        scheduler = std::make_unique<SlotScheduler>(std::move(host));
    }

    void AddNeighbour(AddressType address, uint8_t control_index) {
        NetworkNodeRoute node(address, /*time=*/0, /*is_manager=*/false,
                              /*caps=*/0, /*data_slots=*/2, /*hops=*/1);
        node.is_active = true;
        node.control_slot_index = control_index;
        nodes.push_back(node);
    }

    std::vector<SlotAllocation> Build() {
        SlotScheduler::Context ctx;
        ctx.node_address = self;
        ctx.network_manager = kManager;
        ctx.current_network_depth = network_depth;
        ctx.number_of_slots_per_superframe = kFrameSlots;
        ctx.beacon_node_count = count;
        ctx.my_control_slot_index = index;
        ctx.slots.default_data_slots = 2;
        ctx.slots.data_band_order = band_order;
        EXPECT_TRUE(scheduler->UpdateSlotTableIfDirty(ctx, true).IsSuccess());
        return scheduler->GetSlotTable();
    }

    static constexpr AddressType kManager = 0x2000;
    static constexpr uint8_t kNodes = 10;
    static constexpr uint8_t kDepth = 3;
    static constexpr uint8_t kFrameSlots = 80;

    AddressType self;
    uint8_t index;
    DataBandOrder band_order;
    uint8_t count;
    uint8_t network_depth;
    std::vector<NetworkNodeRoute> nodes;
    std::unique_ptr<SlotScheduler> scheduler;
};

std::vector<size_t> TxSlots(const std::vector<SlotAllocation>& table) {
    std::vector<size_t> slots;
    for (size_t i = 0; i < table.size(); i++) {
        if (table[i].type == SlotType::TX) {
            slots.push_back(i);
        }
    }
    return slots;
}

TEST(DataBandOrderTest, SchedulerPlacesInterleavedTxSlots) {
    // Sync band 4 slots, control band 10 slots: data band starts at slot 14
    const size_t start = OrderRig::kDepth + 1 + OrderRig::kNodes;
    for (uint8_t index = 0; index < OrderRig::kNodes; index++) {
        OrderRig rig(0x1000 + index, index, DataBandOrder::INTERLEAVED);
        const auto tx = TxSlots(rig.Build());
        const size_t up = start + 2u * index;
        const size_t down = start + 2u * (OrderRig::kNodes - 1 - index) + 1;
        EXPECT_EQ(
            tx, (std::vector<size_t>{std::min(up, down), std::max(up, down)}));
    }
}

TEST(DataBandOrderTest, NodesWithDifferentViewsNeverShareATxSlot) {
    for (DataBandOrder order :
         {DataBandOrder::ASCENDING, DataBandOrder::INTERLEAVED}) {
        std::map<size_t, int> transmitters;
        for (uint8_t index = 0; index < OrderRig::kNodes; index++) {
            OrderRig rig(0x1000 + index, index, order);
            // Each node knows a different part of the network
            for (uint8_t other = 0; other < index; other += 2) {
                rig.AddNeighbour(0x1000 + other, other);
            }
            for (size_t slot : TxSlots(rig.Build())) {
                transmitters[slot]++;
            }
        }
        EXPECT_EQ(transmitters.size(), 2u * OrderRig::kNodes);
        for (const auto& [slot, count] : transmitters) {
            EXPECT_EQ(count, 1) << "slot " << slot;
        }
    }
}

TEST(DataBandOrderTest, NeighbourListensInBothInterleavedSlots) {
    OrderRig sender(0x1003, 3, DataBandOrder::INTERLEAVED);
    OrderRig listener(0x1006, 6, DataBandOrder::INTERLEAVED);
    listener.AddNeighbour(0x1003, 3);
    const auto sender_table = sender.Build();
    const auto listener_table = listener.Build();
    const auto tx = TxSlots(sender_table);
    ASSERT_EQ(tx.size(), 2u);
    for (size_t slot : tx) {
        EXPECT_EQ(listener_table[slot].type, SlotType::RX);
        EXPECT_EQ(listener_table[slot].target_address, 0x1003);
    }
    size_t rx_count = 0;
    for (const auto& slot : listener_table) {
        rx_count += slot.type == SlotType::RX ? 1 : 0;
    }
    EXPECT_EQ(rx_count, 2u);
}

TEST(DataBandOrderTest, TruncatedInterleavedBandCutsTheMiddleIndices) {
    // 6 nodes and a budget of 4 data slots: blocks 0 and 1 only
    SlotConfig config = OrderConfig(DataBandOrder::INTERLEAVED);
    std::vector<uint8_t> owners;
    for (SlotCount k = 0; k < 4; k++) {
        owners.push_back(DataSlotControlIndex(config, 6, k));
    }
    EXPECT_EQ(owners, (std::vector<uint8_t>{0, 5, 1, 4}));
}

TEST(DataBandOrderTest, NodesWithDifferentOrdersShareATxSlot) {
    // The order is a network-wide setting: a node that uses another order
    // than its network transmits in a slot of another node
    OrderRig manager(0x1000, 0, DataBandOrder::ASCENDING, 4);
    OrderRig member(0x1003, 3, DataBandOrder::INTERLEAVED, 4);
    const auto manager_tx = TxSlots(manager.Build());
    const auto member_tx = TxSlots(member.Build());
    size_t shared = 0;
    for (size_t slot : member_tx) {
        shared += std::count(manager_tx.begin(), manager_tx.end(), slot);
    }
    EXPECT_EQ(shared, 1u);
}

/// What a node with out-of-date beacon values does to the data band
struct StaleEffect {
    int own_slots_kept = 0;       ///< TX slots that are still its own
    int foreign_tx_slots = 0;     ///< TX slots that are not its own
    int foreign_owned_slots = 0;  ///< Of those, slots another node transmits in
};

StaleEffect MeasureStale(DataBandOrder order, uint8_t index, uint8_t true_count,
                         uint8_t true_depth, uint8_t stale_count,
                         uint8_t stale_depth) {
    std::map<size_t, uint8_t> true_owner;
    for (uint8_t other = 0; other < true_count; other++) {
        OrderRig rig(0x1000 + other, other, order, true_count, true_depth);
        for (size_t slot : TxSlots(rig.Build())) {
            true_owner[slot] = other;
        }
    }
    OrderRig stale(0x1000 + index, index, order, stale_count, stale_depth);
    StaleEffect effect;
    for (size_t slot : TxSlots(stale.Build())) {
        auto it = true_owner.find(slot);
        if (it != true_owner.end() && it->second == index) {
            effect.own_slots_kept++;
        } else {
            effect.foreign_tx_slots++;
            if (it != true_owner.end()) {
                effect.foreign_owned_slots++;
            }
        }
    }
    return effect;
}

TEST(DataBandOrderTest, StaleNodeCountCostsMoreWithTheInterleavedOrder) {
    // 10 nodes, one member still holds a node count of 9
    int kept[2] = {0, 0};
    int foreign[2] = {0, 0};
    int collisions[2] = {0, 0};
    for (int o = 0; o < 2; o++) {
        const DataBandOrder order =
            o == 0 ? DataBandOrder::ASCENDING : DataBandOrder::INTERLEAVED;
        for (uint8_t index = 0; index < 9; index++) {
            const StaleEffect effect = MeasureStale(order, index, 10, 3, 9, 3);
            kept[o] += effect.own_slots_kept;
            foreign[o] += effect.foreign_tx_slots;
            collisions[o] += effect.foreign_owned_slots;
            if (o == 0) {
                EXPECT_EQ(effect.own_slots_kept, 1);
                EXPECT_EQ(effect.foreign_tx_slots, 1);
            } else {
                EXPECT_LE(effect.own_slots_kept, 1);
            }
        }
    }
    printf(
        "[stale count 9 of 10] ascending: own slots kept %d of 18, "
        "foreign TX slots %d, of which owned by another node %d\n",
        kept[0], foreign[0], collisions[0]);
    printf(
        "[stale count 9 of 10] interleaved: own slots kept %d of 18, "
        "foreign TX slots %d, of which owned by another node %d\n",
        kept[1], foreign[1], collisions[1]);
    EXPECT_EQ(kept[0], 9);
    EXPECT_EQ(collisions[0], 8);
    EXPECT_LT(kept[1], kept[0]);
    EXPECT_GT(collisions[1], collisions[0]);
}

TEST(DataBandOrderTest, StaleDepthCostsMoreWithTheInterleavedOrder) {
    // 10 nodes at depth 3, one member still holds depth 4
    int kept[2] = {0, 0};
    int collisions[2] = {0, 0};
    for (int o = 0; o < 2; o++) {
        const DataBandOrder order =
            o == 0 ? DataBandOrder::ASCENDING : DataBandOrder::INTERLEAVED;
        for (uint8_t index = 0; index < 10; index++) {
            const StaleEffect effect = MeasureStale(order, index, 10, 3, 10, 4);
            kept[o] += effect.own_slots_kept;
            collisions[o] += effect.foreign_owned_slots;
        }
        printf(
            "[stale depth 4 of 3] %s: own slots kept %d of 20, TX slots "
            "owned by another node %d\n",
            o == 0 ? "ascending" : "interleaved", kept[o], collisions[o]);
    }
    EXPECT_EQ(kept[0], 10);
    EXPECT_LT(kept[1], kept[0]);
    EXPECT_GT(collisions[1], collisions[0]);
}

}  // namespace
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
