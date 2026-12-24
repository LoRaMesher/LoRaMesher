/-
  LoRaMesher.Election.Design
  The chosen design put together: ranks from control slot indices, the view
  comparison in the widths that go on the air, and the time of each
  candidate as a formula, evaluated for the default configuration.
-/
import LoRaMesher.Election.Succession
import LoRaMesher.Election.Today

namespace LoRaMesher.Election

/-! ## Ranks from control slot indices -/

section
variable {ι : Type}

/-- The member with the lowest control slot index among the electable ones
    is at least `w` missed beacons ahead of every other electable member. -/
theorem index_gap (idx : ι → Nat) (electable : ι → Bool) (base w : Nat) (j : ι)
    (hinj : ∀ x y, idx x = idx y → x = y)
    (hmin : ∀ x, electable x = true → idx j ≤ idx x) :
    ∀ x, x ≠ j → electable x = true →
      thrOfIndex base w (idx j) + w ≤ thrOfIndex base w (idx x) := by
  intro x hx he
  apply thrOfIndex_gap
  have h1 := hmin x he
  have h2 : idx x ≠ idx j := fun e => hx (hinj x j e)
  omega

/-- THE DESIGN THEOREM. Members hold distinct control slot indices. The
    threshold of a member is `base + index * w` missed beacons with
    `w ≥ 2 L - 1`. `j` is the electable member with the lowest index. Then,
    for any number of nodes: `j` is the only manager ever, it sends its first
    beacon at most `base + idx j * w` superframes after the last beacon of
    the dead manager, every node follows it `L - 1` superframes later at the
    latest, and every node keeps its control slot index. -/
theorem ranked_succession (addr idx : ι → Nat) (electable : ι → Bool) (base w : Nat)
    (rx : Nat → ι → Option ι) (s0 : ι → SNode) (j : ι) (dead t L : Nat)
    (hidx : ∀ x y, idx x = idx y → x = y)
    (hmin : ∀ x, electable x = true → idx j ≤ idx x)
    (addr_inj : ∀ x y, addr x = addr y → x = y)
    (dead_ne : ∀ x, addr x ≠ dead)
    (init_view : ∀ x, (s0 x).view = ⟨t, dead⟩)
    (init_missed : ∀ x, (s0 x).missed + 1 ≤ L)
    (j_electable : electable j = true)
    (j_thr : L ≤ thrOfIndex base w (idx j))
    (w_ok : 2 * L ≤ w + 1) :
    let P : Params ι := ⟨addr, fun x => thrOfIndex base w (idx x), electable⟩
    (∀ r x m, rx r x = some m → isMgrS P (tick P (runS P rx s0 r)) m) →
    (∀ r x, x ≠ j → thrOfIndex base w (idx j) ≤ r + (s0 j).missed + 1 →
      ∃ r', r ≤ r' ∧ r' < r + L ∧ rx r' x = some j) →
    (∀ r x, x ≠ j → ¬ isMgrS P (runS P rx s0 r) x) ∧
    (∀ r, takeover P s0 j < r → isMgrS P (runS P rx s0 r) j) ∧
    takeover P s0 j + 1 ≤ thrOfIndex base w (idx j) ∧
    (∀ r, takeover P s0 j + L ≤ r → ∀ x, (runS P rx s0 r x).view = ⟨t + 1, addr j⟩) ∧
    (∀ r x, (runS P rx s0 r x).slot = (s0 x).slot) := by
  intro P hvalid hlive
  have H : Setting P rx s0 j dead t L w :=
    ⟨addr_inj, dead_ne, init_view, init_missed, j_electable, j_thr,
      index_gap idx electable base w j hidx hmin, w_ok, hvalid, hlive⟩
  have h := succession_one_manager P rx s0 j dead t L w H
  exact ⟨h.1, h.2.1, h.2.2.1, h.2.2.2, succession_keeps_slots P rx s0⟩

end

/-! ## The view on the air

  The manager address is already in the SYNC_BEACON and in the routing table
  header. The term is one new byte in each. Terms are compared as serial
  numbers so that the byte may wrap. -/

/-- `a` is a newer term than `b`: `a != b && uint8_t(a - b) < 128`. -/
def newerTerm (a b : UInt8) : Bool := a != b && (a - b) < 128

/-- The comparison a receiver runs on the wire fields. -/
def betterWire (aTerm : UInt8) (aMgr : UInt16) (bTerm : UInt8) (bMgr : UInt16) : Bool :=
  newerTerm aTerm bTerm || (aTerm == bTerm && aMgr < bMgr)

/-- The byte comparison agrees with the unbounded comparison of the model as
    long as the two terms are fewer than 128 successions apart. -/
