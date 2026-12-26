/**
 * @file resume_snapshot_codec_test.cpp
 * @brief Tests of the ResumeSnapshot encoding
 */

#include <gtest/gtest.h>

#include <utility>

#include "types/storage/resume_snapshot_codec.hpp"
#include "types/storage/snapshot_codec.hpp"

namespace loramesher {
namespace storage {
namespace {

using types::protocols::lora_mesh::NetworkNodeRoute;

constexpr AddressType kNode = 0x2001;
constexpr AddressType kManager = 0x1000;

/// Offset of the first route record
constexpr size_t kScheduleSlots = 3;
constexpr size_t kRoutesOffset =
    4 + 1 + 1 + 22 + 30 + 32 + 2 + 2 + kScheduleSlots * 5 + 4 + 1;
/// Size of everything but the route, stream and open message records
constexpr size_t kFixedSize =
    4 + 1 + 1 + 22 + 30 + 32 + 2 + 2 + 4 + 1 + 1 + 1 + 1 + 1 + 4;
constexpr AddressType kGroup = 0x8001;
/// Open messages of MakeSnapshot(): a unicast with 3 bytes of payload and a
/// group message with 2 bytes and two responders
constexpr size_t kPendingSize = (29 + 3) + (29 + 2 + 5 + 2 * 2);

NetworkNodeRoute MakeOwnEntry() {
    NetworkNodeRoute route(kNode, 1000, false, 0x03, 2, 0);
    route.next_hop = 0;
    route.is_active = true;
    return route;
}

NetworkNodeRoute MakeDirectNeighbour() {
    NetworkNodeRoute route(kManager, kManager, 1, 230, 123456);
    route.is_network_manager = true;
    route.is_active = true;
    route.last_seen = 0xFFFFFF00u;
    route.routing_entry.allocated_data_slots = 1;
    route.routing_entry.capabilities = 0x81;
    route.routing_entry.control_slot_index = 0;
    route.routing_entry.reception_quality = 199;
    route.routing_entry.next_hop = 0x2002;
    route.control_slot_index = 7;

    auto& stats = route.link_stats;
    stats.messages_expected = 70000;
    stats.messages_received = 65000;
    stats.last_message_time = 123400;
    stats.remote_link_quality = 210;
    stats.remote_absent_streak = 1;
    stats.local_broadcasts = 5;
    stats.consecutive_missed = 2;
    stats.ewma_quality = 222;
    stats.recovery_counter = 3;
    stats.inactive_probe_count = 4;
    stats.last_rssi = -97.25f;
    stats.last_snr = 6.5f;
    EXPECT_TRUE(stats.window.SetState({0xA5A5, 9, 16}));

    route.path_rtt.srtt_ms = 4321;
    route.path_rtt.rttvar_ms = 765;
    return route;
}

NetworkNodeRoute MakeMultiHopRoute() {
    NetworkNodeRoute route(0x3003, kManager, 2, 180, 120000);
    route.is_active = false;
    route.last_seen = 119000;
    return route;
}

PendingReliable MakePendingUnicast() {
    PendingReliable pending;
    pending.destination = kManager;
    pending.sequence = 16;
    pending.payload = {0xA1, 0xA2, 0xA3};
    pending.retries_left = 2;
    pending.max_retries = 3;
    pending.consecutive_requeues = 1;
    pending.max_consecutive_requeues = 8;
    pending.timeout_ms = 60000;
    pending.current_timeout_ms = 120000;
    pending.max_timeout_ms = 400000;
    pending.requeue_delay_ms = 20000;
    pending.next_deadline_ms = 0x00000800u;
    pending.exponential_backoff = true;
    pending.requeue = true;
    pending.requeue_is_retry = true;
    return pending;
}

PendingReliable MakePendingGroup() {
    PendingReliable pending;
    pending.destination = kGroup;
    pending.sequence = 199;
    pending.payload = {0xB1, 0xB2};
    pending.retries_left = 0;
    pending.max_retries = 1;
    pending.max_consecutive_requeues = 8;
    pending.timeout_ms = 20000;
    pending.current_timeout_ms = 20000;
    pending.requeue_delay_ms = 20000;
    pending.next_deadline_ms = 0xFFFFFE00u;
    pending.window_deadline_ms = 0x00009000u;
    pending.responders = {kManager, 0x3003};
    return pending;
}

ResumeSnapshot MakeSnapshot() {
    ResumeSnapshot snapshot;
    snapshot.network.node_address = kNode;
    snapshot.network.network_id = 0xBEEF;
    snapshot.network.last_sequence = 42;
    snapshot.network.network_depth = 2;
    snapshot.network.superframe_duration_ms = 20 * 1000;

    snapshot.timing.tick_at_save_ms = 0xFFFFF000u;
    snapshot.timing.persistent_time_at_save_us = 0x123456789ABCull;
    snapshot.timing.wake_deadline_ms = 0x00000400u;
    snapshot.timing.superframe_start_ms = 0xFFFFE000u;
    snapshot.timing.superframes_completed = 77777;
    snapshot.timing.slot_duration_ms = 1000;
    snapshot.timing.total_slots = 20;

    snapshot.member.network_manager = kManager;
    snapshot.member.slots_per_superframe = 20;
    snapshot.member.beacon_node_count = 3;
    snapshot.member.control_slot_index = 2;
    snapshot.member.allocated_data_slots = 1;
    snapshot.member.table_version = 250;
    snapshot.member.last_sync_time_ms = 0xFFFFE010u;
    snapshot.member.last_sync_beacon_ms = 0xFFFFE011u;
    snapshot.member.last_route_cleanup_ms = 0xFFFF0000u;
    snapshot.member.light_sleep_clock = power::SleepClockCalibration(3312, 14);
    snapshot.member.deep_sleep_clock = power::SleepClockCalibration(-7123, 9);
    snapshot.member.schedule_offset_ms = -17;

    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
    snapshot.schedule.slots = {{0, SlotType::SYNC_BEACON_RX, 0},
                               {1, SlotType::CONTROL_TX, 0},
                               {2, SlotType::TX, kManager}};
    snapshot.schedule.control_slots = 3;
    snapshot.schedule.discovery_slots = 260;
    snapshot.schedule.rebuild_pending = true;

    snapshot.routes = {MakeOwnEntry(), MakeDirectNeighbour(),
                       MakeMultiHopRoute()};
    snapshot.sequence_streams = {{kManager, 17}, {0x3003, 0}};
    snapshot.group_next_sequence = 200;
    snapshot.delivery_streams = {{kManager, false, 9, 0x80000001u, 0xDEAD, 3},
                                 {kManager, true, 250, 0x3u, 7, 255},
                                 {0x3003, false, 0, 0x1u, 0}};
    snapshot.seen_messages = {
        {0x3003, 5, 0x00000700u}, {kManager, 255, 0xFFFFFFF0u}, {0x3003, 6}};
    snapshot.pending_reliable = {MakePendingUnicast(), MakePendingGroup()};
    return snapshot;
}

std::vector<uint8_t> EncodeOrFail(const ResumeSnapshot& snapshot) {
    auto blob = ResumeSnapshotCodec::Encode(snapshot);
    EXPECT_TRUE(blob.has_value());
    return blob.value_or(std::vector<uint8_t>{});
}

void ExpectSameRoute(const NetworkNodeRoute& actual,
                     const NetworkNodeRoute& expected) {
    SCOPED_TRACE(testing::Message()
                 << "route 0x" << std::hex << expected.GetAddress());
    const auto& a = actual.routing_entry;
    const auto& e = expected.routing_entry;
    EXPECT_EQ(a.destination, e.destination);
    EXPECT_EQ(a.hop_count, e.hop_count);
    EXPECT_EQ(a.link_quality, e.link_quality);
    EXPECT_EQ(a.allocated_data_slots, e.allocated_data_slots);
    EXPECT_EQ(a.capabilities, e.capabilities);
    EXPECT_EQ(a.control_slot_index, e.control_slot_index);
    EXPECT_EQ(a.reception_quality, e.reception_quality);
    EXPECT_EQ(a.next_hop, e.next_hop);
    EXPECT_EQ(actual.last_seen, expected.last_seen);
    EXPECT_EQ(actual.is_network_manager, expected.is_network_manager);
    EXPECT_EQ(actual.next_hop, expected.next_hop);
    EXPECT_EQ(actual.last_updated, expected.last_updated);
    EXPECT_EQ(actual.is_active, expected.is_active);
    EXPECT_EQ(actual.control_slot_index, expected.control_slot_index);
    EXPECT_EQ(actual.path_rtt.srtt_ms, expected.path_rtt.srtt_ms);
    EXPECT_EQ(actual.path_rtt.rttvar_ms, expected.path_rtt.rttvar_ms);

    const auto& as = actual.link_stats;
    const auto& es = expected.link_stats;
    EXPECT_EQ(as.messages_expected, es.messages_expected);
    EXPECT_EQ(as.messages_received, es.messages_received);
    EXPECT_EQ(as.last_message_time, es.last_message_time);
    EXPECT_EQ(as.remote_link_quality, es.remote_link_quality);
    EXPECT_EQ(as.remote_absent_streak, es.remote_absent_streak);
    EXPECT_EQ(as.local_broadcasts, es.local_broadcasts);
    EXPECT_EQ(as.consecutive_missed, es.consecutive_missed);
    EXPECT_EQ(as.ewma_quality, es.ewma_quality);
    EXPECT_EQ(as.recovery_counter, es.recovery_counter);
    EXPECT_EQ(as.inactive_probe_count, es.inactive_probe_count);
    EXPECT_EQ(as.last_rssi, es.last_rssi);
    EXPECT_EQ(as.last_snr, es.last_snr);
    EXPECT_EQ(as.window.GetState().window, es.window.GetState().window);
    EXPECT_EQ(as.window.GetState().position, es.window.GetState().position);
    EXPECT_EQ(as.window.GetState().total_expected,
              es.window.GetState().total_expected);
    EXPECT_EQ(as.CalculateQuality(), es.CalculateQuality());
}

void ExpectSameSnapshot(const ResumeSnapshot& actual,
                        const ResumeSnapshot& expected) {
    EXPECT_EQ(actual.network, expected.network);
    EXPECT_EQ(actual.timing, expected.timing);
    EXPECT_EQ(actual.member, expected.member);
    EXPECT_EQ(actual.sequence_streams, expected.sequence_streams);
    EXPECT_EQ(actual.group_next_sequence, expected.group_next_sequence);
    EXPECT_EQ(actual.delivery_streams, expected.delivery_streams);
    EXPECT_EQ(actual.seen_messages, expected.seen_messages);
    EXPECT_EQ(actual.pending_reliable, expected.pending_reliable);
    EXPECT_EQ(actual.schedule.slots, expected.schedule.slots);
    EXPECT_EQ(actual.schedule.control_slots, expected.schedule.control_slots);
    EXPECT_EQ(actual.schedule.discovery_slots,
              expected.schedule.discovery_slots);
    EXPECT_EQ(actual.schedule.rebuild_pending,
              expected.schedule.rebuild_pending);
    ASSERT_EQ(actual.routes.size(), expected.routes.size());
    for (size_t i = 0; i < expected.routes.size(); ++i) {
        ExpectSameRoute(actual.routes[i], expected.routes[i]);
    }
}

/// Recompute the trailing CRC after a deliberate edit of @p blob
void FixCrc(std::vector<uint8_t>& blob) {
    const size_t payload = blob.size() - 4;
    const uint32_t crc =
        SnapshotCodec::Crc32(std::span<const uint8_t>(blob.data(), payload));
    for (size_t i = 0; i < 4; ++i) {
        blob[payload + i] = static_cast<uint8_t>(crc >> (8 * i));
    }
}

TEST(ResumeSnapshotCodecTest, SnapshotRoundTrips) {
    const ResumeSnapshot snapshot = MakeSnapshot();
    const auto blob = EncodeOrFail(snapshot);

    auto decoded = ResumeSnapshotCodec::Decode(blob);
    ASSERT_TRUE(decoded.has_value());
    ExpectSameSnapshot(*decoded, snapshot);
}

TEST(ResumeSnapshotCodecTest, SuperframeAbove255SlotsRoundTrips) {
    ResumeSnapshot snapshot = MakeSnapshot();
    snapshot.timing.total_slots = 300;
    snapshot.member.slots_per_superframe = 300;
    snapshot.network.superframe_duration_ms =
        300 * snapshot.timing.slot_duration_ms;
    const auto blob = EncodeOrFail(snapshot);

    auto decoded = ResumeSnapshotCodec::Decode(blob);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->member.slots_per_superframe, 300u);
    ExpectSameSnapshot(*decoded, snapshot);
}

TEST(ResumeSnapshotCodecTest, SuperframeBeyondTheSlotTableIsRejected) {
    ResumeSnapshot snapshot = MakeSnapshot();
    snapshot.member.slots_per_superframe = ResumeSnapshotCodec::kMaxSlots + 1;
    EXPECT_FALSE(ResumeSnapshotCodec::IsValid(snapshot));

    snapshot = MakeSnapshot();
    snapshot.timing.total_slots = ResumeSnapshotCodec::kMaxSlots + 1;
    snapshot.network.superframe_duration_ms =
        static_cast<uint32_t>(snapshot.timing.total_slots) *
        snapshot.timing.slot_duration_ms;
    EXPECT_FALSE(ResumeSnapshotCodec::IsValid(snapshot));
}

TEST(ResumeSnapshotCodecTest, OnlyRoutesWithHistoryCarryStatistics) {
    const ResumeSnapshot snapshot = MakeSnapshot();
    const auto blob = EncodeOrFail(snapshot);

    // Own entry and multi-hop route: plain records; the neighbour carries its
    // link statistics and round-trip time
    const size_t expected = kFixedSize + kScheduleSlots * 5 + 2 * 23 + 21 + 33 +
                            8 + 2 * 3 + 3 * 13 + 3 * 7 + kPendingSize;
    EXPECT_EQ(blob.size(), expected);
    EXPECT_EQ(ResumeSnapshotCodec::EncodedSize(snapshot), expected);
}

TEST(ResumeSnapshotCodecTest, EmptyTablesRoundTrip) {
    ResumeSnapshot snapshot = MakeSnapshot();
    snapshot.routes.clear();
    snapshot.sequence_streams.clear();
    snapshot.group_next_sequence.reset();
    snapshot.delivery_streams.clear();
    snapshot.seen_messages.clear();
    snapshot.pending_reliable.clear();
    snapshot.schedule = {};
    const auto blob = EncodeOrFail(snapshot);
    EXPECT_EQ(blob.size(), kFixedSize);

    auto decoded = ResumeSnapshotCodec::Decode(blob);
    ASSERT_TRUE(decoded.has_value());
    ExpectSameSnapshot(*decoded, snapshot);
}

TEST(ResumeSnapshotCodecTest, FiftyNeighboursFitInRtcMemoryBudget) {
    ResumeSnapshot snapshot = MakeSnapshot();
    snapshot.routes.clear();
    snapshot.sequence_streams.clear();
    for (AddressType i = 0; i < 50; ++i) {
        NetworkNodeRoute route = MakeDirectNeighbour();
        route.routing_entry.destination = static_cast<AddressType>(0x4000 + i);
        route.next_hop = route.routing_entry.destination;
        snapshot.routes.push_back(route);
        snapshot.sequence_streams.push_back({route.GetAddress(), 1});
    }
    snapshot.delivery_streams.clear();
    for (AddressType i = 0; i < ResumeSnapshotCodec::kMaxDeliveryStreams; ++i) {
        snapshot.delivery_streams.push_back(
            {static_cast<AddressType>(0x4000 + i), false, 1, 1, 1});
    }
    snapshot.seen_messages.assign(ResumeSnapshotCodec::kMaxSeenMessages,
                                  {0x4000, 1});
    snapshot.pending_reliable.clear();
    const auto blob = EncodeOrFail(snapshot);
    EXPECT_LE(blob.size(), 4096u);

    auto decoded = ResumeSnapshotCodec::Decode(blob);
    ASSERT_TRUE(decoded.has_value());
    ExpectSameSnapshot(*decoded, snapshot);
}

TEST(ResumeSnapshotCodecTest, IsDistinguishedFromNetworkSnapshot) {
    const auto resume_blob = EncodeOrFail(MakeSnapshot());
    const auto network_blob = SnapshotCodec::Encode(MakeSnapshot().network);
    ASSERT_TRUE(network_blob.has_value());

    EXPECT_TRUE(ResumeSnapshotCodec::HasMagic(resume_blob));
    EXPECT_FALSE(ResumeSnapshotCodec::HasMagic(*network_blob));
    EXPECT_FALSE(ResumeSnapshotCodec::Decode(*network_blob).has_value());
    EXPECT_FALSE(SnapshotCodec::Decode(resume_blob).has_value());
}

TEST(ResumeSnapshotCodecTest, EveryFlippedBitIsRejected) {
    const auto blob = EncodeOrFail(MakeSnapshot());
    for (size_t byte = 0; byte < blob.size(); ++byte) {
        for (int bit = 0; bit < 8; ++bit) {
            auto corrupted = blob;
            corrupted[byte] ^= static_cast<uint8_t>(1u << bit);
            EXPECT_FALSE(ResumeSnapshotCodec::Decode(corrupted).has_value())
                << "byte " << byte << " bit " << bit;
        }
    }
}

TEST(ResumeSnapshotCodecTest, TruncatedOrExtendedBlobIsRejected) {
    const auto blob = EncodeOrFail(MakeSnapshot());
    for (size_t size = 0; size < blob.size(); ++size) {
        std::vector<uint8_t> truncated(blob.begin(), blob.begin() + size);
        EXPECT_FALSE(ResumeSnapshotCodec::Decode(truncated).has_value())
            << "size " << size;
    }
    auto extended = blob;
    extended.push_back(0);
    EXPECT_FALSE(ResumeSnapshotCodec::Decode(extended).has_value());
    // A valid CRC over the extra byte does not make the length consistent
    FixCrc(extended);
    EXPECT_FALSE(ResumeSnapshotCodec::Decode(extended).has_value());
}

TEST(ResumeSnapshotCodecTest, ImpossibleReceptionWindowIsRejected) {
    auto blob = EncodeOrFail(MakeSnapshot());
    // Window position of the neighbour: after the own entry and the
    // neighbour's record, at offset 31 of its statistics
    const size_t position = kRoutesOffset + 23 + 21 + 31;
    ASSERT_EQ(blob[position], 9u);
    blob[position] = 16;
    FixCrc(blob);
    EXPECT_FALSE(ResumeSnapshotCodec::Decode(blob).has_value());
}

TEST(ResumeSnapshotCodecTest, InvalidContentIsNotEncoded) {
    const auto rejects = [](auto&& edit) {
        ResumeSnapshot snapshot = MakeSnapshot();
        edit(snapshot);
        return !ResumeSnapshotCodec::Encode(snapshot).has_value() &&
               !ResumeSnapshotCodec::IsValid(snapshot);
    };

    EXPECT_TRUE(ResumeSnapshotCodec::IsValid(MakeSnapshot()));
    // A member holds a control slot index of its own
    EXPECT_TRUE(
        rejects([](ResumeSnapshot& s) { s.member.control_slot_index = 0; }));
    EXPECT_TRUE(
        rejects([](ResumeSnapshot& s) { s.member.control_slot_index = 0xFF; }));
    // The slot table lies inside the superframe it was saved with
    EXPECT_TRUE(rejects([](ResumeSnapshot& s) {
        s.timing.total_slots = 2;
        s.network.superframe_duration_ms = 2 * 1000;
    }));
    EXPECT_FALSE(rejects([](ResumeSnapshot& s) {
        s.timing.total_slots = 3;
        s.network.superframe_duration_ms = 3 * 1000;
    }));
    EXPECT_TRUE(rejects(
        [](ResumeSnapshot& s) { s.network.was_network_manager = true; }));
    EXPECT_TRUE(rejects([](ResumeSnapshot& s) { s.network.node_address = 0; }));
    EXPECT_TRUE(
        rejects([](ResumeSnapshot& s) { s.member.network_manager = 0; }));
    EXPECT_TRUE(
        rejects([](ResumeSnapshot& s) { s.member.network_manager = kNode; }));
    EXPECT_TRUE(rejects([](ResumeSnapshot& s) { s.timing.total_slots = 0; }));
    EXPECT_TRUE(
        rejects([](ResumeSnapshot& s) { s.timing.slot_duration_ms = 0; }));
    EXPECT_TRUE(rejects(
        [](ResumeSnapshot& s) { s.network.superframe_duration_ms += 1; }));
    EXPECT_TRUE(rejects(
        [](ResumeSnapshot& s) { s.routes.push_back(s.routes.back()); }));
    EXPECT_TRUE(rejects([](ResumeSnapshot& s) {
        s.routes.back().routing_entry.destination = kBroadcastAddress;
    }));
    EXPECT_TRUE(rejects([](ResumeSnapshot& s) {
        s.sequence_streams.push_back(s.sequence_streams.front());
    }));
    EXPECT_TRUE(rejects(
        [](ResumeSnapshot& s) { s.sequence_streams.push_back({0, 1}); }));
    EXPECT_TRUE(rejects([](ResumeSnapshot& s) {
        s.delivery_streams.push_back(s.delivery_streams.front());
    }));
    EXPECT_TRUE(rejects(
        [](ResumeSnapshot& s) { s.delivery_streams.front().bitmap = 2; }));
    EXPECT_TRUE(rejects([](ResumeSnapshot& s) {
        s.delivery_streams.front().source = kBroadcastAddress;
    }));
    EXPECT_TRUE(rejects([](ResumeSnapshot& s) {
        s.delivery_streams.resize(ResumeSnapshotCodec::kMaxDeliveryStreams + 1);
        for (size_t i = 0; i < s.delivery_streams.size(); ++i) {
            s.delivery_streams[i] = {static_cast<AddressType>(0x5000 + i),
                                     false, 0, 1, 0};
        }
    }));
    EXPECT_TRUE(
        rejects([](ResumeSnapshot& s) { s.seen_messages.push_back({0, 1}); }));
    EXPECT_TRUE(rejects([](ResumeSnapshot& s) {
        s.schedule.slots.front().type =
            static_cast<types::protocols::lora_mesh::SlotAllocation::SlotType>(
                0);
    }));
    EXPECT_TRUE(rejects(
        [](ResumeSnapshot& s) { s.schedule.slots.back().slot_number = 1; }));
    EXPECT_TRUE(rejects([](ResumeSnapshot& s) {
        s.schedule.slots.erase(s.schedule.slots.begin());
    }));
    EXPECT_TRUE(rejects([](ResumeSnapshot& s) {
        s.schedule.slots.resize(ResumeSnapshotCodec::kMaxSlots + 1,
                                s.schedule.slots.front());
    }));
    EXPECT_TRUE(rejects([](ResumeSnapshot& s) {
        s.seen_messages.assign(ResumeSnapshotCodec::kMaxSeenMessages + 1,
                               {0x3003, 1});
    }));
    EXPECT_TRUE(rejects([](ResumeSnapshot& s) {
        s.routes.assign(ResumeSnapshotCodec::kMaxRoutes + 1, s.routes.back());
        for (size_t i = 0; i < s.routes.size(); ++i) {
            s.routes[i].routing_entry.destination =
                static_cast<AddressType>(0x5000 + i);
        }
    }));
}

TEST(ResumeSnapshotCodecTest, DeliveryStreamEpochIsItsLastByte) {
    const ResumeSnapshot snapshot = MakeSnapshot();
    const auto blob = EncodeOrFail(snapshot);
    // The delivery stream records end before the seen messages (1 + 3 * 7),
    // the open messages and the CRC
    const size_t first_delivery =
        blob.size() - 4 - (1 + kPendingSize) - 1 - 3 * 7 - 3 * 13;
    EXPECT_EQ(blob[first_delivery + 12], 3u);
    EXPECT_EQ(blob[first_delivery + 13 + 12], 255u);
    EXPECT_EQ(blob[first_delivery + 2 * 13 + 12], 0u);

    auto decoded = ResumeSnapshotCodec::Decode(blob);
    ASSERT_TRUE(decoded.has_value());
    ASSERT_EQ(decoded->delivery_streams.size(), 3u);
    EXPECT_EQ(decoded->delivery_streams[0].epoch, 3u);
    EXPECT_EQ(decoded->delivery_streams[1].epoch, 255u);
    EXPECT_EQ(decoded->delivery_streams[2].epoch, 0u);
}

TEST(ResumeSnapshotCodecTest, SenderStreamEpochRoundTrips) {
    ResumeSnapshot snapshot = MakeSnapshot();
    snapshot.network.stream_epoch = 0xC3;
    auto decoded = ResumeSnapshotCodec::Decode(EncodeOrFail(snapshot));
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->network.stream_epoch, 0xC3);
}

TEST(ResumeSnapshotCodecTest, SeenMessageKeepsTheTimeItWasRecorded) {
    const ResumeSnapshot snapshot = MakeSnapshot();
    const auto blob = EncodeOrFail(snapshot);
    // The seen messages end before the open messages and the CRC
    const size_t first_seen = blob.size() - 4 - (1 + kPendingSize) - 3 * 7;
    ASSERT_EQ(blob[first_seen - 1], 3u);
    // Source 0x3003, sequence 5, recorded at tick 0x00000700
    EXPECT_EQ(blob[first_seen], 0x03);
    EXPECT_EQ(blob[first_seen + 1], 0x30);
    EXPECT_EQ(blob[first_seen + 2], 5u);
    EXPECT_EQ(blob[first_seen + 3], 0x00);
    EXPECT_EQ(blob[first_seen + 4], 0x07);
    EXPECT_EQ(blob[first_seen + 5], 0x00);
    EXPECT_EQ(blob[first_seen + 6], 0x00);

    auto decoded = ResumeSnapshotCodec::Decode(blob);
    ASSERT_TRUE(decoded.has_value());
    ASSERT_EQ(decoded->seen_messages.size(), 3u);
    EXPECT_EQ(decoded->seen_messages[0].recorded_ms, 0x00000700u);
    EXPECT_EQ(decoded->seen_messages[1].recorded_ms, 0xFFFFFFF0u);
    EXPECT_EQ(decoded->seen_messages[2].recorded_ms, 0u);
}

TEST(ResumeSnapshotCodecTest, UnknownDeliveryStreamKindIsRejected) {
    auto blob = EncodeOrFail(MakeSnapshot());
    // Kind byte of the first delivery stream: its records end before the
    // seen messages (1 + 3 * 7), the open messages and the CRC
    const size_t first_delivery =
        blob.size() - 4 - (1 + kPendingSize) - 1 - 3 * 7 - 3 * 13;
    ASSERT_EQ(blob[first_delivery + 2], 0u);
    blob[first_delivery + 2] = 2;
    FixCrc(blob);
    EXPECT_FALSE(ResumeSnapshotCodec::Decode(blob).has_value());
}

TEST(ResumeSnapshotCodecTest, OtherFormatVersionIsRejected) {
    for (const uint8_t version : {1, 2, 3, 4, 5}) {
        auto blob = EncodeOrFail(MakeSnapshot());
        blob[4] = version;
        FixCrc(blob);
        EXPECT_FALSE(ResumeSnapshotCodec::Decode(blob).has_value())
            << static_cast<int>(version);
    }
}

TEST(ResumeSnapshotCodecTest, ImplausibleSleepClockErrorIsRejected) {
    // Light-sleep clock error: after the member's manager (2), the slot
    // count (2), four 1-byte
    // and three 4-byte fields; the deep-sleep one follows its samples byte
    const size_t light_ppm_offset = 4 + 1 + 1 + 22 + 30 + 2 + 2 + 4 + 12;
    for (const size_t ppm_offset : {light_ppm_offset, light_ppm_offset + 5}) {
        SCOPED_TRACE(ppm_offset);
        auto blob = EncodeOrFail(MakeSnapshot());
        const int32_t too_large = power::SleepClockCalibration::kMaxPpm + 1;
        for (size_t i = 0; i < 4; ++i) {
            blob[ppm_offset + i] = static_cast<uint8_t>(too_large >> (8 * i));
        }
        FixCrc(blob);
        EXPECT_FALSE(ResumeSnapshotCodec::Decode(blob).has_value());
    }
}

TEST(ResumeSnapshotCodecTest, CraftedBlobWithValidCrcIsChecked) {
    // A blob with a recomputed CRC still goes through the content rules
    auto blob = EncodeOrFail(MakeSnapshot());
    const size_t manager_offset = 4 + 1 + 1 + 22 + 30;
    ASSERT_EQ(blob[manager_offset], kManager & 0xFF);
    blob[manager_offset] = kNode & 0xFF;
    blob[manager_offset + 1] = kNode >> 8;
    FixCrc(blob);
    EXPECT_FALSE(ResumeSnapshotCodec::Decode(blob).has_value());
}

TEST(ResumeSnapshotCodecTest, SnapshotOfThePreviousFormatIsRejected) {
    // Version 3 ended after the seen messages, without open messages
    ResumeSnapshot snapshot = MakeSnapshot();
    snapshot.pending_reliable.clear();
    auto blob = EncodeOrFail(snapshot);
    const size_t count_offset = blob.size() - 4 - 1;
    ASSERT_EQ(blob[count_offset], 0u);
    blob.erase(blob.begin() + count_offset);
    blob[4] = 3;
    FixCrc(blob);
    ASSERT_TRUE(ResumeSnapshotCodec::HasMagic(blob));
    EXPECT_FALSE(ResumeSnapshotCodec::Decode(blob).has_value());

    // The same content is not read as the current version either
    blob[4] = ResumeSnapshotCodec::kFormatVersion;
    FixCrc(blob);
    EXPECT_FALSE(ResumeSnapshotCodec::Decode(blob).has_value());
}

TEST(ResumeSnapshotCodecTest, OpenMessagesAddTheirRecordsToTheSize) {
    ResumeSnapshot snapshot = MakeSnapshot();
    snapshot.pending_reliable.clear();
    const size_t without = EncodeOrFail(snapshot).size();

    // A typical report of 20 bytes waiting for its acknowledgement
    PendingReliable report = MakePendingUnicast();
    report.payload.assign(20, 0x55);
    snapshot.pending_reliable = {report};
    EXPECT_EQ(EncodeOrFail(snapshot).size(), without + 29 + 20);

    PendingReliable empty = MakePendingUnicast();
    empty.sequence = 17;
    empty.payload.clear();
    snapshot.pending_reliable = {report, empty};
    const auto blob = EncodeOrFail(snapshot);
    EXPECT_EQ(blob.size(), without + 29 + 20 + 29);
    auto decoded = ResumeSnapshotCodec::Decode(blob);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->pending_reliable, snapshot.pending_reliable);
}

