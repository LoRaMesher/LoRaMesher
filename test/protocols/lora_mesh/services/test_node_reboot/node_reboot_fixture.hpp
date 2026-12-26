/**
 * @file node_reboot_fixture.hpp
 * @brief Fixture that reboots nodes of a simulated mesh and checks recovery
 *
 * A reboot powers a node off (its protocol and hardware are destroyed, packets
 * addressed to it are lost), lets virtual time pass and builds a new stack for
 * the same device. Each node owns a MemoryStateStore that outlives its
 * reboots, emulating the RTC memory or flash a real device keeps its snapshot
 * in, so the same harness covers OTA reboots and deep sleep.
 */
#pragma once

#include <algorithm>
#include <atomic>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "../test_routing/routing_test_fixture.hpp"
#include "os/rtos_mock.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "security/build_options.hpp"
#include "security/memory_security_store.hpp"
#include "types/storage/memory_state_store.hpp"

namespace loramesher {
namespace test {

/**
 * @brief MemoryStateStore with an optional capacity
 *
 * Like the RTC memory of a real device, it refuses a blob larger than its
 * capacity and keeps what it held before.
 */
class LimitedStateStore : public storage::MemoryStateStore {
   public:
    Result Save(std::span<const uint8_t> data) override {
        if (data.size() > capacity_) {
            last_rejected_size_ = data.size();
            ++rejected_saves_;
            return Result(LoraMesherErrorCode::kBufferOverflow,
                          "State does not fit in the store");
        }
        last_saved_size_ = data.size();
        Result saved = MemoryStateStore::Save(data);
        if (saved && saves_fail_after_writing_) {
            ++failed_saves_;
            return Result(LoraMesherErrorCode::kHardwareError,
                          "State write reported an error");
        }
        return saved;
    }

    void Clear() override {
        if (!clears_refused_) {
            MemoryStateStore::Clear();
        }
    }

    /// Make Save() write the blob and then report an error
    void FailSavesAfterWriting(bool fail) { saves_fail_after_writing_ = fail; }

    /// Make Clear() leave the blob in the store
    void RefuseClears(bool refuse) { clears_refused_ = refuse; }

    /// Number of Save() calls that wrote the blob and reported an error
    size_t GetFailedSaves() const { return failed_saves_; }

    std::optional<std::vector<uint8_t>> Load() override {
        if (loads_refused_) {
            return std::nullopt;
        }
        return MemoryStateStore::Load();
    }

    /// Make Load() return nothing while the blob stays in the store, as RTC
    /// memory does after a reset that is neither a software reset nor a
    /// deep-sleep wake-up
    void RefuseLoads(bool refuse) { loads_refused_ = refuse; }

    /// Refuse every blob larger than @p capacity bytes from now on
    void SetCapacity(size_t capacity) { capacity_ = capacity; }

    size_t GetCapacity() const { return capacity_; }

    /// Size of the last blob saved (0 before the first)
    size_t GetLastSavedSize() const { return last_saved_size_; }

    /// Size of the last blob refused (0 before the first)
    size_t GetLastRejectedSize() const { return last_rejected_size_; }

    /// Number of Save() calls refused for their size
    size_t GetRejectedSaves() const { return rejected_saves_; }

   private:
    std::atomic<size_t> capacity_{std::numeric_limits<size_t>::max()};
    std::atomic<size_t> last_saved_size_{0};
    std::atomic<size_t> last_rejected_size_{0};
    std::atomic<size_t> rejected_saves_{0};
    std::atomic<bool> loads_refused_{false};
    std::atomic<bool> saves_fail_after_writing_{false};
    std::atomic<bool> clears_refused_{false};
    std::atomic<size_t> failed_saves_{0};
};

class NodeRebootFixture : public RoutingTestFixture {
   public:
    enum class Topology {
        kLine,      ///< Node i linked to node i+1; the manager is at one end
        kStar,      ///< Every node linked to the manager only
        kFullMesh,  ///< Every node linked to every other node
    };

