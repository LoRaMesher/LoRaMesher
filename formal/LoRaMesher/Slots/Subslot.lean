/-
  LoRaMesher.Slots.Subslot
  Subslot timing and the slot TX budget. Mirrors (commit 6f8ef0a):
    - `SubslotScheduler::ComputeTiming`
      (src/protocols/lora_mesh/services/subslot_scheduler.cpp:16-119)
    - `FitsInSlot` (src/protocols/lora_mesh/services/slot_tx_budget.hpp:35-40)
  All quantities are `uint32_t` milliseconds, as in the C++.
-/
import LoRaMesher.Basic

namespace LoRaMesher.Slots

/-- `SubslotConfig` (subslot_config.hpp:33-37), without the strategy, which
    only selects the identifier the caller passes. -/
structure SubslotConfig where
  numSubslots : UInt8
  guardTimeMs : UInt32
  deriving DecidableEq, Repr

/-- `SubslotTiming` (subslot_config.hpp:42-49). -/
structure SubslotTiming where
  assigned : UInt8
  txStartOffsetMs : UInt32
  subslotDurationMs : UInt32
  txWindowMs : UInt32
  isValid : Bool
  deriving DecidableEq, Repr

/-- `SubslotScheduler::kTrailingGuardMs` (subslot_scheduler.hpp:50). -/
def kTrailingGuardMs : UInt32 := 30

/-- `std::min(kTrailingGuardMs, slot_duration_ms / 10u)`
    (subslot_scheduler.cpp:36-37). -/
def trailingBase (slot : UInt32) : UInt32 :=
  if slot / 10 < kTrailingGuardMs then slot / 10 else kTrailingGuardMs

/-- Trailing guard of `compute_layout` (subslot_scheduler.cpp:36-39). -/
def trailingGuard (slot totalGuard : UInt32) : UInt32 :=
  if totalGuard + trailingBase slot ≥ slot then 0 else trailingBase slot

-- mirrors: src/protocols/lora_mesh/services/subslot_scheduler.cpp::SubslotScheduler::ComputeTiming
/-- The `compute_layout` lambda (subslot_scheduler.cpp:29-47). `some (sd, txw)`
    is `true` with `subslot_duration = sd` and `tx_window = txw`. -/
def computeLayout (slot guard : UInt32) (n : UInt8) : Option (UInt32 × UInt32) :=
  if n.toUInt32 * guard ≥ slot then none
  else if (slot - n.toUInt32 * guard - trailingGuard slot (n.toUInt32 * guard)) / n.toUInt32 == 0
  then none
  else some
    (guard + (slot - n.toUInt32 * guard - trailingGuard slot (n.toUInt32 * guard)) / n.toUInt32,
     (slot - n.toUInt32 * guard - trailingGuard slot (n.toUInt32 * guard)) / n.toUInt32)

-- mirrors: src/protocols/lora_mesh/services/subslot_scheduler.cpp::SubslotScheduler::ComputeTiming
/-- The search loop (subslot_scheduler.cpp:60-75), `n` counting down from
    `num_subslots`. Returns `effective_subslots` (1 when nothing fits). -/
def searchSubslots (slot guard toa : UInt32) : Nat → UInt8
  | 0 => 1
  | n + 1 =>
    match computeLayout slot guard (n + 1).toUInt8 with
    | some (sd, _) =>
      if n.toUInt32 * sd + guard + toa ≤ slot then (n + 1).toUInt8
      else searchSubslots slot guard toa n
    | none => searchSubslots slot guard toa n

/-- `assigned_subslot = static_cast<uint8_t>(node_identifier %
    effective_subslots)` (subslot_scheduler.cpp:89-90). -/
def assignedSubslot (id : UInt16) (eff : UInt8) : UInt8 := (id % eff.toUInt16).toUInt8

/-- `tx_start_offset_ms = assigned * subslot_duration + guard`
    (subslot_scheduler.cpp:93-95). -/
def startOffset (a : UInt8) (sd guard : UInt32) : UInt32 := a.toUInt32 * sd + guard

