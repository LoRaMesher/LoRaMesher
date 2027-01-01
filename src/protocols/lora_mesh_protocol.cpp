/**
 * @file lora_mesh_protocol.cpp
 * @brief Refactored implementation of LoRaMesh protocol using services
 */

#include "protocols/lora_mesh_protocol.hpp"
#include "lora_mesh_protocol.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <limits>
#include <string>

#include "os/os_port.hpp"
#include "protocols/lora_mesh/routing/distance_vector_routing_table.hpp"
#include "protocols/lora_mesh/services/slot_plan.hpp"
#include "protocols/lora_mesh/services/slot_tx_budget.hpp"
#include "security/join_challenge.hpp"
#include "security/nvs_security_store.hpp"
#include "types/messages/loramesher/data_header.hpp"
#include "types/messages/loramesher/join_request_header.hpp"
#include "types/messages/message_type.hpp"
#include "types/radio/radio_event.hpp"
#include "types/storage/resume_snapshot_codec.hpp"
#include "types/storage/snapshot_codec.hpp"
#include "utils/task_monitor.hpp"
#include "utils/time_utils.hpp"

namespace {
using namespace loramesher::types::protocols::lora_mesh;

/// Size of the frame a discovery slot is laid out for. Join requests are the
/// frames that contend in a discovery slot, so every sender sizes the subslot
/// layout by a join request and all of them divide the slot the same way
/// whatever message each one sends.
constexpr uint8_t kDiscoveryLayoutFrameSize = static_cast<uint8_t>(
    loramesher::BaseHeader::Size() +
    loramesher::JoinRequestHeader::JoinRequestFieldsSize());

/// The largest join frame in authenticated mode: the last hop of a join
/// answer with its timing proof and its tag. It is one byte longer than a
/// join request with its challenge and its tag.
constexpr uint8_t kDiscoveryLayoutFrameSizeAuthenticated = static_cast<uint8_t>(
    kDiscoveryLayoutFrameSize + loramesher::security::kChallengeSize +
    loramesher::security::kTagSize + 1);

/// Superframes in a row with frames of the other kind before the event
constexpr uint8_t kOtherKindSuperframes = 3;

/// Clock error of a light sleep timed by a sleep clock that is not
/// calibrated: larger than any guard time, so the node listens to whole
/// slots until its next sync beacon
constexpr uint32_t kUnknownSleepErrorMs = 1000000;
}  // namespace

namespace loramesher {
namespace protocols {

LoRaMeshProtocol::LoRaMeshProtocol()
    : Protocol(ProtocolType::kLoraMesh),
      protocol_task_handle_(nullptr),
      radio_event_queue_(nullptr),
      protocol_notification_queue_(nullptr),
      slot_transition_queue_(nullptr) {}

LoRaMeshProtocol::~LoRaMeshProtocol() {
    LOG_DEBUG("LoRaMeshProtocol destructor called");

    // Stop the protocol task first: while it runs it may restart the
    // superframe. Parking the superframe task then ensures no slot callback
    // is in flight when the callbacks and queues go away.
    ShutdownProtocolTask();
    if (superframe_service_ && superframe_service_->IsRunning()) {
        superframe_service_->StopSuperframe();
    }

    // Clear callbacks to prevent use-after-free
    UnwireCallbacks();
    if (network_service_) {
        network_service_->SetStateChangeCallback(nullptr);
    }

    // Clean up radio event queue
    if (radio_event_queue_) {
        DrainRadioEventQueue();
        GetRTOS().DeleteQueue(radio_event_queue_);
        radio_event_queue_ = nullptr;
    }

    // Clean up protocol notification queue
    if (protocol_notification_queue_) {
        GetRTOS().DeleteQueue(protocol_notification_queue_);
        protocol_notification_queue_ = nullptr;
    }

    // Clean up slot transition queue
    if (slot_transition_queue_) {
        GetRTOS().DeleteQueue(slot_transition_queue_);
        slot_transition_queue_ = nullptr;
    }

    // Clear hardware reference
    hardware_.reset();

    LOG_DEBUG("LoRaMeshProtocol destructor completed");

    // Clear services
    message_queue_service_.reset();
    superframe_service_.reset();
    network_service_.reset();
}

Result LoRaMeshProtocol::Init(
    std::shared_ptr<hardware::IHardwareManager> hardware,
    AddressType node_address) {
    // The protocol task and services exist once; a repeated Init() must not
    // create a second task bound to the same instance
    if (protocol_task_handle_) {
        if (hardware == hardware_ && node_address == node_address_) {
            return Result::Success();
        }
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Protocol already initialized");
    }

    hardware->SetLocalAddress(node_address);

    // Initialize hardware
    Result hw_result = hardware->Initialize();
    if (!hw_result) {
        LOG_ERROR("Hardware initialization failed: %s",
                  hw_result.GetErrorMessage().c_str());
        return hw_result;
    }

    // Store hardware reference and node address
    hardware_ = hardware;
    node_address_ = node_address;

    // Create message queue service
    message_queue_service_ = std::make_shared<lora_mesh::MessageQueueService>(
        service_config_.message_queue_size);

    // Create superframe service
    superframe_service_ = std::make_shared<lora_mesh::SuperframeService>();
    superframe_service_->SetNodeAddress(node_address);

    // Create distance vector routing table; NetworkService::Configure applies
    // the configured node limit.
    auto routing_table =
        std::make_unique<lora_mesh::DistanceVectorRoutingTable>(
            node_address, lora_mesh::INetworkService::NetworkConfig{}
                              .slots.max_network_nodes);

    // Create network service
    network_service_ = std::make_shared<lora_mesh::NetworkService>(
        node_address, message_queue_service_, superframe_service_, hardware_,
        std::move(routing_table));

    // Initialize radio event queue
    radio_event_queue_ =
        GetRTOS().CreateQueue(RADIO_QUEUE_SIZE, sizeof(QueuedRadioEvent));
    if (!radio_event_queue_) {
        return Result(LoraMesherErrorCode::kConfigurationError,
                      "Failed to create radio event queue");
    }

    // Initialize protocol notification queue for event-driven operation
    protocol_notification_queue_ = GetRTOS().CreateQueue(
        PROTOCOL_NOTIFICATION_QUEUE_SIZE, sizeof(ProtocolNotificationType));
    if (!protocol_notification_queue_) {
        return Result(LoraMesherErrorCode::kConfigurationError,
                      "Failed to create protocol notification queue");
    }

    // Initialize slot transition data queue (decouples superframe task from protocol task)
    slot_transition_queue_ =
        GetRTOS().CreateQueue(4, sizeof(SlotTransitionData));
    if (!slot_transition_queue_) {
        return Result(LoraMesherErrorCode::kConfigurationError,
                      "Failed to create slot transition queue");
    }

    BindNetworkServiceCallbacks();

    if (!task_gate_.IsValid()) {
        return Result(LoraMesherErrorCode::kMemoryError,
                      "Failed to create protocol task synchronization");
    }

    // Create main protocol task; it parks until Start()
    bool task_created =
        GetRTOS().CreateTask(ProtocolTaskFunction, "LoRaMeshMain",
                             config::TaskConfig::kProtocolMainStackSize, this,
                             TASK_PRIORITY, &protocol_task_handle_);

    if (!task_created) {
        return Result(LoraMesherErrorCode::kConfigurationError,
                      "Failed to create protocol task");
    }

    if (!task_gate_.WaitParked(kTaskStartTimeoutMs)) {
        return Result(LoraMesherErrorCode::kTimeout,
                      "Protocol task did not start");
    }

    // Apply default configuration
    config_ = LoRaMeshProtocolConfig(node_address);
#ifdef DEBUG
    service_config_ = CreateServiceConfigForTest(config_);
#else
    service_config_ = CreateServiceConfig(config_);
#endif  // DEBUG

    LOG_INFO("LoRaMesh protocol initialized for node 0x%04X", node_address_);

    return Result::Success();
}

void LoRaMeshProtocol::BindNetworkServiceCallbacks() {
    network_service_->SetRouteUpdateCallback(
        [](bool updated, AddressType dest, AddressType next_hop, uint8_t hops) {
            LOG_DEBUG("Route %s: dest=0x%04X via=0x%04X hops=%d",
                      updated ? "updated" : "removed", dest, next_hop, hops);
        });

    // Wake up the protocol task immediately on a state change
    network_service_->SetStateChangeCallback(
        [this](lora_mesh::INetworkService::ProtocolState new_state) {
            OnStateChange(new_state);
        });
}

Result LoRaMeshProtocol::WireCallbacks() {
    // Radio callback: hand events to the protocol task
    Result result =
        hardware_->setActionReceive([this](radio::RadioEventPtr event) {
            if (!event) {
                LOG_WARNING("Received null radio event");
                return;
            }

            if (!radio_event_queue_) {
                LOG_ERROR("Radio event queue not initialized");
                return;
            }

            // The queue copies the detached owner. The protocol task
            // attaches it again.
            QueuedRadioEvent queued = utils::Detach(std::move(event));
            if (GetRTOS().SendToQueue(radio_event_queue_, &queued, 10) !=
                os::QueueResult::kOk) {
                LOG_ERROR("Failed to send radio event to queue");
                utils::Attach(queued).reset();
                return;
            }

            // Notify protocol task that radio event is available
            NotifyProtocolTask(ProtocolNotificationType::RADIO_EVENT);
        });

    if (!result) {
        return result;
    }

    // Superframe callback: post slot data to the queue and notify the protocol
    // task. Non-blocking so the superframe timing task is never stalled by
    // protocol processing (e.g. subslot delay + radio TX ~900ms).
    superframe_service_->SetSuperframeCallback(
        [this](uint16_t slot, bool new_superframe) {
            SlotTransitionData data{slot, new_superframe,
                                    superframe_service_->GetTimeInSlot(),
                                    superframe_service_->GetScheduleEpoch()};
            GetRTOS().SendToQueue(slot_transition_queue_, &data, 0);
            NotifyProtocolTask(ProtocolNotificationType::SLOT_TRANSITION);
        });

    return Result::Success();
}

void LoRaMeshProtocol::UnwireCallbacks() {
    if (hardware_) {
        hardware_->setActionReceive(nullptr);
    }
    if (superframe_service_) {
        superframe_service_->SetSuperframeCallback(nullptr);
    }
}

Result LoRaMeshProtocol::Configure(const LoRaMeshProtocolConfig& config) {
    // Validate configuration
    std::string validation_error = config.Validate();
    if (!validation_error.empty()) {
        return Result(LoraMesherErrorCode::kInvalidParameter, validation_error);
    }

    // Store configuration
    config_ = config;
    pending_role_.store(config.getNodeRole(), std::memory_order_release);

    // A network key turns the authenticated mode on
    const bool authenticated =
        config.getSecurityMode() == security::SecurityMode::kAuthenticated;
    if (authenticated) {
        Result security_result = ConfigureSecurity();
        if (!security_result) {
            return security_result;
        }
    } else {
        security_engine_.reset();
    }

    // Cap max_packet_size to the physical SF-safe limit for the live radio
    // settings. A value above the cap (or the 255 default) is clamped so it
    // can never produce a slot duration the radio cannot transmit within.
    if (hardware_) {
        uint8_t sf = hardware_->getSpreadingFactor();
        float bw_khz = hardware_->getBandwidth();
        uint8_t requested = config_.getMaxPacketSize();
        bool user_set = config_.IsMaxPacketSizeUserSet();
        uint8_t sf_safe = config_.ApplySfDerivedDefaults(sf, bw_khz);
        if (user_set && requested > sf_safe) {
            LOG_WARNING(
                "max_packet_size %u exceeds SF%u/BW%.0fkHz physical cap %u; "
                "clamped to %u",
                static_cast<unsigned>(requested), static_cast<unsigned>(sf),
                static_cast<double>(bw_khz), static_cast<unsigned>(sf_safe),
                static_cast<unsigned>(sf_safe));
        }
        if (authenticated) {
            // The slot follows from the largest packet and must hold the
            // frames of the mode
            const uint8_t configured = config_.getMaxPacketSize();
            const uint8_t needed = lora_mesh::AuthenticatedMaxPacketSize(
                configured, sf_safe, config_.getGuardTime(),
                [this](uint8_t size) { return hardware_->getTimeOnAir(size); });
            if (needed != configured) {
                config_.max_packet_size_ = needed;
                LOG_WARNING(
                    "Authenticated mode: max_packet_size raised from %u to "
                    "%u so that a slot holds the frames of the mode",
                    static_cast<unsigned>(configured),
                    static_cast<unsigned>(needed));
            }
        }
    }

#ifdef DEBUG
    service_config_ = CreateServiceConfigForTest(config_);
#else
    service_config_ = CreateServiceConfig(config_);
#endif  // DEBUG

    // Configure network service
    lora_mesh::INetworkService::NetworkConfig net_config =
        service_config_.network_config;
    net_config.node_address = config.getNodeAddress();
    net_config.node_role = config.getNodeRole();
    net_config.log_routing_capabilities = config.getLogRoutingCapabilities();
    net_config.routing_log = config.getRoutingLog();
    net_config.routing_log_table_interval_ms =
        config.getRoutingLogTableIntervalMs();
    net_config.link_quality_ewma_alpha = config.getLinkQualityEwmaAlpha();
    net_config.consecutive_missed_for_inactivation =
        config.getConsecutiveMissedForInactivation();
    net_config.min_consecutive_for_reactivation =
        config.getMinConsecutiveForReactivation();
    net_config.frame_overhead =
        authenticated ? static_cast<uint8_t>(security::kTagSize) : 0;
    net_config.sync_subslots = config.getSyncBeaconSubslotConfig();
    net_config.sleep_clock_ppm = config.getDeepSleepPolicy().clock_drift_ppm;
    net_config.sleep_clock_calibrated_ppm =
        config.getDeepSleepPolicy().calibrated_drift_ppm;

    Result result = network_service_->Configure(net_config);
    if (!result) {
        LOG_ERROR("Failed to configure network service: %s",
                  result.GetErrorMessage().c_str());
        return result;
    }
    network_service_->SetSecurityEngine(security_engine_);
    if (hardware_) {
        hardware_->SetAcceptProtectedFrames(authenticated);
    }

    // Configure message queue size
    message_queue_service_->SetMaxQueueSize(service_config_.message_queue_size);

    // Set power management callbacks from config
    if (config.getPrepareSleepCallback()) {
        prepare_sleep_callback_ = config.getPrepareSleepCallback();
    }
    if (config.getWakeUpCallback()) {
        wake_up_callback_ = config.getWakeUpCallback();
    }

    const auto store = config.getStateStore();
    if (config.getDeepSleepPolicy().enabled &&
        (!store || !store->AllowsFrequentWrites())) {
        LOG_WARNING(
            "Deep sleep disabled: it needs a state store that allows a write "
            "before every sleep (RtcStateStore)");
    } else if (Result fits = CheckResumeStateCapacity(config); !fits) {
        LOG_WARNING("%s", fits.GetErrorMessage().c_str());
    }

    // Set node capabilities from config
    if (config.getNodeCapabilities() != 0) {
        network_service_->SetLocalNodeCapabilities(
            config.getNodeCapabilities());
    }

    // The radio event task waits with a timeout from here on, so that it
    // can feed the watchdog once Start() has checked the timeout
    if (config.getTaskWatchdog().enabled && hardware_) {
        hardware_->PrepareTaskWatchdog();
    }

    return Result::Success();
}

Result LoRaMeshProtocol::ConfigureSecurity() {
#if !LORAMESHER_ENABLE_AUTHENTICATED_MODE
    // The node does not start without the protection it was asked for
    config_.network_key_.Clear();
    return Result(LoraMesherErrorCode::kSecurityNotBuilt,
                  "This build has no authenticated mode: compile with "
                  "LORAMESHER_ENABLE_AUTHENTICATED_MODE=1");
#else
    security::Key128 key{};
    if (!config_.network_key_.Take(key)) {
        // A second Configure() finds the key consumed and keeps the state
        // derived from it
        if (security_engine_) {
            return Result::Success();
        }
        return Result(LoraMesherErrorCode::kSecurityNotConfigured,
                      "Authenticated mode needs a network key");
    }
    std::shared_ptr<security::ISecurityStore> store =
        config_.getSecurityStore();
#if defined(ESP_PLATFORM)
    if (!store) {
        store = std::make_shared<security::NvsSecurityStore>();
    }
#endif
    Result result = Result::Success();
    if (!store) {
        result = Result(LoraMesherErrorCode::kSecurityNotConfigured,
                        "Authenticated mode needs a security store");
    } else {
        auto engine =
            std::make_shared<security::SecurityEngine>(node_address_, store);
        // A record that is replaced starts from a random boot number
        const bool recovery = config_.getSecurityRecordRecovery();
        // A new record starts its boot number and its first term at
        // random places
        const uint32_t random_boot = GetRTOS().GetRandom();
        const uint32_t random_term = GetRTOS().GetRandom();
        result = engine->Init(key, recovery, random_boot, random_term);
        if (result) {
            security_record_replaced_ = engine->RecordWasReplaced();
            engine->SetEventCallback(
                [this](security::SecurityEvent event, uint32_t value) {
                    if (security_event_callback_) {
                        security_event_callback_(event, value);
                    }
                });
            security_engine_ = std::move(engine);
        }
    }
    security::EraseKey(key);
    return result;
#endif  // LORAMESHER_ENABLE_AUTHENTICATED_MODE
}

void LoRaMeshProtocol::SetSecurityEventCallback(
    security::SecurityEventCallback callback) {
    security_event_callback_ = std::move(callback);
}

security::SecurityMode LoRaMeshProtocol::GetSecurityMode() const {
    return security_engine_ ? security::SecurityMode::kAuthenticated
                            : security::SecurityMode::kDisabled;
}

security::SecurityStats LoRaMeshProtocol::GetSecurityStats() const {
    security::SecurityStats stats;
    if (security_engine_) {
        stats = security_engine_->GetStats();
        // The protocol task seals and checks every frame
        if (protocol_task_handle_) {
            stats.seal_task_stack_free =
                GetRTOS().getTaskStackWatermark(protocol_task_handle_);
        }
    }
    if (hardware_) {
        // Frames the radio refused before they reached the protocol
        const radio::ProtectedFrameDrops drops =
            hardware_->GetProtectedFrameDrops();
        stats.rx_protected_dropped += drops.refused;
        stats.rx_malformed += drops.malformed;
    }
    return stats;
}

size_t LoRaMeshProtocol::FrameOverhead() const {
    return security_engine_ ? security::kTagSize : 0;
}

size_t LoRaMeshProtocol::OnAirSize(const BaseMessage& message) const {
    size_t size = message.GetTotalSize() + FrameOverhead();
    if (security_engine_ && message.GetType() == MessageType::SYNC_BEACON) {
        // The tag of a beacon is the long one
        size += security::kBeaconTagSize - security::kTagSize;
    }
    if (security_engine_ && message.GetType() == MessageType::JOIN_RESPONSE) {
        // The last hop of a join answer carries the timing proof
        size += security::kTimingEchoSize;
    }
    return size;
}

size_t LoRaMeshProtocol::GetMaxDataPayloadSize() const {
    const size_t overhead =
        BaseHeader::Size() + DataHeader::DataFieldsSize() + FrameOverhead();
    const size_t max_packet_size = config_.getMaxPacketSize();
    return max_packet_size > overhead ? max_packet_size - overhead : 0;
}

uint8_t LoRaMeshProtocol::TagCheckCap(
    SlotAllocation::SlotType slot_type) const {
    uint8_t subslots = 1;
    switch (slot_type) {
        case SlotAllocation::SlotType::SYNC_BEACON_RX:
        case SlotAllocation::SlotType::SYNC_BEACON_TX:
            subslots = config_.getSyncBeaconSubslotConfig().num_subslots;
            break;
        case SlotAllocation::SlotType::DISCOVERY_RX:
        case SlotAllocation::SlotType::DISCOVERY_TX:
            subslots = config_.getDiscoverySubslotConfig().num_subslots;
            break;
        default:
            break;
    }
    const size_t cap = static_cast<size_t>(std::max<uint8_t>(subslots, 1)) + 1;
    return static_cast<uint8_t>(
        std::min<size_t>(cap, security::TimeGate::kCacheCapacity));
}

uint32_t LoRaMeshProtocol::StartLimitMs(
    SlotAllocation::SlotType slot_type) const {
    const uint32_t guard_ms = config_.getGuardTime();
    if (!security_engine_ || guard_ms == 0 ||
        (slot_type != SlotAllocation::SlotType::RX &&
         slot_type != SlotAllocation::SlotType::CONTROL_RX)) {
        return 0;
    }
    // The sender waits one guard time after its slot start and may start
    // up to the latency budget later. A second guard time covers the error
    // between two clocks that follow the same beacons, and the node's
    // lateness bound covers how late its own slot start can be.
    const uint32_t slot_ms =
        superframe_service_ ? superframe_service_->GetSlotDuration() : 0;
    const uint32_t sender_limit =
        lora_mesh::SenderStartLimitMs(guard_ms, slot_ms);
    if (sender_limit == 0) {
        return 0;
    }
    const uint64_t bound =
        security::LatenessBoundMs(security_engine_->timing(), guard_ms);
    const uint64_t limit =
        static_cast<uint64_t>(sender_limit) + guard_ms + bound;
    // A limit that reaches the slot end limits nothing
    return limit < slot_ms ? static_cast<uint32_t>(limit) : 0;
}

void LoRaMeshProtocol::TrackOtherKindFrames() {
    // A node with the mode on counts the plain frames it drops, a node with
    // the mode off the tagged ones
    const security::SecurityStats stats = GetSecurityStats();
    const uint32_t drops =
        security_engine_ ? stats.rx_plain_dropped : stats.rx_protected_dropped;
    if (drops == other_kind_drops_seen_) {
        other_kind_superframes_ = 0;
        return;
    }
    other_kind_drops_seen_ = drops;
    if (other_kind_superframes_ < kOtherKindSuperframes) {
        ++other_kind_superframes_;
    }
    if (other_kind_superframes_ >= kOtherKindSuperframes &&
        !other_kind_event_raised_) {
        other_kind_event_raised_ = true;
        if (security_event_callback_) {
            security_event_callback_(
                security_engine_
                    ? security::SecurityEvent::kPlainNetworkOnChannel
                    : security::SecurityEvent::kProtectedNetworkOnChannel,
                drops);
        }
    }
}

Result LoRaMeshProtocol::SendOrKeepQueued(SlotAllocation::SlotType slot_type,
                                          MessagePtr stored) {
    // The radio took a frame while this one waited for its start time: this
    // one goes back to its queue for the node's next slot
    if (TransmitStillInTheAir()) {
        return message_queue_service_->RequeueMessage(slot_type,
                                                      std::move(stored));
    }
    // The frame leaves the queue as a message with full-size storage, so
    // its pre-send callback can write to it
    BaseMessage message = stored->ToBaseMessage();
    message.InvokePreSendCallback();
    if (!security_engine_) {
        return SendToRadio(message);
    }

    auto frame = message.Serialize();
    if (!frame) {
        return Result(LoraMesherErrorCode::kSerializationError,
                      "Failed to serialize a frame for sealing");
    }
    const uint32_t airtime_ms = hardware_->getTimeOnAir(
        static_cast<uint8_t>(security::SealedFrameSize(*frame)));
    // The tick at which the frame starts on the air: a join request is
    // timed from it, and so is the age in the answer to one
    const uint32_t tx_start_ms =
        GetRTOS().getTickCount() + lora_mesh::kTxStartLatencyCompMs;
    switch (security_engine_->Seal(*frame, tx_start_ms, airtime_ms)) {
        case security::SealStatus::kSealed:
            break;
        case security::SealStatus::kRefused: {
            LOG_DEBUG("Frame of type 0x%02X not sealed now, queued again",
                      static_cast<unsigned>(message.GetType()));
            // The frame keeps its place in the queue. The discovery queue
            // holds election claims and join frames, which are let through
            // at different times: there the frame goes to the end, so a
            // frame that has to wait does not hold back one that may leave.
            Result requeue_result =
                slot_type == SlotAllocation::SlotType::DISCOVERY_TX
                    ? message_queue_service_->RequeueMessage(slot_type,
                                                             std::move(stored))
                    : message_queue_service_->RequeueMessageFirst(
                          slot_type, std::move(stored));
            if (!requeue_result) {
                LOG_ERROR("Failed to re-queue a frame that was not sealed: %s",
                          requeue_result.GetErrorMessage().c_str());
            }
            return Result::Success();
        }
        case security::SealStatus::kDropped:
        default:
            LOG_WARNING("Frame of type 0x%02X dropped: it cannot be sealed",
                        static_cast<unsigned>(message.GetType()));
            return Result::Success();
    }

    auto sealed = BaseMessage::CreateFromSerialized(*frame, true);
    if (!sealed) {
        return Result(LoraMesherErrorCode::kSerializationError,
                      "Sealed frame cannot be parsed");
    }
    // The line has the addresses as they are before the frame is encrypted
    return SendToRadio(*sealed, &message);
}

void LoRaMeshProtocol::DispatchReceivedMessage(const BaseMessage& message,
                                               uint32_t reception_timestamp,
                                               float rssi, float snr) {
    // The schedule position is read before the frame is processed: a sync
    // beacon moves the schedule
    utils::PacketLogRecord record;
    const bool log_packet = PacketLogEnabled();
    if (log_packet) {
        record.received = true;
        record.time_ms = reception_timestamp;
        record.rssi_dbm = rssi;
        record.snr_db = snr;
        FillSchedulePosition(record);
    }
    // The tick at which the frame ended on the air
    reception_timestamp -= lora_mesh::kRxReportLatencyIsFixed
                               ? lora_mesh::kRxReportLatencyCompMs
                               : hardware_->getFrameLatencyMs();
    if (!security_engine_) {
        if (log_packet) {
            utils::DescribePacket(message, record);
        }
        Result processed = network_service_->ProcessReceivedMessage(
            message, reception_timestamp, rssi, snr);
        if (log_packet) {
            record.result = static_cast<int>(processed.getErrorCode());
            utils::LogPacket(record);
        }
        return;
    }

    auto frame = message.Serialize();
    if (!frame) {
        security_engine_->CountMalformed(1);
        return;
    }
    const uint32_t airtime_ms =
        hardware_->getTimeOnAir(static_cast<uint8_t>(frame->size()));
    const size_t air_size = frame->size();
    const unsigned air_type =
        air_size > 4 ? static_cast<unsigned>((*frame)[4]) : 0u;
    const security::OpenStatus status =
        security_engine_->Open(*frame, reception_timestamp, airtime_ms,
                               tag_check_cap_, start_limit_ms_);
    if (status != security::OpenStatus::kAccepted) {
        // The addresses of a frame that was not opened are not known: the
        // line has its type byte and its size, and why it was not opened
        LOG_INFO(
            "PKT_RX_REFUSED type=0x%02X size=%u rssi=%.1f snr=%.1f "
            "reason=%s",
            air_type, static_cast<unsigned>(air_size),
            static_cast<double>(rssi), static_cast<double>(snr),
            security::OpenStatusName(status));
        return;
    }
    auto plain = BaseMessage::CreateFromSerialized(*frame);
    if (!plain) {
        security_engine_->CountMalformed(1);
        return;
    }
    // The line has the decrypted addresses, and the type, the size and the
    // frame identifier of the frame on air
    if (log_packet) {
        utils::DescribePacket(*plain, record);
        record.type = static_cast<uint8_t>(air_type);
        record.size = air_size;
        record.frame_id = utils::FrameId(message);
    }
    Result processed = network_service_->ProcessReceivedMessage(
        *plain, reception_timestamp, rssi, snr);
    if (log_packet) {
        record.result = static_cast<int>(processed.getErrorCode());
        utils::LogPacket(record);
    }
}

Result LoRaMeshProtocol::Start() {
    if (!hardware_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Hardware not initialized");
    }
    if (!protocol_task_handle_ || !radio_event_queue_ ||
        !protocol_notification_queue_ || !slot_transition_queue_) {
        return Result(LoraMesherErrorCode::kNotInitialized,
                      "Protocol not initialized");
    }

    // Completing a pending stop would make the protocol task wait for itself
    if (task_gate_.IsCurrentTask()) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Start() cannot be called from the protocol task; call "
                      "it from another task");
    }

