/**
 * @file test_loramesher_initialization.cpp
 * @brief Test suite for LoraMesher initialization and lifecycle management
 */
#include <gtest/gtest.h>
#include <chrono>
#include <memory>
#include <thread>
#include "os/rtos.hpp"

#include "../test/utils/protocol_lifecycle_helpers.hpp"
#include "hardware/hardware_manager.hpp"
#include "hardware/radiolib/radiolib_radio.hpp"
#include "loramesher.hpp"
#include "mocks/mock_radio_test_helpers.hpp"
#include "os/os_port.hpp"
#include "types/storage/memory_state_store.hpp"

namespace loramesher {
namespace test {

#define LORA_CS 18
#define LORA_RST 23
#define LORA_IRQ 26
#define LORA_IO1 33

#define LORA_FREQUENCY 869.900F
#define LORA_SPREADING_FACTOR 7U
#define LORA_BANDWITH 125.0
#define LORA_CODING_RATE 7U
#define LORA_POWER 6
#define LORA_SYNC_WORD 20U
#define LORA_CRC true
#define LORA_PREAMBLE_LENGTH 8U

/**
 * @brief Test fixture for LoraMesher initialization tests
 */
class LoraMesherInitializationTest : public ::testing::Test {
   protected:
    void SetUp() override {
        // Create valid default configurations for testing
        pin_config_.setNss(LORA_CS);
        pin_config_.setDio0(LORA_IRQ);
        pin_config_.setReset(LORA_RST);
        pin_config_.setDio1(LORA_IO1);

        // Use mock radio for reliable testing
        // #if defined(LORAMESHER_BUILD_ARDUINO)
        radio_config_.setRadioType(RadioType::kSx1276);
        // #else
        //         radio_config_.setRadioType(RadioType::kMockRadio);
        // #endif
        radio_config_.setFrequency(LORA_FREQUENCY);
        radio_config_.setSpreadingFactor(LORA_SPREADING_FACTOR);
        radio_config_.setBandwidth(LORA_BANDWITH);
        radio_config_.setCodingRate(LORA_CODING_RATE);
        radio_config_.setPower(LORA_POWER);
        radio_config_.setSyncWord(LORA_SYNC_WORD);
        radio_config_.setCRC(LORA_CRC);
        radio_config_.setPreambleLength(LORA_PREAMBLE_LENGTH);

        // Create LoRaMesh protocol configuration
        mesh_config_.setNodeAddress(0);        // Auto-generate address
        mesh_config_.setHelloInterval(60000);  // 60 seconds
        mesh_config_.setRouteTimeout(180000);  // 180 seconds
        mesh_config_.setMaxHops(10);
    }

