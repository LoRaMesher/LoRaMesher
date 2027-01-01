/**
 * @file manager_listen_turns_test.cpp
 * @brief Superframes in which a newly elected manager listens in its beacon
 *        slot
 */

#include <gtest/gtest.h>

#include <vector>

#include "protocols/lora_mesh/services/network_service.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {
namespace test {

namespace {

constexpr uint8_t kTurns = NetworkService::kManagerListenSuperframes;

/// First turn in which @p listener listens while @p sender sends, or -1
int FirstTurnHeard(AddressType listener, AddressType sender) {
    for (uint8_t turn = 0; turn < kTurns; turn++) {
        if (NetworkService::ManagerListensInTurn(listener, turn) &&
            !NetworkService::ManagerListensInTurn(sender, turn)) {
            return turn;
        }
    }
    return -1;
}

std::vector<AddressType> SampleAddresses() {
    std::vector<AddressType> addresses = {0x0001, 0x0002, 0x0003, 0x00FF,
                                          0x0100, 0x1002, 0x1003, 0x1004,
                                          0x7FFF, 0x8000, 0xFFFE};
    for (AddressType address = 0x2000; address < 0x2040; address++) {
        addresses.push_back(address);
    }
    return addresses;
}

}  // namespace

TEST(ManagerListenTurnsTest, HigherAddressHearsLowerWithinThePairOfTheirBit) {
    const auto addresses = SampleAddresses();
    for (AddressType low : addresses) {
        for (AddressType high : addresses) {
            if (low >= high) {
                continue;
            }
            uint8_t bit = 0;
            while (((low ^ high) >> bit & 1u) == 0) {
                bit++;
            }
            const int turn = FirstTurnHeard(high, low);
            ASSERT_GE(turn, 0) << std::hex << high << " never hears " << low;
            EXPECT_LE(turn, 2 * bit + 1)
                << std::hex << high << " hears " << low << " late";
        }
    }
}

TEST(ManagerListenTurnsTest, AdjacentAddressesMeetInTheFirstTwoSuperframes) {
    EXPECT_EQ(FirstTurnHeard(0x0003, 0x0002), 0);
    EXPECT_EQ(FirstTurnHeard(0x1003, 0x0002), 0);
    EXPECT_EQ(FirstTurnHeard(0x1004, 0x1003), 1);
}

TEST(ManagerListenTurnsTest, HalfTheBeaconsAreSentAndNeverThreeLeftOutInARow) {
    for (AddressType address : SampleAddresses()) {
        int listening = 0;
        int in_a_row = 0;
        for (uint8_t turn = 0; turn < kTurns; turn++) {
            if (NetworkService::ManagerListensInTurn(address, turn)) {
                listening++;
                in_a_row++;
                EXPECT_LE(in_a_row, 2) << std::hex << address;
            } else {
                in_a_row = 0;
            }
        }
        EXPECT_EQ(listening, kTurns / 2) << std::hex << address;
    }
}

TEST(ManagerListenTurnsTest, EveryBeaconIsSentAfterTheListeningSuperframes) {
    for (AddressType address : SampleAddresses()) {
        for (int turn = kTurns; turn <= 255; turn++) {
            EXPECT_FALSE(NetworkService::ManagerListensInTurn(
                address, static_cast<uint8_t>(turn)));
        }
    }
}

}  // namespace test
}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
