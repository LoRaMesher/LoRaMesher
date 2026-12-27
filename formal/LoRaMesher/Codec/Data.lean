/-
  LoRaMesher.Codec.Data
  The data family: DATA / DATA_RELIABLE / ACK (one wire format, the
  DataHeader), DATA_BROADCAST, DATA_GROUP and the ACK payload.

  C++ mirrored (commit 6f8ef0a), all under `src/types/messages/loramesher/`:
  `data_header.{hpp,cpp}`, `data_message.{hpp,cpp}`,
  `broadcast_message.{hpp,cpp}`, `group_message.{hpp,cpp}`, `ack_payload.hpp`.

  On the receive path the firmware first builds a `BaseMessage`
  (`receive`), then calls `<Type>::CreateFromBaseMessage` from the handler
  (network_service.cpp:2275, 2591, reliable_messaging.cpp:211, 643). The
  functions `fromBase` below mirror those. `toBase` mirrors
  `ToBaseMessage()`, the form that is queued and sent.
-/
import LoRaMesher.Codec.Base

namespace LoRaMesher.Codec

/-! ## DATA, DATA_RELIABLE, ACK -/

/-- `DataHeader::IsDataHeaderType`, data_header.hpp:53-56. -/
def isDataHeaderType (t : UInt8) : Bool :=
  t == MsgType.data || t == MsgType.dataReliable || t == MsgType.ack

-- mirrors: src/types/messages/loramesher/data_header.hpp::DataHeader::DataFieldsSize
/-- `DataHeader::DataFieldsSize()`, data_header.hpp:102-104. -/
def kDataFieldsSize : Nat := 4

/-- `DataMessage` (data_message.hpp:160-161) with its `DataHeader`
(data_header.hpp:116-118). -/
structure DataMsg where
  dest : UInt16
  src : UInt16
  nextHop : UInt16
  ttl : UInt8
  seq : UInt8
  type : UInt8
  payload : Bytes
  deriving DecidableEq, Repr

-- mirrors: src/types/messages/loramesher/data_message.cpp::DataMessage::Create
/-- What `DataMessage::Create` (data_message.cpp:18-41) accepts: a type of
the DataHeader family and at most `255 - 4 = 251` payload bytes. -/
def DataMsg.Valid (m : DataMsg) : Prop :=
  isDataHeaderType m.type = true ∧ m.payload.length ≤ 251

-- mirrors: src/types/messages/loramesher/data_message.cpp::DataMessage::Create
/-- `DataMessage::Create`, data_message.cpp:18-41. -/
def DataMsg.create (dest src nextHop : UInt16) (payload : Bytes) (ttl seq type : UInt8) :
    Option DataMsg :=
  if isDataHeaderType type then
    if kMaxPayloadSize - kDataFieldsSize < payload.length then none
    else some ⟨dest, src, nextHop, ttl, seq, type, payload⟩
  else none

-- mirrors: src/types/messages/loramesher/data_header.cpp::DataHeader::Serialize (field layout)
/-- The DataHeader fields as written by `ToBaseMessage` and
`DataHeader::Serialize`. -/
def DataMsg.fields (m : DataMsg) : Bytes := w16 m.nextHop ++ w8 m.ttl ++ w8 m.seq

-- mirrors: src/types/messages/loramesher/data_message.cpp::DataMessage::ToBaseMessage
/-- `DataMessage::ToBaseMessage`, data_message.cpp:173-194. -/
def DataMsg.toBase (m : DataMsg) : BaseMessage :=
  ⟨m.dest, m.src, m.type, m.fields ++ m.payload⟩

-- mirrors: src/types/messages/loramesher/data_message.cpp::DataMessage::Serialize
/-- `DataMessage::Serialize`, data_message.cpp:196-214, through
`DataHeader::Serialize` (data_header.cpp:23-36). The payload size byte is
the one the `DataHeader` constructor computed (data_header.cpp:10-13):
`DataFieldsSize() + payload_size`, where the parameter `payload_size` is a
`uint8_t` that received `payload.size()`, and the sum is narrowed to
`uint8_t` again. -/
def DataMsg.serialize (m : DataMsg) : Bytes :=
  (BaseHeader.write
      ⟨m.dest, m.src, m.type,
        UInt8.ofNat (kDataFieldsSize + (UInt8.ofNat m.payload.length).toNat)⟩) ++
    m.fields ++ m.payload

