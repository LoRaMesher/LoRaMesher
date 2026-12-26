/-
  LoRaMesher.Timing.SyncDefects
  Defects of the sync beacon path and the fixed variants.
-/
import LoRaMesher.Timing.Sync

namespace LoRaMesher.Timing

/-! ## 1. The beacon limiter after the clock wrap -/

/-- DEFECT (general form). If the last accepted beacon is far enough from the
  wrap that `last + D/2` does not overflow, every clock reading below
  `last + D/2` counts as "too soon". After the wrap that is every reading for
  the next 49.7 days, so every later beacon is ignored. -/
theorem defect_beacon_limiter_after_wrap (now last sfDur : UInt32)
    (h0 : last ≠ 0) (hno : last.toNat + sfDur.toNat / 2 < 2 ^ 32)
    (hlt : now.toNat < last.toNat + sfDur.toNat / 2) :
    beaconTooSoon now last sfDur = true := by
  unfold beaconTooSoon
  have h2 : (2 : UInt32).toNat = 2 := rfl
  have : now < last + sfDur / 2 := by
    rw [UInt32.lt_iff_toNat_lt, UInt32.toNat_add, UInt32.toNat_div, h2,
      Nat.mod_eq_of_lt hno]
    exact hlt
  simp [this, h0]

/-- DEFECT (concrete). Superframe of 20 s. The last beacon before the wrap is
  accepted 15 s before the wrap. The next beacons, one superframe later (tick
  5000), two superframes later (tick 25000) and 46 days later, are all ignored.
  With beacons one superframe apart, the last beacon before the wrap falls in
  the bad window (between D and D/2 before the wrap) half of the time. -/
theorem defect_beacons_ignored_after_wrap :
    beaconTooSoon 5000 4294952296 20000 = true ∧
    beaconTooSoon 25000 4294952296 20000 = true ∧
    beaconTooSoon 4000000000 4294952296 20000 = true := by decide

/-- The limiter with the elapsed time computed by wrapping subtraction:
  `last != 0 && (now - last) < D / 2`. -/
def beaconTooSoonFixed (now last sfDur : UInt32) : Bool :=
  decide (now - last < sfDur / 2) && last != 0

/-- FIXED. The fixed limiter ignores a beacon exactly when the real elapsed
  time since the last accepted one is below half a superframe. -/
theorem fixed_beacon_limiter (now last sfDur : UInt32) :
    beaconTooSoonFixed now last sfDur = true ↔
      (now - last).toNat < sfDur.toNat / 2 ∧ last ≠ 0 := by
  unfold beaconTooSoonFixed
  have h2 : (2 : UInt32).toNat = 2 := rfl
  simp [UInt32.lt_iff_toNat_lt, UInt32.toNat_div, h2]

/-- FIXED. It does not depend on where the wrap falls (as long as the shifted
  `last` is not the reserved value 0). -/
theorem fixed_beacon_limiter_shift (now last sfDur c : UInt32)
    (h0 : last ≠ 0) (hc : last + c ≠ 0) :
    beaconTooSoonFixed (now + c) (last + c) sfDur = beaconTooSoonFixed now last sfDur := by
  unfold beaconTooSoonFixed
  have a : (last + c != 0) = true := bne_iff_ne.mpr hc
  have b : (last != 0) = true := bne_iff_ne.mpr h0
  rw [sub_shift, a, b]

/-- FIXED (concrete). The three beacons of
  `defect_beacons_ignored_after_wrap` are accepted. -/
theorem fixed_beacons_accepted_after_wrap :
    beaconTooSoonFixed 5000 4294952296 20000 = false ∧
    beaconTooSoonFixed 25000 4294952296 20000 = false ∧
    beaconTooSoonFixed 4000000000 4294952296 20000 = false := by decide

/-! ## 2. A beacon with slot duration 0 -/

/-- A beacon that is well formed except for `slot_duration_ms = 0`. -/
def zeroDurBeacon : Beacon :=
  { totalSlots := 20, slotDur := 0, hop := 0, prop := 60, maxHops := 3 }

