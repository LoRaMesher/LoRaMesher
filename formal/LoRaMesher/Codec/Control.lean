/-
  LoRaMesher.Codec.Control
  The control messages: ROUTE_TABLE, JOIN_REQUEST, JOIN_RESPONSE,
  SYNC_BEACON, NM_CLAIM, SLOT_REQUEST.

  C++ mirrored (commit 6f8ef0a), all under `src/types/messages/loramesher/`:
  `routing_table_entry.hpp`, `routing_table_header.{hpp,cpp}`,
  `routing_table_message.{hpp,cpp}`, `join_request_header.{hpp,cpp}`,
  `join_request_message.{hpp,cpp}`, `join_response_header.{hpp,cpp}`,
  `join_response_message.{hpp,cpp}`, `sync_beacon_header.{hpp,cpp}`,
  `sync_beacon_message.{hpp,cpp}`, `nm_claim_header.hpp`,
  `nm_claim_message.hpp`, `slot_request_message.{hpp,cpp}`.

  As in `Data.lean`, `fromBase` is `CreateFromBaseMessage` (the function the
  handlers call) and `toBase` is `ToBaseMessage()`.
-/
import LoRaMesher.Codec.Data

namespace LoRaMesher.Codec

/-! ## ROUTE_TABLE -/

/-- `RoutingTableEntry`, routing_table_entry.hpp:21-33. -/
structure RoutingEntry where
  dest : UInt16
  hopCount : UInt8
  linkQuality : UInt8
  allocatedDataSlots : UInt8
  capabilities : UInt8
  controlSlotIndex : UInt8
  receptionQuality : UInt8
  nextHop : UInt16
  deriving DecidableEq, Repr

-- mirrors: src/types/messages/loramesher/routing_table_entry.hpp::RoutingTableEntry::Serialize
/-- `RoutingTableEntry::Serialize`, routing_table_entry.hpp:82-92. -/
def RoutingEntry.write (e : RoutingEntry) : Bytes :=
  w16 e.dest ++ w8 e.hopCount ++ w8 e.linkQuality ++ w8 e.allocatedDataSlots ++
    w8 e.capabilities ++ w8 e.controlSlotIndex ++ w8 e.receptionQuality ++ w16 e.nextHop

-- mirrors: src/types/messages/loramesher/routing_table_entry.hpp::RoutingTableEntry::Deserialize
/-- `RoutingTableEntry::Deserialize`, routing_table_entry.hpp:100-122. -/
def RoutingEntry.read (bs : Bytes) : Option (RoutingEntry × Bytes) :=
  (r16 bs).bind fun d =>
  (r8 d.2).bind fun h =>
  (r8 h.2).bind fun q =>
  (r8 q.2).bind fun s =>
  (r8 s.2).bind fun c =>
  (r8 c.2).bind fun i =>
  (r8 i.2).bind fun x =>
  (r16 x.2).bind fun n =>
  some (⟨d.1, h.1, q.1, s.1, c.1, i.1, x.1, n.1⟩, n.2)

/-- `RoutingTableEntry::Size()`, routing_table_entry.hpp:65-74. -/
@[simp] theorem RoutingEntry.write_length (e : RoutingEntry) : e.write.length = 10 := rfl

theorem RoutingEntry.read_write (e : RoutingEntry) (r : Bytes) :
    RoutingEntry.read (e.write ++ r) = some (e, r) := by
  simp [RoutingEntry.read, RoutingEntry.write, List.append_assoc, w8]

theorem RoutingEntry.read_some {bs : Bytes} {e : RoutingEntry} {r : Bytes}
    (h : RoutingEntry.read bs = some (e, r)) : bs = e.write ++ r := by
  unfold RoutingEntry.read at h
  simp only [Option.bind_eq_some_iff, Option.some.injEq, Prod.mk.injEq] at h
  obtain ⟨d, hd, hc, hhc, q, hq, s, hs, c, hcc, i, hi, x, hx, n, hn, rfl, rfl⟩ := h
  have e1 := r16_some (v := d.1) (r := d.2) hd
  have e2 := r8_some (v := hc.1) (r := hc.2) hhc
  have e3 := r8_some (v := q.1) (r := q.2) hq
  have e4 := r8_some (v := s.1) (r := s.2) hs
  have e5 := r8_some (v := c.1) (r := c.2) hcc
  have e6 := r8_some (v := i.1) (r := i.2) hi
  have e7 := r8_some (v := x.1) (r := x.2) hx
  have e8 := r16_some (v := n.1) (r := n.2) hn
  simp only [RoutingEntry.write, List.append_assoc]
  rw [← e8, ← e7, ← e6, ← e5, ← e4, ← e3, ← e2, ← e1]

/-- The entry loop of `Serialize` / `ToBaseMessage`
(routing_table_message.cpp:262-264, 293-299). -/
def writeEntries : List RoutingEntry → Bytes
  | [] => []
  | e :: es => e.write ++ writeEntries es

/-- The entry loop of `CreateFromBaseMessage`
(routing_table_message.cpp:71-79): `n` entries, stop at the first failure. -/
def readEntries : Nat → Bytes → Option (List RoutingEntry × Bytes)
  | 0, bs => some ([], bs)
  | n + 1, bs =>
    (RoutingEntry.read bs).bind fun e =>
    (readEntries n e.2).bind fun r => some (e.1 :: r.1, r.2)

@[simp] theorem writeEntries_length (es : List RoutingEntry) :
    (writeEntries es).length = 10 * es.length := by
  induction es with
  | nil => rfl
  | cons e es ih => simp [writeEntries, ih]; omega

theorem readEntries_write (es : List RoutingEntry) (r : Bytes) :
    readEntries es.length (writeEntries es ++ r) = some (es, r) := by
  induction es with
  | nil => rfl
  | cons e es ih =>
    simp [readEntries, writeEntries, List.append_assoc, RoutingEntry.read_write, ih]

theorem readEntries_some {n : Nat} {bs : Bytes} {es : List RoutingEntry} {r : Bytes}
    (h : readEntries n bs = some (es, r)) : bs = writeEntries es ++ r ∧ es.length = n := by
  induction n generalizing bs es r with
  | zero =>
    simp only [readEntries, Option.some.injEq, Prod.mk.injEq] at h
    obtain ⟨rfl, rfl⟩ := h
    simp [writeEntries]
  | succ n ih =>
    simp only [readEntries, Option.bind_eq_some_iff, Option.some.injEq, Prod.mk.injEq] at h
    obtain ⟨e, he, t, ht, rfl, rfl⟩ := h
    have e1 := RoutingEntry.read_some (e := e.1) (r := e.2) he
    obtain ⟨e2, hl⟩ := ih (es := t.1) (r := t.2) ht
    refine ⟨?_, by simp [hl]⟩
    simp only [writeEntries, List.append_assoc]
    rw [← e2, ← e1]