    std::lock_guard<std::mutex> lock(lifecycle_mutex_);
    if (started_) {
        if (!stop_pending_) {
            return Result::Success();
        }
        // Complete the Stop() that timed out before starting again
        Result stop_result = StopLocked();
        if (!stop_result) {
            return stop_result;
        }
    }

    LOG_DEBUG("Starting LoRaMesh protocol... for node 0x%04X", node_address_);

    if (security_record_replaced_) {
        // Reported once, at the first start after the record was replaced
        security_record_replaced_ = false;
        LOG_WARNING("Security record replaced: this node has no term left");
        if (security_event_callback_) {
            security_event_callback_(
                security::SecurityEvent::kSecurityRecordReplaced, 0);
        }
    }

    DrainProtocolQueues();
    SetUpMessagePool();
    network_service_->ReserveWorkingMemory();
    SelectTransmitMode();

    Result result = WireCallbacks();
    if (!result) {
        LOG_ERROR("Failed to set radio callback: %s",
                  result.GetErrorMessage().c_str());
        return result;
    }

    // Start hardware
    result = hardware_->Start();
    if (!result) {
        LOG_ERROR("Failed to start hardware: %s",
                  result.GetErrorMessage().c_str());
        UnwireCallbacks();
        return result;
    }

    // A node resumed from deep sleep continues its superframe; otherwise
    // the superframe and discovery start, with any warm-restart state applied
    if (RestoreState() != StartMode::kResumed) {
        result = superframe_service_->StartSuperframe();
        if (!result) {
            LOG_ERROR("Failed to start superframe service: %s",
                      result.GetErrorMessage().c_str());
            RollbackStart();
            return result;
        }

        result = StartDiscovery();
        if (!result) {
            LOG_ERROR("Failed to start discovery: %s",
                      result.GetErrorMessage().c_str());
            RollbackStart();
            return result;
        }
    }

    // A role change requested while stopped was drained above
    if (pending_role_.load(std::memory_order_acquire) !=
        network_service_->GetNodeRole()) {
        NotifyProtocolTask(ProtocolNotificationType::ROLE_CHANGE_REQUEST);
    }

    if (network_service_->GetNodeRole() == NodeRole::AUTO) {
        LOG_WARNING(
            "Node role AUTO: if the Network Manager is lost, election can "
            "split the mesh into networks that stay separate. Set "
            "NETWORK_MANAGER on one node and NODE_ONLY on the others.");
    }

    if (config_.getTaskWatchdog().enabled) {
        result = StartTaskWatchdog();
        if (!result) {
            LOG_ERROR("%s", result.GetErrorMessage().c_str());
            RollbackStart();
            return result;
        }
    }

    task_gate_.RequestRun();
    started_ = true;

    LOG_INFO("LoRaMesh protocol started");
    return Result::Success();
}

size_t LoRaMeshProtocol::RequiredMessagePoolBlocks(size_t message_queue_size) {
    // Frames wait in four transmit queues: data, control, discovery and
    // sync beacon. Each can hold one message above its limit when a frame
    // that did not fit its slot is put back.
    constexpr size_t kTransmitQueues = 4;
    // One frame is with the radio task and one is taken out for sending
    constexpr size_t kInFlight = 2;
    return RADIO_QUEUE_SIZE + kTransmitQueues * (message_queue_size + 1) +
           kInFlight;
}

void LoRaMeshProtocol::SetUpMessagePool() {
    // A block has room for the largest frame of the configuration. The limit
    // was capped to what the radio settings can carry before.
    const size_t max_packet_size = config_.getMaxPacketSize();
    const size_t max_payload_size = max_packet_size > BaseHeader::Size()
                                        ? max_packet_size - BaseHeader::Size()
                                        : BaseMessage::kMaxPayloadSize;

    // The pool is kept across a restart: blocks of it may be in use. A pool
    // with no block in use is made again when the new configuration needs
    // larger blocks.
    if (message_pool_ && config_.getMessagePoolEnabled() &&
        message_pool_->GetMaxPayloadSize() < max_payload_size) {
        if (message_pool_->GetStats().messages.in_use == 0 &&
            message_pool_->GetStats().events.in_use == 0) {
            message_pool_.reset();
        } else {
            LOG_WARNING(
                "Message pool keeps blocks for %zu byte payloads, the "
                "configuration allows %zu",
                message_pool_->GetMaxPayloadSize(), max_payload_size);
        }
    }

    if (config_.getMessagePoolEnabled() && !message_pool_) {
        size_t blocks = config_.getMessagePoolBlocks();
        if (blocks == 0) {
            blocks =
                RequiredMessagePoolBlocks(service_config_.message_queue_size);
        }
        // One event per queued event, one being made, one being handled
        message_pool_ = std::make_shared<MessagePool>(
            blocks, RADIO_QUEUE_SIZE + 2, max_payload_size);
        LOG_INFO(
            "Message pool: %zu message blocks for %zu byte packets, %zu bytes",
            blocks, max_payload_size + BaseHeader::Size(),
            message_pool_->GetStats().storage_bytes);
    }
    message_queue_service_->SetMessagePool(message_pool_);
    hardware_->SetMessagePool(message_pool_);
}

MessagePoolStats LoRaMeshProtocol::GetMessagePoolStats() const {
    return message_pool_ ? message_pool_->GetStats() : MessagePoolStats{};
}

LoRaMeshProtocol::InterruptTransmitStats
LoRaMeshProtocol::GetInterruptTransmitStats() const {
    InterruptTransmitStats stats;
    if (hardware_) {
        const radio::TransmitStats radio_stats = hardware_->GetTransmitStats();
        stats.started = radio_stats.started;
        stats.completed = radio_stats.completed;
        stats.timed_out = radio_stats.timed_out;
    }
    stats.deferred = transmits_deferred_.load(std::memory_order_relaxed);
    return stats;
}

LoRaMeshProtocol::DutyHoldStats LoRaMeshProtocol::GetDutyHoldStats() const {
    DutyHoldStats stats;
    stats.held_frames = duty_held_frames_.load(std::memory_order_relaxed);
    stats.holding = duty_holding_.load(std::memory_order_relaxed);
    stats.discovery_airtime_ms = static_cast<uint32_t>(
        (discovery_ledger_.GetAirtimeUs(GetRTOS().getTickCount()) + 999u) /
        1000u);
    return stats;
}

