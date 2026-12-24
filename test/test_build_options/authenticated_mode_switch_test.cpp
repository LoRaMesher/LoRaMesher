/**
 * @file authenticated_mode_switch_test.cpp
 * @brief Behaviour of the library with LORAMESHER_ENABLE_AUTHENTICATED_MODE
 * at 0 and at 1
 *
 * The environment test_native_no_authenticated_mode builds the whole library
 * with the switch at 0 and runs this suite. Every other test environment
 * sets the switch to 1.
 */

#include <gtest/gtest.h>

#include <memory>

#include "hardware/hardware_manager.hpp"
#include "loramesher.hpp"
#include "os/os_port.hpp"
#include "protocols/lora_mesh_protocol.hpp"
#include "protocols/protocol_manager.hpp"
#include "security/build_options.hpp"
#include "security/security_events.hpp"
#include "types/configurations/protocol_configuration.hpp"
#include "types/error_codes/loramesher_error_codes.hpp"

namespace loramesher {
namespace test {

namespace {
constexpr AddressType kNodeAddress = 0x1001;
constexpr security::Key128 kKey = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05,
                                   0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B,
                                   0x0C, 0x0D, 0x0E, 0x0F};
}  // namespace

class AuthenticatedModeSwitchTest : public ::testing::Test {
   protected:
    void SetUp() override {
        pin_config_.setNss(10);
        pin_config_.setDio0(11);
        pin_config_.setReset(12);
        pin_config_.setDio1(13);

        hardware_manager_ = std::make_shared<hardware::HardwareManager>(
            pin_config_, radio_config_);
        ASSERT_TRUE(hardware_manager_->Initialize());
    }

    void TearDown() override { hardware_manager_.reset(); }

    PinConfig pin_config_;
    RadioConfig radio_config_;
    std::shared_ptr<hardware::HardwareManager> hardware_manager_;
};

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE

TEST_F(AuthenticatedModeSwitchTest, BuildContainsTheMode) {
    EXPECT_TRUE(security::kAuthenticatedModeBuilt);
}

#else  // LORAMESHER_ENABLE_AUTHENTICATED_MODE

TEST_F(AuthenticatedModeSwitchTest, BuildDoesNotContainTheMode) {
    EXPECT_FALSE(security::kAuthenticatedModeBuilt);
}

/**
 * A protocol that is asked for the mode refuses its configuration with an
 * error of its own, and holds no key afterwards.
 */
TEST_F(AuthenticatedModeSwitchTest, ProtocolRefusesTheMode) {
    auto protocol = std::make_unique<protocols::LoRaMeshProtocol>();
    ASSERT_TRUE(protocol->Init(hardware_manager_, kNodeAddress));
    LoRaMeshProtocolConfig config(kNodeAddress);
    config.setSecurityMode(security::SecurityMode::kAuthenticated);
    config.setNetworkKey(kKey);

    Result result = protocol->Configure(config);
    EXPECT_FALSE(result);
    EXPECT_EQ(result.getErrorCode(), LoraMesherErrorCode::kSecurityNotBuilt);
    EXPECT_EQ(protocol->GetSecurityMode(), security::SecurityMode::kDisabled);
}

/**
 * The mode without a key is refused for the same reason: the build comes
 * first.
 */
TEST_F(AuthenticatedModeSwitchTest, ProtocolRefusesTheModeWithoutAKey) {
    auto protocol = std::make_unique<protocols::LoRaMeshProtocol>();
    ASSERT_TRUE(protocol->Init(hardware_manager_, kNodeAddress));
    LoRaMeshProtocolConfig config(kNodeAddress);
    config.setSecurityMode(security::SecurityMode::kAuthenticated);

    Result result = protocol->Configure(config);
    EXPECT_EQ(result.getErrorCode(), LoraMesherErrorCode::kSecurityNotBuilt);
}

/**
 * The protocol manager creates no protocol and keeps the reason.
 */
TEST_F(AuthenticatedModeSwitchTest, ManagerCreatesNoProtocol) {
    auto manager = protocols::ProtocolManager::Create();
    ASSERT_NE(manager, nullptr);
    LoRaMeshProtocolConfig mesh_config(kNodeAddress);
    mesh_config.setSecurityMode(security::SecurityMode::kAuthenticated);
    mesh_config.setNetworkKey(kKey);
    ProtocolConfig config;
    config.setLoRaMeshConfig(mesh_config);

    auto protocol =
        manager->CreateProtocolWithConfig(config, hardware_manager_);
    EXPECT_EQ(protocol, nullptr);
    EXPECT_EQ(manager->GetLastError().getErrorCode(),
              LoraMesherErrorCode::kSecurityNotBuilt);
    manager->StopAllProtocols();
}

/**
 * A node built with a network key does not start, and Start() reports the
 * missing mode. It never runs without the protection it was asked for.
 */
TEST_F(AuthenticatedModeSwitchTest, NodeWithANetworkKeyDoesNotStart) {
    LoRaMeshProtocolConfig mesh_config;
    mesh_config.setNodeAddress(kNodeAddress);
    RadioConfig radio_config;
    radio_config.setRadioType(RadioType::kSx1276);
    auto mesher = LoraMesher::Builder()
                      .withRadioConfig(radio_config)
                      .withPinConfig(pin_config_)
                      .withLoRaMeshProtocol(mesh_config)
                      .withNetworkKey(kKey)
                      .Build();
    ASSERT_NE(mesher, nullptr);

    Result result = mesher->Start();
    EXPECT_FALSE(result);
    EXPECT_EQ(result.getErrorCode(), LoraMesherErrorCode::kSecurityNotBuilt);
    mesher->Stop();
}

/**
 * A plain node is not touched by the switch: it configures, also with the
 * versioned beacon, reports the mode as off and keeps its payload size.
 */
TEST_F(AuthenticatedModeSwitchTest, PlainNodeConfiguresWithTheVersionedBeacon) {
    auto protocol = std::make_unique<protocols::LoRaMeshProtocol>();
    ASSERT_TRUE(protocol->Init(hardware_manager_, kNodeAddress));
    LoRaMeshProtocolConfig config(kNodeAddress);
    config.setVersionedBeacon(true);

    Result result = protocol->Configure(config);
    EXPECT_TRUE(result) << result.GetErrorMessage();
    EXPECT_EQ(protocol->GetSecurityMode(), security::SecurityMode::kDisabled);
    EXPECT_EQ(protocol->GetSecurityStats().tx_sealed, 0u);
}

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE

}  // namespace test
}  // namespace loramesher
