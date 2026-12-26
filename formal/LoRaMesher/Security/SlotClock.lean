/-
  LoRaMesher.Security.SlotClock
  DESIGN STUDY, not a mirror of firmware code on `release/3.0.0`.
  The slot-clock design: no counter travels in the frame. The tag input
  holds the network time (election term and superframe counter) and the slot
  number that sender and receiver each read from their own clock
  (`Aad.lean`). A frame is identified by its stamp `(time, slot)` and by the
  node that transmits it.

  One machine, the gate, serves both ends:
  * the sender passes its own stamp through the gate before it seals a
    frame, so it never seals two frames with one stamp,
  * the receiver passes `(stamp, identifier)` of each frame whose tag
    verified through the gate, so it never accepts one twice. The
    identifier is any value that tells two frames of one slot apart: the
    transmitter address where the receiver knows it, or the tag itself.
    The proofs do not depend on the choice.

  The clock of the node is set by the event `setClock` to ANY value at any
  moment. This covers a tick, a beacon that corrects the clock forward or
  back, a leaf that slept `k` superframes, a resume with a wrong elapsed
  time, a slot transition served late (issue 211) and a stale slot table
  (issues 198, 220). The results below do not depend on the clock being
  right, except where the hypothesis `Timely` is stated.
-/
namespace LoRaMesher.Security.SlotClock

/-- Network time `t` (term and superframe counter as one number) and slot. -/
structure Stamp where
  t : Nat
  s : Nat
  deriving DecidableEq, Repr

/-- Order of stamps: by time, then by slot. -/
def Stamp.lt (a b : Stamp) : Prop := a.t < b.t ∨ (a.t = b.t ∧ a.s < b.s)

instance (a b : Stamp) : Decidable (a.lt b) := by unfold Stamp.lt; exact inferInstance

/-- Rules that can be switched off to see what each one buys. -/
structure Policy where
  /-- Nothing passes that is at or below the highest stamp passed so far,
      except another transmitter at exactly that stamp. -/
  highWater : Bool := true
  /-- After a cold boot nothing passes before a join that proved the
      current network time, and then only two superframes later. -/
  joinFloor : Bool := true
  /-- Nothing passes between a snapshot capture and the resume. -/
  lockAfterCapture : Bool := true
  /-- Nothing passes unless a beacon was verified since the last wake-up,
      and then only in the superframe of the last verified beacon or the
      one after it. -/
  beaconCheck : Bool := true
  /-- Superframes a node may run on its own timer after the last verified
      beacon. 1 for ordinary frames. A larger value for the frames of an
      election, which by definition happens without beacons. The join floor
      is `window + 1` superframes. -/
  window : Nat := 1
  deriving DecidableEq, Repr

/-- `clock`: the node's own stamp now. `high`: highest stamp passed.
    `cache`: transmitters passed at exactly `high`. `snap`: `high` and
    `cache` in the RTC snapshot. `joined`, `floor`: the join floor.
    `log`: ghost list of everything that passed. All but `log` and `snap`
    are RAM that a deep sleep keeps through the snapshot. -/
structure Gate where
  clock : Stamp := ⟨0, 0⟩
  high : Option Stamp := none
  cache : List Nat := []
  snap : Option (Option Stamp × List Nat) := none
  locked : Bool := false
  joined : Bool := false
  floor : Nat := 0
  /-- Network time of the last verified beacon. -/
  seen : Nat := 0
  /-- A beacon was verified since the last wake-up or boot. -/
  synced : Bool := false
  log : List (Stamp × Nat) := []
  deriving Repr

/-- The gate and the true network time `now`, which only the network
    manager advances. `now` is not visible to the node. -/
structure World where
  g : Gate := {}
  now : Nat := 0
  deriving Repr

inductive Ev
  /-- The true network time advances by one superframe. -/
  | tick
  /-- The node's clock takes any value. -/
  | setClock (c : Stamp)
  /-- A beacon with network time `t` verified. It is followed when `t` is
      not below the last one (`NetTime.follows`). -/
  | beacon (t : Nat)
  /-- A frame with stamp `st` from transmitter `a` asks to pass. At a
      receiver: its tag verified, which by `Aad.safe_domain_separation`
      means `st` equals the receiver's clock. -/
  | offer (st : Stamp) (a : Nat)
  /-- The node seals a frame of its own: `offer clock 0`. -/
  | sealOwn
  | capture
  | discard
  /-- Wake from deep sleep, or a reset that keeps RTC memory, with the
      snapshot. A wake whose snapshot is missing or refused is `coldBoot`. -/
  | resume
  /-- Power loss or brown-out: RAM and RTC memory are lost. -/
  | coldBoot
  /-- A join handshake completed. Its fresh challenge proves that the
      network time in the answer is the current one (`Join.lean`). -/
  | join
  deriving Repr

