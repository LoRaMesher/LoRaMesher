/-
  LoRaMesher.SlotOpt.Order
  The slot table with the order of the data band left open.

  In the firmware (slot_scheduler.cpp:299-313, commit 6f8ef0a) data slot `k`
  belongs to control index `k / default_data_slots`. Here that one line is a
  parameter `own : Nat → UInt8`. Everything else of `FillSlotTableLocked` is
  kept. The firmware's table is the instance `own = dataControlIndex ctx`
  (`slotAtW_baseline`).

  What is proven for EVERY owner map: the loops write the closed form
  (`fillW_eq`), the table keeps its length, exclusion (`tx_exclusionW`),
  listening (`control_tx_heardW`, `data_tx_heardW`). So a change of order
  keeps these properties as long as all nodes use the same map.

  Two concrete maps, written with the C++ integer widths:
  `ownDesc` (reversed band) and `ownValley` (two half bands: first the indices
  in decreasing order, then in increasing order).
-/
import LoRaMesher.Slots.Agreement

namespace LoRaMesher.SlotOpt

open LoRaMesher.Slots

/-! ### The table with an open owner map -/

/-- Phase 3 body (slot_scheduler.cpp:301-312) with the owner of data slot `k`
    given by `own k`. -/
def dataSlotW (own : Nat → UInt8) (ctx : Ctx) (nodes : List NodeView) (k : Nat) :
    SlotType × Addr :=
  let ci := own k
  if ci == ctx.myIdx then (.tx, ctx.nodeAddress)
  else
    let owner := findDataSlotOwner ctx nodes ci
    if owner != 0 then (.rx, owner) else (.sleep, 0)

/-- `FillSlotTableLocked` with three open loop bodies. -/
def fillG (mk1 mk2 mk3 : Nat → SlotType × Addr) (plan : Plan) : List SlotAllocation :=
  let sc := plan.slotCount.toNat
  let t1 := phaseLoop sc mk1 plan.syncBeacon.toNat 0 []
  let t2 := phaseLoop sc mk2 plan.control.toNat 0 t1
  let t3 := phaseLoop sc mk3 plan.totalData.toNat 0 t2
  let remaining := if t3.length < sc then sc - t3.length else 0
  let discoveryReserve := min plan.discovery.toNat remaining
  let sleepToWrite := remaining - discoveryReserve
  let t4 := plainLoop (.sleep, 0) sleepToWrite t3
  plainLoop (.discoveryRx, 0) discoveryReserve t4

/-- Closed form of `fillG`. -/
def slotAtG (mk1 mk2 mk3 : Nat → SlotType × Addr) (plan : Plan) (pos : Nat) : SlotAllocation :=
  let L := layout plan
  if pos < L.n1 then mkSlot pos (mk1 pos)
  else if pos < L.n1 + L.n2 then mkSlot pos (mk2 (pos - L.n1))
  else if pos < L.n1 + L.n2 + L.n3 then mkSlot pos (mk3 (pos - (L.n1 + L.n2)))
  else if pos < L.n1 + L.n2 + L.n3 + L.sl then mkSlot pos (.sleep, 0)
  else mkSlot pos (.discoveryRx, 0)

