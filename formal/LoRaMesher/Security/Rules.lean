/-
  LoRaMesher.Security.Rules
  MODEL of the protocol rules that the reviews 3 to 5 added to the tag
  stage (IMPLEMENTATION_SPEC sections 17, 18, 19). Each rule has a `safe_`
  theorem about the model and a `risk_` counterexample for the rule taken
  away. The model was written from the specification and the code
  (`security_engine.cpp`, `join_challenge.cpp`, `timing_proof.hpp`,
  `timing_bound.hpp`, `network_service.cpp`, `tag_context.hpp` on the
  branch `feat/encrypted-data`). Nothing here is a statement about the C++.

  1. The 8-byte tag of the sync beacon and its layout flags (section 18.1).
  2. The timing proof in the last hop of the join answer (B8) and the
     bound B = guard + 2 × drift (B7 as changed in section 17), the latency
     of section 19 R1, and the chain of proofs (B12).
  3. The sponsor table of 8 entries with its admission rule (J5).
  4. The list of 4 paused networks (section 19 R4).
  5. The network time as a 20-bit term and a 12-bit superframe count.
-/
import LoRaMesher.Security.Cost

namespace LoRaMesher.Security.Rules

/-! ## 1. Beacon: 8-byte tag and layout flags -/

/-- Layout flags `PROTECTED | BEACON_TAG8 | ENCRYPTED`
    (`wire_version.hpp:39-56`). -/
def authFlags : UInt8 := 0x0E

/-- The flags this firmware knows: the data band order flag and the three
    above (`security_engine.cpp:984-985`). -/
def knownFlags : UInt8 := 0x0F

/-- What `OpenBeacon` checks on clear bytes before any key operation
    (`security_engine.cpp:975-992`): 33 bytes, wire version 1, all three
    flags, no unknown flag. -/
def beaconShapeOk (len : Nat) (verFlags : UInt8) : Bool :=
  len == 33 && verFlags >>> 5 == 1 && (verFlags &&& 0x1F) &&& authFlags == authFlags &&
    (verFlags &&& 0x1F) &&& ~~~knownFlags == 0

/-- PROVEN (decision table, all 256 flag bytes). A beacon that passes the
    clear checks is 33 bytes long, so its tag has 8 bytes (33 minus the 25
    plain bytes), and its `ver_flags` is 0x2E or 0x2F. There is no flag
    value that selects a shorter tag. -/
theorem safe_beacon_tag_is_8_bytes (len : Nat) (v : UInt8) (h : beaconShapeOk len v = true) :
    len = 33 ∧ len - 25 = 8 ∧ (v = 0x2E ∨ v = 0x2F) := by
  have key : ∀ v : UInt8, (v >>> 5 == 1 && (v &&& 0x1F) &&& authFlags == authFlags &&
      (v &&& 0x1F) &&& ~~~knownFlags == 0) = true → (v = 0x2E ∨ v = 0x2F) := by decide
  simp only [beaconShapeOk, Bool.and_eq_true, beq_iff_eq] at h
  obtain ⟨⟨⟨h1, h2⟩, h3⟩, h4⟩ := h
  refine ⟨h1, by omega, key v ?_⟩
  simp only [Bool.and_eq_true, beq_iff_eq]
  exact ⟨⟨h2, h3⟩, h4⟩

/-- An alternative receiver that takes the tag length from the flag: 33
    bytes with `BEACON_TAG8`, 29 bytes without it. -/
def beaconShapeByFlag (len : Nat) (verFlags : UInt8) : Bool :=
  verFlags >>> 5 == 1 && verFlags &&& 0x02 == 0x02 &&
    (if verFlags &&& 0x04 == 0x04 then len == 33 else len == 29)

/-- COUNTEREXAMPLE for a tag length chosen by a flag. Such a receiver takes
    a 29-byte beacon with a 4-byte tag. The flag is under the tag, but the
    forger chooses the flag: the beacon of that network is then as strong
    as 4 bytes. -/
theorem risk_beacon_tag_length_by_flag :
    beaconShapeByFlag 29 0x22 = true ∧ 29 - 25 = 4 ∧ beaconShapeOk 29 0x22 = false := by decide

/-- COMPUTED. Why 8 bytes on the beacon. Two checks per 250 ms slot are
    691,200 tries a day. A 4-byte tag: one expected success in 6,213 days
    of constant tries against one receiver. An 8-byte tag: one in 73
    billion years. These are counts of tries. That one try succeeds with
    chance 2^-32 or 2^-64 is an assumption on CMAC. -/
theorem cost_beacon_forgery_tries :
    86400000 / 250 * 2 = 691200 ∧ 2 ^ 32 / 691200 = 6213 ∧
    2 ^ 64 / (691200 * 365) = 73117802169 := by decide

open LoRaMesher.Security.Cost LoRaMesher.Config in
/-- COMPUTED. The 33-byte beacon. Airtime in ms at SF7, SF9, SF10, SF12
    (125 kHz, 4/5): 72, 247, 453, 1810. Sync subslots kept of 5: 3, 2, 1 at
    SF7, SF9, SF12. One subslot less at SF7 than the 29-byte beacon of
    `Cost.cost_sync_subslots`. -/
theorem cost_beacon_33_bytes :
    (toa { sf := 7 } 33, toa { sf := 9 } 33, toa { sf := 10 } 33, toa { sf := 12 } 33)
      = (72, 247, 453, 1810) ∧
    (subslotsKept 7 242 33, subslotsKept 9 115 33, subslotsKept 12 51 33) = (3, 2, 1) := by
  decide +kernel

/-! ## 2. Timing proof and the bound B = guard + 2 × drift -/

/-- What the sponsor writes into the last hop of the answer
    (`timing_proof.hpp:44-52`), in ms. -/
structure Echo where
  rxOffset : Int
  age : Int
  deriving DecidableEq, Repr

/-- `ProvenSlotStartMs` (`timing_proof.hpp:85-92`): the start of the
    sponsor's slot that holds the answer, on the joiner's tick counter. `q`
    is the tick at which the joiner started its request. -/
def provenSlotStart (q : Int) (e : Echo) (slot : Int) : Int :=
  q - e.rxOffset + (e.age + e.rxOffset) / slot * slot

