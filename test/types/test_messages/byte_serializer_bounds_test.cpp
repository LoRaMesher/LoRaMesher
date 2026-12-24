/**
 * @file byte_serializer_bounds_test.cpp
 * @brief ByteSerializer writes that do not fit in the buffer
 */

#include <gtest/gtest.h>

#include <array>
#include <vector>

#include "utils/byte_operations.h"

namespace loramesher {
namespace test {

TEST(ByteSerializerBoundsTest, WriteThatDoesNotFitWritesNothing) {
    std::array<uint8_t, 8> memory{};
    memory.fill(0xAA);
    // The serializer owns the first three bytes only
    utils::ByteSerializer serializer(memory.data(), 3);

    serializer.WriteUint16(0x1122);
    EXPECT_FALSE(serializer.HasOverflowed());
    EXPECT_NO_THROW(serializer.WriteUint32(0x33445566));
    EXPECT_TRUE(serializer.HasOverflowed());
    EXPECT_EQ(serializer.getOffset(), 2u);

    // A later write that would fit on its own is refused too
    EXPECT_NO_THROW(serializer.WriteUint8(0x77));
    EXPECT_NO_THROW(serializer.WriteUint16(0x8899));
    const std::array<uint8_t, 4> more{1, 2, 3, 4};
    EXPECT_NO_THROW(serializer.WriteBytes(more.data(), more.size()));
    EXPECT_EQ(serializer.getOffset(), 2u);

    const std::array<uint8_t, 8> expected{0x22, 0x11, 0xAA, 0xAA,
                                          0xAA, 0xAA, 0xAA, 0xAA};
    EXPECT_EQ(memory, expected);
}

TEST(ByteSerializerBoundsTest, WriteThatFitsExactlyIsAccepted) {
    std::array<uint8_t, 7> memory{};
    utils::ByteSerializer serializer(memory.data(), memory.size());
    serializer.WriteUint8(1);
    serializer.WriteUint16(0x0302);
    serializer.WriteUint32(0x07060504);
    EXPECT_FALSE(serializer.HasOverflowed());
    EXPECT_EQ(serializer.getOffset(), memory.size());
    const std::array<uint8_t, 7> expected{1, 2, 3, 4, 5, 6, 7};
    EXPECT_EQ(memory, expected);
}

TEST(ByteSerializerBoundsTest, StartOffsetBeyondTheBufferIsRefused) {
    std::vector<uint8_t> memory(2, 0xAA);
    utils::ByteSerializer serializer(memory, 5);
    serializer.WriteUint8(1);
    EXPECT_TRUE(serializer.HasOverflowed());
    EXPECT_EQ(memory, std::vector<uint8_t>(2, 0xAA));
}

}  // namespace test
}  // namespace loramesher