TEST(ResumeSnapshotCodecTest, FullUnicastTableRoundTripsInRtcMemoryBudget) {
    ResumeSnapshot snapshot = MakeSnapshot();
    snapshot.pending_reliable.clear();
    const size_t without = EncodeOrFail(snapshot).size();
    for (uint8_t i = 0; i < ResumeSnapshotCodec::kMaxPendingReliable; ++i) {
        PendingReliable pending = MakePendingUnicast();
        pending.sequence = i;
        pending.payload.assign(ResumeSnapshotCodec::kMaxPendingPayload, i);
        snapshot.pending_reliable.push_back(pending);
    }
    const auto blob = EncodeOrFail(snapshot);
    EXPECT_EQ(blob.size(), without + 8 * (29 + 245));
    EXPECT_LE(blob.size(), 4096u);

    auto decoded = ResumeSnapshotCodec::Decode(blob);
    ASSERT_TRUE(decoded.has_value());
    ExpectSameSnapshot(*decoded, snapshot);
}

TEST(ResumeSnapshotCodecTest, FullGroupTableRoundTripsBeyondRtcMemoryBudget) {
    ResumeSnapshot snapshot = MakeSnapshot();
    snapshot.pending_reliable.clear();
    const size_t without = EncodeOrFail(snapshot).size();
    for (uint8_t i = 0; i < ResumeSnapshotCodec::kMaxPendingReliable; ++i) {
        PendingReliable pending = MakePendingGroup();
        pending.sequence = i;
        pending.payload.assign(ResumeSnapshotCodec::kMaxPendingPayload, i);
        pending.responders.clear();
        for (AddressType r = 0; r < ResumeSnapshotCodec::kMaxResponders; ++r) {
            pending.responders.push_back(static_cast<AddressType>(0x100 + r));
        }
        snapshot.pending_reliable.push_back(pending);
    }
    // The codec holds it. A 4 KB store refuses it and the node stays awake
    const auto blob = EncodeOrFail(snapshot);
    EXPECT_EQ(blob.size(), without + 8 * (29 + 245 + 5 + 2 * 254));
    EXPECT_GT(blob.size(), 4096u);

    auto decoded = ResumeSnapshotCodec::Decode(blob);
    ASSERT_TRUE(decoded.has_value());
    ExpectSameSnapshot(*decoded, snapshot);
}