/-- `AnswerDelayMs` (`timing_proof.hpp:102-107`). -/
def answerDelay (q arrival : Int) (e : Echo) : Int := arrival - q - e.age

/-- Rule B8.5: the answer is refused when it arrives clearly before the
    sponsor says it left (`security_engine.cpp:1107-1112`). -/
def proofAccepted (q arrival drift : Int) (e : Echo) : Prop := -drift ≤ answerDelay q arrival e

/-- The exchange on the sponsor's time axis. The sponsor's slots start at
    `g + k × slot`. The request leaves the joiner at `tq` and reaches the
    sponsor `d1` later (`d1 = 0` when nobody delays it). The answer leaves
    the sponsor at `ta`. What the sponsor measures: the offset of the
    request in its slot, and the age. -/
def echoOf (slot g tq d1 ta : Int) : Echo :=
  ⟨(tq + d1 - g) % slot, ta - (tq + d1)⟩

/-- The true start of the sponsor's slot that holds the answer. -/
def answerSlotStart (slot g ta : Int) : Int := g + (ta - g) / slot * slot

/-- PROVEN (arithmetic), no hypothesis but a positive slot length. What the
    joiner computes is its request tick plus the sponsor's time from the
    request to the start of the answer's slot, minus the delay of the
    REQUEST. The arrival time of the answer does not occur: an answer that
    is delivered late gives the same result. -/
theorem timing_proof_identity (slot g tq d1 ta q : Int) (hs : 0 < slot) :
    provenSlotStart q (echoOf slot g tq d1 ta) slot =
      q + (answerSlotStart slot g ta - tq) - d1 := by
  simp only [provenSlotStart, echoOf, answerSlotStart]
  have hu := Int.emod_def (tq + d1 - g) slot
  generalize (tq + d1 - g) % slot = r at *
  have h1 : ta - g = (ta - (tq + d1) + r) + (tq + d1 - g) / slot * slot := by
    rw [Int.mul_comm]; omega
  rw [h1, Int.add_mul_ediv_right _ _ (Int.ne_of_gt hs), Int.add_mul]
  rw [Int.mul_comm slot] at hu
  omega

/-- PROVEN (model). Hypothesis `hclk`: between its request and the start of
    the answer's slot the joiner's oscillator ran at most `d` ahead of the
    sponsor's clock. `jSA` is the joiner's tick at the true start of that
    slot. Then the proven slot start is at most `d` after the true one,
    whatever delay `d1 ≥ 0` the request met and whenever the answer
    arrives. A recorded and delayed request or answer can only put the
    joiner EARLIER. -/
theorem safe_timing_proof_never_late (slot g tq d1 ta q jSA d : Int) (hs : 0 < slot)
    (hd1 : 0 ≤ d1) (hclk : q + (answerSlotStart slot g ta - tq) ≤ jSA + d) :
    provenSlotStart q (echoOf slot g tq d1 ta) slot ≤ jSA + d := by
  rw [timing_proof_identity slot g tq d1 ta q hs]
  omega

/-- PROVEN (model). Hypothesis: the two clocks differ by at most `d` over
    the exchange, in both directions, and nobody delayed the request. Then
    the proven slot start is within `d` of the true one. -/
theorem safe_timing_proof_exact_when_undelayed (slot g tq ta q jSA d : Int) (hs : 0 < slot)
    (h1 : q + (answerSlotStart slot g ta - tq) ≤ jSA + d)
    (h2 : jSA - d ≤ q + (answerSlotStart slot g ta - tq)) :
    jSA - d ≤ provenSlotStart q (echoOf slot g tq 0 ta) slot ∧
      provenSlotStart q (echoOf slot g tq 0 ta) slot ≤ jSA + d := by
  rw [timing_proof_identity slot g tq 0 ta q hs]
  omega

/-- PROVEN (model). Hypothesis `hclk`: the joiner's clock did not run more
    than `d` behind the sponsor's between the request and the arrival of
    the answer, which is `d2 ≥ 0` after the answer left. Then an honest
    answer is never refused by rule B8.5, whatever the two delays are. -/
theorem safe_timing_proof_honest_accepted (slot g tq d1 ta d2 q arrival d : Int)
    (hd1 : 0 ≤ d1) (hd2 : 0 ≤ d2) (hclk : q + (ta + d2 - tq) - d ≤ arrival) :
    proofAccepted q arrival d (echoOf slot g tq d1 ta) := by
  simp only [proofAccepted, answerDelay, echoOf]
  omega

/-- PROVEN (arithmetic). What rule B8.5 buys, for ANY echo values, also
    ones a key holder made up: an accepted proof with an offset that is not
    negative never puts the slot of the answer later than the arrival of
    the answer plus the drift. -/
theorem safe_accepted_proof_not_after_arrival (q arrival d slot : Int) (e : Echo)
    (hs : 0 < slot) (ho : 0 ≤ e.rxOffset) (hacc : proofAccepted q arrival d e) :
    provenSlotStart q e slot ≤ arrival + d := by
  simp only [proofAccepted, answerDelay] at hacc
  have := Int.ediv_mul_le (e.age + e.rxOffset) (Int.ne_of_gt hs)
  have := ho
  simp only [provenSlotStart]
  omega

/-- The join without the proof (finding D1 of review 3): the joiner takes
    the arrival of the answer as the moment the answer left. -/
def arrivalSlotStart (arrival offsetInSlot : Int) : Int := arrival - offsetInSlot

/-- COUNTEREXAMPLE for a join anchored on the arrival of the answer. Slots
    of 1000 ms, guard 50 ms, exact clocks. The request leaves at 50, the
    answer leaves the sponsor at 2050 and is delivered 900 ms late. The
    arrival puts the joiner's slot 900 ms late. The proof puts it exactly. -/
theorem risk_join_anchored_on_arrival :
    arrivalSlotStart (2050 + 900) 50 = answerSlotStart 1000 0 2050 + 900 ∧
    provenSlotStart 50 (echoOf 1000 0 50 0 2050) 1000 = answerSlotStart 1000 0 2050 := by
  decide

/-! ### The budget after the proof (B7 with the guard time as allowance) -/

/-- `late`: the schedule against the node's own never corrected oscillator
    since the proof, positive is late (the truth). `shift`: what the node
    booked (`TimingState::shift_ms`). -/
