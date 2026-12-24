/-
  LoRaMesher.Codec.Defects
  The properties the firmware does not meet, each as a pair:
  `defect_<name>` exhibits the violation on a concrete input, over the model
  of the C++ as it is at commit 6f8ef0a. `fixed_<name>` states the property
  that must hold, proven over a corrected variant (`...Fixed`). The pair is
  "the Lean test that should pass" once the firmware is fixed.

  Weaker findings (a missing check that no caller of the firmware can
  trigger today) are named `fragile_<name>`.
-/
import LoRaMesher.Codec.Spec

namespace LoRaMesher.Codec

/-! ## Defect 1. A sync beacon with `slot_duration_ms = 0` divides by zero

`SyncBeaconMessage::CreateOriginal` and `SyncBeaconHeader::SetSyncInfo`
refuse a zero slot duration, so no correct node sends one. The receiving
side has no such check: `CreateFromBaseMessage`
(sync_beacon_message.cpp:87-120) accepts any field values,
`IsPlausibleSyncBeacon` (network_service.cpp:3098-3105) looks only at
`max_hops` and `total_slots`, and `PerformTimingSynchronization`
(network_service.cpp:1543-1680) then computes
`nm_superframe_elapsed / slot_duration` at line 1642 with the `uint16_t`
taken from the frame. -/

/-- `LoRaMeshProtocolConfig::kMaxHopsLimit`, protocol_configuration.hpp:198. -/
def kMaxHopsLimit : UInt8 := 16

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::IsPlausibleSyncBeacon
/-- `IsPlausibleSyncBeacon`, network_service.cpp:3098-3105. -/
def isPlausibleSyncBeacon (b : SyncBeaconMsg) : Bool :=
  if kMaxHopsLimit < b.maxHops then false
  else b.totalSlots == 0 || b.maxHops.toNat + 1 ≤ b.totalSlots.toNat

/-- network_service.cpp:1639-1642:
`static_cast<uint16_t>(nm_superframe_elapsed / slot_duration)`. `none` is
the integer division by zero: undefined behaviour in C++, an
`IntegerDivideByZero` exception and reboot on the Xtensa ESP32 targets, a
SIGFPE on the host build, the value 0xFFFFFFFF on RISC-V. -/
def nmCurrentSlot (elapsedMs : UInt32) (slotDurationMs : UInt16) : Option UInt16 :=
  if slotDurationMs = 0 then none
  else some (elapsedMs / slotDurationMs.toUInt32).toUInt16

/-- The state of the receiving node that this path reads. -/
structure NodeTiming where
  /-- `number_of_slots_per_superframe_`. -/
  ownSlots : UInt8
  /-- `superframe_service_->GetSlotDuration()`. It is never 0:
  `SuperframeService::UpdateSuperframeConfig` ignores a zero duration
  (superframe_service.cpp:287-289) and the default is 1000. -/
  ownSlotDurationMs : UInt32
  /-- The node is synchronized and the measured drift is below
  `guard_time_ms / 2` (network_service.cpp:1594-1614). -/
  driftSmall : Bool
  /-- `corrected_reception_timestamp - estimated_nm_time`, line 1639. -/
  elapsedMs : UInt32

/-- What happens to one received frame on the sync path. -/
inductive BeaconOutcome where
  /-- The receive entry point or the beacon parser rejected the frame. -/
  | rejected
  /-- Valid frame of another type. -/
  | notABeacon
  /-- Dropped by the plausibility check (network_service.cpp:3158-3164). -/
  | discarded
  /-- Small drift and unchanged configuration: no resync (lines 1606-1620). -/
  | resyncSkipped
  /-- Resynchronized. The node believes the manager is in this slot. -/
  | resynced (nmSlot : UInt16)
  /-- Line 1642 executed with a zero divisor. -/
  | divisionByZero
  deriving DecidableEq, Repr

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ProcessSyncBeacon
/-- The path of one frame: `RadioLibRadio::HandleInterrupt`,
`NetworkService::ProcessReceivedMessage`, `ProcessSyncBeacon`
(network_service.cpp:3108-3428) and `PerformTimingSynchronization`
(1543-1680), reduced to the decisions that depend on the frame. The
plausibility check is a parameter so that the corrected one can be plugged
in.

Not modelled, because they do not depend on the beacon fields that matter
here and an attacker controls them: the node is not the network manager,
the beacon is not within half a superframe of the previous one (line
3167-3172), and the network id of the beacon is 0, or equal to the node's,
or the node is in DISCOVERY, FAULT_RECOVERY or NM_ELECTION (lines
3177-3190). The trigger frame below uses network id 0, which passes the
foreign-network guard in every state. -/
def processSyncBeaconTiming (plausible : SyncBeaconMsg → Bool) (n : NodeTiming)
    (frame : Bytes) : BeaconOutcome :=
  match receive frame with
  | none => .rejected
  | some b =>
    if b.type != MsgType.syncBeacon then .notABeacon
    else
      match SyncBeaconMsg.fromBase b with
      | none => .rejected
      | some sb =>
        if !plausible sb then .discarded
        else if n.driftSmall && (sb.totalSlots == n.ownSlots &&
            sb.slotDurationMs.toUInt32 == n.ownSlotDurationMs) then .resyncSkipped
        else
          match nmCurrentSlot n.elapsedMs sb.slotDurationMs with
          | none => .divisionByZero
          | some s => .resynced s

/-- The trigger: 20 bytes. dest 0xFFFF, src 0x0002, type 0x46, size 14,
network_id 0, total_slots 20, slot_duration_ms 0, network_manager 0x0002,
hop_count 0, propagation_delay 0, max_hops 1, node_count 1. -/
def zeroSlotBeaconFrame : Bytes :=
  [0xFF, 0xFF, 0x02, 0x00, 0x46, 0x0E,
   0x00, 0x00, 0x14, 0x00, 0x00, 0x02, 0x00, 0x00,
   0x00, 0x00, 0x00, 0x00, 0x01, 0x01]

/-- The beacon the firmware reads from the trigger frame. -/
def zeroSlotBeacon : SyncBeaconMsg :=
  ⟨0xFFFF, 0x0002, 0, 20, 0, 0x0002, 0, 0, 1, 1⟩

theorem zeroSlotBeaconFrame_decodes :
    (receive zeroSlotBeaconFrame).bind decode = some (.syncBeacon zeroSlotBeacon) := by
  decide

/-- The parser hands the handler a beacon that no sender-side constructor
would build. -/
theorem defect_sync_beacon_parser_accepts_zero_slot_duration :
    (receive zeroSlotBeaconFrame).bind decode = some (.syncBeacon zeroSlotBeacon) ∧
      ¬ zeroSlotBeacon.Valid ∧ isPlausibleSyncBeacon zeroSlotBeacon = true ∧
      SyncBeaconMsg.createOriginal 0xFFFF 2 0 20 0 2 0 1 1 = none := by
  decide

/-- DEFECT. One 20-byte frame makes every receiving node (in any state but
network manager, whatever its own slot count, drift and clock) execute the
division by zero of network_service.cpp:1642. -/
theorem defect_sync_beacon_zero_slot_duration (n : NodeTiming)
    (h : n.ownSlotDurationMs ≠ 0) :
    processSyncBeaconTiming isPlausibleSyncBeacon n zeroSlotBeaconFrame
      = .divisionByZero := by
  have hr : receive zeroSlotBeaconFrame = some zeroSlotBeacon.toBase := by decide
  have hf : SyncBeaconMsg.fromBase zeroSlotBeacon.toBase = some zeroSlotBeacon :=
    SyncBeaconMsg.fromBase_toBase _
  have ht : (zeroSlotBeacon.toBase.type != MsgType.syncBeacon) = false := by decide
  have hp : isPlausibleSyncBeacon zeroSlotBeacon = true := by decide
  have hne : (zeroSlotBeacon.slotDurationMs.toUInt32 == n.ownSlotDurationMs) = false := by
    have : zeroSlotBeacon.slotDurationMs.toUInt32 = 0 := by decide
    rw [this]
    simp only [beq_eq_false_iff_ne, ne_eq]
    exact fun e => h e.symm
  have hd : nmCurrentSlot n.elapsedMs zeroSlotBeacon.slotDurationMs = none := by
    have : zeroSlotBeacon.slotDurationMs = 0 := by decide
    simp [nmCurrentSlot, this]
  simp [processSyncBeaconTiming, hr, hf, ht, hp, hne, hd]