-- mirrors: src/protocols/lora_mesh/services/subslot_scheduler.cpp::SubslotScheduler::ComputeTiming
/-- Body of `ComputeTiming` after the subslot count is chosen
    (subslot_scheduler.cpp:78-119). -/
def timingFor (slot : UInt32) (cfg : SubslotConfig) (id : UInt16) (toa : UInt32) (eff : UInt8) :
    SubslotTiming :=
  match computeLayout slot cfg.guardTimeMs eff with
  | none => ⟨0, 0, 0, 0, false⟩
  | some (sd, txw) =>
    if toa > 0 && startOffset (assignedSubslot id eff) sd cfg.guardTimeMs + toa > slot then
      ⟨assignedSubslot id eff, startOffset (assignedSubslot id eff) sd cfg.guardTimeMs, sd, txw,
        false⟩
    else
      ⟨assignedSubslot id eff, startOffset (assignedSubslot id eff) sd cfg.guardTimeMs, sd, txw,
        true⟩

-- mirrors: src/protocols/lora_mesh/services/subslot_scheduler.cpp::SubslotScheduler::ComputeTiming
-- mirrors: src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::TrySendSubslottedMessage
/-- `SubslotScheduler::ComputeTiming` (subslot_scheduler.cpp:16-119). -/
def computeTiming (slot : UInt32) (cfg : SubslotConfig) (id : UInt16) (toa : UInt32) :
    SubslotTiming :=
  if cfg.numSubslots == 0 || slot == 0 then ⟨0, 0, 0, 0, false⟩
  else
    let eff : UInt8 :=
      if toa > 0 then searchSubslots slot cfg.guardTimeMs toa cfg.numSubslots.toNat
      else cfg.numSubslots
    timingFor slot cfg id toa eff

/-- `kRxProcessingMarginMs` (slot_tx_budget.hpp:16). -/
def kRxProcessingMarginMs : UInt64 := 20

-- mirrors: src/protocols/lora_mesh/services/slot_tx_budget.hpp::FitsInSlot
-- mirrors: src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::TrySendSubslottedMessage
/-- `FitsInSlot` (slot_tx_budget.hpp:35-40): the sum is formed in 64 bits. -/
def fitsInSlot (timeInSlot guard toa slot : UInt32) : Bool :=
  timeInSlot.toUInt64 + guard.toUInt64 + toa.toUInt64 + kRxProcessingMarginMs ≤ slot.toUInt64

/-! ### TX budget -/

/-- `FitsInSlot` is the exact inequality: the 64-bit sum cannot wrap, so a
    transmission it accepts ends at least 20 ms before the slot does. -/
theorem fitsInSlot_iff (t g toa slot : UInt32) :
    fitsInSlot t g toa slot = true ↔ t.toNat + g.toNat + toa.toNat + 20 ≤ slot.toNat := by
  have := t.toNat_lt; have := g.toNat_lt; have := toa.toNat_lt
  simp only [fitsInSlot, kRxProcessingMarginMs, decide_eq_true_eq, UInt64.le_iff_toNat_le,
    UInt64.toNat_add, UInt32.toNat_toUInt64, UInt64.toNat_ofNat, Nat.reducePow, Nat.reduceMod]
  omega

/-! ### Subslot layout -/

theorem trailingGuard_spec (slot tG : UInt32) (hlt : tG.toNat < slot.toNat)
    (hs : slot.toNat + 30 < 2 ^ 32) :
    (trailingGuard slot tG).toNat ≤ 30 ∧
    tG.toNat + (trailingGuard slot tG).toNat < slot.toNat := by
  have h10 : (slot / 10).toNat = slot.toNat / 10 := by simp [UInt32.toNat_div]
  have hb : (trailingBase slot).toNat ≤ 30 := by
    unfold trailingBase
    split <;> rename_i h1 <;>
      simp only [kTrailingGuardMs, UInt32.lt_iff_toNat_lt, h10, UInt32.toNat_ofNat, Nat.reducePow,
        Nat.reduceMod] at h1 ⊢ <;> omega
  unfold trailingGuard
  split <;> rename_i h2 <;>
    simp only [UInt32.le_iff_toNat_le, ge_iff_le, UInt32.toNat_add, UInt32.toNat_ofNat,
      Nat.reducePow, Nat.reduceMod, Nat.not_le] at h2 ⊢ <;> omega