/-- `RoutingTableMessage::kMaxRoutingEntries`, routing_table_message.hpp:94. -/
def kMaxRoutingEntries : Nat := 24

-- mirrors: src/types/messages/loramesher/routing_table_header.hpp::RoutingTableHeader::RoutingTableFieldsSize
/-- `RoutingTableHeader::RoutingTableFieldsSize()`,
routing_table_header.hpp:126-133. -/
def kRoutingFieldsSize : Nat := 7

/-- `RoutingTableMessage` with its header (routing_table_header.hpp,
routing_table_message.hpp). The entry count is the length of `entries`. -/
structure RoutingMsg where
  dest : UInt16
  src : UInt16
  networkManager : UInt16
  tableVersion : UInt8
  sourceCapabilities : UInt8
  sourceAllocatedDataSlots : UInt8
  sourceControlSlotIndex : UInt8
  entries : List RoutingEntry
  deriving DecidableEq, Repr

-- mirrors: src/types/messages/loramesher/routing_table_message.cpp::RoutingTableMessage::Create
/-- What `RoutingTableMessage::Create` (routing_table_message.cpp:90-119)
accepts. -/
def RoutingMsg.Valid (m : RoutingMsg) : Prop := m.entries.length ≤ kMaxRoutingEntries

-- mirrors: src/types/messages/loramesher/routing_table_header.cpp::RoutingTableHeader::Serialize (field layout)
/-- The seven header bytes (routing_table_message.cpp:254-259). -/
def RoutingMsg.fields (m : RoutingMsg) : Bytes :=
  w16 m.networkManager ++ w8 m.tableVersion ++ w8 (UInt8.ofNat m.entries.length) ++
    w8 m.sourceCapabilities ++ w8 m.sourceAllocatedDataSlots ++ w8 m.sourceControlSlotIndex

-- mirrors: src/types/messages/loramesher/routing_table_message.cpp::RoutingTableMessage::ToBaseMessage
/-- `RoutingTableMessage::ToBaseMessage`, routing_table_message.cpp:238-270.
A payload over 255 bytes gives a message with an empty payload. -/
def RoutingMsg.toBase (m : RoutingMsg) : BaseMessage :=
  if kMaxPayloadSize < kRoutingFieldsSize + m.entries.length * 10 then
    ⟨m.dest, m.src, MsgType.routeTable, []⟩
  else ⟨m.dest, m.src, MsgType.routeTable, m.fields ++ writeEntries m.entries⟩

-- mirrors: src/types/messages/loramesher/routing_table_message.cpp::RoutingTableMessage::Serialize
/-- `RoutingTableMessage::Serialize`, routing_table_message.cpp:272-302,
through `RoutingTableHeader::Serialize`. The size byte is the one of the
header constructor (routing_table_header.cpp:15-17):
`RoutingTableFieldsSize() + Size() * entry_count`, narrowed to `uint8_t`. -/
def RoutingMsg.serialize (m : RoutingMsg) : Option Bytes :=
  if kMaxPayloadSize < kRoutingFieldsSize + 10 * m.entries.length + BaseHeader.size then none
  else some
    ((BaseHeader.write
        ⟨m.dest, m.src, MsgType.routeTable,
          UInt8.ofNat (kRoutingFieldsSize + 10 * (UInt8.ofNat m.entries.length).toNat)⟩) ++
      m.fields ++ writeEntries m.entries)

-- mirrors: src/types/messages/loramesher/routing_table_header.cpp::RoutingTableHeader::Deserialize (field parse)
-- mirrors: src/types/messages/loramesher/routing_table_message.cpp::RoutingTableMessage::CreateFromBaseMessage
-- mirrors: src/types/messages/loramesher/routing_table_message.cpp::RoutingTableMessage::CreateFromSerialized
/-- `RoutingTableMessage::CreateFromBaseMessage`,
routing_table_message.cpp:23-88. Order of the checks as in the C++: type,
seven header bytes present, entry count at most 24, payload long enough for
the announced entries, then the entry loop. -/
def RoutingMsg.fromBase (b : BaseMessage) : Option RoutingMsg :=
  if b.type == MsgType.routeTable then
    if b.payload.length < kRoutingFieldsSize then none
    else
      (r16 b.payload).bind fun nm =>
      (r8 nm.2).bind fun v =>
      (r8 v.2).bind fun c =>
      (r8 c.2).bind fun caps =>
      (r8 caps.2).bind fun sl =>
      (r8 sl.2).bind fun ct =>
      if kMaxRoutingEntries < c.1.toNat then none
      else if b.payload.length < kRoutingFieldsSize + c.1.toNat * 10 then none
      else
        (readEntries c.1.toNat ct.2).bind fun es =>
        some ⟨b.dest, b.src, nm.1, v.1, caps.1, sl.1, ct.1, es.1⟩
  else none

/-- The payload of a valid routing message: 7 bytes plus 10 per entry, at
most 247. The `uint8_t` size byte does not wrap. -/
theorem RoutingMsg.payload_length {m : RoutingMsg} (hv : m.Valid) :
    m.toBase.payload.length = 7 + 10 * m.entries.length ∧
      m.toBase.payload.length ≤ 247 := by
  unfold RoutingMsg.Valid kMaxRoutingEntries at hv
  have : ¬ kMaxPayloadSize < kRoutingFieldsSize + m.entries.length * 10 := by
    simp [kMaxPayloadSize, kRoutingFieldsSize]; omega
  simp [RoutingMsg.toBase, this, RoutingMsg.fields]
  omega

theorem RoutingMsg.toBase_valid {m : RoutingMsg} (hv : m.Valid) : m.toBase.Valid := by
  have h := (RoutingMsg.payload_length hv).2
  refine ⟨?_, by unfold kMaxPayloadSize; omega⟩
  unfold RoutingMsg.toBase
  split <;> exact (by decide : isValidType MsgType.routeTable = true)

