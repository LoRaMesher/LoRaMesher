/-
  LoRaMesher.Formation.Hail
  Design study, no firmware function is mirrored here.

  "Hail and defer": a cold start in which AUTO nodes announce themselves
  before anyone creates a network. Time is cut into `K` rounds of `B`
  positions. In every round a node that is still a candidate sends one short
  frame (the hail, an NM_CLAIM on the wire) in a position it draws at random
  and listens in all other positions. A node that receives the hail of a
  node with a lower address defers: it stops hailing and waits for the
  beacon. A node that is still a candidate after the last round creates the
  network.

  This file models the hardest case for collisions: all nodes start in the
  same millisecond, so their rounds and positions are aligned. Two hails in
  the same position destroy each other for every listener (no capture
  effect is assumed) and a node cannot receive in the position in which it
  transmits. Which frames arrive is an input: `link j i r` says whether the
  hail of `j` in round `r` reaches `i` (range, loss, one-way links).

  Proven for any number of nodes: the lowest address always ends as manager,
  a node that never receives a lower hail always ends as manager, and one
  round in which the lowest address is alone in its position and is heard
  is enough for it to be the only manager. For two nodes without loss the
  bad case is exactly "the same position in every round".
-/
import LoRaMesher.Formation.Numbers

namespace LoRaMesher.Formation

open LoRaMesher.Election

/-- One cold start. `ι` is the set of nodes, `nodes` lists them. -/
structure Setup (ι : Type) where
  nodes : List ι
  addr : ι → Nat
  /-- Hail rounds. -/
  K : Nat
  /-- Positions per round. -/
  B : Nat
  /-- The position node `i` draws in round `r`. -/
  pos : ι → Nat → Nat
  /-- The hail of the first node in round `r` reaches the second node. -/
  link : ι → ι → Nat → Bool

variable {ι : Type}

/-- The candidates that transmit in position `q` of round `r`. -/
def txs (s : Setup ι) (act : ι → Bool) (r q : Nat) : List ι :=
  s.nodes.filter (fun j => act j && s.pos j r == q)

/-- One position. A single transmitter is heard by every node its frame
    reaches, and the ones with a higher address defer. No transmitter or a
    collision changes nothing. -/
def tick (s : Setup ι) (r : Nat) (act : ι → Bool) (q : Nat) : ι → Bool := fun i =>
  match txs s act r q with
  | [j] => act i && !(decide (s.addr j < s.addr i) && s.link j i r)
  | _ => act i

/-- One round: the positions in order. -/
def round (s : Setup ι) (act : ι → Bool) (r : Nat) : ι → Bool :=
  (List.range s.B).foldl (tick s r) act

/-- Who is still a candidate after the last round. Everybody starts as one. -/
def final (s : Setup ι) : ι → Bool :=
  (List.range s.K).foldl (round s) (fun _ => true)

/-- Node `i` creates the network. -/
def Manager (s : Setup ι) (i : ι) : Prop := final s i = true

/-! ## Fold lemmas -/

theorem foldl_inv {α β : Type} (f : α → β → α) (I : α → Prop) (l : List β)
    (h : ∀ a, ∀ b ∈ l, I a → I (f a b)) (a : α) (ha : I a) : I (l.foldl f a) := by
  induction l generalizing a with
  | nil => exact ha
  | cons x xs ih =>
    simp only [List.foldl_cons]
    exact ih (fun a b hb => h a b (List.mem_cons_of_mem _ hb)) _
      (h a x List.mem_cons_self ha)

/-- If the invariant `I` holds throughout, step `x` turns `I` into `P` and
    `P` is kept by every step, then `P` holds at the end. -/
theorem foldl_reach {α β : Type} (f : α → β → α) (I P : α → Prop) (l : List β) (x : β)
    (hx : x ∈ l) (hI : ∀ a b, I a → I (f a b)) (hP : ∀ a b, P a → P (f a b))
    (hstep : ∀ a, I a → P (f a x)) (a : α) (ha : I a) : P (l.foldl f a) := by
  induction l generalizing a with
  | nil => cases hx
  | cons y ys ih =>
    simp only [List.foldl_cons]
    rcases List.mem_cons.mp hx with rfl | hmem
    · exact foldl_inv f P ys (fun a b _ => hP a b) _ (hstep a ha)
    · exact ih hmem _ (hI a y ha)

