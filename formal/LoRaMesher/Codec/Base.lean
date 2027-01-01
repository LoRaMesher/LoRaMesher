/-
  LoRaMesher.Codec.Base
  The common header, the generic message and the receive entry point.

  C++ mirrored (commit 6f8ef0a):
  * `src/types/messages/message_type.hpp`
  * `src/types/messages/base_header.{hpp,cpp}`
  * `src/types/messages/base_message.{hpp,cpp}`
  * `src/hardware/radiolib/radiolib_radio.cpp:521-600`
    (`RadioLibRadio::HandleInterrupt`, the only place radio bytes become a
    message: `BaseMessage::CreateFromSerialized` at line 565).
-/
import LoRaMesher.Codec.Bytes

namespace LoRaMesher.Codec

/-! ## Message types (message_type.hpp:24-59) -/

namespace MsgType
def data : UInt8 := 0x11
def dataBroadcast : UInt8 := 0x12
def dataReliable : UInt8 := 0x13
def dataGroup : UInt8 := 0x14
def ack : UInt8 := 0x21
def ping : UInt8 := 0x23
def pong : UInt8 := 0x24
def hello : UInt8 := 0x31
def routeTable : UInt8 := 0x32
def sync : UInt8 := 0x41
def joinRequest : UInt8 := 0x42
def joinResponse : UInt8 := 0x43
def slotRequest : UInt8 := 0x44
def slotAllocation : UInt8 := 0x45
def syncBeacon : UInt8 := 0x46
def nmClaim : UInt8 := 0x47

/-- Every complete type the enum defines. -/
def defined : List UInt8 :=
  [data, dataBroadcast, dataReliable, dataGroup, ack, ping, pong, hello,
   routeTable, sync, joinRequest, joinResponse, slotRequest, slotAllocation,
   syncBeacon, nmClaim]
end MsgType

-- mirrors: src/types/messages/base_header.cpp::BaseHeader::IsValidMessageType
-- mirrors: src/types/messages/message_type.hpp::IsValidType
/-- `message_type::IsValidType`, message_type.hpp:143-160. The main type
(high nibble) must be one of the four categories and the subtype (low
nibble) must not be zero. -/
def isValidType (t : UInt8) : Bool :=
  let main := t &&& 0xF0
  (main == 0x10 || main == 0x20 || main == 0x30 || main == 0x40) &&
    (t &&& 0x0F) != 0

/-! ## BaseHeader (base_header.hpp:57-182, base_header.cpp) -/

/-- The four fields of `BaseHeader` (base_header.hpp:176-179). The type is
kept as the raw byte, as the C++ `static_cast<MessageType>` keeps it. -/
structure BaseHeader where
  dest : UInt16
  src : UInt16
  type : UInt8
  payloadSize : UInt8
  deriving DecidableEq, Repr

/-- `BaseHeader::Size()`, base_header.hpp:149-154. -/
def BaseHeader.size : Nat := 6

-- mirrors: src/types/messages/base_header.cpp::BaseHeader::Serialize
-- mirrors: src/types/messages/base_header.cpp::BaseHeader::Serialize#2
/-- `BaseHeader::Serialize(ByteSerializer&)`, base_header.cpp:39-46. -/
def BaseHeader.write (h : BaseHeader) : Bytes :=
  w16 h.dest ++ w16 h.src ++ w8 h.type ++ w8 h.payloadSize

-- mirrors: src/types/messages/base_header.cpp::BaseHeader::Deserialize
/-- `BaseHeader::Deserialize`, base_header.cpp:56-90. The type byte is
validated before the payload size is read. -/
def BaseHeader.read (bs : Bytes) : Option (BaseHeader × Bytes) :=
  (r16 bs).bind fun d =>
  (r16 d.2).bind fun s =>
  (r8 s.2).bind fun t =>
  if isValidType t.1 then
    (r8 t.2).bind fun p => some (⟨d.1, s.1, t.1, p.1⟩, p.2)
  else none

