/-
  LoRaMesher.Merge.Follow
  Design study, no firmware function is mirrored here.

  Proposal B, "follow the better network". Every node holds the static rank
  of the network it belongs to (`Key.rank` of `Decision.lean`, lower is
  better). A node that hears a frame of a network with a lower rank leaves
  its network and joins that one. No manager negotiates, the networks melt
  into the best one node by node.

  The model is a transition system over any number of nodes and any number
  of networks. A reception `(u, v)` means: `v` hears a frame of `u` and takes
  the rank of `u` if it is lower. Links are directed, so a one-way link is a
  link that is in `E` in one direction only. Loss is covered by phases: a
  phase is a stretch of time in which every link of `E` delivered once.

  Proven: a node never goes back to a network it left (ranks only fall), no
  rank appears that was not there at the start, after `h` phases every node
  within `h` links of a node of the best network is in it, and the merged
  network stays whole under any further reception among its nodes. What
  remains: a frame of a dead network with a lower rank pulls a node out
  (`risk_stale_frame_splits`). The rule "leave only after the new manager
  accepted the join" closes it (`fixed_join_before_leave`).
-/
import LoRaMesher.Merge.Decision
import LoRaMesher.Election.Flood

namespace LoRaMesher.Merge

open LoRaMesher.Election (Within)

section
variable {ι : Type} [DecidableEq ι]

/-- Node `v` hears a frame of node `u`. -/
def hear (s : ι → Nat) (u v : ι) : ι → Nat :=
  fun x => if x = v then min (s v) (s u) else s x

/-- A sequence of receptions `(u, v)`: `v` hears `u`. -/
def runEv (s : ι → Nat) : List (ι × ι) → (ι → Nat)
  | [] => s
  | (u, v) :: rest => runEv (hear s u v) rest

/-- State after `n` phases, `ph i` being the receptions of phase `i`. -/
def runPh (s : ι → Nat) (ph : Nat → List (ι × ι)) : Nat → (ι → Nat)
  | 0 => s
  | n + 1 => runEv (runPh s ph n) (ph n)

theorem hear_le (s : ι → Nat) (u v x : ι) : hear s u v x ≤ s x := by
  simp only [hear]; split
  · rename_i h; subst h; exact Nat.min_le_left _ _
  · exact Nat.le_refl _

/-- NO RETURN: whatever is received, in any order, with any loss, the rank of
    a node never rises. A node that left a network never rejoins it. -/
theorem runEv_le (evs : List (ι × ι)) : ∀ (s : ι → Nat) (x : ι), runEv s evs x ≤ s x := by
  induction evs with
  | nil => intro s x; exact Nat.le_refl _
  | cons e rest ih =>
    intro s x
    obtain ⟨u, v⟩ := e
    exact Nat.le_trans (ih _ x) (hear_le s u v x)

theorem runPh_mono (s : ι → Nat) (ph : Nat → List (ι × ι)) (x : ι) :
    ∀ n k, runPh s ph (n + k) x ≤ runPh s ph n x := by
  intro n k
  induction k with
  | zero => exact Nat.le_refl _
  | succ k ih => exact Nat.le_trans (runEv_le (ph (n + k)) _ x) ih

theorem hear_ge (s : ι → Nat) (m : Nat) (u v : ι) (h : ∀ x, m ≤ s x) :
    ∀ x, m ≤ hear s u v x := by
  intro x
  simp only [hear]; split
  · exact Nat.le_min.mpr ⟨h v, h u⟩
  · exact h x

/-- No rank below the best one of the start ever appears. -/
theorem runEv_ge (m : Nat) (evs : List (ι × ι)) :
    ∀ s : ι → Nat, (∀ x, m ≤ s x) → ∀ x, m ≤ runEv s evs x := by
  induction evs with
  | nil => intro s h; exact h
  | cons e rest ih =>
    intro s h
    obtain ⟨u, v⟩ := e
    exact ih _ (hear_ge s m u v h)

theorem runPh_ge (m : Nat) (s : ι → Nat) (ph : Nat → List (ι × ι)) (h : ∀ x, m ≤ s x) :
    ∀ n x, m ≤ runPh s ph n x := by
  intro n
  induction n with
  | zero => exact h
  | succ n ih => exact runEv_ge m (ph n) _ ih

/-- A node of the best network stays in it whatever it hears. -/
theorem runEv_keeps (m : Nat) (evs : List (ι × ι)) (s : ι → Nat) (h : ∀ y, m ≤ s y) (x : ι)
    (hx : s x = m) : runEv s evs x = m :=
  Nat.le_antisymm (hx ▸ runEv_le evs s x) (runEv_ge m evs s h x)