TEST(ResumeSnapshotCodecTest, InvalidOpenMessageIsNotEncoded) {
    const auto rejects = [](auto&& edit) {
        ResumeSnapshot snapshot = MakeSnapshot();
        edit(snapshot.pending_reliable);
        return !ResumeSnapshotCodec::Encode(snapshot).has_value() &&
               !ResumeSnapshotCodec::IsValid(snapshot);
    };
    using Pending = std::vector<PendingReliable>;

    EXPECT_TRUE(rejects([](Pending& p) { p[0].destination = kNode; }));
    EXPECT_TRUE(rejects([](Pending& p) { p[0].destination = 0; }));
    EXPECT_TRUE(
        rejects([](Pending& p) { p[0].destination = kBroadcastAddress; }));
    EXPECT_TRUE(rejects([](Pending& p) { p.push_back(p[0]); }));
    EXPECT_TRUE(rejects([](Pending& p) {
        p[0].payload.assign(ResumeSnapshotCodec::kMaxPendingPayload + 1, 0);
    }));
    // A unicast message has no window
    EXPECT_TRUE(rejects([](Pending& p) { p[0].window_deadline_ms = 1; }));
    EXPECT_TRUE(rejects([](Pending& p) { p[0].responders = {0x3003}; }));
    // Group messages share one sequence stream
    EXPECT_TRUE(rejects([](Pending& p) {
        p.push_back(p[1]);
        p.back().destination = 0x8002;
    }));
    EXPECT_TRUE(
        rejects([](Pending& p) { p[1].responders.push_back(kManager); }));
    EXPECT_TRUE(rejects([](Pending& p) { p[1].responders.push_back(kGroup); }));
    EXPECT_TRUE(rejects([](Pending& p) {
        p[1].responders.clear();
        for (AddressType r = 0; r <= ResumeSnapshotCodec::kMaxResponders; ++r) {
            p[1].responders.push_back(static_cast<AddressType>(0x100 + r));
        }
    }));
    EXPECT_TRUE(rejects([](Pending& p) {
        p.clear();
        for (uint8_t i = 0; i <= ResumeSnapshotCodec::kMaxPendingReliable;
             ++i) {
            p.push_back(MakePendingUnicast());
            p.back().sequence = i;
        }
    }));

    // The same sequence toward two destinations is two messages
    ResumeSnapshot snapshot = MakeSnapshot();
    snapshot.pending_reliable.push_back(MakePendingUnicast());
    snapshot.pending_reliable.back().destination = 0x3003;
    EXPECT_TRUE(ResumeSnapshotCodec::Encode(snapshot).has_value());
}

