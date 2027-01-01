/-
  LoRaMesher.Security.NetTime
  DESIGN STUDY, not a mirror of firmware code on `release/3.0.0`.
  The network time of the slot-clock design: what the sync beacon carries
  and how it never goes back.

  FACT ABOUT THE FIRMWARE (read in `superframe_service.cpp:190,244` and
  `sync_beacon_header.cpp`): release/3.0.0 has no network-wide superframe
  counter. `superframes_completed_` is a local count that restarts at 0 and
  is not in the beacon. The slot-clock design therefore needs a new beacon
  field.

  Network time is the pair (term, sf). The manager adds one to `sf` at each
  superframe. A node that becomes manager, by creating a network, by an
  election, after any restart, or when `sf` is used up, starts a new term
  above every term it has reserved before and above the term of the network
  it takes over, and writes that term to flash before its first beacon.
-/
namespace LoRaMesher.Security.NetTime

/-! ## The manager: which times one node puts into beacons -/

/-- `sfMax`: number of superframes per term (4096 for a 12-bit field).
    `termMax`: the last term (2^20 - 1 for a 20-bit field). -/
structure MPolicy where
  durable : Bool := true
  sfMax : Nat := 4096
  termMax : Nat := 1048575
  deriving DecidableEq, Repr

/-- `persisted`: flash, highest term this node reserved. `pending`, `term`,
    `sf`, `active`: RAM. `emitted`: ghost list of (term, sf) of every beacon
    this node originated as manager. `writes`: ghost count of flash writes. -/
structure Mgr where
  persisted : Nat := 0
  pending : Option Nat := none
  term : Nat := 0
  sf : Nat := 0
  active : Bool := false
  emitted : List (Nat × Nat) := []
  writes : Nat := 0
  deriving Repr

inductive MEv
  /-- Flash write of a new term above `persisted` and above `netTerm`, the
      term of the network that is taken over (0 when a network is created). -/
  | reserve (netTerm : Nat)
  /-- Start to act as manager under the reserved term. -/
  | activate
  /-- Originate one beacon. Refused when the term is used up. -/
  | beacon
  /-- Lose the manager role (another node won, or the node left). -/
  | demote
  /-- Any restart: RAM is lost. -/
  | crash
  deriving Repr

def mstep (p : MPolicy) (m : Mgr) : MEv → Mgr
  | .reserve netTerm =>
      if max m.persisted netTerm + 1 ≤ p.termMax then
        { m with persisted := max m.persisted netTerm + 1,
                 pending := some (max m.persisted netTerm + 1), writes := m.writes + 1 }
      else m
  | .activate =>
      (match m.pending with
       | some t => { m with term := t, sf := 0, active := true, pending := none }
       | none => m)
  | .beacon =>
      if m.active = true ∧ m.sf < p.sfMax then
        { m with sf := m.sf + 1, emitted := (m.term, m.sf) :: m.emitted }
      else m
  | .demote => { m with active := false }
  | .crash =>
      { m with active := false, pending := none, term := 0, sf := 0,
               persisted := if p.durable then m.persisted else 0 }

def mrun (p : MPolicy) (m : Mgr) (evs : List MEv) : Mgr := evs.foldl (mstep p) m

structure MInv (m : Mgr) : Prop where
  belowPersisted : ∀ x ∈ m.emitted, x.1 ≤ m.persisted
  activeOk : m.active = true →
      m.term ≤ m.persisted ∧ ∀ x ∈ m.emitted, x.1 < m.term ∨ (x.1 = m.term ∧ x.2 < m.sf)
  pendingOk : ∀ t, m.pending = some t → t = m.persisted ∧ ∀ x ∈ m.emitted, x.1 < t
  pendingAbove : ∀ t, m.pending = some t → m.active = true → m.term < t
  nodup : m.emitted.Nodup

