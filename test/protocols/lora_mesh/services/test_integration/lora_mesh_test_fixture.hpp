/**
 * @file lora_mesh_test_fixture.hpp
 * @brief Complete test fixture for LoRaMesh protocol using real HardwareManager
 */
#pragma once

#define LORAMESHER_TEST_STORE_LOGS  // If defined it will enable file logging for tests

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <thread>
#include <vector>

#include "../test/utils/network_testing_impl.hpp"
#include "../test/utils/protocol_lifecycle_helpers.hpp"
#include "hardware/hardware_manager.hpp"
#include "hardware/radiolib/radiolib_radio.hpp"
#include "mocks/mock_radio_test_helpers.hpp"
#include "os/os_port.hpp"
#include "protocols/lora_mesh_protocol.hpp"
#include "protocols/reliability/reliable_delivery.hpp"
#include "types/configurations/protocol_configuration.hpp"
#include "types/radio/radio_state.hpp"
#include "utils/file_log_handler.hpp"
#include "utils/logger.hpp"

namespace loramesher {
namespace test {

/**
 * @brief Test fixture for LoRaMesh protocol tests
 *
 * This fixture sets up a test environment with simulated radio communication
 * between LoRaMesh protocol instances, using the real HardwareManager but
 * with mocked radios and a virtual network.
 */
class LoRaMeshTestFixture : public ::testing::Test {
   protected:
    struct TestNode {
        std::string name;
        AddressType address;
        PinConfig pin_config;
        RadioConfig radio_config;
        NodeRole node_role = NodeRole::AUTO;
        /// Applied to the protocol configuration on every (re)build
        std::function<void(LoRaMeshProtocolConfig&)> config_customizer;
        std::shared_ptr<hardware::HardwareManager> hardware_manager;
        std::unique_ptr<protocols::LoRaMeshProtocol> protocol;
        std::vector<BaseMessage> received_messages;
        std::vector<protocols::reliability::DeliveryResult> delivery_outcomes;
        radio::test::MockRadio* mock_radio = nullptr;
        RadioToNetworkAdapter* network_adapter = nullptr;
    };

    VirtualNetwork virtual_network_;
    VirtualTimeController time_controller_;
    std::vector<std::shared_ptr<TestNode>> nodes_;
    std::map<AddressType, std::vector<BaseMessage>> message_log_;
    std::vector<std::unique_ptr<RadioToNetworkAdapter>> network_adapters_;
    /// Radio of every powered-off node
    PoweredOffReceiver powered_off_receiver_;

    /// Seed of the per-node random streams and the network's loss decisions
    uint32_t test_seed_ = kDefaultTestSeed;

    /// Virtual time advanced per step while StopNode() waits for Stop()
    static constexpr uint32_t kStopTimeStepMs = 10;

    // File logging support
    FileLogHandler* file_log_handler_ = nullptr;  ///< Owned by LOG while set
    std::string log_directory_;

    LoRaMeshTestFixture()
        : time_controller_(virtual_network_),
          log_directory_(TestLogDirectoryFromEnvironment()) {}

    /**
     * @brief Forces a mode of the library on every node of the test
     *
     * LORAMESHER_TEST_MESSAGE_POOL=0 or 1 turns the message pool off or on
     * whatever the test configured, and LORAMESHER_TEST_INTERRUPT_TRANSMIT=0
     * or 1 forces the blocking or the interrupt-driven transmit. A run of a
     * suite in each mode, compared by the AIRDIGEST lines, shows whether
     * the mode changes a frame on the air.
     */
    static void ApplyModeOverrides(LoRaMeshProtocolConfig& config) {
        if (const char* pool = std::getenv("LORAMESHER_TEST_MESSAGE_POOL")) {
            config.setMessagePoolEnabled(pool[0] == '1');
        }
        if (const char* transmit =
                std::getenv("LORAMESHER_TEST_INTERRUPT_TRANSMIT")) {
            config.setInterruptDrivenTransmit(transmit[0] == '1');
        }
    }

    /**
     * @brief Prints the digest of the frames the test put on the air
     */
    void PrintAirDigest() {
        const ::testing::TestInfo* info =
            ::testing::UnitTest::GetInstance()->current_test_info();
        if (info == nullptr || virtual_network_.GetAirFrameCount() == 0) {
            return;
        }
        // No "[ ... ]" prefix: PlatformIO parses those as gtest status lines
        std::printf(
            "AIRDIGEST %s.%s frames=%llu digest=%016llx\n",
            info->test_suite_name(), info->name(),
            static_cast<unsigned long long>(
                virtual_network_.GetAirFrameCount()),
            static_cast<unsigned long long>(virtual_network_.GetAirDigest()));
    }

    void SetUp() override {
        GetRTOS().SetCurrentTaskNodeAddress("0xFFFF");
        test_seed_ = TestSeedFromEnvironment();
        RecordProperty("seed", static_cast<int>(test_seed_));
        virtual_network_.SetSeed(test_seed_);
        if (auto* mock = dynamic_cast<os::RTOSMock*>(&GetRTOS())) {
            mock->SeedRandom(test_seed_);
            mock->resetReblockTimeoutCount();
        }
        ResetTaskMisuseCounters();
// Set up file logging for this test
#ifdef LORAMESHER_TEST_STORE_LOGS
        SetupFileLogging();
#endif
    }