theorem filter_singleton (p : ι → Bool) (l : List ι) (m : ι) (hnd : l.Nodup) (hm : m ∈ l)
    (hpm : p m = true) (honly : ∀ j ∈ l, p j = true → j = m) : l.filter p = [m] := by
  induction l with
  | nil => cases hm
  | cons x xs ih =>
    have hx : x ∉ xs := (List.nodup_cons.mp hnd).1
    have hxs : xs.Nodup := (List.nodup_cons.mp hnd).2
    by_cases hxm : x = m
    · subst hxm
      have hnil : xs.filter p = [] := by
        rw [List.filter_eq_nil_iff]
        intro j hj hpj
        have := honly j (List.mem_cons_of_mem _ hj) hpj
        subst this
        exact hx hj
      simp [hpm, hnil]
    · have hpx : p x = false := by
        cases h : p x with
        | false => rfl
        | true => exact absurd (honly x List.mem_cons_self h) hxm
      have hm' : m ∈ xs := by
        rcases List.mem_cons.mp hm with h | h
        · exact absurd h.symm hxm
        · exact h
      simp only [List.filter_cons, hpx, Bool.false_eq_true, ↓reduceIte]
      exact ih hxs hm' (fun j hj => honly j (List.mem_cons_of_mem _ hj))

/-! ## Liveness -/

/-- A position never turns a deferred node back into a candidate. -/
theorem tick_mono (s : Setup ι) (r q : Nat) (act : ι → Bool) (i : ι)
    (h : act i = false) : tick s r act q i = false := by
  unfold tick
  split
  · simp [h]
  · exact h

/-- A node that no lower hail reaches stays a candidate. -/
theorem tick_keeps (s : Setup ι) (r q : Nat) (act : ι → Bool) (i : ι)
    (hdeaf : ∀ j, s.addr j < s.addr i → s.link j i r = false) (h : act i = true) :
    tick s r act q i = true := by
  unfold tick
  split
  · rename_i j _
    by_cases hj : s.addr j < s.addr i
    · simp [h, hdeaf j hj]
    · simp [h, hj]
  · exact h

/-- LIVENESS, and the limit of every scheme of this kind: a node that
    receives no hail from a lower address creates a network. This covers the
    lowest address, a node out of range of all lower ones, a one-way link
    towards it that is dead, and the loss of every hail it should hear. -/
theorem hail_unheard_creates (s : Setup ι) (i : ι)
    (hdeaf : ∀ j r, s.addr j < s.addr i → s.link j i r = false) : Manager s i := by
  unfold Manager final
  apply foldl_inv (round s) (fun a => a i = true)
  · intro a r _ ha
    unfold round
    apply foldl_inv (tick s r) (fun a => a i = true)
    · intro a q _ ha
      exact tick_keeps s r q a i (fun j hj => hdeaf j r hj) ha
    · exact ha
  · rfl

/-- The lowest address always creates a network, whatever is lost. -/
theorem hail_lowest_creates (s : Setup ι) (m : ι) (hm : ∀ j, s.addr m ≤ s.addr j) :
    Manager s m :=
  hail_unheard_creates s m (fun j _ hj => by have := hm j; omega)

/-! ## Safety -/

/-- SAFETY. `m` has the lowest address. If in some round `r` no other node
    drew the position of `m`, and that one hail of `m` reaches node `i`,
    then `i` does not create a network. The other rounds may be lost or
    collide in any way. -/
theorem hail_defers (s : Setup ι) (m i : ι) (r : Nat) (hnd : s.nodes.Nodup)
    (hmem : m ∈ s.nodes) (hm : ∀ j, s.addr m ≤ s.addr j) (hlow : s.addr m < s.addr i)
    (hr : r < s.K) (hpos : s.pos m r < s.B)
    (halone : ∀ j ∈ s.nodes, j ≠ m → s.pos j r ≠ s.pos m r)
    (hlink : s.link m i r = true) : ¬ Manager s i := by
  have hdeafm : ∀ r j, s.addr j < s.addr m → s.link j m r = false :=
    fun _ j hj => by have := hm j; omega
  have hround_I : ∀ a r, a m = true → round s a r m = true := by
    intro a r ha
    unfold round
    exact foldl_inv (tick s r) (fun a => a m = true) _
      (fun a q _ ha => tick_keeps s r q a m (hdeafm r) ha) a ha
  have hround_P : ∀ a r, a i = false → round s a r i = false := by
    intro a r ha
    unfold round
    exact foldl_inv (tick s r) (fun a => a i = false) _
      (fun a q _ ha => tick_mono s r q a i ha) a ha
  have hfinal : final s i = false := by
    unfold final
    apply foldl_reach (round s) (fun a => a m = true) (fun a => a i = false) _ r
      (List.mem_range.mpr hr) hround_I hround_P
    · intro a ha
      unfold round
      apply foldl_reach (tick s r) (fun a => a m = true) (fun a => a i = false) _ (s.pos m r)
        (List.mem_range.mpr hpos)
        (fun a q ha => tick_keeps s r q a m (hdeafm r) ha)
        (fun a q ha => tick_mono s r q a i ha)
      · intro a ha
        have htx : txs s a r (s.pos m r) = [m] := by
          unfold txs
          apply filter_singleton _ _ m hnd hmem
          · simp [ha]
          · intro j hj hp
            apply Classical.byContradiction
            intro hne
            have := halone j hj hne
            simp only [Bool.and_eq_true, beq_iff_eq] at hp
            exact this hp.2
        unfold tick
        rw [htx]
        simp [hlow, hlink]
      · exact ha
    · rfl
  intro hmgr
  unfold Manager at hmgr
  rw [hfinal] at hmgr
  cases hmgr

