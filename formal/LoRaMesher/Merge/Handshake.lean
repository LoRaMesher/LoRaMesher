/-
  LoRaMesher.Merge.Handshake
  Design study, no firmware function is mirrored here.

  The handshake of proposals D and E. A manager that wants its network to
  move into another one sends MERGE_REQ with a fresh number. A manager that
  is idle may answer MERGE_GRANT with the same number and then holds a
  reservation for the requester. The requester commits (starts to move its
  network) only on a grant that carries the number of its current request.
  A request that gets no answer times out, a reservation expires.

  The model has any number of managers. Frames are never removed from the
  air: a frame may be delivered late, twice, out of order or never. The only
  assumption on frames is that nobody forges them: a MERGE_REQ exists only if
  its sender sent it, a MERGE_GRANT only if its sender granted.

  Proven for every reachable state:
  - two managers never commit into each other, whatever the keys said and
    however the requests crossed (`no_mutual_commit`),
  - no cycle of three commits (`no_commit_cycle3`), and along any chain of
    commits the time of the request strictly grows (`commit_chain_later`),
  - the manager that asked last among the committed ones moved into a
    network that does not move (`last_committed_target_stays`), so not every
    network dissolves,
  - a grant for an old request can never be used (`stale_grant_unusable`),
  - a manager that holds a reservation does not move.
  The decision rule of `Decision.lean` only says who should ask. Safety does
  not depend on both sides agreeing on it.
-/
import LoRaMesher.Merge.Decision

namespace LoRaMesher.Merge

/-- State of a manager in the handshake. -/
inductive MState (ι : Type) where
  | idle
  | waiting (target : ι) (n : Nat)
  | reserved (requester : ι) (n : Nat)
  | committed (into : ι) (n : Nat)

/-- A manager that asked and has not given up: waiting or committed. -/
def MState.busy {ι : Type} : MState ι → Prop
  | .waiting _ _ => True
  | .committed _ _ => True
  | _ => False

/-- The managers and the frames in the air. `ctr x` is the next request
    number of `x`. `asked x` is the time of its last request and `now` the
    global time, both exist only for the proof. `req x y n`: a MERGE_REQ of
    `x` to `y` with number `n` exists. `grant y x n`: a MERGE_GRANT of `y`
    for request `n` of `x` exists. -/
structure HS (ι : Type) where
  st : ι → MState ι
  ctr : ι → Nat
  asked : ι → Nat
  now : Nat
  req : ι → ι → Nat → Prop
  grant : ι → ι → Nat → Prop

section
variable {ι : Type} [DecidableEq ι]

def upd {α : Type} (f : ι → α) (a : ι) (v : α) : ι → α := fun b => if b = a then v else f b

@[simp] theorem upd_same {α : Type} (f : ι → α) (a : ι) (v : α) : upd f a v a = v := by
  simp [upd]

theorem upd_other {α : Type} (f : ι → α) (a b : ι) (v : α) (h : b ≠ a) : upd f a v b = f b := by
  simp [upd, h]

/-- All managers idle, no frame in the air. -/
def HS.init : HS ι :=
  { st := fun _ => .idle, ctr := fun _ => 0, asked := fun _ => 0, now := 1,
    req := fun _ _ _ => False, grant := fun _ _ _ => False }

/-- One step of one manager. -/
inductive Step : HS ι → HS ι → Prop
  /-- An idle manager sends MERGE_REQ to `y` with a fresh number. -/
  | ask (s : HS ι) (x y : ι) (h : s.st x = .idle) :
      Step s { st := upd s.st x (.waiting y (s.ctr x)), ctr := upd s.ctr x (s.ctr x + 1),
               asked := upd s.asked x s.now, now := s.now + 1,
               req := fun a b n => s.req a b n ∨ (a = x ∧ b = y ∧ n = s.ctr x),
               grant := s.grant }
  /-- No answer: the requester gives up and is idle again. -/
  | timeout (s : HS ι) (x y : ι) (n : Nat) (h : s.st x = .waiting y n) :
      Step s { s with st := upd s.st x .idle }
  /-- An idle manager receives some MERGE_REQ addressed to it and grants. -/
  | grant (s : HS ι) (y x : ι) (n : Nat) (h : s.st y = .idle) (hr : s.req x y n) :
      Step s { s with st := upd s.st y (.reserved x n),
                      grant := fun a b k => s.grant a b k ∨ (a = y ∧ b = x ∧ k = n) }
  /-- The reservation ends: the requester arrived, or it never came. -/
  | expire (s : HS ι) (y x : ι) (n : Nat) (h : s.st y = .reserved x n) :
      Step s { s with st := upd s.st y .idle }
  /-- The requester receives the grant of its current request and commits. -/
  | commit (s : HS ι) (x y : ι) (n : Nat) (h : s.st x = .waiting y n) (hg : s.grant y x n) :
      Step s { s with st := upd s.st x (.committed y n) }

