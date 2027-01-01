/-
  LoRaMesher.Timing.SuperframeWrap
  What `SuperframeService` does when the 32-bit millisecond clock wraps
  (49.7 days of uptime), and a wrap-safe variant.

  The service compares clock readings as plain unsigned numbers
  (`current_time < superframe_start_time_`, `current_time >= superframe_end`).
  After the wrap the clock is a small number and the superframe start is still a
  large one, so the comparisons give the wrong answer.
-/
import LoRaMesher.Timing.Superframe

namespace LoRaMesher.Timing

/-! ## Defects -/

/-- DEFECT (general form). When the clock reads less than the superframe start
  (which is every reading after the wrap, for up to 49.7 days) and the last
  handled slot is slot 0, the update step does nothing: the slot stays 0, no
  slot callback fires, no new superframe starts. Manager or not. -/
theorem defect_slot_stuck_after_wrap (s : Sf) (now : UInt32)
    (h0 : s.last = 0) (hlt : now < s.start) :
    currentSlot s now = 0 ∧ step s now = (s, none) := by
  have hc : currentSlot s now = 0 := by unfold currentSlot; simp [hlt]
  refine ⟨hc, ?_⟩
  unfold step isUnhandled
  simp [hc, h0]

/-- DEFECT (general form). Same situation with a last handled slot other than
  0: until the (wrapped) superframe end is reached the step does nothing, so
  every slot between the wrap and the end of that superframe is skipped. -/
theorem defect_slots_skipped_after_wrap (s : Sf) (now : UInt32)
    (hl : s.last ≠ 0xFFFF) (hl0 : s.last ≠ 0) (hlt : now < s.start)
    (hend : now < sfEnd s) :
    currentSlot s now = 0 ∧ step s now = (s, none) := by
  have hc : currentSlot s now = 0 := by unfold currentSlot; simp [hlt]
  refine ⟨hc, ?_⟩
  have h1 : ¬ (0 : UInt16) > s.last := by
    rw [gt_iff_lt, UInt16.lt_iff_toNat_lt]; simp
  have h2 : ¬ ((0 : UInt16) = s.last) := fun h => hl0 h.symm
  have h3 : ¬ now ≥ sfEnd s := by
    rw [ge_iff_le, UInt32.le_iff_toNat_le]; rw [UInt32.lt_iff_toNat_lt] at hend; omega
  unfold step isUnhandled
  simp [hc, hl, h1, h2, h3]

/-- A node with 20 slots of 1 s that follows sync beacons, in the last slot of
  a superframe that started 20.5 s before the clock wrap. -/
def wrapBefore : Sf :=
  { total := 20, dur := 1000, start := 4294946796, last := 19, updateStart := false }

/-- The state after the next superframe started normally, 500 ms before the
  wrap: slot 0 handled, start = 2^32 - 500. -/
def wrapStuck : Sf :=
  { total := 20, dur := 1000, start := 4294966796, last := 0, updateStart := false }

/-- The stuck state is reached by the normal update step. -/
theorem wrapStuck_reachable :
    step wrapBefore 4294966796 = (wrapStuck, some (0, true)) := by decide

/-- DEFECT (concrete). The clock wraps while the node is in slot 0. From then on
  the node is frozen in slot 0: 600 ms after the wrap (1.1 s into the
  superframe, slot 1 has begun), 19.5 s after the wrap (the next superframe
  should begin) and 46 days later, nothing happens. -/
theorem defect_wrap_in_slot0_freezes_superframe :
    step wrapStuck 600 = (wrapStuck, none) ∧
    step wrapStuck 19500 = (wrapStuck, none) ∧
    step wrapStuck 4000000000 = (wrapStuck, none) ∧
    (∀ now : UInt32, now < 4294966796 → step wrapStuck now = (wrapStuck, none)) :=
  ⟨by decide, by decide, by decide,
   fun now h => (defect_slot_stuck_after_wrap wrapStuck now rfl h).2⟩

/-- The same on the network manager (`update_start_time_in_new_superframe`
  true): it stops sending sync beacons because slot 0 never starts again. -/
