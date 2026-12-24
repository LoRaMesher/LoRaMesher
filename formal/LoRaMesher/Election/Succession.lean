/-
  LoRaMesher.Election.Succession
  Ranked succession on the surviving schedule, for any number of nodes.

  Time is counted in superframes. Every member keeps its schedule when the
  beacons stop. At each superframe start a member that heard no beacon adds
  one to its counter (as `HandleSuperframeStart` does today). When the
  counter of an electable member reaches its own threshold the member takes
  over: it raises the term by one, names itself manager and sends the beacon
  of that same superframe in sync slot 0. Thresholds of different members
  are at least `w` superframes apart. A member that hears a beacon whose
  view is not worse than its own adopts it and clears its counter.

  The topology and the loss are in the oracle `rx`: `rx r x = some m` says
  that node `x` processes, in superframe `r`, a beacon that manager `m`
  originated (directly or forwarded through the sync slots).
-/
import LoRaMesher.Election.Flood

namespace LoRaMesher.Election

/-- Per-node state of the design. `slot` is the control slot index, which
    also fixes the data slots. -/
structure SNode where
  view : View
  missed : Nat
  slot : Nat
  deriving DecidableEq, Repr

/-- Static facts about the nodes that are alive. -/
structure Params (ι : Type) where
  addr : ι → Nat
  /-- Takeover threshold in missed beacons. -/
  thr : ι → Nat
  /-- `false` for NODE_ONLY. -/
  electable : ι → Bool

section
variable {ι : Type}

/-- Superframe start: a manager does nothing, a member counts one more
    missed beacon and takes over at its threshold. -/
def tick (P : Params ι) (s : ι → SNode) (x : ι) : SNode :=
  let n := s x
  if n.view.mgr = P.addr x then n
  else if P.electable x = true ∧ P.thr x ≤ n.missed + 1 then
    { n with view := ⟨n.view.term + 1, P.addr x⟩, missed := 0 }
  else { n with missed := n.missed + 1 }

/-- The receiver accepts a beacon whose view is its own or better. -/
def accepts (own heard : View) : Prop :=
  own.term < heard.term ∨ (own.term = heard.term ∧ heard.mgr ≤ own.mgr)

instance (a b : View) : Decidable (accepts a b) := by unfold accepts; infer_instance

/-- Sync band of the superframe: a member that processes an acceptable
    beacon adopts its view and clears the counter. -/
def recv (P : Params ι) (s : ι → SNode) (rx : ι → Option ι) (x : ι) : SNode :=
  let n := s x
  if n.view.mgr = P.addr x then n
  else match rx x with
    | some m => if accepts n.view (s m).view then { n with view := (s m).view, missed := 0 } else n
    | none => n

/-- One superframe. -/
def sfStep (P : Params ι) (s : ι → SNode) (rx : ι → Option ι) : ι → SNode :=
  recv P (tick P s) rx

/-- State at the start of superframe `r`. -/
def runS (P : Params ι) (rx : Nat → ι → Option ι) (s0 : ι → SNode) : Nat → (ι → SNode)
  | 0 => s0
  | r + 1 => sfStep P (runS P rx s0 r) (rx r)

def isMgrS (P : Params ι) (s : ι → SNode) (x : ι) : Prop := (s x).view.mgr = P.addr x

instance (P : Params ι) (s : ι → SNode) (x : ι) : Decidable (isMgrS P s x) := by
  unfold isMgrS; infer_instance

theorem tick_takeover (P : Params ι) (s : ι → SNode) (x : ι)
    (h1 : (s x).view.mgr ≠ P.addr x)
    (h2 : P.electable x = true ∧ P.thr x ≤ (s x).missed + 1) :
    tick P s x = { (s x) with view := ⟨(s x).view.term + 1, P.addr x⟩, missed := 0 } := by
  simp only [tick, h1, h2, and_self, ↓reduceIte]

theorem tick_count (P : Params ι) (s : ι → SNode) (x : ι)
    (h1 : (s x).view.mgr ≠ P.addr x)
    (h2 : ¬ (P.electable x = true ∧ P.thr x ≤ (s x).missed + 1)) :
    tick P s x = { (s x) with missed := (s x).missed + 1 } := by
  simp only [tick, h1, h2, ↓reduceIte]

