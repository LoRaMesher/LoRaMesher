/**
 * @file network_preset.cpp
 * @brief Implementation of the ready-made network configurations
 */

#include "network_preset.hpp"

#include <algorithm>
#include <cstdio>

#include "protocols/lora_mesh/services/slot_plan.hpp"
#include "protocols/lora_mesh/services/slot_tx_budget.hpp"
#include "protocols/lora_mesh/services/subslot_scheduler.hpp"
#include "protocols/lora_mesh/services/sync_beacon_position.hpp"
#include "types/messages/base_header.hpp"
#include "types/messages/loramesher/data_header.hpp"
#include "types/messages/loramesher/routing_table_entry.hpp"
#include "types/messages/loramesher/routing_table_header.hpp"
#include "types/messages/loramesher/sync_beacon_header.hpp"
#include "types/messages/wire_version.hpp"
#include "utils/lora_airtime.hpp"

namespace loramesher {

namespace {

using protocols::lora_mesh::ComputeManagerTxTimeMs;
using protocols::lora_mesh::ComputeSlotDurationMs;
using protocols::lora_mesh::ComputeSlotPlan;
using protocols::lora_mesh::RenewalDutyShare;
using protocols::lora_mesh::SlotPlan;
using protocols::lora_mesh::SlotPlanInput;

/// Smallest spreading factor a preset supports
constexpr uint8_t kMinPresetSpreadingFactor = 7;

/// Size of a routing table frame that carries one entry
constexpr size_t kOneEntryRoutingFrameSize =
    BaseHeader::Size() + RoutingTableHeader::RoutingTableFieldsSize() +
    RoutingTableEntry::Size();

/// Header bytes of a data packet
constexpr size_t kDataHeaderSize =
    BaseHeader::Size() + DataHeader::DataFieldsSize();

/// Values a preset sets on top of the library defaults
struct PresetValues {
    const char* name;
    uint8_t spreading_factor;
    /// Largest packet in bytes at spreading factors 7 and 8
    uint8_t max_packet_size;
    uint8_t default_data_slots;
    uint8_t max_data_slots;
    uint8_t max_network_nodes;
    SlotCount min_superframe_slots;
};

const PresetValues& ValuesOf(NetworkPreset preset) {
    static constexpr PresetValues kBalanced{
        "BALANCED", 7, 85, 3, 100, 33, kMinSuperframeSlots};
    static constexpr PresetValues kBatterySensor{
        "BATTERY_SENSOR", 7, 54, 1, 100, 50, 288};
    static constexpr PresetValues kLowLatency{
        "LOW_LATENCY", 7, 54, 1, 100, 16, kMinSuperframeSlots};
    static constexpr PresetValues kHighThroughput{
        "HIGH_THROUGHPUT", 7, 242, 6, 100, 12, kMinSuperframeSlots};
    static constexpr PresetValues kLongRange{
        "LONG_RANGE", 12, 54, 1, 100, 15, kMinSuperframeSlots};
    static constexpr PresetValues kLargeNetwork{
        "LARGE_NETWORK", 7, 106, 3, 255, 50, kMinSuperframeSlots};

    switch (preset) {
        case NetworkPreset::BATTERY_SENSOR:
            return kBatterySensor;
        case NetworkPreset::LOW_LATENCY:
            return kLowLatency;
        case NetworkPreset::HIGH_THROUGHPUT:
            return kHighThroughput;
        case NetworkPreset::LONG_RANGE:
            return kLongRange;
        case NetworkPreset::LARGE_NETWORK:
            return kLargeNetwork;
        case NetworkPreset::BALANCED:
        default:
            return kBalanced;
    }
}

/// Largest packet of a preset at a spreading factor. LONG_RANGE shortens the
/// packet with every step, which shortens the slot and the superframe.
uint8_t PresetPacketSize(NetworkPreset preset, uint8_t spreading_factor) {
    if (preset != NetworkPreset::LONG_RANGE) {
        return ValuesOf(preset).max_packet_size;
    }
    switch (spreading_factor) {
        case 9:
            return 39;
        case 10:
            return 34;
        case 11:
            return 31;
        case 12:
            return 30;
        default:
            return ValuesOf(preset).max_packet_size;
    }
}

/// Sub-band of the 863 to 870 MHz band with its TX duty cycle and power
/// limits
struct SubBand {
    double low_mhz;
    double high_mhz;
    float max_duty_cycle;
    int8_t max_power_dbm;
};

constexpr SubBand kSubBands863To870[] = {
    {863.0, 865.0, 0.001F, 14}, {865.0, 868.0, 0.01F, 14},
    {868.0, 868.6, 0.01F, 14},  {868.7, 869.2, 0.001F, 14},
    {869.4, 869.65, 0.1F, 27},  {869.7, 870.0, 0.01F, 14},
};

/// Check the channel, the power and the duty cycle against the sub-bands of
/// the 863 to 870 MHz band. A frequency outside that band is not checked.
std::string ValidateChannel(const RadioConfig& radio, float target_duty_cycle) {
    const double centre_mhz = radio.getFrequency();
    if (centre_mhz < 863.0 || centre_mhz > 870.0) {
        return "";
    }
    // Tolerance for the rounding of the configured frequency
    constexpr double kToleranceMhz = 0.0005;
    const double half_width_mhz = radio.getBandwidth() / 2000.0;
    char message[200];
    for (const SubBand& band : kSubBands863To870) {
        if (centre_mhz - half_width_mhz < band.low_mhz - kToleranceMhz ||
            centre_mhz + half_width_mhz > band.high_mhz + kToleranceMhz) {
            continue;
        }
        if (radio.getPower() > band.max_power_dbm) {
            snprintf(message, sizeof(message),
                     "A power of %d dBm exceeds the %d dBm of the %.2f to "
                     "%.2f MHz sub-band",
                     static_cast<int>(radio.getPower()),
                     static_cast<int>(band.max_power_dbm), band.low_mhz,
                     band.high_mhz);
            return message;
        }
        if (target_duty_cycle <= band.max_duty_cycle * 1.0001F) {
            return "";
        }
        snprintf(message, sizeof(message),
                 "A %.1f %% target duty cycle exceeds the %.1f %% of the "
                 "%.2f to %.2f MHz sub-band",
                 static_cast<double>(target_duty_cycle * 100.0F),
                 static_cast<double>(band.max_duty_cycle * 100.0F),
                 band.low_mhz, band.high_mhz);
        return message;
    }
    snprintf(message, sizeof(message),
             "A %.0f kHz channel centred at %.3f MHz does not fit inside one "
             "sub-band of the 863 to 870 MHz band",
             static_cast<double>(radio.getBandwidth()), centre_mhz);
    return message;
}

uint32_t TimeOnAirMs(const RadioConfig& radio, uint8_t size) {
    return airtime::CalculateTimeOnAirMs(
        radio.getSpreadingFactor(), radio.getBandwidth(), radio.getCodingRate(),
        size, radio.getPreambleLength(), radio.getCRC(),
        /*explicit_header=*/true,
        airtime::ShouldEnableLdro(radio.getSpreadingFactor(),
                                  radio.getBandwidth()));
}

/// Bytes the authenticated mode adds to every frame of the given protocol
size_t FrameOverhead(const LoRaMeshProtocolConfig& protocol) {
    return protocol.getSecurityMode() == security::SecurityMode::kAuthenticated
               ? LoRaMeshProtocolConfig::kAuthenticationTagSize
               : 0;
}

/// Largest packet the protocol uses with the given radio settings. In
/// authenticated mode the protocol raises a size whose slot is too short
/// for the frames of the mode.
uint8_t EffectiveMaxPacketSize(const RadioConfig& radio,
                               const LoRaMeshProtocolConfig& protocol) {
    const uint8_t cap = RadioConfig::GetMaxPacketSizeForSf(
        radio.getSpreadingFactor(), radio.getBandwidth());
    const uint8_t size = std::min(protocol.getMaxPacketSize(), cap);
    if (FrameOverhead(protocol) == 0) {
        return size;
    }
    return protocols::lora_mesh::AuthenticatedMaxPacketSize(
        size, cap, protocol.getGuardTime(),
        [&radio](uint8_t frame) { return TimeOnAirMs(radio, frame); });
}

/// Superframe the Network Manager announces for a network of the given size
/// Sync slots of a hop layer after the manager with these settings
uint8_t SyncSlotsPerLayerFor(const RadioConfig& radio,
                             const LoRaMeshProtocolConfig& protocol,
                             uint32_t slot_duration_ms) {
    const size_t beacon_size =
        BaseHeader::Size() + SyncBeaconHeader::SyncBeaconFieldsSize() +
        (FrameOverhead(protocol) != 0 ? wire::kAuthenticatedBeaconExtra : 0);
    const uint8_t subslots =
        protocols::lora_mesh::SubslotScheduler::SubslotsThatFit(
            slot_duration_ms, protocol.getSyncBeaconSubslotConfig(),
            TimeOnAirMs(radio, static_cast<uint8_t>(beacon_size)));
    return protocols::lora_mesh::SyncSlotsPerLayer(
        protocols::lora_mesh::SyncPositionGroups(
            protocol.getSlotConfig().Sanitized().max_network_nodes),
        subslots);
}

SlotPlan PlanFor(const RadioConfig& radio,
                 const LoRaMeshProtocolConfig& protocol, uint8_t node_count,
                 uint8_t network_depth, uint32_t slot_duration_ms) {
    const SlotConfig slots = protocol.getSlotConfig().Sanitized();
    SlotPlanInput input;
    input.config = slots;
    input.network_creator = true;
    input.control_slots = std::min(node_count, slots.max_network_nodes);
    input.network_depth = network_depth;
    input.slot_duration_ms = slot_duration_ms;
    // In authenticated mode a beacon carries a network time, and every
    // frame a tag
    const size_t frame_overhead = FrameOverhead(protocol);
    input.sync_slots_per_layer =
        SyncSlotsPerLayerFor(radio, protocol, slot_duration_ms);
    input.nm_tx_time_ms = ComputeManagerTxTimeMs(
        input.control_slots, slots.default_data_slots,
        EffectiveMaxPacketSize(radio, protocol), protocol.getGuardTime(),
        slot_duration_ms,
        [&radio](uint8_t size) { return TimeOnAirMs(radio, size); },
        frame_overhead != 0 ? wire::kAuthenticatedBeaconExtra : 0,
        frame_overhead);
    // With a key the answers to members that renew their timing proof
    // have their own share of the duty cycle
    const float renewal_share =
        frame_overhead != 0
            ? RenewalDutyShare(
                  input.control_slots, slot_duration_ms,
                  [&radio](uint8_t size) { return TimeOnAirMs(radio, size); })
            : 0.0f;
    return protocols::lora_mesh::ComputeSlotPlanWithRenewals(input,
                                                             renewal_share);
}

/// True when the superframe is long enough for the planned duty cycle
bool MeetsDutyTarget(const SlotPlan& plan, float target_duty_cycle) {
    return plan.actual_tx_duty_cycle <= target_duty_cycle * 1.0001F;
}

}  // namespace

const char* NetworkPresetName(NetworkPreset preset) {
    return ValuesOf(preset).name;
}

NetworkPresetConfig NetworkPresetConfig::Create(NetworkPreset preset,
                                                uint8_t spreading_factor) {
    RadioConfig radio;
    radio.setFrequency(kPresetFrequencyMhz);
    radio.setPower(kPresetPowerDbm);
    return Create(preset, radio, spreading_factor);
}

NetworkPresetConfig NetworkPresetConfig::Create(NetworkPreset preset,
                                                const RadioConfig& radio,
                                                uint8_t spreading_factor) {
    const PresetValues& values = ValuesOf(preset);

    NetworkPresetConfig config;
    config.radio = radio;
    config.radio.setSpreadingFactor(spreading_factor == kPresetSpreadingFactor
                                        ? values.spreading_factor
                                        : spreading_factor);
    config.radio.setBandwidth(kPresetBandwidthKhz);

    const uint8_t spreading_factor_set = config.radio.getSpreadingFactor();
    config.protocol.setMaxPacketSize(
        std::min(PresetPacketSize(preset, spreading_factor_set),
                 RadioConfig::GetMaxPacketSizeForSf(spreading_factor_set,
                                                    kPresetBandwidthKhz)));
    SlotConfig slots;
    slots.default_data_slots = values.default_data_slots;
    slots.max_data_slots = values.max_data_slots;
    slots.max_network_nodes = values.max_network_nodes;
    slots.min_superframe_slots = values.min_superframe_slots;
    config.protocol.setSlotConfig(slots);
    return config;
}

NetworkFigures NetworkPresetConfig::Estimate(uint8_t node_count,
                                             uint8_t network_depth,
                                             uint8_t heard_neighbours) const {
    const SlotConfig slots = protocol.getSlotConfig().Sanitized();

    NetworkFigures figures;
    figures.node_count = std::min(node_count, slots.max_network_nodes);
    figures.network_depth = network_depth;
    figures.max_packet_size = EffectiveMaxPacketSize(radio, protocol);
    const size_t data_overhead = kDataHeaderSize + FrameOverhead(protocol);
    figures.max_payload_bytes =
        figures.max_packet_size > data_overhead
            ? static_cast<uint8_t>(figures.max_packet_size - data_overhead)
            : 0;
    figures.slot_duration_ms = ComputeSlotDurationMs(
        TimeOnAirMs(radio, figures.max_packet_size), protocol.getGuardTime());

    const SlotPlan plan = PlanFor(radio, protocol, node_count, network_depth,
                                  figures.slot_duration_ms);
    figures.superframe_slots = plan.total_superframe_slots;
    figures.superframe_ms = static_cast<uint32_t>(plan.total_superframe_slots) *
                            figures.slot_duration_ms;
    figures.max_delay_per_hop_ms = figures.superframe_ms;
    figures.manager_duty_cycle = plan.actual_tx_duty_cycle;
    figures.renewal_duty_cycle = plan.reserved_duty_cycle;
    figures.duty_cycle_target_met =
        MeetsDutyTarget(plan, slots.target_duty_cycle);
    figures.active_band_fits = !plan.active_band_truncated;
    if (figures.superframe_ms == 0) {
        return figures;
    }

    figures.messages_per_hour = static_cast<float>(slots.default_data_slots) *
                                3600000.0F /
                                static_cast<float>(figures.superframe_ms);

    // A leaf listens to the beacon of the manager and of its parent layer,
    // forwards it in its own layer, and is awake in every control slot, in
    // its data slots and in those of the neighbours it hears, and in every
    // discovery slot
    const uint32_t layer_slots = SyncSlotsPerLayerFor(
        radio, protocol, static_cast<uint32_t>(figures.slot_duration_ms));
    const uint32_t sync_slots =
        std::min<uint32_t>(plan.sync_beacon_slots, 1U + 2U * layer_slots);
    const uint32_t heard = std::min<uint32_t>(
        heard_neighbours, plan.control_slots > 0 ? plan.control_slots - 1U : 0);
    const uint32_t data_slots = std::min<uint32_t>(
        (heard + 1U) * slots.default_data_slots, plan.total_data_slots);
    const uint32_t awake_slots = std::min<uint32_t>(
        sync_slots + plan.control_slots + data_slots + plan.discovery_slots,
        plan.total_superframe_slots);
    figures.radio_on_fraction = static_cast<float>(awake_slots) /
                                static_cast<float>(plan.total_superframe_slots);
    return figures;
}

std::string NetworkPresetConfig::Validate() const {
    std::string error = radio.Validate();
    if (!error.empty()) {
        return error;
    }
    error = protocol.Validate();
    if (!error.empty()) {
        return error;
    }
    if (radio.getSpreadingFactor() < kMinPresetSpreadingFactor) {
        return "Spreading factor not supported (7 to 12)";
    }

    const SlotConfig slots = protocol.getSlotConfig().Sanitized();
    error = ValidateChannel(radio, slots.target_duty_cycle);
    if (!error.empty()) {
        return error;
    }
    if (slots.default_data_slots == 0) {
        return "Every node needs at least 1 data slot";
    }
    if (slots.discovery_slots_per_hop == 0) {
        return "A network needs discovery slots for nodes to join";
    }
    if (slots.max_network_nodes < 2) {
        return "A network needs room for at least 2 nodes";
    }
    if (static_cast<uint32_t>(slots.default_data_slots) *
            slots.max_network_nodes >
        slots.max_data_slots) {
        return "Data slots per node times maximum nodes exceeds the maximum "
               "data slots: the last nodes to join could never send";
    }

    const uint8_t max_packet_size = EffectiveMaxPacketSize(radio, protocol);
    if (max_packet_size < kOneEntryRoutingFrameSize) {
        return "Maximum packet size too small for a routing table entry "
               "(minimum 24 bytes)";
    }
    const uint32_t slot_duration_ms = ComputeSlotDurationMs(
        TimeOnAirMs(radio, max_packet_size), protocol.getGuardTime());
    if (!protocols::lora_mesh::FitsInSlot(
            protocols::lora_mesh::kTxStartLatencyBudgetMs,
            protocol.getGuardTime(),
            TimeOnAirMs(radio, static_cast<uint8_t>(kOneEntryRoutingFrameSize +
                                                    FrameOverhead(protocol))),
            slot_duration_ms)) {
        return "Slot too short for a routing table frame: raise the maximum "
               "packet size";
    }

    // The deepest network the largest node count can form
    const uint8_t depth = static_cast<uint8_t>(std::min<uint32_t>(
        protocol.getMaxHops(), slots.max_network_nodes - 1U));
    SlotPlan plan = PlanFor(radio, protocol, slots.max_network_nodes, depth,
                            slot_duration_ms);
    if (plan.active_band_truncated) {
        return "The slots of the maximum number of nodes do not fit in the "
               "largest superframe: lower the maximum number of nodes";
    }
    if (!MeetsDutyTarget(plan, slots.target_duty_cycle)) {
        uint8_t fitting_nodes = slots.max_network_nodes;
        while (fitting_nodes > 1 &&
               !MeetsDutyTarget(plan, slots.target_duty_cycle)) {
            --fitting_nodes;
            plan = PlanFor(radio, protocol, fitting_nodes,
                           std::min<uint8_t>(depth, fitting_nodes - 1U),
                           slot_duration_ms);
        }
        char message[200];
        if (fitting_nodes > 1) {
            snprintf(message, sizeof(message),
                     "The largest superframe cannot keep %u nodes within a "
                     "%.1f %% duty cycle at SF%u: set at most %u nodes or "
                     "use a lower spreading factor",
                     static_cast<unsigned>(slots.max_network_nodes),
                     static_cast<double>(slots.target_duty_cycle * 100.0F),
                     static_cast<unsigned>(radio.getSpreadingFactor()),
                     static_cast<unsigned>(fitting_nodes));
        } else {
            snprintf(message, sizeof(message),
                     "The largest superframe cannot keep a %.1f %% duty "
                     "cycle at SF%u with these settings: use a lower "
                     "spreading factor or fewer data slots",
                     static_cast<double>(slots.target_duty_cycle * 100.0F),
                     static_cast<unsigned>(radio.getSpreadingFactor()));
        }
        return message;
    }
    return "";
}

}  // namespace loramesher
