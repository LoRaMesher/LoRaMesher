/-
  LoRaMesher.Timing.Superframe
  Slot arithmetic of `SuperframeService`
  (`src/protocols/lora_mesh/services/superframe_service.cpp`) and of the plain
  `Superframe` struct (`src/types/protocols/lora_mesh/superframe.cpp`), which
  uses the same formulas.

  Every C++ function reads the clock itself. Here the clock reading is the
  argument `now`. One call of the update task is modelled with a single
  reading, as if it ran instantly.
-/
import LoRaMesher.Timing.Clock

namespace LoRaMesher.Timing

/-- The timing fields of `SuperframeService` (`superframe_service.hpp`):
  `total_slots_` (uint16), `slot_duration_ms_` (uint32),
  `superframe_start_time_` (uint32), `last_slot_` (uint16, 0xFFFF means "no slot
  handled yet") and `update_start_time_in_new_superframe` (true on the network
  manager, false on a node that follows sync beacons). -/
structure Sf where
  total : UInt16
  dur : UInt32
  start : UInt32
  last : UInt16
  updateStart : Bool
  deriving DecidableEq, Repr

-- mirrors: src/protocols/lora_mesh/services/superframe_service.cpp::SuperframeService::GetSuperframeDuration
-- mirrors: src/types/protocols/lora_mesh/superframe.cpp::Superframe::GetSuperframeDuration
/-- `superframe_service.cpp:318-320`, `GetSuperframeDuration`:
  `total_slots_ * slot_duration_ms_` in `uint32_t` (wraps). -/
def sfDuration (s : Sf) : UInt32 := s.total.toUInt32 * s.dur

-- mirrors: src/protocols/lora_mesh/services/superframe_service.cpp::SuperframeService::GetSuperframeEndTime
/-- `superframe_service.cpp:322-325`, `GetSuperframeEndTime`. -/
def sfEnd (s : Sf) : UInt32 := s.start + sfDuration s

-- mirrors: src/protocols/lora_mesh/services/superframe_service.cpp::SuperframeService::GetCurrentSlot
-- mirrors: src/types/protocols/lora_mesh/superframe.cpp::Superframe::GetCurrentSlot
/-- `superframe_service.cpp:363-394`, `GetCurrentSlot`, branch `auto_advance_`
  (the default, the only one the protocol uses while running). Same formula in
  `superframe.cpp:44-53`. The service is assumed running. -/
def currentSlot (s : Sf) (now : UInt32) : UInt16 :=
  if now < s.start then 0
  else (((now - s.start) / s.dur) % s.total.toUInt32).toUInt16

-- mirrors: src/protocols/lora_mesh/services/superframe_service.cpp::SuperframeService::GetSlotStartTime
-- mirrors: src/types/protocols/lora_mesh/superframe.cpp::Superframe::GetSlotStartTime
/-- `superframe_service.cpp:632-634`, `GetSlotStartTime`. -/
def slotStart (s : Sf) (slot : UInt16) : UInt32 := s.start + slot.toUInt32 * s.dur

-- mirrors: src/protocols/lora_mesh/services/superframe_service.cpp::SuperframeService::GetSlotEndTime
-- mirrors: src/types/protocols/lora_mesh/superframe.cpp::Superframe::GetSlotEndTime
/-- `superframe_service.cpp:636-638`, `GetSlotEndTime`. -/
def slotEnd (s : Sf) (slot : UInt16) : UInt32 := slotStart s slot + s.dur

-- mirrors: src/protocols/lora_mesh/services/superframe_service.cpp::SuperframeService::GetTimeInSlot
/-- `superframe_service.cpp:451-466`, `GetTimeInSlot`. -/
def timeInSlot (s : Sf) (now : UInt32) : UInt32 :=
  let st := s.start + (currentSlot s now).toUInt32 * s.dur
  if now < st then 0 else now - st

-- mirrors: src/protocols/lora_mesh/services/superframe_service.cpp::SuperframeService::GetTimeRemainingInSlot
/-- `superframe_service.cpp:435-449`, `GetTimeRemainingInSlot`. -/
def timeRemainingInSlot (s : Sf) (now : UInt32) : UInt32 :=
  let e := slotEnd s (currentSlot s now)
  if now ≥ e then 0 else e - now

-- mirrors: src/protocols/lora_mesh/services/superframe_service.cpp::SuperframeService::GetTimeSinceSuperframeStart
/-- `superframe_service.cpp:984-996`, `GetTimeSinceSuperframeStart`. -/
def timeSinceStart (s : Sf) (now : UInt32) : UInt32 :=
  if now < s.start then 0 else now - s.start

-- mirrors: src/protocols/lora_mesh/services/superframe_service.cpp::SuperframeService::IsUnhandledSlot
/-- `superframe_service.cpp:327-340`, `IsUnhandledSlot`. Returns
  (unhandled, new_superframe). -/
