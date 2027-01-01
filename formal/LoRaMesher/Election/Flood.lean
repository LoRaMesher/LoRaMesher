/-
  LoRaMesher.Election.Flood
  The merge rule of the proposed design, for any number of nodes and any
  topology: every node keeps a view (term, manager address), sends it in
  every frame it already sends in its own slots, and adopts a strictly better
  view it hears. A node is manager exactly when its view names itself.

  Nothing here depends on how the views arose. Two successors after lost
  beacons, two halves of a partition that meet again, the old manager coming
  back: each is an initial assignment of views.

  Links are directed (`E u v`: `v` can hear `u`), so asymmetric links are
  covered. Loss is covered by the notion of phase: a phase is a stretch of
  time in which every link delivered at least once.
-/
import LoRaMesher.Basic

namespace LoRaMesher.Election

/-- What a node believes about the network manager. `term` counts the
    successions of the network, `mgr` is the address of the manager. -/
structure View where
  term : Nat
  mgr : Nat
  deriving DecidableEq, Repr

/-- `a` is strictly better than `b`: newer term, or same term and lower
    manager address. -/
def View.better (a b : View) : Prop := b.term < a.term ∨ (a.term = b.term ∧ a.mgr < b.mgr)

instance (a b : View) : Decidable (a.better b) := by unfold View.better; infer_instance

theorem View.better_irrefl (a : View) : ¬ a.better a := by
  simp [View.better]

theorem View.better_asymm (a b : View) (h : a.better b) : ¬ b.better a := by
  simp only [View.better] at *; omega

theorem View.better_trans (a b c : View) (h1 : a.better b) (h2 : b.better c) : a.better c := by
  simp only [View.better] at *; omega

/-- Two different views are always ordered. -/
theorem View.better_total (a b : View) (h1 : ¬ a.better b) (h2 : ¬ b.better a) : a = b := by
  cases a; cases b
  simp only [View.better] at *
  simp only [View.mk.injEq]
  omega

/-- The receiver's rule: keep the own view unless the heard one is strictly
    better. -/
def merge (own heard : View) : View := if heard.better own then heard else own

section
variable {ι : Type} [DecidableEq ι]

/-- Node `v` hears a frame of node `u`. -/
def hearView (s : ι → View) (u v : ι) : ι → View :=
  fun x => if x = v then merge (s v) (s u) else s x

/-- A sequence of receptions `(u, v)`: `v` hears `u`. -/
def runEv (s : ι → View) : List (ι × ι) → (ι → View)
  | [] => s
  | (u, v) :: rest => runEv (hearView s u v) rest

/-- State after `n` phases, `ph i` being the receptions of phase `i`. -/
def runPh (s : ι → View) (ph : Nat → List (ι × ι)) : Nat → (ι → View)
  | 0 => s
  | n + 1 => runEv (runPh s ph n) (ph n)

theorem hearView_no_better (s : ι → View) (top : View) (u v : ι)
    (h : ∀ x, ¬ (s x).better top) : ∀ x, ¬ (hearView s u v x).better top := by
  intro x
  simp only [hearView]
  split
  · simp only [merge]; split
    · exact h u
    · exact h v
  · exact h x

/-- No view better than the best one ever appears. -/
theorem runEv_no_better (top : View) (evs : List (ι × ι)) :
    ∀ s : ι → View, (∀ x, ¬ (s x).better top) → ∀ x, ¬ (runEv s evs x).better top := by
  induction evs with
  | nil => intro s h; exact h
  | cons e rest ih =>
    intro s h
    obtain ⟨u, v⟩ := e
    exact ih _ (hearView_no_better s top u v h)

theorem hearView_keeps_top (s : ι → View) (top : View) (u v x : ι)
    (h : ∀ y, ¬ (s y).better top) (hx : s x = top) : hearView s u v x = top := by
  simp only [hearView]
  split
  · rename_i hxv
    subst hxv
    simp only [merge, hx]
    split
    · rename_i hb; exact absurd hb (h u)
    · rfl
  · exact hx

/-- A node that holds the best view keeps it whatever it hears. -/
theorem runEv_keeps_top (top : View) (evs : List (ι × ι)) :
    ∀ s : ι → View, (∀ y, ¬ (s y).better top) → ∀ x, s x = top → runEv s evs x = top := by
  induction evs with
  | nil => intro s _ x hx; exact hx
  | cons e rest ih =>
    intro s h x hx
    obtain ⟨u, v⟩ := e
    exact ih _ (hearView_no_better s top u v h) x (hearView_keeps_top s top u v x h hx)

