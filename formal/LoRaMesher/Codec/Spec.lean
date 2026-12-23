/-
  LoRaMesher.Codec.Spec
  The wire format of the code against PROTOCOL_SPEC.md (sections 3 and 7).

  Each `layout_*` theorem writes the frame of one message type field by
  field in the order and with the widths that PROTOCOL_SPEC.md gives, and
  proves that the model of the C++ produces exactly those bytes. Each
  `spec_*` theorem below states a place where code and specification
  disagree, or where the specification contradicts itself.
-/
import LoRaMesher.Codec.Dispatch

namespace LoRaMesher.Codec

/-! ## Layouts that agree with the specification -/

/-- PROTOCOL_SPEC.md 7.2/7.3: destination (16 bits), source (16 bits),
type (8 bits), payload size (8 bits), little endian (3.3), 6 bytes. -/
theorem layout_base_header (h : BaseHeader) :
    h.write = w16 h.dest ++ w16 h.src ++ [h.type] ++ [h.payloadSize] ∧ h.write.length = 6 :=
  ⟨rfl, rfl⟩

/-- PROTOCOL_SPEC.md 3.2.6, DATA: base header, then next_hop (2), ttl (1),
seq_num (1), then the user payload. The size byte counts extension plus user
data. 7.3: `10+` bytes. -/
theorem layout_data {m : DataMsg} (hv : m.Valid) :
    m.toBase.serialize =
      w16 m.dest ++ w16 m.src ++ [m.type] ++ [UInt8.ofNat (4 + m.payload.length)] ++
        w16 m.nextHop ++ [m.ttl] ++ [m.seq] ++ m.payload ∧
    m.toBase.serialize.length = 10 + m.payload.length := by
  have hlen : (w16 m.nextHop ++ ([m.ttl] ++ ([m.seq] ++ m.payload))).length
      = 4 + m.payload.length := by simp; omega
  constructor
  · simp only [DataMsg.toBase, BaseMessage.serialize, BaseMessage.header, BaseHeader.write,
      DataMsg.fields, w8, List.append_assoc]
    rw [hlen]
  · rw [← DataMsg.serialize_eq hv, DataMsg.serialize_length]

/-- PROTOCOL_SPEC.md 3.2.6, DATA_BROADCAST: destination 0xFFFF, type 0x12,
next_hop 0xFFFF, ttl, seq_num, payload. -/
theorem layout_broadcast (m : BroadcastMsg) :
    m.toBase.serialize =
      w16 0xFFFF ++ w16 m.src ++ [0x12] ++ [UInt8.ofNat (4 + m.payload.length)] ++
        w16 0xFFFF ++ [m.ttl] ++ [m.seq] ++ m.payload := by
  rw [← BroadcastMsg.serialize_eq]
  simp only [BroadcastMsg.serialize, w8, List.append_assoc]
  rfl

/-- PROTOCOL_SPEC.md 3.2.6, DATA_GROUP: group destination, type 0x14, then
next_hop 0xFFFF (2), ttl (1), flags (1), seq_num (1), payload. 7.3: `11+`. -/
theorem layout_group (m : GroupMsg) :
    m.toBase.serialize =
      w16 m.group ++ w16 m.src ++ [0x14] ++ [UInt8.ofNat (5 + m.payload.length)] ++
        w16 0xFFFF ++ [m.ttl] ++ [m.flags] ++ [m.seq] ++ m.payload := by
  rw [← GroupMsg.serialize_eq]
  simp only [GroupMsg.serialize, w8, List.append_assoc]
  rfl

/-- PROTOCOL_SPEC.md 3.2.6, ACK payload: acked_seq (1), flags (1),
echo_timestamp (4). With the DataHeader an ACK frame is 16 bytes (7.3). -/
theorem layout_ack (a : AckPayload) (dest src nextHop : UInt16) (ttl seq : UInt8) :
    a.write = [a.ackedSeq] ++ [a.flags] ++ w32 a.echoTimestamp ∧
    (DataMsg.toBase ⟨dest, src, nextHop, ttl, seq, MsgType.ack, a.write⟩).serialize.length
      = 16 :=
  ⟨rfl, rfl⟩

/-- PROTOCOL_SPEC.md 3.2.3, routing entry: destination (2), hop_count,
link_quality, allocated_data_slots, capabilities, control_slot_index,
reception_quality (1 each), next_hop (2). 10 bytes. -/
theorem layout_routing_entry (e : RoutingEntry) :
    e.write = w16 e.dest ++ [e.hopCount] ++ [e.linkQuality] ++ [e.allocatedDataSlots] ++
      [e.capabilities] ++ [e.controlSlotIndex] ++ [e.receptionQuality] ++ w16 e.nextHop ∧
    e.write.length = 10 :=
  ⟨rfl, rfl⟩