    /**
     * @brief Pin the seed instead of LORAMESHER_TEST_SEED
     *
     * Call before creating nodes, to keep a known scenario as a regression.
     */
    void UseTestSeed(uint32_t seed) {
        test_seed_ = seed;
        RecordProperty("seed", static_cast<int>(test_seed_));
        virtual_network_.SetSeed(test_seed_);
        if (auto* mock = dynamic_cast<os::RTOSMock*>(&GetRTOS())) {
            mock->SeedRandom(test_seed_);
        }
    }

    void TearDown() override {
        if (auto* mock = dynamic_cast<os::RTOSMock*>(&GetRTOS())) {
            EXPECT_EQ(mock->getReblockTimeoutCount(), 0u)
                << "Virtual-time steps did not complete deterministically "
                   "(a woken task did not block again); see the MOCK reblock "
                   "timeout lines in the test log";
        }
        if (HasFailure()) {
            // No "[ ... ]" prefix: PlatformIO parses those as gtest status lines
            std::cout << "Reproduce with LORAMESHER_TEST_SEED=" << test_seed_
                      << std::endl;
        }
        PrintAirDigest();

        // Stop every protocol while the clock runs, so tasks finish their
        // current slot work and park before the protocols are destroyed
        for (auto& node : nodes_) {
            if (node->protocol) {
                Result stop_result = StopNode(*node);
                EXPECT_TRUE(stop_result)
                    << "Stopping " << node->name
                    << " failed: " << stop_result.GetErrorMessage();
            }
        }
        ExpectNoTaskMisuse();

        for (auto& node : nodes_) {
            if (node->protocol) {
                node->protocol.reset();
            }
        }

        // THEN clean up hardware and network adapters after tasks have stopped
        for (auto& node : nodes_) {
            node->hardware_manager.reset();
        }

        // Finally clean up network adapters after all protocols are stopped
        network_adapters_.clear();
        nodes_.clear();
        message_log_.clear();

#ifdef LORAMESHER_TEST_STORE_LOGS
        // Clean up file logging
        CleanupFileLogging();
#endif
    }

    /**
     * @brief Create a test node with the given configuration
     *
     * @param name Node name for debugging
     * @param address Node address
     * @param node_role Node role for network formation (default: AUTO)
     * @param pin_config Pin configuration (default: unique pins based on index)
     * @param radio_config Radio configuration (default: mock radio)
     * @return TestNode& Reference to the created node
     */
    TestNode& CreateNode(const std::string& name, AddressType address,
                         NodeRole node_role = NodeRole::AUTO,
                         const PinConfig& pin_config = PinConfig(),
                         const RadioConfig& radio_config = RadioConfig(),
                         const std::function<void(LoRaMeshProtocolConfig&)>&
                             config_customizer = nullptr) {
        // Create a node with unique address and pin configuration
        auto node = std::make_shared<TestNode>();
        node->name = name;
        node->address = address;
        node->node_role = node_role;
        node->config_customizer = config_customizer;

        // Use provided pin config or create a unique one
        if (pin_config.getNss() == 0) {
            // Create a unique pin configuration
            PinConfig unique_pins;
            int index = nodes_.size();
            unique_pins.setNss(10 + index * 10);    // 10, 20, 30, ...
            unique_pins.setDio0(11 + index * 10);   // 11, 21, 31, ...
            unique_pins.setReset(12 + index * 10);  // 12, 22, 32, ...
            unique_pins.setDio1(13 + index * 10);   // 13, 23, 33, ...
            node->pin_config = unique_pins;
        } else {
            node->pin_config = pin_config;
        }

        RadioConfig mock_config;
        mock_config.setRadioType(RadioType::kMockRadio);
        mock_config.setFrequency(868.0f);
        mock_config.setSpreadingFactor(radio_config.getSpreadingFactor());
        mock_config.setBandwidth(radio_config.getBandwidth());
        mock_config.setCodingRate(radio_config.getCodingRate());
        mock_config.setPower(17);
        mock_config.setSyncWord(0x12);
        mock_config.setCRC(radio_config.getCRC());
        mock_config.setPreambleLength(radio_config.getPreambleLength());
        node->radio_config = mock_config;

        if (!BuildStack(*node)) {
            // Return an empty node as failure
            auto empty_node = std::make_shared<TestNode>();
            nodes_.push_back(empty_node);
            return *empty_node;
        }

        // Add the node to our collection and return a reference to it
        nodes_.push_back(node);
        return *node;
    }

    /**
     * @brief Build a node's hardware, radio link and protocol from its spec
     *
     * Used to create a node and to boot it again after ShutdownNode(). The
     * node keeps its address, pins, radio configuration, role and config
     * customizer, so a rebuilt node is the same device after a reset.
     *
     * @param node Node to build; its stack must not exist yet
     * @return true if the whole stack was built and configured
     */
    bool BuildStack(TestNode& node) {
        // Set test thread address to this node for correct log attribution and
        // per-node deterministic task ordering and random streams
        char addr_str[8];
        snprintf(addr_str, sizeof(addr_str), "0x%04X", node.address);
        GetRTOS().SetCurrentTaskNodeAddress(addr_str);
        bool built = BuildStackForCurrentNode(node);
        GetRTOS().SetCurrentTaskNodeAddress("0xFFFF");
        return built;
    }

