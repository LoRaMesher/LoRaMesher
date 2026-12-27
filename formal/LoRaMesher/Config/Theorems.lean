/-
  LoRaMesher.Config.Theorems
  General facts about the cost model, for every value of the knobs. They are
  proven on the exact version of `ComputeSlotPlan` (`computePlan false`).
  `GridChecks.lean` shows that the float version gives the same plans on
  the whole grid.
-/
import LoRaMesher.Config.Cost

namespace LoRaMesher.Config

/-! ## Monotonicity -/

/-- More planned time on air never lowers the duty term. -/
theorem dutySlotsQ_mono_tx (c : SlotConfig) (tx tx' slot ceiling : Nat) (h : tx ≤ tx') :
    dutySlotsQ c tx slot ceiling ≤ dutySlotsQ c tx' slot ceiling := by
  unfold dutySlotsQ
  by_cases h0 : tx = 0 ∨ c.dutyNum = 0
  · simp [h0]
  · have h1 : ¬ (tx' = 0 ∨ c.dutyNum = 0) := by omega
    simp only [h0, h1, ite_false]
    have := ceilDiv_mono (tx * c.dutyDen) (tx' * c.dutyDen) (c.dutyNum * slot)
      (Nat.mul_le_mul_right _ h)
    omega

/-- A LOWER DUTY TARGET NEVER LOWERS THE DUTY TERM. `c'` has the lower
    target: `c'.dutyNum / c'.dutyDen <= c.dutyNum / c.dutyDen`. -/
theorem dutySlotsQ_mono_target (c c' : SlotConfig) (tx slot ceiling : Nat) (hs : 0 < slot)
    (hn : 0 < c.dutyNum) (hn' : 0 < c'.dutyNum)
    (h : c'.dutyNum * c.dutyDen ≤ c.dutyNum * c'.dutyDen) :
    dutySlotsQ c tx slot ceiling ≤ dutySlotsQ c' tx slot ceiling := by
  unfold dutySlotsQ
  by_cases h0 : tx = 0
  · simp [h0]
  · have e1 : ¬ (tx = 0 ∨ c.dutyNum = 0) := by omega
    have e2 : ¬ (tx = 0 ∨ c'.dutyNum = 0) := by omega
    simp only [e1, e2, ite_false]
    have hc : ceilDiv (tx * c.dutyDen) (c.dutyNum * slot)
        ≤ ceilDiv (tx * c'.dutyDen) (c'.dutyNum * slot) := by
      apply ceilDiv_le_cross _ _ _ _ (Nat.mul_pos hn hs) (Nat.mul_pos hn' hs)
      calc tx * c.dutyDen * (c'.dutyNum * slot)
          = tx * slot * (c'.dutyNum * c.dutyDen) := by
            simp only [Nat.mul_comm, Nat.mul_left_comm]
        _ ≤ tx * slot * (c.dutyNum * c'.dutyDen) := Nat.mul_le_mul_left _ h
        _ = tx * c'.dutyDen * (c.dutyNum * slot) := by
            simp only [Nat.mul_comm, Nat.mul_left_comm]
    omega

/-- More active slots never lower the sleep floor. -/
theorem sleepSlotsQ_mono (c : SlotConfig) (a a' ceiling : Nat) (h : a ≤ a') :
    sleepSlotsQ c a ceiling ≤ sleepSlotsQ c a' ceiling := by
  unfold sleepSlotsQ
  split
  · omega
  · have := ceilDiv_mono (a * c.sleepDen) (a' * c.sleepDen) (c.sleepDen - c.sleepNum)
      (Nat.mul_le_mul_right _ h)
    omega

/-- `{c with dataSlots := d}`. -/
def SlotConfig.withData (c : SlotConfig) (d : Nat) : SlotConfig := { c with dataSlots := d }

theorem dataBand_mono (c : SlotConfig) (control d d' : Nat) (h : d ≤ d') :
    dataBand (c.withData d) control ≤ dataBand (c.withData d') control := by
  simp only [dataBand, SlotConfig.withData]
  have := Nat.mul_le_mul_left control h
  omega

/-- MORE DATA SLOTS PER NODE NEVER SHORTEN THE SUPERFRAME. `tx` and `tx'`
    are the planned times on air, which grow with the data slots
    (`nmTxMs_mono`). -/
theorem superframe_mono_dataSlots (c : SlotConfig) (n depth tx tx' slot d d' : Nat)
    (hd : d ≤ d') (ht : tx ≤ tx') :
    (computePlan false (c.withData d) n depth tx slot).total
      ≤ (computePlan false (c.withData d') n depth tx' slot).total := by
  have hb := dataBand_mono c (min n c.maxNodes) d d' hd
  have ha : activeSlots (c.withData d) (controlSlots (c.withData d) n) depth
      ≤ activeSlots (c.withData d') (controlSlots (c.withData d') n) depth := by
    simp only [activeSlots, controlSlots, SlotConfig.withData] at hb ⊢
    omega
  simp only [computePlan, Bool.false_eq_true, ite_false]
  apply total_mono
  · exact ha
  · exact dutySlotsQ_mono_tx (c.withData d) tx tx' _ _ ht
  · exact sleepSlotsQ_mono (c.withData d) _ _ _ ha

/-- The planned time on air grows with the data slots per node. -/
theorem nmTxMs_mono (r : Radio) (pkt control d d' beacon : Nat) (h : d ≤ d') :
    nmTxMs r pkt control d beacon ≤ nmTxMs r pkt control d' beacon := by
  unfold nmTxMs
  have := Nat.mul_le_mul_right (toa r pkt) h
  omega

/-- A LOWER DUTY TARGET NEVER SHORTENS THE SUPERFRAME. -/
theorem superframe_mono_duty (c : SlotConfig) (n depth tx slot num' den' : Nat) (hs : 0 < slot)
    (hn : 0 < c.dutyNum) (hn' : 0 < num') (h : num' * c.dutyDen ≤ c.dutyNum * den') :
    (computePlan false c n depth tx slot).total
      ≤ (computePlan false { c with dutyNum := num', dutyDen := den' } n depth tx slot).total := by
  simp only [computePlan, Bool.false_eq_true, ite_false]
  have hs' : 0 < (if slot = 0 then 1000 else slot) := by split <;> omega
  apply total_mono
  · exact Nat.le_refl _
  · exact dutySlotsQ_mono_target c { c with dutyNum := num', dutyDen := den' } tx _ _ hs' hn hn' h
  · exact Nat.le_refl _

/-- More data slots per node never lower the bytes a node can originate in
    one superframe. The rate per second is checked on the grid
    (`grid_throughput_mono` in `GridChecks.lean`), because the rounding of the superframe
    to whole slots can cost up to one slot. -/
theorem bytesPerSf_mono (k : Config) (d d' : Nat) (h : d ≤ d') (rel : Bool) :
    ({ k with slots := k.slots.withData d }).bytesPerSf rel
      ≤ ({ k with slots := k.slots.withData d' }).bytesPerSf rel := by
  simp only [Config.bytesPerSf, SlotConfig.withData, Config.pkt]
  exact Nat.mul_le_mul_right _ h

/-! ## When the duty target holds -/

/-- THE TARGET IS MET WHEN THE CEILING DOES NOT CUT THE DUTY TERM: the
    planned time on air is at most `dutyNum / dutyDen` of the superframe. -/
theorem duty_met_of_uncapped (c : SlotConfig) (n depth tx slot : Nat) (hs : 0 < slot)
    (hn : 0 < c.dutyNum)
    (hcap : ceilDiv (tx * c.dutyDen) (c.dutyNum * slot) ≤ ceilingOf c) :
    tx * c.dutyDen ≤ c.dutyNum * ((computePlan false c n depth tx slot).total * slot) := by
  by_cases h0 : tx = 0
  · simp [h0]
  · have hslot : (if slot = 0 then 1000 else slot) = slot := by split <;> omega
    have e1 : ¬ (tx = 0 ∨ c.dutyNum = 0) := by omega
    have hge : ceilDiv (tx * c.dutyDen) (c.dutyNum * slot)
        ≤ (computePlan false c n depth tx slot).total := by
      simp only [computePlan, Bool.false_eq_true, ite_false, totalOf, dutySlotsQ, e1, hslot]
      omega
    have h1 := ceilDiv_mul_ge (tx * c.dutyDen) (c.dutyNum * slot) (Nat.mul_pos hn hs)
    calc tx * c.dutyDen ≤ ceilDiv (tx * c.dutyDen) (c.dutyNum * slot) * (c.dutyNum * slot) := h1
      _ ≤ (computePlan false c n depth tx slot).total * (c.dutyNum * slot) :=
          Nat.mul_le_mul_right _ hge
      _ = c.dutyNum * ((computePlan false c n depth tx slot).total * slot) := by
          simp only [Nat.mul_assoc, Nat.mul_comm, Nat.mul_left_comm]

/-- THE TARGET IS MISSED WHEN THE CEILING IS TOO LOW: no superframe the
    firmware can announce is long enough. Nothing in the firmware reports
    it except one debug line with the actual duty cycle. -/
theorem duty_missed_when_capped (c : SlotConfig) (fl : Bool) (n depth tx slot : Nat)
    (hcap : c.dutyNum * (ceilingOf c * slot) < tx * c.dutyDen) :
    c.dutyNum * ((computePlan fl c n depth tx slot).total * slot) < tx * c.dutyDen := by
  have h1 : (computePlan fl c n depth tx slot).total ≤ ceilingOf c := total_le_ceiling _ _ _ _
  have := Nat.mul_le_mul_left c.dutyNum (Nat.mul_le_mul_right slot h1)
  omega

/-! ## Trade-offs that cannot be escaped -/

/-- THROUGHPUT AGAINST DUTY. When the planned duty is within `num / den`,
    the bytes a node originates per superframe are at most
    `payload / ToA(packet)` times `num / den` of the superframe: a node
    cannot send more than its own share of airtime, whatever the number of
    data slots. `txMs >= d * toaPkt` holds by `nmTxMs`. -/
theorem tradeoff_throughput_duty (d payload toaPkt txMs sfMs num den : Nat)
    (htx : d * toaPkt ≤ txMs) (hduty : txMs * den ≤ num * sfMs) :
    (d * payload) * toaPkt * den ≤ payload * (num * sfMs) := by
  calc (d * payload) * toaPkt * den = payload * (d * toaPkt * den) := by
        simp only [Nat.mul_comm, Nat.mul_left_comm]
    _ ≤ payload * (txMs * den) := Nat.mul_le_mul_left _ (Nat.mul_le_mul_right _ htx)
    _ ≤ payload * (num * sfMs) := Nat.mul_le_mul_left _ hduty

/-- DELAY AGAINST DUTY. With the present slot order the worst uplink over
    `h >= 2` hops lasts at least `h - 1` superframes, and a superframe that
    meets the duty target `num / den` lasts at least `txMs * den / num`. So
    worst delay times duty target is at least `(h - 1)` times the planned
    time on air. A shorter delay needs a higher duty or less airtime. -/
theorem tradeoff_delay_duty (S slot base d iF iL h txMs num den : Nat) (h2 : 2 ≤ h)
    (hduty : txMs * den ≤ num * (S * slot)) :
    (h - 1) * (txMs * den) ≤ num * (upDelay S base d iF iL h 0 * slot) := by
  have hw := upDelay_worst_ge S base d iF iL h h2
  calc (h - 1) * (txMs * den) ≤ (h - 1) * (num * (S * slot)) := Nat.mul_le_mul_left _ hduty
    _ = num * ((h - 1) * S * slot) := by
        simp only [Nat.mul_assoc, Nat.mul_comm, Nat.mul_left_comm]
    _ ≤ num * (upDelay S base d iF iL h 0 * slot) :=
        Nat.mul_le_mul_left _ (Nat.mul_le_mul_right _ hw)

/-- The slots in which a node listens do not depend on the length of the
    superframe: two plans with the same bands give the same count. -/
theorem listen_independent_of_superframe (p q : Plan) (d hop nb : Nat) (m : Bool)
    (hc : p.control = q.control) (hd : p.discovery = q.discovery) :
    listenSlots p d hop nb m = listenSlots q d hop nb m := by
  simp only [listenSlots, hc, hd]

/-- DELAY AGAINST SLEEP. A node listens in `L` slots of every superframe of
    `S` slots, so its awake fraction is `L / S`. The worst uplink over
    `h >= 2` hops is at least `(h - 1) * S` slots. Hence
    worst delay times awake fraction is at least `(h - 1) * L` slots:
    halving the delay doubles the awake fraction. -/
theorem tradeoff_delay_sleep (S base d iF iL h L : Nat) (h2 : 2 ≤ h) :
    (h - 1) * L * S ≤ upDelay S base d iF iL h 0 * L := by
  have hw := upDelay_worst_ge S base d iF iL h h2
  calc (h - 1) * L * S = (h - 1) * S * L := by
        simp only [Nat.mul_comm, Nat.mul_left_comm]
    _ ≤ upDelay S base d iF iL h 0 * L := Nat.mul_le_mul_right _ hw

/-- A longer superframe never lowers the number of sleeping slots of a node
    whose listening and transmitting slots stay the same. -/
theorem sleep_mono_superframe (S S' awake : Nat) (h : S ≤ S') : S - awake ≤ S' - awake := by
  omega

/-! ## A setting that has no effect -/

/-- THE CHURN MARGIN DOES NOTHING AT THE DEFAULT SLEEP FLOOR. With
    `min_sleep_fraction = 0.30` and a churn margin of at most 2 slots (the
    default), the margin term `active + churn` is never above the sleep
    floor term `ceil(active / 0.7)`, for every network with at least 3
    active slots (every network has at least 5). -/
theorem churn_default_no_effect (c : SlotConfig) (active ceiling : Nat) (hs : c.sleepNum = 3)
    (hd : c.sleepDen = 10) (hc : c.churn ≤ 2) (ha : 3 ≤ active) :
    min (active + c.churn) ceiling ≤ sleepSlotsQ c active ceiling := by
  unfold sleepSlotsQ ceilDiv
  simp only [hs, hd]
  have : active + 2 ≤ (active * 10 + (10 - 3) - 1) / (10 - 3) := by
    rw [Nat.le_div_iff_mul_le (by decide)]; omega
  split <;> omega

end LoRaMesher.Config