    /**
     * @brief Shape of the network under test; node 0 is the manager
     */
    struct NetworkSpec {
        Topology topology = Topology::kLine;
        int node_count = 4;
        /// Role of the nodes other than the manager
        NodeRole member_role = NodeRole::AUTO;
        /// Give every node a state store so reboots are warm restarts
        bool with_store = true;
        /// Target TX duty cycle; lower values give longer superframes
        float target_duty_cycle = 1.0f;
        /// Deep-sleep policy of the members (none: they never deep-sleep)
        std::optional<power::DeepSleepPolicy> member_deep_sleep;
        /// Members light-sleep through SLEEP runs (the manager never sleeps)
        bool member_light_sleep = false;
        /// Error of the members' light-sleep clock (parts per million)
        int32_t member_light_sleep_clock_ppm = 0;
        /// Data band order the manager is configured with
        DataBandOrder manager_data_band_order = DataBandOrder::ASCENDING;
        /// Data band order the members are configured with
        DataBandOrder member_data_band_order = DataBandOrder::ASCENDING;
        /// Every node runs in authenticated mode with one network key
        bool authenticated = false;
        /// Applied last to the protocol configuration of every node
        std::function<void(LoRaMeshProtocolConfig&)> extra_config;
    };

   protected:
    using ProtocolState = protocols::lora_mesh::INetworkService::ProtocolState;

    /// Address of node i is kBaseAddress + i
    static constexpr AddressType kBaseAddress = 0x1000;
    /// Health checks with this manager accept any single network manager
    static constexpr AddressType kAnyManager = 0;
    /// Payload marker of the data messages sent by ExpectDataFlows()
    static constexpr uint8_t kDataMarker = 0xD7;

    /**
     * @brief Create and link the nodes of @p spec, without starting them
     */
    std::vector<TestNode*> BuildNetwork(const NetworkSpec& spec) {
        spec_ = spec;
        std::vector<TestNode*> nodes;
        for (int i = 0; i < spec.node_count; ++i) {
            const AddressType address =
                static_cast<AddressType>(kBaseAddress + i);
            const NodeRole role =
                (i == 0) ? NodeRole::NETWORK_MANAGER : spec.member_role;
            if (spec.with_store) {
                stores_[address] = std::make_shared<LimitedStateStore>();
            }
#if LORAMESHER_ENABLE_AUTHENTICATED_MODE
            if (spec.authenticated) {
                security_stores_[address] =
                    std::make_shared<security::MemorySecurityStore>();
            }
#endif
            TestNode& node =
                CreateNode("Node" + std::to_string(i), address, role,
                           PinConfig(), RadioConfig(), MakeCustomizer(address));
            nodes.push_back(&node);
        }
        for (size_t i = 0; i < nodes.size(); ++i) {
            for (size_t j = i + 1; j < nodes.size(); ++j) {
                SetLinkStatus(*nodes[i], *nodes[j], IsLinked(spec, i, j));
            }
        }
        if (spec.member_light_sleep_clock_ppm != 0) {
            for (size_t i = 1; i < nodes.size(); ++i) {
                SetLightSleepClockError(*nodes[i],
                                        spec.member_light_sleep_clock_ppm);
            }
        }
        return nodes;
    }

    /// Make the light-sleep clock of @p node run @p ppm fast (or slow)
    static void SetLightSleepClockError(const TestNode& node, int32_t ppm) {
        char addr_str[8];
        snprintf(addr_str, sizeof(addr_str), "0x%04X", node.address);
        static_cast<os::RTOSMock*>(&GetRTOS())
            ->SetSleepClockError(addr_str, ppm);
    }

    /// End every light sleep of @p node after at most @p real_ms
    static void SetLightSleepWakeAfter(const TestNode& node, uint32_t real_ms) {
        char addr_str[8];
        snprintf(addr_str, sizeof(addr_str), "0x%04X", node.address);
        static_cast<os::RTOSMock*>(&GetRTOS())
            ->SetLightSleepWakeAfter(addr_str, real_ms);
    }