structure Sched where
  late : Int := 0
  shift : Int := 0
  deriving DecidableEq, Repr

/-- A beacon as the node sees it: the offset of its superframe start from
    the node's schedule, whether that offset is exact, and the drift bound
    of the node at that moment. -/
structure Heard where
  offset : Int
  exact : Bool
  drift : Int
  deriving DecidableEq, Repr

/-- `TimingInBudget` (`timing_bound.hpp:171-180`) with the guard time as
    allowance. -/
def inBudget (guard : Int) (s : Sched) (b : Heard) : Bool :=
  decide (b.offset ≤ 0) || decide (s.shift + b.offset ≤ guard + b.drift)

/-- `TimingBooked` (`timing_bound.hpp:236-238`): an earlier start lowers
    the sum only when the offset is exact. -/
def booked (b : Heard) : Int := if b.exact = true ∨ 0 < b.offset then b.offset else 0

def onHeard (guard : Int) (s : Sched) (b : Heard) : Sched :=
  if inBudget guard s b then { late := s.late + b.offset, shift := s.shift + booked b } else s

theorem sched_inv (guard D : Int) (bs : List Heard)
    (hb : ∀ b ∈ bs, b.drift ≤ D) :
    ∀ s : Sched, s.late ≤ s.shift → s.shift ≤ guard + D →
      (bs.foldl (onHeard guard) s).late ≤ (bs.foldl (onHeard guard) s).shift ∧
      (bs.foldl (onHeard guard) s).shift ≤ guard + D := by
  induction bs with
  | nil => intro s h1 h2; exact ⟨h1, h2⟩
  | cons b bs ih =>
    intro s h1 h2
    have hbD := hb b (List.mem_cons_self ..)
    apply ih (fun x hx => hb x (List.mem_cons_of_mem _ hx))
    · simp only [onHeard]
      split
      · simp only [booked]; split <;> omega
      · exact h1
    · simp only [onHeard]
      split
      · rename_i hin
        simp only [inBudget, Bool.or_eq_true, decide_eq_true_eq] at hin
        simp only [booked]
        split <;> omega
      · exact h2

/-- PROVEN (model). Hypotheses, all explicit. `hb`: the node's drift bound
    never passed `D` since the proof. `href`: the node's oscillator since
    the proof is at most `D` late against the network (`refLate ≤ D`). That
    second one is the clock assumption: no beacon rule can replace it.
    Then, for every list of beacons in any order with any offsets, the
    node's schedule is at most `guard + 2 × D` late against the network.
    This is B = guard + 2 × drift. -/
theorem safe_lateness_bound_guard_plus_two_drift (guard D refLate : Int) (hg : 0 ≤ guard)
    (hD : 0 ≤ D) (bs : List Heard) (hb : ∀ b ∈ bs, b.drift ≤ D) (href : refLate ≤ D) :
    (bs.foldl (onHeard guard) {}).late + refLate ≤ guard + 2 * D := by
  have := sched_inv guard D bs hb {} (Int.le_refl _) (by show (0 : Int) ≤ guard + D; omega)
  omega

/-- PROVEN (model). A beacon that puts the superframe earlier, or not
    later, is followed at any distance. A true beacon is never later than a
    schedule that is late, so the budget never locks a late node out. -/
theorem safe_earlier_beacon_always_followed (guard : Int) (s : Sched) (b : Heard)
    (h : b.offset ≤ 0) : inBudget guard s b = true := by
  simp [inBudget, h]

/-- COUNTEREXAMPLE for the allowance of the first design (E0 = slot minus
    guard, finding D2 of review 3). With 1000 ms slots and a 50 ms guard a
    delayed beacon moves a fresh node by 950 ms in one step. With the guard
    time as allowance the same beacon is refused. -/
theorem risk_allowance_of_almost_a_slot :
    (onHeard 950 {} ⟨950, true, 0⟩).late = 950 ∧ (onHeard 50 {} ⟨950, true, 0⟩).late = 0 := by
  decide

/-- COUNTEREXAMPLE for a bound per beacon without the sum (`shift`): each
    delayed beacon is inside the guard time, and the lateness grows by 50
    ms per beacon without limit. Here 20 beacons give one second. -/
theorem risk_bound_per_beacon_accumulates :
    ((List.replicate 20 (⟨50, true, 0⟩ : Heard)).foldl
      (fun (s : Sched) b => if b.offset ≤ 50 then { s with late := s.late + b.offset } else s)
      {}).late = 1000 ∧
    ((List.replicate 20 (⟨50, true, 0⟩ : Heard)).foldl (onHeard 50) {}).late = 50 := by
  decide +kernel

/-! ### Latency of a frame (section 19, R1) -/

/-- PROVEN (model). `L` is the latency of one frame between the task and
    the radio, the same in both directions, clocks exact. The request
    reaches the sponsor's tick `L` late, so by `timing_proof_identity` the
    proof puts the joiner `L` early. A beacon is ticked `L` late. So the
    first beacon after a join has the offset `2 × L`, and it is followed
    exactly when `2 × L ≤ guard + drift`. -/
theorem tradeoff_first_beacon_after_join_looks_late (guard drift L : Int) :
    inBudget guard {} ⟨2 * L, true, drift⟩ = true ↔ (L ≤ 0 ∨ 2 * L ≤ guard + drift) := by
  simp only [inBudget, Bool.or_eq_true, decide_eq_true_eq]
  constructor <;> (intro h; omega)

/-- COUNTEREXAMPLE (finding R5-01). With the default guard of 50 ms a
    latency of 30 ms that is not compensated makes the first true beacon
    look 60 ms late. It is refused. With a latency of 25 ms it is followed.
    The latency has not been measured on a board. -/
theorem risk_latency_above_half_guard_refuses_true_beacon :
    inBudget 50 {} ⟨2 * 30, true, 0⟩ = false ∧ inBudget 50 {} ⟨2 * 25, true, 0⟩ = true := by
  decide

/-! ### Chain of proofs (B12) -/

/-- PROVEN (arithmetic). `lat h` is the largest lateness of a node at
    distance `h` from the manager, and `B` the bound one proof and its
    budget add. Hypotheses: the manager is not late, and every node at a
    distance above 0 took its proof from a node at a smaller distance (rule
    B12). Then a node at distance `h` is at most `h × B` late. The model is
    static: it says nothing about distances that change while proofs are
    in use. -/