/-- The five loops write the closed form, whatever the three loop bodies. -/
theorem fillG_eq (mk1 mk2 mk3 : Nat → SlotType × Addr) (plan : Plan) :
    fillG mk1 mk2 mk3 plan
      = (List.range' 0 plan.slotCount.toNat).map (slotAtG mk1 mk2 mk3 plan) := by
  unfold fillG
  simp only [phaseLoop_eq, plainLoop_eq, List.length_append, List.length_map, List.length_range',
    List.length_nil, List.nil_append, Nat.zero_add, Nat.sub_zero]
  generalize hsc : plan.slotCount.toNat = sc
  generalize hS : plan.syncBeacon.toNat = S
  generalize hC : plan.control.toNat = C
  generalize hD : plan.totalData.toNat = D
  generalize hdisc : plan.discovery.toNat = disc
  have hL1 : (layout plan).n1 = min S sc := by simp [layout, hsc, hS]
  have hL2 : (layout plan).n2 = min C (sc - min S sc) := by simp [layout, hsc, hS, hC]
  have hL3 : (layout plan).n3 = min D (sc - (min S sc + min C (sc - min S sc))) := by
    simp [layout, hsc, hS, hC, hD]
  have hL4 : (layout plan).sl
      = sc - (min S sc + min C (sc - min S sc) + min D (sc - (min S sc + min C (sc - min S sc))))
        - min disc (sc - (min S sc + min C (sc - min S sc)
            + min D (sc - (min S sc + min C (sc - min S sc))))) := by
    simp [layout, hsc, hS, hC, hD, hdisc]
  generalize hn1 : min S sc = n1 at *
  generalize hn2 : min C (sc - n1) = n2 at *
  generalize hn3 : min D (sc - (n1 + n2)) = n3 at *
  have hrem : (if n1 + n2 + n3 < sc then sc - (n1 + n2 + n3) else 0) = sc - (n1 + n2 + n3) := by
    split <;> omega
  rw [hrem]
  generalize hdr : min disc (sc - (n1 + n2 + n3)) = dr at *
  generalize hsl : sc - (n1 + n2 + n3) - dr = sl at *
  have hsplit : sc = n1 + (n2 + (n3 + (sl + dr))) := by omega
  have e1 : (List.range' 0 n1).map (fun pos => mkSlot pos (mk1 pos))
      = (List.range' 0 n1).map (slotAtG mk1 mk2 mk3 plan) := by
    apply List.map_congr_left; intro a ha; rw [List.mem_range'_1] at ha
    simp only [slotAtG, hL1, hL2, hL3, hL4]; rw [ite_eq_left (by omega)]
  have e2 : (List.range' n1 n2).map (fun pos => mkSlot pos (mk2 (pos - n1)))
      = (List.range' n1 n2).map (slotAtG mk1 mk2 mk3 plan) := by
    apply List.map_congr_left; intro a ha; rw [List.mem_range'_1] at ha
    simp only [slotAtG, hL1, hL2, hL3, hL4]; rw [ite_eq_right (by omega), ite_eq_left (by omega)]
  have e3 : (List.range' (n1 + n2) n3).map (fun pos => mkSlot pos (mk3 (pos - (n1 + n2))))
      = (List.range' (n1 + n2) n3).map (slotAtG mk1 mk2 mk3 plan) := by
    apply List.map_congr_left; intro a ha; rw [List.mem_range'_1] at ha
    simp only [slotAtG, hL1, hL2, hL3, hL4]
    rw [ite_eq_right (by omega), ite_eq_right (by omega), ite_eq_left (by omega)]
  have e4 : (List.range' (n1 + n2 + n3) sl).map (fun pos => mkSlot pos (SlotType.sleep, (0 : Addr)))
      = (List.range' (n1 + n2 + n3) sl).map (slotAtG mk1 mk2 mk3 plan) := by
    apply List.map_congr_left; intro a ha; rw [List.mem_range'_1] at ha
    simp only [slotAtG, hL1, hL2, hL3, hL4]
    rw [ite_eq_right (by omega), ite_eq_right (by omega), ite_eq_right (by omega),
      ite_eq_left (by omega)]
  have e5 : (List.range' (n1 + n2 + n3 + sl) dr).map
        (fun pos => mkSlot pos (SlotType.discoveryRx, (0 : Addr)))
      = (List.range' (n1 + n2 + n3 + sl) dr).map (slotAtG mk1 mk2 mk3 plan) := by
    apply List.map_congr_left; intro a ha; rw [List.mem_range'_1] at ha
    simp only [slotAtG, hL1, hL2, hL3, hL4]
    rw [ite_eq_right (by omega), ite_eq_right (by omega), ite_eq_right (by omega),
      ite_eq_right (by omega)]
  rw [e1, e2, e3, e4, e5, hsplit]
  simp only [← List.map_append, List.append_assoc]
  congr 1
  rw [← List.range'_append_1, ← List.range'_append_1, ← List.range'_append_1,
    ← List.range'_append_1]
  simp [Nat.add_assoc]

/-- `FillSlotTableLocked` with the data band order `own`. -/
def fillSlotTableW (own : Nat → UInt8) (ctx : Ctx) (nodes : List NodeView) (plan : Plan)
    (hop : UInt8) : List SlotAllocation :=
  fillG (syncSlot ctx hop) (controlSlot ctx) (dataSlotW own ctx nodes) plan

/-- Content of slot `pos` with the data band order `own`. -/
def slotAtW (own : Nat → UInt8) (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8)
    (pos : Nat) : SlotAllocation :=
  slotAtG (syncSlot ctx hop) (controlSlot ctx) (dataSlotW own ctx nodes) plan pos

/-- The modified loops write the closed form: the table can still be read
    slot by slot. -/
theorem fillW_eq (own : Nat → UInt8) (ctx : Ctx) (nodes : List NodeView) (plan : Plan)
    (hop : UInt8) :
    fillSlotTableW own ctx nodes plan hop
      = (List.range' 0 plan.slotCount.toNat).map (slotAtW own ctx nodes plan hop) :=
  fillG_eq _ _ _ plan

/-- The table keeps its length: a change of order cannot write out of the
    table. -/
theorem tableW_length (own : Nat → UInt8) (ctx : Ctx) (nodes : List NodeView) (plan : Plan)
    (hop : UInt8) : (fillSlotTableW own ctx nodes plan hop).length = plan.slotCount.toNat := by
  simp [fillW_eq]

/-- The firmware's table is the instance `own k = k / default_data_slots`. -/
theorem slotAtW_baseline (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8) :
    slotAtW (dataControlIndex ctx) ctx nodes plan hop = slotAt ctx nodes plan hop := rfl

theorem fillW_baseline (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8) :
    fillSlotTableW (dataControlIndex ctx) ctx nodes plan hop = fillSlotTable ctx nodes plan hop :=
  rfl

/-! ### Slot types -/

theorem dataSlotW_type (own : Nat → UInt8) (ctx : Ctx) (nodes : List NodeView) (k : Nat) :
    (dataSlotW own ctx nodes k).1 = .tx ∨ (dataSlotW own ctx nodes k).1 = .rx ∨
    (dataSlotW own ctx nodes k).1 = .sleep := by
  simp only [dataSlotW]; repeat' split
  all_goals simp

/-- The control band does not depend on the data band order. -/
theorem controlTxW_iff (own : Nat → UInt8) (ctx : Ctx) (nodes : List NodeView) (plan : Plan)
    (hop : UInt8) (pos : Nat) :
    (slotAtW own ctx nodes plan hop pos).type = .controlTx ↔
      (layout plan).n1 ≤ pos ∧ pos < (layout plan).n1 + (layout plan).n2 ∧
      ctx.myIdx ≠ 0xFF ∧ pos - (layout plan).n1 = ctx.myIdx.toNat ∧ ctx.networkManager ≠ 0 := by
  simp only [slotAtW, slotAtG]
  split
  · rename_i h
    have := syncSlot_type ctx hop pos
    simp only [mkSlot]
    constructor
    · intro e; rw [e] at this; simp at this
    · intro ⟨h1, _⟩; omega
  · split
    · rename_i h1 h2
      simp only [mkSlot, controlSlot]
      split <;> rename_i h3
      · simp only [Bool.and_eq_true, bne_iff_ne, ne_eq, decide_eq_true_eq] at h3
        simp only [true_iff]
        exact ⟨by omega, h2, h3.1.1, h3.1.2, h3.2⟩
      · simp only [Bool.and_eq_true, bne_iff_ne, ne_eq, decide_eq_true_eq] at h3
        simp only [reduceCtorEq, false_iff]
        intro ⟨_, _, a, b, c⟩; exact h3 ⟨⟨a, b⟩, c⟩
    · split
      · rename_i h1 h2 h3
        have := dataSlotW_type own ctx nodes (pos - ((layout plan).n1 + (layout plan).n2))
        simp only [mkSlot]
        constructor
        · intro e; rw [e] at this; simp at this
        · intro ⟨_, h4, _⟩; omega
      · split <;> rename_i h1 h2 h3 h4 <;> simp only [mkSlot, reduceCtorEq, false_iff] <;>
          intro ⟨_, h5, _⟩ <;> omega

/-- A data TX slot is a data slot that the owner map gives to this node. -/
theorem dataTxW_iff (own : Nat → UInt8) (ctx : Ctx) (nodes : List NodeView) (plan : Plan)
    (hop : UInt8) (pos : Nat) :
    (slotAtW own ctx nodes plan hop pos).type = .tx ↔
      (layout plan).n1 + (layout plan).n2 ≤ pos ∧
      pos < (layout plan).n1 + (layout plan).n2 + (layout plan).n3 ∧
      own (pos - ((layout plan).n1 + (layout plan).n2)) = ctx.myIdx := by
  simp only [slotAtW, slotAtG]
  split
  · rename_i h
    have := syncSlot_type ctx hop pos
    simp only [mkSlot]
    constructor
    · intro e; rw [e] at this; simp at this
    · intro ⟨h1, _⟩; omega
  · split
    · rename_i h1 h2
      have := controlSlot_type ctx (pos - (layout plan).n1)
      simp only [mkSlot]
      constructor
      · intro e; rw [e] at this; simp at this
      · intro ⟨h1, _⟩; omega
    · split
      · rename_i h1 h2 h3
        simp only [mkSlot, dataSlotW]
        split <;> rename_i h4
        · simp only [beq_iff_eq] at h4
          simp only [true_iff]; exact ⟨by omega, h3, h4⟩
        · simp only [beq_iff_eq] at h4
          split <;> simp only [reduceCtorEq, false_iff] <;> intro ⟨_, _, a⟩ <;> exact h4 a
      · split <;> rename_i h1 h2 h3 h4 <;> simp only [mkSlot, reduceCtorEq, false_iff] <;>
          intro ⟨_, h5, _⟩ <;> omega

/-! ### Exclusion and listening hold for every common owner map -/

/-- Exclusion. Two nodes with the same band sizes, the same owner map and
    different control indices never both transmit in a control or data slot.
    Nothing is assumed about the owner map itself, nor about the routing
    tables. -/
theorem tx_exclusionW (own : Nat → UInt8) (ctxA ctxB : Ctx) (nodesA nodesB : List NodeView)
    (plan : Plan) (hopA hopB : UInt8) (hidx : ctxA.myIdx ≠ ctxB.myIdx) (pos : Nat)
    (hA : (slotAtW own ctxA nodesA plan hopA pos).type = .controlTx ∨
          (slotAtW own ctxA nodesA plan hopA pos).type = .tx)
    (hB : (slotAtW own ctxB nodesB plan hopB pos).type = .controlTx ∨
          (slotAtW own ctxB nodesB plan hopB pos).type = .tx) : False := by
  simp only [controlTxW_iff, dataTxW_iff] at hA hB
  rcases hA with ⟨a1, a2, a3, a4, a5⟩ | ⟨a1, a2, a3⟩ <;>
    rcases hB with ⟨b1, b2, b3, b4, b5⟩ | ⟨b1, b2, b3⟩
  · exact hidx (UInt8.toNat_inj.mp (by omega))
  · omega
  · omega
  · exact hidx (by rw [← a3, ← b3])

/-- Listening, control band: unchanged by the data band order. -/
theorem control_tx_heardW (own : Nat → UInt8) (ctxA ctxB : Ctx) (nodesA nodesB : List NodeView)
    (plan : Plan) (hopA hopB : UInt8) (hidx : ctxA.myIdx ≠ ctxB.myIdx) (pos : Nat)
    (hA : (slotAtW own ctxA nodesA plan hopA pos).type = .controlTx) :
    (slotAtW own ctxB nodesB plan hopB pos).type = .controlRx := by
  rw [controlTxW_iff] at hA
  obtain ⟨a1, a2, a3, a4, a5⟩ := hA
  simp only [slotAtW, slotAtG]
  rw [ite_eq_right (by omega), ite_eq_left (by omega)]
  simp only [mkSlot, controlSlot]
  rw [ite_eq_right]
  simp only [Bool.and_eq_true, bne_iff_ne, ne_eq, decide_eq_true_eq, not_and, Decidable.not_not]
  intro ⟨_, h⟩
  exact absurd (UInt8.toNat_inj.mp (by omega)) hidx

/-- Listening, data band: wherever node A has a data TX slot, a node B with
    the same bands and the same owner map that hears A as the only claimant
    of A's index has RX with A as the target. -/
theorem data_tx_heardW (own : Nat → UInt8) (ctxA ctxB : Ctx) (nodesA nodesB : List NodeView)
    (plan : Plan) (hopA hopB : UInt8) (hidx : ctxA.myIdx ≠ ctxB.myIdx)
    (haddr : ctxA.nodeAddress ≠ 0)
    (hall : ∀ m ∈ nodesB, m.heard = true → effIdx ctxB m = ctxA.myIdx → m.addr = ctxA.nodeAddress)
    (hex : ∃ m ∈ nodesB, m.heard = true ∧ effIdx ctxB m = ctxA.myIdx) (pos : Nat)
    (hA : (slotAtW own ctxA nodesA plan hopA pos).type = .tx) :
    slotAtW own ctxB nodesB plan hopB pos = mkSlot pos (.rx, ctxA.nodeAddress) := by
  rw [dataTxW_iff] at hA
  obtain ⟨a1, a2, a3⟩ := hA
  simp only [slotAtW, slotAtG]
  rw [ite_eq_right (by omega), ite_eq_right (by omega), ite_eq_left (by omega)]
  simp only [dataSlotW, a3,
    owner_of_unique_claimant ctxB nodesB ctxA.myIdx ctxA.nodeAddress hall hex]
  rw [ite_eq_right (by simpa using hidx), ite_eq_left (by simpa using haddr)]

/-- The table depends on the plan only through the bands written (and
    through the owner map). -/
theorem slotAtW_congr_layout (own : Nat → UInt8) (ctx : Ctx) (nodes : List NodeView)
    (p q : Plan) (hop : UInt8) (h : layout p = layout q) :
    slotAtW own ctx nodes p hop = slotAtW own ctx nodes q hop := by
  funext pos; simp only [slotAtW, slotAtG, h]

/-! ### Two owner maps, with the integer widths of the C++ -/

/-- Reversed band. Proposed C++ for slot_scheduler.cpp:301-302:
    `static_cast<uint8_t>(plan.control_slots - 1 - k / ctx.default_data_slots)`,
    the subtraction in `uint16_t` like `k`. -/
def ownDesc (ctx : Ctx) (control : UInt8) (k : Nat) : UInt8 :=
  (control.toUInt16 - 1 - k.toUInt16 / ctx.defData.toUInt16).toUInt8

/-- Two half bands ("valley"). Each index gets `down = default_data_slots / 2`
    slots in a first half band laid out by DECREASING index, then
    `up = default_data_slots - down` slots in a second half band laid out by
    increasing index. Proposed C++ for slot_scheduler.cpp:301-302:

    ```
    const uint16_t down = ctx.default_data_slots / 2;
    const uint16_t up = ctx.default_data_slots - down;
    const uint16_t down_band = plan.control_slots * down;
    uint8_t control_index = (k < down_band)
        ? static_cast<uint8_t>(plan.control_slots - 1 - k / down)
        : static_cast<uint8_t>((k - down_band) / up);
    ```

    With `default_data_slots = 1` the first half band is empty and the layout
    is the firmware's. -/
def ownValley (ctx : Ctx) (control : UInt8) (k : Nat) : UInt8 :=
  let down : UInt16 := ctx.defData.toUInt16 / 2
  let up : UInt16 := ctx.defData.toUInt16 - down
  let downBand : UInt16 := control.toUInt16 * down
  if k.toUInt16 < downBand then (control.toUInt16 - 1 - k.toUInt16 / down).toUInt8
  else ((k.toUInt16 - downBand) / up).toUInt8

/-- Both maps are computed from two network-wide values only: the control
    band size (the beacon's node count) and `default_data_slots`. Two nodes
    that agree on them use the same map. -/
theorem ownDesc_agree (a b : Ctx) (c : UInt8) (h : a.defData = b.defData) :
    ownDesc a c = ownDesc b c := by
  funext k; simp only [ownDesc, h]

theorem ownValley_agree (a b : Ctx) (c : UInt8) (h : a.defData = b.defData) :
    ownValley a c = ownValley b c := by
  funext k; simp only [ownValley, h]

private theorem mul_lt_65536 {a b : Nat} (ha : a < 256) (hb : b < 256) : a * b < 65536 :=
  Nat.lt_of_le_of_lt (Nat.mul_le_mul (Nat.le_of_lt_succ ha) (Nat.le_of_lt_succ hb)) (by decide)

/-- Exact value of the reversed map inside the band: no cast loses a bit. -/
theorem ownDesc_toNat (ctx : Ctx) (c : UInt8) (k : Nat)
    (hk : k < c.toNat * ctx.defData.toNat) :
    (ownDesc ctx c k).toNat = c.toNat - 1 - k / ctx.defData.toNat := by
  have hc := c.toNat_lt
  have hd := ctx.defData.toNat_lt
  have hmul := mul_lt_65536 hc hd
  have hdiv : k / ctx.defData.toNat < c.toNat := Nat.div_lt_of_lt_mul (by rw [Nat.mul_comm]; exact hk)
  have h1 : (c.toUInt16 - 1 - k.toUInt16 / ctx.defData.toUInt16).toNat
      = c.toNat - 1 - k / ctx.defData.toNat := by
    have e : (k.toUInt16 / ctx.defData.toUInt16).toNat = k / ctx.defData.toNat := by
      simp only [UInt16.toNat_div, UInt8.toNat_toUInt16, Nat.toUInt16, UInt16.toNat_ofNat']
      rw [Nat.mod_eq_of_lt (show k < 2 ^ 16 by omega)]
    have e1 : (c.toUInt16 - 1).toNat = c.toNat - 1 := by
      rw [UInt16.toNat_sub_of_le]
      · simp
      · simp only [UInt16.le_iff_toNat_le, UInt8.toNat_toUInt16]
        show 1 ≤ c.toNat
        omega
    rw [UInt16.toNat_sub_of_le, e, e1]
    simp only [UInt16.le_iff_toNat_le, e, e1]; omega
  simp only [ownDesc, UInt16.toNat_toUInt8, h1]
  exact Nat.mod_eq_of_lt
    (Nat.lt_of_le_of_lt (Nat.sub_le _ _) (Nat.lt_of_le_of_lt (Nat.sub_le _ _) (by omega)))

/-- Exact value of the valley map inside the band. -/
theorem ownValley_toNat (ctx : Ctx) (c : UInt8) (k : Nat)
    (hk : k < c.toNat * ctx.defData.toNat) :
    (ownValley ctx c k).toNat
      = if k < c.toNat * (ctx.defData.toNat / 2) then c.toNat - 1 - k / (ctx.defData.toNat / 2)
        else (k - c.toNat * (ctx.defData.toNat / 2))
              / (ctx.defData.toNat - ctx.defData.toNat / 2) := by
  have hc := c.toNat_lt
  have hd := ctx.defData.toNat_lt
  have hmul := mul_lt_65536 hc hd
  generalize hw : ctx.defData.toNat / 2 = w
  have hwd : w ≤ ctx.defData.toNat := by omega
  have hcw : c.toNat * w ≤ c.toNat * ctx.defData.toNat := Nat.mul_le_mul_left _ hwd
  have edown : (ctx.defData.toUInt16 / 2).toNat = w := by
    simp only [UInt16.toNat_div, UInt8.toNat_toUInt16, ← hw]; rfl
  have eup : (ctx.defData.toUInt16 - ctx.defData.toUInt16 / 2).toNat = ctx.defData.toNat - w := by
    rw [UInt16.toNat_sub_of_le]
    · rw [edown]; simp
    · simp only [UInt16.le_iff_toNat_le, edown, UInt8.toNat_toUInt16]; exact hwd
  have eband : (c.toUInt16 * (ctx.defData.toUInt16 / 2)).toNat = c.toNat * w := by
    simp only [UInt16.toNat_mul, edown, UInt8.toNat_toUInt16]
    exact Nat.mod_eq_of_lt (by omega)
  have ek : k.toUInt16.toNat = k := by
    simp only [Nat.toUInt16, UInt16.toNat_ofNat']; exact Nat.mod_eq_of_lt (by omega)
  simp only [ownValley]
  split <;> rename_i hlt
  · simp only [UInt16.lt_iff_toNat_lt, eband, ek] at hlt
    rw [ite_eq_left hlt]
    have hdiv : k / w < c.toNat := Nat.div_lt_of_lt_mul (by rw [Nat.mul_comm]; exact hlt)
    have e : (k.toUInt16 / (ctx.defData.toUInt16 / 2)).toNat = k / w := by
      simp only [UInt16.toNat_div, edown, ek]
    have e1 : (c.toUInt16 - 1).toNat = c.toNat - 1 := by
      rw [UInt16.toNat_sub_of_le]
      · simp
      · simp only [UInt16.le_iff_toNat_le, UInt8.toNat_toUInt16]
        show 1 ≤ c.toNat
        omega
    have h1 : (c.toUInt16 - 1 - k.toUInt16 / (ctx.defData.toUInt16 / 2)).toNat
        = c.toNat - 1 - k / w := by
      rw [UInt16.toNat_sub_of_le, e, e1]
      simp only [UInt16.le_iff_toNat_le, e, e1]; omega
    simp only [UInt16.toNat_toUInt8, h1]
    exact Nat.mod_eq_of_lt
      (Nat.lt_of_le_of_lt (Nat.sub_le _ _) (Nat.lt_of_le_of_lt (Nat.sub_le _ _) (by omega)))
  · simp only [UInt16.lt_iff_toNat_lt, eband, ek, Nat.not_lt] at hlt
    rw [ite_eq_right (by omega)]
    have hsub : (k.toUInt16 - c.toUInt16 * (ctx.defData.toUInt16 / 2)).toNat = k - c.toNat * w := by
      rw [UInt16.toNat_sub_of_le, ek, eband]
      simp only [UInt16.le_iff_toNat_le, ek, eband]; exact hlt
    have h1 : ((k.toUInt16 - c.toUInt16 * (ctx.defData.toUInt16 / 2))
        / (ctx.defData.toUInt16 - ctx.defData.toUInt16 / 2)).toNat
        = (k - c.toNat * w) / (ctx.defData.toNat - w) := by
      simp only [UInt16.toNat_div, hsub, eup]
    have hlt2 : k - c.toNat * w < (ctx.defData.toNat - w) * c.toNat := by
      have e : (ctx.defData.toNat - w) * c.toNat = c.toNat * ctx.defData.toNat - c.toNat * w := by
        rw [Nat.sub_mul, Nat.mul_comm ctx.defData.toNat, Nat.mul_comm w]
      rw [e]; omega
    have hle : (k - c.toNat * w) / (ctx.defData.toNat - w) < c.toNat :=
      Nat.div_lt_of_lt_mul hlt2
    simp only [UInt16.toNat_toUInt8, h1]; exact Nat.mod_eq_of_lt (by omega)

/-! ### Agreement: the manager and a follower still build the same table -/

/-- A follower that received the manager's beacon holds the manager's control
    band size. -/
theorem nm_follower_control_agree (nm f : Ctx) (nn nf : List NodeView) (fn ff : FloatInputs)
    (hf : f.networkManager ≠ f.nodeAddress)
    (hcount : f.beaconNodeCount = (computeBandSizes nm nn fn).control)
    (hmax : f.maxNodes = nm.maxNodes) :
    (computeBandSizes f nf ff).control = (computeBandSizes nm nn fn).control := by
  apply UInt8.toNat_inj.mp
  have h1 : (computeBandSizes f nf ff).control = controlSlots f nf := rfl
  rw [h1, control_follower f nf hf, hcount, hmax]
  have := control_le_maxNodes nm nn
  simp only [computeBandSizes]; omega

/-- Exclusion across a network that agrees on the beacon values, for the
    valley order: the manager and any follower with another control index
    never both transmit in a control or data slot. Same hypotheses as
    `nm_follower_exclusion` of the firmware's layout, no extra input. -/
theorem nm_follower_exclusion_valley (nm f : Ctx) (nn nf : List NodeView) (fn ff : FloatInputs)
    (hopN hopF : UInt8)
    (hf : f.networkManager ≠ f.nodeAddress) (hcf : f.networkCreator = false)
    (hcn : nm.networkCreator = true) (hdepth : f.depth = nm.depth)
    (hcount : f.beaconNodeCount = (computeBandSizes nm nn fn).control)
    (hslots : f.slotsPerSuperframe.toNat = (computeBandSizes nm nn fn).slotCount.toNat)
    (hmax : f.maxNodes = nm.maxNodes) (hmd : f.maxData = nm.maxData)
    (hdd : f.defData = nm.defData) (hidx : nm.myIdx ≠ f.myIdx) (pos : Nat)
    (hN : let p := computeBandSizes nm nn fn
          (slotAtW (ownValley nm p.control) nm nn p hopN pos).type = .controlTx ∨
          (slotAtW (ownValley nm p.control) nm nn p hopN pos).type = .tx)
    (hF : let p := computeBandSizes f nf ff
          (slotAtW (ownValley f p.control) f nf p hopF pos).type = .controlTx ∨
          (slotAtW (ownValley f p.control) f nf p hopF pos).type = .tx) : False := by
  simp only at hN hF
  rw [nm_follower_control_agree nm f nn nf fn ff hf hcount hmax,
    ownValley_agree f nm _ hdd,
    slotAtW_congr_layout _ f nf _ _ hopF
      (nm_follower_layout_agree nm f nn nf fn ff hf hcf hcn hdepth hcount hslots hmax hmd hdd)]
    at hF
  exact tx_exclusionW _ nm f nn nf _ hopN hopF hidx pos hN hF

/-- The same for the reversed order. -/
theorem nm_follower_exclusion_desc (nm f : Ctx) (nn nf : List NodeView) (fn ff : FloatInputs)
    (hopN hopF : UInt8)
    (hf : f.networkManager ≠ f.nodeAddress) (hcf : f.networkCreator = false)
    (hcn : nm.networkCreator = true) (hdepth : f.depth = nm.depth)
    (hcount : f.beaconNodeCount = (computeBandSizes nm nn fn).control)
    (hslots : f.slotsPerSuperframe.toNat = (computeBandSizes nm nn fn).slotCount.toNat)
    (hmax : f.maxNodes = nm.maxNodes) (hmd : f.maxData = nm.maxData)
    (hdd : f.defData = nm.defData) (hidx : nm.myIdx ≠ f.myIdx) (pos : Nat)
    (hN : let p := computeBandSizes nm nn fn
          (slotAtW (ownDesc nm p.control) nm nn p hopN pos).type = .controlTx ∨
          (slotAtW (ownDesc nm p.control) nm nn p hopN pos).type = .tx)
    (hF : let p := computeBandSizes f nf ff
          (slotAtW (ownDesc f p.control) f nf p hopF pos).type = .controlTx ∨
          (slotAtW (ownDesc f p.control) f nf p hopF pos).type = .tx) : False := by
  simp only at hN hF
  rw [nm_follower_control_agree nm f nn nf fn ff hf hcount hmax,
    ownDesc_agree f nm _ hdd,
    slotAtW_congr_layout _ f nf _ _ hopF
      (nm_follower_layout_agree nm f nn nf fn ff hf hcf hcn hdepth hcount hslots hmax hmd hdd)]
    at hF
  exact tx_exclusionW _ nm f nn nf _ hopN hopF hidx pos hN hF

end LoRaMesher.SlotOpt