/-- PROTOCOL_SPEC.md 3.2.3, ROUTE_TABLE header: network_manager (2),
table_version, entry_count, source_capabilities, source_allocated_slots,
source_control_slot_index (1 each): 7 bytes, then 10 per entry. 7.3: `13+`
bytes. With the maximum of 24 entries the frame is 253 bytes. -/
theorem layout_routing {m : RoutingMsg} (hv : m.Valid) :
    m.toBase.payload =
      w16 m.networkManager ++ [m.tableVersion] ++ [UInt8.ofNat m.entries.length] ++
        [m.sourceCapabilities] ++ [m.sourceAllocatedDataSlots] ++
        [m.sourceControlSlotIndex] ++ writeEntries m.entries ∧
    m.toBase.serialize.length = 13 + 10 * m.entries.length ∧
    m.toBase.serialize.length ≤ 253 := by
  have hp := RoutingMsg.payload_length hv
  unfold RoutingMsg.Valid kMaxRoutingEntries at hv
  have h0 : ¬ kMaxPayloadSize < kRoutingFieldsSize + m.entries.length * 10 := by
    simp [kMaxPayloadSize, kRoutingFieldsSize]; omega
  refine ⟨?_, ?_, ?_⟩
  · simp only [RoutingMsg.toBase, h0, ↓reduceIte, RoutingMsg.fields, w8]
  · rw [BaseMessage.serialize_length, hp.1, BaseHeader.size]; omega
  · rw [BaseMessage.serialize_length, hp.1, BaseHeader.size]; omega

/-- PROTOCOL_SPEC.md 3.2.1, JOIN_REQUEST: requested_slots (1), next_hop (2),
sponsor_address (2), hop_count (1). 7.3: 12 bytes with no extra info. -/
theorem layout_join_request (m : JoinRequestMsg) :
    m.toBase.payload =
      [m.requestedSlots] ++ w16 m.nextHop ++ w16 m.sponsor ++ [m.hopCount] ++ m.info ∧
    m.toBase.serialize.length = 12 + m.info.length := by
  constructor
  · rfl
  · simp [BaseMessage.serialize_length, BaseHeader.size, JoinRequestMsg.toBase,
      JoinRequestMsg.fields]; omega

/-- PROTOCOL_SPEC.md 3.2.1, JOIN_RESPONSE: network_id (2), allocated_slots
(1), status (1), next_hop (2), target_address (2), control_slot_index (1).
7.3: 15 bytes with no extra info. -/
theorem layout_join_response {m : JoinResponseMsg} (hv : m.Valid) :
    m.toBase.payload =
      w16 m.networkId ++ [m.allocatedSlots] ++ [m.status] ++ w16 m.nextHop ++
        w16 m.target ++ [m.controlSlotIndex] ++ m.info ∧
    m.toBase.serialize.length = 15 + m.info.length := by
  rw [JoinResponseMsg.toBase_eq hv]
  constructor
  · rfl
  · simp [BaseMessage.serialize_length, BaseHeader.size, JoinResponseMsg.fields]; omega

/-- PROTOCOL_SPEC.md 3.2.4 and 7.3, SYNC_BEACON: network_id (2), total_slots
(1), slot_duration_ms (2), network_manager (2), hop_count (1),
propagation_delay_ms (4), max_hops (1), node_count (1). 20 bytes in all. -/
theorem layout_sync_beacon (m : SyncBeaconMsg) :
    m.serialize =
      w16 m.dest ++ w16 m.src ++ [0x46] ++ [14] ++
        w16 m.networkId ++ [m.totalSlots] ++ w16 m.slotDurationMs ++
        w16 m.networkManager ++ [m.hopCount] ++ w32 m.propagationDelayMs ++
        [m.maxHops] ++ [m.nodeCount] ∧
    m.serialize.length = 20 :=
  ⟨rfl, rfl⟩

/-- `SyncBeaconHeader::kPropagationDelayPayloadOffset == 8`
(sync_beacon_header.hpp:178-187): the pre-send callback patches the four
bytes at payload offset 8, and those are the propagation delay. -/
theorem sync_beacon_delay_offset (m : SyncBeaconMsg) :
    (m.toBase.payload.drop 8).take 4 = w32 m.propagationDelayMs := by
  rw [SyncBeaconMsg.toBase_eq]; rfl