theorem hear_adopts (s : ι → Nat) (m : Nat) (u v : ι) (h : ∀ y, m ≤ s y) (hu : s u = m) :
    hear s u v v = m := by
  simp only [hear, ↓reduceIte, hu]
  exact Nat.le_antisymm (Nat.min_le_right _ _) (Nat.le_min.mpr ⟨h v, Nat.le_refl _⟩)

/-- One phase: if `u` is in the best network and `v` hears `u` during the
    phase, `v` is in it at the end. -/
theorem runEv_spreads (m : Nat) (u v : ι) (evs : List (ι × ι)) :
    ∀ s : ι → Nat, (∀ y, m ≤ s y) → s u = m → (u, v) ∈ evs → runEv s evs v = m := by
  induction evs with
  | nil => intro s _ _ hm; cases hm
  | cons e rest ih =>
    intro s h hu hm
    obtain ⟨a, b⟩ := e
    have hinv := hear_ge s m a b h
    rcases List.mem_cons.mp hm with heq | hrest
    · have ha : a = u := (Prod.mk.inj heq).1.symm
      have hb : b = v := (Prod.mk.inj heq).2.symm
      subst ha; subst hb
      exact runEv_keeps m rest _ hinv b (hear_adopts s m a b h hu)
    · have hu' : hear s a b u = m :=
        Nat.le_antisymm (hu ▸ hear_le s a b u) (hinv u)
      exact ih _ hinv hu' hrest

theorem runPh_keeps (m : Nat) (s : ι → Nat) (ph : Nat → List (ι × ι)) (h : ∀ x, m ≤ s x)
    (x : ι) : ∀ n k, runPh s ph n x = m → runPh s ph (n + k) x = m := by
  intro n k hx
  exact Nat.le_antisymm (hx ▸ runPh_mono s ph x n k) (runPh_ge m s ph h (n + k) x)

/-- TERMINATION, per node. `b` is a node of the best network. In every phase
    every link delivers at least once. After `d` phases every node within `d`
    links of `b` is in the best network, and stays. -/
