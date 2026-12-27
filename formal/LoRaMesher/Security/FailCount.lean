/-
  LoRaMesher.Security.FailCount
  DESIGN STUDY. The count of failed tag checks under one key. A 4-byte tag
  is acceptable only when the number of failed checks is bounded or at
  least known (NIST SP 800-38B appendix A, as quoted in
  round2-literature.md). The node counts every failed check, keeps the
  count in RAM and in the resume snapshot, and writes it to flash each
  time it passes a multiple of 1024. There is no lockout: the count raises
  events and never stops reception.
-/
namespace LoRaMesher.Security.FailCount

/-- `count`: RAM, carried through deep sleep by the snapshot. `stored`:
    flash. `total`: ghost, the true number of failed checks. `boots`: ghost,
    the number of cold boots. `writes`: ghost. -/
structure St where
  count : Nat := 0
  stored : Nat := 0
  total : Nat := 0
  boots : Nat := 0
  writes : Nat := 0
  deriving Repr

inductive Ev
  /-- One tag check failed. -/
  | fail
  /-- Deep sleep and resume with the snapshot: the count is carried. The
      seal lock keeps the radio from checking anything in between. -/
  | sleepResume
  /-- Cold boot or refused snapshot: RAM and RTC memory are lost. -/
  | coldBoot
  deriving Repr

def step (s : St) : Ev → St
  | .fail =>
      if (s.count + 1) % 1024 = 0 then
        { s with count := s.count + 1, stored := s.count + 1, total := s.total + 1,
                 writes := s.writes + 1 }
      else { s with count := s.count + 1, total := s.total + 1 }
  | .sleepResume => s
  | .coldBoot => { s with count := s.stored, boots := s.boots + 1 }

def run (s : St) (evs : List Ev) : St := evs.foldl step s

structure Inv (s : St) : Prop where
  storedLe : s.stored ≤ s.count
  near : s.count < s.stored + 1024
  aligned : s.stored % 1024 = 0
  never_over : s.count ≤ s.total
  loss : s.total ≤ s.count + 1023 * s.boots

theorem inv_step {s : St} (h : Inv s) (e : Ev) : Inv (step s e) := by
  obtain ⟨h1, h2, h3, h4, h5⟩ := h
  cases e with
  | fail =>
    simp only [step]
    split
    · rename_i hm
      exact ⟨Nat.le_refl _, by show s.count + 1 < s.count + 1 + 1024; omega, hm,
        by show s.count + 1 ≤ s.total + 1; omega,
        by show s.total + 1 ≤ s.count + 1 + 1023 * s.boots; omega⟩
    · rename_i hm
      exact ⟨by show s.stored ≤ s.count + 1; omega,
        by show s.count + 1 < s.stored + 1024; omega, h3,
        by show s.count + 1 ≤ s.total + 1; omega,
        by show s.total + 1 ≤ s.count + 1 + 1023 * s.boots; omega⟩
  | sleepResume => exact ⟨h1, h2, h3, h4, h5⟩
  | coldBoot =>
    exact ⟨Nat.le_refl _, by show s.stored < s.stored + 1024; omega, h3,
      by show s.stored ≤ s.total; omega,
      by show s.total ≤ s.stored + 1023 * (s.boots + 1); omega⟩

theorem inv_run (evs : List Ev) : Inv (run {} evs) := by
  have key : ∀ (es : List Ev) (s : St), Inv s → Inv (run s es) := by
    intro es
    induction es with
    | nil => intro s h; exact h
    | cons e es ih => intro s h; exact ih _ (inv_step h e)
  exact key evs {} ⟨Nat.le_refl _, by decide, by decide, Nat.le_refl _, Nat.le_refl _⟩

/-- PROVEN (model). The count never reports more failures than happened. -/
theorem safe_failcount_never_over (evs : List Ev) :
    (run {} evs).count ≤ (run {} evs).total := (inv_run evs).never_over

/-- PROVEN (model). The count misses at most 1023 failures for each cold
    boot, over every list of events. Without a cold boot it is exact, across
    any number of deep sleeps. Hypothesis: the flash write is durable. -/
theorem safe_failcount_loss_bounded (evs : List Ev) :
    (run {} evs).total ≤ (run {} evs).count + 1023 * (run {} evs).boots := (inv_run evs).loss

/-- COUNTEREXAMPLE. A count kept only in RAM and in the snapshot is lost at
    a cold boot: here 3 failures, a cold boot, and the count is 0. This is
    why the count is also written to flash at every multiple of 1024. -/
theorem risk_failcount_lost_at_cold_boot :
    (run {} [.fail, .fail, .fail, .coldBoot]).count = 0 ∧
    (run {} [.fail, .fail, .fail, .coldBoot]).total = 3 := by decide

/-- COMPUTED (model). Flash cost: one write per 1024 failed checks, so 1024
    writes to reach the last threshold of 2^20. -/
theorem cost_failcount_writes : 2 ^ 20 / 1024 = 1024 := by decide

end LoRaMesher.Security.FailCount
