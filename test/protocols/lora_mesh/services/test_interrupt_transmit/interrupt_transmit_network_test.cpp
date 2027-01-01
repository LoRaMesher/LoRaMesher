/**
 * @file interrupt_transmit_network_test.cpp
 * @brief A three-node network with the interrupt-driven transmit
 *
 * The virtual network gives a frame its time on air and raises the
 * interrupt of its end at the sender. The same scenario runs with the
 * blocking transmit and with the interrupt-driven one: the frames on the
 * air must be the same bytes at the same times.
 */

#include <gtest/gtest.h>

#include <cstdio>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "../test_routing/routing_test_fixture.hpp"

namespace loramesher {
namespace test {

class InterruptTransmitNetworkTests
    : public RoutingTestFixture,
      public ::testing::WithParamInterface<bool> {
   protected:
    static constexpr int kNodeCount = 3;
    static constexpr uint32_t kStepMs = 15;
    static constexpr int kTrafficSuperframes = 6;

    /// One frame on the air: when, from which node, and its bytes
    struct AirFrame {
        uint32_t start_ms;
        uint32_t source;
        std::vector<uint8_t> bytes;

        bool operator==(const AirFrame& other) const {
            return start_ms == other.start_ms && source == other.source &&
                   bytes == other.bytes;
        }
    };

    /// Frames of the run with the blocking transmit, kept for the other run
    static std::vector<AirFrame> blocking_frames_;

    std::vector<TestNode*> line_;
    std::vector<uint8_t> payload_ = std::vector<uint8_t>(20, 0x5A);
    std::mutex frames_mutex_;
    std::vector<AirFrame> frames_;

    void TearDown() override {
        virtual_network_.SetTransmitObserver(nullptr);
        RoutingTestFixture::TearDown();
    }

    void CreateLine(bool interrupt_driven) {
        for (int i = 0; i < kNodeCount; i++) {
            const AddressType address = static_cast<AddressType>(0x2000 + i);
            TestNode& node = CreateNode(
                "N" + std::to_string(i + 1), address,
                i == 0 ? NodeRole::NETWORK_MANAGER : NodeRole::NODE_ONLY,
                PinConfig(), RadioConfig(),
                [interrupt_driven](LoRaMeshProtocolConfig& config) {
                    config.setInterruptDrivenTransmit(interrupt_driven);
                });
            line_.push_back(&node);
        }
        for (int i = 0; i < kNodeCount; i++) {
            for (int j = i + 1; j < kNodeCount; j++) {
                SetLinkStatus(*line_[i], *line_[j], j == i + 1);
            }
        }
    }

    void RecordFrames() {
        frames_.reserve(4096);
        virtual_network_.SetTransmitObserver(
            [this](uint32_t source, uint32_t start_ms, uint32_t /*toa_ms*/,
                   const std::vector<uint8_t>& data) {
                std::lock_guard<std::mutex> lock(frames_mutex_);
                frames_.push_back(AirFrame{start_ms, source, data});
            });
    }

    size_t FramesFrom(AddressType address) {
        std::lock_guard<std::mutex> lock(frames_mutex_);
        size_t count = 0;
        for (const AirFrame& frame : frames_) {
            if (frame.source == address) {
                count++;
            }
        }
        return count;
    }

    void FormNetwork() {
        for (TestNode* node : line_) {
            ASSERT_TRUE(StartNode(*node)) << "Failed to start " << node->name;
        }
        bool formed = false;
        for (int attempt = 0; attempt < 6 && !formed; attempt++) {
            formed = WaitForNetworkFormation(line_, kNodeCount - 1);
        }
        ASSERT_TRUE(formed) << "Network did not form";
        bool converged = false;
        for (int attempt = 0; attempt < 6 && !converged; attempt++) {
            converged = WaitForRoutingStabilization(line_);
        }
        ASSERT_TRUE(converged) << "Routing did not converge";
    }

    /// One superframe of application traffic, then the superframe itself
    void RunTrafficSuperframe(int index, uint32_t superframe_ms) {
        TestNode& first = *line_.front();
        TestNode& last = *line_.back();
        first.protocol->SendData(last.address, payload_);
        last.protocol->SendData(first.address, payload_);
        if (index % 2 == 0) {
            line_[1]->protocol->SendReliable(last.address, payload_, 3, 0);
        } else {
            line_[1]->protocol->SendBroadcast(payload_);
        }
        AdvanceTime(superframe_ms, 0, kStepMs);
    }

    size_t ReceivedTotal() const {
        size_t total = 0;
        for (const TestNode* node : line_) {
            total += node->received_messages.size();
        }
        return total;
    }

    void PrintStats(const char* label) {
        for (TestNode* node : line_) {
            const auto stats = node->protocol->GetInterruptTransmitStats();
            std::printf(
                "TXIRQ %s %s frames_on_air=%zu started=%u completed=%u "
                "timed_out=%u deferred=%u\n",
                label, node->name.c_str(), FramesFrom(node->address),
                static_cast<unsigned>(stats.started),
                static_cast<unsigned>(stats.completed),
                static_cast<unsigned>(stats.timed_out),
                static_cast<unsigned>(stats.deferred));
        }
    }
};

std::vector<InterruptTransmitNetworkTests::AirFrame>
    InterruptTransmitNetworkTests::blocking_frames_;

TEST_P(InterruptTransmitNetworkTests, SameFramesOnTheAirInBothModes) {
    const bool interrupt_driven = GetParam();
    CreateLine(interrupt_driven);
    RecordFrames();
    ASSERT_NO_FATAL_FAILURE(FormNetwork());

    const uint32_t superframe_ms = GetSuperframeDuration(*line_.front());
    const size_t received_before = ReceivedTotal();
    for (int i = 0; i < kTrafficSuperframes; i++) {
        RunTrafficSuperframe(i, superframe_ms);
    }
    // Let the last frame leave the air
    AdvanceTime(superframe_ms, 0, kStepMs);
    const size_t delivered = ReceivedTotal() - received_before;
    virtual_network_.SetTransmitObserver(nullptr);

    PrintStats(interrupt_driven ? "interrupt" : "blocking");
    std::printf("TXIRQ interrupt_driven=%d frames_on_air=%zu delivered=%zu\n",
                interrupt_driven ? 1 : 0, frames_.size(), delivered);

    // Unicast in both directions and the reliable or broadcast message of
    // every superframe reached their receivers
    EXPECT_GE(delivered, static_cast<size_t>(2 * kTrafficSuperframes));

    for (TestNode* node : line_) {
        const auto stats = node->protocol->GetInterruptTransmitStats();
        if (interrupt_driven) {
            // Every frame of the node was started without waiting for its
            // end, and the interrupt of the radio ended it
            EXPECT_EQ(stats.started, FramesFrom(node->address));
            EXPECT_EQ(stats.completed, stats.started);
            EXPECT_EQ(stats.timed_out, 0u);
            EXPECT_EQ(stats.deferred, 0u);
        } else {
            EXPECT_EQ(stats.started, 0u);
            EXPECT_EQ(stats.completed, 0u);
            EXPECT_EQ(stats.timed_out, 0u);
            EXPECT_EQ(stats.deferred, 0u);
        }
    }

    EXPECT_GT(frames_.size(), 50u);
    if (!interrupt_driven) {
        blocking_frames_ = frames_;
    } else if (!blocking_frames_.empty()) {
        ASSERT_EQ(frames_.size(), blocking_frames_.size());
        size_t different = 0;
        for (size_t i = 0; i < frames_.size(); i++) {
            if (!(frames_[i] == blocking_frames_[i])) {
                if (different == 0) {
                    ADD_FAILURE()
                        << "Frame " << i << " differs: at "
                        << frames_[i].start_ms << " ms from "
                        << frames_[i].source << " interrupt driven, at "
                        << blocking_frames_[i].start_ms << " ms from "
                        << blocking_frames_[i].source << " blocking";
                }
                different++;
            }
        }
        EXPECT_EQ(different, 0u);
    }
}

INSTANTIATE_TEST_SUITE_P(Transmit, InterruptTransmitNetworkTests,
                         ::testing::Bool(),
                         [](const ::testing::TestParamInfo<bool>& info) {
                             return info.param ? "InterruptDriven" : "Blocking";
                         });

/// A line whose nodes sleep, and whose wake-up callback keeps the slot
/// handler busy for a while before it reaches the frame of the slot
class FrameStartInstantTests : public InterruptTransmitNetworkTests {
   protected:
    static constexpr uint32_t kHandlerDelayMs = 20;

