/**
 * @file versioned_beacon_test.cpp
 * @brief NetworkService behaviour with the versioned sync beacon on and off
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

    void SetUp() override { BuildService(true); }

    void TearDown() override {
        service_.reset();
        superframe_.reset();
        message_queue_.reset();
    }

    void BuildService(bool versioned,
                      DataBandOrder order = DataBandOrder::ASCENDING) {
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
        config_.versioned_beacon = versioned;
        config_.slots.data_band_order = order;
        ASSERT_TRUE(service_->Configure(config_));

        reports_.clear();
        service_->SetIncompatibleNetworkCallback(
            [this](const wire::IncompatibleNetwork& info) {
                reports_.push_back(info);
            });
    }

    SyncBeaconMessage MakeBeacon(bool versioned, uint8_t ver_flags,
                                 uint8_t config_hash,
                                 uint16_t network_id = kNetworkId) {
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, kManager, network_id, 20, 1000, kManager, 50, 3, 2);
        EXPECT_TRUE(beacon.has_value());
        if (versioned) {
            beacon->SetVersioned(ver_flags, config_hash);
        }
        return *beacon;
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
        MakeBeacon(true, GoodVerFlags(), OwnHash()).ToBaseMessage();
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
        MakeBeacon(true, GoodVerFlags(), wire::kConfigHashUnchecked)
            .ToBaseMessage();
    service_->ProcessReceivedMessage(beacon, 1000);
    EXPECT_EQ(service_->GetState(), ProtocolState::JOINING);
}

TEST_F(VersionedBeaconTest, UnversionedBeaconIsRefusedAsLegacy) {
    ExpectRefused(MakeBeacon(false, 0, 0).ToBaseMessage(),
                  wire::BeaconRefusal::kLegacyFormat);
    EXPECT_EQ(LastReport().network_id, kNetworkId);
    EXPECT_EQ(LastReport().network_manager, kManager);
    EXPECT_EQ(LastReport().expected, wire::kWireVersion);
}

TEST_F(VersionedBeaconTest, OtherWireVersionIsRefused) {
    ExpectRefused(
        MakeBeacon(true, wire::MakeVerFlags(2, 0), OwnHash()).ToBaseMessage(),
        wire::BeaconRefusal::kWireVersion);
    EXPECT_EQ(LastReport().seen, 2);
    EXPECT_EQ(LastReport().expected, wire::kWireVersion);
}

TEST_F(VersionedBeaconTest, EveryLayoutFlagIsCritical) {
    for (uint8_t bit = 0; bit < wire::kLayoutFlagBits; ++bit) {
        const uint8_t flags = static_cast<uint8_t>(1u << bit);
        // Each flag is reported as a network of its own in this test
        const uint16_t network_id = static_cast<uint16_t>(0x4000 + bit);
        ExpectRefused(
            MakeBeacon(true, wire::MakeVerFlags(wire::kWireVersion, flags),
                       OwnHash(), network_id)
                .ToBaseMessage(),
            wire::BeaconRefusal::kLayoutFlags);
        EXPECT_EQ(LastReport().seen, flags);
        // The report list holds four networks
        if (bit == 3) {
            reports_.clear();
            BuildService(true);
        }
    }
}

// The DATA_BAND_ORDER flag follows SlotConfig::data_band_order: a node
// joins only a network whose data band is laid out as its own.
TEST_F(VersionedBeaconTest, DataBandOrderMustMatchTheNodesOwn) {
    const uint8_t interleaved =
        wire::MakeVerFlags(wire::kWireVersion, wire::kLayoutFlagDataBandOrder);

    // An ASCENDING node refuses an INTERLEAVED network
    ExpectRefused(MakeBeacon(true, interleaved, OwnHash()).ToBaseMessage(),
                  wire::BeaconRefusal::kLayoutFlags);
    EXPECT_EQ(LastReport().seen, wire::kLayoutFlagDataBandOrder);
    EXPECT_EQ(LastReport().expected, 0);

    // An INTERLEAVED node refuses an ASCENDING network and joins an
    // INTERLEAVED one
    BuildService(true, DataBandOrder::INTERLEAVED);
    ExpectRefused(MakeBeacon(true, GoodVerFlags(), OwnHash()).ToBaseMessage(),
                  wire::BeaconRefusal::kLayoutFlags);
    EXPECT_EQ(LastReport().seen, 0);
    EXPECT_EQ(LastReport().expected, wire::kLayoutFlagDataBandOrder);

    BuildService(true, DataBandOrder::INTERLEAVED);
    service_->SetState(ProtocolState::DISCOVERY);
    service_->ProcessReceivedMessage(
        MakeBeacon(true, interleaved, OwnHash()).ToBaseMessage(), 1000);
    EXPECT_EQ(service_->GetState(), ProtocolState::JOINING);
    EXPECT_TRUE(reports_.empty());
}

TEST_F(VersionedBeaconTest, OtherConfigHashIsRefused) {
    const uint8_t other = static_cast<uint8_t>(OwnHash() ^ 0x55);
    ExpectRefused(MakeBeacon(true, GoodVerFlags(), other).ToBaseMessage(),
                  wire::BeaconRefusal::kConfigHash);
    EXPECT_EQ(LastReport().seen, other);
    EXPECT_EQ(LastReport().expected, OwnHash());
}

TEST_F(VersionedBeaconTest, WrongPayloadSizeIsRefused) {
    const BaseMessage good =
        MakeBeacon(true, GoodVerFlags(), OwnHash()).ToBaseMessage();
    std::vector<uint8_t> payload(good.GetPayload().begin(),
                                 good.GetPayload().end());
    payload.push_back(0);
    auto longer = BaseMessage::Create(
        0xFFFF, kManager, MessageType::SYNC_BEACON_VERSIONED, payload);
    ASSERT_TRUE(longer.has_value());
    ExpectRefused(*longer, wire::BeaconRefusal::kSize);
    EXPECT_EQ(LastReport().seen, 16);
    EXPECT_EQ(LastReport().expected, 15);
}

TEST_F(VersionedBeaconTest, ReportsANetworkOnceAndCountsEveryBeacon) {
    const BaseMessage legacy = MakeBeacon(false, 0, 0).ToBaseMessage();
    service_->SetState(ProtocolState::DISCOVERY);
    for (int i = 0; i < 5; ++i) {
        service_->ProcessReceivedMessage(legacy, 1000 + i);
    }
    EXPECT_EQ(reports_.size(), 1u);
    EXPECT_EQ(service_->GetIncompatibleBeaconCount(), 5u);

    // Another network is a new report
    service_->ProcessReceivedMessage(
        MakeBeacon(false, 0, 0, 0x7777).ToBaseMessage(), 2000);
    EXPECT_EQ(reports_.size(), 2u);
}

TEST_F(VersionedBeaconTest, ManagerIgnoresAnIncompatibleBeacon) {
    ASSERT_TRUE(superframe_->StartSuperframe());
    ASSERT_TRUE(service_->CreateNetwork());
    const uint16_t own_network = service_->GetNetworkId();
    service_->ProcessReceivedMessage(MakeBeacon(false, 0, 0).ToBaseMessage(),
                                     1000);
    EXPECT_EQ(service_->GetState(), ProtocolState::NETWORK_MANAGER);
    EXPECT_EQ(service_->GetNetworkId(), own_network);
    EXPECT_EQ(reports_.size(), 1u);
}

TEST_F(VersionedBeaconTest, ManagerSendsTheVersionedLayout) {
    ASSERT_TRUE(superframe_->StartSuperframe());
    ASSERT_TRUE(service_->CreateNetwork());
    ASSERT_TRUE(service_->SendSyncBeacon());

    auto queued =
        message_queue_->ExtractMessageOfType(SlotType::SYNC_BEACON_TX);
    ASSERT_NE(queued, nullptr);
    EXPECT_EQ(queued->GetType(), MessageType::SYNC_BEACON_VERSIONED);
    EXPECT_EQ(queued->GetTotalSize(), 21u);

    auto beacon = SyncBeaconMessage::CreateFromBaseMessage(*queued);
    ASSERT_TRUE(beacon.has_value());
    EXPECT_EQ(beacon->GetHeader().GetWireVersion(), wire::kWireVersion);
    EXPECT_EQ(beacon->GetHeader().GetLayoutFlags(), 0);
    EXPECT_EQ(beacon->GetHeader().GetConfigHash(), OwnHash());
    EXPECT_EQ(beacon->GetNetworkManager(), kNodeAddress);
}

TEST_F(VersionedBeaconTest, ManagerAnnouncesAnInterleavedDataBand) {
    BuildService(true, DataBandOrder::INTERLEAVED);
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
 * network only on a beacon it accepts. A beacon of the other format, of
 * another slot configuration or of another data band order is counted and
 * reported, and the manager keeps its network.
 */