/-- Does `(st, a)` pass? -/
def passes (p : Policy) (g : Gate) (st : Stamp) (a : Nat) : Prop :=
  st = g.clock ∧
  ¬ (p.lockAfterCapture = true ∧ g.locked = true) ∧
  (p.joinFloor = true → g.joined = true ∧ g.floor ≤ st.t) ∧
  (p.beaconCheck = true → g.synced = true ∧ st.t ≤ g.seen + p.window) ∧
  (p.highWater = true →
    match g.high with
    | none => True
    | some h => h.lt st ∨ (h = st ∧ a ∉ g.cache))

instance (p : Policy) (g : Gate) (st : Stamp) (a : Nat) : Decidable (passes p g st a) := by
  unfold passes
  cases g.high <;> exact inferInstance

/-- The gate after `(st, a)` passed. -/
def pass (g : Gate) (st : Stamp) (a : Nat) : Gate :=
  { g with high := some st,
           cache := if g.high = some st then a :: g.cache else [a],
           log := (st, a) :: g.log }

def offerStep (p : Policy) (g : Gate) (st : Stamp) (a : Nat) : Gate :=
  if passes p g st a then pass g st a else g

def step (p : Policy) (w : World) : Ev → World
  | .tick => { w with now := w.now + 1 }
  | .setClock c => { w with g := { w.g with clock := c } }
  | .beacon t =>
      if w.g.seen ≤ t then { w with g := { w.g with seen := t, synced := true } } else w
  | .offer st a => { w with g := offerStep p w.g st a }
  | .sealOwn => { w with g := offerStep p w.g w.g.clock 0 }
  | .capture => { w with g := { w.g with snap := some (w.g.high, w.g.cache), locked := true } }
  | .discard => { w with g := { w.g with snap := none, locked := false } }
  | .resume =>
      (match w.g.snap with
       | some (h, c) =>
           { w with g :=
               { w.g with high := h, cache := c, snap := none, locked := false, synced := false } }
       | none => w)
  | .coldBoot =>
      { w with g :=
          { w.g with high := none, cache := [], snap := none, locked := false, joined := false,
                     seen := 0, synced := false } }
  | .join => { w with g := { w.g with joined := true, floor := w.now + p.window + 1 } }

def run (p : Policy) (w : World) (evs : List Ev) : World := evs.foldl (step p) w

/-- HYPOTHESIS on the environment. Whenever a frame asks to pass, the node's
    clock is at most one superframe ahead of the true network time. A clock
    that is behind, by any amount, is allowed. -/
def Timely (p : Policy) : World → List Ev → Prop
  | _, [] => True
  | w, e :: es =>
      (match e with
        | .offer _ _ => w.g.clock.t ≤ w.now + p.window
        | .sealOwn => w.g.clock.t ≤ w.now + p.window
        | _ => True) ∧ Timely p (step p w e) es

instance decTimely (p : Policy) : (w : World) → (evs : List Ev) → Decidable (Timely p w evs)
  | _, [] => isTrue trivial
  | w, e :: es => by
      unfold Timely
      have := decTimely p (step p w e) es
      cases e <;> exact inferInstance

def Policy.Sound (p : Policy) : Prop :=
  p.highWater = true ∧ p.joinFloor = true ∧ p.lockAfterCapture = true

structure Inv (B : Nat) (w : World) : Prop where
  /-- Everything that ever passed is at most `B` superframes ahead of now. -/
  bounded : ∀ x ∈ w.g.log, x.1.t ≤ w.now + B
  /-- While joined, everything that ever passed is below the floor, or at
      or below the high-water mark (and in the cache when equal). -/
  covered : w.g.joined = true → ∀ x ∈ w.g.log,
      x.1.t < w.g.floor ∨ ∃ h, w.g.high = some h ∧ (x.1.lt h ∨ (x.1 = h ∧ x.2 ∈ w.g.cache))
  snapOk : ∀ h c, w.g.snap = some (h, c) → w.g.locked = true ∧ h = w.g.high ∧ c = w.g.cache
  nodup : w.g.log.Nodup

theorem inv_init {B : Nat} : Inv B {} :=
  ⟨(by intro x hx; cases hx), (by intro h; cases h), (by intro h c hs; cases hs), List.nodup_nil⟩

theorem lt_trans' {a b c : Stamp} (h1 : a.lt b) (h2 : b.lt c) : a.lt c := by
  unfold Stamp.lt at *; omega

theorem lt_irrefl' {a : Stamp} (h : a.lt a) : False := by
  unfold Stamp.lt at h; omega

