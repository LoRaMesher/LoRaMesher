/**
 * @file reliable_messaging.cpp
 * @brief Implementation of the group multicast + reliable-delivery subsystem
 */

#include "reliable_messaging.hpp"

#include <algorithm>
#include <type_traits>

#include "protocols/reliability/rtt_estimator.hpp"
#include "types/messages/loramesher/ack_payload.hpp"
#include "types/messages/loramesher/data_header.hpp"
#include "types/messages/loramesher/group_message.hpp"
#include "types/messages/message_type.hpp"
#include "types/storage/resume_snapshot_codec.hpp"
#include "utils/byte_operations.h"
#include "utils/logger.hpp"
#include "utils/time_utils.hpp"

namespace loramesher {
namespace protocols {
namespace lora_mesh {

namespace {
using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
}  // namespace

// A resume snapshot holds every message the state machine can track
static_assert(storage::ResumeSnapshotCodec::kMaxPendingReliable ==
              reliability::ReliableDelivery::kMaxPending);
static_assert(storage::ResumeSnapshotCodec::kMaxPendingPayload ==
              reliability::ReliableDelivery::kMaxReliablePayload);
static_assert(storage::ResumeSnapshotCodec::kMaxResponders ==
              reliability::ReliableDelivery::kMaxGroupResponders);

ReliableMessaging::ReliableMessaging(MessageCache& message_cache, Host host)
    : message_cache_(message_cache),
      host_(std::move(host)),
      reliable_(BuildReliableHost(),
                [this](const reliability::DeliveryResult& result) {
                    OnReliableOutcome(result);
                }) {}

reliability::Host ReliableMessaging::BuildReliableHost() {
    reliability::Host host;
    host.send_attempt = [this](const reliability::AttemptRequest& request) {
        return SendReliableAttempt(request);
    };
    host.now_ms = [this]() {
        return NowMs();
    };
    return host;
}

MessagePtr ReliableMessaging::NewMessage(BaseMessage&& message) const {
    if (host_.new_message) {
        return host_.new_message(std::move(message));
    }
    return std::make_unique<BaseMessage>(std::move(message));
}

uint32_t ReliableMessaging::NowMs() const {
    return host_.now_ms ? host_.now_ms() : 0u;
}

template <typename Fn>
auto ReliableMessaging::RunLocked(Fn&& fn) {
    OutcomeBatch batch;
    if constexpr (std::is_void_v<std::invoke_result_t<Fn>>) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            outcome_batch_ = &batch;
            fn();
            outcome_batch_ = nullptr;
        }
        DispatchOutcomes(batch);
    } else {
        std::invoke_result_t<Fn> result;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            outcome_batch_ = &batch;
            result = fn();
            outcome_batch_ = nullptr;
        }
        DispatchOutcomes(batch);
        return result;
    }
}

void ReliableMessaging::DispatchOutcomes(const OutcomeBatch& batch) {
    if (batch.count == 0) {
        return;
    }
    reliability::DeliveryCallback callback;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        callback = delivery_callback_;
    }
    if (!callback) {
        return;
    }
    for (size_t i = 0; i < batch.count; ++i) {
        callback(batch.results[i]);
    }
}

// --- Group (multicast) membership ---

Result ReliableMessaging::JoinGroup(AddressType group) {
    if (!IsGroupAddress(group)) {
        return Result(LoraMesherErrorCode::kInvalidArgument,
                      "Address is not a group address");
    }
    std::lock_guard<std::mutex> lock(mutex_);
    for (uint8_t i = 0; i < group_count_; ++i) {
        if (groups_[i] == group) {
            return Result::Success();
        }
    }
    if (group_count_ >= kMaxGroups) {
        return Result(LoraMesherErrorCode::kBufferOverflow,
                      "Group membership table is full");
    }
    groups_[group_count_++] = group;
    LOG_INFO("Joined group 0x%04X", group);
    return Result::Success();
}

Result ReliableMessaging::LeaveGroup(AddressType group) {
    if (!IsGroupAddress(group)) {
        return Result(LoraMesherErrorCode::kInvalidArgument,
                      "Address is not a group address");
    }
    std::lock_guard<std::mutex> lock(mutex_);
    for (uint8_t i = 0; i < group_count_; ++i) {
        if (groups_[i] == group) {
            groups_[i] = groups_[group_count_ - 1];
            group_count_--;
            LOG_INFO("Left group 0x%04X", group);
            return Result::Success();
        }
    }
    return Result::Success();
}

