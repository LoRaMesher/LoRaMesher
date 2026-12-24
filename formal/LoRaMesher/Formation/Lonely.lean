/-
  LoRaMesher.Formation.Lonely
  Design study, no firmware function is mirrored here.

  The repair step for duplicate starters. A manager that has no member yet
  (a "lonely" manager, node count 1 in its beacon) keeps its receiver on and
  gives its network up when it hears a better one. Nobody has to move with
  it, so no merge procedure is needed.

  "Better" is the order of the merge study (`LoRaMesher/Merge/Decision.lean`):
  class of the manager first (role NETWORK_MANAGER before elected AUTO), then
  the larger node count, then the lower network id, then the lower manager
  address. The key `Merge.Key` and the order `Merge.Key.better` are imported
  from there, so duplicate starters and merging networks use one tie-break.

  The only thing this file adds to that order is who is allowed to act on it
  during formation: a manager with node count 1. A manager with members
  never yields here. What it does when it meets another network is the
  subject of the merge study.
-/
import LoRaMesher.Formation.Today
import LoRaMesher.Merge.Decision

namespace LoRaMesher.Formation

/-- The formation rule: a manager without members yields to a better key. -/
def lonelyYields (own other : Merge.Key) : Bool := own.size == 1 && decide (other.better own)

/-- A manager with members never gives its network up because of a cold
    start next to it. No member is orphaned by the formation rule. -/
theorem populated_never_yields (own other : Merge.Key) (h : own.size ≠ 1) :
    lonelyYields own other = false := by
  simp [lonelyYields, h]

/-- Two lonely managers that hear each other: exactly one yields. This is
    the case of two duplicate starters. -/
theorem lonely_exactly_one_yields (a b : Merge.Key) (ha : a.size = 1) (hb : b.size = 1)
    (hne : a.mgr ≠ b.mgr) :
    (lonelyYields a b = true ∧ lonelyYields b a = false) ∨
    (lonelyYields a b = false ∧ lonelyYields b a = true) := by
  have hab : a.better b ∨ b.better a := by
    simp only [Merge.Key.better]; omega
  have hasym : ¬ (a.better b ∧ b.better a) := by
    simp only [Merge.Key.better]; omega
  simp only [lonelyYields, ha, hb, beq_self_eq_true, Bool.true_and, decide_eq_true_eq,
    decide_eq_false_iff_not]
  rcases hab with h | h
  · exact Or.inr ⟨fun h' => hasym ⟨h, h'⟩, h⟩
  · exact Or.inl ⟨h, fun h' => hasym ⟨h', h⟩⟩

/-- A lonely manager yields to a network of the same class that has members. -/
theorem lonely_yields_to_populated (own other : Merge.Key) (h1 : own.size = 1)
    (h2 : 2 ≤ other.size) (hc : other.cls = own.cls) : lonelyYields own other = true := by
  simp only [lonelyYields, h1, Merge.Key.better, beq_self_eq_true, Bool.true_and, decide_eq_true_eq]
  omega

/-- A lonely elected manager yields to a configured NETWORK_MANAGER, also a
    lonely one. -/
theorem lonely_auto_yields_to_configured (own other : Merge.Key) (h1 : own.size = 1)
    (ho : own.cls = 1) (hc : other.cls = 0) : lonelyYields own other = true := by
  simp only [lonelyYields, h1, Merge.Key.better, beq_self_eq_true, Bool.true_and, decide_eq_true_eq]
  omega

/-- A lonely configured NETWORK_MANAGER does not yield to an elected network
    of any size. -/
theorem lonely_configured_keeps (own other : Merge.Key) (ho : own.cls = 0) (hc : other.cls = 1) :
    lonelyYields own other = false := by
  simp only [lonelyYields, Merge.Key.better, Bool.and_eq_false_iff, decide_eq_false_iff_not]
  right; omega

/-- Among lonely managers that all hear each other at most one keeps its
    network: two that both yield to nobody are the same manager. -/
theorem lonely_at_most_one_survivor {ι : Type} (key : ι → Merge.Key)
    (hsize : ∀ i, (key i).size = 1) (hinj : ∀ i j, (key i).mgr = (key j).mgr → i = j)
    (a b : ι) (ha : ∀ j, lonelyYields (key a) (key j) = false)
    (hb : ∀ j, lonelyYields (key b) (key j) = false) : a = b := by
  apply Classical.byContradiction
  intro hne
  have hm : (key a).mgr ≠ (key b).mgr := fun h => hne (hinj a b h)
  rcases lonely_exactly_one_yields (key a) (key b) (hsize a) (hsize b) hm with h | h
  · have := ha b; rw [h.1] at this; cases this
  · have := hb a; rw [h.2] at this; cases this

/-- The best key of the group is never given up, so the group does not end
    with zero networks. -/
theorem lonely_best_survives (own : Merge.Key) (others : List Merge.Key)
    (hbest : ∀ k ∈ others, ¬ k.better own) : ∀ k ∈ others, lonelyYields own k = false := by
  intro k hk
  simp [lonelyYields, hbest k hk]

/-! ## How long a lonely manager has to listen -/

/-- Continuous listening time after which a lonely manager has heard a
    beacon of every network in range: the longest superframe the beacon
    format allows at this spreading factor, plus one beacon. -/
def lonelyListenMs (sf : Nat) : Nat := maxSuperframeMs sf + beaconHeardMs sf

theorem lonelyListen_values :
    lonelyListenMs 7 = 127607 ∧ lonelyListenMs 9 = 191485 ∧ lonelyListenMs 12 = 664369 := by
  decide +kernel

/-- A node that listens for `lonelyListenMs` from any moment `p` after a
    manager was created at `c` receives a whole beacon of that manager,
    whatever its superframe `s` is, up to the largest one. Assumptions: the
    beacons are sent every `s` ms, the listener is in range, the beacon is
    not lost and the listener does not transmit during it. -/
theorem lonely_listen_covers (sf c s p : Nat) (hsf : sf = 7 ∨ sf = 9 ∨ sf = 12) (hs : 0 < s)
    (hmax : s ≤ maxSuperframeMs sf) (hp : c ≤ p) :
    HearsBeacon c s guardMs (beaconHeardMs sf) p (lonelyListenMs sf) := by
  have hv := beaconHeardMs_values
  have hm := maxSuperframe_values
  apply late_node_hears c s guardMs (beaconHeardMs sf) p (lonelyListenMs sf) hs
  · simp only [lonelyListenMs]; omega
  · rcases hsf with h | h | h <;> subst h <;> simp only [lonelyListenMs, guardMs] <;> omega
  · exact hp

/-- The same window fixes today's late node: 30 to 35 s is replaced by a
    window that cannot fall between two beacons. -/
theorem fixed_late_node_hears (sf c p : Nat) (hsf : sf = 7 ∨ sf = 9 ∨ sf = 12) (hp : c ≤ p) :
    HearsBeacon c (loneSuperframeMs sf) guardMs (beaconHeardMs sf) p (lonelyListenMs sf) := by
  have hl := loneSuperframe_values
  have hm := maxSuperframe_values
  apply lonely_listen_covers sf c _ p hsf _ _ hp
  · rcases hsf with h | h | h <;> subst h <;> omega
  · rcases hsf with h | h | h <;> subst h <;> omega

end LoRaMesher.Formation