    /**
     * @brief Start every node and wait until the network is healthy
     *
     * Records the network id, the superframe duration and every member's
     * control slot so later checks can compare against them.
     */
    void StartAndFormNetwork(const std::vector<TestNode*>& nodes) {
        for (auto* node : nodes) {
            ASSERT_TRUE(StartNode(*node));
        }
        ASSERT_TRUE(WaitForHealthyNetwork(nodes, nodes.front()->address,
                                          FormationBudgetMs(nodes)))
            << DescribeNetwork(nodes);
        superframe_ms_ = nodes.front()->protocol->GetSuperframeDuration();
        discovery_timeout_ms_ = GetDiscoveryTimeout(*nodes.front());
        formed_network_id_ = NetworkIdOf(*nodes.front());
        formed_control_slots_ = ControlSlotsOf(nodes);
        unexpected_managers_.clear();
    }

    /// The protocol configuration customizer of the node at @p address
    std::function<void(LoRaMeshProtocolConfig&)> MakeCustomizer(
        AddressType address) {
        return [this, address](LoRaMeshProtocolConfig& config) {
            config.setTargetDutyCycle(spec_.target_duty_cycle);
            config.setDataBandOrder(address == kBaseAddress
                                        ? spec_.manager_data_band_order
                                        : spec_.member_data_band_order);
            if (address != kBaseAddress && spec_.member_deep_sleep) {
                config.setDeepSleepPolicy(*spec_.member_deep_sleep);
            }
            if (address != kBaseAddress && spec_.member_light_sleep) {
                config.setPrepareSleepCallback(
                    [this, address](const power::SleepContext& ctx) {
                        const bool deep = ctx.requested_state ==
                                          power::PowerState::DEEP_SLEEP;
                        {
                            std::lock_guard<std::mutex> lock(
                                sleep_requests_mutex_);
                            sleep_requests_[address].push_back(
                                ctx.requested_state);
                        }
                        return power::SleepResult{!(deep && veto_deep_sleep_)};
                    });
            }
            auto it = stores_.find(address);
            if (it != stores_.end()) {
                config.setStateStore(it->second);
            }
#if LORAMESHER_ENABLE_AUTHENTICATED_MODE
            auto security_it = security_stores_.find(address);
            if (security_it != security_stores_.end()) {
                config.setNetworkKey(kTestNetworkKey);
                config.setSecurityStore(security_it->second);
            }
#endif
            if (spec_.extra_config) {
                spec_.extra_config(config);
            }
        };
    }

    static bool IsLinked(const NetworkSpec& spec, size_t i, size_t j) {
        switch (spec.topology) {
            case Topology::kLine:
                return j == i + 1;
            case Topology::kStar:
                return i == 0;
            case Topology::kFullMesh:
                return true;
        }
        return false;
    }

    // ------------------------------------------------------------------
    // Reboots
    // ------------------------------------------------------------------

    /**
     * @brief Save a node's state into its store, as before a planned reset
     */
    Result SaveNodeState(TestNode& node) {
        BindTestThread(node);
        Result result = node.protocol->SaveState();
        GetRTOS().SetCurrentTaskNodeAddress("0xFFFF");
        return result;
    }

    /**
     * @brief Power-cycle the given nodes
     *
     * Every node optionally saves its state, then all go down together, stay
     * off for @p downtime_ms and boot in the given order, @p boot_stagger_ms
     * apart.
     */
    void RebootNodes(const std::vector<TestNode*>& nodes, uint32_t downtime_ms,
                     bool save_state, uint32_t boot_stagger_ms = 0) {
        if (save_state) {
            for (auto* node : nodes) {
                ASSERT_TRUE(SaveNodeState(*node)) << node->name;
            }
        }
        for (auto* node : nodes) {
            ShutdownNode(*node);
        }
        AdvanceTime(downtime_ms);
        for (size_t i = 0; i < nodes.size(); ++i) {
            if (i > 0 && boot_stagger_ms > 0) {
                AdvanceTime(boot_stagger_ms);
            }
            ASSERT_TRUE(BootNode(*nodes[i])) << nodes[i]->name;
        }
    }