TEST(ResumeSnapshotCodecTest, CraftedOpenMessageIsChecked) {
    const auto blob = EncodeOrFail(MakeSnapshot());
    // The open messages end the blob: count, unicast record, group record
    const size_t first = blob.size() - 4 - kPendingSize;
    ASSERT_EQ(blob[first - 1], 2u);
    ASSERT_EQ(blob[first + 2], 16u);

    // An unknown flag
    auto crafted = blob;
    ASSERT_EQ(crafted[first + 3], 0x07u);
    crafted[first + 3] = 0x0F;
    FixCrc(crafted);
    EXPECT_FALSE(ResumeSnapshotCodec::Decode(crafted).has_value());

    // A payload longer than the blob
    crafted = blob;
    ASSERT_EQ(crafted[first + 28], 3u);
    crafted[first + 28] = 200;
    FixCrc(crafted);
    EXPECT_FALSE(ResumeSnapshotCodec::Decode(crafted).has_value());

    // More messages announced than present, or than the table holds
    for (const uint8_t count : {3, 9, 255}) {
        crafted = blob;
        crafted[first - 1] = count;
        FixCrc(crafted);
        EXPECT_FALSE(ResumeSnapshotCodec::Decode(crafted).has_value())
            << static_cast<int>(count);
    }

    // A message the node sent to itself
    crafted = blob;
    crafted[first] = kNode & 0xFF;
    crafted[first + 1] = kNode >> 8;
    FixCrc(crafted);
    EXPECT_FALSE(ResumeSnapshotCodec::Decode(crafted).has_value());

    // More responders announced than present
    crafted = blob;
    const size_t responder_count = blob.size() - 4 - 2 * 2 - 1;
    ASSERT_EQ(crafted[responder_count], 2u);
    crafted[responder_count] = 3;
    FixCrc(crafted);
    EXPECT_FALSE(ResumeSnapshotCodec::Decode(crafted).has_value());
}