bool ReliableMessaging::IsMemberOfGroup(AddressType group) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return IsMemberOfGroupLocked(group);
}

bool ReliableMessaging::HasJoinedAGroup() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return group_count_ != 0;
}

bool ReliableMessaging::IsMemberOfGroupLocked(AddressType group) const {
    for (uint8_t i = 0; i < group_count_; ++i) {
        if (groups_[i] == group) {
            return true;
        }
    }
    return false;
}

std::vector<AddressType> ReliableMessaging::GetGroups() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return std::vector<AddressType>(groups_.begin(),
                                    groups_.begin() + group_count_);
}

// --- Group send / receive ---

Result ReliableMessaging::SendGroup(AddressType group,
                                    std::span<const uint8_t> data) {
    if (!IsGroupAddress(group)) {
        return Result(LoraMesherErrorCode::kInvalidArgument,
                      "Destination is not a group address");
    }

    if (!host_.in_operational_state()) {
        LOG_WARNING("Cannot send group data in current state");
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Cannot send group data outside normal operation");
    }

    if (data.size() + BaseHeader::Size() + GroupMessage::kGroupFieldsSize >
        host_.max_packet_size()) {
        LOG_WARNING("Group payload %zu B exceeds MTU", data.size());
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "Group payload exceeds max packet size");
    }

    uint8_t seq = message_cache_.NextSeq();
    uint8_t ttl =
        (host_.max_hops() > 0)
            ? static_cast<uint8_t>(std::min(2u * host_.max_hops(), 255u))
            : kDefaultTTL;

    message_cache_.Record(host_.node_address, seq, NowMs());

    auto group_msg = GroupMessage::Build(group, host_.node_address, ttl,
                                         /*flags=*/0, seq, data);
    if (!group_msg) {
        return Result(LoraMesherErrorCode::kMemoryError,
                      "Failed to create group message");
    }

    LOG_INFO("Sending GROUP to 0x%04X (ttl=%u, seq=%u, payload_size=%zu)",
             group, ttl, seq, data.size());

    auto base_msg = NewMessage(std::move(*group_msg));
    return host_.enqueue(SlotType::TX, std::move(base_msg));
}

bool ReliableMessaging::AcceptReliable(
    AddressType source, reliability::StreamKind kind,
    const reliability::ReliablePrefix& prefix) {
    const uint32_t restart_regression_ms = MaxReliableTimeout();
    // Two attempts of one message are at most the largest timeout apart, plus
    // the superframes an attempt can wait to be queued: twice the largest
    // timeout covers both
    const uint32_t idle_restart_ms = static_cast<uint32_t>(std::min<uint64_t>(
        2ull * restart_regression_ms, static_cast<uint64_t>(INT32_MAX)));
    std::lock_guard<std::mutex> lock(mutex_);
    return delivery_windows_.Accept(source, kind, prefix.stream_epoch,
                                    prefix.msg_seq, prefix.send_ts,
                                    restart_regression_ms, idle_restart_ms);
}

void ReliableMessaging::SetStreamEpoch(uint8_t epoch) {
    std::lock_guard<std::mutex> lock(mutex_);
    stream_epoch_ = epoch;
}

uint8_t ReliableMessaging::GetStreamEpoch() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stream_epoch_;
}

