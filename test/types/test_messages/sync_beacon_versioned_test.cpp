/**
 * @file sync_beacon_versioned_test.cpp
 * @brief Unit tests for the versioned layout of the sync beacon
 */

#include <gtest/gtest.h>

#include <array>
#include <vector>

#include "types/configurations/slot_config.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"
#include "types/messages/wire_version.hpp"

namespace loramesher {
namespace test {

namespace {

SyncBeaconMessage MakeBeacon(uint8_t hop_count = 0, uint32_t delay_ms = 50,
                             uint8_t max_hops = 5) {
    SyncBeaconHeader header(0xFFFF, 0x0A01, 0xBEEF, 20, 750, 0x0A01, hop_count,
                            delay_ms, max_hops, 3);
    header.SetVersioned(wire::MakeVerFlags(wire::kWireVersion, 0), 0x5A);
    std::vector<uint8_t> bytes(header.GetSize());
    utils::ByteSerializer serializer(bytes);
    EXPECT_TRUE(header.Serialize(serializer));
    auto message = SyncBeaconMessage::CreateFromSerialized(bytes);
    EXPECT_TRUE(message.has_value());
    return *message;
}

}  // namespace

TEST(WireVersionTest, VerFlagsPackVersionAndFlags) {
    const uint8_t ver_flags = wire::MakeVerFlags(1, 0x02);
    EXPECT_EQ(ver_flags, 0x22);
    EXPECT_EQ(wire::GetWireVersion(ver_flags), 1);
    EXPECT_EQ(wire::GetLayoutFlags(ver_flags), 0x02);
    EXPECT_EQ(wire::GetWireVersion(0xFF), 7);
    EXPECT_EQ(wire::GetLayoutFlags(0xFF), 0x1F);
}

TEST(WireVersionTest, Crc8MatchesTheCheckValueOfPolynomial07) {
    const std::array<uint8_t, 9> check = {'1', '2', '3', '4', '5',
                                          '6', '7', '8', '9'};
    EXPECT_EQ(wire::Crc8(check), 0xF4);
    EXPECT_EQ(wire::Crc8({}), 0x00);
}

TEST(WireVersionTest, ConfigHashCoversEverySharedParameter) {
    const SlotConfig base;
    const uint8_t hash = base.ConfigHash();
    EXPECT_NE(hash, wire::kConfigHashUnchecked);

    SlotConfig changed = base;
    changed.default_data_slots++;
    EXPECT_NE(changed.ConfigHash(), hash);
    changed = base;
    changed.max_data_slots--;
    EXPECT_NE(changed.ConfigHash(), hash);
    changed = base;
    changed.max_network_nodes--;
    EXPECT_NE(changed.ConfigHash(), hash);
    changed = base;
    changed.discovery_slots_per_hop++;
    EXPECT_NE(changed.ConfigHash(), hash);
    changed = base;
    changed.min_superframe_slots += 256;
    EXPECT_NE(changed.ConfigHash(), hash);

    // Parameters only the manager uses are not part of the hash
    changed = base;
    changed.churn_margin_slots++;
    changed.target_duty_cycle = 0.05f;
    EXPECT_EQ(changed.ConfigHash(), hash);
}

TEST(WireVersionTest, ConfigHashIsNeverTheUncheckedValue) {
    SlotConfig config;
    for (int nodes = 1; nodes <= 255; ++nodes) {
        for (int slots = 1; slots <= 8; ++slots) {
            config.max_network_nodes = static_cast<uint8_t>(nodes);
            config.default_data_slots = static_cast<uint8_t>(slots);
            ASSERT_NE(config.ConfigHash(), wire::kConfigHashUnchecked);
        }
    }
}

TEST(SyncBeaconVersionedTest, SerializesTheDocumentedBytes) {
    const SyncBeaconMessage beacon = MakeBeacon();
    auto bytes = beacon.Serialize();
    ASSERT_TRUE(bytes.has_value());

    const std::vector<uint8_t> expected = {
        0xFF, 0xFF,        // destination
        0x01, 0x0A,        // source
        0x41,              // type
        0x12,              // payload_size
        0x40,              // ver_flags: version 2, no flags
        0x5A,              // config_hash
        0xEF, 0xBE,        // network_id
        0x14, 0x00,        // total_slots
        0xEE, 0x02,        // slot_duration_ms
        0x01, 0x0A,        // network_manager
        0x05,              // hops: hop_count 0, max_hops 5
        0x32, 0x00, 0x00,  // propagation_delay_ms
        0x03,              // node_count
        0x00,              // superframe_counter
        0xFF,              // manager_priority
        0x00,              // nm_term
    };
    EXPECT_EQ(*bytes, expected);
    EXPECT_EQ(bytes->size(), 24u);
}

TEST(SyncBeaconVersionedTest, SerializesCounterPriorityAndTermAfterNodeCount) {
    SyncBeaconMessage beacon = MakeBeacon();
    beacon.SetSuperframeCounter(0xA7);
    beacon.SetManagerRank(0x42, 0x09);
    auto bytes = beacon.Serialize();
    ASSERT_TRUE(bytes.has_value());
    ASSERT_EQ(bytes->size(), 24u);
    EXPECT_EQ((*bytes)[20], 0x03);
    EXPECT_EQ((*bytes)[21], 0xA7);
    EXPECT_EQ((*bytes)[22], 0x42);
    EXPECT_EQ((*bytes)[23], 0x09);

    auto parsed = SyncBeaconMessage::CreateFromSerialized(*bytes);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->GetSuperframeCounter(), 0xA7);
    EXPECT_EQ(parsed->GetManagerPriority(), 0x42);
    EXPECT_EQ(parsed->GetManagerTerm(), 0x09);
}

// A forwarder sends the counter, the priority and the term of the manager
// as it heard them
TEST(SyncBeaconVersionedTest, ForwardedBeaconCopiesCounterPriorityAndTerm) {
    SyncBeaconMessage beacon = MakeBeacon();
    beacon.SetSuperframeCounter(0xA7);
    beacon.SetManagerRank(0x42, 0x09);
    auto forwarded = beacon.CreateForwardedBeacon(0x0A02, 10, 50);
    ASSERT_TRUE(forwarded.has_value());
    EXPECT_EQ(forwarded->GetHopCount(), 1);
    EXPECT_EQ(forwarded->GetSuperframeCounter(), 0xA7);
    EXPECT_EQ(forwarded->GetManagerPriority(), 0x42);
    EXPECT_EQ(forwarded->GetManagerTerm(), 0x09);
}

// The beacon of wire version 1 ends after the node count: 21 bytes. Its
// length is not the length of this version, so it is not parsed.
TEST(SyncBeaconVersionedTest, BeaconOfWireVersion1IsNotParsed) {
    const std::vector<uint8_t> version1 = {
        0xFF, 0xFF, 0x01, 0x0A, 0x41, 0x0F, 0x20, 0x5A, 0xEF, 0xBE, 0x14,
        0x00, 0xEE, 0x02, 0x01, 0x0A, 0x05, 0x32, 0x00, 0x00, 0x03,
    };
    EXPECT_FALSE(SyncBeaconMessage::CreateFromSerialized(version1).has_value());
    auto base = BaseMessage::CreateFromSerialized(version1);
    ASSERT_TRUE(base.has_value());
    EXPECT_FALSE(SyncBeaconMessage::CreateFromBaseMessage(*base).has_value());
}

TEST(SyncBeaconVersionedTest, IsThreeBytesLongerThanTheBeaconOfRelease2) {
    EXPECT_EQ(MakeBeacon().GetTotalSize(), 24u);
    EXPECT_EQ(static_cast<uint8_t>(MessageType::SYNC_BEACON), 0x41);
    EXPECT_EQ(static_cast<uint8_t>(MessageType::SYNC_BEACON_LEGACY), 0x46);
}

TEST(SyncBeaconVersionedTest, RoundTripsThroughBaseMessage) {
    const SyncBeaconMessage beacon = MakeBeacon(3, 0x012345, 7);
    const BaseMessage base = beacon.ToBaseMessage();
    EXPECT_EQ(base.GetType(), MessageType::SYNC_BEACON);
    EXPECT_EQ(base.GetPayload().size(), 18u);

    auto parsed = SyncBeaconMessage::CreateFromBaseMessage(base);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->GetHeader().GetWireVersion(), wire::kWireVersion);
    EXPECT_EQ(parsed->GetHeader().GetLayoutFlags(), 0);
    EXPECT_EQ(parsed->GetHeader().GetConfigHash(), 0x5A);
    EXPECT_EQ(parsed->GetNetworkId(), 0xBEEF);
    EXPECT_EQ(parsed->GetTotalSlots(), 20);
    EXPECT_EQ(parsed->GetSlotDuration(), 750);
    EXPECT_EQ(parsed->GetNetworkManager(), 0x0A01);
    EXPECT_EQ(parsed->GetHopCount(), 3);
    EXPECT_EQ(parsed->GetMaxHops(), 7);
    EXPECT_EQ(parsed->GetPropagationDelay(), 0x012345u);
    EXPECT_EQ(parsed->GetNodeCount(), 3);
}