/-- The largest ROUTE_TABLE frame (24 entries) is 253 bytes: it fits the
LoRa limit. -/
theorem RoutingMsg.frame_le {m : RoutingMsg} (hv : m.Valid) :
    m.toBase.serialize.length ≤ 253 := by
  have h := (RoutingMsg.payload_length hv).2
  simp [BaseMessage.serialize_length, BaseHeader.size]; omega

private theorem ofNat_toNat_le {n : Nat} (h : n ≤ 255) : (UInt8.ofNat n).toNat = n := by
  simp; omega

theorem RoutingMsg.fromBase_toBase {m : RoutingMsg} (hv : m.Valid) :
    RoutingMsg.fromBase m.toBase = some m := by
  unfold RoutingMsg.Valid kMaxRoutingEntries at hv
  have h0 : ¬ kMaxPayloadSize < kRoutingFieldsSize + m.entries.length * 10 := by
    simp [kMaxPayloadSize, kRoutingFieldsSize]; omega
  have h1 : (UInt8.ofNat m.entries.length).toNat = m.entries.length :=
    ofNat_toNat_le (by omega)
  have hpay : m.toBase =
      ⟨m.dest, m.src, MsgType.routeTable, m.fields ++ writeEntries m.entries⟩ := by
    simp only [RoutingMsg.toBase, h0, ↓reduceIte]
  have hre := readEntries_write m.entries []
  rw [List.append_nil] at hre
  rw [hpay]
  simp [RoutingMsg.fromBase, RoutingMsg.fields, List.append_assoc, w8, h1, hre,
    kRoutingFieldsSize, kMaxRoutingEntries]
  omega

/-- Parser safety: an accepted ROUTE_TABLE has at most 24 entries, the
entries all lie inside the payload, and the payload starts with exactly the
serialization of the result. Bytes after the announced entries are
ignored. -/
theorem RoutingMsg.fromBase_sound {b : BaseMessage} {m : RoutingMsg}
    (h : RoutingMsg.fromBase b = some m) :
    m.Valid ∧ b.type = MsgType.routeTable ∧ m.dest = b.dest ∧ m.src = b.src ∧
      ∃ rest, b.payload = m.fields ++ writeEntries m.entries ++ rest := by
  unfold RoutingMsg.fromBase at h
  split at h
  · rename_i hty
    split at h
    · simp at h
    · simp only [Option.bind_eq_some_iff] at h
      obtain ⟨nm, hnm, v, hv, c, hc, caps, hcaps, sl, hsl, ct, hct, h⟩ := h
      split at h
      · simp at h
      · rename_i hmax
        split at h
        · simp at h
        · simp only [Option.bind_eq_some_iff, Option.some.injEq] at h
          obtain ⟨es, hes, rfl⟩ := h
          obtain ⟨e7, hlen⟩ := readEntries_some (es := es.1) (r := es.2) hes
          have e1 := r16_some (v := nm.1) (r := nm.2) hnm
          have e2 := r8_some (v := v.1) (r := v.2) hv
          have e3 := r8_some (v := c.1) (r := c.2) hc
          have e4 := r8_some (v := caps.1) (r := caps.2) hcaps
          have e5 := r8_some (v := sl.1) (r := sl.2) hsl
          have e6 := r8_some (v := ct.1) (r := ct.2) hct
          have hcnt : UInt8.ofNat es.1.length = c.1 := by rw [hlen]; simp
          refine ⟨by unfold RoutingMsg.Valid; simp only [hlen]; omega,
            by simpa using hty, rfl, rfl, es.2, ?_⟩
          simp only [RoutingMsg.fields, hcnt, List.append_assoc]
          rw [← e7, ← e6, ← e5, ← e4, ← e3, ← e2, ← e1]
  · simp at h

/-- The two serialization paths agree. -/
theorem RoutingMsg.serialize_eq {m : RoutingMsg} (hv : m.Valid) :
    m.serialize = some m.toBase.serialize := by
  have hp := (RoutingMsg.payload_length hv).1
  unfold RoutingMsg.Valid kMaxRoutingEntries at hv
  have h0 : ¬ kMaxPayloadSize < kRoutingFieldsSize + m.entries.length * 10 := by
    simp [kMaxPayloadSize, kRoutingFieldsSize]; omega
  have h2 : ¬ kMaxPayloadSize < kRoutingFieldsSize + 10 * m.entries.length + BaseHeader.size := by
    simp [kMaxPayloadSize, kRoutingFieldsSize, BaseHeader.size]; omega
  have h1 : (UInt8.ofNat m.entries.length).toNat = m.entries.length :=
    ofNat_toNat_le (by omega)
  simp only [RoutingMsg.serialize, h2, ↓reduceIte]
  simp only [h1, BaseMessage.serialize, BaseMessage.header, hp, kRoutingFieldsSize]
  simp only [RoutingMsg.toBase, h0, ↓reduceIte, List.append_assoc]