Result ReliableMessaging::ProcessGroupMessage(
    const BaseMessage& message, uint32_t /* reception_timestamp */) {
    auto group_msg_opt = GroupMessage::Parse(message);
    if (!group_msg_opt) {
        LOG_ERROR("Failed to deserialize group message");
        return Result(LoraMesherErrorCode::kSerializationError,
                      "Failed to deserialize group message");
    }

    const GroupMessage::View& group_msg = *group_msg_opt;
    AddressType source = group_msg.source;
    AddressType group = group_msg.group;
    uint8_t seq_num = group_msg.seq_num;
    uint8_t ttl = group_msg.ttl;

    // Ignore our own group messages heard back
    if (source == host_.node_address) {
        return Result::Success();
    }

    // De-duplication prevents flood loops and duplicate delivery
    if (!message_cache_.RecordIfNew(source, seq_num, NowMs())) {
        LOG_DEBUG("Dropping duplicate GROUP from 0x%04X seq=%u", source,
                  seq_num);
        return Result::Success();
    }

    const bool member = IsMemberOfGroup(group);
    std::span<const uint8_t> payload = group_msg.payload;
    uint8_t delivered_seq = seq_num;
    bool deliver = member;

    if (group_msg.RequestAcks()) {
        auto prefix = reliability::ReliablePrefix::Read(payload);
        if (!prefix) {
            LOG_ERROR("Reliable GROUP from 0x%04X seq=%u lacks framing prefix",
                      source, seq_num);
            return Result(LoraMesherErrorCode::kSerializationError,
                          "Malformed reliable group payload");
        }
        payload = payload.subspan(reliability::ReliablePrefix::kSize);
        delivered_seq = prefix->msg_seq;
        if (member) {
            // Every copy is acknowledged; the message is delivered once.
            EnqueueAck(source, prefix->msg_seq, /*was_group=*/true,
                       prefix->send_ts);
            deliver = AcceptReliable(source, reliability::StreamKind::kGroup,
                                     *prefix);
        } else if (HasJoinedAGroup()) {
            // A sender numbers its acknowledged messages to every group from
            // one counter. A node that is in some group follows the whole
            // stream, so the sequences used for other groups do not look
            // like a gap when the counter comes round
            AcceptReliable(source, reliability::StreamKind::kGroup, *prefix);
        }
    }

    if (deliver) {
        LOG_INFO("GROUP 0x%04X delivered from 0x%04X (seq=%u)", group, source,
                 delivered_seq);
        host_.deliver_to_app(source, delivered_seq, group, ttl, payload);
    }

    // Relay the flood regardless of local membership
    if (ttl > 1) {
        return ForwardGroupFrame(message);
    }

    return Result::Success();
}

Result ReliableMessaging::ForwardGroupFrame(const BaseMessage& received) {
    auto forwarded = GroupMessage::BuildForwarded(received);
    if (!forwarded) {
        LOG_WARNING("GROUP TTL expired during forwarding, dropping");
        return Result::Success();
    }

    auto base_msg = NewMessage(std::move(*forwarded));
    return host_.enqueue(SlotType::TX, std::move(base_msg));
}

// --- Reliable unicast/group delivery ---

uint32_t ReliableMessaging::ComputeReliableTimeout(AddressType dest) const {
    uint8_t hops = host_.hops_to_dest ? host_.hops_to_dest(dest) : 1;
    if (hops == 0) {
        hops = 1;
    }

    uint32_t superframe_ms =
        host_.superframe_duration ? host_.superframe_duration() : 0;
    if (superframe_ms == 0) {
        superframe_ms = 1000;
    }

    // Round trip ≈ 2 hops, plus one superframe of slot-phase guard.
    uint32_t timeout = (2u * hops + 1u) * superframe_ms;
    return timeout < kTimeoutFloorMs ? kTimeoutFloorMs : timeout;
}

uint32_t ReliableMessaging::SuperframeOrDefault() const {
    uint32_t superframe_ms =
        host_.superframe_duration ? host_.superframe_duration() : 0;
    return superframe_ms != 0 ? superframe_ms : 1000;
}

uint32_t ReliableMessaging::MaxReliableTimeout() const {
    uint32_t max_hops = host_.max_hops ? host_.max_hops() : 0;
    if (max_hops == 0) {
        max_hops = 1;
    }
    uint64_t max_ms = static_cast<uint64_t>(max_hops) *
                      kMaxTimeoutSuperframesPerHop * SuperframeOrDefault();
    return static_cast<uint32_t>(std::min<uint64_t>(
        std::max<uint64_t>(max_ms, kTimeoutFloorMs), UINT32_MAX));
}

uint32_t ReliableMessaging::ComputeAdaptiveTimeout(AddressType dest) const {
    types::protocols::lora_mesh::PathRtt rtt;
    if (host_.get_path_rtt) {
        rtt = host_.get_path_rtt(dest).value_or(rtt);
    }
    return reliability::ComputeRto(rtt, ComputeReliableTimeout(dest),
                                   kTimeoutFloorMs, MaxReliableTimeout());
}