    /**
     * @brief BuildStack() body, run with the test thread bound to the node
     */
    bool BuildStackForCurrentNode(TestNode& node) {
        node.hardware_manager = std::make_shared<hardware::HardwareManager>(
            node.pin_config, node.radio_config);
        node.hardware_manager->SetLocalAddress(node.address);
        Result result = node.hardware_manager->Initialize();
        if (!result) {
            std::cerr << "Failed to initialize hardware manager for "
                      << node.name << ": " << result.GetErrorMessage()
                      << std::endl;
            return false;
        }

        auto* radio_ptr = dynamic_cast<radio::RadioLibRadio*>(
            node.hardware_manager->getRadio());
        if (!radio_ptr) {
            std::cerr << "Failed to get RadioLibRadio instance for "
                      << node.name << std::endl;
            return false;
        }

        // Connect the mock radio inside RadioLibRadio to the virtual network
        node.mock_radio = &radio::GetRadioLibMockForTesting(*radio_ptr);
        node.network_adapter = ConnectRadioToNetwork(
            node.mock_radio, node.address, radio_ptr, node.radio_config);

        node.protocol = std::make_unique<protocols::LoRaMeshProtocol>();
        result = node.protocol->Init(node.hardware_manager, node.address);
        if (!result) {
            std::cerr << "Failed to initialize protocol for " << node.name
                      << ": " << result.GetErrorMessage() << std::endl;
            return false;
        }

        LoRaMeshProtocolConfig config(node.address);
        config.setNodeRole(node.node_role);
        // Tests: no duty-cycle-driven slot inflation
        config.setTargetDutyCycle(1.0f);
        if (node.config_customizer) {
            node.config_customizer(config);
        }
        ApplyModeOverrides(config);
        result = node.protocol->Configure(config);
        if (!result) {
            std::cerr << "Failed to configure protocol for " << node.name
                      << ": " << result.GetErrorMessage() << std::endl;
        }

        node.protocol->SetDataReceivedCallback(
            [node_ptr = &node](AddressType source,
                               const std::vector<uint8_t>& data) {
                auto msg_opt = BaseMessage::Create(node_ptr->address, source,
                                                   MessageType::DATA, data);
                if (msg_opt.has_value()) {
                    node_ptr->received_messages.push_back(msg_opt.value());
                }
            });

        // Record reliable-delivery outcomes for assertions
        node.protocol->GetNetworkServiceForTest()->SetDeliveryCallback(
            [node_ptr =
                 &node](const protocols::reliability::DeliveryResult& outcome) {
                node_ptr->delivery_outcomes.push_back(outcome);
            });
        return true;
    }

    /**
     * @brief Power a node off as if it lost power or reset
     *
     * Destroys the protocol (its tasks stop wherever they are, without
     * Stop()), detaches the radio from the virtual network and destroys the
     * hardware. Packets addressed to the node are dropped until BootNode().
     *
     * @param node Node to power off
     */
    void ShutdownNode(TestNode& node) {
        // A power cut stops the node's tasks wherever they are, also in a
        // delay or a deep sleep that would never let them exit on their own
        if (auto* mock = dynamic_cast<os::RTOSMock*>(&GetRTOS())) {
            char addr_str[8];
            snprintf(addr_str, sizeof(addr_str), "0x%04X", node.address);
            mock->PowerOffNodeTasks(addr_str);
        }
        node.protocol.reset();
        if (virtual_network_.IsNodeRegistered(node.address)) {
            virtual_network_.ReplaceRadio(node.address, &powered_off_receiver_);
        }
        node.hardware_manager.reset();
        node.mock_radio = nullptr;
        if (node.network_adapter != nullptr) {
            auto it = std::find_if(
                network_adapters_.begin(), network_adapters_.end(),
                [&node](const std::unique_ptr<RadioToNetworkAdapter>& a) {
                    return a.get() == node.network_adapter;
                });
            if (it != network_adapters_.end()) {
                network_adapters_.erase(it);
            }
            node.network_adapter = nullptr;
        }
    }

    /**
     * @brief Boot a powered-off node: rebuild its stack and start it
     *
     * @param node Node previously powered off with ShutdownNode()
     * @return Result of starting the protocol
     */
    Result BootNode(TestNode& node) {
        if (node.protocol) {
            return Result(LoraMesherErrorCode::kInvalidState,
                          "Node is already running");
        }
        if (!BuildStack(node)) {
            return Result(LoraMesherErrorCode::kConfigurationError,
                          "Failed to rebuild node stack");
        }
        return StartNode(node);
    }

    /**
     * @brief Create a network manager node (will create network immediately)
     *
     * @param name Node name for debugging
     * @param address Node address
     * @return TestNode& Reference to the created node
     */
    TestNode& CreateManagerNode(const std::string& name, AddressType address) {
        return CreateNode(name, address, NodeRole::NETWORK_MANAGER);
    }

    /**
     * @brief Create a joining-only node (will never create network, only join)
     *
     * @param name Node name for debugging
     * @param address Node address
     * @return TestNode& Reference to the created node
     */
    TestNode& CreateJoiningNode(const std::string& name, AddressType address) {
        return CreateNode(name, address, NodeRole::NODE_ONLY);
    }