void LoRaMeshProtocol::NoteFrameSent(size_t frame_size) {
    const uint32_t now = GetRTOS().getTickCount();
    const DutyCycleStatus status = hardware_->GetDutyCycleStatus();
    if (status.window_ms == 0) {
        // A hardware layer without a ledger
        return;
    }
    // The count of the discovery frames follows the window of the ledger
    if (discovery_ledger_.GetWindowMs() != status.window_ms) {
        DutyCycleConfig window;
        window.window_ms = status.window_ms;
        discovery_ledger_.Configure(window);
    }
    if (sending_discovery_frame_) {
        discovery_ledger_.Record(
            now,
            hardware_->getTimeOnAir(static_cast<uint8_t>(frame_size)) * 1000u);
        return;
    }

    // Beacons, routing frames and data are never held. When they alone
    // pass the limit the node keeps sending and says so once per window.
    const uint32_t discovery_ms =
        static_cast<uint32_t>(discovery_ledger_.GetAirtimeUs(now) / 1000u);
    const uint32_t fixed_ms =
        status.airtime_ms > discovery_ms ? status.airtime_ms - discovery_ms : 0;
    if (fixed_ms > status.budget_ms &&
        (!duty_warned_ || now - duty_warning_ms_ >= status.window_ms)) {
        duty_warned_ = true;
        duty_warning_ms_ = now;
        LOG_WARNING(
            "DUTY over limit: %" PRIu32 " ms on air in the last %" PRIu32
            " s in beacons, routing and data frames, the limit of %.2f %% "
            "allows %" PRIu32 " ms. This configuration cannot meet the limit.",
            fixed_ms, status.window_ms / 1000u,
            static_cast<double>(status.limit) * 100.0, status.budget_ms);
    }
}

bool LoRaMeshProtocol::DutyLimitAllowsDiscoveryFrame(uint8_t frame_size) {
    const uint32_t wait_ms = hardware_->GetTimeUntilFrameAllowed(frame_size);
    bool allowed = wait_ms == 0;
    if (!allowed) {
        // Holding helps only while the frames that are never held leave
        // room under the limit. When beacons, routing and data alone are
        // past it, a held frame would wait for ever and no node could
        // join: discovery slot frames are then sent as well.
        const DutyCycleStatus status = hardware_->GetDutyCycleStatus();
        const uint32_t discovery_ms = static_cast<uint32_t>(
            discovery_ledger_.GetAirtimeUs(GetRTOS().getTickCount()) / 1000u);
        const uint32_t fixed_ms = status.airtime_ms > discovery_ms
                                      ? status.airtime_ms - discovery_ms
                                      : 0;
        allowed = fixed_ms > status.budget_ms;
    }
    const bool was_holding = duty_holding_.load(std::memory_order_relaxed);
    if (!allowed) {
        duty_held_frames_.fetch_add(1, std::memory_order_relaxed);
        if (!was_holding) {
            duty_holding_.store(true, std::memory_order_relaxed);
            const DutyCycleStatus status = hardware_->GetDutyCycleStatus();
            LOG_INFO("DUTY hold start: %" PRIu32 " of %" PRIu32
                     " ms on air used, discovery slot frames wait, the next "
                     "one fits in %" PRIu32 " ms",
                     status.airtime_ms, status.budget_ms, wait_ms);
        }
    } else if (was_holding) {
        duty_holding_.store(false, std::memory_order_relaxed);
        const DutyCycleStatus status = hardware_->GetDutyCycleStatus();
        LOG_INFO("DUTY hold end: %" PRIu32 " of %" PRIu32
                 " ms on air used, %" PRIu32 " frames held since the start",
                 status.airtime_ms, status.budget_ms,
                 duty_held_frames_.load(std::memory_order_relaxed));
    }
    return allowed;
}

void LoRaMeshProtocol::SelectTransmitMode() {
    const TransmitMode mode = config_.getTransmitMode();
    const bool supported = hardware_->SupportsInterruptDrivenTransmit();
    interrupt_driven_transmit_ = mode == TransmitMode::kInterruptDriven ||
                                 (mode == TransmitMode::kAuto && supported);
    if (mode == TransmitMode::kInterruptDriven && !supported) {
        LOG_WARNING(
            "Interrupt-driven transmit is forced, and the radio does "
            "not report that it can end a transmission by interrupt");
    } else if (mode == TransmitMode::kAuto && !supported) {
        LOG_INFO(
            "Transmit blocks the protocol task: the radio cannot end a "
            "transmission by interrupt");
    }
    hardware_->SetInterruptDrivenTransmit(interrupt_driven_transmit_);
}

bool LoRaMeshProtocol::TransmitStillInTheAir() {
    if (!interrupt_driven_transmit_ || !hardware_->IsTransmitting()) {
        return false;
    }
    transmits_deferred_.fetch_add(1, std::memory_order_relaxed);
    return true;
}

void LoRaMeshProtocol::RollbackStart() {
    if (superframe_service_->IsRunning()) {
        superframe_service_->StopSuperframe();
    }
    superframe_service_->ResetForRestart();
    network_service_->ResetNetworkState();
    UnwireCallbacks();
    DrainProtocolQueues();
}

Result LoRaMeshProtocol::Stop() {
    // The protocol task would wait for itself to park
    if (task_gate_.IsCurrentTask()) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Stop()/Pause() cannot be called from the protocol "
                      "task; call it from another task");
    }

    std::lock_guard<std::mutex> lock(lifecycle_mutex_);
    return StopLocked();
}

Result LoRaMeshProtocol::StopLocked() {
    if (!started_) {
        return Result::Success();
    }

    LOG_DEBUG("Stopping LoRaMesh protocol... for node 0x%04X", node_address_);

    // Park the protocol task before the superframe: while it runs it may
    // restart the superframe to resynchronize.
    Result result = ParkProtocolTask();
    if (!result) {
        stop_pending_ = true;
        LOG_ERROR("Stop aborted: %s", result.GetErrorMessage().c_str());
        return result;
    }
    stop_pending_ = false;

    if (superframe_service_->IsRunning()) {
        superframe_service_->StopSuperframe();
    }
    superframe_service_->SetAutoAdvance(true);

    UnwireCallbacks();

    // Both tasks are parked: discard every piece of network state
    network_service_->ResetNetworkState();
    message_queue_service_->ClearAllQueues();
    superframe_service_->ResetForRestart();
    DrainProtocolQueues();
    in_subslotted_slot_ = false;
    in_rx_slot_ = false;

    started_ = false;
    LOG_INFO("LoRaMesh protocol stopped");
    return Result::Success();
}

Result LoRaMeshProtocol::ParkProtocolTask() {
    task_gate_.RequestPark();
    NotifyProtocolTask(ProtocolNotificationType::PAUSE);

    const uint32_t timeout_ms = StopTimeoutMs();
    if (!task_gate_.WaitParked(timeout_ms)) {
        return Result(LoraMesherErrorCode::kTimeout,
                      "Protocol task did not park within " +
                          std::to_string(timeout_ms) + " ms");
    }
    return Result::Success();
}

void LoRaMeshProtocol::ShutdownProtocolTask() {
    if (!protocol_task_handle_) {
        return;
    }

    task_gate_.RequestExit();
    NotifyProtocolTask(ProtocolNotificationType::SHUTDOWN);
    if (!task_gate_.WaitExited(StopTimeoutMs())) {
        LOG_ERROR("Protocol task did not exit within %" PRIu32
                  " ms; deleting it",
                  StopTimeoutMs());
    }

    GetRTOS().DeleteTask(protocol_task_handle_);
    protocol_task_handle_ = nullptr;
}

uint32_t LoRaMeshProtocol::StopTimeoutMs() const {
    uint32_t slot_duration_ms =
        superframe_service_ ? superframe_service_->GetSlotDuration() : 0;
    return std::max(kMinStopTimeoutMs, kStopTimeoutSlots * slot_duration_ms);
}

Result LoRaMeshProtocol::SendMessage(const BaseMessage& message) {
    if (!hardware_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Hardware not initialized");
    }

    // Determine message type and queue it appropriately
    SlotAllocation::SlotType slot_type;

    switch (message.GetType()) {
        case MessageType::DATA:
        case MessageType::DATA_BROADCAST:
        case MessageType::DATA_RELIABLE:
        case MessageType::DATA_GROUP:
        case MessageType::ACK:
            slot_type = SlotAllocation::SlotType::TX;
            break;
        case MessageType::ROUTE_TABLE:
        case MessageType::JOIN_REQUEST:
        case MessageType::JOIN_RESPONSE:
        case MessageType::SLOT_REQUEST:
        case MessageType::SLOT_ALLOCATION:
            slot_type = SlotAllocation::SlotType::CONTROL_TX;
            break;
        default:
            slot_type = SlotAllocation::SlotType::TX;
            break;
    }

    auto msg_copy = message_queue_service_->NewMessage(message);
    Result queue_result = message_queue_service_->AddMessageToQueue(
        slot_type, std::move(msg_copy));
    if (!queue_result) {
        LOG_ERROR("Failed to queue message for %s slot: %s",
                  slot_utils::SlotTypeToString(slot_type).c_str(),
                  queue_result.GetErrorMessage().c_str());
        return queue_result;
    }

    LOG_DEBUG("Message queued for transmission in %s slot",
              slot_utils::SlotTypeToString(slot_type).c_str());

    return Result::Success();
}

Result LoRaMeshProtocol::SendData(AddressType destination,
                                  const std::vector<uint8_t>& data) {
    if (!network_service_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Network service not initialized");
    }

    return network_service_->SendData(destination, data);
}

Result LoRaMeshProtocol::SendBroadcast(std::span<const uint8_t> data) {
    if (!network_service_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Network service not initialized");
    }

    return network_service_->SendBroadcast(data);
}

reliability::MessageId LoRaMeshProtocol::SendReliable(
    AddressType destination, const std::vector<uint8_t>& data,
    uint8_t max_retries, uint32_t timeout_ms) {
    if (!network_service_) {
        return {0, 0};
    }
    return network_service_->SendReliable(destination, data, max_retries,
                                          timeout_ms);
}

Result LoRaMeshProtocol::SendGroup(AddressType group,
                                   std::span<const uint8_t> data) {
    if (!network_service_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Network service not initialized");
    }
    return network_service_->SendGroup(group, data);
}

reliability::MessageId LoRaMeshProtocol::SendGroupReliable(
    AddressType group, std::span<const uint8_t> data, uint8_t max_retries,
    uint32_t window_ms) {
    if (!network_service_) {
        return {0, 0};
    }
    return network_service_->SendGroupReliable(group, data, max_retries,
                                               window_ms);
}

Result LoRaMeshProtocol::JoinGroup(AddressType group) {
    if (!network_service_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Network service not initialized");
    }
    return network_service_->JoinGroup(group);
}

Result LoRaMeshProtocol::LeaveGroup(AddressType group) {
    if (!network_service_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Network service not initialized");
    }
    return network_service_->LeaveGroup(group);
}

bool LoRaMeshProtocol::IsMemberOfGroup(AddressType group) const {
    return network_service_ && network_service_->IsMemberOfGroup(group);
}

std::vector<AddressType> LoRaMeshProtocol::GetGroups() const {
    if (!network_service_) {
        return {};
    }
    return network_service_->GetGroups();
}

void LoRaMeshProtocol::SetDeliveryCallback(
    reliability::DeliveryCallback callback) {
    if (network_service_) {
        network_service_->SetDeliveryCallback(std::move(callback));
    }
}

void LoRaMeshProtocol::SetDataReceivedExCallback(
    lora_mesh::NetworkService::DataReceivedExCallback callback) {
    if (network_service_) {
        network_service_->SetDataReceivedExCallback(std::move(callback));
    }
}

void LoRaMeshProtocol::SetIncompatibleNetworkCallback(
    lora_mesh::NetworkService::IncompatibleNetworkCallback callback) {
    if (network_service_) {
        network_service_->SetIncompatibleNetworkCallback(std::move(callback));
    }
}

uint32_t LoRaMeshProtocol::GetIncompatibleBeaconCount() const {
    return network_service_ ? network_service_->GetIncompatibleBeaconCount()
                            : 0;
}

Result LoRaMeshProtocol::Pause() {
    // The protocol task would wait for itself to park
    if (task_gate_.IsCurrentTask()) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Stop()/Pause() cannot be called from the protocol "
                      "task; call it from another task");
    }

    std::lock_guard<std::mutex> lock(lifecycle_mutex_);

    // Park the protocol task
    if (started_ && task_gate_.IsRunRequested()) {
        Result result = ParkProtocolTask();
        if (!result) {
            return result;
        }
    }

    // Pause superframe service
    if (superframe_service_) {
        superframe_service_->SetAutoAdvance(false);
    }

    // Set radio to sleep
    if (hardware_) {
        hardware_->setState(radio::RadioState::kSleep);
    }

    LOG_INFO("Protocol paused");
    return Result::Success();
}

Result LoRaMeshProtocol::Resume() {
    std::lock_guard<std::mutex> lock(lifecycle_mutex_);

    // Release the protocol task; a stopped protocol stays parked until Start()
    if (started_ && !stop_pending_) {
        task_gate_.RequestRun();
    }

    // Resume superframe service
    if (superframe_service_) {
        superframe_service_->SetAutoAdvance(true);
    }

    LOG_INFO("Protocol resumed");
    return Result::Success();
}

lora_mesh::INetworkService::ProtocolState LoRaMeshProtocol::GetState() const {
    return network_service_->GetState();
}

bool LoRaMeshProtocol::IsJoinSuspended() const {
    return network_service_ && network_service_->IsJoinSuspended();
}

bool LoRaMeshProtocol::IsSynchronized() const {
    if (!network_service_ || !superframe_service_) {
        return false;  // Services not initialized
    }

    bool network_synchronized = network_service_->IsSynchronized();
    bool superframe_synchronized = superframe_service_->IsSynchronized();

    // if (!network_synchronized) {
    //     LOG_WARNING("Network service is not synchronized");
    // }

    // if (!superframe_synchronized) {
    //     LOG_WARNING("Superframe service is not synchronized");
    // }

    return network_synchronized &&
           superframe_synchronized;  // Both must be synchronized
}

Result LoRaMeshProtocol::IsReadyToSend() const {
    if (!network_service_ || !superframe_service_ || !message_queue_service_) {
        return Result(LoraMesherErrorCode::kNotInitialized,
                      "Services not initialized");
    }
    const auto state = network_service_->GetState();
    const bool in_operational_state =
        state == lora_mesh::INetworkService::ProtocolState::NORMAL_OPERATION ||
        state == lora_mesh::INetworkService::ProtocolState::NETWORK_MANAGER;
    if (!in_operational_state) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Not in NORMAL_OPERATION or NETWORK_MANAGER");
    }
    if (!IsSynchronized()) {
        return Result(LoraMesherErrorCode::kInvalidState, "Not synchronized");
    }
    if (network_service_->IsAwaitingResync()) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Waiting for a beacon after resuming");
    }
    if (network_service_->IsAnnouncingJoin()) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Joined: neighbours listen from the second sync beacon");
    }
    const uint8_t data_slots = GetDataSlotsPerSuperframe();
    if (data_slots == 0) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "No TX data slot allocated");
    }
    // More than the data slots carry in a superframe only builds a backlog,
    // which also keeps the node from deep-sleeping
    if (message_queue_service_->GetQueueSize(SlotAllocation::SlotType::TX) >=
        data_slots) {
        return Result(LoraMesherErrorCode::kQueueFull,
                      "TX queue holds a superframe of messages");
    }
    return Result::Success();
}

Result LoRaMeshProtocol::IsReadyToSend(AddressType destination) const {
    Result base = IsReadyToSend();
    if (!base) {
        return base;
    }
    if (destination == node_address_) {
        return Result(LoraMesherErrorCode::kInvalidParameter,
                      "Cannot send to self");
    }
    if (destination == kBroadcastAddress) {
        return Result::Success();
    }
    if (network_service_->FindNextHop(destination) == 0) {
        return Result(LoraMesherErrorCode::kNoRoute, "No route to destination");
    }
    return Result::Success();
}

AddressType LoRaMeshProtocol::GetNetworkManager() const {
    return network_service_->GetNetworkManagerAddress();
}

uint16_t LoRaMeshProtocol::GetNetworkId() const {
    return network_service_->GetNetworkId();
}

Result LoRaMeshProtocol::SaveState() {
    auto store = config_.getStateStore();
    if (!store) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "No state store configured");
    }
    if (!network_service_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Protocol not initialized");
    }

    const storage::NetworkSnapshot snapshot =
        network_service_->CaptureSnapshot();
    auto blob = storage::SnapshotCodec::Encode(snapshot);
    if (!blob) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Network state cannot be encoded");
    }
    Result result = store->Save(*blob);
    if (result) {
        LOG_INFO("Saved state: network 0x%04X, %s, %zu member slots, seq %u",
                 snapshot.network_id,
                 snapshot.was_network_manager ? "manager" : "member",
                 snapshot.reservations.size(),
                 static_cast<unsigned>(snapshot.last_sequence));
    }
    return result;
}