TEST_F(VersionedBeaconTest, ManagerYieldsOnlyToABeaconItAccepts) {
    constexpr AddressType kLowerManager = 0x0800;
    ASSERT_TRUE(superframe_->StartSuperframe());
    ASSERT_TRUE(service_->CreateNetwork());
    ASSERT_EQ(service_->GetState(), ProtocolState::NETWORK_MANAGER);
    const uint16_t network = service_->GetNetworkId();

    const auto rival = [&](bool versioned, uint8_t ver_flags, uint8_t hash) {
        auto beacon = SyncBeaconMessage::CreateOriginal(
            0xFFFF, kLowerManager, network, 20, 1000, kLowerManager, 50, 3, 2);
        EXPECT_TRUE(beacon.has_value());
        if (versioned) {
            beacon->SetVersioned(ver_flags, hash);
        }
        return beacon->ToBaseMessage();
    };
    const BaseMessage refused[] = {
        rival(false, 0, 0),
        rival(true, GoodVerFlags(), static_cast<uint8_t>(OwnHash() ^ 0x55)),
        rival(true,
              wire::MakeVerFlags(wire::kWireVersion,
                                 wire::kLayoutFlagDataBandOrder),
              OwnHash()),
    };
    uint32_t count = 0;
    for (const BaseMessage& beacon : refused) {
        EXPECT_TRUE(service_->ProcessReceivedMessage(beacon, 1000));
        EXPECT_EQ(service_->GetState(), ProtocolState::NETWORK_MANAGER);
        EXPECT_EQ(service_->GetNetworkManagerAddress(), kNodeAddress);
        EXPECT_EQ(service_->GetIncompatibleBeaconCount(), ++count);
    }

    EXPECT_TRUE(service_->ProcessReceivedMessage(
        rival(true, GoodVerFlags(), OwnHash()), 1000));
    EXPECT_EQ(service_->GetState(), ProtocolState::JOINING);
    EXPECT_EQ(service_->GetNetworkManagerAddress(), kLowerManager);
    EXPECT_EQ(service_->GetIncompatibleBeaconCount(), count);
}