    /**
     * @brief Connect a mock radio to the virtual network
     *
     * @param mock_radio Mock radio to connect
     * @param address Node address to use
     * @param radio_lib_instance RadioLibRadio instance for instance-aware notifications
     * @param radio_config Radio configuration for ToA calculations
     * @return The adapter now registered for @p address
     */
    RadioToNetworkAdapter* ConnectRadioToNetwork(
        radio::test::MockRadio* mock_radio, AddressType address,
        radio::RadioLibRadio* radio_lib_instance,
        const RadioConfig& radio_config) {
        // Create and track the adapter for proper cleanup
        auto adapter = std::make_unique<RadioToNetworkAdapter>(
            mock_radio, virtual_network_, address, radio_lib_instance);

        // Set the radio configuration for ToA calculations
        adapter->SetRadioConfig(radio_config);

        // A rebooted node keeps its registration and links; only its radio
        // changes
        if (!virtual_network_.ReplaceRadio(address, adapter.get())) {
            virtual_network_.RegisterNode(address, adapter.get(), radio_config);
        }

        // Store the adapter for cleanup
        RadioToNetworkAdapter* registered = adapter.get();
        network_adapters_.push_back(std::move(adapter));
        return registered;
    }

    /**
     * @brief Start a node
     *
     * @param node Node to start
     * @return Result Success if started successfully, error details otherwise
     */
    Result StartNode(TestNode& node) {
        if (!node.protocol) {
            return Result(LoraMesherErrorCode::kInvalidState,
                          "Protocol not initialized");
        }
        char addr_str[8];
        snprintf(addr_str, sizeof(addr_str), "0x%04X", node.address);
        GetRTOS().SetCurrentTaskNodeAddress(addr_str);
        Result result = node.protocol->Start();
        GetRTOS().SetCurrentTaskNodeAddress("0xFFFF");
        return result;
    }

    /**
     * @brief Stop a node
     *
     * @param node Node to stop
     * @return Result Success if stopped successfully, error details otherwise
     */
    Result StopNode(TestNode& node) {
        if (!node.protocol) {
            return Result(LoraMesherErrorCode::kInvalidState,
                          "Protocol not initialized");
        }

        // Stop() waits for the node's tasks to park, which may take until
        // the end of the current slot. It runs on a helper thread while this
        // thread advances virtual time whenever the helper is blocked waiting.
        char addr_str[8];
        snprintf(addr_str, sizeof(addr_str), "0x%04X", node.address);
        std::atomic<bool> done{false};
        Result result = Result::Success();
        std::thread stopper([&]() {
            GetRTOS().SetCurrentTaskNodeAddress(addr_str);
            result = node.protocol->Stop();
            done.store(true, std::memory_order_release);
        });

        auto* mock = dynamic_cast<os::RTOSMock*>(&GetRTOS());
        while (!done.load(std::memory_order_acquire)) {
            if (mock != nullptr &&
                mock->getTimeMode() == os::RTOSMock::TimeMode::kVirtualTime &&
                mock->HasExternalWait()) {
                // Let a just-satisfied wait return before moving the clock
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                if (done.load(std::memory_order_acquire) ||
                    !mock->HasExternalWait()) {
                    continue;
                }
                time_controller_.AdvanceTime(kStopTimeStepMs);
            } else {
                std::this_thread::yield();
            }
        }
        stopper.join();
        return result;
    }

    /**
     * @brief Waits for a condition to be met while advancing simulated time
     *
     * This function periodically advances the simulation time and checks if a
     * specified condition is met. It continues checking until either the condition
     * is satisfied or a timeout occurs.
     *
     * @param time_ms Total time to advance in milliseconds
     * @param timeout_ms Maximum time to wait for the condition in milliseconds (0 = no timeout)
     * @param check_interval_ms Interval between condition checks in milliseconds (constant)
     * @param real_sleep_ms Real sleep time between iterations in milliseconds
     * @param condition Function returning true when the wait condition is met (nullptr = no condition)
     * @return bool True if the condition was met, false if timeout occurred
     */
    bool AdvanceTime(uint32_t time_ms, uint32_t timeout_ms = 0,
                     uint32_t check_interval_ms = 10,
                     uint32_t real_sleep_ms = 0,
                     std::function<bool()> condition = nullptr) {
        // Check condition immediately before starting the loop
        if (condition && condition()) {
            return true;
        }

        // Calculate optimal time stepping parameters
        const uint32_t kEffectiveTimeoutMs =
            (timeout_ms > 0) ? timeout_ms : time_ms;
        const uint32_t kOptimalTimeStepMs = check_interval_ms;
        // CalculateOptimalTimeStep(
        //     time_ms, kEffectiveTimeoutMs, check_interval_ms);

        uint32_t elapsed_ms = 0;

        LOG_DEBUG(
            "Starting time advancement: total=%u ms, timeout=%u ms, step=%u ms",
            time_ms, kEffectiveTimeoutMs, kOptimalTimeStepMs);

        // Continue checking until timeout or condition is met
        while (elapsed_ms < kEffectiveTimeoutMs) {
            // Calculate time to advance in this iteration
            const uint32_t time_to_advance = std::max<uint32_t>(
                1, std::min(kOptimalTimeStepMs, MaxTimeStepMs()));

            // Advance simulation time
            time_controller_.AdvanceTime(time_to_advance);
            elapsed_ms += time_to_advance;
            OnTimeAdvanced();

            // Minimal real sleep to allow tasks to execute
            if (real_sleep_ms > 0) {
                std::this_thread::sleep_for(
                    std::chrono::milliseconds(real_sleep_ms));
            }

            // Check if condition is met
            if (condition && condition()) {
                return true;
            }
        }

        return !condition;  // Timeout occurred
    }

