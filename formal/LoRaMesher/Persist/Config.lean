/-
  LoRaMesher.Persist.Config
  The configuration validators and the arithmetic that depends on what they
  accept.

  C++ mirrored: `LoRaMeshProtocolConfig::Validate`, `ValidateDeepSleepPolicy`
  (`src/types/configurations/protocol_configuration.hpp:663-715`),
  `DeepSleepPolicy::SleepClockAllowanceMs`, `WakeMarginMs`
  (`src/types/power/power_types.hpp:88-113`), the sleep length test of
  `LoRaMeshProtocol::TryDeepSleep` (`lora_mesh_protocol.cpp:1817-1824`),
  `RadioConfig::IsValid` integer part and `GetMaxPacketSizeForSf`
  (`src/types/configurations/radio_configuration.cpp:125-159, 193-198`), the
  data band size of `SlotScheduler::ComputeBandSizes`
  (`slot_scheduler.cpp:115-119`).

  The float fields (frequency, bandwidth, duty cycle, sleep fraction) are not
  modelled: Lean cannot compute with `Float` inside a proof.
-/
import LoRaMesher.Persist.Snapshot

namespace LoRaMesher.Persist

/-- `power::DeepSleepPolicy`. -/
structure DeepSleepPolicy where
  enabled : Bool := false
  minSleepMs : UInt32 := 30000
  bootTimeMs : UInt32 := 1200
  clockDriftPpm : UInt32 := 10000
  calibratedDriftPpm : UInt32 := 3000

/-- The integer fields of `LoRaMeshProtocolConfig`, with the defaults of its
constructor. -/
structure MeshConfig where
  nodeAddress : UInt16 := 0
  helloIntervalMs : UInt32 := 60000
  routeTimeoutMs : UInt32 := 180000
  maxHops : UInt8 := 5
  maxPacketSize : UInt8 := 255
  defaultDataSlots : UInt8 := 2
  joiningTimeoutMs : UInt32 := 30000
  maxNetworkNodes : UInt8 := 50
  guardTimeMs : UInt32 := 50
  wakeUpGuardMs : UInt32 := 20
  maxDataSlots : UInt8 := 100
  isNetworkManagerRole : Bool := false
  deepSleep : DeepSleepPolicy := {}

-- mirrors: src/types/configurations/protocol_configuration.hpp::LoRaMeshProtocolConfig::ValidateDeepSleepPolicy
/-- `ValidateDeepSleepPolicy` returns the empty string. -/
def deepSleepAccepted (c : MeshConfig) : Bool :=
  if !c.deepSleep.enabled then true
  else if c.isNetworkManagerRole then false
  else if c.deepSleep.minSleepMs < 1000 then false
  else if c.deepSleep.bootTimeMs > 60000 then false
  else if c.deepSleep.clockDriftPpm > 100000 || c.deepSleep.calibratedDriftPpm > 100000 then false
  else true

-- mirrors: src/types/configurations/protocol_configuration.hpp::LoRaMeshProtocolConfig::Validate
/-- `LoRaMeshProtocolConfig::Validate` returns the empty string. -/
def accepted (c : MeshConfig) : Bool :=
  if c.nodeAddress != 0 && !isUnicastAddress c.nodeAddress then false
  else if c.helloIntervalMs < 5000 then false
  else if c.helloIntervalMs > 3600000 then false
  else if c.routeTimeoutMs ≤ c.helloIntervalMs then false
  else if c.maxHops == 0 then false
  else if c.maxHops > 16 then false
  else if c.guardTimeMs < 10 then false
  else if c.guardTimeMs > 500 then false
  else if c.wakeUpGuardMs > 500 then false
  else deepSleepAccepted c

/-! ## Deep sleep margin -/

-- mirrors: src/types/power/power_types.hpp::DeepSleepPolicy::SleepClockAllowanceMs
/-- `SleepClockAllowanceMs`: `ceil(until * ppm / 10^6)` in 64 bits, saturated
to 32 bits. -/
def sleepClockAllowanceMs (p : DeepSleepPolicy) (untilActiveMs : UInt32) (calibrated : Bool) :
    UInt32 :=
  let ppm : UInt64 := (if calibrated then p.calibratedDriftPpm else p.clockDriftPpm).toUInt64
  let drift : UInt64 := (untilActiveMs.toUInt64 * ppm + 999999) / 1000000
  (if drift ≤ 0xFFFFFFFF then drift else 0xFFFFFFFF).toUInt32

