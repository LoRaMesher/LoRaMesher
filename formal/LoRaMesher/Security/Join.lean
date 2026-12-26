/-
  LoRaMesher.Security.Join
  DESIGN STUDY, not a mirror of firmware code on `release/3.0.0`.
  Freshness of the join. A node that booted cold has no state to tell a
  recorded beacon from a live one
  (`NetTime.risk_cold_member_follows_recorded_beacon`). The join handshake
  gives it one fresh fact: the joiner puts a challenge in its JOIN_REQUEST,
  and the tag of the JOIN_RESPONSE covers that challenge and the responder's
  slot clock. Until then its network time is tentative (the rule of
  RFC 9031 section 5.1, as quoted in the literature survey).

  Model. `issued` holds every (challenge, true time) of a request the joiner
  put on air. `answers` holds every (challenge, time) of a response that
  exists on air, at any moment, recorded ones included. A member answers
  only a request whose tag verified, so only a challenge that is on air,
  and it answers with the time of that moment. Nobody without the key can
  make another response (assumption on the tag, not modelled).
-/
namespace LoRaMesher.Security.Join

structure W where
  now : Nat := 0
  issued : List (Nat × Nat) := []
  answers : List (Nat × Nat) := []
  deriving Repr

inductive Ev
  /-- True network time advances. -/
  | tick
  /-- The joiner sends a JOIN_REQUEST with challenge `c`. -/
  | request (c : Nat)
  /-- A member answers a request with challenge `c` that it heard, live or
      replayed by anybody. -/
  | answer (c : Nat)
  deriving Repr

def step (w : W) : Ev → W
  | .tick => { w with now := w.now + 1 }
  | .request c => { w with issued := (c, w.now) :: w.issued }
  | .answer c =>
      if w.issued.any (fun x => x.1 == c) then { w with answers := (c, w.now) :: w.answers }
      else w

def run (w : W) (evs : List Ev) : W := evs.foldl step w

structure Inv (w : W) : Prop where
  issuedPast : ∀ x ∈ w.issued, x.2 ≤ w.now
  answered : ∀ a ∈ w.answers, ∃ x ∈ w.issued, x.1 = a.1 ∧ x.2 ≤ a.2 ∧ a.2 ≤ w.now

theorem inv_step {w : W} (h : Inv w) (e : Ev) : Inv (step w e) := by
  cases e with
  | tick =>
    refine ⟨?_, ?_⟩
    · intro x hx; have := h.issuedPast x hx; show x.2 ≤ w.now + 1; omega
    · intro a ha
      obtain ⟨x, hx, h1, h2, h3⟩ := h.answered a ha
      exact ⟨x, hx, h1, h2, by show a.2 ≤ w.now + 1; omega⟩
  | request c =>
    refine ⟨?_, ?_⟩
    · intro x hx
      simp only [step, List.mem_cons] at hx
      rcases hx with hx | hx
      · subst hx; exact Nat.le_refl _
      · exact h.issuedPast x hx
    · intro a ha
      obtain ⟨x, hx, h1, h2, h3⟩ := h.answered a ha
      exact ⟨x, List.mem_cons_of_mem _ hx, h1, h2, h3⟩
  | answer c =>
    simp only [step]
    split
    · rename_i hany
      refine ⟨h.issuedPast, ?_⟩
      intro a ha
      simp only [List.mem_cons] at ha
      rcases ha with ha | ha
      · subst ha
        simp only [List.any_eq_true, beq_iff_eq] at hany
        obtain ⟨x, hx, hxc⟩ := hany
        exact ⟨x, hx, hxc, h.issuedPast x hx, Nat.le_refl _⟩
      · exact h.answered a ha
    · exact h

theorem inv_run (evs : List Ev) : ∀ w, Inv w → Inv (run w evs) := by
  induction evs with
  | nil => intro w h; exact h
  | cons e es ih => intro w h; exact ih _ (inv_step h e)

/-- PROVEN (model). Hypothesis: the challenge `c` was never put on air before
    time `t0` (it is fresh). Then every response that carries `c`, at any
    later moment and from anybody, was made at time `t0` or later. So a
    joiner that accepts a response for its fresh challenge learns a network
    time that is not older than its own request. A recorded response of an
    earlier join carries another challenge and is refused by the tag
    (`Aad.safe_domain_separation`, the challenge is part of the frame). -/
theorem safe_join_answer_fresh (evs : List Ev) (c t0 : Nat)
    (hfresh : ∀ x ∈ (run {} evs).issued, x.1 = c → t0 ≤ x.2) :
    ∀ a ∈ (run {} evs).answers, a.1 = c → t0 ≤ a.2 := by
  intro a ha hc
  have hinv := inv_run evs {} ⟨(by intro x hx; cases hx), (by intro a ha; cases ha)⟩
  obtain ⟨x, hx, h1, h2, _⟩ := hinv.answered a ha
  have := hfresh x hx (by rw [h1, hc])
  omega

/-- COUNTEREXAMPLE. A challenge that repeats (a constant, a counter that
    restarts, a weak random source) lets a response recorded at time 0 pass
    for the request made at time 3. The same holds for a join without any
    challenge, which is the join of the firmware today. -/