/-- ONE MANAGER. If every other node receives, in some round, a hail that
    the lowest address sent alone in its position, the lowest address is the
    only manager. -/
theorem hail_one_manager (s : Setup ι) (m : ι) (hnd : s.nodes.Nodup) (hmem : m ∈ s.nodes)
    (hlow : ∀ i, i ≠ m → s.addr m < s.addr i)
    (hheard : ∀ i, i ≠ m → ∃ r, r < s.K ∧ s.pos m r < s.B ∧
      (∀ j ∈ s.nodes, j ≠ m → s.pos j r ≠ s.pos m r) ∧ s.link m i r = true) :
    Manager s m ∧ ∀ i, Manager s i → i = m := by
  have hm : ∀ j, s.addr m ≤ s.addr j := by
    intro j
    by_cases h : j = m
    · subst h; exact Nat.le_refl _
    · exact Nat.le_of_lt (hlow j h)
  refine ⟨hail_lowest_creates s m hm, ?_⟩
  intro i hi
  apply Classical.byContradiction
  intro hne
  obtain ⟨r, hr, hpos, halone, hlink⟩ := hheard i hne
  exact hail_defers s m i r hnd hmem hm (hlow i hne) hr hpos halone hlink hi

/-! ## Two nodes -/

/-- Two nodes: `true` has the lower address. `ok r` says whether the hail of
    the lower node in round `r` reaches the higher one when it is sent alone. -/
def pairSetup (K B : Nat) (posLow posHigh : Nat → Nat) (ok : Nat → Bool) : Setup Bool where
  nodes := [true, false]
  addr := fun b => if b then 1 else 2
  K := K
  B := B
  pos := fun b => if b then posLow else posHigh
  link := fun _ _ r => ok r

/-- The higher node defers as soon as one round has different positions and
    its hail is not lost. With `L` lost frames, `L + 1` rounds with different
    positions are enough. -/
theorem pair_defers (K B : Nat) (posLow posHigh : Nat → Nat) (ok : Nat → Bool) (r : Nat)
    (hr : r < K) (hpos : posLow r < B) (hdiff : posHigh r ≠ posLow r) (hok : ok r = true) :
    Manager (pairSetup K B posLow posHigh ok) true ∧
    ¬ Manager (pairSetup K B posLow posHigh ok) false := by
  have hm : ∀ j, (pairSetup K B posLow posHigh ok).addr true ≤
      (pairSetup K B posLow posHigh ok).addr j := by
    intro j; cases j <;> simp [pairSetup]
  refine ⟨hail_lowest_creates _ true hm, ?_⟩
  apply hail_defers (pairSetup K B posLow posHigh ok) true false r (by simp [pairSetup])
    (by simp [pairSetup]) hm (by simp [pairSetup]) hr hpos
  · intro j hj hne
    cases j
    · simpa [pairSetup] using hdiff
    · exact absurd rfl hne
  · simpa [pairSetup] using hok

/-- The bad case of the aligned start: the same position in every round.
    Both nodes transmit together every time, neither hears the other, both
    create a network. -/