/-- A feasible layout: `n` subslots of `guard + tx_window` fit in the slot,
    without any 32-bit wrap. Hypotheses: `n * guard` does not wrap (it would
    need a guard above 16 million ms) and the slot is below 2^32 - 30 ms. -/
theorem computeLayout_some (slot guard : UInt32) (n : UInt8) (sd txw : UInt32)
    (h : computeLayout slot guard n = some (sd, txw))
    (hn : n.toNat * guard.toNat < 2 ^ 32) (hs : slot.toNat + 30 < 2 ^ 32) :
    0 < n.toNat ∧ sd.toNat = guard.toNat + txw.toNat ∧ 0 < txw.toNat ∧
    n.toNat * sd.toNat ≤ slot.toNat := by
  have hTG : (n.toUInt32 * guard).toNat = n.toNat * guard.toNat := by
    rw [UInt32.toNat_mul, UInt8.toNat_toUInt32, Nat.mod_eq_of_lt hn]
  unfold computeLayout at h
  split at h
  · simp at h
  · rename_i hlt
    simp only [ge_iff_le, UInt32.le_iff_toNat_le, Nat.not_le] at hlt
    have htg := trailingGuard_spec slot (n.toUInt32 * guard) hlt hs
    split at h
    · simp at h
    · rename_i hz
      simp only [Option.some.injEq, Prod.mk.injEq] at h
      obtain ⟨hsd, htxw⟩ := h
      rw [htxw] at hsd hz
      have hav : (slot - n.toUInt32 * guard - trailingGuard slot (n.toUInt32 * guard)).toNat
          = slot.toNat - n.toNat * guard.toNat
            - (trailingGuard slot (n.toUInt32 * guard)).toNat := by
        have e1 : (slot - n.toUInt32 * guard).toNat = slot.toNat - n.toNat * guard.toNat := by
          rw [UInt32.toNat_sub_of_le _ _ (by simp only [UInt32.le_iff_toNat_le]; omega), hTG]
        rw [UInt32.toNat_sub_of_le _ _ (by simp only [UInt32.le_iff_toNat_le]; omega), e1]
      have htx : txw.toNat
          = (slot.toNat - n.toNat * guard.toNat
              - (trailingGuard slot (n.toUInt32 * guard)).toNat) / n.toNat := by
        rw [← htxw, UInt32.toNat_div, hav, UInt8.toNat_toUInt32]
      have hpos : 0 < txw.toNat := by
        rcases Nat.eq_zero_or_pos txw.toNat with h0 | h0
        · exfalso; apply hz
          simp only [beq_iff_eq]
          exact UInt32.toNat_inj.mp (by simpa using h0)
        · exact h0
      have hnpos : 0 < n.toNat := by
        rcases Nat.eq_zero_or_pos n.toNat with h0 | h0
        · rw [h0, Nat.div_zero] at htx; omega
        · exact h0
      have hmul : n.toNat * txw.toNat
          ≤ slot.toNat - n.toNat * guard.toNat
              - (trailingGuard slot (n.toUInt32 * guard)).toNat := by
        rw [htx]; exact Nat.mul_div_le _ _
      have hg : guard.toNat ≤ n.toNat * guard.toNat := Nat.le_mul_of_pos_left _ hnpos
      have ht : txw.toNat ≤ n.toNat * txw.toNat := Nat.le_mul_of_pos_left _ hnpos
      have hsdN : sd.toNat = guard.toNat + txw.toNat := by
        rw [← hsd, UInt32.toNat_add, Nat.mod_eq_of_lt (by omega)]
      refine ⟨hnpos, hsdN, hpos, ?_⟩
      rw [hsdN, Nat.mul_add]; omega