theorem newerTerm_matches (ta tb : Nat) (h : ta < tb + 128) (h' : tb < ta + 128) :
    newerTerm (UInt8.ofNat ta) (UInt8.ofNat tb) = decide (tb < ta) := by
  simp only [newerTerm]
  rw [Bool.eq_iff_iff]
  simp only [Bool.and_eq_true, bne_iff_ne, ne_eq, decide_eq_true_eq, UInt8.lt_iff_toNat_lt,
    ← UInt8.toNat_inj, UInt8.toNat_sub, UInt8.toNat_ofNat']
  have : (128 : UInt8).toNat = 128 := rfl
  rw [this]
  omega

theorem betterWire_matches (ta tb ma mb : Nat) (h : ta < tb + 128) (h' : tb < ta + 128)
    (hta : ta % 256 = tb % 256 → ta = tb) (hma : ma < 65536) (hmb : mb < 65536) :
    betterWire (UInt8.ofNat ta) (UInt16.ofNat ma) (UInt8.ofNat tb) (UInt16.ofNat mb)
      = decide (View.better ⟨ta, ma⟩ ⟨tb, mb⟩) := by
  simp only [betterWire, newerTerm_matches ta tb h h', View.better]
  rw [Bool.eq_iff_iff]
  simp only [Bool.or_eq_true, Bool.and_eq_true, decide_eq_true_eq, beq_iff_eq,
    UInt16.lt_iff_toNat_lt, ← UInt8.toNat_inj, UInt8.toNat_ofNat', UInt16.toNat_ofNat']
  rw [Nat.mod_eq_of_lt hma, Nat.mod_eq_of_lt hmb]
  constructor
  · rintro (h1 | ⟨h1, h2⟩)
    · exact Or.inl h1
    · exact Or.inr ⟨hta h1, h2⟩
  · rintro (h1 | ⟨h1, h2⟩)
    · exact Or.inl h1
    · exact Or.inr ⟨by rw [h1], h2⟩

/-- LIMIT. Two parts of one network whose terms are exactly 128 apart do not
    see either term as newer. Beyond 128 the older term looks newer. It takes
    128 successions inside a partition to get there. -/
theorem limit_term_wraps :
    newerTerm 128 0 = false ∧ newerTerm 0 128 = false ∧ newerTerm 0 200 = true := by
  decide

/-! ## Time of each candidate, in ms after the last beacon of the dead
  manager

  `t` superframe, `n` nodes, `h` hops from the new manager to the farthest
  node, `k` attempts within which a neighbour hears a frame, `l` the beacon
  loss bound, `thr` the threshold of the first successor in superframes. -/

def ceilDiv (a b : Nat) : Nat := (a + b - 1) / b

/-- a. Today's contest with ties broken and claims relayed in the control
    slots: the claimant has to wait `h * k` superframes for a relayed
    counter-claim before it creates the network, then the orphans rejoin at
    3 per superframe. -/
def candAManagerMs (t slot h k : Nat) : Nat := todayManagerLatestMs t slot + h * k * t
def candAAllMs (t slot h k n : Nat) : Nat := candAManagerMs t slot h k + ceilDiv (n - 1) 3 * t

/-- b. Succession by rank with a new schedule (`CreateNetwork`), orphans
    rejoin. -/
def candBManagerMs (t thr : Nat) : Nat := thr * t
def candBAllMs (t thr n : Nat) : Nat := thr * t + ceilDiv (n - 1) 3 * t

/-- c. Schedule kept, every electable orphan takes over at the same
    threshold, the merge rule in the control slots leaves one
    (`flood_one_manager`). -/
def candCOneManagerMs (t thr h k : Nat) : Nat := thr * t + h * k * t

/-- d. Chosen: schedule kept, succession by rank (`ranked_succession`). -/
def candDManagerMs (t thr : Nat) : Nat := thr * t
def candDAllMs (t thr l : Nat) : Nat := (thr + l - 1) * t
/-- d when the loss bound was exceeded and two successors exist: the merge
    rule ends it `h * k` superframes later. -/
def candDFallbackMs (t thr h k : Nat) : Nat := thr * t + h * k * t

/-! ## Evaluations: 10 nodes (depth 2) and 50 nodes (depth 3), defaults,
  `thr = 5`, `l = 2`, `h = 3`, `k = 2` -/

/-- Chosen design d, first beacon of the new manager: 495 s, 956.25 s and
    3315 s for 10 nodes at SF7, SF9, SF12. 607.5 s, 956.25 s and 3315 s
    for 50 nodes. -/
theorem candD_manager_values :
    candDManagerMs (superframeMs 7 10 2) 5 = 495000 ∧
    candDManagerMs (superframeMs 9 10 2) 5 = 956250 ∧
    candDManagerMs (superframeMs 12 10 2) 5 = 3315000 ∧
    candDManagerMs (superframeMs 7 50 3) 5 = 607500 ∧
    candDManagerMs (superframeMs 9 50 3) 5 = 956250 ∧
    candDManagerMs (superframeMs 12 50 3) 5 = 3315000 := by
  decide +kernel

/-- Chosen design d, every node follows the new manager with its slots. -/
theorem candD_all_values :
    candDAllMs (superframeMs 7 10 2) 5 2 = 594000 ∧
    candDAllMs (superframeMs 9 10 2) 5 2 = 1147500 ∧
    candDAllMs (superframeMs 12 10 2) 5 2 = 3978000 ∧
    candDAllMs (superframeMs 7 50 3) 5 2 = 729000 ∧
    candDAllMs (superframeMs 9 50 3) 5 2 = 1147500 ∧
    candDAllMs (superframeMs 12 50 3) 5 2 = 3978000 := by
  decide +kernel

/-- Design d after the loss bound was exceeded, and candidate c always: one
    manager left. -/
theorem candD_fallback_values :
    candDFallbackMs (superframeMs 7 10 2) 5 3 2 = 1089000 ∧
    candDFallbackMs (superframeMs 9 10 2) 5 3 2 = 2103750 ∧
    candDFallbackMs (superframeMs 12 10 2) 5 3 2 = 7293000 ∧
    candDFallbackMs (superframeMs 7 50 3) 5 3 2 = 1336500 ∧
    candDFallbackMs (superframeMs 9 50 3) 5 3 2 = 2103750 ∧
    candDFallbackMs (superframeMs 12 50 3) 5 3 2 = 7293000 ∧
    candCOneManagerMs (superframeMs 7 10 2) 5 3 2 = candDFallbackMs (superframeMs 7 10 2) 5 3 2 := by
  decide +kernel

/-- Candidate a: one manager, then every node back. -/
theorem candA_values :
    candAManagerMs (superframeMs 7 10 2) (slotMs 7) 3 2 = 1300480 ∧
    candAAllMs (superframeMs 7 10 2) (slotMs 7) 3 2 10 = 1597480 ∧
    candAAllMs (superframeMs 9 10 2) (slotMs 9) 3 2 10 = 3073980 ∧
    candAAllMs (superframeMs 12 10 2) (slotMs 12) 3 2 10 = 10625680 ∧
    candAManagerMs (superframeMs 7 50 3) (slotMs 7) 3 2 = 1592980 ∧
    candAAllMs (superframeMs 7 50 3) (slotMs 7) 3 2 50 = 3658480 ∧
    candAAllMs (superframeMs 9 50 3) (slotMs 9) 3 2 50 = 5751480 ∧
    candAAllMs (superframeMs 12 50 3) (slotMs 12) 3 2 50 = 19907680 := by
  decide +kernel

/-- Candidate b: every node back. -/
theorem candB_values :
    candBAllMs (superframeMs 7 10 2) 5 10 = 792000 ∧
    candBAllMs (superframeMs 9 10 2) 5 10 = 1530000 ∧
    candBAllMs (superframeMs 12 10 2) 5 10 = 5304000 ∧
    candBAllMs (superframeMs 7 50 3) 5 50 = 2673000 ∧
    candBAllMs (superframeMs 9 50 3) 5 50 = 4207500 ∧
    candBAllMs (superframeMs 12 50 3) 5 50 = 14586000 := by
  decide +kernel

/-- The gain of the chosen design over the earliest possible outcome of
    today's election, "every node back": at least 303 s for 10 nodes at SF7,
    at least 2071.5 s for 50 nodes at SF7 and at least 11281.2 s for 50 nodes
    at SF12. -/
theorem gain_all_back :
    candDAllMs (superframeMs 7 10 2) 5 2 + 303000 =
      todayAllBackEarliestMs (superframeMs 7 10 2) (slotMs 7) 10 ∧
    candDAllMs (superframeMs 7 50 3) 5 2 + 2071500 =
      todayAllBackEarliestMs (superframeMs 7 50 3) (slotMs 7) 50 ∧
    candDAllMs (superframeMs 12 50 3) 5 2 + 11281200 =
      todayAllBackEarliestMs (superframeMs 12 50 3) (slotMs 12) 50 := by
  decide +kernel

/-- Air time of the one new byte. A beacon grows from 20 to 21 bytes: no
    change at SF7 and SF9, 164 ms at SF12. A routing frame header grows from
    13 to 14 bytes: no change at SF7, SF9, SF12. -/
theorem term_byte_airtime :
    toa 7 21 = toa 7 20 ∧ toa 9 21 = toa 9 20 ∧ toa 12 21 = toa 12 20 + 164 ∧
    toa 7 14 = toa 7 13 ∧ toa 9 14 = toa 9 13 ∧ toa 12 14 = toa 12 13 := by
  decide +kernel

end LoRaMesher.Election