/**
 * A snapshot of a node in authenticated mode carries 39 more bytes and the
 * format version 7. Without that state the bytes and the version 6 are as
 * before. Lean: cost_snapshot_bytes.
 */
TEST(ResumeSnapshotCodecTest, SecurityStateAdds39BytesAndItsOwnVersion) {
    constexpr size_t kVersionOffset = 4;
    ResumeSnapshot snapshot = MakeSnapshot();
    const auto plain = EncodeOrFail(snapshot);
    EXPECT_EQ(plain[kVersionOffset], ResumeSnapshotCodec::kFormatVersion);
    EXPECT_EQ(ResumeSnapshotCodec::kFormatVersion, 8);

    snapshot.security.resize(ResumeSnapshot::kSecurityStateSize);
    for (size_t i = 0; i < snapshot.security.size(); ++i) {
        snapshot.security[i] = static_cast<uint8_t>(0xA0 + i);
    }
    const auto blob = EncodeOrFail(snapshot);
    EXPECT_EQ(blob.size(), plain.size() + 39);
    EXPECT_EQ(ResumeSnapshotCodec::EncodedSize(snapshot), blob.size());
    EXPECT_EQ(blob[kVersionOffset],
              ResumeSnapshotCodec::kFormatVersionAuthenticated);
    EXPECT_EQ(ResumeSnapshotCodec::kFormatVersionAuthenticated, 9);

    auto decoded = ResumeSnapshotCodec::Decode(blob);
    ASSERT_TRUE(decoded.has_value());
    ExpectSameSnapshot(*decoded, snapshot);
    EXPECT_EQ(decoded->security, snapshot.security);

    auto decoded_plain = ResumeSnapshotCodec::Decode(plain);
    ASSERT_TRUE(decoded_plain.has_value());
    EXPECT_TRUE(decoded_plain->security.empty());
}

