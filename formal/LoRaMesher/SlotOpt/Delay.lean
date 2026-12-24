/-
  LoRaMesher.SlotOpt.Delay
  End-to-end delay of a packet as a function of the ORDER of the data band.

  Model of forwarding, read from the firmware:
  - a node sends at most one queued data message per TX slot
    (`TrySendGuardedMessage`, lora_mesh_protocol.cpp:1424-1450),
  - a relay queues a received data message for TX at once
    (`ForwardDataMessage`, network_service.cpp:2382-2424),
  - so a packet that reaches a node during slot `q` leaves in the node's next
    TX slot after `q`.
  Time is a pair (superframe number, slot position). The network is unloaded:
  one packet, empty queues, no loss. The receiver listens, which is
  `data_tx_heardW`.

  `travel tx S path t` is the time at which a packet that is ready at time
  `t` at the first node of `path` has been transmitted by every node of
  `path` in turn. `path` lists the control indices of the TRANSMITTERS.
-/
import LoRaMesher.SlotOpt.Order

namespace LoRaMesher.SlotOpt

open LoRaMesher.Slots

/-! ### Next TX slot -/

/-- First position `q` with `p <= q < p + fuel` and `tx q`. -/
def firstFromAux (tx : Nat → Bool) : Nat → Nat → Option Nat
  | 0, _ => none
  | fuel + 1, p => if tx p then some p else firstFromAux tx fuel (p + 1)

/-- First TX position at or after `p` inside a superframe of `S` slots. -/
def firstFrom (tx : Nat → Bool) (S p : Nat) : Option Nat := firstFromAux tx (S - p) p

theorem firstFromAux_some (tx : Nat → Bool) :
    ∀ (fuel p q : Nat), firstFromAux tx fuel p = some q →
      p ≤ q ∧ q < p + fuel ∧ tx q = true ∧ ∀ r, p ≤ r → r < q → tx r = false := by
  intro fuel
  induction fuel with
  | zero => intro p q h; simp [firstFromAux] at h
  | succ fuel ih =>
    intro p q h
    unfold firstFromAux at h
    split at h
    · rename_i htx
      have : p = q := by simpa using h
      subst this
      exact ⟨Nat.le_refl _, by omega, htx, fun r h1 h2 => by omega⟩
    · rename_i htx
      obtain ⟨a, b, c, d⟩ := ih (p + 1) q h
      refine ⟨by omega, by omega, c, ?_⟩
      intro r h1 h2
      rcases Nat.eq_or_lt_of_le h1 with e | e
      · subst e; simpa using htx
      · exact d r (by omega) h2

theorem firstFromAux_none (tx : Nat → Bool) :
    ∀ (fuel p : Nat), firstFromAux tx fuel p = none → ∀ r, p ≤ r → r < p + fuel → tx r = false := by
  intro fuel
  induction fuel with
  | zero => intro p _ r h1 h2; omega
  | succ fuel ih =>
    intro p h r h1 h2
    unfold firstFromAux at h
    split at h
    · simp at h
    · rename_i htx
      rcases Nat.eq_or_lt_of_le h1 with e | e
      · subst e; simpa using htx
      · exact ih (p + 1) h r (by omega) (by omega)

/-- The search finds exactly the first TX position. -/
theorem firstFrom_eq (tx : Nat → Bool) (S p q : Nat) (h1 : p ≤ q) (h2 : q < S)
    (h3 : tx q = true) (h4 : ∀ r, p ≤ r → r < q → tx r = false) : firstFrom tx S p = some q := by
  unfold firstFrom
  cases h : firstFromAux tx (S - p) p with
  | none =>
    have := firstFromAux_none tx _ _ h q h1 (by omega)
    rw [h3] at this; cases this
  | some q' =>
    obtain ⟨a, b, c, d⟩ := firstFromAux_some tx _ _ _ h
    rcases Nat.lt_trichotomy q q' with e | e | e
    · have := d q h1 e; rw [h3] at this; cases this
    · rw [e]
    · have := h4 q' a e; rw [c] at this; cases this

/-- No TX position left in this superframe. -/
theorem firstFrom_none (tx : Nat → Bool) (S p : Nat)
    (h : ∀ r, p ≤ r → r < S → tx r = false) : firstFrom tx S p = none := by
  unfold firstFrom
  cases h' : firstFromAux tx (S - p) p with
  | none => rfl
  | some q =>
    obtain ⟨a, b, c, _⟩ := firstFromAux_some tx _ _ _ h'
    have := h q a (by omega); rw [c] at this; cases this

/-- A TX position at or after `p` exists: the search returns one that is not
    later. -/
theorem firstFrom_le (tx : Nat → Bool) (S p q0 : Nat) (h1 : p ≤ q0) (h2 : q0 < S)
    (h3 : tx q0 = true) : ∃ q, firstFrom tx S p = some q ∧ p ≤ q ∧ q ≤ q0 ∧ tx q = true := by
  unfold firstFrom
  cases h : firstFromAux tx (S - p) p with
  | none =>
    have := firstFromAux_none tx _ _ h q0 h1 (by omega)
    rw [h3] at this; cases this
  | some q =>
    obtain ⟨a, b, c, d⟩ := firstFromAux_some tx _ _ _ h
    refine ⟨q, rfl, a, ?_, c⟩
    rcases Nat.lt_or_ge q0 q with e | e
    · have := d q0 h1 e; rw [h3] at this; cases this
    · exact e

theorem firstFrom_lt (tx : Nat → Bool) (S p q : Nat) (h : firstFrom tx S p = some q) :
    p ≤ q ∧ q < S := by
  obtain ⟨a, b, _, _⟩ := firstFromAux_some tx _ _ _ h
  omega

/-! ### Departure and travel -/

/-- `tx n i q`: the node with control index `i` has a data TX slot at position
    `q` of superframe `n`. The superframe number is an argument so that an
    order that changes from one superframe to the next can be expressed. -/
abbrev TxMap := Nat → Nat → Nat → Bool