void ReliableMessaging::RecordRttSample(AddressType peer, uint32_t echo_ts) {
    if (!host_.get_path_rtt || !host_.set_path_rtt) {
        return;
    }
    const uint32_t now = host_.now_ms();
    if (!utils::TimeReached(now, echo_ts)) {
        return;
    }
    auto rtt = host_.get_path_rtt(peer);
    if (!rtt) {
        return;
    }
    reliability::AddRttSample(*rtt, now - echo_ts);
    host_.set_path_rtt(peer, *rtt);
}

Result ReliableMessaging::SendReliableAttempt(
    const reliability::AttemptRequest& request) {
    const reliability::MessageId& id = request.id;
    const AddressType dest = id.dest;
    std::span<const uint8_t> payload = request.payload;

    // A unicast attempt without a route is not transmitted: it counts as an
    // attempt that could not be queued, and a route may be back for the next
    AddressType next_hop = 0;
    if (!IsGroupAddress(dest)) {
        next_hop = host_.find_next_hop(dest);
        if (next_hop == 0) {
            LOG_WARNING("No route to 0x%04X, reliable seq=%u not sent", dest,
                        id.seq);
            return Result(LoraMesherErrorCode::kNoRoute,
                          "No route to destination");
        }
    }

    uint8_t ttl =
        (host_.max_hops() > 0)
            ? static_cast<uint8_t>(std::min(2u * host_.max_hops(), 255u))
            : kDefaultTTL;

    // Build wire payload:
    // [msg_seq:1][stream_epoch:1][send_ts:4][application payload]
    reliability::ReliablePrefix prefix{id.seq, stream_epoch_, host_.now_ms()};
    const size_t wire_size =
        reliability::ReliablePrefix::kSize + payload.size();
    std::array<uint8_t, BaseMessage::kMaxPayloadSize> wire_buffer;
    if (wire_size > wire_buffer.size()) {
        return Result(LoraMesherErrorCode::kMemoryError,
                      "Reliable payload too large");
    }
    const std::span<const uint8_t> wire(wire_buffer.data(), wire_size);
    utils::ByteSerializer serializer(wire_buffer.data(), wire_size);
    prefix.Write(serializer);
    if (!payload.empty()) {
        serializer.WriteBytes(payload.data(), payload.size());
    }

    // Every attempt is a new link-layer packet with its own sequence, so
    // relays that forwarded an earlier attempt forward this one too.
    const uint8_t link_seq = message_cache_.NextSeq();
    message_cache_.Record(host_.node_address, link_seq, NowMs());

    MessagePtr base_msg;
    if (IsGroupAddress(dest)) {
        auto group_msg =
            GroupMessage::Build(dest, host_.node_address, ttl,
                                GroupMessage::kFlagRequestAcks, link_seq, wire);
        if (!group_msg) {
            return Result(LoraMesherErrorCode::kMemoryError,
                          "Failed to create reliable group message");
        }
        base_msg = NewMessage(std::move(*group_msg));
    } else {
        auto data_msg =
            DataMessage::Build(dest, host_.node_address, next_hop, wire, ttl,
                               link_seq, MessageType::DATA_RELIABLE);
        if (!data_msg) {
            return Result(LoraMesherErrorCode::kMemoryError,
                          "Failed to create reliable data message");
        }
        base_msg = NewMessage(std::move(*data_msg));
    }

    return host_.enqueue(SlotType::TX, std::move(base_msg));
}

std::optional<uint8_t> ReliableMessaging::AllocateMessageSeq(
    AddressType dest, bool group_stream) {
    uint8_t* next = nullptr;
    if (group_stream) {
        if (!group_stream_started_) {
            group_next_seq_ = RandomSeq();
            group_stream_started_ = true;
        }
        next = &group_next_seq_;
    } else {
        SeqStream* stream = FindOrCreateSeqStream(dest);
        if (stream == nullptr) {
            return std::nullopt;
        }
        next = &stream->next;
    }

    const uint8_t seq = *next;
    // Every unacknowledged message must stay inside the receiver window.
    if (reliable_.PendingSeqSpan(group_stream, dest, seq) >=
        reliability::DeliveryWindows::kWindow) {
        return std::nullopt;
    }
    *next = static_cast<uint8_t>(seq + 1);
    return seq;
}