theorem safe_chain_of_proofs_bounded (B : Int) (hB : 0 ≤ B) (lat : Nat → Int) (h0 : lat 0 ≤ 0)
    (hstep : ∀ h, 0 < h → ∃ k, k < h ∧ lat h ≤ lat k + B) : ∀ h, lat h ≤ h * B := by
  intro h
  induction h using Nat.strongRecOn with
  | _ h ih =>
    rcases Nat.eq_zero_or_pos h with rfl | hp
    · simpa using h0
    · obtain ⟨k, hk, hl⟩ := hstep h hp
      have := ih k hk
      have hkB : (k : Int) * B + B ≤ (h : Int) * B := by
        have : (k : Int) + 1 ≤ h := by omega
        have := Int.mul_le_mul_of_nonneg_right this hB
        rw [Int.add_mul, Int.one_mul] at this
        exact this
      omega

/-- Two members that renew from each other, without rule B12. In one round
    the first takes its proof from the second and ends up one bound later
    than it, then the second takes its proof from the first. The pair is
    (lateness of the first, lateness of the second). -/
def cycleLate (B : Int) : Nat → Int × Int
  | 0 => (0, 0)
  | n + 1 => ((cycleLate B n).2 + B, (cycleLate B n).2 + B + B)

/-- COUNTEREXAMPLE without rule B12. After `n` rounds the second member can
    be `n × 2 × B` late: there is no limit. -/
theorem risk_proofs_in_a_cycle_have_no_bound (B : Int) (n : Nat) :
    (cycleLate B n).2 = n * (2 * B) := by
  induction n with
  | zero => simp [cycleLate]
  | succ n ih =>
    simp only [cycleLate, ih]
    rw [show ((n + 1 : Nat) : Int) = (n : Int) + 1 by omega, Int.add_mul, Int.one_mul]
    omega

/-! ## 3. Sponsor table (J5) -/

/-- One remembered join request: who asked, the challenge, and the network
    time after which the entry is over (`join_challenge.hpp`). -/
structure Entry where
  joiner : Nat
  challenge : Nat
  expiry : Nat
  deriving DecidableEq, Repr

/-- The table, oldest entry first. The C++ keeps an array with an `order`
    number per entry. The list order stands for that number. -/
abbrev Table := List Entry

def dropFirst (p : Entry → Bool) : Table → Table
  | [] => []
  | e :: t => if p e then t else e :: dropFirst p t

/-- `SponsorTable::Remember` (`join_challenge.cpp:48-87`): the entry of the
    same joiner is replaced, else a free place is used, else an entry whose
    time is over goes, else the oldest goes. Which of several expired
    entries goes differs from the C++ (array order there, age order here).
    The theorems hold for either choice: they are about an entry that is
    not expired. -/
def remember (cap now : Nat) (t : Table) (e : Entry) : Table :=
  let t1 := t.filter (fun x => x.joiner != e.joiner)
  if t1.length < cap then t1 ++ [e]
  else if t1.any (fun x => decide (x.expiry < now)) then
    dropFirst (fun x => decide (x.expiry < now)) t1 ++ [e]
  else t1.tail ++ [e]

/-- `SponsorTable::Find` (`join_challenge.cpp:89-97`). -/
def find (now : Nat) (t : Table) (j : Nat) : Option Nat :=
  (t.find? (fun x => x.joiner == j && decide (now ≤ x.expiry))).map (·.challenge)

/-- Rule J5, the admission (`security_engine.cpp:1263-1266`): a first-hop
    request enters only when its sponsor field names this node, or names
    none and the request is addressed to this node. -/
def admits (me sponsor dst : Nat) : Bool := sponsor == me || (sponsor == 0 && dst == me)

theorem dropFirst_length_le (p : Entry → Bool) : ∀ t : Table, (dropFirst p t).length ≤ t.length
  | [] => Nat.le_refl _
  | e :: t => by
    simp only [dropFirst]
    split
    · simp
    · simp only [List.length_cons]; have := dropFirst_length_le p t; omega

theorem dropFirst_mem (p : Entry → Bool) : ∀ (t : Table) (x : Entry), x ∈ dropFirst p t → x ∈ t
  | [], _, h => h
  | e :: t, x, h => by
    simp only [dropFirst] at h
    split at h
    · exact List.mem_cons_of_mem _ h
    · rcases List.mem_cons.1 h with h | h
      · rw [h]; exact List.mem_cons_self ..
      · exact List.mem_cons_of_mem _ (dropFirst_mem p t x h)

theorem dropFirst_split (p : Entry → Bool) (e0 : Entry) (h0 : p e0 = false) (post : Table) :
    ∀ pre : Table, ∃ pre2 post2, dropFirst p (pre ++ e0 :: post) = pre2 ++ e0 :: post2 ∧
      post2.length ≤ post.length ∧ (∀ x ∈ pre2, x ∈ pre) ∧ (∀ x ∈ post2, x ∈ post)
  | [] => ⟨[], dropFirst p post, by simp [dropFirst, h0], dropFirst_length_le p post,
      fun _ h => h, dropFirst_mem p post⟩
  | a :: pre => by
    by_cases ha : p a = true
    · exact ⟨pre, post, by simp [dropFirst, ha], Nat.le_refl _,
        fun x h => List.mem_cons_of_mem _ h, fun _ h => h⟩
    · obtain ⟨pre2, post2, h1, h2, h3, h4⟩ := dropFirst_split p e0 h0 post pre
      refine ⟨a :: pre2, post2, by simp [dropFirst, ha, h1], h2, ?_, h4⟩
      intro x hx
      rcases List.mem_cons.1 hx with hx | hx
      · rw [hx]; exact List.mem_cons_self ..
      · exact List.mem_cons_of_mem _ (h3 x hx)

/-- The entry `e0` is in the table with at most `k` entries behind it, and
    no other entry has its joiner. -/
def Holds (e0 : Entry) (k : Nat) (t : Table) : Prop :=
  ∃ pre post, t = pre ++ e0 :: post ∧ post.length ≤ k ∧
    (∀ x ∈ pre, x.joiner ≠ e0.joiner) ∧ (∀ x ∈ post, x.joiner ≠ e0.joiner)