/-- States reached from the start by any sequence of steps. -/
inductive Reachable : HS ι → Prop
  | init : Reachable HS.init
  | step {s t : HS ι} : Reachable s → Step s t → Reachable t

/-- The invariant. -/
structure Inv (s : HS ι) : Prop where
  cur_w : ∀ x y n, s.st x = .waiting y n → n + 1 = s.ctr x
  cur_c : ∀ x y n, s.st x = .committed y n → n + 1 = s.ctr x
  req_lt : ∀ x y n, s.req x y n → n < s.ctr x
  grant_lt : ∀ y x n, s.grant y x n → n < s.ctr x
  asked_lt : ∀ x, s.asked x < s.now
  comm_grant : ∀ x y n, s.st x = .committed y n → s.grant y x n
  order : ∀ x y n, (s.st x = .waiting y n ∨ s.st x = .committed y n) → s.grant y x n →
    (s.st y).busy → s.asked x < s.asked y

omit [DecidableEq ι] in
theorem inv_init : Inv (HS.init : HS ι) := by
  refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_⟩ <;> simp [HS.init]

theorem inv_step {s t : HS ι} (inv : Inv s) (hstep : Step s t) : Inv t := by
  cases hstep with
  | ask x y h =>
    refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
    · intro a b n ha
      by_cases hax : a = x
      · subst hax; simp at ha ⊢; omega
      · simp only [upd_other _ _ _ _ hax] at ha ⊢; exact inv.cur_w a b n ha
    · intro a b n ha
      by_cases hax : a = x
      · subst hax; simp at ha
      · simp only [upd_other _ _ _ _ hax] at ha ⊢; exact inv.cur_c a b n ha
    · intro a b n ha
      by_cases hax : a = x
      · subst hax; simp only [upd_same]
        rcases ha with ha | ⟨_, _, hn⟩
        · have := inv.req_lt a b n ha; omega
        · omega
      · simp only [upd_other _ _ _ _ hax]
        rcases ha with ha | ⟨h1, _, _⟩
        · exact inv.req_lt a b n ha
        · exact absurd h1 hax
    · intro b a n ha
      by_cases hax : a = x
      · subst hax; simp only [upd_same]; have := inv.grant_lt b a n ha; omega
      · simp only [upd_other _ _ _ _ hax]; exact inv.grant_lt b a n ha
    · intro a
      by_cases hax : a = x
      · subst hax; simp
      · simp only [upd_other _ _ _ _ hax]; have := inv.asked_lt a; omega
    · intro a b n ha
      by_cases hax : a = x
      · subst hax; simp at ha
      · simp only [upd_other _ _ _ _ hax] at ha; exact inv.comm_grant a b n ha
    · intro a b n ha hg hb
      by_cases hax : a = x
      · subst hax
        simp at ha
        obtain ⟨_, hn⟩ := ha
        have := inv.grant_lt b a n hg
        omega
      · simp only [upd_other _ _ _ _ hax] at ha ⊢
        by_cases hbx : b = x
        · subst hbx; simp only [upd_same]; exact inv.asked_lt a
        · simp only [upd_other _ _ _ _ hbx] at hb ⊢; exact inv.order a b n ha hg hb
  | timeout x y n h =>
    refine ⟨?_, ?_, inv.req_lt, inv.grant_lt, inv.asked_lt, ?_, ?_⟩
    · intro a b k ha
      by_cases hax : a = x
      · subst hax; simp at ha
      · simp only [upd_other _ _ _ _ hax] at ha; exact inv.cur_w a b k ha
    · intro a b k ha
      by_cases hax : a = x
      · subst hax; simp at ha
      · simp only [upd_other _ _ _ _ hax] at ha; exact inv.cur_c a b k ha
    · intro a b k ha
      by_cases hax : a = x
      · subst hax; simp at ha
      · simp only [upd_other _ _ _ _ hax] at ha; exact inv.comm_grant a b k ha
    · intro a b k ha hg hb
      by_cases hax : a = x
      · subst hax; simp at ha
      · simp only [upd_other _ _ _ _ hax] at ha
        by_cases hbx : b = x
        · subst hbx; simp [MState.busy] at hb
        · simp only [upd_other _ _ _ _ hbx] at hb; exact inv.order a b k ha hg hb
  | grant y x n h hr =>
    refine ⟨?_, ?_, inv.req_lt, ?_, inv.asked_lt, ?_, ?_⟩
    · intro a b k ha
      by_cases hay : a = y
      · subst hay; simp at ha
      · simp only [upd_other _ _ _ _ hay] at ha; exact inv.cur_w a b k ha
    · intro a b k ha
      by_cases hay : a = y
      · subst hay; simp at ha
      · simp only [upd_other _ _ _ _ hay] at ha; exact inv.cur_c a b k ha
    · intro b a k ha
      rcases ha with ha | ⟨_, h2, h3⟩
      · exact inv.grant_lt b a k ha
      · subst h2; subst h3; exact inv.req_lt _ _ _ hr
    · intro a b k ha
      by_cases hay : a = y
      · subst hay; simp at ha
      · simp only [upd_other _ _ _ _ hay] at ha; exact Or.inl (inv.comm_grant a b k ha)
    · intro a b k ha hg hb
      by_cases hay : a = y
      · subst hay; simp at ha
      · simp only [upd_other _ _ _ _ hay] at ha
        by_cases hby : b = y
        · subst hby; simp [MState.busy] at hb
        · simp only [upd_other _ _ _ _ hby] at hb
          rcases hg with hg | ⟨h1, _, _⟩
          · exact inv.order a b k ha hg hb
          · exact absurd h1 hby
  | expire y x n h =>
    refine ⟨?_, ?_, inv.req_lt, inv.grant_lt, inv.asked_lt, ?_, ?_⟩
    · intro a b k ha
      by_cases hay : a = y
      · subst hay; simp at ha
      · simp only [upd_other _ _ _ _ hay] at ha; exact inv.cur_w a b k ha
    · intro a b k ha
      by_cases hay : a = y
      · subst hay; simp at ha
      · simp only [upd_other _ _ _ _ hay] at ha; exact inv.cur_c a b k ha
    · intro a b k ha
      by_cases hay : a = y
      · subst hay; simp at ha
      · simp only [upd_other _ _ _ _ hay] at ha; exact inv.comm_grant a b k ha
    · intro a b k ha hg hb
      by_cases hay : a = y
      · subst hay; simp at ha
      · simp only [upd_other _ _ _ _ hay] at ha
        by_cases hby : b = y
        · subst hby; simp [MState.busy] at hb
        · simp only [upd_other _ _ _ _ hby] at hb; exact inv.order a b k ha hg hb
  | commit x y n h hg =>
    refine ⟨?_, ?_, inv.req_lt, inv.grant_lt, inv.asked_lt, ?_, ?_⟩
    · intro a b k ha
      by_cases hax : a = x
      · subst hax; simp at ha
      · simp only [upd_other _ _ _ _ hax] at ha; exact inv.cur_w a b k ha
    · intro a b k ha
      by_cases hax : a = x
      · subst hax; simp at ha
        obtain ⟨_, hk⟩ := ha
        subst hk; exact inv.cur_w a y n h
      · simp only [upd_other _ _ _ _ hax] at ha; exact inv.cur_c a b k ha
    · intro a b k ha
      by_cases hax : a = x
      · subst hax; simp at ha
        obtain ⟨hb, hk⟩ := ha
        subst hb; subst hk; exact hg
      · simp only [upd_other _ _ _ _ hax] at ha; exact inv.comm_grant a b k ha
    · intro a b k ha hgr hb
      have hb' : (s.st b).busy := by
        by_cases hbx : b = x
        · subst hbx; rw [h]; trivial
        · simpa only [upd_other _ _ _ _ hbx] using hb
      by_cases hax : a = x
      · subst hax; simp at ha
        obtain ⟨hy, hk⟩ := ha
        subst hy; subst hk
        exact inv.order a y n (Or.inl h) hgr hb'
      · simp only [upd_other _ _ _ _ hax] at ha
        exact inv.order a b k ha hgr hb'