/-- Slot in which node `i` sends a packet that is ready at time `t`: its
    first TX slot at or after `t`, in this superframe or in the next. -/
def depart (tx : TxMap) (S i : Nat) (t : Nat × Nat) : Nat × Nat :=
  match firstFrom (tx t.1 i) S t.2 with
  | some q => (t.1, q)
  | none =>
    match firstFrom (tx (t.1 + 1) i) S 0 with
    | some q => (t.1 + 1, q)
    | none => (t.1 + 1, S)

/-- Time at which the packet has crossed every hop: each transmitter in turn
    sends in its next TX slot, and the next node holds the packet from the
    slot after. -/
def travel (tx : TxMap) (S : Nat) : List Nat → Nat × Nat → Nat × Nat
  | [], t => t
  | i :: rest, t => travel tx S rest ((depart tx S i t).1, (depart tx S i t).2 + 1)

theorem travel_append (tx : TxMap) (S : Nat) :
    ∀ (l1 l2 : List Nat) (t : Nat × Nat),
      travel tx S (l1 ++ l2) t = travel tx S l2 (travel tx S l1 t) := by
  intro l1
  induction l1 with
  | nil => intro l2 t; rfl
  | cons i rest ih => intro l2 t; simp only [List.cons_append, travel, ih]

/-- Relabelling: when node `i` under `tx` has the slots of node `f i` under
    `tx'`, the path travels like its image. -/