theorem minv_step {p : MPolicy} (hd : p.durable = true) {m : Mgr} (h : MInv m) (e : MEv) :
    MInv (mstep p m e) := by
  cases e with
  | reserve netTerm =>
    simp only [mstep]
    split
    case isFalse => exact h
    refine ⟨?_, ?_, ?_, ?_, h.nodup⟩
    · intro x hx
      have := h.belowPersisted x hx
      show x.1 ≤ max m.persisted netTerm + 1
      omega
    · intro ha
      have := h.activeOk ha
      exact ⟨by show m.term ≤ max m.persisted netTerm + 1; omega, this.2⟩
    · intro t ht
      simp only [Option.some.injEq] at ht
      subst ht
      refine ⟨rfl, ?_⟩
      intro x hx
      have := h.belowPersisted x hx
      omega
    · intro t ht ha
      simp only [Option.some.injEq] at ht
      subst ht
      have := (h.activeOk ha).1
      show m.term < max m.persisted netTerm + 1
      omega
  | activate =>
    simp only [mstep]
    split
    · rename_i t hp
      obtain ⟨ht, hall⟩ := h.pendingOk t hp
      refine ⟨h.belowPersisted, ?_, ?_, ?_, h.nodup⟩
      · intro _
        exact ⟨by show t ≤ m.persisted; omega, fun x hx => Or.inl (hall x hx)⟩
      · intro t' ht'; cases ht'
      · intro t' ht'; cases ht'
    · exact h
  | beacon =>
    simp only [mstep]
    split
    · rename_i hc
      obtain ⟨ha, _⟩ := hc
      obtain ⟨hle, hall⟩ := h.activeOk ha
      refine ⟨?_, ?_, ?_, ?_, ?_⟩
      · intro x hx
        simp only [List.mem_cons] at hx
        rcases hx with hx | hx
        · subst hx; exact hle
        · exact h.belowPersisted x hx
      · intro _
        refine ⟨hle, ?_⟩
        intro x hx
        simp only [List.mem_cons] at hx
        rcases hx with hx | hx
        · subst hx; right; exact ⟨rfl, by show m.sf < m.sf + 1; omega⟩
        · rcases hall x hx with hl | ⟨he, hl⟩
          · left; exact hl
          · right; exact ⟨he, by show x.2 < m.sf + 1; omega⟩
      · intro t ht
        obtain ⟨h1, h2⟩ := h.pendingOk t ht
        refine ⟨h1, ?_⟩
        intro x hx
        simp only [List.mem_cons] at hx
        rcases hx with hx | hx
        · subst hx; exact h.pendingAbove t ht ha
        · exact h2 x hx
      · intro t ht _
        exact h.pendingAbove t ht ha
      · refine List.nodup_cons.mpr ⟨?_, h.nodup⟩
        intro hm
        rcases hall _ hm with hl | ⟨_, hl⟩
        · exact absurd hl (Nat.lt_irrefl _)
        · exact absurd hl (Nat.lt_irrefl _)
    · exact h
  | demote =>
    refine ⟨h.belowPersisted, ?_, h.pendingOk, ?_, h.nodup⟩
    · intro ha; cases ha
    · intro t _ ha; cases ha
  | crash =>
    refine ⟨?_, ?_, ?_, ?_, h.nodup⟩
    · intro x hx
      have := h.belowPersisted x hx
      simp only [mstep, hd, ↓reduceIte]
      exact this
    · intro ha; cases ha
    · intro t ht; cases ht
    · intro t ht; cases ht

/-- PROVEN (model). Hypothesis: the term write is durable. Over every list
    of events (a crash between the write and the first beacon, a crash at
    any other point, losing and regaining the role, a used-up term) one
    node never originates two beacons with the same (term, sf). Together
    with the manager address in the tag input (`Aad.lean`) no two beacons of
    a network key share (manager, term, sf). -/
theorem minv_run (p : MPolicy) (hd : p.durable = true) (evs : List MEv) :
    MInv (mrun p {} evs) := by
  have key : ∀ (es : List MEv) (m : Mgr), MInv m → MInv (mrun p m es) := by
    intro es
    induction es with
    | nil => intro m h; exact h
    | cons e es ih => intro m h; exact ih _ (minv_step hd h e)
  exact key evs {}
    ⟨(by intro x hx; cases hx), (by intro h; cases h), (by intro t h; cases h),
     (by intro t h; cases h), List.nodup_nil⟩

theorem safe_manager_time_unique (p : MPolicy) (hd : p.durable = true) (evs : List MEv) :
    (mrun p {} evs).emitted.Nodup := (minv_run p hd evs).nodup

theorem persisted_capped (p : MPolicy) (evs : List MEv) :
    (mrun p {} evs).persisted ≤ p.termMax := by
  have key : ∀ (es : List MEv) (m : Mgr), m.persisted ≤ p.termMax →
      (mrun p m es).persisted ≤ p.termMax := by
    intro es
    induction es with
    | nil => intro m h; exact h
    | cons e es ih =>
      intro m h
      apply ih
      cases e with
      | reserve netTerm =>
        simp only [mstep]
        split
        · rename_i hc; exact hc
        · exact h
      | activate =>
        simp only [mstep]
        split <;> exact h
      | beacon =>
        simp only [mstep]
        split <;> exact h
      | demote => exact h
      | crash =>
        simp only [mstep]
        split
        · exact h
        · exact Nat.zero_le _
  exact key evs {} (Nat.zero_le _)

