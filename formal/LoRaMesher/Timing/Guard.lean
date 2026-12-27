/-
  LoRaMesher.Timing.Guard
  The transmit budget of a slot (`slot_tx_budget.hpp`,
  `LoRaMeshProtocol::CanFitInSlot`, `TrySendGuardedMessage`), the automatic slot
  duration (`NetworkService::CalculateMinSlotDuration`) and the data slot timing
  API of PROTOCOL_SPEC 5.10 (`LoRaMeshProtocol::ComputeWaitUntilSlot`).
-/
import LoRaMesher.Timing.Clock

namespace LoRaMesher.Timing

/-- `slot_tx_budget.hpp:16`, `kRxProcessingMarginMs`. -/
def kRxProcessingMarginMs : Nat := 20

/-- `slot_tx_budget.hpp:21`, `kTxStartLatencyBudgetMs`. -/
def kTxStartLatencyBudgetMs : UInt32 := 100

-- mirrors: src/protocols/lora_mesh/services/slot_tx_budget.hpp::FitsInSlot
/-- `slot_tx_budget.hpp:34-39`, `FitsInSlot`. The sum is computed in
  `uint64_t`, so it cannot overflow. -/
def fitsInSlot (timeInSlot guard toa slot : UInt32) : Bool :=
  decide (timeInSlot.toUInt64 + guard.toUInt64 + toa.toUInt64 + 20 ≤ slot.toUInt64)

theorem fitsInSlot_iff (t g toa slot : UInt32) :
    fitsInSlot t g toa slot = true ↔
      t.toNat + g.toNat + toa.toNat + kRxProcessingMarginMs ≤ slot.toNat := by
  unfold fitsInSlot kRxProcessingMarginMs
  have h1 := t.toNat_lt
  have h2 := g.toNat_lt
  have h3 := toa.toNat_lt
  have h20 : (20 : UInt64).toNat = 20 := rfl
  rw [decide_eq_true_iff, UInt64.le_iff_toNat_le]
  simp only [UInt64.toNat_add, UInt32.toNat_toUInt64, h20]
  omega

-- mirrors: src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::CanFitInSlot
/-- `lora_mesh_protocol.cpp:1391-1422`, `CanFitInSlot`. `delay` is the guard
  time for a guarded transmission. -/
def canFitInSlot (toa timeInSlot delay slot : UInt32) : Bool :=
  if toa > slot then false else fitsInSlot timeInSlot delay toa slot

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::CalculateMinSlotDuration
/-- `network_service.cpp:1762-1776`, `CalculateMinSlotDuration`
  (1000 is `DEFAULT_SLOT_DURATION_MS`). -/
def minSlotDuration (maxToa guard : UInt32) : UInt32 :=
  if maxToa = 0 then 1000 else ((maxToa + guard + 50 + 50 - 1) / 50) * 50

-- mirrors: src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::ComputeWaitUntilSlot
/-- `lora_mesh_protocol.cpp:2030-2053`, `ComputeWaitUntilSlot`. The C++ tests
  `static_cast<int32_t>(slot_start_ms - now_ms) > 0`. -/
def computeWaitUntilSlot (slotStart now sfDur guard : UInt32) : UInt32 :=
  let delta := slotStart - now
  let timeUntil :=
    if 0 < delta.toNat ∧ delta.toNat < 2 ^ 31 then delta
    else sfDur - ((now - slotStart) % sfDur)
  let timeUntil := if timeUntil ≤ guard then timeUntil + sfDur else timeUntil
  if timeUntil > guard then timeUntil - guard else 0

/-! ## Guard time -/

/-- `TrySendGuardedMessage` (`lora_mesh_protocol.cpp:1424-1450`) sends only when
  `CanFitInSlot(size, guard)` holds, then waits `guard` and transmits. With
  `t` the time in the slot at the check: the transmission starts at least
  `guard` after the slot start, and the frame (the time on air the radio
  driver reports) ends at least 20 ms before the slot end. Otherwise the code
  does not send. This counts the wait as exactly `guard`. -/
theorem guarded_tx_inside_slot (toa t guard slot : UInt32)
    (h : canFitInSlot toa t guard slot = true) :
    guard.toNat ≤ t.toNat + guard.toNat ∧
    t.toNat + guard.toNat + toa.toNat + 20 ≤ slot.toNat := by
  unfold canFitInSlot at h
  split at h
  · exact absurd h (by simp)
  · have := (fitsInSlot_iff t guard toa slot).mp h
    unfold kRxProcessingMarginMs at this
    omega

/-- The automatic slot duration is a multiple of 50 ms that holds the largest
  frame, the guard and 50 ms. -/
