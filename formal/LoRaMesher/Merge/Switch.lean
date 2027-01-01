/-
  LoRaMesher.Merge.Switch
  Design study, no firmware function is mirrored here.

  The execution of proposal E, the batch hand-over. After the handshake
  (`Handshake.lean`) the network that moves keeps its members and their
  control slot indices. The surviving manager reserved a block of indices
  that starts at `base`. Every moving node adds `base` to its index. The
  moving manager announces the switch in its beacon during `N` superframes
  with a countdown. At the announced superframe boundary every moving node
  stops, waits `D` ms (the measured distance to the next superframe start of
  the surviving network) and continues on the schedule of that network.

  Proven, each with its hypotheses spelled out:
  - the merged network has no index twice and every index is in range
    (`merged_indices_distinct`, `merged_indices_in_range`),
  - all nodes that heard one announcement switch at the same superframe
    (`all_switch_together`),
  - no two nodes transmit at the same real time, before, across and after
    the switch, when their clocks differ by at most `E` and a frame plus `E`
    fits in a slot (`switch_no_double_tx`),
  - the merge ends at most `r + g + N` superframes after first contact when
    the request, the grant and one announcement per node are received
    (`batch_merge_terminates`).
  What remains is stated on concrete values: a node that heard no
  announcement keeps the old schedule and can collide
  (`risk_straggler_overlaps`), a reservation that expires before the block
  lands gives one index to two nodes (`risk_reservation_expired_duplicate_index`),
  sparse indices can overflow the table although the node counts fit
  (`risk_sparse_indices_overflow`).
-/
import LoRaMesher.Merge.Handshake
import LoRaMesher.Election.Numbers

namespace LoRaMesher.Merge

/-! ## Control slot indices after the switch -/

/-- The index of each node of the merged network. Nodes of the surviving
    network (`α`) keep theirs, nodes of the moving network (`β`) add `base`. -/
def mergedIndex {α β : Type} (wIdx : α → Nat) (lIdx : β → Nat) (base : Nat) : α ⊕ β → Nat
  | .inl a => wIdx a
  | .inr b => base + lIdx b

/-- NO INDEX TWICE. Hypotheses: each network had distinct indices, and every
    index of the surviving network is below `base` at the moment of the
    switch (the reservation was respected). -/
