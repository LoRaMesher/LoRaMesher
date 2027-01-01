/**
 * @file silent_run_test.cpp
 * @brief Runs of SLEEP slots, the sleep band and their generation counter
 *
 * Three nodes in a line (manager, relay, leaf) build their slot tables from
 * the same beacon parameters. SlotScheduler::FindSilentRun() is compared
 * with a search written here over a copy of each table.
 */
#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "protocols/lora_mesh/services/slot_scheduler.hpp"
#include "protocols/lora_mesh_protocol.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace {

using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
using NetworkNodeRoute = types::protocols::lora_mesh::NetworkNodeRoute;
using SlotAllocation = types::protocols::lora_mesh::SlotAllocation;
using SilentRun = SlotScheduler::SilentRun;

constexpr AddressType kManager = 0x0001;
constexpr AddressType kRelay = 0x0002;
constexpr AddressType kLeaf = 0x0003;
constexpr uint8_t kDataSlots = 2;
constexpr uint8_t kDepth = 2;
constexpr uint8_t kControlSlots = 3;
constexpr uint16_t kFrameSlots = 40;
/// Sync band (depth + 1), control band and data band of the three nodes
constexpr uint16_t kSleepBandStart =
    kDepth + 1 + kControlSlots + kControlSlots * kDataSlots;