def isUnhandled (s : Sf) (cur : UInt16) (now : UInt32) : Bool × Bool :=
  if s.last = 0xFFFF ∨ cur > s.last then (true, false)
  else if cur = s.last then (false, false)
  else (decide (now ≥ sfEnd s), decide (now ≥ sfEnd s))

-- mirrors: src/protocols/lora_mesh/services/superframe_service.cpp::SuperframeService::HandleNewSuperframe
/-- `superframe_service.cpp:184-227`, `HandleNewSuperframe` (timing fields). -/
def handleNew (s : Sf) (now : UInt32) : Sf :=
  if s.updateStart then { s with start := now, last := 0 }
  else if now ≥ sfEnd s then { s with start := s.start + sfDuration s, last := 0 }
  else { s with last := 0 }

-- mirrors: src/protocols/lora_mesh/services/superframe_service.cpp::SuperframeService::UpdateSuperframeState
/-- `superframe_service.cpp:640-675`, `UpdateSuperframeState`, with
  `auto_advance_` true. Returns the new state and the slot callback that fired,
  if any: `(slot, new_superframe)`. -/
def step (s : Sf) (now : UInt32) : Sf × Option (UInt16 × Bool) :=
  let cur := currentSlot s now
  let u := isUnhandled s cur now
  if u.1 then
    if u.2 then ({ handleNew s now with last := cur }, some (0, true))
    else ({ s with last := cur }, some (cur, false))
  else (s, none)

-- mirrors: src/protocols/lora_mesh/services/superframe_service.cpp::SuperframeService::CalculateNextEventTimeout
/-- `superframe_service.cpp:867-925`, `CalculateNextEventTimeout` (running). -/
def nextEventTimeout (s : Sf) (now : UInt32) : UInt32 :=
  let cur := currentSlot s now
  if s.last ≠ 0xFFFF ∧ (isUnhandled s cur now).1 then 1
  else
    let next := s.start + cur.toUInt32 * s.dur + s.dur
    let ev := min next (sfEnd s)
    if now ≥ ev then 1 else max (min (ev - now) 5000) 1

/-! ## Properties that hold -/

/-- The slot index is always in range, for every clock value, wrap or not. -/
theorem currentSlot_lt (s : Sf) (now : UInt32) (ht : s.total ≠ 0) :
    (currentSlot s now).toNat < s.total.toNat := by
  have ht' : 0 < s.total.toNat := by
    rcases Nat.eq_zero_or_pos s.total.toNat with h | h
    · exact absurd (UInt16.toNat_inj.mp (by simpa using h)) ht
    · exact h
  unfold currentSlot
  split
  · simpa using ht'
  · have hlt := s.total.toNat_lt
    have hm : ((now - s.start) / s.dur).toNat % s.total.toNat < s.total.toNat :=
      Nat.mod_lt _ ht'
    simp only [UInt32.toNat_toUInt16, UInt32.toNat_mod, UInt16.toNat_toUInt32]
    omega

/-- Inside the running superframe and away from the clock wrap, the slot index,
  the time in the slot and the time to the next slot are what TDMA needs:
  the slot contains `now`, the time in the slot is below one slot, the time to
  the next slot is positive and at most one slot, and the two add up to a slot.
  Hypotheses: the superframe started (`start ≤ now` as plain numbers), `now` is
  inside it, and the end of the superframe does not pass 2^32. -/
