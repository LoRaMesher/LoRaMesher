/-
  LoRaMesher.Routing.Arith
  Arithmetic of the metric, of the timers and of the link quality.
-/
import LoRaMesher.Routing.Model

namespace LoRaMesher.Routing

/-! ## Route cost (NNR:211-222) -/

/-- The cost is exactly `min (hop * 65536 / quality) 65535`: the 32-bit
    product does not overflow and the cast to 16 bits loses nothing. -/
theorem routeCost_toNat (h q : UInt8) (hq : q ≠ 0) :
    (routeCost h q).toNat = min (h.toNat * 65536 / q.toNat) 65535 := by
  have hq' : q.toNat ≠ 0 := fun h0 => hq (UInt8.toNat_inj.mp h0)
  have hh := h.toNat_lt
  have hqlt := q.toNat_lt
  have hmul : h.toNat * 65536 < 4294967296 := by omega
  have hdiv : h.toNat * 65536 / q.toNat ≤ h.toNat * 65536 := Nat.div_le_self _ _
  unfold routeCost
  have : (q == 0) = false := by simpa using hq
  simp only [this, Bool.false_eq_true, ↓reduceIte]
  have e1 : (h.toUInt32 * 65536 / q.toUInt32).toNat = h.toNat * 65536 / q.toNat := by
    simp [UInt32.toNat_div, UInt32.toNat_mul, Nat.mod_eq_of_lt hmul]
  have hmin : min (h.toUInt32 * 65536 / q.toUInt32) 65535 =
      if h.toUInt32 * 65536 / q.toUInt32 ≤ 65535 then h.toUInt32 * 65536 / q.toUInt32 else 65535 := rfl
  rw [hmin]
  by_cases hc : h.toUInt32 * 65536 / q.toUInt32 ≤ 65535
  · have hn : h.toNat * 65536 / q.toNat ≤ 65535 := by
      have := UInt32.le_iff_toNat_le.mp hc; rw [e1] at this; exact this
    simp only [hc, ↓reduceIte]
    rw [UInt32.toNat_toUInt16, e1]; omega
  · have hn : ¬ h.toNat * 65536 / q.toNat ≤ 65535 := by
      intro hle; apply hc; rw [UInt32.le_iff_toNat_le, e1]; exact hle
    simp only [hc, ↓reduceIte]
    show 65535 = _
    omega

/-- Quality 0 ("unknown") is never a usable route: it has the worst cost. -/
theorem routeCost_quality_zero (h : UInt8) : routeCost h 0 = 65535 := by
  simp [routeCost]

/-- Each hop costs at least 256: no real route can look better than a
    perfect path of the same length, and the cost never wraps. -/