    void RebootNode(TestNode& node, uint32_t downtime_ms, bool save_state) {
        RebootNodes({&node}, downtime_ms, save_state);
    }

    // ------------------------------------------------------------------
    // Deep sleep
    // ------------------------------------------------------------------

    /**
     * @brief Power off the nodes that asked to deep-sleep, boot sleepers due
     *
     * A node that deep-sleeps is powered off at once and boots again exactly
     * when its timer would wake it (plus extra_wake_delay_ms_), with its
     * protocol clock restarted at 0 as after a real reset.
     */
    void OnTimeAdvanced() override {
        auto* mock = static_cast<os::RTOSMock*>(&GetRTOS());
        for (const auto& request : mock->TakeDeepSleepRequests()) {
            TestNode* node = FindNodeByTaskAddress(request.node_address);
            if (node == nullptr || !node->protocol) {
                ADD_FAILURE() << "Deep sleep requested by unknown node "
                              << request.node_address;
                continue;
            }
            // A node only deep-sleeps on a schedule a beacon just confirmed
            BindTestThread(*node);
            if (!node->protocol->GetNetworkServiceForTest()
                     ->HeardSyncBeaconThisSuperframe()) {
                ++sleeps_without_beacon_[node->address];
            }
            if (node->protocol->GetNetworkServiceForTest()
                    ->GetReliablePendingCount() != 0) {
                ++sleeps_with_reliable_pending_[node->address];
            }
            GetRTOS().SetCurrentTaskNodeAddress("0xFFFF");

            ShutdownNode(*node);
            mock->ResetNodeTickCount(request.node_address);
            uint64_t delay_ms = extra_wake_delay_ms_;
            if (next_wake_delay_ms_) {
                delay_ms += *next_wake_delay_ms_;
                next_wake_delay_ms_.reset();
            }
            sleeping_[node->address] = request.wake_at_ms + delay_ms;
            sleep_lengths_ms_[node->address] =
                request.wake_at_ms + delay_ms - mock->getVirtualTime();
            ++deep_sleeps_[node->address];
        }

        const uint64_t now = mock->getVirtualTime();
        for (auto it = sleeping_.begin(); it != sleeping_.end();) {
            if (it->second > now) {
                ++it;
                continue;
            }
            TestNode& node = NodeAt(it->first);
            it = sleeping_.erase(it);
            WakeFromDeepSleep(node);
        }
    }

    /// Steps never pass the boot time of a sleeping node
    uint32_t MaxTimeStepMs() const override {
        const uint64_t now =
            static_cast<os::RTOSMock*>(&GetRTOS())->getVirtualTime();
        uint64_t step = std::numeric_limits<uint32_t>::max();
        for (const auto& [address, wake_at] : sleeping_) {
            step = std::min<uint64_t>(step, wake_at > now ? wake_at - now : 1);
        }
        return static_cast<uint32_t>(step);
    }