theorem minSlotDuration_bounds (maxToa guard : UInt32) (h0 : maxToa ≠ 0)
    (hno : maxToa.toNat + guard.toNat + 99 < 2 ^ 32) :
    maxToa.toNat + guard.toNat + 50 ≤ (minSlotDuration maxToa guard).toNat ∧
    (minSlotDuration maxToa guard).toNat < maxToa.toNat + guard.toNat + 100 ∧
    (minSlotDuration maxToa guard).toNat % 50 = 0 := by
  unfold minSlotDuration
  have h50 : (50 : UInt32).toNat = 50 := rfl
  have h1 : (1 : UInt32).toNat = 1 := rfl
  have hr : (maxToa + guard + 50 + 50 - 1).toNat = maxToa.toNat + guard.toNat + 99 := by
    simp only [UInt32.toNat_sub, UInt32.toNat_add, h50, h1]; omega
  simp only [h0, ↓reduceIte, UInt32.toNat_mul, UInt32.toNat_div, hr, h50]
  have hq : (maxToa.toNat + guard.toNat + 99) / 50 * 50 ≤ maxToa.toNat + guard.toNat + 99 :=
    Nat.div_mul_le_self _ _
  rw [Nat.mod_eq_of_lt (by omega)]
  omega

/-- With the automatic slot duration, every frame up to the largest one fits
  when the transmission is attempted within 30 ms of the slot start. -/
theorem auto_slot_fits_within_30ms (maxToa guard toa t : UInt32) (h0 : maxToa ≠ 0)
    (hno : maxToa.toNat + guard.toNat + 99 < 2 ^ 32)
    (htoa : toa.toNat ≤ maxToa.toNat) (ht : t.toNat ≤ 30) :
    canFitInSlot toa t guard (minSlotDuration maxToa guard) = true := by
  have hb := minSlotDuration_bounds maxToa guard h0 hno
  unfold canFitInSlot
  have : ¬ toa > minSlotDuration maxToa guard := by
    rw [gt_iff_lt, UInt32.lt_iff_toNat_lt]; omega
  simp only [this, ↓reduceIte]
  rw [fitsInSlot_iff]; unfold kRxProcessingMarginMs; omega

/-- FRAGILE ASSUMPTION. The slot is sized for a start latency of 30 ms (50 ms
  of margin minus the 20 ms kept for the receiver), while the firmware's own
  budget for "slot start until the node gets to transmit"
  (`kTxStartLatencyBudgetMs`) is 100 ms. With a largest frame of 100 ms and the
  default guard of 50 ms the slot is 200 ms, and a largest frame attempted 31
  ms into the slot, or at the 100 ms budget, is not sent. -/
theorem fragile_slot_margin_below_latency_budget :
    minSlotDuration 100 50 = 200 ∧
    canFitInSlot 100 30 50 (minSlotDuration 100 50) = true ∧
    canFitInSlot 100 31 50 (minSlotDuration 100 50) = false ∧
    canFitInSlot 100 kTxStartLatencyBudgetMs 50 (minSlotDuration 100 50) = false := by decide

/-- The same in general: at the firmware's own latency budget the largest frame
  never fits the automatic slot. -/
theorem fragile_largest_frame_never_fits_at_budget (maxToa guard : UInt32) (h0 : maxToa ≠ 0)
    (hno : maxToa.toNat + guard.toNat + 99 < 2 ^ 32) :
    canFitInSlot maxToa kTxStartLatencyBudgetMs guard (minSlotDuration maxToa guard) = false := by
  have hb := minSlotDuration_bounds maxToa guard h0 hno
  unfold canFitInSlot
  split
  · rfl
  · rw [Bool.eq_false_iff, Ne, fitsInSlot_iff]
    have : kTxStartLatencyBudgetMs.toNat = 100 := rfl
    unfold kRxProcessingMarginMs; omega

/-- A slot sized with the latency budget in place of the fixed 50 ms. -/
def minSlotDurationFixed (maxToa guard : UInt32) : UInt32 :=
  if maxToa = 0 then 1000 else ((maxToa + guard + 100 + 20 + 50 - 1) / 50) * 50