theorem travel_map (tx tx' : TxMap) (S : Nat) (f : Nat → Nat) :
    ∀ (l : List Nat) (t : Nat × Nat), (∀ i ∈ l, ∀ n, tx n i = tx' n (f i)) →
      travel tx S l t = travel tx' S (l.map f) t := by
  intro l
  induction l with
  | nil => intro t _; rfl
  | cons i rest ih =>
    intro t h
    have hi : ∀ n, tx n i = tx' n (f i) := h i List.mem_cons_self
    have hd : depart tx S i t = depart tx' S (f i) t := by
      simp only [depart, hi]
    simp only [List.map_cons, travel, hd]
    exact ih _ (fun j hj => h j (List.mem_cons_of_mem _ hj))

/-- Absolute time in slots. -/
def absT (S : Nat) (t : Nat × Nat) : Nat := t.1 * S + t.2

/-! ### Two general bounds, valid for any order -/

/-- CHAIN. If each transmitter of the path has a TX slot `pos i`, these
    positions increase along the path, and the packet is ready before the
    first one, then the packet crosses the whole path inside the same
    superframe, by the slot after the last position at the latest. -/
theorem travel_same (tx : TxMap) (S n : Nat) (pos : Nat → Nat) (m : Nat) :
    ∀ (l : List Nat) (p : Nat), l.Pairwise (fun a b => pos a < pos b) →
      (∀ i ∈ l, tx n i (pos i) = true ∧ pos i < S ∧ p ≤ pos i ∧ pos i ≤ m) → l ≠ [] →
      ∃ p', travel tx S l (n, p) = (n, p') ∧ p < p' ∧ p' ≤ m + 1 := by
  intro l
  induction l with
  | nil => intro p _ _ h; exact absurd rfl h
  | cons i rest ih =>
    intro p hpw hall _
    obtain ⟨h1, h2, h3, h4⟩ := hall i List.mem_cons_self
    obtain ⟨q, hq, hq1, hq2, _⟩ := firstFrom_le (tx n i) S p (pos i) h3 h2 h1
    have hd : depart tx S i (n, p) = (n, q) := by simp only [depart, hq]
    simp only [travel, hd]
    rcases rest with _ | ⟨j, r⟩
    · exact ⟨q + 1, rfl, by omega, by omega⟩
    · have hpw' := List.pairwise_cons.mp hpw
      obtain ⟨p', e, e1, e2⟩ := ih (q + 1) hpw'.2 (fun k hk => by
        obtain ⟨a, b, _, d⟩ := hall k (List.mem_cons_of_mem _ hk)
        have := hpw'.1 k hk
        exact ⟨a, b, by omega, d⟩) (by simp)
      exact ⟨p', e, by omega, e2⟩

/-- ANY START. With the same increasing chain of TX slots in this superframe
    and in the next, a packet that is ready at ANY moment of superframe `n`
    has crossed the whole path before the end of superframe `n + 1`. -/
theorem travel_next (tx : TxMap) (S n : Nat) (pos : Nat → Nat) (m : Nat) :
    ∀ (l : List Nat) (p : Nat), l.Pairwise (fun a b => pos a < pos b) →
      (∀ i ∈ l, tx (n + 1) i (pos i) = true ∧ pos i < S ∧ pos i ≤ m) → l ≠ [] →
      ((travel tx S l (n, p)).1 = n ∧ (travel tx S l (n, p)).2 ≤ S) ∨
      ((travel tx S l (n, p)).1 = n + 1 ∧ (travel tx S l (n, p)).2 ≤ m + 1) := by
  intro l
  induction l with
  | nil => intro p _ _ h; exact absurd rfl h
  | cons i rest ih =>
    intro p hpw hall _
    obtain ⟨h1, h2, h4⟩ := hall i List.mem_cons_self
    have hpw' := List.pairwise_cons.mp hpw
    have hall' : ∀ k ∈ rest, tx (n + 1) k (pos k) = true ∧ pos k < S ∧ pos k ≤ m :=
      fun k hk => hall k (List.mem_cons_of_mem _ hk)
    cases hf : firstFrom (tx n i) S p with
    | some q =>
      have hd : depart tx S i (n, p) = (n, q) := by simp only [depart, hf]
      have hq := firstFrom_lt _ _ _ _ hf
      simp only [travel, hd]
      rcases rest with _ | ⟨j, r⟩
      · left; exact ⟨rfl, by simp only [travel]; omega⟩
      · exact ih (q + 1) hpw'.2 hall' (by simp)
    | none =>
      obtain ⟨q, hq, _, hq2, _⟩ := firstFrom_le (tx (n + 1) i) S 0 (pos i) (Nat.zero_le _) h2 h1
      have hd : depart tx S i (n, p) = (n + 1, q) := by simp only [depart, hf, hq]
      simp only [travel, hd]
      rcases rest with _ | ⟨j, r⟩
      · right; exact ⟨rfl, by simp only [travel]; omega⟩
      · obtain ⟨p', e, _, e2⟩ := travel_same tx S (n + 1) pos m (j :: r) (q + 1) hpw'.2
          (fun k hk => by
            obtain ⟨a, b, d⟩ := hall' k hk
            have := hpw'.1 k hk
            exact ⟨a, b, by omega, d⟩) (by simp)
        right; rw [e]; exact ⟨rfl, e2⟩

/-! ### The three orders as TX maps -/

/-- What the delay depends on: slots per superframe, first data slot (the
    sync and control bands come before), control indices, data slots each. -/
structure Band where
  S : Nat
  base : Nat
  C : Nat
  d : Nat
  deriving DecidableEq, Repr

/-- The firmware's order: index `i` owns the `d` slots from `base + i * d`. -/
def txAsc (B : Band) (i q : Nat) : Bool :=
  decide (B.base ≤ q ∧ q < B.base + B.C * B.d ∧ (q - B.base) / B.d = i)

/-- Reversed band. -/
def txDesc (B : Band) (i q : Nat) : Bool :=
  decide (B.base ≤ q ∧ q < B.base + B.C * B.d ∧ B.C - 1 - (q - B.base) / B.d = i)

/-- Valley: `d / 2` slots each by decreasing index, then `d - d / 2` slots
    each by increasing index. -/
def txValley (B : Band) (i q : Nat) : Bool :=
  decide (B.base ≤ q ∧ q < B.base + B.C * B.d ∧
    (if q - B.base < B.C * (B.d / 2) then B.C - 1 - (q - B.base) / (B.d / 2)
     else (q - B.base - B.C * (B.d / 2)) / (B.d - B.d / 2)) = i)

/-- The band of a node's plan. -/
def bandOf (ctx : Ctx) (plan : Plan) : Band :=
  { S := plan.slotCount.toNat
    base := (layout plan).n1 + (layout plan).n2
    C := plan.control.toNat
    d := ctx.defData.toNat }

/-- LINK to the table of the firmware: when the data band is written whole,
    a node has a data TX slot at `q` exactly when `txAsc` says so. -/
theorem slotAt_tx_iff (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8) (q : Nat)
    (hfull : (layout plan).n3 = plan.control.toNat * ctx.defData.toNat) :
    (slotAt ctx nodes plan hop q).type = .tx ↔ txAsc (bandOf ctx plan) ctx.myIdx.toNat q = true := by
  have hn3 := (layout_sum plan).2.2.2.1
  have hD := plan.totalData.toNat_lt
  rw [dataTx_iff]
  simp only [txAsc, bandOf, decide_eq_true_eq, ← hfull]
  constructor
  · intro ⟨a, b, c⟩
    refine ⟨a, b, ?_⟩
    rw [← c, dataControlIndex_toNat _ _ (by omega)]
  · intro ⟨a, b, c⟩
    refine ⟨a, b, UInt8.toNat_inj.mp ?_⟩
    rw [dataControlIndex_toNat _ _ (by omega)]; exact c

/-- LINK for the reversed order. -/
theorem slotAtW_desc_tx_iff (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8)
    (q : Nat) (hfull : (layout plan).n3 = plan.control.toNat * ctx.defData.toNat) :
    (slotAtW (ownDesc ctx plan.control) ctx nodes plan hop q).type = .tx
      ↔ txDesc (bandOf ctx plan) ctx.myIdx.toNat q = true := by
  rw [dataTxW_iff]
  simp only [txDesc, bandOf, decide_eq_true_eq, ← hfull]
  constructor
  · intro ⟨a, b, c⟩
    have := ownDesc_toNat ctx plan.control (q - ((layout plan).n1 + (layout plan).n2)) (by omega)
    rw [c] at this
    exact ⟨a, b, this.symm⟩
  · intro ⟨a, b, c⟩
    have := ownDesc_toNat ctx plan.control (q - ((layout plan).n1 + (layout plan).n2)) (by omega)
    exact ⟨a, b, UInt8.toNat_inj.mp (this.trans c)⟩

/-- LINK for the valley order. -/
theorem slotAtW_valley_tx_iff (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8)
    (q : Nat) (hfull : (layout plan).n3 = plan.control.toNat * ctx.defData.toNat) :
    (slotAtW (ownValley ctx plan.control) ctx nodes plan hop q).type = .tx
      ↔ txValley (bandOf ctx plan) ctx.myIdx.toNat q = true := by
  rw [dataTxW_iff]
  simp only [txValley, bandOf, decide_eq_true_eq, ← hfull]
  constructor
  · intro ⟨a, b, c⟩
    have := ownValley_toNat ctx plan.control (q - ((layout plan).n1 + (layout plan).n2)) (by omega)
    rw [c] at this
    exact ⟨a, b, this.symm⟩
  · intro ⟨a, b, c⟩
    have := ownValley_toNat ctx plan.control (q - ((layout plan).n1 + (layout plan).n2)) (by omega)
    exact ⟨a, b, UInt8.toNat_inj.mp (this.trans c)⟩

/-! ### The firmware's order: exact delay -/

private theorem div_eq_iff_range {x d i : Nat} (hd : 0 < d) :
    x / d = i ↔ i * d ≤ x ∧ x < i * d + d := by
  constructor
  · intro h
    have h1 := Nat.div_add_mod x d
    have h2 := Nat.mod_lt x hd
    rw [h, Nat.mul_comm] at h1
    omega
  · intro ⟨a, b⟩
    exact Nat.div_eq_of_lt_le a (by rw [Nat.succ_mul]; exact b)

/-- A node's slots in the firmware's order are the `d` consecutive positions
    from `base + i * d`. -/
theorem txAsc_iff (B : Band) (i q : Nat) (hd : 0 < B.d) (hi : i < B.C) :
    txAsc B i q = true ↔ B.base + i * B.d ≤ q ∧ q < B.base + i * B.d + B.d := by
  have hle : (i + 1) * B.d ≤ B.C * B.d := Nat.mul_le_mul_right _ hi
  rw [Nat.succ_mul] at hle
  simp only [txAsc, decide_eq_true_eq, div_eq_iff_range hd]
  omega

theorem firstFrom_asc_in (B : Band) (i p : Nat) (hd : 0 < B.d) (hi : i < B.C)
    (hS : B.base + B.C * B.d ≤ B.S) (hp : p < B.base + i * B.d + B.d) :
    firstFrom (txAsc B i) B.S p = some (max p (B.base + i * B.d)) := by
  have hle : (i + 1) * B.d ≤ B.C * B.d := Nat.mul_le_mul_right _ hi
  rw [Nat.succ_mul] at hle
  apply firstFrom_eq
  · omega
  · omega
  · rw [txAsc_iff B i _ hd hi]; omega
  · intro r h1 h2
    cases h : txAsc B i r with
    | false => rfl
    | true => rw [txAsc_iff B i _ hd hi] at h; omega

theorem firstFrom_asc_out (B : Band) (i p : Nat) (hd : 0 < B.d) (hi : i < B.C)
    (hp : B.base + i * B.d + B.d ≤ p) : firstFrom (txAsc B i) B.S p = none := by
  apply firstFrom_none
  intro r h1 _
  cases h : txAsc B i r with
  | false => rfl
  | true => rw [txAsc_iff B i _ hd hi] at h; omega

/-- Last element of a non-empty list given as head and tail. -/
def lastOf : Nat → List Nat → Nat
  | i, [] => i
  | _, j :: r => lastOf j r

/-- UPLINK IN THE FIRMWARE'S ORDER, exact. A path whose control indices
    decrease at every hop (a child toward its parents when indices follow the
    join order) spends one whole superframe per hop after the first:
    - ready before the end of the first node's slots: arrival in superframe
      `n + hops - 1`,
    - ready after them: arrival in superframe `n + hops`.
    The arrival position is the slot after the last transmitter's first slot. -/
theorem asc_decreasing_exact (B : Band) (hd : 0 < B.d) (hS : B.base + B.C * B.d ≤ B.S) :
    ∀ (rest : List Nat) (i n p : Nat), (i :: rest).Pairwise (fun a b => b < a) →
      (∀ k ∈ i :: rest, k < B.C) →
      ∃ r, travel (fun _ => txAsc B) B.S (i :: rest) (n, p) = r ∧
      (p < B.base + i * B.d + B.d → r.1 = n + rest.length) ∧
      (B.base + i * B.d + B.d ≤ p → r.1 = n + 1 + rest.length) ∧
      (B.base < r.2 ∧ r.2 ≤ B.base + B.C * B.d) ∧
      (p ≤ B.base + i * B.d ∨ B.base + i * B.d + B.d ≤ p ∨ rest ≠ [] →
        r.2 = B.base + lastOf i rest * B.d + 1) := by
  intro rest
  induction rest with
  | nil =>
    intro i n p _ hall
    have hi : i < B.C := hall i List.mem_cons_self
    have hle : (i + 1) * B.d ≤ B.C * B.d := Nat.mul_le_mul_right _ hi
    rw [Nat.succ_mul] at hle
    rcases Nat.lt_or_ge p (B.base + i * B.d + B.d) with hp | hp
    · have hd1 : depart (fun _ => txAsc B) B.S i (n, p) = (n, max p (B.base + i * B.d)) := by
        simp only [depart, firstFrom_asc_in B i p hd hi hS hp]
      refine ⟨(n, max p (B.base + i * B.d) + 1), by simp only [travel, hd1], ?_, ?_, ?_, ?_⟩
      · intro _; rfl
      · intro h; omega
      · show B.base < max p (B.base + i * B.d) + 1 ∧ max p (B.base + i * B.d) + 1 ≤ _
        omega
      · intro h
        show max p (B.base + i * B.d) + 1 = B.base + i * B.d + 1
        rcases h with h | h | h
        · omega
        · omega
        · exact absurd rfl h
    · have hd1 : depart (fun _ => txAsc B) B.S i (n, p) = (n + 1, B.base + i * B.d) := by
        simp only [depart, firstFrom_asc_out B i p hd hi hp,
          firstFrom_asc_in B i 0 hd hi hS (by omega)]
        congr 1
      refine ⟨(n + 1, B.base + i * B.d + 1), by simp only [travel, hd1], ?_, ?_, ?_, ?_⟩
      · intro h; omega
      · intro _; rfl
      · show B.base < B.base + i * B.d + 1 ∧ B.base + i * B.d + 1 ≤ _
        omega
      · intro _; rfl
  | cons j r ih =>
    intro i n p hpw hall
    have hi : i < B.C := hall i List.mem_cons_self
    have hpw' := List.pairwise_cons.mp hpw
    have hji : j < i := hpw'.1 j List.mem_cons_self
    have hle : (i + 1) * B.d ≤ B.C * B.d := Nat.mul_le_mul_right _ hi
    rw [Nat.succ_mul] at hle
    have hjd : (j + 1) * B.d ≤ i * B.d := Nat.mul_le_mul_right _ hji
    rw [Nat.succ_mul] at hjd
    have hall' : ∀ k ∈ j :: r, k < B.C := fun k hk => hall k (List.mem_cons_of_mem _ hk)
    rcases Nat.lt_or_ge p (B.base + i * B.d + B.d) with hp | hp
    · have hd1 : depart (fun _ => txAsc B) B.S i (n, p) = (n, max p (B.base + i * B.d)) := by
        simp only [depart, firstFrom_asc_in B i p hd hi hS hp]
      obtain ⟨t, ht, _, b, c, e⟩ := ih j n (max p (B.base + i * B.d) + 1) hpw'.2 hall'
      refine ⟨t, by rw [← ht]; simp only [travel, hd1], ?_, ?_, c, ?_⟩
      · intro _; rw [b (by omega)]; simp only [List.length_cons]; omega
      · intro h; omega
      · intro _; exact e (Or.inr (Or.inl (by omega)))
    · have hd1 : depart (fun _ => txAsc B) B.S i (n, p) = (n + 1, B.base + i * B.d) := by
        simp only [depart, firstFrom_asc_out B i p hd hi hp,
          firstFrom_asc_in B i 0 hd hi hS (by omega)]
        congr 1
      obtain ⟨t, ht, _, b, c, e⟩ := ih j (n + 1) (B.base + i * B.d + 1) hpw'.2 hall'
      refine ⟨t, by rw [← ht]; simp only [travel, hd1], ?_, ?_, c, ?_⟩
      · intro h; omega
      · intro _; rw [b (by omega)]; simp only [List.length_cons]; omega
      · intro _; exact e (Or.inr (Or.inl (by omega)))

/-- Lower bound for every start: the firmware's order needs at least
    `hops - 1` further superframes on a path with decreasing indices. -/
theorem asc_decreasing_lower (B : Band) (hd : 0 < B.d) (hS : B.base + B.C * B.d ≤ B.S)
    (i : Nat) (rest : List Nat) (n p : Nat) (hpw : (i :: rest).Pairwise (fun a b => b < a))
    (hall : ∀ k ∈ i :: rest, k < B.C) :
    n + rest.length ≤ (travel (fun _ => txAsc B) B.S (i :: rest) (n, p)).1 := by
  obtain ⟨t, ht, a, b, _, _⟩ := asc_decreasing_exact B hd hS rest i n p hpw hall
  rw [ht]
  rcases Nat.lt_or_ge p (B.base + i * B.d + B.d) with hp | hp
  · rw [a hp]; omega
  · rw [b hp]; omega

/-- DOWNLINK IN THE FIRMWARE'S ORDER. A path whose indices increase at every
    hop is crossed inside one superframe when the packet is ready before the
    first node's slot. -/
theorem asc_increasing_same (B : Band) (hd : 0 < B.d) (hS : B.base + B.C * B.d ≤ B.S)
    (l : List Nat) (n p : Nat) (hpw : l.Pairwise (fun a b => a < b)) (hall : ∀ k ∈ l, k < B.C)
    (hne : l ≠ []) (hp : ∀ k ∈ l, p ≤ B.base + k * B.d) :
    ∃ p', travel (fun _ => txAsc B) B.S l (n, p) = (n, p') ∧ p < p' ∧ p' ≤ B.base + B.C * B.d := by
  obtain ⟨k0, hk0⟩ := List.exists_mem_of_ne_nil l hne
  have hpos : (k0 + 1) * B.d ≤ B.C * B.d := Nat.mul_le_mul_right _ (hall k0 hk0)
  rw [Nat.succ_mul] at hpos
  obtain ⟨p', e, e1, e2⟩ := travel_same (fun _ => txAsc B) B.S n (fun k => B.base + k * B.d)
    (B.base + B.C * B.d - 1) l p
    (hpw.imp (fun {a b} h => by
      have := Nat.mul_lt_mul_of_pos_right h hd
      show B.base + a * B.d < B.base + b * B.d
      omega))
    (fun k hk => by
      have hk' := hall k hk
      have hle : (k + 1) * B.d ≤ B.C * B.d := Nat.mul_le_mul_right _ hk'
      rw [Nat.succ_mul] at hle
      refine ⟨?_, by omega, hp k hk, by omega⟩
      show txAsc B k (B.base + k * B.d) = true
      rw [txAsc_iff B k _ hd hk']; omega) hne
  exact ⟨p', e, e1, by omega⟩

/-! ### Reversed order -/

/-- In the reversed band node `i` has the slots that node `C - 1 - i` has in
    the firmware's order. -/
theorem txDesc_eq_asc (B : Band) (i : Nat) (hi : i < B.C) :
    txDesc B i = txAsc B (B.C - 1 - i) := by
  funext q
  simp only [txDesc, txAsc]
  apply decide_eq_decide.mpr
  constructor
  · intro ⟨a, b, c⟩
    have hlt : q - B.base < B.d * B.C := by rw [Nat.mul_comm]; omega
    have : (q - B.base) / B.d < B.C := Nat.div_lt_of_lt_mul hlt
    exact ⟨a, b, by omega⟩
  · intro ⟨a, b, c⟩
    refine ⟨a, b, ?_⟩
    rw [c]; omega

/-- Reversed band, uplink: a path with decreasing indices is crossed inside
    one superframe. -/
theorem desc_decreasing_same (B : Band) (hd : 0 < B.d) (hS : B.base + B.C * B.d ≤ B.S)
    (l : List Nat) (n p : Nat) (hpw : l.Pairwise (fun a b => b < a)) (hall : ∀ k ∈ l, k < B.C)
    (hne : l ≠ []) (hp : p ≤ B.base) :
    ∃ p', travel (fun _ => txDesc B) B.S l (n, p) = (n, p') ∧ p < p' ∧ p' ≤ B.base + B.C * B.d := by
  rw [travel_map (fun _ => txDesc B) (fun _ => txAsc B) B.S (fun i => B.C - 1 - i) l (n, p)
    (fun i hi _ => txDesc_eq_asc B i (hall i hi))]
  apply asc_increasing_same B hd hS
  · rw [List.pairwise_map]
    exact List.Pairwise.imp_of_mem (fun {a b} ha hb h => by
      have := hall a ha; have := hall b hb; omega) hpw
  · intro k hk
    obtain ⟨a, ha, rfl⟩ := List.mem_map.mp hk
    have := hall a ha; omega
  · simpa using hne
  · intro k _; omega

/-- Reversed band, downlink: the price. A path with increasing indices now
    needs at least `hops - 1` further superframes. The reversed band only
    moves the problem to the other direction. -/
theorem desc_increasing_lower (B : Band) (hd : 0 < B.d) (hS : B.base + B.C * B.d ≤ B.S)
    (i : Nat) (rest : List Nat) (n p : Nat) (hpw : (i :: rest).Pairwise (fun a b => a < b))
    (hall : ∀ k ∈ i :: rest, k < B.C) :
    n + rest.length ≤ (travel (fun _ => txDesc B) B.S (i :: rest) (n, p)).1 := by
  rw [travel_map (fun _ => txDesc B) (fun _ => txAsc B) B.S (fun i => B.C - 1 - i) (i :: rest)
    (n, p) (fun k hk _ => txDesc_eq_asc B k (hall k hk))]
  have := asc_decreasing_lower B hd hS (B.C - 1 - i) (rest.map (fun i => B.C - 1 - i)) n p
    (by
      rw [← List.map_cons, List.pairwise_map]
      exact List.Pairwise.imp_of_mem (fun {a b} ha hb h => by
        have := hall a ha; have := hall b hb; omega) hpw)
    (by
      intro k hk
      rw [← List.map_cons] at hk
      obtain ⟨a, ha, rfl⟩ := List.mem_map.mp hk
      have := hall a ha; omega)
  simpa using this

/-! ### Valley order -/

/-- Slot of index `i` in the first half band (decreasing index). -/
def posDown (B : Band) (i : Nat) : Nat := B.base + (B.C - 1 - i) * (B.d / 2)

/-- First slot of index `i` in the second half band (increasing index). -/
def posUp (B : Band) (i : Nat) : Nat := B.base + B.C * (B.d / 2) + i * (B.d - B.d / 2)

private theorem band_split (B : Band) :
    B.C * (B.d / 2) + B.C * (B.d - B.d / 2) = B.C * B.d := by
  rw [← Nat.mul_add]; congr 1; omega

theorem txValley_posDown (B : Band) (i : Nat) (hd : 2 ≤ B.d) (hi : i < B.C) :
    txValley B i (posDown B i) = true := by
  have hw : 0 < B.d / 2 := by omega
  have h1 : (B.C - 1 - i + 1) * (B.d / 2) ≤ B.C * (B.d / 2) := Nat.mul_le_mul_right _ (by omega)
  rw [Nat.succ_mul] at h1
  have h2 := band_split B
  unfold txValley posDown
  rw [decide_eq_true_eq, Nat.add_sub_cancel_left]
  refine ⟨by omega, by omega, ?_⟩
  rw [ite_eq_left (by omega), Nat.mul_div_cancel _ hw]; omega

theorem txValley_posUp (B : Band) (i : Nat) (hd : 0 < B.d) (hi : i < B.C) :
    txValley B i (posUp B i) = true := by
  have hu : 0 < B.d - B.d / 2 := by omega
  have h1 : (i + 1) * (B.d - B.d / 2) ≤ B.C * (B.d - B.d / 2) := Nat.mul_le_mul_right _ hi
  rw [Nat.succ_mul] at h1
  have h2 := band_split B
  unfold txValley posUp
  rw [decide_eq_true_eq]
  refine ⟨by omega, by omega, ?_⟩
  rw [ite_eq_right (by omega)]
  have : B.base + B.C * (B.d / 2) + i * (B.d - B.d / 2) - B.base - B.C * (B.d / 2)
      = i * (B.d - B.d / 2) := by omega
  rw [this, Nat.mul_div_cancel _ hu]

/-- COVERAGE in the valley order: the slots of index `i` are exactly its
    `d / 2` slots of the first half band and its `d - d / 2` slots of the
    second. Every node keeps `d` data slots per superframe. -/
theorem txValley_iff (B : Band) (i q : Nat) (hd : 2 ≤ B.d) (hi : i < B.C) :
    txValley B i q = true ↔
      (posDown B i ≤ q ∧ q < posDown B i + B.d / 2) ∨
      (posUp B i ≤ q ∧ q < posUp B i + (B.d - B.d / 2)) := by
  have hw : 0 < B.d / 2 := by omega
  have hu : 0 < B.d - B.d / 2 := by omega
  have h1 : (B.C - 1 - i + 1) * (B.d / 2) ≤ B.C * (B.d / 2) := Nat.mul_le_mul_right _ (by omega)
  rw [Nat.succ_mul] at h1
  have h3 : (i + 1) * (B.d - B.d / 2) ≤ B.C * (B.d - B.d / 2) := Nat.mul_le_mul_right _ hi
  rw [Nat.succ_mul] at h3
  have h2 := band_split B
  unfold txValley posDown posUp
  rw [decide_eq_true_eq]
  by_cases hk : q - B.base < B.C * (B.d / 2)
  · rw [ite_eq_left hk]
    constructor
    · intro ⟨a, b, c⟩
      have hlt : (q - B.base) / (B.d / 2) < B.C :=
        Nat.div_lt_of_lt_mul (by rw [Nat.mul_comm]; exact hk)
      have hj : (q - B.base) / (B.d / 2) = B.C - 1 - i := by omega
      rw [div_eq_iff_range hw] at hj
      left; omega
    · intro h
      rcases h with ⟨a, b⟩ | ⟨a, b⟩
      · have hj : (q - B.base) / (B.d / 2) = B.C - 1 - i := by
          rw [div_eq_iff_range hw]; omega
        exact ⟨by omega, by omega, by omega⟩
      · omega
  · rw [ite_eq_right hk]
    constructor
    · intro ⟨a, b, c⟩
      rw [div_eq_iff_range hu] at c
      right; omega
    · intro h
      rcases h with ⟨a, b⟩ | ⟨a, b⟩
      · omega
      · refine ⟨by omega, by omega, ?_⟩
        rw [div_eq_iff_range hu]; omega

private theorem posDown_lt (B : Band) (hd : 2 ≤ B.d) {a b : Nat} (ha : a < B.C) (h : b < a) :
    posDown B a < posDown B b := by
  have hw : 0 < B.d / 2 := by omega
  have : (B.C - 1 - a) * (B.d / 2) < (B.C - 1 - b) * (B.d / 2) :=
    Nat.mul_lt_mul_of_pos_right (by omega) hw
  simp only [posDown]; omega

private theorem posDown_le (B : Band) (hd : 2 ≤ B.d) {a : Nat} (ha : a < B.C) :
    posDown B a + 1 ≤ B.base + B.C * (B.d / 2) := by
  have hw : 0 < B.d / 2 := by omega
  have h1 : (B.C - 1 - a + 1) * (B.d / 2) ≤ B.C * (B.d / 2) := Nat.mul_le_mul_right _ (by omega)
  rw [Nat.succ_mul] at h1
  simp only [posDown]; omega

private theorem posUp_lt (B : Band) (hd : 0 < B.d) {a b : Nat} (h : a < b) :
    posUp B a < posUp B b := by
  have hu : 0 < B.d - B.d / 2 := by omega
  have : a * (B.d - B.d / 2) < b * (B.d - B.d / 2) := Nat.mul_lt_mul_of_pos_right h hu
  simp only [posUp]; omega

private theorem posUp_le (B : Band) (hd : 0 < B.d) {a : Nat} (ha : a < B.C) :
    posUp B a + 1 ≤ B.base + B.C * B.d := by
  have hu : 0 < B.d - B.d / 2 := by omega
  have h1 : (a + 1) * (B.d - B.d / 2) ≤ B.C * (B.d - B.d / 2) := Nat.mul_le_mul_right _ ha
  rw [Nat.succ_mul] at h1
  have h2 := band_split B
  simp only [posUp]; omega

/-- VALLEY, UPLINK. A path with decreasing indices, packet ready before the
    data band: crossed inside the same superframe, inside the first half
    band. -/
theorem valley_decreasing_same (B : Band) (hd : 2 ≤ B.d) (hS : B.base + B.C * B.d ≤ B.S)
    (l : List Nat) (n p : Nat) (hpw : l.Pairwise (fun a b => b < a)) (hall : ∀ k ∈ l, k < B.C)
    (hne : l ≠ []) (hp : p ≤ B.base) :
    ∃ p', travel (fun _ => txValley B) B.S l (n, p) = (n, p') ∧ p < p' ∧
      p' ≤ B.base + B.C * (B.d / 2) := by
  have h2 := band_split B
  obtain ⟨k0, hk0⟩ := List.exists_mem_of_ne_nil l hne
  have hpos := posDown_le B hd (hall k0 hk0)
  obtain ⟨p', e, e1, e2⟩ := travel_same (fun _ => txValley B) B.S n (posDown B)
    (B.base + B.C * (B.d / 2) - 1) l p
    (List.Pairwise.imp_of_mem (fun {a b} ha _ h => posDown_lt B hd (hall a ha) h) hpw)
    (fun k hk => by
      have := posDown_le B hd (hall k hk)
      refine ⟨txValley_posDown B k hd (hall k hk), by omega, ?_, by omega⟩
      simp only [posDown]; omega) hne
  exact ⟨p', e, e1, by omega⟩

