/**
 * @file routing_table_log_test.cpp
 * @brief Entry verdicts of a received routing frame and the RT_TABLE dump
 */

#include <gtest/gtest.h>

#include <array>
#include <memory>
#include <string>
#include <vector>

#include "protocols/lora_mesh/routing/distance_vector_routing_table.hpp"
#include "utils/log_capture.hpp"
#include "utils/routing_log.hpp"

namespace loramesher {
namespace test {

using protocols::lora_mesh::DistanceVectorRoutingTable;
using utils::RouteVerdict;

class RoutingTableLogTest : public ::testing::Test {
   protected:
    static constexpr AddressType kLocal = 0x1000;
    static constexpr AddressType kNeighbor1 = 0x1001;
    static constexpr AddressType kNeighbor2 = 0x1002;
    static constexpr AddressType kRemote = 0x2000;
    static constexpr uint32_t kNow = 1000000;
    static constexpr uint8_t kMaxHops = 10;
    static constexpr uint32_t kInterval = 300000;

    void SetUp() override {
        table_ = std::make_unique<DistanceVectorRoutingTable>(kLocal);
    }

    static RoutingTableEntry Entry(AddressType destination, uint8_t hops,
                                   AddressType next_hop = 0,
                                   uint8_t quality = 200) {
        RoutingTableEntry entry(destination, hops, quality, 1);
        entry.next_hop = next_hop == 0 ? destination : next_hop;
        return entry;
    }

    /// Feeds a routing frame to the table and returns the verdict per entry.
    std::vector<RouteVerdict> Receive(
        AddressType source, const std::vector<RoutingTableEntry>& entries,
        uint32_t now = kNow) {
        std::vector<RouteVerdict> verdicts(entries.size(),
                                           RouteVerdict::kTableFull);
        table_->ProcessRoutingTableMessage(
            source, entries, now, 200, kMaxHops, 0, 0, 0.0f, 0.0f, 1, {},
            protocols::lora_mesh::IRoutingTable::kNoSourceSequence, verdicts);
        return verdicts;
    }

