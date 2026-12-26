// libFuzzer harness for the top-level receive path of the LoRaMesher mesh
// protocol: raw frame bytes -> BaseMessage::CreateFromSerialized ->
// NetworkService::ProcessReceivedMessage, with the mock RTOS in virtual time.
//
// Input format (stateful): byte 0 selects the protocol state of the victim
// (discovery, joining, member, manager, fault recovery, election). The rest
// is a list of records  [op][len][len bytes]:
//   op & 7 == 0..3 : radio frame of len bytes
//   op & 7 == 4    : advance the clock by len*16 ms and run the timers
//   op & 7 == 5    : superframe start
//   op & 7 == 6    : state timeout handler of the current state
//   op & 7 == 7    : application sends (SendData / SendReliable / SendBroadcast)
// With -DSINGLE_FRAME the whole rest of the input is one frame.
//
// Every frame the node queues for transmission is serialised, as the radio
// task would do, so that the send serialisers run on state built from fuzzed
// input.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "os/os_port.hpp"
#include "os/rtos_mock.hpp"
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"
#include "types/storage/resume_snapshot_codec.hpp"
#include "types/storage/snapshot_codec.hpp"
#include "utils/logger.hpp"

#include "types/configurations/slot_config.hpp"
using namespace loramesher;
using namespace loramesher::protocols;
using namespace loramesher::protocols::lora_mesh;
using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
using State = INetworkService::ProtocolState;

static constexpr AddressType kVictim = 0x1001;
static constexpr AddressType kManager = 0x2000;
static constexpr uint16_t kNetId = 0xABCD;

static os::RTOSMock* g_mock = nullptr;

struct Victim {
    std::shared_ptr<MessageQueueService> mq;
    std::shared_ptr<SuperframeService> sf;
    std::unique_ptr<NetworkService> svc;
    uint32_t delivered = 0;

    explicit Victim(uint8_t mode) {
        mq = std::make_shared<MessageQueueService>(10);
        sf = std::make_shared<SuperframeService>();
        svc = std::make_unique<NetworkService>(kVictim, mq, sf, nullptr);
        INetworkService::NetworkConfig cfg;
        cfg.node_address = kVictim;
        cfg.max_hops = 5;
        cfg.max_packet_size = 255;
        cfg.slots.default_data_slots = 2;
        cfg.slots.max_network_nodes = (mode & 0x80) ? 4 : 20;
        max_nodes = cfg.slots.max_network_nodes;
        if (!svc->Configure(cfg))
            abort();
        svc->SetDataReceivedCallback(
            [this](AddressType, const std::vector<uint8_t>&) { delivered++; });
#ifdef RESTORE
        (void)mode;
        return;  // the blob decides the state
#endif
        switch (mode % 6) {
            case 0:  // discovery
                svc->StartDiscovery(5000);
                break;
            case 1:  // joining: heard a beacon of the manager
                svc->StartDiscovery(5000);
                Feed(Beacon());
                break;
            case 2:  // member: beacon then an accepted join response
                svc->StartDiscovery(5000);
                Feed(Beacon());
                Feed(Accept());
                break;
            case 3:  // manager
                sf->StartSuperframe();
                if (!svc->CreateNetwork())
                    abort();
                break;
            case 4:  // fault recovery with a pending election
                svc->StartDiscovery(5000);
                Feed(Beacon());
                Feed(Accept());
                svc->SetState(State::FAULT_RECOVERY);
                svc->StartElectionBackoff();
                break;
            case 5:  // election
                svc->StartDiscovery(5000);
                Feed(Beacon());
                Feed(Accept());
                svc->SetState(State::NM_ELECTION);
                break;
        }
        Drain();
    }

    static BaseMessage Beacon() {
        auto b = SyncBeaconMessage::CreateOriginal(0xFFFF, kManager, kNetId, 20,
                                                   1000, kManager, 0, 3, 2);
        if (!b)
            abort();
        return b->ToBaseMessage();
    }