/-- VALLEY, DOWNLINK. A path with increasing indices, packet ready before the
    second half band: crossed inside the same superframe. Nothing is lost
    against the firmware's order. -/
theorem valley_increasing_same (B : Band) (hd : 0 < B.d) (hS : B.base + B.C * B.d ≤ B.S)
    (l : List Nat) (n p : Nat) (hpw : l.Pairwise (fun a b => a < b)) (hall : ∀ k ∈ l, k < B.C)
    (hne : l ≠ []) (hp : p ≤ B.base + B.C * (B.d / 2)) :
    ∃ p', travel (fun _ => txValley B) B.S l (n, p) = (n, p') ∧ p < p' ∧
      p' ≤ B.base + B.C * B.d := by
  obtain ⟨k0, hk0⟩ := List.exists_mem_of_ne_nil l hne
  have hpos := posUp_le B hd (hall k0 hk0)
  obtain ⟨p', e, e1, e2⟩ := travel_same (fun _ => txValley B) B.S n (posUp B)
    (B.base + B.C * B.d - 1) l p
    (hpw.imp (fun {a b} h => posUp_lt B hd h))
    (fun k hk => by
      have := posUp_le B hd (hall k hk)
      refine ⟨txValley_posUp B k hd (hall k hk), by omega, ?_, by omega⟩
      simp only [posUp]; omega) hne
  exact ⟨p', e, e1, by omega⟩