@[simp] theorem BaseHeader.write_length (h : BaseHeader) : h.write.length = 6 := rfl

theorem BaseHeader.read_write (h : BaseHeader) (r : Bytes)
    (hv : isValidType h.type = true) : BaseHeader.read (h.write ++ r) = some (h, r) := by
  simp [BaseHeader.read, BaseHeader.write, List.append_assoc, w8, hv]

theorem BaseHeader.read_some {bs : Bytes} {h : BaseHeader} {r : Bytes}
    (hr : BaseHeader.read bs = some (h, r)) :
    bs = h.write ++ r ∧ isValidType h.type = true := by
  unfold BaseHeader.read at hr
  simp only [Option.bind_eq_some_iff] at hr
  obtain ⟨d, hd, s, hs, t, ht, hr⟩ := hr
  split at hr
  · rename_i hty
    simp only [Option.bind_eq_some_iff, Option.some.injEq, Prod.mk.injEq] at hr
    obtain ⟨p, hp, rfl, rfl⟩ := hr
    have e1 := r16_some (v := d.1) (r := d.2) hd
    have e2 := r16_some (v := s.1) (r := s.2) hs
    have e3 := r8_some (v := t.1) (r := t.2) ht
    have e4 := r8_some (v := p.1) (r := p.2) hp
    refine ⟨?_, hty⟩
    simp only [BaseHeader.write, List.append_assoc]
    rw [← e4, ← e3, ← e2, ← e1]
  · simp at hr

/-! ## BaseMessage (base_message.hpp:26-255, base_message.cpp) -/

-- mirrors: src/types/messages/base_message.hpp::BaseMessage::MutablePayload
/-- `BaseMessage`: header fields plus the payload held in the fixed array
`payload_data_[255]` with its `uint8_t payload_size_`
(base_message.hpp:247-251). The payload is a list here. `Valid` states the
bound that the array imposes. -/
structure BaseMessage where
  dest : UInt16
  src : UInt16
  type : UInt8
  payload : Bytes
  deriving DecidableEq, Repr

/-- `BaseMessage::kMaxPayloadSize`, base_message.hpp:31-32. -/
def kMaxPayloadSize : Nat := 255

/-- The LoRa PHY payload limit (PROTOCOL_SPEC.md 7.4, and the `uint8_t
length` of `RadioLibRadio::HandleInterrupt`, radiolib_radio.cpp:530). -/
def kLoRaMaxFrame : Nat := 255

-- mirrors: src/types/messages/base_message.cpp::BaseMessage::Create
-- mirrors: src/types/messages/base_message.cpp::BaseMessage::ValidateInputs
/-- What `BaseMessage::ValidateInputs` (base_message.cpp:147-164) checks. -/
def BaseMessage.Valid (m : BaseMessage) : Prop :=
  isValidType m.type = true ∧ m.payload.length ≤ kMaxPayloadSize

instance (m : BaseMessage) : Decidable m.Valid := by
  unfold BaseMessage.Valid; infer_instance

-- mirrors: src/types/messages/base_message.cpp::BaseMessage::Create
/-- `BaseMessage::Create`, base_message.cpp:88-101, with
`ValidateInputs`. -/
def BaseMessage.create (dest src : UInt16) (type : UInt8) (data : Bytes) :
    Option BaseMessage :=
  if kMaxPayloadSize < data.length then none
  else if isValidType type then some ⟨dest, src, type, data⟩
  else none

/-- The header a `BaseMessage` carries: the constructor stores
`static_cast<uint8_t>(data.size())` (base_message.cpp:13-15). -/
def BaseMessage.header (m : BaseMessage) : BaseHeader :=
  ⟨m.dest, m.src, m.type, UInt8.ofNat m.payload.length⟩