theorem routeCost_ge_hops (h q : UInt8) : 256 * h.toNat ≤ (routeCost h q).toNat := by
  have hh := h.toNat_lt
  by_cases hq : q = 0
  · subst hq; rw [routeCost_quality_zero]; show 256 * h.toNat ≤ 65535; omega
  · rw [routeCost_toNat h q hq]
    have hqlt := q.toNat_lt
    have hq' : 0 < q.toNat := Nat.pos_of_ne_zero (fun h0 => hq (UInt8.toNat_inj.mp h0))
    have : 256 * h.toNat ≤ h.toNat * 65536 / q.toNat := by
      rw [Nat.le_div_iff_mul_le hq']
      calc 256 * h.toNat * q.toNat ≤ 256 * h.toNat * 256 := Nat.mul_le_mul_left _ (by omega)
        _ = h.toNat * 65536 := by omega
    omega

/-- More hops never cost less (same quality). -/
theorem routeCost_mono_hop (h1 h2 q : UInt8) (hle : h1 ≤ h2) :
    routeCost h1 q ≤ routeCost h2 q := by
  rw [UInt16.le_iff_toNat_le]
  by_cases hq : q = 0
  · subst hq; simp [routeCost_quality_zero]
  · rw [routeCost_toNat _ _ hq, routeCost_toNat _ _ hq]
    have hle' : h1.toNat ≤ h2.toNat := UInt8.le_iff_toNat_le.mp hle
    have : h1.toNat * 65536 / q.toNat ≤ h2.toNat * 65536 / q.toNat :=
      Nat.div_le_div_right (Nat.mul_le_mul_right _ hle')
    omega

/-- A better quality never costs more (same hops). -/
theorem routeCost_anti_quality (h q1 q2 : UInt8) (hq1 : q1 ≠ 0) (hle : q1 ≤ q2) :
    routeCost h q2 ≤ routeCost h q1 := by
  rw [UInt16.le_iff_toNat_le]
  have hle' : q1.toNat ≤ q2.toNat := UInt8.le_iff_toNat_le.mp hle
  have hq1' : 0 < q1.toNat := Nat.pos_of_ne_zero (fun h0 => hq1 (UInt8.toNat_inj.mp h0))
  have hq2 : q2 ≠ 0 := by
    intro h0; subst h0; simp at hle'; omega
  rw [routeCost_toNat _ _ hq1, routeCost_toNat _ _ hq2]
  have : h.toNat * 65536 / q2.toNat ≤ h.toNat * 65536 / q1.toNat :=
    Nat.div_le_div_left hle' hq1'
  omega

/-- FRAGILE. A hop count of 0 has cost 0, better than any real route.
    `UpdateRoute` (DV:76) only rejects `hop_count > max_hops_`. -/
theorem fragile_routeCost_hop_zero (q : UInt8) (hq : q ≠ 0) : routeCost 0 q = 0 := by
  rw [← UInt16.toNat_inj, routeCost_toNat 0 q hq]; simp

/-- FRAGILE. `UpdateRouteEntry` (NS:583) computes `hop_count + 1` in 8 bits:
    255 becomes 0 and passes the hop limit. -/
theorem fragile_hop_increment_wraps : ((255 : UInt8) + 1 = 0) ∧ ¬ ((255 : UInt8) + 1 > (5 : UInt8)) := by
  decide

/-- In `ProcessRoutingTableMessage` the increment cannot wrap: the entry is
    skipped when `hop_count >= 255` (DV:1011). -/
theorem hopViaSource_no_wrap (h : UInt8) (hh : ¬ h ≥ 255) : (h + 1).toNat = h.toNat + 1 := by
  have h1 := h.toNat_lt
  have h2 : h.toNat < 255 := by
    have : ¬ (255 : UInt8).toNat ≤ h.toNat := fun hc => hh (UInt8.le_iff_toNat_le.mpr hc)
    simpa using this
  rw [UInt8.toNat_add]; simp; omega

/-! ## Aging timer (NNR:196-199) -/

/-- The expiry test is correct across the wrap of the 32-bit millisecond
    counter: if `e` ms (below 2^32) passed since `last_seen`, the entry is
    expired exactly when `e > timeout`. -/
theorem isExpired_wrap_correct (n : Node) (e timeout : UInt32) :
    n.isExpired (n.lastSeen + e) timeout = decide (e > timeout) := by
  unfold Node.isExpired
  have : n.lastSeen + e - n.lastSeen = e := by
    rw [UInt32.add_comm, UInt32.add_sub_cancel]
  rw [this]

/-- FRAGILE. The test assumes `last_seen` is not ahead of `current_time`.
    A `last_seen` 1 ms ahead makes the entry look 49.7 days old. -/
theorem fragile_isExpired_last_seen_ahead :
    ({ lastSeen := 1001 } : Node).isExpired 1000 300000 = true := by decide

/-! ## Link quality stays in range (NNR:15-152)

  Each cast to `uint8_t` in the firmware is modelled by `Nat.toUInt8`
  (reduction modulo 256). The lemmas below show the value cast is below 256,
  so no cast truncates. -/

/-- NNR:82-83, EWMA decay. -/
theorem ewma_decay_in_range (alpha ewma : UInt8) :
    (256 - alpha.toNat) * ewma.toNat / 256 ≤ ewma.toNat := by
  have h1 : (256 - alpha.toNat) * ewma.toNat ≤ 256 * ewma.toNat :=
    Nat.mul_le_mul_right _ (by omega)
  have := Nat.div_le_div_right (c := 256) h1
  omega

/-- NNR:106-109, EWMA boost. -/
theorem ewma_boost_in_range (alpha ewma : UInt8) :
    (alpha.toNat * 255 + (256 - alpha.toNat) * ewma.toNat) / 256 ≤ 255 := by
  have ha := alpha.toNat_lt
  have he := ewma.toNat_lt
  have h1 : (256 - alpha.toNat) * ewma.toNat ≤ (256 - alpha.toNat) * 255 :=
    Nat.mul_le_mul_left _ (by omega)
  have h2 : alpha.toNat * 255 + (256 - alpha.toNat) * ewma.toNat ≤ 65280 := by omega
  have := Nat.div_le_div_right (c := 256) h2
  omega

/-- NNR:126-130, remote quality blend, for both values of alpha. The result
    lies between the two inputs, so it cannot overshoot. -/
theorem remote_blend_in_range (alpha : Nat) (ha : alpha = 51 ∨ alpha = 192) (quality remote : UInt8) :
    (alpha * quality.toNat + (256 - alpha) * remote.toNat) / 256 ≤ max quality.toNat remote.toNat := by
  have hq := quality.toNat_lt
  have hr := remote.toNat_lt
  rcases ha with rfl | rfl <;> omega

/-- NNR:35-38, the weighted bottleneck of two qualities. -/
theorem bottleneck_in_range (localQ remote : UInt8) :
    ((min localQ remote).toNat * 7 + (localQ.toNat + remote.toNat) / 2 * 3) / 10 ≤ 255 := by
  have hl := localQ.toNat_lt
  have hr := remote.toNat_lt
  have hm := (min localQ remote).toNat_lt
  omega

/-! ## Sliding window PDR (PDR) -/

theorem popCountGo_zero (f : Nat) : popCountGo f 0 = 0 := by
  induction f with
  | zero => rfl
  | succ f ih => simp [popCountGo, ih]

/-- A number below 2^k has at most k bits set. -/
theorem popCountGo_le (f : Nat) : ∀ (k n : Nat), n < 2 ^ k → popCountGo f n ≤ k := by
  induction f with
  | zero => intro k n _; simp [popCountGo]
  | succ f ih =>
    intro k n hn
    cases k with
    | zero =>
      have : n = 0 := by simpa using hn
      subst this; simp [popCountGo_zero]
    | succ k =>
      have h2 : n / 2 < 2 ^ k := by
        rw [Nat.pow_succ] at hn; omega
      have := ih k (n / 2) h2
      have hm : n % 2 < 2 := Nat.mod_lt _ (by omega)
      simp only [popCountGo]; omega

/-- An even number below 2^(k+1) has at most k bits set. -/
theorem popCountGo_le_even (f k n : Nat) (hn : n < 2 ^ (k + 1)) (he : n % 2 = 0) :
    popCountGo (f + 1) n ≤ k := by
  have h2 : n / 2 < 2 ^ k := by
    rw [Nat.pow_succ] at hn; omega
  have := popCountGo_le f k (n / 2) h2
  simp only [popCountGo]; omega

/-- With at most as many bits set as slots filled, `GetPDR` does not
    truncate: the value cast to `uint8_t` is at most 255. -/
theorem pdr_no_truncation (count eff : Nat) (h : count ≤ eff) (he : 0 < eff) :
    count * 255 / eff ≤ 255 := by
  have : count * 255 ≤ eff * 255 := Nat.mul_le_mul_right _ h
  have h2 := Nat.div_le_div_right (c := eff) this
  rw [Nat.mul_comm eff 255, Nat.mul_div_cancel _ he] at h2
  exact h2

/-- FRAGILE. `SetState` (PDR:89-101) accepts any 16 bits with any
    `total_expected <= 16`. A restored window with 16 bits set and
    `total_expected = 1` yields 16 * 255 / 1 = 4080, cast to 240. The states
    produced by `Expect` and `Received` never look like this. -/
theorem fragile_pdr_restored_state :
    ({ window := 0xFFFF, position := 0, total := 1 } : Window).pdr = 240 := by decide

end LoRaMesher.Routing