theorem inv_offer {p : Policy} (hp : p.Sound) {w : World} (h : Inv p.window w) (st : Stamp) (a : Nat)
    (ht : passes p w.g st a → st.t ≤ w.now + p.window) : Inv p.window { w with g := offerStep p w.g st a } := by
  obtain ⟨hhw, hjf, hlk⟩ := hp
  unfold offerStep
  split
  · rename_i hpass
    have ht := ht hpass
    obtain ⟨hclk, hnl, hfloor, _, hhigh⟩ := hpass
    obtain ⟨hj, hfl⟩ := hfloor hjf
    have hhigh := hhigh hhw
    refine ⟨?_, ?_, ?_, ?_⟩
    · intro x hx
      simp only [pass, List.mem_cons] at hx
      rcases hx with hx | hx
      · subst hx; exact ht
      · exact h.bounded x hx
    · intro _ x hx
      simp only [pass, List.mem_cons] at hx
      right
      refine ⟨st, rfl, ?_⟩
      rcases hx with hx | hx
      · subst hx
        right
        refine ⟨rfl, ?_⟩
        show a ∈ (if w.g.high = some st then a :: w.g.cache else [a])
        split <;> simp
      · rcases h.covered hj x hx with hlow | ⟨hh, hhe, hcase⟩
        · left; unfold Stamp.lt; omega
        · rw [hhe] at hhigh
          simp only at hhigh
          rcases hhigh with hlt | ⟨heq, _⟩
          · rcases hcase with hc | ⟨hc, _⟩
            · left; exact lt_trans' hc hlt
            · left; rw [hc]; exact hlt
          · subst heq
            rcases hcase with hc | ⟨hc, hmem⟩
            · left; exact hc
            · right
              refine ⟨hc, ?_⟩
              show x.2 ∈ (if w.g.high = some hh then a :: w.g.cache else [a])
              simp only [hhe, ↓reduceIte]
              exact List.mem_cons_of_mem _ hmem
    · intro h' c hs
      have := h.snapOk h' c hs
      exact absurd ⟨hlk, this.1⟩ hnl
    · show ((st, a) :: w.g.log).Nodup
      refine List.nodup_cons.mpr ⟨?_, h.nodup⟩
      intro hm
      rcases h.covered hj _ hm with hlow | ⟨hh, hhe, hcase⟩
      · exact absurd hlow (by show ¬ st.t < w.g.floor; omega)
      · rw [hhe] at hhigh
        simp only at hhigh
        rcases hhigh with hlt | ⟨heq, hnot⟩
        · rcases hcase with hc | ⟨hc, _⟩
          · exact lt_irrefl' (lt_trans' hc hlt)
          · have hc' : st = hh := hc
            rw [hc'] at hlt; exact lt_irrefl' hlt
        · rcases hcase with hc | ⟨_, hmem⟩
          · rw [heq] at hc; exact lt_irrefl' hc
          · exact hnot hmem
  · exact h

theorem inv_step {p : Policy} (hp : p.Sound) {w : World} (h : Inv p.window w) (e : Ev)
    (ht : match e with
      | .offer st a => passes p w.g st a → st.t ≤ w.now + p.window
      | .sealOwn => passes p w.g w.g.clock 0 → w.g.clock.t ≤ w.now + p.window
      | _ => True) : Inv p.window (step p w e) := by
  cases e with
  | tick =>
    refine ⟨?_, h.covered, h.snapOk, h.nodup⟩
    intro x hx
    have := h.bounded x hx
    show x.1.t ≤ w.now + 1 + p.window
    omega
  | setClock c => exact ⟨h.bounded, h.covered, h.snapOk, h.nodup⟩
  | beacon t =>
    simp only [step]
    split
    · exact ⟨h.bounded, h.covered, h.snapOk, h.nodup⟩
    · exact h
  | offer st a => exact inv_offer hp h st a ht
  | sealOwn => exact inv_offer hp h w.g.clock 0 ht
  | capture =>
    refine ⟨h.bounded, h.covered, ?_, h.nodup⟩
    intro h' c hs
    simp only [step, Option.some.injEq, Prod.mk.injEq] at hs
    exact ⟨rfl, hs.1.symm, hs.2.symm⟩
  | discard =>
    refine ⟨h.bounded, h.covered, ?_, h.nodup⟩
    intro h' c hs
    simp [step] at hs
  | resume =>
    simp only [step]
    split
    · rename_i hh c hsnap
      obtain ⟨_, he, hc⟩ := h.snapOk hh c hsnap
      subst he hc
      refine ⟨h.bounded, h.covered, ?_, h.nodup⟩
      intro h' c' hs
      cases hs
    · exact h
  | coldBoot =>
    refine ⟨h.bounded, ?_, ?_, h.nodup⟩
    · intro hj; cases hj
    · intro h' c' hs; cases hs
  | join =>
    refine ⟨h.bounded, ?_, h.snapOk, h.nodup⟩
    intro _ x hx
    left
    have := h.bounded x hx
    show x.1.t < w.now + p.window + 1
    omega

theorem inv_run {p : Policy} (hp : p.Sound) (evs : List Ev) {w : World} (h : Inv p.window w)
    (ht : Timely p w evs) : Inv p.window (run p w evs) := by
  induction evs generalizing w with
  | nil => exact h
  | cons e es ih =>
    obtain ⟨h1, h2⟩ := ht
    refine ih (inv_step hp h e ?_) h2
    cases e with
    | offer st a => intro hp'; rw [hp'.1]; exact h1
    | sealOwn => intro _; exact h1
    | _ => trivial