    /**
     * @brief Called after every AdvanceTime() step
     *
     * Lets a fixture act at exact virtual instants (for example power a node
     * on), together with MaxTimeStepMs().
     */
    virtual void OnTimeAdvanced() {}

    /**
     * @brief Longest step AdvanceTime() may take next
     */
    virtual uint32_t MaxTimeStepMs() const {
        return std::numeric_limits<uint32_t>::max();
    }

    /**
     * @brief Calculate optimal time step for AdvanceTime function
     *
     * @param total_time_ms Total time to advance
     * @param timeout_ms Timeout for condition checking
     * @param check_interval_ms Desired check interval
     * @return Optimal time step in milliseconds
     */
    uint32_t CalculateOptimalTimeStep(uint32_t /* total_time_ms */,
                                      uint32_t timeout_ms,
                                      uint32_t check_interval_ms) {
        // Always use check_interval_ms as the base, but optimize for performance
        uint32_t base_step = std::max(check_interval_ms, 1u);

        // For timeout mode, we need to balance responsiveness with performance
        if (timeout_ms > 0) {
            // Use larger steps for better performance, but not too large
            // that we miss the condition check window
            uint32_t efficient_step = std::min(base_step * 2, 50u);
            return std::min(efficient_step,
                            timeout_ms / 10);  // At least 10 checks
        }

        // For non-timeout mode, use check_interval_ms directly
        return base_step;
    }

    /**
     * @brief Get the guard time used by the protocol
     * 
     * @param node Node to get the guard time for
     * @return Guard time in milliseconds
     */
    uint32_t GetGuardTime(TestNode& node) const {
        return node.protocol->GetServiceConfiguration()
            .network_config.guard_time_ms;
    }

    /**
     * @brief Get the discovery timeout period used by the protocol
     *
     * @return Discovery timeout in milliseconds
     */
    uint32_t GetDiscoveryTimeout(TestNode& node) {
        return node.protocol->GetDiscoveryTimeout();
    }

    /**
     * @brief Get the superframe duration
     * 
     * @return Superframe duration in milliseconds
     */
    uint32_t GetSuperframeDuration(TestNode& node) {
        auto slot_duration = GetSlotDuration(node);
        auto slot_table = node.protocol->GetSlotTable();
        return slot_table.size() * slot_duration;
    }

    /**
     * @brief Get the slot duration used by the protocol
     *
     * @return Slot duration in milliseconds
     */
    uint32_t GetSlotDuration(TestNode& node) {
        // Return the Slot duration
        return node.protocol->GetSlotDuration();
    }

    /**
     * @brief Set link status between two nodes
     *
     * @param node1 First node
     * @param node2 Second node
     * @param active Whether the link should be active
     */
    void SetLinkStatus(const TestNode& node1, const TestNode& node2,
                       bool active) {
        virtual_network_.SetLinkStatus(node1.address, node2.address, active);
    }

    /**
     * @brief Set a unidirectional link between two nodes
     *
     * Only affects transmissions from 'from' to 'to'.
     */
    void SetDirectionalLink(const TestNode& from, const TestNode& to,
                            bool active) {
        virtual_network_.SetDirectionalLink(from.address, to.address, active);
    }

    /**
     * @brief Set message delay between two nodes
     *
     * @param node1 First node
     * @param node2 Second node
     * @param delay_ms Delay in milliseconds
     */
    void SetMessageDelay(const TestNode& node1, const TestNode& node2,
                         uint32_t delay_ms) {
        virtual_network_.SetMessageDelay(node1.address, node2.address,
                                         delay_ms);
    }

    /**
     * @brief Set packet loss rate for the entire network
     *
     * @param rate Loss rate (0.0 = no loss, 1.0 = all packets lost)
     */
    void SetPacketLossRate(float rate) {
        virtual_network_.SetPacketLossRate(rate);
    }

    /**
     * @brief Set per-link packet loss rate (one direction)
     */
    void SetDirectionalLinkLoss(const TestNode& from, const TestNode& to,
                                float rate) {
        virtual_network_.SetDirectionalLinkLoss(from.address, to.address, rate);
    }

    /**
     * @brief Set per-link packet loss rate (both directions)
     */
    void SetLinkLoss(const TestNode& n1, const TestNode& n2, float rate) {
        virtual_network_.SetLinkLoss(n1.address, n2.address, rate);
    }

    /**
     * @brief Send a message from one node to another
     *
     * @param from Source node
     * @param to Destination node
     * @param payload Message payload
     * @return Result Success if message was sent successfully, error details otherwise
     */
    Result SendMessage(TestNode& from, TestNode& to,
                       const std::vector<uint8_t>& payload) {
        char addr_str[8];
        snprintf(addr_str, sizeof(addr_str), "0x%04X", from.address);
        GetRTOS().SetCurrentTaskNodeAddress(addr_str);
        Result result = from.protocol->SendData(to.address, payload);
        GetRTOS().SetCurrentTaskNodeAddress("0xFFFF");
        return result;
    }

