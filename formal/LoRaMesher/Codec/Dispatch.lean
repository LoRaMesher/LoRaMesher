/-
  LoRaMesher.Codec.Dispatch
  The whole receive path as one function: radio bytes, `BaseMessage`, the
  dispatch on the type byte, the typed message a handler works with.

  C++ mirrored (commit 6f8ef0a):
  `NetworkService::ProcessReceivedMessage`,
  `src/protocols/lora_mesh/services/network_service.cpp:1173-1232`, and the
  first statement of each handler it calls (the `CreateFromBaseMessage`
  call: lines 346, 1865, 2079, 2275, 2591, 2703, 3115/3146, 4109 and
  reliable_messaging.cpp:211, 643).
-/
import LoRaMesher.Codec.Control

namespace LoRaMesher.Codec

/-- A typed message, as a handler sees it. -/
inductive Msg where
  | data (m : DataMsg)
  | broadcast (m : BroadcastMsg)
  | group (m : GroupMsg)
  | routing (m : RoutingMsg)
  | joinRequest (m : JoinRequestMsg)
  | joinResponse (m : JoinResponseMsg)
  | slotRequest (m : SlotRequestMsg)
  | syncBeacon (m : SyncBeaconMsg)
  | nmClaim (m : NMClaimMsg)
  deriving DecidableEq, Repr

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ProcessReceivedMessage (type dispatch)
/-- The `switch` of `ProcessReceivedMessage` followed by the handler's
`CreateFromBaseMessage`. `SLOT_ALLOCATION` has a handler whose body is
commented out (network_service.cpp:2749-2770) and parses nothing. Every
other type, the 44 undefined ones included, falls in `default:` and is
rejected. -/
def decode (b : BaseMessage) : Option Msg :=
  if b.type == MsgType.routeTable then (RoutingMsg.fromBase b).map .routing
  else if b.type == MsgType.joinRequest then (JoinRequestMsg.fromBase b).map .joinRequest
  else if b.type == MsgType.joinResponse then (JoinResponseMsg.fromBase b).map .joinResponse
  else if b.type == MsgType.slotRequest then (SlotRequestMsg.fromBase b).map .slotRequest
  else if b.type == MsgType.syncBeacon then (SyncBeaconMsg.fromBase b).map .syncBeacon
  else if b.type == MsgType.nmClaim then (NMClaimMsg.fromBase b).map .nmClaim
  else if b.type == MsgType.data || b.type == MsgType.dataReliable || b.type == MsgType.ack then
    (DataMsg.fromBase b).map .data
  else if b.type == MsgType.dataBroadcast then (BroadcastMsg.fromBase b).map .broadcast
  else if b.type == MsgType.dataGroup then (GroupMsg.fromBase b).map .group
  else none

/-- The base message that is queued for sending. -/
def Msg.toBase : Msg → BaseMessage
  | .data m => m.toBase
  | .broadcast m => m.toBase
  | .group m => m.toBase
  | .routing m => m.toBase
  | .joinRequest m => m.toBase
  | .joinResponse m => m.toBase
  | .slotRequest m => m.toBase
  | .syncBeacon m => m.toBase
  | .nmClaim m => m.toBase

/-- The messages the sending side can build with the `Create` functions
(plus the size bound of the two join messages, which `Create` does not
check). -/
def Msg.Valid : Msg → Prop
  | .data m => m.Valid
  | .broadcast m => m.Valid
  | .group m => m.Valid
  | .routing m => m.Valid
  | .joinRequest m => m.Valid
  | .joinResponse m => m.Valid
  | .slotRequest _ => True
  | .syncBeacon m => m.Valid
  | .nmClaim _ => True