-- mirrors: src/types/power/power_types.hpp::DeepSleepPolicy::WakeMarginMs
/-- `WakeMarginMs`: boot time, wake-up guard and the clock allowance, in 64
bits, saturated to 32 bits. -/
def wakeMarginMs (p : DeepSleepPolicy) (untilActiveMs wakeUpGuardMs : UInt32) (calibrated : Bool) :
    UInt32 :=
  let m : UInt64 := p.bootTimeMs.toUInt64 + wakeUpGuardMs.toUInt64 +
    (sleepClockAllowanceMs p untilActiveMs calibrated).toUInt64
  (if m ≤ 0xFFFFFFFF then m else 0xFFFFFFFF).toUInt32

-- mirrors: src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::TryDeepSleep
/-- The sleep length `TryDeepSleep` computes, or `none` when the run is too
short (`until_active_ms <= margin || until_active_ms - margin < min_sleep_ms`). -/
def deepSleepLength (c : MeshConfig) (untilActiveMs : UInt32) (calibrated : Bool) : Option UInt32 :=
  let margin := wakeMarginMs c.deepSleep untilActiveMs c.wakeUpGuardMs calibrated
  if untilActiveMs ≤ margin || untilActiveMs - margin < c.deepSleep.minSleepMs then none
  else some (untilActiveMs - margin)

/-- Under an accepted configuration the wake margin never saturates: it is the
exact sum `boot + guard + ceil(until * ppm / 10^6)`. -/
theorem wakeMargin_exact (c : MeshConfig) (untilActiveMs : UInt32) (calibrated : Bool)
    (h : accepted c = true) (he : c.deepSleep.enabled = true) :
    (wakeMarginMs c.deepSleep untilActiveMs c.wakeUpGuardMs calibrated).toNat =
      c.deepSleep.bootTimeMs.toNat + c.wakeUpGuardMs.toNat +
      (untilActiveMs.toNat *
        (if calibrated then c.deepSleep.calibratedDriftPpm else c.deepSleep.clockDriftPpm).toNat
        + 999999) / 1000000 := by
  have k1 : (500 : UInt32).toNat = 500 := rfl
  have k2 : (60000 : UInt32).toNat = 60000 := rfl
  have k3 : (100000 : UInt32).toNat = 100000 := rfl
  have hw : c.wakeUpGuardMs.toNat ≤ 500 := by
    rw [← k1, ← UInt32.le_iff_toNat_le]
    rw [← UInt32.not_lt]
    intro hcon
    simp [accepted, hcon] at h
  have hb : c.deepSleep.bootTimeMs.toNat ≤ 60000 := by
    rw [← k2, ← UInt32.le_iff_toNat_le]
    rw [← UInt32.not_lt]
    intro hcon
    simp [accepted, deepSleepAccepted, he, hcon] at h
  have hp : c.deepSleep.clockDriftPpm.toNat ≤ 100000 ∧
      c.deepSleep.calibratedDriftPpm.toNat ≤ 100000 := by
    rw [← k3, ← UInt32.le_iff_toNat_le, ← UInt32.le_iff_toNat_le]
    rw [← UInt32.not_lt, ← UInt32.not_lt]
    constructor <;> intro hcon <;> simp [accepted, deepSleepAccepted, he, hcon] at h
  have hu := untilActiveMs.toNat_lt
  generalize hppm : (if calibrated then c.deepSleep.calibratedDriftPpm
    else c.deepSleep.clockDriftPpm) = ppm
  have hppm' : ppm.toNat ≤ 100000 := by
    rw [← hppm]; cases calibrated <;> simp <;> omega
  have hprod : untilActiveMs.toNat * ppm.toNat ≤ 4294967295 * 100000 :=
    Nat.mul_le_mul (by omega) hppm'
  have hdrift : (untilActiveMs.toNat * ppm.toNat + 999999) / 1000000 ≤ 429496730 := by omega
  have ea : (sleepClockAllowanceMs c.deepSleep untilActiveMs calibrated).toNat =
      (untilActiveMs.toNat * ppm.toNat + 999999) / 1000000 := by
    unfold sleepClockAllowanceMs
    simp only [hppm]
    have ed : ((untilActiveMs.toUInt64 * ppm.toUInt64 + 999999) / 1000000).toNat =
        (untilActiveMs.toNat * ppm.toNat + 999999) / 1000000 := by
      rw [UInt64.toNat_div, UInt64.toNat_add, UInt64.toNat_mul]
      simp only [UInt32.toNat_toUInt64]
      show ((untilActiveMs.toNat * ppm.toNat) % 2 ^ 64 + 999999) % 2 ^ 64 / 1000000 = _
      rw [Nat.mod_eq_of_lt (by omega), Nat.mod_eq_of_lt (by omega)]
    have hle : (untilActiveMs.toUInt64 * ppm.toUInt64 + 999999) / 1000000 ≤ 0xFFFFFFFF := by
      rw [UInt64.le_iff_toNat_le, ed]
      show _ ≤ 4294967295
      omega
    simp only [hle, ↓reduceIte]
    rw [UInt64.toNat_toUInt32, ed]
    omega
  unfold wakeMarginMs
  simp only
  have em : (c.deepSleep.bootTimeMs.toUInt64 + c.wakeUpGuardMs.toUInt64 +
      (sleepClockAllowanceMs c.deepSleep untilActiveMs calibrated).toUInt64).toNat =
      c.deepSleep.bootTimeMs.toNat + c.wakeUpGuardMs.toNat +
      (untilActiveMs.toNat * ppm.toNat + 999999) / 1000000 := by
    rw [UInt64.toNat_add, UInt64.toNat_add]
    simp only [UInt32.toNat_toUInt64, ea]
    omega
  have hle : c.deepSleep.bootTimeMs.toUInt64 + c.wakeUpGuardMs.toUInt64 +
      (sleepClockAllowanceMs c.deepSleep untilActiveMs calibrated).toUInt64 ≤ 0xFFFFFFFF := by
    rw [UInt64.le_iff_toNat_le, em]
    show _ ≤ 4294967295
    omega
  simp only [hle, ↓reduceIte]
  rw [UInt64.toNat_toUInt32, em]
  omega