-- mirrors: src/types/messages/base_message.cpp::BaseMessage::Serialize
-- mirrors: src/types/messages/loramesher/slot_request_message.cpp::SlotRequestMessage::Serialize
/-- `BaseMessage::Serialize`, base_message.cpp:128-145. -/
def BaseMessage.serialize (m : BaseMessage) : Bytes :=
  m.header.write ++ m.payload

-- mirrors: src/types/messages/base_message.cpp::BaseMessage::CreateFromSerialized
-- mirrors: src/types/messages/loramesher/broadcast_message.cpp::BroadcastMessage::CreateFromSerialized
-- mirrors: src/types/messages/loramesher/data_message.cpp::DataMessage::CreateFromSerialized
-- mirrors: src/types/messages/loramesher/join_request_message.cpp::JoinRequestMessage::CreateFromSerialized
-- mirrors: src/types/messages/loramesher/join_response_message.cpp::JoinResponseMessage::CreateFromSerialized
-- mirrors: src/types/messages/loramesher/nm_claim_message.hpp::NMClaimMessage::CreateFromSerialized
-- mirrors: src/types/messages/loramesher/routing_table_message.cpp::RoutingTableMessage::CreateFromSerialized
-- mirrors: src/types/messages/loramesher/slot_request_message.cpp::SlotRequestMessage::CreateFromSerialized
-- mirrors: src/types/messages/loramesher/sync_beacon_message.cpp::SyncBeaconMessage::CreateFromSerialized
/-- `BaseMessage::CreateFromSerialized`, base_message.cpp:103-126. Bytes
after the declared payload are ignored. -/
def BaseMessage.parse (data : Bytes) : Option BaseMessage :=
  if data.length < BaseHeader.size then none
  else
    (BaseHeader.read data).bind fun h =>
    (rBytes h.1.payloadSize.toNat h.2).bind fun p =>
    BaseMessage.create h.1.dest h.1.src h.1.type p.1

/-- The receive entry point, `RadioLibRadio::HandleInterrupt`,
radiolib_radio.cpp:521-600: a frame of length 0 is dropped (line 531), any
other frame goes to `CreateFromSerialized` (line 565). The radio delivers at
most 255 bytes (`uint8_t length`). -/
def receive (frame : Bytes) : Option BaseMessage :=
  if frame.length = 0 then none else BaseMessage.parse frame

/-! ### Properties of the generic codec -/

/-- Serialized length equals the declared size `GetTotalSize()`
(base_message.hpp:176): header plus payload. -/
theorem BaseMessage.serialize_length (m : BaseMessage) :
    m.serialize.length = BaseHeader.size + m.payload.length := by
  simp [BaseMessage.serialize, BaseHeader.size]

private theorem ofNat_toNat_of_le {n : Nat} (h : n ≤ 255) : (UInt8.ofNat n).toNat = n := by
  simp; omega

/-- Round trip of the generic message, also with trailing bytes after it. -/
theorem BaseMessage.parse_serialize (m : BaseMessage) (hv : m.Valid) (rest : Bytes) :
    BaseMessage.parse (m.serialize ++ rest) = some m := by
  obtain ⟨ht, hl⟩ := hv
  unfold kMaxPayloadSize at hl
  have hlen : ¬ (m.serialize ++ rest).length < BaseHeader.size := by
    simp [BaseMessage.serialize, BaseHeader.size]
  unfold BaseMessage.parse
  simp only [hlen, ↓reduceIte]
  simp only [BaseMessage.serialize, List.append_assoc]
  rw [BaseHeader.read_write _ _ (by simpa [BaseMessage.header] using ht)]
  simp only [Option.bind_some, BaseMessage.header, ofNat_toNat_of_le hl,
    rBytes_append]
  simp [BaseMessage.create, kMaxPayloadSize, ht]
  omega

theorem BaseMessage.parse_serialize' (m : BaseMessage) (hv : m.Valid) :
    BaseMessage.parse m.serialize = some m := by
  simpa using BaseMessage.parse_serialize m hv []

