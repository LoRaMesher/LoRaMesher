/**
 * @file routing_table_withdrawal_test.cpp
 * @brief Unit tests for the withdrawal of routes to a node that left
 *
 * Drives several DistanceVectorRoutingTable instances with a controlled
 * clock, exchanging their routing broadcasts over a given set of links the
 * way NetworkService does once per superframe, and checks what remains of
 * the routes to a node after it stops transmitting.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "protocols/lora_mesh/routing/distance_vector_routing_table.hpp"
#include "types/protocols/lora_mesh/network_node_route.hpp"

namespace loramesher {
namespace test {

using protocols::lora_mesh::DistanceVectorRoutingTable;
using types::protocols::lora_mesh::NetworkNodeRoute;

namespace {

/**
 * @brief A set of routing tables that exchange broadcasts over fixed links
 *
 * One superframe runs, for every live node, the link statistics update and
 * the periodic cleanup, then one routing broadcast per node in address
 * order, delivered to every live node that hears the sender. Each node has
 * its own cleanup timer, as each NetworkService has.
 */
class RoutingMesh {
   public:
    static constexpr uint32_t kSlotMs = 100;
    static constexpr uint32_t kCleanupIntervalMs = 60'000;
    static constexpr uint32_t kRouteTimeoutMs = 180'000;
    static constexpr uint32_t kNodeTimeoutMs = 300'000;
    static constexpr uint32_t kSuperframeMs = 10'000;
    static constexpr uint8_t kMaxHops = 10;
    static constexpr size_t kSliceCapacity = 32;

    /// Decides whether `to` receives the broadcast of `from` in a superframe
    using Hears =
        std::function<bool(AddressType from, AddressType to, size_t frame)>;

    /**
     * @brief Add a node
     *
     * @param address Node address
     * @param cleanup_phase_ms Delay before the node's first periodic cleanup
     */
    void AddNode(AddressType address, uint32_t cleanup_phase_ms = 0) {
        Node node;
        node.table = std::make_unique<DistanceVectorRoutingTable>(address);
        node.table->SetMaxHops(kMaxHops);
        node.next_cleanup_ms = now_ms_ + cleanup_phase_ms;
        nodes_.emplace(address, std::move(node));
    }

    void SetHears(Hears hears) { hears_ = std::move(hears); }

    void SwitchOff(AddressType address) { nodes_.at(address).alive = false; }

    DistanceVectorRoutingTable& Table(AddressType address) {
        return *nodes_.at(address).table;
    }

    void RunSuperframes(size_t count) {
        for (size_t i = 0; i < count; ++i) {
            RunSuperframe();
        }
    }

    /// Follow next hops from `from` towards `destination`
    std::vector<AddressType> Walk(AddressType from, AddressType destination,
                                  size_t max_steps) {
        std::vector<AddressType> path;
        AddressType at = from;
        for (size_t i = 0; i < max_steps && at != destination; ++i) {
            auto it = nodes_.find(at);
            if (it == nodes_.end() || !it->second.alive) {
                break;
            }
            at = it->second.table->FindNextHop(destination);
            if (at == 0) {
                break;
            }
            path.push_back(at);
        }
        return path;
    }

    /// Whether any live node holds an entry, active or not, for `destination`
    bool AnyEntryFor(AddressType destination) {
        for (auto& [address, node] : nodes_) {
            if (node.alive && node.table->IsNodePresent(destination)) {
                return true;
            }
        }
        return false;
    }

    /**
     * @brief Run superframes, checking after each one that no live node has
     *        an active route to `destination`
     *
     * @return Number of superframes after which some node had such a route
     */
    size_t CountSuperframesWithRouteTo(AddressType destination, size_t count) {
        size_t with_route = 0;
        for (size_t i = 0; i < count; ++i) {
            RunSuperframe();
            for (auto& [address, node] : nodes_) {
                if (node.alive && node.table->FindNextHop(destination) != 0) {
                    ++with_route;
                    break;
                }
            }
        }
        return with_route;
    }