/-- What the parser guarantees for ANY input. Compared with `Valid`: a group
message need not carry a group address, and a sync beacon need not have a
non-zero slot count and slot duration. -/
def Msg.Parsed : Msg → Prop
  | .data m => m.Valid
  | .broadcast m => m.Valid
  | .group m => m.Parsed
  | .routing m => m.Valid
  | .joinRequest m => m.Valid
  | .joinResponse m => m.Valid
  | .slotRequest _ => True
  | .syncBeacon _ => True
  | .nmClaim _ => True

theorem RoutingMsg.toBase_type (m : RoutingMsg) : m.toBase.type = MsgType.routeTable := by
  unfold RoutingMsg.toBase; split <;> rfl

theorem Msg.toBase_valid {m : Msg} (hv : m.Valid) : m.toBase.Valid := by
  cases m with
  | data m => exact DataMsg.toBase_valid hv
  | broadcast m => exact BroadcastMsg.toBase_valid hv
  | group m => exact GroupMsg.toBase_valid hv.2
  | routing m => exact RoutingMsg.toBase_valid hv
  | joinRequest m => exact JoinRequestMsg.toBase_valid hv
  | joinResponse m => exact JoinResponseMsg.toBase_valid hv
  | slotRequest m => exact SlotRequestMsg.toBase_valid m
  | syncBeacon m => exact SyncBeaconMsg.toBase_valid m
  | nmClaim m => exact NMClaimMsg.toBase_valid m

/-- Round trip over the union of all types: the dispatch sends every valid
message back to its own parser, and the parser returns it. So no valid
message of one type is ever read as a message of another type. -/
theorem decode_toBase {m : Msg} (hv : m.Valid) : decode m.toBase = some m := by
  cases m with
  | data m =>
    have h := DataMsg.fromBase_toBase hv
    have ht := hv.1
    simp only [isDataHeaderType, Bool.or_eq_true, beq_iff_eq] at ht
    have hty : m.toBase.type = m.type := rfl
    rcases ht with (ht | ht) | ht <;>
      simp [decode, Msg.toBase, hty, ht, h, MsgType.data, MsgType.dataReliable, MsgType.ack,
        MsgType.routeTable, MsgType.joinRequest, MsgType.joinResponse, MsgType.slotRequest,
        MsgType.syncBeacon, MsgType.nmClaim] <;>
      simpa [MsgType.data, MsgType.dataReliable, MsgType.ack, ht] using h
  | broadcast m =>
    have h := BroadcastMsg.fromBase_toBase m
    have hty : m.toBase.type = MsgType.dataBroadcast := rfl
    simp [decode, Msg.toBase, hty, h, MsgType.dataBroadcast, MsgType.data,
      MsgType.dataReliable, MsgType.ack, MsgType.routeTable, MsgType.joinRequest,
      MsgType.joinResponse, MsgType.slotRequest, MsgType.syncBeacon, MsgType.nmClaim]
  | group m =>
    have h := GroupMsg.fromBase_toBase m
    have hty : m.toBase.type = MsgType.dataGroup := rfl
    simp [decode, Msg.toBase, hty, h, MsgType.dataGroup, MsgType.dataBroadcast, MsgType.data,
      MsgType.dataReliable, MsgType.ack, MsgType.routeTable, MsgType.joinRequest,
      MsgType.joinResponse, MsgType.slotRequest, MsgType.syncBeacon, MsgType.nmClaim]
  | routing m =>
    have h := RoutingMsg.fromBase_toBase hv
    simp [decode, Msg.toBase, RoutingMsg.toBase_type, h]
  | joinRequest m =>
    have h := JoinRequestMsg.fromBase_toBase m
    have hty : m.toBase.type = MsgType.joinRequest := rfl
    simp [decode, Msg.toBase, hty, h, MsgType.routeTable, MsgType.joinRequest]
  | joinResponse m =>
    have h := JoinResponseMsg.fromBase_toBase hv
    have hty : m.toBase.type = MsgType.joinResponse := by
      rw [JoinResponseMsg.toBase_eq hv]
    simp [decode, Msg.toBase, hty, h, MsgType.routeTable, MsgType.joinRequest,
      MsgType.joinResponse]
  | slotRequest m =>
    have h := SlotRequestMsg.fromBase_toBase m
    have hty : m.toBase.type = MsgType.slotRequest := rfl
    simp [decode, Msg.toBase, hty, h, MsgType.routeTable, MsgType.joinRequest,
      MsgType.joinResponse, MsgType.slotRequest]
  | syncBeacon m =>
    have h := SyncBeaconMsg.fromBase_toBase m
    have hty : m.toBase.type = MsgType.syncBeacon := by rw [SyncBeaconMsg.toBase_eq]
    simp [decode, Msg.toBase, hty, h, MsgType.routeTable, MsgType.joinRequest,
      MsgType.joinResponse, MsgType.slotRequest, MsgType.syncBeacon]
  | nmClaim m =>
    have h := NMClaimMsg.fromBase_toBase m
    have hty : m.toBase.type = MsgType.nmClaim := rfl
    simp [decode, Msg.toBase, hty, h, MsgType.routeTable, MsgType.joinRequest,
      MsgType.joinResponse, MsgType.slotRequest, MsgType.syncBeacon, MsgType.nmClaim]

