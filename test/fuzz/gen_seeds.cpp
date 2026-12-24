// Writes structure-aware seed inputs built with the real serialisers.
// Usage: gen_seeds <out-dir>
// Creates <out-dir>/frames/*.bin  (raw frames, for the codec harnesses and
// the single-frame receive harness after a state byte is prepended) and
// <out-dir>/seq/*.bin (inputs of the stateful receive harness).
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <memory>
#include "protocols/lora_mesh/services/message_queue_service.hpp"
#include "protocols/lora_mesh/services/network_service.hpp"
#include "protocols/lora_mesh/services/superframe_service.hpp"
#include "types/messages/loramesher/ack_payload.hpp"
#include "types/messages/loramesher/broadcast_message.hpp"
#include "types/messages/loramesher/data_message.hpp"
#include "types/messages/loramesher/group_message.hpp"
#include "types/messages/loramesher/join_request_message.hpp"
#include "types/messages/loramesher/join_response_message.hpp"
#include "types/messages/loramesher/nm_claim_message.hpp"
#include "types/messages/loramesher/routing_table_message.hpp"
#include "types/messages/loramesher/slot_allocation_message.hpp"
#include "types/messages/loramesher/slot_request_message.hpp"
#include "types/messages/loramesher/sync_beacon_message.hpp"
#include "types/messages/ping_pong/ping_pong_message.hpp"
#include "types/storage/resume_snapshot_codec.hpp"
#include "types/storage/snapshot_codec.hpp"

#include "types/configurations/slot_config.hpp"
using namespace loramesher;
using Bytes = std::vector<uint8_t>;
static std::string g_out;
static std::vector<std::pair<std::string, Bytes>> g_frames;

static void Write(const std::string& dir, const std::string& name,
                  const Bytes& b) {
    std::filesystem::create_directories(g_out + "/" + dir);
    std::ofstream f(g_out + "/" + dir + "/" + name + ".bin", std::ios::binary);
    f.write(reinterpret_cast<const char*>(b.data()), b.size());
}

template <typename M>
static void Frame(const std::string& name, const std::optional<M>& m) {
    if (!m) {
        fprintf(stderr, "seed %s: Create failed\n", name.c_str());
        return;
    }
    auto s = m->ToBaseMessage().Serialize();
    if (!s) {
        fprintf(stderr, "seed %s: Serialize failed\n", name.c_str());
        return;
    }
    Write("frames", name, *s);
    g_frames.emplace_back(name, *s);
}