theorem risk_join_challenge_repeats :
    (run {} [.request 7, .answer 7, .tick, .tick, .tick, .request 7]).now = 3 ∧
    (7, 0) ∈ (run {} [.request 7, .answer 7, .tick, .tick, .tick, .request 7]).answers := by
  decide

/-! ## Where a fresh challenge comes from, without a random source

The challenge has to be new for this node under this key. It does not have
to be secret or unpredictable: nobody without the key can put a request
with a guessed challenge on air, and a response exists only for a challenge
that was on air. So a counter is enough, if it survives every restart. The
challenge is `(boot, n)`: `boot` is a number written to flash before the
first join of each boot or resume, `n` counts the requests since then. -/

/-- `persisted`: flash. `boot`, `n`: RAM. `drawn`: ghost list of every
    challenge put on air. `nMax`: requests per boot number (256 for 8 bits). -/
structure Gen where
  persisted : Nat := 0
  boot : Option Nat := none
  n : Nat := 0
  drawn : List (Nat × Nat) := []
  deriving Repr

inductive GEv
  /-- Flash write of the next boot number, then use it. -/
  | arm
  /-- Draw one challenge. Refused when not armed or when `n` is used up. -/
  | draw
  /-- Any restart or resume: RAM is lost. -/
  | restart
  deriving Repr

def gstep (nMax : Nat) (g : Gen) : GEv → Gen
  | .arm => { g with persisted := g.persisted + 1, boot := some (g.persisted + 1), n := 0 }
  | .draw =>
      (match g.boot with
       | some b => if g.n < nMax then { g with n := g.n + 1, drawn := (b, g.n) :: g.drawn } else g
       | none => g)
  | .restart => { g with boot := none, n := 0 }

structure GInv (g : Gen) : Prop where
  below : ∀ x ∈ g.drawn, x.1 ≤ g.persisted
  cur : ∀ b, g.boot = some b → b = g.persisted ∧ ∀ x ∈ g.drawn, x.1 = b → x.2 < g.n
  nodup : g.drawn.Nodup

theorem ginv_step (nMax : Nat) {g : Gen} (h : GInv g) (e : GEv) : GInv (gstep nMax g e) := by
  cases e with
  | arm =>
    refine ⟨?_, ?_, h.nodup⟩
    · intro x hx; have := h.below x hx; show x.1 ≤ g.persisted + 1; omega
    · intro b hb
      simp only [gstep, Option.some.injEq] at hb
      subst hb
      refine ⟨rfl, ?_⟩
      intro x hx he
      have := h.below x hx
      omega
  | draw =>
    simp only [gstep]
    split
    · rename_i b hb
      split
      · obtain ⟨hbp, hlt⟩ := h.cur b hb
        refine ⟨?_, ?_, ?_⟩
        · intro x hx
          simp only [List.mem_cons] at hx
          rcases hx with hx | hx
          · subst hx; show b ≤ g.persisted; omega
          · exact h.below x hx
        · intro b' hb'
          have : b' = b := by rw [hb] at hb'; exact (Option.some.inj hb').symm
          subst this
          refine ⟨hbp, ?_⟩
          intro x hx he
          simp only [List.mem_cons] at hx
          rcases hx with hx | hx
          · subst hx; show g.n < g.n + 1; omega
          · have := hlt x hx he; show x.2 < g.n + 1; omega
        · refine List.nodup_cons.mpr ⟨?_, h.nodup⟩
          intro hm
          have := hlt _ hm rfl
          exact absurd this (Nat.lt_irrefl _)
      · exact h
    · exact h
  | restart =>
    refine ⟨h.below, ?_, h.nodup⟩
    intro b hb; cases hb

/-- PROVEN (model). Hypothesis: the flash write is durable. Over every list
    of events (a restart between the write and the first request, a restart
    at any other point) one node never draws the same challenge twice. No
    random source is used. This is the freshness hypothesis of
    `safe_join_answer_fresh`. -/
theorem safe_challenge_never_repeats (nMax : Nat) (evs : List GEv) :
    (evs.foldl (gstep nMax) {}).drawn.Nodup := by
  have key : ∀ (es : List GEv) (g : Gen), GInv g → GInv (es.foldl (gstep nMax) g) := by
    intro es
    induction es with
    | nil => intro g h; exact h
    | cons e es ih => intro g h; exact ih _ (ginv_step nMax h e)
  exact (key evs {} ⟨(by intro x hx; cases hx), (by intro b hb; cases hb), List.nodup_nil⟩).nodup

/-- COUNTEREXAMPLE. A request counter kept in RAM alone repeats after a
    restart. Modelled as drawing without a new flash write: the node arms
    once and the boot number is put back by hand after the restart. -/
theorem risk_challenge_counter_in_ram :
    let g1 := [GEv.arm, .draw].foldl (gstep 256) {}
    let g2 : Gen := { g1 with n := 0 }
    (gstep 256 g2 .draw).drawn = [(1, 0), (1, 0)] := by decide

end LoRaMesher.Security.Join