    /**
     * @brief Check if a node has received a message from another node
     *
     * @param node Node to check
     * @param from Source node address
     * @param type Message type (default: any type)
     * @return bool True if message was received, false otherwise
     */
    bool HasReceivedMessageFrom(const TestNode& node, AddressType from,
                                MessageType type = MessageType::ANY) {
        for (const auto& msg : node.received_messages) {
            if (msg.GetSource() == from &&
                (type == MessageType::ANY || msg.GetType() == type)) {
                return true;
            }
        }
        return false;
    }

    /**
     * @brief Get messages received by a node
     *
     * @param node Node to get messages for
     * @param from Source node address (default: any source)
     * @param type Message type (default: any type)
     * @return std::vector<BaseMessage> Matching messages
     */
    std::vector<BaseMessage> GetReceivedMessages(
        const TestNode& node, AddressType from = 0,
        MessageType type = MessageType::ANY) {
        std::vector<BaseMessage> result;

        for (const auto& msg : node.received_messages) {
            if ((from == 0 || msg.GetSource() == from) &&
                (type == MessageType::ANY || msg.GetType() == type)) {
                result.push_back(msg);
            }
        }

        return result;
    }

    /**
     * @brief Generate a fully connected mesh topology
     *
     * @param num_nodes Number of nodes to create
     * @param base_address Base address for nodes (default: 0x1000)
     * @param name_prefix Prefix for node names (default: "Node")
     * @param manager_index Index of the node to designate as NETWORK_MANAGER
     *                      (-1 = all nodes use AUTO role, default)
     * @return std::vector<TestNode*> Pointers to the created nodes
     */
    std::vector<TestNode*> GenerateFullMeshTopology(
        int num_nodes, AddressType base_address = 0x1000,
        const std::string& name_prefix = "Node", int manager_index = -1) {
        std::vector<TestNode*> result;

        // Create nodes with unique addresses and pin configurations
        for (int i = 0; i < num_nodes; i++) {
            std::string name = name_prefix + std::to_string(i + 1);
            AddressType address = base_address + i;

            // Determine node role based on manager_index
            NodeRole role = NodeRole::AUTO;
            if (manager_index >= 0) {
                role = (i == manager_index) ? NodeRole::NETWORK_MANAGER
                                            : NodeRole::NODE_ONLY;
            }

            // Create the node with the determined role
            CreateNode(name, address, role);

            // Find the pointer to the created node
            for (auto& node_ptr : nodes_) {
                if (node_ptr->address == address) {
                    result.push_back(node_ptr.get());
                    break;
                }
            }
        }

        // Connect all nodes to each other (fully connected mesh)
        for (size_t i = 0; i < result.size(); i++) {
            for (size_t j = i + 1; j < result.size(); j++) {
                SetLinkStatus(*result[i], *result[j], true);
            }
        }

        return result;
    }

    /**
     * @brief Generate a line topology where each node only connects to its neighbors
     *
     * @param num_nodes Number of nodes to create
     * @param base_address Base address for nodes (default: 0x1000)
     * @param name_prefix Prefix for node names (default: "Node")
     * @param manager_index Index of the node to designate as NETWORK_MANAGER
     *                      (-1 = all nodes use AUTO role, default)
     * @return std::vector<TestNode*> Pointers to the created nodes
     */
    std::vector<TestNode*> GenerateLineTopology(
        int num_nodes, AddressType base_address = 0x1000,
        const std::string& name_prefix = "Node", int manager_index = -1) {
        std::vector<TestNode*> result;

        // Create nodes with unique addresses and pin configurations
        for (int i = 0; i < num_nodes; i++) {
            std::string name = name_prefix + std::to_string(i + 1);
            AddressType address = base_address + i;

            // Determine node role based on manager_index
            NodeRole role = NodeRole::AUTO;
            if (manager_index >= 0) {
                role = (i == manager_index) ? NodeRole::NETWORK_MANAGER
                                            : NodeRole::NODE_ONLY;
            }

            // Create the node with the determined role
            CreateNode(name, address, role);

            // Find the pointer to the created node
            for (auto& node_ptr : nodes_) {
                if (node_ptr->address == address) {
                    result.push_back(node_ptr.get());
                    break;
                }
            }
        }

        // First disable all connections
        for (size_t i = 0; i < result.size(); i++) {
            for (size_t j = 0; j < result.size(); j++) {
                if (i != j) {
                    SetLinkStatus(*result[i], *result[j], false);
                }
            }
        }

        // Connect nodes in a line (each node connected only to neighbors)
        for (size_t i = 0; i < result.size() - 1; i++) {
            SetLinkStatus(*result[i], *result[i + 1], true);
        }

        return result;
    }