    /// Route of every live node towards `destination`, for failure messages
    std::string Describe(AddressType destination) {
        std::string out;
        for (auto& [address, node] : nodes_) {
            if (!node.alive) {
                continue;
            }
            auto route = node.table->FindNode(destination);
            char line[96];
            if (!route.has_value()) {
                std::snprintf(line, sizeof(line), "0x%04X: no entry\n",
                              address);
            } else {
                std::snprintf(line, sizeof(line),
                              "0x%04X: via 0x%04X hops=%d active=%d\n", address,
                              route->next_hop, route->routing_entry.hop_count,
                              route->is_active ? 1 : 0);
            }
            out += line;
        }
        return out;
    }

   private:
    struct Node {
        std::unique_ptr<DistanceVectorRoutingTable> table;
        bool alive = true;
        uint32_t next_cleanup_ms = 0;
    };

    void RunSuperframe() {
        for (auto& [address, node] : nodes_) {
            if (!node.alive) {
                continue;
            }
            node.table->UpdateLinkStatistics();
            if (now_ms_ >= node.next_cleanup_ms) {
                node.next_cleanup_ms = now_ms_ + kCleanupIntervalMs;
                node.table->RemoveInactiveNodes(now_ms_, kRouteTimeoutMs,
                                                kNodeTimeoutMs);
            }
        }

        uint32_t slot = 0;
        for (auto& [sender_address, sender] : nodes_) {
            ++slot;
            if (!sender.alive) {
                continue;
            }
            auto entries = sender.table->GetNextBroadcastSlice(sender_address,
                                                               kSliceCapacity);
            sender.table->NotifyLocalRoutingBroadcast();

            for (auto& [receiver_address, receiver] : nodes_) {
                if (receiver_address == sender_address || !receiver.alive ||
                    !hears_(sender_address, receiver_address, frame_)) {
                    continue;
                }
                uint8_t reception_quality = 0;
                for (const auto& entry : entries) {
                    if (entry.destination == receiver_address) {
                        reception_quality = entry.reception_quality;
                    }
                }
                receiver.table->ProcessRoutingTableMessage(
                    sender_address, entries, now_ms_ + slot * kSlotMs,
                    reception_quality, kMaxHops);
            }
        }

        now_ms_ += kSuperframeMs;
        ++frame_;
    }

    std::map<AddressType, Node> nodes_;
    Hears hears_;
    uint32_t now_ms_ = 1'000'000;
    size_t frame_ = 0;
};

constexpr AddressType kA = 0x0001;
constexpr AddressType kB = 0x0002;
constexpr AddressType kC = 0x0003;
constexpr AddressType kD = 0x0004;

/// Superframes in the 20 minutes allowed for a withdrawal to complete
constexpr size_t kWithdrawalFrames = 120;
/// Superframes in the 40 minutes allowed for a loop to count up to max_hops
constexpr size_t kLoopWithdrawalFrames = 240;
/// Superframes in the 20 minutes watched after the withdrawal
constexpr size_t kWatchedFrames = 120;

bool Linked(AddressType a, AddressType b, AddressType x, AddressType y) {
    return (a == x && b == y) || (a == y && b == x);
}

/// D hangs off A. B and C are neighbours of A and of each other.
bool SharedNextHopLinks(AddressType from, AddressType to, size_t /*frame*/) {
    return Linked(from, to, kD, kA) || Linked(from, to, kA, kB) ||
           Linked(from, to, kA, kC) || Linked(from, to, kB, kC);
}

/// D hangs off A. A, B and C form a triangle whose A-C side delivers every
/// second superframe.
bool LossyTriangleLinks(AddressType from, AddressType to, size_t frame) {
    if (Linked(from, to, kA, kC)) {
        return frame % 2 == 0;
    }
    return Linked(from, to, kD, kA) || Linked(from, to, kA, kB) ||
           Linked(from, to, kB, kC);
}

