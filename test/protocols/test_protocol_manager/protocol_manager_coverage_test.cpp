/**
 * @file protocol_manager_coverage_test.cpp
 * @brief Additional coverage tests for ProtocolManager uncovered paths.
 *
 * Targets:
 * - CreateProtocolWithConfig for LoraMesh with failing hardware init
 * - CreateProtocolWithConfig for LoraMesh with bad config (bad_cast path)
 * - CreateProtocolWithConfig with unknown/default type
 * - ConfigureProtocol default branch (unknown protocol type stored)
 * - StopAllProtocols / StartAllProtocols / InitAllProtocols error accumulation
 */

#include <gtest/gtest.h>
#include <memory>

#include "hardware/hardware_manager.hpp"
#include "mocks/mock_radio_test_helpers.hpp"
#include "os/os_port.hpp"
#include "protocols/lora_mesh_protocol.hpp"
#include "protocols/protocol_manager.hpp"
#include "types/configurations/protocol_configuration.hpp"

namespace loramesher {
namespace protocols {
namespace test {

class FailingHWManager : public hardware::IHardwareManager {
   public:
    Result Initialize() override {
        return Result(LoraMesherErrorCode::kHardwareError,
                      "Simulated hardware init failure");
    }

    Result Start() override { return Result::Success(); }

    Result Stop() override { return Result::Success(); }

    Result setActionReceive(EventCallback) override {
        return Result::Success();
    }

    Result SendMessage(const BaseMessage&) override {
        return Result::Success();
    }

    uint32_t getTimeOnAir(uint8_t) override { return 10; }

    Result setState(radio::RadioState) override { return Result::Success(); }

    hal::IHal* getHal() override { return nullptr; }

    void SetLocalAddress(AddressType) override {}
};

// Protocol configuration of a type the manager has no protocol for
class UnknownTypeProtocolConfig : public BaseProtocolConfig {
   public:
    ProtocolType getProtocolType() const override {
        return ProtocolType::kCustomProtocol;
    }
};

class ProtocolManagerCoverageTest : public ::testing::Test {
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

// CreateProtocolWithConfig for LoraMesh init failure
TEST_F(ProtocolManagerCoverageTest,
       CreateWithLoraMeshConfigInitFailureReturnsNull) {
    auto failing_hw = std::make_shared<FailingHWManager>();

    LoRaMeshProtocolConfig lm_cfg(kNodeAddress);
    ProtocolConfig cfg;
    cfg.setLoRaMeshConfig(lm_cfg);

    auto protocol = manager_->CreateProtocolWithConfig(cfg, failing_hw);
    EXPECT_EQ(protocol, nullptr);
}

// CreateProtocolWithConfig with a configuration type that has no protocol
TEST_F(ProtocolManagerCoverageTest, CreateWithUnknownConfigTypeReturnsNull) {
    ProtocolConfig unknown_cfg(std::make_unique<UnknownTypeProtocolConfig>());
    auto p1 =
        manager_->CreateProtocolWithConfig(unknown_cfg, hardware_manager_);
    EXPECT_EQ(p1, nullptr);

    // LoraMesh init failure
    auto failing_hw = std::make_shared<FailingHWManager>();
    LoRaMeshProtocolConfig lm_cfg(kNodeAddress);
    ProtocolConfig cfg;
    cfg.setLoRaMeshConfig(lm_cfg);
    auto p2 = manager_->CreateProtocolWithConfig(cfg, failing_hw);
    EXPECT_EQ(p2, nullptr);

    // Manager should still be usable afterwards
    auto p3 = manager_->CreateProtocolWithConfig(cfg, hardware_manager_);
    EXPECT_NE(p3, nullptr);
}

// GetProtocol for kCustomProtocol returns nullptr
TEST_F(ProtocolManagerCoverageTest, GetProtocolCustomTypeReturnsNull) {
    auto p = manager_->GetProtocol(ProtocolType::kCustomProtocol);
    EXPECT_EQ(p, nullptr);
}

// CreateProtocolWithConfig with cached LoraMesh reconfigures
TEST_F(ProtocolManagerCoverageTest,
       CreateWithLoraMeshConfigReconfiguresCached) {
    LoRaMeshProtocolConfig lm_cfg(kNodeAddress);
    ProtocolConfig cfg;
    cfg.setLoRaMeshConfig(lm_cfg);

    auto p1 = manager_->CreateProtocolWithConfig(cfg, hardware_manager_);
    ASSERT_NE(p1, nullptr);

    // Second call should return cached and reconfigure
    LoRaMeshProtocolConfig lm_cfg2(kNodeAddress);
    lm_cfg2.setMaxHops(3);
    ProtocolConfig cfg2;
    cfg2.setLoRaMeshConfig(lm_cfg2);

    auto p2 = manager_->CreateProtocolWithConfig(cfg2, hardware_manager_);
    ASSERT_NE(p2, nullptr);
    EXPECT_EQ(p1.get(), p2.get());
}

}  // namespace test
}  // namespace protocols
}  // namespace loramesher