    static BaseMessage Accept() {
        auto r = JoinResponseMessage::Create(
            kVictim, kManager, kNetId, 2,
            JoinResponseHeader::ResponseStatus::ACCEPTED, {}, 0, 0, 1);
        if (!r)
            abort();
        return r->ToBaseMessage();
    }

    void Feed(const BaseMessage& m) {
        svc->ProcessReceivedMessage(m, GetRTOS().getTickCount(), -80.0f, 7.0f);
    }

    // Serialise and drop everything queued for transmission. Returns the
    // number of frames and adds their bytes to *bytes.
    size_t Drain(size_t* bytes = nullptr) {
        size_t frames = 0;
        static const SlotType kTypes[] = {SlotType::TX,
                                          SlotType::RX,
                                          SlotType::SLEEP,
                                          SlotType::DISCOVERY_RX,
                                          SlotType::DISCOVERY_TX,
                                          SlotType::CONTROL_RX,
                                          SlotType::CONTROL_TX,
                                          SlotType::SYNC_BEACON_TX,
                                          SlotType::SYNC_BEACON_RX};
        for (SlotType t : kTypes) {
            while (auto m = mq->ExtractMessageOfType(t)) {
                BaseMessage frame = m->ToBaseMessage();
                frame.InvokePreSendCallback();
                auto s = frame.Serialize();
                if (!s) {
                    fprintf(stderr,
                            "INVARIANT VIOLATED: queued frame does not "
                            "serialise\n");
                    abort();
                }
                if (s->size() > 255) {
                    fprintf(stderr,
                            "INVARIANT VIOLATED: queued frame of %zu bytes\n",
                            s->size());
                    abort();
                }
                if (bytes)
                    *bytes += s->size();
                frames++;
                if (frames > 10000)
                    abort();
            }
        }
        return frames;
    }

    // Internal invariants, checked after every step through the public API.
    //  I1 slot table holds at most kMaxSuperframeSlots entries
    //  I2 every slot number is below the superframe length, the numbers are
    //     strictly increasing and every type is a defined SlotType
    //  I3 routing table size <= max_network_nodes
    //  I4 every transmit queue holds at most its configured maximum
    //  I5 the protocol state is a defined enumerator
    //  I6 own control slot index is 0xFF or below max_network_nodes
    //  I7 pending reliable messages <= ReliableDelivery::kMaxPending (8)
    //  I8 slot duration is not 0 once a superframe is configured
    void CheckInvariants(const char* after) {
        // LM_FUZZ_SKIP="I2 I6" keeps fuzzing past invariants already reported.
        static const char* skip = getenv("LM_FUZZ_SKIP");
        auto fail = [&](const char* what, long a, long b) {
            if (skip && strstr(skip, std::string(what, 2).c_str()))
                return;
            fprintf(stderr, "INVARIANT VIOLATED after %s: %s (%ld vs %ld)\n",
                    after, what, a, b);
            abort();
        };
        auto table = svc->GetSlotTable();
        if (table.size() > loramesher::kMaxSuperframeSlots)
            fail("I1 slot table size above the cap", table.size(),
                 loramesher::kMaxSuperframeSlots);
        uint16_t total = sf->GetTotalSlots();
        long prev = -1;
        for (const auto& s : table) {
            auto t = static_cast<uint8_t>(s.type);
            if (t < 1 || t > 9)
                fail("I2 undefined slot type", t, 9);
            if (s.slot_number >= total)
                fail("I2 slot number outside the superframe", s.slot_number,
                     total);
            if (static_cast<long>(s.slot_number) <= prev)
                fail("I2 slot numbers not increasing", s.slot_number, prev);
            prev = s.slot_number;
        }
        size_t nodes = svc->GetNetworkSize();
        if (nodes > max_nodes)
            fail("I3 routing table above max_network_nodes", nodes, max_nodes);
        static const SlotType kTypes[] = {SlotType::TX,
                                          SlotType::RX,
                                          SlotType::SLEEP,
                                          SlotType::DISCOVERY_RX,
                                          SlotType::DISCOVERY_TX,
                                          SlotType::CONTROL_RX,
                                          SlotType::CONTROL_TX,
                                          SlotType::SYNC_BEACON_TX,
                                          SlotType::SYNC_BEACON_RX};
        for (SlotType t : kTypes)
            if (mq->GetQueueSize(t) > mq->GetMaxQueueSize())
                fail("I4 queue above its maximum", mq->GetQueueSize(t),
                     mq->GetMaxQueueSize());
        auto st = static_cast<int>(svc->GetState());
        if (st < 0 || st > static_cast<int>(State::NM_ELECTION))
            fail("I5 undefined protocol state", st, 0);
        uint8_t idx = svc->GetMyControlSlotIndex();
        if (idx != 0xFF && idx >= max_nodes)
            fail("I6 own control slot index", idx, max_nodes);
        if (svc->GetReliablePendingCount() > 8)
            fail("I7 pending reliable messages", svc->GetReliablePendingCount(),
                 8);
        if (sf->GetSlotDuration() == 0)
            fail("I8 slot duration 0", 0, 0);
    }