/-- NO REJOIN. No rule of the design writes the control slot index. Holds
    for every oracle, with or without loss, with one manager or several. -/
theorem succession_keeps_slots (P : Params ι) (rx : Nat → ι → Option ι) (s0 : ι → SNode) :
    ∀ r x, (runS P rx s0 r x).slot = (s0 x).slot := by
  intro r
  induction r with
  | zero => intro x; rfl
  | succ r ih =>
    intro x
    have ht : (tick P (runS P rx s0 r) x).slot = (s0 x).slot := by
      simp only [tick]; split
      · exact ih x
      · split <;> exact ih x
    show (recv P (tick P (runS P rx s0 r)) (rx r) x).slot = (s0 x).slot
    simp only [recv]; split
    · exact ht
    · split
      · split
        · exact ht
        · exact ht
      · exact ht

/-- The assumptions of the succession theorem. `j` is the electable node
    with the lowest threshold, `dead` the address of the lost manager, `t`
    its term, `L` the loss bound: a node misses at most `L - 1` beacons in a
    row of a manager that is alive. -/
structure Setting (P : Params ι) (rx : Nat → ι → Option ι) (s0 : ι → SNode)
    (j : ι) (dead t L w : Nat) : Prop where
  addr_inj : ∀ x y, P.addr x = P.addr y → x = y
  dead_ne : ∀ x, P.addr x ≠ dead
  /-- Everyone still follows the dead manager. -/
  init_view : ∀ x, (s0 x).view = ⟨t, dead⟩
  /-- Its last beacons were missed by at most `L - 1` superframes. -/
  init_missed : ∀ x, (s0 x).missed + 1 ≤ L
  j_electable : P.electable j = true
  j_thr : L ≤ P.thr j
  /-- Thresholds of the other electable nodes are at least `w` later. -/
  gap : ∀ x, x ≠ j → P.electable x = true → P.thr j + w ≤ P.thr x
  w_ok : 2 * L ≤ w + 1
  /-- A beacon comes from a node that is manager in that superframe. -/
  rx_valid : ∀ r x m, rx r x = some m → isMgrS P (tick P (runS P rx s0 r)) m
  /-- Loss assumption: once `j` sends beacons, every other node processes
      one of them in every window of `L` superframes. -/
  rx_live : ∀ r x, x ≠ j → P.thr j ≤ r + (s0 j).missed + 1 →
    ∃ r', r ≤ r' ∧ r' < r + L ∧ rx r' x = some j

/-- Superframe in which `j` takes over and sends its first beacon. -/
def takeover (P : Params ι) (s0 : ι → SNode) (j : ι) : Nat := P.thr j - (s0 j).missed - 1

/-- What holds at the start of superframe `r`. -/
def Inv (P : Params ι) (rx : Nat → ι → Option ι) (s0 : ι → SNode) (j : ι) (dead t : Nat)
    (r : Nat) (s : ι → SNode) : Prop :=
  let f := takeover P s0 j
  (r ≤ f → ∀ x, (s x).view = ⟨t, dead⟩ ∧ (s x).missed = (s0 x).missed + r) ∧
  (f < r → (s j).view = ⟨t + 1, P.addr j⟩ ∧
    ∀ x, x ≠ j →
      ((s x).view = ⟨t, dead⟩ ∧ (s x).missed = (s0 x).missed + r ∧
          ∀ r', f ≤ r' → r' < r → rx r' x ≠ some j) ∨
      ((s x).view = ⟨t + 1, P.addr j⟩ ∧
          ∃ a, f ≤ a ∧ a < r ∧ (s x).missed + 1 + a = r ∧ rx a x = some j ∧
            ∀ r', a < r' → r' < r → rx r' x ≠ some j))

