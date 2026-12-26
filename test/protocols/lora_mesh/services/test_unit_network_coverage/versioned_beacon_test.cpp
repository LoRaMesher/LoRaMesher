/**
 * @file versioned_beacon_test.cpp
 * @brief What NetworkService does with the version, the layout flags and the
 * configuration hash of a sync beacon
 */

#include <gtest/gtest.h>

#include <memory>
#include <vector>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/configurations/protocol_configuration.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"

#ifdef ARDUINO

TEST(VersionedBeaconTest, SkipOnArduino) {
    GTEST_SKIP();
}

#else

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

using ProtocolState = INetworkService::ProtocolState;
using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;

class VersionedBeaconTest : public ::testing::Test {
   protected:
    static constexpr AddressType kNodeAddress = 0x1001;
    static constexpr AddressType kManager = 0x2000;
    static constexpr uint16_t kNetworkId = 0xABCD;

    void SetUp() override { BuildService(); }

    void TearDown() override {
        service_.reset();
        superframe_.reset();
        message_queue_.reset();
    }

    void BuildService(DataBandOrder order = DataBandOrder::ASCENDING) {
        service_.reset();
        message_queue_ = std::make_shared<MessageQueueService>(10);
        superframe_ = std::make_shared<SuperframeService>();
        service_ = std::make_unique<NetworkService>(
            kNodeAddress, message_queue_, superframe_, nullptr);

        config_ = INetworkService::NetworkConfig{};
        config_.node_address = kNodeAddress;
        config_.max_hops = 5;
        config_.max_packet_size = 255;
        config_.slots.max_network_nodes = 20;
        config_.slots.data_band_order = order;
        ASSERT_TRUE(service_->Configure(config_));

        reports_.clear();
        service_->SetIncompatibleNetworkCallback(
            [this](const wire::IncompatibleNetwork& info) {
                reports_.push_back(info);
            });
    }

    SyncBeaconMessage MakeBeacon(uint8_t ver_flags, uint8_t config_hash,
                                 uint16_t network_id = kNetworkId) {
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, kManager, network_id, 20, 1000, kManager, 50, 3, 2);
        EXPECT_TRUE(beacon.has_value());
        beacon->SetVersioned(ver_flags, config_hash);
        return *beacon;
    }

    /// A sync beacon as release 2.0.0 sends it: type 0x46, no version
    static BaseMessage LegacyBeacon(uint16_t network_id = kNetworkId,
                                    AddressType manager = kManager) {
        const std::vector<uint8_t> payload = {
            static_cast<uint8_t>(network_id & 0xFF),
            static_cast<uint8_t>(network_id >> 8),
            20,
            0,  // total slots
            0xE8,
            0x03,  // slot duration 1000 ms
            static_cast<uint8_t>(manager & 0xFF),
            static_cast<uint8_t>(manager >> 8),
            1,  // hop count
            0,
            0,
            0,
            0,  // propagation delay
            3,  // max hops
            2,  // node count
        };
        auto message = BaseMessage::Create(
            0xFFFF, manager, MessageType::SYNC_BEACON_LEGACY, payload);
        EXPECT_TRUE(message.has_value());
        return *message;
    }

    uint8_t OwnHash() const { return config_.slots.Sanitized().ConfigHash(); }

    uint8_t GoodVerFlags() const {
        return wire::MakeVerFlags(wire::kWireVersion, 0);
    }

    void ExpectRefused(const BaseMessage& message, wire::BeaconRefusal reason) {
        const size_t reports_before = reports_.size();
        const uint32_t count_before = service_->GetIncompatibleBeaconCount();
        service_->SetState(ProtocolState::DISCOVERY);
        EXPECT_TRUE(service_->ProcessReceivedMessage(message, 1000));
        EXPECT_EQ(service_->GetState(), ProtocolState::DISCOVERY);
        EXPECT_EQ(service_->GetNetworkId(), 0);
        EXPECT_EQ(service_->GetNetworkManagerAddress(), 0);
        EXPECT_EQ(service_->GetIncompatibleBeaconCount(), count_before + 1);
        ASSERT_EQ(reports_.size(), reports_before + 1);
        EXPECT_EQ(LastReport().reason, reason);
    }

    /// The last report, or an empty one when no network was reported
    wire::IncompatibleNetwork LastReport() const {
        return reports_.empty() ? wire::IncompatibleNetwork{} : reports_.back();
    }

    INetworkService::NetworkConfig config_;
    std::shared_ptr<MessageQueueService> message_queue_;
    std::shared_ptr<SuperframeService> superframe_;
    std::unique_ptr<NetworkService> service_;
    std::vector<wire::IncompatibleNetwork> reports_;
};

