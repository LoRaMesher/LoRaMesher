/-
  LoRaMesher.Merge.Decision
  Design study, no firmware function is mirrored here.

  Which of two networks survives a merge. Each network is summarised by a
  key that both sides can read in the frames of the other: the class of the
  manager (a node configured as NETWORK_MANAGER, or an elected AUTO node),
  the node count of the beacon, the network id and the manager address.

  Two orders are studied. The full order puts the class first, then the
  larger network, then the lower network id, then the lower manager address.
  The static order leaves the size out, so a key never changes while a
  network lives.

  Proven: both orders are strict total orders on keys, so for any two
  different keys exactly one side yields and both sides name the same winner
  when they look at the same pair. A merged network beats the keys of both
  networks it came from, so an old frame of either never beats it. With the
  static order the survivor of any number of networks does not depend on the
  order of the merges. With the size in the order it does, and two sides that
  compare different snapshots of the sizes can both yield: these are stated
  as `risk_` theorems on concrete values.
-/
import LoRaMesher.Basic

namespace LoRaMesher.Merge

/-- What a network says about itself. `cls` 0: the manager has the role
    NETWORK_MANAGER. `cls` 1: the manager was elected among AUTO nodes.
    `size`: node count. Lower `netId` and lower `mgr` break ties. -/
structure Key where
  cls : Nat
  size : Nat
  netId : Nat
  mgr : Nat
  deriving DecidableEq, Repr

/-- `a` survives against `b`. -/
def Key.better (a b : Key) : Prop :=
  a.cls < b.cls ∨ (a.cls = b.cls ∧ (b.size < a.size ∨ (a.size = b.size ∧
    (a.netId < b.netId ∨ (a.netId = b.netId ∧ a.mgr < b.mgr)))))

instance (a b : Key) : Decidable (a.better b) := by unfold Key.better; infer_instance

theorem Key.better_irrefl (a : Key) : ¬ a.better a := by
  simp [Key.better]

/-- ANTISYMMETRY: never both sides survive. -/
theorem Key.better_asymm (a b : Key) (h : a.better b) : ¬ b.better a := by
  simp only [Key.better] at *; omega

theorem Key.better_trans (a b c : Key) (h1 : a.better b) (h2 : b.better c) : a.better c := by
  simp only [Key.better] at *; omega

/-- TOTALITY: two keys that are not ordered are the same key. -/
theorem Key.better_total (a b : Key) (h1 : ¬ a.better b) (h2 : ¬ b.better a) : a = b := by
  cases a; cases b
  simp only [Key.better] at *
  simp only [Key.mk.injEq]
  omega

/-- Two networks with different managers have different keys, whatever the
    other fields are. Addresses are unique in LoRaMesher, so this is the
    hypothesis under which the order decides every pair. -/
theorem keys_differ_of_managers (a b : Key) (h : a.mgr ≠ b.mgr) : a ≠ b := by
  intro hab; exact h (by rw [hab])

/-- The side with key `own` yields to the side with key `other`. -/
def yields (own other : Key) : Bool := decide (other.better own)

/-- EXACTLY ONE SIDE YIELDS, for any pair of different keys. -/
theorem exactly_one_yields (a b : Key) (h : a ≠ b) :
    (yields a b = true ∧ yields b a = false) ∨ (yields a b = false ∧ yields b a = true) := by
  simp only [yields, decide_eq_true_eq, decide_eq_false_iff_not]
  by_cases hab : a.better b
  · exact Or.inr ⟨Key.better_asymm a b hab, hab⟩
  · by_cases hba : b.better a
    · exact Or.inl ⟨hba, hab⟩
    · exact absurd (Key.better_total a b hab hba) h

/-- A network never yields to itself (a frame of its own that comes back). -/
theorem never_yields_to_self (a : Key) : yields a a = false := by
  simp [yields, Key.better_irrefl]

/-- The survivor of a pair. -/
def winner (a b : Key) : Key := if a.better b then a else b

/-- AGREEMENT: both sides compute the same survivor from the same pair of
    keys, whichever of the two they call "own". -/
theorem winner_comm (a b : Key) : winner a b = winner b a := by
  simp only [winner]
  by_cases hab : a.better b
  · simp only [hab, Key.better_asymm a b hab, ↓reduceIte]
  · by_cases hba : b.better a
    · simp only [hab, hba, ↓reduceIte]
    · have := Key.better_total a b hab hba
      subst this; rfl

theorem winner_is_one_of (a b : Key) : winner a b = a ∨ winner a b = b := by
  simp only [winner]; split <;> simp

/-- The survivor is not beaten by either key of the pair. -/
theorem winner_not_beaten (a b : Key) :
    ¬ a.better (winner a b) ∧ ¬ b.better (winner a b) := by
  simp only [winner]
  by_cases hab : a.better b
  · simp only [hab, ↓reduceIte]
    exact ⟨Key.better_irrefl a, Key.better_asymm a b hab⟩
  · simp only [hab, ↓reduceIte, not_false_eq_true, true_and]
    exact Key.better_irrefl b