/-- With that sizing the largest frame fits at any latency up to the budget. -/
theorem fixed_slot_margin_covers_budget (maxToa guard toa t : UInt32) (h0 : maxToa ≠ 0)
    (hno : maxToa.toNat + guard.toNat + 169 < 2 ^ 32)
    (htoa : toa.toNat ≤ maxToa.toNat) (ht : t.toNat ≤ kTxStartLatencyBudgetMs.toNat) :
    canFitInSlot toa t guard (minSlotDurationFixed maxToa guard) = true := by
  have hk : kTxStartLatencyBudgetMs.toNat = 100 := rfl
  have hs : maxToa.toNat + guard.toNat + 120 ≤ (minSlotDurationFixed maxToa guard).toNat := by
    unfold minSlotDurationFixed
    have h50 : (50 : UInt32).toNat = 50 := rfl
    have h1 : (1 : UInt32).toNat = 1 := rfl
    have h100 : (100 : UInt32).toNat = 100 := rfl
    have h20 : (20 : UInt32).toNat = 20 := rfl
    have hr : (maxToa + guard + 100 + 20 + 50 - 1).toNat
        = maxToa.toNat + guard.toNat + 169 := by
      simp only [UInt32.toNat_sub, UInt32.toNat_add, h50, h1, h100, h20]; omega
    simp only [h0, ↓reduceIte, UInt32.toNat_mul, UInt32.toNat_div, hr, h50]
    have hq : (maxToa.toNat + guard.toNat + 169) / 50 * 50 ≤ maxToa.toNat + guard.toNat + 169 :=
      Nat.div_mul_le_self _ _
    rw [Nat.mod_eq_of_lt (by omega)]
    omega
  unfold canFitInSlot
  have : ¬ toa > minSlotDurationFixed maxToa guard := by
    rw [gt_iff_lt, UInt32.lt_iff_toNat_lt]; omega
  simp only [this, ↓reduceIte]
  rw [fitsInSlot_iff]; unfold kRxProcessingMarginMs; omega

/-! ## Data slot timing API (PROTOCOL_SPEC 5.10) -/

/-- Checks from `protocol_coverage_extra_test.cpp:264-271`
  (`TickCounterWrapIsHandled`, superframe 10 s, guard 200 ms). -/
theorem computeWait_wrap_test :
    computeWaitUntilSlot 1000 (0xFFFFFFFF - 999) 10000 200 = 1800 := by decide

/-- The wait is never zero when the guard is shorter than the superframe: a
  slot that has started, or that starts within the guard, is skipped and the
  next occurrence is used. -/
theorem computeWait_pos (slotStart now sfDur guard : UInt32)
    (hD : 0 < sfDur.toNat) (hD2 : sfDur.toNat < 2 ^ 31) (hg : guard.toNat < sfDur.toNat) :
    0 < (computeWaitUntilSlot slotStart now sfDur guard).toNat := by
  unfold computeWaitUntilSlot
  simp only
  have hm := Nat.mod_lt (now - slotStart).toNat hD
  have hgl := guard.toNat_lt
  split <;> rename_i hc
  · -- slot in the future
    split <;> rename_i h1
    · rw [UInt32.le_iff_toNat_le] at h1
      have hadd : (slotStart - now + sfDur).toNat = (slotStart - now).toNat + sfDur.toNat := by
        rw [UInt32.toNat_add]; exact Nat.mod_eq_of_lt (by omega)
      have hgt : slotStart - now + sfDur > guard := by
        rw [gt_iff_lt, UInt32.lt_iff_toNat_lt]; omega
      simp only [hgt, ↓reduceIte]
      rw [UInt32.toNat_sub_of_le _ _ (by rw [UInt32.le_iff_toNat_le]; omega)]; omega
    · have hgt : slotStart - now > guard := by
        rw [gt_iff_lt, UInt32.lt_iff_toNat_lt]; rw [UInt32.le_iff_toNat_le] at h1; omega
      simp only [hgt, ↓reduceIte]
      rw [UInt32.le_iff_toNat_le] at h1
      rw [UInt32.toNat_sub_of_le _ _ (by rw [UInt32.le_iff_toNat_le]; omega)]; omega
  · -- slot start has passed
    have hle : (now - slotStart) % sfDur ≤ sfDur := by
      rw [UInt32.le_iff_toNat_le, UInt32.toNat_mod]; omega
    have htu : (sfDur - (now - slotStart) % sfDur).toNat
        = sfDur.toNat - (now - slotStart).toNat % sfDur.toNat := by
      rw [UInt32.toNat_sub_of_le _ _ hle, UInt32.toNat_mod]
    split <;> rename_i h1
    · rw [UInt32.le_iff_toNat_le, htu] at h1
      have hadd : (sfDur - (now - slotStart) % sfDur + sfDur).toNat
          = sfDur.toNat - (now - slotStart).toNat % sfDur.toNat + sfDur.toNat := by
        rw [UInt32.toNat_add, htu]; exact Nat.mod_eq_of_lt (by omega)
      have hgt : sfDur - (now - slotStart) % sfDur + sfDur > guard := by
        rw [gt_iff_lt, UInt32.lt_iff_toNat_lt, hadd]; omega
      simp only [hgt, ↓reduceIte]
      rw [UInt32.toNat_sub_of_le _ _ (by rw [UInt32.le_iff_toNat_le, hadd]; omega), hadd]; omega
    · rw [UInt32.le_iff_toNat_le, htu] at h1
      have hgt : sfDur - (now - slotStart) % sfDur > guard := by
        rw [gt_iff_lt, UInt32.lt_iff_toNat_lt, htu]; omega
      simp only [hgt, ↓reduceIte]
      rw [UInt32.toNat_sub_of_le _ _ (by rw [UInt32.le_iff_toNat_le, htu]; omega), htu]; omega