/-- A valid timing never reaches past its slot: the assigned subslot's whole
    TX window ends inside the slot, and the start offset is computed without
    wrap. -/
theorem timingFor_window_in_slot (slot : UInt32) (cfg : SubslotConfig) (id : UInt16)
    (toa : UInt32) (eff : UInt8)
    (hn : eff.toNat * cfg.guardTimeMs.toNat < 2 ^ 32) (hs : slot.toNat + 30 < 2 ^ 32)
    (hv : (timingFor slot cfg id toa eff).isValid = true) :
    (timingFor slot cfg id toa eff).assigned.toNat < eff.toNat ∧
    (timingFor slot cfg id toa eff).txStartOffsetMs.toNat
      = (timingFor slot cfg id toa eff).assigned.toNat
          * (timingFor slot cfg id toa eff).subslotDurationMs.toNat + cfg.guardTimeMs.toNat ∧
    (timingFor slot cfg id toa eff).subslotDurationMs.toNat
      = cfg.guardTimeMs.toNat + (timingFor slot cfg id toa eff).txWindowMs.toNat ∧
    (timingFor slot cfg id toa eff).txStartOffsetMs.toNat
      + (timingFor slot cfg id toa eff).txWindowMs.toNat ≤ slot.toNat := by
  unfold timingFor at hv ⊢
  cases hsome : computeLayout slot cfg.guardTimeMs eff with
  | none => rw [hsome] at hv; simp at hv
  | some p =>
    obtain ⟨sd, txw⟩ := p
    simp only [hsome] at hv ⊢
    obtain ⟨hnpos, hsd, hpos, hfit⟩ := computeLayout_some slot cfg.guardTimeMs eff sd txw hsome hn hs
    have he := eff.toNat_lt
    have hass : (assignedSubslot id eff).toNat < eff.toNat := by
      simp only [assignedSubslot, UInt16.toNat_toUInt8, UInt16.toNat_mod, UInt8.toNat_toUInt16]
      have := Nat.mod_lt id.toNat hnpos
      omega
    generalize assignedSubslot id eff = a at hass hv ⊢
    have hle : (a.toNat + 1) * sd.toNat ≤ eff.toNat * sd.toNat :=
      Nat.mul_le_mul_right _ (by omega)
    rw [Nat.add_mul, Nat.one_mul] at hle
    have hstart : (startOffset a sd cfg.guardTimeMs).toNat
        = a.toNat * sd.toNat + cfg.guardTimeMs.toNat := by
      unfold startOffset
      rw [UInt32.toNat_add, UInt32.toNat_mul, UInt8.toNat_toUInt32,
        Nat.mod_eq_of_lt (a := a.toNat * sd.toNat) (by omega), Nat.mod_eq_of_lt (by omega)]
    have hfin : (startOffset a sd cfg.guardTimeMs).toNat + txw.toNat ≤ slot.toNat := by omega
    split <;> exact ⟨hass, hstart, hsd, hfin⟩

/-- With a known time on air, a valid timing ends its transmission inside
    the slot. -/
theorem timingFor_toa_in_slot (slot : UInt32) (cfg : SubslotConfig) (id : UInt16)
    (toa : UInt32) (eff : UInt8)
    (hn : eff.toNat * cfg.guardTimeMs.toNat < 2 ^ 32) (hs : slot.toNat + 30 < 2 ^ 32)
    (htoa : 0 < toa.toNat) (hw : slot.toNat + toa.toNat < 2 ^ 32)
    (hv : (timingFor slot cfg id toa eff).isValid = true) :
    (timingFor slot cfg id toa eff).txStartOffsetMs.toNat + toa.toNat ≤ slot.toNat := by
  have hend := (timingFor_window_in_slot slot cfg id toa eff hn hs hv).2.2.2
  unfold timingFor at hv hend ⊢
  cases hsome : computeLayout slot cfg.guardTimeMs eff with
  | none => rw [hsome] at hv; simp at hv
  | some p =>
    obtain ⟨sd, txw⟩ := p
    simp only [hsome] at hv hend ⊢
    split at hv
    · simp at hv
    · rename_i hc
      simp only [hc] at hend ⊢
      simp only [Bool.and_eq_true, decide_eq_true_eq, gt_iff_lt, UInt32.lt_iff_toNat_lt,
        UInt32.toNat_add, UInt32.toNat_ofNat, not_and, Nat.not_lt] at hc
      have := hc (by simpa using htoa)
      simp only [Bool.false_eq_true, ite_false] at hend ⊢
      rw [Nat.mod_eq_of_lt (by omega)] at this
      exact this

