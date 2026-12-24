/**
 * @file protocol_manager_test.cpp
 * @brief Unit tests for ProtocolManager class
 */

#include <gtest/gtest.h>
#include <memory>

#include "hardware/hardware_manager.hpp"
#include "mocks/mock_radio_test_helpers.hpp"
#include "os/os_port.hpp"
#include "protocols/lora_mesh_protocol.hpp"
#include "protocols/protocol_manager.hpp"
#include "security/build_options.hpp"
#include "security/security_events.hpp"
#include "types/configurations/protocol_configuration.hpp"

namespace loramesher {
namespace protocols {
namespace test {

// ---------------------------------------------------------------------------
// Minimal IHardwareManager that always fails Initialize()
// ---------------------------------------------------------------------------

class FailingHardwareManager : public hardware::IHardwareManager {
   public:
    Result Initialize() override {
        return Result(LoraMesherErrorCode::kHardwareError,
                      "Simulated hardware init failure");
    }

    Result Start() override { return Result::Success(); }

    Result Stop() override { return Result::Success(); }

    Result setActionReceive(EventCallback /*cb*/) override {
        return Result::Success();
    }

    Result SendMessage(const BaseMessage& /*message*/) override {
        return Result::Success();
    }

    uint32_t getTimeOnAir(uint8_t /*length*/) override { return 10; }

    Result setState(radio::RadioState /*state*/) override {
        return Result::Success();
    }

    hal::IHal* getHal() override { return nullptr; }

    void SetLocalAddress(AddressType /*address*/) override {}
};

// ---------------------------------------------------------------------------
// Protocol configuration of a type the manager has no protocol for
// ---------------------------------------------------------------------------

class CustomProtocolConfig : public BaseProtocolConfig {
   public:
    ProtocolType getProtocolType() const override {
        return ProtocolType::kCustomProtocol;
    }
};

class ProtocolManagerTest : public ::testing::Test {
   protected:
    static constexpr AddressType kNodeAddress = 0x1234;

    void SetUp() override {
        pin_config_.setNss(10);
        pin_config_.setDio0(11);
        pin_config_.setReset(12);
        pin_config_.setDio1(13);

        hardware_manager_ = std::make_shared<hardware::HardwareManager>(
            pin_config_, radio_config_);
        ASSERT_TRUE(hardware_manager_->Initialize());

        manager_ = ProtocolManager::Create();
        ASSERT_NE(manager_, nullptr);
    }

    void TearDown() override {
        if (manager_) {
            manager_->StopAllProtocols();
            manager_.reset();
        }
        hardware_manager_.reset();
    }

