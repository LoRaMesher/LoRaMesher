/-
  LoRaMesher.Persist.Ideas
  Two improvements the model supports, each with the gain as a theorem.
-/
import LoRaMesher.Persist.Restore

namespace LoRaMesher.Persist

/-! ## Idea 1: resume, not rejoin, after a planned software reset -/

/-- The resume arithmetic does not care why the node was away. A member that
saved a resume snapshot and came back `r` ms later on the persistent clock
(an OTA reboot, `esp_restart()`), with `r` at most the planned absence plus
one superframe, continues its protocol clock at exactly `saved + r`. Together
with `resumeAt_phase` it is back on its slot grid at once, with no discovery
and no join. Stated for an exact clock (`ppm = 0`): the persistent clock runs
on the same oscillator through a software reset. -/
theorem gain_resume_after_reset (t : Timing) (r : UInt32)
    (hno : t.persistentUs.toNat + r.toNat * 1000 < 2 ^ 64)
    (hr : r.toNat ≤ (t.wakeDeadline - t.tickAtSave).toNat +
      t.totalSlots.toNat * t.slotDurationMs.toNat) :
    resumeClock t 0 (t.persistentUs + r.toUInt64 * 1000) =
      some (t.tickAtSave + r, r.toUInt64) := by
  have hrl := r.toNat_lt
  have k1000 : (1000 : UInt64).toNat = 1000 := rfl
  have emul : (r.toUInt64 * 1000).toNat = r.toNat * 1000 := by
    rw [UInt64.toNat_mul, UInt32.toNat_toUInt64, k1000]
    exact Nat.mod_eq_of_lt (by omega)
  have eadd : (t.persistentUs + r.toUInt64 * 1000).toNat = t.persistentUs.toNat + r.toNat * 1000 := by
    rw [UInt64.toNat_add, emul]; exact Nat.mod_eq_of_lt hno
  have hge : ¬ (t.persistentUs + r.toUInt64 * 1000 < t.persistentUs) := by
    rw [UInt64.lt_iff_toNat_lt, eadd]; omega
  have ediv : (t.persistentUs + r.toUInt64 * 1000 - t.persistentUs) / 1000 = r.toUInt64 := by
    apply UInt64.toNat_inj.mp
    rw [UInt64.toNat_div, UInt64.toNat_sub, eadd, k1000, UInt32.toNat_toUInt64]
    have hp := t.persistentUs.toNat_lt
    have : (2 ^ 64 - t.persistentUs.toNat + (t.persistentUs.toNat + r.toNat * 1000)) % 2 ^ 64 =
        r.toNat * 1000 := by omega
    rw [this]; omega
  have ereal : toRealMs 0 r.toUInt64 = r.toUInt64 :=
    toRealMs_zero_ppm _ (by rw [UInt32.toNat_toUInt64]; omega)
  have a := t.totalSlots.toNat_lt
  have b := t.slotDurationMs.toNat_lt
  have c := (t.wakeDeadline - t.tickAtSave).toNat_lt
  have hm : t.totalSlots.toNat * t.slotDurationMs.toNat < 2 ^ 16 * 2 ^ 32 := Nat.mul_lt_mul'' a b
  have hle : ¬ (r.toUInt64 > (t.wakeDeadline - t.tickAtSave).toUInt64 +
      t.totalSlots.toUInt64 * t.slotDurationMs.toUInt64) := by
    rw [gt_iff_lt, UInt64.lt_iff_toNat_lt, UInt64.toNat_add, UInt64.toNat_mul]
    simp only [UInt32.toNat_toUInt64, UInt16.toNat_toUInt64]
    omega
  have ecast : r.toUInt64.toUInt32 = r := by
    apply UInt32.toNat_inj.mp
    rw [UInt64.toNat_toUInt32, UInt32.toNat_toUInt64]; omega
  unfold resumeClock
  simp only [hge, ↓reduceIte, ediv, ereal, hle, ecast]

/-! ## Idea 2: do not store the slot number of each slot -/

/-- A slot record without its number: type (1), target (2). In the slot table
the number of a slot is its position (`SlotScheduler` writes
`SlotAllocation(slot_index, type, addr)` at `slot_table_[slot_index]`,
`slot_scheduler.cpp:258` and `478`), so the decoder can count it. -/
def wSlotCompact (s : Slot) : Bytes := wU8 s.type ++ wU16 s.target

/-- The compact table is two bytes per slot shorter. At 255 slots this frees
510 bytes of the 4096 byte store, room for nine more neighbours with link
statistics (55 bytes each). -/
theorem gain_slot_table_compact (slots : List Slot) :
    (wList wSlotCompact slots).length + 2 * slots.length = (wList wSlot slots).length := by
  rw [wList_length_const wSlotCompact 3 _ (fun _ _ => rfl),
    wList_length_const wSlot 5 _ (fun _ _ => rfl)]
  omega

/-- Reader of the compact table: the slot number is the running index. -/
def rSlotsCompact : Nat → Nat → P (List Slot)
  | _, 0 => pure []
  | idx, n + 1 => do
    let ty ← u8
    let target ← u16
    let rest ← rSlotsCompact (idx + 1) n
    pure (⟨UInt16.ofNat idx, ty, target⟩ :: rest)

/-- A table whose slot numbers are the positions, starting at `idx`. -/
def numberedFrom : Nat → List Slot → Prop
  | _, [] => True
  | idx, s :: t => s.slotNumber = UInt16.ofNat idx ∧ numberedFrom (idx + 1) t

/-- Nothing is lost: the compact table decodes to the same table. -/
theorem gain_slot_table_compact_roundtrip (slots : List Slot) (idx : Nat) (rest : Bytes)
    (h : numberedFrom idx slots) :
    rSlotsCompact idx slots.length (wList wSlotCompact slots ++ rest) = some (slots, rest) := by
  induction slots generalizing idx with
  | nil => simp [rSlotsCompact, wList]
  | cons s t ih =>
    obtain ⟨h1, h2⟩ := h
    have := ih (idx + 1) h2
    simp only [wList, List.flatMap_cons, List.append_assoc] at this ⊢
    obtain ⟨n, ty, tg⟩ := s
    simp only at h1
    simp [rSlotsCompact, wSlotCompact, List.append_assoc, this, h1]

end LoRaMesher.Persist