LoRaMeshProtocol::StartMode LoRaMeshProtocol::RestoreState() {
    auto store = config_.getStateStore();
    if (!store) {
        return StartMode::kCold;
    }
    auto blob = store->Load();
    // The stored blob is for this start only: it is erased also when the
    // store withholds it, so that no later start applies it. In
    // authenticated mode the erase is read back.
    const bool erased = DiscardStoredState(*store);
    if (!blob) {
        LOG_INFO("No saved state: cold start");
        return StartMode::kCold;
    }
    if (!erased) {
        // A snapshot that is still stored could be applied a second time
        LOG_ERROR("Saved state not erased: cold start");
        return StartMode::kCold;
    }

    if (storage::ResumeSnapshotCodec::HasMagic(*blob)) {
        auto resume = storage::ResumeSnapshotCodec::Decode(*blob);
        if (!resume) {
            LOG_WARNING("Saved resume state is invalid: cold start");
            return StartMode::kCold;
        }
        // A snapshot with a value outside what this node can hold is not
        // trusted in any part
        if (!network_service_->IsResumeSnapshotUsable(*resume)) {
            LOG_WARNING(
                "Saved resume state does not fit this node: cold start");
            return StartMode::kCold;
        }
        if (ResumeAfterDeepSleep(*resume)) {
            network_service_->ResumeOpenReliableMessages(*resume);
            return StartMode::kResumed;
        }
        // The reliable messages the node slept with end here
        network_service_->AbandonOpenReliableMessages(*resume);
        return ApplyWarmRestart(resume->network);
    }

    auto snapshot = storage::SnapshotCodec::Decode(*blob);
    if (!snapshot) {
        LOG_WARNING("Saved state is invalid: cold start");
        return StartMode::kCold;
    }
    return ApplyWarmRestart(*snapshot);
}

LoRaMeshProtocol::StartMode LoRaMeshProtocol::ApplyWarmRestart(
    const storage::NetworkSnapshot& snapshot) {
    Result result = network_service_->ApplySnapshot(snapshot);
    if (!result) {
        LOG_WARNING("Saved state not applied (%s): cold start",
                    result.GetErrorMessage().c_str());
        return StartMode::kCold;
    }
    return StartMode::kWarmRestart;
}

bool LoRaMeshProtocol::ResumeAfterDeepSleep(
    const storage::ResumeSnapshot& snapshot) {
    const storage::ResumeTiming& timing = snapshot.timing;
    const uint64_t now_us = GetRTOS().GetPersistentTimeUs();
    if (now_us < timing.persistent_time_at_save_us) {
        LOG_WARNING("Cannot resume: the persistent clock restarted");
        return false;
    }
    // The sleep clock's own count, corrected by its learned error
    const uint64_t slept_ms = snapshot.member.deep_sleep_clock.ToRealMs(
        (now_us - timing.persistent_time_at_save_us) / 1000);
    const uint64_t planned_ms =
        timing.wake_deadline_ms - timing.tick_at_save_ms;
    const uint64_t superframe_ms =
        static_cast<uint64_t>(timing.total_slots) * timing.slot_duration_ms;
    if (slept_ms > planned_ms + superframe_ms) {
        LOG_WARNING(
            "Cannot resume: slept %llu ms, more than a superframe past its "
            "next slot",
            static_cast<unsigned long long>(slept_ms));
        return false;
    }

    // A snapshot of the other mode, or of another key, is not resumed
    const bool has_security_state = !snapshot.security.empty();
    if (has_security_state != (security_engine_ != nullptr)) {
        LOG_WARNING("Cannot resume: the snapshot is of another security mode");
        if (security_event_callback_) {
            security_event_callback_(
                security::SecurityEvent::kSnapshotSecurityMismatch, 0);
        }
        return false;
    }

    GetRTOS().ContinueTickCountFrom(timing.tick_at_save_ms +
                                    static_cast<uint32_t>(slept_ms));
    if (security_engine_) {
        // The network time runs on from the last beacon the node followed:
        // the superframe that held it is found on the saved schedule
        security::SecurityEngine::Schedule schedule;
        schedule.slot_duration_ms = timing.slot_duration_ms;
        schedule.total_slots = timing.total_slots;
        const int64_t since_start = static_cast<int32_t>(
            snapshot.member.last_sync_beacon_ms - timing.superframe_start_ms);
        const int64_t duration = static_cast<int64_t>(superframe_ms);
        int64_t superframes = duration > 0 ? since_start / duration : 0;
        if (duration > 0 && since_start % duration < 0) {
            --superframes;
        }
        schedule.superframe_start_ms = static_cast<uint32_t>(
            static_cast<int64_t>(timing.superframe_start_ms) +
            superframes * duration);
        if (!security_engine_->Restore(
                snapshot.security, snapshot.network.network_id, 0, schedule)) {
            LOG_WARNING("Cannot resume: the snapshot is of another key");
            return false;
        }
    }
    Result result = network_service_->ApplyResumeSnapshot(snapshot);
    if (!result) {
        LOG_WARNING("Cannot resume: %s", result.GetErrorMessage().c_str());
        if (security_engine_) {
            security_engine_->LeaveNetwork();
        }
        return false;
    }
    result = superframe_service_->ResumeAt(
        timing.superframe_start_ms, timing.total_slots, timing.slot_duration_ms,
        timing.superframes_completed);
    if (!result) {
        LOG_WARNING("Cannot resume the superframe: %s",
                    result.GetErrorMessage().c_str());
        network_service_->ResetNetworkState();
        return false;
    }
    network_service_->RecordSleepForCalibration(
        power::SleepKind::DEEP, static_cast<uint32_t>(slept_ms));
    LOG_INFO("Resumed network 0x%04X after %llu ms of deep sleep",
             snapshot.network.network_id,
             static_cast<unsigned long long>(slept_ms));
    return true;
}

uint16_t LoRaMeshProtocol::GetCurrentSlot() const {
    return superframe_service_->GetCurrentSlot();
}

uint32_t LoRaMeshProtocol::GetTimeSinceLastSync() const {
    if (!superframe_service_)
        return 0;
    return superframe_service_->GetTimeSinceSuperframeStart();
}

uint32_t LoRaMeshProtocol::GetSlotDuration() const {
    return superframe_service_->GetSlotDuration();
}

uint32_t LoRaMeshProtocol::GetRequiredWatchdogTimeoutMs() const {
    if (!superframe_service_ || !hardware_) {
        return 0;
    }
    const auto max_frame_size =
        static_cast<uint8_t>(service_config_.network_config.max_packet_size);
    return TaskWatchdogConfig::RequiredTimeoutMs(
        superframe_service_->GetSlotDuration(),
        hardware_->getTimeOnAir(max_frame_size));
}

void LoRaMeshProtocol::SetTaskWatchdogActive(bool active) {
    watchdog_active_.store(active);
    task_progress_.SetWatchdogEnabled(active);
    superframe_service_->GetTaskProgress().SetWatchdogEnabled(active);
    // The update task may wait a whole slot: it subscribes or unsubscribes
    // at its next loop pass, so make that pass happen now
    superframe_service_->WakeUpdateTask();
    hardware_->SetTaskWatchdogEnabled(active);
}

Result LoRaMeshProtocol::StartTaskWatchdog() {
    uint32_t platform_ms = config_.getTaskWatchdog().platform_timeout_ms;
    if (platform_ms == 0) {
        platform_ms = GetRTOS().GetWatchdogTimeoutMs();
    }
    watchdog_platform_timeout_ms_.store(platform_ms);
    const uint32_t slot_ms = superframe_service_->GetSlotDuration();
    const uint32_t required_ms = GetRequiredWatchdogTimeoutMs();
    watchdog_planned_slot_ms_.store(slot_ms);

    if (platform_ms == 0) {
        SetTaskWatchdogActive(false);
        return Result(
            LoraMesherErrorCode::kInvalidParameter,
            "Task watchdog: the timeout of the platform's watchdog is not "
            "known. Pass it to withTaskWatchdog(). This configuration needs "
            "at least " +
                std::to_string(required_ms) + " ms");
    }
    if (required_ms > platform_ms) {
        SetTaskWatchdogActive(false);
        return Result(
            LoraMesherErrorCode::kInvalidParameter,
            "Task watchdog: a timeout of " + std::to_string(platform_ms) +
                " ms is too short, this configuration needs at least " +
                std::to_string(required_ms) + " ms (slot of " +
                std::to_string(slot_ms) +
                " ms). Give the platform's task watchdog that timeout "
                "(esp_task_wdt_reconfigure() with timeout_ms = " +
                std::to_string(required_ms) +
                ", or esp_task_wdt_init() before ESP-IDF 5) and then call "
                "withTaskWatchdog(" +
                std::to_string(required_ms) + ")");
    }
    SetTaskWatchdogActive(true);
    LOG_INFO("Task watchdog: tasks subscribe, timeout %" PRIu32
             " ms, needed %" PRIu32 " ms",
             platform_ms, required_ms);
    return Result::Success();
}

void LoRaMeshProtocol::RefreshTaskWatchdog() {
    const uint32_t slot_ms = superframe_service_->GetSlotDuration();
    if (slot_ms == watchdog_planned_slot_ms_.load()) {
        return;
    }
    watchdog_planned_slot_ms_.store(slot_ms);
    const uint32_t platform_ms = watchdog_platform_timeout_ms_.load();
    const uint32_t required_ms = GetRequiredWatchdogTimeoutMs();
    const bool active = platform_ms != 0 && required_ms <= platform_ms;
    if (active == watchdog_active_.load()) {
        return;
    }
    SetTaskWatchdogActive(active);
    if (active) {
        LOG_INFO("Task watchdog: tasks subscribe again, needed %" PRIu32 " ms",
                 required_ms);
    } else {
        LOG_WARNING("Task watchdog: tasks unsubscribe, the slot of %" PRIu32
                    " ms needs a timeout of %" PRIu32 " ms and it is %" PRIu32
                    " ms",
                    slot_ms, required_ms, platform_ms);
    }
}

TaskHealth LoRaMeshProtocol::GetTaskHealth() const {
    TaskHealth health;
    health.protocol_task_loops = task_progress_.GetLoopCount();
    health.protocol_task_watched = task_progress_.IsWatched();
    if (superframe_service_) {
        const os::TaskProgress& progress =
            superframe_service_->GetTaskProgress();
        health.superframe_task_loops = progress.GetLoopCount();
        health.superframe_task_watched = progress.IsWatched();
        health.time_since_last_slot_ms =
            superframe_service_->GetTimeSinceLastSlotMs();
        const uint32_t superframe_ms =
            superframe_service_->GetSuperframeDuration();
        if (superframe_ms != 0) {
            health.superframes_since_last_slot =
                health.time_since_last_slot_ms / superframe_ms;
        }
    }
    if (hardware_) {
        health.radio_task_loops = hardware_->GetRadioTaskLoopCount();
        health.radio_task_watched = hardware_->IsRadioTaskWatched();
    }
    health.watchdog_enabled = config_.getTaskWatchdog().enabled;
    health.watchdog_active = watchdog_active_.load();
    health.watchdog_required_timeout_ms =
        started_.load() ? GetRequiredWatchdogTimeoutMs() : 0;
    health.watchdog_platform_timeout_ms =
        health.watchdog_enabled ? watchdog_platform_timeout_ms_.load()
                                : GetRTOS().GetWatchdogTimeoutMs();
    return health;
}

void LoRaMeshProtocol::SetRouteUpdateCallback(
    lora_mesh::INetworkService::RouteUpdateCallback callback) {
    if (network_service_) {
        network_service_->SetRouteUpdateCallback(std::move(callback));
    }
}

void LoRaMeshProtocol::SetDataReceivedCallback(
    lora_mesh::INetworkService::DataReceivedCallback callback) {
    if (network_service_) {
        network_service_->SetDataReceivedCallback(std::move(callback));
    }
}

void LoRaMeshProtocol::SetNodeCapabilities(uint8_t capabilities) {
    if (network_service_) {
        network_service_->SetLocalNodeCapabilities(capabilities);
    }
}

uint8_t LoRaMeshProtocol::GetLocalNodeCapabilities() const {
    if (network_service_) {
        return network_service_->GetLocalNodeCapabilities();
    }
    return 0;
}

uint8_t LoRaMeshProtocol::GetNodeCapabilities(AddressType node_address) const {
    if (network_service_) {
        return network_service_->GetNodeCapabilities(node_address);
    }
    return 0;
}

std::vector<NetworkNodeRoute> LoRaMeshProtocol::GetNetworkNodes() const {
    return network_service_->GetNetworkNodes();
}

Result LoRaMeshProtocol::RequestNodeRoleChange(NodeRole role) {
    if (!protocol_notification_queue_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Protocol not running");
    }
    pending_role_.store(role, std::memory_order_release);
    NotifyProtocolTask(ProtocolNotificationType::ROLE_CHANGE_REQUEST);
    return Result::Success();
}

NodeRole LoRaMeshProtocol::GetNodeRole() const {
    if (!network_service_) {
        return pending_role_.load(std::memory_order_acquire);
    }
    return network_service_->GetNodeRole();
}

const LoRaMeshProtocol::ServiceConfiguration&
LoRaMeshProtocol::GetServiceConfiguration() const {
    return service_config_;
}