/-- DEFECT. A beacon announcing a slot duration of 0 passes the plausibility
  check, and for every receiver (any state with a non-zero slot duration, any
  timestamps, synchronised or not) `PerformTimingSynchronization` reaches the
  division `nm_superframe_elapsed / slot_duration` with a zero divisor. -/
theorem defect_zero_slot_duration_divides_by_zero :
    isPlausible zeroDurBeacon = true ∧
    ∀ (s : Sf) (synced : Bool) (nSlots : UInt8) (guard rx toa now : UInt32),
      s.dur ≠ 0 →
      performSync s synced nSlots guard zeroDurBeacon rx toa now = .crash := by
  refine ⟨by decide, ?_⟩
  intro s synced nSlots guard rx toa now hd
  have hr : resync s zeroDurBeacon rx toa now = .crash := by
    unfold resync; simp [zeroDurBeacon]
  have hne : ((0 : UInt16).toUInt32 == s.dur) = false := by
    rw [beq_eq_false_iff_ne]; exact fun h => hd h.symm
  unfold performSync
  cases synced
  · simp [hr]
  · simp only [↓reduceIte]
    have : zeroDurBeacon.slotDur = 0 := rfl
    rw [this, hne]
    simp [hr]

/-- The plausibility check with the missing condition. -/
def isPlausibleFixed (b : Beacon) : Bool := isPlausible b && b.slotDur != 0

/-- FIXED. A beacon that passes the fixed check never reaches the division by
  zero. -/
theorem fixed_zero_slot_duration (b : Beacon) (h : isPlausibleFixed b = true)
    (s : Sf) (synced : Bool) (nSlots : UInt8) (guard rx toa now : UInt32) :
    performSync s synced nSlots guard b rx toa now ≠ .crash := by
  unfold isPlausibleFixed at h
  simp only [Bool.and_eq_true, bne_iff_ne, ne_eq] at h
  have hr : resync s b rx toa now ≠ .crash := by
    unfold resync; simp only [h.2, ↓reduceIte]; split <;> simp
  unfold performSync
  simp only
  split
  · split
    · simp
    · exact hr
  · exact hr

theorem fixed_zero_slot_duration_rejected : isPlausibleFixed zeroDurBeacon = false := by decide

/-! ## 3. A superframe start that lies before tick 0, or before the wrap -/

/-- A node in discovery (10 slots of 1 s, the discovery default, started at boot). -/
def bootNode : Sf := { total := 10, dur := 1000, start := 0, last := 0, updateStart := true }

/-- A beacon forwarded by a node two hops from the manager, in slot 2 of a
  superframe of 20 slots of 500 ms: sent 1060 ms after the superframe start. -/
def hop2Beacon : Beacon :=
  { totalSlots := 20, slotDur := 500, hop := 2, prop := 1061, maxHops := 3 }

/-- DEFECT. The node receives that beacon 900 ms after its own boot (time on
  air 57 ms). The network's superframe started 218 ms before the node booted,
  which is tick 2^32 - 218 in wrapping arithmetic. `SynchronizeWith` reads this
  as "far in the future" and falls back to the current time, 905. The node's
  schedule is then 1123 ms (more than two slots) behind the network. -/
theorem defect_sync_start_before_boot :
    estimatedStart 900 hop2Beacon.prop 57 = 4294967078 ∧
    performSync bootNode true 20 50 hop2Beacon 900 57 905
      = .resynced { total := 20, dur := 500, start := 905, last := 1, updateStart := false }
          true ∧
    (905 : UInt32) - 4294967078 = 1123 := by decide

/-- DEFECT (same cause at the clock wrap). A synchronised node needs a resync
  and receives a beacon from the manager 100 ms after the wrap. The superframe
  started before the wrap. The node falls back to the current time and is 119
  ms off, more than twice the 50 ms guard. -/