RoutingTableEntry MakeEntry(AddressType destination, uint8_t hop_count,
                            AddressType next_hop) {
    RoutingTableEntry entry;
    entry.destination = destination;
    entry.hop_count = hop_count;
    entry.link_quality = 200;
    entry.next_hop = next_hop;
    return entry;
}

}  // namespace

/**
 * @brief Fixture for one table fed with hand-built routing messages
 *
 * The table holds a settled 2-hop route to kRemote through kNextHop, last
 * advertised at `last_advertised_`.
 */
class RoutingTableWithdrawalUnitTest : public ::testing::Test {
   protected:
    static constexpr AddressType kLocal = 0x1000;
    static constexpr AddressType kNextHop = 0x1001;
    static constexpr AddressType kOther = 0x1002;
    static constexpr AddressType kRemote = 0x2000;
    static constexpr uint8_t kQuality = 200;
    static constexpr uint8_t kMaxHops = 10;
    static constexpr uint32_t kRoundMs = 10'000;
    static constexpr uint32_t kRouteTimeoutMs = 180'000;
    static constexpr uint32_t kNodeTimeoutMs = 300'000;

    void SetUp() override {
        table_.SetMaxHops(kMaxHops);
        for (int round = 0; round < 10; ++round) {
            now_ += kRoundMs;
            Receive(kNextHop, {MakeEntry(kRemote, 1, kRemote)});
            Receive(kOther, {});
        }
        last_advertised_ = now_;
        ASSERT_EQ(table_.FindNextHop(kRemote), kNextHop);
    }

    bool Receive(AddressType source,
                 const std::vector<RoutingTableEntry>& entries) {
        return table_.ProcessRoutingTableMessage(source, entries, now_,
                                                 kQuality, kMaxHops);
    }

    /// One round in which the next hop is heard but is silent about kRemote
    /// and the other neighbour sends `from_other`
    void RoundWithoutAdvertisement(
        const std::vector<RoutingTableEntry>& from_other) {
        now_ += kRoundMs;
        Receive(kNextHop, {});
        Receive(kOther, from_other);
    }

    NetworkNodeRoute RemoteRoute() {
        auto route = table_.FindNode(kRemote);
        EXPECT_TRUE(route.has_value());
        return route.value_or(NetworkNodeRoute{});
    }

    DistanceVectorRoutingTable table_{kLocal};
    uint32_t now_ = 1'000'000;
    uint32_t last_advertised_ = 0;
};

/**
 * @brief Two neighbours that share a next hop drop a node that left
 *
 * B and C both reach D through A. D is switched off and A stops advertising
 * it, so B and C must let their routes to D expire.
 */
TEST(RoutingTableWithdrawalTest, SharedNextHopRouteExpiresAfterNodeLeaves) {
    RoutingMesh mesh;
    for (AddressType address : {kA, kB, kC, kD}) {
        mesh.AddNode(address);
    }
    mesh.SetHears(SharedNextHopLinks);

    mesh.RunSuperframes(20);
    ASSERT_EQ(mesh.Table(kB).FindNextHop(kD), kA) << mesh.Describe(kD);
    ASSERT_EQ(mesh.Table(kC).FindNextHop(kD), kA) << mesh.Describe(kD);

    mesh.SwitchOff(kD);
    mesh.RunSuperframes(kWithdrawalFrames);

    EXPECT_EQ(mesh.CountSuperframesWithRouteTo(kD, kWatchedFrames), 0u)
        << mesh.Describe(kD);
    EXPECT_FALSE(mesh.AnyEntryFor(kD)) << mesh.Describe(kD);
}

/**
 * @brief A mention by a neighbour that is not the next hop keeps no route
 *        fresh
 */
TEST_F(RoutingTableWithdrawalUnitTest,
       MentionByOtherNeighbourDoesNotRefreshRoute) {
    // The other neighbour repeats the route it holds through the same next
    // hop, one hop longer than the stored one.
    const std::vector<RoutingTableEntry> mention{
        MakeEntry(kRemote, 2, kNextHop)};
    while (now_ - last_advertised_ <= kRouteTimeoutMs) {
        RoundWithoutAdvertisement(mention);
    }

    auto route = RemoteRoute();
    EXPECT_EQ(route.next_hop, kNextHop);
    EXPECT_EQ(route.last_seen, last_advertised_);

    table_.RemoveInactiveNodes(now_, kRouteTimeoutMs, kNodeTimeoutMs);
    EXPECT_EQ(table_.FindNextHop(kRemote), 0);
}

/**
 * @brief An advertisement by the next hop keeps the route fresh
 */
TEST_F(RoutingTableWithdrawalUnitTest, AdvertisementByNextHopRefreshesRoute) {
    while (now_ - last_advertised_ <= kRouteTimeoutMs) {
        now_ += kRoundMs;
        Receive(kNextHop, {MakeEntry(kRemote, 1, kRemote)});
    }

    EXPECT_EQ(RemoteRoute().last_seen, now_);
    table_.RemoveInactiveNodes(now_, kRouteTimeoutMs, kNodeTimeoutMs);
    EXPECT_EQ(table_.FindNextHop(kRemote), kNextHop);
}

/**
 * @brief Mentions by another neighbour do not keep an expired route from
 *        being removed
 */
TEST_F(RoutingTableWithdrawalUnitTest,
       MentionByOtherNeighbourDoesNotRefreshInactiveRoute) {
    while (now_ - last_advertised_ <= kRouteTimeoutMs) {
        RoundWithoutAdvertisement({});
    }
    table_.RemoveInactiveNodes(now_, kRouteTimeoutMs, kNodeTimeoutMs);
    ASSERT_FALSE(RemoteRoute().is_active);

    const std::vector<RoutingTableEntry> mention{
        MakeEntry(kRemote, 2, kNextHop)};
    while (now_ - last_advertised_ <= kNodeTimeoutMs) {
        RoundWithoutAdvertisement(mention);
    }
    EXPECT_EQ(RemoteRoute().last_seen, last_advertised_);

    table_.RemoveInactiveNodes(now_, kRouteTimeoutMs, kNodeTimeoutMs);
    EXPECT_FALSE(table_.IsNodePresent(kRemote));
}

/**
 * @brief The shared next hop topology with the cleanup timers of B and C
 *        half an interval apart
 */
TEST(RoutingTableWithdrawalTest,
     SharedNextHopRouteExpiresWithStaggeredCleanup) {
    RoutingMesh mesh;
    mesh.AddNode(kA);
    mesh.AddNode(kB);
    mesh.AddNode(kC, RoutingMesh::kCleanupIntervalMs / 2);
    mesh.AddNode(kD);
    mesh.SetHears(SharedNextHopLinks);

    mesh.RunSuperframes(20);
    ASSERT_EQ(mesh.Table(kB).FindNextHop(kD), kA) << mesh.Describe(kD);
    ASSERT_EQ(mesh.Table(kC).FindNextHop(kD), kA) << mesh.Describe(kD);

    mesh.SwitchOff(kD);
    mesh.RunSuperframes(kLoopWithdrawalFrames);

    EXPECT_EQ(mesh.CountSuperframesWithRouteTo(kD, kWatchedFrames), 0u)
        << mesh.Describe(kD);
    EXPECT_TRUE(mesh.Walk(kA, kD, 6).empty()) << mesh.Describe(kD);
    EXPECT_FALSE(mesh.AnyEntryFor(kD)) << mesh.Describe(kD);
}

/**
 * @brief A triangle with one lossy side keeps no loop towards a node that
 *        left
 *
 * The routes first settle into a loop. Each node in turn finds its next hop
 * advertising a longer path, lets its route expire and takes the longer
 * path, until the path passes max_hops.
 */