/-- PROVEN (model). Hypotheses: the three rules of `Policy.Sound`, and
    `Timely`: when a frame asks to pass, the node's clock is at most
    `window` superframes (one by default) ahead of the true network time. Then over every list of
    events (clock set to any value, deep sleep, resume, cold boot, join, in
    any order) nothing passes the gate twice.

    Read for the SENDER (`sealOwn`): one node never seals two frames with
    the same stamp, across deep sleep, warm restart, a refused snapshot and
    a brown-out. Nothing is written to flash.

    Read for the RECEIVER (`offer`): no pair of stamp and transmitter is
    accepted twice, so no frame is accepted twice. -/
theorem safe_slot_unique (p : Policy) (hp : p.Sound) (evs : List Ev)
    (ht : Timely p {} evs) : (run p {} evs).g.log.Nodup :=
  (inv_run hp evs inv_init ht).nodup

/-! ## Without cold boots the clock hypothesis is not needed -/

/-- No cold boot and no join in the execution: a node that keeps its RAM or
    its RTC memory. -/
def Warm : List Ev → Prop
  | [] => True
  | .coldBoot :: _ => False
  | .join :: _ => False
  | _ :: es => Warm es

structure WInv (w : World) : Prop where
  covered : ∀ x ∈ w.g.log,
      ∃ h, w.g.high = some h ∧ (x.1.lt h ∨ (x.1 = h ∧ x.2 ∈ w.g.cache))
  snapOk : ∀ h c, w.g.snap = some (h, c) → w.g.locked = true ∧ h = w.g.high ∧ c = w.g.cache
  hasSnapOrAwake : w.g.locked = true → w.g.snap ≠ none
  nodup : w.g.log.Nodup