    PinConfig pin_config_;
    RadioConfig radio_config_;
    std::shared_ptr<hardware::HardwareManager> hardware_manager_;
    std::unique_ptr<ProtocolManager> manager_;
};

// ---- Factory ----

TEST_F(ProtocolManagerTest, CreateReturnsNonNull) {
    EXPECT_NE(manager_, nullptr);
}

// ---- GetProtocol on empty manager ----

TEST_F(ProtocolManagerTest, GetProtocolEmptyReturnsNull) {
    EXPECT_EQ(manager_->GetProtocol(ProtocolType::kLoraMesh), nullptr);
}

// ---- ConfigureProtocol on non-existing ----

TEST_F(ProtocolManagerTest, ConfigureNonExistingProtocolFails) {
    LoRaMeshProtocolConfig lm_cfg;
    ProtocolConfig cfg;
    cfg.setLoRaMeshConfig(lm_cfg);

    Result result = manager_->ConfigureProtocol(ProtocolType::kLoraMesh, cfg);
    EXPECT_FALSE(result);
    EXPECT_EQ(result.getErrorCode(), LoraMesherErrorCode::kInvalidState);
}

// ---- GetProtocolAs on empty manager ----

TEST_F(ProtocolManagerTest, GetProtocolAsBeforeCreate) {
    // Protocol not created → nullptr
    auto lm =
        manager_->GetProtocolAs<LoRaMeshProtocol>(ProtocolType::kLoraMesh);
    EXPECT_EQ(lm, nullptr);
}

// ---- StopAllProtocols / StartAllProtocols ----

TEST_F(ProtocolManagerTest, StopAllProtocolsEmpty) {
    Result result = manager_->StopAllProtocols();
    EXPECT_TRUE(result);
}

TEST_F(ProtocolManagerTest, StopAllProtocolsWithLoraMesh) {
    manager_->CreateProtocol(ProtocolType::kLoraMesh, hardware_manager_,
                             kNodeAddress);
    Result result = manager_->StopAllProtocols();
    EXPECT_TRUE(result) << result.GetErrorMessage();
}

TEST_F(ProtocolManagerTest, StartAllProtocolsEmpty) {
    Result result = manager_->StartAllProtocols();
    EXPECT_TRUE(result);
}

// ---- InitAllProtocols ----

TEST_F(ProtocolManagerTest, InitAllProtocolsEmpty) {
    Result result = manager_->InitAllProtocols(hardware_manager_, kNodeAddress);
    EXPECT_TRUE(result);
}

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE
/**
 * A LoRaMesh protocol with a network key and no store for the record of
 * the mode is not created, and the reason is kept.
 */
TEST_F(ProtocolManagerTest, LoraMeshInAuthenticatedModeNeedsAStore) {
    LoRaMeshProtocolConfig lm_cfg(kNodeAddress);
    lm_cfg.setNetworkKey(security::Key128{0x01, 0x02, 0x03, 0x04});
    ProtocolConfig cfg;
    cfg.setLoRaMeshConfig(lm_cfg);

    EXPECT_TRUE(manager_->GetLastError());
    auto protocol = manager_->CreateProtocolWithConfig(cfg, hardware_manager_);
    EXPECT_EQ(protocol, nullptr);
    EXPECT_EQ(manager_->GetLastError().getErrorCode(),
              LoraMesherErrorCode::kSecurityNotConfigured);
}
#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE

// ---- CreateProtocol kLoraMesh ----

TEST_F(ProtocolManagerTest, CreateLoraMeshProtocol) {
    auto protocol = manager_->CreateProtocol(ProtocolType::kLoraMesh,
                                             hardware_manager_, kNodeAddress);
    ASSERT_NE(protocol, nullptr);
    EXPECT_EQ(protocol->GetProtocolType(), ProtocolType::kLoraMesh);
}

TEST_F(ProtocolManagerTest, CreateLoraMeshProtocolCached) {
    auto p1 = manager_->CreateProtocol(ProtocolType::kLoraMesh,
                                       hardware_manager_, kNodeAddress);
    auto p2 = manager_->CreateProtocol(ProtocolType::kLoraMesh,
                                       hardware_manager_, kNodeAddress);
    ASSERT_NE(p1, nullptr);
    ASSERT_NE(p2, nullptr);
    EXPECT_EQ(p1.get(), p2.get());
}

TEST_F(ProtocolManagerTest, GetLoraMeshProtocolAfterCreate) {
    manager_->CreateProtocol(ProtocolType::kLoraMesh, hardware_manager_,
                             kNodeAddress);
    auto protocol = manager_->GetProtocol(ProtocolType::kLoraMesh);
    EXPECT_NE(protocol, nullptr);
}

// ---- ConfigureProtocol kLoraMesh ----

TEST_F(ProtocolManagerTest, ConfigureLoraMeshAfterCreate) {
    manager_->CreateProtocol(ProtocolType::kLoraMesh, hardware_manager_,
                             kNodeAddress);

    LoRaMeshProtocolConfig lm_cfg(kNodeAddress);
    ProtocolConfig cfg;
    cfg.setLoRaMeshConfig(lm_cfg);

    Result result = manager_->ConfigureProtocol(ProtocolType::kLoraMesh, cfg);
    EXPECT_TRUE(result) << result.GetErrorMessage();
}

// ---- CreateProtocolWithConfig kLoraMesh ----

TEST_F(ProtocolManagerTest, CreateWithLoraMeshConfig) {
    LoRaMeshProtocolConfig lm_cfg(kNodeAddress);
    ProtocolConfig cfg;
    cfg.setLoRaMeshConfig(lm_cfg);

    auto protocol = manager_->CreateProtocolWithConfig(cfg, hardware_manager_);
    ASSERT_NE(protocol, nullptr);
    EXPECT_EQ(protocol->GetProtocolType(), ProtocolType::kLoraMesh);
}

TEST_F(ProtocolManagerTest, CreateWithLoraMeshConfigCached) {
    LoRaMeshProtocolConfig lm_cfg(kNodeAddress);
    ProtocolConfig cfg;
    cfg.setLoRaMeshConfig(lm_cfg);

    auto p1 = manager_->CreateProtocolWithConfig(cfg, hardware_manager_);
    auto p2 = manager_->CreateProtocolWithConfig(cfg, hardware_manager_);
    ASSERT_NE(p1, nullptr);
    EXPECT_EQ(p1.get(), p2.get());
}

// ---- StartAllProtocols with LoraMesh ----

TEST_F(ProtocolManagerTest, StartAllProtocolsWithLoraMesh) {
    manager_->CreateProtocol(ProtocolType::kLoraMesh, hardware_manager_,
                             kNodeAddress);
    Result result = manager_->StartAllProtocols();
    EXPECT_TRUE(result) << result.GetErrorMessage();
}

// ---- GetProtocolAs with LoraMesh ----

TEST_F(ProtocolManagerTest, GetLoraMeshProtocolAsSpecificType) {
    manager_->CreateProtocol(ProtocolType::kLoraMesh, hardware_manager_,
                             kNodeAddress);
    auto lm =
        manager_->GetProtocolAs<LoRaMeshProtocol>(ProtocolType::kLoraMesh);
    EXPECT_NE(lm, nullptr);
}

// ---- CreateProtocol with invalid/unknown type → default case → nullptr ----

TEST_F(ProtocolManagerTest, CreateProtocolInvalidTypeReturnsNull) {
    // Cast an out-of-range integer to ProtocolType to hit the default: branch
    auto protocol = manager_->CreateProtocol(static_cast<ProtocolType>(99),
                                             hardware_manager_, kNodeAddress);
    EXPECT_EQ(protocol, nullptr);
}

TEST_F(ProtocolManagerTest, CreateProtocolCustomTypeReturnsNull) {
    // kCustomProtocol has no implementation, so it falls through to default
    auto protocol = manager_->CreateProtocol(ProtocolType::kCustomProtocol,
                                             hardware_manager_, kNodeAddress);
    EXPECT_EQ(protocol, nullptr);
}

// ---- CreateProtocolWithConfig with invalid/unknown type → default → nullptr ----

TEST_F(ProtocolManagerTest, CreateProtocolWithConfigInvalidTypeReturnsNull) {
    // A configuration of a type the manager has no protocol for.
    ProtocolConfig custom_cfg(std::make_unique<CustomProtocolConfig>());
    auto bad_protocol =
        manager_->CreateProtocolWithConfig(custom_cfg, hardware_manager_);
    EXPECT_EQ(bad_protocol, nullptr);

    // After the failed creation the manager must still be usable.
    auto good_protocol = manager_->CreateProtocol(
        ProtocolType::kLoraMesh, hardware_manager_, kNodeAddress);
    EXPECT_NE(good_protocol, nullptr);
}

// ---- ConfigureProtocol for a type that is not registered → error ----

TEST_F(ProtocolManagerTest, ConfigureProtocolUnknownTypeReturnsError) {
    // No protocol of type kCustomProtocol can be registered, because
    // CreateProtocol returns nullptr for it.
    ProtocolConfig custom_cfg(std::make_unique<CustomProtocolConfig>());
    Result custom_result =
        manager_->ConfigureProtocol(ProtocolType::kCustomProtocol, custom_cfg);
    EXPECT_FALSE(custom_result);
    EXPECT_EQ(custom_result.getErrorCode(), LoraMesherErrorCode::kInvalidState);

    // Protocol not registered → kInvalidState
    LoRaMeshProtocolConfig lm_cfg(kNodeAddress);
    ProtocolConfig lm_config;
    lm_config.setLoRaMeshConfig(lm_cfg);

    Result result =
        manager_->ConfigureProtocol(ProtocolType::kLoraMesh, lm_config);
    EXPECT_FALSE(result);
    EXPECT_EQ(result.getErrorCode(), LoraMesherErrorCode::kInvalidState);
}

TEST_F(ProtocolManagerTest, ConfigureProtocolWrongConfigTypeReturnsError) {
    // Create a LoraMesh protocol, then try to configure it with a configuration
    // of another type. getLoRaMeshConfig() will throw std::bad_cast, which
    // ConfigureProtocol catches and returns kInvalidParameter.
    manager_->CreateProtocol(ProtocolType::kLoraMesh, hardware_manager_,
                             kNodeAddress);

    // Pass a ProtocolConfig of the custom type but call ConfigureProtocol with
    // kLoraMesh type so it tries to cast to LoRaMeshConfig and throws bad_cast.
    ProtocolConfig mismatch_cfg(std::make_unique<CustomProtocolConfig>());

    // ConfigureProtocol(kLoraMesh, ...) will call config.getLoRaMeshConfig()
    // which throws std::bad_cast because the inner config is not LoRaMesh.
    Result result =
        manager_->ConfigureProtocol(ProtocolType::kLoraMesh, mismatch_cfg);
    EXPECT_FALSE(result);
    EXPECT_EQ(result.getErrorCode(), LoraMesherErrorCode::kInvalidParameter);
}

// ---- GetProtocol returns nullptr for unknown type ----

TEST_F(ProtocolManagerTest, GetProtocolUnknownTypeReturnsNull) {
    auto p = manager_->GetProtocol(static_cast<ProtocolType>(99));
    EXPECT_EQ(p, nullptr);
}

// ---- InitAllProtocols with LoraMesh ----

TEST_F(ProtocolManagerTest, InitAllProtocolsWithLoraMesh) {
    manager_->CreateProtocol(ProtocolType::kLoraMesh, hardware_manager_,
                             kNodeAddress);
    Result result = manager_->InitAllProtocols(hardware_manager_, kNodeAddress);
    EXPECT_TRUE(result) << result.GetErrorMessage();
}

// ---- Init failure paths ----

TEST_F(ProtocolManagerTest, CreateProtocolLoraMeshInitFailure) {
    auto failing_hw = std::make_shared<FailingHardwareManager>();

    auto protocol = manager_->CreateProtocol(ProtocolType::kLoraMesh,
                                             failing_hw, kNodeAddress);
    EXPECT_EQ(protocol, nullptr);
}

TEST_F(ProtocolManagerTest, InitAllProtocolsWithFailingHardware) {
    // Create a LoraMesh protocol with working hardware so it gets stored
    manager_->CreateProtocol(ProtocolType::kLoraMesh, hardware_manager_,
                             kNodeAddress);

    // Re-initialize all protocols with hardware that fails Initialize()
    auto failing_hw = std::make_shared<FailingHardwareManager>();
    Result result = manager_->InitAllProtocols(failing_hw, kNodeAddress);

    // InitAllProtocols accumulates errors; at least one error expected
    EXPECT_FALSE(result);
}

}  // namespace test
}  // namespace protocols
}  // namespace loramesher