ReliableMessaging::SeqStream* ReliableMessaging::FindOrCreateSeqStream(
    AddressType dest) {
    SeqStream* free_stream = nullptr;
    for (auto& stream : seq_streams_) {
        if (stream.valid && stream.dest == dest) {
            return &stream;
        }
        if (!stream.valid && free_stream == nullptr) {
            free_stream = &stream;
        }
    }
    if (free_stream != nullptr) {
        *free_stream = {true, dest, RandomSeq()};
    }
    return free_stream;
}

uint8_t ReliableMessaging::RandomSeq() const {
    return host_.random ? static_cast<uint8_t>(host_.random()) : 0;
}

reliability::MessageId ReliableMessaging::SendReliable(
    AddressType destination, const std::vector<uint8_t>& data,
    uint8_t max_retries, uint32_t timeout_override_ms) {
    constexpr reliability::MessageId kInvalidId{0, 0};

    if (!IsUnicastAddress(destination)) {
        LOG_WARNING("Reliable destination 0x%04X is not a unicast address",
                    destination);
        return kInvalidId;
    }

    if (destination == host_.node_address) {
        LOG_WARNING("Cannot send reliable data to self");
        return kInvalidId;
    }

    if (!host_.in_operational_state()) {
        LOG_WARNING("Cannot send reliable data in current state");
        return kInvalidId;
    }

    if (host_.find_next_hop(destination) == 0) {
        LOG_WARNING("No route to 0x%04X, reliable data refused", destination);
        return kInvalidId;
    }

    const size_t overhead = BaseHeader::Size() + DataHeader::DataFieldsSize() +
                            reliability::ReliablePrefix::kSize;
    if (data.size() + overhead > host_.max_packet_size() ||
        data.size() > reliability::ReliableDelivery::MaxReliablePayload()) {
        LOG_WARNING("Reliable payload %zu B exceeds capacity", data.size());
        return kInvalidId;
    }

    reliability::Policy policy;
    policy.max_retries = max_retries;
    policy.collect_multiple = false;
    policy.requeue_delay_ms = SuperframeOrDefault();
    if (timeout_override_ms != 0) {
        // An explicit timeout is used for every attempt, within the range
        // a deadline can be told apart from a time already passed.
        policy.timeout_ms = std::min(timeout_override_ms, kMaxDelayMs);
    } else {
        policy.timeout_ms = ComputeAdaptiveTimeout(destination);
        policy.exponential_backoff = true;
        policy.max_timeout_ms = MaxReliableTimeout();
    }

    reliability::MessageId id{};
    Result result = RunLocked([&]() {
        auto seq = AllocateMessageSeq(destination, /*group_stream=*/false);
        if (!seq) {
            return Result(LoraMesherErrorCode::kQueueFull,
                          "Reliable stream to destination is busy");
        }
        id = {host_.node_address, *seq, destination};
        return reliable_.Track(
            id, std::span<const uint8_t>(data.data(), data.size()), policy);
    });
    if (!result.IsSuccess()) {
        LOG_ERROR("Failed to track reliable message to 0x%04X: %s", destination,
                  result.GetErrorMessage().c_str());
        return kInvalidId;
    }

    LOG_INFO("Sending reliable DATA to 0x%04X (seq=%u, timeout=%" PRIu32
             ", retries=%u)",
             destination, id.seq, policy.timeout_ms, max_retries);
    return id;
}