theorem merged_indices_distinct {α β : Type} (wIdx : α → Nat) (lIdx : β → Nat) (base : Nat)
    (hw : ∀ a a', wIdx a = wIdx a' → a = a') (hl : ∀ b b', lIdx b = lIdx b' → b = b')
    (hbase : ∀ a, wIdx a < base) :
    ∀ p q, mergedIndex wIdx lIdx base p = mergedIndex wIdx lIdx base q → p = q := by
  intro p q h
  cases p with
  | inl a =>
    cases q with
    | inl a' => simp only [mergedIndex] at h; rw [hw a a' h]
    | inr b' => simp only [mergedIndex] at h; have := hbase a; omega
  | inr b =>
    cases q with
    | inl a' => simp only [mergedIndex] at h; have := hbase a'; omega
    | inr b' =>
      simp only [mergedIndex] at h
      rw [hl b b' (by omega)]

/-- Every index of the merged network is a valid control slot index when the
    block fits below `max_network_nodes`. -/
theorem merged_indices_in_range {α β : Type} (wIdx : α → Nat) (lIdx : β → Nat)
    (base maxNodes : Nat) (hbase : ∀ a, wIdx a < base) (hb : base ≤ maxNodes)
    (hfit : ∀ b, base + lIdx b < maxNodes) :
    ∀ p, mergedIndex wIdx lIdx base p < maxNodes := by
  intro p
  cases p with
  | inl a => simp only [mergedIndex]; have := hbase a; omega
  | inr b => simp only [mergedIndex]; exact hfit b

/-- slot_scheduler.cpp:300-316: data slot `k` belongs to control index
    `k / 2`. Distinct indices give distinct owners of every data slot, so the
    data band needs no renumbering of its own. -/
theorem data_slot_one_owner (i j k : Nat) (hij : i ≠ j) : ¬ (k / 2 = i ∧ k / 2 = j) := by
  omega

/-- The grant is possible only when the highest index of the moving network
    fits behind the block base. -/
def blockFits (base maxIdxMoving maxNodes : Nat) : Bool := base + maxIdxMoving < maxNodes

/-- 25 + 25 with the default `max_network_nodes` 50 fits exactly. 5 + 5 fits. -/
theorem capacity_fits_values : blockFits 25 24 50 = true ∧ blockFits 5 4 50 = true := by
  decide

/-- RISK, capacity: a full network of 50 cannot take one more node, in either
    direction. The merge must be refused and reported. -/
theorem risk_capacity_1_plus_50 : blockFits 50 0 50 = false ∧ blockFits 1 49 50 = false := by
  decide

/-- RISK, sparse indices: 12 nodes take in 3 nodes whose indices are 0, 1 and
    40 (the others left long ago). 15 nodes fit in 50, the block does not. -/
theorem risk_sparse_indices_overflow : blockFits 12 40 50 = false ∧ 12 + 3 ≤ 50 := by
  decide

/-- RISK, reservation expired: the surviving manager reserved from `base` 2,
    forgot the reservation and gave index 2 to a joiner. The moving node with
    index 0 arrives with index 2 as well. -/
theorem risk_reservation_expired_duplicate_index :
    let wIdx : Fin 3 → Nat := fun a => a.val
    let lIdx : Fin 1 → Nat := fun b => b.val
    mergedIndex wIdx lIdx 2 (.inl 2) = mergedIndex wIdx lIdx 2 (.inr 0) := by
  decide

/-- The reservation outlives the landing when its lifetime covers the delay
    of the grant, the alignment to a superframe boundary and the countdown.
    Times in ms: the grant is sent at `tg`, reaches the moving manager at most
    `d` later, the countdown of `N` superframes of length `T` starts at the
    next boundary. -/
theorem reservation_covers_landing (tg d T N ttl commitAt boundary landing : Nat)
    (hc : commitAt ≤ tg + d) (hb : boundary ≤ commitAt + T) (hl : landing = boundary + N * T)
    (httl : d + (N + 1) * T ≤ ttl) : landing ≤ tg + ttl := by
  rw [Nat.add_mul] at httl
  omega

/-! ## The countdown -/

/-- The value the moving manager puts in its beacon in superframe `k` when
    the switch is at superframe `K`. -/
def announced (K k : Nat) : Nat := K - k

/-- The superframe at which a node switches when it heard the announcement of
    superframe `k`. -/
def switchAt (K k : Nat) : Nat := k + announced K k

theorem switchAt_eq (K k : Nat) (h : k ≤ K) : switchAt K k = K := by
  simp only [switchAt, announced]; omega

/-- ONE INSTANT: nodes that heard different announcements, each at least one,
    compute the same switch superframe. -/
theorem all_switch_together {ι : Type} (K : Nat) (heard : ι → Nat) (h : ∀ x, heard x ≤ K) :
    ∀ x y, switchAt K (heard x) = switchAt K (heard y) := by
  intro x y
  rw [switchAt_eq K _ (h x), switchAt_eq K _ (h y)]

/-- TERMINATION. First contact is superframe 0. The request reaches the
    surviving manager and the grant reaches the moving manager at superframe
    `grantAt`, at most `r + g`. The countdown lasts `N` superframes and every
    moving node hears at least one of the `N` announcements. Then every
    moving node switches at the same superframe, at most `r + g + N`. -/
theorem batch_merge_terminates {ι : Type} (r g N grantAt : Nat) (heard : ι → Nat)
    (hg : grantAt ≤ r + g)
    (hheard : ∀ x, grantAt ≤ heard x ∧ heard x < grantAt + N) :
    ∀ x, switchAt (grantAt + N) (heard x) = grantAt + N ∧ grantAt + N ≤ r + g + N := by
  intro x
  exact ⟨switchAt_eq _ _ (Nat.le_of_lt (hheard x).2), by omega⟩

/-! ## Real time: who transmits when -/

/-- Real time at which a node starts its frame in slot `q` of a schedule that
    it believes to start at real time `off`: slot start plus guard. -/
def txStart (L g off q : Nat) : Nat := off + q * L + g

/-- Two frames of airtime `τ` do not overlap. -/
def NoOverlap (a b τ : Nat) : Prop := a + τ ≤ b ∨ b + τ ≤ a

instance (a b τ : Nat) : Decidable (NoOverlap a b τ) := by unfold NoOverlap; infer_instance

/-- Two nodes in different slots of one schedule never overlap when their
    clocks differ by at most `E` and a frame plus `E` fits in a slot. -/
theorem same_schedule_disjoint (L g τ E off off' q q' : Nat) (hq : q ≠ q') (ho : off ≤ E)
    (ho' : off' ≤ E) (hfit : τ + E ≤ L) :
    NoOverlap (txStart L g off q) (txStart L g off' q') τ := by
  simp only [NoOverlap, txStart]
  rcases Nat.lt_or_gt_of_ne hq with h | h
  · have := Nat.mul_le_mul_right L (Nat.succ_le_of_lt h)
    rw [Nat.succ_mul] at this
    left; omega
  · have := Nat.mul_le_mul_right L (Nat.succ_le_of_lt h)
    rw [Nat.succ_mul] at this
    right; omega

/-- Slots of different owners stay different across superframes: slot `a` of
    superframe `j` and slot `a'` of superframe `j'`, `S` slots each. -/
theorem slot_ne_of_index_ne (S j j' a a' : Nat) (ha : a < S) (ha' : a' < S) (hne : a ≠ a') :
    j * S + a ≠ j' * S + a' := by
  intro h
  rcases Nat.lt_trichotomy j j' with hj | hj | hj
  · have := Nat.mul_le_mul_right S (Nat.succ_le_of_lt hj)
    rw [Nat.succ_mul] at this
    omega
  · subst hj; omega
  · have := Nat.mul_le_mul_right S (Nat.succ_le_of_lt hj)
    rw [Nat.succ_mul] at this
    omega

/-- A slot of one of the first `K` superframes ends at the boundary `K * S`
    at the latest. -/
theorem slot_before_boundary (S K j a : Nat) (hj : j < K) (ha : a < S) :
    j * S + a + 1 ≤ K * S := by
  have := Nat.mul_le_mul_right S (Nat.succ_le_of_lt hj)
  rw [Nat.succ_mul] at this
  omega

/-- A moving node: its clock offset, its slot in the old schedule and its
    slot in the schedule of the surviving network. -/
structure SNode where
  off : Nat
  a : Nat
  b : Nat

/-- A transmission: in old superframe `j`, or in superframe `j` after the
    switch. -/
inductive Ev where
  | old (j : Nat)
  | new (j : Nat)

/-- The transmission is allowed: old superframes exist only before the
    switch superframe `K`. -/
def Ev.ok (K : Nat) : Ev → Prop
  | .old j => j < K
  | .new _ => True

/-- Real start time of a transmission. Old schedule: `S` slots of `L` ms.
    After the boundary `K * S * L` on its own clock the node waits `D` ms and
    runs the new schedule with `S'` slots of the same length. -/
def evStart (L g S S' K D : Nat) (x : SNode) : Ev → Nat
  | .old j => txStart L g x.off (j * S + x.a)
  | .new j => txStart L g (x.off + K * S * L + D) (j * S' + x.b)

/-- NO TWO TRANSMITTERS AT ONE TIME, before, across and after the switch.
    Hypotheses: the two nodes own different slots in the old schedule and
    different slots in the new one (`merged_indices_distinct` gives the
    second), their clocks differ by at most `E`, a frame plus `E` fits in a
    slot, and both switch at superframe `K` (`all_switch_together`). -/
theorem switch_no_double_tx (L g τ E S S' K D : Nat) (x y : SNode) (e1 e2 : Ev)
    (hax : x.a < S) (hay : y.a < S) (hbx : x.b < S') (hby : y.b < S')
    (ha : x.a ≠ y.a) (hb : x.b ≠ y.b) (hox : x.off ≤ E) (hoy : y.off ≤ E) (hfit : τ + E ≤ L)
    (h1 : e1.ok K) (h2 : e2.ok K) :
    NoOverlap (evStart L g S S' K D x e1) (evStart L g S S' K D y e2) τ := by
  cases e1 with
  | old j =>
    cases e2 with
    | old j' =>
      exact same_schedule_disjoint L g τ E x.off y.off _ _
        (slot_ne_of_index_ne S j j' x.a y.a hax hay ha) hox hoy hfit
    | new j' =>
      have hq := slot_before_boundary S K j x.a h1 hax
      have hq' := Nat.mul_le_mul_right L hq
      rw [Nat.add_mul, Nat.one_mul] at hq'
      simp only [NoOverlap, evStart, txStart]
      left; omega
  | new j =>
    cases e2 with
    | old j' =>
      have hq := slot_before_boundary S K j' y.a h2 hay
      have hq' := Nat.mul_le_mul_right L hq
      rw [Nat.add_mul, Nat.one_mul] at hq'
      simp only [NoOverlap, evStart, txStart]
      right; omega
    | new j' =>
      have hne := slot_ne_of_index_ne S' j j' x.b y.b hbx hby hb
      simp only [NoOverlap, evStart, txStart]
      rcases Nat.lt_or_gt_of_ne hne with h | h
      · have := Nat.mul_le_mul_right L (Nat.succ_le_of_lt h)
        rw [Nat.succ_mul] at this
        left; omega
      · have := Nat.mul_le_mul_right L (Nat.succ_le_of_lt h)
        rw [Nat.succ_mul] at this
        right; omega

/-- RISK, straggler: a node that heard no announcement stays on the old
    schedule after the boundary. SF7 numbers: slot 500 ms, guard 50 ms, frame
    379 ms, old superframe of 10 slots, switch after one superframe, wait
    250 ms. The straggler in old slot 1 of superframe 1 starts at 5550 ms, a
    switched node in new slot 1 starts at 5800 ms: the frames overlap. -/
theorem risk_straggler_overlaps :
    ¬ NoOverlap (txStart 500 50 0 (1 * 10 + 1)) (txStart 500 50 (0 + 1 * 10 * 500 + 250) 1) 379 := by
  decide

/-! ## How exact the measured phase has to be -/

/-- Room between the end of the largest frame and the end of its slot, and
    the room in front of it (the guard), at SF7, SF9 and SF12 with the
    default configuration. A moved node whose phase is wrong by more than
    this is not received until its first beacon corrects it. -/
theorem phase_room_values :
    Election.slotMs 7 - 50 - Election.toa 7 (Election.maxPacket 7) = 71 ∧
    Election.slotMs 9 - 50 - Election.toa 9 (Election.maxPacket 9) = 85 ∧
    Election.slotMs 12 - 50 - Election.toa 12 (Election.maxPacket 12) = 84 := by
  decide +kernel

/-- Largest clock difference `E` for which `switch_no_double_tx` applies with
    the largest frame: 121, 135 and 134 ms. -/
theorem clock_room_values :
    Election.slotMs 7 - Election.toa 7 (Election.maxPacket 7) = 121 ∧
    Election.slotMs 9 - Election.toa 9 (Election.maxPacket 9) = 135 ∧
    Election.slotMs 12 - Election.toa 12 (Election.maxPacket 12) = 134 := by
  decide +kernel

end LoRaMesher.Merge
