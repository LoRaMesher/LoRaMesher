/-
  LoRaMesher.Codec.Improvements
  Improvement ideas that the codec model supports (`gain_<name>`). These are
  not defects. Each one changes the wire format, so all nodes of a network
  must change together.
-/
import LoRaMesher.Codec.Defects

namespace LoRaMesher.Codec

/-! ## Idea 1. Drop the constant `next_hop` of DATA_BROADCAST

`BroadcastMessage::ToBaseMessage` always writes `next_hop = 0xFFFF`
(broadcast_message.cpp:145) and `CreateFromBaseMessage` reads it and throws
it away (line 109). `BroadcastMsg.fromBase_sound` shows the parsed message
does not depend on those two bytes. -/

/-- A broadcast payload without the two constant bytes. -/
def BroadcastMsg.toBaseCompact (m : BroadcastMsg) : BaseMessage :=
  ⟨kBroadcastAddress, m.src, MsgType.dataBroadcast, w8 m.ttl ++ w8 m.seq ++ m.payload⟩

/-- Its parser. -/
def BroadcastMsg.fromBaseCompact (b : BaseMessage) : Option BroadcastMsg :=
  if b.type == MsgType.dataBroadcast then
    match b.payload with
    | t :: s :: p => some ⟨b.src, t, s, p⟩
    | _ => none
  else none

/-- The compact form loses nothing and every broadcast frame is 2 bytes
shorter. -/
theorem gain_broadcast_next_hop (m : BroadcastMsg) :
    BroadcastMsg.fromBaseCompact m.toBaseCompact = some m ∧
      m.toBaseCompact.serialize.length + 2 = m.toBase.serialize.length := by
  constructor
  · rfl
  · rw [← BroadcastMsg.serialize_eq, BroadcastMsg.serialize_length,
      BaseMessage.serialize_length]
    simp [BroadcastMsg.toBaseCompact, BaseHeader.size]; omega

/-! ## Idea 2. The same two bytes in DATA_GROUP

`GroupMessage::ToBaseMessage` writes `next_hop = 0xFFFF`
(group_message.cpp:98), the parser drops it (line 62). -/

def GroupMsg.toBaseCompact (m : GroupMsg) : BaseMessage :=
  ⟨m.group, m.src, MsgType.dataGroup, w8 m.ttl ++ w8 m.flags ++ w8 m.seq ++ m.payload⟩

def GroupMsg.fromBaseCompact (b : BaseMessage) : Option GroupMsg :=
  if b.type == MsgType.dataGroup then
    match b.payload with
    | t :: f :: s :: p => some ⟨b.dest, b.src, t, f, s, p⟩
    | _ => none
  else none

theorem gain_group_next_hop (m : GroupMsg) :
    GroupMsg.fromBaseCompact m.toBaseCompact = some m ∧
      m.toBaseCompact.serialize.length + 2 = m.toBase.serialize.length := by
  constructor
  · rfl
  · rw [← GroupMsg.serialize_eq, GroupMsg.serialize_length, BaseMessage.serialize_length]
    simp [GroupMsg.toBaseCompact, BaseHeader.size]; omega

/-! ## Idea 3. The payload size byte repeats what the radio already knows

The LoRa explicit header carries the frame length and the radio hands it to
`HandleInterrupt`. For a frame the firmware itself sends, the size byte is
always the frame length minus 6. -/

/-- Parser that takes the payload from the frame length and has no size
byte: destination, source, type, then the payload. -/
def BaseMessage.parseNoSize (data : Bytes) : Option BaseMessage :=
  (r16 data).bind fun d =>
  (r16 d.2).bind fun s =>
  (r8 s.2).bind fun t =>
  BaseMessage.create d.1 s.1 t.1 t.2

def BaseMessage.serializeNoSize (m : BaseMessage) : Bytes :=
  w16 m.dest ++ w16 m.src ++ w8 m.type ++ m.payload

/-- Without the size byte every valid message still round trips and every
frame is 1 byte shorter. The size byte of a sent frame carries no
information: it equals the frame length minus 6. -/
theorem gain_payload_size_byte (m : BaseMessage) (hv : m.Valid) :
    BaseMessage.parseNoSize m.serializeNoSize = some m ∧
      m.serializeNoSize.length + 1 = m.serialize.length ∧
      m.serialize[5]? = some (UInt8.ofNat (m.serialize.length - 6)) := by
  obtain ⟨ht, hl⟩ := hv
  refine ⟨?_, ?_, ?_⟩
  · have hl' : ¬ kMaxPayloadSize < m.payload.length := by omega
    simp [BaseMessage.parseNoSize, BaseMessage.serializeNoSize, List.append_assoc, w8,
      BaseMessage.create, hl', ht]
  · simp [BaseMessage.serializeNoSize, BaseMessage.serialize_length, BaseHeader.size]; omega
  · simp [BaseMessage.serialize, BaseMessage.header, BaseHeader.write, w16, w8]

end LoRaMesher.Codec