void LoRaMeshProtocol::ProtocolTaskFunction(void* parameters) {
    auto* protocol = static_cast<LoRaMeshProtocol*>(parameters);
    if (!protocol) {
        return;
    }

    auto& rtos = GetRTOS();
    os::TaskRunGate& gate = protocol->task_gate_;
    gate.BindCurrentTask();
    os::ScopedExitSignal exit_signal(gate);

    // Set node address in RTOS for multi-node identification in logs
    char address_str[8];
    snprintf(address_str, sizeof(address_str), "0x%04X",
             protocol->GetNodeAddress());
    rtos.SetCurrentTaskNodeAddress(address_str);

    utils::TaskMonitor::RegisterCurrentTask(
        "LoRaMeshMain", config::TaskConfig::kProtocolMainStackSize);

    LOG_INFO("Protocol task started");

    uint32_t last_stack_log_ms = rtos.getTickCount();
    constexpr uint32_t kStackLogIntervalMs = 30000;

    Result result = Result::Success();

    os::TaskProgress& progress = protocol->task_progress_;

    while (!gate.ShouldExit()) {
        if (!gate.IsRunRequested()) {
            progress.Leave();
            gate.Park();
            continue;
        }
        // The configuration is set while this task is parked
        if (protocol->config_.getTaskWatchdog().enabled) {
            protocol->RefreshTaskWatchdog();
        }
        progress.LoopPass();

        const uint32_t now_ms = rtos.getTickCount();
        if (now_ms - last_stack_log_ms >= kStackLogIntervalMs) {
            utils::TaskMonitor::PollAllAndWarn();
            last_stack_log_ms = now_ms;
        }

        // Calculate timeout based on current state
        uint32_t timeout_ms = QUEUE_WAIT_TIMEOUT_MS;

        // Add safety check to prevent use-after-free
        if (!protocol->network_service_) {
            LOG_DEBUG(
                "Network service no longer available, exiting protocol task");
            break;
        }

        // Wake for the next step of the current slot's listen plan
        protocol->ServiceListenWindow();
        timeout_ms = std::min(timeout_ms, protocol->TimeUntilListenStep());

        auto state = protocol->network_service_->GetState();

        // Set state-specific timeouts for discovery and joining
        switch (state) {
            case lora_mesh::INetworkService::ProtocolState::DISCOVERY: {
                timeout_ms =
                    std::min(timeout_ms, protocol->GetDiscoveryTimeout());
                // Wake exactly when a warm-restarted manager resumes
                const uint32_t resume_ms =
                    protocol->network_service_
                        ->GetManagerResumeDelayRemaining();
                if (resume_ms > 0) {
                    timeout_ms = std::min(timeout_ms, resume_ms);
                }
                break;
            }
            case lora_mesh::INetworkService::ProtocolState::JOINING:
                timeout_ms = std::min(timeout_ms, protocol->GetJoinTimeout());
                break;
            case lora_mesh::INetworkService::ProtocolState::FAULT_RECOVERY:
                // Wake exactly when the election backoff expires
                timeout_ms = std::min(
                    timeout_ms, protocol->network_service_->IsElectionPending()
                                    ? protocol->network_service_
                                          ->GetElectionBackoffRemaining()
                                    : protocol->GetDiscoveryTimeout());
                break;
            case lora_mesh::INetworkService::ProtocolState::NM_ELECTION:
                timeout_ms = std::min(
                    timeout_ms,
                    protocol->network_service_->GetNMElectionTimeout());
                break;
            default:
                // Use default timeout for other states
                break;
        }

        // Wait for protocol notifications with calculated timeout
        ProtocolNotificationType notification;
        auto queue_result = rtos.ReceiveFromQueue(
            protocol->protocol_notification_queue_, &notification, timeout_ms);

        if (queue_result == os::QueueResult::kOk) {
            // Process received notification
            switch (notification) {
                case ProtocolNotificationType::RADIO_EVENT:
                    protocol->ProcessRadioEvents();
                    break;

                case ProtocolNotificationType::STATE_TIMEOUT:
                    // Handle timeout-based state transitions
                    switch (state) {
                        case lora_mesh::INetworkService::ProtocolState::
                            DISCOVERY:
                            result =
                                protocol->network_service_->PerformDiscovery(
                                    protocol->GetDiscoveryTimeout());
                            if (!result) {
                                LOG_ERROR("Discovery failed: %s",
                                          result.GetErrorMessage().c_str());
                            }
                            break;

                        case lora_mesh::INetworkService::ProtocolState::JOINING:
                            result = protocol->network_service_->PerformJoining(
                                protocol->GetJoinTimeout());
                            if (!result) {
                                LOG_ERROR("Joining failed: %s",
                                          result.GetErrorMessage().c_str());
                            }
                            break;

                        case lora_mesh::INetworkService::ProtocolState::
                            FAULT_RECOVERY:
                            // An expired election backoff moves to NM_ELECTION;
                            // without an election (NODE_ONLY), restart discovery.
                            protocol->network_service_->CheckElectionBackoff();
                            if (protocol->network_service_->GetState() ==
                                    lora_mesh::INetworkService::ProtocolState::
                                        FAULT_RECOVERY &&
                                !protocol->network_service_
                                     ->IsElectionPending()) {
                                LOG_WARNING(
                                    "FAULT_RECOVERY: no election pending, "
                                    "restarting discovery");
                                result = protocol->StartDiscovery();
                                if (!result) {
                                    LOG_ERROR("Failed to restart discovery: %s",
                                              result.GetErrorMessage().c_str());
                                }
                            }
                            break;

                        case lora_mesh::INetworkService::ProtocolState::
                            NM_ELECTION:
                            result =
                                protocol->network_service_->PerformNMElection();
                            if (!result) {
                                LOG_ERROR("NM election failed: %s",
                                          result.GetErrorMessage().c_str());
                            }
                            break;

                        default:
                            // No timeout action needed for other states
                            break;
                    }
                    break;

                case ProtocolNotificationType::STATE_CHANGE:
                    // State changed, continue processing with new state
                    LOG_DEBUG("Protocol state changed, continuing processing");
                    break;

                case ProtocolNotificationType::SLOT_TRANSITION: {
                    // Drain all pending slot transitions (multiple may have queued
                    // while the protocol task was busy processing a previous slot).
                    SlotTransitionData data;
                    while (rtos.ReceiveFromQueue(
                               protocol->slot_transition_queue_, &data, 0) ==
                           os::QueueResult::kOk) {
                        // The superframe was restarted at slot 0 after this
                        // slot was reported
                        if (data.schedule_epoch !=
                            protocol->superframe_service_->GetScheduleEpoch()) {
                            continue;
                        }
                        protocol->current_slot_arrival_time_ms_ =
                            data.arrival_time_ms;
                        protocol->OnSlotTransition(data.slot,
                                                   data.new_superframe);
                        // One more slot handled by this loop
                        progress.LoopPass();
                    }
                    break;
                }

                case ProtocolNotificationType::SHUTDOWN:
                case ProtocolNotificationType::PAUSE:
                    // Handled by the gate at the top of the loop
                    break;

                case ProtocolNotificationType::ROLE_CHANGE_REQUEST: {
                    NodeRole requested =
                        protocol->pending_role_.load(std::memory_order_acquire);
                    result =
                        protocol->network_service_->ApplyRoleChange(requested);
                    if (!result) {
                        LOG_ERROR("Role change failed: %s",
                                  result.GetErrorMessage().c_str());
                    }
                    break;
                }

                default:
                    LOG_WARNING("Unknown protocol notification type: %d",
                                static_cast<int>(notification));
                    break;
            }
        } else if (queue_result == os::QueueResult::kTimeout) {
            // Timeout occurred - trigger state timeout processing
            switch (state) {
                case lora_mesh::INetworkService::ProtocolState::DISCOVERY:
                    result = protocol->network_service_->PerformDiscovery(
                        protocol->GetDiscoveryTimeout());
                    if (!result) {
                        LOG_ERROR("Discovery failed: %s",
                                  result.GetErrorMessage().c_str());
                    }
                    break;

                case lora_mesh::INetworkService::ProtocolState::JOINING:
                    result = protocol->network_service_->PerformJoining(
                        protocol->GetJoinTimeout());
                    if (!result) {
                        LOG_ERROR("Joining failed: %s",
                                  result.GetErrorMessage().c_str());
                    }
                    break;

                case lora_mesh::INetworkService::ProtocolState::FAULT_RECOVERY:
                    // An expired election backoff moves to NM_ELECTION;
                    // without an election (NODE_ONLY), restart discovery.
                    protocol->network_service_->CheckElectionBackoff();
                    if (protocol->network_service_->GetState() ==
                            lora_mesh::INetworkService::ProtocolState::
                                FAULT_RECOVERY &&
                        !protocol->network_service_->IsElectionPending()) {
                        LOG_WARNING(
                            "FAULT_RECOVERY timeout - restarting discovery");
                        result = protocol->StartDiscovery();
                        if (!result) {
                            LOG_ERROR("Failed to restart discovery: %s",
                                      result.GetErrorMessage().c_str());
                        }
                    }
                    break;

                case lora_mesh::INetworkService::ProtocolState::NM_ELECTION:
                    result = protocol->network_service_->PerformNMElection();
                    if (!result) {
                        LOG_ERROR("NM election failed: %s",
                                  result.GetErrorMessage().c_str());
                    }
                    break;

                default:
                    // No timeout action needed for other states
                    break;
            }
        }

        // Radio events whose notification was dropped are handled here
        protocol->ProcessRadioEvents();

        // Advance reliable-delivery retransmission timers (≤100 ms cadence).
        protocol->network_service_->ProcessReliableTimers();

        // Yield to other tasks for responsive shutdown
        rtos.YieldTask();
    }

    progress.Leave();
    utils::TaskMonitor::UnregisterCurrentTask();
    LOG_INFO("Protocol task ending");
    gate.SignalExited();
    gate.WaitForDeletion();
}

void LoRaMeshProtocol::ProcessRadioEvents() {
    QueuedRadioEvent queued;

    // Handle every queued radio event (with zero timeout): an event can be
    // queued without a notification of its own
    while (GetRTOS().ReceiveFromQueue(radio_event_queue_, &queued, 0) ==
               os::QueueResult::kOk &&
           queued.object != nullptr) {

        // Take the ownership back for automatic cleanup
        radio::RadioEventPtr event = utils::Attach(queued);

        switch (event->getType()) {
            case radio::RadioEventType::kReceived: {
                const StoredMessage* stored = event->getMessage();
                if (!stored) {
                    LOG_DEBUG("Received radio event without message");
                    break;
                }
                // The frame is handled as a message with full-size storage
                const BaseMessage message = stored->ToBaseMessage();
                DispatchReceivedMessage(message, event->getTimestamp(),
                                        event->getRssi(), event->getSnr());
                // Stay in RX for the rest of any listening window (a
                // subslotted slot or an RX/CONTROL_RX/SYNC_BEACON_RX slot)
                // so a later transmission in the same slot is still caught.
                // Sleeping after the first packet drops any neighbour whose
                // packet arrives later in the window.
                if (listen_armed_) {
                    listen_hold_ = false;
                    AdvanceListenPlan();
                } else {
                    SetRadioStateAfterEvent(
                        "Failed to keep radio in receive during listening "
                        "slot");
                }
                break;
            }
            case radio::RadioEventType::kTransmitted:
            case radio::RadioEventType::kTransmittedTimeout:
                // After TX in a listening window (subslotted or RX slot),
                // return to RX to catch later transmissions in the slot.
                // A transmission the radio never reported leaves the radio
                // in the same state. The radio counts it.
                if (listen_armed_) {
                    // The listen plan decides between receive and sleep
                    listen_tx_pending_ = false;
                    listen_radio_on_ = false;
                    AdvanceListenPlan();
                } else {
                    SetRadioStateAfterEvent(
                        "Failed to set radio to receive after TX in "
                        "listening slot");
                }
                LOG_DEBUG("Processed radio event for transmitted message");
                break;
            default:
                LOG_DEBUG("Processed radio event of type %d",
                          static_cast<int>(event->getType()));
                break;
        }
    }
}

void LoRaMeshProtocol::SetRadioStateAfterEvent(
    const char* receive_failure_text) {
    const bool listening = in_subslotted_slot_ || in_rx_slot_;
    Result result = hardware_->setState(listening ? radio::RadioState::kReceive
                                                  : radio::RadioState::kSleep);
    if (!result) {
        LOG_WARNING("%s: %s",
                    listening ? receive_failure_text
                              : "Failed to set radio to sleep state",
                    result.GetErrorMessage().c_str());
    }
}

void LoRaMeshProtocol::OnSlotTransition(uint16_t current_slot,
                                        bool new_superframe) {
    // Reset per-slot radio-window flags at every slot transition
    in_subslotted_slot_ = false;
    in_rx_slot_ = false;
    listen_armed_ = false;
    listen_step_set_ = false;
    listen_hold_ = false;
    listen_tx_pending_ = false;

    // Finalize NM election once counter-claim window has closed
    if (network_service_->GetState() ==
        lora_mesh::INetworkService::ProtocolState::NM_ELECTION) {
        network_service_->PerformNMElection();
    }

    if (security_engine_) {
        security_engine_->StartSlot();
        tag_check_cap_ = TagCheckCap(SlotAllocation::SlotType::RX);
        start_limit_ms_ = 0;
        if (new_superframe && state_erase_pending_) {
            // Once per superframe, in every state of the node
            if (auto store = config_.getStateStore()) {
                DiscardStoredState(*store);
            }
        }
    }

    // Handle new superframe
    if (new_superframe) {
        network_service_->HandleSuperframeStart();
        if (security_engine_ || security_event_callback_) {
            TrackOtherKindFrames();
        }
    }

    // A transition served after its slot ended keeps only the bookkeeping
    // above. The slot that is current now belongs to its own transition, so
    // the radio is left alone and queued frames wait for the node's next slot.
    const uint16_t slot_now = superframe_service_->GetCurrentSlot();
    if (slot_now != current_slot) {
        LOG_WARNING("Slot %u transition served in slot %u, slot skipped",
                    current_slot, slot_now);
        return;
    }

    // Get current slot type and its position within the discovery band
    const auto slot_lookup = network_service_->LookUpSlot(current_slot);
    const SlotAllocation::SlotType slot_type = slot_lookup.type;
    if (security_engine_) {
        tag_check_cap_ = TagCheckCap(slot_type);
        start_limit_ms_ = StartLimitMs(slot_type);
    }

    LOG_INFO("Slot %d transition: type=%s start=%" PRIu32 "%s", current_slot,
             slot_utils::SlotTypeToString(slot_type).c_str(),
             superframe_service_->GetSlotStartTime(current_slot),
             new_superframe ? " (new superframe)" : "");

    if (slot_type == SlotAllocation::SlotType::DISCOVERY_RX ||
        slot_type == SlotAllocation::SlotType::DISCOVERY_TX) {
        network_service_->HandleDiscoverySlotStart(slot_lookup.discovery_index);
    }

    // Process messages based on slot type
    ProcessSlotMessages(slot_type, current_slot);
}

void LoRaMeshProtocol::OnStateChange(
    lora_mesh::INetworkService::ProtocolState new_state) {

    LOG_INFO("Protocol state changed to %d", static_cast<int>(new_state));

    // Notify protocol task of state change for immediate processing
    NotifyProtocolTask(ProtocolNotificationType::STATE_CHANGE);
}

bool LoRaMeshProtocol::CanFitInSlot(uint8_t message_size,
                                    uint32_t additional_delay_ms) const {
    if (!hardware_ || !superframe_service_)
        return false;

    uint32_t toa_ms = hardware_->getTimeOnAir(message_size);
    uint32_t time_in_slot = superframe_service_->GetTimeInSlot();
    uint32_t slot_duration = superframe_service_->GetSlotDuration();

    // A packet whose airtime alone exceeds the slot can never fit; skip the
    // TX rather than transmit and overrun into the following slot.
    if (toa_ms > slot_duration) {
        LOG_ERROR("ToA %" PRIu32 " ms for %u bytes exceeds slot %" PRIu32
                  " ms; skipping TX",
                  toa_ms, message_size, slot_duration);
        return false;
    }

    if (!lora_mesh::FitsInSlot(time_in_slot, additional_delay_ms, toa_ms,
                               slot_duration)) {
        LOG_WARNING("TX skip: in_slot=%" PRIu32 " + delay=%" PRIu32
                    " + ToA=%" PRIu32 " + margin=%" PRIu32 " = %" PRIu32
                    " > "
                    "slot=%" PRIu32,
                    time_in_slot, additional_delay_ms, toa_ms,
                    lora_mesh::kRxProcessingMarginMs,
                    time_in_slot + additional_delay_ms + toa_ms +
                        lora_mesh::kRxProcessingMarginMs,
                    slot_duration);
        return false;
    }
    return true;
}

bool LoRaMeshProtocol::CanEverFitInSlot(size_t message_size,
                                        uint32_t min_delay_ms) const {
    if (message_size > std::numeric_limits<uint8_t>::max()) {
        return false;
    }
    if (!hardware_ || !superframe_service_) {
        return true;
    }

    uint32_t slot_duration = superframe_service_->GetSlotDuration();
    if (slot_duration == 0) {
        return true;
    }
    uint32_t toa_ms =
        hardware_->getTimeOnAir(static_cast<uint8_t>(message_size));
    return lora_mesh::FitsInSlot(0, min_delay_ms, toa_ms, slot_duration);
}

Result LoRaMeshProtocol::TrySendGuardedMessage(
    SlotAllocation::SlotType slot_type) {
    uint32_t guard_time_ms = config_.getGuardTime();

    // The frame of the previous slot is still in the air: this slot's frame
    // stays queued for the node's next slot
    if (TransmitStillInTheAir()) {
        return Result::Success();
    }

    auto message = message_queue_service_->ExtractMessageOfType(slot_type);
    if (!message)
        return Result::Success();

    // Re-queuing a message that fits no slot would keep it queued forever.
    if (!CanEverFitInSlot(OnAirSize(*message), guard_time_ms)) {
        LOG_WARNING(
            "Dropping %s message of %zu B from 0x%04X: it cannot fit a %" PRIu32
            " ms "
            "slot",
            slot_utils::SlotTypeToString(slot_type).c_str(),
            message->GetTotalSize(), message->GetSource(),
            superframe_service_ ? superframe_service_->GetSlotDuration() : 0u);
        return Result::Success();
    }

    if (!CanFitInSlot(static_cast<uint8_t>(OnAirSize(*message)),
                      guard_time_ms)) {
        Result requeue_result = message_queue_service_->RequeueMessage(
            slot_type, std::move(message));
        if (!requeue_result) {
            LOG_ERROR("Failed to re-queue guarded message: %s",
                      requeue_result.GetErrorMessage().c_str());
            return requeue_result;
        }
        return Result::Success();
    }

    // The frame starts one guard time after the slot start, with the
    // blocking and with the interrupt-driven transmit. The time this
    // handler already took is part of the guard, not added to it.
    const uint32_t wait_ms =
        GuardWaitMs(guard_time_ms, superframe_service_->GetTimeInSlot());
    if (wait_ms > 0) {
        GetRTOS().delay(wait_ms);
    }

    const bool start_limit_of_receiver =
        security_engine_ && (slot_type == SlotAllocation::SlotType::TX ||
                             slot_type == SlotAllocation::SlotType::CONTROL_TX);
    if (start_limit_of_receiver || config_.getShortListenWindow()) {
        // In authenticated mode a receiver refuses a frame that starts
        // later in the slot than its start limit, and a receiver with
        // listen windows has left receive mode by then. Both use the same
        // limit. A frame this node gets to that late waits for the node's
        // next slot and keeps its place in the queue.
        const uint32_t limit_ms = lora_mesh::SenderStartLimitMs(
            guard_time_ms, superframe_service_->GetSlotDuration());
        const uint32_t time_in_slot = superframe_service_->GetTimeInSlot();
        if (limit_ms != 0 && time_in_slot > limit_ms) {
            LOG_WARNING("TX skip: %" PRIu32 " ms into the slot, limit %" PRIu32
                        " ms",
                        time_in_slot, limit_ms);
            if (security_engine_) {
                security_engine_->CountTxLateStart();
            }
            Result requeue_result = message_queue_service_->RequeueMessageFirst(
                slot_type, std::move(message));
            if (!requeue_result) {
                LOG_ERROR("Failed to re-queue a frame that started late: %s",
                          requeue_result.GetErrorMessage().c_str());
            }
            return Result::Success();
        }
    }

    return SendOrKeepQueued(slot_type, std::move(message));
}

bool LoRaMeshProtocol::PacketLogEnabled() const {
#if LORAMESHER_LOG_LEVEL > 1
    return false;
#else
    return LOG.IsEnabled(LogLevel::kInfo);
#endif
}

void LoRaMeshProtocol::FillSchedulePosition(
    utils::PacketLogRecord& record) const {
    const auto stats = superframe_service_->GetSuperframeStats();
    const uint32_t slot_duration = superframe_service_->GetSlotDuration();
    const uint32_t total_slots = superframe_service_->GetTotalSlots();
    uint32_t slot = stats.current_slot;
    uint32_t superframe = stats.superframes_completed;

    // A frame older than the time spent in the current slot belongs to an
    // earlier slot: step back one slot per slot duration of extra age
    const uint32_t age = GetRTOS().getTickCount() - record.time_ms;
    record.slot_offset_ms = age <= stats.time_in_current_slot_ms
                                ? stats.time_in_current_slot_ms - age
                                : 0;
    if (age > stats.time_in_current_slot_ms && slot_duration > 0 &&
        total_slots > 0) {
        uint32_t slots_back =
            (age - stats.time_in_current_slot_ms + slot_duration - 1) /
            slot_duration;
        // Time from the start of the slot the frame belongs to
        record.slot_offset_ms =
            slots_back * slot_duration - (age - stats.time_in_current_slot_ms);
        slots_back = std::min(slots_back, total_slots);
        for (; slots_back > 0; slots_back--) {
            if (slot > 0) {
                slot--;
            } else {
                slot = total_slots - 1;
                superframe = superframe > 0 ? superframe - 1 : 0;
            }
        }
    }
    record.slot = static_cast<uint16_t>(slot);
    record.superframe = superframe;
}