TEST_F(VersionedBeaconTest, DelayPatchWritesThreeBytesAtOffsetEleven) {
    ASSERT_TRUE(superframe_->StartSuperframe());
    ASSERT_TRUE(service_->CreateNetwork());
    ASSERT_TRUE(service_->SendSyncBeacon());
    auto queued =
        message_queue_->ExtractMessageOfType(SlotType::SYNC_BEACON_TX);
    ASSERT_NE(queued, nullptr);

    const std::vector<uint8_t> before(queued->GetPayload().begin(),
                                      queued->GetPayload().end());
    GetRTOS().delay(40);
    ASSERT_TRUE(queued->InvokePreSendCallback());
    const auto after = queued->GetPayload();
    ASSERT_EQ(after.size(), before.size());
    for (size_t i = 0; i < after.size(); ++i) {
        if (i < 11 || i > 13) {
            EXPECT_EQ(after[i], before[i]) << "payload byte " << i;
        }
    }
    auto beacon = SyncBeaconMessage::CreateFromBaseMessage(*queued);
    ASSERT_TRUE(beacon.has_value());
    EXPECT_GT(beacon->GetPropagationDelay(), 0u);
    EXPECT_LT(beacon->GetPropagationDelay(), 60000u);
}

TEST_F(VersionedBeaconTest, SwitchOffKeepsTheUnversionedBeacon) {
    BuildService(false);
    ASSERT_TRUE(superframe_->StartSuperframe());
    ASSERT_TRUE(service_->CreateNetwork());
    ASSERT_TRUE(service_->SendSyncBeacon());
    auto queued =
        message_queue_->ExtractMessageOfType(SlotType::SYNC_BEACON_TX);
    ASSERT_NE(queued, nullptr);
    EXPECT_EQ(queued->GetType(), MessageType::SYNC_BEACON);
    EXPECT_EQ(queued->GetTotalSize(), 21u);
}

TEST_F(VersionedBeaconTest, SwitchOffRefusesTheVersionedBeacon) {
    BuildService(false);
    ExpectRefused(MakeBeacon(true, GoodVerFlags(), OwnHash()).ToBaseMessage(),
                  wire::BeaconRefusal::kVersionedFormat);
    EXPECT_EQ(LastReport().network_id, kNetworkId);
    EXPECT_EQ(LastReport().seen, wire::kWireVersion);
}

TEST_F(VersionedBeaconTest, SwitchOffStillJoinsAnUnversionedNetwork) {
    BuildService(false);
    service_->SetState(ProtocolState::DISCOVERY);
    service_->ProcessReceivedMessage(MakeBeacon(false, 0, 0).ToBaseMessage(),
                                     1000);
    EXPECT_EQ(service_->GetState(), ProtocolState::JOINING);
    EXPECT_EQ(service_->GetIncompatibleBeaconCount(), 0u);
}

TEST(VersionedBeaconConfigTest, DepthIsLimitedToFifteenHops) {
    LoRaMeshProtocolConfig config(0x1001);
    config.setMaxHops(16);
    EXPECT_TRUE(config.Validate().empty());
    config.setVersionedBeacon(true);
    EXPECT_FALSE(config.Validate().empty());
    config.setMaxHops(15);
    EXPECT_TRUE(config.Validate().empty());
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher

#endif  // ARDUINO
