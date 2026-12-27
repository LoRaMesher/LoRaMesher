/-
  LoRaMesher.Security.Counter
  DESIGN STUDY, not a mirror of firmware code on `release/3.0.0`.
  The classic design: every sender keeps a frame counter, sends it in clear
  and persists a limit ahead of use ("reserve ahead", the scheme of the
  draft specification S7.2 and S7.7, pull request 151). The receiver keeps
  the last counter of every peer.

  State machine of one sender in one counter space under one key. Every
  event is atomic. A crash between two steps is the event `coldBoot` or
  `resume` placed between them, so "a crash at any point" is "any list of
  events".
-/
namespace LoRaMesher.Security.Counter

/-- Rules of the sender that can be switched off to see what each one buys. -/
structure Policy where
  /-- No frame is sealed between a snapshot capture and the resume (S7.7 rule 3). -/
  lockAfterCapture : Bool := true
  /-- A snapshot is erased when it is used (S7.7 rule 4, `Start()` erases it). -/
  consumeOnResume : Bool := true
  /-- A discarded capture is erased (S7.7 rule 3, `DiscardCapture`). -/
  eraseOnDiscard : Bool := true
  /-- A snapshot is used only if its limit equals the stored limit (S7.7 rule 4). -/
  checkLimit : Bool := true
  deriving DecidableEq, Repr

/-- `next`, `limit`, `locked`: RAM. `stored`: the durable record.
    `snap`: the snapshot in RTC memory, `(next, limit)`.
    `used`: ghost list of every counter value put on air. `writes`: ghost
    count of durable writes. -/
structure St where
  next : Nat := 0
  limit : Nat := 0
  stored : Nat := 0
  snap : Option (Nat × Nat) := none
  locked : Bool := false
  used : List Nat := []
  writes : Nat := 0
  deriving Repr

inductive Ev
  /-- Seal one frame. Refused at the limit, and while locked. -/
  | send
  /-- Durable write of a higher limit: `stored + b + 1`. -/
  | reserve (b : Nat)
  /-- The RAM limit takes the stored value (after the write returned). -/
  | commit
  /-- Capture the snapshot before deep sleep. -/
  | capture
  /-- The sleep is called off. -/
  | discard
  /-- Wake from deep sleep, or any reset that keeps RTC memory. RAM is lost. -/
  | resume
  /-- Power loss or brown-out. RAM and RTC memory are lost. -/
  | coldBoot
  deriving Repr

/-- Start from the durable record alone (S7.2 rule 1). -/
def cold (s : St) : St :=
  { s with next := s.stored, limit := s.stored, snap := none, locked := false }

def step (p : Policy) (s : St) : Ev → St
  | .send =>
      if s.next < s.limit ∧ ¬ (p.lockAfterCapture = true ∧ s.locked = true) then
        { s with next := s.next + 1, used := s.next :: s.used }
      else s
  | .reserve b => { s with stored := s.stored + b + 1, writes := s.writes + 1 }
  | .commit => { s with limit := s.stored }
  | .capture => { s with snap := some (s.next, s.limit), locked := true }
  | .discard =>
      { s with locked := false, snap := if p.eraseOnDiscard then none else s.snap }
  | .resume =>
      match s.snap with
      | some (n, l) =>
          if (p.checkLimit = false ∨ l = s.stored) ∧ n ≤ l ∧ l ≤ s.stored then
            { s with next := n, limit := l, locked := false,
                     snap := if p.consumeOnResume then none else s.snap }
          else cold s
      | none => cold s
  | .coldBoot => cold s

def run (p : Policy) (s : St) (evs : List Ev) : St := evs.foldl (step p) s

/-- The three rules that matter. `checkLimit` is left free. -/
def Policy.Sound (p : Policy) : Prop :=
  p.lockAfterCapture = true ∧ p.consumeOnResume = true ∧ p.eraseOnDiscard = true

structure Inv (s : St) : Prop where
  below : ∀ u ∈ s.used, u < s.next
  order : s.next ≤ s.limit ∧ s.limit ≤ s.stored
  snapOk : ∀ n l, s.snap = some (n, l) → s.locked = true ∧ n = s.next ∧ n ≤ l ∧ l ≤ s.stored
  nodup : s.used.Nodup

theorem inv_init : Inv {} :=
  ⟨(by intro u hu; cases hu), ⟨Nat.le_refl _, Nat.le_refl _⟩, (by intro n l h; cases h),
   List.nodup_nil⟩

theorem inv_cold {s : St} (h : Inv s) : Inv (cold s) := by
  refine ⟨?_, ?_, ?_, h.nodup⟩
  · intro u hu
    have := h.below u hu
    have := h.order
    show u < s.stored
    omega
  · exact ⟨Nat.le_refl _, Nat.le_refl _⟩
  · intro n l hs; cases hs