Result LoRaMeshProtocol::SendToRadio(const BaseMessage& message,
                                     const BaseMessage* plain) {
    if (!PacketLogEnabled()) {
        Result sent = hardware_->SendMessage(message);
        if (sent) {
            NoteFrameSent(message.GetTotalSize());
            // The listen plan waits for the end of this transmission
            listen_tx_pending_ = listen_armed_;
        }
        return sent;
    }
    utils::PacketLogRecord record;
    record.time_ms = GetRTOS().getTickCount();
    FillSchedulePosition(record);
    Result result = hardware_->SendMessage(message);
    if (result) {
        NoteFrameSent(message.GetTotalSize());
        listen_tx_pending_ = listen_armed_;
    }
    // The line is written after the radio call, so it adds no delay before
    // the transmission
    utils::DescribePacket(plain ? *plain : message, record);
    if (plain) {
        record.type = static_cast<uint8_t>(message.GetType());
        record.size = message.GetTotalSize();
        record.frame_id = utils::FrameId(message);
    }
    record.result = static_cast<int>(result.getErrorCode());
    utils::LogPacket(record);
    return result;
}

uint16_t LoRaMeshProtocol::ComputeSubslotIdentifier(
    const lora_mesh::SubslotConfig& config) {
    switch (config.strategy) {
        case lora_mesh::SubslotAssignment::RANDOM:
            return static_cast<uint16_t>(GetRTOS().GetRandom());
        case lora_mesh::SubslotAssignment::ADDRESS_HASH: {
            uint32_t frame =
                superframe_service_->GetSuperframeStats().superframes_completed;
            return lora_mesh::SubslotScheduler::MixAddressFrame(node_address_,
                                                                frame);
        }
        case lora_mesh::SubslotAssignment::ADDRESS_MODULO:
        default:
            return node_address_;
    }
}

Result LoRaMeshProtocol::TrySendSubslottedMessage(
    SlotAllocation::SlotType slot_type, const lora_mesh::SubslotConfig& config,
    uint16_t identifier) {
    // A frame of an earlier slot may still be in the air. This slot's frame
    // can go when that one ends before the subslot starts.
    const bool frame_in_air =
        interrupt_driven_transmit_ && hardware_->IsTransmitting();
    const uint32_t air_remaining_ms =
        frame_in_air ? hardware_->GetTransmitRemainingMs() : 0;

    auto message = message_queue_service_->ExtractMessageOfType(slot_type);
    if (!message)
        return Result::Success();

    uint8_t msg_size = static_cast<uint8_t>(OnAirSize(*message));
    uint32_t msg_toa_ms = hardware_->getTimeOnAir(msg_size);

    // A discovery slot frame that would take the node past its duty cycle
    // limit keeps its place in the queue and is tried again in the next
    // discovery slot. Sync beacons are sent whatever the count says.
    const bool discovery_frame =
        slot_type == SlotAllocation::SlotType::DISCOVERY_TX;
    if (discovery_frame && !DutyLimitAllowsDiscoveryFrame(msg_size)) {
        return message_queue_service_->RequeueMessageFirst(slot_type,
                                                           std::move(message));
    }

    // The subslot count depends on the time on air, so senders that share a
    // slot lay it out for the same frame: discovery slots carry frames of
    // several sizes and are laid out for a join request, sync beacons all
    // have one size.
    uint32_t layout_toa_ms = msg_toa_ms;
    if (slot_type == SlotAllocation::SlotType::DISCOVERY_TX) {
        layout_toa_ms = hardware_->getTimeOnAir(
            security_engine_ ? kDiscoveryLayoutFrameSizeAuthenticated
                             : kDiscoveryLayoutFrameSize);
    } else if (slot_type == SlotAllocation::SlotType::SYNC_BEACON_TX) {
        // The listen windows of sync slots follow the same layout
        sync_beacon_frame_size_ = msg_size;
    }

    auto subslot_timing = lora_mesh::SubslotScheduler::ComputeTiming(
        superframe_service_->GetSlotDuration(), config, identifier,
        layout_toa_ms, msg_toa_ms);

    bool use_subslot = false;
    if (subslot_timing.is_valid) {
        uint32_t time_in_slot = superframe_service_->GetTimeInSlot();
        uint32_t subslot_delay =
            (time_in_slot < subslot_timing.tx_start_offset_ms)
                ? (subslot_timing.tx_start_offset_ms - time_in_slot)
                : 0;

        if (frame_in_air && air_remaining_ms >= subslot_delay) {
            // The frame in the air ends at the subslot start or later
            transmits_deferred_.fetch_add(1, std::memory_order_relaxed);
            return message_queue_service_->RequeueMessage(slot_type,
                                                          std::move(message));
        }

        if (!StartsAfterListenWindow(subslot_timing.tx_start_offset_ms,
                                     subslot_timing.assigned_subslot > 0) &&
            CanFitInSlot(msg_size, subslot_delay)) {
            use_subslot = true;
            if (subslot_delay > 0) {
                LOG_DEBUG("Waiting %" PRIu32 " ms for subslot %d",
                          subslot_delay, subslot_timing.assigned_subslot);
                GetRTOS().delay(subslot_delay);
            }
        }
    }

    if (!use_subslot) {
        // In authenticated mode this path waits for the guard time like
        // every other one, so sender and receiver name the same slot
        const uint32_t guard_time_ms =
            security_engine_ ? config_.getGuardTime() : 0;
        if (StartsAfterListenWindow(config.guard_time_ms, false) ||
            !CanFitInSlot(msg_size, guard_time_ms)) {
            Result requeue_result = message_queue_service_->RequeueMessage(
                slot_type, std::move(message));
            if (!requeue_result) {
                LOG_ERROR("Failed to re-queue subslotted message: %s",
                          requeue_result.GetErrorMessage().c_str());
                return requeue_result;
            }
            return Result::Success();
        }
        LOG_DEBUG("Subslot doesn't fit, sending immediately");
        if (guard_time_ms > 0) {
            GetRTOS().delay(guard_time_ms);
        }
    }

    sending_discovery_frame_ = discovery_frame;
    Result sent = SendOrKeepQueued(slot_type, std::move(message));
    sending_discovery_frame_ = false;
    return sent;
}

void LoRaMeshProtocol::ProcessSlotMessages(SlotAllocation::SlotType slot_type,
                                           uint16_t slot) {
    Result result;

    // Handle wake-up callback when transitioning from SLEEP to an active slot
    // This allows applications to restore peripherals that were disabled during sleep
    if (current_power_state_ == power::PowerState::LIGHT_SLEEP &&
        slot_type != SlotAllocation::SlotType::SLEEP) {
        // Invoke wake callback before processing the new slot
        // This ensures peripherals are ready before any TX/RX operations
        if (wake_up_callback_) {
            LOG_DEBUG("Invoking wake-up callback from LIGHT_SLEEP");
            wake_up_callback_(power::PowerState::LIGHT_SLEEP);
        }
        // Update power state to ACTIVE now that we're in an active slot
        current_power_state_ = power::PowerState::ACTIVE;
    }

    // After a resume the schedule is only as accurate as the sleep clock:
    // the node listens in every slot, without transmitting, until a sync
    // beacon confirms it. With a calibrated sleep clock the error is within
    // the subslot guard, so the discovery band before the beacon is served
    // as usual.
    const bool discovery_slot =
        slot_type == SlotAllocation::SlotType::DISCOVERY_RX ||
        slot_type == SlotAllocation::SlotType::DISCOVERY_TX;
    if (network_service_->IsAwaitingResync() &&
        !(discovery_slot &&
          network_service_->GetSleepClockCalibration(power::SleepKind::DEEP)
              .IsCalibrated())) {
        result = hardware_->setState(radio::RadioState::kReceive);
        if (!result) {
            LOG_ERROR("Failed to set radio to receive: %s",
                      result.GetErrorMessage().c_str());
        }
        in_rx_slot_ = true;
        return;
    }

    switch (slot_type) {
        case SlotAllocation::SlotType::CONTROL_TX: {
            auto state = network_service_->GetState();
            if (state == lora_mesh::INetworkService::ProtocolState::
                             NORMAL_OPERATION ||
                state == lora_mesh::INetworkService::ProtocolState::
                             NETWORK_MANAGER) {
                result = AddRoutingMessageToQueueService();
                if (!result) {
                    LOG_DEBUG("Failed to add routing message to queue: %s",
                              result.GetErrorMessage().c_str());
                }
            }
            [[fallthrough]];
        }
        case SlotAllocation::SlotType::TX: {
            // Nobody sends to a member or a manager in its own slot. A
            // frame of the slot before that is still in the air is left
            // alone.
            if (config_.getShortListenWindow() && radio_reports_activity_ &&
                network_service_->GetConfirmedScheduleAgeMs() &&
                !(interrupt_driven_transmit_ && hardware_->IsTransmitting())) {
                result = hardware_->setState(radio::RadioState::kSleep);
                if (!result) {
                    LOG_WARNING("Failed to set radio to sleep: %s",
                                result.GetErrorMessage().c_str());
                }
            }
            if (slot_type == SlotAllocation::SlotType::TX &&
                !network_service_->MayTransmitInDataSlots()) {
                // Queued messages wait for the next superframe
                data_slots_held_back_.fetch_add(1, std::memory_order_relaxed);
                LOG_DEBUG(
                    "Data slot unused: layout in motion and no sync "
                    "beacon in this superframe");
                break;
            }
            result = TrySendGuardedMessage(slot_type);
            if (!result) {
                LOG_ERROR("Failed to send message: %s",
                          result.GetErrorMessage().c_str());
            }
            // The frame is with the radio, so these lines delay nothing
            network_service_->WriteDeferredRoutingLog(result.IsSuccess());
            break;
        }

        case SlotAllocation::SlotType::DISCOVERY_TX: {
            result = hardware_->setState(radio::RadioState::kReceive);
            if (!result) {
                LOG_WARNING(
                    "Failed to set radio to receive for discovery TX: %s",
                    result.GetErrorMessage().c_str());
            }
            in_subslotted_slot_ = true;

            const auto& discovery_subslot_config =
                config_.getDiscoverySubslotConfig();
            result = TrySendSubslottedMessage(
                slot_type, discovery_subslot_config,
                ComputeSubslotIdentifier(discovery_subslot_config));
            if (!result) {
                LOG_ERROR("Failed to send discovery message: %s",
                          result.GetErrorMessage().c_str());
            }
            break;
        }

        case SlotAllocation::SlotType::SYNC_BEACON_TX: {
            auto state = network_service_->GetState();

            if (state == lora_mesh::INetworkService::ProtocolState::
                             NETWORK_MANAGER &&
                network_service_->ListensForAnotherManager()) {
                // The beacon of another manager elected for this network
                // would arrive in this slot
                result = hardware_->setState(radio::RadioState::kReceive);
                if (!result) {
                    LOG_WARNING(
                        "Failed to set radio to receive in the "
                        "beacon slot: %s",
                        result.GetErrorMessage().c_str());
                }
                break;
            }
            if (state ==
                lora_mesh::INetworkService::ProtocolState::NETWORK_MANAGER) {
                result = network_service_->SendSyncBeacon();
                if (!result) {
                    LOG_ERROR("Failed to queue sync beacon: %s",
                              result.GetErrorMessage().c_str());
                    break;
                }
                result = TrySendGuardedMessage(slot_type);
                network_service_->WriteDeferredRoutingLog(result.IsSuccess());
            } else {
                result = hardware_->setState(radio::RadioState::kReceive);
                if (!result) {
                    LOG_WARNING(
                        "Failed to set radio to receive for sync beacon: %s",
                        result.GetErrorMessage().c_str());
                }
                in_subslotted_slot_ = true;
                ArmListenWindow(slot_type, slot);
                // The position of this superframe names one slot of the
                // layer and a subslot in it. In the other slots of the
                // layer the beacon stays queued.
                const uint8_t slots_per_layer =
                    network_service_->GetSyncSlotsPerLayer();
                const lora_mesh::SyncBeaconPosition position =
                    network_service_->GetSyncForwardPosition();
                const uint16_t slot_now = superframe_service_->GetCurrentSlot();
                if (slot_now > 0 &&
                    (slot_now - 1) % slots_per_layer != position.slot) {
                    break;
                }
                result = TrySendSubslottedMessage(
                    slot_type, config_.getSyncBeaconSubslotConfig(),
                    position.subslot);
            }
            if (!result) {
                LOG_ERROR("Failed to send sync beacon: %s",
                          result.GetErrorMessage().c_str());
            }
            break;
        }

        case SlotAllocation::SlotType::DISCOVERY_RX: {
            result = hardware_->setState(radio::RadioState::kReceive);
            if (!result) {
                LOG_ERROR("Failed to set radio to receive for discovery: %s",
                          result.GetErrorMessage().c_str());
            }
            in_subslotted_slot_ = true;
            ArmListenWindow(slot_type, slot);

            // Fallback TX: join responses are queued as DISCOVERY_TX but the
            // joining node has no DISCOVERY_TX slot yet.
            const auto& discovery_subslot_config =
                config_.getDiscoverySubslotConfig();
            result = TrySendSubslottedMessage(
                SlotAllocation::SlotType::DISCOVERY_TX,
                discovery_subslot_config,
                ComputeSubslotIdentifier(discovery_subslot_config));
            if (!result) {
                LOG_ERROR("Failed to send discovery fallback TX: %s",
                          result.GetErrorMessage().c_str());
            }
            break;
        }
        case SlotAllocation::SlotType::RX:
        case SlotAllocation::SlotType::CONTROL_RX:
        case SlotAllocation::SlotType::SYNC_BEACON_RX:
            // Set radio to receive mode for all RX slot types
            result = hardware_->setState(radio::RadioState::kReceive);
            if (!result) {
                LOG_ERROR("Failed to set radio to receive: %s",
                          result.GetErrorMessage().c_str());
            }
            // An RX slot is a listening window that may carry more than one
            // transmission (timing jitter can defer a neighbour's packet into
            // this slot). Keep the radio in RX for the whole slot instead of
            // sleeping after the first packet.
            in_rx_slot_ = true;
            ArmListenWindow(slot_type, slot);
            break;

        case SlotAllocation::SlotType::SLEEP:
        default:
            if (security_engine_) {
                // The node neither sends nor listens here: a write of the
                // security record that waits is done now
                security_engine_->RunDeferredWrites(
                    superframe_service_->GetSlotDuration());
            }
            SleepThroughSleepRun();
            break;
    }
}

bool LoRaMeshProtocol::StartsAfterListenWindow(uint32_t nominal_start_ms,
                                               bool waited_for_start) const {
    if (!config_.getShortListenWindow() || !superframe_service_) {
        return false;
    }
    const uint32_t time_in_slot = superframe_service_->GetTimeInSlot();
    const uint32_t latest_ms =
        lora_mesh::ListenLatestStartMs(nominal_start_ms, waited_for_start);
    if (time_in_slot <= latest_ms) {
        return false;
    }
    LOG_WARNING("TX skip: in_slot=%" PRIu32 " is past the latest start %" PRIu32
                " of the listen window",
                time_in_slot, latest_ms);
    return true;
}

uint8_t LoRaMeshProtocol::SyncBeaconLayoutFrameSize() const {
    if (sync_beacon_frame_size_ != 0) {
        return sync_beacon_frame_size_;
    }
    const size_t size =
        BaseHeader::Size() + SyncBeaconHeader::SyncBeaconFieldsSize() +
        FrameOverhead() +
        (security_engine_ ? security::kBeaconTagSize - security::kTagSize : 0);
    return static_cast<uint8_t>(size);
}

lora_mesh::ListenPlan LoRaMeshProtocol::BuildSubslotListenPlan(
    const lora_mesh::SubslotConfig& config, uint8_t layout_frame_size,
    uint32_t drift_ms, uint32_t side_ms, uint32_t detect_ms) const {
    const uint32_t slot_ms = superframe_service_->GetSlotDuration();
    const uint32_t layout_toa_ms = hardware_->getTimeOnAir(layout_frame_size);

    // Identifier k is assigned subslot k while k is a usable subslot
    std::array<uint32_t, lora_mesh::kMaxListenWindows> starts{};
    size_t count = 0;
    for (uint16_t k = 0; k < config.num_subslots; ++k) {
        const auto timing = lora_mesh::SubslotScheduler::ComputeTiming(
            slot_ms, config, k, layout_toa_ms, layout_toa_ms);
        if (!timing.is_valid || count == starts.size()) {
            return {};
        }
        if (timing.assigned_subslot != k) {
            break;
        }
        starts[count++] = timing.tx_start_offset_ms;
    }
    return lora_mesh::ListenPlan::Subslots(slot_ms, starts.data(), count,
                                           config.guard_time_ms, drift_ms,
                                           side_ms, detect_ms);
}