/-- PROVEN (model). The end of the term space. A node never originates a
    beacon with a term above `termMax`, and the term never wraps: when the
    next term would pass the last one, the reservation is refused and the
    node cannot become manager. Hypothesis: the flash write is durable.
    The network then needs a new key. -/
theorem safe_term_space_never_wraps (p : MPolicy) (hd : p.durable = true) (evs : List MEv) :
    ∀ x ∈ (mrun p {} evs).emitted, x.1 ≤ p.termMax := by
  intro x hx
  have h1 := (minv_run p hd evs).belowPersisted x hx
  have h2 := persisted_capped p evs
  omega

/-- PROVEN (model). At the last term a reservation changes nothing: no
    write, no pending term, so `activate` and `beacon` do nothing new. -/
theorem safe_exhausted_node_refuses_role (p : MPolicy) (m : Mgr) (netTerm : Nat)
    (h : p.termMax ≤ max m.persisted netTerm) : mstep p m (.reserve netTerm) = m := by
  have hn : ¬ (max m.persisted netTerm + 1 ≤ p.termMax) := by omega
  simp [mstep, hn]

/-- PROVEN (model). The term a node reserves when it takes a network over is
    above the term of that network, so members see the time rise. -/
theorem safe_new_term_above_network (p : MPolicy) (m : Mgr) (netTerm : Nat)
    (hroom : max m.persisted netTerm + 1 ≤ p.termMax) :
    ∃ t, (mstep p m (.reserve netTerm)).pending = some t ∧ netTerm < t ∧ m.persisted < t := by
  refine ⟨max m.persisted netTerm + 1, ?_, by omega, by omega⟩
  simp only [mstep, hroom, ↓reduceIte]

/-- COUNTEREXAMPLE. A manager that keeps its term in RAM repeats
    (term, sf) after a restart. A recorded beacon of the first life is then
    valid again in the second. -/
theorem risk_manager_term_in_ram :
    (mrun { durable := false } {}
      [.reserve 0, .activate, .beacon, .crash, .reserve 0, .activate, .beacon]).emitted
      = [(1, 0), (1, 0)] := by decide

/-- COMPUTED (model). Flash writes: one per time the node becomes manager,
    none per beacon. Here 2 terms and 5 beacons cost 2 writes. -/
theorem cost_manager_flash_writes :
    (mrun {} {} [.reserve 0, .activate, .beacon, .beacon, .beacon, .crash, .reserve 0,
      .activate, .beacon, .beacon]).writes = 2 := by decide

/-! ## The member: which beacon times it follows -/

/-! Time is one number that respects the order (term first). -/

/-- `seen`: the highest network time of an accepted beacon. RAM, and 4 bytes
    in the RTC snapshot. `none` after a cold boot. -/
structure Member where
  seen : Option Nat := none
  deriving Repr, DecidableEq

/-- A beacon whose tag verified is followed when its time is not below the
    highest time seen. Equal is allowed: relays forward the beacon of the
    same superframe. -/
def follows (m : Member) (t : Nat) : Bool :=
  match m.seen with
  | none => true
  | some s => decide (s ≤ t)

def onBeacon (m : Member) (t : Nat) : Member := if follows m t then { seen := some t } else m

def hearAll (m : Member) (ts : List Nat) : Member := ts.foldl onBeacon m

/-- PROVEN (model). The time of a member never goes back, whatever beacons
    arrive (genuine, recorded, in any order). -/
theorem safe_time_never_back (ts : List Nat) :
    ∀ (m : Member) (s : Nat), m.seen = some s →
      ∃ s', (hearAll m ts).seen = some s' ∧ s ≤ s' := by
  induction ts with
  | nil => intro m s hs; exact ⟨s, hs, Nat.le_refl _⟩
  | cons t r ih =>
    intro m s hs
    by_cases hf : follows m t = true
    · have hle : s ≤ t := by simpa [follows, hs] using hf
      obtain ⟨s', h1, h2⟩ := ih { seen := some t } t rfl
      refine ⟨s', ?_, by omega⟩
      show (hearAll (onBeacon m t) r).seen = some s'
      simp only [onBeacon, hf, ↓reduceIte]
      exact h1
    · obtain ⟨s', h1, h2⟩ := ih m s hs
      refine ⟨s', ?_, h2⟩
      show (hearAll (onBeacon m t) r).seen = some s'
      simp only [onBeacon, hf]
      exact h1