theorem inv_reachable {s : HS ι} (h : Reachable s) : Inv s := by
  induction h with
  | init => exact inv_init
  | step _ hs ih => exact inv_step ih hs

/-! ## What the invariant gives -/

/-- EXACTLY ONE SIDE MOVES: two managers never commit into each other. No
    assumption on the keys, on the order of the frames or on loss. -/
theorem no_mutual_commit {s : HS ι} (h : Reachable s) (x y : ι) (n m : Nat)
    (hx : s.st x = .committed y n) (hy : s.st y = .committed x m) : False := by
  have inv := inv_reachable h
  have h1 := inv.order x y n (Or.inr hx) (inv.comm_grant x y n hx) (by rw [hy]; trivial)
  have h2 := inv.order y x m (Or.inr hy) (inv.comm_grant y x m hy) (by rw [hx]; trivial)
  omega

/-- A manager that committed into a manager that also asked did so before
    that one asked. -/
theorem commit_chain_later {s : HS ι} (h : Reachable s) (x y : ι) (n : Nat)
    (hx : s.st x = .committed y n) (hy : (s.st y).busy) : s.asked x < s.asked y :=
  (inv_reachable h).order x y n (Or.inr hx) ((inv_reachable h).comm_grant x y n hx) hy

/-- THREE NETWORKS: no cycle A into B, B into C, C into A. -/
theorem no_commit_cycle3 {s : HS ι} (h : Reachable s) (a b c : ι) (i j k : Nat)
    (ha : s.st a = .committed b i) (hb : s.st b = .committed c j)
    (hc : s.st c = .committed a k) : False := by
  have h1 := commit_chain_later h a b i ha (by rw [hb]; trivial)
  have h2 := commit_chain_later h b c j hb (by rw [hc]; trivial)
  have h3 := commit_chain_later h c a k hc (by rw [ha]; trivial)
  omega