void LoRaMeshProtocol::ArmListenWindow(SlotAllocation::SlotType slot_type,
                                       uint16_t slot) {
    if (!config_.getShortListenWindow() || !radio_reports_activity_) {
        return;
    }
    const auto schedule_age_ms = network_service_->GetConfirmedScheduleAgeMs();
    if (!schedule_age_ms) {
        return;
    }
    // A schedule confirmed after the last light sleep carries none of its
    // clock error
    if (GetRTOS().getTickCount() - listen_sleep_end_ms_ >= *schedule_age_ms) {
        listen_sleep_error_ms_ = 0;
    }
    uint32_t drift_ms = lora_mesh::ListenDriftAllowanceMs(*schedule_age_ms) +
                        listen_sleep_error_ms_;
    if (security_engine_) {
        // In authenticated mode beacons may have moved the schedule since
        // the node's timing proof. The node can be off by that much
        // against a sender.
        const int64_t shift_ms = security_engine_->timing().shift_ms;
        drift_ms += static_cast<uint32_t>(std::min<int64_t>(
            shift_ms < 0 ? -shift_ms : shift_ms, kUnknownSleepErrorMs));
    }
    const uint32_t detect_ms = lora_mesh::ListenDetectTimeMs(
        hardware_->getSpreadingFactor(), hardware_->getBandwidth(),
        hardware_->getPreambleLength());
    const uint32_t guard_ms = config_.getGuardTime();

    lora_mesh::ListenPlan plan;
    switch (slot_type) {
        case SlotAllocation::SlotType::RX:
        case SlotAllocation::SlotType::CONTROL_RX:
            plan = lora_mesh::ListenPlan::Guarded(
                superframe_service_->GetSlotDuration(), guard_ms, drift_ms,
                detect_ms);
            break;
        case SlotAllocation::SlotType::SYNC_BEACON_RX:
            // The manager sends its beacon in slot 0 after one guard time;
            // forwarders send in the subslots of the later sync slots
            if (slot == 0) {
                plan = lora_mesh::ListenPlan::Guarded(
                    superframe_service_->GetSlotDuration(), guard_ms, drift_ms,
                    detect_ms);
                break;
            }
            // A manager listens in the rest of the sync band for a beacon
            // forwarded under another manager of its network. That half
            // of the network keeps its own time: whole slots.
            if (network_service_->GetState() ==
                lora_mesh::INetworkService::ProtocolState::NETWORK_MANAGER) {
                return;
            }
            [[fallthrough]];
        case SlotAllocation::SlotType::SYNC_BEACON_TX:
            plan = BuildSubslotListenPlan(config_.getSyncBeaconSubslotConfig(),
                                          SyncBeaconLayoutFrameSize(), drift_ms,
                                          0, detect_ms);
            break;
        case SlotAllocation::SlotType::DISCOVERY_RX:
            // A joiner has its timing from a single beacon: one guard time
            // more on both sides of every start
            plan = BuildSubslotListenPlan(
                config_.getDiscoverySubslotConfig(),
                security_engine_ ? kDiscoveryLayoutFrameSizeAuthenticated
                                 : kDiscoveryLayoutFrameSize,
                drift_ms, guard_ms, detect_ms);
            break;
        default:
            return;
    }
    if (plan.IsWholeSlot()) {
        return;
    }
    if (hardware_->GetReceiveActivity() ==
        radio::ReceiveActivity::kUnsupported) {
        LOG_INFO(
            "Radio does not report arriving frames: listening to whole "
            "slots");
        radio_reports_activity_ = false;
        return;
    }

    listen_plan_ = plan;
    listen_slot_ = slot;
    listen_armed_ = true;
    listen_radio_on_ = true;
    listen_hold_ = false;
    listen_tx_pending_ = false;
    AdvanceListenPlan();
}

void LoRaMeshProtocol::DisarmListenWindow() {
    listen_armed_ = false;
    listen_step_set_ = false;
    Result result = hardware_->setState(radio::RadioState::kReceive);
    if (!result) {
        LOG_WARNING("Failed to set radio to receive: %s",
                    result.GetErrorMessage().c_str());
    }
}

uint32_t LoRaMeshProtocol::TimeUntilListenStep() const {
    if (!listen_armed_ || !listen_step_set_) {
        return std::numeric_limits<uint32_t>::max();
    }
    const uint32_t now = GetRTOS().getTickCount();
    return utils::TimeReached(now, listen_step_ms_) ? 0 : listen_step_ms_ - now;
}

void LoRaMeshProtocol::ServiceListenWindow() {
    if (!listen_armed_ || !listen_step_set_ ||
        !utils::TimeReached(GetRTOS().getTickCount(), listen_step_ms_)) {
        return;
    }
    listen_step_set_ = false;
    AdvanceListenPlan();
}

void LoRaMeshProtocol::AdvanceListenPlan() {
    if (!listen_armed_) {
        return;
    }
    const auto state = network_service_->GetState();
    const bool in_network =
        state == lora_mesh::INetworkService::ProtocolState::NORMAL_OPERATION ||
        state == lora_mesh::INetworkService::ProtocolState::NETWORK_MANAGER;
    if (!in_network || superframe_service_->GetCurrentSlot() != listen_slot_) {
        DisarmListenWindow();
        return;
    }
    // An own transmission or an arriving frame ends with a radio event,
    // which calls this function again
    if (interrupt_driven_transmit_ && hardware_->IsTransmitting()) {
        listen_tx_pending_ = true;
    }
    if (listen_tx_pending_ || listen_hold_) {
        listen_step_set_ = false;
        return;
    }

    const uint32_t time_in_slot = superframe_service_->GetTimeInSlot();
    const auto step = listen_plan_.StepAt(time_in_slot);
    Result result = Result::Success();
    if (step.listen) {
        result = hardware_->setState(radio::RadioState::kReceive);
        listen_radio_on_ = true;
    } else {
        if (listen_radio_on_) {
            const auto activity = hardware_->GetReceiveActivity();
            if (activity == radio::ReceiveActivity::kUnsupported) {
                radio_reports_activity_ = false;
                DisarmListenWindow();
                return;
            }
            if (activity == radio::ReceiveActivity::kFrame) {
                listen_hold_ = true;
                listen_step_set_ = false;
                return;
            }
        }
        result = hardware_->setState(radio::RadioState::kSleep);
        listen_radio_on_ = false;
    }
    if (!result) {
        LOG_WARNING("Failed to set radio state for the listen window: %s",
                    result.GetErrorMessage().c_str());
    }

    listen_step_set_ = step.has_next;
    if (step.has_next) {
        listen_step_ms_ =
            GetRTOS().getTickCount() + (step.next_ms - time_in_slot);
    }
}

uint16_t LoRaMeshProtocol::GetNextActiveSlot() {
    const uint16_t current_slot = superframe_service_->GetCurrentSlot();
    uint16_t next_active = superframe_service_->GetTotalSlots();
    network_service_->ForEachSlot([&](const SlotAllocation& allocation) {
        if (allocation.slot_number > current_slot &&
            allocation.slot_number < next_active &&
            allocation.type != SlotAllocation::SlotType::SLEEP) {
            next_active = allocation.slot_number;
        }
    });
    return next_active;
}

uint32_t LoRaMeshProtocol::GetTimeUntilSlot(uint16_t slot) {
    const uint32_t now = GetRTOS().getTickCount();
    const uint32_t slot_start = superframe_service_->GetSlotStartTime(slot);
    return utils::TimeReached(now, slot_start) ? 0 : slot_start - now;
}

bool LoRaMeshProtocol::ListensUntilSyncBeacon(uint16_t slot) {
    const uint16_t total = superframe_service_->GetTotalSlots();
    if (total == 0) {
        return false;
    }
    std::vector<SlotAllocation::SlotType> types(
        total, SlotAllocation::SlotType::SLEEP);
    network_service_->ForEachSlot([&](const SlotAllocation& allocation) {
        if (allocation.slot_number < total) {
            types[allocation.slot_number] = allocation.type;
        }
    });
    for (uint16_t i = 0; i < total; ++i) {
        switch (types[(slot + i) % total]) {
            case SlotAllocation::SlotType::SYNC_BEACON_RX:
                return true;
            case SlotAllocation::SlotType::TX:
            case SlotAllocation::SlotType::CONTROL_TX:
            case SlotAllocation::SlotType::SYNC_BEACON_TX:
            case SlotAllocation::SlotType::DISCOVERY_TX:
                return false;
            default:
                break;
        }
    }
    return false;
}

void LoRaMeshProtocol::SleepThroughSleepRun() {
    // The radio sleeps in every SLEEP slot
    Result result = hardware_->setState(radio::RadioState::kSleep);
    if (!result) {
        LOG_ERROR("Failed to set radio to sleep: %s",
                  result.GetErrorMessage().c_str());
    }

    // A frame still in the air keeps the MCU awake for this slot: the radio
    // sleeps when the frame has left, and a later slot of the run sleeps
    // the MCU
    if (interrupt_driven_transmit_ && hardware_->IsTransmitting()) {
        return;
    }

    // The MCU sleeps once per run of SLEEP slots, through the whole run: a
    // node woken at the end of the run (or still asleep) only keeps the radio
    // asleep in the run's later slots
    if (current_power_state_ == power::PowerState::LIGHT_SLEEP ||
        (!prepare_sleep_callback_ && !config_.getDeepSleepPolicy().enabled)) {
        return;
    }
    const char* hold = network_service_->GetSleepHold();
    if (hold != logged_sleep_hold_) {
        if (hold) {
            LOG_DEBUG("MCU stays awake: %s", hold);
        }
        logged_sleep_hold_ = hold;
    }
    if (hold) {
        return;
    }
    const uint16_t next_active = GetNextActiveSlot();
    const uint32_t until_active = GetTimeUntilSlot(next_active);
    if (TryDeepSleep(until_active, next_active) || !prepare_sleep_callback_) {
        return;
    }

    // Wake the MCU before the next active slot starts, so the callback,
    // radio transition and peripheral init are done in time even when the
    // sleep clock runs slow
    const power::SleepClockCalibration sleep_clock =
        network_service_->GetSleepClockCalibration(power::SleepKind::LIGHT);
    const uint32_t wake_margin =
        config_.getWakeUpGuardTime() +
        config_.getDeepSleepPolicy().SleepClockAllowanceMs(
            until_active, sleep_clock.IsCalibrated());
    if (until_active <= wake_margin + kMinLightSleepMs) {
        return;
    }

    power::SleepContext ctx{};
    ctx.requested_state = power::PowerState::LIGHT_SLEEP;
    ctx.current_slot = superframe_service_->GetCurrentSlot();
    ctx.has_pending_messages = message_queue_service_->HasAnyMessages();
    ctx.sleep_duration_ms = until_active - wake_margin;

    // Application-level power management (disable GPS, sensors, etc.)
    LOG_DEBUG("Invoking prepare-sleep callback for slot %u (%" PRIu32 " ms)",
              ctx.current_slot, ctx.sleep_duration_ms);
    auto sleep_result = prepare_sleep_callback_(ctx);
    if (!sleep_result.allow_sleep) {
        // The radio still sleeps, but the wake callback will not fire
        LOG_DEBUG("Sleep vetoed by user callback");
        return;
    }

    // The sleep timer and the clock after the sleep run on the RC sleep
    // clock: ask for the sleep in its time and remove its learned error from
    // the clock afterwards. Another wake-up source can end the sleep before
    // the timer, so the time the sleep clock counted is what the RTOS reports
    const auto requested_ms =
        static_cast<uint32_t>(sleep_clock.ToClockMs(ctx.sleep_duration_ms));
    // No task runs while the MCU sleeps, so none can feed the watchdog
    const bool watchdog_configured = config_.getTaskWatchdog().enabled;
    if (watchdog_configured) {
        GetRTOS().WatchdogPauseAll();
    }
    const uint32_t counted_ms = GetRTOS().LightSleep(requested_ms);
    if (watchdog_configured) {
        GetRTOS().WatchdogResumeAll();
    }
    const auto real_ms =
        static_cast<uint32_t>(sleep_clock.ToRealMs(counted_ms));
    if (counted_ms != real_ms) {
        GetRTOS().ContinueTickCountFrom(GetRTOS().getTickCount() - counted_ms +
                                        real_ms);
    }
    network_service_->RecordSleepForCalibration(power::SleepKind::LIGHT,
                                                real_ms);
    // Until the next sync beacon the clock is off by up to the allowance
    // of a calibrated sleep clock. The error of a sleep clock that is not
    // calibrated is not known.
    const uint32_t sleep_error_ms =
        sleep_clock.IsCalibrated()
            ? config_.getDeepSleepPolicy().SleepClockAllowanceMs(real_ms, true)
            : kUnknownSleepErrorMs;
    listen_sleep_error_ms_ = std::min<uint32_t>(
        kUnknownSleepErrorMs, listen_sleep_error_ms_ + sleep_error_ms);
    listen_sleep_end_ms_ = GetRTOS().getTickCount();
    // Timers stood still while the MCU slept: let the superframe service
    // recompute its next slot boundary from the current time
    superframe_service_->NotifyWokeUp();

    // The wake callback fires at the next active slot
    current_power_state_ = power::PowerState::LIGHT_SLEEP;
}

Result LoRaMeshProtocol::CheckResumeStateCapacity(
    const LoRaMeshProtocolConfig& config) {
    const auto store = config.getStateStore();
    if (!config.getDeepSleepPolicy().enabled || !store) {
        return Result::Success();
    }
    const SlotConfig& slots = config.getSlotConfig();
    const size_t superframe_slots =
        std::min<size_t>(slots.max_superframe_slots, kMaxSuperframeSlots);
    const size_t nodes = config.getMaxNetworkNodes();
    // A node in authenticated mode saves the state of the mode as well
    const bool authenticated =
        config.getSecurityMode() == security::SecurityMode::kAuthenticated;
    const size_t worst_case = storage::ResumeSnapshotCodec::WorstCaseSize(
        nodes, superframe_slots, authenticated);
    const size_t capacity = store->Capacity();
    if (worst_case <= capacity) {
        return Result::Success();
    }
    // Largest network of the same superframe whose state always fits
    size_t fitting_nodes = 0;
    while (fitting_nodes < nodes && storage::ResumeSnapshotCodec::WorstCaseSize(
                                        fitting_nodes + 1, superframe_slots,
                                        authenticated) <= capacity) {
        ++fitting_nodes;
    }
    return Result(
        LoraMesherErrorCode::kBufferOverflow,
        "Deep sleep is not guaranteed: the saved state of a member can reach " +
            std::to_string(worst_case) + " bytes (" + std::to_string(nodes) +
            " nodes, superframe of " + std::to_string(superframe_slots) +
            " slots) and the state store holds " + std::to_string(capacity) +
            ". It always fits up to " + std::to_string(fitting_nodes) +
            " nodes. A node whose state does not fit stays awake. Lower "
            "max_network_nodes or max_superframe_slots, or use a larger "
            "store");
}

bool LoRaMeshProtocol::DiscardStoredState(storage::IStateStore& store) {
    store.Clear();
    if (!security_engine_) {
        return true;
    }
    if (store.Load().has_value()) {
        if (!state_erase_pending_) {
            LOG_ERROR("Resume snapshot not erased: the node stays silent");
        }
        state_erase_pending_ = true;
        return false;
    }
    state_erase_pending_ = false;
    security_engine_->Unlock();
    return true;
}