TEST_F(VersionedBeaconTest, CompatibleBeaconStartsTheJoin) {
    service_->SetState(ProtocolState::DISCOVERY);
    const BaseMessage beacon =
        MakeBeacon(GoodVerFlags(), OwnHash()).ToBaseMessage();
    service_->ProcessReceivedMessage(beacon, 1000);

    EXPECT_EQ(service_->GetState(), ProtocolState::JOINING);
    EXPECT_EQ(service_->GetNetworkId(), kNetworkId);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kManager);
    EXPECT_EQ(service_->GetIncompatibleBeaconCount(), 0u);
    EXPECT_TRUE(reports_.empty());
}

TEST_F(VersionedBeaconTest, UncheckedHashIsAccepted) {
    service_->SetState(ProtocolState::DISCOVERY);
    const BaseMessage beacon =
        MakeBeacon(GoodVerFlags(), wire::kConfigHashUnchecked).ToBaseMessage();
    service_->ProcessReceivedMessage(beacon, 1000);
    EXPECT_EQ(service_->GetState(), ProtocolState::JOINING);
}

TEST_F(VersionedBeaconTest, BeaconOfRelease2IsRefusedAsLegacy) {
    ExpectRefused(LegacyBeacon(), wire::BeaconRefusal::kLegacyFormat);
    EXPECT_EQ(LastReport().network_id, kNetworkId);
    EXPECT_EQ(LastReport().network_manager, kManager);
    EXPECT_EQ(LastReport().expected, wire::kWireVersion);
}

TEST_F(VersionedBeaconTest, OtherWireVersionIsRefused) {
    ExpectRefused(
        MakeBeacon(wire::MakeVerFlags(3, 0), OwnHash()).ToBaseMessage(),
        wire::BeaconRefusal::kOtherWireVersion);
    EXPECT_EQ(LastReport().seen, 3);
    EXPECT_EQ(LastReport().expected, wire::kWireVersion);
}

// The beacon of wire version 1 has 15 bytes of payload: this version
// refuses it by its size, before it reads the version
TEST_F(VersionedBeaconTest, BeaconOfWireVersion1IsRefusedBySize) {
    const BaseMessage good =
        MakeBeacon(wire::MakeVerFlags(1, 0), OwnHash()).ToBaseMessage();
    const std::vector<uint8_t> payload(good.GetPayload().begin(),
                                       good.GetPayload().begin() + 15);
    auto version1 = BaseMessage::Create(0xFFFF, kManager,
                                        MessageType::SYNC_BEACON, payload);
    ASSERT_TRUE(version1.has_value());
    ExpectRefused(*version1, wire::BeaconRefusal::kSize);
    EXPECT_EQ(LastReport().seen, 15);
    EXPECT_EQ(LastReport().expected, 18);
}

/**
 * A beacon with the network time of authenticated mode is refused by its
 * size by a node with the mode off.
 */
TEST_F(VersionedBeaconTest, BeaconWithANetworkTimeIsRefusedBySize) {
    SyncBeaconMessage beacon = MakeBeacon(GoodVerFlags(), OwnHash());
    beacon.SetNetTime(0x00001005);
    ExpectRefused(beacon.ToBaseMessage(), wire::BeaconRefusal::kSize);
    EXPECT_EQ(LastReport().seen, 22);
    EXPECT_EQ(LastReport().expected, 18);
}