/-- If `x` does not beat `m` and `m` does not beat `l`, `x` does not beat `l`. -/
theorem not_better_trans (x m l : Key) (h1 : ¬ x.better m) (h2 : ¬ m.better l) :
    ¬ x.better l := by
  simp only [Key.better] at *; omega

theorem winner_assoc (a b c : Key) : winner (winner a b) c = winner a (winner b c) := by
  have hL := winner_not_beaten (winner a b) c
  have hab := winner_not_beaten a b
  have hR := winner_not_beaten a (winner b c)
  have hbc := winner_not_beaten b c
  have aL : ¬ a.better (winner (winner a b) c) := not_better_trans _ _ _ hab.1 hL.1
  have bL : ¬ b.better (winner (winner a b) c) := not_better_trans _ _ _ hab.2 hL.1
  have bR : ¬ b.better (winner a (winner b c)) := not_better_trans _ _ _ hbc.1 hR.2
  have cR : ¬ c.better (winner a (winner b c)) := not_better_trans _ _ _ hbc.2 hR.2
  have h1 : ¬ (winner (winner a b) c).better (winner a (winner b c)) := by
    rcases winner_is_one_of (winner a b) c with h | h
    · rcases winner_is_one_of a b with h' | h'
      · rw [h, h']; exact hR.1
      · rw [h, h']; exact bR
    · rw [h]; exact cR
  have h2 : ¬ (winner a (winner b c)).better (winner (winner a b) c) := by
    rcases winner_is_one_of a (winner b c) with h | h
    · rw [h]; exact aL
    · rcases winner_is_one_of b c with h' | h'
      · rw [h, h']; exact bL
      · rw [h, h']; exact hL.2
  exact Key.better_total _ _ h1 h2

/-! ## The static order: the size is left out -/

/-- The key with the size removed. It never changes while a network lives. -/
def Key.static (a : Key) : Key := { a with size := 0 }

/-- The static key as one number: class, then network id, then manager.
    Network ids and addresses are 16 bit. -/
def Key.rank (a : Key) : Nat := (a.cls * 65536 + a.netId) * 65536 + a.mgr

/-- The static order is the order of the ranks. -/
theorem static_better_iff_rank (a b : Key) (ha : a.netId < 65536) (hb : b.netId < 65536)
    (ham : a.mgr < 65536) (hbm : b.mgr < 65536) :
    a.static.better b.static ↔ a.rank < b.rank := by
  cases a; cases b
  simp only [Key.better, Key.static, Key.rank, true_and, Nat.lt_irrefl, false_or] at *
  omega

/-! ## Merging changes the key of the survivor -/

/-- The key of the network after `w` took the nodes of `l` in. -/
def absorb (w l : Key) : Key := { w with size := w.size + l.size }

/-- NO FLAPPING AT THE DECISION: the merged network beats the old key of the
    network that yielded and the old key of the network that survived, so a
    late frame of either one never makes a merged node yield. -/
theorem merged_beats_both_old_keys (w l : Key) (h : w.better l) (hl : 1 ≤ l.size) :
    (absorb w l).better w ∧ (absorb w l).better l := by
  simp only [Key.better, absorb, true_and, Nat.lt_irrefl, false_or] at *
  omega

theorem merged_never_yields_to_old_frames (w l : Key) (h : w.better l) (hl : 1 ≤ l.size) :
    yields (absorb w l) w = false ∧ yields (absorb w l) l = false := by
  obtain ⟨h1, h2⟩ := merged_beats_both_old_keys w l h hl
  simp only [yields, decide_eq_false_iff_not]
  exact ⟨Key.better_asymm _ _ h1, Key.better_asymm _ _ h2⟩

/-- With the static order the merged network has the static key of the
    survivor: an old frame of the survivor ties, an old frame of the network
    that yielded loses. -/
theorem static_merged_key (w l : Key) : (absorb w l).static = w.static := by
  simp [absorb, Key.static]

/-- One merge of two networks with the full order. -/
def mergeFull (a b : Key) : Key := if a.better b then absorb a b else absorb b a

/-- One merge with the static order. -/
def mergeStatic (a b : Key) : Key :=
  if a.static.better b.static then absorb a b else absorb b a

/-- THREE NETWORKS, static order: the network that survives is the same
    whichever pair merges first. -/
theorem static_three_order_independent (a b c : Key) :
    (mergeStatic (mergeStatic a b) c).static = (mergeStatic a (mergeStatic b c)).static := by
  have key : ∀ x y : Key, (mergeStatic x y).static = winner x.static y.static := by
    intro x y
    simp only [mergeStatic, winner]
    split <;> exact static_merged_key _ _
  rw [key, key, key, key]
  exact winner_assoc _ _ _

theorem static_merge_comm (a b : Key) :
    (mergeStatic a b).static = (mergeStatic b a).static := by
  have key : ∀ x y : Key, (mergeStatic x y).static = winner x.static y.static := by
    intro x y
    simp only [mergeStatic, winner]
    split <;> exact static_merged_key _ _
  rw [key, key]
  exact winner_comm _ _

/-- The total size is kept by a merge, with either order. -/
theorem merge_keeps_nodes (a b : Key) :
    (mergeFull a b).size = a.size + b.size ∧ (mergeStatic a b).size = a.size + b.size := by
  simp only [mergeFull, mergeStatic, absorb]
  constructor <;> split <;> simp <;> omega

/-! ## What remains open with the size in the order -/

/-- RISK, three networks with the size in the order: A (5 nodes, id 3),
    B (4 nodes, id 1), C (8 nodes, id 2). If A and B merge first the network
    id 3 survives, if A and C merge first the network id 2 survives. One
    network remains in both cases. -/
theorem risk_size_order_dependent_survivor :
    let a : Key := ⟨1, 5, 3, 30⟩
    let b : Key := ⟨1, 4, 1, 10⟩
    let c : Key := ⟨1, 8, 2, 20⟩
    (mergeFull (mergeFull a b) c).netId = 3 ∧ (mergeFull (mergeFull a c) b).netId = 2 ∧
    (mergeFull (mergeFull a b) c).size = 17 ∧ (mergeFull (mergeFull a c) b).size = 17 := by
  decide

/-- RISK, both sides yield. Each side compares its own size of now with the
    size of the other that it heard some time ago. A had 6 nodes when B heard
    it and has 5 now. B has 5. Ids: B is lower. A sees 5 against 5 and yields
    to the lower id. B sees 5 against 6 and yields to the larger network.
    This is why the execution needs a handshake (`Handshake.lean`): no side
    may dissolve on its own comparison. -/
theorem risk_snapshot_both_yield :
    let aNow : Key := ⟨1, 5, 7, 70⟩
    let aSeenByB : Key := ⟨1, 6, 7, 70⟩
    let b : Key := ⟨1, 5, 2, 20⟩
    yields aNow b = true ∧ yields b aSeenByB = true := by
  decide

/-- RISK, neither side yields: the mirror case. A grew from 5 to 6. No harm,
    the networks stay apart until the next comparison. -/
theorem risk_snapshot_neither_yields :
    let aNow : Key := ⟨1, 6, 7, 70⟩
    let aSeenByB : Key := ⟨1, 5, 7, 70⟩
    let b : Key := ⟨1, 5, 2, 20⟩
    yields aNow b = false ∧ yields b aSeenByB = false := by
  decide

/-- With the static order a stale size cannot matter: the comparison does not
    read it. -/
theorem static_ignores_size (a b : Key) (s t : Nat) :
    ({ a with size := s } : Key).static.better ({ b with size := t } : Key).static ↔
      a.static.better b.static := by
  simp [Key.static, Key.better]

/-- LIMIT of the static order: one node whose id is lower dissolves a network
    of 50. The full order keeps the 50. -/
theorem limit_static_small_beats_large :
    let one : Key := ⟨1, 1, 2, 20⟩
    let fifty : Key := ⟨1, 50, 7, 70⟩
    one.static.better fifty.static ∧ fifty.better one := by
  decide

/-! ## Check against the order of Thread -/

/-- The order of Thread (`ComparePartitions`): a network of more than one
    node beats a singleton first, then the weight (here the class), then the
    identifier. Thread does not use the size beyond "one or more than one". -/
def Key.betterThread (a b : Key) : Prop :=
  (1 < a.size ∧ b.size ≤ 1) ∨ ((1 < a.size ↔ 1 < b.size) ∧
    (a.cls < b.cls ∨ (a.cls = b.cls ∧
      (a.netId < b.netId ∨ (a.netId = b.netId ∧ a.mgr < b.mgr)))))

instance (a b : Key) : Decidable (a.betterThread b) := by unfold Key.betterThread; infer_instance

theorem Key.betterThread_asymm (a b : Key) (h : a.betterThread b) : ¬ b.betterThread a := by
  simp only [Key.betterThread] at *; omega

/-- The order of Thread decides every pair of networks with different
    managers. -/
theorem Key.betterThread_total (a b : Key) (hm : a.mgr ≠ b.mgr) :
    a.betterThread b ∨ b.betterThread a := by
  simp only [Key.betterThread]; omega

/-- Where the two orders differ. A configured manager that is still alone
    meets an elected network of 50: the order of this study lets the
    configured manager survive, the order of Thread lets the 50 survive. And
    6 nodes against 5 with a higher id: this study keeps the 6, Thread
    keeps the lower id. -/
theorem thread_order_differs :
    let gateway : Key := ⟨0, 1, 9, 90⟩
    let fifty : Key := ⟨1, 50, 7, 70⟩
    let six : Key := ⟨1, 6, 7, 70⟩
    let five : Key := ⟨1, 5, 2, 20⟩
    gateway.better fifty ∧ fifty.betterThread gateway ∧ six.better five ∧ five.betterThread six := by
  decide

/-- Both orders agree that an elected singleton yields to an elected network
    of several nodes. -/
theorem singleton_yields_in_both (one many : Key) (h1 : one.size = 1) (hm : 1 < many.size)
    (hc : one.cls = many.cls) : many.better one ∧ many.betterThread one := by
  simp only [Key.better, Key.betterThread]; omega

end LoRaMesher.Merge