theorem slot_arithmetic_no_wrap (s : Sf) (now : UInt32)
    (hd : 0 < s.dur.toNat) (hs : s.start.toNat ≤ now.toNat)
    (hin : now.toNat - s.start.toNat < s.total.toNat * s.dur.toNat)
    (hend : s.start.toNat + s.total.toNat * s.dur.toNat < 2 ^ 32) :
    let k := (currentSlot s now).toNat
    k = (now.toNat - s.start.toNat) / s.dur.toNat ∧
    k < s.total.toNat ∧
    (slotStart s (currentSlot s now)).toNat = s.start.toNat + k * s.dur.toNat ∧
    (slotStart s (currentSlot s now)).toNat ≤ now.toNat ∧
    now.toNat < (slotStart s (currentSlot s now)).toNat + s.dur.toNat ∧
    (timeInSlot s now).toNat = now.toNat - (slotStart s (currentSlot s now)).toNat ∧
    0 < (timeRemainingInSlot s now).toNat ∧
    (timeInSlot s now).toNat + (timeRemainingInSlot s now).toNat = s.dur.toNat := by
  have hnl : ¬ now < s.start := by rw [UInt32.lt_iff_toNat_lt]; omega
  have hle : s.start ≤ now := by rw [UInt32.le_iff_toNat_le]; exact hs
  have he : (now - s.start).toNat = now.toNat - s.start.toNat :=
    UInt32.toNat_sub_of_le _ _ hle
  have htl := s.total.toNat_lt
  have hkt : (now.toNat - s.start.toNat) / s.dur.toNat < s.total.toNat :=
    Nat.div_lt_of_lt_mul (by rw [Nat.mul_comm]; exact hin)
  have hk : (currentSlot s now).toNat = (now.toNat - s.start.toNat) / s.dur.toNat := by
    unfold currentSlot
    simp only [hnl, ↓reduceIte, UInt32.toNat_toUInt16, UInt32.toNat_mod,
      UInt16.toNat_toUInt32, UInt32.toNat_div, he]
    rw [Nat.mod_eq_of_lt hkt]
    exact Nat.mod_eq_of_lt (by omega)
  have hdm := Nat.div_add_mod (now.toNat - s.start.toNat) s.dur.toNat
  have hml := Nat.mod_lt (now.toNat - s.start.toNat) hd
  have hmul : (currentSlot s now).toNat * s.dur.toNat
      = s.dur.toNat * ((now.toNat - s.start.toNat) / s.dur.toNat) := by
    rw [hk, Nat.mul_comm]
  have hk1 : (currentSlot s now).toNat * s.dur.toNat + s.dur.toNat
      ≤ s.total.toNat * s.dur.toNat := by
    have : ((currentSlot s now).toNat + 1) * s.dur.toNat ≤ s.total.toNat * s.dur.toNat :=
      Nat.mul_le_mul_right _ (by omega)
    rw [Nat.add_mul] at this; omega
  have hss : (slotStart s (currentSlot s now)).toNat
      = s.start.toNat + (currentSlot s now).toNat * s.dur.toNat := by
    unfold slotStart
    simp only [UInt32.toNat_add, UInt32.toNat_mul, UInt16.toNat_toUInt32]
    rw [Nat.mod_eq_of_lt (a := (currentSlot s now).toNat * s.dur.toNat) (by omega)]
    rw [Nat.mod_eq_of_lt (by omega)]
  have hse : (slotEnd s (currentSlot s now)).toNat
      = s.start.toNat + (currentSlot s now).toNat * s.dur.toNat + s.dur.toNat := by
    unfold slotEnd
    rw [UInt32.toNat_add, hss, Nat.mod_eq_of_lt (by omega)]
  have hti : (timeInSlot s now).toNat
      = now.toNat - (slotStart s (currentSlot s now)).toNat := by
    unfold timeInSlot
    have hst : s.start + (currentSlot s now).toUInt32 * s.dur
        = slotStart s (currentSlot s now) := rfl
    simp only [hst]
    have hnl2 : ¬ now < slotStart s (currentSlot s now) := by
      rw [UInt32.lt_iff_toNat_lt]; omega
    simp only [hnl2, ↓reduceIte]
    exact UInt32.toNat_sub_of_le _ _ (by rw [UInt32.le_iff_toNat_le]; omega)
  have htr : (timeRemainingInSlot s now).toNat
      = (slotEnd s (currentSlot s now)).toNat - now.toNat := by
    unfold timeRemainingInSlot
    have hnl3 : ¬ now ≥ slotEnd s (currentSlot s now) := by
      rw [ge_iff_le, UInt32.le_iff_toNat_le]; omega
    simp only [hnl3, ↓reduceIte]
    exact UInt32.toNat_sub_of_le _ _ (by rw [UInt32.le_iff_toNat_le]; omega)
  refine ⟨hk, by omega, hss, by omega, by omega, hti, by omega, by omega⟩

/-- The update task never sleeps more than 5 s and never less than 1 ms. -/
theorem nextEventTimeout_range (s : Sf) (now : UInt32) :
    1 ≤ (nextEventTimeout s now).toNat ∧ (nextEventTimeout s now).toNat ≤ 5000 := by
  unfold nextEventTimeout
  simp only
  split
  · decide
  · split
    · decide
    · have h1 : ∀ a b : UInt32, (max a b).toNat = max a.toNat b.toNat := by
        intro a b; simp only [UInt32.max_def] at *; split <;> rename_i h <;>
          rw [UInt32.le_iff_toNat_le] at h <;> omega
      have h2 : ∀ a b : UInt32, (min a b).toNat = min a.toNat b.toNat := by
        intro a b; simp only [UInt32.min_def] at *; split <;> rename_i h <;>
          rw [UInt32.le_iff_toNat_le] at h <;> omega
      rw [h1, h2]
      have : (5000 : UInt32).toNat = 5000 := rfl
      have : (1 : UInt32).toNat = 1 := rfl
      omega

end LoRaMesher.Timing