theorem RoutingMsg.wire_roundtrip {m : RoutingMsg} (hv : m.Valid) :
    (receive m.toBase.serialize).bind RoutingMsg.fromBase = some m := by
  rw [receive_eq_parse, BaseMessage.parse_serialize' _ (RoutingMsg.toBase_valid hv)]
  exact RoutingMsg.fromBase_toBase hv

/-! ## JOIN_REQUEST -/

/-- `JoinRequestMessage` with its header (join_request_header.hpp). -/
structure JoinRequestMsg where
  dest : UInt16
  src : UInt16
  requestedSlots : UInt8
  nextHop : UInt16
  sponsor : UInt16
  hopCount : UInt8
  info : Bytes
  deriving DecidableEq, Repr

-- mirrors: src/types/messages/loramesher/join_request_header.hpp::JoinRequestHeader::JoinRequestFieldsSize
/-- `JoinRequestHeader::JoinRequestFieldsSize()`,
join_request_header.hpp:123-128. -/
def kJoinRequestFieldsSize : Nat := 6

-- mirrors: src/types/messages/loramesher/join_request_message.cpp::JoinRequestMessage::Create
/-- The bound under which the message fits a `BaseMessage`. The firmware
does NOT check it in `JoinRequestMessage::Create`
(join_request_message.cpp:19-30). Every caller in the firmware passes an
empty `additional_info`. -/
def JoinRequestMsg.Valid (m : JoinRequestMsg) : Prop := m.info.length ≤ 249

-- mirrors: src/types/messages/loramesher/join_request_header.cpp::JoinRequestHeader::Serialize (field layout)
def JoinRequestMsg.fields (m : JoinRequestMsg) : Bytes :=
  w8 m.requestedSlots ++ w16 m.nextHop ++ w16 m.sponsor ++ w8 m.hopCount

-- mirrors: src/types/messages/loramesher/join_request_message.cpp::JoinRequestMessage::ToBaseMessage
/-- `JoinRequestMessage::ToBaseMessage`, join_request_message.cpp:140-164.
Faithful only when `Valid` holds: the C++ writes into a 255-byte stack
buffer with a declared capacity of `6 + info.size()`. -/
def JoinRequestMsg.toBase (m : JoinRequestMsg) : BaseMessage :=
  ⟨m.dest, m.src, MsgType.joinRequest, m.fields ++ m.info⟩

/-- The payload size byte stored by the `JoinRequestHeader` constructor
(join_request_header.cpp:10-18): the `uint8_t additional_info_size`
parameter receives `additional_info.size()`, and
`JoinRequestFieldsSize() + additional_info_size` is narrowed again. -/
def JoinRequestMsg.declaredSize (m : JoinRequestMsg) : UInt8 :=
  UInt8.ofNat (kJoinRequestFieldsSize + (UInt8.ofNat m.info.length).toNat)

-- mirrors: src/types/messages/loramesher/join_request_message.cpp::JoinRequestMessage::Serialize
/-- `JoinRequestMessage::Serialize`, join_request_message.cpp:166-184. -/
def JoinRequestMsg.serialize (m : JoinRequestMsg) : Bytes :=
  (BaseHeader.write ⟨m.dest, m.src, MsgType.joinRequest, m.declaredSize⟩) ++
    m.fields ++ m.info

-- mirrors: src/types/messages/loramesher/join_request_header.cpp::JoinRequestHeader::Deserialize (field parse)
-- mirrors: src/types/messages/loramesher/join_request_message.cpp::JoinRequestMessage::CreateFromSerialized
-- mirrors: src/types/messages/loramesher/join_request_message.cpp::JoinRequestMessage::CreateFromBaseMessage
/-- `JoinRequestMessage::CreateFromBaseMessage`,
join_request_message.cpp:68-106. -/
def JoinRequestMsg.fromBase (b : BaseMessage) : Option JoinRequestMsg :=
  if b.type == MsgType.joinRequest then
    if b.payload.length < kJoinRequestFieldsSize then none
    else
      (r8 b.payload).bind fun s =>
      (r16 s.2).bind fun nh =>
      (r16 nh.2).bind fun sp =>
      (r8 sp.2).bind fun hc =>
      some ⟨b.dest, b.src, s.1, nh.1, sp.1, hc.1, hc.2⟩
  else none

theorem JoinRequestMsg.toBase_valid {m : JoinRequestMsg} (hv : m.Valid) : m.toBase.Valid := by
  refine ⟨(by decide : isValidType MsgType.joinRequest = true), ?_⟩
  unfold JoinRequestMsg.Valid at hv
  simp [JoinRequestMsg.toBase, JoinRequestMsg.fields, kMaxPayloadSize]; omega

theorem JoinRequestMsg.fromBase_toBase (m : JoinRequestMsg) :
    JoinRequestMsg.fromBase m.toBase = some m := by
  simp [JoinRequestMsg.fromBase, JoinRequestMsg.toBase, JoinRequestMsg.fields,
    List.append_assoc, w8, kJoinRequestFieldsSize]
  omega

theorem JoinRequestMsg.fromBase_sound {b : BaseMessage} {m : JoinRequestMsg}
    (h : JoinRequestMsg.fromBase b = some m) : m.toBase = b := by
  unfold JoinRequestMsg.fromBase at h
  split at h
  · rename_i hty
    split at h
    · simp at h
    · simp only [Option.bind_eq_some_iff, Option.some.injEq] at h
      obtain ⟨s, hs, nh, hnh, sp, hsp, hc, hhc, rfl⟩ := h
      have e1 := r8_some (v := s.1) (r := s.2) hs
      have e2 := r16_some (v := nh.1) (r := nh.2) hnh
      have e3 := r16_some (v := sp.1) (r := sp.2) hsp
      have e4 := r8_some (v := hc.1) (r := hc.2) hhc
      have hty' : MsgType.joinRequest = b.type := (by simpa using hty : b.type = MsgType.joinRequest).symm
      simp only [JoinRequestMsg.toBase, JoinRequestMsg.fields, List.append_assoc]
      rw [← e4, ← e3, ← e2, ← e1, hty']
  · simp at h

theorem JoinRequestMsg.fromBase_valid {b : BaseMessage} {m : JoinRequestMsg} (hb : b.Valid)
    (h : JoinRequestMsg.fromBase b = some m) : m.Valid := by
  have := hb.2
  rw [← JoinRequestMsg.fromBase_sound h] at this
  simp [JoinRequestMsg.toBase, JoinRequestMsg.fields, kMaxPayloadSize] at this
  unfold JoinRequestMsg.Valid; omega

theorem JoinRequestMsg.serialize_eq {m : JoinRequestMsg} (hv : m.Valid) :
    m.serialize = m.toBase.serialize := by
  unfold JoinRequestMsg.Valid at hv
  have h1 : (UInt8.ofNat m.info.length).toNat = m.info.length := ofNat_toNat_le (by omega)
  have hlen : (m.fields ++ m.info).length = 6 + m.info.length := by
    simp [JoinRequestMsg.fields]; omega
  simp only [JoinRequestMsg.serialize, JoinRequestMsg.declaredSize, JoinRequestMsg.toBase,
    BaseMessage.serialize, BaseMessage.header, h1, hlen, kJoinRequestFieldsSize,
    List.append_assoc]

theorem JoinRequestMsg.wire_roundtrip {m : JoinRequestMsg} (hv : m.Valid) :
    (receive m.serialize).bind JoinRequestMsg.fromBase = some m := by
  rw [receive_eq_parse, JoinRequestMsg.serialize_eq hv,
    BaseMessage.parse_serialize' _ (JoinRequestMsg.toBase_valid hv)]
  exact JoinRequestMsg.fromBase_toBase m

/-! ## JOIN_RESPONSE -/

/-- `JoinResponseMessage` with its header (join_response_header.hpp). The
status is kept as the raw byte: the C++ casts it to the unscoped
`ResponseStatus : uint8_t` without a range check
(join_response_message.cpp:108). -/
structure JoinResponseMsg where
  dest : UInt16
  src : UInt16
  networkId : UInt16
  allocatedSlots : UInt8
  status : UInt8
  nextHop : UInt16
  target : UInt16
  controlSlotIndex : UInt8
  info : Bytes
  deriving DecidableEq, Repr

-- mirrors: src/types/messages/loramesher/join_response_header.hpp::JoinResponseHeader::JoinResponseFieldsSize
/-- `JoinResponseHeader::JoinResponseFieldsSize()`,
join_response_header.hpp:143-150. -/
def kJoinResponseFieldsSize : Nat := 9

-- mirrors: src/types/messages/loramesher/join_response_message.cpp::JoinResponseMessage::Create
/-- Not checked by `JoinResponseMessage::Create`
(join_response_message.cpp:19-31). Every caller passes an empty
`superframe_info`. -/
def JoinResponseMsg.Valid (m : JoinResponseMsg) : Prop := m.info.length ≤ 246

-- mirrors: src/types/messages/loramesher/join_response_header.cpp::JoinResponseHeader::Serialize (field layout)
def JoinResponseMsg.fields (m : JoinResponseMsg) : Bytes :=
  w16 m.networkId ++ w8 m.allocatedSlots ++ w8 m.status ++ w16 m.nextHop ++
    w16 m.target ++ w8 m.controlSlotIndex

def JoinResponseMsg.declaredSize (m : JoinResponseMsg) : UInt8 :=
  UInt8.ofNat (kJoinResponseFieldsSize + (UInt8.ofNat m.info.length).toNat)

/-- The full frame written by `ToBaseMessage` into its stack buffer
(join_response_message.cpp:152-167): `JoinResponseHeader::Serialize` then the
info bytes. -/
def JoinResponseMsg.frame (m : JoinResponseMsg) : Bytes :=
  (BaseHeader.write ⟨m.dest, m.src, MsgType.joinResponse, m.declaredSize⟩) ++
    m.fields ++ m.info

-- mirrors: src/types/messages/loramesher/join_response_message.cpp::JoinResponseMessage::ToBaseMessage
/-- `JoinResponseMessage::ToBaseMessage`, join_response_message.cpp:150-179:
serialize the whole frame, parse it back with
`BaseMessage::CreateFromSerialized`, fall back to an empty message. -/
def JoinResponseMsg.toBase (m : JoinResponseMsg) : BaseMessage :=
  match BaseMessage.parse m.frame with
  | some b => b
  | none => ⟨m.dest, m.src, MsgType.joinResponse, []⟩

-- mirrors: src/types/messages/loramesher/join_response_message.cpp::JoinResponseMessage::Serialize
/-- `JoinResponseMessage::Serialize`, join_response_message.cpp:181-190. -/
def JoinResponseMsg.serialize (m : JoinResponseMsg) : Bytes := m.toBase.serialize

-- mirrors: src/types/messages/loramesher/join_response_header.cpp::JoinResponseHeader::Deserialize (field parse)
-- mirrors: src/types/messages/loramesher/join_response_message.cpp::JoinResponseMessage::CreateFromSerialized
-- mirrors: src/types/messages/loramesher/join_response_message.cpp::JoinResponseMessage::CreateFromBaseMessage
/-- `JoinResponseMessage::CreateFromBaseMessage`,
join_response_message.cpp:69-112. -/
def JoinResponseMsg.fromBase (b : BaseMessage) : Option JoinResponseMsg :=
  if b.type == MsgType.joinResponse then
    if b.payload.length < kJoinResponseFieldsSize then none
    else
      (r16 b.payload).bind fun nid =>
      (r8 nid.2).bind fun al =>
      (r8 al.2).bind fun st =>
      (r16 st.2).bind fun nh =>
      (r16 nh.2).bind fun tg =>
      (r8 tg.2).bind fun ci =>
      some ⟨b.dest, b.src, nid.1, al.1, st.1, nh.1, tg.1, ci.1, ci.2⟩
  else none

/-- The direct form of `ToBaseMessage` for a valid message: the round trip
through the serialized frame is the identity. -/
theorem JoinResponseMsg.toBase_eq {m : JoinResponseMsg} (hv : m.Valid) :
    m.toBase = ⟨m.dest, m.src, MsgType.joinResponse, m.fields ++ m.info⟩ := by
  unfold JoinResponseMsg.Valid at hv
  have h1 : (UInt8.ofNat m.info.length).toNat = m.info.length := ofNat_toNat_le (by omega)
  have hlen : (m.fields ++ m.info).length = 9 + m.info.length := by
    simp [JoinResponseMsg.fields]; omega
  have hf : m.frame =
      (⟨m.dest, m.src, MsgType.joinResponse, m.fields ++ m.info⟩ : BaseMessage).serialize := by
    simp only [JoinResponseMsg.frame, JoinResponseMsg.declaredSize, BaseMessage.serialize,
      BaseMessage.header, h1, hlen, kJoinResponseFieldsSize, List.append_assoc]
  have hval : (⟨m.dest, m.src, MsgType.joinResponse, m.fields ++ m.info⟩ : BaseMessage).Valid :=
    ⟨(by decide : isValidType MsgType.joinResponse = true), by
      show (m.fields ++ m.info).length ≤ 255
      omega⟩
  unfold JoinResponseMsg.toBase
  rw [hf, BaseMessage.parse_serialize' _ hval]

theorem JoinResponseMsg.toBase_valid {m : JoinResponseMsg} (hv : m.Valid) : m.toBase.Valid := by
  rw [JoinResponseMsg.toBase_eq hv]
  unfold JoinResponseMsg.Valid at hv
  refine ⟨(by decide : isValidType MsgType.joinResponse = true), ?_⟩
  simp [JoinResponseMsg.fields, kMaxPayloadSize]; omega

theorem JoinResponseMsg.fromBase_toBase {m : JoinResponseMsg} (hv : m.Valid) :
    JoinResponseMsg.fromBase m.toBase = some m := by
  rw [JoinResponseMsg.toBase_eq hv]
  simp [JoinResponseMsg.fromBase, JoinResponseMsg.fields, List.append_assoc, w8,
    kJoinResponseFieldsSize]
  omega

theorem JoinResponseMsg.fromBase_sound {b : BaseMessage} {m : JoinResponseMsg}
    (h : JoinResponseMsg.fromBase b = some m) :
    b = ⟨m.dest, m.src, MsgType.joinResponse, m.fields ++ m.info⟩ := by
  unfold JoinResponseMsg.fromBase at h
  split at h
  · rename_i hty
    split at h
    · simp at h
    · simp only [Option.bind_eq_some_iff, Option.some.injEq] at h
      obtain ⟨nid, hnid, al, hal, st, hst, nh, hnh, tg, htg, ci, hci, rfl⟩ := h
      have e1 := r16_some (v := nid.1) (r := nid.2) hnid
      have e2 := r8_some (v := al.1) (r := al.2) hal
      have e3 := r8_some (v := st.1) (r := st.2) hst
      have e4 := r16_some (v := nh.1) (r := nh.2) hnh
      have e5 := r16_some (v := tg.1) (r := tg.2) htg
      have e6 := r8_some (v := ci.1) (r := ci.2) hci
      have hty' : MsgType.joinResponse = b.type := (by simpa using hty : b.type = MsgType.joinResponse).symm
      simp only [JoinResponseMsg.fields, List.append_assoc]
      rw [← e6, ← e5, ← e4, ← e3, ← e2, ← e1, hty']
  · simp at h

theorem JoinResponseMsg.fromBase_valid {b : BaseMessage} {m : JoinResponseMsg} (hb : b.Valid)
    (h : JoinResponseMsg.fromBase b = some m) : m.Valid := by
  have := hb.2
  rw [JoinResponseMsg.fromBase_sound h] at this
  simp [JoinResponseMsg.fields, kMaxPayloadSize] at this
  unfold JoinResponseMsg.Valid; omega

theorem JoinResponseMsg.wire_roundtrip {m : JoinResponseMsg} (hv : m.Valid) :
    (receive m.serialize).bind JoinResponseMsg.fromBase = some m := by
  rw [receive_eq_parse, JoinResponseMsg.serialize,
    BaseMessage.parse_serialize' _ (JoinResponseMsg.toBase_valid hv)]
  exact JoinResponseMsg.fromBase_toBase hv

/-! ## SYNC_BEACON -/

/-- `SyncBeaconMessage` with its header (sync_beacon_header.hpp:198-208). -/
structure SyncBeaconMsg where
  dest : UInt16
  src : UInt16
  networkId : UInt16
  totalSlots : UInt8
  slotDurationMs : UInt16
  networkManager : UInt16
  hopCount : UInt8
  propagationDelayMs : UInt32
  maxHops : UInt8
  nodeCount : UInt8
  deriving DecidableEq, Repr

-- mirrors: src/types/messages/loramesher/sync_beacon_header.hpp::SyncBeaconHeader::SyncBeaconFieldsSize
/-- `SyncBeaconHeader::SyncBeaconFieldsSize()`,
sync_beacon_header.hpp:166-175. -/
def kSyncBeaconFieldsSize : Nat := 14

-- mirrors: src/types/messages/loramesher/sync_beacon_message.cpp::SyncBeaconMessage::CreateOriginal
/-- What the constructors of the sending side guarantee:
`SyncBeaconMessage::CreateOriginal` (sync_beacon_message.cpp:17-40) refuses
`total_slots == 0` and `slot_duration_ms == 0`, and so does
`SyncBeaconHeader::SetSyncInfo` (sync_beacon_header.cpp:40-58). -/
def SyncBeaconMsg.Valid (m : SyncBeaconMsg) : Prop :=
  m.totalSlots ≠ 0 ∧ m.slotDurationMs ≠ 0

instance (m : SyncBeaconMsg) : Decidable m.Valid := by
  unfold SyncBeaconMsg.Valid; infer_instance

-- mirrors: src/protocols/lora_mesh/services/sync_beacon_service.cpp::SyncBeaconService::SendSyncBeacon
-- mirrors: src/types/messages/loramesher/sync_beacon_message.cpp::SyncBeaconMessage::CreateOriginal
/-- `SyncBeaconMessage::CreateOriginal`, sync_beacon_message.cpp:17-40. -/
def SyncBeaconMsg.createOriginal (dest src networkId : UInt16) (totalSlots : UInt8)
    (slotDurationMs networkManager : UInt16) (guardTimeMs : UInt32)
    (maxHops nodeCount : UInt8) : Option SyncBeaconMsg :=
  if totalSlots == 0 then none
  else if slotDurationMs == 0 then none
  else some ⟨dest, src, networkId, totalSlots, slotDurationMs, networkManager, 0,
    guardTimeMs, maxHops, nodeCount⟩

-- mirrors: src/types/messages/loramesher/sync_beacon_header.cpp::SyncBeaconHeader::Serialize (field layout)
/-- `SyncBeaconHeader::Serialize` after the base header,
sync_beacon_header.cpp:97-104. -/
def SyncBeaconMsg.fields (m : SyncBeaconMsg) : Bytes :=
  w16 m.networkId ++ w8 m.totalSlots ++ w16 m.slotDurationMs ++ w16 m.networkManager ++
    w8 m.hopCount ++ w32 m.propagationDelayMs ++ w8 m.maxHops ++ w8 m.nodeCount

@[simp] theorem SyncBeaconMsg.fields_length (m : SyncBeaconMsg) : m.fields.length = 14 := rfl

-- mirrors: src/types/messages/loramesher/sync_beacon_message.cpp::SyncBeaconMessage::Serialize
/-- `SyncBeaconMessage::Serialize`, sync_beacon_message.cpp:230-243. The
size byte is the constant 14 (sync_beacon_header.cpp:15-16, 29-30). -/
def SyncBeaconMsg.serialize (m : SyncBeaconMsg) : Bytes :=
  (BaseHeader.write ⟨m.dest, m.src, MsgType.syncBeacon, 14⟩) ++ m.fields

-- mirrors: src/types/messages/loramesher/sync_beacon_message.cpp::SyncBeaconMessage::ToBaseMessage
/-- `SyncBeaconMessage::ToBaseMessage`, sync_beacon_message.cpp:202-228:
serialize, parse back, fall back to an empty message. -/
def SyncBeaconMsg.toBase (m : SyncBeaconMsg) : BaseMessage :=
  match BaseMessage.parse m.serialize with
  | some b => b
  | none => ⟨m.dest, m.src, MsgType.syncBeacon, []⟩

-- mirrors: src/types/messages/loramesher/sync_beacon_header.cpp::SyncBeaconHeader::Deserialize (field parse)
-- mirrors: src/types/messages/loramesher/sync_beacon_message.cpp::SyncBeaconMessage::CreateFromSerialized
-- mirrors: src/types/messages/loramesher/sync_beacon_message.cpp::SyncBeaconMessage::CreateFromBaseMessage
/-- `SyncBeaconMessage::CreateFromBaseMessage`,
sync_beacon_message.cpp:87-120. There is no check of the message type and no
check of any field value. Bytes after the fourteenth are ignored. -/
def SyncBeaconMsg.fromBase (b : BaseMessage) : Option SyncBeaconMsg :=
  if b.payload.length < kSyncBeaconFieldsSize then none
  else
    (r16 b.payload).bind fun nid =>
    (r8 nid.2).bind fun ts =>
    (r16 ts.2).bind fun sd =>
    (r16 sd.2).bind fun nm =>
    (r8 nm.2).bind fun hc =>
    (r32 hc.2).bind fun pd =>
    (r8 pd.2).bind fun mh =>
    (r8 mh.2).bind fun nc =>
    some ⟨b.dest, b.src, nid.1, ts.1, sd.1, nm.1, hc.1, pd.1, mh.1, nc.1⟩

/-- `ToBaseMessage` always succeeds: the frame is 20 bytes with a valid
type. -/
theorem SyncBeaconMsg.toBase_eq (m : SyncBeaconMsg) :
    m.toBase = ⟨m.dest, m.src, MsgType.syncBeacon, m.fields⟩ := by
  have hf : m.serialize =
      (⟨m.dest, m.src, MsgType.syncBeacon, m.fields⟩ : BaseMessage).serialize := rfl
  have hval : (⟨m.dest, m.src, MsgType.syncBeacon, m.fields⟩ : BaseMessage).Valid :=
    ⟨(by decide : isValidType MsgType.syncBeacon = true), by
      show m.fields.length ≤ 255
      simp⟩
  unfold SyncBeaconMsg.toBase
  rw [hf, BaseMessage.parse_serialize' _ hval]

theorem SyncBeaconMsg.toBase_valid (m : SyncBeaconMsg) : m.toBase.Valid := by
  rw [SyncBeaconMsg.toBase_eq]
  exact ⟨(by decide : isValidType MsgType.syncBeacon = true), by
    show m.fields.length ≤ 255
    simp⟩

/-- A sync beacon is always 20 bytes on the air (PROTOCOL_SPEC.md 3.2.4). -/
theorem SyncBeaconMsg.serialize_length (m : SyncBeaconMsg) : m.serialize.length = 20 := rfl

theorem SyncBeaconMsg.serialize_eq (m : SyncBeaconMsg) :
    m.serialize = m.toBase.serialize := by
  rw [SyncBeaconMsg.toBase_eq]; rfl

theorem SyncBeaconMsg.fromBase_toBase (m : SyncBeaconMsg) :
    SyncBeaconMsg.fromBase m.toBase = some m := by
  rw [SyncBeaconMsg.toBase_eq]
  simp [SyncBeaconMsg.fromBase, SyncBeaconMsg.fields, List.append_assoc, w8,
    kSyncBeaconFieldsSize]

/-- Parser safety, the part that holds: the fields read are the first 14
payload bytes. Nothing is said about the field values. -/
theorem SyncBeaconMsg.fromBase_sound {b : BaseMessage} {m : SyncBeaconMsg}
    (h : SyncBeaconMsg.fromBase b = some m) :
    m.dest = b.dest ∧ m.src = b.src ∧ ∃ rest, b.payload = m.fields ++ rest := by
  unfold SyncBeaconMsg.fromBase at h
  split at h
  · simp at h
  · simp only [Option.bind_eq_some_iff, Option.some.injEq] at h
    obtain ⟨nid, hnid, ts, hts, sd, hsd, nm, hnm, hc, hhc, pd, hpd, mh, hmh, nc, hnc, rfl⟩ := h
    have e1 := r16_some (v := nid.1) (r := nid.2) hnid
    have e2 := r8_some (v := ts.1) (r := ts.2) hts
    have e3 := r16_some (v := sd.1) (r := sd.2) hsd
    have e4 := r16_some (v := nm.1) (r := nm.2) hnm
    have e5 := r8_some (v := hc.1) (r := hc.2) hhc
    have e6 := r32_some (v := pd.1) (r := pd.2) hpd
    have e7 := r8_some (v := mh.1) (r := mh.2) hmh
    have e8 := r8_some (v := nc.1) (r := nc.2) hnc
    refine ⟨rfl, rfl, nc.2, ?_⟩
    simp only [SyncBeaconMsg.fields, List.append_assoc]
    rw [← e8, ← e7, ← e6, ← e5, ← e4, ← e3, ← e2, ← e1]

theorem SyncBeaconMsg.wire_roundtrip (m : SyncBeaconMsg) :
    (receive m.serialize).bind SyncBeaconMsg.fromBase = some m := by
  rw [receive_eq_parse, SyncBeaconMsg.serialize_eq,
    BaseMessage.parse_serialize' _ (SyncBeaconMsg.toBase_valid m)]
  exact SyncBeaconMsg.fromBase_toBase m

/-! ## NM_CLAIM -/

-- mirrors: src/types/messages/loramesher/nm_claim_message.hpp::NMClaimMessage::Create (structure)
/-- `NMClaimMessage` with its header (nm_claim_header.hpp:97-99). -/
structure NMClaimMsg where
  dest : UInt16
  src : UInt16
  priority : UInt8
  networkNodeCount : UInt8
  networkId : UInt16
  deriving DecidableEq, Repr

-- mirrors: src/types/messages/loramesher/nm_claim_header.hpp::NMClaimHeader::Serialize (field layout)
def NMClaimMsg.fields (m : NMClaimMsg) : Bytes :=
  w8 m.priority ++ w8 m.networkNodeCount ++ w16 m.networkId

-- mirrors: src/types/messages/loramesher/nm_claim_message.hpp::NMClaimMessage::ToBaseMessage
/-- `NMClaimMessage::ToBaseMessage`, nm_claim_message.hpp:106-117. -/
def NMClaimMsg.toBase (m : NMClaimMsg) : BaseMessage :=
  ⟨m.dest, m.src, MsgType.nmClaim, m.fields⟩

-- mirrors: src/types/messages/loramesher/nm_claim_message.hpp::NMClaimMessage::Serialize
/-- `NMClaimMessage::Serialize`, nm_claim_message.hpp:119-126, through
`NMClaimHeader::Serialize` (nm_claim_header.hpp:48-56). -/
def NMClaimMsg.serialize (m : NMClaimMsg) : Bytes :=
  (BaseHeader.write ⟨m.dest, m.src, MsgType.nmClaim, 4⟩) ++ m.fields

-- mirrors: src/types/messages/loramesher/nm_claim_header.hpp::NMClaimHeader::Deserialize (field parse)
-- mirrors: src/types/messages/loramesher/nm_claim_message.hpp::NMClaimMessage::CreateFromBaseMessage
-- mirrors: src/types/messages/loramesher/nm_claim_message.hpp::NMClaimMessage::CreateFromSerialized
/-- `NMClaimMessage::CreateFromBaseMessage`, nm_claim_message.hpp:47-71. -/
def NMClaimMsg.fromBase (b : BaseMessage) : Option NMClaimMsg :=
  if b.type == MsgType.nmClaim then
    if b.payload.length < 4 then none
    else
      (r8 b.payload).bind fun p =>
      (r8 p.2).bind fun c =>
      (r16 c.2).bind fun nid =>
      some ⟨b.dest, b.src, p.1, c.1, nid.1⟩
  else none

theorem NMClaimMsg.toBase_valid (m : NMClaimMsg) : m.toBase.Valid :=
  ⟨(by decide : isValidType MsgType.nmClaim = true), by
    show m.fields.length ≤ 255
    simp [NMClaimMsg.fields]⟩

theorem NMClaimMsg.serialize_eq (m : NMClaimMsg) : m.serialize = m.toBase.serialize := rfl

theorem NMClaimMsg.serialize_length (m : NMClaimMsg) : m.serialize.length = 10 := rfl

theorem NMClaimMsg.fromBase_toBase (m : NMClaimMsg) :
    NMClaimMsg.fromBase m.toBase = some m := by
  simp [NMClaimMsg.fromBase, NMClaimMsg.toBase, NMClaimMsg.fields, w8]

theorem NMClaimMsg.fromBase_sound {b : BaseMessage} {m : NMClaimMsg}
    (h : NMClaimMsg.fromBase b = some m) :
    b.type = MsgType.nmClaim ∧ m.dest = b.dest ∧ m.src = b.src ∧
      ∃ rest, b.payload = m.fields ++ rest := by
  unfold NMClaimMsg.fromBase at h
  split at h
  · rename_i hty
    split at h
    · simp at h
    · simp only [Option.bind_eq_some_iff, Option.some.injEq] at h
      obtain ⟨p, hp, c, hc, nid, hnid, rfl⟩ := h
      have e1 := r8_some (v := p.1) (r := p.2) hp
      have e2 := r8_some (v := c.1) (r := c.2) hc
      have e3 := r16_some (v := nid.1) (r := nid.2) hnid
      refine ⟨by simpa using hty, rfl, rfl, nid.2, ?_⟩
      simp only [NMClaimMsg.fields, List.append_assoc]
      rw [← e3, ← e2, ← e1]
  · simp at h

theorem NMClaimMsg.wire_roundtrip (m : NMClaimMsg) :
    (receive m.serialize).bind NMClaimMsg.fromBase = some m := by
  rw [receive_eq_parse, NMClaimMsg.serialize_eq,
    BaseMessage.parse_serialize' _ (NMClaimMsg.toBase_valid m)]
  exact NMClaimMsg.fromBase_toBase m

/-! ## SLOT_REQUEST -/

-- mirrors: src/types/messages/loramesher/slot_request_message.cpp::SlotRequestMessage::Create (structure)
/-- `SlotRequestMessage`, slot_request_message.hpp:109-111. -/
structure SlotRequestMsg where
  dest : UInt16
  src : UInt16
  requestedSlots : UInt8
  deriving DecidableEq, Repr

-- mirrors: src/types/messages/loramesher/slot_request_message.cpp::SlotRequestMessage::ToBaseMessage
-- mirrors: src/types/messages/loramesher/slot_request_message.cpp::SlotRequestMessage::Serialize
/-- `SlotRequestMessage::ToBaseMessage`, slot_request_message.cpp:66-81.
`BaseMessage::Create` cannot fail here (one byte, valid type), so the
fallback branch is dead. -/
def SlotRequestMsg.toBase (m : SlotRequestMsg) : BaseMessage :=
  match BaseMessage.create m.dest m.src MsgType.slotRequest [m.requestedSlots] with
  | some b => b
  | none => ⟨m.dest, m.src, MsgType.slotRequest, []⟩

-- mirrors: src/types/messages/loramesher/slot_request_message.cpp::SlotRequestMessage::CreateFromSerialized
-- mirrors: src/types/messages/loramesher/slot_request_message.cpp::SlotRequestMessage::CreateFromBaseMessage
/-- `SlotRequestMessage::CreateFromBaseMessage`,
slot_request_message.cpp:42-59. -/
def SlotRequestMsg.fromBase (b : BaseMessage) : Option SlotRequestMsg :=
  if b.type == MsgType.slotRequest then
    match b.payload with
    | [] => none
    | s :: _ => some ⟨b.dest, b.src, s⟩
  else none

theorem SlotRequestMsg.toBase_eq (m : SlotRequestMsg) :
    m.toBase = ⟨m.dest, m.src, MsgType.slotRequest, [m.requestedSlots]⟩ := rfl

theorem SlotRequestMsg.toBase_valid (m : SlotRequestMsg) : m.toBase.Valid := by
  rw [SlotRequestMsg.toBase_eq]
  exact ⟨(by decide : isValidType MsgType.slotRequest = true), by
    show [m.requestedSlots].length ≤ 255
    simp⟩

theorem SlotRequestMsg.fromBase_toBase (m : SlotRequestMsg) :
    SlotRequestMsg.fromBase m.toBase = some m := rfl

theorem SlotRequestMsg.fromBase_sound {b : BaseMessage} {m : SlotRequestMsg}
    (h : SlotRequestMsg.fromBase b = some m) :
    b.type = MsgType.slotRequest ∧ m.dest = b.dest ∧ m.src = b.src ∧
      ∃ rest, b.payload = m.requestedSlots :: rest := by
  unfold SlotRequestMsg.fromBase at h
  split at h
  · rename_i hty
    split at h
    · simp at h
    · rename_i s t hp
      simp only [Option.some.injEq] at h
      subst h
      exact ⟨by simpa using hty, rfl, rfl, t, hp⟩
  · simp at h

theorem SlotRequestMsg.wire_roundtrip (m : SlotRequestMsg) :
    (receive m.toBase.serialize).bind SlotRequestMsg.fromBase = some m := by
  rw [receive_eq_parse, BaseMessage.parse_serialize' _ (SlotRequestMsg.toBase_valid m)]
  rfl

end LoRaMesher.Codec