    size_t max_nodes = 0;

    void Timeout() {
        switch (svc->GetState()) {
            case State::DISCOVERY:
                svc->PerformDiscovery(5000);
                break;
            case State::JOINING:
                svc->PerformJoining(5000);
                break;
            case State::FAULT_RECOVERY:
                svc->CheckElectionBackoff();
                break;
            case State::NM_ELECTION:
                svc->PerformNMElection();
                break;
            default:
                break;
        }
    }
};

extern "C" int LLVMFuzzerInitialize(int*, char***) {
    g_mock = dynamic_cast<os::RTOSMock*>(&GetRTOS());
    if (!g_mock)
        abort();
    g_mock->SeedRandom(42);
    g_mock->setTimeMode(os::RTOSMock::TimeMode::kVirtualTime);
    const char* e = getenv("LM_FUZZ_LOG");
    LOG.SetLogLevel(e && e[0] == 'd' ? LogLevel::kDebug : LogLevel::kError);
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > 8192)
        return 0;
    g_mock->SeedRandom(42);
    // Every input starts at the same tick, whatever ran before it.
    g_mock->ResetNodeClocks();
    GetRTOS().ContinueTickCountFrom(1000);
    Victim v(data[0]);
    size_t pos = 1;
#ifdef RESTORE
    // Persisted-state path, as LoRaMeshProtocol::RestoreState() does it:
    // decode the blob, apply it, resume or start, then let the node run.
    // Bit 0 of byte 0: recompute the CRC, so that the content checks are
    // reached (a blob from older or faulty firmware, or a corrupted one that
    // still passes the CRC by chance). Bit 1: the persistent clock went
    // backwards. Bits 2-3: how long the node slept.
    {
        std::vector<uint8_t> blob(data + 1, data + size);
        if ((data[0] & 1) && blob.size() >= 4) {
            uint32_t crc = storage::SnapshotCodec::Crc32(
                std::span<const uint8_t>(blob.data(), blob.size() - 4));
            for (int i = 0; i < 4; i++)
                blob[blob.size() - 4 + i] =
                    static_cast<uint8_t>(crc >> (8 * i));
        }
        std::span<const uint8_t> view(blob.data(), blob.size());
        bool applied = false;
        if (storage::ResumeSnapshotCodec::HasMagic(view)) {
            auto resume = storage::ResumeSnapshotCodec::Decode(view);
            if (resume) {
                static const uint32_t kSlept[] = {0, 1000, 600000, 0xFFFFFF00u};
                GetRTOS().ContinueTickCountFrom(resume->timing.tick_at_save_ms +
                                                kSlept[(data[0] >> 2) & 3]);
                if (!v.svc->IsResumeSnapshotUsable(*resume)) {
                    // Refused as a whole: cold start
                } else if (v.svc->ApplyResumeSnapshot(*resume)) {
                    (void)v.sf->ResumeAt(resume->timing.superframe_start_ms,
                                         resume->timing.total_slots,
                                         resume->timing.slot_duration_ms,
                                         resume->timing.superframes_completed);
                    v.svc->ResumeOpenReliableMessages(*resume);
                    applied = true;
                } else {
                    v.svc->AbandonOpenReliableMessages(*resume);
                    applied = static_cast<bool>(
                        v.svc->ApplySnapshot(resume->network));
                }
            }
        } else if (auto snap = storage::SnapshotCodec::Decode(view)) {
            applied = static_cast<bool>(v.svc->ApplySnapshot(*snap));
        }
        if (!applied || (data[0] & 0x10))
            v.svc->StartDiscovery(5000);
        v.CheckInvariants("restore");
        for (int i = 0; i < 3; i++) {
            v.svc->HandleSuperframeStart();
            v.Feed(Victim::Beacon());
            g_mock->advanceTime(20000);
            v.svc->ProcessReliableTimers();
            v.CheckInvariants("superframe after restore");
            v.Drain();
        }
        v.Timeout();
        auto again = v.svc->CaptureSnapshot();
        (void)storage::SnapshotCodec::Encode(again);
        if (auto r = v.svc->CaptureResumeSnapshot())
            (void)storage::ResumeSnapshotCodec::Encode(*r);
    }
    (void)pos;