TEST_F(VersionedBeaconTest, EveryUnknownLayoutFlagIsRefused) {
    for (uint8_t bit = 0; bit < wire::kLayoutFlagBits; ++bit) {
        const uint8_t flags = static_cast<uint8_t>(1u << bit);
        if ((flags & wire::kSupportedLayoutFlags) != 0) {
            continue;
        }
        // Each flag is reported as a network of its own in this test
        const uint16_t network_id = static_cast<uint16_t>(0x4000 + bit);
        ExpectRefused(MakeBeacon(wire::MakeVerFlags(wire::kWireVersion, flags),
                                 OwnHash(), network_id)
                          .ToBaseMessage(),
                      wire::BeaconRefusal::kLayoutFlags);
        EXPECT_EQ(LastReport().seen, flags);
        EXPECT_EQ(LastReport().expected, wire::kSupportedLayoutFlags);
    }
}

// The DATA_BAND_ORDER flag is a setting the manager announces: a member lays
// its data band out in the announced order, whatever it is configured with.
TEST_F(VersionedBeaconTest, MemberFollowsTheAnnouncedDataBandOrder) {
    const uint8_t interleaved =
        wire::MakeVerFlags(wire::kWireVersion, wire::kLayoutFlagDataBandOrder);

    // Configured ASCENDING, the network is INTERLEAVED
    ASSERT_EQ(service_->GetDataBandOrderInUse(), DataBandOrder::ASCENDING);
    service_->SetState(ProtocolState::DISCOVERY);
    service_->ProcessReceivedMessage(
        MakeBeacon(interleaved, OwnHash()).ToBaseMessage(), 1000);
    EXPECT_EQ(service_->GetState(), ProtocolState::JOINING);
    EXPECT_EQ(service_->GetDataBandOrderInUse(), DataBandOrder::INTERLEAVED);
    EXPECT_TRUE(reports_.empty());

    // Configured INTERLEAVED, the network is ASCENDING
    BuildService(DataBandOrder::INTERLEAVED);
    ASSERT_EQ(service_->GetDataBandOrderInUse(), DataBandOrder::INTERLEAVED);
    service_->SetState(ProtocolState::DISCOVERY);
    service_->ProcessReceivedMessage(
        MakeBeacon(GoodVerFlags(), OwnHash()).ToBaseMessage(), 1000);
    EXPECT_EQ(service_->GetState(), ProtocolState::JOINING);
    EXPECT_EQ(service_->GetDataBandOrderInUse(), DataBandOrder::ASCENDING);
    EXPECT_TRUE(reports_.empty());
    EXPECT_EQ(service_->GetIncompatibleBeaconCount(), 0u);
}

// The order is no part of the configuration hash: two nodes that differ
// only in it compute the same hash.
TEST_F(VersionedBeaconTest, DataBandOrderIsNotInTheConfigHash) {
    SlotConfig ascending;
    SlotConfig interleaved;
    interleaved.data_band_order = DataBandOrder::INTERLEAVED;
    EXPECT_EQ(ascending.ConfigHash(), interleaved.ConfigHash());
}

// A beacon that is refused, or that belongs to another network than the one
// the member follows, does not change the order in use.
TEST_F(VersionedBeaconTest, RefusedBeaconDoesNotChangeTheOrderInUse) {
    const uint8_t interleaved =
        wire::MakeVerFlags(wire::kWireVersion, wire::kLayoutFlagDataBandOrder);
    const uint8_t other = static_cast<uint8_t>(OwnHash() ^ 0x55);
    ExpectRefused(MakeBeacon(interleaved, other).ToBaseMessage(),
                  wire::BeaconRefusal::kConfigHash);
    EXPECT_EQ(service_->GetDataBandOrderInUse(), DataBandOrder::ASCENDING);
}

TEST_F(VersionedBeaconTest, OtherConfigHashIsRefused) {
    const uint8_t other = static_cast<uint8_t>(OwnHash() ^ 0x55);
    ExpectRefused(MakeBeacon(GoodVerFlags(), other).ToBaseMessage(),
                  wire::BeaconRefusal::kConfigHash);
    EXPECT_EQ(LastReport().seen, other);
    EXPECT_EQ(LastReport().expected, OwnHash());
}

TEST_F(VersionedBeaconTest, WrongPayloadSizeIsRefused) {
    const BaseMessage good =
        MakeBeacon(GoodVerFlags(), OwnHash()).ToBaseMessage();
    std::vector<uint8_t> payload(good.GetPayload().begin(),
                                 good.GetPayload().end());
    payload.push_back(0);
    auto longer = BaseMessage::Create(0xFFFF, kManager,
                                      MessageType::SYNC_BEACON, payload);
    ASSERT_TRUE(longer.has_value());
    ExpectRefused(*longer, wire::BeaconRefusal::kSize);
    EXPECT_EQ(LastReport().seen, 19);
    EXPECT_EQ(LastReport().expected, 18);
}

TEST_F(VersionedBeaconTest, ReportsANetworkOnceAndCountsEveryBeacon) {
    const BaseMessage legacy = LegacyBeacon();
    service_->SetState(ProtocolState::DISCOVERY);
    for (int i = 0; i < 5; ++i) {
        service_->ProcessReceivedMessage(legacy, 1000 + i);
    }
    EXPECT_EQ(reports_.size(), 1u);
    EXPECT_EQ(service_->GetIncompatibleBeaconCount(), 5u);

    // Another network is a new report
    service_->ProcessReceivedMessage(LegacyBeacon(0x7777), 2000);
    EXPECT_EQ(reports_.size(), 2u);
}

TEST_F(VersionedBeaconTest, ManagerIgnoresAnIncompatibleBeacon) {
    ASSERT_TRUE(superframe_->StartSuperframe());
    ASSERT_TRUE(service_->CreateNetwork());
    const uint16_t own_network = service_->GetNetworkId();
    service_->ProcessReceivedMessage(LegacyBeacon(), 1000);
    EXPECT_EQ(service_->GetState(), ProtocolState::NETWORK_MANAGER);
    EXPECT_EQ(service_->GetNetworkId(), own_network);
    EXPECT_EQ(reports_.size(), 1u);
}

TEST_F(VersionedBeaconTest, ManagerSendsVersionFlagsAndHash) {
    ASSERT_TRUE(superframe_->StartSuperframe());
    ASSERT_TRUE(service_->CreateNetwork());
    ASSERT_TRUE(service_->SendSyncBeacon());

    auto queued =
        message_queue_->ExtractMessageOfType(SlotType::SYNC_BEACON_TX);
    ASSERT_NE(queued, nullptr);
    EXPECT_EQ(static_cast<uint8_t>(queued->GetType()), 0x41);
    EXPECT_EQ(queued->GetTotalSize(), 24u);

    auto beacon = SyncBeaconMessage::CreateFromBaseMessage(*queued);
    ASSERT_TRUE(beacon.has_value());
    EXPECT_EQ(beacon->GetHeader().GetWireVersion(), wire::kWireVersion);
    EXPECT_EQ(beacon->GetHeader().GetLayoutFlags(), 0);
    EXPECT_EQ(beacon->GetHeader().GetConfigHash(), OwnHash());
    EXPECT_EQ(beacon->GetNetworkManager(), kNodeAddress);
}

TEST_F(VersionedBeaconTest, ManagerAnnouncesAnInterleavedDataBand) {
    BuildService(DataBandOrder::INTERLEAVED);
    ASSERT_TRUE(superframe_->StartSuperframe());
    ASSERT_TRUE(service_->CreateNetwork());
    ASSERT_TRUE(service_->SendSyncBeacon());

    auto queued =
        message_queue_->ExtractMessageOfType(SlotType::SYNC_BEACON_TX);
    ASSERT_NE(queued, nullptr);
    auto beacon = SyncBeaconMessage::CreateFromBaseMessage(*queued);
    ASSERT_TRUE(beacon.has_value());
    EXPECT_EQ(beacon->GetHeader().GetLayoutFlags(),
              wire::kLayoutFlagDataBandOrder);
}