-- mirrors: src/types/messages/loramesher/data_header.cpp::DataHeader::Deserialize (field parse)
-- mirrors: src/types/messages/loramesher/data_message.cpp::DataMessage::CreateFromSerialized
-- mirrors: src/types/messages/loramesher/data_message.cpp::DataMessage::CreateFromBaseMessage
/-- `DataMessage::CreateFromBaseMessage`, data_message.cpp:95-131. -/
def DataMsg.fromBase (b : BaseMessage) : Option DataMsg :=
  if isDataHeaderType b.type then
    if b.payload.length < kDataFieldsSize then none
    else
      (r16 b.payload).bind fun nh =>
      (r8 nh.2).bind fun t =>
      (r8 t.2).bind fun s =>
      some ⟨b.dest, b.src, nh.1, t.1, s.1, b.type, s.2⟩
  else none

theorem isDataHeaderType_valid {t : UInt8} (h : isDataHeaderType t = true) :
    isValidType t = true := by
  simp only [isDataHeaderType, Bool.or_eq_true, beq_iff_eq] at h
  rcases h with (h | h) | h <;> subst h <;> decide

/-- A valid data message converts to a valid base message. -/
theorem DataMsg.toBase_valid {m : DataMsg} (hv : m.Valid) : m.toBase.Valid := by
  obtain ⟨ht, hl⟩ := hv
  refine ⟨isDataHeaderType_valid ht, ?_⟩
  simp [DataMsg.toBase, DataMsg.fields, kMaxPayloadSize]; omega

/-- Round trip: what `ToBaseMessage` builds, `CreateFromBaseMessage` reads
back unchanged. -/
theorem DataMsg.fromBase_toBase {m : DataMsg} (hv : m.Valid) :
    DataMsg.fromBase m.toBase = some m := by
  obtain ⟨ht, _⟩ := hv
  simp [DataMsg.fromBase, DataMsg.toBase, DataMsg.fields, ht, kDataFieldsSize,
    List.append_assoc, w8]
  omega

/-- Parser safety and canonicity: whatever base message is accepted, the
result has a DataHeader type and re-serializes to the same base message. No
field is invented and none is lost. -/
theorem DataMsg.fromBase_sound {b : BaseMessage} {m : DataMsg}
    (h : DataMsg.fromBase b = some m) :
    m.toBase = b ∧ isDataHeaderType m.type = true := by
  unfold DataMsg.fromBase at h
  split at h
  · rename_i hty
    split at h
    · simp at h
    · simp only [Option.bind_eq_some_iff, Option.some.injEq] at h
      obtain ⟨nh, hnh, t, ht, s, hs, rfl⟩ := h
      have e1 := r16_some (v := nh.1) (r := nh.2) hnh
      have e2 := r8_some (v := t.1) (r := t.2) ht
      have e3 := r8_some (v := s.1) (r := s.2) hs
      refine ⟨?_, hty⟩
      simp only [DataMsg.toBase, DataMsg.fields, List.append_assoc]
      rw [← e3, ← e2, ← e1]
  · simp at h

/-- A data message parsed from a valid base message is valid. -/
theorem DataMsg.fromBase_valid {b : BaseMessage} {m : DataMsg} (hb : b.Valid)
    (h : DataMsg.fromBase b = some m) : m.Valid := by
  obtain ⟨hto, hty⟩ := DataMsg.fromBase_sound h
  refine ⟨hty, ?_⟩
  have := hb.2
  rw [← hto] at this
  simp [DataMsg.toBase, DataMsg.fields, kMaxPayloadSize] at this
  omega