TEST(SyncBeaconVersionedTest, HopsAndDelaySaturateAtTheFieldWidth) {
    const SyncBeaconMessage beacon = MakeBeacon(15, 0x01000000, 16);
    EXPECT_EQ(beacon.GetHopCount(), 15);
    EXPECT_EQ(beacon.GetMaxHops(), wire::kMaxPackedHops);
    EXPECT_EQ(beacon.GetPropagationDelay(), wire::kMaxPropagationDelayMs);
}

TEST(SyncBeaconVersionedTest, RefusesAnyOtherPayloadSize) {
    const BaseMessage base = MakeBeacon().ToBaseMessage();
    const auto payload = base.GetPayload();

    std::vector<uint8_t> shorter(payload.begin(), payload.end() - 1);
    auto short_message =
        BaseMessage::Create(0xFFFF, 0x0A01, MessageType::SYNC_BEACON, shorter);
    ASSERT_TRUE(short_message.has_value());
    EXPECT_FALSE(SyncBeaconMessage::CreateFromBaseMessage(*short_message));

    std::vector<uint8_t> longer(payload.begin(), payload.end());
    longer.push_back(0x00);
    auto long_message =
        BaseMessage::Create(0xFFFF, 0x0A01, MessageType::SYNC_BEACON, longer);
    ASSERT_TRUE(long_message.has_value());
    EXPECT_FALSE(SyncBeaconMessage::CreateFromBaseMessage(*long_message));
}

