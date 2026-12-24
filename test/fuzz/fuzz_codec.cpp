// libFuzzer harness for every wire deserialiser of LoRaMesher.
// Select the target at compile time: -DCODEC=<name>.
// Invariants checked beyond "no sanitizer report, no uncaught exception":
//   - a frame that parses re-serialises without throwing,
//   - the re-serialised frame parses again (round trip is stable).
#include <cstdint>
#include <cstdlib>
#include <span>
#include <vector>

#include "types/messages/base_message.hpp"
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
#include "utils/logger.hpp"

using namespace loramesher;

#ifndef MAXLEN
#define MAXLEN 300
#endif
#define STR2(x) #x
#define STR(x) STR2(x)

[[noreturn]] static void Fail(const char* what) {
    fprintf(stderr, "INVARIANT VIOLATED (%s): %s\n", STR(CODEC), what);
    abort();
}

// Typed message reached through the real receive path: raw bytes ->
// BaseMessage::CreateFromSerialized -> T::CreateFromBaseMessage.
template <typename T>
static void ViaBase(const uint8_t* data, size_t size) {
    auto base =
        BaseMessage::CreateFromSerialized(std::span<const uint8_t>(data, size));
    if (!base)
        return;
    auto msg = T::CreateFromBaseMessage(*base);
    if (!msg)
        return;
    BaseMessage again = msg->ToBaseMessage();
    auto bytes = msg->Serialize();
    auto reparsed = T::CreateFromBaseMessage(again);
    if (!reparsed)
        Fail("ToBaseMessage() output does not parse");
    (void)bytes;
}

// Typed message parsed straight from a byte vector (API used by tests and
// by ping-pong).
template <typename T>
static void ViaVector(const uint8_t* data, size_t size) {
    std::vector<uint8_t> v(data, data + size);
    auto msg = T::CreateFromSerialized(v);
    if (!msg)
        return;
    auto bytes = msg->Serialize();
    BaseMessage again = msg->ToBaseMessage();
    (void)again;
    if (bytes) {
        auto reparsed = T::CreateFromSerialized(*bytes);
        if (!reparsed)
            Fail("Serialize() output does not parse");
    }
}

static void base(const uint8_t* d, size_t n) {
    auto m = BaseMessage::CreateFromSerialized(std::span<const uint8_t>(d, n));
    if (!m)
        return;
    auto bytes = m->Serialize();
    if (!bytes)
        Fail("BaseMessage does not serialise");
    auto again = BaseMessage::CreateFromSerialized(
        std::span<const uint8_t>(bytes->data(), bytes->size()));
    if (!again)
        Fail("BaseMessage round trip");
    BaseMessage copy(*m);
    BaseMessage moved(std::move(copy));
    (void)moved.GetPayload();
}

static void data_msg(const uint8_t* d, size_t n) {
    ViaBase<DataMessage>(d, n);
    ViaVector<DataMessage>(d, n);
}

static void broadcast(const uint8_t* d, size_t n) {
    ViaBase<BroadcastMessage>(d, n);
    ViaVector<BroadcastMessage>(d, n);
}

static void group(const uint8_t* d, size_t n) {
    ViaBase<GroupMessage>(d, n);
}

static void join_request(const uint8_t* d, size_t n) {
    ViaBase<JoinRequestMessage>(d, n);
    ViaVector<JoinRequestMessage>(d, n);
}

static void join_response(const uint8_t* d, size_t n) {
    ViaBase<JoinResponseMessage>(d, n);
    ViaVector<JoinResponseMessage>(d, n);
}

static void nm_claim(const uint8_t* d, size_t n) {
    ViaBase<NMClaimMessage>(d, n);
    ViaVector<NMClaimMessage>(d, n);
}

static void routing_table(const uint8_t* d, size_t n) {
    ViaBase<RoutingTableMessage>(d, n);
    ViaVector<RoutingTableMessage>(d, n);
}

static void slot_request(const uint8_t* d, size_t n) {
    ViaBase<SlotRequestMessage>(d, n);
    ViaVector<SlotRequestMessage>(d, n);
}

static void slot_allocation(const uint8_t* d, size_t n) {
    ViaVector<SlotAllocationMessage>(d, n);
}

static void sync_beacon(const uint8_t* d, size_t n) {
    ViaBase<SyncBeaconMessage>(d, n);
    ViaVector<SyncBeaconMessage>(d, n);
}

static void ping_pong(const uint8_t* d, size_t n) {
    ViaVector<PingPongMessage>(d, n);
}

static void ack(const uint8_t* d, size_t n) {
    auto a = AckPayload::Deserialize(std::span<const uint8_t>(d, n));
    if (a)
        (void)a->Serialize();
}

// Persisted blobs. A blob with a wrong CRC is rejected at once, so the
// harness also tries the input with the CRC recomputed: this is the case of
// a blob written by other firmware, or forged by flash access.
template <typename Codec>
static void Blob(const uint8_t* d, size_t n) {
    auto s = Codec::Decode(std::span<const uint8_t>(d, n));
    std::vector<uint8_t> v(d, d + n);
    if (n >= 4) {
        uint32_t crc = storage::SnapshotCodec::Crc32(
            std::span<const uint8_t>(v.data(), n - 4));
        v[n - 4] = crc & 0xFF;
        v[n - 3] = (crc >> 8) & 0xFF;
        v[n - 2] = (crc >> 16) & 0xFF;
        v[n - 1] = (crc >> 24) & 0xFF;
        auto s2 = Codec::Decode(std::span<const uint8_t>(v.data(), v.size()));
        if (s2) {
            auto enc = Codec::Encode(*s2);
            if (!enc)
                Fail("decoded snapshot does not encode");
            auto s3 = Codec::Decode(
                std::span<const uint8_t>(enc->data(), enc->size()));
            if (!s3)
                Fail("encoded snapshot does not decode");
        }
    }
    (void)s;
}

static void snapshot(const uint8_t* d, size_t n) {
    Blob<storage::SnapshotCodec>(d, n);
}

static void resume(const uint8_t* d, size_t n) {
    Blob<storage::ResumeSnapshotCodec>(d, n);
}

// Logs: error level by default. LM_FUZZ_LOG=debug formats every log line, so
// the format strings and their arguments are exercised too (run with
// -close_fd_mask=1 to drop the text).
extern "C" int LLVMFuzzerInitialize(int*, char***) {
    const char* e = getenv("LM_FUZZ_LOG");
    LOG.SetLogLevel(e && e[0] == 'd' ? LogLevel::kDebug : LogLevel::kError);
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > MAXLEN)
        return 0;
    CODEC(data, size);
    return 0;
}