/-- A deep sleep that `TryDeepSleep` starts lasts at least `min_sleep_ms`, and
the subtraction `until_active_ms - margin` does not wrap. -/
theorem deepSleepLength_sound (c : MeshConfig) (untilActiveMs sleepMs : UInt32)
    (calibrated : Bool) (h : deepSleepLength c untilActiveMs calibrated = some sleepMs) :
    c.deepSleep.minSleepMs.toNat ≤ sleepMs.toNat ∧
    sleepMs.toNat + (wakeMarginMs c.deepSleep untilActiveMs c.wakeUpGuardMs calibrated).toNat =
      untilActiveMs.toNat := by
  unfold deepSleepLength at h
  simp only at h
  split at h
  · cases h
  · rename_i hc
    injection h with h; subst h
    simp only [Bool.or_eq_true, decide_eq_true_eq, not_or, UInt32.lt_iff_toNat_lt,
      UInt32.le_iff_toNat_le] at hc
    obtain ⟨h1, h2⟩ := hc
    have hu := untilActiveMs.toNat_lt
    rw [UInt32.toNat_sub] at h2 ⊢
    omega

/-! ## Radio configuration -/

/-- Bandwidth class used by `GetMaxPacketSizeForSf`: `bw_khz >= 499.9`,
`bw_khz >= 249.9`, or lower. -/
inductive BwClass | wide500 | wide250 | narrow

-- mirrors: src/types/configurations/protocol_configuration.hpp::LoRaMeshProtocolConfig::ApplySfDerivedDefaults (called function)
-- mirrors: src/types/configurations/radio_configuration.cpp::RadioConfig::GetMaxPacketSizeForSf
/-- `RadioConfig::GetMaxPacketSizeForSf`. -/
def maxPacketSizeForSf (sf : UInt8) (bw : BwClass) : UInt8 :=
  let base : UInt32 := if sf == 7 || sf == 8 then 242 else if sf == 9 then 115 else 51
  let scaled : UInt32 := match bw with
    | .wide500 => base * 4
    | .wide250 => base * 2
    | .narrow => base
  let scaled := if scaled > 255 then 255 else scaled
  let scaled := if scaled < 1 then 1 else scaled
  scaled.toUInt8

/-- The cap is never zero: it lies in `[51, 255]` for every spreading factor
(valid or not) and bandwidth, so `ApplySfDerivedDefaults` never zeroes a
non-zero `max_packet_size`. -/
theorem maxPacketSizeForSf_range (sf : UInt8) (bw : BwClass) :
    51 ≤ (maxPacketSizeForSf sf bw).toNat ∧ (maxPacketSizeForSf sf bw).toNat ≤ 255 := by
  unfold maxPacketSizeForSf
  cases bw <;> simp only <;> split <;> (try split) <;> decide

/-! ## Fields the validator does not look at -/