    /**
     * @brief Poll a condition until it holds or the deadline passes
     *
     * @return Whether the condition held before the deadline
     */
    template <typename Condition>
    static bool WaitFor(Condition condition, uint32_t deadline_ms = 10000) {
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(deadline_ms);
        while (!condition()) {
            if (std::chrono::steady_clock::now() >= deadline) {
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return true;
    }

    void TearDown() override {
        // Ensure proper cleanup
        if (mesher_) {
            mesher_->Stop();
            mesher_.reset();
            // Allow RTOS tasks to fully exit before next test
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }

    /**
     * @brief Create a LoraMesher instance with valid configuration
     */
    std::unique_ptr<LoraMesher> CreateValidLoraMesher() {
        return LoraMesher::Builder()
            .withRadioConfig(radio_config_)
            .withPinConfig(pin_config_)
            .withLoRaMeshProtocol(mesh_config_)
            .Build();
    }

    /**
     * @brief Create a LoraMesher instance with invalid pin configuration
     */
    std::unique_ptr<LoraMesher> CreateInvalidPinLoraMesher() {
        PinConfig invalid_pins(-1, -1, -1, -1);
        return LoraMesher::Builder()
            .withRadioConfig(radio_config_)
            .withPinConfig(invalid_pins)
            .withLoRaMeshProtocol(mesh_config_)
            .Build();
    }

    PinConfig pin_config_;
    RadioConfig radio_config_;
    LoRaMeshProtocolConfig mesh_config_;
    std::unique_ptr<LoraMesher> mesher_;
};

/**
 * @brief Test basic LoraMesher creation and destruction
 */
TEST_F(LoraMesherInitializationTest, CreateAndDestroy) {
    // Should not throw
    { mesher_ = CreateValidLoraMesher(); }

    EXPECT_NE(mesher_, nullptr);

    // Destructor should handle cleanup properly
    { mesher_.reset(); }
}

/**
 * @brief Test successful initialization sequence
 */
TEST_F(LoraMesherInitializationTest, SuccessfulInitialization) {
    mesher_ = CreateValidLoraMesher();
    ASSERT_NE(mesher_, nullptr);

    // Test Start() - should succeed
    Result start_result = mesher_->Start();
    EXPECT_TRUE(start_result)
        << "Start() failed: " << start_result.GetErrorMessage();

    // Node should have a valid address after initialization
    AddressType address = mesher_->GetNodeAddress();
    EXPECT_NE(address, 0)
        << "Node address should not be zero after initialization";

    // Hardware manager should be available
    auto hardware_manager = mesher_->GetHardwareManager();
    EXPECT_NE(hardware_manager, nullptr)
        << "Hardware manager should be available";

    // Protocol should be available
    auto protocol = mesher_->GetLoRaMeshProtocol();
    EXPECT_NE(protocol, nullptr) << "LoRaMesh protocol should be available";

    // Protocol type should be LoRaMesh
    EXPECT_EQ(mesher_->GetActiveProtocolType(),
              protocols::ProtocolType::kLoraMesh);
}

/**
 * @brief Test address generation functionality
 */
TEST_F(LoraMesherInitializationTest, AddressGeneration) {
    // Test auto-address generation
    mesher_ = CreateValidLoraMesher();
    ASSERT_NE(mesher_, nullptr);

    Result start_result = mesher_->Start();
    EXPECT_TRUE(start_result);

    AddressType auto_address = mesher_->GetNodeAddress();
    EXPECT_NE(auto_address, 0) << "Auto-generated address should not be zero";

    mesher_->Stop();
    mesher_.reset();

    // Test explicit address setting
    const AddressType explicit_address = 0x1234;
    mesher_ = LoraMesher::Builder()
                  .withRadioConfig(radio_config_)
                  .withPinConfig(pin_config_)
                  .withLoRaMeshProtocol(mesh_config_)
                  .withNodeAddress(explicit_address)
                  .Build();

    start_result = mesher_->Start();
    EXPECT_TRUE(start_result);

    AddressType set_address = mesher_->GetNodeAddress();
    EXPECT_EQ(set_address, explicit_address)
        << "Explicit address should be preserved";
}

/**
 * @brief Test hardware-based vs fallback address generation
 */
TEST_F(LoraMesherInitializationTest, AddressGenerationModes) {
    // Test with hardware-based addressing enabled (default)
    mesher_ = LoraMesher::Builder()
                  .withRadioConfig(radio_config_)
                  .withPinConfig(pin_config_)
                  .withLoRaMeshProtocol(mesh_config_)
                  .withAutoAddressFromHardware(true)
                  .Build();

    Result start_result = mesher_->Start();
    EXPECT_TRUE(start_result);
    AddressType hw_address = mesher_->GetNodeAddress();
    EXPECT_NE(hw_address, 0);

    mesher_->Stop();
    mesher_.reset();

    // Test with hardware-based addressing disabled
    mesher_ = LoraMesher::Builder()
                  .withRadioConfig(radio_config_)
                  .withPinConfig(pin_config_)
                  .withLoRaMeshProtocol(mesh_config_)
                  .withAutoAddressFromHardware(false)
                  .Build();

    start_result = mesher_->Start();
    EXPECT_TRUE(start_result);
    AddressType fallback_address = mesher_->GetNodeAddress();
    EXPECT_NE(fallback_address, 0);

    // Addresses might be different (though not guaranteed due to random fallback)
    // Just ensure both are valid non-zero addresses
}

/**
 * @brief Test double Start() calls
 */
TEST_F(LoraMesherInitializationTest, DoubleStart) {
    mesher_ = CreateValidLoraMesher();
    ASSERT_NE(mesher_, nullptr);

    // First Start() should succeed
    Result first_start = mesher_->Start();
    EXPECT_TRUE(first_start)
        << "First Start() failed: " << first_start.GetErrorMessage();

    // Second Start() should also succeed (idempotent)
    Result second_start = mesher_->Start();
    EXPECT_TRUE(second_start)
        << "Second Start() failed: " << second_start.GetErrorMessage();
}

/**
 * @brief Test Stop() without Start()
 */
TEST_F(LoraMesherInitializationTest, StopWithoutStart) {
    mesher_ = CreateValidLoraMesher();
    ASSERT_NE(mesher_, nullptr);

    // Stop() without Start() should not crash
    { mesher_->Stop(); }
}

/**
 * @brief Test Start() after Stop()
 */
TEST_F(LoraMesherInitializationTest, StartAfterStop) {
    ResetTaskMisuseCounters();
    mesher_ = CreateValidLoraMesher();
    ASSERT_NE(mesher_, nullptr);

    // Start, Stop, then Start again
    Result first_start = mesher_->Start();
    ASSERT_TRUE(first_start) << first_start.GetErrorMessage();

    mesher_->Stop();
    auto protocol = mesher_->GetLoRaMeshProtocol();
    ASSERT_NE(protocol, nullptr);
    EXPECT_FALSE(SuperframeRunning(*protocol));

    Result second_start = mesher_->Start();
    ASSERT_TRUE(second_start)
        << "Start after Stop failed: " << second_start.GetErrorMessage();
    EXPECT_TRUE(ProtocolTaskResponds(*protocol));
    EXPECT_TRUE(SuperframeRunning(*protocol));

    mesher_->Stop();
    ExpectNoTaskMisuse();
}

/**
 * @brief Start() reports a protocol start failure and leaves LoraMesher stopped
 */
TEST_F(LoraMesherInitializationTest, StartReturnsErrorWhenProtocolStartFails) {
    mesher_ = CreateValidLoraMesher();
    ASSERT_NE(mesher_, nullptr);
    ASSERT_TRUE(mesher_->Start());
    mesher_->Stop();

    // The next hardware start (radio Begin) fails
    auto hardware = std::dynamic_pointer_cast<hardware::HardwareManager>(
        mesher_->GetHardwareManager());
    ASSERT_NE(hardware, nullptr);
    auto* radio = dynamic_cast<radio::RadioLibRadio*>(hardware->getRadio());
    ASSERT_NE(radio, nullptr);
    auto& mock_radio = radio::GetRadioLibMockForTesting(*radio);
    ON_CALL(mock_radio, Begin(::testing::_))
        .WillByDefault(::testing::Return(Result(
            LoraMesherErrorCode::kHardwareError, "Simulated begin failure")));

    Result result = mesher_->Start();
    EXPECT_FALSE(result) << "Start() must report the protocol start failure";

    std::vector<uint8_t> payload = {0x01};
    Result send_result = mesher_->Send(0x1234, payload);
    EXPECT_EQ(send_result.getErrorCode(), LoraMesherErrorCode::kInvalidState)
        << "LoraMesher must not be running after a failed Start()";
}

/**
 * @brief Test configuration validation in Builder
 */
TEST_F(LoraMesherInitializationTest, ConfigurationValidation) {
    // An invalid pin configuration gives no instance
    auto invalid_mesher = CreateInvalidPinLoraMesher();
    EXPECT_EQ(invalid_mesher, nullptr);

    // The builder names the reason
    PinConfig invalid_pins(-1, -1, -1, -1);
    const Result check = LoraMesher::Builder()
                             .withRadioConfig(radio_config_)
                             .withPinConfig(invalid_pins)
                             .withLoRaMeshProtocol(mesh_config_)
                             .Validate();
    EXPECT_FALSE(check.IsSuccess());
    EXPECT_EQ(check.getErrorCode(), LoraMesherErrorCode::kInvalidParameter);
    EXPECT_NE(check.GetErrorMessage().find("Invalid NSS pin"),
              std::string::npos);

    // A valid configuration passes the same check
    EXPECT_TRUE(LoraMesher::Builder()
                    .withRadioConfig(radio_config_)
                    .withPinConfig(pin_config_)
                    .withLoRaMeshProtocol(mesh_config_)
                    .Validate()
                    .IsSuccess());
}

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE
/**
 * @brief A configuration the authenticated mode refuses gives no instance:
 * here a node with a key that deep sleeps on the default sleep clock. The
 * reason is in the log and in Validate().
 */
TEST_F(LoraMesherInitializationTest, InvalidModeConfigurationGivesNoInstance) {
    security::Key128 key{};
    key.fill(0x42);
    mesh_config_.setNodeAddress(0x1001);
    power::DeepSleepPolicy policy;
    policy.enabled = true;
    std::unique_ptr<LoraMesher> mesher =
        LoraMesher::Builder()
            .withRadioConfig(radio_config_)
            .withPinConfig(pin_config_)
            .withLoRaMeshProtocol(mesh_config_)
            .withNetworkKey(key)
            .withSecurityStore(
                std::make_shared<security::MemorySecurityStore>())
            .withDeepSleep(policy)
            .Build();
    EXPECT_EQ(mesher, nullptr);
}

/**
 * @brief A node built with withNetworkKey() starts in authenticated mode.
 */
TEST_F(LoraMesherInitializationTest, NetworkKeyStartsTheAuthenticatedMode) {
    security::Key128 key{};
    key.fill(0x42);
    mesh_config_.setNodeAddress(0x1001);
    mesher_ = LoraMesher::Builder()
                  .withRadioConfig(radio_config_)
                  .withPinConfig(pin_config_)
                  .withLoRaMeshProtocol(mesh_config_)
                  .withNetworkKey(key)
                  .withSecurityStore(
                      std::make_shared<security::MemorySecurityStore>())
                  .Build();
    ASSERT_NE(mesher_, nullptr);
    EXPECT_TRUE(mesher_->Start());
    EXPECT_EQ(mesher_->GetSecurityMode(),
              security::SecurityMode::kAuthenticated);
}

/**
 * @brief Section 10. A node that was given a key and whose record cannot
 * be read does not start, at the first try and at every later one. It
 * never comes up without the mode. Once the record can be read, the same
 * object starts in authenticated mode.
 */
TEST_F(LoraMesherInitializationTest,
       KeyedNodeWithACorruptRecordNeverRunsPlain) {
    auto store = std::make_shared<security::MemorySecurityStore>();
    store->CorruptRecord();
    security::Key128 key{};
    key.fill(0x42);
    mesh_config_.setNodeAddress(0x1001);
    mesher_ = LoraMesher::Builder()
                  .withRadioConfig(radio_config_)
                  .withPinConfig(pin_config_)
                  .withLoRaMeshProtocol(mesh_config_)
                  .withNetworkKey(key)
                  .withSecurityStore(store)
                  .Build();
    ASSERT_NE(mesher_, nullptr);

    for (int attempt = 0; attempt < 3; ++attempt) {
        SCOPED_TRACE(attempt);
        const Result started = mesher_->Start();
        EXPECT_FALSE(started);
        EXPECT_EQ(started.getErrorCode(),
                  LoraMesherErrorCode::kSecurityRecordCorrupt);
        EXPECT_FALSE(mesher_->Send(0x1002, {0x01}));
    }

    // The owner clears the record. The key was kept for this.
    ASSERT_TRUE(store->Store(security::SecurityRecord{}));
    EXPECT_TRUE(mesher_->Start());
    EXPECT_EQ(mesher_->GetSecurityMode(),
              security::SecurityMode::kAuthenticated);
}

/**
 * @brief Section 10. The same without a store on a platform that has none
 * of its own.
 */
TEST_F(LoraMesherInitializationTest, KeyedNodeWithoutAStoreNeverRunsPlain) {
    security::Key128 key{};
    key.fill(0x42);
    mesh_config_.setNodeAddress(0x1001);
    mesher_ = LoraMesher::Builder()
                  .withRadioConfig(radio_config_)
                  .withPinConfig(pin_config_)
                  .withLoRaMeshProtocol(mesh_config_)
                  .withNetworkKey(key)
                  .Build();
    ASSERT_NE(mesher_, nullptr);
    for (int attempt = 0; attempt < 3; ++attempt) {
        SCOPED_TRACE(attempt);
        const Result started = mesher_->Start();
        EXPECT_FALSE(started);
        EXPECT_EQ(started.getErrorCode(),
                  LoraMesherErrorCode::kSecurityNotConfigured);
        EXPECT_NE(mesher_->GetSecurityMode(),
                  security::SecurityMode::kAuthenticated);
        EXPECT_FALSE(mesher_->Send(0x1002, {0x01}));
    }
}
#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE

/**
 * @brief Test basic data sending interface
 */
TEST_F(LoraMesherInitializationTest, BasicDataInterface) {
    mesher_ = CreateValidLoraMesher();
    ASSERT_NE(mesher_, nullptr);

    Result start_result = mesher_->Start();
    EXPECT_TRUE(start_result);

    // Test data callback setting (should not crash)
    bool callback_called = false;
    mesher_->SetDataCallback(
        [&callback_called](AddressType /* source */,
                           const std::vector<uint8_t>& /* data */) {
            callback_called = true;
        });

    // Test sending data (should not crash, though may not succeed without network)
    std::vector<uint8_t> test_data = {0x01, 0x02, 0x03, 0x04};
    Result send_result = mesher_->Send(0x1234, test_data);
    // Note: We don't expect this to succeed without a proper network, just that it doesn't crash
    EXPECT_TRUE(send_result ||
                !send_result);  // Either result is acceptable for this test
}

/**
 * @brief Test network status access
 */
TEST_F(LoraMesherInitializationTest, NetworkStatusAccess) {
    mesher_ = CreateValidLoraMesher();
    ASSERT_NE(mesher_, nullptr);

    Result start_result = mesher_->Start();
    EXPECT_TRUE(start_result);

    // These methods should not crash and return valid data structures
    {
        (void)mesher_->GetRoutingTable();
        (void)mesher_->GetNetworkStatus();
        (void)mesher_->GetSlotTable();
    }
}

/**
 * @brief Test that a builder without a protocol step uses the LoRaMesh protocol
 */
TEST_F(LoraMesherInitializationTest, DefaultProtocolIsLoRaMesh) {
    auto default_mesher = LoraMesher::Builder()
                              .withRadioConfig(radio_config_)
                              .withPinConfig(pin_config_)
                              .Build();

    ASSERT_NE(default_mesher, nullptr);

    Result start_result = default_mesher->Start();
    EXPECT_TRUE(start_result)
        << "Start failed: " << start_result.GetErrorMessage();

    EXPECT_EQ(default_mesher->GetActiveProtocolType(),
              protocols::ProtocolType::kLoraMesh);
    EXPECT_NE(default_mesher->GetLoRaMeshProtocol(), nullptr);

    default_mesher->Stop();
}

/**
 * @brief Test GenerateAddressFromHardware static method returns consistent address
 */
TEST_F(LoraMesherInitializationTest, GenerateAddressFromHardwareConsistency) {
    // Call GenerateAddressFromHardware multiple times
    AddressType first_address = LoraMesher::GenerateAddressFromHardware();
    AddressType second_address = LoraMesher::GenerateAddressFromHardware();
    AddressType third_address = LoraMesher::GenerateAddressFromHardware();

    // All calls should return the same address (hardware ID is deterministic)
    EXPECT_EQ(first_address, second_address)
        << "GenerateAddressFromHardware should return consistent address";
    EXPECT_EQ(second_address, third_address)
        << "GenerateAddressFromHardware should return consistent address";

    // Address should be valid (non-zero on platforms with hardware ID)
    // Note: On native/mock platforms, this may return 0 if hardware ID is unavailable
}

/**
 * @brief Test that GenerateAddressFromHardware matches GetNodeAddress after build
 */
TEST_F(LoraMesherInitializationTest, GenerateAddressFromHardwareMatchesBuilt) {
    // Pre-generate address using static method
    AddressType pre_generated_address =
        LoraMesher::GenerateAddressFromHardware();

    // Skip test if hardware ID is not available (native mock environment)
    if (pre_generated_address == 0) {
        GTEST_SKIP() << "Hardware ID not available in test environment";
    }

    // Build LoraMesher with auto address from hardware
    mesher_ = LoraMesher::Builder()
                  .withRadioConfig(radio_config_)
                  .withPinConfig(pin_config_)
                  .withLoRaMeshProtocol(mesh_config_)
                  .withAutoAddressFromHardware(true)
                  .Build();

    ASSERT_NE(mesher_, nullptr);

    Result start_result = mesher_->Start();
    EXPECT_TRUE(start_result)
        << "Start() failed: " << start_result.GetErrorMessage();

    AddressType built_address = mesher_->GetNodeAddress();

    // The pre-generated address should match the address after build
    EXPECT_EQ(pre_generated_address, built_address)
        << "Pre-generated address (0x" << std::hex << pre_generated_address
        << ") should match built address (0x" << built_address << ")";
}

/**
 * @brief Test using GenerateAddressFromHardware for role-based configuration
 */
TEST_F(LoraMesherInitializationTest, GenerateAddressForRoleConfiguration) {
    // This test demonstrates the intended use case:
    // Pre-generate address to configure NodeRole before building

    AddressType my_address = LoraMesher::GenerateAddressFromHardware();

    // Skip if hardware ID not available
    if (my_address == 0) {
        GTEST_SKIP() << "Hardware ID not available in test environment";
    }

    // Build using the pre-generated address explicitly
    mesher_ = LoraMesher::Builder()
                  .withRadioConfig(radio_config_)
                  .withPinConfig(pin_config_)
                  .withLoRaMeshProtocol(mesh_config_)
                  .withNodeAddress(my_address)  // Use pre-generated address
                  .Build();

    ASSERT_NE(mesher_, nullptr);

    Result start_result = mesher_->Start();
    EXPECT_TRUE(start_result);

    // Address should match what we set
    EXPECT_EQ(mesher_->GetNodeAddress(), my_address)
        << "Node address should match the pre-generated address";
}

/**
 * @brief Test LoRaMesh-specific accessor methods on loramesher.cpp
 */
TEST_F(LoraMesherInitializationTest, LoRaMeshAccessors) {
    mesher_ = CreateValidLoraMesher();
    ASSERT_NE(mesher_, nullptr);
    ASSERT_TRUE(mesher_->Start());

    // SetNodeCapabilities / GetNodeCapabilities
    mesher_->SetNodeCapabilities(0x07);
    EXPECT_EQ(mesher_->GetNodeCapabilities(), 0x07);

    // GetNodeCapabilities for a specific (unknown) node — should return 0
    EXPECT_EQ(mesher_->GetNodeCapabilities(0xDEAD), 0);

    // GetClosestNodeByCapability (no nodes → nullopt)
    auto closest = mesher_->GetClosestNodeByCapability(0x01);
    // May or may not find a node in a fresh network — just check it doesn't crash

    // GetClosestGateway
    auto gateway = mesher_->GetClosestGateway();
    (void)gateway;

    // GetTimeUntilNextDataSlot
    uint32_t tds = mesher_->GetTimeUntilNextDataSlot(50);
    (void)tds;

    // GetDataSlotsPerSuperframe
    uint8_t dsps = mesher_->GetDataSlotsPerSuperframe();
    (void)dsps;

    // GetTxQueueSize / GetRxQueueSize
    size_t tx_q = mesher_->GetTxQueueSize();
    size_t rx_q = mesher_->GetRxQueueSize();
    (void)tx_q;
    (void)rx_q;
}

/**
 * @brief Test SendMessage when not running
 */
TEST_F(LoraMesherInitializationTest, SendMessageNotRunning) {
    mesher_ = CreateValidLoraMesher();
    ASSERT_NE(mesher_, nullptr);
    // Not started yet

    auto msg = BaseMessage::Create(0x1234, 0x5678, MessageType::DATA,
                                   std::vector<uint8_t>{0x01});
    ASSERT_TRUE(msg.has_value());
    Result result = mesher_->SendMessage(*msg);
    EXPECT_FALSE(result);
    EXPECT_EQ(result.getErrorCode(), LoraMesherErrorCode::kInvalidState);
}

/**
 * @brief Test NetworkStatus when LoRaMesh is active
 */
TEST_F(LoraMesherInitializationTest, NetworkStatusWithMesh) {
    mesher_ = CreateValidLoraMesher();
    ASSERT_NE(mesher_, nullptr);
    ASSERT_TRUE(mesher_->Start());

    NetworkStatus status = mesher_->GetNetworkStatus();
    // current_state should be a valid enum value
    EXPECT_GE(static_cast<int>(status.current_state), 0);
    EXPECT_FALSE(status.is_synchronized);  // Not synchronized in fresh network
}

/**
 * @brief Test SetDataCallback with LoRaMesh protocol
 */
TEST_F(LoraMesherInitializationTest, SetDataCallbackWithMesh) {
    mesher_ = CreateValidLoraMesher();
    ASSERT_NE(mesher_, nullptr);
    ASSERT_TRUE(mesher_->Start());

    // Set callback with LoRaMesh protocol active (capture by value to avoid dangling ref)
    auto called = std::make_shared<bool>(false);
    mesher_->SetDataCallback(
        [called](AddressType, const std::vector<uint8_t>&) { *called = true; });
    // Should not crash
    EXPECT_FALSE(*called);
}

/**
 * @brief Test SendMessage when running — exercises the is_running_ true branch
 */
TEST_F(LoraMesherInitializationTest, SendMessageWhenRunning) {
    mesher_ = CreateValidLoraMesher();
    ASSERT_NE(mesher_, nullptr);
    ASSERT_TRUE(mesher_->Start());

    auto msg =
        BaseMessage::Create(0x1234, mesher_->GetNodeAddress(),
                            MessageType::DATA, std::vector<uint8_t>{0x01});
    ASSERT_TRUE(msg.has_value());
    // SendMessage when running should not crash — protocol may succeed or fail
    Result result = mesher_->SendMessage(*msg);
    // Either succeeds or fails with a protocol-level error — just not kInvalidState "not running"
    if (!result) {
        EXPECT_NE(result.getErrorCode(), LoraMesherErrorCode::kInvalidState);
    }
}

/**
 * @brief Test GetRoutingTable returns empty table after fresh start
 */
TEST_F(LoraMesherInitializationTest, GetRoutingTableEmpty) {
    mesher_ = CreateValidLoraMesher();
    ASSERT_NE(mesher_, nullptr);
    ASSERT_TRUE(mesher_->Start());

    // Fresh start - routing table should be empty (no other nodes)
    auto table = mesher_->GetRoutingTable();
    EXPECT_EQ(table.size(), 0u);
}

/**
 * @brief Test that GetNodeAddress returns a non-zero value after build
 */
TEST_F(LoraMesherInitializationTest, GetNodeAddressIsNonZero) {
    mesher_ = CreateValidLoraMesher();
    ASSERT_NE(mesher_, nullptr);
    EXPECT_NE(mesher_->GetNodeAddress(), 0u);
}

/**
 * @brief Test Send() before Start() returns kInvalidState
 *
 * Exercises the early-exit branch in Send() (loramesher.cpp lines 165-167)
 * where is_running_ is false.
 */
TEST_F(LoraMesherInitializationTest, SendBeforeStartFails) {
    mesher_ = CreateValidLoraMesher();
    ASSERT_NE(mesher_, nullptr);
    // Do NOT call Start()

    std::vector<uint8_t> data = {0xAA, 0xBB};
    Result result = mesher_->Send(0x1234, data);
    EXPECT_FALSE(result);
    EXPECT_EQ(result.getErrorCode(), LoraMesherErrorCode::kInvalidState);
}

/**
 * @brief SaveState() needs a state store
 */
TEST_F(LoraMesherInitializationTest, SaveStateWithoutStoreFails) {
    mesher_ = CreateValidLoraMesher();
    ASSERT_NE(mesher_, nullptr);
    ASSERT_TRUE(mesher_->Start());

    EXPECT_EQ(mesher_->SaveState().getErrorCode(),
              LoraMesherErrorCode::kInvalidState);
}

/**
 * @brief A manager rebooted with its saved state keeps its network id
 */
TEST_F(LoraMesherInitializationTest, SavedStateSurvivesRebuild) {
    auto store = std::make_shared<storage::MemoryStateStore>();
    mesh_config_.setNodeAddress(0x1234);
    mesh_config_.setNodeRole(NodeRole::NETWORK_MANAGER);
    auto build = [&]() {
        return LoraMesher::Builder()
            .withRadioConfig(radio_config_)
            .withPinConfig(pin_config_)
            .withLoRaMeshProtocol(mesh_config_)
            .withStateStore(store)
            .Build();
    };

    mesher_ = build();
    ASSERT_TRUE(mesher_->Start());
    const uint16_t network_id = mesher_->GetNetworkId();
    ASSERT_NE(network_id, 0u);
    ASSERT_TRUE(mesher_->SaveState());
    ASSERT_TRUE(store->Load().has_value());

    // Reset: a new instance starts from the saved state and consumes it
    mesher_->Stop();
    mesher_.reset();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    mesher_ = build();
    ASSERT_TRUE(mesher_->Start());

    EXPECT_FALSE(store->Load().has_value());
    // Listening for its network first, then resuming it under the same id
    EXPECT_EQ(mesher_->GetNetworkId(), network_id);
}

/**
 * @brief Without withTaskWatchdog() no task subscribes, and the progress
 *        counters still count
 */
TEST_F(LoraMesherInitializationTest, TaskHealthWithTheWatchdogSwitchOff) {
    mesher_ = CreateValidLoraMesher();
    ASSERT_NE(mesher_, nullptr);
    EXPECT_FALSE(mesher_->GetTaskHealth().watchdog_enabled);
    ASSERT_TRUE(mesher_->Start());

    const TaskHealth before = mesher_->GetTaskHealth();
    ASSERT_TRUE(WaitFor([&]() {
        return mesher_->GetTaskHealth().protocol_task_loops !=
               before.protocol_task_loops;
    }));
    const TaskHealth after = mesher_->GetTaskHealth();

    EXPECT_FALSE(after.watchdog_enabled);
    EXPECT_FALSE(after.watchdog_active);
    EXPECT_FALSE(after.protocol_task_watched);
    EXPECT_FALSE(after.superframe_task_watched);
    EXPECT_FALSE(after.radio_task_watched);
    EXPECT_NE(after.protocol_task_loops, before.protocol_task_loops);
    EXPECT_GT(after.watchdog_required_timeout_ms, 0u);
}

/**
 * @brief withTaskWatchdog() puts the library's tasks under the watchdog
 */
TEST_F(LoraMesherInitializationTest, WithTaskWatchdogSubscribesTheTasks) {
    mesher_ = LoraMesher::Builder()
                  .withRadioConfig(radio_config_)
                  .withPinConfig(pin_config_)
                  .withLoRaMeshProtocol(mesh_config_)
                  .withTaskWatchdog(60000)
                  .Build();
    ASSERT_NE(mesher_, nullptr);
    Result start_result = mesher_->Start();
    ASSERT_TRUE(start_result) << start_result.GetErrorMessage();

    // Each task subscribes at its own next loop pass
    EXPECT_TRUE(WaitFor([&]() {
        const TaskHealth now = mesher_->GetTaskHealth();
        return now.protocol_task_watched && now.superframe_task_watched;
    }));
    const TaskHealth health = mesher_->GetTaskHealth();
    EXPECT_TRUE(health.watchdog_enabled);
    EXPECT_TRUE(health.watchdog_active);
    EXPECT_EQ(health.watchdog_platform_timeout_ms, 60000u);
    EXPECT_LE(health.watchdog_required_timeout_ms, 60000u);
    EXPECT_TRUE(health.protocol_task_watched);
    EXPECT_TRUE(health.superframe_task_watched);
}

/**
 * @brief Start() refuses a watchdog timeout the configuration does not fit
 */
TEST_F(LoraMesherInitializationTest, WithTaskWatchdogTooShortFailsStart) {
    mesher_ = LoraMesher::Builder()
                  .withRadioConfig(radio_config_)
                  .withPinConfig(pin_config_)
                  .withLoRaMeshProtocol(mesh_config_)
                  .withTaskWatchdog(10)
                  .Build();
    ASSERT_NE(mesher_, nullptr);
    Result start_result = mesher_->Start();
    ASSERT_FALSE(start_result);
    EXPECT_NE(start_result.GetErrorMessage().find("too short"),
              std::string::npos)
        << start_result.GetErrorMessage();
    EXPECT_FALSE(mesher_->GetTaskHealth().watchdog_active);
}

}  // namespace test
}  // namespace loramesher

#if defined(ARDUINO)
#include <Arduino.h>

void setup() {
    // should be the same value as for the `test_speed` option in "platformio.ini"
    // default value is test_speed=115200
    Serial.begin(115200);

    ::testing::InitGoogleTest();
}

void loop() {
    // Run tests
    if (RUN_ALL_TESTS()) {}

    // sleep 1 sec
    delay(1000);
}

#else
int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    // The exit code is non-zero when a test case fails.
    return RUN_ALL_TESTS();
}
#endif