theorem hearView_adopts_top (s : ι → View) (top : View) (u v : ι)
    (h : ∀ y, ¬ (s y).better top) (hu : s u = top) : hearView s u v v = top := by
  simp only [hearView, ite_true, merge, hu]
  split
  · rfl
  · rename_i hb
    exact View.better_total _ _ (h v) hb

/-- One phase: if `u` holds the best view and the reception `(u, v)` occurs
    in the phase, `v` holds it at the end. -/
theorem runEv_spreads (top : View) (u v : ι) (evs : List (ι × ι)) :
    ∀ s : ι → View, (∀ y, ¬ (s y).better top) → s u = top → (u, v) ∈ evs →
      runEv s evs v = top := by
  induction evs with
  | nil => intro s _ _ hm; cases hm
  | cons e rest ih =>
    intro s h hu hm
    obtain ⟨a, b⟩ := e
    have hinv := hearView_no_better s top a b h
    rcases List.mem_cons.mp hm with heq | hrest
    · have ha : a = u := (Prod.mk.inj heq).1.symm
      have hb : b = v := (Prod.mk.inj heq).2.symm
      subst ha; subst hb
      exact runEv_keeps_top top rest _ hinv b (hearView_adopts_top s top a b h hu)
    · exact ih _ hinv (hearView_keeps_top s top a b u h hu) hrest

theorem runPh_no_better (top : View) (s : ι → View) (ph : Nat → List (ι × ι))
    (h : ∀ x, ¬ (s x).better top) : ∀ n x, ¬ (runPh s ph n x).better top := by
  intro n
  induction n with
  | zero => exact h
  | succ n ih => exact runEv_no_better top (ph n) _ ih

theorem runPh_keeps_top (top : View) (s : ι → View) (ph : Nat → List (ι × ι))
    (h : ∀ x, ¬ (s x).better top) (x : ι) :
    ∀ n k, runPh s ph n x = top → runPh s ph (n + k) x = top := by
  intro n k hx
  induction k with
  | zero => exact hx
  | succ k ih =>
    show runEv (runPh s ph (n + k)) (ph (n + k)) x = top
    exact runEv_keeps_top top _ _ (runPh_no_better top s ph h (n + k)) x ih

/-- `Within E m d x`: `x` is reached from `m` along at most `d` links. -/
inductive Within (E : ι → ι → Prop) (m : ι) : Nat → ι → Prop where
  | self : Within E m 0 m
  | stay {d : Nat} {x : ι} : Within E m d x → Within E m (d + 1) x
  | link {d : Nat} {u v : ι} : Within E m d u → E u v → Within E m (d + 1) v

/-- CONVERGENCE, per node. `m` holds the best view of the network. In every
    phase every link delivers at least once. After `d` phases every node
    within `d` links of `m` holds the view of `m`, and keeps it. -/