/-- Data band size of `ComputeBandSizes`:
`min(control_slots * default_data_slots, max_data_slots)` cast to 8 bits. -/
def dataBandSlots (controlSlots defaultDataSlots maxDataSlots : UInt8) : UInt8 :=
  let prod : UInt16 := controlSlots.toUInt16 * defaultDataSlots.toUInt16
  (if prod ≤ maxDataSlots.toUInt16 then prod else maxDataSlots.toUInt16).toUInt8

/-- FRAGILE. `Validate()` accepts a configuration with no data slots, no
members and a zero packet size: it does not read `default_data_slots`,
`max_data_slots`, `max_network_nodes`, `max_packet_size` or
`joining_timeout_ms` at all. -/
theorem defect_validator_accepts_degenerate :
    accepted { defaultDataSlots := 0, maxDataSlots := 0, maxNetworkNodes := 0,
               maxPacketSize := 0, joiningTimeoutMs := 0 } = true := by decide +kernel

/-- With `default_data_slots = 0` (or `max_data_slots = 0`) the data band of
the superframe is empty for every network size: no node ever owns a TX data
slot. The division `k / default_data_slots` of `slot_scheduler.cpp:302` is
not reached, because its loop runs over this empty band. -/
theorem zero_data_slots_empty_band (controlSlots maxDataSlots : UInt8) :
    dataBandSlots controlSlots 0 maxDataSlots = 0 ∧ dataBandSlots controlSlots 2 0 = 0 := by
  constructor
  · unfold dataBandSlots
    simp only
    have : controlSlots.toUInt16 * (0 : UInt8).toUInt16 = 0 := by
      show controlSlots.toUInt16 * 0 = 0
      apply UInt16.toNat_inj.mp; rw [UInt16.toNat_mul]; rfl
    rw [this]
    have : (0 : UInt16) ≤ maxDataSlots.toUInt16 := by
      rw [UInt16.le_iff_toNat_le]; exact Nat.zero_le _
    simp only [this, ↓reduceIte]; rfl
  · unfold dataBandSlots
    simp only
    split
    · rename_i h
      rw [UInt16.le_iff_toNat_le] at h
      have h0 : ((0 : UInt8).toUInt16).toNat = 0 := rfl
      rw [h0] at h
      apply UInt8.toNat_inj.mp
      rw [UInt16.toNat_toUInt8]
      have : (0 : UInt8).toNat = 0 := rfl
      omega
    · rfl

/-- The validator with the missing lower bounds. -/
def acceptedFixed (c : MeshConfig) : Bool :=
  accepted c && c.defaultDataSlots != 0 && c.maxDataSlots != 0 &&
  decide (c.maxNetworkNodes ≥ 2) && decide (c.maxPacketSize ≥ 13)

/-- FIXED. Every configuration the stricter validator accepts gives a network
of one manager and one member a non-empty data band. -/
theorem fixed_validator_accepts_degenerate (c : MeshConfig) (h : acceptedFixed c = true) :
    dataBandSlots 2 c.defaultDataSlots c.maxDataSlots ≠ 0 := by
  simp only [acceptedFixed, Bool.and_eq_true, bne_iff_ne, ne_eq, decide_eq_true_eq] at h
  obtain ⟨⟨⟨⟨_, hd⟩, hm⟩, _⟩, _⟩ := h
  have hd' : c.defaultDataSlots.toNat ≠ 0 := fun e => hd (UInt8.toNat_inj.mp e)
  have hm' : c.maxDataSlots.toNat ≠ 0 := fun e => hm (UInt8.toNat_inj.mp e)
  have hdl := c.defaultDataSlots.toNat_lt
  have hml := c.maxDataSlots.toNat_lt
  intro e
  have e' := congrArg UInt8.toNat e
  unfold dataBandSlots at e'
  simp only at e'
  have ep : ((2 : UInt8).toUInt16 * c.defaultDataSlots.toUInt16).toNat =
      2 * c.defaultDataSlots.toNat := by
    rw [UInt16.toNat_mul, UInt8.toNat_toUInt16, UInt8.toNat_toUInt16]
    show (2 * c.defaultDataSlots.toNat) % 65536 = _
    omega
  split at e'
  · rename_i hle
    rw [UInt16.le_iff_toNat_le, ep, UInt8.toNat_toUInt16] at hle
    rw [UInt16.toNat_toUInt8, ep] at e'
    have : (0 : UInt8).toNat = 0 := rfl
    omega
  · rw [UInt16.toNat_toUInt8, UInt8.toNat_toUInt16] at e'
    have : (0 : UInt8).toNat = 0 := rfl
    omega

end LoRaMesher.Persist
