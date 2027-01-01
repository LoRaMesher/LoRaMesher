/-
  LoRaMesher.Security.Compose
  COMPOSITION ATTEMPT. One execution that holds the manager machine of
  `NetTime.lean`, the member's beacon rule and the two-mark gate of
  `SlotClock.lean` for every node, for the property

    "no frame is accepted twice by a node and no node seals one stamp
     twice".

  What goes through (`safe_network_unique`): ONE manager node with any
  number of member nodes, over every interleaving of manager events
  (reserve, activate, beacon, demote, crash), beacon deliveries in any
  order and any number of times, and local node events (any clock value,
  seal, any offered frame, capture, discard, resume, cold boot, join).

  What the composition does that the separate machines did not: the
  hypothesis `SlotClock.HonestBeacons` of every node ("a beacon that
  verifies never carries a time above the true one") is no longer assumed.
  It follows from the manager machine and from `NoForgedBeacon`: every
  beacon a node verifies was emitted by the manager before.

  Where it stops, exactly (each point is also in the report):

  1. One manager node. With two managers (an election, two partitions) the
     gate of `SlotClock.lean` has no owner in its stamp, and the invariant
     "every passed stamp is at most `window` above the true time" has no
     single true time to refer to. `risk_two_lineages_same_numbers` shows a
     node that seals the same (time, slot) numbers twice after it moved
     from a network with a higher time to one with a lower time. The two
     seals differ in the owner of the context, which this gate model does
     not carry. A composed theorem for several managers needs a gate model
     with (owner, time, slot) and was not attempted.
  2. The join. The event `join` gives the node the floor "true time +
     window + 1", as in `SlotClock.lean`. That the stamp of an accepted
     join answer IS the true time is assumed, not derived: `Join.lean`
     proves that the answer was MADE after the request, and nothing here
     proves that the sponsor's own clock showed the manager's time when it
     made it. The timing budget of `Rules.lean` is about milliseconds and
     is not connected to the superframe count of the gate.
  3. The identifier of an accepted frame is an abstract number. It is not
     tied to the tag bytes of `Seal.lean`, and `Seal.openWith` is not the
     acceptance of this model.
  4. Beacons and final join answers do not pass the gate. For beacons the
     theorem has its own clause (a node follows one network time at most
     once between two cold boots). Final join answers are not in the
     execution.
-/
import LoRaMesher.Security.SlotClock
import LoRaMesher.Security.NetTime
import LoRaMesher.Security.Join

namespace LoRaMesher.Security.Compose

open LoRaMesher.Security.SlotClock LoRaMesher.Security.NetTime

/-- What a node does by itself or with a frame it received. -/
inductive LEv
  | setClock (c : Stamp)
  /-- A frame with stamp `st` and identifier `a` whose tag verified. Any
      values: recorded, repeated or made up. -/
  | offer (st : Stamp) (a : Nat)
  | sealOwn
  | capture
  | discard
  | resume
  | coldBoot
  /-- A join completed. ASSUMPTION: its answer carried the true network
      time (point 2 of the header). -/
  | join
  deriving Repr

def LEv.ev : LEv → Ev
  | .setClock c => .setClock c
  | .offer st a => .offer st a
  | .sealOwn => .sealOwn
  | .capture => .capture
  | .discard => .discard
  | .resume => .resume
  | .coldBoot => .coldBoot
  | .join => .join

inductive NEv
  /-- A step of the manager node's term machine. -/
  | mgr (e : MEv)
  /-- Node `j` verifies a beacon that carries (term, sf) = `b`. -/
  | hear (j : Nat) (b : Nat × Nat)
  /-- A local event of node `j`. -/
  | loc (j : Nat) (e : LEv)
  deriving Repr

/-- `mgr`: the manager node. `time`: the highest network time any beacon
    carried so far (ghost). `node j`: the two gates of node `j`. `fol j`:
    ghost list of the network times node `j` followed since its last cold
    boot. -/
structure Net where
  mgr : Mgr := {}
  time : Nat := 0
  node : Nat → Node := fun _ => {}
  fol : Nat → List Nat := fun _ => []

/-- The network time of a beacon as one number. -/
def timeOf (pm : MPolicy) (b : Nat × Nat) : Nat := b.1 * pm.sfMax + b.2

def maxTime (pm : MPolicy) (init : Nat) (l : List (Nat × Nat)) : Nat :=
  l.foldl (fun m b => max m (timeOf pm b)) init

def upd {α : Type} (f : Nat → α) (j : Nat) (v : α) : Nat → α := fun i => if i = j then v else f i

/-- The true time moves on for a gate. -/
def advance (d : Nat) (w : World) : World := { w with now := w.now + d }

def nstep (p : Policy) (pm : MPolicy) (s : Net) : NEv → Net
  | .mgr e =>
      let m' := mstep pm s.mgr e
      let t' := maxTime pm s.time m'.emitted
      { s with mgr := m', time := t',
               node := fun i => ⟨advance (t' - s.time) (s.node i).tx,
                                 advance (t' - s.time) (s.node i).rx⟩ }
  | .hear j b =>
      -- the member rule of the specification (B2): a time at or below the
      -- one followed last gives nothing
      if (s.node j).rx.g.seen < timeOf pm b then
        { s with node := upd s.node j (step2 p (s.node j) (.beacon (timeOf pm b))),
                 fol := upd s.fol j (timeOf pm b :: s.fol j) }
      else s
  | .loc j e =>
      { s with node := upd s.node j (step2 p (s.node j) e.ev),
               fol := match e with
                 | .coldBoot => upd s.fol j []
                 | _ => s.fol }

def nrun (p : Policy) (pm : MPolicy) (s : Net) (evs : List NEv) : Net :=
  evs.foldl (nstep p pm) s

/-- HYPOTHESIS on the tag and the key, as a statement about the execution:
    every beacon a node verifies was emitted by the manager before. It
    stands for "nobody without the key makes a beacon whose 8-byte tag
    verifies" and for "no key holder but the manager makes beacons of this
    manager". Recorded beacons are allowed, at any later moment and any
    number of times. -/
def NoForgedBeacon (p : Policy) (pm : MPolicy) : Net → List NEv → Prop
  | _, [] => True
  | s, e :: es =>
      (match e with
        | .hear _ b => b ∈ s.mgr.emitted
        | _ => True) ∧ NoForgedBeacon p pm (nstep p pm s e) es

/-! ## Lemmas about one gate -/

theorem maxTime_ge (pm : MPolicy) : ∀ (l : List (Nat × Nat)) (init : Nat),
    init ≤ maxTime pm init l ∧ ∀ x ∈ l, timeOf pm x ≤ maxTime pm init l
  | [], init => ⟨Nat.le_refl _, fun _ h => by cases h⟩
  | b :: l, init => by
    have ih := maxTime_ge pm l (max init (timeOf pm b))
    simp only [maxTime, List.foldl_cons] at ih ⊢
    refine ⟨by omega, ?_⟩
    intro x hx
    rcases List.mem_cons.1 hx with hx | hx
    · subst hx; omega
    · exact ih.2 x hx

theorem inv_advance {B : Nat} {w : World} (h : Inv B w) (d : Nat) : Inv B (advance d w) :=
  ⟨fun x hx => by have := h.bounded x hx; show x.1.t ≤ w.now + d + B; omega,
   h.covered, h.snapOk, h.nodup⟩

/-- One gate, one event that is not a tick: the invariant of
    `SlotClock.lean` and "followed time at most true time" are kept, when a
    verified beacon is not above the true time. This is the step of
    `safe_slot_unique_checked`. -/
theorem world_step {p : Policy} (hp : p.Sound) (hb : p.beaconCheck = true) {w : World}
    (h : Inv p.window w) (hs : w.g.seen ≤ w.now) (e : Ev)
    (he : match e with
      | .beacon t => t ≤ w.now
      | _ => True) :
    Inv p.window (step p w e) ∧ (step p w e).g.seen ≤ (step p w e).now := by
  refine ⟨inv_step hp h e ?_, seen_le_now_step hs e he⟩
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

theorem step_now_local (p : Policy) (w : World) (e : LEv) : (step p w e.ev).now = w.now := by
  cases e <;> simp only [LEv.ev, step] <;> (try rfl) <;> (split <;> rfl)

theorem step_now_beacon (p : Policy) (w : World) (t : Nat) : (step p w (.beacon t)).now = w.now := by
  simp only [step]; split <;> rfl

theorem offerStep_seen (p : Policy) (g : Gate) (st : Stamp) (a : Nat) :
    (offerStep p g st a).seen = g.seen := by
  unfold offerStep; split <;> rfl

/-- A local event other than a cold boot does not change the time a gate
    followed last. -/
theorem step_seen_local (p : Policy) (w : World) (e : LEv)
    (hne : e = .coldBoot → False) : (step p w e.ev).g.seen = w.g.seen := by
  cases e with
  | setClock c => rfl
  | offer st a => exact offerStep_seen p w.g st a
  | sealOwn => exact offerStep_seen p w.g w.g.clock 0
  | capture => rfl
  | discard => rfl
  | resume => simp only [LEv.ev, step]; split <;> rfl
  | coldBoot => exact absurd rfl (fun h => hne h)
  | join => rfl

/-! ## The invariant of the network -/

/-- What holds for one gate. -/
structure GOk (p : Policy) (time : Nat) (w : World) : Prop where
  inv : Inv p.window w
  seenLe : w.g.seen ≤ w.now
  nowEq : w.now = time

structure NInv (p : Policy) (pm : MPolicy) (s : Net) : Prop where
  mgrInv : MInv s.mgr
  emittedLe : ∀ x ∈ s.mgr.emitted, timeOf pm x ≤ s.time
  tx : ∀ j, GOk p s.time (s.node j).tx
  rx : ∀ j, GOk p s.time (s.node j).rx
  folNodup : ∀ j, (s.fol j).Nodup
  folLe : ∀ j, ∀ x ∈ s.fol j, x ≤ (s.node j).rx.g.seen

theorem gok_step {p : Policy} (hp : p.Sound) (hb : p.beaconCheck = true) {time : Nat} {w : World}
    (h : GOk p time w) (e : Ev)
    (he : match e with
      | .beacon t => t ≤ time
      | _ => True)
    (hnow : (step p w e).now = w.now) : GOk p time (step p w e) := by
  have := world_step hp hb h.inv h.seenLe e (by
    cases e with
    | beacon t => rw [h.nowEq]; exact he
    | _ => trivial)
  exact ⟨this.1, this.2, by rw [hnow, h.nowEq]⟩

theorem ninv_init (p : Policy) (pm : MPolicy) : NInv p pm {} :=
  ⟨⟨(by intro x hx; cases hx), (by intro h; cases h), (by intro t h; cases h),
     (by intro t h; cases h), List.nodup_nil⟩,
   (by intro x hx; cases hx),
   fun _ => ⟨inv_init, Nat.le_refl _, rfl⟩, fun _ => ⟨inv_init, Nat.le_refl _, rfl⟩,
   fun _ => List.nodup_nil, fun _ x hx => by cases hx⟩

theorem ninv_step {p : Policy} (hp : p.Sound) (hb : p.beaconCheck = true) {pm : MPolicy}
    (hd : pm.durable = true) {s : Net} (h : NInv p pm s) (e : NEv)
    (he : match e with
      | .hear _ b => b ∈ s.mgr.emitted
      | _ => True) : NInv p pm (nstep p pm s e) := by
  cases e with
  | mgr me =>
    have hmx := maxTime_ge pm (mstep pm s.mgr me).emitted s.time
    have hadv : ∀ w : World, GOk p s.time w →
        GOk p (maxTime pm s.time (mstep pm s.mgr me).emitted)
          (advance (maxTime pm s.time (mstep pm s.mgr me).emitted - s.time) w) := by
      intro w hw
      refine ⟨inv_advance hw.inv _, ?_, ?_⟩
      · show w.g.seen ≤ w.now + _
        have := hw.seenLe; omega
      · show w.now + _ = _
        have := hw.nowEq; omega
    exact ⟨minv_step hd h.mgrInv me, hmx.2, fun j => hadv _ (h.tx j), fun j => hadv _ (h.rx j),
      h.folNodup, h.folLe⟩
  | hear j b =>
    simp only [nstep]
    split
    · rename_i hlt
      have hle : timeOf pm b ≤ s.time := h.emittedLe b he
      have htx : GOk p s.time (step p (s.node j).tx (.beacon (timeOf pm b))) :=
        gok_step hp hb (h.tx j) _ hle (step_now_beacon ..)
      have hrx : GOk p s.time (step p (s.node j).rx (.beacon (timeOf pm b))) :=
        gok_step hp hb (h.rx j) _ hle (step_now_beacon ..)
      have hseen : (step p (s.node j).rx (.beacon (timeOf pm b))).g.seen = timeOf pm b := by
        simp only [step, Nat.le_of_lt hlt, ↓reduceIte]
      refine ⟨h.mgrInv, h.emittedLe, ?_, ?_, ?_, ?_⟩
      · intro i
        simp only [upd]
        split
        · exact htx
        · exact h.tx i
      · intro i
        simp only [upd]
        split
        · exact hrx
        · exact h.rx i
      · intro i
        simp only [upd]
        split
        · refine List.nodup_cons.mpr ⟨?_, h.folNodup j⟩
          intro hm
          have := h.folLe j _ hm
          omega
        · exact h.folNodup i
      · intro i x hx
        simp only [upd] at hx ⊢
        split at hx
        · rename_i hij
          simp only [hij, ↓reduceIte]
          show x ≤ (step p (s.node j).rx (.beacon (timeOf pm b))).g.seen
          rw [hseen]
          rcases List.mem_cons.1 hx with hx | hx
          · omega
          · have := h.folLe j x hx; omega
        · rename_i hij
          simp only [hij, ↓reduceIte]
          exact h.folLe i x hx
    · exact h
  | loc j le =>
    have htx : GOk p s.time (step2 p (s.node j) le.ev).tx := by
      cases le with
      | offer st a => exact h.tx j
      | sealOwn => exact gok_step hp hb (h.tx j) .sealOwn trivial (step_now_local p _ .sealOwn)
      | setClock c => exact gok_step hp hb (h.tx j) _ trivial (step_now_local p _ (.setClock c))
      | capture => exact gok_step hp hb (h.tx j) _ trivial (step_now_local p _ .capture)
      | discard => exact gok_step hp hb (h.tx j) _ trivial (step_now_local p _ .discard)
      | resume => exact gok_step hp hb (h.tx j) _ trivial (step_now_local p _ .resume)
      | coldBoot => exact gok_step hp hb (h.tx j) _ trivial (step_now_local p _ .coldBoot)
      | join => exact gok_step hp hb (h.tx j) _ trivial (step_now_local p _ .join)
    have hrx : GOk p s.time (step2 p (s.node j) le.ev).rx := by
      cases le with
      | offer st a => exact gok_step hp hb (h.rx j) _ trivial (step_now_local p _ (.offer st a))
      | sealOwn => exact h.rx j
      | setClock c => exact gok_step hp hb (h.rx j) _ trivial (step_now_local p _ (.setClock c))
      | capture => exact gok_step hp hb (h.rx j) _ trivial (step_now_local p _ .capture)
      | discard => exact gok_step hp hb (h.rx j) _ trivial (step_now_local p _ .discard)
      | resume => exact gok_step hp hb (h.rx j) _ trivial (step_now_local p _ .resume)
      | coldBoot => exact gok_step hp hb (h.rx j) _ trivial (step_now_local p _ .coldBoot)
      | join => exact gok_step hp hb (h.rx j) _ trivial (step_now_local p _ .join)
    have hseen : (le = .coldBoot → False) →
        (step2 p (s.node j) le.ev).rx.g.seen = (s.node j).rx.g.seen := by
      intro hne
      cases le with
      | sealOwn => rfl
      | offer st a => exact step_seen_local p _ (.offer st a) hne
      | setClock c => exact step_seen_local p _ (.setClock c) hne
      | capture => exact step_seen_local p _ .capture hne
      | discard => exact step_seen_local p _ .discard hne
      | resume => exact step_seen_local p _ .resume hne
      | coldBoot => exact absurd rfl (fun hc => hne hc)
      | join => exact step_seen_local p _ .join hne
    refine ⟨h.mgrInv, h.emittedLe, ?_, ?_, ?_, ?_⟩
    · intro i
      simp only [nstep, upd]
      split
      · exact htx
      · exact h.tx i
    · intro i
      simp only [nstep, upd]
      split
      · exact hrx
      · exact h.rx i
    · intro i
      cases le with
      | coldBoot =>
        simp only [nstep, upd]
        split
        · exact List.nodup_nil
        · exact h.folNodup i
      | _ => exact h.folNodup i
    · intro i x hx
      by_cases hc : le = .coldBoot
      · subst hc
        simp only [nstep, upd] at hx ⊢
        split at hx
        · cases hx
        · rename_i hij
          simp only [hij, ↓reduceIte]
          exact h.folLe i x hx
      · have hfol : (nstep p pm s (.loc j le)).fol = s.fol := by
          cases le <;> first | rfl | exact absurd rfl hc
        rw [hfol] at hx
        simp only [nstep, upd]
        split
        · rename_i hij
          rw [hseen (fun h => hc h)]
          subst hij
          exact h.folLe _ x hx
        · exact h.folLe i x hx

theorem ninv_run {p : Policy} (hp : p.Sound) (hb : p.beaconCheck = true) {pm : MPolicy}
    (hd : pm.durable = true) (evs : List NEv) :
    ∀ s : Net, NInv p pm s → NoForgedBeacon p pm s evs → NInv p pm (nrun p pm s evs) := by
  induction evs with
  | nil => intro s h _; exact h
  | cons e es ih =>
    intro s h hnf
    exact ih _ (ninv_step hp hb hd h e hnf.1) hnf.2

/-- PROVEN (model). ONE EXECUTION of one manager node and any number of
    member nodes. Hypotheses, all explicit:

    * `hp`, `hb`: the four gate rules are on (high-water mark, join floor,
      seal lock, beacon check).
    * `hd`: the manager's flash write of a term is durable. An erased
      store is outside this theorem.
    * `hnf`: `NoForgedBeacon`, the assumption on the tag and the key.
    * Built into the event `join`: a completed join gives the node the true
      network time (see the header, point 2).

    Then, at the end of every such execution:

    1. the manager never opened one (term, superframe) twice,
    2. no node sealed two frames with one stamp (time, slot),
    3. no node accepted one (stamp, identifier) twice,
    4. no node followed one network time twice since its last cold boot.

    No hypothesis on any clock: every node's clock takes any value at any
    moment. `HonestBeacons` is not a hypothesis here. It is derived. -/
theorem safe_network_unique (p : Policy) (hp : p.Sound) (hb : p.beaconCheck = true)
    (pm : MPolicy) (hd : pm.durable = true) (evs : List NEv)
    (hnf : NoForgedBeacon p pm {} evs) :
    (nrun p pm {} evs).mgr.emitted.Nodup ∧
    ∀ j, ((nrun p pm {} evs).node j).tx.g.log.Nodup ∧
         ((nrun p pm {} evs).node j).rx.g.log.Nodup ∧
         ((nrun p pm {} evs).fol j).Nodup := by
  have h := ninv_run hp hb hd evs {} (ninv_init p pm) hnf
  exact ⟨h.mgrInv.nodup, fun j => ⟨(h.tx j).inv.nodup, (h.rx j).inv.nodup, h.folNodup j⟩⟩

/-- PROVEN (model), in the same execution. Every stamp a node sealed or
    accepted is at most `window` superframes above the highest network
    time the manager had opened by then. No node runs ahead of the manager
    by more than the window, whatever its clock says. -/
theorem safe_network_no_stamp_ahead (p : Policy) (hp : p.Sound) (hb : p.beaconCheck = true)
    (pm : MPolicy) (hd : pm.durable = true) (evs : List NEv)
    (hnf : NoForgedBeacon p pm {} evs) (j : Nat) :
    (∀ x ∈ ((nrun p pm {} evs).node j).tx.g.log, x.1.t ≤ (nrun p pm {} evs).time + p.window) ∧
    (∀ x ∈ ((nrun p pm {} evs).node j).rx.g.log, x.1.t ≤ (nrun p pm {} evs).time + p.window) := by
  have h := ninv_run hp hb hd evs {} (ninv_init p pm) hnf
  constructor
  · intro x hx
    have := (h.tx j).inv.bounded x hx
    rw [(h.tx j).nowEq] at this
    exact this
  · intro x hx
    have := (h.rx j).inv.bounded x hx
    rw [(h.rx j).nowEq] at this
    exact this

/-! ## Counterexamples: what each hypothesis carries -/

/-- COUNTEREXAMPLE without `NoForgedBeacon`. The manager is at time 4096
    (term 1, superframe 0). Node 1 verifies one beacon that carries time
    9000, which the manager never opened: a forged tag, or a key holder
    that is not the manager. The node seals stamp (9000, 1). After a cold
    boot it hears the same beacon and joins at the true time, so its floor
    is 4098, and the stamp (9000, 1) passes a second time. -/
theorem risk_forged_beacon_ahead_repeats_a_stamp :
    let pm : MPolicy := {}
    let evs : List NEv :=
      [.mgr (.reserve 0), .mgr .activate, .mgr .beacon, .hear 1 (1, 0), .loc 1 .join,
       .hear 1 (2, 808), .loc 1 (.setClock ⟨9000, 1⟩), .loc 1 .sealOwn,
       .loc 1 .coldBoot, .hear 1 (2, 808), .loc 1 .join, .loc 1 (.setClock ⟨9000, 1⟩),
       .loc 1 .sealOwn]
    ((nrun {} pm {} evs).node 1).tx.g.log = [(⟨9000, 1⟩, 0), (⟨9000, 1⟩, 0)] := by
  decide

/-- COUNTEREXAMPLE for point 1 of the header: two lineages of network time
    under one key. A node is in network A at time 20 and seals stamp
    (20, 3). It boots cold and joins network B, whose time is 5. When B
    reaches time 20 the node seals (20, 3) again. As numbers the stamp
    repeats. The two tag contexts differ in the owner (A's manager, B's
    manager), which the gate model does not carry. The true time of the
    gate is set back by hand here: no event of the model does that, and
    that is why the composition is stated for one manager. -/
theorem risk_two_lineages_same_numbers :
    let a := run {} {} ([.beacon 0, .join] ++ List.replicate 20 .tick ++
      [.beacon 20, .setClock ⟨20, 3⟩, .sealOwn])
    let b := run {} { a with now := 5 } ([.coldBoot, .beacon 5, .join] ++
      List.replicate 15 .tick ++ [.beacon 20, .setClock ⟨20, 3⟩, .sealOwn])
    b.g.log = [(⟨20, 3⟩, 0), (⟨20, 3⟩, 0)] := by
  decide

/-! ## Final join answers: accepted at most once -/

/-- The joiner's side of J1 to J5: the challenge generator of `Join.lean`
    and the pending challenge. `accepted`: ghost list of the challenges
    whose final answer was accepted. -/
structure Joiner where
  gen : Join.Gen := {}
  pending : Option (Nat × Nat) := none
  accepted : List (Nat × Nat) := []

inductive JEv
  /-- Flash write of the next boot number. -/
  | arm
  /-- A JOIN_REQUEST with the next challenge leaves. -/
  | request
  /-- A final answer whose tag verified with challenge `c` as extra input
      (`Seal.safe_final_answer_bound_to_challenge`: under "no tag
      collision" that is an answer sealed for `c`). Any `c`, any number of
      times: recorded answers included. -/
  | answer (c : Nat × Nat)
  /-- Restart or resume: RAM is lost. -/
  | restart

def jstep (nMax : Nat) (j : Joiner) : JEv → Joiner
  | .arm => { j with gen := Join.gstep nMax j.gen .arm }
  | .request =>
      let g' := Join.gstep nMax j.gen .draw
      -- the request leaves only when a challenge was drawn
      if g'.drawn.length = j.gen.drawn.length then j
      else { j with gen := g', pending := g'.drawn.head? }
  | .answer c =>
      if j.pending = some c then { j with pending := none, accepted := c :: j.accepted } else j
  | .restart => { j with gen := Join.gstep nMax j.gen .restart, pending := none }

structure JInv (j : Joiner) : Prop where
  gen : Join.GInv j.gen
  sub : ∀ c ∈ j.accepted, c ∈ j.gen.drawn
  pend : ∀ c, j.pending = some c → c ∈ j.gen.drawn ∧ c ∉ j.accepted
  nodup : j.accepted.Nodup

theorem gstep_drawn_mono (nMax : Nat) (g : Join.Gen) (e : Join.GEv) :
    ∀ c ∈ g.drawn, c ∈ (Join.gstep nMax g e).drawn := by
  intro c hc
  cases e with
  | arm => exact hc
  | restart => exact hc
  | draw =>
    simp only [Join.gstep]
    split
    · split
      · exact List.mem_cons_of_mem _ hc
      · exact hc
    · exact hc

theorem jinv_step (nMax : Nat) {j : Joiner} (h : JInv j) (e : JEv) : JInv (jstep nMax j e) := by
  cases e with
  | arm =>
    exact ⟨Join.ginv_step nMax h.gen .arm, fun c hc => gstep_drawn_mono nMax _ _ c (h.sub c hc),
      fun c hc => ⟨gstep_drawn_mono nMax _ _ c (h.pend c hc).1, (h.pend c hc).2⟩, h.nodup⟩
  | restart =>
    exact ⟨Join.ginv_step nMax h.gen .restart,
      fun c hc => gstep_drawn_mono nMax _ _ c (h.sub c hc), fun c hc => (by cases hc), h.nodup⟩
  | request =>
    simp only [jstep]
    split
    · exact h
    · rename_i hlen
      have hg := Join.ginv_step nMax h.gen .draw
      refine ⟨hg, fun c hc => gstep_drawn_mono nMax _ _ c (h.sub c hc), ?_, h.nodup⟩
      intro c hc
      simp only at hc
      -- the drawn list grew by one new head
      have hnew : ∃ x, (Join.gstep nMax j.gen .draw).drawn = x :: j.gen.drawn := by
        simp only [Join.gstep] at hlen ⊢
        split
        · split
          · exact ⟨_, rfl⟩
          · rename_i hb hn; simp [hb, hn] at hlen
        · rename_i hb; simp [hb] at hlen
      obtain ⟨x, hx⟩ := hnew
      rw [hx] at hc
      simp only [List.head?_cons, Option.some.injEq] at hc
      subst hc
      refine ⟨by rw [hx]; exact List.mem_cons_self .., ?_⟩
      intro hacc
      have hnd := hg.nodup
      rw [hx] at hnd
      exact (List.nodup_cons.mp hnd).1 (h.sub _ hacc)
  | answer c =>
    simp only [jstep]
    split
    · rename_i hp
      refine ⟨h.gen, ?_, fun c' hc' => (by cases hc'), List.nodup_cons.mpr ⟨(h.pend c hp).2, h.nodup⟩⟩
      intro c' hc'
      rcases List.mem_cons.1 hc' with hc' | hc'
      · rw [hc']; exact (h.pend c hp).1
      · exact h.sub c' hc'
    · exact h

/-- PROVEN (model). Hypothesis as in `Join.safe_challenge_never_repeats`:
    the write of the boot number is durable (it is part of the generator
    model). Over every order of requests, restarts and answers, recorded
    answers included, a node accepts at most one final answer per
    challenge, and never two for one challenge. Together with clause 3 of
    `safe_network_unique` this covers the frames that pass the gate and the
    final answers, which do not. The two are separate executions: this
    machine is not part of `Net`. -/
theorem safe_final_answer_accepted_once (nMax : Nat) (evs : List JEv) :
    (evs.foldl (jstep nMax) {}).accepted.Nodup := by
  have key : ∀ (es : List JEv) (j : Joiner), JInv j → JInv (es.foldl (jstep nMax) j) := by
    intro es
    induction es with
    | nil => intro j h; exact h
    | cons e es ih => intro j h; exact ih _ (jinv_step nMax h e)
  exact (key evs {}
    ⟨⟨(by intro x hx; cases hx), (by intro b hb; cases hb), List.nodup_nil⟩,
     (by intro c hc; cases hc), (by intro c hc; cases hc), List.nodup_nil⟩).nodup

end LoRaMesher.Security.Compose