bool LoRaMeshProtocol::TryDeepSleep(uint32_t until_active_ms,
                                    uint16_t next_active_slot) {
    const power::DeepSleepPolicy& policy = config_.getDeepSleepPolicy();
    auto store = config_.getStateStore();
    if (!policy.enabled || !store || !store->AllowsFrequentWrites()) {
        return false;
    }
    if (state_erase_pending_ && !DiscardStoredState(*store)) {
        return false;
    }
    const power::SleepClockCalibration sleep_clock =
        network_service_->GetSleepClockCalibration(power::SleepKind::DEEP);
    const uint32_t margin =
        policy.WakeMarginMs(until_active_ms, config_.getWakeUpGuardTime(),
                            sleep_clock.IsCalibrated());
    if (until_active_ms <= margin ||
        until_active_ms - margin < policy.min_sleep_ms) {
        return false;
    }
    const uint32_t sleep_ms = until_active_ms - margin;

    if (!ListensUntilSyncBeacon(next_active_slot)) {
        LOG_DEBUG("No deep sleep: the node transmits before its next beacon");
        return false;
    }
    if (message_queue_service_->HasAnyMessages()) {
        LOG_DEBUG("No deep sleep: messages queued");
        return false;
    }
    if (const char* blocker = network_service_->GetDeepSleepBlocker()) {
        LOG_DEBUG("No deep sleep: %s", blocker);
        return false;
    }
    auto snapshot = network_service_->CaptureResumeSnapshot();
    if (!snapshot) {
        return false;
    }

    const uint32_t now = GetRTOS().getTickCount();
    storage::ResumeTiming& timing = snapshot->timing;
    timing.tick_at_save_ms = now;
    timing.persistent_time_at_save_us = GetRTOS().GetPersistentTimeUs();
    timing.wake_deadline_ms = now + until_active_ms;
    timing.superframe_start_ms = superframe_service_->GetSlotStartTime(0);
    timing.superframes_completed =
        superframe_service_->GetSuperframeStats().superframes_completed;
    timing.slot_duration_ms = superframe_service_->GetSlotDuration();
    timing.total_slots = superframe_service_->GetTotalSlots();
    if (security_engine_) {
        // From here to the resume the node seals and accepts nothing. Each
        // way out of this function that does not sleep lifts the lock.
        network_service_->BookTimingDriftBeforeSleep();
        // A write that waits is done before the sleep
        security_engine_->RunDeferredWrites(
            superframe_service_->GetSlotDuration());
        const auto security_state = security_engine_->Capture();
        snapshot->security.assign(security_state.begin(), security_state.end());
    }
    const auto keep_awake = [this]() {
        if (security_engine_) {
            security_engine_->Unlock();
        }
        return false;
    };
    auto blob = storage::ResumeSnapshotCodec::Encode(*snapshot);
    if (!blob) {
        LOG_WARNING("No deep sleep: the state cannot be encoded");
        return keep_awake();
    }

    if (prepare_sleep_callback_) {
        power::SleepContext ctx{};
        ctx.requested_state = power::PowerState::DEEP_SLEEP;
        ctx.current_slot = superframe_service_->GetCurrentSlot();
        ctx.has_pending_messages = false;
        ctx.sleep_duration_ms = sleep_ms;
        if (!prepare_sleep_callback_(ctx).allow_sleep) {
            LOG_DEBUG("Deep sleep vetoed by user callback");
            return keep_awake();
        }
    }

    Result result = store->Save(*blob);
    if (!result) {
        LOG_WARNING("No deep sleep: %s", result.GetErrorMessage().c_str());
        if (security_engine_) {
            // The node goes on sealing only once whatever part of the state
            // was written is erased, so that it is never resumed
            DiscardStoredState(*store);
            return false;
        }
        return keep_awake();
    }
    // The application may have queued a message meanwhile; it would be lost
    if (message_queue_service_->HasAnyMessages()) {
        DiscardStoredState(*store);
        LOG_DEBUG("No deep sleep: messages queued");
        return false;
    }
    LOG_INFO("Deep sleep for %" PRIu32 " ms (state %zu bytes, waking %" PRIu32
             " ms early)",
             sleep_ms, blob->size(), margin);
    current_power_state_ = power::PowerState::DEEP_SLEEP;
    // The node restarts when it wakes; nothing feeds on the way down
    if (config_.getTaskWatchdog().enabled) {
        GetRTOS().WatchdogPauseAll();
    }
    GetRTOS().DeepSleep(static_cast<uint32_t>(sleep_clock.ToClockMs(sleep_ms)));
    return true;
}

LoRaMeshProtocol::ServiceConfiguration LoRaMeshProtocol::CreateServiceConfig(
    const LoRaMeshProtocolConfig& config) {

    ServiceConfiguration service_config;

    // Network configuration
    service_config.network_config.node_address = config.getNodeAddress();
    service_config.network_config.hello_interval_ms = 60000;
    // A node is erased a fixed time after its route expired
    const uint32_t route_timeout_ms = config.getRouteTimeout();
    service_config.network_config.route_timeout_ms = route_timeout_ms;
    service_config.network_config.node_timeout_ms =
        route_timeout_ms > UINT32_MAX - kNodeRemovalGraceMs
            ? UINT32_MAX
            : route_timeout_ms + kNodeRemovalGraceMs;
    service_config.network_config.max_hops = config.getMaxHops();
    service_config.network_config.max_packet_size = config.getMaxPacketSize();
    service_config.network_config.slots = config.getSlotConfig();
    service_config.network_config.guard_time_ms = config.getGuardTime();
    service_config.network_config.log_routing_capabilities =
        config.getLogRoutingCapabilities();
    service_config.network_config.routing_log = config.getRoutingLog();
    service_config.network_config.routing_log_table_interval_ms =
        config.getRoutingLogTableIntervalMs();

    // Message queue configuration
    service_config.message_queue_size = 10;

    // Superframe update interval
    service_config.superframe_update_interval_ms = 20;

    return service_config;
}

#ifdef DEBUG
LoRaMeshProtocol::ServiceConfiguration
LoRaMeshProtocol::CreateServiceConfigForTest(
    const LoRaMeshProtocolConfig& config) {

    ServiceConfiguration service_config;

    // Network configuration
    service_config.network_config.node_address = config.getNodeAddress();
    service_config.network_config.hello_interval_ms = DEFAULT_HELLO_INTERVAL_MS;
    service_config.network_config.route_timeout_ms = config.getRouteTimeout();
    service_config.network_config.node_timeout_ms = config.getRouteTimeout();
    service_config.network_config.guard_time_ms = config.getGuardTime();
    service_config.network_config.max_hops = config.getMaxHops();
    service_config.network_config.max_packet_size = config.getMaxPacketSize();
    service_config.network_config.slots = config.getSlotConfig();

    // Message queue configuration
    service_config.message_queue_size = 10;

    // Superframe update interval
    service_config.superframe_update_interval_ms = 20;

    return service_config;
}
#endif  // DEBUG

Result LoRaMeshProtocol::StartDiscovery() {
    if (!superframe_service_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Superframe service not initialized");
    }

    // Clean DISCOVERY_TX data messages
    if (message_queue_service_) {
        message_queue_service_->ClearQueue(
            SlotAllocation::SlotType::DISCOVERY_TX);
    }

    // Start discovery in superframe service
    Result result = superframe_service_->StartSuperframeDiscovery();
    if (!result) {
        return result;
    }

    // Notify network service to start discovery
    return network_service_->StartDiscovery(
        superframe_service_->GetDiscoveryTimeout());
}

uint32_t LoRaMeshProtocol::GetDiscoveryTimeout() {
    if (!superframe_service_) {
        return 0;  // No discovery timeout if service not initialized
    }

    return superframe_service_->GetDiscoveryTimeout();
}

uint32_t LoRaMeshProtocol::GetJoinTimeout() {
    if (!network_service_) {
        return 0;  // No join timeout if service not initialized
    }

    // Join timeout is typically the superframe duration
    return network_service_->GetJoinTimeout();
}

uint32_t LoRaMeshProtocol::GetSlotDuration() {
    if (!superframe_service_) {
        return 0;  // No slot duration if service not initialized
    }

    return superframe_service_->GetSlotDuration();
}

uint32_t LoRaMeshProtocol::GetTimeUntilNextDataSlot(
    uint32_t guard_time_ms) const {
    if (!superframe_service_ || !network_service_)
        return 0;

    const uint32_t superframe_duration =
        superframe_service_->GetSuperframeDuration();
    if (superframe_duration == 0)
        return 0;

    const uint32_t now = GetRTOS().getTickCount();
    uint32_t best_wait = UINT32_MAX;

    for (const auto& slot : network_service_->GetSlotTable()) {
        if (slot.type !=
            types::protocols::lora_mesh::SlotAllocation::SlotType::TX)
            continue;

        const uint32_t wait = ComputeWaitUntilSlot(
            superframe_service_->GetSlotStartTime(slot.slot_number), now,
            superframe_duration, guard_time_ms);
        if (wait < best_wait) {
            best_wait = wait;
        }
    }

    return (best_wait == UINT32_MAX) ? 0 : best_wait;
}

uint32_t LoRaMeshProtocol::ComputeWaitUntilSlot(uint32_t slot_start_ms,
                                                uint32_t now_ms,
                                                uint32_t superframe_duration_ms,
                                                uint32_t guard_time_ms) {
    // Signed distance to the slot start, valid across tick counter wrap
    const int32_t delta = static_cast<int32_t>(slot_start_ms - now_ms);

    uint32_t time_until;
    if (delta > 0) {
        time_until = static_cast<uint32_t>(delta);
    } else {
        // Slot start has passed: the slot recurs every superframe
        const uint32_t elapsed = now_ms - slot_start_ms;
        time_until =
            superframe_duration_ms - (elapsed % superframe_duration_ms);
    }

    // Too close to prepare the send: use the following occurrence
    if (time_until <= guard_time_ms) {
        time_until += superframe_duration_ms;
    }

    return (time_until > guard_time_ms) ? (time_until - guard_time_ms) : 0;
}

uint8_t LoRaMeshProtocol::GetDataSlotsPerSuperframe() const {
    if (!network_service_)
        return 0;
    uint8_t count = 0;
    for (const auto& slot : network_service_->GetSlotTable()) {
        if (slot.type ==
            types::protocols::lora_mesh::SlotAllocation::SlotType::TX)
            count++;
    }
    return count;
}

uint32_t LoRaMeshProtocol::GetSuperframeDuration() const {
    if (!superframe_service_)
        return 0;
    return superframe_service_->GetSuperframeDuration();
}

bool LoRaMeshProtocol::HasMemberSchedule() const {
    if (!network_service_ || !superframe_service_) {
        return false;
    }
    const auto state = network_service_->GetState();
    const bool is_member =
        state == lora_mesh::INetworkService::ProtocolState::NORMAL_OPERATION ||
        state == lora_mesh::INetworkService::ProtocolState::NETWORK_MANAGER;
    return is_member && IsSynchronized() &&
           !network_service_->IsAwaitingResync();
}

std::optional<SilentWindow> LoRaMeshProtocol::PlaceSilentWindow(
    const lora_mesh::SlotScheduler::SilentRun& run, uint32_t slot_start_ms,
    uint32_t now_ms, uint32_t slot_duration_ms, uint32_t airtime_ms,
    uint32_t guard_ms) {
    // Times relative to now: the run began at or before the slot in progress
    // when slots_ahead is 0, and lies ahead otherwise
    const int64_t into_slot = static_cast<int32_t>(now_ms - slot_start_ms);
    const int64_t slot_ms = slot_duration_ms;
    const int64_t run_begin =
        (static_cast<int64_t>(run.slots_ahead) - run.slots_elapsed) * slot_ms -
        into_slot;
    const int64_t run_end =
        (static_cast<int64_t>(run.slots_ahead) + run.slot_count) * slot_ms -
        into_slot;

    const int64_t begin = std::max<int64_t>(0, run_begin + guard_ms);
    const int64_t end = run_end - guard_ms;
    const int64_t needed = std::max<int64_t>(1, airtime_ms);
    if (end - begin < needed || end > INT32_MAX) {
        return std::nullopt;
    }

    SilentWindow window;
    window.time_until_start_ms = static_cast<uint32_t>(begin);
    window.duration_ms = static_cast<uint32_t>(end - begin);
    window.start_slack_ms = window.duration_ms - airtime_ms;
    window.start_ms = now_ms + window.time_until_start_ms;
    window.first_slot = run.first_slot;
    window.slot_count = run.slot_count;
    window.guard_ms = guard_ms;
    window.network_wide = run.in_sleep_band;
    return window;
}

std::optional<SilentWindow> LoRaMeshProtocol::GetNextSilentWindow(
    uint32_t airtime_ms, uint32_t guard_ms, bool network_wide_only) const {
    if (!HasMemberSchedule()) {
        return std::nullopt;
    }
    const uint32_t slot_ms = superframe_service_->GetSlotDuration();
    const uint16_t total_slots = superframe_service_->GetTotalSlots();
    const uint64_t superframe_ms = static_cast<uint64_t>(slot_ms) * total_slots;
    if (superframe_ms == 0 || superframe_ms > INT32_MAX) {
        return std::nullopt;
    }
    // A run under way needs the airtime and the end guard, a run ahead
    // needs the start guard too: shorter runs are not worth placing
    const uint64_t needed_ms =
        static_cast<uint64_t>(airtime_ms) + static_cast<uint64_t>(guard_ms);
    const uint64_t needed_slots =
        std::max<uint64_t>(1, (needed_ms + slot_ms - 1) / slot_ms);
    if (needed_slots > total_slots) {
        return std::nullopt;
    }
    const auto min_slots = static_cast<uint16_t>(needed_slots);

    // Slot in progress, from the position of now inside the superframe
    const uint32_t now = GetRTOS().getTickCount();
    const uint32_t origin = superframe_service_->GetSlotStartTime(0);
    const int64_t period = static_cast<int64_t>(superframe_ms);
    int64_t position = static_cast<int32_t>(now - origin) % period;
    if (position < 0) {
        position += period;
    }
    const auto current_slot = static_cast<uint16_t>(position / slot_ms);
    const uint32_t slot_start = now - static_cast<uint32_t>(position % slot_ms);

    // Runs in the order they come, through one superframe and back to the
    // slot in progress: the first one that holds the request is the answer
    uint32_t skipped = 0;
    std::optional<uint32_t> generation;
    while (skipped <= total_slots) {
        const auto from_slot =
            static_cast<uint16_t>((current_slot + skipped) % total_slots);
        auto run = network_service_->FindSilentRun(
            from_slot, total_slots, min_slots, network_wide_only);
        if (!run || (generation && run->generation != *generation)) {
            return std::nullopt;
        }
        generation = run->generation;
        const uint32_t next = skipped + run->slots_ahead + run->slot_count;
        if (skipped > 0) {
            // The run lies ahead of the slot in progress
            run->slots_ahead =
                static_cast<uint16_t>(skipped + run->slots_ahead);
            run->slots_elapsed = 0;
        }
        auto window = PlaceSilentWindow(*run, slot_start, now, slot_ms,
                                        airtime_ms, guard_ms);
        if (window) {
            window->generation = run->generation;
            window->superframe_ms = static_cast<uint32_t>(superframe_ms);
            window->schedule_origin_ms = origin;
            return window;
        }
        skipped = next;
    }
    return std::nullopt;
}

uint32_t LoRaMeshProtocol::GetSilentWindowGeneration() const {
    return network_service_ ? network_service_->GetSilentGeneration() : 0;
}

bool LoRaMeshProtocol::IsSilentWindowValid(const SilentWindow& window) const {
    if (!HasMemberSchedule() || window.duration_ms == 0) {
        return false;
    }
    if (window.generation != network_service_->GetSilentGeneration() ||
        window.superframe_ms != superframe_service_->GetSuperframeDuration()) {
        return false;
    }
    // Clock corrections move the slot grid; the guard absorbs small ones
    const int32_t moved = utils::WrapToPeriod(
        static_cast<int32_t>(superframe_service_->GetSlotStartTime(0) -
                             window.schedule_origin_ms),
        window.superframe_ms);
    if (static_cast<uint32_t>(std::abs(moved)) > window.guard_ms) {
        return false;
    }
    const uint32_t end_ms = window.start_ms + window.duration_ms;
    return !utils::TimeReached(GetRTOS().getTickCount(), end_ms);
}

size_t LoRaMeshProtocol::GetTxQueueSize() const {
    return message_queue_service_->GetQueueSize(
        types::protocols::lora_mesh::SlotAllocation::SlotType::TX);
}

size_t LoRaMeshProtocol::GetRxQueueSize() const {
    return message_queue_service_->GetQueueSize(
        types::protocols::lora_mesh::SlotAllocation::SlotType::RX);
}

Result LoRaMeshProtocol::AddRoutingMessageToQueueService() {
    if (!message_queue_service_) {
        return Result(LoraMesherErrorCode::kInvalidState,
                      "Message queue service not initialized");
    }

    // Search if message_queue_service contains a routing_message and remove it
    message_queue_service_->RemoveMessage(loramesher::MessageType::ROUTE_TABLE);

    // Create a new routing message with broadcast destination
    auto routing_message =
        network_service_->CreateRoutingTableMessage(kBroadcastAddress);
    if (!routing_message) {
        return Result(LoraMesherErrorCode::kMemoryError,
                      "Failed to create routing message");
    }

    Result queue_result = message_queue_service_->AddMessageToQueue(
        SlotAllocation::SlotType::CONTROL_TX, std::move(routing_message));
    if (!queue_result) {
        LOG_ERROR("Failed to queue routing message: %s",
                  queue_result.GetErrorMessage().c_str());
        return queue_result;
    }

    LOG_DEBUG("Routing message added to queue for transmission");

    return Result::Success();
}

void LoRaMeshProtocol::DrainRadioEventQueue() {
    if (!radio_event_queue_) {
        return;
    }

    QueuedRadioEvent queued;

    // Drain all remaining events from the queue
    while (GetRTOS().ReceiveFromQueue(radio_event_queue_, &queued, 0) ==
               os::QueueResult::kOk &&
           queued.object != nullptr) {
        // The event is released when its owner goes out of scope
        radio::RadioEventPtr event = utils::Attach(queued);
    }
}

void LoRaMeshProtocol::DrainProtocolQueues() {
    auto& rtos = GetRTOS();
    DrainRadioEventQueue();

    ProtocolNotificationType notification;
    while (protocol_notification_queue_ &&
           rtos.ReceiveFromQueue(protocol_notification_queue_, &notification,
                                 0) == os::QueueResult::kOk) {}

    SlotTransitionData transition;
    while (slot_transition_queue_ &&
           rtos.ReceiveFromQueue(slot_transition_queue_, &transition, 0) ==
               os::QueueResult::kOk) {}
}

void LoRaMeshProtocol::NotifyProtocolTask(
    ProtocolNotificationType notification_type) {
    if (!protocol_notification_queue_) {
        LOG_WARNING("Protocol notification queue not initialized");
        return;
    }

    auto& rtos = GetRTOS();
    auto result =
        rtos.SendToQueue(protocol_notification_queue_, &notification_type, 0);

    if (result != os::QueueResult::kOk) {
        LOG_WARNING(
            "Failed to send protocol notification (type: %d), queue full",
            static_cast<int>(notification_type));
    } else {
        LOG_DEBUG("Sent protocol notification (type: %d)",
                  static_cast<int>(notification_type));
    }
}

}  // namespace protocols
}  // namespace loramesher