/-- The original search also returns a count between 1 and the configured
    one. -/
theorem search_le (slot guard toa : UInt32) :
    ∀ n : Nat, n < 256 → (searchSubslots slot guard toa n).toNat ≤ max n 1 := by
  intro n
  induction n with
  | zero => intro _; simp [searchSubslots]
  | succ n ih =>
    intro hn
    have ih' := ih (by omega)
    have hcast : ((n + 1).toUInt8).toNat = n + 1 := by
      simp only [Nat.toUInt8, UInt8.toNat_ofNat']; omega
    unfold searchSubslots
    split
    · split
      · rw [hcast]; omega
      · omega
    · omega

/-- `ComputeTiming` as shipped: a valid timing has its TX window inside the
    slot, and with a known time on air the transmission ends inside the slot.
    Hypotheses: `num_subslots * guard_time_ms` below 2^32, slot below
    2^32 - 30 ms, `slot + toa` below 2^32. -/
theorem computeTiming_in_slot (slot : UInt32) (cfg : SubslotConfig) (id : UInt16) (toa : UInt32)
    (hn : cfg.numSubslots.toNat * cfg.guardTimeMs.toNat < 2 ^ 32) (hs : slot.toNat + 30 < 2 ^ 32)
    (hw : slot.toNat + toa.toNat < 2 ^ 32)
    (hv : (computeTiming slot cfg id toa).isValid = true) :
    (computeTiming slot cfg id toa).txStartOffsetMs.toNat
        + (computeTiming slot cfg id toa).txWindowMs.toNat ≤ slot.toNat ∧
    (0 < toa.toNat →
      (computeTiming slot cfg id toa).txStartOffsetMs.toNat + toa.toNat ≤ slot.toNat) := by
  unfold computeTiming at hv ⊢
  split at hv
  · simp at hv
  · rename_i hguard
    simp only [hguard, Bool.false_eq_true, ite_false] at hv ⊢
    have hsl := search_le slot cfg.guardTimeMs toa cfg.numSubslots.toNat cfg.numSubslots.toNat_lt
    generalize hE : (if toa > 0 then searchSubslots slot cfg.guardTimeMs toa cfg.numSubslots.toNat
      else cfg.numSubslots) = e at *
    have hen : e.toNat * cfg.guardTimeMs.toNat < 2 ^ 32 := by
      have h1 : e.toNat ≤ cfg.numSubslots.toNat ∨ e.toNat ≤ 1 := by
        rw [← hE]; split <;> omega
      rcases h1 with h1 | h1
      · exact Nat.lt_of_le_of_lt (Nat.mul_le_mul_right _ h1) hn
      · have := cfg.guardTimeMs.toNat_lt
        have : e.toNat * cfg.guardTimeMs.toNat ≤ 1 * cfg.guardTimeMs.toNat :=
          Nat.mul_le_mul_right _ h1
        omega
    exact ⟨(timingFor_window_in_slot slot cfg id toa e hen hs hv).2.2.2,
      fun htoa => timingFor_toa_in_slot slot cfg id toa e hen hs htoa hw hv⟩

/-! ### Defect: the chosen subslot count can be too large for the message -/

/-- Slot 1000 ms, 5 subslots, guard 10 ms (the validator's minimum), message
    of 200 ms. `ComputeTiming` keeps all 5 subslots although each TX window is
    only 184 ms. The header comment and the unit test `LowToaKeepsAllSubslots`
    ("each subslot window holds the message") promise the opposite. -/
theorem defect_subslot_window_shorter_than_toa :
    let t := computeTiming 1000 ⟨5, 10⟩ 0 200
    t.isValid = true ∧ t.txWindowMs = 184 ∧ t.subslotDurationMs = 194 ∧ t.txWindowMs < 200 := by
  decide

/-- Consequence: neighbouring subslots overlap. The node in subslot 0
    transmits from 10 ms to 210 ms, the node in subslot 1 starts at 204 ms. -/
theorem defect_subslot_overlap :
    let t0 := computeTiming 1000 ⟨5, 10⟩ 0 200
    let t1 := computeTiming 1000 ⟨5, 10⟩ 1 200
    t0.isValid = true ∧ t1.isValid = true ∧
    t0.txStartOffsetMs = 10 ∧ t1.txStartOffsetMs = 204 ∧
    t1.txStartOffsetMs < t0.txStartOffsetMs + 200 := by
  decide

/-- Same root cause with the default guard of 50 ms: slot 1000 ms, message
    of 170 ms. The timing of the last subslot is reported valid (826 + 170 <=
    1000) but `FitsInSlot` then refuses it for the 20 ms processing margin,
    even when the node is on time. The caller
    (`TrySendSubslottedMessage`, lora_mesh_protocol.cpp:1483-1511) falls back
    to sending at once, with no guard time and outside its subslot. -/
theorem defect_subslot_valid_but_never_fits :
    let t := computeTiming 1000 ⟨5, 50⟩ 4 170
    t.isValid = true ∧ t.txStartOffsetMs = 826 ∧ t.txWindowMs = 144 ∧
    fitsInSlot 0 t.txStartOffsetMs 170 1000 = false ∧
    fitsInSlot 0 0 170 1000 = true := by
  decide

/-! ### Fixed variant: a subslot count is kept only if its window holds the message -/

/-- Proposed search: accept `n` only when `toa <= tx_window`. -/
def searchSubslotsFixed (slot guard toa : UInt32) : Nat → UInt8
  | 0 => 1
  | n + 1 =>
    match computeLayout slot guard (n + 1).toUInt8 with
    | some (_, txw) =>
      if toa ≤ txw then (n + 1).toUInt8 else searchSubslotsFixed slot guard toa n
    | none => searchSubslotsFixed slot guard toa n

/-- `ComputeTiming` with the proposed search. -/
def computeTimingFixed (slot : UInt32) (cfg : SubslotConfig) (id : UInt16) (toa : UInt32) :
    SubslotTiming :=
  if cfg.numSubslots == 0 || slot == 0 then ⟨0, 0, 0, 0, false⟩
  else
    let eff : UInt8 :=
      if toa > 0 then searchSubslotsFixed slot cfg.guardTimeMs toa cfg.numSubslots.toNat
      else cfg.numSubslots
    timingFor slot cfg id toa eff

/-- The fixed search returns either 1 (nothing fits, transmit at slot start)
    or a count whose TX window holds the message. It never exceeds the
    configured count. -/
theorem searchFixed_spec (slot guard toa : UInt32) :
    ∀ n : Nat, n < 256 →
      (searchSubslotsFixed slot guard toa n).toNat ≤ max n 1 ∧
      (searchSubslotsFixed slot guard toa n = 1 ∨
        ∃ sd txw, computeLayout slot guard (searchSubslotsFixed slot guard toa n) = some (sd, txw)
          ∧ toa.toNat ≤ txw.toNat) := by
  intro n
  induction n with
  | zero => intro _; simp [searchSubslotsFixed]
  | succ n ih =>
    intro hn
    have ih' := ih (by omega)
    have hcast : ((n + 1).toUInt8).toNat = n + 1 := by
      simp only [Nat.toUInt8, UInt8.toNat_ofNat']; omega
    unfold searchSubslotsFixed
    split
    · rename_i sd txw hsome
      split
      · rename_i hle
        refine ⟨by rw [hcast]; omega, Or.inr ⟨sd, txw, hsome, ?_⟩⟩
        simpa [UInt32.le_iff_toNat_le] using hle
      · exact ⟨by omega, ih'.2⟩
    · exact ⟨by omega, ih'.2⟩

/-- Fixed: with a known time on air, a valid timing in any subslot other
    than the first has a TX window that holds the message. -/
theorem fixed_subslot_window_holds_toa (slot : UInt32) (cfg : SubslotConfig) (id : UInt16)
    (toa : UInt32) (htoa : 0 < toa.toNat)
    (hv : (computeTimingFixed slot cfg id toa).isValid = true)
    (hsub : (computeTimingFixed slot cfg id toa).assigned ≠ 0) :
    toa.toNat ≤ (computeTimingFixed slot cfg id toa).txWindowMs.toNat := by
  unfold computeTimingFixed at hv hsub ⊢
  split at hv
  · simp at hv
  · rename_i hguard
    have htoa' : toa > 0 := by simpa [UInt32.lt_iff_toNat_lt] using htoa
    simp only [hguard, htoa', ite_true, Bool.false_eq_true, ite_false] at hv hsub ⊢
    have hspec := searchFixed_spec slot cfg.guardTimeMs toa cfg.numSubslots.toNat
      cfg.numSubslots.toNat_lt
    generalize searchSubslotsFixed slot cfg.guardTimeMs toa cfg.numSubslots.toNat = e at *
    rcases hspec.2 with h1 | ⟨sd, txw, hsome, hle⟩
    · exfalso; apply hsub
      subst h1
      have hz : ∀ x : UInt16, assignedSubslot x 1 = 0 := by
        intro x; apply UInt8.toNat_inj.mp; simp [assignedSubslot]
      unfold timingFor
      cases computeLayout slot cfg.guardTimeMs 1 with
      | none => rfl
      | some p => simp only [hz]; split <;> rfl
    · unfold timingFor
      simp only [hsome]
      split <;> exact hle

/-- Both nodes of a slot compute the same layout. -/
theorem timingFor_same_layout (slot : UInt32) (cfg : SubslotConfig) (id1 id2 : UInt16)
    (toa : UInt32) (e : UInt8) :
    (timingFor slot cfg id1 toa e).subslotDurationMs
      = (timingFor slot cfg id2 toa e).subslotDurationMs := by
  unfold timingFor
  cases computeLayout slot cfg.guardTimeMs e with
  | none => rfl
  | some p => simp only []; split <;> split <;> rfl

/-- Fixed: two nodes that get valid timings in different subslots of the
    same slot, for messages of the same time on air, do not overlap. The
    earlier transmission ends at least one guard time before the later one
    starts. -/
theorem fixed_subslots_do_not_overlap (slot : UInt32) (cfg : SubslotConfig) (id1 id2 : UInt16)
    (toa : UInt32) (htoa : 0 < toa.toNat)
    (hn : cfg.numSubslots.toNat * cfg.guardTimeMs.toNat < 2 ^ 32) (hs : slot.toNat + 30 < 2 ^ 32)
    (hv1 : (computeTimingFixed slot cfg id1 toa).isValid = true)
    (hv2 : (computeTimingFixed slot cfg id2 toa).isValid = true)
    (hlt : (computeTimingFixed slot cfg id1 toa).assigned.toNat
            < (computeTimingFixed slot cfg id2 toa).assigned.toNat) :
    (computeTimingFixed slot cfg id1 toa).txStartOffsetMs.toNat + toa.toNat
        + cfg.guardTimeMs.toNat
      ≤ (computeTimingFixed slot cfg id2 toa).txStartOffsetMs.toNat := by
  have hsub : (computeTimingFixed slot cfg id2 toa).assigned ≠ 0 := by
    intro h; rw [h] at hlt; simp at hlt
  have hwin := fixed_subslot_window_holds_toa slot cfg id2 toa htoa hv2 hsub
  unfold computeTimingFixed at hv1 hv2 hlt hwin ⊢
  split at hv1
  · simp at hv1
  · rename_i hguard
    have htoa' : toa > 0 := by simpa [UInt32.lt_iff_toNat_lt] using htoa
    simp only [hguard, htoa', ite_true, Bool.false_eq_true, ite_false] at hv1 hv2 hlt hwin ⊢
    have hspec := searchFixed_spec slot cfg.guardTimeMs toa cfg.numSubslots.toNat
      cfg.numSubslots.toNat_lt
    generalize searchSubslotsFixed slot cfg.guardTimeMs toa cfg.numSubslots.toNat = e at *
    have hen : e.toNat * cfg.guardTimeMs.toNat < 2 ^ 32 := by
      have h1 : e.toNat ≤ cfg.numSubslots.toNat ∨ e.toNat ≤ 1 := by omega
      rcases h1 with h1 | h1
      · exact Nat.lt_of_le_of_lt (Nat.mul_le_mul_right _ h1) hn
      · have := cfg.guardTimeMs.toNat_lt
        have : e.toNat * cfg.guardTimeMs.toNat ≤ 1 * cfg.guardTimeMs.toNat :=
          Nat.mul_le_mul_right _ h1
        omega
    obtain ⟨_, s1, _, _⟩ := timingFor_window_in_slot slot cfg id1 toa e hen hs hv1
    obtain ⟨_, s2, d2, _⟩ := timingFor_window_in_slot slot cfg id2 toa e hen hs hv2
    rw [s1, s2, timingFor_same_layout slot cfg id1 id2 toa e]
    rw [timingFor_same_layout slot cfg id1 id2 toa e] at s1
    generalize (timingFor slot cfg id2 toa e).subslotDurationMs.toNat = sd at *
    generalize (timingFor slot cfg id1 toa e).assigned.toNat = a1 at *
    generalize (timingFor slot cfg id2 toa e).assigned.toNat = a2 at *
    have : (a1 + 1) * sd ≤ a2 * sd := Nat.mul_le_mul_right _ (by omega)
    rw [Nat.add_mul, Nat.one_mul] at this
    omega

/-- The fix changes nothing in the cases the existing unit tests pin down:
    `HighToaCollapsesToSingleSubslot`, `LowToaKeepsAllSubslots`,
    `ModerateToaCapsSubslotCount`, `ToaLargerThanSlotIsInfeasible`. -/
theorem fixed_agrees_on_existing_tests :
    computeTimingFixed 2850 ⟨5, 10⟩ 0x006C 2107 = computeTiming 2850 ⟨5, 10⟩ 0x006C 2107 ∧
    computeTimingFixed 1000 ⟨5, 10⟩ 4 100 = computeTiming 1000 ⟨5, 10⟩ 4 100 ∧
    computeTimingFixed 1000 ⟨5, 10⟩ 3 300 = computeTiming 1000 ⟨5, 10⟩ 3 300 ∧
    computeTimingFixed 1000 ⟨5, 10⟩ 0 1200 = computeTiming 1000 ⟨5, 10⟩ 0 1200 := by
  decide

/-- And it repairs the two witnesses: 200 ms messages get 4 subslots of 232
    ms, and the 170 ms message with a 50 ms guard gets 4 subslots whose last
    transmission passes `FitsInSlot`. -/
theorem fixed_subslot_witnesses :
    (computeTimingFixed 1000 ⟨5, 10⟩ 0 200).txWindowMs = 232 ∧
    (computeTimingFixed 1000 ⟨5, 10⟩ 1 200).txStartOffsetMs = 252 ∧
    (let t := computeTimingFixed 1000 ⟨5, 50⟩ 3 170
     t.isValid = true ∧ fitsInSlot 0 t.txStartOffsetMs 170 1000 = true) := by
  decide

end LoRaMesher.Slots
