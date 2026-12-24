/**
 * @file authenticated_mode_switch_test.cpp
 * @brief Behaviour of the library with LORAMESHER_ENABLE_AUTHENTICATED_MODE
 * at 0 and at 1
 *
 * The environment test_native_no_authenticated_mode builds the whole library
 * with the switch at 0. Every other test environment sets the switch to 1.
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

#if !LORAMESHER_ENABLE_AUTHENTICATED_MODE
namespace {
constexpr AddressType kNodeAddress = 0x1001;
}  // namespace
#endif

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
 * The configuration of this build never reports the mode. The functions
 * that take a network key, setNetworkKey() and withNetworkKey(), do not
 * compile here, so no node can be asked for a protection it does not have.
 */
TEST_F(AuthenticatedModeSwitchTest, ConfigurationNeverReportsTheMode) {
    LoRaMeshProtocolConfig config(kNodeAddress);
    EXPECT_FALSE(config.hasNetworkKey());
    EXPECT_EQ(config.getSecurityMode(), security::SecurityMode::kDisabled);
    EXPECT_EQ(config.Validate(), "");
}

/**
 * A plain node is not touched by the switch: it configures, reports the
 * mode as off and seals nothing.
 */
TEST_F(AuthenticatedModeSwitchTest, PlainNodeConfigures) {
    auto protocol = std::make_unique<protocols::LoRaMeshProtocol>();
    ASSERT_TRUE(protocol->Init(hardware_manager_, kNodeAddress));
    LoRaMeshProtocolConfig config(kNodeAddress);

    Result result = protocol->Configure(config);
    EXPECT_TRUE(result) << result.GetErrorMessage();
    EXPECT_EQ(protocol->GetSecurityMode(), security::SecurityMode::kDisabled);
    EXPECT_EQ(protocol->GetSecurityStats().tx_sealed, 0u);
}

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE

}  // namespace test
}  // namespace loramesher
