// test/types/test_configurations/protocol_configuration_test.cpp
#include <gtest/gtest.h>

#include "protocols/lora_mesh/services/slot_tx_budget.hpp"
#include "types/configurations/protocol_configuration.hpp"

namespace loramesher {
namespace test {

class ProtocolConfigTest : public ::testing::Test {
   protected:
    void SetUp() override { defaultConfig = ProtocolConfig::CreateDefault(); }

    ProtocolConfig defaultConfig;
};

TEST_F(ProtocolConfigTest, DefaultConstructorCreatesValidConfig) {
    EXPECT_TRUE(defaultConfig.IsValid());
    // EXPECT_EQ(defaultConfig.getHelloInterval(), 120000);
    // EXPECT_EQ(defaultConfig.getSyncInterval(), 300000);
    // EXPECT_EQ(defaultConfig.getMaxTimeouts(), 10);
}

// TEST_F(ProtocolConfigTest, IntervalValidation) {
//     EXPECT_THROW(defaultConfig.setHelloInterval(500), std::invalid_argument);
//     EXPECT_THROW(defaultConfig.setHelloInterval(4000000),
//                  std::invalid_argument);
//     EXPECT_NO_THROW(defaultConfig.setHelloInterval(60000));
// }

// TEST_F(ProtocolConfigTest, SyncIntervalMustBeGreaterThanHelloInterval) {
//     defaultConfig.setHelloInterval(60000);
//     EXPECT_THROW(defaultConfig.setSyncInterval(30000), std::invalid_argument);
//     EXPECT_NO_THROW(defaultConfig.setSyncInterval(120000));
// }

// TEST_F(ProtocolConfigTest, ValidationMessages) {
//     ProtocolConfig config(500, 400, 0);
//     EXPECT_FALSE(config.IsValid());
//     std::string errors = config.Validate();
//     EXPECT_TRUE(errors.find("Hello interval out of range") !=
//                 std::string::npos);
//     EXPECT_TRUE(errors.find("Sync interval must be greater") !=
//                 std::string::npos);
//     EXPECT_TRUE(errors.find("Max timeouts must be greater than 0") !=
//                 std::string::npos);
// }

// ---- LoRaMeshProtocolConfig tests ----

class LoRaMeshConfigTest : public ::testing::Test {
   protected:
    LoRaMeshProtocolConfig config_{0x1001, 60000, 180000, 5, 255,
                                   1,      30000, 50,     50};
};

TEST_F(LoRaMeshConfigTest, DefaultValues) {
    LoRaMeshProtocolConfig cfg;
    EXPECT_EQ(cfg.getNodeAddress(), 0u);
    EXPECT_EQ(cfg.getMaxHops(), 5u);
}

TEST_F(LoRaMeshConfigTest, DefaultMaxHopsIsFiveEverywhere) {
    EXPECT_EQ(LoRaMeshProtocolConfig::kDefaultMaxHops, 5u);
    EXPECT_EQ(LoRaMeshProtocolConfig().getMaxHops(),
              LoRaMeshProtocolConfig::kDefaultMaxHops);
    EXPECT_EQ(LoRaMeshProtocolConfig(0x1001).getMaxHops(),
              LoRaMeshProtocolConfig::kDefaultMaxHops);
    EXPECT_LE(LoRaMeshProtocolConfig::kDefaultMaxHops,
              LoRaMeshProtocolConfig::kMaxHopsLimit);
}

TEST_F(LoRaMeshConfigTest, GettersSetters) {
    config_.setHelloInterval(30000);
    EXPECT_EQ(config_.getHelloInterval(), 30000u);

    config_.setRouteTimeout(300000);
    EXPECT_EQ(config_.getRouteTimeout(), 300000u);

    config_.setMaxHops(10);
    EXPECT_EQ(config_.getMaxHops(), 10u);

    config_.setMaxPacketSize(200);
    EXPECT_EQ(config_.getMaxPacketSize(), 200u);

    config_.setDefaultDataSlots(4);
    EXPECT_EQ(config_.getDefaultDataSlots(), 4u);

    config_.setJoiningTimeout(60000);
    EXPECT_EQ(config_.getJoiningTimeout(), 60000u);

    config_.setMaxNetworkNodes(20);
    EXPECT_EQ(config_.getMaxNetworkNodes(), 20u);

    config_.setMaxDataSlots(30);
    EXPECT_EQ(config_.getMaxDataSlots(), 30u);

    config_.setGuardTime(100);
    EXPECT_EQ(config_.getGuardTime(), 100u);
}

TEST_F(LoRaMeshConfigTest, PositionalArgumentsKeepTheirMeaning) {
    // Every positional argument keeps the meaning it had before max_data_slots
    // existed; max_data_slots is appended last.
    LoRaMeshProtocolConfig config(0x1234, 60000, 180000, 5, 255, 1, 30000, 50,
                                  /*guard_time_ms=*/75,
                                  /*wake_up_guard_ms=*/120,
                                  /*max_data_slots=*/40);
    EXPECT_EQ(config.getGuardTime(), 75u);
    EXPECT_EQ(config.getWakeUpGuardTime(), 120u);
    EXPECT_EQ(config.getMaxDataSlots(), 40u);
}

TEST_F(LoRaMeshConfigTest, IsValidTrue) {
    EXPECT_TRUE(config_.IsValid());
    EXPECT_EQ(config_.Validate(), "");
}

TEST_F(LoRaMeshConfigTest, ProtocolType) {
    EXPECT_EQ(config_.getProtocolType(), protocols::ProtocolType::kLoraMesh);
}

TEST_F(LoRaMeshConfigTest, SetMinSleepFraction) {
    config_.setMinSleepFraction(0.10f);
    EXPECT_NEAR(config_.getMinSleepFraction(), 0.10f, 0.001f);

    // Clamped to [0.0, 0.9]
    config_.setMinSleepFraction(-0.1f);
    EXPECT_NEAR(config_.getMinSleepFraction(), 0.0f, 0.001f);

    config_.setMinSleepFraction(0.95f);
    EXPECT_NEAR(config_.getMinSleepFraction(), 0.9f, 0.001f);
}

TEST_F(LoRaMeshConfigTest, SetTargetDutyCycle) {
    config_.setTargetDutyCycle(0.05f);
    EXPECT_NEAR(config_.getTargetDutyCycle(), 0.05f, 0.001f);

    // Clamped to [0.001, 1.0]
    config_.setTargetDutyCycle(0.0f);
    EXPECT_GE(config_.getTargetDutyCycle(), 0.001f);

    config_.setTargetDutyCycle(1.5f);
    EXPECT_NEAR(config_.getTargetDutyCycle(), 1.0f, 0.001f);
}

TEST_F(LoRaMeshConfigTest, NodeRoleGetterSetter) {
    config_.setNodeRole(NodeRole::NETWORK_MANAGER);
    EXPECT_EQ(config_.getNodeRole(), NodeRole::NETWORK_MANAGER);

    config_.setNodeRole(NodeRole::NODE_ONLY);
    EXPECT_EQ(config_.getNodeRole(), NodeRole::NODE_ONLY);

    config_.setNodeRole(NodeRole::AUTO);
    EXPECT_EQ(config_.getNodeRole(), NodeRole::AUTO);
}

TEST_F(LoRaMeshConfigTest, NodeCapabilities) {
    // Every bit is kept but the one reserved for a later release
    config_.setNodeCapabilities(0xFF);
    EXPECT_EQ(config_.getNodeCapabilities(), 0xFD);
}

// ---- ProtocolConfig wrapper tests ----

class ProtocolConfigWrapperTest : public ::testing::Test {};

// Protocol configuration of a type other than LoRaMesh
class CustomProtocolConfig : public BaseProtocolConfig {
   public:
    protocols::ProtocolType getProtocolType() const override {
        return protocols::ProtocolType::kCustomProtocol;
    }
};

TEST_F(ProtocolConfigWrapperTest, DefaultIsLoRaMesh) {
    ProtocolConfig cfg;
    EXPECT_EQ(cfg.getProtocolType(), protocols::ProtocolType::kLoraMesh);
    EXPECT_NE(cfg.tryGetLoRaMeshConfig(), nullptr);
    EXPECT_EQ(&cfg.getLoRaMeshConfig(), cfg.tryGetLoRaMeshConfig());
}

TEST_F(ProtocolConfigWrapperTest, CreateDefaultIsValid) {
    ProtocolConfig cfg = ProtocolConfig::CreateDefault();
    EXPECT_TRUE(cfg.IsValid());
}

TEST_F(ProtocolConfigWrapperTest, NodeAddressPassthrough) {
    ProtocolConfig cfg = ProtocolConfig::CreateDefault();
    cfg.setNodeAddress(0x5678);
    EXPECT_EQ(cfg.getNodeAddress(), 0x5678u);
}

TEST_F(ProtocolConfigWrapperTest, LoRaMeshConfigAccess) {
    LoRaMeshProtocolConfig lora_cfg(0x1001);
    lora_cfg.setMaxHops(8);
    ProtocolConfig cfg;
    cfg.setLoRaMeshConfig(lora_cfg);

    EXPECT_EQ(cfg.getProtocolType(), protocols::ProtocolType::kLoraMesh);
    EXPECT_EQ(cfg.getLoRaMeshConfig().getMaxHops(), 8u);
}

// ---- LoRaMeshProtocolConfig Validate() error conditions ----

TEST_F(LoRaMeshConfigTest, ValidateDefaultValues) {
    LoRaMeshProtocolConfig cfg;
    EXPECT_EQ(cfg.getHelloInterval(), 60000u);
    EXPECT_EQ(cfg.getMaxHops(), 5u);
    EXPECT_EQ(cfg.getMaxPacketSize(), 255u);
    EXPECT_EQ(cfg.getDefaultDataSlots(), 2u);
    EXPECT_EQ(cfg.getMaxNetworkNodes(), 50u);
    EXPECT_EQ(cfg.getMaxDataSlots(), 100u);
    EXPECT_EQ(cfg.getGuardTime(), 50u);
    EXPECT_NEAR(cfg.getTargetDutyCycle(), 0.01f, 0.001f);
    EXPECT_NEAR(cfg.getMinSleepFraction(), 0.30f, 0.001f);
    EXPECT_EQ(cfg.getNodeRole(), NodeRole::AUTO);
    EXPECT_EQ(cfg.getNodeCapabilities(), 0u);
}

TEST_F(LoRaMeshConfigTest, ValidateRejectsNonUnicastNodeAddress) {
    for (AddressType address :
         {AddressType{0x8000}, AddressType{0xFFFE}, AddressType{0xFFFF}}) {
        config_.setNodeAddress(address);
        EXPECT_FALSE(config_.IsValid()) << std::hex << address;
        EXPECT_EQ(config_.Validate(),
                  "Node address must be unicast (0x0001-0x7FFF) or 0 for "
                  "auto-assignment")
            << std::hex << address;
    }
}

TEST_F(LoRaMeshConfigTest, ValidateAcceptsUnicastOrAutoNodeAddress) {
    for (AddressType address :
         {AddressType{0}, AddressType{0x0001}, AddressType{0x7FFF}}) {
        config_.setNodeAddress(address);
        EXPECT_EQ(config_.Validate(), "") << std::hex << address;
    }
}

TEST_F(LoRaMeshConfigTest, ValidateHelloIntervalTooShort) {
    config_.setHelloInterval(4000);
    config_.setRouteTimeout(180000);
    EXPECT_FALSE(config_.IsValid());
    EXPECT_EQ(config_.Validate(), "Hello interval too short (minimum 5s)");
}

TEST_F(LoRaMeshConfigTest, ValidateHelloIntervalTooLong) {
    config_.setHelloInterval(3600001);
    config_.setRouteTimeout(3600001 * 2);
    EXPECT_FALSE(config_.IsValid());
    EXPECT_EQ(config_.Validate(), "Hello interval too long (maximum 1h)");
}

TEST_F(LoRaMeshConfigTest, ValidateRouteTimeoutNotGreaterThanHelloInterval) {
    config_.setHelloInterval(60000);
    config_.setRouteTimeout(60000);  // equal, not greater
    EXPECT_FALSE(config_.IsValid());
    EXPECT_EQ(config_.Validate(),
              "Route timeout must be greater than hello interval");
}

TEST_F(LoRaMeshConfigTest, ValidateRouteTimeoutLessThanHelloInterval) {
    config_.setHelloInterval(60000);
    config_.setRouteTimeout(30000);  // less than hello interval
    EXPECT_FALSE(config_.IsValid());
    EXPECT_EQ(config_.Validate(),
              "Route timeout must be greater than hello interval");
}

TEST_F(LoRaMeshConfigTest, ValidateMaxHopsZero) {
    config_.setMaxHops(0);
    EXPECT_FALSE(config_.IsValid());
    EXPECT_EQ(config_.Validate(), "Max hops must be at least 1");
}

TEST_F(LoRaMeshConfigTest, ValidateMaxHopsTooLarge) {
    config_.setMaxHops(16);
    EXPECT_FALSE(config_.IsValid());
    EXPECT_EQ(config_.Validate(), "Max hops too large (maximum 15)");
}

TEST_F(LoRaMeshConfigTest, ValidateGuardTimeTooShort) {
    config_.setGuardTime(5);
    EXPECT_FALSE(config_.IsValid());
    EXPECT_EQ(config_.Validate(), "Guard time too short (minimum 10ms)");
}

TEST_F(LoRaMeshConfigTest, ValidateGuardTimeTooLong) {
    config_.setGuardTime(501);
    EXPECT_FALSE(config_.IsValid());
    EXPECT_EQ(config_.Validate(), "Guard time too long (maximum 500ms)");
}

TEST_F(LoRaMeshConfigTest, ValidateBoundaryHelloIntervalMin) {
    config_.setHelloInterval(5000);
    config_.setRouteTimeout(180000);
    EXPECT_TRUE(config_.IsValid());
    EXPECT_EQ(config_.Validate(), "");
}

TEST_F(LoRaMeshConfigTest, ValidateBoundaryHelloIntervalMax) {
    config_.setHelloInterval(3600000);
    config_.setRouteTimeout(3600000u * 2u);
    EXPECT_TRUE(config_.IsValid());
    EXPECT_EQ(config_.Validate(), "");
}

TEST_F(LoRaMeshConfigTest, ValidateBoundaryMaxHopsMin) {
    config_.setMaxHops(1);
    EXPECT_TRUE(config_.IsValid());
    EXPECT_EQ(config_.Validate(), "");
}

TEST_F(LoRaMeshConfigTest, ValidateBoundaryMaxHopsMax) {
    config_.setMaxHops(15);
    EXPECT_TRUE(config_.IsValid());
    EXPECT_EQ(config_.Validate(), "");
}

TEST_F(LoRaMeshConfigTest, ValidateBoundaryGuardTimeMin) {
    config_.setGuardTime(10);
    EXPECT_TRUE(config_.IsValid());
    EXPECT_EQ(config_.Validate(), "");
}

TEST_F(LoRaMeshConfigTest, ValidateBoundaryGuardTimeMax) {
    config_.setGuardTime(500);
    EXPECT_TRUE(config_.IsValid());
    EXPECT_EQ(config_.Validate(), "");
}

TEST_F(LoRaMeshConfigTest, ValidateDefaultDataSlotsZero) {
    config_.setDefaultDataSlots(0);
    EXPECT_FALSE(config_.IsValid());
    EXPECT_EQ(config_.Validate(), "Default data slots must be at least 1");
}

TEST_F(LoRaMeshConfigTest, ValidateMaxNetworkNodesTooSmall) {
    for (uint8_t nodes : {uint8_t{0}, uint8_t{1}}) {
        config_.setMaxNetworkNodes(nodes);
        EXPECT_FALSE(config_.IsValid()) << static_cast<int>(nodes);
        EXPECT_EQ(config_.Validate(), "Max network nodes must be at least 2")
            << static_cast<int>(nodes);
    }
}

TEST_F(LoRaMeshConfigTest, ValidateMaxDataSlotsBelowOneNode) {
    config_.setDefaultDataSlots(2);
    for (uint8_t slots : {uint8_t{0}, uint8_t{1}}) {
        config_.setMaxDataSlots(slots);
        EXPECT_FALSE(config_.IsValid()) << static_cast<int>(slots);
        EXPECT_EQ(config_.Validate(),
                  "Max data slots must hold the data slots of one node")
            << static_cast<int>(slots);
    }
}

TEST_F(LoRaMeshConfigTest, ValidateMaxPacketSizeTooSmall) {
    for (uint8_t size : {uint8_t{0}, uint8_t{23}}) {
        config_.setMaxPacketSize(size);
        EXPECT_FALSE(config_.IsValid()) << static_cast<int>(size);
        EXPECT_EQ(config_.Validate(),
                  "Max packet size too small (minimum 24 bytes)")
            << static_cast<int>(size);
    }
}

TEST_F(LoRaMeshConfigTest, ValidateBoundarySlotParametersMin) {
    config_.setDefaultDataSlots(1);
    config_.setMaxDataSlots(1);
    config_.setMaxNetworkNodes(2);
    config_.setMaxPacketSize(24);
    EXPECT_TRUE(config_.IsValid());
    EXPECT_EQ(config_.Validate(), "");
}

TEST_F(LoRaMeshConfigTest, ValidateSlotBandsLargerThanSuperframe) {
    // One hop: 3 * 2 sync and discovery slots, 120 control slots and 240
    // data slots need 366 slots
    config_.setMaxHops(1);
    config_.setMaxNetworkNodes(120);
    config_.setDefaultDataSlots(2);
    config_.setMaxDataSlots(240);
    EXPECT_EQ(config_.Validate(), "");

    SlotConfig slots = config_.getSlotConfig();
    slots.max_superframe_slots = 255;
    config_.setSlotConfig(slots);
    EXPECT_FALSE(config_.IsValid());
    EXPECT_EQ(config_.Validate(),
              "Slot parameters need more slots than the largest superframe");
}

TEST_F(LoRaMeshConfigTest, ValidateSlotBandsLargerThanDefaultSuperframe) {
    // One hop: 3 * 2 sync and discovery slots, 255 control slots and 255
    // data slots need 516 slots
    config_.setMaxHops(1);
    config_.setMaxNetworkNodes(255);
    config_.setDefaultDataSlots(2);
    config_.setMaxDataSlots(255);
    EXPECT_FALSE(config_.IsValid());
    EXPECT_EQ(config_.Validate(),
              "Slot parameters need more slots than the largest superframe");
}

TEST_F(LoRaMeshConfigTest, ValidateBoundarySlotBandsFillSuperframe) {
    // 3 * (15 + 1) sync and discovery slots, 69 control and 138 data slots
    // fill a superframe of 255 slots
    SlotConfig slots = config_.getSlotConfig();
    slots.max_superframe_slots = 255;
    config_.setSlotConfig(slots);
    config_.setMaxHops(15);
    config_.setMaxNetworkNodes(69);
    config_.setDefaultDataSlots(2);
    config_.setMaxDataSlots(138);
    EXPECT_EQ(config_.Validate(), "");

    config_.setMaxDataSlots(139);
    config_.setMaxNetworkNodes(70);
    EXPECT_EQ(config_.Validate(),
              "Slot parameters need more slots than the largest superframe");
}

TEST_F(LoRaMeshConfigTest, ValidateBoundarySlotBandsFillDefaultSuperframe) {
    // 3 * (15 + 1) sync and discovery slots, 209 control and 255 data slots
    // fill the default superframe limit of 512 slots
    config_.setMaxHops(15);
    config_.setMaxNetworkNodes(209);
    config_.setDefaultDataSlots(2);
    config_.setMaxDataSlots(255);
    EXPECT_EQ(config_.Validate(), "");

    config_.setMaxNetworkNodes(210);
    EXPECT_EQ(config_.Validate(),
              "Slot parameters need more slots than the largest superframe");
}

TEST_F(LoRaMeshConfigTest, ValidateSlotBandsCountDiscoverySlotsPerHop) {
    // 15 hops, 209 control and 255 data slots fill 512 slots with two
    // discovery slots per hop layer; a third one per layer does not fit
    config_.setMaxHops(15);
    config_.setMaxNetworkNodes(209);
    config_.setDefaultDataSlots(2);
    config_.setMaxDataSlots(255);
    SlotConfig slots = config_.getSlotConfig();
    slots.discovery_slots_per_hop = 3;
    config_.setSlotConfig(slots);
    EXPECT_EQ(config_.Validate(),
              "Slot parameters need more slots than the largest superframe");
}

TEST_F(LoRaMeshConfigTest, ValidateDefaultSlotParametersFitAtAnyHopLimit) {
    LoRaMeshProtocolConfig config;
    config.setMaxHops(LoRaMeshProtocolConfig::kMaxHopsLimit);
    EXPECT_EQ(config.Validate(), "");
}

// ---- LoRaMeshProtocolConfig power callbacks ----

TEST_F(LoRaMeshConfigTest, PrepareSleepCallbackNullByDefault) {
    LoRaMeshProtocolConfig cfg;
    EXPECT_FALSE(cfg.getPrepareSleepCallback());
}

TEST_F(LoRaMeshConfigTest, WakeUpCallbackNullByDefault) {
    LoRaMeshProtocolConfig cfg;
    EXPECT_FALSE(cfg.getWakeUpCallback());
}

TEST_F(LoRaMeshConfigTest, SetPrepareSleepCallback) {
    bool called = false;
    config_.setPrepareSleepCallback([&called](const power::SleepContext&) {
        called = true;
        return power::SleepResult{true};
    });
    ASSERT_TRUE(config_.getPrepareSleepCallback());
    power::SleepContext ctx{power::PowerState::LIGHT_SLEEP, 1000, 0, false};
    auto result = config_.getPrepareSleepCallback()(ctx);
    EXPECT_TRUE(called);
    EXPECT_TRUE(result.allow_sleep);
}

TEST_F(LoRaMeshConfigTest, SetWakeUpCallback) {
    bool called = false;
    config_.setWakeUpCallback([&called](power::PowerState) { called = true; });
    ASSERT_TRUE(config_.getWakeUpCallback());
    config_.getWakeUpCallback()(power::PowerState::LIGHT_SLEEP);
    EXPECT_TRUE(called);
}

TEST_F(LoRaMeshConfigTest, SetPrepareSleepCallbackToNull) {
    config_.setPrepareSleepCallback(
        [](const power::SleepContext&) { return power::SleepResult{true}; });
    EXPECT_TRUE(config_.getPrepareSleepCallback());
    config_.setPrepareSleepCallback(nullptr);
    EXPECT_FALSE(config_.getPrepareSleepCallback());
}

TEST_F(LoRaMeshConfigTest, SetWakeUpCallbackToNull) {
    config_.setWakeUpCallback([](power::PowerState) {});
    EXPECT_TRUE(config_.getWakeUpCallback());
    config_.setWakeUpCallback(nullptr);
    EXPECT_FALSE(config_.getWakeUpCallback());
}

// ---- LoRaMeshProtocolConfig subslot configs ----

TEST_F(LoRaMeshConfigTest, GetSyncBeaconSubslotConfigDefault) {
    const auto& cfg = config_.getSyncBeaconSubslotConfig();
    EXPECT_EQ(cfg.num_subslots, 5u);
    EXPECT_EQ(cfg.strategy,
              types::protocols::lora_mesh::SubslotAssignment::ADDRESS_HASH);
}

TEST_F(LoRaMeshConfigTest, SetSyncBeaconSubslotConfig) {
    types::protocols::lora_mesh::SubslotConfig new_cfg{
        3, 20, types::protocols::lora_mesh::SubslotAssignment::ADDRESS_MODULO};
    config_.setSyncBeaconSubslotConfig(new_cfg);
    const auto& result = config_.getSyncBeaconSubslotConfig();
    EXPECT_EQ(result.num_subslots, 3u);
    EXPECT_EQ(result.guard_time_ms, 20u);
    EXPECT_EQ(result.strategy,
              types::protocols::lora_mesh::SubslotAssignment::ADDRESS_MODULO);
}

TEST_F(LoRaMeshConfigTest, SubslotConfigDefaultsToAddressHash) {
    types::protocols::lora_mesh::SubslotConfig cfg;
    EXPECT_EQ(cfg.strategy,
              types::protocols::lora_mesh::SubslotAssignment::ADDRESS_HASH);
}

TEST_F(LoRaMeshConfigTest, GetDiscoverySubslotConfigDefault) {
    const auto& cfg = config_.getDiscoverySubslotConfig();
    EXPECT_EQ(cfg.num_subslots, 5u);
    EXPECT_EQ(cfg.strategy,
              types::protocols::lora_mesh::SubslotAssignment::RANDOM);
}

TEST_F(LoRaMeshConfigTest, SetDiscoverySubslotConfig) {
    types::protocols::lora_mesh::SubslotConfig new_cfg{
        4, 15, types::protocols::lora_mesh::SubslotAssignment::ADDRESS_MODULO};
    config_.setDiscoverySubslotConfig(new_cfg);
    const auto& result = config_.getDiscoverySubslotConfig();
    EXPECT_EQ(result.num_subslots, 4u);
    EXPECT_EQ(result.guard_time_ms, 15u);
    EXPECT_EQ(result.strategy,
              types::protocols::lora_mesh::SubslotAssignment::ADDRESS_MODULO);
}

// ---- ProtocolConfig wrapper additional coverage ----

TEST_F(ProtocolConfigWrapperTest, CopyConstructorOtherTypeKeepsTheType) {
    ProtocolConfig original(std::make_unique<CustomProtocolConfig>());

    ProtocolConfig copy(original);
    EXPECT_EQ(copy.getProtocolType(), protocols::ProtocolType::kCustomProtocol);
    EXPECT_EQ(copy.tryGetLoRaMeshConfig(), nullptr);
}

TEST_F(ProtocolConfigWrapperTest, CopyAssignmentOtherTypeKeepsTheType) {
    ProtocolConfig original(std::make_unique<CustomProtocolConfig>());

    ProtocolConfig assigned;
    assigned = original;
    EXPECT_EQ(assigned.getProtocolType(),
              protocols::ProtocolType::kCustomProtocol);
    EXPECT_EQ(assigned.tryGetLoRaMeshConfig(), nullptr);
}

TEST_F(ProtocolConfigWrapperTest, CopyConstructorLoRaMesh) {
    LoRaMeshProtocolConfig lora_cfg(0x1001);
    lora_cfg.setMaxHops(12);
    ProtocolConfig original;
    original.setLoRaMeshConfig(lora_cfg);

    ProtocolConfig copy(original);
    EXPECT_EQ(copy.getProtocolType(), protocols::ProtocolType::kLoraMesh);
    EXPECT_EQ(copy.getLoRaMeshConfig().getMaxHops(), 12u);
}

TEST_F(ProtocolConfigWrapperTest, CopyAssignmentLoRaMesh) {
    LoRaMeshProtocolConfig lora_cfg(0x2002);
    lora_cfg.setMaxHops(7);
    ProtocolConfig original;
    original.setLoRaMeshConfig(lora_cfg);

    ProtocolConfig assigned;
    assigned = original;
    EXPECT_EQ(assigned.getProtocolType(), protocols::ProtocolType::kLoraMesh);
    EXPECT_EQ(assigned.getLoRaMeshConfig().getMaxHops(), 7u);
}

TEST_F(ProtocolConfigWrapperTest, CopyAssignmentSelf) {
    ProtocolConfig cfg = ProtocolConfig::CreateDefault();
    cfg.setNodeAddress(0xABCD);
    // Self-assignment should be a no-op
    cfg = cfg;
    EXPECT_EQ(cfg.getNodeAddress(), 0xABCDu);
}

TEST_F(ProtocolConfigWrapperTest, MoveConstructor) {
    LoRaMeshProtocolConfig lora_cfg(0x9999);
    lora_cfg.setMaxHops(6);
    ProtocolConfig original;
    original.setLoRaMeshConfig(lora_cfg);

    ProtocolConfig moved(std::move(original));
    EXPECT_EQ(moved.getProtocolType(), protocols::ProtocolType::kLoraMesh);
    EXPECT_EQ(moved.getLoRaMeshConfig().getMaxHops(), 6u);
}

TEST_F(ProtocolConfigWrapperTest, MoveAssignment) {
    LoRaMeshProtocolConfig lora_cfg(0x3003);
    lora_cfg.setMaxHops(9);
    ProtocolConfig original;
    original.setLoRaMeshConfig(lora_cfg);

    ProtocolConfig moved;
    moved = std::move(original);
    EXPECT_EQ(moved.getProtocolType(), protocols::ProtocolType::kLoraMesh);
    EXPECT_EQ(moved.getLoRaMeshConfig().getMaxHops(), 9u);
}

TEST_F(ProtocolConfigWrapperTest, MoveAssignmentSelf) {
    ProtocolConfig cfg;
    cfg.setNodeAddress(0x1111);
    // Self-move-assignment should be safe (branch not taken)
    cfg = std::move(cfg);
    // After self-move, just verify it doesn't crash; state may be unspecified
    // but the object should remain in a valid (if unspecified) state.
}

TEST_F(ProtocolConfigWrapperTest, ConstructFromUniquePtrLoRaMesh) {
    auto lora_cfg = std::make_unique<LoRaMeshProtocolConfig>(0xBBBB);
    lora_cfg->setMaxHops(11);
    ProtocolConfig cfg(std::move(lora_cfg));
    EXPECT_EQ(cfg.getProtocolType(), protocols::ProtocolType::kLoraMesh);
    EXPECT_EQ(cfg.getLoRaMeshConfig().getMaxHops(), 11u);
}

TEST_F(ProtocolConfigWrapperTest, GetLoRaMeshConfigForAnotherType) {
    ProtocolConfig cfg(std::make_unique<CustomProtocolConfig>());
    EXPECT_EQ(cfg.tryGetLoRaMeshConfig(), nullptr);

    // The reference form gives a default LoRaMesh configuration
    const LoRaMeshProtocolConfig defaults;
    const LoRaMeshProtocolConfig& fallback = cfg.getLoRaMeshConfig();
    EXPECT_EQ(fallback.getMaxHops(), defaults.getMaxHops());
    EXPECT_EQ(fallback.getNodeAddress(), defaults.getNodeAddress());
}

TEST_F(ProtocolConfigWrapperTest, ValidateReturnsEmptyForDefault) {
    ProtocolConfig cfg = ProtocolConfig::CreateDefault();
    EXPECT_EQ(cfg.Validate(), "");
}

TEST_F(ProtocolConfigWrapperTest, ValidateReturnsEmptyForValidLoRaMesh) {
    LoRaMeshProtocolConfig lora_cfg(0x1001, 60000, 180000, 5, 255, 1, 30000, 50,
                                    50);
    ProtocolConfig cfg;
    cfg.setLoRaMeshConfig(lora_cfg);
    EXPECT_EQ(cfg.Validate(), "");
}

TEST_F(ProtocolConfigWrapperTest, ValidateReturnsErrorForInvalidLoRaMesh) {
    LoRaMeshProtocolConfig lora_cfg;
    lora_cfg.setHelloInterval(4000);  // too short
    lora_cfg.setRouteTimeout(180000);
    ProtocolConfig cfg;
    cfg.setLoRaMeshConfig(lora_cfg);
    EXPECT_FALSE(cfg.IsValid());
    EXPECT_NE(cfg.Validate(), "");
}

TEST_F(LoRaMeshConfigTest, DeepSleepPolicyValidatesWithoutAStoreYet) {
    // Builder steps validate one by one: the store may be set afterwards
    LoRaMeshProtocolConfig config;
    power::DeepSleepPolicy policy;
    policy.enabled = true;
    config.setDeepSleepPolicy(policy);
    EXPECT_EQ(config.Validate(), "");
}

TEST_F(LoRaMeshConfigTest, DeepSleepPolicyAcceptsLongApplicationStartUp) {
    LoRaMeshProtocolConfig config;
    power::DeepSleepPolicy policy;
    policy.enabled = true;
    policy.boot_time_ms = 60000;
    config.setDeepSleepPolicy(policy);
    EXPECT_EQ(config.Validate(), "");

    policy.boot_time_ms = 60001;
    config.setDeepSleepPolicy(policy);
    EXPECT_NE(config.Validate(), "");
}

TEST_F(LoRaMeshConfigTest, NetworkManagerNeverDeepSleeps) {
    LoRaMeshProtocolConfig config;
    config.setNodeRole(NodeRole::NETWORK_MANAGER);
    power::DeepSleepPolicy policy;
    policy.enabled = true;
    config.setDeepSleepPolicy(policy);
    EXPECT_NE(config.Validate(), "");
}

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE
/**
 * @brief Rule B7 at the configuration. With a network key the guard time
 * must be 50 ms or more, and the error says why. Without a key the shorter
 * guard times stay valid. Lean: not modelled.
 */
TEST_F(LoRaMeshConfigTest, AuthenticatedModeNeedsAGuardTimeOfFiftyMs) {
    const security::Key128 key = {0x01, 0x02, 0x03, 0x04};
    EXPECT_EQ(security::kMinGuardTimeMs, 50u);
    EXPECT_EQ(LoRaMeshProtocolConfig().getGuardTime(), 50u);

    LoRaMeshProtocolConfig plain;
    plain.setGuardTime(10);
    EXPECT_EQ(plain.Validate(), "");

    LoRaMeshProtocolConfig keyed;
    keyed.setNetworkKey(key);
    EXPECT_EQ(keyed.Validate(), "");
    keyed.setGuardTime(49);
    const std::string error = keyed.Validate();
    EXPECT_NE(error.find("guard time of at least 50 ms"), std::string::npos)
        << error;
    EXPECT_NE(error.find("join again"), std::string::npos) << error;
    keyed.setGuardTime(50);
    EXPECT_EQ(keyed.Validate(), "");
    // The key bytes may be gone, the node is still one of the mode
    keyed.setGuardTime(49);
    keyed.clearNetworkKey();
    EXPECT_NE(keyed.Validate(), "");
}

/**
 * @brief Without a build flag the latency of a frame is the one the radio
 * gives for its modulation, taken off at the receiver. No fixed number is
 * in force. Lean: not modelled.
 */
TEST_F(LoRaMeshConfigTest, LatencyComesFromTheRadioByDefault) {
    EXPECT_EQ(protocols::lora_mesh::kTxStartLatencyCompMs, 0u);
    EXPECT_FALSE(protocols::lora_mesh::kRxReportLatencyIsFixed);
}

/**
 * @brief Rule B7 at the configuration. The timing budget of the
 * authenticated mode lasts 500,000 / ppm slot times. A node that sleeps on a
 * clock that uses the budget up in fewer than 16 of the largest superframes
 * is refused, with the reason and the largest error that is accepted. The
 * condition comes from the numbers: deep sleep, light sleep and a node that
 * never sleeps follow the same rule.
 */
TEST_F(LoRaMeshConfigTest,
       AuthenticatedModeNeedsASleepClockThatKeepsTheBudget) {
    const security::Key128 key = {0x01, 0x02, 0x03, 0x04};
    LoRaMeshProtocolConfig config;
    config.setNetworkKey(key);
    // 512 slots: 500,000 / (16 * 512) = 61 ppm against the manager, whose
    // crystal takes 20 of them
    ASSERT_EQ(config.getSlotConfig().max_superframe_slots, 512);
    EXPECT_EQ(config.MaxSleepClockPpmForAuthenticatedMode(), 41u);
    // A node that never sleeps runs on its crystal
    EXPECT_EQ(config.Validate(), "");

    // Deep sleep on the default sleep clock of 10,000 ppm
    power::DeepSleepPolicy policy;
    policy.enabled = true;
    config.setDeepSleepPolicy(policy);
    const std::string refused = config.Validate();
    EXPECT_NE(refused.find("at most 41 ppm"), std::string::npos) << refused;
    EXPECT_NE(refused.find("join again every few superframes"),
              std::string::npos)
        << refused;
    // The text says what to set, and nothing about later versions
    EXPECT_EQ(refused.find("planned"), std::string::npos) << refused;

    // Both figures of the policy count: the calibrated one is used once
    // the clock is calibrated
    policy.clock_drift_ppm = 41;
    config.setDeepSleepPolicy(policy);
    EXPECT_NE(config.Validate(), "");
    policy.calibrated_drift_ppm = 41;
    config.setDeepSleepPolicy(policy);
    EXPECT_EQ(config.Validate(), "");
    policy.clock_drift_ppm = 42;
    config.setDeepSleepPolicy(policy);
    EXPECT_NE(config.Validate(), "");

    // A smaller largest superframe leaves room for a worse clock
    SlotConfig slots = config.getSlotConfig();
    slots.max_superframe_slots = 64;
    config.setSlotConfig(slots);
    config.setMaxNetworkNodes(8);
    config.setMaxHops(3);
    EXPECT_EQ(config.MaxSleepClockPpmForAuthenticatedMode(), 468u);
    policy.clock_drift_ppm = 468;
    policy.calibrated_drift_ppm = 468;
    config.setDeepSleepPolicy(policy);
    EXPECT_EQ(config.Validate(), "");

    // Light sleep is timed by the same clock
    LoRaMeshProtocolConfig light;
    light.setNetworkKey(key);
    light.setPrepareSleepCallback(
        [](const power::SleepContext&) { return power::SleepResult{true}; });
    EXPECT_NE(light.Validate().find("at most 41 ppm"), std::string::npos)
        << light.Validate();
    power::DeepSleepPolicy crystal;
    crystal.clock_drift_ppm = 20;
    crystal.calibrated_drift_ppm = 20;
    light.setDeepSleepPolicy(crystal);
    EXPECT_EQ(light.Validate(), "");

    // With the mode off the same policies are valid
    LoRaMeshProtocolConfig plain;
    power::DeepSleepPolicy plain_policy;
    plain_policy.enabled = true;
    plain.setDeepSleepPolicy(plain_policy);
    EXPECT_EQ(plain.Validate(), "");
}
#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE

/**
 * @brief Two slot configurations that differ in any one member are not equal.
 *
 * The structured binding names every member of SlotConfig, so this test stops
 * compiling when a member is added. The new member then gets its name here,
 * its line below and its comparison in SlotConfig::operator==.
 */
TEST_F(LoRaMeshConfigTest, MessagePoolIsOnUnlessTurnedOff) {
    LoRaMeshProtocolConfig config;
    EXPECT_TRUE(config.getMessagePoolEnabled());
    EXPECT_EQ(config.getMessagePoolBlocks(), 0u);

    config.setMessagePoolEnabled(false);
    EXPECT_FALSE(config.getMessagePoolEnabled());
}

TEST_F(LoRaMeshConfigTest, TransmitModeSetters) {
    LoRaMeshProtocolConfig config;
    // The radio decides unless a mode is forced
    EXPECT_EQ(config.getTransmitMode(), TransmitMode::kAuto);

    config.setInterruptDrivenTransmit(true);
    EXPECT_EQ(config.getTransmitMode(), TransmitMode::kInterruptDriven);
    config.setTransmitModeAuto();
    EXPECT_EQ(config.getTransmitMode(), TransmitMode::kAuto);
    config.setInterruptDrivenTransmit(false);
    EXPECT_EQ(config.getTransmitMode(), TransmitMode::kBlocking);
}

TEST(SlotConfigTest, EqualityComparesEveryMember) {
    const SlotConfig base;
    SlotConfig probe;
    auto& [default_data_slots, max_data_slots, max_network_nodes,
           discovery_slots_per_hop, churn_margin_slots, target_duty_cycle,
           min_sleep_fraction, min_superframe_slots, max_superframe_slots,
           data_band_order] = probe;
    EXPECT_TRUE(probe == base);

    default_data_slots = static_cast<uint8_t>(base.default_data_slots + 1);
    EXPECT_FALSE(probe == base) << "default_data_slots";
    probe = base;

    max_data_slots = static_cast<uint8_t>(base.max_data_slots + 1);
    EXPECT_FALSE(probe == base) << "max_data_slots";
    probe = base;

    max_network_nodes = static_cast<uint8_t>(base.max_network_nodes + 1);
    EXPECT_FALSE(probe == base) << "max_network_nodes";
    probe = base;

    discovery_slots_per_hop =
        static_cast<uint8_t>(base.discovery_slots_per_hop + 1);
    EXPECT_FALSE(probe == base) << "discovery_slots_per_hop";
    probe = base;

    churn_margin_slots = static_cast<uint8_t>(base.churn_margin_slots + 1);
    EXPECT_FALSE(probe == base) << "churn_margin_slots";
    probe = base;

    target_duty_cycle = base.target_duty_cycle * 2.0F;
    EXPECT_FALSE(probe == base) << "target_duty_cycle";
    probe = base;

    min_sleep_fraction = base.min_sleep_fraction / 2.0F;
    EXPECT_FALSE(probe == base) << "min_sleep_fraction";
    probe = base;

    min_superframe_slots =
        static_cast<SlotCount>(base.min_superframe_slots + 1);
    EXPECT_FALSE(probe == base) << "min_superframe_slots";
    probe = base;

    max_superframe_slots =
        static_cast<SlotCount>(base.max_superframe_slots - 1);
    EXPECT_FALSE(probe == base) << "max_superframe_slots";
    probe = base;

    data_band_order = DataBandOrder::INTERLEAVED;
    EXPECT_FALSE(probe == base) << "data_band_order";
    probe = base;

    EXPECT_TRUE(probe == base);
}

}  // namespace test
}  // namespace loramesher