    /**
     * @brief Boot a node at the end of its deep sleep
     *
     * Records whether it resumed its membership (normal operation right after
     * Start()) or fell back to a warm restart.
     */
    void WakeFromDeepSleep(TestNode& node) {
        // A reset restarts the protocol clock
        BindTestThread(node);
        GetRTOS().ContinueTickCountFrom(0);
        GetRTOS().SetCurrentTaskNodeAddress("0xFFFF");

        // The sleep clock gained time while the node slept, and lost it
        // every third sleep: errors add up until a beacon resynchronizes.
        // A clock off by sleep_clock_ppm_ gains in proportion to the sleep.
        if (sleep_clock_error_ms_ != 0 || sleep_clock_ppm_ != 0) {
            int64_t& offset_us = sleep_clock_offsets_us_[node.address];
            const int64_t sign =
                (CountOf(deep_sleeps_, node.address) % 3 == 0) ? -1 : 1;
            offset_us +=
                sign * static_cast<int64_t>(sleep_clock_error_ms_) * 1000;
            offset_us += static_cast<int64_t>(sleep_lengths_ms_[node.address]) *
                         sleep_clock_ppm_ / 1000;
            char addr_str[8];
            snprintf(addr_str, sizeof(addr_str), "0x%04X", node.address);
            static_cast<os::RTOSMock*>(&GetRTOS())
                ->SetPersistentClockOffset(addr_str, offset_us);
        }

        Result result = BootNode(node);
        if (!result) {
            ADD_FAILURE() << node.name << " failed to boot from deep sleep: "
                          << result.GetErrorMessage();
            return;
        }
        if (member_awake_clock_ppm_ != 0) {
            node.protocol->GetNetworkServiceForTest()
                ->SetAwakeClockTolerancePpm(member_awake_clock_ppm_);
        }
        if (node.protocol->GetState() == ProtocolState::NORMAL_OPERATION) {
            ++resumed_boots_[node.address];
        } else {
            ++fallback_boots_[node.address];
        }
    }

    /// Sleeps the prepare-sleep callback of @p node was asked for, in order
    std::vector<power::PowerState> SleepRequestsOf(const TestNode& node) {
        std::lock_guard<std::mutex> lock(sleep_requests_mutex_);
        auto it = sleep_requests_.find(node.address);
        return it == sleep_requests_.end() ? std::vector<power::PowerState>{}
                                           : it->second;
    }

    /// True while @p node is in deep sleep
    bool IsSleeping(const TestNode& node) const {
        return sleeping_.count(node.address) != 0;
    }

    /// Advance time until @p node is awake (immediately if it is)
    bool WaitUntilAwake(TestNode& node) {
        return AdvanceTime(superframe_ms_ * 4, superframe_ms_ * 4, kStepMs, 0,
                           [&]() { return node.protocol != nullptr; });
    }

    static size_t CountOf(const std::map<AddressType, size_t>& counts,
                          AddressType address) {
        auto it = counts.find(address);
        return it == counts.end() ? 0 : it->second;
    }

    // ------------------------------------------------------------------
    // Network health
    // ------------------------------------------------------------------

    static uint16_t NetworkIdOf(TestNode& node) {
        return node.protocol->GetNetworkServiceForTest()->GetNetworkId();
    }

    static uint8_t ControlSlotOf(TestNode& node) {
        return node.protocol->GetNetworkServiceForTest()
            ->GetMyControlSlotIndex();
    }

    static std::map<AddressType, uint8_t> ControlSlotsOf(
        const std::vector<TestNode*>& nodes) {
        std::map<AddressType, uint8_t> slots;
        for (auto* node : nodes) {
            slots[node->address] = ControlSlotOf(*node);
        }
        return slots;
    }

    /**
     * @brief Whether the running @p nodes form one healthy network
     *
     * Healthy means: @p manager (any node with kAnyManager) is the only
     * network manager and every other
     * node is in normal operation; all nodes agree on the manager and on one
     * non-zero network id (@p network_id when non-zero); every member received
     * the manager's sync beacon of the previous superframe; control slots are
     * unique and inside the manager's control band; every node has an active
     * route to every other node.
     */
    bool IsHealthy(const std::vector<TestNode*>& nodes, AddressType manager,
                   uint16_t network_id = 0) {
        last_unhealthy_reason_ = FindHealthProblem(nodes, manager, network_id);
        return last_unhealthy_reason_.empty();
    }