/-- PROVEN (model). Hypothesis: every beacon with a valid tag carries a time
    at or below the true network time `now` (only a key holder can make a
    tag, and the manager has not sent a later time yet). Then a member is
    never ahead of the network. -/
theorem safe_time_not_ahead (now : Nat) (ts : List Nat) (hts : ∀ t ∈ ts, t ≤ now) :
    ∀ (m : Member), (∀ s, m.seen = some s → s ≤ now) →
      ∀ s, (hearAll m ts).seen = some s → s ≤ now := by
  induction ts with
  | nil => intro m hm s hs; exact hm s hs
  | cons t r ih =>
    intro m hm
    apply ih (fun x hx => hts x (List.mem_cons_of_mem _ hx))
    intro s hs
    unfold onBeacon at hs
    split at hs
    · simp only [Option.some.injEq] at hs
      subst hs
      exact hts _ List.mem_cons_self
    · exact hm s hs

/-- PROVEN (model). Resynchronisation of a leaf. The leaf last followed time
    `t0`, then slept. Meanwhile any beacons with times at or below `now`
    reach it (recorded ones included). The first genuine beacon of the
    current time `now` is followed, and the leaf then holds exactly `now`.
    Hypotheses: `t0 ≤ now` and every beacon heard has a time at or below
    `now`. Holds for every sleep length. -/
theorem safe_leaf_resync (t0 now : Nat) (recorded : List Nat)
    (h0 : t0 ≤ now) (hrec : ∀ t ∈ recorded, t ≤ now) :
    (onBeacon (hearAll { seen := some t0 } recorded) now).seen = some now := by
  have hb := safe_time_not_ahead now recorded hrec { seen := some t0 }
    (by intro s hs; simp only [Option.some.injEq] at hs; omega)
  unfold onBeacon
  have hf : follows (hearAll { seen := some t0 } recorded) now = true := by
    unfold follows
    cases hs : (hearAll { seen := some t0 } recorded).seen with
    | none => rfl
    | some s => simpa using hb s hs
  simp [hf]

/-- PROVEN (model). A beacon older than what the member has seen is refused. -/
theorem safe_stale_beacon_refused (s t : Nat) (h : t < s) :
    onBeacon { seen := some s } t = { seen := some s } := by
  unfold onBeacon follows
  have : ¬ s ≤ t := by omega
  simp [this]

/-- COUNTEREXAMPLE. A member that booted cold follows a recorded beacon of
    any age. This is why a cold node must pass the join floor of
    `SlotClock.lean` before it trusts its clock. -/
theorem risk_cold_member_follows_recorded_beacon :
    (onBeacon {} 3).seen = some 3 := by decide

/-- COUNTEREXAMPLE (liveness cost of the rule). A member that remembers time
    900 does not follow a network that restarted at time 20. The new
    manager must start above: this is what the term rule of the manager is
    for (`safe_new_term_above_network`). -/
theorem tradeoff_member_refuses_lower_network :
    (onBeacon { seen := some 900 } 20).seen = some 900 := by decide

/-! ## The member with a bounded jump and the two-beacon rule

Network time is now ONE number `T = term * 4096 + sf`. The manager adds one
per superframe. A node that becomes manager jumps to the next multiple of
4096 above everything it reserved or saw, so "a new term" is a jump of `T`
and "the superframe counter is used up" is just `T + 1`. -/

/-- A synchronised member. `owner`: the manager that started the current
    term. `seen`: time of the last beacon followed. `expect`: the member's
    own clock (at or above `seen`). `cand`: a beacon that announced another
    owner or a jump, waiting for a second one. -/
structure Member2 where
  owner : Nat
  seen : Nat
  expect : Nat
  cand : Option (Nat × Nat) := none
  deriving DecidableEq, Repr

inductive Verdict
  /-- Same owner, time within one superframe of the own clock: followed. -/
  | follow
  /-- Another owner or a jump, within the bound: remembered, no effect. -/
  | hold
  /-- The second beacon of a remembered change: the change takes effect. -/
  | confirm
  /-- Beyond the bound: the node treats itself as cold and joins again. -/
  | challenge
  /-- Older than what was followed, or another owner that is not ahead. -/
  | refuse
  deriving DecidableEq, Repr

/-- Largest jump a member follows without a join challenge: 16 terms. -/
def jumpMax : Nat := 16 * 4096

def verdict (m : Member2) (bOwner t : Nat) : Verdict :=
  if t < m.seen then .refuse
  else if bOwner = m.owner ∧ t ≤ m.expect + 1 then .follow
  else if t ≤ m.expect + 1 then .refuse
  else if m.expect + 1 + jumpMax < t then .challenge
  else if m.cand = some (bOwner, t - 1) then .confirm
  else .hold