/-- VALLEY, ANY TREE PATH. A path that first climbs (decreasing indices) and
    then descends (increasing indices) is what joins two nodes of a tree
    through their common ancestor, and also a request to the manager followed
    by its answer. In the valley order it is crossed inside ONE superframe
    when the packet is ready before the data band. -/
theorem valley_tree_path_same (B : Band) (hd : 2 ≤ B.d) (hS : B.base + B.C * B.d ≤ B.S)
    (up down : List Nat) (n p : Nat)
    (hup : up.Pairwise (fun a b => b < a)) (hdown : down.Pairwise (fun a b => a < b))
    (hallu : ∀ k ∈ up, k < B.C) (halld : ∀ k ∈ down, k < B.C)
    (hne : up ≠ [] ∨ down ≠ []) (hp : p ≤ B.base) :
    ∃ p', travel (fun _ => txValley B) B.S (up ++ down) (n, p) = (n, p') ∧ p < p' ∧
      p' ≤ B.base + B.C * B.d := by
  have h2 := band_split B
  rw [travel_append]
  rcases up with _ | ⟨i, r⟩
  · have hne' : down ≠ [] := by rcases hne with h | h; exact absurd rfl h; exact h
    simp only [travel]
    exact valley_increasing_same B (by omega) hS down n p hdown halld hne' (by omega)
  · obtain ⟨p1, e, e1, e2⟩ :=
      valley_decreasing_same B hd hS (i :: r) n p hup hallu (by simp) hp
    rw [e]
    rcases down with _ | ⟨j, s⟩
    · exact ⟨p1, rfl, e1, by omega⟩
    · obtain ⟨p2, f, f1, f2⟩ :=
        valley_increasing_same B (by omega) hS (j :: s) n p1 hdown halld (by simp) e2
      exact ⟨p2, f, by omega, f2⟩