TEST(SyncBeaconVersionedTest, ForwardedBeaconRepeatsVersionFlagsAndHash) {
    const SyncBeaconMessage beacon = MakeBeacon(1, 80, 5);
    auto forwarded = beacon.CreateForwardedBeacon(0x0A02, 750, 50);
    ASSERT_TRUE(forwarded.has_value());
    EXPECT_EQ(forwarded->GetHeader().GetVerFlags(),
              beacon.GetHeader().GetVerFlags());
    EXPECT_EQ(forwarded->GetHeader().GetConfigHash(), 0x5A);
    EXPECT_EQ(forwarded->GetSource(), 0x0A02);
    EXPECT_EQ(forwarded->GetHopCount(), 2);
    EXPECT_EQ(forwarded->ToBaseMessage().GetType(), MessageType::SYNC_BEACON);
}

// A beacon that was given no version bytes carries this firmware's version,
// no flag and the hash value that is not checked
TEST(SyncBeaconVersionedTest, DefaultsToTheCurrentVersionAndTheUncheckedHash) {
    auto beacon = SyncBeaconMessage::CreateOriginal(0xFFFF, 0x0A01, 0xBEEF, 20,
                                                    750, 0x0A01, 50, 5, 3);
    ASSERT_TRUE(beacon.has_value());
    auto bytes = beacon->Serialize();
    ASSERT_TRUE(bytes.has_value());
    const std::vector<uint8_t> expected = {
        0xFF, 0xFF, 0x01, 0x0A, 0x41, 0x12, 0x40, 0x00, 0xEF, 0xBE, 0x14, 0x00,
        0xEE, 0x02, 0x01, 0x0A, 0x05, 0x32, 0x00, 0x00, 0x03, 0x00, 0xFF, 0x00,
    };
    EXPECT_EQ(*bytes, expected);
    EXPECT_EQ(beacon->GetHeader().GetWireVersion(), wire::kWireVersion);
    EXPECT_EQ(beacon->GetHeader().GetConfigHash(), wire::kConfigHashUnchecked);
}

// The layout of release 2.0.0 (type 0x46) is not parsed
TEST(SyncBeaconVersionedTest, BeaconOfRelease2IsNotParsed) {
    const std::vector<uint8_t> legacy = {
        0xFF, 0xFF, 0x01, 0x0A, 0x46, 0x0F, 0xEF, 0xBE, 0x14, 0x00, 0xEE,
        0x02, 0x01, 0x0A, 0x00, 0x32, 0x00, 0x00, 0x00, 0x05, 0x03,
    };
    EXPECT_FALSE(SyncBeaconMessage::CreateFromSerialized(legacy).has_value());
    auto base = BaseMessage::CreateFromSerialized(legacy);
    ASSERT_TRUE(base.has_value());
    EXPECT_EQ(base->GetType(), MessageType::SYNC_BEACON_LEGACY);
    EXPECT_FALSE(SyncBeaconMessage::CreateFromBaseMessage(*base).has_value());
}

}  // namespace test
}  // namespace loramesher