    /**
     * @brief First reason the network is not healthy (empty when healthy)
     */
    std::string FindHealthProblem(const std::vector<TestNode*>& nodes,
                                  AddressType manager, uint16_t network_id) {
        TestNode* manager_node = nullptr;
        int manager_count = 0;
        for (auto* node : nodes) {
            if (!node->protocol) {
                if (IsSleeping(*node)) {
                    continue;
                }
                return node->name + " is powered off";
            }
            const bool is_manager = manager == kAnyManager
                                        ? node->protocol->GetState() ==
                                              ProtocolState::NETWORK_MANAGER
                                        : node->address == manager;
            if (is_manager) {
                manager_node = node;
                ++manager_count;
            }
        }
        if (manager_node == nullptr) {
            return "no manager in the network";
        }
        if (manager_count > 1) {
            return std::to_string(manager_count) + " network managers";
        }
        manager = manager_node->address;
        healthy_manager_ = manager_node;

        const uint16_t expected_id =
            network_id != 0 ? network_id : NetworkIdOf(*manager_node);
        if (expected_id == 0) {
            return "manager has no network id";
        }
        const uint8_t band = manager_node->protocol->GetNetworkServiceForTest()
                                 ->GetAllocatedControlSlots();
        std::set<uint8_t> used_slots;
        for (auto* node : nodes) {
            // A node in deep sleep keeps its place: the others still route to
            // it, and it is checked again once it is awake
            if (!node->protocol) {
                continue;
            }
            const ProtocolState expected_state =
                node == manager_node ? ProtocolState::NETWORK_MANAGER
                                     : ProtocolState::NORMAL_OPERATION;
            if (node->protocol->GetState() != expected_state) {
                return node->name + " is in state " +
                       std::to_string(
                           static_cast<int>(node->protocol->GetState()));
            }
            if (node->protocol->GetNetworkManager() != manager) {
                return node->name + " follows another manager";
            }
            if (NetworkIdOf(*node) != expected_id) {
                return node->name + " is in another network";
            }
            // Members must follow the manager's current superframe: the
            // counter is 0 unless a superframe ended without its beacon
            const uint8_t missed = node->protocol->GetNetworkServiceForTest()
                                       ->GetMissedSyncBeaconCount();
            if (node != manager_node && missed > 0) {
                return node->name + " missed " + std::to_string(missed) +
                       " sync beacons";
            }
            const uint8_t slot = ControlSlotOf(*node);
            if (slot >= band || !used_slots.insert(slot).second) {
                return node->name + " has control slot " +
                       std::to_string(slot) + " (band " + std::to_string(band) +
                       ")";
            }
            for (auto* other : nodes) {
                if (other != node && !HasRouteTo(*node, other->address)) {
                    return node->name + " has no active route to " +
                           other->name;
                }
            }
        }
        return "";
    }

    /**
     * @brief Advance time until IsHealthy() holds for kSettleSuperframes
     *
     * While waiting, any node other than @p manager that becomes network
     * manager is recorded in unexpected_managers_.
     */
    bool WaitForHealthyNetwork(const std::vector<TestNode*>& nodes,
                               AddressType manager, uint32_t budget_ms,
                               uint16_t network_id = 0) {
        // Converged means healthy for kSettleSuperframes in a row: a joining
        // node can change the network depth and with it the slot layout,
        // which costs the deepest nodes a beacon or two
        uint32_t healthy_since = 0;
        bool healthy = false;
        return AdvanceTime(budget_ms, budget_ms, kStepMs, 0, [&]() {
            RecordUnexpectedManagers(nodes, manager);
            const uint32_t now = GetRTOS().getTickCount();
            if (!IsHealthy(nodes, manager, network_id)) {
                healthy = false;
                return false;
            }
            if (!healthy) {
                healthy = true;
                healthy_since = now;
            }
            return now - healthy_since >= SettleTimeMs(nodes, manager);
        });
    }

    /// Time a network must stay healthy to count as converged
    uint32_t SettleTimeMs(const std::vector<TestNode*>& nodes,
                          AddressType manager) {
        uint32_t superframe_ms = superframe_ms_;
        for (auto* node : nodes) {
            if (node->address == manager && node->protocol) {
                superframe_ms = node->protocol->GetSuperframeDuration();
            }
        }
        return superframe_ms * kSettleSuperframes;
    }