/-- VALLEY, ANY START, uplink: a packet that is ready at any moment of
    superframe `n` has reached the end of a decreasing path before the end of
    superframe `n + 1`. -/
theorem valley_decreasing_next (B : Band) (hd : 2 ≤ B.d) (hS : B.base + B.C * B.d ≤ B.S)
    (l : List Nat) (n p : Nat) (hpw : l.Pairwise (fun a b => b < a)) (hall : ∀ k ∈ l, k < B.C)
    (hne : l ≠ []) :
    (travel (fun _ => txValley B) B.S l (n, p)).1 ≤ n + 1 := by
  have h2 := band_split B
  have := travel_next (fun _ => txValley B) B.S n (posDown B) (B.base + B.C * (B.d / 2)) l p
    (List.Pairwise.imp_of_mem (fun {a b} ha _ h => posDown_lt B hd (hall a ha) h) hpw)
    (fun k hk => by
      have := posDown_le B hd (hall k hk)
      exact ⟨txValley_posDown B k hd (hall k hk), by omega, by omega⟩) hne
  omega

/-- VALLEY, ANY START, downlink. -/
theorem valley_increasing_next (B : Band) (hd : 0 < B.d) (hS : B.base + B.C * B.d ≤ B.S)
    (l : List Nat) (n p : Nat) (hpw : l.Pairwise (fun a b => a < b)) (hall : ∀ k ∈ l, k < B.C)
    (hne : l ≠ []) :
    (travel (fun _ => txValley B) B.S l (n, p)).1 ≤ n + 1 := by
  have := travel_next (fun _ => txValley B) B.S n (posUp B) (B.base + B.C * B.d) l p
    (hpw.imp (fun {a b} h => posUp_lt B hd h))
    (fun k hk => by
      have := posUp_le B hd (hall k hk)
      exact ⟨txValley_posUp B k hd (hall k hk), by omega, by omega⟩) hne
  omega