theorem defect_wrap_in_slot0_freezes_manager :
    ∀ now : UInt32, now < 4294966796 →
      step { wrapStuck with updateStart := true } now
        = ({ wrapStuck with updateStart := true }, none) :=
  fun now h => (defect_slot_stuck_after_wrap _ now rfl h).2

/-- DEFECT (concrete). The clock wraps while the node is in slot 5 (superframe
  start 5.5 s before the wrap). Slots 6 to 19 of that superframe never start:
  500 ms after the wrap (slot 6) and 13.5 s after it (slot 19) the step does
  nothing. At 14.5 s the next superframe starts and the node recovers. -/
theorem defect_wrap_mid_superframe_skips_slots :
    let s : Sf := { total := 20, dur := 1000, start := 4294961796, last := 5,
                    updateStart := false }
    step s 500 = (s, none) ∧ step s 13500 = (s, none) ∧
    step s 14500 = ({ s with start := 14500, last := 0 }, some (0, true)) := by decide

/-- DEFECT (concrete, minor). In the slot whose end lies after the wrap,
  `GetTimeRemainingInSlot` answers 0 although 900 ms are left, and the update
  task polls every millisecond (timeout 1) where it should sleep 900 ms. -/
theorem defect_wrap_time_remaining_zero :
    timeRemainingInSlot wrapStuck 4294966896 = 0 ∧
    nextEventTimeout wrapStuck 4294966896 = 1 := by decide

/-! ## Wrap-safe variant

  The fix replaces each plain comparison of two clock readings by the signed
  difference the firmware already has in `utils::TimeReached`. -/

/-- `GetCurrentSlot` with `if (!utils::TimeReached(now, start)) return 0;`. -/
def currentSlotFixed (s : Sf) (now : UInt32) : UInt16 :=
  if !timeReached now s.start then 0
  else (((now - s.start) / s.dur) % s.total.toUInt32).toUInt16

/-- `GetTimeInSlot` with `TimeReached`. -/
def timeInSlotFixed (s : Sf) (now : UInt32) : UInt32 :=
  let st := s.start + (currentSlotFixed s now).toUInt32 * s.dur
  if !timeReached now st then 0 else now - st

/-- `GetTimeRemainingInSlot` with `TimeReached`. -/
def timeRemainingInSlotFixed (s : Sf) (now : UInt32) : UInt32 :=
  let e := s.start + (currentSlotFixed s now).toUInt32 * s.dur + s.dur
  if timeReached now e then 0 else e - now

/-- `IsUnhandledSlot` with `TimeReached(now, GetSuperframeEndTime())`. -/
def isUnhandledFixed (s : Sf) (cur : UInt16) (now : UInt32) : Bool × Bool :=
  if s.last = 0xFFFF ∨ cur > s.last then (true, false)
  else if cur = s.last then (false, false)
  else (timeReached now (sfEnd s), timeReached now (sfEnd s))

/-- `HandleNewSuperframe` with `TimeReached`. -/
def handleNewFixed (s : Sf) (now : UInt32) : Sf :=
  if s.updateStart then { s with start := now, last := 0 }
  else if timeReached now (sfEnd s) then
    { s with start := s.start + sfDuration s, last := 0 }
  else { s with last := 0 }

/-- `UpdateSuperframeState` over the fixed functions. -/
def stepFixed (s : Sf) (now : UInt32) : Sf × Option (UInt16 × Bool) :=
  let cur := currentSlotFixed s now
  let u := isUnhandledFixed s cur now
  if u.1 then
    if u.2 then ({ handleNewFixed s now with last := cur }, some (0, true))
    else ({ s with last := cur }, some (cur, false))
  else (s, none)

/-- Move the whole schedule by `c` milliseconds (wrapping). -/
def shift (c : UInt32) (s : Sf) : Sf := { s with start := s.start + c }

theorem add_right_comm32 (a b c : UInt32) : a + b + c = a + c + b := by
  apply UInt32.toBitVec_inj.mp
  simp only [UInt32.toBitVec_add]
  bv_omega