    /**
     * @brief Require IsHealthy() to hold at every step for @p duration_ms
     *
     * @return true if the network stayed healthy the whole time
     */
    bool StaysHealthy(const std::vector<TestNode*>& nodes, AddressType manager,
                      uint32_t duration_ms, uint16_t network_id = 0) {
        uint32_t elapsed = 0;
        while (elapsed < duration_ms) {
            AdvanceTime(kStepMs);
            elapsed += kStepMs;
            RecordUnexpectedManagers(nodes, manager);
            if (!IsHealthy(nodes, manager, network_id)) {
                return false;
            }
        }
        return true;
    }

    void RecordUnexpectedManagers(const std::vector<TestNode*>& nodes,
                                  AddressType manager) {
        if (manager == kAnyManager) {
            return;
        }
        for (auto* node : nodes) {
            if (node->protocol && node->address != manager &&
                node->protocol->GetState() == ProtocolState::NETWORK_MANAGER) {
                unexpected_managers_.insert(node->address);
            }
        }
    }

    /**
     * @brief Send @p count unicast messages and count how many arrive once
     *
     * @return Number of distinct messages delivered to @p to
     */
    size_t ExpectDataFlows(TestNode& from, TestNode& to, uint8_t count) {
        const uint8_t tag = next_data_tag_++;
        const auto delivered = [&]() {
            std::set<uint8_t> seen;
            size_t total = 0;
            for (const auto& msg : to.received_messages) {
                const auto payload = msg.GetPayload();
                if (msg.GetSource() == from.address && payload.size() == 3 &&
                    payload[0] == kDataMarker && payload[1] == tag) {
                    seen.insert(payload[2]);
                    ++total;
                }
            }
            EXPECT_EQ(total, seen.size())
                << "Duplicate delivery " << from.name << " -> " << to.name;
            return seen.size();
        };

        for (uint8_t i = 0; i < count; ++i) {
            // An application only runs while its node is awake
            EXPECT_TRUE(WaitUntilAwake(from)) << from.name;
            EXPECT_TRUE(SendMessage(from, to, {kDataMarker, tag, i}))
                << from.name << " -> " << to.name;
            // One message per superframe stays within a node's data slots
            AdvanceTime(superframe_ms_);
        }
        AdvanceTime(DataBudgetMs(), DataBudgetMs(), kStepMs, 0,
                    [&]() { return delivered() == count; });
        return delivered();
    }

    // ------------------------------------------------------------------
    // Budgets
    // ------------------------------------------------------------------

    uint32_t FormationBudgetMs(const std::vector<TestNode*>& nodes) {
        const uint32_t discovery_ms = discovery_timeout_ms_ != 0
                                          ? discovery_timeout_ms_
                                          : GetDiscoveryTimeout(*nodes.front());
        return discovery_ms * static_cast<uint32_t>(nodes.size() + 4);
    }

    /// Time a network may take to become healthy again after reboots
    uint32_t RecoveryBudgetMs(const std::vector<TestNode*>& nodes) {
        return std::max<uint32_t>(FormationBudgetMs(nodes),
                                  superframe_ms_ * 60);
    }

    uint32_t DataBudgetMs() const { return superframe_ms_ * 20; }

    // ------------------------------------------------------------------
    // Diagnostics
    // ------------------------------------------------------------------

    std::string DescribeNetwork(const std::vector<TestNode*>& nodes) {
        std::ostringstream out;
        out << "Last health problem: " << last_unhealthy_reason_
            << "\nNetwork state:";
        for (auto* node : nodes) {
            out << "\n  " << node->name << " 0x" << std::hex << node->address;
            if (!node->protocol) {
                out << " powered off" << std::dec;
                continue;
            }
            out << " state=" << std::dec
                << static_cast<int>(node->protocol->GetState()) << " nm=0x"
                << std::hex << node->protocol->GetNetworkManager() << " id=0x"
                << NetworkIdOf(*node) << std::dec
                << " ctrl=" << static_cast<int>(ControlSlotOf(*node))
                << " band="
                << static_cast<int>(node->protocol->GetNetworkServiceForTest()
                                        ->GetAllocatedControlSlots())
                << " routes=" << node->protocol->GetNetworkNodes().size();
        }
        return out.str();
    }