/-! ### The gain -/

/-- GAIN, uplink, any network size and any number of hops. Take a path of
    `hops` transmitters whose control indices decrease at every hop, and a
    packet ready before the data band of superframe `n`.
    - Firmware's order: it arrives in superframe `n + hops - 1`.
    - Valley order: it arrives in superframe `n`, inside the first half band.
    The valley order saves exactly `hops - 1` superframes. -/
theorem gain_valley_uplink (B : Band) (hd : 2 ≤ B.d) (hS : B.base + B.C * B.d ≤ B.S)
    (i : Nat) (rest : List Nat) (n p : Nat) (hpw : (i :: rest).Pairwise (fun a b => b < a))
    (hall : ∀ k ∈ i :: rest, k < B.C) (hp : p ≤ B.base) :
    (travel (fun _ => txAsc B) B.S (i :: rest) (n, p)).1 = n + rest.length ∧
    (travel (fun _ => txValley B) B.S (i :: rest) (n, p)).1 = n ∧
    (travel (fun _ => txValley B) B.S (i :: rest) (n, p)).2 ≤ B.base + B.C * (B.d / 2) := by
  obtain ⟨t, ht, a, _, _, _⟩ := asc_decreasing_exact B (by omega) hS rest i n p hpw hall
  obtain ⟨p', e, _, e2⟩ := valley_decreasing_same B hd hS (i :: rest) n p hpw hall (by simp) hp
  exact ⟨by rw [ht]; exact a (by omega), by rw [e], by rw [e]; exact e2⟩