theorem inv_all (P : Params ι) (rx : Nat → ι → Option ι) (s0 : ι → SNode)
    (j : ι) (dead t L w : Nat) (H : Setting P rx s0 j dead t L w) :
    ∀ r, Inv P rx s0 j dead t r (runS P rx s0 r) := by
  have hf : takeover P s0 j + (s0 j).missed + 1 = P.thr j := by
    have := H.init_missed j; have := H.j_thr; simp only [takeover]; omega
  intro r
  induction r with
  | zero =>
    refine ⟨fun _ x => ⟨H.init_view x, rfl⟩, fun h => absurd h (Nat.not_lt_zero _)⟩
  | succ r ih =>
    have hdn : ∀ x, dead ≠ P.addr x := fun x e => H.dead_ne x e.symm
    by_cases hr : r ≤ takeover P s0 j
    · -- nobody is manager at the start of superframe r
      have hI := ih.1 hr
      -- after the tick
      have htj : r = takeover P s0 j →
          tick P (runS P rx s0 r) j = { (runS P rx s0 r j) with
            view := ⟨t + 1, P.addr j⟩, missed := 0 } := by
        intro he
        have h := tick_takeover P (runS P rx s0 r) j (by rw [(hI j).1]; exact hdn j)
          ⟨H.j_electable, by rw [(hI j).2]; omega⟩
        rw [h, (hI j).1]
      have htx : ∀ x, (x ≠ j ∨ r < takeover P s0 j) →
          tick P (runS P rx s0 r) x = { (runS P rx s0 r x) with
            missed := (s0 x).missed + r + 1 } := by
        intro x hx
        have h := tick_count P (runS P rx s0 r) x (by rw [(hI x).1]; exact hdn x) (by
          intro hc
          rw [(hI x).2] at hc
          rcases hx with hx | hx
          · have := H.gap x hx hc.1
            have := H.init_missed x; have := H.w_ok
            omega
          · by_cases hxj : x = j
            · subst hxj; omega
            · have := H.gap x hxj hc.1
              have := H.init_missed x; have := H.w_ok
              omega)
        rw [h, (hI x).2]
      by_cases he : r = takeover P s0 j
      · -- superframe of the takeover
        have hmgr : ∀ m, isMgrS P (tick P (runS P rx s0 r)) m → m = j := by
          intro m hm
          apply Classical.byContradiction
          intro hne
          simp only [isMgrS, htx m (Or.inl hne), (hI m).1] at hm
          exact hdn m hm
        refine ⟨fun h => by omega, fun _ => ⟨?_, ?_⟩⟩
        · show (recv P (tick P (runS P rx s0 r)) (rx r) j).view = _
          simp only [recv, htj he, ite_true]
        · intro x hx
          show _ ∨ _
          have hxt := htx x (Or.inl hx)
          cases hrx : rx r x with
          | none =>
            left
            refine ⟨?_, ?_, ?_⟩
            · show (recv P (tick P (runS P rx s0 r)) (rx r) x).view = _
              simp only [recv, hxt, (hI x).1, hdn x, ite_false, hrx]
            · show (recv P (tick P (runS P rx s0 r)) (rx r) x).missed = _
              simp only [recv, hxt, (hI x).1, hdn x, ite_false, hrx]; omega
            · intro r' h1 h2
              have : r' = r := by omega
              subst this; rw [hrx]; simp
          | some m =>
            have hmj : m = j := hmgr m (H.rx_valid r x m hrx)
            subst hmj
            right
            refine ⟨?_, r, by omega, by omega, ?_, hrx, fun r' h1 h2 => by omega⟩
            · show (recv P (tick P (runS P rx s0 r)) (rx r) x).view = _
              simp only [recv, hxt, (hI x).1, hdn x, ite_false, hrx, htj he, accepts]
              simp
            · show (recv P (tick P (runS P rx s0 r)) (rx r) x).missed + 1 + r = r + 1
              simp only [recv, hxt, (hI x).1, hdn x, ite_false, hrx, htj he, accepts]
              simp; omega
      · -- before the takeover: no beacon at all
        have hlt : r < takeover P s0 j := by omega
        have hnone : ∀ x, rx r x = none := by
          intro x
          cases hrx : rx r x with
          | none => rfl
          | some m =>
            have hm := H.rx_valid r x m hrx
            simp only [isMgrS, htx m (Or.inr hlt), (hI m).1] at hm
            exact absurd hm (hdn m)
        refine ⟨fun _ x => ?_, fun h => by omega⟩
        have hxt := htx x (Or.inr hlt)
        constructor
        · show (recv P (tick P (runS P rx s0 r)) (rx r) x).view = _
          simp only [recv, hxt, (hI x).1, hdn x, ite_false, hnone x]
        · show (recv P (tick P (runS P rx s0 r)) (rx r) x).missed = _
          simp only [recv, hxt, (hI x).1, hdn x, ite_false, hnone x]; omega
    · -- `j` is manager
      have hlt : takeover P s0 j < r := by omega
      obtain ⟨hj, hothers⟩ := ih.2 hlt
      have htj : tick P (runS P rx s0 r) j = runS P rx s0 r j := by
        simp only [tick, hj, ite_true]
      have hxne : ∀ x, x ≠ j → P.addr j ≠ P.addr x := fun x hx e => hx (H.addr_inj j x e).symm
      -- the tick of the others never takes over
      have htx : ∀ x, x ≠ j →
          tick P (runS P rx s0 r) x = { (runS P rx s0 r x) with
            missed := (runS P rx s0 r x).missed + 1 } := by
        intro x hx
        rcases hothers x hx with ⟨hv, hmis, hno⟩ | ⟨hv, a, ha1, ha2, hmis, _, hno⟩
        · apply tick_count P (runS P rx s0 r) x (by rw [hv]; exact hdn x)
          intro hc
          obtain ⟨r', h1, h2, h3⟩ := H.rx_live (takeover P s0 j) x hx (by omega)
          have : ¬ r' < r := fun hlt' => hno r' h1 hlt' h3
          have := H.gap x hx hc.1
          have := H.init_missed x; have := H.w_ok
          omega
        · apply tick_count P (runS P rx s0 r) x (by rw [hv]; exact hxne x hx)
          intro hc
          obtain ⟨r', h1, h2, h3⟩ := H.rx_live (a + 1) x hx (by omega)
          have : ¬ r' < r := fun hlt' => hno r' (by omega) hlt' h3
          have := H.gap x hx hc.1
          have := H.j_thr; have := H.w_ok
          omega
      have hmgr : ∀ m, isMgrS P (tick P (runS P rx s0 r)) m → m = j := by
        intro m hm
        apply Classical.byContradiction
        intro hne
        simp only [isMgrS, htx m hne] at hm
        rcases hothers m hne with ⟨hv, _⟩ | ⟨hv, _⟩
        · rw [hv] at hm; exact hdn m hm
        · rw [hv] at hm; exact hxne m hne hm
      refine ⟨fun h => by omega, fun _ => ⟨?_, ?_⟩⟩
      · show (recv P (tick P (runS P rx s0 r)) (rx r) j).view = _
        simp only [recv, htj, hj, ite_true]
      · intro x hx
        show _ ∨ _
        have hxt := htx x hx
        have hjv : (tick P (runS P rx s0 r) j).view = ⟨t + 1, P.addr j⟩ := by rw [htj]; exact hj
        by_cases hrx : rx r x = some j
        · right
          refine ⟨?_, r, by omega, by omega, ?_, hrx, fun r' h1 h2 => by omega⟩
          · show (recv P (tick P (runS P rx s0 r)) (rx r) x).view = _
            rcases hothers x hx with ⟨hv, _⟩ | ⟨hv, _⟩
            · simp only [recv, hxt, hv, hdn x, ite_false, hrx, hjv, accepts]; simp
            · simp only [recv, hxt, hv, hxne x hx, ite_false, hrx, hjv, accepts]; simp
          · show (recv P (tick P (runS P rx s0 r)) (rx r) x).missed + 1 + r = r + 1
            rcases hothers x hx with ⟨hv, _⟩ | ⟨hv, _⟩
            · simp only [recv, hxt, hv, hdn x, ite_false, hrx, hjv, accepts]; simp; omega
            · simp only [recv, hxt, hv, hxne x hx, ite_false, hrx, hjv, accepts]; simp; omega
        · -- no beacon of `j` processed: nothing else can be accepted
          have hsame : recv P (tick P (runS P rx s0 r)) (rx r) x = tick P (runS P rx s0 r) x := by
            cases hrx' : rx r x with
            | none =>
              simp only [recv, hrx']
              split <;> rfl
            | some m =>
              have := hmgr m (H.rx_valid r x m hrx')
              subst this
              exact absurd hrx' hrx
          have hstep : runS P rx s0 (r + 1) x = { (runS P rx s0 r x) with
              missed := (runS P rx s0 r x).missed + 1 } := by
            show recv P (tick P (runS P rx s0 r)) (rx r) x = _
            rw [hsame, hxt]
          rcases hothers x hx with ⟨hv, hmis, hno⟩ | ⟨hv, a, ha1, ha2, hmis, hra, hno⟩
          · left
            refine ⟨by rw [hstep]; exact hv, by rw [hstep]; show _ + 1 = _; omega, ?_⟩
            intro r' h1 h2
            by_cases h3 : r' = r
            · subst h3; exact hrx
            · exact hno r' h1 (by omega)
          · right
            refine ⟨by rw [hstep]; exact hv, a, ha1, by omega,
              by rw [hstep]; show _ + 1 + 1 + a = _; omega, hra, ?_⟩
            intro r' h1 h2
            by_cases h3 : r' = r
            · subst h3; exact hrx
            · exact hno r' h1 (by omega)

/-- SAFETY, LIVENESS and TIME of ranked succession, any number of nodes.
    Under `Setting`:
    1. no node other than `j` is ever manager, in any superframe,
    2. `j` is manager from superframe `takeover + 1` on, having sent its
       first beacon in superframe `takeover`, which is at most
       `thr j - 1`, so at most `thr j` superframes after the last beacon of
       the dead manager,
    3. from superframe `takeover + L` on every node follows `j` in the new
       term. -/
theorem succession_one_manager (P : Params ι) (rx : Nat → ι → Option ι) (s0 : ι → SNode)
    (j : ι) (dead t L w : Nat) (H : Setting P rx s0 j dead t L w) :
    (∀ r x, x ≠ j → ¬ isMgrS P (runS P rx s0 r) x) ∧
    (∀ r, takeover P s0 j < r → isMgrS P (runS P rx s0 r) j) ∧
    takeover P s0 j + 1 ≤ P.thr j ∧
    (∀ r, takeover P s0 j + L ≤ r → ∀ x, (runS P rx s0 r x).view = ⟨t + 1, P.addr j⟩) := by
  have hinv := inv_all P rx s0 j dead t L w H
  have hf : takeover P s0 j + (s0 j).missed + 1 = P.thr j := by
    have := H.init_missed j; have := H.j_thr; simp only [takeover]; omega
  have hL : 1 ≤ L := by have := H.init_missed j; omega
  refine ⟨?_, ?_, by omega, ?_⟩
  · intro r x hx hm
    by_cases hr : r ≤ takeover P s0 j
    · have := ((hinv r).1 hr x).1
      simp only [isMgrS, this] at hm
      exact H.dead_ne x hm.symm
    · rcases ((hinv r).2 (by omega)).2 x hx with ⟨hv, _⟩ | ⟨hv, _⟩
      · simp only [isMgrS, hv] at hm; exact H.dead_ne x hm.symm
      · simp only [isMgrS, hv] at hm; exact hx (H.addr_inj x j hm.symm)
  · intro r hr
    simp only [isMgrS, ((hinv r).2 hr).1]
  · intro r hr x
    have h2 := (hinv r).2 (by omega)
    by_cases hx : x = j
    · subst hx; exact h2.1
    · rcases h2.2 x hx with ⟨_, _, hno⟩ | ⟨hv, _⟩
      · obtain ⟨r', h1, h2', h3⟩ := H.rx_live (takeover P s0 j) x hx (by omega)
        exact absurd h3 (hno r' h1 (by omega))
      · exact hv

/-! ## The assumptions can be met

  `Setting` contains a statement about the run itself (`rx_valid`). The
  theorem below shows the assumptions are consistent: for every static
  configuration that meets the conditions on thresholds, the worst oracle
  the loss bound allows (every node loses `L - 1` of every `L` beacons of
  the successor) satisfies `Setting`. -/

theorem tick_mgr (P : Params ι) (s : ι → SNode) (x : ι) (h : (s x).view.mgr = P.addr x) :
    tick P s x = s x := by
  simp only [tick, h, ↓reduceIte]

theorem recv_none (P : Params ι) (s : ι → SNode) (rx : ι → Option ι) (x : ι)
    (h : rx x = none) : recv P s rx x = s x := by
  simp only [recv, h]
  split <;> rfl

/-- Every node other than `j` processes the beacon of `j` in the last
    superframe of every block of `L`, counted from the takeover `f`. -/
def worstRx [DecidableEq ι] (f L : Nat) (j : ι) : Nat → ι → Option ι :=
  fun r x => if x ≠ j ∧ f ≤ r ∧ (r - f) % L = L - 1 then some j else none

theorem setting_consistent [DecidableEq ι] (P : Params ι) (s0 : ι → SNode) (j : ι)
    (dead t L w : Nat)
    (addr_inj : ∀ x y, P.addr x = P.addr y → x = y)
    (dead_ne : ∀ x, P.addr x ≠ dead)
    (init_view : ∀ x, (s0 x).view = ⟨t, dead⟩)
    (init_missed : ∀ x, (s0 x).missed + 1 ≤ L)
    (j_electable : P.electable j = true)
    (j_thr : L ≤ P.thr j)
    (gap : ∀ x, x ≠ j → P.electable x = true → P.thr j + w ≤ P.thr x)
    (w_ok : 2 * L ≤ w + 1) :
    Setting P (worstRx (takeover P s0 j) L j) s0 j dead t L w := by
  have hL : 1 ≤ L := by have := init_missed j; omega
  have hf : takeover P s0 j + (s0 j).missed + 1 = P.thr j := by
    have := init_missed j; simp only [takeover]; omega
  have hnone : ∀ r, worstRx (takeover P s0 j) L j r j = none := by
    intro r; simp [worstRx]
  have hJ : ∀ r, (r ≤ takeover P s0 j →
        (runS P (worstRx (takeover P s0 j) L j) s0 r j).view = ⟨t, dead⟩ ∧
        (runS P (worstRx (takeover P s0 j) L j) s0 r j).missed = (s0 j).missed + r) ∧
      (takeover P s0 j < r →
        (runS P (worstRx (takeover P s0 j) L j) s0 r j).view = ⟨t + 1, P.addr j⟩) := by
    intro r
    induction r with
    | zero => exact ⟨fun _ => ⟨init_view j, rfl⟩, fun h => absurd h (Nat.not_lt_zero _)⟩
    | succ r ih =>
      have hstep : runS P (worstRx (takeover P s0 j) L j) s0 (r + 1) j =
          tick P (runS P (worstRx (takeover P s0 j) L j) s0 r) j :=
        recv_none P _ _ j (hnone r)
      rw [hstep]
      by_cases hr : r ≤ takeover P s0 j
      · obtain ⟨hv, hm⟩ := ih.1 hr
        have hne : (runS P (worstRx (takeover P s0 j) L j) s0 r j).view.mgr ≠ P.addr j := by
          rw [hv]; exact fun e => dead_ne j e.symm
        by_cases he : r = takeover P s0 j
        · rw [tick_takeover P _ j hne ⟨j_electable, by rw [hm]; omega⟩]
          exact ⟨fun h => by omega, fun _ => by rw [hv]⟩
        · rw [tick_count P _ j hne (by rw [hm]; intro hc; omega)]
          exact ⟨fun _ => ⟨hv, by show _ + 1 = _; omega⟩, fun h => by omega⟩
      · have hv := ih.2 (by omega)
        rw [tick_mgr P _ j (by rw [hv])]
        exact ⟨fun h => by omega, fun _ => hv⟩
  refine ⟨addr_inj, dead_ne, init_view, init_missed, j_electable, j_thr, gap, w_ok, ?_, ?_⟩
  · intro r x m hrx
    simp only [worstRx] at hrx
    split at hrx
    · rename_i hc
      cases hrx
      simp only [isMgrS]
      by_cases he : r = takeover P s0 j
      · obtain ⟨hv, hm⟩ := (hJ r).1 (by omega)
        rw [tick_takeover P _ j (by rw [hv]; exact fun e => dead_ne j e.symm)
          ⟨j_electable, by rw [hm]; omega⟩]
      · have hv := (hJ r).2 (by omega)
        rw [tick_mgr P _ j (by rw [hv]), hv]
    · cases hrx
  · intro r x hx hr
    have hfr : takeover P s0 j ≤ r := by omega
    have hmod := Nat.mod_lt (r - takeover P s0 j) (by omega : 0 < L)
    have hdm := Nat.div_add_mod (r - takeover P s0 j) L
    have hrw : r + (L - 1 - (r - takeover P s0 j) % L) - takeover P s0 j
        = L * ((r - takeover P s0 j) / L) + (L - 1) := by omega
    have hc : x ≠ j ∧ takeover P s0 j ≤ r + (L - 1 - (r - takeover P s0 j) % L) ∧
        (r + (L - 1 - (r - takeover P s0 j) % L) - takeover P s0 j) % L = L - 1 :=
      ⟨hx, by omega, by rw [hrw, Nat.mul_add_mod, Nat.mod_eq_of_lt (by omega)]⟩
    refine ⟨r + (L - 1 - (r - takeover P s0 j) % L), by omega, by omega, ?_⟩
    simp only [worstRx]
    split
    · rfl
    · rename_i hn; exact absurd hc hn

end

/-! ## Thresholds from the control slot index

  The rank of a member is its control slot index, which the manager handed
  out at join time and which every node already announces in its routing
  frames. No frame has to carry a succession list. -/

/-- Threshold of the member with control slot index `idx`: `base + idx * w`
    missed beacons. -/
def thrOfIndex (base w idx : Nat) : Nat := base + idx * w

/-- Distinct indices give thresholds at least `w` apart, which is the `gap`
    hypothesis of `Setting` for the member with the lowest index. -/
theorem thrOfIndex_gap (base w i j : Nat) (h : j < i) :
    thrOfIndex base w j + w ≤ thrOfIndex base w i := by
  simp only [thrOfIndex]
  have : (j + 1) * w ≤ i * w := Nat.mul_le_mul_right w h
  rw [Nat.add_mul] at this
  omega

def limP : Params (Fin 2) :=
  { addr := fun x => x.val + 10, thr := fun x => 5 + x.val, electable := fun _ => true }
def limS0 : Fin 2 → SNode := fun x => ⟨⟨7, 1⟩, 0, x.val + 1⟩
/-- Node 1 processes the beacons of node 0 from superframe 5 on. The beacon
    of superframe 4, the first one of node 0, is lost. -/
def limRx : Nat → Fin 2 → Option (Fin 2) := fun r x => if x = 1 ∧ 5 ≤ r then some 0 else none

/-- LIMIT. With thresholds closer than `2 L - 1` superframes one lost beacon
    gives two managers. Thresholds 5 and 6 (`w = 1`): node 0 takes over in
    superframe 4, node 1 misses that single beacon and takes over at the
    start of superframe 5. -/
theorem limit_gap_too_small_two_managers :
    isMgrS limP (runS limP limRx limS0 6) 0 ∧ isMgrS limP (runS limP limRx limS0 6) 1 := by
  decide

def limP2 : Params (Fin 2) :=
  { addr := fun x => x.val + 10, thr := fun x => 5 + 2 * x.val, electable := fun _ => true }
/-- Node 1 missed the last beacon of the old manager, node 0 heard it. -/
def limS02 : Fin 2 → SNode := fun x => ⟨⟨7, 1⟩, x.val, x.val + 1⟩

/-- LIMIT, the bound `w ≥ 2 L - 1` is tight. `L = 2`, thresholds 5 and 7
    (`w = 2`): node 1 missed the last beacon of the old manager and the
    first beacon of node 0, one beacon of each, which `L = 2` allows. Both
    take over. With `w = 3` this cannot happen (`succession_one_manager`). -/
theorem limit_gap_two_tight :
    isMgrS limP2 (runS limP2 limRx limS02 6) 0 ∧ isMgrS limP2 (runS limP2 limRx limS02 6) 1 := by
  decide

end LoRaMesher.Election