    /**
     * @brief Generate a star topology with one central node connected to all others
     *
     * @param num_nodes Total number of nodes including the central node
     * @param central_node_index Index of the central node (default: 0)
     * @param base_address Base address for nodes (default: 0x1000)
     * @param name_prefix Prefix for node names (default: "Node")
     * @param manager_index Index of the node to designate as NETWORK_MANAGER
     *                      (-1 = all nodes use AUTO role, default)
     * @return std::vector<TestNode*> Pointers to the created nodes
     */
    std::vector<TestNode*> GenerateStarTopology(
        int num_nodes, int central_node_index = 0,
        AddressType base_address = 0x1000,
        const std::string& name_prefix = "Node", int manager_index = -1) {
        std::vector<TestNode*> result;

        // Create nodes with unique addresses and pin configurations
        for (int i = 0; i < num_nodes; i++) {
            std::string name = name_prefix + std::to_string(i + 1);
            AddressType address = base_address + i;

            // Determine node role based on manager_index
            NodeRole role = NodeRole::AUTO;
            if (manager_index >= 0) {
                role = (i == manager_index) ? NodeRole::NETWORK_MANAGER
                                            : NodeRole::NODE_ONLY;
            }

            // Create the node with the determined role
            CreateNode(name, address, role);

            // Find the pointer to the created node
            for (auto& node_ptr : nodes_) {
                if (node_ptr->address == address) {
                    result.push_back(node_ptr.get());
                    break;
                }
            }
        }

        // First disable all connections
        for (size_t i = 0; i < result.size(); i++) {
            for (size_t j = 0; j < result.size(); j++) {
                if (i != j) {
                    SetLinkStatus(*result[i], *result[j], false);
                }
            }
        }

        // Connect central node to all others
        for (size_t i = 0; i < result.size(); i++) {
            if (i != static_cast<size_t>(central_node_index)) {
                SetLinkStatus(*result[central_node_index], *result[i], true);
            }
        }

        return result;
    }

    /**
     * @brief Create a partitioned network with two separated groups
     *
     * @param group1_size Number of nodes in first group
     * @param group2_size Number of nodes in second group
     * @param group1_base_address Base address for group 1 (default: 0x1000)
     * @param group2_base_address Base address for group 2 (default: 0x2000)
     * @return std::pair<std::vector<TestNode*>, std::vector<TestNode*>> Pointers to nodes in each group
     */
    std::pair<std::vector<TestNode*>, std::vector<TestNode*>>
    CreatePartitionedNetwork(int group1_size, int group2_size,
                             AddressType group1_base_address = 0x1000,
                             AddressType group2_base_address = 0x2000) {
        std::vector<TestNode*> group1;
        std::vector<TestNode*> group2;

        // Create first group
        for (int i = 0; i < group1_size; i++) {
            std::string name = "Group1_Node" + std::to_string(i + 1);
            AddressType address = group1_base_address + i;

            // Create the node with default unique pin configuration
            CreateNode(name, address);

            // Find the pointer to the created node
            for (auto& node_ptr : nodes_) {
                if (node_ptr->address == address) {
                    group1.push_back(node_ptr.get());
                    break;
                }
            }
        }

        // Create second group
        for (int i = 0; i < group2_size; i++) {
            std::string name = "Group2_Node" + std::to_string(i + 1);
            AddressType address = group2_base_address + i;

            // Create the node with default unique pin configuration
            CreateNode(name, address);

            // Find the pointer to the created node
            for (auto& node_ptr : nodes_) {
                if (node_ptr->address == address) {
                    group2.push_back(node_ptr.get());
                    break;
                }
            }
        }

        // Connect nodes within each group
        for (size_t i = 0; i < group1.size(); i++) {
            for (size_t j = i + 1; j < group1.size(); j++) {
                SetLinkStatus(*group1[i], *group1[j], true);
            }
        }

        for (size_t i = 0; i < group2.size(); i++) {
            for (size_t j = i + 1; j < group2.size(); j++) {
                SetLinkStatus(*group2[i], *group2[j], true);
            }
        }

        // Ensure no connections between groups
        for (auto* node1 : group1) {
            for (auto* node2 : group2) {
                SetLinkStatus(*node1, *node2, false);
            }
        }

        return {group1, group2};
    }

    /**
     * @brief Create a bridge connection between two partitioned groups
     *
     * @param group1 First group of nodes
     * @param group2 Second group of nodes
     * @param bridge_node1_index Index of node in first group to connect
     * @param bridge_node2_index Index of node in second group to connect
     */
    void CreateBridgeBetweenGroups(const std::vector<TestNode*>& group1,
                                   const std::vector<TestNode*>& group2,
                                   size_t bridge_node1_index = 0,
                                   size_t bridge_node2_index = 0) {
        if (bridge_node1_index >= group1.size() ||
            bridge_node2_index >= group2.size()) {
            std::cerr << "Invalid bridge node indices" << std::endl;
            return;
        }

        // Create a link between the bridge nodes
        SetLinkStatus(*group1[bridge_node1_index], *group2[bridge_node2_index],
                      true);
    }

    /**
     * @brief Find the network manager node in a collection of nodes
     *
     * @param nodes Collection of nodes to search
     * @return TestNode* Pointer to the network manager node, or nullptr if none found
     */
    TestNode* FindNetworkManager(const std::vector<TestNode*>& nodes) {
        for (auto* node : nodes) {
            if (node->protocol->GetState() ==
                protocols::lora_mesh::INetworkService::ProtocolState::
                    NETWORK_MANAGER) {
                return node;
            }
        }
        return nullptr;
    }