    std::unique_ptr<DistanceVectorRoutingTable> table_;
};

TEST_F(RoutingTableLogTest, NewDestinationIsAddedThenRefreshed) {
    EXPECT_EQ(Receive(kNeighbor1, {Entry(kRemote, 1)}),
              std::vector<RouteVerdict>{RouteVerdict::kAdded});
    EXPECT_EQ(Receive(kNeighbor1, {Entry(kRemote, 1)}),
              std::vector<RouteVerdict>{RouteVerdict::kRefreshed});
}

TEST_F(RoutingTableLogTest, LongerPathFromAnotherNeighbourIsKept) {
    Receive(kNeighbor1, {Entry(kRemote, 1)});

    EXPECT_EQ(Receive(kNeighbor2, {Entry(kRemote, 4)}),
              std::vector<RouteVerdict>{RouteVerdict::kKept});
    EXPECT_EQ(table_->FindNextHop(kRemote), kNeighbor1);
}

TEST_F(RoutingTableLogTest, ShorterPathReplacesTheRoute) {
    Receive(kNeighbor1, {Entry(kRemote, 4)});

    EXPECT_EQ(Receive(kNeighbor2, {Entry(kRemote, 1)}),
              std::vector<RouteVerdict>{RouteVerdict::kUpdated});
    EXPECT_EQ(table_->FindNextHop(kRemote), kNeighbor2);
}

TEST_F(RoutingTableLogTest, EntriesThatAreNotUsedSayWhy) {
    const std::vector<RoutingTableEntry> entries = {
        Entry(kLocal, 1),           // this node
        Entry(0, 1),                // no destination
        Entry(kRemote, 2, kLocal),  // the sender reaches it through us
        Entry(0x2001, 255),         // unreachable
        Entry(0x2002, kMaxHops),    // one hop more than the limit
        Entry(0x2003, 1)};          // usable

    EXPECT_EQ(Receive(kNeighbor1, entries),
              (std::vector<RouteVerdict>{
                  RouteVerdict::kSelf, RouteVerdict::kInvalid,
                  RouteVerdict::kSplitHorizon, RouteVerdict::kInvalid,
                  RouteVerdict::kHopLimit, RouteVerdict::kAdded}));
}

TEST_F(RoutingTableLogTest, NoRoomForANewDestinationIsReported) {
    table_ = std::make_unique<DistanceVectorRoutingTable>(kLocal, 1);

    // The sender takes the only place and is not evicted for its own entry
    EXPECT_EQ(Receive(kNeighbor1, {Entry(kRemote, 1)}),
              std::vector<RouteVerdict>{RouteVerdict::kTableFull});
    EXPECT_FALSE(table_->IsNodePresent(kRemote));
}

TEST_F(RoutingTableLogTest, VerdictsBeyondTheSpanAreNotWritten) {
    std::array<RouteVerdict, 1> verdicts{RouteVerdict::kTableFull};
    const std::vector<RoutingTableEntry> entries = {Entry(kRemote, 1),
                                                    Entry(0x2001, 1)};

    table_->ProcessRoutingTableMessage(
        kNeighbor1, entries, kNow, 200, kMaxHops, 0, 0, 0.0f, 0.0f, 1, {},
        protocols::lora_mesh::IRoutingTable::kNoSourceSequence, verdicts);

    EXPECT_EQ(verdicts[0], RouteVerdict::kAdded);
    EXPECT_TRUE(table_->IsNodePresent(0x2001));
}

TEST_F(RoutingTableLogTest, FirstDumpIsWrittenEvenWhenTheTableIsEmpty) {
    LogCapture log;

    EXPECT_EQ(table_->LogTableIfDue(kNow, kInterval), 1u);

    EXPECT_EQ(log.StartingWith("RT_TABLE"),
              std::vector<std::string>{"RT_TABLE n=0 p=1/1 why=change e=-"});
}

TEST_F(RoutingTableLogTest, DumpFollowsAChangeOfRoutesOnly) {
    LogCapture log;
    table_->LogTableIfDue(kNow, kInterval);
    log.Clear();

    // Nothing changed
    EXPECT_EQ(table_->LogTableIfDue(kNow + 1000, kInterval), 0u);

    // A neighbour and a destination behind it appear
    Receive(kNeighbor1, {Entry(kRemote, 1)}, kNow + 2000);
    EXPECT_EQ(table_->LogTableIfDue(kNow + 7000, kInterval), 1u);
    EXPECT_EQ(log.StartingWith("RT_TABLE"),
              std::vector<std::string>{
                  "RT_TABLE n=2 p=1/1 why=change "
                  "e=1001:1:1001:A:64:-:00:5,2000:2:1001:A:64:-:00:5"});
    log.Clear();

    // The same frame again refreshes the routes and changes none
    Receive(kNeighbor1, {Entry(kRemote, 1)}, kNow + 8000);
    EXPECT_EQ(table_->LogTableIfDue(kNow + 9000, kInterval), 0u);

    // The next hop of the destination changes
    Receive(kNeighbor2, {Entry(kRemote, 0)}, kNow + 10000);
    EXPECT_EQ(table_->LogTableIfDue(kNow + 10000, kInterval), 1u);
    const auto lines = log.StartingWith("RT_TABLE");
    ASSERT_EQ(lines.size(), 1u);
    EXPECT_NE(lines[0].find("2000:1:1002:A:"), std::string::npos) << lines[0];

    // A destination leaves the table
    log.Clear();
    table_->RemoveNode(kRemote);
    EXPECT_EQ(table_->LogTableIfDue(kNow + 11000, kInterval), 1u);
    EXPECT_EQ(log.StartingWith("RT_TABLE n=2 p=1/1 why=change").size(), 1u);
}

TEST_F(RoutingTableLogTest, DumpIsRepeatedOnTheInterval) {
    LogCapture log;
    Receive(kNeighbor1, {});
    table_->LogTableIfDue(kNow, kInterval);
    log.Clear();

    EXPECT_EQ(table_->LogTableIfDue(kNow + kInterval - 1, kInterval), 0u);
    EXPECT_EQ(table_->LogTableIfDue(kNow + kInterval, kInterval), 1u);
    EXPECT_EQ(log.StartingWith("RT_TABLE"),
              std::vector<std::string>{
                  "RT_TABLE n=1 p=1/1 why=timer e=1001:1:1001:A:64:-:00:300"});

    // The interval counts from the last dump
    EXPECT_EQ(table_->LogTableIfDue(kNow + kInterval + 10, kInterval), 0u);

    // Interval 0 leaves only the dumps on a change
    EXPECT_EQ(table_->LogTableIfDue(kNow + 10 * kInterval, 0), 0u);
}

TEST_F(RoutingTableLogTest, LongTableIsSplitInNumberedLines) {
    LogCapture log;
    std::vector<RoutingTableEntry> entries;
    for (uint16_t i = 0; i < 19; ++i) {
        entries.push_back(Entry(static_cast<AddressType>(0x2000 + i), 1));
    }
    Receive(kNeighbor1, entries);

    // 20 rows: the neighbour and 19 destinations behind it
    EXPECT_EQ(table_->LogTableIfDue(kNow, kInterval), 2u);

    const auto lines = log.StartingWith("RT_TABLE");
    ASSERT_EQ(lines.size(), 2u);
    EXPECT_EQ(
        lines[0].rfind("RT_TABLE n=20 p=1/2 why=change e=1001:1:1001:A:", 0),
        0u);
    EXPECT_EQ(
        lines[1].rfind("RT_TABLE n=20 p=2/2 why=change e=200F:2:1001:A:", 0),
        0u);
    EXPECT_EQ(std::count(lines[0].begin(), lines[0].end(), ','), 15);
    EXPECT_EQ(std::count(lines[1].begin(), lines[1].end(), ','), 3);
    EXPECT_EQ(lines[1].substr(lines[1].rfind(',')), ",2012:2:1001:A:64:-:00:0");
}

TEST_F(RoutingTableLogTest, NoDumpBelowInfoAndTheChangeIsKeptForLater) {
    Receive(kNeighbor1, {});
    {
        LogCapture log(LogLevel::kWarning);
        EXPECT_EQ(table_->LogTableIfDue(kNow, kInterval), 0u);
        EXPECT_EQ(log.Count("RT_TABLE"), 0u);
    }

    LogCapture log;
    EXPECT_EQ(table_->LogTableIfDue(kNow, kInterval), 1u);
    EXPECT_EQ(log.Count("RT_TABLE n=1 p=1/1 why=change"), 1u);
}

}  // namespace test
}  // namespace loramesher