    struct Wake {
        AddressType node;
        uint32_t at_ms;
    };

    std::mutex wakes_mutex_;
    std::vector<Wake> wakes_;

    void CreateLateLine(bool interrupt_driven) {
        wakes_.reserve(4096);
        for (int i = 0; i < kNodeCount; i++) {
            const AddressType address = static_cast<AddressType>(0x2000 + i);
            TestNode& node = CreateNode(
                "N" + std::to_string(i + 1), address,
                i == 0 ? NodeRole::NETWORK_MANAGER : NodeRole::NODE_ONLY,
                PinConfig(), RadioConfig(),
                [this, address,
                 interrupt_driven](LoRaMeshProtocolConfig& config) {
                    config.setInterruptDrivenTransmit(interrupt_driven);
                    // In this order the manager sleeps through a data slot
                    // of the far node and sends in the slot after it
                    config.setDataBandOrder(DataBandOrder::INTERLEAVED);
                    config.setPrepareSleepCallback(
                        [](const power::SleepContext&) {
                            return power::SleepResult{true};
                        });
                    config.setWakeUpCallback(
                        [this, address](power::PowerState) {
                            {
                                std::lock_guard<std::mutex> lock(wakes_mutex_);
                                wakes_.push_back(
                                    Wake{address, GetRTOS().getTickCount()});
                            }
                            GetRTOS().delay(kHandlerDelayMs);
                        });
                });
            line_.push_back(&node);
        }
        for (int i = 0; i < kNodeCount; i++) {
            for (int j = i + 1; j < kNodeCount; j++) {
                SetLinkStatus(*line_[i], *line_[j], j == i + 1);
            }
        }
    }
};

TEST_P(FrameStartInstantTests, AGuardedFrameStartsOneGuardAfterItsSlot) {
    const bool interrupt_driven = GetParam();
    CreateLateLine(interrupt_driven);
    RecordFrames();
    ASSERT_NO_FATAL_FAILURE(FormNetwork());

    const uint32_t superframe_ms = GetSuperframeDuration(*line_.front());
    for (int i = 0; i < 2 * kTrafficSuperframes; i++) {
        RunTrafficSuperframe(i, superframe_ms);
    }
    AdvanceTime(superframe_ms, 0, kStepMs);
    virtual_network_.SetTransmitObserver(nullptr);

    const uint32_t guard_ms =
        LoRaMeshProtocolConfig(line_.front()->address).getGuardTime();
    ASSERT_GT(guard_ms, kHandlerDelayMs);

    // Frames of a slot whose handler first ran the wake-up callback. The
    // callback was entered at the slot start, and a frame that leaves this
    // soon after it is a guarded one: a subslotted frame starts later.
    size_t late_handler_frames = 0;
    std::lock_guard<std::mutex> frames_lock(frames_mutex_);
    std::lock_guard<std::mutex> wakes_lock(wakes_mutex_);
    for (const AirFrame& frame : frames_) {
        auto message = BaseMessage::CreateFromSerialized(frame.bytes);
        if (!message) {
            continue;
        }
        for (const Wake& wake : wakes_) {
            if (wake.node != frame.source || frame.start_ms < wake.at_ms ||
                frame.start_ms - wake.at_ms > guard_ms + 2 * kHandlerDelayMs) {
                continue;
            }
            late_handler_frames++;
            EXPECT_EQ(frame.start_ms - wake.at_ms, guard_ms)
                << "Frame of 0x" << std::hex << frame.source << std::dec
                << " at " << frame.start_ms << " ms, slot start at "
                << wake.at_ms << " ms";
        }
    }
    std::printf("TXIRQ interrupt_driven=%d wakes=%zu late_handler_frames=%zu\n",
                interrupt_driven ? 1 : 0, wakes_.size(), late_handler_frames);
    EXPECT_GT(late_handler_frames, 0u)
        << "No frame left in a slot that began with the wake-up callback";
}

INSTANTIATE_TEST_SUITE_P(Transmit, FrameStartInstantTests, ::testing::Bool(),
                         [](const ::testing::TestParamInfo<bool>& info) {
                             return info.param ? "InterruptDriven" : "Blocking";
                         });

TEST(GuardWaitTest, TheHandlerTimeIsPartOfTheGuard) {
    EXPECT_EQ(protocols::LoRaMeshProtocol::GuardWaitMs(50, 0), 50u);
    EXPECT_EQ(protocols::LoRaMeshProtocol::GuardWaitMs(50, 20), 30u);
    EXPECT_EQ(protocols::LoRaMeshProtocol::GuardWaitMs(50, 50), 0u);
    EXPECT_EQ(protocols::LoRaMeshProtocol::GuardWaitMs(50, 400), 0u);
}

class InterruptTransmitRecoveryTests : public InterruptTransmitNetworkTests {};

TEST_F(InterruptTransmitRecoveryTests, ALostInterruptIsRecoveredByTheTimeout) {
    CreateLine(/*interrupt_driven=*/true);
    RecordFrames();
    ASSERT_NO_FATAL_FAILURE(FormNetwork());
    TestNode& relay = *line_[1];
    const uint32_t superframe_ms = GetSuperframeDuration(*line_.front());

    for (int i = 0; i < 2; i++) {
        RunTrafficSuperframe(i, superframe_ms);
    }
    const auto before = relay.protocol->GetInterruptTransmitStats();
    EXPECT_EQ(before.timed_out, 0u);
    const size_t frames_before = FramesFrom(relay.address);
    const size_t received_before = ReceivedTotal();

    // The radio of the relay stops reporting the end of its frames. They
    // still go on the air. Each one ends at its timeout, later than its
    // time on air, so the radio is still transmitting when the next slot
    // starts.
    relay.network_adapter->SetLoseTransmitDone(true);
    for (int i = 0; i < 4; i++) {
        RunTrafficSuperframe(i, superframe_ms);
    }
    const auto during = relay.protocol->GetInterruptTransmitStats();
    const size_t frames_during = FramesFrom(relay.address) - frames_before;
    const size_t delivered_during = ReceivedTotal() - received_before;
    PrintStats("lost");
    std::printf("TXIRQ lost frames_from_relay=%zu delivered=%zu\n",
                frames_during, delivered_during);

    // Every frame the relay started in that time ended by the timeout
    EXPECT_GT(frames_during, 4u);
    EXPECT_GE(during.timed_out + 1, frames_during);
    EXPECT_EQ(during.completed, before.completed);
    // The relay kept forwarding: traffic crossed it in both directions
    EXPECT_GE(delivered_during, 4u);

    // The interrupt works again: frames end by the interrupt and the
    // network goes on
    relay.network_adapter->SetLoseTransmitDone(false);
    AdvanceTime(superframe_ms, 0, kStepMs);
    const auto recovered_base = relay.protocol->GetInterruptTransmitStats();
    const size_t received_recovered = ReceivedTotal();
    for (int i = 0; i < 3; i++) {
        RunTrafficSuperframe(i, superframe_ms);
    }
    const auto after = relay.protocol->GetInterruptTransmitStats();
    PrintStats("recovered");
    EXPECT_EQ(after.timed_out, recovered_base.timed_out);
    EXPECT_GT(after.completed, recovered_base.completed);
    EXPECT_GE(ReceivedTotal() - received_recovered, 6u);
    EXPECT_EQ(GetHopCount(*line_.front(), line_.back()->address), 2);
}

TEST_F(InterruptTransmitRecoveryTests,
       AFrameStillInTheAirAtTheSlotStartKeepsTheNextOneQueued) {
    CreateLine(/*interrupt_driven=*/true);
    RecordFrames();
    ASSERT_NO_FATAL_FAILURE(FormNetwork());
    TestNode& relay = *line_[1];
    const uint32_t superframe_ms = GetSuperframeDuration(*line_.front());
    const uint32_t slot_ms = GetSlotDuration(*line_.front());
    for (int i = 0; i < 2; i++) {
        RunTrafficSuperframe(i, superframe_ms);
    }
    const auto before = relay.protocol->GetInterruptTransmitStats();
    EXPECT_EQ(before.deferred, 0u);

    // A long frame leaves the radio of the relay at times of no slot's
    // choosing, as a frame that started late would: it is in the air when
    // slots of the relay end and when its own transmit slots start. The
    // relay has traffic to forward in that time.
    auto foreign = BaseMessage::Create(0x7777, relay.address, MessageType::DATA,
                                       std::vector<uint8_t>(30, 0x11));
    ASSERT_TRUE(foreign.has_value());
    const std::vector<uint8_t> foreign_bytes = *foreign->Serialize();
    radio::IRadio* relay_radio = relay.hardware_manager->getRadio();
    ASSERT_NE(relay_radio, nullptr);
    const uint32_t foreign_toa_ms = relay.hardware_manager->getTimeOnAir(
        static_cast<uint8_t>(foreign_bytes.size()));
    ASSERT_GT(foreign_toa_ms, 0u);
    const size_t received_before = ReceivedTotal();
    line_.front()->protocol->SendData(line_.back()->address, payload_);
    line_.back()->protocol->SendData(line_.front()->address, payload_);
    relay.protocol->SendData(line_.back()->address, payload_);
    uint32_t elapsed_ms = 0;
    size_t foreign_started = 0;
    while (elapsed_ms < 2 * superframe_ms) {
        if (relay_radio->StartSend(foreign_bytes.data(),
                                   foreign_bytes.size())) {
            foreign_started++;
        }
        AdvanceTime(foreign_toa_ms + kStepMs, 0, kStepMs);
        elapsed_ms += foreign_toa_ms + kStepMs;
    }
    const auto during = relay.protocol->GetInterruptTransmitStats();
    PrintStats("overlap");
    std::printf(
        "TXIRQ overlap slot_ms=%u foreign_toa_ms=%u foreign_started=%zu "
        "deferred=%u\n",
        static_cast<unsigned>(slot_ms), static_cast<unsigned>(foreign_toa_ms),
        foreign_started, static_cast<unsigned>(during.deferred));

    // Transmit turns of the relay found the radio busy and were passed
    EXPECT_GT(foreign_started, 4u);
    EXPECT_GT(during.deferred, before.deferred);
    // No frame was cut short: every started frame ended by its interrupt
    EXPECT_EQ(during.timed_out, 0u);
    EXPECT_EQ(
        during.completed + (relay.hardware_manager->IsTransmitting() ? 1u : 0u),
        during.started);

    // The radio is free again: the relay's own frame and the frames it
    // forwards, queued meanwhile, leave in its next slots
    for (int i = 0; i < 4; i++) {
        RunTrafficSuperframe(i, superframe_ms);
    }
    const auto after = relay.protocol->GetInterruptTransmitStats();
    PrintStats("after overlap");
    std::printf("TXIRQ after overlap delivered=%zu\n",
                ReceivedTotal() - received_before);
    EXPECT_EQ(after.timed_out, 0u);
    EXPECT_EQ(after.completed, after.started);
    EXPECT_GE(ReceivedTotal() - received_before, 8u);
    EXPECT_EQ(GetHopCount(*line_.front(), line_.back()->address), 2);
}

TEST_F(InterruptTransmitRecoveryTests,
       ASubslottedFrameGoesWhenTheFrameInTheAirEndsBeforeItsSubslot) {
    CreateLine(/*interrupt_driven=*/true);
    RecordFrames();
    ASSERT_NO_FATAL_FAILURE(FormNetwork());
    TestNode& relay = *line_[1];
    auto* superframe = relay.protocol->GetSuperframeServiceForTest();
    ASSERT_NE(superframe, nullptr);
    const uint32_t slot_ms = GetSlotDuration(relay);

    // The slot in which the relay forwards the sync beacon, in a subslot
    const auto slot_table = relay.protocol->GetSlotTable();
    const size_t slot_count = slot_table.size();
    size_t beacon_slot = 0;
    for (size_t i = 1; i < slot_count && beacon_slot == 0; i++) {
        if (slot_table[i].type == types::protocols::lora_mesh::SlotAllocation::
                                      SlotType::SYNC_BEACON_TX) {
            beacon_slot = i;
        }
    }
    ASSERT_GT(beacon_slot, 0u) << "The relay has no sync beacon slot";

    // A short frame that leaves the relay's radio at a time of no slot's
    // choosing: it starts late in the slot before and ends a few
    // milliseconds into the beacon slot
    auto foreign = BaseMessage::Create(0x7777, relay.address, MessageType::DATA,
                                       std::vector<uint8_t>(4, 0x11));
    ASSERT_TRUE(foreign.has_value());
    const std::vector<uint8_t> foreign_bytes = *foreign->Serialize();
    radio::IRadio* relay_radio = relay.hardware_manager->getRadio();
    ASSERT_NE(relay_radio, nullptr);
    const uint32_t foreign_toa_ms = relay.hardware_manager->getTimeOnAir(
        static_cast<uint8_t>(foreign_bytes.size()));
    constexpr uint32_t kTailMs = 10;
    ASSERT_GT(foreign_toa_ms, 2 * kTailMs);
    ASSERT_GT(slot_ms, 2 * foreign_toa_ms);

    int in_air_at_slot_start = 0;
    int sent_in_its_subslot = 0;
    int kept_queued = 0;
    for (int round = 0; round < 12; round++) {
        // To the moment the foreign frame has to start
        const uint32_t start_in_slot = slot_ms - (foreign_toa_ms - kTailMs);
        const size_t current = superframe->GetCurrentSlot();
        uint32_t wait_ms =
            static_cast<uint32_t>((beacon_slot - 1 + slot_count - current) %
                                  slot_count) *
            slot_ms;
        const uint32_t in_slot = superframe->GetTimeInSlot();
        if (wait_ms == 0 && in_slot > start_in_slot) {
            wait_ms = static_cast<uint32_t>(slot_count) * slot_ms;
        }
        wait_ms = wait_ms + start_in_slot - in_slot;
        if (wait_ms > 40) {
            AdvanceTime(wait_ms - 40, 0, kStepMs);
        }
        for (int i = 0; i < 200; i++) {
            if (superframe->GetCurrentSlot() == beacon_slot - 1 &&
                superframe->GetTimeInSlot() >= start_in_slot) {
                break;
            }
            AdvanceTime(1, 0, 1);
        }
        ASSERT_EQ(superframe->GetCurrentSlot(), beacon_slot - 1);

        const auto before = relay.protocol->GetInterruptTransmitStats();
        size_t frames_before = 0;
        {
            std::lock_guard<std::mutex> lock(frames_mutex_);
            frames_before = frames_.size();
        }
        if (!relay_radio->StartSend(foreign_bytes.data(),
                                    foreign_bytes.size())) {
            // A frame of the relay itself is in the air: next superframe
            AdvanceTime(slot_ms, 0, kStepMs);
            continue;
        }
        const uint32_t foreign_end_ms =
            GetRTOS().getTickCount() + foreign_toa_ms;

        // Into the beacon slot, the foreign frame still in the air
        for (int i = 0; i < 200; i++) {
            if (superframe->GetCurrentSlot() == beacon_slot) {
                break;
            }
            AdvanceTime(1, 0, 1);
        }
        ASSERT_EQ(superframe->GetCurrentSlot(), beacon_slot);
        if (!relay.hardware_manager->IsTransmitting()) {
            continue;
        }
        in_air_at_slot_start++;

        // The rest of the beacon slot
        AdvanceTime(slot_ms - superframe->GetTimeInSlot(), 0, 5);
        const auto after = relay.protocol->GetInterruptTransmitStats();
        bool sent = false;
        {
            std::lock_guard<std::mutex> lock(frames_mutex_);
            for (size_t i = frames_before; i < frames_.size(); i++) {
                const AirFrame& frame = frames_[i];
                if (frame.source != relay.address ||
                    frame.bytes == foreign_bytes) {
                    continue;
                }
                sent = true;
                // Its own frame started after the foreign one had left
                EXPECT_GE(frame.start_ms, foreign_end_ms);
            }
        }
        if (sent) {
            sent_in_its_subslot++;
            EXPECT_EQ(after.deferred, before.deferred);
        } else if (after.deferred > before.deferred) {
            kept_queued++;
        }
        EXPECT_EQ(after.timed_out, 0u);
    }
    std::printf(
        "TXIRQ subslot rounds_in_air=%d sent_in_subslot=%d kept_queued=%d "
        "foreign_toa_ms=%u slot_ms=%u\n",
        in_air_at_slot_start, sent_in_its_subslot, kept_queued,
        static_cast<unsigned>(foreign_toa_ms), static_cast<unsigned>(slot_ms));

    // The slot started with a frame in the air, and the relay still sent
    // its beacon in its subslot when that came after the end of the frame
    EXPECT_GE(in_air_at_slot_start, 6);
    EXPECT_GE(sent_in_its_subslot, 1);
    EXPECT_EQ(sent_in_its_subslot + kept_queued, in_air_at_slot_start);

    const auto stats = relay.protocol->GetInterruptTransmitStats();
    EXPECT_EQ(stats.timed_out, 0u);
    EXPECT_EQ(GetHopCount(*line_.front(), line_.back()->address), 2);
}

/**
 * The transmit mode a node ends up with: what the configuration asks for
 * and what its radio can do.
 */
class TransmitModeSelectionTests : public InterruptTransmitNetworkTests {
   protected:
    /// A line whose nodes use @p configure and whose middle node has a radio
    /// with or without the interrupt at the end of a frame
    void CreateLineWith(
        const std::function<void(LoRaMeshProtocolConfig&)>& configure,
        bool relay_radio_has_interrupt) {
        for (int i = 0; i < kNodeCount; i++) {
            const AddressType address = static_cast<AddressType>(0x2000 + i);
            TestNode& node = CreateNode(
                "N" + std::to_string(i + 1), address,
                i == 0 ? NodeRole::NETWORK_MANAGER : NodeRole::NODE_ONLY,
                PinConfig(), RadioConfig(), configure);
            line_.push_back(&node);
        }
        // Read by the protocol when the node starts
        line_[1]->network_adapter->SetSupportsStartSend(
            relay_radio_has_interrupt);
        for (int i = 0; i < kNodeCount; i++) {
            for (int j = i + 1; j < kNodeCount; j++) {
                SetLinkStatus(*line_[i], *line_[j], j == i + 1);
            }
        }
    }

