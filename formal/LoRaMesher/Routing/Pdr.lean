/-
  LoRaMesher.Routing.Pdr
  The sliding window never holds more set bits than slots filled, so
  `GetPDR` stays within 0..255 without truncation.
-/
import LoRaMesher.Routing.Arith

namespace LoRaMesher.Routing

/-- States the window reaches from `Reset` through `Expect` and `Received`:
    during warm-up the position equals the number of slots filled, bit 0 is
    clear and no bit above the position is set. -/
def Window.ok (w : Window) : Prop :=
  w.window.toNat < 2 ^ 16 ∧ w.position.toNat < 16 ∧ w.total.toNat ≤ 16 ∧
  (w.total.toNat < 16 →
    w.position.toNat = w.total.toNat ∧ w.window.toNat < 2 ^ (w.total.toNat + 1) ∧
    w.window.toNat % 2 = 0)

theorem Window.ok_init : ({} : Window).ok := by
  unfold Window.ok; decide

private theorem even_and (a b : Nat) (h : a % 2 = 0) : (a &&& b) % 2 = 0 := by
  have := Nat.testBit_and a b 0
  simp only [Nat.testBit_zero] at this
  by_cases hc : (a &&& b) % 2 = 1
  · simp [hc, h] at this
  · omega

private theorem even_or_pow (a k : Nat) (h : a % 2 = 0) (hk : 0 < k) : (a ||| 2 ^ k) % 2 = 0 := by
  have := Nat.testBit_or a (2 ^ k) 0
  simp only [Nat.testBit_zero] at this
  have h2 : 2 ^ k % 2 = 0 := by
    cases k with
    | zero => omega
    | succ k => rw [Nat.pow_succ]; omega
  by_cases hc : (a ||| 2 ^ k) % 2 = 1
  · simp [hc, h, h2] at this
  · omega

private theorem shift_toNat (p : UInt8) (hp : p.toNat < 16) :
    ((1 : UInt32) <<< p.toUInt32).toNat = 2 ^ p.toNat := by
  rw [UInt32.toNat_shiftLeft]
  have h1 : p.toUInt32.toNat = p.toNat := by simp
  rw [h1, Nat.mod_eq_of_lt (by omega : p.toNat < 32)]
  show 1 <<< p.toNat % 4294967296 = _
  rw [Nat.one_shiftLeft]
  have : 2 ^ p.toNat ≤ 2 ^ 15 := Nat.pow_le_pow_right (by omega) (by omega)
  exact Nat.mod_eq_of_lt (by omega)

theorem Window.ok_expect (w : Window) (h : w.ok) : w.expect.ok := by
  obtain ⟨hw, hp, ht, hwarm⟩ := h
  have hpos : (((w.position.toNat + 1) % 16).toUInt8).toNat = (w.position.toNat + 1) % 16 := by
    simp; omega
  have hle : (w.window &&& ~~~((1 : UInt32) <<< ((w.position.toNat + 1) % 16).toUInt8.toUInt32)).toNat
      ≤ w.window.toNat := by
    rw [UInt32.toNat_and]; exact Nat.and_le_left
  have heven : w.window.toNat % 2 = 0 →
      (w.window &&& ~~~((1 : UInt32) <<< ((w.position.toNat + 1) % 16).toUInt8.toUInt32)).toNat % 2 = 0 := by
    intro he; rw [UInt32.toNat_and]; exact even_and _ _ he
  unfold Window.expect Window.ok
  by_cases htl : w.total < 16
  · have htn : w.total.toNat < 16 := by
      have := UInt8.lt_iff_toNat_lt.mp htl; simpa using this
    obtain ⟨hpt, hwt, hev⟩ := hwarm htn
    have hadd : (w.total + 1).toNat = w.total.toNat + 1 := by
      rw [UInt8.toNat_add]; simp; omega
    simp only [htl, ↓reduceIte]
    refine ⟨by omega, by rw [hpos]; omega, by omega, ?_⟩
    intro hlt
    rw [hadd] at hlt ⊢
    rw [hpos]
    refine ⟨by omega, ?_, heven hev⟩
    have : 2 ^ (w.total.toNat + 1) ≤ 2 ^ (w.total.toNat + 1 + 1) :=
      Nat.pow_le_pow_right (by omega) (by omega)
    omega
  · have htn : ¬ w.total.toNat < 16 := by
      intro hc; apply htl; rw [UInt8.lt_iff_toNat_lt]; simpa using hc
    simp only [htl, ↓reduceIte]
    refine ⟨by omega, by rw [hpos]; omega, ht, ?_⟩
    intro hlt; omega

/-- `Received` keeps the invariant once at least one slot was opened. The
    firmware opens a slot before the first reception (NNR:95-98). -/
theorem Window.ok_received (w : Window) (h : w.ok) (h0 : w.total ≠ 0) : w.received.ok := by
  obtain ⟨hw, hp, ht, hwarm⟩ := h
  have h0n : w.total.toNat ≠ 0 := fun hc => h0 (UInt8.toNat_inj.mp hc)
  have hor : (w.window ||| (1 : UInt32) <<< w.position.toUInt32).toNat
      = w.window.toNat ||| 2 ^ w.position.toNat := by
    rw [UInt32.toNat_or, shift_toNat _ hp]
  unfold Window.received Window.ok
  simp only
  rw [hor]
  refine ⟨Nat.or_lt_two_pow hw (Nat.pow_lt_pow_right (by omega) hp), hp, ht, ?_⟩
  intro hlt
  obtain ⟨hpt, hwt, hev⟩ := hwarm hlt
  refine ⟨hpt, ?_, even_or_pow _ _ hev (by omega)⟩
  rw [hpt]
  exact Nat.or_lt_two_pow hwt (Nat.pow_lt_pow_right (by omega) (by omega))

/-- In every reachable window state the number of set bits is at most the
    number of slots the PDR is divided by. -/
theorem Window.popCount_le_effective (w : Window) (h : w.ok) :
    popCount w.window ≤ (if w.total < 16 then w.total.toNat else 16) := by
  obtain ⟨hw, hp, ht, hwarm⟩ := h
  unfold popCount
  by_cases htl : w.total < 16
  · have htn : w.total.toNat < 16 := by
      have := UInt8.lt_iff_toNat_lt.mp htl; simpa using this
    obtain ⟨_, hwt, hev⟩ := hwarm htn
    simp only [htl, ↓reduceIte]
    exact popCountGo_le_even 31 _ _ hwt hev
  · simp only [htl, ↓reduceIte]
    exact popCountGo_le 32 16 _ hw

/-- `GetPDR` on a reachable window: the value cast to `uint8_t` is at most
    255, so the cast does not truncate and the PDR is the true ratio. -/
theorem Window.pdr_in_range (w : Window) (h : w.ok) (h0 : w.total ≠ 0) :
    popCount w.window % 256 * 255 / (if w.total < 16 then w.total.toNat else 16) ≤ 255 := by
  have hle := w.popCount_le_effective h
  have h0n : w.total.toNat ≠ 0 := fun hc => h0 (UInt8.toNat_inj.mp hc)
  have hpos : 0 < (if w.total < 16 then w.total.toNat else 16) := by
    split <;> omega
  have hmod : popCount w.window % 256 ≤ popCount w.window := Nat.mod_le _ _
  exact pdr_no_truncation _ _ (by omega) hpos

end LoRaMesher.Routing