theorem holds_remember_self (cap now : Nat) (t : Table) (e0 : Entry) :
    Holds e0 0 (remember cap now t e0) := by
  have hf : ∀ x ∈ t.filter (fun x => x.joiner != e0.joiner), x.joiner ≠ e0.joiner := by
    intro x hx
    have := (List.mem_filter.1 hx).2
    simpa using this
  unfold remember
  simp only
  split
  · exact ⟨_, [], rfl, Nat.le_refl _, hf, by simp⟩
  · split
    · exact ⟨_, [], rfl, Nat.le_refl _, fun x hx => hf x (dropFirst_mem _ _ x hx), by simp⟩
    · exact ⟨_, [], rfl, Nat.le_refl _, fun x hx => hf x (List.mem_of_mem_tail hx), by simp⟩

theorem holds_remember_other (cap now k : Nat) (t : Table) (e0 e : Entry)
    (h : Holds e0 k t) (hj : e.joiner ≠ e0.joiner) (hlive : now ≤ e0.expiry)
    (hk : k + 1 < cap) : Holds e0 (k + 1) (remember cap now t e) := by
  obtain ⟨pre, post, rfl, hpl, hpre, hpost⟩ := h
  have hkeep : (e0.joiner != e.joiner) = true := by simpa using fun h => hj h.symm
  have hfil : (pre ++ e0 :: post).filter (fun x => x.joiner != e.joiner) =
      pre.filter (fun x => x.joiner != e.joiner) ++
        e0 :: post.filter (fun x => x.joiner != e.joiner) := by
    rw [List.filter_append, List.filter_cons, hkeep]; rfl
  generalize hp1 : pre.filter (fun x => x.joiner != e.joiner) = pre1 at hfil
  generalize hq1 : post.filter (fun x => x.joiner != e.joiner) = post1 at hfil
  have hpre1 : ∀ x ∈ pre1, x.joiner ≠ e0.joiner := by
    intro x hx; rw [← hp1] at hx; exact hpre x (List.mem_filter.1 hx).1
  have hpost1 : ∀ x ∈ post1, x.joiner ≠ e0.joiner := by
    intro x hx; rw [← hq1] at hx; exact hpost x (List.mem_filter.1 hx).1
  have hlen1 : post1.length ≤ k := by
    rw [← hq1]; exact Nat.le_trans (List.length_filter_le _ _) hpl
  have hend : ∀ x ∈ post1 ++ [e], x.joiner ≠ e0.joiner := by
    intro x hx
    rcases List.mem_append.1 hx with hx | hx
    · exact hpost1 x hx
    · rw [List.mem_singleton.1 hx]; exact hj
  unfold remember
  simp only [hfil]
  split
  · exact ⟨pre1, post1 ++ [e], by simp, by simp; omega, hpre1, hend⟩
  · rename_i hfull
    split
    · have h0 : (fun x : Entry => decide (x.expiry < now)) e0 = false := by
        simp only [decide_eq_false_iff_not]; omega
      obtain ⟨pre2, post2, h1, h2, h3, h4⟩ :=
        dropFirst_split (fun x => decide (x.expiry < now)) e0 h0 post1 pre1
      refine ⟨pre2, post2 ++ [e], by rw [h1]; simp, by simp; omega,
        fun x hx => hpre1 x (h3 x hx), ?_⟩
      intro x hx
      rcases List.mem_append.1 hx with hx | hx
      · exact hpost1 x (h4 x hx)
      · rw [List.mem_singleton.1 hx]; exact hj
    · cases pre1 with
      | nil =>
        simp only [List.nil_append, List.length_cons] at hfull
        omega
      | cons a p' =>
        exact ⟨p', post1 ++ [e], by simp, by simp; omega,
          fun x hx => hpre1 x (List.mem_cons_of_mem _ hx), hend⟩

theorem holds_find (now k : Nat) (t : Table) (e0 : Entry) (h : Holds e0 k t)
    (hlive : now ≤ e0.expiry) : find now t e0.joiner = some e0.challenge := by
  obtain ⟨pre, post, rfl, _, hpre, _⟩ := h
  have hnone : pre.find? (fun x => x.joiner == e0.joiner && decide (now ≤ x.expiry)) = none := by
    rw [List.find?_eq_none]
    intro x hx
    have := hpre x hx
    simp [this]
  simp [find, List.find?_append, hnone, hlive]

/-- A run of admitted requests, each with the network time at which it is
    heard. -/
def rememberAll (cap : Nat) (t : Table) (reqs : List (Nat × Entry)) : Table :=
  reqs.foldl (fun t r => remember cap r.1 t r.2) t

/-- PROVEN (model), no hypothesis on the table before. A request that was
    entered is still found, with its own challenge, after any `cap - 1` or
    fewer requests of OTHER joiners were entered, as long as its time is
    not over. With the table of 8 a sponsor can serve its joiner while up
    to 7 other joiners ask it. Requests of the same joiner are not covered
    here: the newest one replaces the entry, which is the intended
    behaviour. -/
theorem safe_sponsor_entry_survives (cap now0 : Nat) (t : Table) (e0 : Entry)
    (reqs : List (Nat × Entry)) (hlen : reqs.length < cap)
    (hother : ∀ r ∈ reqs, r.2.joiner ≠ e0.joiner) (hlive : ∀ r ∈ reqs, r.1 ≤ e0.expiry)
    (now : Nat) (hnow : now ≤ e0.expiry) :
    find now (rememberAll cap (remember cap now0 t e0) reqs) e0.joiner = some e0.challenge := by
  have key : ∀ (reqs : List (Nat × Entry)) (k : Nat) (t : Table), Holds e0 k t →
      k + reqs.length < cap → (∀ r ∈ reqs, r.2.joiner ≠ e0.joiner) →
      (∀ r ∈ reqs, r.1 ≤ e0.expiry) → ∃ k', Holds e0 k' (rememberAll cap t reqs) := by
    intro reqs
    induction reqs with
    | nil => intro k t h _ _ _; exact ⟨k, h⟩
    | cons r rs ih =>
      intro k t h hk ho hl
      simp only [List.length_cons] at hk
      exact ih (k + 1) _
        (holds_remember_other cap r.1 k t e0 r.2 h (ho r (List.mem_cons_self ..))
          (hl r (List.mem_cons_self ..)) (by omega))
        (by omega) (fun x hx => ho x (List.mem_cons_of_mem _ hx))
        (fun x hx => hl x (List.mem_cons_of_mem _ hx))
  obtain ⟨k', hk'⟩ := key reqs 0 _ (holds_remember_self cap now0 t e0) (by omega) hother hlive
  exact holds_find now k' _ e0 hk' hnow