    /// Traffic over the relay in both directions, delivered
    void ExpectTrafficCrossesTheLine() {
        const uint32_t superframe_ms = GetSuperframeDuration(*line_.front());
        const size_t received_before = ReceivedTotal();
        for (int i = 0; i < 4; i++) {
            RunTrafficSuperframe(i, superframe_ms);
        }
        AdvanceTime(superframe_ms, 0, kStepMs);
        EXPECT_GE(ReceivedTotal() - received_before, 8u);
    }
};

TEST_F(TransmitModeSelectionTests, AutoFollowsTheRadioOfEachNode) {
    CreateLineWith(
        [](LoRaMeshProtocolConfig& config) { config.setTransmitModeAuto(); },
        /*relay_radio_has_interrupt=*/false);
    RecordFrames();
    ASSERT_NO_FATAL_FAILURE(FormNetwork());

    EXPECT_TRUE(line_[0]->protocol->IsTransmitInterruptDriven());
    EXPECT_FALSE(line_[1]->protocol->IsTransmitInterruptDriven());
    EXPECT_TRUE(line_[2]->protocol->IsTransmitInterruptDriven());

    ExpectTrafficCrossesTheLine();
    PrintStats("auto");

    // The relay sent every frame with the blocking call, its neighbours
    // none
    const auto relay = line_[1]->protocol->GetInterruptTransmitStats();
    EXPECT_EQ(relay.started, 0u);
    EXPECT_GT(FramesFrom(line_[1]->address), 10u);
    for (TestNode* node : {line_[0], line_[2]}) {
        const auto stats = node->protocol->GetInterruptTransmitStats();
        EXPECT_EQ(stats.started, FramesFrom(node->address));
        EXPECT_EQ(stats.completed, stats.started);
        EXPECT_EQ(stats.timed_out, 0u);
    }
}

TEST_F(TransmitModeSelectionTests, ForcedBlockingIgnoresWhatTheRadioCanDo) {
    CreateLineWith(
        [](LoRaMeshProtocolConfig& config) {
            config.setInterruptDrivenTransmit(false);
        },
        /*relay_radio_has_interrupt=*/true);
    RecordFrames();
    ASSERT_NO_FATAL_FAILURE(FormNetwork());
    ExpectTrafficCrossesTheLine();
    for (TestNode* node : line_) {
        EXPECT_FALSE(node->protocol->IsTransmitInterruptDriven());
        EXPECT_EQ(node->protocol->GetInterruptTransmitStats().started, 0u);
    }
}

TEST_F(TransmitModeSelectionTests, ForcedInterruptDrivenIsNotOverridden) {
    CreateLineWith(
        [](LoRaMeshProtocolConfig& config) {
            config.setInterruptDrivenTransmit(true);
        },
        /*relay_radio_has_interrupt=*/false);
    for (TestNode* node : line_) {
        ASSERT_TRUE(StartNode(*node));
        EXPECT_TRUE(node->protocol->IsTransmitInterruptDriven());
    }
}

}  // namespace test
}  // namespace loramesher
