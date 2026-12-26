/**
 * @file reserved_bulk_type_test.cpp
 * @brief Frames of the types reserved for bulk transfer are dropped
 *
 * Release 3.1 will use the types 0x51 to 0x54 (0xD9 to 0xDC with a tag).
 * A node of this release that hears one drops it at the radio, counts it
 * and does not forward it.
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "lora_mesh_test_fixture.hpp"
#include "types/messages/message_type.hpp"

namespace loramesher {
namespace test {

class ReservedBulkTypeTests : public LoRaMeshTestFixture {
   protected:
    std::vector<TestNode*> StartLineOfThree() {
        auto nodes = GenerateLineTopology(3, 0x1000, "Node", 0);
        for (auto* node : nodes) {
            EXPECT_TRUE(StartNode(*node));
        }
        EXPECT_TRUE(WaitForNetworkFormation(nodes, 2));
        return nodes;
    }

    /// A frame with the base header of every frame and 8 payload bytes
    static std::vector<uint8_t> Frame(AddressType destination,
                                      AddressType source, uint8_t type) {
        std::vector<uint8_t> frame = {static_cast<uint8_t>(destination),
                                      static_cast<uint8_t>(destination >> 8),
                                      static_cast<uint8_t>(source),
                                      static_cast<uint8_t>(source >> 8),
                                      type,
                                      8};
        frame.insert(frame.end(), {1, 2, 3, 4, 5, 6, 7, 8});
        return frame;
    }

    uint32_t ReservedDrops(const TestNode& node) {
        return node.hardware_manager->GetProtectedFrameDrops().reserved_type;
    }

    /// Frames @p node put on the air with a reserved type byte
    size_t ReservedFramesFrom(const TestNode& node) {
        size_t count = 0;
        for (const auto& frame :
             virtual_network_.GetSentMessages(node.address)) {
            if (frame.size() > 4 &&
                message_type::IsReservedBulkType(frame[4])) {
                count++;
            }
        }
        return count;
    }
};

TEST_F(ReservedBulkTypeTests, ReservedTypesAreNamedAndNotValid) {
    for (uint8_t type = 0x51; type <= 0x54; ++type) {
        EXPECT_TRUE(message_type::IsReservedBulkType(type));
        EXPECT_FALSE(message_type::IsValidType(static_cast<MessageType>(type)));
        // The form with a tag has the protected and the encrypted bit
        EXPECT_TRUE(message_type::IsReservedBulkType(
            static_cast<uint8_t>(type | 0x88)));
        EXPECT_FALSE(message_type::IsReservedBulkType(
            static_cast<uint8_t>(type | 0x80)));
        EXPECT_FALSE(
            BaseMessage::CreateFromSerialized(Frame(0x1002, 0x1000, type))
                .has_value());
    }
    EXPECT_EQ(static_cast<uint8_t>(MessageType::BULK_SESSION_OFFER), 0x51);
    EXPECT_EQ(static_cast<uint8_t>(MessageType::BULK_SESSION_ANSWER), 0x52);
    EXPECT_EQ(static_cast<uint8_t>(MessageType::BULK_DATA), 0x53);
    EXPECT_EQ(static_cast<uint8_t>(MessageType::BULK_ACK), 0x54);
    for (uint8_t type : {0x50, 0x55, 0x11, 0x32, 0x41, 0x47, 0xD8, 0xDD}) {
        EXPECT_FALSE(message_type::IsReservedBulkType(type))
            << "type 0x" << std::hex << static_cast<int>(type);
    }
}

/**
 * The manager's radio sends frames of the reserved types to the far node
 * of a line, again and again for two superframes. The relay hears them,
 * counts them and forwards none. No node delivers one to the application.
 */
TEST_F(ReservedBulkTypeTests, ReservedFrameIsDroppedCountedAndNotForwarded) {
    auto nodes = StartLineOfThree();
    ASSERT_EQ(nodes.size(), 3u);
    TestNode& manager = *nodes[0];
    TestNode& relay = *nodes[1];
    TestNode& leaf = *nodes[2];
    const uint32_t superframe_ms = GetSuperframeDuration(manager);
    ASSERT_GT(superframe_ms, 0u);

    const uint32_t relay_before = ReservedDrops(relay);
    const size_t relay_received = relay.received_messages.size();
    const size_t leaf_received = leaf.received_messages.size();
    const std::vector<uint8_t> types = {0x51, 0x52, 0x53, 0x54,
                                        0xD9, 0xDA, 0xDB, 0xDC};
    size_t sent = 0;
    for (uint32_t elapsed = 0; elapsed < 2 * superframe_ms; elapsed += 200) {
        // To the far node and to every node
        const AddressType destination =
            sent % 2 == 0 ? leaf.address : static_cast<AddressType>(0xFFFF);
        virtual_network_.TransmitMessage(
            manager.address,
            Frame(destination, manager.address, types[sent % types.size()]));
        ++sent;
        AdvanceTime(200, 0, 50);
    }
    AdvanceTime(2 * superframe_ms, 0, 50);

    const uint32_t dropped = ReservedDrops(relay) - relay_before;
    printf("[RESERVED] sent=%zu dropped_by_relay=%u\n", sent, dropped);
    EXPECT_GT(dropped, 0u) << "the relay heard none of " << sent;
    EXPECT_LE(dropped, sent);
    // Only the frames this test put on the air have a reserved type
    EXPECT_EQ(ReservedFramesFrom(manager), sent);
    EXPECT_EQ(ReservedFramesFrom(relay), 0u);
    EXPECT_EQ(ReservedFramesFrom(leaf), 0u);
    EXPECT_EQ(ReservedDrops(leaf), 0u) << "the leaf is out of reach";
    EXPECT_EQ(relay.received_messages.size(), relay_received);
    EXPECT_EQ(leaf.received_messages.size(), leaf_received);

    // The network goes on as before
    ASSERT_TRUE(leaf.protocol->SendData(manager.address, {0x01, 0x02, 0x03}));
    const size_t manager_received = manager.received_messages.size();
    AdvanceTime(4 * superframe_ms, 0, 50);
    EXPECT_GT(manager.received_messages.size(), manager_received);
}

}  // namespace test
}  // namespace loramesher