/// One node of the line with its own scheduler and view of the network
struct Member {
    Member(AddressType address, uint8_t control_index, uint8_t hop_distance)
        : self(address), index(control_index), hop(hop_distance) {
        SlotScheduler::Host host;
        host.get_routing_nodes = [this]() {
            return nodes;
        };
        host.get_hop_distance_to_nm = [this]() {
            return hop;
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

    /// Add a node this one hears directly
    void Hears(AddressType address, uint8_t control_index, uint8_t hops) {
        NetworkNodeRoute node(address, /*time=*/0, address == kManager,
                              /*caps=*/0, kDataSlots, hops);
        node.is_active = true;
        node.control_slot_index = control_index;
        nodes.push_back(node);
    }

    SlotScheduler::Context Context(
        uint16_t frame_slots = kFrameSlots,
        uint8_t control_slots = kControlSlots) const {
        SlotScheduler::Context ctx;
        ctx.node_address = self;
        ctx.network_manager = kManager;
        ctx.in_network_manager_state = (self == kManager);
        ctx.current_network_depth = kDepth;
        ctx.number_of_slots_per_superframe = frame_slots;
        ctx.beacon_node_count = control_slots;
        ctx.my_control_slot_index = index;
        ctx.slots.max_network_nodes = 50;
        ctx.slots.max_data_slots = 100;
        ctx.slots.default_data_slots = kDataSlots;
        return ctx;
    }

    std::vector<SlotAllocation> Build(uint16_t frame_slots = kFrameSlots,
                                      uint8_t control_slots = kControlSlots) {
        EXPECT_TRUE(scheduler
                        ->UpdateSlotTableIfDirty(
                            Context(frame_slots, control_slots), true)
                        .IsSuccess());
        return scheduler->GetSlotTable();
    }

    AddressType self;
    uint8_t index;
    uint8_t hop;
    std::vector<NetworkNodeRoute> nodes;
    std::unique_ptr<SlotScheduler> scheduler;
};

/// Manager, relay and leaf of a line, each hearing only its neighbours
struct Line {
    Line() : manager(kManager, 0, 0), relay(kRelay, 1, 1), leaf(kLeaf, 2, 2) {
        // The manager counts its members from the indices it assigned
        manager.Hears(kRelay, 1, 1);
        manager.nodes.push_back(Unheard(kLeaf, 2, 2));
        relay.Hears(kManager, 0, 1);
        relay.Hears(kLeaf, 2, 1);
        leaf.Hears(kRelay, 1, 1);
    }

    /// A node known through the routing table only
    static NetworkNodeRoute Unheard(AddressType address, uint8_t control_index,
                                    uint8_t hops) {
        NetworkNodeRoute node(address, /*time=*/0, false, /*caps=*/0,
                              kDataSlots, hops);
        node.is_active = true;
        node.control_slot_index = control_index;
        node.next_hop = kRelay;
        return node;
    }

    std::vector<Member*> All() { return {&manager, &relay, &leaf}; }

    Member manager;
    Member relay;
    Member leaf;
};

bool IsSleep(const std::vector<SlotAllocation>& table, uint32_t slot) {
    return slot >= table.size() || table[slot].type == SlotType::SLEEP;
}

/// The search of FindSilentRun(), written over a copy of the table
std::optional<SilentRun> Reference(const std::vector<SlotAllocation>& table,
                                   uint16_t from, uint16_t total,
                                   uint16_t min_count) {
    for (uint32_t offset = 0; offset < total;) {
        if (!IsSleep(table, (from + offset) % total)) {
            ++offset;
            continue;
        }
        uint32_t length = 0;
        while (length < total &&
               IsSleep(table, (from + offset + length) % total)) {
            ++length;
        }
        if (length >= min_count) {
            SilentRun run;
            run.first_slot = static_cast<uint16_t>((from + offset) % total);
            run.slot_count = static_cast<uint16_t>(length);
            run.slots_ahead = static_cast<uint16_t>(offset);
            if (offset == 0) {
                uint32_t elapsed = 0;
                while (elapsed + length < total &&
                       IsSleep(table, (from + total - 1 - elapsed) % total)) {
                    ++elapsed;
                }
                run.slots_elapsed = static_cast<uint16_t>(elapsed);
            }
            return run;
        }
        offset += length;
    }
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// The layout the tests rely on
// ---------------------------------------------------------------------------

TEST(SilentRunTest, LineTablesHaveTheExpectedBands) {
    Line line;
    const auto manager = line.manager.Build();
    const auto relay = line.relay.Build();
    const auto leaf = line.leaf.Build();
    ASSERT_EQ(manager.size(), kFrameSlots);
    ASSERT_EQ(relay.size(), kFrameSlots);
    ASSERT_EQ(leaf.size(), kFrameSlots);

    // Sync band: the manager sends in slot 0, the relay forwards in slot 1
    EXPECT_EQ(manager[0].type, SlotType::SYNC_BEACON_TX);
    EXPECT_EQ(relay[1].type, SlotType::SYNC_BEACON_TX);
    EXPECT_EQ(leaf[1].type, SlotType::SYNC_BEACON_RX);
    // Data band: the manager does not hear the leaf and sleeps in its slots
    EXPECT_EQ(manager[10].type, SlotType::SLEEP);
    EXPECT_EQ(manager[11].type, SlotType::SLEEP);
    EXPECT_EQ(leaf[6].type, SlotType::SLEEP);
    EXPECT_EQ(leaf[10].type, SlotType::TX);
    EXPECT_EQ(relay[6].type, SlotType::RX);
    EXPECT_EQ(relay[10].type, SlotType::RX);
    // Sleep band, then the discovery tail
    for (const auto* table : {&manager, &relay, &leaf}) {
        EXPECT_EQ((*table)[kSleepBandStart].type, SlotType::SLEEP);
        EXPECT_EQ(table->back().type, SlotType::DISCOVERY_RX);
    }
}

// ---------------------------------------------------------------------------
// FindSilentRun() against the slot table
// ---------------------------------------------------------------------------

TEST(SilentRunTest, MatchesTheSlotTableForManagerRelayAndLeaf) {
    Line line;
    for (Member* member : line.All()) {
        const auto table = member->Build();
        size_t found = 0;
        for (uint16_t from = 0; from < kFrameSlots; ++from) {
            for (uint16_t min_count : {1, 2, 3, 10, 21, 40}) {
                const auto expected =
                    Reference(table, from, kFrameSlots, min_count);
                const auto run = member->scheduler->FindSilentRun(
                    from, kFrameSlots, min_count, false);
                ASSERT_EQ(run.has_value(), expected.has_value())
                    << "node " << member->self << " from " << from << " min "
                    << min_count;
                if (!run) {
                    continue;
                }
                ++found;
                EXPECT_EQ(run->first_slot, expected->first_slot)
                    << "node " << member->self << " from " << from;
                EXPECT_EQ(run->slot_count, expected->slot_count)
                    << "node " << member->self << " from " << from;
                EXPECT_EQ(run->slots_ahead, expected->slots_ahead)
                    << "node " << member->self << " from " << from;
                EXPECT_EQ(run->slots_elapsed, expected->slots_elapsed)
                    << "node " << member->self << " from " << from;
                EXPECT_GE(run->slot_count, min_count);
            }
        }
        EXPECT_GT(found, 100u);
    }
}

TEST(SilentRunTest, ARunUnderWayIsReportedFromTheSlotSearchedFrom) {
    Line line;
    const auto table = line.relay.Build();
    // The relay is active through the data band, so its sleep band run
    // starts exactly at the band
    ASSERT_NE(table[kSleepBandStart - 1].type, SlotType::SLEEP);

    const auto from_start = line.relay.scheduler->FindSilentRun(
        kSleepBandStart, kFrameSlots, 1, false);
    ASSERT_TRUE(from_start.has_value());
    EXPECT_EQ(from_start->first_slot, kSleepBandStart);
    EXPECT_EQ(from_start->slots_ahead, 0u);
    EXPECT_EQ(from_start->slots_elapsed, 0u);

    const auto inside = line.relay.scheduler->FindSilentRun(
        kSleepBandStart + 3, kFrameSlots, 1, false);
    ASSERT_TRUE(inside.has_value());
    EXPECT_EQ(inside->first_slot, kSleepBandStart + 3);
    EXPECT_EQ(inside->slots_ahead, 0u);
    EXPECT_EQ(inside->slots_elapsed, 3u);
    EXPECT_EQ(inside->slot_count + 3, from_start->slot_count);
}

TEST(SilentRunTest, NoRunWhenNoneIsLongEnoughOrTheSuperframeIsEmpty) {
    Line line;
    line.relay.Build();
    EXPECT_FALSE(
        line.relay.scheduler->FindSilentRun(0, kFrameSlots, kFrameSlots, false)
            .has_value());
    EXPECT_FALSE(line.relay.scheduler->FindSilentRun(0, 0, 1, false));
}

TEST(SilentRunTest, SlotsPastTheTableCountAsSleep) {
    Line line;
    line.relay.Build();
    // A superframe announced longer than the table: its tail is SLEEP
    const auto run = line.relay.scheduler->FindSilentRun(
        kFrameSlots, kFrameSlots + 5, 1, false);
    ASSERT_TRUE(run.has_value());
    EXPECT_EQ(run->first_slot, kFrameSlots);
    EXPECT_EQ(run->slot_count, 5u);
    EXPECT_FALSE(run->in_sleep_band);
}

// ---------------------------------------------------------------------------
// The sleep band
// ---------------------------------------------------------------------------

TEST(SilentRunTest, SleepBandIsTheSameForManagerRelayAndLeaf) {
    Line line;
    std::vector<std::vector<SlotAllocation>> tables;
    std::vector<SilentRun> bands;
    for (Member* member : line.All()) {
        tables.push_back(member->Build());
        const auto band =
            member->scheduler->FindSilentRun(0, kFrameSlots, 1, true);
        ASSERT_TRUE(band.has_value()) << "node " << member->self;
        EXPECT_TRUE(band->in_sleep_band);
        bands.push_back(*band);
    }
    for (const auto& band : bands) {
        EXPECT_EQ(band.first_slot, kSleepBandStart);
        EXPECT_EQ(band.first_slot, bands[0].first_slot);
        EXPECT_EQ(band.slot_count, bands[0].slot_count);
    }
    // Every slot of the band is SLEEP for all three, and the discovery tail
    // follows it
    const uint16_t band_end = bands[0].first_slot + bands[0].slot_count;
    for (const auto& table : tables) {
        for (uint16_t slot = bands[0].first_slot; slot < band_end; ++slot) {
            EXPECT_EQ(table[slot].type, SlotType::SLEEP) << "slot " << slot;
        }
        ASSERT_LT(band_end, table.size());
        EXPECT_EQ(table[band_end].type, SlotType::DISCOVERY_RX);
    }
}

TEST(SilentRunTest, SleepSlotsOfOneNodeAreNotMarkedAsTheBand) {
    Line line;
    line.manager.Build();
    line.leaf.Build();

    // The leaf sleeps in the manager's data slots: its own run, not the band
    const auto leaf_run =
        line.leaf.scheduler->FindSilentRun(0, kFrameSlots, 1, false);
    ASSERT_TRUE(leaf_run.has_value());
    EXPECT_LT(leaf_run->first_slot, kSleepBandStart);
    EXPECT_FALSE(leaf_run->in_sleep_band);

    // The manager sleeps in the leaf's data slots, which touch the band: the
    // whole run is longer than the band, the band-only search starts later
    const auto whole =
        line.manager.scheduler->FindSilentRun(6, kFrameSlots, 4, false);
    const auto band =
        line.manager.scheduler->FindSilentRun(6, kFrameSlots, 4, true);
    ASSERT_TRUE(whole.has_value());
    ASSERT_TRUE(band.has_value());
    EXPECT_EQ(whole->first_slot, kSleepBandStart - kDataSlots);
    EXPECT_FALSE(whole->in_sleep_band);
    EXPECT_EQ(band->first_slot, kSleepBandStart);
    EXPECT_TRUE(band->in_sleep_band);
    EXPECT_EQ(whole->slot_count, band->slot_count + kDataSlots);
}

TEST(SilentRunTest, ARestoredScheduleHasNoKnownSleepBand) {
    Line line;
    line.leaf.Build();
    const storage::SlotSchedule saved = line.leaf.scheduler->GetSchedule();

    Member restored(kLeaf, 2, 2);
    ASSERT_TRUE(restored.scheduler->RestoreSchedule(saved));
    EXPECT_FALSE(
        restored.scheduler->FindSilentRun(0, kFrameSlots, 1, true).has_value());
    const auto run = restored.scheduler->FindSilentRun(kSleepBandStart,
                                                       kFrameSlots, 1, false);
    ASSERT_TRUE(run.has_value());
    EXPECT_EQ(run->first_slot, kSleepBandStart);
    EXPECT_FALSE(run->in_sleep_band);

    // The next rebuild finds the band again
    restored.Hears(kRelay, 1, 1);
    restored.Build();
    EXPECT_TRUE(
        restored.scheduler->FindSilentRun(0, kFrameSlots, 1, true).has_value());
}

// ---------------------------------------------------------------------------
// Generation counter
// ---------------------------------------------------------------------------

TEST(SilentRunTest, GenerationStaysWhenARebuildChangesNoSleepSlot) {
    Line line;
    line.relay.Build();
    const uint32_t generation = line.relay.scheduler->GetSilentGeneration();
    const auto run =
        line.relay.scheduler->FindSilentRun(0, kFrameSlots, 1, false);
    ASSERT_TRUE(run.has_value());
    EXPECT_EQ(run->generation, generation);

    for (int i = 0; i < 5; ++i) {
        line.relay.Build();
    }
    EXPECT_EQ(line.relay.scheduler->GetSilentGeneration(), generation);

    // Another owner of a data slot the relay already listens in
    line.relay.nodes.pop_back();
    line.relay.Hears(0x0009, 2, 1);
    const auto table = line.relay.Build();
    ASSERT_EQ(table[10].type, SlotType::RX);
    ASSERT_EQ(table[10].target_address, 0x0009);
    EXPECT_EQ(line.relay.scheduler->GetSilentGeneration(), generation);
}

TEST(SilentRunTest, GenerationGrowsWhenASleepSlotBecomesActive) {
    Line line;
    const auto before = line.leaf.Build();
    ASSERT_EQ(before[6].type, SlotType::SLEEP);
    const uint32_t generation = line.leaf.scheduler->GetSilentGeneration();

    // The leaf starts to hear the manager: its data slots become RX
    line.leaf.Hears(kManager, 0, 1);
    const auto after = line.leaf.Build();
    ASSERT_EQ(after[6].type, SlotType::RX);
    EXPECT_GT(line.leaf.scheduler->GetSilentGeneration(), generation);
}

TEST(SilentRunTest, GenerationGrowsWhenTheBandsMove) {
    Line line;
    line.relay.Build();
    const uint32_t first = line.relay.scheduler->GetSilentGeneration();

    // A fourth node: one more control slot and two more data slots
    line.relay.Build(kFrameSlots, kControlSlots + 1);
    const uint32_t second = line.relay.scheduler->GetSilentGeneration();
    EXPECT_GT(second, first);
    const auto band =
        line.relay.scheduler->FindSilentRun(0, kFrameSlots, 1, true);
    ASSERT_TRUE(band.has_value());
    EXPECT_EQ(band->first_slot, kSleepBandStart + 1 + kDataSlots);
    EXPECT_EQ(band->generation, second);

    // A longer superframe
    line.relay.Build(kFrameSlots + 10, kControlSlots + 1);
    EXPECT_GT(line.relay.scheduler->GetSilentGeneration(), second);
}

TEST(SilentRunTest, GenerationGrowsWhenTheTableIsReplaced) {
    Line line;
    line.leaf.Build();
    uint32_t generation = line.leaf.scheduler->GetSilentGeneration();

    const storage::SlotSchedule saved = line.leaf.scheduler->GetSchedule();
    ASSERT_TRUE(line.leaf.scheduler->RestoreSchedule(saved));
    EXPECT_GT(line.leaf.scheduler->GetSilentGeneration(), generation);
    generation = line.leaf.scheduler->GetSilentGeneration();

    ASSERT_TRUE(line.leaf.scheduler->SetDiscoverySlots().IsSuccess());
    EXPECT_GT(line.leaf.scheduler->GetSilentGeneration(), generation);
    generation = line.leaf.scheduler->GetSilentGeneration();
    EXPECT_FALSE(line.leaf.scheduler->FindSilentRun(0, kFrameSlots, 1, true)
                     .has_value());

    line.leaf.scheduler->Reset();
    EXPECT_GT(line.leaf.scheduler->GetSilentGeneration(), generation);
}

TEST(SilentRunTest, GenerationGrowsWhenSyncListeningExpandsOverSleepSlots) {
    Line line;
    const auto before = line.relay.Build();
    // The relay sleeps in the sync slots of the hop after its own
    size_t asleep = before.size();
    for (size_t i = 1; i < before.size() && asleep == before.size(); ++i) {
        if (before[i].type == SlotType::SLEEP) {
            asleep = i;
        }
    }
    ASSERT_LT(asleep, before.size());
    const uint32_t generation = line.relay.scheduler->GetSilentGeneration();

    SlotScheduler::Context ctx = line.relay.Context();
    ctx.no_received_sync_beacon_count = kExpandListeningThreshold;
    line.relay.scheduler->ExpandSyncBeaconListening(ctx);
    EXPECT_EQ(line.relay.scheduler->GetSlotTable()[asleep].type,
              SlotType::SYNC_BEACON_RX);
    EXPECT_GT(line.relay.scheduler->GetSilentGeneration(), generation);
}

TEST(SilentRunTest, GenerationGrowsWhenSleepSlotsAreOpened) {
    Line line;
    const auto before = line.leaf.Build();
    const uint32_t generation = line.leaf.scheduler->GetSilentGeneration();
    uint16_t asleep = 0;
    for (const auto& slot : before) {
        asleep += slot.type == SlotType::SLEEP ? 1 : 0;
    }
    ASSERT_GT(asleep, 0);

    EXPECT_EQ(line.leaf.scheduler->ListenInSleepSlots(), asleep);
    const auto after = line.leaf.scheduler->GetSlotTable();
    for (size_t i = 0; i < after.size(); ++i) {
        if (before[i].type == SlotType::SLEEP) {
            EXPECT_EQ(after[i].type, SlotType::SYNC_BEACON_RX) << i;
        } else {
            EXPECT_EQ(after[i].type, before[i].type) << i;
        }
    }
    EXPECT_GT(line.leaf.scheduler->GetSilentGeneration(), generation);
    EXPECT_FALSE(line.leaf.scheduler->FindSilentRun(0, kFrameSlots, 1, true)
                     .has_value());
}

TEST(SilentRunTest, JoiningLayoutChangesTheGeneration) {
    Line line;
    line.relay.Build();
    const uint32_t generation = line.relay.scheduler->GetSilentGeneration();
    // Joining turns the data slots into SLEEP slots
    ASSERT_TRUE(line.relay.scheduler->SetJoiningSlots(line.relay.Context())
                    .IsSuccess());
    EXPECT_EQ(line.relay.scheduler->GetSlotTable()[6].type, SlotType::SLEEP);
    EXPECT_GT(line.relay.scheduler->GetSilentGeneration(), generation);
}

// ---------------------------------------------------------------------------
// Placing a run in time
// ---------------------------------------------------------------------------

SilentRun MakeRun(uint16_t first_slot, uint16_t slot_count,
                  uint16_t slots_ahead, uint16_t slots_elapsed = 0,
                  bool in_band = true) {
    SilentRun run;
    run.first_slot = first_slot;
    run.slot_count = slot_count;
    run.slots_ahead = slots_ahead;
    run.slots_elapsed = slots_elapsed;
    run.in_sleep_band = in_band;
    return run;
}

TEST(PlaceSilentWindowTest, ARunAheadStartsOneGuardAfterItsFirstSlot) {
    // Slots of 1000 ms, 250 ms into the slot in progress; the run begins
    // 3 slots ahead and lasts 4 slots
    const auto window = LoRaMeshProtocol::PlaceSilentWindow(
        MakeRun(12, 4, 3), /*slot_start=*/10000, /*now=*/10250, 1000,
        /*airtime=*/500, /*guard=*/100);
    ASSERT_TRUE(window.has_value());
    EXPECT_EQ(window->time_until_start_ms, 2750u + 100u);
    EXPECT_EQ(window->start_ms, 13100u);
    EXPECT_EQ(window->duration_ms, 4000u - 200u);
    EXPECT_EQ(window->start_slack_ms, 3800u - 500u);
    EXPECT_EQ(window->first_slot, 12u);
    EXPECT_EQ(window->slot_count, 4u);
    EXPECT_EQ(window->guard_ms, 100u);
    EXPECT_TRUE(window->network_wide);
    // The latest start still ends one guard before the next active slot
    EXPECT_EQ(window->start_ms + window->start_slack_ms + 500u, 17000u - 100u);
}

TEST(PlaceSilentWindowTest, ARunUnderWayIsOpenNow) {
    // 250 ms into the first slot of a run of 2 slots: the start guard has
    // passed, the window is open
    const auto window = LoRaMeshProtocol::PlaceSilentWindow(
        MakeRun(12, 2, 0), 10000, 10250, 1000, 300, 100);
    ASSERT_TRUE(window.has_value());
    EXPECT_EQ(window->time_until_start_ms, 0u);
    EXPECT_EQ(window->start_ms, 10250u);
    EXPECT_EQ(window->duration_ms, 2000u - 250u - 100u);
    EXPECT_EQ(window->start_slack_ms, 1650u - 300u);
}

TEST(PlaceSilentWindowTest, ARunThatJustBeganWaitsOutTheStartGuard) {
    const auto window = LoRaMeshProtocol::PlaceSilentWindow(
        MakeRun(12, 2, 0), 10000, 10030, 1000, 0, 100);
    ASSERT_TRUE(window.has_value());
    EXPECT_EQ(window->time_until_start_ms, 70u);
    EXPECT_EQ(window->start_ms, 10100u);
    EXPECT_EQ(window->duration_ms, 1800u);
}

TEST(PlaceSilentWindowTest, EarlierSleepSlotsOfTheRunNeedNoStartGuard) {
    // 30 ms into the third SLEEP slot of a run: the run began two slots ago
    const auto window = LoRaMeshProtocol::PlaceSilentWindow(
        MakeRun(14, 2, 0, /*slots_elapsed=*/2), 10000, 10030, 1000, 0, 100);
    ASSERT_TRUE(window.has_value());
    EXPECT_EQ(window->time_until_start_ms, 0u);
    EXPECT_EQ(window->duration_ms, 2000u - 30u - 100u);
}

TEST(PlaceSilentWindowTest, TooLittleLeftOfARunGivesNoWindow) {
    // 800 ms into a run of one slot: 100 ms are left before the end guard
    EXPECT_FALSE(LoRaMeshProtocol::PlaceSilentWindow(MakeRun(12, 1, 0), 10000,
                                                     10800, 1000, 101, 100)
                     .has_value());
    EXPECT_TRUE(LoRaMeshProtocol::PlaceSilentWindow(MakeRun(12, 1, 0), 10000,
                                                    10800, 1000, 100, 100)
                    .has_value());
    // The guards alone use up a short run
    EXPECT_FALSE(LoRaMeshProtocol::PlaceSilentWindow(MakeRun(12, 1, 2), 10000,
                                                     10000, 1000, 0, 500)
                     .has_value());
}

TEST(PlaceSilentWindowTest, TimesAreRightAcrossTheTickCounterWrap) {
    // The slot in progress began 256 ms before the counter wrapped
    const uint32_t slot_start = 0xFFFFFF00u;
    const uint32_t now = 0x00000050u;  // 336 ms into the slot
    const auto window = LoRaMeshProtocol::PlaceSilentWindow(
        MakeRun(5, 3, 1), slot_start, now, 1000, 200, 100);
    ASSERT_TRUE(window.has_value());
    EXPECT_EQ(window->time_until_start_ms, 1000u - 336u + 100u);
    EXPECT_EQ(window->start_ms, now + 764u);
    EXPECT_EQ(window->duration_ms, 2800u);

    // And when the window itself straddles the wrap
    const auto straddling = LoRaMeshProtocol::PlaceSilentWindow(
        MakeRun(5, 3, 1), 0xFFFFF800u, 0xFFFFF900u, 1000, 200, 100);
    ASSERT_TRUE(straddling.has_value());
    EXPECT_EQ(straddling->start_ms, 0xFFFFF800u + 1100u);
    const uint32_t end = straddling->start_ms + straddling->duration_ms;
    EXPECT_LT(end, straddling->start_ms);
    EXPECT_EQ(end, 0xFFFFF800u + 4000u - 100u);
}

}  // namespace
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