#elif defined(SINGLE_FRAME)
    {
        auto m = BaseMessage::CreateFromSerialized(
            std::span<const uint8_t>(data + 1, size - 1));
        if (m) {
            v.Feed(*m);
            v.CheckInvariants("frame");
            size_t n = v.Drain();
            (void)n;
        }
        v.svc->HandleSuperframeStart();
        v.svc->ProcessReliableTimers();
        v.CheckInvariants("superframe start");
        v.Drain();
    }
    (void)pos;
#else
    int ops = 0;
    while (pos + 2 <= size && ops++ < 64) {
        uint8_t op = data[pos] & 7;
        uint8_t len = data[pos + 1];
        pos += 2;
        if (len > size - pos)
            len = static_cast<uint8_t>(size - pos);
        const uint8_t* body = data + pos;
        pos += len;
        if (op <= 3) {
            auto m = BaseMessage::CreateFromSerialized(
                std::span<const uint8_t>(body, len));
            if (m)
                v.Feed(*m);
        } else if (op == 4) {
            // bit 7 of the op byte: a clock jump of len * 2^24 ms (up to 49
            // days, across the 32-bit tick wrap). Otherwise len * 16 ms.
            bool jump = (data[pos - len - 2] & 0x80) != 0;
            if (jump) {
                // Move this node's tick counter directly. advanceTime() would
                // replay every timer event of the skipped interval.
                GetRTOS().ContinueTickCountFrom(
                    GetRTOS().getTickCount() +
                    (static_cast<uint32_t>(len) << 24));
            } else {
                g_mock->advanceTime(static_cast<uint32_t>(len) * 16u);
            }
            v.svc->ProcessReliableTimers();
        } else if (op == 5) {
            v.svc->HandleSuperframeStart();
        } else if (op == 6) {
            v.Timeout();
        } else {
            std::vector<uint8_t> payload(body, body + (len > 2 ? len - 2 : 0));
            AddressType dst =
                len >= 2 ? static_cast<AddressType>(body[0] | (body[1] << 8))
                         : kManager;
            switch (len % 3) {
                case 0:
                    v.svc->SendData(dst, payload);
                    break;
                case 1:
                    v.svc->SendReliable(dst, payload, 2);
                    break;
                default:
                    v.svc->SendBroadcast(payload);
                    break;
            }
        }
        v.CheckInvariants(op <= 3   ? "frame"
                          : op == 4 ? "clock advance"
                          : op == 5 ? "superframe start"
                          : op == 6 ? "state timeout"
                                    : "application send");
        v.Drain();
    }
#endif
    return 0;
}
