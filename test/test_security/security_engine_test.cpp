/**
 * @file security_engine_test.cpp
 * @brief Authenticated mode of whole nodes: beacons, join, frames, sleep
 *
 * Each node is a SecurityEngine with its own store. The test moves a common
 * clock and carries the frames between the nodes by hand.
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "security/build_options.hpp"
#include "security/crypto_backend.hpp"
#include "security/memory_security_store.hpp"
#include "security/security_engine.hpp"
#include "security_test_util.hpp"
#include "types/messages/wire_version.hpp"

#if LORAMESHER_ENABLE_AUTHENTICATED_MODE

namespace loramesher {
namespace security {
namespace {

using test::Hex;

constexpr uint16_t kNetworkId = 0xBEEF;
constexpr uint8_t kConfigHash = 0x5A;
constexpr uint32_t kSlotMs = 100;
constexpr uint16_t kSlots = 20;
constexpr uint32_t kSuperframeMs = kSlotMs * kSlots;
constexpr uint32_t kAirtimeMs = 30;
constexpr uint32_t kBaseMs = 50000;
constexpr uint8_t kCap = 6;  // 5 subslots and one more

constexpr uint16_t kManager = 0x0A01;
constexpr uint16_t kNodeA = 0x0A02;
constexpr uint16_t kNodeB = 0x0A03;
constexpr uint16_t kNodeC = 0x0A05;

/// Start tick of superframe 0. A test may move it, the tick counter wraps.
uint32_t g_base_ms = kBaseMs;

/// Start tick of superframe @p index
uint32_t SuperframeStart(uint32_t index) {
    return g_base_ms + index * kSuperframeMs;
}

/// Tick at which a frame starts in slot @p slot of superframe @p index
uint32_t At(uint32_t index, uint16_t slot, uint32_t offset = 10) {
    return SuperframeStart(index) + slot * kSlotMs + offset;
}

SecurityEngine::Schedule Sched(uint32_t index) {
    SecurityEngine::Schedule schedule;
    schedule.superframe_start_ms = SuperframeStart(index);
    schedule.slot_duration_ms = kSlotMs;
    schedule.total_slots = kSlots;
    return schedule;
}

void Put16(std::vector<uint8_t>& frame, uint16_t value) {
    frame.push_back(static_cast<uint8_t>(value & 0xFF));
    frame.push_back(static_cast<uint8_t>(value >> 8));
}

void Put32(std::vector<uint8_t>& frame, uint32_t value) {
    for (int i = 0; i < 4; ++i) {
        frame.push_back(static_cast<uint8_t>((value >> (8 * i)) & 0xFF));
    }
}

std::vector<uint8_t> Header(uint16_t destination, uint16_t source, uint8_t type,
                            uint8_t payload_size) {
    std::vector<uint8_t> frame;
    Put16(frame, destination);
    Put16(frame, source);
    frame.push_back(type);
    frame.push_back(payload_size);
    return frame;
}

/// Plain beacon as the beacon service queues it, 28 bytes
std::vector<uint8_t> PlainBeacon(uint16_t source, uint16_t manager,
                                 uint32_t net_time = 0,
                                 uint16_t network_id = kNetworkId) {
    std::vector<uint8_t> frame = Header(0xFFFF, source, 0x41, 22);
    // Wire version 2, PROTECTED, BEACON_TAG8, ENCRYPTED
    frame.push_back(0x4E);
    frame.push_back(kConfigHash);
    Put16(frame, network_id);
    Put16(frame, kSlots);
    Put16(frame, static_cast<uint16_t>(kSlotMs));
    Put16(frame, manager);
    frame.push_back(source == manager ? 0x05 : 0x15);
    frame.push_back(50);
    frame.push_back(0);
    frame.push_back(0);
    frame.push_back(3);
    // Superframe counter, manager priority and manager term
    frame.push_back(0);
    frame.push_back(0x40);
    frame.push_back(0);
    Put32(frame, net_time);
    return frame;
}

std::vector<uint8_t> PlainData(uint16_t destination, uint16_t source,
                               uint8_t sequence = 0x2A) {
    std::vector<uint8_t> frame = Header(destination, source, 0x11, 9);
    Put16(frame, destination);
    frame.push_back(5);
    frame.push_back(sequence);
    for (const char c : {'h', 'e', 'l', 'l', 'o'}) {
        frame.push_back(static_cast<uint8_t>(c));
    }
    return frame;
}

std::vector<uint8_t> PlainClaim(uint16_t source) {
    std::vector<uint8_t> frame = Header(0xFFFF, source, 0x47, 4);
    frame.push_back(7);
    frame.push_back(3);
    Put16(frame, kNetworkId);
    return frame;
}

std::vector<uint8_t> PlainJoinRequest(uint16_t manager, uint16_t joiner,
                                      uint16_t sponsor, uint8_t hop_count,
                                      uint32_t challenge) {
    std::vector<uint8_t> frame = Header(manager, joiner, 0x42, 10);
    frame.push_back(1);
    Put16(frame, sponsor);
    Put16(frame, sponsor);
    frame.push_back(hop_count);
    Put32(frame, challenge);
    return frame;
}

std::vector<uint8_t> PlainJoinResponse(uint16_t destination, uint16_t source,
                                       uint16_t target, uint8_t status = 0) {
    std::vector<uint8_t> frame = Header(destination, source, 0x43, 9);
    Put16(frame, kNetworkId);
    frame.push_back(1);
    frame.push_back(status);
    Put16(frame, 0);
    Put16(frame, target);
    frame.push_back(4);
    return frame;
}

/// A tagger with the key of the vectors, for the frames a test reads or
/// makes itself as a holder of the key
const FrameTagger& TestTagger() {
    static const FrameTagger* const tagger = [] {
        auto* made = new FrameTagger();
        EXPECT_TRUE(made->SetNetworkKey(test::kVectorNetworkKey));
        return made;
    }();
    return *tagger;
}

/// Context of a frame of the test network
TagContext FrameContext(uint32_t net_time, uint16_t slot,
                        TagDomain domain = TagDomain::kOrdinary) {
    TagContext context;
    context.domain = domain;
    context.network_id = kNetworkId;
    context.owner = kManager;
    context.net_time = net_time;
    context.slot = slot;
    return context;
}

/// A sealed frame with its tag and nothing encrypted
std::vector<uint8_t> ClearFrame(std::vector<uint8_t> sealed,
                                const TagContext& context) {
    EXPECT_TRUE(TestTagger().Crypt(context, sealed));
    return sealed;
}

/// The frame a holder of the key makes from a sealed one after @p change
std::vector<uint8_t> RemadeFrame(
    const std::vector<uint8_t>& sealed, const TagContext& context,
    const std::function<void(std::vector<uint8_t>&)>& change,
    std::span<const uint8_t> extra = {}) {
    std::vector<uint8_t> frame = ClearFrame(sealed, context);
    EXPECT_TRUE(StripTag(frame));
    change(frame);
    EXPECT_TRUE(TestTagger().Seal(context, frame, extra));
    EXPECT_TRUE(TestTagger().Crypt(context, frame));
    return frame;
}

/// A beacon with nothing encrypted. A plain beacon is returned as it is.
std::vector<uint8_t> ClearBeacon(std::vector<uint8_t> frame) {
    if (frame.size() > 4 && (frame[4] & 0x80) != 0) {
        TagContext context;
        context.domain = TagDomain::kBeacon;
        EXPECT_TRUE(TestTagger().Crypt(context, frame, kBeaconTagSize));
    }
    return frame;
}

/// The beacon a holder of the key makes from a sealed one after @p change
std::vector<uint8_t> RemadeBeacon(
    const std::vector<uint8_t>& sealed,
    const std::function<void(std::vector<uint8_t>&)>& change) {
    std::vector<uint8_t> frame = ClearBeacon(sealed);
    EXPECT_TRUE(StripTag(frame, kBeaconTagSize));
    change(frame);
    TagContext context;
    context.domain = TagDomain::kBeacon;
    context.network_id = static_cast<uint16_t>(frame[8] | (frame[9] << 8));
    context.owner = static_cast<uint16_t>(frame[14] | (frame[15] << 8));
    context.net_time = static_cast<uint32_t>(frame[24]) |
                       (static_cast<uint32_t>(frame[25]) << 8) |
                       (static_cast<uint32_t>(frame[26]) << 16) |
                       (static_cast<uint32_t>(frame[27]) << 24);
    EXPECT_TRUE(TestTagger().Seal(context, frame, {}, kBeaconTagSize));
    EXPECT_TRUE(TestTagger().Crypt(context, frame, kBeaconTagSize));
    return frame;
}

/// Network time of a beacon, sealed or plain
uint32_t BeaconNetTime(const std::vector<uint8_t>& beacon) {
    const std::vector<uint8_t> frame = ClearBeacon(beacon);
    return static_cast<uint32_t>(frame[24]) |
           (static_cast<uint32_t>(frame[25]) << 8) |
           (static_cast<uint32_t>(frame[26]) << 16) |
           (static_cast<uint32_t>(frame[27]) << 24);
}

/// One node: an engine, the store that outlives it and the events it raised
struct TestNode {
    explicit TestNode(uint16_t node_address)
        : address(node_address),
          store(std::make_shared<MemorySecurityStore>()) {}

    /// A boot: everything in RAM is new, the store is kept
    void Boot(const Key128& key = test::kVectorNetworkKey,
              uint32_t random_boot = 0, uint32_t random_term = 0) {
        engine = std::make_unique<SecurityEngine>(address, store);
        ASSERT_TRUE(engine->Init(key, false, random_boot, random_term));
        engine->SetConfigHash(kConfigHash);
        engine->SetEventCallback([this](SecurityEvent event, uint32_t value) {
            events.emplace_back(event, value);
        });
    }

    size_t CountEvents(SecurityEvent event) const {
        size_t count = 0;
        for (const auto& entry : events) {
            if (entry.first == event) {
                ++count;
            }
        }
        return count;
    }

    uint16_t address;
    std::shared_ptr<MemorySecurityStore> store;
    std::unique_ptr<SecurityEngine> engine;
    std::vector<std::pair<SecurityEvent, uint32_t>> events;
};

struct Sent {
    SealStatus status = SealStatus::kDropped;
    std::vector<uint8_t> frame;
};

/// Seals @p plain as @p node would send it in a slot
Sent Send(TestNode& node, std::vector<uint8_t> plain, uint32_t index,
          uint16_t slot, uint32_t offset = 10) {
    Sent sent;
    sent.frame = std::move(plain);
    sent.status =
        node.engine->Seal(sent.frame, At(index, slot, offset), kAirtimeMs);
    return sent;
}

/// Opens @p frame as @p node would receive it in a slot. On success
/// @p plain_out, when given, gets the plain frame.
OpenStatus Receive(TestNode& node, const std::vector<uint8_t>& frame,
                   uint32_t index, uint16_t slot, uint32_t offset = 10,
                   std::vector<uint8_t>* plain_out = nullptr) {
    std::vector<uint8_t> copy = frame;
    node.engine->StartSlot();
    const OpenStatus status = node.engine->Open(
        copy, At(index, slot, offset) + kAirtimeMs, kAirtimeMs, kCap);
    if (plain_out) {
        // The buffer as the engine left it, also for a frame it refused
        *plain_out = copy;
    }
    return status;
}

/// Expects that a refused frame holds no decrypted byte: all zero but the
/// type, the size and the tag
void ExpectWiped(const std::vector<uint8_t>& left, size_t frame_size,
                 size_t tag_size = kTagSize) {
    ASSERT_EQ(left.size(), frame_size);
    for (size_t i = 0; i + tag_size < left.size(); ++i) {
        if (i != 4 && i != 5) {
            EXPECT_EQ(left[i], 0u) << "byte " << i;
        }
    }
}

/// The manager's beacon of superframe @p index, sealed
std::vector<uint8_t> Beacon(TestNode& manager, uint32_t index) {
    Sent sent =
        Send(manager, PlainBeacon(manager.address, manager.address), index, 0);
    EXPECT_EQ(sent.status, SealStatus::kSealed);
    return sent.frame;
}

struct Heard {
    OpenStatus status = OpenStatus::kMalformed;
    std::optional<BeaconVerdict> verdict;
};

/// What the network service does with a beacon: open, judge, take timing
Heard HearBeacon(TestNode& node, const std::vector<uint8_t>& beacon,
                 uint32_t index) {
    Heard heard;
    std::vector<uint8_t> plain;
    heard.status = Receive(node, beacon, index, 0, 10, &plain);
    if (heard.status != OpenStatus::kAccepted) {
        return heard;
    }
    const uint16_t network_id =
        static_cast<uint16_t>(plain[8] | (plain[9] << 8));
    const uint16_t owner = static_cast<uint16_t>(plain[14] | (plain[15] << 8));
    const uint32_t net_time = BeaconNetTime(plain);
    const uint32_t rx_ms = At(index, 0) + kAirtimeMs;
    heard.verdict = node.engine->OnBeacon(network_id, owner, net_time, rx_ms);
    if (*heard.verdict == BeaconVerdict::kFollow ||
        *heard.verdict == BeaconVerdict::kConfirm) {
        node.engine->AnchorToBeacon(net_time, rx_ms, Sched(index));
    }
    return heard;
}

/// A small network: a manager and two members
class SecurityEngineTest : public ::testing::Test {
   protected:
    void SetUp() override {
        manager_.Boot();
        node_a_.Boot();
        node_b_.Boot();
        ASSERT_TRUE(manager_.engine->StartTerm(kNetworkId, Sched(0),
                                               SuperframeStart(0)));
    }

    /// Starts superframe @p index on the manager and returns its beacon
    std::vector<uint8_t> NextSuperframe(uint32_t index) {
        if (index > 0) {
            EXPECT_TRUE(manager_.engine->ManagerSuperframeStart(
                Sched(index), SuperframeStart(index)));
        }
        sf_ = index;
        last_beacon_ = Beacon(manager_, index);
        return last_beacon_;
    }

    /// Join of @p joiner with the manager as sponsor, in @p slot and the
    /// one after it
    void Join(TestNode& joiner, uint32_t index, uint16_t slot = 3) {
        const std::optional<uint32_t> challenge =
            joiner.engine->NewJoinChallenge();
        ASSERT_TRUE(challenge.has_value());
        Sent request = Send(
            joiner,
            PlainJoinRequest(kManager, joiner.address, kManager, 0, *challenge),
            index, slot);
        ASSERT_EQ(request.status, SealStatus::kSealed);
        ASSERT_EQ(Receive(manager_, request.frame, index, slot),
                  OpenStatus::kAccepted);
        Sent answer =
            Send(manager_, PlainJoinResponse(joiner.address, kManager, 0),
                 index, slot + 1);
        ASSERT_EQ(answer.status, SealStatus::kSealed);
        ASSERT_EQ(Receive(joiner, answer.frame, index, slot + 1),
                  OpenStatus::kAccepted);
        ASSERT_TRUE(joiner.engine->gate().joined());
    }

    /// Runs superframes @p first to @p last: every member in @p members
    /// follows the beacon. Members that are not joined join in the first.
    void Run(uint32_t first, uint32_t last, std::vector<TestNode*> members) {
        for (uint32_t index = first; index <= last; ++index) {
            const std::vector<uint8_t> beacon = NextSuperframe(index);
            uint16_t slot = 3;
            for (TestNode* member : members) {
                const Heard heard = HearBeacon(*member, beacon, index);
                ASSERT_EQ(heard.status, OpenStatus::kAccepted);
                ASSERT_EQ(heard.verdict, BeaconVerdict::kFollow);
                if (!member->engine->gate().joined()) {
                    // Each joiner has its own pair of slots
                    Join(*member, index, slot);
                }
                slot += 2;
            }
        }
    }

    /// Manager and both members, all past their floors: superframes 0 to 2
    void FormNetwork() { Run(0, 2, {&node_a_, &node_b_}); }

    /// The same, far enough for election frames: superframes 0 to 20
    void FormOldNetwork() { Run(0, 20, {&node_a_, &node_b_}); }

    TestNode manager_{kManager};
    TestNode node_a_{kNodeA};
    TestNode node_b_{kNodeB};
    uint32_t sf_ = 0;
    /// Beacon of the superframe started last
    std::vector<uint8_t> last_beacon_;
};

// --- Join -------------------------------------------------------------------

// Rules T2, J7: the manager needs no join and starts in term 1
TEST_F(SecurityEngineTest, ManagerStartsItsFirstTermFromFlash) {
    EXPECT_TRUE(manager_.engine->IsManager());
    EXPECT_TRUE(manager_.engine->gate().joined());
    EXPECT_EQ(manager_.engine->gate().seen(), MakeNetTime(1, 0));
    SecurityRecord record;
    ASSERT_TRUE(manager_.store->Load(record));
    EXPECT_EQ(record.reserved_term, 1u);
    EXPECT_EQ(manager_.engine->GetStats().terms_used, 1u);

    const std::vector<uint8_t> beacon = NextSuperframe(0);
    // 28 bytes and the tag of 8
    ASSERT_EQ(beacon.size(), 36u);
    EXPECT_EQ(beacon[4], 0xC9);
    EXPECT_EQ(beacon[5], 30);
    EXPECT_EQ(BeaconNetTime(beacon), MakeNetTime(1, 0));
}

// Rules B4, J1, J2, J3, J4, J5
TEST_F(SecurityEngineTest, JoinGivesTheContextAndTheFloor) {
    const std::vector<uint8_t> beacon = NextSuperframe(0);

    // Before any beacon: nothing is sealed, not even a join request
    EXPECT_EQ(
        Send(node_a_, PlainJoinRequest(kManager, kNodeA, kManager, 0, 1), 0, 2)
            .status,
        SealStatus::kRefused);

    const Heard heard = HearBeacon(node_a_, beacon, 0);
    ASSERT_EQ(heard.status, OpenStatus::kAccepted);
    EXPECT_EQ(heard.verdict, BeaconVerdict::kFollow);
    EXPECT_TRUE(node_a_.engine->gate().tentative());
    EXPECT_TRUE(node_a_.engine->gate().synced());
    EXPECT_FALSE(node_a_.engine->gate().joined());
    EXPECT_EQ(node_a_.engine->member().owner, kManager);
    EXPECT_EQ(node_a_.engine->member().network_id, kNetworkId);

    // Tentative: the join request is sealed, data is not
    EXPECT_EQ(Send(node_a_, PlainData(kManager, kNodeA), 0, 2).status,
              SealStatus::kRefused);
    Join(node_a_, 0);
    EXPECT_FALSE(node_a_.engine->gate().tentative());
    EXPECT_FALSE(node_a_.engine->HasPendingChallenge());
    EXPECT_EQ(node_a_.engine->gate().floor(),
              MakeNetTime(1, 0) + kTimeWindow + 1);
    EXPECT_EQ(node_a_.store->store_count(), 2u);  // key check, boot number
}

// Rule J6: below its floor a joined node seals and accepts only beacons
TEST_F(SecurityEngineTest, BelowTheFloorOnlyBeaconsPass) {
    Run(0, 0, {&node_a_});
    Sent data = Send(manager_, PlainData(kNodeA, kManager), 0, 7);
    ASSERT_EQ(data.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(node_a_, data.frame, 0, 7), OpenStatus::kGateRefused);
    EXPECT_EQ(Send(node_a_, PlainData(kManager, kNodeA), 0, 8).status,
              SealStatus::kRefused);

    // Superframe 1 is below the floor as well, superframe 2 is at it
    Run(1, 1, {&node_a_});
    EXPECT_EQ(Send(node_a_, PlainData(kManager, kNodeA), 1, 8).status,
              SealStatus::kRefused);
    Run(2, 2, {&node_a_});
    Sent later = Send(node_a_, PlainData(kManager, kNodeA), 2, 8);
    ASSERT_EQ(later.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(manager_, later.frame, 2, 8), OpenStatus::kAccepted);
}

// Rule J6: a node that is not joined accepts nothing but beacons and its
// own final join answer
TEST_F(SecurityEngineTest, NodeThatIsNotJoinedAcceptsNothingElse) {
    Run(0, 2, {&node_a_});
    const std::vector<uint8_t> beacon = NextSuperframe(3);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 3).verdict, BeaconVerdict::kFollow);
    ASSERT_EQ(HearBeacon(node_b_, beacon, 3).verdict, BeaconVerdict::kFollow);

    Sent data = Send(node_a_, PlainData(0xFFFF, kNodeA), 3, 7);
    ASSERT_EQ(data.status, SealStatus::kSealed);
    const uint32_t calls = FrameTagger::TotalCmacCalls();
    EXPECT_EQ(Receive(node_b_, data.frame, 3, 7), OpenStatus::kGateRefused);
    EXPECT_EQ(FrameTagger::TotalCmacCalls(), calls);
    EXPECT_EQ(node_b_.engine->GetStats().rx_gate_refused, 1u);
}

// Rule J3: only a request on its first hop leaves a challenge
TEST_F(SecurityEngineTest, ForwardedRequestLeavesNoChallenge) {
    FormNetwork();
    // Node A forwards a request of node C, hop count 1
    Sent forwarded =
        Send(node_a_, PlainJoinRequest(kManager, kNodeC, kNodeA, 1, 0x00000009),
             2, 9);
    ASSERT_EQ(forwarded.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(manager_, forwarded.frame, 2, 9), OpenStatus::kAccepted);

    // Rule J4: without a stored challenge the final answer is dropped
    Sent answer = Send(manager_, PlainJoinResponse(kNodeC, kManager, 0), 2, 10);
    EXPECT_EQ(answer.status, SealStatus::kDropped);
    EXPECT_EQ(manager_.engine->GetStats().join_no_challenge, 1u);

    // The answer towards the sponsor is an ordinary frame
    Sent relayed =
        Send(manager_, PlainJoinResponse(kNodeA, kManager, kNodeC), 2, 11);
    ASSERT_EQ(relayed.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(node_a_, relayed.frame, 2, 11), OpenStatus::kAccepted);
}

// Rules J3, J4, J5 with a member as sponsor
TEST_F(SecurityEngineTest, SponsorSealsTheFinalAnswerWithTheChallenge) {
    FormNetwork();
    TestNode joiner(kNodeC);
    joiner.Boot();
    // The joiner hears the beacon forwarded by node A
    const std::vector<uint8_t> beacon = NextSuperframe(3);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 3).verdict, BeaconVerdict::kFollow);
    ASSERT_EQ(HearBeacon(joiner, beacon, 3).verdict, BeaconVerdict::kFollow);

    const std::optional<uint32_t> challenge = joiner.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    Sent request =
        Send(joiner, PlainJoinRequest(kManager, kNodeC, kNodeA, 0, *challenge),
             3, 5);
    ASSERT_EQ(request.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(node_a_, request.frame, 3, 5), OpenStatus::kAccepted);

    // The sponsor sends the final answer in a later slot
    Sent answer = Send(node_a_, PlainJoinResponse(kNodeC, kManager, 0), 3, 9);
    ASSERT_EQ(answer.status, SealStatus::kSealed);
    // 15 bytes, the timing proof of 6 and the tag of 4
    EXPECT_EQ(answer.frame.size(), 25u);
    std::vector<uint8_t> plain;
    ASSERT_EQ(Receive(joiner, answer.frame, 3, 9, 10, &plain),
              OpenStatus::kAccepted);
    EXPECT_EQ(plain, PlainJoinResponse(kNodeC, kManager, 0));
    EXPECT_TRUE(joiner.engine->gate().joined());
}

// An answer that is not an acceptance ends the attempt without a join
TEST_F(SecurityEngineTest, RetryLaterAnswerDoesNotJoin) {
    const std::vector<uint8_t> beacon = NextSuperframe(0);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 0).verdict, BeaconVerdict::kFollow);
    const std::optional<uint32_t> challenge =
        node_a_.engine->NewJoinChallenge();
    Sent request =
        Send(node_a_,
             PlainJoinRequest(kManager, kNodeA, kManager, 0, *challenge), 0, 3);
    ASSERT_EQ(Receive(manager_, request.frame, 0, 3), OpenStatus::kAccepted);
    Sent answer =
        Send(manager_, PlainJoinResponse(kNodeA, kManager, 0, 2), 0, 4);
    ASSERT_EQ(answer.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(node_a_, answer.frame, 0, 4), OpenStatus::kAccepted);
    EXPECT_FALSE(node_a_.engine->gate().joined());
    EXPECT_FALSE(node_a_.engine->HasPendingChallenge());
}

// Section 13 test 12. Lean: safe_join_answer_fresh, risk_join_challenge_repeats.
TEST_F(SecurityEngineTest, RecordedJoinAnswerIsRefused) {
    // First join of node A, its answer is recorded
    const std::vector<uint8_t> beacon = NextSuperframe(0);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 0).verdict, BeaconVerdict::kFollow);
    std::optional<uint32_t> challenge = node_a_.engine->NewJoinChallenge();
    Sent request =
        Send(node_a_,
             PlainJoinRequest(kManager, kNodeA, kManager, 0, *challenge), 0, 3);
    ASSERT_EQ(Receive(manager_, request.frame, 0, 3), OpenStatus::kAccepted);
    const Sent recorded =
        Send(manager_, PlainJoinResponse(kNodeA, kManager, 0), 0, 4);
    ASSERT_EQ(recorded.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(node_a_, recorded.frame, 0, 4), OpenStatus::kAccepted);

    // Node A restarts and asks again. The recorded beacon and the recorded
    // answer are replayed at the same place of a later superframe.
    node_a_.Boot();
    ASSERT_EQ(HearBeacon(node_a_, beacon, 5).verdict, BeaconVerdict::kFollow);
    challenge = node_a_.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    // It does not verify with the new challenge. Its destination is
    // encrypted, so the node cannot tell it from the answer to another
    // node and counts it with those.
    EXPECT_EQ(Receive(node_a_, recorded.frame, 5, 4), OpenStatus::kIgnored);
    EXPECT_FALSE(node_a_.engine->gate().joined());
    EXPECT_TRUE(node_a_.engine->HasPendingChallenge());
    EXPECT_EQ(node_a_.engine->GetStats().join_other_answers, 1u);

    // Without a pending challenge it is ignored without a tag check
    node_b_.Boot();
    const uint32_t calls = FrameTagger::TotalCmacCalls();
    EXPECT_EQ(Receive(node_b_, recorded.frame, 5, 4), OpenStatus::kIgnored);
    EXPECT_EQ(FrameTagger::TotalCmacCalls(), calls);
}

// Section 13 test 12, second half. Lean: safe_join_answer_fresh.
TEST_F(SecurityEngineTest, AnswerForAnotherNodesChallengeIsRefused) {
    const std::vector<uint8_t> beacon = NextSuperframe(0);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 0).verdict, BeaconVerdict::kFollow);
    ASSERT_EQ(HearBeacon(node_b_, beacon, 0).verdict, BeaconVerdict::kFollow);
    const std::optional<uint32_t> challenge_a =
        node_a_.engine->NewJoinChallenge();
    // Node B is at its second challenge, so the two differ
    ASSERT_TRUE(node_b_.engine->NewJoinChallenge().has_value());
    const std::optional<uint32_t> challenge_b =
        node_b_.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge_a && challenge_b);
    ASSERT_NE(*challenge_a, *challenge_b);

    // Only node B's request reaches the manager
    Sent request = Send(
        node_b_, PlainJoinRequest(kManager, kNodeB, kManager, 0, *challenge_b),
        0, 3);
    ASSERT_EQ(Receive(manager_, request.frame, 0, 3), OpenStatus::kAccepted);
    Sent answer = Send(manager_, PlainJoinResponse(kNodeB, kManager, 0), 0, 4);
    ASSERT_EQ(answer.status, SealStatus::kSealed);

    // Node A waits for an answer of its own. The destination of this one
    // is encrypted and its tag was made with node B's challenge: it does
    // not verify, is ignored and is no failed check (rule R2.2).
    std::vector<uint8_t> left;
    EXPECT_EQ(Receive(node_a_, answer.frame, 0, 4, 10, &left),
              OpenStatus::kIgnored);
    // Nothing of the decrypted answer is left in the buffer
    ExpectWiped(left, answer.frame.size());
    EXPECT_EQ(node_a_.engine->GetStats().join_other_answers, 1u);
    EXPECT_EQ(node_a_.engine->GetStats().rx_auth_failed, 0u);
    EXPECT_EQ(node_a_.engine->GetStats().fail_count, 0u);

    // A holder of the key that readdresses it to node A does no better
    const auto challenge_bytes = EncodeChallenge(*challenge_b);
    const std::vector<uint8_t> readdressed = RemadeFrame(
        answer.frame,
        FrameContext(MakeNetTime(1, 0), 4, TagDomain::kFinalJoinResponse),
        [](std::vector<uint8_t>& frame) {
            frame[0] = static_cast<uint8_t>(kNodeA & 0xFF);
            frame[1] = static_cast<uint8_t>(kNodeA >> 8);
        },
        challenge_bytes);
    EXPECT_EQ(Receive(node_a_, readdressed, 0, 4), OpenStatus::kIgnored);
    EXPECT_EQ(node_a_.engine->GetStats().join_other_answers, 2u);
    EXPECT_FALSE(node_a_.engine->gate().joined());

    // A node that waits for no answer does not decrypt one
    const uint32_t calls = FrameTagger::TotalCmacCalls();
    EXPECT_EQ(Receive(manager_, answer.frame, 0, 4), OpenStatus::kIgnored);
    EXPECT_EQ(FrameTagger::TotalCmacCalls(), calls);

    // Node B accepts it
    EXPECT_EQ(Receive(node_b_, answer.frame, 0, 4), OpenStatus::kAccepted);
}

// Rule E3: a final answer that verifies with the challenge of this node and
// names another destination is refused after the tag. Lean: not modelled.
TEST_F(SecurityEngineTest, AnswerWithThisChallengeForAnotherAddressIsRefused) {
    const std::vector<uint8_t> beacon = NextSuperframe(0);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 0).verdict, BeaconVerdict::kFollow);
    const std::optional<uint32_t> challenge =
        node_a_.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    Sent request =
        Send(node_a_,
             PlainJoinRequest(kManager, kNodeA, kManager, 0, *challenge), 0, 3);
    ASSERT_EQ(Receive(manager_, request.frame, 0, 3), OpenStatus::kAccepted);
    Sent answer = Send(manager_, PlainJoinResponse(kNodeA, kManager, 0), 0, 4);
    ASSERT_EQ(answer.status, SealStatus::kSealed);

    // A holder of the key seals the same answer for node B with the
    // challenge of node A
    const auto challenge_bytes = EncodeChallenge(*challenge);
    const std::vector<uint8_t> for_b = RemadeFrame(
        answer.frame,
        FrameContext(MakeNetTime(1, 0), 4, TagDomain::kFinalJoinResponse),
        [](std::vector<uint8_t>& frame) {
            frame[0] = static_cast<uint8_t>(kNodeB & 0xFF);
            frame[1] = static_cast<uint8_t>(kNodeB >> 8);
        },
        challenge_bytes);
    std::vector<uint8_t> left;
    EXPECT_EQ(Receive(node_a_, for_b, 0, 4, 10, &left), OpenStatus::kMalformed);
    ExpectWiped(left, for_b.size());
    EXPECT_FALSE(node_a_.engine->gate().joined());
    EXPECT_EQ(node_a_.engine->GetStats().join_other_answers, 0u);

    // The true answer is still taken
    EXPECT_EQ(Receive(node_a_, answer.frame, 0, 4), OpenStatus::kAccepted);
}

// --- Frames -----------------------------------------------------------------

// Rules S1, S4, R2: a frame passes in its slot and carries the plain bytes
TEST_F(SecurityEngineTest, FramePassesInItsSlot) {
    FormNetwork();
    const std::vector<uint8_t> plain = PlainData(kManager, kNodeA);
    Sent sent = Send(node_a_, plain, 2, 7);
    ASSERT_EQ(sent.status, SealStatus::kSealed);
    EXPECT_EQ(sent.frame.size(), plain.size() + kTagSize);
    EXPECT_EQ(sent.frame[4], 0x99);
    EXPECT_EQ(node_a_.engine->gate().seal_mark(),
              (Stamp{MakeNetTime(1, 2), 7}));

    std::vector<uint8_t> opened;
    ASSERT_EQ(Receive(manager_, sent.frame, 2, 7, 10, &opened),
              OpenStatus::kAccepted);
    EXPECT_EQ(opened, plain);
    EXPECT_EQ(manager_.engine->gate().recv_mark(),
              (Stamp{MakeNetTime(1, 2), 7}));
    EXPECT_EQ(node_a_.engine->GetStats().tx_sealed, 2u);  // join request too
}

// Section 13 test 3. Lean: safe_replay_other_slot_refused,
// risk_aad_without_slot.
TEST_F(SecurityEngineTest, RecordedFrameFailsInALaterSlotAndSuperframe) {
    FormNetwork();
    Sent sent = Send(node_a_, PlainData(0xFFFF, kNodeA), 2, 7);
    ASSERT_EQ(sent.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(manager_, sent.frame, 2, 7), OpenStatus::kAccepted);

    // One slot later: on the node that heard it and on one that did not
    EXPECT_EQ(Receive(manager_, sent.frame, 2, 8), OpenStatus::kAuthFailed);
    EXPECT_EQ(Receive(node_b_, sent.frame, 2, 8), OpenStatus::kAuthFailed);

    // The same slot of the next superframe
    const std::vector<uint8_t> beacon = NextSuperframe(3);
    ASSERT_EQ(HearBeacon(node_b_, beacon, 3).verdict, BeaconVerdict::kFollow);
    EXPECT_EQ(Receive(manager_, sent.frame, 3, 7), OpenStatus::kAuthFailed);
    EXPECT_EQ(Receive(node_b_, sent.frame, 3, 7), OpenStatus::kAuthFailed);
    EXPECT_EQ(manager_.engine->GetStats().rx_auth_failed, 2u);
    EXPECT_EQ(manager_.engine->GetStats().fail_count, 2u);
}

// Section 13 test 4. Lean: safe_two_marks_no_double_accept,
// risk_slot_two_frames_one_slot.
TEST_F(SecurityEngineTest, FrameOfferedTwiceInItsSlotIsDispatchedOnce) {
    FormNetwork();
    Sent sent = Send(node_a_, PlainData(0xFFFF, kNodeA), 2, 7);
    ASSERT_EQ(sent.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(manager_, sent.frame, 2, 7), OpenStatus::kAccepted);
    const uint32_t calls = FrameTagger::TotalCmacCalls();
    EXPECT_EQ(Receive(manager_, sent.frame, 2, 7), OpenStatus::kGateRefused);
    EXPECT_EQ(Receive(manager_, sent.frame, 2, 7, 40),
              OpenStatus::kGateRefused);
    EXPECT_EQ(FrameTagger::TotalCmacCalls(), calls);
    EXPECT_EQ(manager_.engine->GetStats().rx_accepted,
              3u);  // two joins, one frame
}

// Section 13 test 5 at the level of the engine. Lean:
// safe_two_marks_seal_unique. Rule S5 is tested with the protocol.
TEST_F(SecurityEngineTest, SecondSealInOneSlotIsRefused) {
    FormNetwork();
    ASSERT_EQ(Send(node_a_, PlainData(kManager, kNodeA, 1), 2, 7).status,
              SealStatus::kSealed);
    const std::vector<uint8_t> plain = PlainData(kManager, kNodeA, 2);
    Sent second = Send(node_a_, plain, 2, 7, 50);
    EXPECT_EQ(second.status, SealStatus::kRefused);
    // The frame is untouched, so it can go back to its queue
    EXPECT_EQ(second.frame, plain);
    EXPECT_EQ(node_a_.engine->GetStats().tx_seal_refused, 1u);
    // The next slot takes it
    EXPECT_EQ(Send(node_a_, plain, 2, 8).status, SealStatus::kSealed);
}

// Section 13 test 6. Lean: safe_two_marks_accepts_frame_handled_after_seal,
// risk_one_mark_refuses_frame_handled_after_seal.
TEST_F(SecurityEngineTest, FrameHeardBeforeOwnSealAndHandledAfterIsAccepted) {
    FormNetwork();
    // Node B sends in the first subslot of a shared slot
    Sent early = Send(node_b_, PlainData(0xFFFF, kNodeB), 2, 9, 2);
    ASSERT_EQ(early.status, SealStatus::kSealed);
    // Node A seals in a later subslot of the same slot
    Sent own = Send(node_a_, PlainData(0xFFFF, kNodeA), 2, 9, 50);
    ASSERT_EQ(own.status, SealStatus::kSealed);
    // Then node A handles the frame it heard before
    EXPECT_EQ(Receive(node_a_, early.frame, 2, 9, 2), OpenStatus::kAccepted);
    // And node A's frame went out and is accepted as well
    EXPECT_EQ(Receive(node_b_, own.frame, 2, 9, 50), OpenStatus::kAccepted);
}

// Rule S3.5: the whole frame lies in the slot of its stamp
TEST_F(SecurityEngineTest, FrameThatCrossesTheSlotEndIsNotSealed) {
    FormNetwork();
    EXPECT_EQ(Send(node_a_, PlainData(kManager, kNodeA), 2, 7,
                   kSlotMs - kAirtimeMs + 1)
                  .status,
              SealStatus::kRefused);
    EXPECT_EQ(Send(node_a_, PlainData(kManager, kNodeA), 2, 7,
                   kSlotMs - kAirtimeMs - 1)
                  .status,
              SealStatus::kSealed);
}

// Rule S9 and rule R2.1
TEST_F(SecurityEngineTest, TypesWithoutAProtectedFormAndPlainFramesAreDropped) {
    FormNetwork();
    // Type 0x51 has no row in the table
    std::vector<uint8_t> no_row = Header(kManager, kNodeA, 0x51, 0);
    EXPECT_EQ(Send(node_a_, no_row, 2, 7).status, SealStatus::kDropped);
    // The unversioned beacon neither
    std::vector<uint8_t> old_beacon = Header(0xFFFF, kNodeA, 0x46, 0);
    EXPECT_EQ(Send(node_a_, old_beacon, 2, 7).status, SealStatus::kDropped);

    const uint32_t calls = FrameTagger::TotalCmacCalls();
    EXPECT_EQ(Receive(manager_, PlainData(kManager, kNodeA), 2, 7),
              OpenStatus::kPlain);
    EXPECT_EQ(manager_.engine->GetStats().rx_plain_dropped, 1u);
    // A tagged frame of that type is refused by its type
    std::vector<uint8_t> tagged_no_row = Hex("010a020ad104aabbccdd");
    EXPECT_EQ(Receive(manager_, tagged_no_row, 2, 7), OpenStatus::kMalformed);
    EXPECT_EQ(manager_.engine->GetStats().rx_malformed, 1u);
    EXPECT_EQ(FrameTagger::TotalCmacCalls(), calls);
}

// Every frame type the protocol sends leaves with a tag, and a frame of any
// type leaves with a tag or not at all. On the way in, no type is accepted
// without a tag that verifies.
TEST_F(SecurityEngineTest, EveryFrameTypeIsTaggedOrNotSent) {
    FormOldNetwork();
    uint32_t index = 21;
    const auto next = [&]() {
        ++index;
        const std::vector<uint8_t> beacon = NextSuperframe(index);
        ASSERT_EQ(HearBeacon(node_a_, beacon, index).verdict,
                  BeaconVerdict::kFollow);
        ASSERT_EQ(HearBeacon(node_b_, beacon, index).verdict,
                  BeaconVerdict::kFollow);
    };

    // The types of ordinary frames: data, broadcast, reliable, group,
    // acknowledgment, routing table, slot request, slot allocation and
    // election claim
    for (const uint8_t type :
         {0x11, 0x12, 0x13, 0x14, 0x21, 0x32, 0x44, 0x45, 0x47}) {
        SCOPED_TRACE(static_cast<int>(type));
        next();
        std::vector<uint8_t> plain = PlainData(kNodeB, kNodeA);
        plain[4] = type;
        Sent sent = Send(node_a_, plain, index, 7);
        ASSERT_EQ(sent.status, SealStatus::kSealed);
        EXPECT_EQ(sent.frame[4], type | 0x88);
        EXPECT_EQ(sent.frame.size(), plain.size() + kTagSize);
        // One bit of the tag, of the payload or of the header fails
        for (const size_t at : {sent.frame.size() - 1, size_t{8}, size_t{2}}) {
            std::vector<uint8_t> forged = sent.frame;
            forged[at] ^= 0x01;
            EXPECT_NE(Receive(node_b_, forged, index, 7),
                      OpenStatus::kAccepted);
        }
        // The plain frame is not accepted
        EXPECT_EQ(Receive(node_b_, plain, index, 7), OpenStatus::kPlain);
        EXPECT_EQ(Receive(node_b_, sent.frame, index, 7),
                  OpenStatus::kAccepted);
    }

    // The sync beacon, as a relay forwards it
    next();
    Sent beacon =
        Send(node_a_, PlainBeacon(kNodeA, kManager, MakeNetTime(1, index)),
             index, 2);
    ASSERT_EQ(beacon.status, SealStatus::kSealed);
    EXPECT_EQ(beacon.frame[4], 0xC9);
    EXPECT_EQ(beacon.frame.size(), 36u);

    // Join request and both join answers
    TestNode joiner(kNodeC);
    joiner.Boot();
    ASSERT_EQ(HearBeacon(joiner, last_beacon_, index).verdict,
              BeaconVerdict::kFollow);
    const std::optional<uint32_t> challenge = joiner.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    Sent request =
        Send(joiner, PlainJoinRequest(kManager, kNodeC, kNodeA, 0, *challenge),
             index, 5);
    ASSERT_EQ(request.status, SealStatus::kSealed);
    EXPECT_EQ(request.frame[4], 0xCA);
    EXPECT_EQ(request.frame.size(), 20u);
    std::vector<uint8_t> forged_request = request.frame;
    forged_request[10] ^= 0x01;
    EXPECT_NE(Receive(node_a_, forged_request, index, 5),
              OpenStatus::kAccepted);
    ASSERT_EQ(Receive(node_a_, request.frame, index, 5), OpenStatus::kAccepted);
    Sent relayed =
        Send(manager_, PlainJoinResponse(kNodeA, kManager, kNodeC), index, 8);
    ASSERT_EQ(relayed.status, SealStatus::kSealed);
    EXPECT_EQ(relayed.frame[4], 0xCB);
    EXPECT_EQ(relayed.frame.size(), 19u);
    Sent answer =
        Send(node_a_, PlainJoinResponse(kNodeC, kManager, 0), index, 9);
    ASSERT_EQ(answer.status, SealStatus::kSealed);
    EXPECT_EQ(answer.frame[4], 0xCB);
    EXPECT_EQ(answer.frame.size(), 25u);
    // Every byte of the answer is under the tag, the timing proof included
    for (size_t at = 0; at < answer.frame.size(); ++at) {
        std::vector<uint8_t> forged = answer.frame;
        forged[at] ^= 0x01;
        const OpenStatus status = Receive(joiner, forged, index, 9);
        if (at == 4 || at == 5) {
            // Type and size select the handling: the frame is another kind
            // of frame, and is not accepted as one
            EXPECT_NE(status, OpenStatus::kAccepted) << at;
        } else {
            // It no longer verifies with the joiner's challenge
            EXPECT_EQ(status, OpenStatus::kIgnored) << at;
        }
    }
    EXPECT_EQ(joiner.engine->GetStats().join_other_answers,
              answer.frame.size() - 2);
    EXPECT_FALSE(joiner.engine->gate().joined());
    EXPECT_EQ(Receive(joiner, answer.frame, index, 9), OpenStatus::kAccepted);

    // Any other type value: sealed with the protected bit, or not sent
    next();
    for (uint32_t type = 0; type < 256; ++type) {
        std::vector<uint8_t> plain = PlainData(kNodeB, kNodeA);
        plain[4] = static_cast<uint8_t>(type);
        node_a_.engine->StartSlot();
        std::vector<uint8_t> frame = plain;
        const SealStatus status =
            node_a_.engine->Seal(frame, At(index, 7), kAirtimeMs);
        if (status == SealStatus::kSealed) {
            EXPECT_EQ(frame[4] & 0x88, 0x88) << type;
            EXPECT_EQ(frame.size(), plain.size() + kTagSize) << type;
            // One frame per slot: the next type gets the next superframe
            next();
        } else {
            EXPECT_EQ(frame, plain) << type;
        }
    }
}

// Section 13 test 2 at the level of the engine: a wrong length is refused
// before the tag check
TEST_F(SecurityEngineTest, WrongLengthCostsNoTagCheck) {
    FormNetwork();
    Sent sent = Send(node_a_, PlainData(kManager, kNodeA), 2, 7);
    ASSERT_EQ(sent.status, SealStatus::kSealed);
    const uint32_t calls = FrameTagger::TotalCmacCalls();

    std::vector<uint8_t> shorter(sent.frame.begin(), sent.frame.end() - 1);
    EXPECT_EQ(Receive(manager_, shorter, 2, 7), OpenStatus::kMalformed);
    std::vector<uint8_t> longer = sent.frame;
    longer.push_back(0);
    EXPECT_EQ(Receive(manager_, longer, 2, 7), OpenStatus::kMalformed);

    // Join frames have one exact size each
    std::vector<uint8_t> join =
        Hex("010a050ac20f01020a020a000300000000ead4a674");
    EXPECT_EQ(Receive(manager_, join, 2, 7), OpenStatus::kMalformed);
    EXPECT_EQ(FrameTagger::TotalCmacCalls(), calls);
    EXPECT_EQ(Receive(manager_, sent.frame, 2, 7), OpenStatus::kAccepted);
}

// Section 13 test 20, rule F5 and rule R2.3
TEST_F(SecurityEngineTest, FramesOverTheCheckCapCostNoAes) {
    FormNetwork();
    Sent sent = Send(node_a_, PlainData(kManager, kNodeA), 2, 7);
    ASSERT_EQ(sent.status, SealStatus::kSealed);

    manager_.engine->StartSlot();
    const uint32_t before = FrameTagger::TotalCmacCalls();
    // subslots + 1 frames with a wrong tag are checked
    for (uint8_t i = 0; i < kCap; ++i) {
        std::vector<uint8_t> forged = sent.frame;
        forged.back() ^= static_cast<uint8_t>(i + 1);
        EXPECT_EQ(manager_.engine->Open(forged, At(2, 7) + kAirtimeMs,
                                        kAirtimeMs, kCap),
                  OpenStatus::kAuthFailed);
    }
    // Each check is one computation for the keystream and one for the tag
    EXPECT_EQ(FrameTagger::TotalCmacCalls(), before + 2 * kCap);

    // Frame number subslots + 2 is dropped without a check, even a good one
    std::vector<uint8_t> good = sent.frame;
    EXPECT_EQ(
        manager_.engine->Open(good, At(2, 7) + kAirtimeMs, kAirtimeMs, kCap),
        OpenStatus::kCheckCap);
    EXPECT_EQ(FrameTagger::TotalCmacCalls(), before + 2 * kCap);
    EXPECT_EQ(manager_.engine->GetStats().rx_check_cap, 1u);

    // Beacons count against the same cap
    std::vector<uint8_t> beacon = last_beacon_;
    EXPECT_EQ(
        node_a_.engine->Open(beacon, At(2, 0) + kAirtimeMs, kAirtimeMs, 0),
        OpenStatus::kCheckCap);

    // The next slot starts a new count
    manager_.engine->StartSlot();
    EXPECT_EQ(
        manager_.engine->Open(good, At(2, 7) + kAirtimeMs, kAirtimeMs, kCap),
        OpenStatus::kAccepted);
}

// Section 13 test 10. Lean: tradeoff_window_one_blocks_election.
TEST_F(SecurityEngineTest, AfterTwoMissedBeaconsOnlyElectionFramesPass) {
    FormOldNetwork();
    // Superframe 21: one beacon missed, data still flows
    Sent data = Send(node_a_, PlainData(kNodeB, kNodeA), 21, 7);
    ASSERT_EQ(data.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(node_b_, data.frame, 21, 7), OpenStatus::kAccepted);

    // Superframe 22: two missed. No data, in either direction.
    EXPECT_EQ(Send(node_a_, PlainData(kNodeB, kNodeA), 22, 7).status,
              SealStatus::kRefused);
    const uint32_t calls = FrameTagger::TotalCmacCalls();
    EXPECT_EQ(Receive(node_b_, data.frame, 22, 7), OpenStatus::kGateRefused);
    EXPECT_EQ(FrameTagger::TotalCmacCalls(), calls);

    // The election frame is sealed with the old owner and accepted by a
    // node of the same old term
    Sent claim = Send(node_a_, PlainClaim(kNodeA), 22, 8);
    ASSERT_EQ(claim.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(node_b_, claim.frame, 22, 8), OpenStatus::kAccepted);

    // Up to 16 superframes after the last beacon, not one more
    Sent last = Send(node_a_, PlainClaim(kNodeA), 20 + kElectionWindow, 8);
    ASSERT_EQ(last.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(node_b_, last.frame, 20 + kElectionWindow, 8),
              OpenStatus::kAccepted);
    EXPECT_EQ(Send(node_a_, PlainClaim(kNodeA), 21 + kElectionWindow, 8).status,
              SealStatus::kRefused);
    Sent late = Send(manager_, PlainClaim(kManager), 20, 9);
    EXPECT_EQ(Receive(node_b_, late.frame, 21 + kElectionWindow, 9),
              OpenStatus::kGateRefused);
}

// A node that joined recently takes no part in an election: its election
// floor lies kElectionWindow - kTimeWindow above its floor
TEST_F(SecurityEngineTest, ElectionFloorKeepsARecentJoinerOut) {
    FormOldNetwork();
    TestNode recent(kNodeC);
    recent.Boot();
    const std::vector<uint8_t> beacon = NextSuperframe(21);
    ASSERT_EQ(HearBeacon(recent, beacon, 21).verdict, BeaconVerdict::kFollow);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 21).verdict, BeaconVerdict::kFollow);
    Join(recent, 21);
    const std::vector<uint8_t> next = NextSuperframe(22);
    ASSERT_EQ(HearBeacon(recent, next, 22).verdict, BeaconVerdict::kFollow);
    ASSERT_EQ(HearBeacon(node_a_, next, 22).verdict, BeaconVerdict::kFollow);
    const std::vector<uint8_t> third = NextSuperframe(23);
    ASSERT_EQ(HearBeacon(recent, third, 23).verdict, BeaconVerdict::kFollow);
    ASSERT_EQ(HearBeacon(node_a_, third, 23).verdict, BeaconVerdict::kFollow);

    // Data passes: the node is at its floor
    Sent data = Send(recent, PlainData(kManager, kNodeC), 23, 7);
    ASSERT_EQ(data.status, SealStatus::kSealed);
    // Election frames do not, in either direction
    EXPECT_EQ(Send(recent, PlainClaim(kNodeC), 23, 8).status,
              SealStatus::kRefused);
    Sent claim = Send(node_a_, PlainClaim(kNodeA), 23, 9);
    ASSERT_EQ(claim.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(recent, claim.frame, 23, 9), OpenStatus::kGateRefused);
    EXPECT_EQ(Receive(manager_, claim.frame, 23, 9), OpenStatus::kAccepted);
}

// --- Beacons ----------------------------------------------------------------

// Rule B1: order of the checks, none of the early ones costs a tag check
TEST_F(SecurityEngineTest, BeaconChecksComeBeforeTheTag) {
    const std::vector<uint8_t> beacon = NextSuperframe(0);
    const uint32_t calls = FrameTagger::TotalCmacCalls();

    // Size other than 36
    std::vector<uint8_t> long_beacon = beacon;
    long_beacon.push_back(0);
    long_beacon[5] = 31;
    EXPECT_EQ(Receive(node_a_, long_beacon, 0, 0), OpenStatus::kMalformed);
    // A beacon cut to a tag of 4 bytes, as every other frame has
    std::vector<uint8_t> short_tag(beacon.begin(), beacon.end() - 4);
    short_tag[5] = 26;
    EXPECT_EQ(Receive(node_a_, short_tag, 0, 0), OpenStatus::kMalformed);

    // Another wire version
    std::vector<uint8_t> other_version = beacon;
    other_version[6] = 0x2E;
    EXPECT_EQ(Receive(node_a_, other_version, 0, 0), OpenStatus::kGateRefused);

    // PROTECTED flag missing, the flag of the 8-byte tag missing, and the
    // ENCRYPTED flag missing: the beacon of firmware that only authenticates
    ASSERT_EQ(beacon[6], 0x4E);
    std::vector<uint8_t> not_protected = beacon;
    not_protected[6] = 0x4C;
    EXPECT_EQ(Receive(node_a_, not_protected, 0, 0), OpenStatus::kGateRefused);
    std::vector<uint8_t> no_tag8 = beacon;
    no_tag8[6] = 0x4A;
    EXPECT_EQ(Receive(node_a_, no_tag8, 0, 0), OpenStatus::kGateRefused);
    std::vector<uint8_t> not_encrypted = beacon;
    not_encrypted[6] = 0x46;
    EXPECT_EQ(Receive(node_a_, not_encrypted, 0, 0), OpenStatus::kGateRefused);

    EXPECT_EQ(FrameTagger::TotalCmacCalls(), calls);

    // The tag is checked next and a failure is counted (rule F1). A flip
    // in the encrypted configuration hash is such a failure.
    std::vector<uint8_t> forged = beacon;
    forged[21] ^= 0x01;
    EXPECT_EQ(Receive(node_a_, forged, 0, 0), OpenStatus::kAuthFailed);
    EXPECT_EQ(node_a_.engine->GetStats().fail_count, 1u);
    std::vector<uint8_t> flipped_hash = beacon;
    flipped_hash[7] ^= 0x01;
    EXPECT_EQ(Receive(node_a_, flipped_hash, 0, 0), OpenStatus::kAuthFailed);
    EXPECT_EQ(node_a_.engine->GetStats().fail_count, 2u);

    // Another shared configuration under the same key is read after the
    // tag, since the hash is encrypted, and is no failed check
    const std::vector<uint8_t> other_hash = RemadeBeacon(
        beacon, [](std::vector<uint8_t>& frame) { frame[7] ^= 0x01; });
    std::vector<uint8_t> left;
    EXPECT_EQ(Receive(node_a_, other_hash, 0, 0, 10, &left),
              OpenStatus::kGateRefused);
    ExpectWiped(left, other_hash.size(), kBeaconTagSize);
    EXPECT_EQ(node_a_.engine->GetStats().fail_count, 2u);
    EXPECT_EQ(Receive(node_a_, beacon, 0, 0), OpenStatus::kAccepted);
}

// Rule T1: the manager's time advances by one per superframe and members
// follow it
TEST_F(SecurityEngineTest, TimeAdvancesWithTheSuperframes) {
    Run(0, 5, {&node_a_});
    EXPECT_EQ(manager_.engine->gate().seen(), MakeNetTime(1, 5));
    EXPECT_EQ(node_a_.engine->gate().seen(), MakeNetTime(1, 5));
    EXPECT_EQ(node_a_.engine->ClockAt(At(5, 3)), MakeNetTime(1, 5));
    // The member's own clock runs on without a beacon
    EXPECT_EQ(node_a_.engine->ClockAt(At(7, 3)), MakeNetTime(1, 7));
    EXPECT_EQ(node_a_.engine->StampAt(At(6, 4)), (Stamp{MakeNetTime(1, 6), 4}));
}

// Section 13 test 18. Lean: safe_time_never_back2.
TEST_F(SecurityEngineTest, RecordedBeaconWithALowerTimeIsRefused) {
    Run(0, 2, {&node_a_});
    const std::vector<uint8_t> old_beacon = NextSuperframe(3);
    ASSERT_EQ(HearBeacon(node_a_, old_beacon, 3).verdict,
              BeaconVerdict::kFollow);
    Run(4, 6, {&node_a_});

    const Heard heard = HearBeacon(node_a_, old_beacon, 7);
    EXPECT_EQ(heard.status, OpenStatus::kAccepted);
    EXPECT_EQ(heard.verdict, BeaconVerdict::kRefuse);
    EXPECT_EQ(node_a_.engine->gate().seen(), MakeNetTime(1, 6));
    EXPECT_EQ(node_a_.engine->GetStats().beacon_refused, 1u);
}

// Section 13 test 17. Lean: safe_one_beacon_changes_nothing,
// tradeoff_term_change_takes_two_beacons.
TEST_F(SecurityEngineTest, NewManagerNeedsTwoBeacons) {
    FormOldNetwork();
    // The manager is gone. Node B wins the election and starts a term.
    ASSERT_TRUE(
        node_b_.engine->StartTerm(kNetworkId, Sched(23), SuperframeStart(23)));
    EXPECT_EQ(node_b_.engine->gate().seen(), MakeNetTime(2, 0));
    const std::vector<uint8_t> first = Beacon(node_b_, 23);

    // One beacon of the new owner changes nothing on node A
    const Heard held = HearBeacon(node_a_, first, 23);
    EXPECT_EQ(held.status, OpenStatus::kAccepted);
    EXPECT_EQ(held.verdict, BeaconVerdict::kHold);
    EXPECT_EQ(node_a_.engine->member().owner, kManager);
    EXPECT_EQ(node_a_.engine->gate().seen(), MakeNetTime(1, 20));
    EXPECT_EQ(node_a_.engine->GetStats().beacon_held, 1u);
    // Frames of the new term do not pass yet
    Sent data = Send(node_b_, PlainData(kNodeA, kNodeB), 23, 7);
    ASSERT_EQ(data.status, SealStatus::kSealed);
    EXPECT_NE(Receive(node_a_, data.frame, 23, 7), OpenStatus::kAccepted);

    // The second beacon switches, and frames flow in that superframe
    ASSERT_TRUE(
        node_b_.engine->ManagerSuperframeStart(Sched(24), SuperframeStart(24)));
    const std::vector<uint8_t> second = Beacon(node_b_, 24);
    const Heard confirmed = HearBeacon(node_a_, second, 24);
    EXPECT_EQ(confirmed.verdict, BeaconVerdict::kConfirm);
    EXPECT_EQ(node_a_.engine->member().owner, kNodeB);
    EXPECT_EQ(node_a_.engine->gate().seen(), MakeNetTime(2, 1));

    Sent to_a = Send(node_b_, PlainData(kNodeA, kNodeB), 24, 7);
    ASSERT_EQ(to_a.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(node_a_, to_a.frame, 24, 7), OpenStatus::kAccepted);
    Sent to_b = Send(node_a_, PlainData(kNodeB, kNodeA), 24, 8);
    ASSERT_EQ(to_b.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(node_b_, to_b.frame, 24, 8), OpenStatus::kAccepted);
}

// A single beacon of a new owner, never confirmed, leaves the node as it was
TEST_F(SecurityEngineTest, UnconfirmedBeaconIsForgotten) {
    FormOldNetwork();
    TestNode rogue(kNodeC);
    rogue.Boot();
    ASSERT_TRUE(
        rogue.engine->StartTerm(kNetworkId, Sched(21), SuperframeStart(21)));
    // The term of a node that never followed the network is not above it,
    // so its beacon is refused. A higher one is held.
    const std::vector<uint8_t> low = Beacon(rogue, 21);
    EXPECT_EQ(HearBeacon(node_a_, low, 21).verdict, BeaconVerdict::kRefuse);

    ASSERT_TRUE(
        rogue.engine->StartTerm(kNetworkId, Sched(21), SuperframeStart(21)));
    const std::vector<uint8_t> higher = Beacon(rogue, 21);
    EXPECT_EQ(HearBeacon(node_a_, higher, 21).verdict, BeaconVerdict::kHold);

    // The manager's next beacon is followed as before
    const std::vector<uint8_t> beacon = NextSuperframe(21);
    EXPECT_EQ(HearBeacon(node_a_, beacon, 21).verdict, BeaconVerdict::kFollow);
    EXPECT_EQ(node_a_.engine->member().owner, kManager);
}

// Section 13 test 18. Lean: safe_jump_bounded, safe_far_jump_needs_challenge.
TEST_F(SecurityEngineTest, BeaconFarAheadLeadsToARejoin) {
    FormNetwork();
    // The manager restarts with a record 20 terms ahead
    SecurityRecord record;
    ASSERT_TRUE(manager_.store->Load(record));
    record.reserved_term = 20;
    ASSERT_TRUE(manager_.store->Store(record));
    manager_.Boot();
    ASSERT_TRUE(
        manager_.engine->StartTerm(kNetworkId, Sched(3), SuperframeStart(3)));
    const std::vector<uint8_t> beacon = Beacon(manager_, 3);
    ASSERT_EQ(BeaconNetTime(beacon), MakeNetTime(21, 0));

    const Heard heard = HearBeacon(node_a_, beacon, 3);
    EXPECT_EQ(heard.verdict, BeaconVerdict::kChallenge);
    EXPECT_EQ(node_a_.CountEvents(SecurityEvent::kTimeJumpNeedsRejoin), 1u);
    // Not followed: the node is no member until it has joined again
    EXPECT_FALSE(node_a_.engine->gate().joined());
    EXPECT_TRUE(node_a_.engine->gate().tentative());
    EXPECT_EQ(Send(node_a_, PlainData(kManager, kNodeA), 3, 7).status,
              SealStatus::kRefused);
    // Its marks are kept
    EXPECT_EQ(node_a_.engine->gate().seal_mark(),
              (Stamp{MakeNetTime(1, 0), 3}));

    // The join with a fresh challenge brings it back
    node_a_.engine->AnchorToBeacon(MakeNetTime(21, 0), At(3, 0) + kAirtimeMs,
                                   Sched(3));
    Join(node_a_, 3);
    EXPECT_EQ(node_a_.engine->gate().floor(), MakeNetTime(21, 0) + 2);
}

// Rule B5
TEST_F(SecurityEngineTest, RelayForwardsOneBeaconPerNetworkTime) {
    FormNetwork();
    const std::vector<uint8_t> beacon = NextSuperframe(3);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 3).verdict, BeaconVerdict::kFollow);

    // The forwarded copy keeps the network time and gets a new tag
    Sent forwarded =
        Send(node_a_, PlainBeacon(kNodeA, kManager, MakeNetTime(1, 3)), 3, 1);
    ASSERT_EQ(forwarded.status, SealStatus::kSealed);
    EXPECT_EQ(BeaconNetTime(forwarded.frame), MakeNetTime(1, 3));
    EXPECT_EQ(node_a_.engine->beacon_fwd_high(), MakeNetTime(1, 3));
    EXPECT_NE(forwarded.frame, beacon);

    // A node behind the relay follows it
    TestNode far(kNodeC);
    far.Boot();
    EXPECT_EQ(HearBeacon(far, forwarded.frame, 3).verdict,
              BeaconVerdict::kFollow);

    // The same time is not forwarded twice, an older one neither
    EXPECT_EQ(
        Send(node_a_, PlainBeacon(kNodeA, kManager, MakeNetTime(1, 3)), 3, 2)
            .status,
        SealStatus::kDropped);
    EXPECT_EQ(
        Send(node_a_, PlainBeacon(kNodeA, kManager, MakeNetTime(1, 2)), 3, 2)
            .status,
        SealStatus::kDropped);

    // A beacon is outside the join and floor rules: a node below its floor
    // forwards it
    TestNode fresh(0x0A06);
    fresh.Boot();
    const std::vector<uint8_t> next = NextSuperframe(4);
    ASSERT_EQ(HearBeacon(fresh, next, 4).verdict, BeaconVerdict::kFollow);
    EXPECT_EQ(
        Send(fresh, PlainBeacon(0x0A06, kManager, MakeNetTime(1, 4)), 4, 1)
            .status,
        SealStatus::kSealed);
}

// Rule B5: one mark per owner. A relay that forwarded a beacon of a second
// manager with a higher time still forwards the next beacons of its own
// manager, and each of the two once per network time.
TEST_F(SecurityEngineTest, ForwardMarkIsKeptPerOwner) {
    FormOldNetwork();
    ASSERT_TRUE(
        node_b_.engine->StartTerm(kNetworkId, Sched(21), SuperframeStart(21)));
    const uint32_t other_time = MakeNetTime(2, 0);

    // The beacon of the other manager is forwarded once
    EXPECT_EQ(
        Send(node_a_, PlainBeacon(kNodeA, kNodeB, other_time), 21, 1).status,
        SealStatus::kSealed);
    EXPECT_EQ(
        Send(node_a_, PlainBeacon(kNodeA, kNodeB, other_time), 21, 2).status,
        SealStatus::kDropped);

    // The node's own manager is at a lower time and is forwarded as before
    const std::vector<uint8_t> beacon = NextSuperframe(22);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 22).verdict, BeaconVerdict::kFollow);
    ASSERT_LT(MakeNetTime(1, 22), other_time);
    EXPECT_EQ(
        Send(node_a_, PlainBeacon(kNodeA, kManager, MakeNetTime(1, 22)), 22, 1)
            .status,
        SealStatus::kSealed);
    EXPECT_EQ(node_a_.engine->beacon_fwd_high(), MakeNetTime(1, 22));
    EXPECT_EQ(
        Send(node_a_, PlainBeacon(kNodeA, kManager, MakeNetTime(1, 22)), 22, 2)
            .status,
        SealStatus::kDropped);

    // And the other manager's next beacon too
    EXPECT_EQ(Send(node_a_, PlainBeacon(kNodeA, kNodeB, other_time + 1), 22, 3)
                  .status,
              SealStatus::kSealed);
    EXPECT_EQ(
        Send(node_a_, PlainBeacon(kNodeA, kNodeB, other_time), 22, 4).status,
        SealStatus::kDropped);
}

// Rule B2: the candidate of another manager is kept when a beacon of the
// same owner with the same or a lower time comes again, so a copy of the
// first beacon cannot stand in for the second.
TEST_F(SecurityEngineTest, CopyOfAHeldBeaconDoesNotConfirmIt) {
    FormOldNetwork();
    ASSERT_TRUE(
        node_b_.engine->StartTerm(kNetworkId, Sched(23), SuperframeStart(23)));
    const std::vector<uint8_t> first = Beacon(node_b_, 23);
    ASSERT_TRUE(
        node_b_.engine->ManagerSuperframeStart(Sched(24), SuperframeStart(24)));
    const std::vector<uint8_t> second = Beacon(node_b_, 24);

    // The later beacon is held first, then the earlier one arrives
    ASSERT_EQ(HearBeacon(node_a_, second, 24).verdict, BeaconVerdict::kHold);
    EXPECT_EQ(node_a_.engine->member().candidate.net_time, MakeNetTime(2, 1));
    EXPECT_EQ(HearBeacon(node_a_, first, 24).verdict, BeaconVerdict::kHold);
    EXPECT_EQ(node_a_.engine->member().candidate.net_time, MakeNetTime(2, 1));
    EXPECT_EQ(HearBeacon(node_a_, second, 24).verdict, BeaconVerdict::kHold);
    EXPECT_EQ(node_a_.engine->member().owner, kManager);

    // The next one confirms
    ASSERT_TRUE(
        node_b_.engine->ManagerSuperframeStart(Sched(25), SuperframeStart(25)));
    EXPECT_EQ(HearBeacon(node_a_, Beacon(node_b_, 25), 25).verdict,
              BeaconVerdict::kConfirm);
    EXPECT_EQ(node_a_.engine->member().owner, kNodeB);
}

// --- Timing budget ----------------------------------------------------------

constexpr uint32_t kGuardMs = 20;
/// Clock error a timing proof starts with in these tests: 100 ms between
/// request and answer, and the resolution of the proof
constexpr uint32_t kProofDriftUs =
    ClockDriftUs(kSlotMs, 0, 0) + kTimingProofResolutionUs;

/// A beacon of superframe @p index as the service judges it: the beacon
/// puts the start of its superframe @p late_ms after the place the node's
/// schedule has it, and the node's clock drifted @p drift_us since the
/// last beacon it followed. The schedule moves when the beacon is followed.
BeaconVerdict HearTimed(TestNode& node, const std::vector<uint8_t>& beacon,
                        uint32_t index, int32_t late_ms, uint32_t drift_us = 0,
                        uint32_t duration_ms = kSuperframeMs) {
    std::vector<uint8_t> plain;
    if (Receive(node, beacon, index, 0, 10, &plain) != OpenStatus::kAccepted) {
        return BeaconVerdict::kForeign;
    }
    BeaconTiming timing;
    timing.start_ms = SuperframeStart(index) + static_cast<uint32_t>(late_ms);
    timing.duration_ms = duration_ms;
    timing.slot_ms = kSlotMs;
    timing.guard_ms = kGuardMs;
    timing.drift_us = drift_us;
    const uint16_t owner = static_cast<uint16_t>(plain[14] | (plain[15] << 8));
    const uint32_t net_time = BeaconNetTime(plain);
    // The reception ends inside the superframe the beacon opens
    const uint32_t rx_ms = timing.start_ms + 10 + kAirtimeMs;
    const BeaconVerdict verdict =
        node.engine->OnBeacon(kNetworkId, owner, net_time, rx_ms, &timing);
    if (verdict == BeaconVerdict::kFollow ||
        verdict == BeaconVerdict::kEarlier) {
        node.engine->TimingTaken(true);
        SecurityEngine::Schedule schedule = Sched(index);
        schedule.superframe_start_ms = timing.start_ms;
        schedule.total_slots = static_cast<uint16_t>(duration_ms / kSlotMs);
        node.engine->AnchorToBeacon(net_time, rx_ms, schedule);
    }
    return verdict;
}

// Rule B7. A beacon that puts the superframe later than the node's clock is
// followed while the sum of all corrections since the timing proof stays
// inside the guard time plus the drift. Lean: safe_budget_lag_bounded.
TEST_F(SecurityEngineTest, LateBeaconsAreFollowedOnlyInsideTheBudget) {
    FormNetwork();
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 0);
    EXPECT_EQ(node_a_.engine->timing().drift_us, kProofDriftUs);

    // 8 ms late, twice: 16 of the 20 ms are used
    g_base_ms += 8;
    EXPECT_EQ(HearTimed(node_a_, NextSuperframe(3), 3, 0),
              BeaconVerdict::kFollow);
    // The helper reads the place from the moved base: the engine's anchor
    // is 8 ms behind it
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 8);
    g_base_ms += 8;
    EXPECT_EQ(HearTimed(node_a_, NextSuperframe(4), 4, 0),
              BeaconVerdict::kFollow);
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 16);

    // 8 ms more would be 24, with 3 ms of drift allowed: refused, and
    // nothing changes
    g_base_ms += 8;
    const std::vector<uint8_t> late = NextSuperframe(5);
    EXPECT_EQ(HearTimed(node_a_, late, 5, 0), BeaconVerdict::kRefuse);
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 16);
    EXPECT_EQ(node_a_.engine->gate().seen(), MakeNetTime(1, 4));
    EXPECT_EQ(node_a_.engine->GetStats().beacon_late, 1u);

    // The same beacon 4 ms late is inside
    g_base_ms -= 8;
    EXPECT_EQ(HearTimed(node_a_, late, 5, 4), BeaconVerdict::kFollow);
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 20);
    g_base_ms = kBaseMs;
}

// Rule B7, "earlier is truer". A beacon of a new network time that puts the
// superframe earlier than the node's clock is followed at any distance,
// and takes the lateness back. Lean: fixed_earlier_beacon_resets.
TEST_F(SecurityEngineTest, EarlierBeaconIsFollowedAtAnyDistance) {
    FormNetwork();
    EXPECT_EQ(HearTimed(node_a_, NextSuperframe(3), 3, 16),
              BeaconVerdict::kFollow);
    ASSERT_EQ(node_a_.engine->timing().shift_ms, 16);

    // The node's schedule is 16 ms late. The true beacon is 16 ms early
    // for it.
    EXPECT_EQ(HearTimed(node_a_, NextSuperframe(4), 4, 0),
              BeaconVerdict::kFollow);
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 0);

    // Half a superframe early is followed as well
    EXPECT_EQ(HearTimed(node_a_, NextSuperframe(5), 5,
                        -static_cast<int32_t>(kSuperframeMs / 2)),
              BeaconVerdict::kFollow);
    EXPECT_EQ(node_a_.engine->timing().shift_ms,
              -static_cast<int64_t>(kSuperframeMs / 2));
    EXPECT_EQ(node_a_.engine->GetStats().beacon_late, 0u);
}

// Rule B7. A beacon of a network time the node followed already is never
// early: where it arrives says nothing. Lean: the hypothesis of
// fixed_earlier_beacon_resets is a beacon of a new time.
TEST_F(SecurityEngineTest, OldNetworkTimeNeverCountsAsEarly) {
    FormNetwork();
    const std::vector<uint8_t> beacon3 = NextSuperframe(3);
    EXPECT_EQ(HearTimed(node_a_, beacon3, 3, 0), BeaconVerdict::kFollow);
    const std::vector<uint8_t> beacon4 = NextSuperframe(4);
    EXPECT_EQ(HearTimed(node_a_, beacon4, 4, 0), BeaconVerdict::kFollow);

    for (const int32_t place : {-500, -50, 0, 50}) {
        SCOPED_TRACE(place);
        EXPECT_EQ(HearTimed(node_a_, beacon4, 5, place),
                  BeaconVerdict::kRefuse);
        EXPECT_EQ(HearTimed(node_a_, beacon3, 5, place),
                  BeaconVerdict::kRefuse);
    }
    EXPECT_EQ(node_a_.engine->gate().seen(), MakeNetTime(1, 4));
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 0);
}

// Rule B7. A copy of a beacon the node missed arrives whole superframes
// late. The node's own count of superframes says where the superframe of
// that network time started, so the copy is as late as it is.
// Lean: defect_a2_one_lost_beacon_holds_member_late.
TEST_F(SecurityEngineTest, CopyOfAMissedBeaconIsLateByWholeSuperframes) {
    FormNetwork();
    const std::vector<uint8_t> missed = NextSuperframe(3);
    const std::vector<uint8_t> beacon4 = NextSuperframe(4);

    // The beacon of superframe 3 arrives in the sync slot of superframe 4
    std::vector<uint8_t> plain;
    ASSERT_EQ(Receive(node_a_, missed, 4, 0, 10, &plain),
              OpenStatus::kAccepted);
    BeaconTiming timing;
    timing.start_ms = SuperframeStart(4);
    timing.duration_ms = kSuperframeMs;
    timing.slot_ms = kSlotMs;
    timing.guard_ms = kGuardMs;
    EXPECT_EQ(node_a_.engine->OnBeacon(kNetworkId, kManager, MakeNetTime(1, 3),
                                       At(4, 0) + kAirtimeMs, &timing),
              BeaconVerdict::kRefuse);
    EXPECT_EQ(node_a_.engine->GetStats().beacon_late, 1u);

    // The beacon of superframe 4 in its place is followed
    EXPECT_EQ(HearTimed(node_a_, beacon4, 4, 0), BeaconVerdict::kFollow);
    EXPECT_TRUE(node_a_.engine->gate().joined());
}

// Rule B7. Beacons of the followed manager that are too late, two in a row,
// make the node ask for a new timing proof: it joins again and claims
// nothing meanwhile. One late beacon between beacons that fit changes
// nothing.
TEST_F(SecurityEngineTest, TwoLateBeaconsInARowAskForANewProof) {
    FormNetwork();
    // One late beacon, then one that fits
    EXPECT_EQ(HearTimed(node_a_, NextSuperframe(3), 3, 60),
              BeaconVerdict::kRefuse);
    EXPECT_EQ(HearTimed(node_a_, NextSuperframe(4), 4, 0),
              BeaconVerdict::kFollow);
    EXPECT_TRUE(node_a_.engine->gate().joined());

    // Every beacon of the manager is 60 ms later than the budget of this
    // node allows
    EXPECT_EQ(HearTimed(node_a_, NextSuperframe(5), 5, 60),
              BeaconVerdict::kRefuse);
    EXPECT_TRUE(node_a_.engine->gate().joined());
    EXPECT_EQ(HearTimed(node_a_, NextSuperframe(6), 6, 60),
              BeaconVerdict::kChallenge);
    EXPECT_FALSE(node_a_.engine->gate().joined());
    EXPECT_TRUE(node_a_.engine->gate().tentative());
    EXPECT_EQ(node_a_.engine->GetStats().beacon_late, 3u);
    EXPECT_EQ(node_a_.engine->GetStats().late_beacon_rejoins, 1u);
    ASSERT_EQ(node_a_.CountEvents(SecurityEvent::kBeaconsTooLate), 1u);
    EXPECT_EQ(node_a_.events.back().second, 60u);

    // A node that is not joined seals only its join request
    EXPECT_NE(Send(node_a_, PlainClaim(kNodeA), 6, 5).status,
              SealStatus::kSealed);
    EXPECT_NE(Send(node_a_, PlainData(kManager, kNodeA), 6, 6).status,
              SealStatus::kSealed);
}

// Rule B7. The budget grows with the honest drift of the clock, so a node
// whose crystal runs at the edge of its tolerance is never refused: the
// worst allowed drift, superframe after superframe, until the renewal.
// Lean: safe_budget_true_beacon_followed.
TEST_F(SecurityEngineTest, WorstAllowedDriftIsFollowedUntilTheRenewal) {
    FormNetwork();
    // 2 ms of honest error a superframe, all of it in the late direction
    constexpr uint32_t kDriftMs = 2;
    uint32_t index = 3;
    uint32_t followed = 0;
    BeaconVerdict verdict = BeaconVerdict::kFollow;
    while (index < 200) {
        g_base_ms += kDriftMs;
        verdict = HearTimed(node_a_, NextSuperframe(index), index, 0,
                            kDriftMs * 1000);
        if (verdict != BeaconVerdict::kFollow) {
            break;
        }
        ++followed;
        ++index;
        // The schedule is never later than the bound says
        EXPECT_LE(static_cast<uint64_t>(node_a_.engine->timing().shift_ms),
                  LatenessBoundMs(node_a_.engine->timing(), kGuardMs));
    }
    g_base_ms = kBaseMs;
    // Twice the drift reaches the slot of 100 ms after 23 superframes: 3 ms
    // of the proof and 2 ms a superframe
    EXPECT_EQ(followed, 23u);
    EXPECT_EQ(verdict, BeaconVerdict::kChallenge);
    EXPECT_EQ(node_a_.engine->GetStats().beacon_late, 0u);
    EXPECT_EQ(node_a_.engine->GetStats().timing_rejoins, 1u);
    EXPECT_EQ(node_a_.CountEvents(SecurityEvent::kTimingBudgetRenewal), 1u);
    EXPECT_FALSE(node_a_.engine->gate().joined());
}

// Rule B7. The drift is kept in microseconds, so a short superframe books
// what the clock can drift in it and not a whole millisecond.
TEST_F(SecurityEngineTest, DriftIsBookedWithoutRounding) {
    FormNetwork();
    // A superframe of 5 s at 40 ppm
    const uint32_t step_us = ClockDriftUs(5000, 0, 0);
    EXPECT_EQ(step_us, 200u);
    for (uint32_t index = 3; index < 97; ++index) {
        ASSERT_EQ(HearTimed(node_a_, NextSuperframe(index), index, 0, step_us),
                  BeaconVerdict::kFollow);
    }
    // 94 superframes: 18.8 ms
    EXPECT_EQ(node_a_.engine->timing().drift_us, kProofDriftUs + 94u * 200u);
    EXPECT_FALSE(node_a_.engine->TimingRenewalDue(kSlotMs));
}

// --- Timing proof -----------------------------------------------------------

// Rule B8. The answer to a join carries where in its slot the sponsor heard
// the request and how long ago. The node learns from it how late its own
// schedule is, whatever that schedule was.
TEST_F(SecurityEngineTest, JoinAnswerProvesTheSchedule) {
    const std::vector<uint8_t> beacon = NextSuperframe(0);
    // The node takes the beacon 35 ms later than it was sent
    std::vector<uint8_t> plain;
    ASSERT_EQ(Receive(node_a_, beacon, 0, 0, 10, &plain),
              OpenStatus::kAccepted);
    ASSERT_EQ(node_a_.engine->OnBeacon(kNetworkId, kManager, MakeNetTime(1, 0),
                                       At(0, 0) + kAirtimeMs),
              BeaconVerdict::kFollow);
    SecurityEngine::Schedule late = Sched(0);
    late.superframe_start_ms += 35;
    node_a_.engine->AnchorToBeacon(MakeNetTime(1, 0), At(0, 0) + kAirtimeMs,
                                   late);

    // Its request leaves 10 ms into its own slot 3: 45 ms into the slot of
    // the manager
    const std::optional<uint32_t> challenge =
        node_a_.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    Sent request = Send(
        node_a_, PlainJoinRequest(kManager, kNodeA, kManager, 0, *challenge), 0,
        3, 45);
    ASSERT_EQ(request.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(manager_, request.frame, 0, 3, 45),
              OpenStatus::kAccepted);
    Sent answer = Send(manager_, PlainJoinResponse(kNodeA, kManager, 0), 0, 5);
    ASSERT_EQ(answer.status, SealStatus::kSealed);
    // The echo: offset 45 ms, age 165 ms, distance 0
    const std::vector<uint8_t> clear_answer = ClearFrame(
        answer.frame,
        FrameContext(MakeNetTime(1, 0), 5, TagDomain::kFinalJoinResponse));
    const TimingEcho echo = DecodeTimingEcho(&clear_answer[15]);
    EXPECT_EQ(echo.rx_offset_ms, 45u);
    EXPECT_EQ(echo.age_ms, 2 * kSlotMs - 35u);
    EXPECT_EQ(echo.distance, 0u);

    // The answer arrives in slot 5 as the node counts, too
    ASSERT_EQ(Receive(node_a_, answer.frame, 0, 5, 45), OpenStatus::kAccepted);
    ASSERT_TRUE(node_a_.engine->gate().joined());
    const std::optional<ProvenTiming> proof = node_a_.engine->TakeTimingProof();
    ASSERT_TRUE(proof.has_value());
    EXPECT_EQ(proof->lateness_ms, 35);
    EXPECT_EQ(proof->superframe_start_ms, SuperframeStart(0));
    // The proof is taken once
    EXPECT_FALSE(node_a_.engine->TakeTimingProof().has_value());
    // The stamps of the node are those of the manager from here on
    EXPECT_EQ(node_a_.engine->StampAt(At(0, 7, 0)),
              manager_.engine->StampAt(At(0, 7, 0)));
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 0);
}

// Rule B8 against recorded frames around a join. The request leaves on
// time. Then the node gets recorded beacons that put its schedule three
// superframes and 250 ms late, and the answer with the same delay. The
// answer verifies, and the proof in it puts the node back on the true
// schedule: nothing the node heard after its request counts.
TEST_F(SecurityEngineTest, RecordedBeaconsAndALateAnswerCannotMoveAJoiner) {
    constexpr uint32_t kDelayMs = 3 * kSuperframeMs + 250;
    const std::vector<uint8_t> beacon0 = NextSuperframe(0);
    ASSERT_EQ(HearBeacon(node_a_, beacon0, 0).verdict, BeaconVerdict::kFollow);
    const std::optional<uint32_t> challenge =
        node_a_.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    Sent request =
        Send(node_a_,
             PlainJoinRequest(kManager, kNodeA, kManager, 0, *challenge), 0, 3);
    ASSERT_EQ(request.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(manager_, request.frame, 0, 3), OpenStatus::kAccepted);
    // The manager answers in superframe 1
    const std::vector<uint8_t> beacon1 = NextSuperframe(1);
    Sent answer = Send(manager_, PlainJoinResponse(kNodeA, kManager, 0), 1, 4);
    ASSERT_EQ(answer.status, SealStatus::kSealed);
    Sent data = Send(manager_, PlainData(kNodeA, kManager), 1, 6);
    ASSERT_EQ(data.status, SealStatus::kSealed);
    const std::vector<uint8_t> beacon2 = NextSuperframe(2);
    for (uint32_t index = 3; index <= 8; ++index) {
        NextSuperframe(index);
    }

    // The node hears beacon 1 with the delay and takes its timing, as a
    // node that is not joined does
    g_base_ms += kDelayMs;
    ASSERT_EQ(HearBeacon(node_a_, beacon1, 1).verdict, BeaconVerdict::kFollow);
    // The answer comes with the same delay, in the slot of its stamp as
    // the node counts now
    ASSERT_EQ(Receive(node_a_, answer.frame, 1, 4), OpenStatus::kAccepted);
    g_base_ms -= kDelayMs;
    ASSERT_TRUE(node_a_.engine->gate().joined());

    const std::optional<ProvenTiming> proof = node_a_.engine->TakeTimingProof();
    ASSERT_TRUE(proof.has_value());
    EXPECT_EQ(proof->lateness_ms, static_cast<int32_t>(kDelayMs));
    // The node counts the true time again: superframe 4 and a quarter
    const uint32_t now = At(1, 4) + kDelayMs;
    EXPECT_EQ(node_a_.engine->StampAt(now), manager_.engine->StampAt(now));
    EXPECT_EQ(node_a_.engine->ClockAt(now), MakeNetTime(1, 4));

    // The recorded frame of superframe 1 with the same delay is not in the
    // slot of its stamp any more
    std::vector<uint8_t> copy = data.frame;
    node_a_.engine->StartSlot();
    EXPECT_NE(node_a_.engine->Open(copy, At(1, 6) + kDelayMs + kAirtimeMs,
                                   kAirtimeMs, kCap),
              OpenStatus::kAccepted);
    // And the next recorded beacon with that delay is behind the clock
    g_base_ms += kDelayMs;
    const BeaconVerdict verdict = HearTimed(node_a_, beacon2, 2, 0);
    g_base_ms -= kDelayMs;
    EXPECT_TRUE(verdict == BeaconVerdict::kRefuse ||
                verdict == BeaconVerdict::kForeign);
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 0);
}

// Rule B8. A request that reaches the sponsor later than it was sent makes
// the measured offset larger. The node then puts its schedule earlier than
// the sponsor's, never later.
TEST_F(SecurityEngineTest, RequestThatArrivesLatePutsTheNodeEarlier) {
    const std::vector<uint8_t> beacon = NextSuperframe(0);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 0).verdict, BeaconVerdict::kFollow);
    const std::optional<uint32_t> challenge =
        node_a_.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    Sent request =
        Send(node_a_,
             PlainJoinRequest(kManager, kNodeA, kManager, 0, *challenge), 0, 3);
    ASSERT_EQ(request.status, SealStatus::kSealed);
    // The manager hears it 40 ms after it left, still in slot 3
    ASSERT_EQ(Receive(manager_, request.frame, 0, 3, 50),
              OpenStatus::kAccepted);
    Sent answer = Send(manager_, PlainJoinResponse(kNodeA, kManager, 0), 0, 4);
    ASSERT_EQ(answer.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(node_a_, answer.frame, 0, 4), OpenStatus::kAccepted);
    const std::optional<ProvenTiming> proof = node_a_.engine->TakeTimingProof();
    ASSERT_TRUE(proof.has_value());
    // The proven start lies 40 ms before the true one
    EXPECT_EQ(proof->superframe_start_ms, SuperframeStart(0) - 40);
    EXPECT_EQ(proof->lateness_ms, 40);
}

// Rule B8. An answer cannot arrive before it was sent. An answer whose age
// is longer than the time the node waited for it is refused, and the node
// does not join.
TEST_F(SecurityEngineTest, AnswerOlderThanTheWaitIsRefused) {
    const std::vector<uint8_t> beacon0 = NextSuperframe(0);
    ASSERT_EQ(HearBeacon(node_a_, beacon0, 0).verdict, BeaconVerdict::kFollow);
    const std::optional<uint32_t> challenge =
        node_a_.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    Sent request =
        Send(node_a_,
             PlainJoinRequest(kManager, kNodeA, kManager, 0, *challenge), 0, 3);
    ASSERT_EQ(request.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(manager_, request.frame, 0, 3), OpenStatus::kAccepted);
    const std::vector<uint8_t> beacon1 = NextSuperframe(1);
    Sent answer = Send(manager_, PlainJoinResponse(kNodeA, kManager, 0), 1, 4);
    ASSERT_EQ(answer.status, SealStatus::kSealed);

    // The node's schedule is 500 ms early when the answer comes, so the
    // answer is in the slot of its stamp 500 ms before the sponsor sent it
    g_base_ms -= 500;
    ASSERT_EQ(HearBeacon(node_a_, beacon1, 1).verdict, BeaconVerdict::kFollow);
    const uint32_t calls = FrameTagger::TotalCmacCalls();
    std::vector<uint8_t> left;
    EXPECT_EQ(Receive(node_a_, answer.frame, 1, 4, 10, &left),
              OpenStatus::kGateRefused);
    g_base_ms += 500;
    // The answer verified and is refused: nothing decrypted is left
    ExpectWiped(left, answer.frame.size());
    // The tag was checked and is good: the timing is what does not fit
    // One computation for the keystream and one for the tag
    EXPECT_EQ(FrameTagger::TotalCmacCalls(), calls + 2);
    EXPECT_EQ(node_a_.engine->GetStats().rx_auth_failed, 0u);
    EXPECT_EQ(node_a_.engine->GetStats().timing_proof_refused, 1u);
    EXPECT_FALSE(node_a_.engine->gate().joined());
    EXPECT_FALSE(node_a_.engine->TakeTimingProof().has_value());
}

// Rule B8 on the air. The last hop of a join answer has the timing proof
// and every other hop has none. The length says which of the two a frame
// is, before the tag check. Its fields are encrypted and are compared with
// its length after the tag check, so an answer without a proof never joins
// a node, also when a holder of the key made it.
TEST_F(SecurityEngineTest, JoinAnswerWithTheWrongShapeIsRefused) {
    FormNetwork();
    TestNode joiner(kNodeC);
    joiner.Boot();
    const std::vector<uint8_t> beacon = NextSuperframe(3);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 3).verdict, BeaconVerdict::kFollow);
    ASSERT_EQ(HearBeacon(joiner, beacon, 3).verdict, BeaconVerdict::kFollow);
    const std::optional<uint32_t> challenge = joiner.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    Sent request =
        Send(joiner, PlainJoinRequest(kManager, kNodeC, kNodeA, 0, *challenge),
             3, 5);
    ASSERT_EQ(request.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(node_a_, request.frame, 3, 5), OpenStatus::kAccepted);

    // The answer on its way to the sponsor: 19 bytes, no proof
    Sent relayed =
        Send(manager_, PlainJoinResponse(kNodeA, kManager, kNodeC), 3, 8);
    ASSERT_EQ(relayed.status, SealStatus::kSealed);
    ASSERT_EQ(relayed.frame.size(), 19u);
    // As it is, the joiner takes it for an answer on its way to a sponsor.
    // The joiner is no member yet and refuses it.
    EXPECT_NE(Receive(joiner, relayed.frame, 3, 8), OpenStatus::kAccepted);
    // Made again by a holder of the key with the joiner as its destination
    // it is a final answer without a proof. A member refuses it after the
    // tag check, since its fields do not fit its length.
    const std::vector<uint8_t> without_proof =
        RemadeFrame(relayed.frame, FrameContext(MakeNetTime(1, 3), 8),
                    [](std::vector<uint8_t>& frame) {
                        frame[0] = static_cast<uint8_t>(kNodeC & 0xFF);
                        frame[1] = static_cast<uint8_t>(kNodeC >> 8);
                    });
    ASSERT_EQ(without_proof.size(), 19u);
    const uint32_t malformed = node_a_.engine->GetStats().rx_malformed;
    std::vector<uint8_t> left;
    EXPECT_EQ(Receive(node_a_, without_proof, 3, 8, 10, &left),
              OpenStatus::kMalformed);
    ExpectWiped(left, without_proof.size());
    EXPECT_EQ(node_a_.engine->GetStats().rx_malformed, malformed + 1);
    EXPECT_NE(Receive(joiner, without_proof, 3, 8), OpenStatus::kAccepted);
    EXPECT_FALSE(joiner.engine->gate().joined());

    // The final answer: 25 bytes
    Sent answer =
        Send(node_a_, PlainJoinResponse(kNodeC, kManager, kNodeC), 3, 9);
    ASSERT_EQ(answer.status, SealStatus::kSealed);
    ASSERT_EQ(answer.frame.size(), 25u);
    // A node that waits for no answer does not decrypt it
    const uint32_t calls_sealed = FrameTagger::TotalCmacCalls();
    EXPECT_EQ(Receive(node_b_, answer.frame, 3, 9), OpenStatus::kIgnored);
    EXPECT_EQ(FrameTagger::TotalCmacCalls(), calls_sealed);
    // Made again by a holder of the key with the joiner's challenge and
    // another destination, or with a target that is not the joiner, it is
    // no final answer for the joiner: refused after the tag check
    const auto challenge_bytes = EncodeChallenge(*challenge);
    const TagContext final_context =
        FrameContext(MakeNetTime(1, 3), 9, TagDomain::kFinalJoinResponse);
    const std::vector<uint8_t> readdressed = RemadeFrame(
        answer.frame, final_context,
        [](std::vector<uint8_t>& frame) {
            frame[0] = static_cast<uint8_t>(kNodeB & 0xFF);
            frame[1] = static_cast<uint8_t>(kNodeB >> 8);
        },
        challenge_bytes);
    EXPECT_EQ(Receive(joiner, readdressed, 3, 9), OpenStatus::kMalformed);
    const std::vector<uint8_t> retargeted = RemadeFrame(
        answer.frame, final_context,
        [](std::vector<uint8_t>& frame) {
            frame[12] = static_cast<uint8_t>(kNodeB & 0xFF);
            frame[13] = static_cast<uint8_t>(kNodeB >> 8);
        },
        challenge_bytes);
    EXPECT_EQ(Receive(joiner, retargeted, 3, 9), OpenStatus::kMalformed);
    EXPECT_FALSE(joiner.engine->gate().joined());
    EXPECT_EQ(Receive(joiner, answer.frame, 3, 9), OpenStatus::kAccepted);
    EXPECT_TRUE(joiner.engine->gate().joined());
}

// Rule B8. A challenge leaves once: the tick of the request is the tick
// the sponsor measured.
TEST_F(SecurityEngineTest, ChallengeIsSealedOnce) {
    const std::vector<uint8_t> beacon = NextSuperframe(0);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 0).verdict, BeaconVerdict::kFollow);
    const std::optional<uint32_t> challenge =
        node_a_.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    const std::vector<uint8_t> plain =
        PlainJoinRequest(kManager, kNodeA, kManager, 0, *challenge);
    EXPECT_EQ(Send(node_a_, plain, 0, 3).status, SealStatus::kSealed);
    EXPECT_EQ(Send(node_a_, plain, 0, 5).status, SealStatus::kDropped);
    EXPECT_EQ(Send(node_a_, plain, 1, 3).status, SealStatus::kDropped);
}

// Rule B8. A member renews its proof only against a node that is nearer to
// the manager than itself, so the proofs of a network form a chain that
// ends at the manager.
TEST_F(SecurityEngineTest, RenewalAnswerFromANodeThatIsNotNearerIsRefused) {
    Run(0, 3, {&node_a_, &node_b_});
    node_a_.engine->SetDistanceToManager(1);
    ASSERT_TRUE(node_a_.engine->TakeTimingProof().has_value());
    const uint32_t drift_before =
        static_cast<uint32_t>(node_a_.engine->timing().drift_us);

    // A renewal of node A with @p sponsor as the node that hears it first,
    // in two slots of superframe @p index
    const auto renew = [&](TestNode& sponsor, uint32_t index, uint16_t slot,
                           uint8_t* distance_out) {
        const std::optional<uint32_t> challenge =
            node_a_.engine->NewJoinChallenge();
        EXPECT_TRUE(challenge.has_value());
        Sent request = Send(node_a_,
                            PlainJoinRequest(kManager, kNodeA, sponsor.address,
                                             0, challenge.value_or(0)),
                            index, slot);
        EXPECT_EQ(request.status, SealStatus::kSealed);
        EXPECT_EQ(Receive(sponsor, request.frame, index, slot),
                  OpenStatus::kAccepted);
        Sent answer = Send(sponsor, PlainJoinResponse(kNodeA, kManager, 0),
                           index, static_cast<uint16_t>(slot + 1));
        EXPECT_EQ(answer.status, SealStatus::kSealed);
        if (distance_out && answer.frame.size() == 25) {
            const std::vector<uint8_t> clear_answer = ClearFrame(
                answer.frame, FrameContext(MakeNetTime(1, index),
                                           static_cast<uint16_t>(slot + 1),
                                           TagDomain::kFinalJoinResponse));
            *distance_out = DecodeTimingEcho(&clear_answer[15]).distance;
        }
        return Receive(node_a_, answer.frame, index,
                       static_cast<uint16_t>(slot + 1));
    };

    // Node B has followed no beacon as a member yet and does not know its
    // distance: it reports the largest one
    uint8_t reported = 0;
    EXPECT_EQ(renew(node_b_, 3, 11, &reported), OpenStatus::kGateRefused);
    EXPECT_EQ(reported, SecurityEngine::kUnknownDistance);
    EXPECT_EQ(node_a_.engine->GetStats().timing_proof_refused, 1u);

    // Node B as far from the manager as node A
    const std::vector<uint8_t> beacon = NextSuperframe(4);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 4).verdict, BeaconVerdict::kFollow);
    ASSERT_EQ(HearBeacon(node_b_, beacon, 4).verdict, BeaconVerdict::kFollow);
    node_b_.engine->SetDistanceToManager(1);
    EXPECT_EQ(renew(node_b_, 4, 5, &reported), OpenStatus::kGateRefused);
    EXPECT_EQ(reported, 1u);
    EXPECT_EQ(node_a_.engine->GetStats().timing_proof_refused, 2u);
    EXPECT_EQ(node_a_.engine->GetStats().timing_renewals, 0u);
    EXPECT_EQ(node_a_.engine->GetStats().rx_auth_failed, 0u);
    EXPECT_EQ(node_a_.engine->timing().drift_us, drift_before);
    EXPECT_FALSE(node_a_.engine->TakeTimingProof().has_value());

    // The manager, at distance 0, renews it
    EXPECT_EQ(renew(manager_, 4, 8, &reported), OpenStatus::kAccepted);
    EXPECT_EQ(reported, 0u);
    EXPECT_EQ(node_a_.engine->GetStats().timing_renewals, 1u);
}

// An answer to the request before the pending one is a true frame that
// came late. It is ignored and does not count as a failed check.
TEST_F(SecurityEngineTest, AnswerToTheRequestBeforeIsIgnoredWithoutAFailure) {
    Run(0, 3, {&node_a_, &node_b_});
    node_a_.engine->SetDistanceToManager(1);
    std::optional<uint32_t> challenge = node_a_.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    Sent request =
        Send(node_a_,
             PlainJoinRequest(kManager, kNodeA, kManager, 0, *challenge), 3, 5);
    ASSERT_EQ(request.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(manager_, request.frame, 3, 5), OpenStatus::kAccepted);
    Sent answer = Send(manager_, PlainJoinResponse(kNodeA, kManager, 0), 3, 9);
    ASSERT_EQ(answer.status, SealStatus::kSealed);

    // The node asks again before the answer arrives
    challenge = node_a_.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    ASSERT_EQ(
        Send(node_a_,
             PlainJoinRequest(kManager, kNodeA, kManager, 0, *challenge), 3, 7)
            .status,
        SealStatus::kSealed);
    std::vector<uint8_t> left;
    EXPECT_EQ(Receive(node_a_, answer.frame, 3, 9, 10, &left),
              OpenStatus::kIgnored);
    ExpectWiped(left, answer.frame.size());
    EXPECT_EQ(node_a_.engine->GetStats().join_stale, 1u);
    EXPECT_EQ(node_a_.engine->GetStats().rx_auth_failed, 0u);
    EXPECT_EQ(node_a_.engine->fail_count(), 0u);
    EXPECT_EQ(node_a_.engine->GetStats().timing_renewals, 0u);
    EXPECT_TRUE(node_a_.engine->HasPendingChallenge());
}

// Rule B7. A member renews its budget without leaving: from three quarters
// of the budget on it sends a join request under a new challenge, as an
// ordinary frame of a member, and the final answer under that challenge
// proves its timing again. Floor, marks and membership stay as they are.
// An answer that was recorded earlier does not renew anything.
TEST_F(SecurityEngineTest, MemberRenewsItsBudgetWithoutLeaving) {
    Run(0, 3, {&node_a_, &node_b_});
    node_a_.engine->SetDistanceToManager(1);
    EXPECT_FALSE(node_a_.engine->TimingRenewalDue(kSlotMs));
    // 38 ms of drift: twice that is above three quarters of the slot
    ASSERT_EQ(HearTimed(node_a_, NextSuperframe(4), 4, 20, 38000),
              BeaconVerdict::kFollow);
    ASSERT_TRUE(node_a_.engine->TimingRenewalDue(kSlotMs));
    ASSERT_EQ(node_a_.engine->timing().shift_ms, 20);
    const uint32_t floor = node_a_.engine->gate().floor();

    const std::optional<uint32_t> challenge =
        node_a_.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    Sent request = Send(
        node_a_, PlainJoinRequest(kManager, kNodeA, kManager, 0, *challenge), 4,
        3, 30);
    ASSERT_EQ(request.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(manager_, request.frame, 4, 3, 30),
              OpenStatus::kAccepted);
    Sent answer = Send(manager_, PlainJoinResponse(kNodeA, kManager, 0), 4, 4);
    ASSERT_EQ(answer.status, SealStatus::kSealed);

    // The node goes on as a member while it waits
    Sent data = Send(node_a_, PlainData(kManager, kNodeA), 4, 5, 30);
    EXPECT_EQ(data.status, SealStatus::kSealed);

    ASSERT_EQ(Receive(node_a_, answer.frame, 4, 4, 30), OpenStatus::kAccepted);
    EXPECT_TRUE(node_a_.engine->gate().joined());
    EXPECT_EQ(node_a_.engine->gate().floor(), floor);
    // The proof starts the budget again and measured the 20 ms
    EXPECT_LT(node_a_.engine->timing().drift_us, 2 * kProofDriftUs);
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 0);
    const std::optional<ProvenTiming> proof = node_a_.engine->TakeTimingProof();
    ASSERT_TRUE(proof.has_value());
    EXPECT_EQ(proof->lateness_ms, 20);
    EXPECT_FALSE(node_a_.engine->TimingRenewalDue(kSlotMs));
    EXPECT_EQ(node_a_.engine->GetStats().timing_renewals, 1u);
    EXPECT_EQ(node_a_.engine->GetStats().timing_rejoins, 0u);

    // The caller may keep its schedule: the lateness is booked then
    SecurityEngine::Schedule kept = Sched(4);
    kept.superframe_start_ms += 20;
    node_a_.engine->KeepScheduleAfterProof(kept, proof->lateness_ms);
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 20);
    EXPECT_EQ(node_a_.engine->StampAt(At(4, 9, 30)),
              manager_.engine->StampAt(At(4, 9, 10)));

    // The same answer again, and an answer to an older challenge, are not
    // taken
    const uint64_t drift_after = node_a_.engine->timing().drift_us;
    EXPECT_EQ(Receive(node_a_, answer.frame, 5, 4, 30), OpenStatus::kIgnored);
    ASSERT_TRUE(node_a_.engine->NewJoinChallenge().has_value());
    EXPECT_NE(Receive(node_a_, answer.frame, 5, 4, 30), OpenStatus::kAccepted);
    EXPECT_EQ(node_a_.engine->timing().drift_us, drift_after);
    EXPECT_EQ(node_a_.engine->GetStats().timing_renewals, 1u);
}

// Rule B7. Only a join answer under a new challenge renews the budget.
TEST_F(SecurityEngineTest, JoinUnderANewChallengeRenewsTheBudget) {
    FormNetwork();
    EXPECT_EQ(HearTimed(node_a_, NextSuperframe(3), 3, 15, 20000),
              BeaconVerdict::kFollow);
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 15);
    EXPECT_EQ(node_a_.engine->timing().drift_us, kProofDriftUs + 20000u);

    // Drift of 31 ms more: twice 54 is above the slot
    const std::vector<uint8_t> beacon = NextSuperframe(4);
    EXPECT_EQ(HearTimed(node_a_, beacon, 4, 15, 31000),
              BeaconVerdict::kChallenge);
    ASSERT_FALSE(node_a_.engine->gate().joined());
    node_a_.engine->AnchorToBeacon(MakeNetTime(1, 4), At(4, 0) + kAirtimeMs,
                                   Sched(4));
    Join(node_a_, 4);
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 0);
    EXPECT_EQ(node_a_.engine->timing().drift_us, kProofDriftUs);
    EXPECT_FALSE(node_a_.engine->timing().spent);
    EXPECT_EQ(HearTimed(node_a_, NextSuperframe(5), 5, 15),
              BeaconVerdict::kFollow);
}

// Rule B7 across a deep sleep: the budget is part of the snapshot, so a
// sleep neither renews it nor uses it up.
TEST_F(SecurityEngineTest, BudgetGoesOnAcrossASleep) {
    FormNetwork();
    EXPECT_EQ(HearTimed(node_a_, NextSuperframe(3), 3, 15, 7000),
              BeaconVerdict::kFollow);
    node_a_.engine->AddTimingDrift(5000);
    const auto snapshot = node_a_.engine->Capture();
    node_a_.Boot();
    SecurityEngine::Schedule schedule = Sched(3);
    schedule.superframe_start_ms += 15;
    ASSERT_TRUE(node_a_.engine->Restore(snapshot, kNetworkId, 0, schedule));
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 15);
    EXPECT_EQ(node_a_.engine->timing().drift_us, kProofDriftUs + 12000u);
    EXPECT_FALSE(node_a_.engine->timing().spent);

    // 15 ms are used: 50 more are outside, the true beacon is followed
    const std::vector<uint8_t> beacon = NextSuperframe(4);
    EXPECT_EQ(HearTimed(node_a_, beacon, 4, 15 + 50), BeaconVerdict::kRefuse);
    EXPECT_EQ(HearTimed(node_a_, beacon, 4, 0), BeaconVerdict::kFollow);
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 0);
}

// Rule B7 for another manager or term. The second beacon of a candidate is
// not judged by where it arrives: the node takes the schedule of the new
// manager with a timing proof, wherever the beacon lies.
TEST_F(SecurityEngineTest, SecondBeaconOfAnotherManagerAsksForAProof) {
    FormOldNetwork();
    // Node B takes the network over with a later term
    ASSERT_TRUE(
        node_b_.engine->StartTerm(kNetworkId, Sched(23), SuperframeStart(23)));
    const std::vector<uint8_t> first = Beacon(node_b_, 23);
    ASSERT_TRUE(
        node_b_.engine->ManagerSuperframeStart(Sched(24), SuperframeStart(24)));
    const std::vector<uint8_t> second = Beacon(node_b_, 24);
    const auto snapshot = node_a_.engine->Capture();

    // Where the second beacon lies against the node's schedule: in place,
    // late, early, and more than half a superframe late
    for (const int32_t place :
         {0, 700, -700, static_cast<int32_t>(kSuperframeMs / 2 + 100)}) {
        SCOPED_TRACE(place);
        node_a_.Boot();
        ASSERT_TRUE(
            node_a_.engine->Restore(snapshot, kNetworkId, 0, Sched(20)));
        ASSERT_EQ(HearTimed(node_a_, first, 23, 0), BeaconVerdict::kHold);
        EXPECT_EQ(HearTimed(node_a_, second, 24, place),
                  BeaconVerdict::kChallenge);
        EXPECT_FALSE(node_a_.engine->gate().joined());
        EXPECT_TRUE(node_a_.engine->gate().tentative());
        EXPECT_EQ(node_a_.engine->member().owner, kNodeB);
        EXPECT_EQ(node_a_.engine->GetStats().beacon_late, 0u);
    }
}

// Rule B7 when the manager changes the superframe length. A length changes
// only with the beacon that opens the superframe. After a beacon the node
// followed, the next one is judged with the node's own length, exactly.
// After missed beacons the lengths in between are not known: a shorter
// announced length counts for every missed superframe, which is the
// latest the beacon can be, and an early offset buys no lateness.
TEST(TimingBound, SuperframeLengthChangeIsNeverCountedAsEarly) {
    // One step: the node's own length, whatever the beacon announces
    EXPECT_EQ(TimingOffsetMs(2000, 1, 2000, 1500).offset_ms, 0);
    EXPECT_TRUE(TimingOffsetMs(2000, 1, 2000, 1500).exact);
    EXPECT_EQ(TimingOffsetMs(2030, 1, 2000, 2500).offset_ms, 30);
    // Three steps, the same length: plain difference, not exact
    EXPECT_EQ(TimingOffsetMs(3 * 2000 - 15, 3, 2000, 2000).offset_ms, -15);
    EXPECT_FALSE(TimingOffsetMs(3 * 2000 - 15, 3, 2000, 2000).exact);
    // Three steps and a shorter length: both missed superframes count as
    // short. A copy that arrives where three long ones would end is 1000 ms
    // late.
    EXPECT_EQ(TimingOffsetMs(3 * 2000, 3, 2000, 1500).offset_ms, 1000);
    EXPECT_EQ(TimingOffsetMs(2000 + 2 * 1500, 3, 2000, 1500).offset_ms, 0);
    // Three steps and a longer length: counted with the node's own
    EXPECT_EQ(TimingOffsetMs(2000 + 2 * 2500, 3, 2000, 2500).offset_ms, 1000);

    // What is booked
    EXPECT_EQ(TimingBooked(TimingOffset{-15, true}), -15);
    EXPECT_EQ(TimingBooked(TimingOffset{-15, false}), 0);
    EXPECT_EQ(TimingBooked(TimingOffset{12, false}), 12);
}

// Rule B7 at a change of the superframe length behind a missed beacon. The
// superframe got 300 ms shorter while the node missed a beacon. The true
// beacon is followed. A copy that is 300 ms late, which is where the beacon
// would lie had the length not changed, is refused.
TEST_F(SecurityEngineTest, LengthChangeBehindAMissedBeaconIsNotEarly) {
    FormNetwork();
    constexpr uint32_t kShorterMs = kSuperframeMs - 300;
    // Superframe 3 is missed and is 300 ms shorter. Beacon 4 lies 300 ms
    // before the place two long superframes give.
    NextSuperframe(3);
    const std::vector<uint8_t> beacon4 = NextSuperframe(4);
    EXPECT_EQ(HearTimed(node_a_, beacon4, 4, 0, 0, kShorterMs),
              BeaconVerdict::kRefuse);
    EXPECT_EQ(node_a_.engine->GetStats().beacon_late, 1u);
    EXPECT_EQ(HearTimed(node_a_, beacon4, 4, -300, 0, kShorterMs),
              BeaconVerdict::kFollow);
    // The beacon was not early, so nothing is taken off the sum
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 0);
}

// Rule B7 after missed beacons with one length. Two changes of the length
// that cancel leave the announced length as it was, so a beacon that looks
// early after missed beacons is followed and lowers nothing.
TEST_F(SecurityEngineTest, EarlyOffsetAfterMissedBeaconsBuysNoLateness) {
    FormNetwork();
    NextSuperframe(3);
    EXPECT_EQ(HearTimed(node_a_, NextSuperframe(4), 4, -300),
              BeaconVerdict::kFollow);
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 0);
    // With no beacon missed the same offset is exact and is booked
    EXPECT_EQ(HearTimed(node_a_, NextSuperframe(5), 5, -300 - 40),
              BeaconVerdict::kFollow);
    EXPECT_EQ(node_a_.engine->timing().shift_ms, -40);
}

// Sixteen boards that joined within three superframes of each other use up
// their budgets together. Each sends the first request of its renewal in
// the superframe that is its turn, so no two of them ask in the same
// superframe and none of them shares a discovery slot. Awake clocks, a
// superframe of 43 slots of one second, three ways the joins can lie.
// Lean: not modelled.
TEST(TimingBound, BoardsThatJoinedTogetherAskInDifferentSuperframes) {
    constexpr uint32_t kSlot = 1000;
    constexpr uint32_t kSuperframe = 43 * kSlot;
    constexpr uint32_t kFirstNetTime = (7u << 12) | 0x123;
    constexpr uint32_t kBoards = 16;
    {
        for (uint32_t pattern = 0; pattern < 3; pattern++) {
            std::set<uint32_t> asked_in;
            std::set<uint32_t> due_in;
            for (uint32_t board = 0; board < kBoards; board++) {
                const uint32_t turn = board + 1;  // control slot index
                const uint32_t joined =
                    pattern == 0 ? 0 : (board * (pattern + 4)) % 3;
                TimingState state;
                bool asked = false;
                for (uint32_t superframe = joined + 1; superframe < 100000;
                     superframe++) {
                    state.drift_us += ClockDriftUs(kSuperframe, 0, 0);
                    if (!asked && TimingRenewalAskNow(
                                      state, kSlot, kFirstNetTime + superframe,
                                      turn, superframe - joined)) {
                        asked = true;
                        EXPECT_FALSE(TimingRenewalDue(state, kSlot))
                            << "board " << board << " had no turn";
                        EXPECT_TRUE(asked_in.insert(superframe).second)
                            << "board " << board << " shares superframe "
                            << superframe;
                    }
                    if (TimingRenewalDue(state, kSlot)) {
                        due_in.insert(superframe);
                        break;
                    }
                }
                EXPECT_TRUE(asked);
            }
            EXPECT_EQ(asked_in.size(), kBoards);
            // Without turns the boards would ask when three quarters of
            // the budget are used: all in the few superframes they joined
            // in
            EXPECT_LE(due_in.size(), 3u);
        }
    }
}

// A node whose turn did not come before three quarters of the budget are
// used asks at once: the turn never makes a request later than that
TEST(TimingBound, RenewalWithoutATurnIsAskedWhenItIsDue) {
    // Superframes since the proof of a budget that is long enough for turns
    constexpr uint32_t kLong = 1000;
    TimingState state;
    state.drift_us = 250000;
    EXPECT_FALSE(TimingRenewalWanted(state, 1000));
    EXPECT_FALSE(TimingRenewalAskNow(state, 1000, 5, 5, kLong));
    state.drift_us = 250001;
    EXPECT_TRUE(TimingRenewalWanted(state, 1000));
    EXPECT_TRUE(TimingRenewalAskNow(state, 1000, 5, 5, kLong));
    EXPECT_TRUE(TimingRenewalAskNow(state, 1000, 16 + 5, 5, kLong));
    EXPECT_TRUE(TimingRenewalAskNow(state, 1000, 5, 0xF5, kLong));
    EXPECT_FALSE(TimingRenewalAskNow(state, 1000, 6, 5, kLong));
    // The same drift in 31 superframes leaves fewer than 16 for the
    // quarter in which turns are used: no turn, the node waits for the mark
    EXPECT_TRUE(RenewalTurnsFit(state, 1000, 33));
    EXPECT_FALSE(RenewalTurnsFit(state, 1000, 32));
    EXPECT_FALSE(TimingRenewalAskNow(state, 1000, 5, 5, 31));
    state.drift_us = 375001;
    EXPECT_TRUE(TimingRenewalAskNow(state, 1000, 6, 5, kLong));
    state.spent = true;
    EXPECT_FALSE(TimingRenewalAskNow(state, 1000, 5, 5, kLong));

    // A sleep clock of 500 ppm uses the quarter between the two marks in
    // fewer superframes than one round of turns has. No board uses a turn
    // then: each asks when three quarters are used, as without turns.
    constexpr uint32_t kSuperframe = 43000;
    for (uint32_t turn = 0; turn < kRenewalTurns; turn++) {
        TimingState sleeper;
        uint32_t asked_at = 0;
        uint32_t due_at = 0;
        for (uint32_t superframe = 1; due_at == 0; superframe++) {
            sleeper.drift_us +=
                ClockDriftUs(kSuperframe / 4, 3 * kSuperframe / 4, 500);
            if (asked_at == 0 && TimingRenewalAskNow(sleeper, 1000, superframe,
                                                     turn, superframe)) {
                asked_at = superframe;
            }
            if (TimingRenewalDue(sleeper, 1000)) {
                due_at = superframe;
            }
        }
        EXPECT_NE(asked_at, 0u);
        EXPECT_EQ(asked_at, due_at);
    }
}

// The numbers of the budget. The allowance is the guard time, the bound is
// the allowance plus twice the drift, and the node joins again before
// twice the drift passes one slot.
TEST(TimingBound, BudgetNumbers) {
    EXPECT_EQ(TimingAllowanceMs(50), 50u);
    EXPECT_EQ(TimingBudgetMaxMs(1000, 50), 1050u);
    TimingState state;
    state.drift_us = 100000;
    EXPECT_EQ(LatenessBoundMs(state, 50), 250u);
    EXPECT_FALSE(TimingBudgetSpent(state, 400000, 1000));
    EXPECT_TRUE(TimingBudgetSpent(state, 400001, 1000));
    EXPECT_FALSE(TimingRenewalDue(state, 1000));
    state.drift_us = 375001;
    EXPECT_TRUE(TimingRenewalDue(state, 1000));

    // 40 ppm awake: 12,500 slot times between two renewals
    EXPECT_EQ(SuperframesPerRenewal(40, 1), 12500u);
    // The testbed: 900 ms slots, 44 slots of about 40 s
    EXPECT_EQ(SuperframesPerRenewal(40, 44), 284u);
    // A sleep clock of 3000 ppm lasts 3 superframes of 44 slots
    EXPECT_EQ(SuperframesPerRenewal(3000, 44), 3u);
    EXPECT_EQ(ClockDriftUs(1000000, 0, 3000), 40000u);
    // Asleep: the sleep clock and the manager's crystal
    EXPECT_EQ(ClockDriftUs(0, 1000000, 3000), 3020000u);
    // A fraction of a microsecond counts as one
    EXPECT_EQ(ClockDriftUs(1, 0, 0), 1u);
    EXPECT_EQ(SleepClockErrorPpm(20), 40u);
}

// The echo of a timing proof on air: offset, age and distance in 6 bytes
TEST(TimingProof, EchoBytesAndTheProvenSlot) {
    TimingEcho echo;
    echo.rx_offset_ms = 0x0123;
    echo.age_ms = 0x00ABCDEF;
    echo.distance = 3;
    const auto bytes = EncodeTimingEcho(echo);
    EXPECT_EQ(std::vector<uint8_t>(bytes.begin(), bytes.end()),
              Hex("2301EFCDAB03"));
    const TimingEcho read = DecodeTimingEcho(bytes.data());
    EXPECT_EQ(read.rx_offset_ms, echo.rx_offset_ms);
    EXPECT_EQ(read.age_ms, echo.age_ms);
    EXPECT_EQ(read.distance, echo.distance);

    // A request sent at tick 10,000 was heard 45 ms into the sponsor's
    // slot. The answer left 1,234 ms later: 1,279 ms after that slot
    // started, in the twelfth slot of 100 ms after it.
    TimingEcho measured;
    measured.rx_offset_ms = 45;
    measured.age_ms = 1234;
    EXPECT_EQ(ProvenSlotStartMs(10000, measured, 100), 10000u - 45u + 1200u);
    // An answer that arrives 300 ms after it left
    EXPECT_EQ(AnswerDelayMs(10000, 10000 + 1234 + 300, measured), 300);
    // The tick counter may wrap between request and answer
    EXPECT_EQ(ProvenSlotStartMs(0xFFFFFFF0u, measured, 100),
              0xFFFFFFF0u - 45u + 1200u);
    EXPECT_EQ(AnswerDelayMs(0xFFFFFFF0u, 0xFFFFFFF0u + 1234u, measured), 0);
}

// A beacon without the PROTECTED layout is never sealed
TEST_F(SecurityEngineTest, BeaconWithoutTheProtectedLayoutIsDropped) {
    std::vector<uint8_t> plain = PlainBeacon(kManager, kManager);
    plain[6] = 0x40;
    EXPECT_EQ(Send(manager_, plain, 0, 0).status, SealStatus::kDropped);
    std::vector<uint8_t> short_beacon = Header(0xFFFF, kManager, 0x41, 18);
    short_beacon.resize(24, 0);
    EXPECT_EQ(Send(manager_, short_beacon, 0, 0).status, SealStatus::kDropped);
}

// Rule B1. The engine reads the layout flags with the constants of the wire
// format: the PROTECTED flag must be set, and a flag this firmware does not
// know refuses the beacon before any tag check.
TEST_F(SecurityEngineTest, BeaconWithAnUnknownLayoutFlagIsRefusedBeforeTheTag) {
    FormNetwork();
    ASSERT_TRUE(
        manager_.engine->ManagerSuperframeStart(Sched(3), SuperframeStart(3)));
    const uint8_t known =
        wire::kSupportedLayoutFlags | wire::kAuthenticatedLayoutFlags;
    uint8_t unknown = 0;
    for (uint8_t bit = 0; bit < wire::kLayoutFlagBits; ++bit) {
        if ((known & (1u << bit)) == 0) {
            unknown = static_cast<uint8_t>(1u << bit);
            break;
        }
    }
    ASSERT_NE(unknown, 0);

    // The manager seals a beacon with one more flag, so its tag is valid
    std::vector<uint8_t> plain = PlainBeacon(kManager, kManager);
    plain[6] = wire::MakeVerFlags(wire::kWireVersion, known | unknown);
    Sent sent = Send(manager_, plain, 3, 0);
    ASSERT_EQ(sent.status, SealStatus::kSealed);
    const uint32_t calls = FrameTagger::TotalCmacCalls();
    EXPECT_EQ(Receive(node_a_, sent.frame, 3, 0), OpenStatus::kGateRefused);
    EXPECT_EQ(FrameTagger::TotalCmacCalls(), calls);
}

// Section 13 test 1, rules S1 and K2. The engine produces the vectors of
// the specification from its own state: the manager 0x0A01 of network
// 0xBEEF in the fifth superframe of its second term seals the beacon V1, and
// a member seals the DATA frame V3 in slot 12 of that superframe.
// Lean: safe_honest_tag_verifies.
TEST_F(SecurityEngineTest, EngineProducesTheVectorsFromItsOwnState) {
    // A restart of the manager: its second term
    manager_.Boot();
    ASSERT_TRUE(
        manager_.engine->StartTerm(kNetworkId, Sched(0), SuperframeStart(0)));
    Run(0, 4, {&node_a_, &node_b_});
    ASSERT_TRUE(
        manager_.engine->ManagerSuperframeStart(Sched(5), SuperframeStart(5)));

    // V1: the engine writes the network time and the tag
    const test::TestVector& v1 = test::kTestVectors[0];
    std::vector<uint8_t> beacon_plain = Hex(v1.plain);
    ASSERT_EQ(beacon_plain.size(), kBeaconPlainSize);
    std::fill(beacon_plain.begin() + kBeaconNetTimeOffset, beacon_plain.end(),
              0);
    Sent beacon = Send(manager_, beacon_plain, 5, 0);
    ASSERT_EQ(beacon.status, SealStatus::kSealed);
    EXPECT_EQ(beacon.frame, Hex(v1.on_air));
    ASSERT_EQ(HearBeacon(node_b_, beacon.frame, 5).verdict,
              BeaconVerdict::kFollow);

    // V3: DATA from 0x0A03 in slot 12
    const test::TestVector& v3 = test::kTestVectors[2];
    ASSERT_EQ(v3.slot, 12);
    Sent data = Send(node_b_, Hex(v3.plain), 5, v3.slot);
    ASSERT_EQ(data.status, SealStatus::kSealed);
    EXPECT_EQ(data.frame, Hex(v3.on_air));
    EXPECT_EQ(Receive(manager_, data.frame, 5, v3.slot), OpenStatus::kAccepted);

    // V4: the same frame sealed one slot later has another tag
    const test::TestVector& v4 = test::kTestVectors[3];
    Sent later = Send(node_b_, Hex(v4.plain), 5, v4.slot);
    ASSERT_EQ(later.status, SealStatus::kSealed);
    EXPECT_EQ(later.frame, Hex(v4.on_air));
}

// --- Terms ------------------------------------------------------------------

// Section 13 test 14. Lean: safe_manager_time_unique, risk_manager_term_in_ram.
TEST(SecurityEngineTerms, ManagerRestartNeverRepeatsANetworkTime) {
    TestNode manager(kManager);
    std::set<uint32_t> times;
    uint32_t last = 0;
    const auto send_beacon = [&](uint32_t index) {
        Sent sent = Send(manager, PlainBeacon(kManager, kManager), index, 0);
        ASSERT_EQ(sent.status, SealStatus::kSealed);
        const uint32_t time = BeaconNetTime(sent.frame);
        EXPECT_TRUE(times.insert(time).second) << "time " << time;
        EXPECT_GT(time, last);
        last = time;
    };

    // A first run of three superframes
    manager.Boot();
    ASSERT_TRUE(
        manager.engine->StartTerm(kNetworkId, Sched(0), SuperframeStart(0)));
    send_beacon(0);
    for (uint32_t index = 1; index <= 2; ++index) {
        ASSERT_TRUE(manager.engine->ManagerSuperframeStart(
            Sched(index), SuperframeStart(index)));
        send_beacon(index);
    }

    // Restart, and the write of the term fails: no term, no beacon
    manager.Boot();
    manager.store->FailNextWrites(1);
    EXPECT_FALSE(
        manager.engine->StartTerm(kNetworkId, Sched(3), SuperframeStart(3)));
    EXPECT_NE(Send(manager, PlainBeacon(kManager, kManager), 3, 0).status,
              SealStatus::kSealed);

    // Restart after the write and before the first beacon
    manager.Boot();
    ASSERT_TRUE(
        manager.engine->StartTerm(kNetworkId, Sched(4), SuperframeStart(4)));
    manager.Boot();
    ASSERT_TRUE(
        manager.engine->StartTerm(kNetworkId, Sched(5), SuperframeStart(5)));
    send_beacon(5);
    EXPECT_EQ(last, MakeNetTime(3, 0));

    // Restart after the first beacon
    manager.Boot();
    ASSERT_TRUE(
        manager.engine->StartTerm(kNetworkId, Sched(6), SuperframeStart(6)));
    send_beacon(6);
    EXPECT_EQ(last, MakeNetTime(4, 0));

    // One beacon per superframe, never two with one time
    EXPECT_EQ(Send(manager, PlainBeacon(kManager, kManager), 6, 0, 50).status,
              SealStatus::kDropped);
    EXPECT_EQ(times.size(), 5u);
}

// Rule T2: a member that becomes manager starts above the term it followed
TEST_F(SecurityEngineTest, NewManagerStartsAboveTheTermItFollowed) {
    FormNetwork();
    SecurityRecord record;
    ASSERT_TRUE(node_a_.store->Load(record));
    EXPECT_EQ(record.reserved_term, 0u);
    ASSERT_TRUE(
        node_a_.engine->StartTerm(kNetworkId, Sched(3), SuperframeStart(3)));
    EXPECT_EQ(node_a_.engine->gate().seen(), MakeNetTime(2, 0));
    ASSERT_TRUE(node_a_.store->Load(record));
    EXPECT_EQ(record.reserved_term, 2u);
    EXPECT_EQ(node_a_.engine->member().owner, kNodeA);
}

// Section 13 test 15, rules T3 and S8. Lean: safe_ordinary_beacon_followed.
TEST_F(SecurityEngineTest, EndOfATermIsAnOrdinaryStepForMembers) {
    FormNetwork();
    // The manager runs to the last superframes of its term
    for (uint32_t index = 3; index < kSfMax - 1; ++index) {
        ASSERT_TRUE(manager_.engine->ManagerSuperframeStart(
            Sched(index), SuperframeStart(index)));
    }
    Run(kSfMax - 1, kSfMax, {&node_a_});
    ASSERT_EQ(manager_.engine->gate().seen(), MakeNetTime(1, kSfMax));

    // Rule S8: without the next beacon the member's clock stops at sf 4095
    // and it seals nothing
    EXPECT_EQ(node_a_.engine->ClockAt(At(kSfMax + 1, 3)),
              MakeNetTime(1, kSfMax));
    EXPECT_FALSE(node_a_.engine->StampAt(At(kSfMax + 1, 3)).has_value());
    EXPECT_EQ(Send(node_a_, PlainData(kManager, kNodeA), kSfMax + 1, 7).status,
              SealStatus::kRefused);

    // Rule T3: the manager reserves the next term before the beacon
    const uint32_t writes = manager_.store->store_count();
    const std::vector<uint8_t> beacon = NextSuperframe(kSfMax + 1);
    EXPECT_EQ(manager_.store->store_count(), writes + 1);
    SecurityRecord record;
    ASSERT_TRUE(manager_.store->Load(record));
    EXPECT_EQ(record.reserved_term, 2u);
    EXPECT_EQ(BeaconNetTime(beacon), MakeNetTime(2, 0));

    // The member follows it at once and frames flow in that superframe
    EXPECT_EQ(HearBeacon(node_a_, beacon, kSfMax + 1).verdict,
              BeaconVerdict::kFollow);
    Sent sent = Send(node_a_, PlainData(kManager, kNodeA), kSfMax + 1, 7);
    ASSERT_EQ(sent.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(manager_, sent.frame, kSfMax + 1, 7),
              OpenStatus::kAccepted);
}

// Rule T3 with a store that fails: the manager is silent
TEST_F(SecurityEngineTest, ManagerWithoutTheNextTermIsSilent) {
    for (uint32_t index = 1; index <= kSfMax; ++index) {
        ASSERT_TRUE(manager_.engine->ManagerSuperframeStart(
            Sched(index), SuperframeStart(index)));
    }
    manager_.store->FailNextWrites(1);
    EXPECT_FALSE(manager_.engine->ManagerSuperframeStart(
        Sched(kSfMax + 1), SuperframeStart(kSfMax + 1)));
    EXPECT_NE(
        Send(manager_, PlainBeacon(kManager, kManager), kSfMax + 1, 0).status,
        SealStatus::kSealed);
    EXPECT_NE(Send(manager_, PlainData(kNodeA, kManager), kSfMax + 1, 7).status,
              SealStatus::kSealed);

    // The write works again at the next superframe: the manager takes the
    // term and sends again
    ASSERT_TRUE(manager_.engine->ManagerSuperframeStart(
        Sched(kSfMax + 2), SuperframeStart(kSfMax + 2)));
    EXPECT_TRUE(manager_.engine->gate().synced());
    Sent beacon =
        Send(manager_, PlainBeacon(kManager, kManager), kSfMax + 2, 0);
    ASSERT_EQ(beacon.status, SealStatus::kSealed);
    EXPECT_EQ(BeaconNetTime(beacon.frame), MakeNetTime(2, 0));
    EXPECT_EQ(Send(manager_, PlainData(kNodeA, kManager), kSfMax + 2, 7).status,
              SealStatus::kSealed);
}

// Section 13 test 16, rule T4. Lean: safe_term_space_never_wraps,
// safe_exhausted_node_refuses_role.
TEST_F(SecurityEngineTest, NodeWithoutATermLeftRefusesTheManagerRole) {
    FormNetwork();
    SecurityRecord record;
    ASSERT_TRUE(node_a_.store->Load(record));
    record.reserved_term = kTermMax;
    ASSERT_TRUE(node_a_.store->Store(record));
    node_a_.Boot();

    EXPECT_FALSE(
        node_a_.engine->StartTerm(kNetworkId, Sched(3), SuperframeStart(3)));
    EXPECT_EQ(node_a_.CountEvents(SecurityEvent::kTermSpaceExhausted), 1u);
    EXPECT_FALSE(node_a_.engine->IsManager());
    EXPECT_NE(Send(node_a_, PlainBeacon(kNodeA, kNodeA), 3, 0).status,
              SealStatus::kSealed);

    // It still works as a member
    const std::vector<uint8_t> beacon = NextSuperframe(3);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 3).verdict, BeaconVerdict::kFollow);
    Join(node_a_, 3);
}

// Rule T5
TEST(SecurityEngineTerms, ManyTermsInADayRaiseAnEvent) {
    TestNode manager(kManager);
    manager.Boot();
    for (uint32_t i = 0; i < kTermRateLimit; ++i) {
        ASSERT_TRUE(manager.engine->StartTerm(kNetworkId, Sched(i),
                                              SuperframeStart(i)));
    }
    EXPECT_EQ(manager.CountEvents(SecurityEvent::kTermsConsumedFast), 0u);
    ASSERT_TRUE(manager.engine->StartTerm(kNetworkId, Sched(kTermRateLimit),
                                          SuperframeStart(kTermRateLimit)));
    EXPECT_EQ(manager.CountEvents(SecurityEvent::kTermsConsumedFast), 1u);
    EXPECT_EQ(manager.engine->GetStats().terms_used, kTermRateLimit + 1);
}

// Rule T5: the terms of beacons a node hears while it has no network are
// not counted. Lean: not modelled.
TEST(SecurityEngineTerms, BeaconsHeardWithoutANetworkCountNoTerms) {
    TestNode manager(kManager);
    manager.Boot();
    TestNode listener(kNodeA);
    listener.Boot();
    uint32_t judged = 0;
    for (uint32_t i = 0; i < kTermRateLimit + 4; ++i) {
        ASSERT_TRUE(manager.engine->StartTerm(kNetworkId, Sched(i),
                                              SuperframeStart(i)));
        const Heard heard = HearBeacon(listener, Beacon(manager, i), i);
        ASSERT_EQ(heard.status, OpenStatus::kAccepted);
        if (heard.verdict && *heard.verdict != BeaconVerdict::kRefuse) {
            ++judged;
        }
    }
    // The beacons were taken, each of a later term
    EXPECT_GT(judged, kTermRateLimit);
    EXPECT_FALSE(listener.engine->gate().joined());
    EXPECT_EQ(listener.CountEvents(SecurityEvent::kTermsConsumedFast), 0u);
    EXPECT_EQ(listener.engine->GetStats().terms_used, 0u);
}

// Rule T5: terms spread over more than a day raise nothing
TEST(SecurityEngineTerms, SlowTermsRaiseNoEvent) {
    TestNode manager(kManager);
    manager.Boot();
    uint32_t now = 1000;
    for (uint32_t i = 0; i < 40; ++i) {
        SecurityEngine::Schedule schedule = Sched(0);
        schedule.superframe_start_ms = now;
        ASSERT_TRUE(manager.engine->StartTerm(kNetworkId, schedule, now));
        now += kTermRatePeriodMs / 10;
    }
    EXPECT_EQ(manager.CountEvents(SecurityEvent::kTermsConsumedFast), 0u);
}

// --- Deep sleep -------------------------------------------------------------

// Section 13 test 7, rule S7. Lean: risk_slot_capture_without_lock,
// safe_slot_unique_checked.
TEST_F(SecurityEngineTest, NothingPassesBetweenCaptureAndResume) {
    FormNetwork();
    Sent before = Send(manager_, PlainData(kNodeA, kManager, 1), 2, 6);
    ASSERT_EQ(Receive(node_a_, before.frame, 2, 6), OpenStatus::kAccepted);

    const auto snapshot = node_a_.engine->Capture();
    EXPECT_EQ(snapshot.size(), 39u);
    EXPECT_TRUE(node_a_.engine->gate().locked());

    // Locked: no seal, no frame, no beacon
    EXPECT_EQ(Send(node_a_, PlainData(kManager, kNodeA), 2, 8).status,
              SealStatus::kRefused);
    EXPECT_EQ(
        Send(node_a_, PlainBeacon(kNodeA, kManager, MakeNetTime(1, 2)), 2, 8)
            .status,
        SealStatus::kRefused);
    Sent during = Send(manager_, PlainData(kNodeA, kManager, 2), 2, 9);
    EXPECT_EQ(Receive(node_a_, during.frame, 2, 9), OpenStatus::kGateRefused);
    const std::vector<uint8_t> beacon = NextSuperframe(3);
    EXPECT_EQ(Receive(node_a_, beacon, 3, 0), OpenStatus::kGateRefused);

    // A discarded snapshot lifts the lock
    node_a_.engine->Unlock();
    EXPECT_EQ(Receive(node_a_, beacon, 3, 0), OpenStatus::kAccepted);
}

// Section 13 tests 7 and 8, rules R4 and B6. Lean:
// safe_nothing_passes_before_beacon, safe_slot_unique_checked.
TEST_F(SecurityEngineTest, ResumedNodeWaitsForABeaconAndAcceptsNothingOld) {
    FormNetwork();
    Sent old_frame = Send(manager_, PlainData(kNodeA, kManager, 1), 2, 6);
    ASSERT_EQ(Receive(node_a_, old_frame.frame, 2, 6), OpenStatus::kAccepted);
    Sent own = Send(node_a_, PlainData(kManager, kNodeA, 1), 2, 7);
    ASSERT_EQ(own.status, SealStatus::kSealed);
    const auto snapshot = node_a_.engine->Capture();

    // The node sleeps through superframes 3 and 4 and wakes in 5. The
    // manager goes on meanwhile and an observer records what it sends.
    Sent asleep2 = Send(manager_, PlainData(kNodeA, kManager, 4), 2, 9);
    ASSERT_EQ(asleep2.status, SealStatus::kSealed);
    const std::vector<uint8_t> beacon3 = NextSuperframe(3);
    Sent asleep3 = Send(manager_, PlainData(kNodeA, kManager, 5), 3, 6);
    ASSERT_EQ(asleep3.status, SealStatus::kSealed);
    Run(4, 4, {});
    node_a_.Boot();
    ASSERT_TRUE(node_a_.engine->Restore(snapshot, kNetworkId, 0, Sched(2)));
    EXPECT_FALSE(node_a_.engine->gate().locked());
    EXPECT_FALSE(node_a_.engine->gate().synced());
    EXPECT_TRUE(node_a_.engine->gate().joined());
    EXPECT_EQ(node_a_.engine->ClockAt(At(5, 0)), MakeNetTime(1, 5));

    // Before a beacon: no seal, no frame
    EXPECT_EQ(Send(node_a_, PlainData(kManager, kNodeA, 2), 5, 7).status,
              SealStatus::kRefused);
    const std::vector<uint8_t> beacon = NextSuperframe(5);
    Sent fresh = Send(manager_, PlainData(kNodeA, kManager, 3), 5, 6);
    const uint32_t calls = FrameTagger::TotalCmacCalls();
    EXPECT_EQ(Receive(node_a_, fresh.frame, 5, 6), OpenStatus::kGateRefused);
    EXPECT_EQ(FrameTagger::TotalCmacCalls(), calls);

    // The beacon is followed, then the node is back
    EXPECT_EQ(HearBeacon(node_a_, beacon, 5).verdict, BeaconVerdict::kFollow);
    EXPECT_TRUE(node_a_.engine->gate().synced());
    EXPECT_EQ(Receive(node_a_, fresh.frame, 5, 6), OpenStatus::kAccepted);
    Sent after = Send(node_a_, PlainData(kManager, kNodeA, 2), 5, 7);
    ASSERT_EQ(after.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(manager_, after.frame, 5, 7), OpenStatus::kAccepted);

    // What the node accepted before the sleep is not accepted again
    EXPECT_NE(Receive(node_a_, old_frame.frame, 5, 6), OpenStatus::kAccepted);
    EXPECT_NE(Receive(node_a_, old_frame.frame, 2, 6), OpenStatus::kAccepted);

    // Nor is what was sent while it slept: the frames in their slots of a
    // later superframe, and the beacon of superframe 3
    EXPECT_NE(Receive(node_a_, asleep2.frame, 5, 9), OpenStatus::kAccepted);
    EXPECT_NE(Receive(node_a_, asleep3.frame, 5, 8), OpenStatus::kAccepted);
    EXPECT_EQ(HearBeacon(node_a_, beacon3, 6).verdict, BeaconVerdict::kRefuse);
    EXPECT_NE(Receive(node_a_, asleep3.frame, 6, 6), OpenStatus::kAccepted);
}

// Rule B2, section 13 tests 7, 8 and 11. A node that slept does not follow a
// beacon recorded before or during its sleep, accepts no frame recorded
// while it was away, and follows the true beacon of the time its own clock
// expects. Lean: safe_never_accept_other_time,
// safe_nothing_passes_before_beacon.
TEST_F(SecurityEngineTest, RecordedSessionIsRefusedAfterAResume) {
    FormNetwork();
    const std::vector<uint8_t> beacon2 = last_beacon_;
    Sent heard = Send(manager_, PlainData(kNodeA, kManager, 1), 2, 6);
    ASSERT_EQ(Receive(node_a_, heard.frame, 2, 6), OpenStatus::kAccepted);
    const auto snapshot = node_a_.engine->Capture();

    // While node A sleeps the manager goes on. An observer records it all.
    Sent late2 = Send(manager_, PlainData(kNodeA, kManager, 2), 2, 9);
    ASSERT_EQ(late2.status, SealStatus::kSealed);
    const std::vector<uint8_t> beacon3 = NextSuperframe(3);
    Sent data3 = Send(manager_, PlainData(kNodeA, kManager, 3), 3, 6);
    ASSERT_EQ(data3.status, SealStatus::kSealed);
    std::vector<uint8_t> beacon8;
    for (uint32_t index = 4; index <= 10; ++index) {
        const std::vector<uint8_t> beacon = NextSuperframe(index);
        if (index == 8) {
            beacon8 = beacon;
        }
    }
    const std::vector<uint8_t> beacon10 = last_beacon_;

    // Node A wakes in superframe 10. Its own clock says 10.
    node_a_.Boot();
    ASSERT_TRUE(node_a_.engine->Restore(snapshot, kNetworkId, 0, Sched(2)));
    EXPECT_EQ(node_a_.engine->ClockAt(At(10, 0)), MakeNetTime(1, 10));

    // The recorded beacons of superframes 2, 3 and 8 are refused
    const uint32_t refused_before = node_a_.engine->GetStats().beacon_refused;
    EXPECT_EQ(HearBeacon(node_a_, beacon2, 10).verdict, BeaconVerdict::kRefuse);
    EXPECT_EQ(HearBeacon(node_a_, beacon3, 10).verdict, BeaconVerdict::kRefuse);
    EXPECT_EQ(HearBeacon(node_a_, beacon8, 10).verdict, BeaconVerdict::kRefuse);
    EXPECT_EQ(node_a_.engine->GetStats().beacon_refused, refused_before + 3);
    EXPECT_FALSE(node_a_.engine->gate().synced());
    EXPECT_EQ(node_a_.engine->ClockAt(At(10, 3)), MakeNetTime(1, 10));

    // The frames recorded while it slept are not accepted, and it seals
    // nothing
    EXPECT_NE(Receive(node_a_, late2.frame, 10, 9), OpenStatus::kAccepted);
    EXPECT_NE(Receive(node_a_, data3.frame, 10, 6), OpenStatus::kAccepted);
    EXPECT_EQ(Send(node_a_, PlainData(kManager, kNodeA, 9), 10, 8).status,
              SealStatus::kRefused);

    // The true beacon of superframe 10 is followed and the node is back
    EXPECT_EQ(HearBeacon(node_a_, beacon10, 10).verdict,
              BeaconVerdict::kFollow);
    EXPECT_TRUE(node_a_.engine->gate().synced());
    Sent own = Send(node_a_, PlainData(kManager, kNodeA, 9), 10, 8);
    ASSERT_EQ(own.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(manager_, own.frame, 10, 8), OpenStatus::kAccepted);

    // Still nothing recorded passes, in this superframe or the next
    EXPECT_NE(Receive(node_a_, late2.frame, 10, 9), OpenStatus::kAccepted);
    EXPECT_EQ(HearBeacon(node_a_, beacon3, 11).verdict, BeaconVerdict::kRefuse);
    EXPECT_NE(Receive(node_a_, data3.frame, 11, 6), OpenStatus::kAccepted);
}

// Rule R4: straight after a resume nothing passes at the restored stamp,
// even with a tag the node never saw
TEST_F(SecurityEngineTest, RestoredReceiveMarkIsStrict) {
    FormNetwork();
    Sent first = Send(manager_, PlainData(kNodeA, kManager, 1), 2, 6, 2);
    ASSERT_EQ(Receive(node_a_, first.frame, 2, 6, 2), OpenStatus::kAccepted);
    // A second frame of the same slot that the node did not hear
    Sent second = Send(node_b_, PlainData(kNodeA, kNodeB, 1), 2, 6, 50);
    ASSERT_EQ(second.status, SealStatus::kSealed);
    const std::vector<uint8_t> beacon = last_beacon_;
    const auto snapshot = node_a_.engine->Capture();

    node_a_.Boot();
    ASSERT_TRUE(node_a_.engine->Restore(snapshot, kNetworkId, 0, Sched(2)));
    // The beacon of the time the node followed before its sleep gives
    // nothing: the node waits for a later one
    ASSERT_EQ(HearBeacon(node_a_, beacon, 2).verdict, BeaconVerdict::kRefuse);
    EXPECT_FALSE(node_a_.engine->gate().synced());
    const uint32_t calls = FrameTagger::TotalCmacCalls();
    EXPECT_EQ(Receive(node_a_, second.frame, 2, 6, 50),
              OpenStatus::kGateRefused);
    EXPECT_EQ(Receive(node_a_, first.frame, 2, 6, 2), OpenStatus::kGateRefused);
    EXPECT_EQ(FrameTagger::TotalCmacCalls(), calls);
    // And the node's own stamp is not used twice
    EXPECT_EQ(Send(node_a_, PlainData(kManager, kNodeA), 0, 3).status,
              SealStatus::kRefused);
}

// Section 13 test 9. Lean: safe_slot_leaf_wakes, safe_leaf_resync.
TEST_F(SecurityEngineTest, LeafThatSleptFollowsTheNextBeacon) {
    FormNetwork();
    uint32_t index = 2;
    for (const uint32_t slept : {1u, 5u, 50u}) {
        SCOPED_TRACE(slept);
        const auto snapshot = node_a_.engine->Capture();
        const uint32_t sleep_index = index;
        for (uint32_t i = 0; i < slept; ++i) {
            ++index;
            ASSERT_TRUE(manager_.engine->ManagerSuperframeStart(
                Sched(index), SuperframeStart(index)));
        }
        node_a_.Boot();
        ASSERT_TRUE(node_a_.engine->Restore(snapshot, kNetworkId, 0,
                                            Sched(sleep_index)));

        const std::vector<uint8_t> beacon = Beacon(manager_, index);
        EXPECT_EQ(HearBeacon(node_a_, beacon, index).verdict,
                  BeaconVerdict::kFollow);
        Sent sent = Send(node_a_, PlainData(kManager, kNodeA), index, 7);
        ASSERT_EQ(sent.status, SealStatus::kSealed);
        EXPECT_EQ(Receive(manager_, sent.frame, index, 7),
                  OpenStatus::kAccepted);
    }
}

// Rule 9 of the events: a snapshot of another key is refused
TEST_F(SecurityEngineTest, SnapshotOfAnotherKeyIsRefused) {
    FormNetwork();
    const auto snapshot = node_a_.engine->Capture();
    Key128 other_key = test::kVectorNetworkKey;
    other_key[0] ^= 0x80;
    node_a_.Boot(other_key);
    EXPECT_FALSE(node_a_.engine->Restore(snapshot, kNetworkId, 0, Sched(2)));
    EXPECT_EQ(node_a_.CountEvents(SecurityEvent::kSnapshotSecurityMismatch),
              1u);
    EXPECT_FALSE(node_a_.engine->gate().joined());

    // A snapshot of a wrong size as well
    node_a_.Boot(other_key);
    const std::vector<uint8_t> short_snapshot(30, 0);
    EXPECT_FALSE(
        node_a_.engine->Restore(short_snapshot, kNetworkId, 0, Sched(2)));
    EXPECT_EQ(node_a_.CountEvents(SecurityEvent::kSnapshotSecurityMismatch),
              2u);
}

// --- Tick counter -----------------------------------------------------------

/// A network whose millisecond tick counter passes the value of the
/// parameter in the middle of superframe 3. With 0 the counter wraps there,
/// after 49.7 days. With 0x80000000 its top bit changes there, after 24.86
/// days: a difference of two ticks read as a signed number changes its
/// sign at that distance.
class SecurityEngineTickWrapTest
    : public SecurityEngineTest,
      public ::testing::WithParamInterface<uint32_t> {
   protected:
    void SetUp() override {
        g_base_ms = GetParam() - (3 * kSuperframeMs + kSuperframeMs / 2);
        SecurityEngineTest::SetUp();
    }

    void TearDown() override { g_base_ms = kBaseMs; }

    /// Whether tick @p before lies before the passed value and @p after
    /// lies after it
    static bool Crosses(uint32_t before, uint32_t after) {
        return before - GetParam() > after - GetParam();
    }
};

INSTANTIATE_TEST_SUITE_P(Ticks, SecurityEngineTickWrapTest,
                         ::testing::Values(0u, 0x80000000u),
                         [](const ::testing::TestParamInfo<uint32_t>& info) {
                             return std::string(info.param == 0 ? "Wrap"
                                                                : "SignChange");
                         });

// Rules S2 and R1 across the wrap of the 32-bit tick counter and across
// the change of its top bit: manager and members compute the same network
// time and slot before and after it.
TEST_P(SecurityEngineTickWrapTest, NetworkRunsAcrossTheWrapOfTheTickCounter) {
    FormNetwork();
    ASSERT_TRUE(Crosses(SuperframeStart(3), SuperframeStart(4)));
    ASSERT_TRUE(Crosses(At(3, 8), At(3, 12)))
        << "the value is not passed inside superframe 3";

    // Superframe 3: slot 8 lies before the wrap, slot 12 after it
    const std::vector<uint8_t> beacon = NextSuperframe(3);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 3).verdict, BeaconVerdict::kFollow);
    Sent early = Send(node_a_, PlainData(kManager, kNodeA, 1), 3, 8);
    ASSERT_EQ(early.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(manager_, early.frame, 3, 8), OpenStatus::kAccepted);
    Sent late = Send(manager_, PlainData(kNodeA, kManager, 2), 3, 12);
    ASSERT_EQ(late.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(node_a_, late.frame, 3, 12), OpenStatus::kAccepted);
    Sent after = Send(node_a_, PlainData(kManager, kNodeA, 3), 3, 13);
    ASSERT_EQ(after.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(manager_, after.frame, 3, 13), OpenStatus::kAccepted);

    // The superframes after the wrap go on counting
    Run(4, 6, {&node_a_});
    EXPECT_EQ(BeaconNetTime(last_beacon_), MakeNetTime(1, 6));
    Sent data = Send(node_a_, PlainData(kManager, kNodeA, 4), 6, 7);
    ASSERT_EQ(data.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(manager_, data.frame, 6, 7), OpenStatus::kAccepted);
    // A frame of before the wrap is as old as any other
    EXPECT_NE(Receive(manager_, early.frame, 6, 8), OpenStatus::kAccepted);

    // A member whose last beacon came before the wrap runs its clock over
    // it: it refuses a recorded beacon and follows the true one
    EXPECT_EQ(HearBeacon(node_b_, beacon, 6).verdict, BeaconVerdict::kRefuse);
    EXPECT_EQ(Send(node_b_, PlainData(kManager, kNodeB), 6, 9).status,
              SealStatus::kRefused);
    ASSERT_EQ(HearBeacon(node_b_, last_beacon_, 6).verdict,
              BeaconVerdict::kFollow);
    Sent back = Send(node_b_, PlainData(kManager, kNodeB, 5), 6, 10);
    ASSERT_EQ(back.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(manager_, back.frame, 6, 10), OpenStatus::kAccepted);
}

// Rules B7 and B8 across the wrap of the tick counter: the timing proof
// and the lateness of a beacon are differences of ticks, so they are the
// same before, across and after the wrap.
TEST_P(SecurityEngineTickWrapTest, TimingBudgetAndProofCrossTheWrap) {
    FormNetwork();
    ASSERT_TRUE(Crosses(SuperframeStart(3), SuperframeStart(4)));
    ASSERT_TRUE(Crosses(At(3, 8), At(3, 12)))
        << "the value is not passed inside superframe 3";
    const std::vector<uint8_t> beacon3 = NextSuperframe(3);

    // A proof whose request leaves before the wrap and whose answer comes
    // after it
    ASSERT_EQ(HearBeacon(node_b_, beacon3, 3).verdict, BeaconVerdict::kFollow);
    node_b_.engine->SetDistanceToManager(1);
    ASSERT_TRUE(node_b_.engine->TakeTimingProof().has_value());
    const std::optional<uint32_t> challenge =
        node_b_.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    Sent request =
        Send(node_b_,
             PlainJoinRequest(kManager, kNodeB, kManager, 0, *challenge), 3, 8);
    ASSERT_EQ(request.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(manager_, request.frame, 3, 8), OpenStatus::kAccepted);
    Sent answer = Send(manager_, PlainJoinResponse(kNodeB, kManager, 0), 3, 12);
    ASSERT_EQ(answer.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(node_b_, answer.frame, 3, 12), OpenStatus::kAccepted);
    const std::optional<ProvenTiming> proof = node_b_.engine->TakeTimingProof();
    ASSERT_TRUE(proof.has_value());
    EXPECT_EQ(proof->lateness_ms, 0);
    EXPECT_EQ(proof->superframe_start_ms, SuperframeStart(3));

    // The budget: superframe 3 starts before the wrap, superframe 4 after
    EXPECT_EQ(HearTimed(node_a_, beacon3, 3, 12), BeaconVerdict::kFollow);
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 12);
    const std::vector<uint8_t> beacon4 = NextSuperframe(4);
    EXPECT_EQ(HearTimed(node_a_, beacon4, 4, 12 + 30), BeaconVerdict::kRefuse);
    EXPECT_EQ(HearTimed(node_a_, beacon4, 4, 12 + 8), BeaconVerdict::kFollow);
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 20);
}

// --- Cold boot --------------------------------------------------------------

// Section 13 test 11. Lean: risk_slot_cold_boot_recorded_beacon,
// risk_slot_cold_receiver_recorded_session.
TEST_F(SecurityEngineTest, ColdNodeAcceptsNothingFromARecordedSession) {
    FormNetwork();
    // A session is recorded: beacon, data, and the join of node A earlier
    const std::vector<uint8_t> beacon = NextSuperframe(3);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 3).verdict, BeaconVerdict::kFollow);
    Sent data = Send(manager_, PlainData(kNodeA, kManager, 1), 3, 6);
    ASSERT_EQ(data.status, SealStatus::kSealed);
    Sent own = Send(node_a_, PlainData(kManager, kNodeA, 1), 3, 7);
    ASSERT_EQ(own.status, SealStatus::kSealed);

    // Node A loses power. Later only the recording is on the air.
    node_a_.Boot();
    EXPECT_EQ(Send(node_a_, PlainData(kManager, kNodeA, 2), 9, 7).status,
              SealStatus::kRefused);
    EXPECT_EQ(Receive(node_a_, data.frame, 9, 6), OpenStatus::kGateRefused);

    // The recorded beacon verifies and gives only a tentative context
    const Heard heard = HearBeacon(node_a_, beacon, 9);
    EXPECT_EQ(heard.status, OpenStatus::kAccepted);
    EXPECT_TRUE(node_a_.engine->gate().tentative());
    EXPECT_FALSE(node_a_.engine->gate().joined());

    // Nothing of the session is accepted and no data frame is sealed
    EXPECT_EQ(Receive(node_a_, data.frame, 9, 6), OpenStatus::kGateRefused);
    EXPECT_EQ(Send(node_a_, PlainData(kManager, kNodeA, 2), 9, 7).status,
              SealStatus::kRefused);
    EXPECT_EQ(Send(node_a_, PlainClaim(kNodeA), 9, 8).status,
              SealStatus::kRefused);

    // The only frame it sends is a join request with a challenge it never
    // used, and no recorded answer matches it
    const std::optional<uint32_t> challenge =
        node_a_.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    EXPECT_EQ(*challenge, 0x00000002u);
    Sent request =
        Send(node_a_,
             PlainJoinRequest(kManager, kNodeA, kManager, 0, *challenge), 9, 3);
    EXPECT_EQ(request.status, SealStatus::kSealed);
    EXPECT_EQ(node_a_.engine->GetStats().rx_accepted, 1u);  // the beacon
}

// Section 5.3. A record that cannot be decoded stops the node, and the
// record stays as it is.
TEST(SecurityEngineRecord, CorruptRecordIsReported) {
    TestNode node(kNodeA);
    node.Boot();
    node.store->CorruptRecord();
    const uint32_t writes = node.store->store_count();

    SecurityEngine engine(kNodeA, node.store);
    const Result result = engine.Init(test::kVectorNetworkKey);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.getErrorCode(),
              LoraMesherErrorCode::kSecurityRecordCorrupt);
    EXPECT_EQ(node.store->store_count(), writes);
}

// Section 5.3, rule T4. When the application asks for it, a record that
// cannot be decoded is replaced by one without a term: the node joins and
// exchanges frames as a member, and does not become a manager.
// Lean: safe_exhausted_node_refuses_role.
TEST_F(SecurityEngineTest, ReplacedRecordLeavesAMemberWithoutATerm) {
    FormNetwork();
    node_a_.store->CorruptRecord();
    node_a_.engine = std::make_unique<SecurityEngine>(kNodeA, node_a_.store);
    ASSERT_TRUE(node_a_.engine->Init(test::kVectorNetworkKey, true));
    EXPECT_TRUE(node_a_.engine->RecordWasReplaced());
    node_a_.engine->SetConfigHash(kConfigHash);
    node_a_.engine->SetEventCallback(
        [this](SecurityEvent event, uint32_t value) {
            node_a_.events.emplace_back(event, value);
        });
    SecurityRecord record;
    ASSERT_TRUE(node_a_.store->Load(record));
    EXPECT_EQ(record.reserved_term, kTermMax);

    EXPECT_FALSE(
        node_a_.engine->StartTerm(kNetworkId, Sched(3), SuperframeStart(3)));
    EXPECT_EQ(node_a_.CountEvents(SecurityEvent::kTermSpaceExhausted), 1u);
    EXPECT_FALSE(node_a_.engine->IsManager());

    const std::vector<uint8_t> beacon = NextSuperframe(3);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 3).verdict, BeaconVerdict::kFollow);
    Join(node_a_, 3);

    // The next boot reads the new record
    node_a_.Boot();
    EXPECT_FALSE(node_a_.engine->RecordWasReplaced());
}

// Section 5.3. The record that replaces a corrupt one starts from a random
// boot number, so the challenges of the node do not start again from the
// same place after every replacement.
TEST(SecurityEngineRecord, ReplacedRecordStartsFromARandomBootNumber) {
    std::vector<uint32_t> challenges;
    for (const uint32_t random : {0x12345678u, 0x0BADF00Du}) {
        TestNode node(kNodeA);
        node.store->CorruptRecord();
        SecurityEngine engine(kNodeA, node.store);
        ASSERT_TRUE(engine.Init(test::kVectorNetworkKey, true, random));
        SecurityRecord record;
        ASSERT_TRUE(node.store->Load(record));
        // The lower half of the boot numbers, so the node has millions of
        // restarts left
        EXPECT_EQ(record.boot_number, random & 0x007FFFFFu);
        const std::optional<uint32_t> challenge = engine.NewJoinChallenge();
        ASSERT_TRUE(challenge.has_value());
        challenges.push_back(*challenge);
    }
    EXPECT_NE(challenges[0], challenges[1]);
}

// A store that cannot be read is not written, with or without the request
TEST(SecurityEngineRecord, UnreadableStoreIsNeverReplaced) {
    class UnreadableStore : public ISecurityStore {
       public:
        Result Load(SecurityRecord&) override {
            return Result(LoraMesherErrorCode::kHardwareError, "No storage");
        }

        Result Store(const SecurityRecord&) override {
            ++writes;
            return Result::Success();
        }

        uint32_t writes = 0;
    };

    auto store = std::make_shared<UnreadableStore>();
    SecurityEngine engine(kNodeA, store);
    const Result result = engine.Init(test::kVectorNetworkKey, true);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.getErrorCode(), LoraMesherErrorCode::kHardwareError);
    EXPECT_EQ(store->writes, 0u);
}

// --- Failed checks ----------------------------------------------------------

/// Offers @p count frames with a wrong tag to @p node
void Fail(TestNode& node, const std::vector<uint8_t>& good, uint32_t index,
          uint16_t slot, uint32_t count) {
    for (uint32_t i = 0; i < count; ++i) {
        std::vector<uint8_t> forged = good;
        const uint32_t change = i + 1;
        forged[forged.size() - 1] ^= static_cast<uint8_t>(change & 0xFF);
        forged[forged.size() - 2] ^= static_cast<uint8_t>((change >> 8) & 0xFF);
        forged[forged.size() - 3] ^= static_cast<uint8_t>(change >> 16);
        ASSERT_EQ(Receive(node, forged, index, slot), OpenStatus::kAuthFailed);
    }
}

// Section 13 test 19, rules F1 to F4. Lean: safe_failcount_loss_bounded,
// safe_failcount_never_over, risk_failcount_lost_at_cold_boot.
TEST_F(SecurityEngineTest, FailedChecksAreCountedStoredAndReported) {
    FormNetwork();
    Sent good = Send(manager_, PlainData(kNodeA, kManager), 2, 6);
    ASSERT_EQ(good.status, SealStatus::kSealed);

    const uint32_t writes = node_a_.store->store_count();
    Fail(node_a_, good.frame, 2, 6, 1023);
    EXPECT_EQ(node_a_.engine->fail_count(), 1023u);
    EXPECT_EQ(node_a_.store->store_count(), writes);
    EXPECT_TRUE(node_a_.events.empty());

    // The 1,024th raises the notice. The count is written in the next
    // quiet slot, not while the frame is handled.
    EXPECT_FALSE(node_a_.engine->HasDeferredWrite(kSlotMs));
    Fail(node_a_, good.frame, 2, 6, 1);
    EXPECT_EQ(node_a_.store->store_count(), writes);
    EXPECT_TRUE(node_a_.engine->HasDeferredWrite(kSlotMs));
    node_a_.engine->RunDeferredWrites(kSlotMs);
    EXPECT_EQ(node_a_.store->store_count(), writes + 1);
    EXPECT_FALSE(node_a_.engine->HasDeferredWrite(kSlotMs));
    node_a_.engine->RunDeferredWrites(kSlotMs);
    EXPECT_EQ(node_a_.store->store_count(), writes + 1);
    EXPECT_EQ(node_a_.engine->GetStats().deferred_writes, 1u);
    EXPECT_EQ(node_a_.CountEvents(SecurityEvent::kAuthFailuresNotice), 1u);
    SecurityRecord record;
    ASSERT_TRUE(node_a_.store->Load(record));
    EXPECT_EQ(record.fail_stored, 1024u);

    Fail(node_a_, good.frame, 2, 6, 500);
    EXPECT_EQ(node_a_.engine->GetStats().fail_count, 1524u);
    EXPECT_EQ(node_a_.engine->GetStats().rx_auth_failed, 1524u);

    // A deep sleep keeps the exact count
    const auto snapshot = node_a_.engine->Capture();
    node_a_.Boot();
    ASSERT_TRUE(node_a_.engine->Restore(snapshot, kNetworkId, 0, Sched(2)));
    EXPECT_EQ(node_a_.engine->fail_count(), 1524u);

    // A cold boot starts from flash: at most 1,023 are lost, none is added
    node_a_.Boot();
    EXPECT_EQ(node_a_.engine->fail_count(), 1024u);
    EXPECT_LE(1524u - node_a_.engine->fail_count(), 1023u);
}

// Section 13 test 19: events at the higher thresholds and no lockout
TEST_F(SecurityEngineTest, HighFailureCountsRaiseEventsAndNeverLockOut) {
    FormNetwork();
    Sent good = Send(manager_, PlainData(kNodeA, kManager), 2, 6);
    ASSERT_EQ(good.status, SealStatus::kSealed);

    SecurityRecord record;
    ASSERT_TRUE(node_b_.store->Load(record));
    record.fail_stored = kFailWarning - 1024;
    ASSERT_TRUE(node_b_.store->Store(record));
    node_b_.Boot();
    ASSERT_EQ(node_b_.engine->fail_count(), kFailWarning - 1024);
    const std::vector<uint8_t> beacon = last_beacon_;
    ASSERT_EQ(HearBeacon(node_b_, beacon, 2).verdict, BeaconVerdict::kFollow);
    // Failures need no membership: the join answer path counts as well, but
    // here the beacon path is used
    for (uint32_t i = 0; i < 1024; ++i) {
        std::vector<uint8_t> forged = beacon;
        forged[26] ^= static_cast<uint8_t>((i + 1) & 0xFF);
        forged[27] ^= static_cast<uint8_t>((i + 1) >> 8);
        ASSERT_EQ(Receive(node_b_, forged, 2, 0), OpenStatus::kAuthFailed);
    }
    EXPECT_EQ(node_b_.CountEvents(SecurityEvent::kAuthFailuresWarning), 1u);
    EXPECT_EQ(node_b_.CountEvents(SecurityEvent::kAuthFailuresNotice), 0u);

    // The last threshold, on a joined node
    ASSERT_TRUE(node_a_.store->Load(record));
    record.fail_stored = kFailKeyChange - 1024;
    ASSERT_TRUE(node_a_.store->Store(record));
    const auto snapshot = node_a_.engine->Capture();
    node_a_.Boot();
    ASSERT_TRUE(node_a_.engine->Restore(snapshot, kNetworkId, 0, Sched(2)));
    ASSERT_EQ(node_a_.engine->fail_count(), kFailKeyChange - 1024);
    // The node goes on with the beacon of the next superframe
    ASSERT_EQ(HearBeacon(node_a_, NextSuperframe(3), 3).verdict,
              BeaconVerdict::kFollow);
    Sent good3 = Send(manager_, PlainData(kNodeA, kManager), 3, 6);
    ASSERT_EQ(good3.status, SealStatus::kSealed);
    Fail(node_a_, good3.frame, 3, 6, 1024);
    EXPECT_EQ(node_a_.CountEvents(SecurityEvent::kKeyChangeRecommended), 1u);
    EXPECT_EQ(node_a_.engine->fail_count(), kFailKeyChange);

    // Rule F4: no lockout. Reception and transmission go on.
    Fail(node_a_, good3.frame, 3, 6, 10);
    EXPECT_EQ(Receive(node_a_, good3.frame, 3, 6), OpenStatus::kAccepted);
    Sent sent = Send(node_a_, PlainData(kManager, kNodeA), 3, 8);
    ASSERT_EQ(sent.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(manager_, sent.frame, 3, 8), OpenStatus::kAccepted);
    EXPECT_EQ(node_a_.CountEvents(SecurityEvent::kKeyChangeRecommended), 1u);
}

// --- Keys -------------------------------------------------------------------

// Section 8.4 and section 13 test 22: two keys stay apart and count failures
TEST_F(SecurityEngineTest, NodesWithAnotherKeyStayApart) {
    FormNetwork();
    Key128 other_key = test::kVectorNetworkKey;
    other_key[7] ^= 0x10;
    TestNode stranger(kNodeC);
    stranger.Boot(other_key);

    const std::vector<uint8_t> beacon = NextSuperframe(3);
    EXPECT_EQ(Receive(stranger, beacon, 3, 0), OpenStatus::kAuthFailed);
    EXPECT_FALSE(stranger.engine->gate().synced());
    EXPECT_EQ(stranger.engine->GetStats().fail_count, 1u);

    // And the other way round
    ASSERT_TRUE(
        stranger.engine->StartTerm(kNetworkId, Sched(3), SuperframeStart(3)));
    const std::vector<uint8_t> strange_beacon = Beacon(stranger, 3);
    EXPECT_EQ(Receive(node_a_, strange_beacon, 3, 0), OpenStatus::kAuthFailed);
    Sent data = Send(stranger, PlainData(kNodeA, kNodeC), 3, 7);
    ASSERT_EQ(data.status, SealStatus::kSealed);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 3).verdict, BeaconVerdict::kFollow);
    EXPECT_EQ(Receive(node_a_, data.frame, 3, 7), OpenStatus::kAuthFailed);
}

// The record of one key is not used for another
TEST(SecurityEngineKeys, NewKeyStartsANewRecord) {
    TestNode node(kManager);
    node.Boot();
    ASSERT_TRUE(
        node.engine->StartTerm(kNetworkId, Sched(0), SuperframeStart(0)));
    ASSERT_TRUE(node.engine->NewJoinChallenge().has_value());
    SecurityRecord record;
    ASSERT_TRUE(node.store->Load(record));
    const uint32_t key_check = record.key_check;
    EXPECT_EQ(record.reserved_term, 1u);
    EXPECT_EQ(record.boot_number, 1u);

    Key128 other_key = test::kVectorNetworkKey;
    other_key[3] ^= 0x01;
    node.Boot(other_key);
    ASSERT_TRUE(node.store->Load(record));
    EXPECT_NE(record.key_check, key_check);
    EXPECT_EQ(record.reserved_term, 0u);
    EXPECT_EQ(record.fail_stored, 0u);
    // The boot number never goes back
    EXPECT_EQ(record.boot_number, 1u);
}

// Without a store the mode does not start
TEST(SecurityEngineKeys, NeedsAStore) {
    SecurityEngine engine(kManager, nullptr);
    EXPECT_FALSE(engine.Init(test::kVectorNetworkKey));
}

// Section 13 test 27: a member with a stale slot table (the scenario of a
// stale node count) counts a shorter superframe than the manager. Its frames
// and the manager's stop matching where the tables differ. No frame is
// accepted twice by anyone. Lean: safe_slot_unique_any_clock
TEST_F(SecurityEngineTest, StaleSlotTableNeverAcceptsAFrameTwice) {
    FormNetwork();
    const std::vector<uint8_t> beacon = NextSuperframe(3);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 3).verdict, BeaconVerdict::kFollow);
    ASSERT_EQ(HearBeacon(node_b_, beacon, 3).verdict, BeaconVerdict::kFollow);
    // Node B believes the superframe has 16 slots, the manager uses 20
    SecurityEngine::Schedule stale = Sched(3);
    stale.total_slots = 16;
    node_b_.engine->AnchorToBeacon(BeaconNetTime(beacon), At(3, 0) + kAirtimeMs,
                                   stale);

    // The manager's frames: accepted where both tables agree, once each
    std::vector<std::vector<uint8_t>> frames;
    for (uint16_t slot = 4; slot < kSlots; slot += 3) {
        Sent sent = Send(
            manager_, PlainData(0xFFFF, kManager, static_cast<uint8_t>(slot)),
            3, slot);
        ASSERT_EQ(sent.status, SealStatus::kSealed) << "slot " << slot;
        const OpenStatus expected = slot < stale.total_slots
                                        ? OpenStatus::kAccepted
                                        : OpenStatus::kAuthFailed;
        EXPECT_EQ(Receive(node_b_, sent.frame, 3, slot), expected)
            << "slot " << slot;
        EXPECT_NE(Receive(node_b_, sent.frame, 3, slot), OpenStatus::kAccepted)
            << "slot " << slot;
        frames.push_back(sent.frame);
    }

    // Slot 17 of the manager is slot 1 of the next superframe for node B.
    // Its frame fails at the others now.
    Sent early = Send(node_b_, PlainData(kManager, kNodeB, 0x77), 3, 17);
    ASSERT_EQ(early.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(manager_, early.frame, 3, 17), OpenStatus::kAuthFailed);
    EXPECT_EQ(Receive(node_a_, early.frame, 3, 17), OpenStatus::kAuthFailed);

    // Every frame of the superframe offered again in later slots
    const uint32_t accepted_before = node_b_.engine->GetStats().rx_accepted;
    for (const auto& frame : frames) {
        EXPECT_NE(Receive(node_b_, frame, 3, 19), OpenStatus::kAccepted);
    }
    EXPECT_EQ(node_b_.engine->GetStats().rx_accepted, accepted_before);

    // In the slot that node B stamped, the manager accepts its frame once
    const std::vector<uint8_t> next = NextSuperframe(4);
    ASSERT_EQ(HearBeacon(node_a_, next, 4).verdict, BeaconVerdict::kFollow);
    EXPECT_EQ(Receive(manager_, early.frame, 4, 1), OpenStatus::kAccepted);
    EXPECT_NE(Receive(manager_, early.frame, 4, 1), OpenStatus::kAccepted);
    EXPECT_NE(Receive(manager_, early.frame, 4, 2), OpenStatus::kAccepted);
    EXPECT_NE(Receive(manager_, early.frame, 5 - 1, 19), OpenStatus::kAccepted);

    // Node B follows the next beacon and is in step again
    ASSERT_EQ(HearBeacon(node_b_, next, 4).verdict, BeaconVerdict::kFollow);
    Sent data = Send(manager_, PlainData(kNodeB, kManager, 0x78), 4, 6);
    ASSERT_EQ(data.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(node_b_, data.frame, 4, 6), OpenStatus::kAccepted);
}

// --- Copies of a beacon ------------------------------------------------------

// Rule B9. A late beacon counts once per network time. The same beacon
// offered twice does not make a member leave, and the true beacon of that
// network time is followed afterwards.
TEST_F(SecurityEngineTest, SameLateBeaconHeardTwiceCountsOnce) {
    FormNetwork();
    const std::vector<uint8_t> beacon3 = NextSuperframe(3);
    // A copy that arrives 60 ms late (guard 20 ms in this fixture)
    EXPECT_EQ(HearTimed(node_a_, beacon3, 3, 60), BeaconVerdict::kRefuse);
    // The same bytes again, a little later, and once more
    EXPECT_EQ(HearTimed(node_a_, beacon3, 3, 90), BeaconVerdict::kRefuse);
    EXPECT_EQ(HearTimed(node_a_, beacon3, 3, 120), BeaconVerdict::kRefuse);
    EXPECT_TRUE(node_a_.engine->gate().joined());
    EXPECT_EQ(node_a_.engine->GetStats().beacon_late, 1u);
    EXPECT_EQ(node_a_.engine->GetStats().late_beacon_rejoins, 0u);
    EXPECT_EQ(node_a_.CountEvents(SecurityEvent::kBeaconsTooLate), 0u);

    // The true beacon of the same network time, in its place
    EXPECT_EQ(HearTimed(node_a_, beacon3, 3, 0), BeaconVerdict::kFollow);
    EXPECT_EQ(node_a_.engine->gate().seen(), MakeNetTime(1, 3));

    // Late copies of two network times in a row, each heard twice, with no
    // beacon followed in between, are two late beacons
    const std::vector<uint8_t> beacon4 = NextSuperframe(4);
    EXPECT_EQ(HearTimed(node_a_, beacon4, 4, 60), BeaconVerdict::kRefuse);
    EXPECT_EQ(HearTimed(node_a_, beacon4, 4, 90), BeaconVerdict::kRefuse);
    EXPECT_TRUE(node_a_.engine->gate().joined());
    const std::vector<uint8_t> beacon5 = NextSuperframe(5);
    EXPECT_EQ(HearTimed(node_a_, beacon5, 5, 60), BeaconVerdict::kChallenge);
    EXPECT_FALSE(node_a_.engine->gate().joined());
    EXPECT_EQ(node_a_.engine->GetStats().beacon_late, 3u);
    EXPECT_EQ(node_a_.engine->GetStats().late_beacon_rejoins, 1u);
}

// Rule B10. A late copy that is still inside the budget may be the first
// one a node hears. The true beacon of the same network time, heard after
// it, puts the superframe earlier and its timing is taken. The node then
// counts its slots as its neighbours do.
TEST_F(SecurityEngineTest, EarlierCopyOfTheFollowedBeaconIsTaken) {
    FormNetwork();
    const std::vector<uint8_t> beacon3 = NextSuperframe(3);
    // 45 ms of drift since the proof, so a copy 60 ms late is inside
    EXPECT_EQ(HearTimed(node_a_, beacon3, 3, 60, 45000),
              BeaconVerdict::kFollow);
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 60);
    const uint32_t drift_us = node_a_.engine->timing().drift_us;

    // A copy later than the one followed changes nothing
    EXPECT_EQ(HearTimed(node_a_, beacon3, 3, 80), BeaconVerdict::kRefuse);
    // Nor does one that is earlier by less than half the guard time
    EXPECT_EQ(HearTimed(node_a_, beacon3, 3, 60 - 9), BeaconVerdict::kRefuse);
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 60);

    // The true copy, in its place
    EXPECT_EQ(HearTimed(node_a_, beacon3, 3, 0), BeaconVerdict::kEarlier);
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 0);
    EXPECT_EQ(node_a_.engine->timing().drift_us, drift_us);
    EXPECT_EQ(node_a_.engine->gate().seen(), MakeNetTime(1, 3));
    EXPECT_EQ(node_a_.engine->GetStats().beacon_earlier, 1u);
    // Offered again it is the copy the node follows
    EXPECT_EQ(HearTimed(node_a_, beacon3, 3, 0), BeaconVerdict::kRefuse);

    // The manager sends in slot 6, one guard time after the slot start
    Sent data = Send(manager_, PlainData(kNodeA, kManager, 9), 3, 6, kGuardMs);
    ASSERT_EQ(data.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(node_a_, data.frame, 3, 6, kGuardMs),
              OpenStatus::kAccepted);
    EXPECT_EQ(node_a_.engine->GetStats().rx_auth_failed, 0u);
}

// Rule B10. Only a copy of the beacon the node follows is taken this way:
// a beacon of an older network time that looks early stays refused.
TEST_F(SecurityEngineTest, EarlierCopyOfAnOlderBeaconIsRefused) {
    FormNetwork();
    const std::vector<uint8_t> beacon3 = NextSuperframe(3);
    EXPECT_EQ(HearTimed(node_a_, beacon3, 3, 0), BeaconVerdict::kFollow);
    EXPECT_EQ(HearTimed(node_a_, NextSuperframe(4), 4, 0),
              BeaconVerdict::kFollow);
    // The beacon of superframe 3 again, 30 ms before the start of 4
    BeaconTiming timing;
    timing.start_ms = SuperframeStart(4) - 30;
    timing.duration_ms = kSuperframeMs;
    timing.slot_ms = kSlotMs;
    timing.guard_ms = kGuardMs;
    EXPECT_FALSE(node_a_.engine->IsEarlierCopy(kNetworkId, kManager,
                                               MakeNetTime(1, 3), timing));
    EXPECT_TRUE(node_a_.engine->IsEarlierCopy(kNetworkId, kManager,
                                              MakeNetTime(1, 4), timing));
    EXPECT_FALSE(node_a_.engine->IsEarlierCopy(kNetworkId, kNodeB,
                                               MakeNetTime(1, 4), timing));
    EXPECT_FALSE(node_a_.engine->IsEarlierCopy(kNetworkId + 1, kManager,
                                               MakeNetTime(1, 4), timing));
    // Half a superframe away is no copy of this superframe
    timing.start_ms = SuperframeStart(4) - kSuperframeMs / 2;
    EXPECT_FALSE(node_a_.engine->IsEarlierCopy(kNetworkId, kManager,
                                               MakeNetTime(1, 4), timing));
    timing.start_ms = SuperframeStart(4) - 30;
    EXPECT_EQ(HearTimed(node_a_, beacon3, 4, -30), BeaconVerdict::kRefuse);
    EXPECT_EQ(node_a_.engine->gate().seen(), MakeNetTime(1, 4));
}

// --- Node without a network ------------------------------------------------

// Rule 12. A node without a network takes the first beacon that verifies.
// After that only a later beacon of the same network moves it: not a
// lower time, not a copy of the time it took, not another network.
TEST_F(SecurityEngineTest, TentativeNodeMovesOnlyForwardInOneNetwork) {
    // Another network under the same key
    TestNode other_manager(0x0A09);
    other_manager.Boot();
    ASSERT_TRUE(
        other_manager.engine->StartTerm(0x1234, Sched(0), SuperframeStart(0)));
    Sent other_beacon =
        Send(other_manager, PlainBeacon(0x0A09, 0x0A09, 0, 0x1234), 0, 0);
    ASSERT_EQ(other_beacon.status, SealStatus::kSealed);

    const std::vector<uint8_t> beacon0 = NextSuperframe(0);
    const std::vector<uint8_t> beacon1 = NextSuperframe(1);
    const std::vector<uint8_t> beacon2 = NextSuperframe(2);
    ASSERT_EQ(HearBeacon(node_a_, beacon1, 1).verdict, BeaconVerdict::kFollow);
    EXPECT_TRUE(node_a_.engine->gate().tentative());
    EXPECT_EQ(node_a_.engine->member().seen, MakeNetTime(1, 1));

    // A copy of the time it took, half a superframe later
    std::vector<uint8_t> plain;
    ASSERT_EQ(Receive(node_a_, beacon1, 1, kSlots / 2, 10, &plain),
              OpenStatus::kAccepted);
    EXPECT_EQ(
        node_a_.engine->OnBeacon(kNetworkId, kManager, BeaconNetTime(plain),
                                 At(1, kSlots / 2) + kAirtimeMs),
        BeaconVerdict::kRefuse);
    // A lower time
    EXPECT_EQ(HearBeacon(node_a_, beacon0, 2).verdict, BeaconVerdict::kRefuse);
    EXPECT_EQ(node_a_.engine->member().seen, MakeNetTime(1, 1));
    EXPECT_FALSE(node_a_.engine->TakeOtherNetworkHeard());

    // Another network: refused and noted, once
    EXPECT_EQ(HearBeacon(node_a_, other_beacon.frame, 2).verdict,
              BeaconVerdict::kRefuse);
    EXPECT_EQ(node_a_.engine->member().network_id, kNetworkId);
    EXPECT_EQ(node_a_.engine->member().owner, kManager);
    EXPECT_TRUE(node_a_.engine->TakeOtherNetworkHeard());
    EXPECT_FALSE(node_a_.engine->TakeOtherNetworkHeard());

    // A later beacon of its network
    EXPECT_EQ(HearBeacon(node_a_, beacon2, 2).verdict, BeaconVerdict::kFollow);
    EXPECT_EQ(node_a_.engine->member().seen, MakeNetTime(1, 2));
}

// Rule 12. A recorded beacon of a network that is gone holds a node only
// until it lets go of that network: the beacon of the live network was
// noted, and it is followed after the node left.
TEST_F(SecurityEngineTest, RecordedBeaconOfAnotherNetworkHoldsNoNodeForLong) {
    TestNode old_manager(0x0A09);
    old_manager.Boot();
    ASSERT_TRUE(
        old_manager.engine->StartTerm(0x1234, Sched(0), SuperframeStart(0)));
    Sent old_beacon =
        Send(old_manager, PlainBeacon(0x0A09, 0x0A09, 0, 0x1234), 0, 0);
    ASSERT_EQ(old_beacon.status, SealStatus::kSealed);

    const std::vector<uint8_t> live = NextSuperframe(0);
    ASSERT_EQ(HearBeacon(node_a_, old_beacon.frame, 0).verdict,
              BeaconVerdict::kFollow);
    EXPECT_EQ(HearBeacon(node_a_, live, 0).verdict, BeaconVerdict::kRefuse);
    EXPECT_EQ(node_a_.engine->member().network_id, 0x1234);
    EXPECT_TRUE(node_a_.engine->TakeOtherNetworkHeard());
    // A higher network time of the other network changes nothing either:
    // the round the node is in belongs to the network it took first
    const std::vector<uint8_t> live_next = NextSuperframe(1);
    ASSERT_GT(BeaconNetTime(live_next), node_a_.engine->member().seen);
    EXPECT_EQ(HearBeacon(node_a_, live_next, 1).verdict,
              BeaconVerdict::kRefuse);
    EXPECT_EQ(node_a_.engine->member().network_id, 0x1234);
    EXPECT_EQ(node_a_.engine->member().owner, 0x0A09);
    EXPECT_TRUE(node_a_.engine->TakeOtherNetworkHeard());

    // What the service does when a join round ends without an answer
    node_a_.engine->LeaveNetwork();
    EXPECT_FALSE(node_a_.engine->gate().tentative());
    EXPECT_EQ(HearBeacon(node_a_, live_next, 1).verdict,
              BeaconVerdict::kFollow);
    EXPECT_EQ(node_a_.engine->member().network_id, kNetworkId);
    Join(node_a_, 1);
}

// --- Sponsor table -----------------------------------------------------------

// Rule B8. A member keeps the challenge of a join request only when it is
// the node that sends the final answer. Requests it overhears, which name
// another sponsor or go to the manager directly, take no place, so they
// cannot push out the request it is the sponsor of.
TEST_F(SecurityEngineTest, OverheardRequestsTakeNoPlaceInTheSponsorTable) {
    FormNetwork();
    const std::vector<uint8_t> beacon3 = NextSuperframe(3);
    ASSERT_EQ(HearBeacon(node_a_, beacon3, 3).verdict, BeaconVerdict::kFollow);
    ASSERT_EQ(HearBeacon(node_b_, beacon3, 3).verdict, BeaconVerdict::kFollow);

    // Node C joins with node B as its sponsor
    TestNode node_c(kNodeC);
    node_c.Boot();
    ASSERT_EQ(HearBeacon(node_c, beacon3, 3).verdict, BeaconVerdict::kFollow);
    const std::optional<uint32_t> challenge = node_c.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    Sent request =
        Send(node_c, PlainJoinRequest(kManager, kNodeC, kNodeB, 0, *challenge),
             3, 4);
    ASSERT_EQ(request.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(node_b_, request.frame, 3, 4), OpenStatus::kAccepted);

    // Six other nodes ask: three name the manager as sponsor, three name
    // no sponsor. Node B and node A only overhear, the manager is asked.
    uint16_t slot = 5;
    uint16_t address = 0x0A11;
    for (const uint16_t sponsor : {kManager, kManager, kManager, uint16_t{0},
                                   uint16_t{0}, uint16_t{0}}) {
        TestNode other(address);
        other.Boot();
        ASSERT_EQ(HearBeacon(other, beacon3, 3).verdict,
                  BeaconVerdict::kFollow);
        const std::optional<uint32_t> c = other.engine->NewJoinChallenge();
        ASSERT_TRUE(c.has_value());
        Sent overheard =
            Send(other, PlainJoinRequest(kManager, address, sponsor, 0, *c), 3,
                 slot);
        ASSERT_EQ(overheard.status, SealStatus::kSealed);
        ASSERT_EQ(Receive(node_b_, overheard.frame, 3, slot),
                  OpenStatus::kAccepted);
        ASSERT_EQ(Receive(node_a_, overheard.frame, 3, slot),
                  OpenStatus::kAccepted);
        ASSERT_EQ(Receive(manager_, overheard.frame, 3, slot),
                  OpenStatus::kAccepted);
        // A node that only overheard has no challenge to answer with
        EXPECT_EQ(
            Send(node_a_, PlainJoinResponse(address, kManager, 0), 3, slot + 1)
                .status,
            SealStatus::kDropped);
        // The manager was asked, by name or as the destination
        EXPECT_EQ(
            Send(manager_, PlainJoinResponse(address, kManager, 0), 3, slot + 1)
                .status,
            SealStatus::kSealed);
        slot += 2;
        ++address;
    }

    // The answer for node C on its last hop still has its challenge
    Sent answer = Send(node_b_, PlainJoinResponse(kNodeC, kManager, 0), 3, 18);
    ASSERT_EQ(answer.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(node_c, answer.frame, 3, 18), OpenStatus::kAccepted);
    EXPECT_TRUE(node_c.engine->gate().joined());
}

// --- Place of a frame in its slot ------------------------------------------

// Rule 26. In a slot with one sender a frame starts near the slot start.
// A frame that starts later than the limit of the slot is refused before
// the tag check, so a frame repeated later in its slot is not accepted.
TEST_F(SecurityEngineTest, FrameThatStartsLateInItsSlotIsRefused) {
    FormNetwork();
    const std::vector<uint8_t> beacon3 = NextSuperframe(3);
    ASSERT_EQ(HearBeacon(node_a_, beacon3, 3).verdict, BeaconVerdict::kFollow);
    ASSERT_EQ(HearBeacon(node_b_, beacon3, 3).verdict, BeaconVerdict::kFollow);
    Sent data = Send(manager_, PlainData(kNodeA, kManager, 0x31), 3, 6, 20);
    ASSERT_EQ(data.status, SealStatus::kSealed);
    constexpr uint32_t kLimitMs = 45;

    // The frame repeated 30 ms later, still inside slot 6
    std::vector<uint8_t> repeated = data.frame;
    node_b_.engine->StartSlot();
    const uint32_t calls = FrameTagger::TotalCmacCalls();
    EXPECT_EQ(node_b_.engine->Open(repeated, At(3, 6, 50) + kAirtimeMs,
                                   kAirtimeMs, kCap, kLimitMs),
              OpenStatus::kGateRefused);
    EXPECT_EQ(FrameTagger::TotalCmacCalls(), calls);
    EXPECT_EQ(node_b_.engine->GetStats().rx_late_start, 1u);
    EXPECT_EQ(node_b_.engine->GetStats().rx_auth_failed, 0u);

    // Where the sender put it, and at the limit itself
    std::vector<uint8_t> direct = data.frame;
    node_a_.engine->StartSlot();
    EXPECT_EQ(node_a_.engine->Open(direct, At(3, 6, 20) + kAirtimeMs,
                                   kAirtimeMs, kCap, kLimitMs),
              OpenStatus::kAccepted);
    Sent at_limit =
        Send(node_a_, PlainData(kNodeB, kNodeA, 0x32), 3, 7, kLimitMs);
    ASSERT_EQ(at_limit.status, SealStatus::kSealed);
    node_b_.engine->StartSlot();
    EXPECT_EQ(
        node_b_.engine->Open(at_limit.frame, At(3, 7, kLimitMs) + kAirtimeMs,
                             kAirtimeMs, kCap, kLimitMs),
        OpenStatus::kAccepted);

    // A slot with subslots has no limit
    Sent later = Send(node_a_, PlainData(kNodeB, kNodeA, 0x33), 3, 8, 60);
    ASSERT_EQ(later.status, SealStatus::kSealed);
    node_b_.engine->StartSlot();
    EXPECT_EQ(node_b_.engine->Open(later.frame, At(3, 8, 60) + kAirtimeMs,
                                   kAirtimeMs, kCap, 0),
              OpenStatus::kAccepted);
    EXPECT_EQ(node_b_.engine->GetStats().rx_late_start, 1u);
}

// Rule 26. Beacons and final join answers have no start limit: a beacon
// is forwarded in a subslot, and a final answer is checked against the
// timing proof it carries.
TEST_F(SecurityEngineTest, BeaconsAndJoinAnswersHaveNoStartLimit) {
    FormNetwork();
    const std::vector<uint8_t> beacon3 = NextSuperframe(3);
    std::vector<uint8_t> copy = beacon3;
    node_a_.engine->StartSlot();
    EXPECT_EQ(node_a_.engine->Open(copy, At(3, 0, 60) + kAirtimeMs, kAirtimeMs,
                                   kCap, 45),
              OpenStatus::kAccepted);

    TestNode joiner(kNodeC);
    joiner.Boot();
    ASSERT_EQ(HearBeacon(joiner, beacon3, 3).verdict, BeaconVerdict::kFollow);
    const std::optional<uint32_t> challenge = joiner.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    Sent request =
        Send(joiner,
             PlainJoinRequest(kManager, kNodeC, kManager, 0, *challenge), 3, 5);
    ASSERT_EQ(request.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(manager_, request.frame, 3, 5), OpenStatus::kAccepted);
    Sent answer =
        Send(manager_, PlainJoinResponse(kNodeC, kManager, 0), 3, 6, 60);
    ASSERT_EQ(answer.status, SealStatus::kSealed);
    joiner.engine->StartSlot();
    EXPECT_EQ(joiner.engine->Open(answer.frame, At(3, 6, 60) + kAirtimeMs,
                                  kAirtimeMs, kCap, 45),
              OpenStatus::kAccepted);
    EXPECT_EQ(joiner.engine->GetStats().rx_late_start, 0u);
}

// --- Final join answer: gate and age ----------------------------------------

// Rule 19. A final join answer is checked only while the node is in step:
// an answer more than the window after the last beacon the node took is
// refused before the tag check.
TEST_F(SecurityEngineTest, JoinAnswerOutsideTheWindowCostsNoTagCheck) {
    const std::vector<uint8_t> beacon0 = NextSuperframe(0);
    ASSERT_EQ(HearBeacon(node_a_, beacon0, 0).verdict, BeaconVerdict::kFollow);
    const std::optional<uint32_t> challenge =
        node_a_.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    Sent request =
        Send(node_a_,
             PlainJoinRequest(kManager, kNodeA, kManager, 0, *challenge), 0, 3);
    ASSERT_EQ(request.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(manager_, request.frame, 0, 3), OpenStatus::kAccepted);
    // The node hears no beacon any more. The answer comes in the last
    // superframe of the window and in the one after it.
    const uint32_t last = static_cast<uint32_t>(kTimeWindow);
    for (uint32_t index = 1; index <= last + 1; ++index) {
        NextSuperframe(index);
    }
    Sent answer =
        Send(manager_, PlainJoinResponse(kNodeA, kManager, 0), last + 1, 4);
    ASSERT_EQ(answer.status, SealStatus::kSealed);
    const uint32_t calls = FrameTagger::TotalCmacCalls();
    EXPECT_EQ(Receive(node_a_, answer.frame, last + 1, 4),
              OpenStatus::kGateRefused);
    EXPECT_EQ(FrameTagger::TotalCmacCalls(), calls);
    EXPECT_FALSE(node_a_.engine->gate().joined());
    EXPECT_TRUE(node_a_.engine->HasPendingChallenge());
}

// Rule 19, inside the window: the same answer one superframe sooner joins
TEST_F(SecurityEngineTest, JoinAnswerAtTheEndOfTheWindowIsChecked) {
    const std::vector<uint8_t> beacon0 = NextSuperframe(0);
    ASSERT_EQ(HearBeacon(node_a_, beacon0, 0).verdict, BeaconVerdict::kFollow);
    const std::optional<uint32_t> challenge =
        node_a_.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    Sent request =
        Send(node_a_,
             PlainJoinRequest(kManager, kNodeA, kManager, 0, *challenge), 0, 3);
    ASSERT_EQ(request.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(manager_, request.frame, 0, 3), OpenStatus::kAccepted);
    const uint32_t last = static_cast<uint32_t>(kTimeWindow);
    for (uint32_t index = 1; index <= last; ++index) {
        NextSuperframe(index);
    }
    Sent answer =
        Send(manager_, PlainJoinResponse(kNodeA, kManager, 0), last, 4);
    ASSERT_EQ(answer.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(node_a_, answer.frame, last, 4), OpenStatus::kAccepted);
    EXPECT_TRUE(node_a_.engine->gate().joined());
}

// Section 5.2. Between the capture for a deep sleep and the resume a
// member accepts no join answer either, also one that answers its own
// renewal request.
TEST_F(SecurityEngineTest, JoinAnswerIsRefusedBetweenCaptureAndResume) {
    FormNetwork();
    const std::vector<uint8_t> beacon3 = NextSuperframe(3);
    ASSERT_EQ(HearBeacon(node_a_, beacon3, 3).verdict, BeaconVerdict::kFollow);
    const std::optional<uint32_t> challenge =
        node_a_.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    Sent request =
        Send(node_a_,
             PlainJoinRequest(kManager, kNodeA, kManager, 0, *challenge), 3, 5);
    ASSERT_EQ(request.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(manager_, request.frame, 3, 5), OpenStatus::kAccepted);
    Sent answer = Send(manager_, PlainJoinResponse(kNodeA, kManager, 0), 3, 6);
    ASSERT_EQ(answer.status, SealStatus::kSealed);

    // The proof of the first join is taken
    ASSERT_TRUE(node_a_.engine->TakeTimingProof().has_value());
    ASSERT_FALSE(node_a_.engine->Capture().empty());
    const uint32_t calls = FrameTagger::TotalCmacCalls();
    const uint32_t drift_us = node_a_.engine->timing().drift_us;
    EXPECT_EQ(Receive(node_a_, answer.frame, 3, 6), OpenStatus::kGateRefused);
    EXPECT_EQ(FrameTagger::TotalCmacCalls(), calls);
    EXPECT_EQ(node_a_.engine->timing().drift_us, drift_us);
    EXPECT_FALSE(node_a_.engine->TakeTimingProof().has_value());
}

// Rule B8. The age in a timing proof has 3 bytes. A sponsor that kept a
// request longer than that field can say sends no answer for it.
TEST_F(SecurityEngineTest, RequestOlderThanTheAgeFieldGetsNoAnswer) {
    FormNetwork();
    // A wait long enough for the entry to outlive the age field
    constexpr uint32_t kLongWait = kTimingEchoMaxAgeMs / kSuperframeMs + 20;
    manager_.engine->SetJoinTimeoutSuperframes(kLongWait);
    TestNode joiner(kNodeC);
    joiner.Boot();
    const std::vector<uint8_t> beacon3 = NextSuperframe(3);
    ASSERT_EQ(HearBeacon(joiner, beacon3, 3).verdict, BeaconVerdict::kFollow);
    const std::optional<uint32_t> challenge = joiner.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    Sent request =
        Send(joiner,
             PlainJoinRequest(kManager, kNodeC, kManager, 0, *challenge), 3, 5);
    ASSERT_EQ(request.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(manager_, request.frame, 3, 5), OpenStatus::kAccepted);

    // One superframe before the age field ends the answer is sealed
    const uint32_t steps = kTimingEchoMaxAgeMs / kSuperframeMs;
    for (uint32_t index = 4; index <= 3 + steps + 1; ++index) {
        ASSERT_TRUE(manager_.engine->ManagerSuperframeStart(
            Sched(index), SuperframeStart(index)));
    }
    const uint32_t dropped = manager_.engine->GetStats().join_no_challenge;
    EXPECT_EQ(
        Send(manager_, PlainJoinResponse(kNodeC, kManager, 0), 3 + steps + 1, 5)
            .status,
        SealStatus::kDropped);
    EXPECT_EQ(manager_.engine->GetStats().join_no_challenge, dropped + 1);
}

// Rule B8, the other side of the limit
TEST_F(SecurityEngineTest, RequestInsideTheAgeFieldIsAnswered) {
    FormNetwork();
    constexpr uint32_t kLongWait = kTimingEchoMaxAgeMs / kSuperframeMs + 20;
    manager_.engine->SetJoinTimeoutSuperframes(kLongWait);
    TestNode joiner(kNodeC);
    joiner.Boot();
    const std::vector<uint8_t> beacon3 = NextSuperframe(3);
    ASSERT_EQ(HearBeacon(joiner, beacon3, 3).verdict, BeaconVerdict::kFollow);
    const std::optional<uint32_t> challenge = joiner.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    Sent request =
        Send(joiner,
             PlainJoinRequest(kManager, kNodeC, kManager, 0, *challenge), 3, 5);
    ASSERT_EQ(request.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(manager_, request.frame, 3, 5), OpenStatus::kAccepted);
    const uint32_t steps = kTimingEchoMaxAgeMs / kSuperframeMs;
    for (uint32_t index = 4; index <= 3 + steps - 1; ++index) {
        ASSERT_TRUE(manager_.engine->ManagerSuperframeStart(
            Sched(index), SuperframeStart(index)));
    }
    EXPECT_EQ(
        Send(manager_, PlainJoinResponse(kNodeC, kManager, 0), 3 + steps - 1, 5)
            .status,
        SealStatus::kSealed);
}

// --- A store that lost its record ---------------------------------------------

// Section 5.1. A store with no record gives no sign of an earlier life
// under the same key. The boot number and the first term then start at
// random places in the lower half of their ranges.
TEST(SecurityEngineRecord, BlankStoreStartsAtRandomPlaces) {
    TestNode node(kManager);
    node.Boot(test::kVectorNetworkKey, 0xFFFFFFFFu, 0xFFFFFFFFu);
    SecurityRecord record;
    ASSERT_TRUE(node.store->Load(record));
    EXPECT_EQ(record.boot_number, 0x007FFFFFu);
    EXPECT_EQ(record.reserved_term, 0u);
    ASSERT_TRUE(
        node.engine->StartTerm(kNetworkId, Sched(0), SuperframeStart(0)));
    EXPECT_EQ(TermOf(node.engine->ClockAt(SuperframeStart(0))),
              (kTermMax >> 1) + 1);
    ASSERT_TRUE(node.store->Load(record));
    EXPECT_EQ(record.reserved_term, (kTermMax >> 1) + 1);

    // A record that is there is kept, whatever the random source gives
    ASSERT_TRUE(node.store->Load(record));
    const SecurityRecord before = record;
    node.Boot(test::kVectorNetworkKey, 0x00000123u, 0x00000456u);
    ASSERT_TRUE(node.store->Load(record));
    EXPECT_EQ(record.boot_number, before.boot_number);
    EXPECT_EQ(record.reserved_term, before.reserved_term);

    // The next term follows the stored one, not the random source
    ASSERT_TRUE(
        node.engine->StartTerm(kNetworkId, Sched(0), SuperframeStart(0)));
    EXPECT_EQ(TermOf(node.engine->ClockAt(SuperframeStart(0))),
              (kTermMax >> 1) + 2);

    // A record of another key keeps its boot number and holds no term:
    // the first network under the new key starts at a random place too
    Key128 other_key = test::kVectorNetworkKey;
    other_key[3] ^= 0x01;
    node.Boot(other_key, 0x00000123u, 0x00000456u);
    ASSERT_TRUE(node.store->Load(record));
    EXPECT_EQ(record.boot_number, before.boot_number);
    EXPECT_EQ(record.reserved_term, 0u);
    ASSERT_TRUE(
        node.engine->StartTerm(kNetworkId, Sched(0), SuperframeStart(0)));
    EXPECT_EQ(TermOf(node.engine->ClockAt(SuperframeStart(0))), 0x00000457u);
}

// Section 5.1. A member whose record holds no term and that takes over the
// network it is in goes on with the next term of that network. Its random
// place is for a network it creates: a term far ahead would make every
// member join again.
TEST_F(SecurityEngineTest, MemberWithoutATermTakesTheNextTermOfItsNetwork) {
    FormNetwork();
    node_a_.Boot(test::kVectorNetworkKey, 0, 0x00033333u);
    ASSERT_EQ(HearBeacon(node_a_, NextSuperframe(3), 3).verdict,
              BeaconVerdict::kFollow);
    Join(node_a_, 3);
    ASSERT_TRUE(node_a_.engine->gate().joined());

    ASSERT_TRUE(
        node_a_.engine->StartTerm(kNetworkId, Sched(4), SuperframeStart(4)));
    EXPECT_EQ(node_a_.engine->gate().seen(), MakeNetTime(2, 0));
    // Another member holds the first beacon of the new manager and
    // switches on the second, with no new join
    Sent first = Send(node_a_, PlainBeacon(kNodeA, kNodeA), 4, 0);
    ASSERT_EQ(first.status, SealStatus::kSealed);
    EXPECT_EQ(HearBeacon(node_b_, first.frame, 4).verdict,
              BeaconVerdict::kHold);

    // The same node, out of every network, creates one at its random place
    node_a_.Boot(test::kVectorNetworkKey, 0, 0x00033333u);
    SecurityRecord record;
    ASSERT_TRUE(node_a_.store->Load(record));
    record.reserved_term = 0;
    ASSERT_TRUE(node_a_.store->Store(record));
    node_a_.Boot(test::kVectorNetworkKey, 0, 0x00033333u);
    ASSERT_TRUE(
        node_a_.engine->StartTerm(0x7777, Sched(0), SuperframeStart(0)));
    EXPECT_EQ(node_a_.engine->gate().seen(), MakeNetTime(0x00033334u, 0));
}

// Section 5.1. Lean: risk_join_challenge_repeats. A node whose record is
// gone does not make the challenges of its first life again, so a recorded
// join of that life is refused.
TEST_F(SecurityEngineTest, BlankStoreWithAUsedKeyRefusesARecordedJoin) {
    // First life of node A: join in superframe 0, recorded
    const std::vector<uint8_t> beacon0 = NextSuperframe(0);
    ASSERT_EQ(HearBeacon(node_a_, beacon0, 0).verdict, BeaconVerdict::kFollow);
    const std::optional<uint32_t> first = node_a_.engine->NewJoinChallenge();
    ASSERT_TRUE(first.has_value());
    Sent request = Send(
        node_a_, PlainJoinRequest(kManager, kNodeA, kManager, 0, *first), 0, 3);
    ASSERT_EQ(request.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(manager_, request.frame, 0, 3), OpenStatus::kAccepted);
    Sent answer = Send(manager_, PlainJoinResponse(kNodeA, kManager, 0), 0, 4);
    ASSERT_EQ(answer.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(node_a_, answer.frame, 0, 4), OpenStatus::kAccepted);

    // Second life: the same address and key, a store with no record. Only
    // the recording is on the air, 100 superframes later.
    TestNode again(kNodeA);
    again.Boot(test::kVectorNetworkKey, 0x00345678u, 0);
    ASSERT_EQ(HearBeacon(again, beacon0, 100).verdict, BeaconVerdict::kFollow);
    const std::optional<uint32_t> second = again.engine->NewJoinChallenge();
    ASSERT_TRUE(second.has_value());
    EXPECT_NE(*second, *first);
    Sent request2 =
        Send(again, PlainJoinRequest(kManager, kNodeA, kManager, 0, *second),
             100, 3);
    ASSERT_EQ(request2.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(again, answer.frame, 100, 4), OpenStatus::kIgnored);
    EXPECT_EQ(again.engine->GetStats().join_other_answers, 1u);
    EXPECT_FALSE(again.engine->gate().joined());
}

// Section 5.1. Lean: risk_manager_term_repeats. A manager whose record is
// gone starts its first term at a random place, so the network times of
// its first life are not made again, and their beacons do not pass for
// the ones of its second life.
TEST(SecurityEngineTerms, BlankStoreManagerDoesNotRepeatItsFirstTerm) {
    TestNode first(kManager);
    first.Boot();
    ASSERT_TRUE(
        first.engine->StartTerm(kNetworkId, Sched(0), SuperframeStart(0)));
    Sent old_beacon = Send(first, PlainBeacon(kManager, kManager), 0, 0);
    ASSERT_EQ(old_beacon.status, SealStatus::kSealed);
    ASSERT_EQ(BeaconNetTime(old_beacon.frame), MakeNetTime(1, 0));

    TestNode second(kManager);
    second.Boot(test::kVectorNetworkKey, 0, 0x00001234u);
    ASSERT_TRUE(
        second.engine->StartTerm(kNetworkId, Sched(0), SuperframeStart(0)));
    Sent new_beacon = Send(second, PlainBeacon(kManager, kManager), 0, 0);
    ASSERT_EQ(new_beacon.status, SealStatus::kSealed);
    EXPECT_EQ(BeaconNetTime(new_beacon.frame), MakeNetTime(0x1235, 0));

    // A member of the second life refuses the beacon of the first
    TestNode member(kNodeA);
    member.Boot();
    ASSERT_EQ(HearBeacon(member, new_beacon.frame, 0).verdict,
              BeaconVerdict::kFollow);
    EXPECT_EQ(HearBeacon(member, old_beacon.frame, 0).verdict,
              BeaconVerdict::kRefuse);
    EXPECT_EQ(member.engine->member().seen, MakeNetTime(0x1235, 0));
}

// --- Beacons behind the node's count -----------------------------------------

// Rule B9. The manager doubles the superframe length and a member misses
// the beacon that says so. The member's count of superframes then runs
// ahead of the network time, and the true beacons are behind it. Each
// counts as a late beacon, so the second one makes the member join again
// and it does not stay deaf to its manager.
TEST_F(SecurityEngineTest, MemberComesBackAfterAMissedLongerSuperframe) {
    FormNetwork();
    EXPECT_EQ(HearTimed(node_a_, NextSuperframe(3), 3, 0),
              BeaconVerdict::kFollow);
    EXPECT_EQ(HearTimed(node_a_, NextSuperframe(4), 4, 0),
              BeaconVerdict::kFollow);

    // From superframe 5 on a superframe has twice the slots. The member
    // misses the first beacon of that length.
    SecurityEngine::Schedule longer = Sched(5);
    longer.total_slots = 2 * kSlots;
    ASSERT_TRUE(
        manager_.engine->ManagerSuperframeStart(longer, SuperframeStart(5)));

    std::vector<BeaconVerdict> verdicts;
    for (uint32_t step = 1; step <= 2; ++step) {
        // The manager's next superframe starts two short ones later
        const uint32_t index = 5 + 2 * step;
        longer.superframe_start_ms = SuperframeStart(index);
        ASSERT_TRUE(manager_.engine->ManagerSuperframeStart(
            longer, SuperframeStart(index)));
        const std::vector<uint8_t> beacon = Beacon(manager_, index);
        ASSERT_EQ(BeaconNetTime(beacon), MakeNetTime(1, 5 + step));
        verdicts.push_back(
            HearTimed(node_a_, beacon, index, 0, 0, 2 * kSuperframeMs));
    }
    EXPECT_EQ(verdicts[0], BeaconVerdict::kRefuse);
    EXPECT_EQ(verdicts[1], BeaconVerdict::kChallenge);
    EXPECT_FALSE(node_a_.engine->gate().joined());
    EXPECT_TRUE(node_a_.engine->gate().tentative());
    EXPECT_EQ(node_a_.engine->GetStats().beacon_late, 2u);
    EXPECT_EQ(node_a_.engine->GetStats().late_beacon_rejoins, 1u);
    EXPECT_EQ(node_a_.CountEvents(SecurityEvent::kBeaconsTooLate), 1u);
}

// Rule B9. One beacon behind the count, heard twice, is one late beacon
TEST_F(SecurityEngineTest, BeaconBehindTheCountHeardTwiceCountsOnce) {
    FormNetwork();
    EXPECT_EQ(HearTimed(node_a_, NextSuperframe(3), 3, 0),
              BeaconVerdict::kFollow);
    // Superframes 4 to 6 pass without a beacon for node A
    const std::vector<uint8_t> beacon4 = NextSuperframe(4);
    NextSuperframe(5);
    NextSuperframe(6);
    // The beacon of superframe 4 in superframe 7, twice: more than one
    // superframe behind the node's count
    EXPECT_EQ(HearTimed(node_a_, beacon4, 7, 0), BeaconVerdict::kRefuse);
    EXPECT_EQ(HearTimed(node_a_, beacon4, 7, 30), BeaconVerdict::kRefuse);
    EXPECT_TRUE(node_a_.engine->gate().joined());
    EXPECT_EQ(node_a_.engine->GetStats().beacon_late, 1u);
    EXPECT_EQ(node_a_.engine->GetStats().late_beacon_rejoins, 0u);
}

// --- End of a term -------------------------------------------------------------

// Rule B2. A member that misses the first beacon of its manager's next
// term follows the second one: its own count of superframes reaches that
// time, so nothing but the term number is new.
TEST_F(SecurityEngineTest, MemberFollowsItsManagerAfterAMissedTermChange) {
    // The manager runs alone up to superframe 4090 of its term
    std::vector<uint8_t> beacon = NextSuperframe(0);
    for (uint32_t index = 1; index <= 4090; ++index) {
        beacon = NextSuperframe(index);
    }
    ASSERT_EQ(BeaconNetTime(beacon), MakeNetTime(1, 4090));
    ASSERT_EQ(HearBeacon(node_a_, beacon, 4090).verdict,
              BeaconVerdict::kFollow);
    Join(node_a_, 4090);
    for (uint32_t index = 4091; index <= 4095; ++index) {
        ASSERT_EQ(HearTimed(node_a_, NextSuperframe(index), index, 0),
                  BeaconVerdict::kFollow);
    }

    // The first beacon of term 2 is missed
    ASSERT_EQ(BeaconNetTime(NextSuperframe(4096)), MakeNetTime(2, 0));
    const std::vector<uint8_t> second = NextSuperframe(4097);
    ASSERT_EQ(BeaconNetTime(second), MakeNetTime(2, 1));
    EXPECT_EQ(HearTimed(node_a_, second, 4097, 0), BeaconVerdict::kFollow);
    EXPECT_TRUE(node_a_.engine->gate().joined());
    EXPECT_EQ(node_a_.engine->gate().seen(), MakeNetTime(2, 1));
    EXPECT_EQ(node_a_.engine->timing().shift_ms, 0);
    Sent data = Send(manager_, PlainData(kNodeA, kManager, 0x61), 4097, 6);
    ASSERT_EQ(data.status, SealStatus::kSealed);
    EXPECT_EQ(Receive(node_a_, data.frame, 4097, 6), OpenStatus::kAccepted);
}

// Rule B2. Only the time its own count reaches is followed this way. A
// beacon of the next term further ahead than that is held, as before.
TEST(NetTimeAcrossTerms, OnlyTheExpectedTimeOfTheOwnManagerIsFollowed) {
    MemberTime member;
    member.network_id = 7;
    member.owner = 0x0A01;
    member.seen = MakeNetTime(1, kSfMax);
    const uint32_t clock = MakeNetTime(1, kSfMax);
    // The node missed one beacon: its count is at the first superframe of
    // the next term
    const uint64_t count = MakeNetTime(2, 0);
    EXPECT_EQ(JudgeBeacon(member, clock, 7, 0x0A01, MakeNetTime(2, 0), count),
              BeaconVerdict::kFollow);
    EXPECT_EQ(JudgeBeacon(member, clock, 7, 0x0A01, MakeNetTime(2, 1), count),
              BeaconVerdict::kFollow);
    EXPECT_EQ(JudgeBeacon(member, clock, 7, 0x0A01, MakeNetTime(2, 2), count),
              BeaconVerdict::kHold);
    // Another manager is never followed on one beacon
    EXPECT_EQ(JudgeBeacon(member, clock, 7, 0x0A02, MakeNetTime(2, 1), count),
              BeaconVerdict::kHold);
    // Without the count, as for a term that starts after a restart of the
    // manager in the middle of the term
    member.seen = MakeNetTime(1, 100);
    EXPECT_EQ(JudgeBeacon(member, MakeNetTime(1, 100), 7, 0x0A01,
                          MakeNetTime(2, 1), MakeNetTime(1, 100)),
              BeaconVerdict::kHold);
}

// --- Sponsor table size ------------------------------------------------------

// Rule B8. After a change of manager every member joins again, many of
// them through one node. The table holds kSponsorChallenges requests at
// once, replaces one whose time is over first, and the oldest after that.
TEST(SponsorTableSize, HoldsASmallNetworkAndReplacesWhatIsOverFirst) {
    ASSERT_EQ(kSponsorChallenges, 8u);
    SponsorTable table;
    SponsorTable::Request request;
    for (uint16_t i = 0; i < kSponsorChallenges; ++i) {
        request.challenge = 100u + i;
        // The third request is the one whose time ends first
        table.Remember(static_cast<AddressType>(0x0B00 + i), request,
                       i == 2 ? 15 : 30, 10);
    }
    for (uint16_t i = 0; i < kSponsorChallenges; ++i) {
        const auto found = table.Find(static_cast<AddressType>(0x0B00 + i), 12);
        ASSERT_TRUE(found.has_value()) << i;
        EXPECT_EQ(found->challenge, 100u + i);
    }
    // One more at time 20: the entry that is over goes, not the oldest
    request.challenge = 200;
    table.Remember(0x0C00, request, 40, 20);
    EXPECT_TRUE(table.Find(0x0B00, 20).has_value());
    EXPECT_FALSE(table.Find(0x0B02, 20).has_value());
    EXPECT_TRUE(table.Find(0x0C00, 20).has_value());
    // And one more with every entry alive: the oldest goes
    request.challenge = 201;
    table.Remember(0x0C01, request, 40, 20);
    EXPECT_FALSE(table.Find(0x0B00, 20).has_value());
    EXPECT_TRUE(table.Find(0x0B01, 20).has_value());
    EXPECT_TRUE(table.Find(0x0C01, 20).has_value());
}

// --- A seal that fails ---------------------------------------------------------

/// Backend whose CMAC fails on request
class FailingBackend final : public ICryptoBackend {
   public:
    CryptoStatus CmacParts(const Aes128Key& key,
                           std::span<const std::span<const uint8_t>> parts,
                           std::span<uint8_t> mac) const override {
        if (fail || cmacs_left == 0) {
            return CryptoStatus::kBackendError;
        }
        if (cmacs_left > 0) {
            --cmacs_left;
        }
        return real_.CmacParts(key, parts, mac);
    }

    CryptoStatus EncryptBlock(const Aes128Key& key, const AesBlock& input,
                              AesBlock& output) const override {
        if (blocks_left == 0) {
            return CryptoStatus::kBackendError;
        }
        if (blocks_left > 0) {
            --blocks_left;
        }
        return real_.EncryptBlock(key, input, output);
    }

    mutable bool fail = false;
    /// CMAC computations that still work, -1 for all
    mutable int cmacs_left = -1;
    /// Keystream blocks that still work, -1 for all
    mutable int blocks_left = -1;

   private:
    PortableCryptoBackend real_;
};

// A final join answer whose tag cannot be made leaves the call with the
// bytes it came with, so it can be queued again
TEST_F(SecurityEngineTest, FinalAnswerIsUnchangedWhenTheTagCannotBeMade) {
    auto backend = std::make_shared<FailingBackend>();
    TestNode sponsor(kManager);
    sponsor.engine =
        std::make_unique<SecurityEngine>(kManager, sponsor.store, backend);
    ASSERT_TRUE(sponsor.engine->Init(test::kVectorNetworkKey));
    sponsor.engine->SetConfigHash(kConfigHash);
    ASSERT_TRUE(
        sponsor.engine->StartTerm(kNetworkId, Sched(0), SuperframeStart(0)));
    Sent beacon = Send(sponsor, PlainBeacon(kManager, kManager), 0, 0);
    ASSERT_EQ(beacon.status, SealStatus::kSealed);
    ASSERT_EQ(HearBeacon(node_a_, beacon.frame, 0).verdict,
              BeaconVerdict::kFollow);
    const std::optional<uint32_t> challenge =
        node_a_.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    Sent request =
        Send(node_a_,
             PlainJoinRequest(kManager, kNodeA, kManager, 0, *challenge), 0, 3);
    ASSERT_EQ(request.status, SealStatus::kSealed);
    ASSERT_EQ(Receive(sponsor, request.frame, 0, 3), OpenStatus::kAccepted);

    const std::vector<uint8_t> plain = PlainJoinResponse(kNodeA, kManager, 0);
    backend->fail = true;
    Sent failed = Send(sponsor, plain, 0, 4);
    EXPECT_EQ(failed.status, SealStatus::kRefused);
    EXPECT_EQ(failed.frame, plain);

    // In a later slot, with the backend working, the same bytes are sealed
    backend->fail = false;
    Sent answer = Send(sponsor, failed.frame, 0, 5);
    ASSERT_EQ(answer.status, SealStatus::kSealed);
    EXPECT_EQ(answer.frame.size(), 25u);
    EXPECT_EQ(Receive(node_a_, answer.frame, 0, 5), OpenStatus::kAccepted);
    EXPECT_TRUE(node_a_.engine->gate().joined());
}

// --- Writes of the record outside the timing path ----------------------------

// Section 5.1. A manager writes its next term some superframes before the
// first use, in a quiet slot. The change of term then needs no write. A
// restart between the write and the use takes the term after it, so no
// network time is ever made twice.
TEST(SecurityEngineTerms, ManagerWritesItsNextTermAhead) {
    TestNode manager(kManager);
    manager.Boot();
    ASSERT_TRUE(
        manager.engine->StartTerm(kNetworkId, Sched(0), SuperframeStart(0)));
    const uint32_t first_ahead = kSfMax - SecurityEngine::kTermAheadSuperframes;
    for (uint32_t index = 1; index < first_ahead; ++index) {
        ASSERT_TRUE(manager.engine->ManagerSuperframeStart(
            Sched(index), SuperframeStart(index)));
    }
    EXPECT_FALSE(manager.engine->HasDeferredWrite(kSlotMs));
    ASSERT_TRUE(manager.engine->ManagerSuperframeStart(
        Sched(first_ahead), SuperframeStart(first_ahead)));
    EXPECT_TRUE(manager.engine->HasDeferredWrite(kSlotMs));

    const uint32_t writes = manager.store->store_count();
    manager.engine->RunDeferredWrites(kSlotMs);
    EXPECT_EQ(manager.store->store_count(), writes + 1);
    EXPECT_FALSE(manager.engine->HasDeferredWrite(kSlotMs));
    SecurityRecord record;
    ASSERT_TRUE(manager.store->Load(record));
    EXPECT_EQ(record.reserved_term, 2u);
    // The manager still sends in term 1
    EXPECT_EQ(manager.engine->gate().seen(), MakeNetTime(1, first_ahead));

    // The change of term writes nothing, also with a store that fails
    manager.store->FailNextWrites(100);
    for (uint32_t index = first_ahead + 1; index <= kSfMax + 1; ++index) {
        ASSERT_TRUE(manager.engine->ManagerSuperframeStart(
            Sched(index), SuperframeStart(index)));
    }
    EXPECT_EQ(manager.engine->gate().seen(), MakeNetTime(2, 0));
    Sent beacon = Send(manager, PlainBeacon(kManager, kManager), kSfMax + 1, 0);
    ASSERT_EQ(beacon.status, SealStatus::kSealed);
    EXPECT_EQ(BeaconNetTime(beacon.frame), MakeNetTime(2, 0));
    manager.store->FailNextWrites(0);

    // A restart takes the term after the reserved one
    manager.Boot();
    ASSERT_TRUE(
        manager.engine->StartTerm(kNetworkId, Sched(0), SuperframeStart(0)));
    EXPECT_EQ(manager.engine->gate().seen(), MakeNetTime(3, 0));
}

// Section 5.1, the restart between the write ahead and the first use
TEST(SecurityEngineTerms, RestartAfterAWriteAheadSkipsTheReservedTerm) {
    TestNode manager(kManager);
    manager.Boot();
    ASSERT_TRUE(
        manager.engine->StartTerm(kNetworkId, Sched(0), SuperframeStart(0)));
    const uint32_t first_ahead = kSfMax - SecurityEngine::kTermAheadSuperframes;
    for (uint32_t index = 1; index <= first_ahead; ++index) {
        ASSERT_TRUE(manager.engine->ManagerSuperframeStart(
            Sched(index), SuperframeStart(index)));
    }
    manager.engine->RunDeferredWrites(kSlotMs);
    manager.Boot();
    ASSERT_TRUE(
        manager.engine->StartTerm(kNetworkId, Sched(0), SuperframeStart(0)));
    EXPECT_EQ(manager.engine->gate().seen(), MakeNetTime(3, 0));
}

// Section 5.1. The boot number of a challenge is written before the
// challenge is used: at the start of discovery for a node that looks for
// a network, and from half the timing budget on for a member that woke
// from a deep sleep. The challenge itself then costs no write.
TEST_F(SecurityEngineTest, BootNumberIsWrittenAheadOfTheChallenge) {
    // A node that starts looking for a network
    TestNode cold(kNodeC);
    cold.Boot();
    const uint32_t cold_writes = cold.store->store_count();
    EXPECT_TRUE(cold.engine->PrepareChallenge());
    EXPECT_EQ(cold.store->store_count(), cold_writes + 1);
    EXPECT_TRUE(cold.engine->PrepareChallenge());
    ASSERT_TRUE(cold.engine->NewJoinChallenge().has_value());
    EXPECT_EQ(cold.store->store_count(), cold_writes + 1);

    // A member after a deep sleep
    FormNetwork();
    const auto snapshot = node_a_.engine->Capture();
    node_a_.Boot();
    ASSERT_TRUE(node_a_.engine->Restore(snapshot, kNetworkId, 0, Sched(2)));
    ASSERT_EQ(HearTimed(node_a_, NextSuperframe(3), 3, 0),
              BeaconVerdict::kFollow);
    const uint32_t writes = node_a_.store->store_count();
    // Little of the budget is used: nothing waits
    EXPECT_FALSE(node_a_.engine->HasDeferredWrite(kSlotMs));
    node_a_.engine->RunDeferredWrites(kSlotMs);
    EXPECT_EQ(node_a_.store->store_count(), writes);
    // Half of it: 25 ms of drift with a slot of 100 ms
    node_a_.engine->AddTimingDrift(25000);
    EXPECT_TRUE(node_a_.engine->HasDeferredWrite(kSlotMs));
    EXPECT_FALSE(node_a_.engine->TimingRenewalDue(kSlotMs));
    node_a_.engine->RunDeferredWrites(kSlotMs);
    EXPECT_EQ(node_a_.store->store_count(), writes + 1);
    EXPECT_FALSE(node_a_.engine->HasDeferredWrite(kSlotMs));
    // The renewal asks without a write
    const auto first = node_a_.engine->NewJoinChallenge();
    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(node_a_.store->store_count(), writes + 1);

    // A boot number gives 255 challenges. With 8 left the next boot number
    // is written ahead, once.
    std::optional<uint32_t> last = first;
    for (int i = 1; i < 247; ++i) {
        EXPECT_FALSE(node_a_.engine->HasDeferredWrite(kSlotMs)) << i;
        last = node_a_.engine->NewJoinChallenge();
        ASSERT_TRUE(last.has_value()) << i;
    }
    EXPECT_EQ(node_a_.store->store_count(), writes + 1);
    EXPECT_TRUE(node_a_.engine->HasDeferredWrite(kSlotMs));
    node_a_.engine->RunDeferredWrites(kSlotMs);
    EXPECT_EQ(node_a_.store->store_count(), writes + 2);
    EXPECT_FALSE(node_a_.engine->HasDeferredWrite(kSlotMs));
    const auto next = node_a_.engine->NewJoinChallenge();
    ASSERT_TRUE(next.has_value());
    EXPECT_EQ(node_a_.store->store_count(), writes + 2);
    // The next boot number, from its first sequence number
    EXPECT_EQ(*next & 0x00FFFFFFu, (*first & 0x00FFFFFFu) + 1);
    EXPECT_EQ(*next >> 24, 0u);
    EXPECT_EQ(*last >> 24, 246u);
}

// Section 5.2: the state a deep sleep keeps is 31 bytes
TEST(SecurityEngineKeys, SnapshotIsThirtyNineBytes) {
    EXPECT_EQ(SecurityEngine::kSnapshotSize, 39u);
}

// --- Encryption --------------------------------------------------------------

/// Bytes of a sealed frame that are encrypted and equal the plain frame
size_t ReadableBytes(const std::vector<uint8_t>& sealed,
                     const std::vector<uint8_t>& plain, size_t first_body) {
    size_t same = 0;
    for (size_t i = 0; i < plain.size(); ++i) {
        const bool encrypted = i < 4 || i >= first_body;
        if (encrypted && sealed[i] == plain[i]) {
            ++same;
        }
    }
    return same;
}

// Every frame type leaves the engine encrypted: the destination, the source
// and the bytes after the size are not those of the plain frame, and the
// receiver gets the plain frame back. Lean: not modelled.
TEST_F(SecurityEngineTest, EveryFrameTypeLeavesEncrypted) {
    FormOldNetwork();
    uint32_t index = 21;
    // DATA, DATA_BROADCAST, DATA_RELIABLE, DATA_GROUP, ACK, ROUTE_TABLE,
    // SLOT_REQUEST, SLOT_ALLOCATION and NM_CLAIM, each with a body of 24
    // bytes that a listener would recognise
    size_t readable = 0;
    size_t encrypted = 0;
    for (const uint8_t type :
         {0x11, 0x12, 0x13, 0x14, 0x21, 0x32, 0x44, 0x45, 0x47}) {
        SCOPED_TRACE(type);
        ++index;
        const std::vector<uint8_t> beacon = NextSuperframe(index);
        ASSERT_EQ(HearBeacon(node_a_, beacon, index).verdict,
                  BeaconVerdict::kFollow);
        std::vector<uint8_t> plain = Header(0xFFFF, kNodeA, type, 24);
        for (uint8_t i = 0; i < 24; ++i) {
            plain.push_back(static_cast<uint8_t>(0xA0 + i));
        }
        Sent sent = Send(node_a_, plain, index, 7);
        ASSERT_EQ(sent.status, SealStatus::kSealed);
        ASSERT_EQ(sent.frame.size(), plain.size() + kTagSize);
        EXPECT_EQ(sent.frame[4], type | 0x88);
        EXPECT_EQ(sent.frame[5], 24 + kTagSize);
        readable += ReadableBytes(sent.frame, plain, 6);
        encrypted += plain.size() - 2;
        // No run of 4 body bytes is on the air
        for (size_t at = 6; at + 4 <= plain.size(); ++at) {
            EXPECT_EQ(std::search(sent.frame.begin(), sent.frame.end(),
                                  plain.begin() + at, plain.begin() + at + 4),
                      sent.frame.end())
                << "body bytes from " << at;
        }
        std::vector<uint8_t> opened;
        ASSERT_EQ(Receive(manager_, sent.frame, index, 7, 10, &opened),
                  OpenStatus::kAccepted);
        EXPECT_EQ(opened, plain);
    }
    // A keystream byte is 0 once in 256 times: of 252 bytes about one
    EXPECT_LE(readable, 6u);
    EXPECT_EQ(encrypted, 9u * 28u);

    // The beacon: everything but type, size and the version byte
    ++index;
    ASSERT_TRUE(manager_.engine->ManagerSuperframeStart(
        Sched(index), SuperframeStart(index)));
    std::vector<uint8_t> beacon_plain = PlainBeacon(kManager, kManager);
    Sent beacon = Send(manager_, beacon_plain, index, 0);
    ASSERT_EQ(beacon.status, SealStatus::kSealed);
    beacon_plain[24] = static_cast<uint8_t>(MakeNetTime(1, index));
    beacon_plain[25] = static_cast<uint8_t>(MakeNetTime(1, index) >> 8);
    EXPECT_EQ(beacon.frame[6], beacon_plain[6]);
    EXPECT_LE(ReadableBytes(beacon.frame, beacon_plain, 7), 2u);
    // Network id and manager address are not on the air
    EXPECT_FALSE(beacon.frame[8] == beacon_plain[8] &&
                 beacon.frame[9] == beacon_plain[9]);
    EXPECT_FALSE(beacon.frame[14] == beacon_plain[14] &&
                 beacon.frame[15] == beacon_plain[15]);

    // The join request and both forms of the join answer
    TestNode joiner(kNodeC);
    joiner.Boot();
    ASSERT_EQ(HearBeacon(joiner, beacon.frame, index).verdict,
              BeaconVerdict::kFollow);
    const std::optional<uint32_t> challenge = joiner.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    const std::vector<uint8_t> request_plain =
        PlainJoinRequest(kManager, kNodeC, kManager, 0, *challenge);
    Sent request = Send(joiner, request_plain, index, 3);
    ASSERT_EQ(request.status, SealStatus::kSealed);
    EXPECT_LE(ReadableBytes(request.frame, request_plain, 6), 1u);
    // The challenge, with the boot number of the joiner, is not readable
    EXPECT_FALSE(std::equal(request_plain.end() - 4, request_plain.end(),
                            request.frame.end() - 8));
    ASSERT_EQ(Receive(manager_, request.frame, index, 3),
              OpenStatus::kAccepted);
    const std::vector<uint8_t> answer_plain =
        PlainJoinResponse(kNodeC, kManager, 0);
    Sent answer = Send(manager_, answer_plain, index, 4);
    ASSERT_EQ(answer.status, SealStatus::kSealed);
    EXPECT_LE(ReadableBytes(answer.frame, answer_plain, 6), 1u);
    std::vector<uint8_t> opened;
    ASSERT_EQ(Receive(joiner, answer.frame, index, 4, 10, &opened),
              OpenStatus::kAccepted);
    EXPECT_EQ(opened, answer_plain);
}

// A relay does not pass ciphertext on. It opens the frame in the slot it
// heard it in and seals the plain frame again in its own slot, so each hop
// has its own bytes on the air and the last node reads the first one's
// frame. Lean: not modelled.
TEST_F(SecurityEngineTest, EachHopHasItsOwnCiphertext) {
    FormNetwork();
    const std::vector<uint8_t> plain = PlainData(kManager, kNodeB, 0x51);
    Sent first = Send(node_b_, plain, 2, 7);
    ASSERT_EQ(first.status, SealStatus::kSealed);
    std::vector<uint8_t> at_relay;
    ASSERT_EQ(Receive(node_a_, first.frame, 2, 7, 10, &at_relay),
              OpenStatus::kAccepted);
    ASSERT_EQ(at_relay, plain);
    Sent second = Send(node_a_, at_relay, 2, 8);
    ASSERT_EQ(second.status, SealStatus::kSealed);
    ASSERT_EQ(second.frame.size(), first.frame.size());
    size_t same = 0;
    for (size_t i = 0; i < first.frame.size(); ++i) {
        if (i != 4 && i != 5 && first.frame[i] == second.frame[i]) {
            ++same;
        }
    }
    EXPECT_LE(same, 1u);
    // The frame of the first hop does not pass on the second hop
    EXPECT_EQ(Receive(manager_, first.frame, 2, 8), OpenStatus::kAuthFailed);
    std::vector<uint8_t> at_manager;
    ASSERT_EQ(Receive(manager_, second.frame, 2, 8, 10, &at_manager),
              OpenStatus::kAccepted);
    EXPECT_EQ(at_manager, plain);
}

// Two nodes that send different frames in one slot of one superframe use
// two keystreams, although their contexts are the same: the XOR of the two
// frames on the air is not the XOR of the two plain frames. Lean: not
// modelled.
TEST_F(SecurityEngineTest, TwoSendersInOneSlotUseTwoKeystreams) {
    FormNetwork();
    const std::vector<uint8_t> plain_a = PlainData(0xFFFF, kNodeA, 0x10);
    const std::vector<uint8_t> plain_b = PlainData(0xFFFF, kNodeB, 0x20);
    Sent from_a = Send(node_a_, plain_a, 2, 9, 2);
    Sent from_b = Send(node_b_, plain_b, 2, 9, 50);
    ASSERT_EQ(from_a.status, SealStatus::kSealed);
    ASSERT_EQ(from_b.status, SealStatus::kSealed);
    ASSERT_EQ(from_a.frame.size(), from_b.frame.size());
    size_t same = 0;
    size_t compared = 0;
    for (size_t i = 0; i < plain_a.size(); ++i) {
        if (i == 4 || i == 5) {
            continue;
        }
        ++compared;
        if ((from_a.frame[i] ^ from_b.frame[i]) == (plain_a[i] ^ plain_b[i])) {
            ++same;
        }
    }
    EXPECT_GT(compared, 10u);
    EXPECT_LE(same, 1u);
    EXPECT_EQ(Receive(manager_, from_a.frame, 2, 9, 2), OpenStatus::kAccepted);
    EXPECT_EQ(Receive(manager_, from_b.frame, 2, 9, 50), OpenStatus::kAccepted);
}

// The same payload in two slots and in two superframes gives other bytes
// on the air each time. Lean: not modelled.
TEST_F(SecurityEngineTest, SamePayloadInTwoSlotsGivesOtherCiphertext) {
    FormNetwork();
    const std::vector<uint8_t> plain = PlainData(kManager, kNodeA, 0x33);
    Sent first = Send(node_a_, plain, 2, 7);
    Sent second = Send(node_a_, plain, 2, 8);
    const std::vector<uint8_t> beacon = NextSuperframe(3);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 3).verdict, BeaconVerdict::kFollow);
    Sent third = Send(node_a_, plain, 3, 7);
    ASSERT_EQ(first.status, SealStatus::kSealed);
    ASSERT_EQ(second.status, SealStatus::kSealed);
    ASSERT_EQ(third.status, SealStatus::kSealed);
    const auto same_bytes = [](const std::vector<uint8_t>& a,
                               const std::vector<uint8_t>& b) {
        size_t same = 0;
        for (size_t i = 0; i < a.size(); ++i) {
            if (i != 4 && i != 5 && a[i] == b[i]) {
                ++same;
            }
        }
        return same;
    };
    EXPECT_LE(same_bytes(first.frame, second.frame), 1u);
    EXPECT_LE(same_bytes(first.frame, third.frame), 1u);
    EXPECT_LE(same_bytes(second.frame, third.frame), 1u);
}

// A flip of any bit of a frame on the air is refused, and what the failed
// frame decrypted to is not left in the buffer. Lean: not modelled.
TEST_F(SecurityEngineTest, FlippedBitIsRefusedAndNothingDecryptedIsLeft) {
    FormNetwork();
    const std::vector<uint8_t> plain = PlainData(kManager, kNodeA, 0x44);
    Sent sent = Send(node_a_, plain, 2, 7);
    ASSERT_EQ(sent.status, SealStatus::kSealed);
    for (size_t bit = 0; bit < sent.frame.size() * 8; ++bit) {
        std::vector<uint8_t> flipped = sent.frame;
        flipped[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
        manager_.engine->StartSlot();
        const OpenStatus status = manager_.engine->Open(
            flipped, At(2, 7) + kAirtimeMs, kAirtimeMs, kCap);
        ASSERT_NE(status, OpenStatus::kAccepted) << "bit " << bit;
        if (status != OpenStatus::kAuthFailed) {
            // Type or size: refused before any key operation
            EXPECT_TRUE(bit / 8 == 4 || bit / 8 == 5) << "bit " << bit;
            continue;
        }
        ASSERT_EQ(flipped.size(), sent.frame.size());
        // Destination, source and body are zero, in no case the plain bytes
        for (size_t i = 0; i < flipped.size() - kTagSize; ++i) {
            if (i != 4 && i != 5) {
                ASSERT_EQ(flipped[i], 0) << "bit " << bit << " byte " << i;
            }
        }
    }
    // A beacon that fails leaves nothing either
    std::vector<uint8_t> beacon = NextSuperframe(3);
    beacon[20] ^= 0x10;
    node_a_.engine->StartSlot();
    ASSERT_EQ(
        node_a_.engine->Open(beacon, At(3, 0) + kAirtimeMs, kAirtimeMs, kCap),
        OpenStatus::kAuthFailed);
    for (size_t i = 7; i < beacon.size() - kBeaconTagSize; ++i) {
        ASSERT_EQ(beacon[i], 0) << "byte " << i;
    }
    // The frame itself still passes
    EXPECT_EQ(Receive(manager_, sent.frame, 2, 7), OpenStatus::kAccepted);
}

// A frame with a tag and without the encryption bit, as firmware that only
// tags sends it, is refused by its type byte without a key operation, also
// when its tag is the right one for its bytes. Lean: not modelled.
TEST_F(SecurityEngineTest, TagOnlyLayoutIsRefusedByItsTypeByte) {
    FormNetwork();
    const std::vector<uint8_t> plain = PlainData(kManager, kNodeA, 0x55);
    // The frame with the tag bit only and a tag over exactly these bytes
    std::vector<uint8_t> tag_only = plain;
    tag_only[4] |= 0x80;
    tag_only[5] = static_cast<uint8_t>(tag_only[5] + kTagSize);
    std::array<uint8_t, kTagSize> tag{};
    ASSERT_TRUE(TestTagger().ComputeTag(FrameContext(MakeNetTime(1, 2), 7),
                                        tag_only, {}, tag));
    tag_only.insert(tag_only.end(), tag.begin(), tag.end());
    const uint32_t calls = FrameTagger::TotalCmacCalls();
    const uint32_t malformed = manager_.engine->GetStats().rx_malformed;
    EXPECT_EQ(Receive(manager_, tag_only, 2, 7), OpenStatus::kMalformed);
    EXPECT_EQ(FrameTagger::TotalCmacCalls(), calls);
    EXPECT_EQ(manager_.engine->GetStats().rx_malformed, malformed + 1);

    // A sealed frame whose encryption bit is cleared on the air
    Sent sent = Send(node_a_, plain, 2, 7);
    ASSERT_EQ(sent.status, SealStatus::kSealed);
    std::vector<uint8_t> cleared = sent.frame;
    cleared[4] = static_cast<uint8_t>(cleared[4] & ~0x08);
    const uint32_t calls_sealed = FrameTagger::TotalCmacCalls();
    EXPECT_EQ(Receive(manager_, cleared, 2, 7), OpenStatus::kMalformed);
    EXPECT_EQ(FrameTagger::TotalCmacCalls(), calls_sealed);
    // A plain frame with the encryption bit set is a plain frame of no type
    std::vector<uint8_t> odd = plain;
    odd[4] |= 0x08;
    EXPECT_EQ(Receive(manager_, odd, 2, 7), OpenStatus::kPlain);
    EXPECT_EQ(Send(node_a_, odd, 2, 8).status, SealStatus::kDropped);
}

// A frame that cannot be encrypted is not sent with its tag and a readable
// body: the call fails and gives the bytes back as they came. Lean: not
// modelled.
TEST_F(SecurityEngineTest, FrameThatCannotBeEncryptedIsNotSent) {
    auto backend = std::make_shared<FailingBackend>();
    TestNode sender(kManager);
    sender.engine =
        std::make_unique<SecurityEngine>(kManager, sender.store, backend);
    ASSERT_TRUE(sender.engine->Init(test::kVectorNetworkKey));
    sender.engine->SetConfigHash(kConfigHash);
    ASSERT_TRUE(
        sender.engine->StartTerm(kNetworkId, Sched(0), SuperframeStart(0)));

    // The beacon: the tag is made, the seed of the keystream is not
    const std::vector<uint8_t> beacon_plain = PlainBeacon(kManager, kManager);
    backend->cmacs_left = 1;
    Sent beacon = Send(sender, beacon_plain, 0, 0);
    EXPECT_EQ(beacon.status, SealStatus::kRefused);
    ASSERT_EQ(beacon.frame.size(), beacon_plain.size());
    EXPECT_EQ(beacon.frame[4], 0x41);
    EXPECT_EQ(beacon.frame[5], beacon_plain[5]);
    // The seed is made, the second block of the keystream is not
    backend->cmacs_left = -1;
    backend->blocks_left = 1;
    Sent beacon2 = Send(sender, beacon_plain, 0, 0, 12);
    EXPECT_EQ(beacon2.status, SealStatus::kRefused);
    ASSERT_EQ(beacon2.frame.size(), beacon_plain.size());
    EXPECT_EQ(beacon2.frame[4], 0x41);
    EXPECT_TRUE(std::equal(beacon_plain.begin(), beacon_plain.begin() + 24,
                           beacon2.frame.begin()));
    backend->blocks_left = -1;
    Sent beacon3 = Send(sender, beacon_plain, 0, 0, 14);
    ASSERT_EQ(beacon3.status, SealStatus::kSealed);

    // A data frame, with the seed failing and with the keystream failing
    const std::vector<uint8_t> plain = PlainData(kNodeA, kManager, 0x66);
    backend->cmacs_left = 1;
    Sent no_seed = Send(sender, plain, 0, 7);
    EXPECT_EQ(no_seed.status, SealStatus::kRefused);
    EXPECT_EQ(no_seed.frame, plain);
    backend->cmacs_left = -1;
    backend->blocks_left = 0;
    Sent no_stream = Send(sender, plain, 0, 8);
    EXPECT_EQ(no_stream.status, SealStatus::kRefused);
    EXPECT_EQ(no_stream.frame, plain);
    backend->blocks_left = -1;
    Sent sent = Send(sender, plain, 0, 9);
    ASSERT_EQ(sent.status, SealStatus::kSealed);
    EXPECT_NE(std::vector<uint8_t>(sent.frame.begin(), sent.frame.begin() + 4),
              std::vector<uint8_t>(plain.begin(), plain.begin() + 4));

    // On the way in a frame that cannot be decrypted is not accepted
    backend->blocks_left = 0;
    std::vector<uint8_t> own = sent.frame;
    TestNode receiver(kNodeA);
    receiver.engine =
        std::make_unique<SecurityEngine>(kNodeA, receiver.store, backend);
    backend->blocks_left = -1;
    ASSERT_TRUE(receiver.engine->Init(test::kVectorNetworkKey));
    receiver.engine->SetConfigHash(kConfigHash);
    backend->blocks_left = 0;
    EXPECT_EQ(Receive(receiver, beacon3.frame, 0, 0, 14),
              OpenStatus::kAuthFailed);
    backend->blocks_left = -1;
    EXPECT_EQ(Receive(receiver, beacon3.frame, 0, 0, 14),
              OpenStatus::kAccepted);
}

// A node that has no schedule reads a beacon with the key alone, and a node
// with another key reads nothing of it. Lean: not modelled.
TEST_F(SecurityEngineTest, BeaconIsReadWithTheKeyAlone) {
    const std::vector<uint8_t> beacon = NextSuperframe(0);
    TestNode fresh(kNodeC);
    fresh.Boot();
    std::vector<uint8_t> opened;
    ASSERT_EQ(Receive(fresh, beacon, 0, 0, 10, &opened), OpenStatus::kAccepted);
    EXPECT_EQ(opened, PlainBeacon(kManager, kManager, MakeNetTime(1, 0)));

    Key128 other_key = test::kVectorNetworkKey;
    other_key[5] ^= 0x01;
    TestNode stranger(kNodeC);
    stranger.Boot(other_key);
    std::vector<uint8_t> copy = beacon;
    stranger.engine->StartSlot();
    EXPECT_EQ(
        stranger.engine->Open(copy, At(0, 0) + kAirtimeMs, kAirtimeMs, kCap),
        OpenStatus::kAuthFailed);
    for (size_t i = 7; i < copy.size() - kBeaconTagSize; ++i) {
        ASSERT_EQ(copy[i], 0) << "byte " << i;
    }
}

// Rules E3 and R3: last hops of join answers use the checks of their slot.
// A node with an open challenge decrypts each one it hears, so the cap is
// what bounds that work. Lean: not modelled.
TEST_F(SecurityEngineTest, JoinAnswersOverTheCheckCapAreNotDecrypted) {
    const std::vector<uint8_t> beacon = NextSuperframe(0);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 0).verdict, BeaconVerdict::kFollow);
    const std::optional<uint32_t> challenge =
        node_a_.engine->NewJoinChallenge();
    ASSERT_TRUE(challenge.has_value());
    Sent request =
        Send(node_a_,
             PlainJoinRequest(kManager, kNodeA, kManager, 0, *challenge), 0, 3);
    ASSERT_EQ(Receive(manager_, request.frame, 0, 3), OpenStatus::kAccepted);
    Sent answer = Send(manager_, PlainJoinResponse(kNodeA, kManager, 0), 0, 4);
    ASSERT_EQ(answer.status, SealStatus::kSealed);
    ASSERT_EQ(answer.frame.size(), 25u);

    // In one slot: as many frames of the shape of a last hop as the slot
    // has checks, then the true answer
    node_a_.engine->StartSlot();
    for (uint8_t i = 0; i < kCap; ++i) {
        std::vector<uint8_t> forged(25, static_cast<uint8_t>(0x40 + i));
        forged[4] = answer.frame[4];
        forged[5] = answer.frame[5];
        ASSERT_EQ(node_a_.engine->Open(forged, At(0, 4) + kAirtimeMs,
                                       kAirtimeMs, kCap),
                  OpenStatus::kIgnored);
    }
    const uint32_t calls = FrameTagger::TotalCmacCalls();
    std::vector<uint8_t> copy = answer.frame;
    EXPECT_EQ(
        node_a_.engine->Open(copy, At(0, 4) + kAirtimeMs, kAirtimeMs, kCap),
        OpenStatus::kCheckCap);
    EXPECT_EQ(FrameTagger::TotalCmacCalls(), calls);
    EXPECT_EQ(copy, answer.frame);
    EXPECT_FALSE(node_a_.engine->gate().joined());
    const SecurityStats stats = node_a_.engine->GetStats();
    EXPECT_EQ(stats.rx_check_cap, 1u);
    EXPECT_EQ(stats.rx_auth_failed, 0u);
    EXPECT_EQ(stats.join_other_answers, kCap);

    // The answer is taken in a slot that has checks left
    EXPECT_EQ(Receive(node_a_, answer.frame, 0, 4), OpenStatus::kAccepted);
}

// Rule E3: join answers that do not verify are no failed checks. After 64
// of them under one open challenge the node says so once, and counts from
// zero under the next challenge. Lean: not modelled.
TEST_F(SecurityEngineTest, ManyUnverifiedJoinAnswersAreReportedOnce) {
    const std::vector<uint8_t> beacon = NextSuperframe(0);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 0).verdict, BeaconVerdict::kFollow);
    ASSERT_TRUE(node_a_.engine->NewJoinChallenge().has_value());
    const auto offer = [&](uint32_t count) {
        for (uint32_t i = 0; i < count; ++i) {
            std::vector<uint8_t> forged(25, static_cast<uint8_t>(i * 7 + 1));
            forged[4] = 0xCB;
            forged[5] = 19;
            forged[24] = static_cast<uint8_t>(i >> 8);
            ASSERT_EQ(Receive(node_a_, forged, 0, 4), OpenStatus::kIgnored);
        }
    };
    offer(kJoinAnswersNotVerifiedNotice - 1);
    EXPECT_EQ(node_a_.CountEvents(SecurityEvent::kJoinAnswersNotVerified), 0u);
    offer(1);
    ASSERT_EQ(node_a_.CountEvents(SecurityEvent::kJoinAnswersNotVerified), 1u);
    EXPECT_EQ(node_a_.events.back().second, kJoinAnswersNotVerifiedNotice);
    offer(300);
    EXPECT_EQ(node_a_.CountEvents(SecurityEvent::kJoinAnswersNotVerified), 1u);
    const SecurityStats stats = node_a_.engine->GetStats();
    EXPECT_EQ(stats.join_other_answers, 300u + kJoinAnswersNotVerifiedNotice);
    EXPECT_EQ(stats.rx_auth_failed, 0u);
    EXPECT_EQ(stats.fail_count, 0u);

    // Under a new challenge the count starts again
    ASSERT_TRUE(node_a_.engine->NewJoinChallenge().has_value());
    offer(kJoinAnswersNotVerifiedNotice - 1);
    EXPECT_EQ(node_a_.CountEvents(SecurityEvent::kJoinAnswersNotVerified), 1u);
    offer(1);
    EXPECT_EQ(node_a_.CountEvents(SecurityEvent::kJoinAnswersNotVerified), 2u);
}

// A plain type with bit 3 set has no protected form: sealing it would give
// the type byte of another type. Lean: not modelled.
TEST_F(SecurityEngineTest, PlainTypeWithBitThreeIsNotSealed) {
    FormNetwork();
    for (const uint8_t type : {0x19, 0x1A, 0x28, 0x3A, 0x49, 0x4F}) {
        std::vector<uint8_t> frame = PlainData(kManager, kNodeA);
        frame[4] = type;
        const std::vector<uint8_t> before = frame;
        node_a_.engine->StartSlot();
        EXPECT_EQ(node_a_.engine->Seal(frame, At(5, 7), kAirtimeMs),
                  SealStatus::kDropped)
            << "type " << static_cast<int>(type);
        EXPECT_EQ(frame, before);
    }
}

// Rule B5: one beacon per network time and owner, for the manager the node
// follows and for four other managers whose beacons it holds.
// Lean: Rules.risk_two_marks_three_owners_forward_twice (the trace),
// Rules.safe_forward_one_mark_per_owner.
TEST_F(SecurityEngineTest, HeldBeaconsOfSeveralManagersAreForwardedOnce) {
    FormOldNetwork();
    const uint32_t time = MakeNetTime(2, 0);
    const uint16_t manager_2 = kNodeB;
    const uint16_t manager_3 = kNodeC;
    const auto forward = [&](uint16_t owner, uint32_t net_time, uint16_t slot) {
        return Send(node_a_, PlainBeacon(kNodeA, owner, net_time), 21, slot)
            .status;
    };
    // The node follows manager 1. A beacon of manager 2 at time T is
    // forwarded, then one of manager 3.
    EXPECT_EQ(forward(manager_2, time, 1), SealStatus::kSealed);
    EXPECT_EQ(forward(manager_3, time + 7, 2), SealStatus::kSealed);
    // The beacon of manager 2 at time T again is not sent
    EXPECT_EQ(forward(manager_2, time, 3), SealStatus::kDropped);
    EXPECT_EQ(forward(manager_3, time + 7, 4), SealStatus::kDropped);

    // Four other managers have a mark each
    const uint16_t manager_4 = 0x0B04;
    const uint16_t manager_5 = 0x0B05;
    EXPECT_EQ(forward(manager_4, time, 5), SealStatus::kSealed);
    EXPECT_EQ(forward(manager_5, time, 6), SealStatus::kSealed);
    for (const uint16_t owner : {manager_2, manager_4, manager_5}) {
        EXPECT_EQ(forward(owner, time, 7), SealStatus::kDropped)
            << "owner " << owner;
        EXPECT_EQ(forward(owner, time + 1, 8), SealStatus::kSealed)
            << "owner " << owner;
        EXPECT_EQ(forward(owner, time + 1, 9), SealStatus::kDropped)
            << "owner " << owner;
    }

    // The mark of the followed manager stays when more managers come by
    // than the table holds
    const std::vector<uint8_t> beacon = NextSuperframe(22);
    ASSERT_EQ(HearBeacon(node_a_, beacon, 22).verdict, BeaconVerdict::kFollow);
    const uint32_t own_time = MakeNetTime(1, 22);
    ASSERT_EQ(
        Send(node_a_, PlainBeacon(kNodeA, kManager, own_time), 22, 1).status,
        SealStatus::kSealed);
    for (uint16_t i = 0; i < 12; ++i) {
        EXPECT_EQ(
            Send(node_a_,
                 PlainBeacon(kNodeA, static_cast<uint16_t>(0x0C00 + i), time),
                 22, static_cast<uint16_t>(2 + i))
                .status,
            SealStatus::kSealed);
    }
    EXPECT_EQ(node_a_.engine->beacon_fwd_high(), own_time);
    EXPECT_EQ(
        Send(node_a_, PlainBeacon(kNodeA, kManager, own_time), 22, 20).status,
        SealStatus::kDropped);
}

// Rule B5 at network time 0. No manager opens that time, since a term is 1
// or above, and the mark does not rest on that: it says by a flag that a
// beacon was sent. Lean: Rules.risk_forward_mark_time_zero.
TEST_F(SecurityEngineTest, BeaconOfNetworkTimeZeroIsForwardedOnce) {
    FormOldNetwork();
    const uint16_t other = 0x0B07;
    EXPECT_EQ(Send(node_a_, PlainBeacon(kNodeA, other, 0), 21, 1).status,
              SealStatus::kSealed);
    EXPECT_EQ(Send(node_a_, PlainBeacon(kNodeA, other, 0), 21, 2).status,
              SealStatus::kDropped);
    EXPECT_EQ(Send(node_a_, PlainBeacon(kNodeA, other, 1), 21, 3).status,
              SealStatus::kSealed);
    // A manager starts at term 1 or above
    EXPECT_GE(TermOf(manager_.engine->ClockAt(SuperframeStart(21))), 1u);
}

}  // namespace
}  // namespace security
}  // namespace loramesher

#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE
