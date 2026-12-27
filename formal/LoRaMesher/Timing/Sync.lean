/-
  LoRaMesher.Timing.Sync
  Sync beacon timing: what the sender writes, what the receiver computes, and
  how the receiver moves its superframe.

  C++: `sync_beacon_service.cpp`, `sync_beacon_message.cpp`,
  `sync_beacon_header.cpp`, `NetworkService::ProcessSyncBeacon` and
  `NetworkService::PerformTimingSynchronization` (`network_service.cpp`),
  `SuperframeService::SynchronizeWith` (`superframe_service.cpp`).
-/
import LoRaMesher.Timing.SuperframeWrap

namespace LoRaMesher.Timing

/-- The timing fields of a received sync beacon
  (`sync_beacon_header.hpp:203-210`): `total_slots_` (uint8),
  `slot_duration_ms_` (uint16), `hop_count_` (uint8),
  `propagation_delay_ms_` (uint32), `max_hops_` (uint8).
  `SyncBeaconMessage::CreateFromBaseMessage` (`sync_beacon_message.cpp:89-121`)
  accepts every value of every field. -/
structure Beacon where
  totalSlots : UInt8
  slotDur : UInt16
  hop : UInt8
  prop : UInt32
  maxHops : UInt8
  deriving DecidableEq, Repr

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::IsPlausibleSyncBeacon
/-- `network_service.cpp:3098-3105`, `IsPlausibleSyncBeacon`
  (`kMaxHopsLimit` is 16, `protocol_configuration.hpp:198`). -/
def isPlausible (b : Beacon) : Bool :=
  if b.maxHops > 16 then false
  else b.totalSlots == 0 || decide (b.maxHops.toNat + 1 ≤ b.totalSlots.toNat)

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ProcessSyncBeacon
/-- `network_service.cpp:3166-3172`, the "one beacon per superframe" limiter of
  `ProcessSyncBeacon`: true means the beacon is ignored.
  `current_time < last_sync_beacon_received_ + GetSuperframeDuration() / 2 &&
   last_sync_beacon_received_ != 0`. -/
def beaconTooSoon (now last sfDur : UInt32) : Bool :=
  decide (now < last + sfDur / 2) && last != 0

-- mirrors: src/protocols/lora_mesh/services/sync_beacon_service.cpp::SyncBeaconService::SetSyncBeaconPreSendCallback
/-- `sync_beacon_service.cpp:24-44`, the pre-send callback: the delay field is
  `GetTimeSinceSuperframeStart() + 1`, written right before transmission. -/
def delayField (sender : Sf) (txTime : UInt32) : UInt32 :=
  timeSinceStart sender txTime + 1

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::PerformTimingSynchronization
/-- `network_service.cpp:1561-1565`: `estimated_nm_time =
  reception_timestamp - propagation_delay - time_on_air`. -/
def estimatedStart (rx prop toa : UInt32) : UInt32 := rx - prop - toa

-- mirrors: src/protocols/lora_mesh/services/superframe_service.cpp::SuperframeService::UpdateSuperframeConfig
/-- `superframe_service.cpp:276-304`, `UpdateSuperframeConfig` with
  `update_superframe = false`. Returns the state and whether it succeeded. -/
def updateConfig (s : Sf) (total : UInt16) (dur : UInt32) : Sf × Bool :=
  if total = 0 then (s, false)
  else ({ s with total := total, dur := if dur ≠ 0 then dur else s.dur }, true)

-- mirrors: src/protocols/lora_mesh/services/superframe_service.cpp::SuperframeService::SynchronizeWith
/-- `superframe_service.cpp:468-582`, `SynchronizeWith` (no synchronisation
  already in progress). Returns the state and whether it succeeded. -/