reliability::MessageId ReliableMessaging::SendGroupReliable(
    AddressType group, std::span<const uint8_t> data, uint8_t max_retries,
    uint32_t window_ms) {
    constexpr reliability::MessageId kInvalidId{0, 0};

    if (!IsGroupAddress(group)) {
        LOG_WARNING("SendGroupReliable destination 0x%04X is not a group",
                    group);
        return kInvalidId;
    }

    if (!host_.in_operational_state()) {
        LOG_WARNING("Cannot send reliable group data in current state");
        return kInvalidId;
    }

    const size_t overhead = BaseHeader::Size() +
                            GroupMessage::kGroupFieldsSize +
                            reliability::ReliablePrefix::kSize;
    if (data.size() + overhead > host_.max_packet_size() ||
        data.size() > reliability::ReliableDelivery::MaxReliablePayload()) {
        LOG_WARNING("Reliable group payload %zu B exceeds capacity",
                    data.size());
        return kInvalidId;
    }

    reliability::Policy policy;
    if (window_ms == 0) {
        // Derived window: attempts one superframe apart, then a round trip.
        window_ms = ComputeGroupWindow(max_retries);
        policy.timeout_ms = SuperframeOrDefault();
    } else {
        // Attempts are spread evenly over the window, at most one per
        // superframe.
        window_ms = std::min(window_ms, kMaxDelayMs);
        policy.timeout_ms =
            std::max(window_ms / (static_cast<uint32_t>(max_retries) + 1),
                     SuperframeOrDefault());
    }
    policy.max_retries = max_retries;
    policy.collect_multiple = true;
    policy.requeue_delay_ms = SuperframeOrDefault();

    // A group destination makes each attempt a flooded group message with
    // the request-acks flag rather than a unicast.
    reliability::MessageId id{};
    Result result = RunLocked([&]() {
        auto free_window = std::find_if(
            group_windows_.begin(), group_windows_.end(),
            [](const GroupWindow& window) { return !window.valid; });
        if (free_window == group_windows_.end()) {
            return Result(LoraMesherErrorCode::kQueueFull,
                          "Every group acknowledgement window is open");
        }
        auto seq = AllocateMessageSeq(group, /*group_stream=*/true);
        if (!seq) {
            return Result(LoraMesherErrorCode::kQueueFull,
                          "Reliable group stream is busy");
        }
        id = {host_.node_address, *seq, group};
        // The window is registered first so that an outcome reported while
        // tracking (an attempt that fails outright) releases it.
        *free_window = {true, id.seq, group, host_.now_ms() + window_ms};
        Result tracked = reliable_.Track(id, data, policy);
        if (!tracked.IsSuccess()) {
            free_window->valid = false;
        }
        return tracked;
    });
    if (!result.IsSuccess()) {
        LOG_ERROR("Failed to track reliable group to 0x%04X: %s", group,
                  result.GetErrorMessage().c_str());
        return kInvalidId;
    }

    LOG_INFO("Sending reliable GROUP to 0x%04X (seq=%u, window=%" PRIu32 ")",
             group, id.seq, window_ms);
    return id;
}

uint32_t ReliableMessaging::ComputeGroupWindow(uint8_t max_retries) const {
    uint32_t depth = host_.network_depth ? host_.network_depth() : 0;
    if (depth == 0) {
        depth = 1;
    }

    // One superframe per retry, then a round trip across the network depth
    // plus one superframe of slot-phase guard for the last attempt.
    const uint64_t superframes =
        static_cast<uint64_t>(max_retries) + 2u * depth + 1u;
    return static_cast<uint32_t>(
        std::min<uint64_t>(superframes * SuperframeOrDefault(), UINT32_MAX));
}

void ReliableMessaging::EnqueueAck(AddressType dest, uint8_t acked_seq,
                                   bool was_group, uint32_t echo_ts) {
    AddressType next_hop = host_.find_next_hop(dest);
    if (next_hop == 0) {
        next_hop = dest;
    }

    uint8_t ttl =
        (host_.max_hops() > 0)
            ? static_cast<uint8_t>(std::min(2u * host_.max_hops(), 255u))
            : kDefaultTTL;

    AckPayload ack;
    ack.acked_seq = acked_seq;
    ack.flags = was_group ? AckPayload::kFlagWasGroup : 0;
    ack.echo_timestamp = echo_ts;
    const auto ack_bytes = ack.Serialize();

    // ACKs are not de-duplicated and are matched by acked_seq in the payload,
    // so the message seq_num is unused; keep it at 0.
    auto ack_msg =
        DataMessage::Build(dest, host_.node_address, next_hop, ack_bytes, ttl,
                           /*seq_num=*/0, MessageType::ACK);
    if (!ack_msg) {
        LOG_ERROR("Failed to create ACK for 0x%04X seq=%u", dest, acked_seq);
        return;
    }

    auto base_msg = NewMessage(std::move(*ack_msg));
    Result queue_result = host_.enqueue(SlotType::TX, std::move(base_msg));
    if (!queue_result) {
        LOG_ERROR("Failed to queue ACK for 0x%04X: %s", dest,
                  queue_result.GetErrorMessage().c_str());
    }
}