    /**
     * @brief Wait for network formation to complete
     *
     * This advances time until the network has formed with the expected
     * number of nodes in NORMAL_OPERATION state.
     *
     * @param nodes Nodes to check
     * @param expected_normal_nodes Number of nodes expected to be in NORMAL_OPERATION state
     * @param check_interval_ms Interval between checks (default: 100ms)
     * @return bool True if network formed as expected, false otherwise
     */
    bool WaitForNetworkFormation(const std::vector<TestNode*>& nodes,
                                 int expected_normal_nodes,
                                 uint32_t check_interval_ms = 0) {

        auto* first_node = nodes.front();
        uint32_t timeout_ms =
            GetDiscoveryTimeout(*first_node) * (nodes.size() + 4);
        LOG_DEBUG("Using default timeout of %u ms for network formation",
                  timeout_ms);

        uint32_t step_ms = std::max(check_interval_ms, 50u);

        uint32_t elapsed = 0;

        while (elapsed < timeout_ms) {
            // Count nodes in each state
            int network_manager_count = 0;
            int normal_operation_count = 0;

            for (auto* node : nodes) {
                auto state = node->protocol->GetState();
                if (state == protocols::lora_mesh::INetworkService::
                                 ProtocolState::NETWORK_MANAGER) {
                    network_manager_count++;
                } else if (state == protocols::lora_mesh::INetworkService::
                                        ProtocolState::NORMAL_OPERATION) {
                    normal_operation_count++;
                }
            }

            // Check if network has formed as expected
            if (network_manager_count == 1 &&
                normal_operation_count == expected_normal_nodes) {
                return true;
            }

            // Advance time and try again
            AdvanceTime(step_ms);
            elapsed += step_ms;
        }

        return false;
    }

    /**
     * @brief Simulate node failure by disconnecting it from the network
     *
     * @param node Node to disconnect
     */
    void SimulateNodeFailure(TestNode& node) {
        // Disconnect node from all others
        for (auto& other_node : nodes_) {
            if (other_node->address != node.address) {
                SetLinkStatus(node, *(other_node.get()), false);
            }
        }
    }

    /**
     * @brief Simulate node recovery by reconnecting it to the network
     *
     * @param node Node to reconnect
     * @param connect_to_all Whether to connect to all nodes or just neighbors
     */
    void SimulateNodeRecovery(TestNode& node, bool connect_to_all = true) {
        if (connect_to_all) {
            // Connect node to all others
            for (auto& other_node : nodes_) {
                if (other_node->address != node.address) {
                    SetLinkStatus(node, *(other_node.get()), true);
                }
            }
        } else {
            // Find the node index in our nodes vector
            int node_index = -1;
            for (size_t i = 0; i < nodes_.size(); i++) {
                if (nodes_[i]->address == node.address) {
                    node_index = static_cast<int>(i);
                    break;
                }
            }

            if (node_index == -1) {
                return;
            }

            // Connect only to adjacent nodes if they exist
            if (node_index > 0) {
                SetLinkStatus(node, *(nodes_[node_index - 1].get()), true);
            }
            if (node_index < static_cast<int>(nodes_.size()) - 1) {
                SetLinkStatus(node, *(nodes_[node_index + 1].get()), true);
            }
        }
    }

   private:
    /**
     * @brief Set up file logging for the current test
     */
    void SetupFileLogging() {
        // Create log directory if it doesn't exist
        CreateLogDirectory();

        // Get current test info from GoogleTest
        const ::testing::TestInfo* test_info =
            ::testing::UnitTest::GetInstance()->current_test_info();
        std::string test_name = std::string(test_info->test_case_name()) + "_" +
                                std::string(test_info->name());
        // Parameterized test names contain '/'
        std::replace(test_name.begin(), test_name.end(), '/', '_');

        // Create unique log filename
        std::string log_filename = log_directory_ + "/" + test_name + ".log";

        try {
            // Create file log handler
            auto handler =
                std::make_unique<FileLogHandler>(log_filename, false, true);
            file_log_handler_ = handler.get();

            // Set the file handler as the active logger
            LOG.SetHandler(std::move(handler));

            // Log test start
            LOG_INFO("=== Test Started: %s ===", test_name.c_str());

        } catch (const std::exception& e) {
            // If file logging fails, continue with console logging
            std::cerr << "Warning: Could not set up file logging: " << e.what()
                      << std::endl;
        }
    }

    /**
     * @brief Clean up file logging after test completion
     */
    void CleanupFileLogging() {
        if (file_log_handler_ && file_log_handler_->IsOpen()) {
            // Log test end
            LOG_INFO("=== Test Completed ===");
            LOG_FLUSH();

            // Get the log filename before cleanup
            std::string log_filename = file_log_handler_->GetFilename();

            // Restore the console handler, then close the file handler here
            std::unique_ptr<LogHandler> file_handler =
                LOG.SetHandler(std::make_unique<ConsoleLogHandler>());
            file_log_handler_ = nullptr;
            file_handler.reset();

            // Print log file location for user
            std::cout << "Test log saved to: " << log_filename << std::endl;
        }
    }

    /**
     * @brief Create log directory if it doesn't exist
     */
    void CreateLogDirectory() {
        namespace fs = std::filesystem;
        if (!fs::exists(log_directory_)) {
            fs::create_directories(log_directory_);
        }
    }

   public:
    /**
     * @brief Set custom log directory
     * @param directory Directory path for log files
     */
    void SetLogDirectory(const std::string& directory) {
        log_directory_ = directory;
    }

    /**
     * @brief Get current log file path
     * @return Path to current log file, or empty string if not logging to file
     */
    std::string GetLogFilePath() const {
        if (file_log_handler_ && file_log_handler_->IsOpen()) {
            return file_log_handler_->GetFilename();
        }
        return "";
    }
};

}  // namespace test
}  // namespace loramesher