def synchronizeWith (s : Sf) (ext : UInt32) (slot : UInt16) (now : UInt32) : Sf × Bool :=
  if slot ≥ s.total then (s, false)
  else
    let last' : UInt16 := if slot > 0 then slot - 1 else 0
    let elapsed := slot.toUInt32 * s.dur
    if elapsed > ext then ({ s with start := ext, last := last' }, true)
    else if ext > now + s.dur * s.total.toUInt32 then
      ({ s with start := now, last := last' }, true)
    else ({ s with start := ext, last := last' }, true)

/-- `static_cast<int32_t>(x)` read as an integer. -/
def asInt32 (x : UInt32) : Int := if x.toNat < 2 ^ 31 then x.toNat else (x.toNat : Int) - 2 ^ 32

/-- Result of `PerformTimingSynchronization`. `crash` stands for C++ undefined
  behaviour (integer division by zero, a CPU exception on the ESP32). -/
inductive SyncResult where
  | crash
  | skipped (offset : Int)
  | resynced (s : Sf) (ok : Bool)
  deriving DecidableEq, Repr

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::PerformTimingSynchronization
/-- The part of `PerformTimingSynchronization` after the drift check
  (`network_service.cpp:1624-1679`): stop, update the configuration, compute
  the manager's slot, `SynchronizeWith`, start again. -/
def resync (s : Sf) (b : Beacon) (rx toa now : UInt32) : SyncResult :=
  let est := estimatedStart rx b.prop toa
  let s1 := (updateConfig s b.totalSlots.toUInt16 b.slotDur.toUInt32).1
  -- network_service.cpp:1638-1641: `nm_superframe_elapsed / slot_duration`
  if b.slotDur = 0 then .crash
  else
    let slot := ((rx - est) / b.slotDur.toUInt32).toUInt16
    let r := synchronizeWith s1 est slot now
    if r.2 then .resynced { r.1 with updateStart := false } true
    else
      -- StartSuperframe (superframe_service.cpp:66-83)
      .resynced (if s1.updateStart then { s1 with start := now, last := 0xFFFF } else s1) false

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::PerformTimingSynchronization
/-- `network_service.cpp:1543-1679`, `PerformTimingSynchronization`.
  `synced` is `IsSynchronized()`, `nSlots` is `number_of_slots_per_superframe_`,
  `guard` is `config_.guard_time_ms`, `rx` the reception timestamp, `toa` the
  time on air the receiver computes for the beacon, `now` the clock. -/
def performSync (s : Sf) (synced : Bool) (nSlots : UInt8) (guard : UInt32)
    (b : Beacon) (rx toa now : UInt32) : SyncResult :=
  let est := estimatedStart rx b.prop toa
  let unchanged := b.totalSlots == nSlots && b.slotDur.toUInt32 == s.dur
  if synced then
    let drift := wrapToPeriod (asInt32 (est - (now - timeSinceStart s now))) (sfDuration s).toNat
    if unchanged && decide (drift.natAbs < (guard / 2).toNat) then .skipped drift
    else resync s b rx toa now
  else resync s b rx toa now

-- mirrors: src/protocols/lora_mesh/services/sync_beacon_service.cpp::SyncBeaconService::ShouldForwardSyncBeacon
/-- `sync_beacon_service.cpp:156-177`, `ShouldForwardSyncBeacon` (normal
  operation). -/
def shouldForward (b : Beacon) : Bool := decide (b.hop < b.maxHops)

-- mirrors: src/protocols/lora_mesh/services/sync_beacon_service.cpp::SyncBeaconService::ForwardSyncBeacon
-- mirrors: src/types/messages/loramesher/sync_beacon_header.cpp::SyncBeaconHeader::CreateForwardedBeacon
-- mirrors: src/types/messages/loramesher/sync_beacon_message.cpp::SyncBeaconMessage::CreateForwarded
-- mirrors: src/types/messages/loramesher/sync_beacon_message.cpp::SyncBeaconMessage::CreateForwardedBeacon
/-- `sync_beacon_header.cpp:76-87`, `CreateForwardedBeacon`: `hop_count_ + 1`
  stored in a uint8, `propagation_delay_ms_ + processing_delay` in a uint32. -/
def forwarded (b : Beacon) (processingDelay : UInt32) : Beacon :=
  { b with hop := b.hop + 1, prop := b.prop + processingDelay }

/-! ## Properties that hold -/

/-- The receiver's estimate of the sender's superframe start. The sender
  transmits at `t`, its superframe started at `S` (no clock wrap between the
  two on the sender, see `defect_sender_delay_after_wrap`), the frame lasts
  `toa`, the receiver timestamps it `lat` ms after its end and uses the same
  `toa`. Then the estimate is `S + lat - 1`: the error is the reception latency
  minus the 1 ms the sender adds. Holds for all 32-bit values, wrap included. -/
theorem sync_estimate_error (sender : Sf) (t toa lat : UInt32)
    (hs : ¬ t < sender.start) :
    estimatedStart (t + toa + lat) (delayField sender t) toa = sender.start + lat - 1 := by
  unfold estimatedStart delayField timeSinceStart
  simp only [hs, ↓reduceIte]
  grind

/-- When `SynchronizeWith` neither rejects the slot nor takes its "too far in
  the future" fallback, the superframe start becomes the estimate. -/
theorem synchronizeWith_applies (s : Sf) (ext : UInt32) (slot : UInt16) (now : UInt32)
    (h1 : ¬ slot ≥ s.total) (h2 : ¬ ext > now + s.dur * s.total.toUInt32) :
    (synchronizeWith s ext slot now).1.start = ext ∧ (synchronizeWith s ext slot now).2 = true := by
  unfold synchronizeWith
  simp only [h1, h2, ↓reduceIte]
  split <;> simp

/-- Applying the same beacon twice (same estimate, same clock reading) gives
  the same state as applying it once. -/
theorem synchronizeWith_idempotent (s : Sf) (ext : UInt32) (slot : UInt16) (now : UInt32) :
    synchronizeWith (synchronizeWith s ext slot now).1 ext slot now
      = synchronizeWith s ext slot now := by
  unfold synchronizeWith
  by_cases h1 : slot ≥ s.total
  · simp [h1]
  · by_cases h2 : slot.toUInt32 * s.dur > ext
    · simp [h1, h2]
    · by_cases h3 : ext > now + s.dur * s.total.toUInt32
      · simp [h1, h2, h3]
      · simp [h1, h2, h3]

/-- The resync is skipped only when the configuration is unchanged and the
  offset to the beacon's schedule is below half the guard time. -/
theorem skip_only_when_offset_small (s : Sf) (synced : Bool) (nSlots : UInt8) (guard : UInt32)
    (b : Beacon) (rx toa now : UInt32) (d : Int)
    (h : performSync s synced nSlots guard b rx toa now = .skipped d) :
    d.natAbs < (guard / 2).toNat ∧ b.slotDur.toUInt32 = s.dur := by
  unfold performSync at h
  have hr : ∀ x, resync s b rx toa now ≠ .skipped x := by
    intro x; unfold resync; simp only; split
    · simp
    · split <;> simp
  cases synced
  · simp only [Bool.false_eq_true, ↓reduceIte] at h; exact absurd h (hr d)
  · simp only [↓reduceIte] at h
    split at h
    · rename_i hc
      simp only [Bool.and_eq_true, decide_eq_true_eq, beq_iff_eq] at hc
      injection h with h; subst h
      exact ⟨hc.2, hc.1.2⟩
    · exact absurd h (hr d)

/-- A plausible beacon that is forwarded keeps a hop count that fits: the
  uint8 addition `hop_count_ + 1` cannot wrap, and the result is at most 16. -/
theorem forwarded_hop_no_wrap (b : Beacon) (d : UInt32)
    (hp : isPlausible b = true) (hf : shouldForward b = true) :
    (forwarded b d).hop.toNat = b.hop.toNat + 1 ∧ (forwarded b d).hop.toNat ≤ 16 := by
  unfold isPlausible at hp
  unfold shouldForward at hf
  have hm : ¬ b.maxHops > 16 := by intro h; simp [h] at hp
  rw [gt_iff_lt, UInt8.lt_iff_toNat_lt] at hm
  rw [decide_eq_true_iff, UInt8.lt_iff_toNat_lt] at hf
  have h16 : (16 : UInt8).toNat = 16 := rfl
  have h1 : (1 : UInt8).toNat = 1 := rfl
  show (b.hop + 1).toNat = _ ∧ (b.hop + 1).toNat ≤ 16
  rw [UInt8.toNat_add, h1]
  omega

end LoRaMesher.Timing