theorem winv_offer {p : Policy} (hhw : p.highWater = true) (hlk : p.lockAfterCapture = true)
    {w : World} (h : WInv w) (st : Stamp) (a : Nat) :
    WInv { w with g := offerStep p w.g st a } := by
  unfold offerStep
  split
  · rename_i hpass
    obtain ⟨_, hnl, _, _, hhigh⟩ := hpass
    have hhigh := hhigh hhw
    refine ⟨?_, ?_, ?_, ?_⟩
    · intro x hx
      simp only [pass, List.mem_cons] at hx
      refine ⟨st, rfl, ?_⟩
      rcases hx with hx | hx
      · subst hx
        right
        refine ⟨rfl, ?_⟩
        show a ∈ (if w.g.high = some st then a :: w.g.cache else [a])
        split <;> simp
      · obtain ⟨hh, hhe, hcase⟩ := h.covered x hx
        rw [hhe] at hhigh
        simp only at hhigh
        rcases hhigh with hlt | ⟨heq, _⟩
        · rcases hcase with hc | ⟨hc, _⟩
          · left; exact lt_trans' hc hlt
          · left; rw [hc]; exact hlt
        · subst heq
          rcases hcase with hc | ⟨hc, hmem⟩
          · left; exact hc
          · right
            refine ⟨hc, ?_⟩
            show x.2 ∈ (if w.g.high = some hh then a :: w.g.cache else [a])
            simp only [hhe, ↓reduceIte]
            exact List.mem_cons_of_mem _ hmem
    · intro h' c hs
      have := h.snapOk h' c hs
      exact absurd ⟨hlk, this.1⟩ hnl
    · intro hl
      exact h.hasSnapOrAwake hl
    · show ((st, a) :: w.g.log).Nodup
      refine List.nodup_cons.mpr ⟨?_, h.nodup⟩
      intro hm
      obtain ⟨hh, hhe, hcase⟩ := h.covered _ hm
      rw [hhe] at hhigh
      simp only at hhigh
      rcases hhigh with hlt | ⟨heq, hnot⟩
      · rcases hcase with hc | ⟨hc, _⟩
        · exact lt_irrefl' (lt_trans' hc hlt)
        · have hc' : st = hh := hc
          rw [hc'] at hlt; exact lt_irrefl' hlt
      · rcases hcase with hc | ⟨_, hmem⟩
        · rw [heq] at hc; exact lt_irrefl' hc
        · exact hnot hmem
  · exact h

/-- PROVEN (model). Hypotheses: the high-water rule and the seal lock, and
    no cold boot in the execution. The join floor may be off. Then nothing
    passes twice, with NO hypothesis on the clock: it may jump forward or
    back by any amount at any moment. This is the case of two transmitters
    in one slot and of a late slot transition (issues 198, 211, 220) seen
    from one node: whatever its slot table and its timing do, it does not
    repeat a stamp, and it does not accept one twice. -/
theorem safe_slot_unique_any_clock (p : Policy) (hhw : p.highWater = true)
    (hlk : p.lockAfterCapture = true)
    (evs : List Ev) (hw : Warm evs) : (run p {} evs).g.log.Nodup := by
  have key : ∀ (es : List Ev) (w : World), Warm es → WInv w → WInv (run p w es) := by
    intro es
    induction es with
    | nil => intro w _ h; exact h
    | cons e es ih =>
      intro w hwm h
      cases e with
      | tick => exact ih _ hwm ⟨h.covered, h.snapOk, h.hasSnapOrAwake, h.nodup⟩
      | setClock c => exact ih _ hwm ⟨h.covered, h.snapOk, h.hasSnapOrAwake, h.nodup⟩
      | beacon t =>
        refine ih _ hwm ?_
        simp only [step]
        split
        · exact ⟨h.covered, h.snapOk, h.hasSnapOrAwake, h.nodup⟩
        · exact h
      | offer st a => exact ih _ hwm (winv_offer hhw hlk h st a)
      | sealOwn => exact ih _ hwm (winv_offer hhw hlk h w.g.clock 0)
      | capture =>
        refine ih _ hwm ⟨h.covered, ?_, ?_, h.nodup⟩
        · intro h' c hs
          simp only [step, Option.some.injEq, Prod.mk.injEq] at hs
          exact ⟨rfl, hs.1.symm, hs.2.symm⟩
        · intro _ hn; simp [step] at hn
      | discard =>
        refine ih _ hwm ⟨h.covered, ?_, ?_, h.nodup⟩
        · intro h' c hs; simp [step] at hs
        · intro hl; simp [step] at hl
      | resume =>
        refine ih _ hwm ?_
        simp only [step]
        split
        · rename_i hh c hsnap
          obtain ⟨_, he, hc⟩ := h.snapOk hh c hsnap
          subst he hc
          refine ⟨h.covered, ?_, ?_, h.nodup⟩
          · intro h' c' hs; cases hs
          · intro hl; cases hl
        · exact h
      | coldBoot => exact absurd hwm (by simp [Warm])
      | join => exact absurd hwm (by simp [Warm])
  exact (key evs {} hw
    ⟨(by intro x hx; cases hx), (by intro h c hs; cases hs), (by intro hl; cases hl),
     List.nodup_nil⟩).nodup

/-! ## What each rule buys (counterexamples) -/

/-- COUNTEREXAMPLE (issue 211 seen from the sender). Without the high-water
    rule, two slot transitions served in one slot seal two frames with one
    stamp. -/
theorem risk_slot_two_frames_one_slot :
    (run { highWater := false, beaconCheck := false } {} [.join, .setClock ⟨2, 4⟩, .sealOwn, .sealOwn]).g.log
      = [(⟨2, 4⟩, 0), (⟨2, 4⟩, 0)] := by decide

def recordedBeaconRun : List Ev :=
  [.setClock ⟨0, 3⟩, .sealOwn, .tick, .tick, .tick, .coldBoot, .setClock ⟨0, 3⟩, .sealOwn]

def farAheadRun : List Ev :=
  [.join, .setClock ⟨5, 0⟩, .sealOwn, .coldBoot, .tick, .join, .setClock ⟨5, 0⟩, .sealOwn]

/-- COUNTEREXAMPLE. Without the join floor, a node that booted cold and
    takes its clock from a recorded beacon seals with a stamp it used before
    the boot. The clock hypothesis holds in this execution: the node is
    never ahead of the network. -/
theorem risk_slot_cold_boot_recorded_beacon :
    Timely { joinFloor := false, beaconCheck := false } {} recordedBeaconRun ∧
    (run { joinFloor := false, beaconCheck := false } {} recordedBeaconRun).g.log
      = [(⟨0, 3⟩, 0), (⟨0, 3⟩, 0)] := by decide

/-- COUNTEREXAMPLE. With every rule on, a node whose clock ran four
    superframes ahead of the network before a cold boot repeats a stamp
    after it when the beacon check is off. The hypothesis `Timely` of
    `safe_slot_unique` is needed then. With the beacon check on, the same
    events seal nothing: the node has verified no beacon. -/
theorem risk_slot_clock_far_ahead :
    ¬ Timely { beaconCheck := false } {} farAheadRun ∧
    (run { beaconCheck := false } {} farAheadRun).g.log = [(⟨5, 0⟩, 0), (⟨5, 0⟩, 0)] ∧
    (run {} {} farAheadRun).g.log = [] := by decide

/-- COUNTEREXAMPLE. Without the seal lock, a frame sealed between the
    capture and the sleep is repeated after the wake-up when the clock
    comes back wrong. -/
theorem risk_slot_capture_without_lock :
    (run { lockAfterCapture := false, joinFloor := false, beaconCheck := false } {}
      [.setClock ⟨1, 1⟩, .capture, .sealOwn, .resume, .sealOwn]).g.log
      = [(⟨1, 1⟩, 0), (⟨1, 1⟩, 0)] := by decide

/-- COUNTEREXAMPLE (receiver). A receiver that booted cold and takes a
    recorded beacon accepts a recorded frame a second time when the join
    floor is off. -/
theorem risk_slot_cold_receiver_recorded_session :
    (run { joinFloor := false, beaconCheck := false } {}
      [.setClock ⟨7, 2⟩, .offer ⟨7, 2⟩ 9, .coldBoot, .setClock ⟨7, 2⟩, .offer ⟨7, 2⟩ 9]).g.log
      = [(⟨7, 2⟩, 9), (⟨7, 2⟩, 9)] := by decide

/-! ## Honest frames pass -/

/-- PROVEN (model). A frame passes when the receiver's clock equals the
    stamp, the node is joined and not going to sleep, the stamp is at or
    above the floor and above the high-water mark. -/
theorem safe_slot_honest_passes (p : Policy) (g : Gate) (st : Stamp) (a : Nat)
    (hc : st = g.clock) (hl : g.locked = false) (hj : g.joined = true)
    (hf : g.floor ≤ st.t) (hs : g.synced = true) (hb : st.t ≤ g.seen + p.window)
    (hh : ∀ h, g.high = some h → h.lt st) : passes p g st a := by
  refine ⟨hc, ?_, fun _ => ⟨hj, hf⟩, fun _ => ⟨hs, hb⟩, ?_⟩
  · intro hx; rw [hl] at hx; exact absurd hx.2 (by decide)
  · intro _
    cases hg : g.high with
    | none => trivial
    | some h => exact Or.inl (hh h hg)

/-- Stamps that rise strictly, starting above `h`. -/
def Rising : Option Stamp → List Stamp → Prop
  | _, [] => True
  | h, st :: r => (∀ x, h = some x → x.lt st) ∧ Rising (some st) r

/-- The receiver hears the frames `sts` of transmitter `a`, each one while
    its own clock shows the stamp of that frame. -/
def hear (p : Policy) (a : Nat) (g : Gate) (sts : List Stamp) : Gate :=
  sts.foldl (fun g st => offerStep p { g with clock := st } st a) g

theorem offerStep_log_mono (p : Policy) (g : Gate) (st : Stamp) (a : Nat) (x : Stamp × Nat)
    (hx : x ∈ g.log) : x ∈ (offerStep p g st a).log := by
  unfold offerStep
  split
  · exact List.mem_cons_of_mem _ hx
  · exact hx

theorem hear_log_mono (p : Policy) (a : Nat) (sts : List Stamp) :
    ∀ (g : Gate) (x : Stamp × Nat), x ∈ g.log → x ∈ (hear p a g sts).log := by
  induction sts with
  | nil => intro g x hx; exact hx
  | cons st r ih =>
    intro g x hx
    exact ih _ x (offerStep_log_mono p _ st a x hx)

/-- PROVEN (model). An honest sender that seals at strictly rising stamps is
    never refused by a receiver in sync with it: every frame the receiver
    hears is accepted. Frames it does not hear are simply absent from the
    list, so this covers lost frames and a leaf that slept `k` superframes.
    Hypotheses: joined, not going to sleep, a beacon verified since the
    wake-up, every stamp at or above the floor and at most one superframe
    after the last verified beacon, the stamps rise and start above the
    high-water mark. -/
theorem safe_slot_stream_accepted (p : Policy) (a : Nat) (sts : List Stamp) :
    ∀ g : Gate, g.locked = false → g.joined = true → g.synced = true →
      (∀ st ∈ sts, g.floor ≤ st.t ∧ st.t ≤ g.seen + p.window) →
      Rising g.high sts → ∀ st ∈ sts, (st, a) ∈ (hear p a g sts).log := by
  induction sts with
  | nil => intro g _ _ _ _ _ st hst; cases hst
  | cons st r ih =>
    intro g hl hj hs hf hr x hx
    obtain ⟨hr1, hr2⟩ := hr
    have hp : passes p { g with clock := st } st a :=
      safe_slot_honest_passes p _ st a rfl hl hj (hf st List.mem_cons_self).1 hs
        (hf st List.mem_cons_self).2 hr1
    have hstep : offerStep p { g with clock := st } st a = pass { g with clock := st } st a := by
      unfold offerStep; simp only [hp, ↓reduceIte]
    simp only [List.mem_cons] at hx
    show (x, a) ∈ (hear p a (offerStep p { g with clock := st } st a) r).log
    rw [hstep]
    rcases hx with hx | hx
    · subst hx
      exact hear_log_mono p a r _ _ List.mem_cons_self
    · exact ih (pass { g with clock := st } st a) hl hj hs
        (fun y hy => hf y (List.mem_cons_of_mem _ hy)) hr2 x hx

/-- PROVEN (model). A leaf whose last accepted frame was at time `t0` sleeps
    `k` superframes, wakes and verifies the beacon of time `t0 + k + 1`.
    The first frame it hears in that superframe passes. No state of the
    sleeping time is needed. -/
theorem safe_slot_leaf_wakes (p : Policy) (t0 s0 k s : Nat) (a : Nat) (fl : Nat)
    (hfl : fl ≤ t0) :
    passes p { clock := ⟨t0 + k + 1, s⟩, high := some ⟨t0, s0⟩, joined := true, floor := fl,
               seen := t0 + k + 1, synced := true }
      ⟨t0 + k + 1, s⟩ a := by
  apply safe_slot_honest_passes p _ _ a rfl rfl rfl
  · show fl ≤ t0 + k + 1; omega
  · rfl
  · show t0 + k + 1 ≤ t0 + k + 1 + p.window; omega
  · intro h hh
    simp only [Option.some.injEq] at hh
    subst hh
    left; show t0 < t0 + k + 1; omega

/-- PROVEN (model). With the beacon check on, a node that woke from deep
    sleep and has verified no beacon yet passes nothing: it neither seals
    nor accepts. -/
theorem safe_nothing_passes_before_beacon (p : Policy) (hb : p.beaconCheck = true) (g : Gate)
    (hs : g.synced = false) (st : Stamp) (a : Nat) : ¬ passes p g st a := by
  intro h
  have := (h.2.2.2.1 hb).1
  rw [hs] at this
  exact absurd this (by decide)

/-! ## The clock hypothesis turned into a check -/

/-- HYPOTHESIS on the tag, not on clocks. Every beacon that verifies carries
    a network time at or below the true network time: only a key holder can
    make a tag, and the manager has not sent a later time yet. -/
def HonestBeacons (p : Policy) : World → List Ev → Prop
  | _, [] => True
  | w, e :: es =>
      (match e with
        | .beacon t => t ≤ w.now
        | _ => True) ∧ HonestBeacons p (step p w e) es

theorem seen_le_now_step {p : Policy} {w : World} (h : w.g.seen ≤ w.now) (e : Ev)
    (he : match e with
      | .beacon t => t ≤ w.now
      | _ => True) : (step p w e).g.seen ≤ (step p w e).now := by
  cases e with
  | tick => show w.g.seen ≤ w.now + 1; omega
  | setClock c => exact h
  | beacon t =>
    simp only [step]
    split
    · exact he
    · exact h
  | offer st a =>
    simp only [step, offerStep]
    split
    · exact h
    · exact h
  | sealOwn =>
    simp only [step, offerStep]
    split
    · exact h
    · exact h
  | capture => exact h
  | discard => exact h
  | resume =>
    simp only [step]
    split
    · exact h
    · exact h
  | coldBoot => exact Nat.zero_le _
  | join => exact h

/-- PROVEN (model). The four rules on (high-water mark, join floor, seal
    lock, beacon check) and the hypothesis `HonestBeacons`. No hypothesis
    on the node's clock is left: the clock may take any value at any
    moment, across deep sleep, resume, cold boot and join. Nothing passes
    twice. The clock hypothesis `Timely` of `safe_slot_unique` is now
    enforced by the node itself: it passes a stamp only when its time is at
    most `window` superframes after the last beacon it verified. The
    theorem holds for every window. The join floor is `window + 1`, so a
    larger window costs a longer silence after a cold boot. The
    specification uses window 1 for ordinary frames and a longer one for
    the election frames, each with its own floor. -/
theorem safe_slot_unique_checked (p : Policy) (hp : p.Sound) (hb : p.beaconCheck = true)
    (evs : List Ev) (hh : HonestBeacons p {} evs) : (run p {} evs).g.log.Nodup := by
  have key : ∀ (es : List Ev) (w : World), Inv p.window w → w.g.seen ≤ w.now →
      HonestBeacons p w es → Inv p.window (run p w es) := by
    intro es
    induction es with
    | nil => intro w h _ _; exact h
    | cons e es ih =>
      intro w h hs hh
      obtain ⟨h1, h2⟩ := hh
      refine ih _ (inv_step hp h e ?_) (seen_le_now_step hs e h1) h2
      cases e with
      | offer st a =>
        intro hp'
        have := (hp'.2.2.2.1 hb).2
        omega
      | sealOwn =>
        intro hp'
        have := (hp'.2.2.2.1 hb).2
        omega
      | _ => trivial
  exact (key evs {} inv_init (Nat.le_refl _) hh).nodup

/-! ## Two marks: one for sealing, one for receiving -/

/-- A node with two gates that share the clock and every event except the
    passing itself. `tx` takes the node's own seals, `rx` takes the frames
    it hears. A node listens and sends in one slot in DISCOVERY_RX,
    DISCOVERY_TX and in the sync slot of a beacon forwarder, and a frame it
    heard can be handled after its own seal of a later slot. -/
structure Node where
  tx : World := {}
  rx : World := {}
  deriving Repr

def step2 (p : Policy) (n : Node) : Ev → Node
  | .sealOwn => { n with tx := step p n.tx .sealOwn }
  | .offer st a => { n with rx := step p n.rx (.offer st a) }
  | e => { tx := step p n.tx e, rx := step p n.rx e }

def run2 (p : Policy) (n : Node) (evs : List Ev) : Node := evs.foldl (step2 p) n

def notOffer : Ev → Bool
  | .offer _ _ => false
  | _ => true

def notSeal : Ev → Bool
  | .sealOwn => false
  | _ => true

theorem run2_tx (p : Policy) (evs : List Ev) :
    ∀ n : Node, (run2 p n evs).tx = run p n.tx (evs.filter notOffer) := by
  induction evs with
  | nil => intro n; rfl
  | cons e es ih =>
    intro n
    cases e <;> simp only [run2, List.foldl_cons, List.filter, notOffer, run] <;>
      first
        | exact ih _
        | (rw [show (step2 p n _).tx = n.tx from rfl]; exact ih _)

theorem run2_rx (p : Policy) (evs : List Ev) :
    ∀ n : Node, (run2 p n evs).rx = run p n.rx (evs.filter notSeal) := by
  induction evs with
  | nil => intro n; rfl
  | cons e es ih =>
    intro n
    cases e <;> simp only [run2, List.foldl_cons, List.filter, notSeal, run] <;>
      first
        | exact ih _
        | (rw [show (step2 p n _).rx = n.rx from rfl]; exact ih _)

/-- PROVEN (model). Two marks, sender side. Under the four rules and honest
    beacons, a node never seals two frames with one stamp, whatever it
    receives in between and whatever its clock does. The seal mark is
    strict: every entry of the seal log has the identifier 0, so two seals
    never share a stamp. -/
theorem safe_two_marks_seal_unique (p : Policy) (hp : p.Sound) (hb : p.beaconCheck = true)
    (evs : List Ev) (hh : HonestBeacons p {} (evs.filter notOffer)) :
    (run2 p {} evs).tx.g.log.Nodup := by
  rw [run2_tx]
  exact safe_slot_unique_checked p hp hb _ hh

/-- PROVEN (model). Two marks, receiver side. Under the same rules a node
    never accepts one (stamp, tag) twice, whatever it seals in between. -/
theorem safe_two_marks_no_double_accept (p : Policy) (hp : p.Sound) (hb : p.beaconCheck = true)
    (evs : List Ev) (hh : HonestBeacons p {} (evs.filter notSeal)) :
    (run2 p {} evs).rx.g.log.Nodup := by
  rw [run2_rx]
  exact safe_slot_unique_checked p hp hb _ hh

/-- The case the code review found: the node hears a frame at stamp (3, 4),
    sleeps until its own subslot, seals in slot (3, 5) and only then
    handles the frame it heard. -/
def lateHandlingRun : List Ev :=
  [.beacon 0, .join, .tick, .tick, .tick, .beacon 3, .setClock ⟨3, 5⟩, .sealOwn,
   .offer ⟨3, 4⟩ 77]

/-- COUNTEREXAMPLE for one shared mark. With one gate for both directions,
    the node's own seal at (3, 5) raises the mark, and the honest frame of
    (3, 4) handled afterwards is refused. The receiver of the model is
    given the frame's own stamp as clock, as the stamp rule of the
    specification does (the stamp of the frame's start). -/
theorem risk_one_mark_refuses_frame_handled_after_seal :
    (run {} {} (lateHandlingRun.dropLast ++ [.setClock ⟨3, 4⟩, .offer ⟨3, 4⟩ 77])).g.log
      = [(⟨3, 5⟩, 0)] := by decide

/-- PROVEN on the same events (model). With two marks the frame is accepted
    and the seal stays. -/
theorem safe_two_marks_accepts_frame_handled_after_seal :
    let n := run2 {} {} (lateHandlingRun.dropLast ++ [.setClock ⟨3, 4⟩, .offer ⟨3, 4⟩ 77])
    n.tx.g.log = [(⟨3, 5⟩, 0)] ∧ n.rx.g.log = [(⟨3, 4⟩, 77)] := by decide

/-- COUNTEREXAMPLE for one shared mark with a tag cache. If the node's own
    seals were entered in the shared cache under their tags, two seals with
    different content would both pass at one stamp. The seal mark must be
    strict. -/
theorem risk_shared_tag_cache_lets_two_seals_pass :
    (run {} {} [.beacon 0, .join, .tick, .tick, .beacon 2, .setClock ⟨2, 1⟩,
      .offer ⟨2, 1⟩ 1001, .offer ⟨2, 1⟩ 1002]).g.log = [(⟨2, 1⟩, 1002), (⟨2, 1⟩, 1001)] := by
  decide

/-! ## The window and the election -/

/-- A member joined long ago, verified the beacon of time 20 and then hears
    no beacon for six superframes: the manager is gone. It wants to seal an
    election claim at time 26. -/
def electionRun : List Ev :=
  [.beacon 0, .join] ++ List.replicate 20 .tick ++ [.beacon 20] ++ List.replicate 6 .tick ++
    [.setClock ⟨26, 3⟩, .sealOwn]

/-- COMPUTED (model). With the window of one superframe the claim is
    refused, so an election could never start. With a window of 16 it
    passes. This is why election frames have their own, longer window. The
    price is their floor: a node that booted cold takes no part in an
    election for 17 superframes after its join. -/
theorem tradeoff_window_one_blocks_election :
    (run {} {} electionRun).g.log = [] ∧
    (run { window := 16 } {} electionRun).g.log = [(⟨26, 3⟩, 0)] ∧
    (run { window := 16 } {} [.beacon 0, .join]).g.floor = 17 := by decide

end LoRaMesher.Security.SlotClock