/-- PROTOCOL_SPEC.md 3.2.5 and 7.3, NM_CLAIM: election_priority (1),
network_node_count (1), network_id (2). 10 bytes. -/
theorem layout_nm_claim (m : NMClaimMsg) :
    m.serialize = w16 m.dest ++ w16 m.src ++ [0x47] ++ [4] ++
      [m.priority] ++ [m.networkNodeCount] ++ w16 m.networkId ∧
    m.serialize.length = 10 :=
  ⟨rfl, rfl⟩

/-- PROTOCOL_SPEC.md 7.3, SLOT_REQUEST: requested_slots (1). 7 bytes. -/
theorem layout_slot_request (m : SlotRequestMsg) :
    m.toBase.serialize = w16 m.dest ++ w16 m.src ++ [0x44] ++ [1] ++ [m.requestedSlots] ∧
    m.toBase.serialize.length = 7 :=
  ⟨rfl, rfl⟩

/-! ## Maximum frame sizes (PROTOCOL_SPEC.md 7.4: the LoRa ceiling is 255) -/

/-- A base message fits the LoRa frame exactly when its payload is at most
249 bytes. `BaseMessage::kMaxPayloadSize` is 255, so the generic codec
admits frames up to 261 bytes that no LoRa radio can carry. -/
theorem base_frame_fits_iff (m : BaseMessage) :
    m.serialize.length ≤ kLoRaMaxFrame ↔ m.payload.length ≤ 249 := by
  rw [BaseMessage.serialize_length, BaseHeader.size, kLoRaMaxFrame]; omega

/-- The control messages the firmware builds always fit: sync beacon 20,
NM claim 10, slot request 7, join request 12, join response 15 (the
firmware passes no extra info), routing table at most 253. -/
theorem control_frames_fit :
    (∀ m : SyncBeaconMsg, m.toBase.serialize.length ≤ kLoRaMaxFrame) ∧
    (∀ m : NMClaimMsg, m.toBase.serialize.length ≤ kLoRaMaxFrame) ∧
    (∀ m : SlotRequestMsg, m.toBase.serialize.length ≤ kLoRaMaxFrame) ∧
    (∀ m : RoutingMsg, m.Valid → m.toBase.serialize.length ≤ kLoRaMaxFrame) := by
  refine ⟨?_, ?_, ?_, ?_⟩
  · intro m; rw [← SyncBeaconMsg.serialize_eq, SyncBeaconMsg.serialize_length]; decide
  · intro m; rw [← NMClaimMsg.serialize_eq, NMClaimMsg.serialize_length]; decide
  · intro m; rw [(layout_slot_request m).2]; decide
  · intro m hv
    have := RoutingMsg.frame_le hv
    unfold kLoRaMaxFrame; omega

/-! ## Mismatches between code and specification -/

/-- SPEC MISMATCH 1. PROTOCOL_SPEC.md 3.2.4 shows the SYNC_BEACON header
with `uint8_t payload_size = 0; // No payload data`. The code puts 14 in
that byte (sync_beacon_header.cpp:15-16), and it has to: the receive path
reads `payload_size` bytes, so a beacon with 0 there would lose its 14
fields. -/
theorem spec_sync_beacon_payload_size (m : SyncBeaconMsg) :
    m.serialize[5]? = some 14 := rfl

/-- The same point from the receiving side: a beacon frame with the size
byte 0, as the specification draws it, is rejected by the handler. -/
theorem spec_sync_beacon_size_zero_rejected (m : SyncBeaconMsg) :
    (receive ((BaseHeader.write ⟨m.dest, m.src, MsgType.syncBeacon, 0⟩) ++ m.fields)).bind
      decode = none := by
  have hval : (⟨m.dest, m.src, MsgType.syncBeacon, []⟩ : BaseMessage).Valid :=
    ⟨(by decide : isValidType MsgType.syncBeacon = true), by simp [kMaxPayloadSize]⟩
  have h := BaseMessage.parse_serialize ⟨m.dest, m.src, MsgType.syncBeacon, []⟩ hval m.fields
  have hs : (⟨m.dest, m.src, MsgType.syncBeacon, []⟩ : BaseMessage).serialize =
      BaseHeader.write ⟨m.dest, m.src, MsgType.syncBeacon, 0⟩ := by
    simp [BaseMessage.serialize, BaseMessage.header]
  rw [hs] at h
  rw [receive_eq_parse, h]
  simp [decode, SyncBeaconMsg.fromBase, kSyncBeaconFieldsSize, MsgType.syncBeacon,
    MsgType.routeTable, MsgType.joinRequest, MsgType.joinResponse, MsgType.slotRequest]