theorem sub_shift_add (a b c x : UInt32) : (a + c) - (b + c + x) = a - (b + x) := by
  apply UInt32.toBitVec_inj.mp
  simp only [UInt32.toBitVec_sub, UInt32.toBitVec_add]
  bv_omega

@[simp] theorem sfDuration_shift (c : UInt32) (s : Sf) :
    sfDuration (shift c s) = sfDuration s := rfl

theorem sfEnd_shift (c : UInt32) (s : Sf) : sfEnd (shift c s) = sfEnd s + c := by
  unfold sfEnd shift sfDuration; exact add_right_comm32 _ _ _

/-- FIXED. The fixed slot index depends only on the wrapping difference
  `now - start`, so it is the same wherever the clock wrap falls. -/
theorem fixed_currentSlot_shift (c : UInt32) (s : Sf) (now : UInt32) :
    currentSlotFixed (shift c s) (now + c) = currentSlotFixed s now := by
  unfold currentSlotFixed shift
  simp only [timeReached_shift, sub_shift]

theorem isUnhandledFixed_shift (c : UInt32) (s : Sf) (cur : UInt16) (now : UInt32) :
    isUnhandledFixed (shift c s) cur (now + c) = isUnhandledFixed s cur now := by
  unfold isUnhandledFixed
  simp only [sfEnd_shift, timeReached_shift]
  rfl

theorem handleNewFixed_shift (c : UInt32) (s : Sf) (now : UInt32) :
    handleNewFixed (shift c s) (now + c) = shift c (handleNewFixed s now) := by
  unfold handleNewFixed
  simp only [sfEnd_shift, timeReached_shift, sfDuration_shift]
  have hu : (shift c s).updateStart = s.updateStart := rfl
  rw [hu]
  cases s.updateStart <;> cases timeReached now (sfEnd s) <;> simp only [shift] <;>
    first
      | rfl
      | (simp only [Bool.false_eq_true, ↓reduceIte]
         rw [add_right_comm32 s.start c (sfDuration s)])

/-- FIXED. The whole update step is independent of where the clock wrap falls:
  shifting the schedule and the clock by the same amount shifts the result and
  fires the same callback. -/
theorem fixed_step_shift (c : UInt32) (s : Sf) (now : UInt32) :
    stepFixed (shift c s) (now + c)
      = (shift c (stepFixed s now).1, (stepFixed s now).2) := by
  unfold stepFixed
  simp only [fixed_currentSlot_shift, isUnhandledFixed_shift, handleNewFixed_shift]
  generalize isUnhandledFixed s (currentSlotFixed s now) now = u
  rcases u with ⟨a, b⟩
  cases a <;> cases b <;> rfl

theorem fixed_timeInSlot_shift (c : UInt32) (s : Sf) (now : UInt32) :
    timeInSlotFixed (shift c s) (now + c) = timeInSlotFixed s now := by
  unfold timeInSlotFixed
  have h : ∀ x : UInt32, timeReached (now + c) (s.start + c + x)
      = timeReached now (s.start + x) := by
    intro x; unfold timeReached; rw [sub_shift_add]
  simp only [fixed_currentSlot_shift]
  simp only [shift, sub_shift_add, h]

theorem fixed_timeRemaining_shift (c : UInt32) (s : Sf) (now : UInt32) :
    timeRemainingInSlotFixed (shift c s) (now + c) = timeRemainingInSlotFixed s now := by
  unfold timeRemainingInSlotFixed
  have hE : ∀ x y : UInt32, s.start + c + x + y = (s.start + x + y) + c := by
    intro x y
    rw [add_right_comm32 s.start c x, add_right_comm32 (s.start + x) c y]
  have hS : ∀ x y : UInt32, (s.start + c + x + y) - (now + c) = (s.start + x + y) - now := by
    intro x y; rw [hE, sub_shift]
  have hR : ∀ x y : UInt32, timeReached (now + c) (s.start + c + x + y)
      = timeReached now (s.start + x + y) := by
    intro x y; rw [hE, timeReached_shift]
  simp only [fixed_currentSlot_shift]
  simp only [shift, hS, hR]