/-- The wait is at most one superframe, provided the slot start is not more
  than one superframe ahead of the clock (it has passed, or the wrapping
  difference `slotStart - now` is at most the superframe length). -/
theorem computeWait_le_superframe (slotStart now sfDur guard : UInt32)
    (hD : 0 < sfDur.toNat) (hD2 : sfDur.toNat < 2 ^ 31)
    (hahead : (slotStart - now).toNat ≤ sfDur.toNat ∨ 2 ^ 31 ≤ (slotStart - now).toNat) :
    (computeWaitUntilSlot slotStart now sfDur guard).toNat ≤ sfDur.toNat := by
  unfold computeWaitUntilSlot
  simp only
  have hm := Nat.mod_lt (now - slotStart).toNat hD
  have hgl := guard.toNat_lt
  have h0 : (0 : UInt32).toNat = 0 := rfl
  split <;> rename_i hc
  · split <;> rename_i h1
    · rw [UInt32.le_iff_toNat_le] at h1
      have hadd : (slotStart - now + sfDur).toNat = (slotStart - now).toNat + sfDur.toNat := by
        rw [UInt32.toNat_add]; exact Nat.mod_eq_of_lt (by omega)
      split <;> rename_i h2
      · rw [gt_iff_lt, UInt32.lt_iff_toNat_lt] at h2
        rw [UInt32.toNat_sub_of_le _ _ (by rw [UInt32.le_iff_toNat_le]; omega)]; omega
      · omega
    · rw [UInt32.le_iff_toNat_le] at h1
      split <;> rename_i h2
      · rw [gt_iff_lt, UInt32.lt_iff_toNat_lt] at h2
        rw [UInt32.toNat_sub_of_le _ _ (by rw [UInt32.le_iff_toNat_le]; omega)]; omega
      · omega
  · have hle : (now - slotStart) % sfDur ≤ sfDur := by
      rw [UInt32.le_iff_toNat_le, UInt32.toNat_mod]; omega
    have htu : (sfDur - (now - slotStart) % sfDur).toNat
        = sfDur.toNat - (now - slotStart).toNat % sfDur.toNat := by
      rw [UInt32.toNat_sub_of_le _ _ hle, UInt32.toNat_mod]
    split <;> rename_i h1
    · rw [UInt32.le_iff_toNat_le, htu] at h1
      have hadd : (sfDur - (now - slotStart) % sfDur + sfDur).toNat
          = sfDur.toNat - (now - slotStart).toNat % sfDur.toNat + sfDur.toNat := by
        rw [UInt32.toNat_add, htu]; exact Nat.mod_eq_of_lt (by omega)
      split <;> rename_i h2
      · rw [gt_iff_lt, UInt32.lt_iff_toNat_lt, hadd] at h2
        rw [UInt32.toNat_sub_of_le _ _ (by rw [UInt32.le_iff_toNat_le, hadd]; omega), hadd]
        omega
      · omega
    · rw [UInt32.le_iff_toNat_le, htu] at h1
      split <;> rename_i h2
      · rw [gt_iff_lt, UInt32.lt_iff_toNat_lt, htu] at h2
        rw [UInt32.toNat_sub_of_le _ _ (by rw [UInt32.le_iff_toNat_le, htu]; omega), htu]
        omega
      · omega

/-- NOTE. Without that hypothesis the bound fails: `SynchronizeWith` accepts a
  superframe start up to one superframe in the future, and a slot start 15 s
  ahead with a 10 s superframe gives a wait of 14.8 s. This state does not
  arise from an honest beacon, whose estimate lies in the past. -/
theorem note_wait_exceeds_superframe_when_start_far_ahead :
    computeWaitUntilSlot 15000 0 10000 200 = 14800 := by decide

/-- NOTE. With a guard as long as the superframe or longer the answer can be 0
  for a slot that has not started. The default application guard is 200 ms. -/
theorem note_wait_zero_when_guard_exceeds_superframe :
    computeWaitUntilSlot 15000 0 10000 30000 = 0 := by decide

end LoRaMesher.Timing