Result ReliableMessaging::ProcessAckMessage(const BaseMessage& message) {
    auto ack_msg_opt = DataMessage::Parse(message);
    if (!ack_msg_opt) {
        LOG_ERROR("Failed to deserialize ACK message");
        return Result(LoraMesherErrorCode::kSerializationError,
                      "Failed to deserialize ACK message");
    }

    const DataMessage::View& ack_msg = *ack_msg_opt;
    AddressType next_hop = ack_msg.next_hop;
    AddressType final_dest = ack_msg.destination;
    AddressType acker = ack_msg.source;
    uint8_t ttl = ack_msg.ttl;

    if (acker == host_.node_address) {
        return Result::Success();
    }

    // Link-layer filter: only act on ACKs for which we are the next hop.
    if (next_hop != host_.node_address) {
        return Result::Success();
    }

    if (final_dest == host_.node_address) {
        auto ack = AckPayload::Deserialize(ack_msg.payload);
        if (!ack) {
            LOG_ERROR("Malformed ACK payload from 0x%04X", acker);
            return Result(LoraMesherErrorCode::kSerializationError,
                          "Malformed ACK payload");
        }
        // Every acknowledgement carries a round-trip sample, even one that
        // arrives after the message was given up on.
        RecordRttSample(acker, ack->echo_timestamp);
        bool matched = RunLocked([&]() {
            reliability::MessageId id{host_.node_address, ack->acked_seq,
                                      acker};
            if (ack->WasGroup()) {
                const GroupWindow* window = FindGroupWindow(ack->acked_seq);
                if (window == nullptr) {
                    return false;
                }
                id.dest = window->group;
            }
            return reliable_.OnAck(id, acker, ack->echo_timestamp);
        });
        LOG_DEBUG("ACK from 0x%04X for seq=%u matched=%d", acker,
                  ack->acked_seq, matched);
        return Result::Success();
    }

    // Forward the ACK toward the original sender.
    if (ttl <= 1) {
        LOG_WARNING("ACK TTL expired toward 0x%04X, dropping", final_dest);
        return Result::Success();
    }
    return host_.forward_data_frame(message);
}

void ReliableMessaging::ProcessReliableTimers() {
    RunLocked([this]() {
        reliable_.Tick();
        CloseExpiredGroupWindows();
    });
}

ReliableMessaging::GroupWindow* ReliableMessaging::FindGroupWindow(
    uint8_t seq) {
    for (auto& window : group_windows_) {
        if (window.valid && window.seq == seq) {
            return &window;
        }
    }
    return nullptr;
}

void ReliableMessaging::CloseExpiredGroupWindows() {
    uint32_t now = host_.now_ms();
    for (auto& window : group_windows_) {
        if (window.valid && utils::TimeReached(now, window.deadline_ms)) {
            window.valid = false;
            reliable_.CloseGroup(
                {host_.node_address, window.seq, window.group});
        }
    }
}

void ReliableMessaging::OnReliableOutcome(
    const reliability::DeliveryResult& result) {
    if (IsGroupAddress(result.id.dest) &&
        result.outcome != reliability::Outcome::Delivered) {
        // The group send has ended; its acknowledgement window is free.
        GroupWindow* window = FindGroupWindow(result.id.seq);
        if (window != nullptr && window->group == result.id.dest) {
            window->valid = false;
        }
    }
    QueueOutcome(result);
}

void ReliableMessaging::QueueOutcome(
    const reliability::DeliveryResult& result) {
    if (outcome_batch_ == nullptr ||
        outcome_batch_->count >= outcome_batch_->results.size()) {
        LOG_ERROR("Reliable outcome for seq=%u dropped", result.id.seq);
        return;
    }
    outcome_batch_->results[outcome_batch_->count++] = result;
}