/-- The defect is not tied to that one frame: any beacon that parses with a
zero slot duration and passes the plausibility check ends in the
division. -/
theorem defect_sync_beacon_zero_slot_duration_general (n : NodeTiming)
    (h : n.ownSlotDurationMs ≠ 0) (sb : SyncBeaconMsg)
    (hz : sb.slotDurationMs = 0) (hp : isPlausibleSyncBeacon sb = true) :
    processSyncBeaconTiming isPlausibleSyncBeacon n sb.serialize = .divisionByZero := by
  have hr : receive sb.serialize = some sb.toBase := by
    rw [receive_eq_parse, SyncBeaconMsg.serialize_eq,
      BaseMessage.parse_serialize' _ (SyncBeaconMsg.toBase_valid sb)]
  have hf := SyncBeaconMsg.fromBase_toBase sb
  have ht : (sb.toBase.type != MsgType.syncBeacon) = false := by
    rw [SyncBeaconMsg.toBase_eq]
    exact (by decide : (MsgType.syncBeacon != MsgType.syncBeacon) = false)
  have hne : (sb.slotDurationMs.toUInt32 == n.ownSlotDurationMs) = false := by
    rw [hz]
    have : (0 : UInt16).toUInt32 = 0 := by decide
    rw [this]
    simp only [beq_eq_false_iff_ne, ne_eq]
    exact fun e => h e.symm
  have hd : nmCurrentSlot n.elapsedMs sb.slotDurationMs = none := by
    simp [nmCurrentSlot, hz]
  simp [processSyncBeaconTiming, hr, hf, ht, hp, hne, hd]

/-- The correction: the plausibility check also discards a beacon whose slot
duration is zero. (One line in `IsPlausibleSyncBeacon`.) -/
def isPlausibleSyncBeaconFixed (b : SyncBeaconMsg) : Bool :=
  isPlausibleSyncBeacon b && b.slotDurationMs != 0

/-- FIXED. With the corrected check, no byte string at all, for no node
state, reaches the division with a zero divisor. -/
theorem fixed_sync_beacon_zero_slot_duration (n : NodeTiming) (frame : Bytes) :
    processSyncBeaconTiming isPlausibleSyncBeaconFixed n frame ≠ .divisionByZero := by
  unfold processSyncBeaconTiming
  split
  · simp
  · split
    · simp
    · split
      · simp
      · rename_i sb _
        by_cases hp : isPlausibleSyncBeaconFixed sb = true
        · have hz : sb.slotDurationMs ≠ 0 := by
            simp only [isPlausibleSyncBeaconFixed, Bool.and_eq_true, bne_iff_ne, ne_eq] at hp
            exact hp.2
          simp only [hp, Bool.not_true, Bool.false_eq_true, ↓reduceIte]
          split
          · simp
          · simp [nmCurrentSlot, hz]
        · simp [hp]

/-- The correction drops the trigger frame. -/
theorem fixed_sync_beacon_trigger_discarded (n : NodeTiming) :
    processSyncBeaconTiming isPlausibleSyncBeaconFixed n zeroSlotBeaconFrame
      = .discarded := by
  have hr : receive zeroSlotBeaconFrame = some zeroSlotBeacon.toBase := by decide
  have hf : SyncBeaconMsg.fromBase zeroSlotBeacon.toBase = some zeroSlotBeacon :=
    SyncBeaconMsg.fromBase_toBase _
  have ht : (zeroSlotBeacon.toBase.type != MsgType.syncBeacon) = false := by decide
  have hp : isPlausibleSyncBeaconFixed zeroSlotBeacon = false := by decide
  simp [processSyncBeaconTiming, hr, hf, ht, hp]

/-- The correction rejects no beacon that a correct node can send: on valid
beacons the two checks agree, so the outcome of every valid beacon is
unchanged. -/
theorem fixed_sync_beacon_keeps_valid (b : SyncBeaconMsg) (hv : b.Valid) :
    isPlausibleSyncBeaconFixed b = isPlausibleSyncBeacon b := by
  have : (b.slotDurationMs != 0) = true := by simpa using hv.2
  simp [isPlausibleSyncBeaconFixed, this]

/-! ## Defect 2. `SendBroadcast` has no MTU check

`NetworkService::SendData` refuses a payload whose frame exceeds
`max_packet_size` (network_service.cpp:2443-2456) and explains why: "a
larger packet could never be transmitted and would otherwise be re-queued
every superframe forever". `ReliableMessaging::SendGroup` and the reliable
sends have the same check (reliable_messaging.cpp:171-176, 471, 531).
`NetworkService::SendBroadcast` (network_service.cpp:2630-2669) has none: the
only bound is the 251 bytes of `BroadcastMessage::Create`. -/

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::SendBroadcast
/-- The size-relevant part of `NetworkService::SendBroadcast`,
network_service.cpp:2630-2669: `BroadcastMessage::Create` then
`EnqueueForTransmission` of `ToBaseMessage()`. `none` is an error result. -/
def sendBroadcast (src : UInt16) (ttl seq : UInt8) (data : Bytes) : Option BaseMessage :=
  if kMaxPayloadSize - 4 < data.length then none
  else some (BroadcastMsg.toBase ⟨src, ttl, seq, data⟩)

/-- `kRxProcessingMarginMs`, slot_tx_budget.hpp:16. -/
def kRxProcessingMarginMs : Nat := 20

/-- What `TrySendGuardedMessage` reads from the node. -/
structure TxEnv where
  /-- `hardware_->getTimeOnAir(uint8_t length)`, the cached airtime table
  (radiolib_radio.cpp:359-363). -/
  toa : UInt8 → UInt32
  /-- `superframe_service_->GetSlotDuration()`. -/
  slotMs : UInt32
  /-- `config_.getGuardTime()`. -/
  guardMs : UInt32

-- mirrors: src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::CanFitInSlot
/-- `LoRaMeshProtocol::CanFitInSlot`, lora_mesh_protocol.cpp:1392-1423, with
`FitsInSlot` (slot_tx_budget.hpp:34-39, 64-bit sum, no wrap). -/
def canFitInSlot (env : TxEnv) (messageSize : UInt8) (timeInSlotMs delayMs : UInt32) : Bool :=
  if env.slotMs < env.toa messageSize then false
  else timeInSlotMs.toNat + delayMs.toNat + (env.toa messageSize).toNat +
    kRxProcessingMarginMs ≤ env.slotMs.toNat

/-- Result of one TX slot. -/
inductive TxOutcome where
  | idle
  | requeued
  | sent (frame : Bytes)
  /-- `radio_->Send` refused the frame: longer than 255 bytes
  (RadioLib returns RADIOLIB_ERR_PACKET_TOO_LONG). The message is gone. -/
  | radioError
  deriving DecidableEq, Repr

-- mirrors: src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::TrySendGuardedMessage
/-- `LoRaMeshProtocol::TrySendGuardedMessage`,
lora_mesh_protocol.cpp:1425-1448, on the TX queue. The size handed to
`CanFitInSlot` is `static_cast<uint8_t>(message->GetTotalSize())`
(line 1432). A message that does not fit goes back to the END of the queue
(`AddMessageToQueue` is `push_back`, message_queue_service.cpp:50) and
nothing ever expires it. -/
def trySendGuarded (env : TxEnv) (timeInSlotMs : UInt32) (queue : List BaseMessage) :
    List BaseMessage × TxOutcome :=
  match queue with
  | [] => ([], .idle)
  | m :: rest =>
    if canFitInSlot env (UInt8.ofNat m.serialize.length) timeInSlotMs env.guardMs then
      if kLoRaMaxFrame < m.serialize.length then (rest, .radioError)
      else (rest, .sent m.serialize)
    else (rest ++ [m], .requeued)

/-- The queue after a sequence of TX slots (one entry per slot: the time in
the slot at which the send is attempted). -/
def runTxSlots (env : TxEnv) : List UInt32 → List BaseMessage → List BaseMessage
  | [], q => q
  | t :: ts, q => runTxSlots env ts (trySendGuarded env t q).1

/-- A frame whose airtime plus guard plus margin exceeds the slot never
fits, at whatever moment of the slot the send is attempted. -/
theorem never_fits (env : TxEnv) (size : UInt8)
    (h : env.slotMs.toNat < env.guardMs.toNat + (env.toa size).toNat + kRxProcessingMarginMs)
    (t : UInt32) : canFitInSlot env size t env.guardMs = false := by
  unfold canFitInSlot
  split
  · rfl
  · simp only [decide_eq_false_iff_not]; omega

/-- DEFECT, part 1. `SendBroadcast` accepts (returns success for) a payload
of 245 bytes whatever `max_packet_size` is. The frame is 255 bytes, five
times the 51-byte MTU of SF10 to SF12. -/
theorem defect_broadcast_accepts_over_mtu (src : UInt16) (ttl seq : UInt8) (data : Bytes)
    (h : data.length = 245) :
    ∃ b, sendBroadcast src ttl seq data = some b ∧ b.serialize.length = 255 := by
  refine ⟨BroadcastMsg.toBase ⟨src, ttl, seq, data⟩, ?_, ?_⟩
  · simp [sendBroadcast, kMaxPayloadSize, h]
  · rw [← BroadcastMsg.serialize_eq, BroadcastMsg.serialize_length]
    show 10 + data.length = 255
    omega

/-- DEFECT, part 2. A queued message that cannot fit its slot is never sent
and never dropped: after any number of TX slots it is still the content of
the queue. Each slot in which it is at the head is wasted. -/
theorem defect_broadcast_oversize_never_leaves_queue (env : TxEnv) (m : BaseMessage)
    (h : env.slotMs.toNat < env.guardMs.toNat +
      (env.toa (UInt8.ofNat m.serialize.length)).toNat + kRxProcessingMarginMs)
    (slots : List UInt32) : runTxSlots env slots [m] = [m] := by
  induction slots with
  | nil => rfl
  | cons t ts ih =>
    have hf := never_fits env _ h t
    simp only [runTxSlots, trySendGuarded, hf, Bool.false_eq_true, ↓reduceIte,
      List.nil_append]
    exact ih

/-- An instance with the numbers of SF12 / BW 125 kHz / CR 4/5 / preamble 8
(airtimes from the Semtech formula, computed by hand, not taken from the
firmware's table): the 51-byte MTU frame lasts 2466 ms, the slot is
`roundup50(2466 + 50 + 50) = 2600` ms, and a frame of 56 to 60 bytes lasts
2630 ms. -/
def sf12Env : TxEnv :=
  { toa := fun n => if n ≤ 51 then 2466 else 2630, slotMs := 2600, guardMs := 50 }

/-- With those numbers a broadcast of 46 user bytes (56-byte frame) is
accepted by `SendBroadcast` and then stays in the TX queue for ever.
`SendData` refuses the same payload (41 bytes is its limit at this MTU). -/
theorem defect_broadcast_sf12_example (src : UInt16) (ttl seq : UInt8) (data : Bytes)
    (h : data.length = 46) (slots : List UInt32) :
    ∃ b, sendBroadcast src ttl seq data = some b ∧ runTxSlots sf12Env slots [b] = [b] := by
  have hlen : (BroadcastMsg.toBase ⟨src, ttl, seq, data⟩).serialize.length = 56 := by
    rw [← BroadcastMsg.serialize_eq, BroadcastMsg.serialize_length]
    show 10 + data.length = 56
    omega
  refine ⟨BroadcastMsg.toBase ⟨src, ttl, seq, data⟩, ?_, ?_⟩
  · simp [sendBroadcast, kMaxPayloadSize, h]
  · apply defect_broadcast_oversize_never_leaves_queue
    rw [hlen]
    decide

/-- DEFECT, part 3. Above 245 payload bytes the frame is longer than 255
bytes and the size given to the airtime check wraps: for the maximum that
`SendBroadcast` accepts (251 bytes, frame of 261) the check is done for a
5-byte frame. The check passes, the radio refuses the frame, and the
message that `SendBroadcast` reported as accepted is lost. -/
theorem defect_broadcast_frame_size_wraps (env : TxEnv) (src : UInt16) (ttl seq : UInt8)
    (data : Bytes) (h : data.length = 251) (t : UInt32)
    (hfit : canFitInSlot env 5 t env.guardMs = true) :
    ∃ b, sendBroadcast src ttl seq data = some b ∧ b.serialize.length = 261 ∧
      trySendGuarded env t [b] = ([], .radioError) := by
  have hlen : (BroadcastMsg.toBase ⟨src, ttl, seq, data⟩).serialize.length = 261 := by
    rw [← BroadcastMsg.serialize_eq, BroadcastMsg.serialize_length]
    show 10 + data.length = 261
    omega
  refine ⟨BroadcastMsg.toBase ⟨src, ttl, seq, data⟩, ?_, hlen, ?_⟩
  · simp [sendBroadcast, kMaxPayloadSize, h]
  · have h5 : UInt8.ofNat 261 = 5 := by decide
    simp [trySendGuarded, hlen, h5, hfit, kLoRaMaxFrame]

/-- The correction: the check of `SendData`, applied to broadcasts.
`maxPacketSize` is `config_.max_packet_size` (a `uint8_t`, at most 255). -/
def sendBroadcastFixed (maxPacketSize : UInt8) (src : UInt16) (ttl seq : UInt8)
    (data : Bytes) : Option BaseMessage :=
  if maxPacketSize.toNat < data.length + 10 then none
  else sendBroadcast src ttl seq data

/-- FIXED. Every broadcast that is accepted has a frame within
`max_packet_size`, hence within 255 bytes, and its size does not wrap in the
airtime check. -/
theorem fixed_broadcast_within_mtu (mps : UInt8) (src : UInt16) (ttl seq : UInt8)
    (data : Bytes) (b : BaseMessage) (h : sendBroadcastFixed mps src ttl seq data = some b) :
    b.serialize.length ≤ mps.toNat ∧ b.serialize.length ≤ kLoRaMaxFrame ∧
      (UInt8.ofNat b.serialize.length).toNat = b.serialize.length := by
  unfold sendBroadcastFixed at h
  split at h
  · simp at h
  · rename_i hle
    unfold sendBroadcast at h
    split at h
    · simp at h
    · simp only [Option.some.injEq] at h
      subst h
      have hlen : (BroadcastMsg.toBase ⟨src, ttl, seq, data⟩).serialize.length
          = 10 + data.length := by
        rw [← BroadcastMsg.serialize_eq, BroadcastMsg.serialize_length]
      have := mps.toNat_lt
      rw [hlen]
      refine ⟨by omega, by unfold kLoRaMaxFrame; omega, ?_⟩
      simp; omega

/-- FIXED, continued. When the slot is sized for a frame of
`max_packet_size` (the design rule of `CalculateMinSlotDuration`,
network_service.cpp:1762-1776) and airtime grows with the frame length, an
accepted broadcast is sent in the first TX slot attempted at its start. -/
theorem fixed_broadcast_is_sent (env : TxEnv) (mps : UInt8) (src : UInt16) (ttl seq : UInt8)
    (data : Bytes) (b : BaseMessage) (h : sendBroadcastFixed mps src ttl seq data = some b)
    (hmono : ∀ a c : UInt8, a ≤ c → env.toa a ≤ env.toa c)
    (hslot : env.guardMs.toNat + (env.toa mps).toNat + kRxProcessingMarginMs ≤ env.slotMs.toNat) :
    trySendGuarded env 0 [b] = ([], .sent b.serialize) := by
  obtain ⟨h1, h2, h3⟩ := fixed_broadcast_within_mtu mps src ttl seq data b h
  have hle : UInt8.ofNat b.serialize.length ≤ mps := by
    rw [UInt8.le_iff_toNat_le, h3]; exact h1
  have htoa := hmono _ _ hle
  rw [UInt32.le_iff_toNat_le] at htoa
  have hfit : canFitInSlot env (UInt8.ofNat b.serialize.length) 0 env.guardMs = true := by
    unfold canFitInSlot
    have hlt : ¬ env.slotMs < env.toa (UInt8.ofNat b.serialize.length) := by
      rw [UInt32.lt_iff_toNat_lt]; omega
    simp only [hlt, ↓reduceIte, decide_eq_true_eq]
    have : (0 : UInt32).toNat = 0 := rfl
    omega
  have hnot : ¬ kLoRaMaxFrame < b.serialize.length := by omega
  simp [trySendGuarded, hfit, hnot]

/-! ## Defect 3 (low). A DATA_GROUP frame with a non-group destination is accepted -/

/-- `GroupMessage::Create`, group_message.cpp:24-43. -/
def GroupMsg.create (group src : UInt16) (ttl flags seq : UInt8) (payload : Bytes) :
    Option GroupMsg :=
  if isGroupAddress group then
    if kMaxPayloadSize - 5 < payload.length then none
    else some ⟨group, src, ttl, flags, seq, payload⟩
  else none

/-- The trigger: 11 bytes. dest 0x0005 (a unicast address), src 0x0002, type
0x14, size 5, next_hop 0xFFFF, ttl 10, flags 0, seq 7. -/
def nonGroupFrame : Bytes :=
  [0x05, 0x00, 0x02, 0x00, 0x14, 0x05, 0xFF, 0xFF, 0x0A, 0x00, 0x07]

/-- DEFECT (low). The receive path returns a group message whose group is
the unicast address 0x0005. `GroupMessage::Create` refuses to build that
message. The handler (reliable_messaging.cpp:209-272) then floods it: no node
is a member (`JoinGroup` only admits group addresses), every node relays
while the TTL lasts. The consequence is wasted airtime, bounded by the TTL
and the duplicate cache. No wrong delivery, no memory error. -/
theorem defect_group_parser_accepts_non_group_address :
    (receive nonGroupFrame).bind decode = some (.group ⟨0x0005, 0x0002, 10, 0, 7, []⟩) ∧
      isGroupAddress 0x0005 = false ∧
      GroupMsg.create 0x0005 0x0002 10 0 7 [] = none := by
  decide

/-- The correction: the parser applies the check of `Create`. -/
def GroupMsg.fromBaseFixed (b : BaseMessage) : Option GroupMsg :=
  if isGroupAddress b.dest then GroupMsg.fromBase b else none

/-- FIXED. Every group message the corrected parser returns is one that
`Create` could have built, and every valid group message still round
trips. -/
theorem fixed_group_parser_address {b : BaseMessage} {m : GroupMsg} (hb : b.Valid)
    (h : GroupMsg.fromBaseFixed b = some m) : m.Valid := by
  unfold GroupMsg.fromBaseFixed at h
  split at h
  · rename_i hg
    have hs := GroupMsg.fromBase_sound h
    exact ⟨by rw [hs.2.1]; exact hg, GroupMsg.fromBase_parsed hb h⟩
  · simp at h

theorem fixed_group_parser_roundtrip {m : GroupMsg} (hv : m.Valid) :
    GroupMsg.fromBaseFixed m.toBase = some m := by
  have hd : m.toBase.dest = m.group := rfl
  simp [GroupMsg.fromBaseFixed, hd, hv.1, GroupMsg.fromBase_toBase]

theorem fixed_group_parser_rejects_trigger :
    (receive nonGroupFrame).bind GroupMsg.fromBaseFixed = none := by decide

/-! ## Fragile assumptions (no caller of the firmware triggers them today) -/

/-- FRAGILE 1. `JoinRequestMessage::Create` does not bound
`additional_info`. With 250 bytes the size byte of the header wraps to 0
(6 + 250 = 256). `ToBaseMessage` would then write 256 bytes into its
255-byte stack buffer (join_request_message.cpp:145-157): an out-of-bounds
write. Every call in the firmware passes an empty vector
(network_service.cpp:1826, 3673), so this needs a library user calling the
public `Create` directly. -/
theorem fragile_join_request_size_wraps (m : JoinRequestMsg) (h : m.info.length = 250) :
    m.declaredSize = 0 ∧ ¬ m.Valid := by
  constructor
  · unfold JoinRequestMsg.declaredSize
    rw [h]; decide
  · unfold JoinRequestMsg.Valid; omega

/-- FRAGILE 2. The same for `JoinResponseMessage::Create` and
`superframe_info`: with 250 bytes the size byte is 3 in place of 259, and
`ToBaseMessage` (which re-parses its own bytes) silently returns a message
with a 3-byte payload. Every call in the firmware passes an empty vector
(network_service.cpp:2229, 3760, 3841). -/
theorem fragile_join_response_size_wraps (m : JoinResponseMsg) (h : m.info.length = 250) :
    m.declaredSize = 3 ∧ ¬ m.Valid := by
  constructor
  · unfold JoinResponseMsg.declaredSize
    rw [h]; decide
  · unfold JoinResponseMsg.Valid; omega

-- mirrors: src/protocols/lora_mesh/services/sync_beacon_service.cpp::SyncBeaconService::SendSyncBeacon
/-- `SyncBeaconService::SendSyncBeacon`, sync_beacon_service.cpp:74:
`static_cast<uint16_t>(superframe_service_->GetSlotDuration())`. The slot
duration is a `uint32_t` in the node and a `uint16_t` on the wire. -/
def beaconSlotDuration (slotDurationMs : UInt32) : UInt16 := slotDurationMs.toUInt16

/-- The hypothesis under which the beacon carries the real slot duration. -/
theorem beacon_slot_duration_exact (d : UInt32) (h : d.toNat < 65536) :
    (beaconSlotDuration d).toUInt32 = d := by
  apply UInt32.toNat_inj.mp
  simp [beaconSlotDuration]
  omega

/-- FRAGILE 3. Without that hypothesis the value is truncated with no
check: 70000 ms is announced as 4464 ms, and 65536 ms becomes 0, which
`CreateOriginal` refuses, so the manager sends no beacon at all. The slot
duration is `ToA(max_packet_size) + guard + 50` rounded up to 50 ms
(network_service.cpp:1762-1776). It exceeds 65.5 s only with radio settings
far from the usual ones (bandwidth of a few kHz at SF12). -/
theorem fragile_beacon_slot_duration_truncates :
    (beaconSlotDuration 70000).toNat = 4464 ∧
      SyncBeaconMsg.createOriginal 0xFFFF 1 1 20 (beaconSlotDuration 65536) 1 0 5 1 = none := by
  decide

end LoRaMesher.Codec