/-- Eight requests of eight other joiners, all at network time 5 and none
    expired. -/
def eightOthers : List (Nat × Entry) :=
  (List.range 8).map fun i => (5, ⟨100 + i, 7000 + i, 50⟩)

/-- COUNTEREXAMPLE at the bound. The eighth request of another joiner
    pushes the entry out of a table of 8: the bound `cap - 1` of the
    theorem above is exact. The sponsor then drops the final answer
    (`join_no_challenge`) and the joiner asks again. -/
theorem risk_sponsor_table_full_evicts :
    find 5 (rememberAll 8 (remember 8 5 [] ⟨1, 4242, 50⟩) eightOthers) 1 = none ∧
    find 5 (rememberAll 8 (remember 8 5 [] ⟨1, 4242, 50⟩) (eightOthers.take 7)) 1
      = some 4242 := by decide

/-- The engine with and without the admission rule: a request heard on its
    first hop with the sponsor field `r.1`. -/
def hearAll (filter : Bool) (cap me : Nat) (t : Table) (reqs : List (Nat × Entry)) : Table :=
  reqs.foldl (fun t r => if !filter || admits me r.1 0 then remember cap 5 t r.2 else t) t

/-- COUNTEREXAMPLE without the admission rule (finding P4-07). Node 9 holds
    the request of joiner 1. It then overhears eight first-hop requests
    that name node 77 as sponsor: recordings sent again in their slot, or
    honest traffic of a busy neighbour. Without the rule they fill the
    table and the entry is gone. With the rule the table does not change. -/
theorem risk_sponsor_table_without_admission_rule :
    let overheard := eightOthers.map fun r => (77, r.2)
    let t0 := remember 8 5 [] ⟨1, 4242, 50⟩
    find 5 (hearAll false 8 9 t0 overheard) 1 = none ∧
    find 5 (hearAll true 8 9 t0 overheard) 1 = some 4242 := by decide

/-! ## 4. Paused networks (section 19, R4) -/

/-- A network whose join round got no answer, and the round before which
    its beacons start no new round. -/
structure Pause where
  id : Nat
  untilR : Nat
  deriving DecidableEq, Repr

def replaceFirst (p : Pause → Bool) (n : Pause) : List Pause → List Pause
  | [] => []
  | e :: t => if p e then n :: t else e :: replaceFirst p n t

/-- `NetworkService::IsJoinHeldOff`, the list part
    (`network_service.cpp:3556-3561`). -/
def heldOff (now : Nat) (l : List Pause) (id : Nat) : Bool :=
  l.any fun p => p.id == id && decide (now < p.untilR)

/-- `NetworkService::PauseNetwork` (`network_service.cpp:3520-3549`): the
    entry of the same network, else a free one, else one whose pause is
    over, else the one that ends first. -/
def pauseNet (cap now : Nat) (l : List Pause) (n : Pause) : List Pause :=
  if l.any (fun p => p.id == n.id) then replaceFirst (fun p => p.id == n.id) n l
  else if l.length < cap then l ++ [n]
  else if l.any (fun p => decide (p.untilR ≤ now)) then
    replaceFirst (fun p => decide (p.untilR ≤ now)) n l
  else
    let m := l.foldl (fun m p => min m p.untilR) n.untilR
    replaceFirst (fun p => p.untilR == m) n l

/-- One join round, counted in rounds. The node asks network `id`, which
    must not be paused, and gets no answer. The network is then paused for
    `cap` rounds. Simplification: every round has the same length, and the
    pause of `cap × round` of the C++ covers exactly `cap` rounds. -/
def deadRound (cap : Nat) (st : Option (List Pause × Nat)) (id : Nat) :
    Option (List Pause × Nat) :=
  match st with
  | none => none
  | some (l, n) =>
    if heldOff n l id then none else some (pauseNet cap (n + 1) l ⟨id, n + 1 + cap⟩, n + 1)

/-- The rounds `ids` all went to networks that do not answer. `none`: some
    round could not start because its network was paused. -/
def deadRounds (cap : Nat) (ids : List Nat) : Option (List Pause × Nat) :=
  ids.foldl (deadRound cap) (some ([], 0))

/-- PROVEN (model, all 1024 orders). With at most 4 recorded networks that
    do not answer, no 5 rounds in a row go to them: in the fifth round at
    the latest every one of them is paused, and the next beacon that can
    start a round is the one of a network that was not asked yet. The
    party that replays the recordings chooses the order. -/
theorem safe_four_dead_networks_cannot_hold_five_rounds :
    ∀ a b c d e : Fin 4,
      deadRounds 4 [a.val + 1, b.val + 1, c.val + 1, d.val + 1, e.val + 1] = none := by
  decide

/-- COUNTEREXAMPLE at the bound. With 5 recorded networks the fifth takes
    the place of the first in the list of 4, the first is free again, and
    the rounds go 1, 2, 3, 4, 5, 1, 2, ... Here 40 rounds in a row without
    the live network. The limit is stated in the specification. -/
theorem risk_five_dead_networks_hold_every_round :
    (deadRounds 4 ((List.range 40).map fun i => i % 5 + 1)).isSome = true := by decide

/-- COUNTEREXAMPLE for a single paused network (finding R5-02, the state
    before the fix): two recordings are enough. -/
theorem risk_one_pause_entry_two_dead_networks :
    (deadRounds 1 ((List.range 40).map fun i => i % 2 + 1)).isSome = true := by decide

/-! ## 5. Network time: 20-bit term and 12-bit superframe count -/

/-- `MakeNetTime` (`tag_context.hpp:63-65`) as arithmetic. -/
def mkTime (term sf : Nat) : Nat := term * 4096 + sf
/-- `TermOf`, `SfOf` (`tag_context.hpp:68-75`). -/
def termOf (t : Nat) : Nat := t / 4096
def sfOf (t : Nat) : Nat := t % 4096