TEST(RoutingTableWithdrawalTest, LossyTriangleKeepsNoLoopAfterNodeLeaves) {
    RoutingMesh mesh;
    for (AddressType address : {kA, kB, kC, kD}) {
        mesh.AddNode(address);
    }
    mesh.SetHears(LossyTriangleLinks);

    mesh.RunSuperframes(40);
    ASSERT_EQ(mesh.Table(kA).FindNextHop(kD), kD) << mesh.Describe(kD);
    ASSERT_EQ(mesh.Table(kB).FindNextHop(kD), kA) << mesh.Describe(kD);
    ASSERT_NE(mesh.Table(kC).FindNextHop(kD), 0) << mesh.Describe(kD);

    mesh.SwitchOff(kD);
    mesh.RunSuperframes(kLoopWithdrawalFrames);

    EXPECT_EQ(mesh.CountSuperframesWithRouteTo(kD, kWatchedFrames), 0u)
        << mesh.Describe(kD);
    EXPECT_TRUE(mesh.Walk(kA, kD, 6).empty()) << mesh.Describe(kD);
    EXPECT_FALSE(mesh.AnyEntryFor(kD)) << mesh.Describe(kD);
}

/**
 * @brief Superframes after a departure in which a frame for the node that
 *        left would still be forwarded
 *
 * Same triangle. After every superframe a frame for the node that left is
 * followed from each remaining node, for as many hops as its TTL allows
 * (twice max_hops). The test counts the superframes in which some node still
 * forwards it and the superframes in which the next hops lead it back to a
 * node it already visited.
 */
TEST(RoutingTableWithdrawalTest,
     LossyTriangleForwardsNothingToANodeThatLeftAfterTheRouteTimeout) {
    RoutingMesh mesh;
    for (AddressType address : {kA, kB, kC, kD}) {
        mesh.AddNode(address);
    }
    mesh.SetHears(LossyTriangleLinks);
    mesh.RunSuperframes(40);
    ASSERT_EQ(mesh.Table(kA).FindNextHop(kD), kD) << mesh.Describe(kD);

    mesh.SwitchOff(kD);

    const size_t ttl = 2u * RoutingMesh::kMaxHops;
    const size_t timeout_frames =
        RoutingMesh::kRouteTimeoutMs / RoutingMesh::kSuperframeMs;
    size_t last_frame_with_route = 0;
    size_t last_frame_with_entry = 0;
    size_t first_loop_frame = 0;
    size_t last_loop_frame = 0;
    size_t loop_frames = 0;
    size_t forwarding_frames_after_timeout = 0;
    size_t longest_walk = 0;
    int highest_hop_count = 0;
    for (size_t frame = 1; frame <= kLoopWithdrawalFrames; ++frame) {
        mesh.RunSuperframes(1);
        bool route = false;
        bool loop = false;
        for (AddressType from : {kA, kB, kC}) {
            const auto path = mesh.Walk(from, kD, ttl);
            route = route || !path.empty();
            longest_walk = std::max(longest_walk, path.size());
            std::vector<AddressType> seen{from};
            for (AddressType hop : path) {
                for (AddressType earlier : seen) {
                    loop = loop || earlier == hop;
                }
                seen.push_back(hop);
            }
            auto entry = mesh.Table(from).FindNode(kD);
            if (entry.has_value() && entry->is_active) {
                highest_hop_count = std::max<int>(
                    highest_hop_count, entry->routing_entry.hop_count);
            }
        }
        if (route) {
            last_frame_with_route = frame;
            if (frame > 2 * timeout_frames) {
                ++forwarding_frames_after_timeout;
            }
        }
        if (loop) {
            ++loop_frames;
            first_loop_frame = first_loop_frame == 0 ? frame : first_loop_frame;
            last_loop_frame = frame;
        }
        if (mesh.AnyEntryFor(kD)) {
            last_frame_with_entry = frame;
        }
    }

    std::printf(
        "departure: superframe %u ms, route timeout %u ms (%zu superframes), "
        "max_hops %d, TTL %zu\n"
        "  last superframe with an active route to the node: %zu (%zu s)\n"
        "  last superframe with any entry for it: %zu (%zu s)\n"
        "  superframes in which the next hops form a loop: %zu, first %zu, "
        "last "
        "%zu\n"
        "  highest hop count installed: %d\n"
        "  longest chain of next hops: %zu\n",
        RoutingMesh::kSuperframeMs, RoutingMesh::kRouteTimeoutMs,
        timeout_frames, RoutingMesh::kMaxHops, ttl, last_frame_with_route,
        last_frame_with_route * RoutingMesh::kSuperframeMs / 1000,
        last_frame_with_entry,
        last_frame_with_entry * RoutingMesh::kSuperframeMs / 1000, loop_frames,
        first_loop_frame, last_loop_frame, highest_hop_count, longest_walk);

    EXPECT_EQ(loop_frames, 0u)
        << "the next hops towards the node that left formed a loop in "
        << loop_frames << " superframes, the last one " << last_loop_frame
        << " superframes after the departure";
    EXPECT_EQ(forwarding_frames_after_timeout, 0u)
        << "routes to the node that left were still in use "
        << last_frame_with_route << " superframes after the departure, "
        << "the route timeout is " << timeout_frames << " superframes";
}