/-- Parser safety. For every byte string, the parser rejects, or it
returns a valid message whose serialization is a prefix of the input: the
bytes it used all lie inside the buffer, and nothing but the trailing bytes
is lost. -/
theorem BaseMessage.parse_sound {bs : Bytes} {m : BaseMessage}
    (h : BaseMessage.parse bs = some m) :
    m.Valid ∧ ∃ rest, bs = m.serialize ++ rest := by
  unfold BaseMessage.parse at h
  split at h
  · simp at h
  · simp only [Option.bind_eq_some_iff] at h
    obtain ⟨hd, hhd, p, hp, hc⟩ := h
    obtain ⟨hbs, hty⟩ := BaseHeader.read_some (h := hd.1) (r := hd.2) hhd
    obtain ⟨hrest, hplen⟩ := rBytes_some (p := p.1) (r := p.2) hp
    by_cases hle : kMaxPayloadSize < p.1.length
    · simp [BaseMessage.create, hle] at hc
    · simp only [BaseMessage.create, hle, hty, ↓reduceIte, Option.some.injEq] at hc
      subst hc
      refine ⟨⟨hty, by simpa using hle⟩, p.2, ?_⟩
      have hps : UInt8.ofNat p.1.length = hd.1.payloadSize := by
        rw [hplen]; simp
      simp only [BaseMessage.serialize, BaseMessage.header, hps, List.append_assoc]
      rw [← hrest]
      exact hbs

/-- A frame shorter than the header is rejected (base_message.cpp:106). -/
theorem BaseMessage.parse_short {bs : Bytes} (h : bs.length < 6) :
    BaseMessage.parse bs = none := by
  simp [BaseMessage.parse, BaseHeader.size, h]

/-- Two valid messages with the same bytes are the same message. -/
theorem BaseMessage.serialize_inj {a b : BaseMessage} (ha : a.Valid) (hb : b.Valid)
    (h : a.serialize = b.serialize) : a = b := by
  have h1 := BaseMessage.parse_serialize' a ha
  rw [h, BaseMessage.parse_serialize' b hb] at h1
  exact (Option.some.inj h1).symm

/-- What the radio can deliver: a message parsed from a frame of at most 255
bytes has a payload of at most 249 bytes. -/
theorem BaseMessage.parse_payload_le {bs : Bytes} {m : BaseMessage}
    (h : BaseMessage.parse bs = some m) (hl : bs.length ≤ kLoRaMaxFrame) :
    m.payload.length ≤ 249 := by
  obtain ⟨_, rest, hbs⟩ := BaseMessage.parse_sound h
  have := congrArg List.length hbs
  simp [BaseMessage.serialize_length, BaseHeader.size, kLoRaMaxFrame] at this hl
  omega

/-- `receive` is `parse` on every non-empty frame, and rejects the empty one
as `parse` does. -/
theorem receive_eq_parse (bs : Bytes) : receive bs = BaseMessage.parse bs := by
  unfold receive
  split
  · rename_i h
    rw [BaseMessage.parse_short (by omega)]
  · rfl

/-! ### The type byte -/

/-- Every type the enum defines passes `IsValidType`. -/
theorem defined_types_valid : ∀ t ∈ MsgType.defined, isValidType t = true := by
  decide

/-- The defined types are pairwise different. -/
theorem defined_types_nodup : MsgType.defined.Nodup := by decide

/-- `IsValidType` accepts 60 byte values, of which the enum defines 16. The
other 44 pass the receive entry point and reach the dispatch `switch`
(`NetworkService::ProcessReceivedMessage`, network_service.cpp:1184-1229),
whose `default:` branch rejects them. -/
theorem valid_type_count :
    ((List.range 256).filter fun n => isValidType (UInt8.ofNat n)).length = 60 := by
  decide

end LoRaMesher.Codec