theorem flood_reaches (E : ι → ι → Prop) (s : ι → View) (ph : Nat → List (ι × ι)) (m : ι)
    (hbest : ∀ x, ¬ (s x).better (s m))
    (hph : ∀ n u v, E u v → (u, v) ∈ ph n) :
    ∀ d x, Within E m d x → ∀ k, runPh s ph (d + k) x = s m := by
  intro d x hw
  induction hw with
  | self =>
    intro k
    have := runPh_keeps_top (s m) s ph hbest m 0 k rfl
    simpa using this
  | @stay d' x' _ ih =>
    intro k
    have := ih (k + 1)
    rw [show d' + 1 + k = d' + (k + 1) by omega]
    exact this
  | @link d' u' v' _ he ih =>
    intro k
    have hu : runPh s ph d' u' = s m := by simpa using ih 0
    have hv : runPh s ph (d' + 1) v' = s m :=
      runEv_spreads (s m) u' v' (ph d') _ (runPh_no_better (s m) s ph hbest d') hu
        (hph d' u' v' he)
    exact runPh_keeps_top (s m) s ph hbest v' (d' + 1) k hv

/-- A node is manager when its view names its own address. -/
def isMgr (addr : ι → Nat) (s : ι → View) (x : ι) : Prop := (s x).mgr = addr x

/-- SAFETY and TIME of the merge rule, any number of nodes. Addresses are
    distinct, `m` is a manager whose view is the best in the network, every
    node is within `h` links of `m`, and every link delivers at least once
    per phase. From phase `h` on, `m` is the only manager and every node
    follows it. With "each frame is heard by each neighbour within `k`
    attempts" a phase is `k` superframes, so the bound is `h * k`
    superframes. -/
theorem flood_one_manager (E : ι → ι → Prop) (addr : ι → Nat) (s : ι → View)
    (ph : Nat → List (ι × ι)) (m : ι) (h : Nat)
    (hinj : ∀ x y, addr x = addr y → x = y)
    (hm : isMgr addr s m)
    (hbest : ∀ x, ¬ (s x).better (s m))
    (hreach : ∀ x, Within E m h x)
    (hph : ∀ n u v, E u v → (u, v) ∈ ph n) :
    ∀ n, h ≤ n → (∀ x, runPh s ph n x = s m) ∧ (∀ x, isMgr addr (runPh s ph n) x ↔ x = m) := by
  intro n hn
  have hall : ∀ x, runPh s ph n x = s m := by
    intro x
    have := flood_reaches E s ph m hbest hph h x (hreach x) (n - h)
    rw [show h + (n - h) = n by omega] at this
    exact this
  refine ⟨hall, fun x => ?_⟩
  simp only [isMgr, hall x]
  constructor
  · intro hx; exact hinj x m (by rw [← hx]; exact hm)
  · intro hx; subst hx; exact hm

/-- The old manager comes back with its old term while the network follows a
    successor with a newer term: the old manager adopts the successor and is
    a member, the successor stays. No rule looks at priorities here. -/
theorem old_manager_returns_yields (E : ι → ι → Prop) (addr : ι → Nat) (s : ι → View)
    (ph : Nat → List (ι × ι)) (old succ : ι) (t h : Nat)
    (hinj : ∀ x y, addr x = addr y → x = y)
    (hne : old ≠ succ)
    (hold : s old = ⟨t, addr old⟩)
    (hrest : ∀ x, x ≠ old → s x = ⟨t + 1, addr succ⟩)
    (hreach : ∀ x, Within E succ h x)
    (hph : ∀ n u v, E u v → (u, v) ∈ ph n) :
    ∀ n, h ≤ n → ¬ isMgr addr (runPh s ph n) old ∧ isMgr addr (runPh s ph n) succ ∧
      runPh s ph n old = ⟨t + 1, addr succ⟩ := by
  intro n hn
  have hs : s succ = ⟨t + 1, addr succ⟩ := hrest succ (fun e => hne e.symm)
  have hbest : ∀ x, ¬ (s x).better (s succ) := by
    intro x
    by_cases hx : x = old
    · subst hx; rw [hold, hs]; simp [View.better]
    · rw [hrest x hx, hs]; exact View.better_irrefl _
  have hm : isMgr addr s succ := by simp [isMgr, hs]
  have := flood_one_manager E addr s ph succ h hinj hm hbest hreach hph n hn
  refine ⟨fun hc => hne ((this.2 old).mp hc), (this.2 succ).mpr rfl, ?_⟩
  rw [this.1 old, hs]

omit [DecidableEq ι] in
/-- LIMIT. The rule spreads the best view, alive or not. When the node the
    best view names is gone (a successor elected by one half that died
    before the halves met), every node ends up following a dead manager and
    nobody is manager. The succession timer has to run once more. -/
theorem limit_best_view_of_dead_manager (addr : ι → Nat) (s : ι → View) (top : View)
    (hall : ∀ x, s x = top) (hdead : ∀ x, addr x ≠ top.mgr) : ∀ x, ¬ isMgr addr s x := by
  intro x hx
  simp only [isMgr, hall x] at hx
  exact hdead x hx.symm

omit [DecidableEq ι] in
/-- Why beacons cannot carry the merge rule alone when the schedule is kept.
    All managers send their beacon in sync slot 0. A node receives in a slot
    when it does not send and exactly one neighbour sends. Every neighbour of
    a manager `a` then receives the beacon of `a` or nothing, never the
    beacon of another manager, so nothing it forwards can tell `a` about the
    other one. The views therefore travel in the control slots, which no two
    nodes share. -/
theorem limit_manager_neighbours_hear_only_it (adj : ι → ι → Prop) (tx : ι → Prop)
    (a n m : ι) (ha : tx a) (han : adj a n)
    (hrx : adj m n ∧ tx m ∧ ∀ m', adj m' n → tx m' → m' = m) : m = a :=
  (hrx.2.2 a han ha).symm

end

end LoRaMesher.Election