theorem inv_step {p : Policy} (hp : p.Sound) {s : St} (h : Inv s) (e : Ev) :
    Inv (step p s e) := by
  obtain ⟨hlock, hcons, hdisc⟩ := hp
  cases e with
  | send =>
    simp only [step]
    split
    · rename_i hc
      obtain ⟨hlt, hnl⟩ := hc
      refine ⟨?_, ?_, ?_, ?_⟩
      · intro u hu
        simp only [List.mem_cons] at hu
        rcases hu with hu | hu
        · subst hu; show s.next < s.next + 1; omega
        · have := h.below u hu; show u < s.next + 1; omega
      · have := h.order; exact ⟨by show s.next + 1 ≤ s.limit; omega, this.2⟩
      · intro n l hs
        have := h.snapOk n l hs
        exact absurd ⟨hlock, this.1⟩ hnl
      · refine List.nodup_cons.mpr ⟨?_, h.nodup⟩
        intro hm
        have := h.below _ hm
        omega
    · exact h
  | reserve b =>
    refine ⟨h.below, ?_, ?_, h.nodup⟩
    · have := h.order; exact ⟨this.1, by show s.limit ≤ s.stored + b + 1; omega⟩
    · intro n l hs
      have := h.snapOk n l hs
      exact ⟨this.1, this.2.1, this.2.2.1, by show l ≤ s.stored + b + 1; omega⟩
  | commit =>
    refine ⟨h.below, ?_, h.snapOk, h.nodup⟩
    have := h.order
    exact ⟨by show s.next ≤ s.stored; omega, Nat.le_refl _⟩
  | capture =>
    refine ⟨h.below, h.order, ?_, h.nodup⟩
    intro n l hs
    simp only [step, Option.some.injEq, Prod.mk.injEq] at hs
    obtain ⟨hn, hl⟩ := hs
    have := h.order
    subst hn hl
    exact ⟨rfl, rfl, this.1, this.2⟩
  | discard =>
    refine ⟨h.below, h.order, ?_, h.nodup⟩
    intro n l hs
    simp [step, hdisc] at hs
  | resume =>
    simp only [step]
    split
    · rename_i n l hsnap
      split
      · rename_i hc
        have hs := h.snapOk n l hsnap
        obtain ⟨_, hn, hnl, hls⟩ := hs
        refine ⟨?_, ?_, ?_, h.nodup⟩
        · intro u hu; have := h.below u hu; show u < n; omega
        · exact ⟨hnl, hls⟩
        · intro n' l' hs'
          cases hs'
      · exact inv_cold h
    · exact inv_cold h
  | coldBoot => exact inv_cold h

theorem inv_run {p : Policy} (hp : p.Sound) (evs : List Ev) {s : St} (h : Inv s) :
    Inv (run p s evs) := by
  induction evs generalizing s with
  | nil => exact h
  | cons e es ih => exact ih (inv_step hp h e)

/-- PROVEN (model). Hypotheses: the three rules of `Policy.Sound` (seal lock
    after capture, snapshot used once, discarded capture erased), and the
    model's assumption that a durable write is durable. Then over every
    list of events (crash, brown-out, resume, refused snapshot at any point)
    no counter value is put on air twice. The limit check of S7.7 rule 4 is
    not needed for this result: the theorem holds with it on and off. -/
theorem safe_counter_unique (p : Policy) (hp : p.Sound) (evs : List Ev) :
    (run p {} evs).used.Nodup :=
  (inv_run hp evs inv_init).nodup

/-- PROVEN (model). Every value on air is below the durable limit, so a cold
    boot, which restarts at that limit, restarts above all of them. -/
theorem safe_counter_below_stored (p : Policy) (hp : p.Sound) (evs : List Ev) :
    ∀ u ∈ (run p {} evs).used, u < (run p {} evs).stored := by
  intro u hu
  have h := inv_run hp evs inv_init
  have := h.below u hu
  have := h.order
  omega

/-! ## What each rule buys (counterexamples) -/

/-- COUNTEREXAMPLE. Without the seal lock, a frame sent between the capture
    and the sleep reuses its counter after the wake-up. The limit check does
    not catch it: no reservation happened in between. -/
theorem risk_capture_without_seal_lock :
    (run { lockAfterCapture := false } {}
      [.reserve 7, .commit, .capture, .send, .resume, .send]).used = [0, 0] := by
  decide

/-- COUNTEREXAMPLE. A snapshot that is not erased when used serves twice:
    a reset that keeps RTC memory returns to the old counter. -/
theorem risk_snapshot_not_consumed :
    (run { consumeOnResume := false } {}
      [.reserve 7, .commit, .capture, .resume, .send, .resume, .send]).used = [0, 0] := by
  decide