/**
 * A version byte that does not match the presence of the security state is
 * refused, and so is a security state of another size.
 */
TEST(ResumeSnapshotCodecTest, SecurityStateMustMatchTheVersion) {
    constexpr size_t kVersionOffset = 4;
    ResumeSnapshot snapshot = MakeSnapshot();
    auto plain = EncodeOrFail(snapshot);
    plain[kVersionOffset] = ResumeSnapshotCodec::kFormatVersionAuthenticated;
    FixCrc(plain);
    EXPECT_FALSE(ResumeSnapshotCodec::Decode(plain).has_value());

    snapshot.security.assign(ResumeSnapshot::kSecurityStateSize, 0x11);
    auto blob = EncodeOrFail(snapshot);
    blob[kVersionOffset] = ResumeSnapshotCodec::kFormatVersion;
    FixCrc(blob);
    EXPECT_FALSE(ResumeSnapshotCodec::Decode(blob).has_value());
    blob[kVersionOffset] = 8;
    FixCrc(blob);
    EXPECT_FALSE(ResumeSnapshotCodec::Decode(blob).has_value());

    // No older version is read, with or without the state of the mode
    for (const uint8_t version : {0, 1, 2, 3, 4, 5}) {
        blob[kVersionOffset] = version;
        FixCrc(blob);
        EXPECT_FALSE(ResumeSnapshotCodec::Decode(blob).has_value())
            << static_cast<int>(version);
    }

    snapshot.security.assign(ResumeSnapshot::kSecurityStateSize - 1, 0x11);
    EXPECT_FALSE(ResumeSnapshotCodec::Encode(snapshot).has_value());
    snapshot.security.assign(ResumeSnapshot::kSecurityStateSize + 1, 0x11);
    EXPECT_FALSE(ResumeSnapshotCodec::Encode(snapshot).has_value());
}