/**
 * @brief A longer path advertised by the next hop does not keep the stored
 *        route fresh, and replaces it once the route has expired
 */
TEST_F(RoutingTableWithdrawalUnitTest,
       LongerPathFromNextHopReplacesRouteAfterExpiry) {
    const std::vector<RoutingTableEntry> longer{MakeEntry(kRemote, 3, kOther)};
    while (now_ - last_advertised_ <= kRouteTimeoutMs) {
        now_ += kRoundMs;
        EXPECT_FALSE(Receive(kNextHop, longer));
    }

    auto route = RemoteRoute();
    EXPECT_TRUE(route.is_active);
    EXPECT_EQ(route.routing_entry.hop_count, 2);
    EXPECT_EQ(route.last_seen, last_advertised_);

    table_.RemoveInactiveNodes(now_, kRouteTimeoutMs, kNodeTimeoutMs);
    ASSERT_EQ(table_.FindNextHop(kRemote), 0);

    now_ += kRoundMs;
    Receive(kNextHop, longer);
    EXPECT_EQ(table_.FindNextHop(kRemote), 0);
    now_ += kRoundMs;
    EXPECT_TRUE(Receive(kNextHop, longer));

    route = RemoteRoute();
    EXPECT_TRUE(route.is_active);
    EXPECT_EQ(route.next_hop, kNextHop);
    EXPECT_EQ(route.routing_entry.hop_count, 4);
    EXPECT_EQ(route.last_seen, now_);
}

/**
 * @brief A longer path advertised by another neighbour changes nothing
 */
TEST_F(RoutingTableWithdrawalUnitTest, LongerPathFromOtherNeighbourIsIgnored) {
    now_ += kRoundMs;
    Receive(kOther, {MakeEntry(kRemote, 3, 0x3000)});

    auto route = RemoteRoute();
    EXPECT_TRUE(route.is_active);
    EXPECT_EQ(route.next_hop, kNextHop);
    EXPECT_EQ(route.routing_entry.hop_count, 2);
}

/**
 * @brief A path beyond max_hops advertised by the next hop does not keep the
 *        stored route fresh
 */
TEST_F(RoutingTableWithdrawalUnitTest,
       PathBeyondMaxHopsFromNextHopDoesNotRefreshRoute) {
    const std::vector<RoutingTableEntry> too_long{
        MakeEntry(kRemote, kMaxHops, kOther)};
    while (now_ - last_advertised_ <= kRouteTimeoutMs) {
        now_ += kRoundMs;
        Receive(kNextHop, too_long);
    }
    EXPECT_EQ(RemoteRoute().last_seen, last_advertised_);

    table_.RemoveInactiveNodes(now_, kRouteTimeoutMs, kNodeTimeoutMs);
    EXPECT_EQ(table_.FindNextHop(kRemote), 0);

    // The next hop itself stays a usable neighbour.
    EXPECT_EQ(table_.FindNextHop(kNextHop), kNextHop);
}

}  // namespace test
}  // namespace loramesher