theorem defect_sync_start_before_wrap :
    let s : Sf := { total := 20, dur := 500, start := 4294957296, last := 19,
                    updateStart := false }
    let b : Beacon := { totalSlots := 20, slotDur := 500, hop := 0, prop := 61, maxHops := 3 }
    performSync s true 20 50 b 100 57 101
      = .resynced { s with start := 101, last := 0 } true ∧
    estimatedStart 100 b.prop 57 = 4294967278 ∧ (101 : UInt32) - 4294967278 = 119 := by decide

/-- `SynchronizeWith` with the plausibility test done on the signed difference:
  the estimate is refused only when it lies more than one superframe ahead of
  the clock. The "underflow" branch is dropped, it never changed the result. -/
def synchronizeWithFixed (s : Sf) (ext : UInt32) (slot : UInt16) (now : UInt32) : Sf × Bool :=
  if slot ≥ s.total then (s, false)
  else
    let last' : UInt16 := if slot > 0 then slot - 1 else 0
    if !timeReached (now + s.dur * s.total.toUInt32) ext then
      ({ s with start := now, last := last' }, true)
    else ({ s with start := ext, last := last' }, true)

/-- FIXED. Whenever the estimate is not more than one superframe in the future
  (it may lie up to 24 days in the past, before boot or before the wrap), the
  superframe start becomes the estimate. -/
theorem fixed_sync_applies (s : Sf) (ext : UInt32) (slot : UInt16) (now : UInt32)
    (h1 : ¬ slot ≥ s.total)
    (h2 : timeReached (now + s.dur * s.total.toUInt32) ext = true) :
    (synchronizeWithFixed s ext slot now).1.start = ext := by
  unfold synchronizeWithFixed
  simp [h1, h2]

/-- FIXED (concrete). Both cases above: the start becomes the estimate, and
  with the wrap-safe slot computation the node is in the right slot at once
  (slot 2 at 1123 ms, slot 0 at 119 ms). -/
theorem fixed_sync_start_before_boot :
    let s1 : Sf := { total := 20, dur := 500, start := 0, last := 0, updateStart := true }
    (synchronizeWithFixed s1 4294967078 2 905).1.start = 4294967078 ∧
    currentSlotFixed (synchronizeWithFixed s1 4294967078 2 905).1 905 = 2 ∧
    timeInSlotFixed (synchronizeWithFixed s1 4294967078 2 905).1 905 = 123 ∧
    (synchronizeWithFixed s1 4294967278 0 101).1.start = 4294967278 ∧
    currentSlotFixed (synchronizeWithFixed s1 4294967278 0 101).1 101 = 0 := by decide

/-- The firmware's own slot function on the correct start, for comparison: it
  answers slot 0 where slot 2 is right, so both fixes are needed together. -/
theorem original_slot_on_start_before_boot :
    currentSlot { total := 20, dur := 500, start := 4294967078, last := 1,
                  updateStart := false } 905 = 0 := by decide

/-! ## 4. The delay field written by a sender across the wrap -/

/-- DEFECT (rare). A sender whose superframe started before the wrap and that
  transmits its beacon after the wrap writes a delay of 1 ms where the truth is
  151 ms (`GetTimeSinceSuperframeStart` answers 0). Every receiver then moves
  its superframe by 150 ms. For the manager this needs the wrap to fall inside
  the guard delay before its beacon, about 50 ms every 49.7 days. -/
theorem defect_sender_delay_after_wrap :
    let sender : Sf := { total := 20, dur := 500, start := 4294967196, last := 0,
                         updateStart := true }
    delayField sender 50 = 1 ∧ (50 : UInt32) - sender.start + 1 = 151 := by decide

/-- `GetTimeSinceSuperframeStart` with `TimeReached`. -/
def timeSinceStartFixed (s : Sf) (now : UInt32) : UInt32 :=
  if !timeReached now s.start then 0 else now - s.start

/-- FIXED. -/
theorem fixed_sender_delay_after_wrap :
    let sender : Sf := { total := 20, dur := 500, start := 4294967196, last := 0,
                         updateStart := true }
    timeSinceStartFixed sender 50 + 1 = 151 := by decide

end LoRaMesher.Timing