/-- GAIN, uplink, worst case over the moment the packet is produced: the
    firmware's order needs at least `hops - 1` further superframes, the
    valley order at most one. -/
theorem gain_valley_uplink_any_start (B : Band) (hd : 2 ≤ B.d) (hS : B.base + B.C * B.d ≤ B.S)
    (i : Nat) (rest : List Nat) (n p : Nat) (hpw : (i :: rest).Pairwise (fun a b => b < a))
    (hall : ∀ k ∈ i :: rest, k < B.C) :
    n + rest.length ≤ (travel (fun _ => txAsc B) B.S (i :: rest) (n, p)).1 ∧
    (travel (fun _ => txValley B) B.S (i :: rest) (n, p)).1 ≤ n + 1 :=
  ⟨asc_decreasing_lower B (by omega) hS i rest n p hpw hall,
   valley_decreasing_next B hd hS (i :: rest) n p hpw hall (by simp)⟩

/-- The delay in slots, uplink, packet ready before the data band. Firmware's
    order: at least `(hops - 1) * S` slots. Valley order: fewer than `S`
    slots, in fact at most the sync and control bands plus half the data
    band. -/
theorem gain_valley_uplink_slots (B : Band) (hd : 2 ≤ B.d) (hS : B.base + B.C * B.d ≤ B.S)
    (i : Nat) (rest : List Nat) (n p : Nat) (hpw : (i :: rest).Pairwise (fun a b => b < a))
    (hall : ∀ k ∈ i :: rest, k < B.C) (hp : p ≤ B.base) :
    rest.length * B.S + B.base < absT B.S (travel (fun _ => txAsc B) B.S (i :: rest) (n, p))
        - absT B.S (n, p) + p ∧
    absT B.S (travel (fun _ => txValley B) B.S (i :: rest) (n, p)) - absT B.S (n, p)
        ≤ B.base + B.C * (B.d / 2) := by
  obtain ⟨t, ht, _, _, c, _⟩ := asc_decreasing_exact B (by omega) hS rest i n p hpw hall
  obtain ⟨g1, g2, g3⟩ := gain_valley_uplink B hd hS i rest n p hpw hall hp
  rw [ht] at g1
  simp only [absT, ht, g1, g2, Nat.add_mul]
  constructor <;> omega

end LoRaMesher.SlotOpt