/-- NOT EVERY NETWORK DISSOLVES: take the committed manager that asked last.
    The manager it moves into is neither committed nor waiting. -/
theorem last_committed_target_stays {s : HS ι} (h : Reachable s) (x y : ι) (n : Nat)
    (hx : s.st x = .committed y n) (hlast : ∀ z, (s.st z).busy → s.asked z ≤ s.asked x) :
    ¬ (s.st y).busy := by
  intro hy
  have h1 := commit_chain_later h x y n hx hy
  have h2 := hlast y hy
  omega

/-- A commit always rests on a grant that the target really sent. -/
theorem commit_has_grant {s : HS ι} (h : Reachable s) (x y : ι) (n : Nat)
    (hx : s.st x = .committed y n) : s.grant y x n :=
  (inv_reachable h).comm_grant x y n hx

/-- STALE FRAMES: a grant whose number is not the current request of `x`
    cannot make `x` commit, now or later, because `x` is never again waiting
    with that number. -/
theorem stale_grant_unusable {s : HS ι} (h : Reachable s) (x y : ι) (n : Nat)
    (hold : n + 1 ≠ s.ctr x) : s.st x ≠ .waiting y n := by
  intro hw
  exact hold ((inv_reachable h).cur_w x y n hw)

/-- Request numbers only grow, so an old number stays old. -/
theorem ctr_mono {s t : HS ι} (hstep : Step s t) (x : ι) : s.ctr x ≤ t.ctr x := by
  cases hstep with
  | ask a b h =>
    by_cases hxa : x = a
    · subst hxa; simp
    · simp [upd_other _ _ _ _ hxa]
  | timeout => exact Nat.le_refl _
  | grant => exact Nat.le_refl _
  | expire => exact Nat.le_refl _
  | commit => exact Nat.le_refl _

omit [DecidableEq ι] in
/-- A manager that granted holds a reservation and is not moving. To move it
    must first be idle again. -/
theorem reserved_not_busy (x : ι) (n : Nat) : ¬ (MState.reserved x n : MState ι).busy := by
  simp [MState.busy]

/-- A committed manager never takes another step: no rule starts from
    `committed`. Its network moves once. -/
theorem committed_is_final {s t : HS ι} (hstep : Step s t) (x y : ι) (n : Nat)
    (hx : s.st x = .committed y n) : t.st x = .committed y n := by
  cases hstep with
  | ask a b h =>
    by_cases hxa : x = a
    · subst hxa; rw [hx] at h; cases h
    · simpa [upd_other _ _ _ _ hxa] using hx
  | timeout a b k h =>
    by_cases hxa : x = a
    · subst hxa; rw [hx] at h; cases h
    · simpa [upd_other _ _ _ _ hxa] using hx
  | grant a b k h hr =>
    by_cases hxa : x = a
    · subst hxa; rw [hx] at h; cases h
    · simpa [upd_other _ _ _ _ hxa] using hx
  | expire a b k h =>
    by_cases hxa : x = a
    · subst hxa; rw [hx] at h; cases h
    · simpa [upd_other _ _ _ _ hxa] using hx
  | commit a b k h hg =>
    by_cases hxa : x = a
    · subst hxa; rw [hx] at h; cases h
    · simpa [upd_other _ _ _ _ hxa] using hx