    static constexpr uint32_t kStepMs = 15;
    static constexpr uint32_t kSettleSuperframes = 4;

    NetworkSpec spec_;
    std::map<AddressType, std::shared_ptr<LimitedStateStore>> stores_;
    /// Flash record of the authenticated mode of every node, kept across
    /// its reboots
#if LORAMESHER_ENABLE_AUTHENTICATED_MODE
    std::map<AddressType, std::shared_ptr<security::MemorySecurityStore>>
        security_stores_;
    /// Network key of the nodes in authenticated mode
    static constexpr security::Key128 kTestNetworkKey = {
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
        0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F};
#endif
    uint32_t superframe_ms_ = 0;
    uint32_t discovery_timeout_ms_ = 0;
    uint16_t formed_network_id_ = 0;
    std::map<AddressType, uint8_t> formed_control_slots_;
    std::set<AddressType> unexpected_managers_;
    /// Manager of the network the last successful IsHealthy() call checked
    TestNode* healthy_manager_ = nullptr;
    /// Why the last IsHealthy() call failed (empty when it passed)
    std::string last_unhealthy_reason_;
    uint8_t next_data_tag_ = 1;
    /// Nodes in deep sleep and the virtual time they boot at
    std::map<AddressType, uint64_t> sleeping_;
    /// Delay added to every deep-sleep wake-up (late wake-up tests)
    uint32_t extra_wake_delay_ms_ = 0;
    /// Delay added to the next deep-sleep wake-up only
    std::optional<uint32_t> next_wake_delay_ms_;
    /// Error of the sleep clock per deep sleep (see WakeFromDeepSleep())
    uint32_t sleep_clock_error_ms_ = 0;
    /// When not 0, the rate at which a member that wakes takes two awake
    /// clocks to drift apart: a short timing budget in authenticated mode
    uint32_t member_awake_clock_ppm_ = 0;
    std::map<AddressType, int64_t> sleep_clock_offsets_us_;
    /// Error of every node's sleep clock, in parts per million
    int32_t sleep_clock_ppm_ = 0;
    /// Light-sleeping members veto deep sleep (they light-sleep instead)
    std::atomic<bool> veto_deep_sleep_{false};
    /// Requests each light-sleeping member's prepare-sleep callback received
    std::mutex sleep_requests_mutex_;
    std::map<AddressType, std::vector<power::PowerState>> sleep_requests_;
    /// Real length of each node's current deep sleep
    std::map<AddressType, uint64_t> sleep_lengths_ms_;
    std::map<AddressType, size_t> deep_sleeps_;
    /// Deep sleeps entered without a beacon in the current superframe
    std::map<AddressType, size_t> sleeps_without_beacon_;
    /// Deep sleeps entered with a reliable message or group window open
    std::map<AddressType, size_t> sleeps_with_reliable_pending_;
    std::map<AddressType, size_t> resumed_boots_;
    std::map<AddressType, size_t> fallback_boots_;

   private:
    TestNode* FindNodeByTaskAddress(const std::string& task_address) {
        for (auto& node : nodes_) {
            char addr_str[8];
            snprintf(addr_str, sizeof(addr_str), "0x%04X", node->address);
            if (task_address == addr_str) {
                return node.get();
            }
        }
        return nullptr;
    }

    TestNode& NodeAt(AddressType address) {
        for (auto& node : nodes_) {
            if (node->address == address) {
                return *node;
            }
        }
        ADD_FAILURE() << "Unknown node " << address;
        return *nodes_.front();
    }

    static void BindTestThread(const TestNode& node) {
        char addr_str[8];
        snprintf(addr_str, sizeof(addr_str), "0x%04X", node.address);
        GetRTOS().SetCurrentTaskNodeAddress(addr_str);
    }
};

}  // namespace test
}  // namespace loramesher