/**
 * A manager yields its network to a lower-address manager of the same
 * network only on a beacon it accepts. A beacon of release 2.0.0, of another
 * slot configuration or with an unknown layout flag is counted and reported,
 * and the manager keeps its network.
 */
TEST_F(VersionedBeaconTest, ManagerYieldsOnlyToABeaconItAccepts) {
    constexpr AddressType kLowerManager = 0x0800;
    constexpr uint8_t kUnknownFlag = 0x10;
    ASSERT_TRUE(superframe_->StartSuperframe());
    ASSERT_TRUE(service_->CreateNetwork());
    ASSERT_EQ(service_->GetState(), ProtocolState::NETWORK_MANAGER);
    const uint16_t network = service_->GetNetworkId();

    const auto rival = [&](uint8_t ver_flags, uint8_t hash) {
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, kLowerManager, network, 20, 1000, kLowerManager, 50, 3, 2);
        EXPECT_TRUE(beacon.has_value());
        beacon->SetVersioned(ver_flags, hash);
        return beacon->ToBaseMessage();
    };
    const BaseMessage refused[] = {
        LegacyBeacon(network, kLowerManager),
        rival(GoodVerFlags(), static_cast<uint8_t>(OwnHash() ^ 0x55)),
        rival(wire::MakeVerFlags(wire::kWireVersion, kUnknownFlag), OwnHash()),
    };
    uint32_t count = 0;
    for (const BaseMessage& beacon : refused) {
        EXPECT_TRUE(service_->ProcessReceivedMessage(beacon, 1000));
        EXPECT_EQ(service_->GetState(), ProtocolState::NETWORK_MANAGER);
        EXPECT_EQ(service_->GetNetworkManagerAddress(), kNodeAddress);
        EXPECT_EQ(service_->GetIncompatibleBeaconCount(), ++count);
    }

    EXPECT_TRUE(service_->ProcessReceivedMessage(
        rival(GoodVerFlags(), OwnHash()), 1000));
    EXPECT_EQ(service_->GetState(), ProtocolState::JOINING);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kLowerManager);
    EXPECT_EQ(service_->GetIncompatibleBeaconCount(), count);
}

TEST_F(VersionedBeaconTest, DelayPatchWritesThreeBytesAtOffsetEleven) {
    ASSERT_TRUE(superframe_->StartSuperframe());
    ASSERT_TRUE(service_->CreateNetwork());
    ASSERT_TRUE(service_->SendSyncBeacon());
    auto stored =
        message_queue_->ExtractMessageOfType(SlotType::SYNC_BEACON_TX);
    ASSERT_NE(stored, nullptr);
    // The callback writes to the frame as it leaves the queue
    BaseMessage queued = stored->ToBaseMessage();

    const std::vector<uint8_t> before(queued.GetPayload().begin(),
                                      queued.GetPayload().end());
    GetRTOS().delay(40);
    ASSERT_TRUE(queued.InvokePreSendCallback());
    const auto after = queued.GetPayload();
    ASSERT_EQ(after.size(), before.size());
    for (size_t i = 0; i < after.size(); ++i) {
        if (i < 11 || i > 13) {
            EXPECT_EQ(after[i], before[i]) << "payload byte " << i;
        }
    }
    auto beacon = SyncBeaconMessage::CreateFromBaseMessage(queued);
    ASSERT_TRUE(beacon.has_value());
    EXPECT_GT(beacon->GetPropagationDelay(), 0u);
    EXPECT_LT(beacon->GetPropagationDelay(), 60000u);
}

TEST(VersionedBeaconConfigTest, DepthIsLimitedToFifteenHops) {
    LoRaMeshProtocolConfig config(0x1001);
    config.setMaxHops(16);
    EXPECT_NE(config.Validate().find("maximum 15"), std::string::npos);
    config.setMaxHops(15);
    EXPECT_TRUE(config.Validate().empty());
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