def onBeacon2 (m : Member2) (bOwner t : Nat) : Member2 :=
  if t < m.seen then m
  else if bOwner = m.owner ∧ t ≤ m.expect + 1 then { m with seen := t, expect := t }
  else if t ≤ m.expect + 1 then m
  else if m.expect + 1 + jumpMax < t then m
  else if m.cand = some (bOwner, t - 1) then
    { owner := bOwner, seen := t, expect := t, cand := none }
  else { m with cand := some (bOwner, t) }

/-- PROVEN (model). One beacon cannot change the term, the owner or the
    clock of a member that holds no candidate, unless it is the ordinary
    next beacon of the current owner. A takeover or a jump needs two
    verifying beacons in two consecutive superframes. -/
theorem safe_one_beacon_changes_nothing (m : Member2) (bOwner t : Nat) (hc : m.cand = none)
    (h : bOwner ≠ m.owner ∨ m.expect + 1 < t) :
    (onBeacon2 m bOwner t).owner = m.owner ∧ (onBeacon2 m bOwner t).seen = m.seen ∧
      (onBeacon2 m bOwner t).expect = m.expect := by
  unfold onBeacon2
  repeat' split
  all_goals first
    | exact ⟨rfl, rfl, rfl⟩
    | (rename_i h2; rcases h with h | h
       · exact absurd h2.1 h
       · omega)
    | (rename_i h5; rw [hc] at h5; cases h5)

/-- PROVEN (model). A member's followed time never goes back. -/
theorem safe_time_never_back2 (m : Member2) (bOwner t : Nat) :
    m.seen ≤ (onBeacon2 m bOwner t).seen := by
  unfold onBeacon2
  repeat' split
  all_goals first
    | exact Nat.le_refl _
    | (show m.seen ≤ t; omega)

/-- PROVEN (model). The forward jump is bounded. Whatever beacon arrives,
    the member's followed time afterwards is at most its own clock plus one
    superframe plus `jumpMax` (16 terms). A forged beacon pair that passes
    the tag by luck cannot burn the term space. Hypothesis: the member's
    clock is at or above its followed time. -/
theorem safe_jump_bounded (m : Member2) (bOwner t : Nat) (hm : m.seen ≤ m.expect) :
    (onBeacon2 m bOwner t).seen ≤ m.expect + 1 + jumpMax := by
  unfold onBeacon2
  repeat' split
  all_goals first
    | (show m.seen ≤ m.expect + 1 + jumpMax; omega)
    | (show t ≤ m.expect + 1 + jumpMax; omega)

/-- PROVEN (model). The ordinary beacon of the current owner is followed at
    once: no delay in normal operation, and none when the superframe
    counter of a term is used up (that is `expect + 1`). -/
theorem safe_ordinary_beacon_followed (m : Member2) (t : Nat)
    (h1 : m.seen ≤ t) (h2 : t ≤ m.expect + 1) : (onBeacon2 m m.owner t).seen = t := by
  have hn : ¬ t < m.seen := by omega
  simp [onBeacon2, hn, h2]

/-- COMPUTED (model). An election seen by a member at time 5000 under owner
    1: the new manager 2 starts term 2 (time 8192). The first beacon is
    held, the second takes effect. The price of the rule is one superframe
    at every change of manager. -/
theorem tradeoff_term_change_takes_two_beacons :
    let m : Member2 := { owner := 1, seen := 5000, expect := 5000 }
    (onBeacon2 m 2 8192).owner = 1 ∧
    (onBeacon2 (onBeacon2 m 2 8192) 2 8193) = { owner := 2, seen := 8193, expect := 8193 } := by
  decide

/-- COMPUTED (model). A beacon more than 16 terms ahead is not followed by
    a synchronised member, with or without a second one. The node must
    prove the time with a join challenge. -/
theorem safe_far_jump_needs_challenge :
    let m : Member2 := { owner := 1, seen := 5000, expect := 5000 }
    verdict m 2 4000000 = .challenge ∧ verdict m 2 8192 = .hold ∧ verdict m 1 5001 = .follow ∧
    onBeacon2 (onBeacon2 m 2 4000000) 2 4000001 = m := by decide

/-- COUNTEREXAMPLE. The round 1 rule (follow any verifying beacon that is
    not older) lets one beacon move a member to any time. With a 4-byte
    tag one lucky forgery would end the life of the key. -/
theorem risk_one_beacon_rule_burns_term_space :
    (onBeacon { seen := some 5000 } 4294967295).seen = some 4294967295 := by decide

end LoRaMesher.Security.NetTime