def termMax : Nat := 2 ^ 20 - 1
def sfMax : Nat := 4095

/-- PROVEN. The arithmetic form is the bit form of the C++:
    `(term << 12) | (sf & 0xFFF)`, `t >> 12`, `t & 0xFFF`. -/
theorem mkTime_bits (term sf : Nat) (hs : sf ≤ sfMax) :
    (term <<< 12) ||| (sf &&& 0xFFF) = mkTime term sf ∧
    (mkTime term sf) >>> 12 = termOf (mkTime term sf) ∧
    (mkTime term sf) &&& 0xFFF = sfOf (mkTime term sf) := by
  have hs' : sf < 2 ^ 12 := by simp only [sfMax] at hs; omega
  have e1 : sf &&& 0xFFF = sf := by
    have : sf &&& (2 ^ 12 - 1) = sf % 2 ^ 12 := Nat.and_two_pow_sub_one_eq_mod sf 12
    rw [show (0xFFF : Nat) = 2 ^ 12 - 1 from rfl, this]; omega
  refine ⟨?_, ?_, ?_⟩
  · rw [e1, ← Nat.shiftLeft_add_eq_or_of_lt hs', Nat.shiftLeft_eq]
    simp only [mkTime]
  · simp only [termOf, Nat.shiftRight_eq_div_pow]
  · have : mkTime term sf &&& (2 ^ 12 - 1) = mkTime term sf % 2 ^ 12 :=
      Nat.and_two_pow_sub_one_eq_mod _ 12
    simpa [sfOf] using this

/-- PROVEN. Term and superframe count are read back, the time fits 32 bits
    for every term up to the last, and the order of times is the order of
    (term, superframe count). -/
theorem safe_net_time_fields (term sf : Nat) (ht : term ≤ termMax) (hs : sf ≤ sfMax) :
    termOf (mkTime term sf) = term ∧ sfOf (mkTime term sf) = sf ∧ mkTime term sf < 2 ^ 32 := by
  simp only [termOf, sfOf, mkTime, termMax, sfMax] at *
  omega

theorem safe_net_time_order (t1 s1 t2 s2 : Nat) (h1 : s1 ≤ sfMax) (h2 : s2 ≤ sfMax) :
    mkTime t1 s1 < mkTime t2 s2 ↔ (t1 < t2 ∨ (t1 = t2 ∧ s1 < s2)) := by
  simp only [mkTime, sfMax] at *
  omega

/-- PROVEN. End of a term on the manager's side (rule T3): the time after
    the last superframe of a term is the first superframe of the next
    term. For a member it is an ordinary step of one. -/
theorem safe_end_of_term_is_plus_one (term : Nat) :
    mkTime term sfMax + 1 = mkTime (term + 1) 0 := by
  simp only [mkTime, sfMax]; omega

/-- A manager's step under rule T4: it adds one, and it stops for good
    before the last time of the last term would be passed. -/
def managerNext (t : Nat) : Option Nat := if t < mkTime termMax sfMax then some (t + 1) else none

/-- PROVEN. Under T4 the manager's time rises strictly and stays inside 32
    bits. The last time is 2^32 - 1. -/
theorem safe_manager_time_never_wraps (t t' : Nat) (h : managerNext t = some t') :
    t < t' ∧ t' < 2 ^ 32 ∧ mkTime termMax sfMax = 2 ^ 32 - 1 := by
  unfold managerNext at h
  split at h
  · rename_i hc
    injection h with h
    subst h
    have e : mkTime termMax sfMax = 2 ^ 32 - 1 := by decide
    rw [e] at hc ⊢
    omega
  · cases h

/-- COUNTEREXAMPLE without T4. One more step in 32 bits gives time 0: every
    beacon ever recorded under the key would be "ahead" again. -/
theorem risk_net_time_wraps_without_stop :
    (UInt32.ofNat (mkTime termMax sfMax) + 1) = 0 := by decide

/-- A member's own clock between beacons (rule S8): it counts superframes
    and stops at the last superframe of the term. -/
def memberTick (t : Nat) : Nat := if sfOf t = sfMax then t else t + 1

theorem memberTick_cases (t : Nat) :
    (t % 4096 = 4095 ∧ memberTick t = t) ∨ (t % 4096 ≠ 4095 ∧ memberTick t = t + 1) := by
  unfold memberTick sfOf sfMax
  by_cases h : t % 4096 = 4095
  · exact Or.inl ⟨h, by simp [h]⟩
  · exact Or.inr ⟨h, by simp [h]⟩

/-- `n` superframes without a beacon. -/
def ticks : Nat → Nat → Nat
  | 0, t => t
  | n + 1, t => ticks n (memberTick t)

/-- PROVEN. By its own timer a member never leaves the term of the last
    beacon it followed, for any number of superframes without a beacon. So
    it never seals under a term whose first beacon it did not see. -/
theorem safe_member_clock_stays_in_term (t : Nat) (n : Nat) :
    termOf (ticks n t) = termOf t ∧ t ≤ ticks n t := by
  induction n generalizing t with
  | zero => exact ⟨rfl, Nat.le_refl _⟩
  | succ n ih =>
    have h1 : termOf (memberTick t) = termOf t ∧ t ≤ memberTick t := by
      simp only [termOf]
      rcases memberTick_cases t with ⟨_, h⟩ | ⟨_, h⟩ <;> rw [h] <;> omega
    have := ih (memberTick t)
    simp only [ticks]
    exact ⟨by rw [this.1, h1.1], Nat.le_trans h1.2 this.2⟩

/-- WHY THE STOP (model). A manager that takes its next term by rule T2
    (`max(reserved, followed) + 1`) may skip terms: it was manager of a
    higher term before, or it lost and won again. Then the next beacon is
    not "plus one" and a member that walked on by its own count would be
    in a term nobody opened. Example: the manager goes from (7, 4095) to
    term 9. The member that stops is still in term 7. A member without the
    stop would be at (8, 0). -/
theorem risk_member_without_stop_enters_unopened_term :
    termOf (mkTime 7 sfMax + 1) = 8 ∧ termOf (memberTick (mkTime 7 sfMax)) = 7 ∧
      mkTime 9 0 ≠ mkTime 7 sfMax + 1 := by decide

/-- PROVEN. Rule B14 across the end of a term: the beacon that opens the
    next term is exactly one above the member's stopped clock, so the
    "at most 1 above the own count" rule takes it without the two-beacon
    rule. A beacon of a term further ahead is more than one above. -/
theorem safe_next_term_beacon_is_one_above (term : Nat) :
    mkTime (term + 1) 0 = memberTick (mkTime term sfMax) + 1 ∧
    ∀ k, 2 ≤ k → memberTick (mkTime term sfMax) + 1 < mkTime (term + k) 0 := by
  have hm : memberTick (mkTime term sfMax) = mkTime term sfMax := by
    rcases memberTick_cases (mkTime term sfMax) with ⟨_, h⟩ | ⟨h, _⟩
    · exact h
    · simp only [mkTime, sfMax] at h; omega
  rw [hm]
  simp only [mkTime, sfMax]
  refine ⟨by omega, ?_⟩
  intro k hk
  omega

/-! ## 6. Forwarding marks of beacons (B5) -/

/-- THE RULE as the comment in the code states it ("one beacon per network
    time and owner", `security_engine.cpp:834-835`): one mark per owner
    that is never given away. `high o` is the highest time forwarded for
    owner `o`, 0 for none. -/
structure IdealFwd where
  high : Nat → Nat := fun _ => 0
  sent : List (Nat × Nat) := []

def idealForward (s : IdealFwd) (b : Nat × Nat) : IdealFwd :=
  if s.high b.1 ≠ 0 ∧ b.2 ≤ s.high b.1 then s
  else { high := fun o => if o = b.1 then b.2 else s.high o, sent := b :: s.sent }

/-- PROVEN (model). With one mark per owner no beacon (owner, time) with a
    time above 0 is sealed for forwarding twice, for any number of owners
    and any order of beacons. -/
theorem safe_forward_one_mark_per_owner (bs : List (Nat × Nat)) (hpos : ∀ b ∈ bs, 0 < b.2) :
    (bs.foldl idealForward {}).sent.Nodup := by
  have key : ∀ (bs : List (Nat × Nat)) (s : IdealFwd), (∀ b ∈ bs, 0 < b.2) →
      s.sent.Nodup → (∀ x ∈ s.sent, x.2 ≤ s.high x.1) →
      (bs.foldl idealForward s).sent.Nodup := by
    intro bs
    induction bs with
    | nil => intro s _ h _; exact h
    | cons b bs ih =>
      intro s hp hn hle
      have hb := hp b (List.mem_cons_self ..)
      apply ih _ (fun x hx => hp x (List.mem_cons_of_mem _ hx))
      · unfold idealForward
        split
        · exact hn
        · rename_i hc
          refine List.nodup_cons.mpr ⟨?_, hn⟩
          intro hm
          have := hle b hm
          omega
      · unfold idealForward
        split
        · exact hle
        · rename_i hc
          intro x hx
          rcases List.mem_cons.1 hx with hx | hx
          · subst hx; simp
          · have := hle x hx
            simp only
            split
            · rename_i ho
              rw [ho] at this
              omega
            · exact this
  exact key bs {} hpos List.nodup_nil (by intro x hx; cases hx)

/-- One forwarding mark of the code (`ForwardMark`). -/
structure FMark where
  valid : Bool := false
  owner : Nat := 0
  high : Nat := 0
  deriving DecidableEq, Repr

/-- The two marks of the code: `m0` for the manager the node follows, `m1`
    for one other manager. -/
structure Fwd where
  followed : Nat
  m0 : FMark := {}
  m1 : FMark := {}
  sent : List (Nat × Nat) := []
  deriving DecidableEq, Repr

/-- `SecurityEngine::ForwardMarkOf` and the mark check of `SealBeacon`
    (`security_engine.cpp:745-756`, `836-841`, `857`). -/
def forward (s : Fwd) (b : Nat × Nat) : Fwd :=
  let own := b.1 == s.followed
  let mark := if own then s.m0 else s.m1
  let other := if own then s.m1 else s.m0
  let mark1 : FMark :=
    if !mark.valid || mark.owner != b.1 then
      ⟨true, b.1, if other.valid && other.owner == b.1 then other.high else 0⟩
    else mark
  let send := !(mark1.high != 0 && decide (b.2 ≤ mark1.high))
  let mark2 : FMark := if send then { mark1 with high := b.2 } else mark1
  let s1 : Fwd := if own then { s with m0 := mark2 } else { s with m1 := mark2 }
  if send then { s1 with sent := b :: s1.sent } else s1

/-- COUNTEREXAMPLE for the two marks with THREE owners. The node follows
    manager 1. It forwards a held beacon of manager 2 at time 100, then one
    of manager 3, which takes the second mark, then the first beacon of
    manager 2 again: the mark of manager 2 is gone and the same beacon is
    sealed and sent a second time. The comment "one beacon per network time
    and owner" does not hold with two other managers. For the tag and for
    the keystream this is harmless (the same frame, or a new tag). It costs
    airtime: a party that replays two recorded beacons in turn makes the
    relay forward one of them each time. -/
theorem risk_two_marks_three_owners_forward_twice :
    ([(2, 100), (3, 100), (2, 100)].foldl forward { followed := 1 }).sent
      = [(2, 100), (3, 100), (2, 100)] := by decide

/-- CHECKED (model, bounded): with the followed manager and ONE other
    manager the two marks behave like one mark per owner. All 7776 runs of
    5 beacons over 2 owners and the times 1 to 3 forward no beacon twice.
    This is a bounded check, not a theorem for every length. -/
theorem safe_two_marks_two_owners_bounded :
    ∀ a b c d e : Fin 6,
      ([a, b, c, d, e].map (fun x : Fin 6 => (x.val / 3 + 1, x.val % 3 + 1))
        |>.foldl forward { followed := 1 }).sent.Nodup := by
  decide +kernel

/-- COUNTEREXAMPLE for the value 0 as "no mark". A beacon with network time
    0 is forwarded every time it is heard: the mark stays 0. A manager
    never opens time 0 when its first term is 1 or above. -/
theorem risk_forward_mark_time_zero :
    ([(1, 0), (1, 0)].foldl forward { followed := 1 }).sent = [(1, 0), (1, 0)] := by decide

end LoRaMesher.Security.Rules