/-- The two serialization paths of the firmware agree: `Serialize()` gives
the bytes of `ToBaseMessage().Serialize()`. -/
theorem DataMsg.serialize_eq {m : DataMsg} (hv : m.Valid) :
    m.serialize = m.toBase.serialize := by
  obtain ⟨_, hl⟩ := hv
  have h1 : (UInt8.ofNat m.payload.length).toNat = m.payload.length := by
    simp; omega
  have hlen : (m.fields ++ m.payload).length = 4 + m.payload.length := by
    simp [DataMsg.fields]; omega
  simp only [DataMsg.serialize, DataMsg.toBase, BaseMessage.serialize, BaseMessage.header,
    h1, hlen, kDataFieldsSize, List.append_assoc]

/-- Serialized length: 10 header bytes plus the payload
(`DataMessage::GetTotalSize`, data_message.cpp:165-167). -/
theorem DataMsg.serialize_length (m : DataMsg) :
    m.serialize.length = 10 + m.payload.length := by
  simp [DataMsg.serialize, DataMsg.fields]; omega

/-- Wire round trip through the real receive path. -/
theorem DataMsg.wire_roundtrip {m : DataMsg} (hv : m.Valid) :
    (receive m.serialize).bind DataMsg.fromBase = some m := by
  rw [receive_eq_parse, DataMsg.serialize_eq hv,
    BaseMessage.parse_serialize' _ (DataMsg.toBase_valid hv)]
  exact DataMsg.fromBase_toBase hv

/-- `Create` returns exactly the valid messages. -/
theorem DataMsg.create_valid {dest src nextHop : UInt16} {payload : Bytes}
    {ttl seq type : UInt8} {m : DataMsg}
    (h : DataMsg.create dest src nextHop payload ttl seq type = some m) : m.Valid := by
  unfold DataMsg.create at h
  split at h
  · rename_i hty
    split at h
    · simp at h
    · rename_i hl
      simp only [Option.some.injEq] at h
      subst h
      exact ⟨hty, by simp [kMaxPayloadSize, kDataFieldsSize] at hl; exact hl⟩
  · simp at h

/-! ## DATA_BROADCAST -/

/-- `BroadcastMessage`, broadcast_message.hpp:106-109. -/
structure BroadcastMsg where
  src : UInt16
  ttl : UInt8
  seq : UInt8
  payload : Bytes
  deriving DecidableEq, Repr

/-- `kBroadcastAddress`, base_header.hpp:22. -/
def kBroadcastAddress : UInt16 := 0xFFFF

-- mirrors: src/types/messages/loramesher/broadcast_message.cpp::BroadcastMessage::Create
/-- What `BroadcastMessage::Create` (broadcast_message.cpp:19-32) accepts. -/
def BroadcastMsg.Valid (m : BroadcastMsg) : Prop := m.payload.length ≤ 251

-- mirrors: src/types/messages/loramesher/broadcast_message.cpp::BroadcastMessage::ToBaseMessage
/-- `BroadcastMessage::ToBaseMessage`, broadcast_message.cpp:138-159. -/
def BroadcastMsg.toBase (m : BroadcastMsg) : BaseMessage :=
  ⟨kBroadcastAddress, m.src, MsgType.dataBroadcast,
    w16 kBroadcastAddress ++ w8 m.ttl ++ w8 m.seq ++ m.payload⟩

-- mirrors: src/types/messages/loramesher/broadcast_message.cpp::BroadcastMessage::Serialize
/-- `BroadcastMessage::Serialize`, broadcast_message.cpp:161-183. The size
byte is `static_cast<uint8_t>(kBroadcastFieldsSize + payload_.size())`. -/
def BroadcastMsg.serialize (m : BroadcastMsg) : Bytes :=
  w16 kBroadcastAddress ++ w16 m.src ++ w8 MsgType.dataBroadcast ++
    w8 (UInt8.ofNat (4 + m.payload.length)) ++
    w16 kBroadcastAddress ++ w8 m.ttl ++ w8 m.seq ++ m.payload

-- mirrors: src/types/messages/loramesher/broadcast_message.cpp::BroadcastMessage::CreateFromSerialized
-- mirrors: src/types/messages/loramesher/broadcast_message.cpp::BroadcastMessage::CreateFromBaseMessage
/-- `BroadcastMessage::CreateFromBaseMessage`, broadcast_message.cpp:92-125.
The destination and the next hop are read and dropped. -/
def BroadcastMsg.fromBase (b : BaseMessage) : Option BroadcastMsg :=
  if b.type == MsgType.dataBroadcast then
    if b.payload.length < 4 then none
    else
      (r16 b.payload).bind fun nh =>
      (r8 nh.2).bind fun t =>
      (r8 t.2).bind fun s =>
      some ⟨b.src, t.1, s.1, s.2⟩
  else none

theorem BroadcastMsg.toBase_valid {m : BroadcastMsg} (hv : m.Valid) : m.toBase.Valid := by
  refine ⟨(by decide : isValidType MsgType.dataBroadcast = true), ?_⟩
  unfold BroadcastMsg.Valid at hv
  simp [BroadcastMsg.toBase, kMaxPayloadSize]; omega

theorem BroadcastMsg.fromBase_toBase (m : BroadcastMsg) :
    BroadcastMsg.fromBase m.toBase = some m := by
  simp [BroadcastMsg.fromBase, BroadcastMsg.toBase, List.append_assoc, w8]
  omega

/-- Parser safety: an accepted base message has the broadcast type, the same
source, and a payload that is the four extension bytes followed by the user
payload. The wire destination and next hop are not constrained. -/
theorem BroadcastMsg.fromBase_sound {b : BaseMessage} {m : BroadcastMsg}
    (h : BroadcastMsg.fromBase b = some m) :
    b.type = MsgType.dataBroadcast ∧ m.src = b.src ∧
      ∃ nh, b.payload = w16 nh ++ w8 m.ttl ++ w8 m.seq ++ m.payload := by
  unfold BroadcastMsg.fromBase at h
  split at h
  · rename_i hty
    split at h
    · simp at h
    · simp only [Option.bind_eq_some_iff, Option.some.injEq] at h
      obtain ⟨nh, hnh, t, ht, s, hs, rfl⟩ := h
      have e1 := r16_some (v := nh.1) (r := nh.2) hnh
      have e2 := r8_some (v := t.1) (r := t.2) ht
      have e3 := r8_some (v := s.1) (r := s.2) hs
      refine ⟨by simpa using hty, rfl, nh.1, ?_⟩
      simp only [List.append_assoc]
      rw [← e3, ← e2, ← e1]
  · simp at h

theorem BroadcastMsg.fromBase_valid {b : BaseMessage} {m : BroadcastMsg} (hb : b.Valid)
    (h : BroadcastMsg.fromBase b = some m) : m.Valid := by
  obtain ⟨_, _, nh, hp⟩ := BroadcastMsg.fromBase_sound h
  have := hb.2
  rw [hp] at this
  simp [kMaxPayloadSize] at this
  unfold BroadcastMsg.Valid; omega

theorem BroadcastMsg.serialize_eq (m : BroadcastMsg) :
    m.serialize = m.toBase.serialize := by
  have hlen : (w16 kBroadcastAddress ++ (w8 m.ttl ++ (w8 m.seq ++ m.payload))).length
      = 4 + m.payload.length := by simp; omega
  simp only [BroadcastMsg.serialize, BroadcastMsg.toBase, BaseMessage.serialize,
    BaseMessage.header, BaseHeader.write, List.append_assoc]
  rw [hlen]

theorem BroadcastMsg.serialize_length (m : BroadcastMsg) :
    m.serialize.length = 10 + m.payload.length := by
  simp [BroadcastMsg.serialize]; omega

theorem BroadcastMsg.wire_roundtrip {m : BroadcastMsg} (hv : m.Valid) :
    (receive m.serialize).bind BroadcastMsg.fromBase = some m := by
  rw [receive_eq_parse, BroadcastMsg.serialize_eq,
    BaseMessage.parse_serialize' _ (BroadcastMsg.toBase_valid hv)]
  exact BroadcastMsg.fromBase_toBase m

/-! ## DATA_GROUP -/

/-- `IsGroupAddress`, base_header.hpp:36-38. -/
def isGroupAddress (a : UInt16) : Bool := 0x8000 ≤ a && a ≤ 0xFFFE

/-- `GroupMessage`, group_message.hpp:113-118. -/
structure GroupMsg where
  group : UInt16
  src : UInt16
  ttl : UInt8
  flags : UInt8
  seq : UInt8
  payload : Bytes
  deriving DecidableEq, Repr

-- mirrors: src/types/messages/loramesher/group_message.cpp::GroupMessage::Create
/-- What `GroupMessage::Create` (group_message.cpp:24-43) accepts: a group
address and at most `255 - 5 = 250` payload bytes. -/
def GroupMsg.Valid (m : GroupMsg) : Prop :=
  isGroupAddress m.group = true ∧ m.payload.length ≤ 250

/-- What the parser guarantees. It is `Valid` without the address check. -/
def GroupMsg.Parsed (m : GroupMsg) : Prop := m.payload.length ≤ 250

-- mirrors: src/types/messages/loramesher/group_message.cpp::GroupMessage::ToBaseMessage
/-- `GroupMessage::ToBaseMessage`, group_message.cpp:92-110. -/
def GroupMsg.toBase (m : GroupMsg) : BaseMessage :=
  ⟨m.group, m.src, MsgType.dataGroup,
    w16 kBroadcastAddress ++ w8 m.ttl ++ w8 m.flags ++ w8 m.seq ++ m.payload⟩

-- mirrors: src/types/messages/loramesher/group_message.cpp::GroupMessage::Serialize
/-- `GroupMessage::Serialize`, group_message.cpp:112-135. -/
def GroupMsg.serialize (m : GroupMsg) : Bytes :=
  w16 m.group ++ w16 m.src ++ w8 MsgType.dataGroup ++
    w8 (UInt8.ofNat (5 + m.payload.length)) ++
    w16 kBroadcastAddress ++ w8 m.ttl ++ w8 m.flags ++ w8 m.seq ++ m.payload

-- mirrors: src/types/messages/loramesher/group_message.cpp::GroupMessage::CreateFromBaseMessage
/-- `GroupMessage::CreateFromBaseMessage`, group_message.cpp:45-79. The
destination is copied into `group_` without the `IsGroupAddress` check that
`Create` applies. -/
def GroupMsg.fromBase (b : BaseMessage) : Option GroupMsg :=
  if b.type == MsgType.dataGroup then
    if b.payload.length < 5 then none
    else
      (r16 b.payload).bind fun nh =>
      (r8 nh.2).bind fun t =>
      (r8 t.2).bind fun f =>
      (r8 f.2).bind fun s =>
      some ⟨b.dest, b.src, t.1, f.1, s.1, s.2⟩
  else none

theorem GroupMsg.toBase_valid {m : GroupMsg} (hv : m.Parsed) : m.toBase.Valid := by
  refine ⟨(by decide : isValidType MsgType.dataGroup = true), ?_⟩
  unfold GroupMsg.Parsed at hv
  simp [GroupMsg.toBase, kMaxPayloadSize]; omega

theorem GroupMsg.fromBase_toBase (m : GroupMsg) :
    GroupMsg.fromBase m.toBase = some m := by
  simp [GroupMsg.fromBase, GroupMsg.toBase, List.append_assoc, w8]
  omega

theorem GroupMsg.fromBase_sound {b : BaseMessage} {m : GroupMsg}
    (h : GroupMsg.fromBase b = some m) :
    b.type = MsgType.dataGroup ∧ m.group = b.dest ∧ m.src = b.src ∧
      ∃ nh, b.payload = w16 nh ++ w8 m.ttl ++ w8 m.flags ++ w8 m.seq ++ m.payload := by
  unfold GroupMsg.fromBase at h
  split at h
  · rename_i hty
    split at h
    · simp at h
    · simp only [Option.bind_eq_some_iff, Option.some.injEq] at h
      obtain ⟨nh, hnh, t, ht, f, hf, s, hs, rfl⟩ := h
      have e1 := r16_some (v := nh.1) (r := nh.2) hnh
      have e2 := r8_some (v := t.1) (r := t.2) ht
      have e3 := r8_some (v := f.1) (r := f.2) hf
      have e4 := r8_some (v := s.1) (r := s.2) hs
      refine ⟨by simpa using hty, rfl, rfl, nh.1, ?_⟩
      simp only [List.append_assoc]
      rw [← e4, ← e3, ← e2, ← e1]
  · simp at h

theorem GroupMsg.fromBase_parsed {b : BaseMessage} {m : GroupMsg} (hb : b.Valid)
    (h : GroupMsg.fromBase b = some m) : m.Parsed := by
  obtain ⟨_, _, _, nh, hp⟩ := GroupMsg.fromBase_sound h
  have := hb.2
  rw [hp] at this
  simp [kMaxPayloadSize] at this
  unfold GroupMsg.Parsed; omega

theorem GroupMsg.serialize_eq (m : GroupMsg) :
    m.serialize = m.toBase.serialize := by
  have hlen : (w16 kBroadcastAddress ++ (w8 m.ttl ++ (w8 m.flags ++ (w8 m.seq ++
      m.payload)))).length = 5 + m.payload.length := by simp; omega
  simp only [GroupMsg.serialize, GroupMsg.toBase, BaseMessage.serialize,
    BaseMessage.header, BaseHeader.write, List.append_assoc]
  rw [hlen]

theorem GroupMsg.serialize_length (m : GroupMsg) :
    m.serialize.length = 11 + m.payload.length := by
  simp [GroupMsg.serialize]; omega

theorem GroupMsg.wire_roundtrip {m : GroupMsg} (hv : m.Valid) :
    (receive m.serialize).bind GroupMsg.fromBase = some m := by
  rw [receive_eq_parse, GroupMsg.serialize_eq,
    BaseMessage.parse_serialize' _ (GroupMsg.toBase_valid hv.2)]
  exact GroupMsg.fromBase_toBase m

/-! ## ACK payload (ack_payload.hpp) -/

/-- `AckPayload`, ack_payload.hpp:28-38. -/
structure AckPayload where
  ackedSeq : UInt8
  flags : UInt8
  echoTimestamp : UInt32
  deriving DecidableEq, Repr

-- mirrors: src/types/messages/loramesher/ack_payload.hpp::AckPayload::Serialize
/-- `AckPayload::Serialize`, ack_payload.hpp:48-55. -/
def AckPayload.write (a : AckPayload) : Bytes :=
  w8 a.ackedSeq ++ w8 a.flags ++ w32 a.echoTimestamp

-- mirrors: src/types/messages/loramesher/ack_payload.hpp::AckPayload::Deserialize
/-- `AckPayload::Deserialize`, ack_payload.hpp:63-76. Bytes after the sixth
are ignored. -/
def AckPayload.read (data : Bytes) : Option AckPayload :=
  if data.length < 6 then none
  else
    (r8 data).bind fun a =>
    (r8 a.2).bind fun f =>
    (r32 f.2).bind fun e =>
    some ⟨a.1, f.1, e.1⟩

@[simp] theorem AckPayload.write_length (a : AckPayload) : a.write.length = 6 := rfl

theorem AckPayload.read_write (a : AckPayload) (rest : Bytes) :
    AckPayload.read (a.write ++ rest) = some a := by
  simp [AckPayload.read, AckPayload.write, w8]

theorem AckPayload.read_sound {data : Bytes} {a : AckPayload}
    (h : AckPayload.read data = some a) : ∃ rest, data = a.write ++ rest := by
  unfold AckPayload.read at h
  split at h
  · simp at h
  · simp only [Option.bind_eq_some_iff, Option.some.injEq] at h
    obtain ⟨x, hx, f, hf, e, he, rfl⟩ := h
    have e1 := r8_some (v := x.1) (r := x.2) hx
    have e2 := r8_some (v := f.1) (r := f.2) hf
    have e3 := r32_some (v := e.1) (r := e.2) he
    refine ⟨e.2, ?_⟩
    simp only [AckPayload.write, List.append_assoc]
    rw [← e3, ← e2, ← e1]

end LoRaMesher.Codec