TEST(SlidingWindowPdrStateTest, StateRoundTripsAndInvalidStateIsRefused) {
    SlidingWindowPDR<16> window;
    window.Expect();
    window.Received();
    window.Expect();
    const auto state = window.GetState();

    SlidingWindowPDR<16> copy;
    ASSERT_TRUE(copy.SetState(state));
    EXPECT_EQ(copy.GetPDR(), window.GetPDR());
    EXPECT_EQ(copy.IsReady(), window.IsReady());

    EXPECT_FALSE(copy.SetState({0, 16, 0}));
    EXPECT_FALSE(copy.SetState({0, 0, 17}));
    EXPECT_FALSE(copy.SetState({0x10000, 0, 0}));
    // A refused state leaves the window unchanged
    EXPECT_EQ(copy.GetPDR(), window.GetPDR());

    SlidingWindowPDR<32> wide;
    EXPECT_TRUE(wide.SetState({0xFFFFFFFFu, 31, 32}));
}

/// A member that knows @p nodes neighbours with statistics, follows a
/// superframe of @p slots slots and has every cache full
ResumeSnapshot MakeFullSnapshot(uint16_t nodes, uint16_t slots) {
    ResumeSnapshot snapshot = MakeSnapshot();
    snapshot.routes.clear();
    snapshot.sequence_streams.clear();
    for (AddressType i = 0; i < nodes; ++i) {
        NetworkNodeRoute route = MakeDirectNeighbour();
        route.routing_entry.destination = static_cast<AddressType>(0x4000 + i);
        // A node that is heard and reached through another one: its record
        // holds the statistics and the next hop
        route.next_hop = 0x3FFF;
        snapshot.routes.push_back(route);
        snapshot.sequence_streams.push_back({route.GetAddress(), 1});
    }
    snapshot.delivery_streams.clear();
    for (AddressType i = 0; i < ResumeSnapshotCodec::kMaxDeliveryStreams; ++i) {
        snapshot.delivery_streams.push_back(
            {static_cast<AddressType>(0x4000 + i), false, 1, 1, 1});
    }
    snapshot.seen_messages.assign(ResumeSnapshotCodec::kMaxSeenMessages,
                                  {0x4000, 1});
    snapshot.pending_reliable.clear();

    using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
    snapshot.schedule.slots.clear();
    for (uint16_t i = 0; i < slots; ++i) {
        snapshot.schedule.slots.push_back({i, SlotType::SLEEP, 0});
    }
    snapshot.schedule.control_slots = static_cast<uint8_t>(nodes);
    snapshot.schedule.discovery_slots = 4;
    snapshot.timing.total_slots = slots;
    snapshot.member.slots_per_superframe = slots;
    snapshot.member.beacon_node_count = static_cast<uint8_t>(nodes);
    snapshot.network.superframe_duration_ms =
        slots * snapshot.timing.slot_duration_ms;
    return snapshot;
}