/-- SPEC MISMATCH 2. PROTOCOL_SPEC.md 3.2.6 says "User payload: up to 251
bytes" for DATA and DATA_BROADCAST (also section 10: "Maximum Data Payload:
251 bytes"), 250 for DATA_GROUP and 246 for DATA_RELIABLE. Section 3.3 says
the total size must be at most 255 and section 7.4 gives the payload cap as
`max_packet_size - 6 - 4`, at most 245. The two cannot both hold: a DATA
message with 251 payload bytes is valid for `DataMessage::Create` and its
frame is 261 bytes. -/
theorem spec_data_max_payload_exceeds_frame :
    ∃ m : DataMsg, m.Valid ∧ m.payload.length = 251 ∧ m.toBase.serialize.length = 261 ∧
      ¬ m.toBase.serialize.length ≤ kLoRaMaxFrame := by
  have hv : (⟨1, 2, 1, 4, 0, MsgType.data, List.replicate 251 0⟩ : DataMsg).Valid :=
    ⟨(by decide : isDataHeaderType MsgType.data = true), by
      show (List.replicate 251 (0 : UInt8)).length ≤ 251
      rw [List.length_replicate]; exact Nat.le_refl _⟩
  have hp : (List.replicate 251 (0 : UInt8)).length = 251 := List.length_replicate
  have hl := (layout_data hv).2
  rw [show (⟨1, 2, 1, 4, 0, MsgType.data, List.replicate 251 0⟩ : DataMsg).payload.length
    = 251 from hp] at hl
  refine ⟨_, hv, hp, hl, ?_⟩
  rw [hl]; decide

/-- The payload bound that does fit: 245 bytes for DATA and DATA_BROADCAST,
244 for DATA_GROUP. -/
theorem data_frame_fits_iff {m : DataMsg} (hv : m.Valid) :
    m.toBase.serialize.length ≤ kLoRaMaxFrame ↔ m.payload.length ≤ 245 := by
  rw [(layout_data hv).2, kLoRaMaxFrame]; omega

theorem broadcast_frame_fits_iff (m : BroadcastMsg) :
    m.toBase.serialize.length ≤ kLoRaMaxFrame ↔ m.payload.length ≤ 245 := by
  rw [← BroadcastMsg.serialize_eq, BroadcastMsg.serialize_length, kLoRaMaxFrame]; omega

theorem group_frame_fits_iff (m : GroupMsg) :
    m.toBase.serialize.length ≤ kLoRaMaxFrame ↔ m.payload.length ≤ 244 := by
  rw [← GroupMsg.serialize_eq, GroupMsg.serialize_length, kLoRaMaxFrame]; omega

/-- SPEC MISMATCH 3. PROTOCOL_SPEC.md 3.1.1 says the type byte gives "16
main categories with 16 subtypes each = 256 possible message types" and
3.1.2 "room for 240+ additional message types". `IsValidType` accepts 4
categories and 15 subtypes: 60 values, 16 defined, 44 free. -/
theorem spec_type_space :
    ((List.range 256).filter fun n => isValidType (UInt8.ofNat n)).length = 60 ∧
    MsgType.defined.length = 16 := by
  constructor <;> decide

/-- SPEC MISMATCH 4 (text only, no theorem needed beyond the length
theorems). PROTOCOL_SPEC.md 3.3 lists "Payload Serialization: application
data with length prefix" and "Checksum Calculation: Simple XOR checksum of
all bytes". The code has neither: a frame is the 6-byte header followed by
the payload and nothing else, as the note in 7.3 itself says ("The
BaseHeader has no flags or checksum field"). -/
theorem spec_no_checksum (m : BaseMessage) :
    m.serialize = m.header.write ++ m.payload ∧
      m.serialize.length = 6 + m.payload.length :=
  ⟨rfl, by rw [BaseMessage.serialize_length, BaseHeader.size]⟩

/-- SPEC MISMATCH 5. PROTOCOL_SPEC.md 3.2.4: "superframe_duration_ms =
total_slots * slot_duration_ms". `SyncBeaconHeader::GetSuperframeDuration`
(sync_beacon_header.hpp:79-81) returns that product as `uint16_t`, so it
wraps above 65.535 s. -/
def SyncBeaconMsg.superframeDuration (m : SyncBeaconMsg) : UInt16 :=
  UInt16.ofNat (m.totalSlots.toNat * m.slotDurationMs.toNat)

/-- A common configuration, 100 slots of 1000 ms, reports 34464 ms in place
of 100000 ms. In the firmware the value is only logged
(network_service.cpp:1577-1583), so the consequence is a wrong log line. -/
theorem spec_superframe_duration_wraps :
    (SyncBeaconMsg.superframeDuration
      ⟨0xFFFF, 1, 1, 100, 1000, 1, 0, 0, 5, 1⟩).toNat = 34464 := by decide

end LoRaMesher.Codec