theorem risk_pair_same_positions (K B : Nat) (posLow posHigh : Nat → Nat) (ok : Nat → Bool)
    (hsame : ∀ r, r < K → posHigh r = posLow r) :
    Manager (pairSetup K B posLow posHigh ok) true ∧
    Manager (pairSetup K B posLow posHigh ok) false := by
  have hboth : final (pairSetup K B posLow posHigh ok) true = true ∧
      final (pairSetup K B posLow posHigh ok) false = true := by
    unfold final
    apply foldl_inv (round (pairSetup K B posLow posHigh ok))
      (fun a => a true = true ∧ a false = true)
    · intro a r hr ha
      have hs := hsame r (List.mem_range.mp hr)
      unfold round
      apply foldl_inv (tick (pairSetup K B posLow posHigh ok) r)
        (fun a => a true = true ∧ a false = true)
      · intro a q _ ha
        have htick : ∀ b, tick (pairSetup K B posLow posHigh ok) r a q b = a b := by
          intro b
          unfold tick txs
          by_cases hq : posLow r = q
          · simp [pairSetup, ha.1, ha.2, hs, hq]
          · simp [pairSetup, ha.1, ha.2, hs, hq]
        rw [htick true, htick false]; exact ha
      · exact ha
    · exact ⟨rfl, rfl⟩
  exact hboth

/-- Without loss the two outcomes above are the only ones: two managers
    exactly when the positions agree in every round. -/
theorem pair_two_managers_iff (K B : Nat) (posLow posHigh : Nat → Nat)
    (hpos : ∀ r, posLow r < B) :
    (Manager (pairSetup K B posLow posHigh (fun _ => true)) true ∧
     Manager (pairSetup K B posLow posHigh (fun _ => true)) false) ↔
    ∀ r, r < K → posHigh r = posLow r := by
  constructor
  · intro h r hr
    apply Classical.byContradiction
    intro hne
    exact (pair_defers K B posLow posHigh (fun _ => true) r hr (hpos r) hne rfl).2 h.2
  · exact risk_pair_same_positions K B posLow posHigh _

/-- A link that is dead from the lower node to the higher one: two managers,
    whatever the positions. The higher node could not join the lower one
    either, so this is a limit of the radio link and of no particular rule. -/
theorem limit_one_way_link (K B : Nat) (posLow posHigh : Nat → Nat) :
    Manager (pairSetup K B posLow posHigh (fun _ => false)) true ∧
    Manager (pairSetup K B posLow posHigh (fun _ => false)) false := by
  constructor <;> apply hail_unheard_creates <;> intro j r _ <;> rfl

/-- A concrete run, evaluated by the kernel. Five nodes, three rounds of
    eight positions. Round 0: the two lowest addresses collide in position 2.
    Round 1: address 1 is alone and everybody defers to it. -/
def exampleSetup : Setup (Fin 5) where
  nodes := [0, 1, 2, 3, 4]
  addr := fun i => i.val + 1
  K := 3
  B := 8
  pos := fun i r =>
    match r, i.val with
    | 0, 0 => 2 | 0, 1 => 2 | 0, 2 => 5 | 0, 3 => 7 | 0, _ => 5
    | 1, 0 => 4 | 1, 1 => 0 | 1, 2 => 1 | 1, 3 => 1 | 1, _ => 6
    | _, n => n
  link := fun _ _ _ => true

theorem example_one_manager :
    (exampleSetup.nodes.map (final exampleSetup)) = [true, false, false, false, false] := by
  decide

/-! ## Durations of the hail phase -/

/-- One position: the hail with a guard before and after, rounded up to
    50 ms. -/
def posMs (sf : Nat) : Nat := ((toa sf nmClaimBytes + 2 * guardMs + 49) / 50) * 50

/-- From power-on to `CreateNetwork` for the node that wins: `K` hail rounds
    and one more round of listening, so that the answer of a manager that
    heard the last hail still arrives. The duration is the same for every
    node, there is no timer race. -/
def hailPhaseMs (sf K B : Nat) : Nat := (K + 1) * B * posMs sf

theorem posMs_values : posMs 7 = 150 ∧ posMs 9 = 250 ∧ posMs 12 = 1100 := by
  decide +kernel

/-- Three rounds of eight positions: 4.8 s, 8 s and 35.2 s. Three rounds of
    four positions: 2.4 s, 4 s and 17.6 s. -/
theorem hailPhase_values :
    hailPhaseMs 7 3 8 = 4800 ∧ hailPhaseMs 9 3 8 = 8000 ∧ hailPhaseMs 12 3 8 = 35200 ∧
    hailPhaseMs 7 3 4 = 2400 ∧ hailPhaseMs 9 3 4 = 4000 ∧ hailPhaseMs 12 3 4 = 17600 := by
  decide +kernel

/-- Air time of the hails of one node in one cold start, ms, `K = 3`. -/
theorem hail_airtime :
    3 * toa 7 nmClaimBytes = 123 ∧ 3 * toa 9 nmClaimBytes = 432 ∧
    3 * toa 12 nmClaimBytes = 2973 := by
  decide +kernel

end LoRaMesher.Formation