end

/-! ## Termination when the frames arrive -/

/-- TERMINATION: from the start, if the request of `false` reaches `true` and
    the grant comes back, `false` is committed after three steps and `true`
    holds the reservation. -/
theorem happy_path_three_steps :
    ∃ s : HS Bool, Reachable s ∧ s.st false = .committed true 0 ∧
      s.st true = .reserved false 0 := by
  let i : HS Bool := HS.init
  let s1 : HS Bool :=
    { st := upd i.st false (.waiting true (i.ctr false)),
      ctr := upd i.ctr false (i.ctr false + 1),
      asked := upd i.asked false i.now, now := i.now + 1,
      req := fun a b n => i.req a b n ∨ (a = false ∧ b = true ∧ n = i.ctr false),
      grant := i.grant }
  have r1 : Reachable s1 := Reachable.step Reachable.init (Step.ask i false true rfl)
  let s2 : HS Bool :=
    { s1 with st := upd s1.st true (.reserved false 0),
              grant := fun a b k => s1.grant a b k ∨ (a = true ∧ b = false ∧ k = 0) }
  have r2 : Reachable s2 :=
    Reachable.step r1 (Step.grant s1 true false 0 rfl (Or.inr ⟨rfl, rfl, rfl⟩))
  let s3 : HS Bool := { s2 with st := upd s2.st false (.committed true 0) }
  have r3 : Reachable s3 :=
    Reachable.step r2 (Step.commit s2 false true 0 rfl (Or.inr ⟨rfl, rfl, rfl⟩))
  exact ⟨s3, r3, rfl, rfl⟩

/-- CROSSED REQUESTS: both managers ask at the same time, each believing it
    is the one that should move. Both are waiting, neither is idle, so no
    grant can be sent and nobody commits until one of them times out. -/
theorem crossed_requests_block :
    ∃ s : HS Bool, Reachable s ∧ s.st false = .waiting true 0 ∧ s.st true = .waiting false 0 ∧
      ∀ t, Step s t → (∀ x y n, t.st x ≠ .committed y n) := by
  let i : HS Bool := HS.init
  let s1 : HS Bool :=
    { st := upd i.st false (.waiting true (i.ctr false)),
      ctr := upd i.ctr false (i.ctr false + 1),
      asked := upd i.asked false i.now, now := i.now + 1,
      req := fun a b n => i.req a b n ∨ (a = false ∧ b = true ∧ n = i.ctr false),
      grant := i.grant }
  have r1 : Reachable s1 := Reachable.step Reachable.init (Step.ask i false true rfl)
  let s2 : HS Bool :=
    { st := upd s1.st true (.waiting false (s1.ctr true)),
      ctr := upd s1.ctr true (s1.ctr true + 1),
      asked := upd s1.asked true s1.now, now := s1.now + 1,
      req := fun a b n => s1.req a b n ∨ (a = true ∧ b = false ∧ n = s1.ctr true),
      grant := s1.grant }
  have r2 : Reachable s2 := Reachable.step r1 (Step.ask s1 true false rfl)
  have hng : ∀ a b k, ¬ s2.grant a b k := by intro a b k h; exact h
  refine ⟨s2, r2, rfl, rfl, ?_⟩
  intro t hstep x y n hc
  have hs2 : ∀ z, ∃ w k, s2.st z = .waiting w k := by
    intro z; cases z
    · exact ⟨true, 0, rfl⟩
    · exact ⟨false, 0, rfl⟩
  cases hstep with
  | ask a b h => obtain ⟨w, k, hw⟩ := hs2 a; rw [hw] at h; cases h
  | timeout a b k h =>
    by_cases hxa : x = a
    · subst hxa; simp at hc
    · simp only [upd_other _ _ _ _ hxa] at hc
      obtain ⟨w, j, hw⟩ := hs2 x; rw [hw] at hc; cases hc
  | grant a b k h hr => obtain ⟨w, j, hw⟩ := hs2 a; rw [hw] at h; cases h
  | expire a b k h => obtain ⟨w, j, hw⟩ := hs2 a; rw [hw] at h; cases h
  | commit a b k h hg => exact hng _ _ _ hg

end LoRaMesher.Merge