int main(int argc, char** argv) {
    if (argc < 2)
        return 2;
    g_out = argv[1];
    const AddressType V = 0x1001, NM = 0x2000, A = 0x3003, B = 0x4004;
    const uint16_t NET = 0xABCD;
    Bytes pay = {'h', 'e', 'l', 'l', 'o'};
    Bytes big(200, 0x55);

    Frame("beacon_nm", SyncBeaconMessage::CreateOriginal(0xFFFF, NM, NET, 20,
                                                         1000, NM, 0, 3, 2));
    Frame("beacon_other_nm", SyncBeaconMessage::CreateOriginal(
                                 0xFFFF, A, NET, 20, 1000, A, 0, 3, 2));
    Frame("beacon_foreign", SyncBeaconMessage::CreateOriginal(
                                0xFFFF, B, 0x1111, 30, 500, B, 0, 2, 3));
    Frame("beacon_fwd", SyncBeaconMessage::CreateForwarded(
                            0xFFFF, A, NET, 20, 1000, NM, 1, 100, 50, 3));
    Frame("join_req", JoinRequestMessage::Create(NM, A, 2));
    Frame("join_req_to_victim", JoinRequestMessage::Create(V, A, 2));
    Frame("join_req_sponsored",
          JoinRequestMessage::Create(NM, B, 2, {}, V, V, 1));
    Frame("join_resp_accept",
          JoinResponseMessage::Create(
              V, NM, NET, 2, JoinResponseHeader::ResponseStatus::ACCEPTED));
    Frame("join_resp_reject",
          JoinResponseMessage::Create(
              V, NM, NET, 0, JoinResponseHeader::ResponseStatus::REJECTED));
    Frame("join_resp_retry",
          JoinResponseMessage::Create(
              V, NM, NET, 0, JoinResponseHeader::ResponseStatus::RETRY_LATER));
    Frame("join_resp_sponsored",
          JoinResponseMessage::Create(
              V, NM, NET, 2, JoinResponseHeader::ResponseStatus::ACCEPTED, {},
              V, B, 3));
    Frame("join_resp_fwd",
          JoinResponseMessage::Create(
              A, NM, NET, 2, JoinResponseHeader::ResponseStatus::ACCEPTED, {},
              V, 0, 3));
    Frame("nm_claim_hi", NMClaimMessage::Create(A, 0, 1, NET));
    Frame("nm_claim_lo", NMClaimMessage::Create(A, 255, 5, NET));
    Frame("slot_req", SlotRequestMessage::Create(V, A, 3));
    Frame("slot_alloc", SlotAllocationMessage::Create(V, NM, NET, 3, 5));
    Frame("data_to_victim", DataMessage::Create(V, A, V, pay, 5, 1));
    Frame("data_fwd", DataMessage::Create(NM, A, V, pay, 5, 2));
    Frame("data_big", DataMessage::Create(V, A, V, big, 5, 3));
    Frame("reliable_to_victim",
          DataMessage::Create(V, A, V, pay, 5, 4, MessageType::DATA_RELIABLE));
    Frame("reliable_fwd",
          DataMessage::Create(NM, A, V, pay, 5, 5, MessageType::DATA_RELIABLE));
    {
        AckPayload ap;
        ap.acked_seq = 1;
        ap.flags = 0;
        ap.echo_timestamp = 1234;
        auto a = ap.Serialize();
        Frame("ack", DataMessage::Create(V, NM, V, Bytes(a.begin(), a.end()), 5,
                                         0, MessageType::ACK));
        ap.flags = AckPayload::kFlagWasGroup;
        a = ap.Serialize();
        Frame("ack_group",
              DataMessage::Create(V, A, V, Bytes(a.begin(), a.end()), 5, 0,
                                  MessageType::ACK));
    }
    Frame("broadcast", BroadcastMessage::Create(A, 5, 7, pay));
    Frame("broadcast_big", BroadcastMessage::Create(A, 5, 8, big));
    Frame("group", GroupMessage::Create(0x8001, A, 5, 0, 9, pay));
    Frame("group_acks",
          GroupMessage::Create(0x8001, A, 5, GroupMessage::kFlagRequestAcks, 10,
                               pay));
    {
        std::vector<RoutingTableEntry> e;
        e.emplace_back(NM, 1, 200, 2, 0, 0);
        e.emplace_back(B, 2, 150, 2, 0, 3);
        e.emplace_back(V, 1, 220, 2, 0, 1);
        Frame("route_table",
              RoutingTableMessage::Create(0xFFFF, A, NM, 1, e, 0, 2, 2));
        Frame("route_table_nm",
              RoutingTableMessage::Create(0xFFFF, NM, NM, 1, e, 0, 2, 0));
        std::vector<RoutingTableEntry> many;
        for (int i = 0; i < 30; i++)
            many.emplace_back(0x5000 + i, 1 + i % 4, 100 + i, 2, 0, 4 + i);
        Frame("route_table_many",
              RoutingTableMessage::Create(0xFFFF, A, NM, 2, many, 0, 2, 2));
        Frame("route_table_empty",
              RoutingTableMessage::Create(0xFFFF, A, NM, 3, {}, 0, 2, 2));
    }
    {
        auto p = PingPongMessage::Create(V, A, PingPongSubtype::PING, 1, 1000);
        if (p) {
            auto s = p->Serialize();
            if (s)
                Write("frames", "ping", *s);
        }
    }
    // Persisted blobs
    {
        storage::NetworkSnapshot s;
        s.was_network_manager = true;
        s.node_address = V;
        s.network_id = NET;
        s.last_sequence = 7;
        s.network_depth = 3;
        s.superframe_duration_ms = 20000;
        s.reservations.push_back({A, 2});
        s.reservations.push_back({B, 3});
        auto e = storage::SnapshotCodec::Encode(s);
        if (e)
            Write("snapshot", "manager", *e);
        else
            fprintf(stderr, "snapshot seed failed\n");
        s.was_network_manager = false;
        s.reservations.clear();
        e = storage::SnapshotCodec::Encode(s);
        if (e)
            Write("snapshot", "member", *e);
    }
    // Deep sleep resume blob captured from a live member node.
    {
        using namespace loramesher::protocols;
        using namespace loramesher::protocols::lora_mesh;
        auto mq = std::make_shared<MessageQueueService>(10);
        auto sf = std::make_shared<SuperframeService>();
        NetworkService svc(V, mq, sf, nullptr);
        INetworkService::NetworkConfig cfg;
        cfg.node_address = V;
        cfg.slots.max_network_nodes = 20;
        svc.Configure(cfg);
        svc.StartDiscovery(5000);
        svc.ProcessReceivedMessage(SyncBeaconMessage::CreateOriginal(
                                       0xFFFF, NM, NET, 20, 1000, NM, 0, 3, 2)
                                       ->ToBaseMessage(),
                                   0, -80.f, 7.f);
        svc.ProcessReceivedMessage(
            JoinResponseMessage::Create(
                V, NM, NET, 2, JoinResponseHeader::ResponseStatus::ACCEPTED)
                ->ToBaseMessage(),
            0, -80.f, 7.f);
        svc.SendReliable(NM, {1, 2, 3}, 2);
        if (auto r = svc.CaptureResumeSnapshot()) {
            // The protocol layer fills the timing part (LoRaMeshProtocol).
            r->timing.total_slots = 20;
            r->timing.slot_duration_ms = 1000;
            r->timing.superframe_start_ms = 0;
            r->timing.superframes_completed = 3;
            r->timing.tick_at_save_ms = 5000;
            r->timing.wake_deadline_ms = 15000;
            r->network.superframe_duration_ms = 20000;
            auto e = storage::ResumeSnapshotCodec::Encode(*r);
            if (e)
                Write("resume", "member", *e);
            else
                fprintf(stderr, "resume seed: encode failed\n");
        } else
            fprintf(stderr, "resume seed: capture refused\n");
    }
    // Restore harness inputs: one flag byte, then a blob.
    for (const char* d : {"snapshot", "resume"}) {
        std::error_code ec;
        for (auto& f :
             std::filesystem::directory_iterator(g_out + "/" + d, ec)) {
            std::ifstream in(f.path(), std::ios::binary);
            Bytes b((std::istreambuf_iterator<char>(in)), {});
            for (uint8_t flag : {0x00, 0x01, 0x05, 0x11}) {
                Bytes one = {flag};
                one.insert(one.end(), b.begin(), b.end());
                Write("restore",
                      std::string(d) + "_" + f.path().stem().string() + "_" +
                          std::to_string(flag),
                      one);
            }
        }
    }
    // Stateful inputs: [state][op][len][bytes]...
    auto rec = [](Bytes& out, uint8_t op, const Bytes& body) {
        out.push_back(op);
        out.push_back(static_cast<uint8_t>(body.size()));
        out.insert(out.end(), body.begin(), body.end());
    };
    for (uint8_t state = 0; state < 6; state++) {
        Bytes all = {state};
        for (auto& [name, f] : g_frames) {
            Bytes one = {state};
            one.insert(one.end(), f.begin(), f.end());
            Write("single", "s" + std::to_string(state) + "_" + name, one);
            Bytes seq = {state};
            rec(seq, 0, f);
            rec(seq, 5, {});
            rec(seq, 4, Bytes(60, 0));
            rec(seq, 6, {});
            rec(seq, 0, f);
            Write("seq", "s" + std::to_string(state) + "_" + name, seq);
            if (all.size() < 900) {
                rec(all, 0, f);
                rec(all, 4, Bytes(10, 0));
            }
        }
        rec(all, 7, {0x00, 0x20, 'x', 'y'});
        rec(all, 5, {});
        rec(all, 6, {});
        Write("seq", "s" + std::to_string(state) + "_all", all);
    }
    printf("%zu frame seeds\n", g_frames.size());
    return 0;
}