void ReliableMessaging::CaptureResumeState(
    storage::ResumeSnapshot& snapshot) const {
    std::lock_guard<std::mutex> lock(mutex_);
    snapshot.network.stream_epoch = stream_epoch_;
    snapshot.sequence_streams.clear();
    for (const auto& stream : seq_streams_) {
        if (stream.valid) {
            snapshot.sequence_streams.push_back({stream.dest, stream.next});
        }
    }
    snapshot.group_next_sequence.reset();
    if (group_stream_started_) {
        snapshot.group_next_sequence = group_next_seq_;
    }
    snapshot.delivery_streams = delivery_windows_.GetStreams();
    snapshot.pending_reliable = reliable_.GetPending();
    for (auto& pending : snapshot.pending_reliable) {
        if (!IsGroupAddress(pending.destination)) {
            continue;
        }
        for (const auto& window : group_windows_) {
            if (window.valid && window.seq == pending.sequence &&
                window.group == pending.destination) {
                pending.window_deadline_ms = window.deadline_ms;
            }
        }
    }
}

Result ReliableMessaging::ApplyResumeState(
    const storage::ResumeSnapshot& snapshot) {
    const auto& streams = snapshot.sequence_streams;
    if (streams.size() > kMaxSeqStreams) {
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "Too many sequence streams");
    }
    for (size_t i = 0; i < streams.size(); ++i) {
        if (!IsUnicastAddress(streams[i].destination) ||
            streams[i].destination == host_.node_address) {
            return Result(LoraMesherErrorCode::kInvalidParameter,
                          "Sequence stream to a non-unicast destination");
        }
        for (size_t j = 0; j < i; ++j) {
            if (streams[j].destination == streams[i].destination) {
                return Result(LoraMesherErrorCode::kInvalidParameter,
                              "Duplicate sequence stream");
            }
        }
    }
    reliability::DeliveryWindows windows;
    if (!windows.RestoreStreams(snapshot.delivery_streams)) {
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "Invalid delivery windows");
    }

    std::lock_guard<std::mutex> lock(mutex_);
    seq_streams_.fill(SeqStream{});
    for (size_t i = 0; i < streams.size(); ++i) {
        seq_streams_[i] = {true, streams[i].destination, streams[i].next};
    }
    group_stream_started_ = snapshot.group_next_sequence.has_value();
    group_next_seq_ = snapshot.group_next_sequence.value_or(0);
    stream_epoch_ = snapshot.network.stream_epoch;
    delivery_windows_ = windows;
    return Result::Success();
}

void ReliableMessaging::ResumeOpenMessages(
    const storage::ResumeSnapshot& snapshot) {
    RunLocked([&]() {
        for (const auto& pending : snapshot.pending_reliable) {
            const bool group = IsGroupAddress(pending.destination);
            GroupWindow* window = nullptr;
            if (group && FindGroupWindow(pending.sequence) == nullptr) {
                for (auto& candidate : group_windows_) {
                    if (!candidate.valid) {
                        window = &candidate;
                        break;
                    }
                }
            }
            if ((group && window == nullptr) ||
                !reliable_.Restore(host_.node_address, pending)) {
                ReportEnded(pending);
                continue;
            }
            if (window != nullptr) {
                *window = {true, pending.sequence, pending.destination,
                           pending.window_deadline_ms};
            }
        }
    });
}

void ReliableMessaging::AbandonOpenMessages(
    const storage::ResumeSnapshot& snapshot) {
    RunLocked([&]() {
        for (const auto& pending : snapshot.pending_reliable) {
            ReportEnded(pending);
        }
    });
}

void ReliableMessaging::ReportEnded(const storage::PendingReliable& pending) {
    const bool group = IsGroupAddress(pending.destination);
    QueueOutcome({{host_.node_address, pending.sequence, pending.destination},
                  group ? reliability::Outcome::GroupWindowClosed
                        : reliability::Outcome::Failed,
                  0,
                  0,
                  static_cast<uint8_t>(pending.responders.size())});
}

void ReliableMessaging::Reset() {
    RunLocked([this]() {
        reliable_.AbortAll();
        group_windows_.fill(GroupWindow{});
    });
}

void ReliableMessaging::SetDeliveryCallback(
    reliability::DeliveryCallback callback) {
    std::lock_guard<std::mutex> lock(mutex_);
    delivery_callback_ = std::move(callback);
}

size_t ReliableMessaging::GetReliablePendingCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return reliable_.PendingCount();
}

}  // namespace lora_mesh
}  // namespace protocols
}  // namespace loramesher