/-- FIXED (main theorem). For EVERY start time and EVERY clock value, also when
  the clock wrapped between the two: if `now` lies inside the superframe (the
  wrapping difference `now - start` is below the superframe length, itself
  below 2^31 ms), the fixed functions give the slot that contains `now`, a time
  in the slot below one slot, and a time to the next slot that is positive and
  at most one slot. No hypothesis on the absolute clock values. -/
theorem fixed_slot_arithmetic_any_wrap (s : Sf) (now : UInt32)
    (hd : 0 < s.dur.toNat)
    (hin : (now - s.start).toNat < s.total.toNat * s.dur.toNat)
    (hD : s.total.toNat * s.dur.toNat < 2 ^ 31) :
    let e := (now - s.start).toNat
    let k := (currentSlotFixed s now).toNat
    k = e / s.dur.toNat ∧ k < s.total.toNat ∧
    k * s.dur.toNat ≤ e ∧ e < k * s.dur.toNat + s.dur.toNat ∧
    (timeInSlotFixed s now).toNat = e - k * s.dur.toNat ∧
    0 < (timeRemainingInSlotFixed s now).toNat ∧
    (timeInSlotFixed s now).toNat + (timeRemainingInSlotFixed s now).toNat = s.dur.toNat := by
  -- move the schedule so that it starts at tick 0
  let s0 : Sf := { s with start := 0 }
  let n0 : UInt32 := now - s.start
  have hs : shift s.start s0 = s := by
    show ({ s with start := 0 + s.start } : Sf) = s
    rw [UInt32.zero_add]
  have hn : n0 + s.start = now := UInt32.sub_add_cancel now s.start
  have hc : currentSlotFixed s now = currentSlotFixed s0 n0 := by
    rw [← fixed_currentSlot_shift s.start s0 n0, hs, hn]
  have hti : timeInSlotFixed s now = timeInSlotFixed s0 n0 := by
    rw [← fixed_timeInSlot_shift s.start s0 n0, hs, hn]
  have htr : timeRemainingInSlotFixed s now = timeRemainingInSlotFixed s0 n0 := by
    rw [← fixed_timeRemaining_shift s.start s0 n0, hs, hn]
  have h0 : (0 : UInt32).toNat = 0 := rfl
  have hn0 : n0.toNat = (now - s.start).toNat := rfl
  have hbase := slot_arithmetic_no_wrap s0 n0 hd (by show (0 : UInt32).toNat ≤ _; omega)
    (by show n0.toNat - (0 : UInt32).toNat < s.total.toNat * s.dur.toNat; omega)
    (by show (0 : UInt32).toNat + s.total.toNat * s.dur.toNat < _; omega)
  simp only at hbase
  obtain ⟨b1, b2, b3, b4, b5, b6, b7, b8⟩ := hbase
  have hs0 : s0.start.toNat = 0 := rfl
  have hd0 : s0.dur = s.dur := rfl
  have ht0 : s0.total = s.total := rfl
  rw [hs0, hd0] at b1 b3
  rw [hd0] at b5 b8
  rw [ht0] at b2
  -- on the shifted schedule the fixed and the original functions agree
  have hr0 : timeReached n0 s0.start = true := by
    rw [timeReached_iff]; show (n0 - 0).toNat < _; rw [UInt32.sub_zero]; omega
  have hcc : currentSlotFixed s0 n0 = currentSlot s0 n0 := by
    unfold currentSlotFixed currentSlot
    have : ¬ n0 < s0.start := by rw [UInt32.lt_iff_toNat_lt]; show ¬ _ < (0 : UInt32).toNat; omega
    simp [hr0, this]
  have hst : s0.start + (currentSlot s0 n0).toUInt32 * s0.dur = slotStart s0 (currentSlot s0 n0) :=
    rfl
  have hkd : (currentSlot s0 n0).toNat * s.dur.toNat + s.dur.toNat
      ≤ s.total.toNat * s.dur.toNat := by
    have : ((currentSlot s0 n0).toNat + 1) * s.dur.toNat ≤ s.total.toNat * s.dur.toNat :=
      Nat.mul_le_mul_right _ (by omega)
    rw [Nat.add_mul] at this; omega
  have hle : slotStart s0 (currentSlot s0 n0) ≤ n0 := by rw [UInt32.le_iff_toNat_le]; exact b4
  have hsub : (n0 - slotStart s0 (currentSlot s0 n0)).toNat
      = n0.toNat - (slotStart s0 (currentSlot s0 n0)).toNat := UInt32.toNat_sub_of_le _ _ hle
  have htic : timeInSlotFixed s0 n0 = timeInSlot s0 n0 := by
    unfold timeInSlotFixed timeInSlot
    rw [hcc]
    simp only [hst]
    have r1 : timeReached n0 (slotStart s0 (currentSlot s0 n0)) = true := by
      rw [timeReached_iff, hsub]; omega
    have r2 : ¬ n0 < slotStart s0 (currentSlot s0 n0) := by
      rw [UInt32.lt_iff_toNat_lt]; omega
    simp [r1, r2]
  have hse : (slotEnd s0 (currentSlot s0 n0)).toNat
      = (slotStart s0 (currentSlot s0 n0)).toNat + s.dur.toNat := by
    unfold slotEnd
    rw [UInt32.toNat_add, hd0, Nat.mod_eq_of_lt (by omega)]
  have htrc : timeRemainingInSlotFixed s0 n0 = timeRemainingInSlot s0 n0 := by
    unfold timeRemainingInSlotFixed timeRemainingInSlot
    rw [hcc]
    have he : s0.start + (currentSlot s0 n0).toUInt32 * s0.dur + s0.dur
        = slotEnd s0 (currentSlot s0 n0) := rfl
    simp only [he]
    have r1 : timeReached n0 (slotEnd s0 (currentSlot s0 n0)) = false := by
      rw [Bool.eq_false_iff, Ne, timeReached_iff, UInt32.toNat_sub]; omega
    have r2 : ¬ n0 ≥ slotEnd s0 (currentSlot s0 n0) := by
      rw [ge_iff_le, UInt32.le_iff_toNat_le]; omega
    simp [r1, r2]
  simp only
  rw [hc, hti, htr, hcc, htic, htrc]
  have hmul : (currentSlot s0 n0).toNat * s.dur.toNat
      = s.dur.toNat * ((now - s.start).toNat / s.dur.toNat) := by
    rw [b1, hn0, Nat.mul_comm]; simp
  have hdm := Nat.div_add_mod (now - s.start).toNat s.dur.toNat
  have hml := Nat.mod_lt (now - s.start).toNat hd
  refine ⟨by rw [b1, hn0]; simp, b2, by omega, by omega, by rw [b6]; omega, b7, b8⟩

/-- FIXED (concrete). The frozen state of `defect_wrap_in_slot0_freezes_superframe`
  under the fixed step: slot 1 starts 600 ms after the wrap, and the next
  superframe starts on time, at tick 19500. -/
theorem fixed_wrap_in_slot0 :
    stepFixed wrapStuck 600 = ({ wrapStuck with last := 1 }, some (1, false)) ∧
    stepFixed { wrapStuck with last := 19 } 19500
      = ({ wrapStuck with start := 19500, last := 0 }, some (0, true)) ∧
    timeRemainingInSlotFixed wrapStuck 4294966896 = 900 := by decide

/-- FIXED (concrete). The mid-superframe case: slots 6 and 19 start. -/
theorem fixed_wrap_mid_superframe :
    let s : Sf := { total := 20, dur := 1000, start := 4294961796, last := 5,
                    updateStart := false }
    stepFixed s 500 = ({ s with last := 6 }, some (6, false)) ∧
    stepFixed { s with last := 18 } 13500 = ({ s with last := 19 }, some (19, false)) := by
  decide

end LoRaMesher.Timing