/-- End to end: the frame of a valid message, received from the radio and
dispatched, gives back the message. -/
theorem wire_roundtrip {m : Msg} (hv : m.Valid) :
    (receive m.toBase.serialize).bind decode = some m := by
  rw [receive_eq_parse, BaseMessage.parse_serialize' _ (Msg.toBase_valid hv)]
  exact decode_toBase hv

/-- Injectivity on the wire, across all types: two valid messages with the
same frame are the same message. -/
theorem wire_inj {a b : Msg} (ha : a.Valid) (hb : b.Valid)
    (h : a.toBase.serialize = b.toBase.serialize) : a = b := by
  have h1 := wire_roundtrip ha
  rw [h, wire_roundtrip hb] at h1
  exact (Option.some.inj h1).symm

/-- Parser safety, end to end. For EVERY byte string the radio can deliver
(any length, any content), the receive path rejects, or it returns a typed
message that satisfies `Parsed`: the sizes are in range, the routing table
has at most 24 entries that all lie inside the frame, the data types are
DataHeader types. No hypothesis on the frame. -/
theorem decode_safe (frame : Bytes) (m : Msg)
    (h : (receive frame).bind decode = some m) : m.Parsed := by
  rw [receive_eq_parse] at h
  simp only [Option.bind_eq_some_iff] at h
  obtain ⟨b, hb, hd⟩ := h
  have hbv := (BaseMessage.parse_sound hb).1
  unfold decode at hd
  repeat' split at hd
  all_goals
    first
    | (simp at hd; done)
    | skip
  all_goals
    simp only [Option.map_eq_some_iff] at hd
    obtain ⟨x, hx, rfl⟩ := hd
  · exact (RoutingMsg.fromBase_sound hx).1
  · exact JoinRequestMsg.fromBase_valid hbv hx
  · exact JoinResponseMsg.fromBase_valid hbv hx
  · trivial
  · trivial
  · trivial
  · exact DataMsg.fromBase_valid hbv hx
  · exact BroadcastMsg.fromBase_valid hbv hx
  · exact GroupMsg.fromBase_parsed hbv hx

/-- With the 255-byte limit of the radio, the user payload of a received
data message is at most 245 bytes. -/
theorem data_payload_le_of_radio (frame : Bytes) (hl : frame.length ≤ kLoRaMaxFrame)
    (b : BaseMessage) (hb : receive frame = some b) (m : DataMsg)
    (hm : DataMsg.fromBase b = some m) : m.payload.length ≤ 245 := by
  rw [receive_eq_parse] at hb
  have h1 := BaseMessage.parse_payload_le hb hl
  rw [← (DataMsg.fromBase_sound hm).1] at h1
  simp [DataMsg.toBase, DataMsg.fields] at h1
  omega

end LoRaMesher.Codec