/-- COUNTEREXAMPLE. A capture that is discarded and left in RTC memory is
    stale after the next frame. -/
theorem risk_discarded_capture_kept :
    (run { eraseOnDiscard := false } {}
      [.reserve 7, .commit, .capture, .discard, .send, .resume, .send]).used = [0, 0] := by
  decide

/-- The naive scheme: use the counter, save it afterwards. -/
structure Naive where
  next : Nat := 0
  stored : Nat := 0
  used : List Nat := []

inductive NaiveEv | use | save | boot

def naiveStep (s : Naive) : NaiveEv → Naive
  | .use => { s with next := s.next + 1, used := s.next :: s.used }
  | .save => { s with stored := s.next }
  | .boot => { s with next := s.stored }

/-- COUNTEREXAMPLE. "Save after use" repeats a counter when the power fails
    between the frame and the save. -/
theorem risk_save_after_use :
    ([NaiveEv.use, .boot, .use].foldl naiveStep {}).used = [0, 0] := by decide

/-! ## The receiver: last counter per peer, strict rule (S7.4 rule 2) -/

/-- `last`: highest accepted counter of one peer, `none` before the first.
    `accepted`: ghost list. -/
structure Rx where
  last : Option Nat := none
  accepted : List Nat := []
  deriving Repr

def rxAccepts (r : Rx) (c : Nat) : Bool :=
  match r.last with
  | none => true
  | some l => decide (l < c)

/-- One frame with a valid tag and counter `c` arrives. -/
def rxFrame (r : Rx) (c : Nat) : Rx :=
  if rxAccepts r c then { last := some c, accepted := c :: r.accepted } else r

structure RxInv (r : Rx) : Prop where
  below : ∀ u ∈ r.accepted, ∃ l, r.last = some l ∧ u ≤ l
  nodup : r.accepted.Nodup

theorem rxInv_frame {r : Rx} (h : RxInv r) (c : Nat) : RxInv (rxFrame r c) := by
  unfold rxFrame
  split
  · rename_i hacc
    refine ⟨?_, ?_⟩
    · intro u hu
      simp only [List.mem_cons] at hu
      rcases hu with hu | hu
      · exact ⟨c, rfl, by omega⟩
      · obtain ⟨l, hl, hul⟩ := h.below u hu
        refine ⟨c, rfl, ?_⟩
        simp [rxAccepts, hl] at hacc
        omega
    · refine List.nodup_cons.mpr ⟨?_, h.nodup⟩
      intro hm
      obtain ⟨l, hl, hul⟩ := h.below c hm
      simp [rxAccepts, hl] at hacc
      omega
  · exact h

/-- PROVEN (model). Whatever frames arrive, in whatever order and however
    often, the receiver accepts no counter value twice, as long as its state
    survives. -/
theorem safe_counter_no_double_accept (frames : List Nat) :
    (frames.foldl rxFrame {}).accepted.Nodup := by
  have : ∀ (fs : List Nat) (r : Rx), RxInv r → RxInv (fs.foldl rxFrame r) := by
    intro fs
    induction fs with
    | nil => intro r h; exact h
    | cons c cs ih => intro r h; exact ih _ (rxInv_frame h c)
  exact (this frames {} ⟨(by intro u hu; cases hu), List.nodup_nil⟩).nodup

/-- PROVEN (model). An honest frame whose counter is above everything the
    receiver accepted from this peer is accepted. Frames lost in between do
    not matter, so a leaf that slept `k` superframes and missed every frame
    of that time accepts the next one. No resynchronisation step exists. -/
theorem safe_counter_in_order_accepted (r : Rx) (c : Nat)
    (h : ∀ l, r.last = some l → l < c) : rxAccepts r c = true := by
  unfold rxAccepts
  cases hl : r.last with
  | none => rfl
  | some l => simp [h l hl]

/-- PROVEN (model). Sleeping leaf: the peer sent `k` frames that the leaf did
    not hear. The next frame is accepted. -/
theorem safe_counter_leaf_resync (l k : Nat) :
    rxAccepts { last := some l } (l + k + 1) = true := by
  simp only [rxAccepts, decide_eq_true_eq]; omega

/-- COUNTEREXAMPLE. A receiver that lost its state (cold boot, refused
    snapshot) accepts a recorded frame again. The draft lists this as an
    accepted limit (S7.5). Closing it needs the per-peer state in durable
    memory. -/
theorem risk_counter_cold_receiver :
    let r1 := rxFrame {} 41
    let r2 : Rx := { r1 with last := none }
    (rxFrame r2 41).accepted = [41, 41] := by decide

end LoRaMesher.Security.Counter