theorem follow_reaches (E : ι → ι → Prop) (s : ι → Nat) (ph : Nat → List (ι × ι)) (b : ι)
    (hbest : ∀ x, s b ≤ s x) (hph : ∀ n u v, E u v → (u, v) ∈ ph n) :
    ∀ d x, Within E b d x → ∀ k, runPh s ph (d + k) x = s b := by
  intro d x hw
  induction hw with
  | self =>
    intro k
    have := runPh_keeps (s b) s ph hbest b 0 k rfl
    simpa using this
  | @stay d' x' _ ih =>
    intro k
    have := ih (k + 1)
    rw [show d' + 1 + k = d' + (k + 1) by omega]
    exact this
  | @link d' u' v' _ he ih =>
    intro k
    have hu : runPh s ph d' u' = s b := by simpa using ih 0
    have hv : runPh s ph (d' + 1) v' = s b :=
      runEv_spreads (s b) u' v' (ph d') _ (runPh_ge (s b) s ph hbest d') hu (hph d' u' v' he)
    exact runPh_keeps (s b) s ph hbest v' (d' + 1) k hv

/-- ONE NETWORK, any number of networks at the start (two, three or more):
    if every node is within `h` links of a node `b` of the best network and
    every link delivers once per phase, from phase `h` on all nodes are in
    the best network. Nothing is assumed about which networks the other
    nodes started in. -/
theorem follow_one_network (E : ι → ι → Prop) (s : ι → Nat) (ph : Nat → List (ι × ι)) (b : ι)
    (h : Nat) (hbest : ∀ x, s b ≤ s x) (hreach : ∀ x, Within E b h x)
    (hph : ∀ n u v, E u v → (u, v) ∈ ph n) :
    ∀ n, h ≤ n → ∀ x, runPh s ph n x = s b := by
  intro n hn x
  have := follow_reaches E s ph b hbest hph h x (hreach x) (n - h)
  rw [show h + (n - h) = n by omega] at this
  exact this

/-- NO FLAPPING: once all nodes are in one network, no reception among them
    changes anything, in any order and for ever. -/
theorem merged_is_stable (m : Nat) (s : ι → Nat) (hall : ∀ x, s x = m) (evs : List (ι × ι)) :
    ∀ x, runEv s evs x = m := by
  intro x
  exact runEv_keeps m evs s (fun y => Nat.le_of_eq (hall y).symm) x (hall x)

/-! ## Frames of networks that no longer exist -/

/-- Node `v` hears a frame that carries rank `r`, sent by nobody in the
    model: a late copy, a replay, a forged frame. -/
def hearStale (s : ι → Nat) (v : ι) (r : Nat) : ι → Nat :=
  fun x => if x = v then min (s v) r else s x

/-- A late frame of a network that was not better than the merged one changes
    nothing. -/
theorem stale_worse_frame_ignored (m : Nat) (s : ι → Nat) (hall : ∀ x, s x = m) (v : ι)
    (r : Nat) (hr : m ≤ r) : ∀ x, hearStale s v r x = m := by
  intro x
  simp only [hearStale]; split
  · rename_i h; subst h; rw [hall]; exact Nat.min_eq_left hr
  · exact hall x

/-- With join-before-leave a node takes a rank only when a live manager of
    that rank answered its join. `alive r`: some manager of rank `r` answers. -/
def hearStaleJoin (alive : Nat → Prop) [DecidablePred alive] (s : ι → Nat) (v : ι) (r : Nat) :
    ι → Nat :=
  fun x => if x = v ∧ alive r then min (s v) r else s x

/-- FIXED: when the merged network is the best one that is alive, no frame of
    any other rank, stale or forged, moves a node. The hypothesis says that
    no manager answers for a rank below `m`. A forged frame alone no longer
    moves anybody. A forged manager that answers joins still does, so the
    join answer needs authentication. -/
theorem fixed_join_before_leave (alive : Nat → Prop) [DecidablePred alive] (m : Nat)
    (s : ι → Nat) (hall : ∀ x, s x = m) (hbest : ∀ r, alive r → m ≤ r) (v : ι) (r : Nat) :
    ∀ x, hearStaleJoin alive s v r x = m := by
  intro x
  simp only [hearStaleJoin]; split
  · rename_i h
    obtain ⟨hx, ha⟩ := h
    subst hx; rw [hall]; exact Nat.min_eq_left (hbest r ha)
  · exact hall x

end

/-- RISK: two nodes merged into the network of rank 5. One of them hears a
    late frame of a network of rank 3 that no longer exists. It leaves, and
    the merged network is split although both networks that formed it are
    gone. With the bare rule nothing brings it back. -/
theorem risk_stale_frame_splits :
    let s : Bool → Nat := fun _ => 5
    hearStale s false 3 false = 3 ∧ hearStale s false 3 true = 5 := by
  decide

/-- RISK, one-way link at the border: `false` hears `true` and `true` never
    hears `false`. If the better network is on the deaf side nothing merges,
    however long it lasts. -/
theorem risk_one_way_border_no_merge (evs : List (Bool × Bool))
    (h : ∀ e ∈ evs, e = (true, false)) :
    let s : Bool → Nat := fun x => if x then 5 else 3
    runEv s evs true = 5 ∧ runEv s evs false = 3 := by
  induction evs with
  | nil => decide
  | cons e rest ih =>
    have he := h e (List.mem_cons_self ..)
    subst he
    have hs : hear (fun x : Bool => if x then 5 else 3) true false =
        (fun x : Bool => if x then 5 else 3) := by
      funext x; cases x <;> decide
    simp only [runEv, hs]
    exact ih (fun e he => h e (List.mem_cons_of_mem _ he))

/-- In the other direction the one-way link is enough for the node that
    hears: it learns the better rank. It still has to be heard to join. -/
theorem one_way_border_hearing_side_learns :
    let s : Bool → Nat := fun x => if x then 3 else 5
    runEv s [(true, false)] false = 3 := by
  decide

/-! ## Time of a rejoin -/

/-- network_service.hpp:1584 `kMaxPendingJoins`: a manager admits at most
    three joiners per superframe. `n` nodes need this many superframes at
    the least. -/
def rejoinSuperframes (n : Nat) : Nat := (n + 2) / 3

theorem rejoinSuperframes_values :
    rejoinSuperframes 1 = 1 ∧ rejoinSuperframes 5 = 2 ∧ rejoinSuperframes 25 = 9 ∧
    rejoinSuperframes 50 = 17 := by
  decide

theorem rejoin_admits_all (n : Nat) : n ≤ 3 * rejoinSuperframes n := by
  simp only [rejoinSuperframes]; omega

end LoRaMesher.Merge