/**
 * The worst case is the size of a member's snapshot with a neighbour entry
 * with statistics for every node, a slot for every superframe slot and full
 * caches.
 */
TEST(ResumeSnapshotCodecTest, WorstCaseSizeIsTheSizeOfAFullSnapshot) {
    for (const auto& [nodes, slots] : {std::pair<uint16_t, uint16_t>{1, 20},
                                       {10, 60},
                                       {50, 156},
                                       {50, 223},
                                       {100, 512}}) {
        SCOPED_TRACE(testing::Message()
                     << nodes << " nodes, " << slots << " slots");
        const auto blob = EncodeOrFail(MakeFullSnapshot(nodes, slots));
        ASSERT_FALSE(blob.empty());
        EXPECT_EQ(ResumeSnapshotCodec::WorstCaseSize(nodes, slots),
                  blob.size());

        // With the state of the authenticated mode
        ResumeSnapshot authenticated = MakeFullSnapshot(nodes, slots);
        authenticated.security.assign(ResumeSnapshot::kSecurityStateSize, 0x11);
        EXPECT_EQ(ResumeSnapshotCodec::WorstCaseSize(nodes, slots, true),
                  EncodeOrFail(authenticated).size());
    }
}

/**
 * 50 neighbours with the active bands of their one-hop network (2 sync, 50
 * control, 100 data and 4 discovery slots) take more than the 4096 bytes of
 * an RTC store, and the worst case says so before any snapshot is taken.
 */
TEST(ResumeSnapshotCodecTest, WorstCaseSizeTellsThatFiftyNeighboursDoNotFit) {
    constexpr size_t kRtcCapacity = 4096;
    const auto blob = EncodeOrFail(MakeFullSnapshot(50, 156));
    EXPECT_GT(blob.size(), kRtcCapacity);
    EXPECT_GT(ResumeSnapshotCodec::WorstCaseSize(50, 156), kRtcCapacity);
    EXPECT_LE(ResumeSnapshotCodec::WorstCaseSize(20, 156), kRtcCapacity);
}

TEST(ResumeSnapshotCodecTest, WorstCaseSizeStopsAtTheCodecLimits) {
    EXPECT_EQ(
        ResumeSnapshotCodec::WorstCaseSize(1000, 100000),
        ResumeSnapshotCodec::WorstCaseSize(ResumeSnapshotCodec::kMaxRoutes,
                                           ResumeSnapshotCodec::kMaxSlots));
    EXPECT_GT(
        ResumeSnapshotCodec::WorstCaseSize(ResumeSnapshotCodec::kMaxRoutes,
                                           ResumeSnapshotCodec::kMaxSlots),
        ResumeSnapshotCodec::WorstCaseSize(ResumeSnapshotCodec::kMaxRoutes - 1,
                                           ResumeSnapshotCodec::kMaxSlots - 1));
}

}  // namespace
}  // namespace storage
}  // namespace loramesher
