/-
  LoRaMesher.Slots.Properties
  Properties of the slot table built by `FillSlotTableLocked`
  (slot_scheduler.cpp:247-329): bounds, coverage, exclusion, listening.
-/
import LoRaMesher.Slots.Fill

namespace LoRaMesher.Slots

/-! ### Bounds -/

/-- The table has exactly `slot_count_` entries: every loop of the fill
    stops at `slot_count_`, including the two that do not test it. -/
theorem table_length (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8) :
    (fillSlotTable ctx nodes plan hop).length = plan.slotCount.toNat := by
  simp [fill_eq]

/-- Entry `i` of the table is `slotAt i`. -/
theorem table_get (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8) (i : Nat)
    (h : i < plan.slotCount.toNat) :
    (fillSlotTable ctx nodes plan hop)[i]? = some (slotAt ctx nodes plan hop i) := by
  simp [fill_eq, h]

/-- No write outside `slot_table_`: a rebuild writes at most 255 of the 256
    entries, whatever the configuration, the routing table and the beacon. -/
theorem rebuild_in_bounds (ctx : Ctx) (nodes : List NodeView) (fl : FloatInputs) (hop : UInt8) :
    (rebuild ctx nodes fl hop).length ≤ 255 ∧ (rebuild ctx nodes fl hop).length < kMaxSlots := by
  have := slotCount_le_255 ctx nodes fl
  simp only [rebuild, table_length, kMaxSlots]; omega

/-- `slot_number` is the position (the narrowing to 16 bits loses nothing). -/
theorem slotNumber_eq (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8) (i : Nat)
    (h : i < 65536) : (slotAt ctx nodes plan hop i).slotNumber.toNat = i := by
  have e : ∀ ta, (mkSlot i ta).slotNumber.toNat = i := by
    intro ta; simp only [mkSlot, Nat.toUInt16, UInt16.toNat_ofNat']; omega
  simp only [slotAt]; repeat' split
  all_goals exact e _

/-- The bands written partition the superframe. -/
theorem layout_sum (plan : Plan) :
    let L := layout plan
    L.n1 + L.n2 + L.n3 + L.sl + L.dr = plan.slotCount.toNat ∧
    L.n1 ≤ plan.syncBeacon.toNat ∧ L.n2 ≤ plan.control.toNat ∧ L.n3 ≤ plan.totalData.toNat ∧
    L.dr ≤ plan.discovery.toNat := by
  simp only [layout]; omega

/-- When the active bands fit in the superframe nothing is cut. -/
theorem layout_fits (plan : Plan)
    (h : plan.syncBeacon.toNat + plan.control.toNat + plan.totalData.toNat
          + plan.discovery.toNat ≤ plan.slotCount.toNat) :
    let L := layout plan
    L.n1 = plan.syncBeacon.toNat ∧ L.n2 = plan.control.toNat ∧ L.n3 = plan.totalData.toNat ∧
    L.dr = plan.discovery.toNat := by
  simp only [layout]; omega

/-! ### Where each slot type can appear -/

theorem syncSlot_type (ctx : Ctx) (hop : UInt8) (layer : Nat) :
    (syncSlot ctx hop layer).1 = .syncBeaconTx ∨ (syncSlot ctx hop layer).1 = .syncBeaconRx ∨
    (syncSlot ctx hop layer).1 = .sleep := by
  simp only [syncSlot]; repeat' split
  all_goals simp

theorem controlSlot_type (ctx : Ctx) (i : Nat) :
    (controlSlot ctx i).1 = .controlTx ∨ (controlSlot ctx i).1 = .controlRx := by
  simp only [controlSlot]; split <;> simp

theorem dataSlot_type (ctx : Ctx) (nodes : List NodeView) (k : Nat) :
    (dataSlot ctx nodes k).1 = .tx ∨ (dataSlot ctx nodes k).1 = .rx ∨
    (dataSlot ctx nodes k).1 = .sleep := by
  simp only [dataSlot]; repeat' split
  all_goals simp

/-- A CONTROL_TX slot is the slot of this node's own control index. -/
theorem controlTx_iff (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8) (pos : Nat) :
    (slotAt ctx nodes plan hop pos).type = .controlTx ↔
      (layout plan).n1 ≤ pos ∧ pos < (layout plan).n1 + (layout plan).n2 ∧
      ctx.myIdx ≠ 0xFF ∧ pos - (layout plan).n1 = ctx.myIdx.toNat ∧ ctx.networkManager ≠ 0 := by
  simp only [slotAt]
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
        have := dataSlot_type ctx nodes (pos - ((layout plan).n1 + (layout plan).n2))
        simp only [mkSlot]
        constructor
        · intro e; rw [e] at this; simp at this
        · intro ⟨_, h4, _⟩; omega
      · split <;> rename_i h1 h2 h3 h4 <;> simp only [mkSlot, reduceCtorEq, false_iff] <;>
          intro ⟨_, h5, _⟩ <;> omega

/-- A data TX slot is a data slot whose owning control index is this node's. -/
theorem dataTx_iff (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8) (pos : Nat) :
    (slotAt ctx nodes plan hop pos).type = .tx ↔
      (layout plan).n1 + (layout plan).n2 ≤ pos ∧
      pos < (layout plan).n1 + (layout plan).n2 + (layout plan).n3 ∧
      dataControlIndex ctx (pos - ((layout plan).n1 + (layout plan).n2)) = ctx.myIdx := by
  simp only [slotAt]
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
        simp only [mkSlot, dataSlot]
        split <;> rename_i h4
        · simp only [beq_iff_eq] at h4
          simp only [true_iff]; exact ⟨by omega, h3, h4⟩
        · simp only [beq_iff_eq] at h4
          split <;> simp only [reduceCtorEq, false_iff] <;> intro ⟨_, _, a⟩ <;> exact h4 a
      · split <;> rename_i h1 h2 h3 h4 <;> simp only [mkSlot, reduceCtorEq, false_iff] <;>
          intro ⟨_, h5, _⟩ <;> omega

/-- The narrowing cast of `k / default_data_slots` loses nothing for a data
    slot index below 256. -/
theorem dataControlIndex_toNat (ctx : Ctx) (k : Nat) (hk : k < 256) :
    (dataControlIndex ctx k).toNat = k / ctx.defData.toNat := by
  have hd := ctx.defData.toNat_lt
  have : k / ctx.defData.toNat ≤ k := Nat.div_le_self _ _
  simp only [dataControlIndex, UInt16.toNat_toUInt8, UInt16.toNat_div, UInt8.toNat_toUInt16,
    Nat.toUInt16, UInt16.toNat_ofNat']
  rw [Nat.mod_eq_of_lt (show k < 2 ^ 16 by omega)]
  exact Nat.mod_eq_of_lt (by omega)

/-- A data slot is never attributed to index 0xFF, so a node without a
    control index never takes a data TX slot. -/
theorem dataControlIndex_ne_ff (ctx : Ctx) (k : Nat) (hk : k < 255) :
    dataControlIndex ctx k ≠ 0xFF := by
  intro h
  have := dataControlIndex_toNat ctx k (by omega)
  have : k / ctx.defData.toNat ≤ k := Nat.div_le_self _ _
  rw [h] at *
  simp at *; omega

/-! ### Coverage: each node gets its turn -/

/-- Control rotation: a node whose index is inside the control band written
    has CONTROL_TX in exactly the slot `sync + index`. -/
theorem control_turn (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8)
    (hidx : ctx.myIdx ≠ 0xFF) (hnm : ctx.networkManager ≠ 0)
    (hin : ctx.myIdx.toNat < (layout plan).n2) :
    slotAt ctx nodes plan hop ((layout plan).n1 + ctx.myIdx.toNat)
      = mkSlot ((layout plan).n1 + ctx.myIdx.toNat) (.controlTx, ctx.nodeAddress) := by
  simp only [slotAt]
  rw [ite_eq_right (by omega), ite_eq_left (by omega)]
  congr 1
  unfold controlSlot
  rw [Nat.add_sub_cancel_left, ite_eq_left]
  have h1 : (ctx.myIdx != 255) = true := bne_iff_ne.mpr hidx
  have h2 : (ctx.networkManager != 0) = true := bne_iff_ne.mpr hnm
  rw [h1, h2, decide_eq_true rfl]; rfl

/-- Data band: a node whose `default_data_slots` slots are inside the data
    band written has TX in each of them. -/
theorem data_turn (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8) (j : Nat)
    (hj : j < ctx.defData.toNat)
    (hin : (ctx.myIdx.toNat + 1) * ctx.defData.toNat ≤ (layout plan).n3)
    (hD : plan.totalData.toNat ≤ 255) :
    (slotAt ctx nodes plan hop
      ((layout plan).n1 + (layout plan).n2 + (ctx.myIdx.toNat * ctx.defData.toNat + j))).type
      = .tx := by
  rw [dataTx_iff]
  have hn3 := (layout_sum plan).2.2.2.1
  have hk : ctx.myIdx.toNat * ctx.defData.toNat + j < (layout plan).n3 := by
    rw [Nat.add_mul] at hin; omega
  refine ⟨by omega, by omega, ?_⟩
  rw [Nat.add_sub_cancel_left]
  apply UInt8.toNat_inj.mp
  rw [dataControlIndex_toNat _ _ (by omega), Nat.mul_comm, Nat.mul_add_div (by omega),
    Nat.div_eq_of_lt hj]
  omega

/-- A node whose control index is at or beyond the control band has no
    control slot and no data slot of its own: it can never transmit routing
    or application traffic. -/
theorem index_out_of_band_is_mute (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8)
    (hout : plan.control.toNat ≤ ctx.myIdx.toNat)
    (hdata : plan.totalData.toNat ≤ plan.control.toNat * ctx.defData.toNat) (pos : Nat) :
    (slotAt ctx nodes plan hop pos).type ≠ .controlTx ∧
    (slotAt ctx nodes plan hop pos).type ≠ .tx := by
  have hs := layout_sum plan
  simp only at hs
  have hc := plan.control.toNat_lt
  constructor
  · rw [Ne, controlTx_iff]; intro ⟨_, _, _, _, _⟩; omega
  · rw [Ne, dataTx_iff]; intro ⟨h1, h2, h3⟩
    generalize hk : pos - ((layout plan).n1 + (layout plan).n2) = k at h3
    have hk1 : k < plan.totalData.toNat := by omega
    have hk2 : k < plan.control.toNat * ctx.defData.toNat := by omega
    have hpos : 0 < ctx.defData.toNat := by
      rcases Nat.eq_zero_or_pos ctx.defData.toNat with h | h
      · rw [h] at hk2; omega
      · exact h
    have hdiv : k / ctx.defData.toNat < plan.control.toNat :=
      Nat.div_lt_of_lt_mul (by rw [Nat.mul_comm]; exact hk2)
    have hlt : k < 256 := by have := plan.totalData.toNat_lt; omega
    have := dataControlIndex_toNat ctx k hlt
    rw [h3] at this; omega

/-! ### Exclusion and listening -/

/-- Exclusion. Two nodes that build their tables from the same band sizes and
    the same `default_data_slots`, and hold different control indices, never
    both transmit in a control or data slot. Nothing is assumed about their
    routing tables. -/
theorem tx_exclusion (ctxA ctxB : Ctx) (nodesA nodesB : List NodeView) (plan : Plan)
    (hopA hopB : UInt8) (hdef : ctxA.defData = ctxB.defData) (hidx : ctxA.myIdx ≠ ctxB.myIdx)
    (pos : Nat)
    (hA : (slotAt ctxA nodesA plan hopA pos).type = .controlTx ∨
          (slotAt ctxA nodesA plan hopA pos).type = .tx)
    (hB : (slotAt ctxB nodesB plan hopB pos).type = .controlTx ∨
          (slotAt ctxB nodesB plan hopB pos).type = .tx) : False := by
  simp only [controlTx_iff, dataTx_iff] at hA hB
  rcases hA with ⟨a1, a2, a3, a4, a5⟩ | ⟨a1, a2, a3⟩ <;>
    rcases hB with ⟨b1, b2, b3, b4, b5⟩ | ⟨b1, b2, b3⟩
  · exact hidx (UInt8.toNat_inj.mp (by omega))
  · omega
  · omega
  · apply hidx
    rw [← a3, ← b3]
    simp only [dataControlIndex, hdef]

/-- One fold step keeps the owner inside `{0, a}` when every heard claimant
    of the index has address `a`. -/
private theorem owner_fold (ctx : Ctx) (ci : UInt8) (a : Addr) :
    ∀ (nodes : List NodeView) (o : Addr × UInt32),
      (∀ m ∈ nodes, m.heard = true → effIdx ctx m = ci → m.addr = a) →
      (o.1 = 0 ∨ o.1 = a) →
      ((nodes.foldl (ownerStep ctx ci) o).1 = 0 ∨ (nodes.foldl (ownerStep ctx ci) o).1 = a) ∧
      ((o.1 = a ∨ ∃ m ∈ nodes, m.heard = true ∧ effIdx ctx m = ci) →
        (nodes.foldl (ownerStep ctx ci) o).1 = a) := by
  intro nodes
  induction nodes with
  | nil =>
    intro o _ ho
    refine ⟨ho, ?_⟩
    rintro (h | ⟨m, hm, _⟩)
    · exact h
    · simp at hm
  | cons n rest ih =>
    intro o hall ho
    simp only [List.foldl_cons]
    have hall' : ∀ m ∈ rest, m.heard = true → effIdx ctx m = ci → m.addr = a :=
      fun m hm => hall m (List.mem_cons_of_mem _ hm)
    have hstep : (ownerStep ctx ci o n).1 = 0 ∨ (ownerStep ctx ci o n).1 = a := by
      simp only [ownerStep]
      repeat' split
      all_goals first
        | exact ho
        | (rename_i h1 h2 _
           right
           exact hall n (List.mem_cons_self) (by simpa using h1) (by simpa using h2))
    have hclaim : (o.1 = a ∨ (n.heard = true ∧ effIdx ctx n = ci)) →
        (ownerStep ctx ci o n).1 = a := by
      intro h
      simp only [ownerStep]
      repeat' split
      all_goals first
        | (rename_i h1 h2 _
           exact hall n (List.mem_cons_self) (by simpa using h1) (by simpa using h2))
        | (rcases h with h | ⟨h3, h4⟩
           · exact h
           · rename_i h1; simp_all)
        | (rcases h with h | ⟨h3, h4⟩
           · exact h
           · rename_i h1 h2 h5
             simp only [Bool.or_eq_true, beq_iff_eq, not_or] at h5
             rcases ho with ho | ho
             · exact absurd ho h5.1
             · exact ho)
    have := ih (ownerStep ctx ci o n) hall' hstep
    refine ⟨this.1, ?_⟩
    rintro (h | ⟨m, hm, hm1, hm2⟩)
    · exact this.2 (Or.inl (hclaim (Or.inl h)))
    · rcases List.mem_cons.mp hm with rfl | hm'
      · exact this.2 (Or.inl (hclaim (Or.inr ⟨hm1, hm2⟩)))
      · exact this.2 (Or.inr ⟨m, hm', hm1, hm2⟩)

/-- `FindDataSlotOwner` returns the holder of an index when the routing
    table hears it and no other heard node claims the same index. -/
theorem owner_of_unique_claimant (ctx : Ctx) (nodes : List NodeView) (ci : UInt8) (a : Addr)
    (hall : ∀ m ∈ nodes, m.heard = true → effIdx ctx m = ci → m.addr = a)
    (hex : ∃ m ∈ nodes, m.heard = true ∧ effIdx ctx m = ci) :
    findDataSlotOwner ctx nodes ci = a :=
  (owner_fold ctx ci a nodes (0, 0) hall (Or.inl rfl)).2 (Or.inr hex)

/-- With no heard claimant the data slots of an index are SLEEP. -/
theorem owner_none (ctx : Ctx) (nodes : List NodeView) (ci : UInt8)
    (hno : ∀ m ∈ nodes, m.heard = true → effIdx ctx m ≠ ci) :
    findDataSlotOwner ctx nodes ci = 0 := by
  have := (owner_fold ctx ci 0 nodes (0, 0)
    (fun m hm h1 h2 => absurd h2 (hno m hm h1)) (Or.inl rfl)).1
  simpa [findDataSlotOwner] using this

/-- Listening, control band: wherever a node has CONTROL_TX, every node with
    the same band sizes and another index (or none) has CONTROL_RX. -/
theorem control_tx_heard (ctxA ctxB : Ctx) (nodesA nodesB : List NodeView) (plan : Plan)
    (hopA hopB : UInt8) (hidx : ctxA.myIdx ≠ ctxB.myIdx) (pos : Nat)
    (hA : (slotAt ctxA nodesA plan hopA pos).type = .controlTx) :
    (slotAt ctxB nodesB plan hopB pos).type = .controlRx := by
  rw [controlTx_iff] at hA
  obtain ⟨a1, a2, a3, a4, a5⟩ := hA
  simp only [slotAt]
  rw [ite_eq_right (by omega), ite_eq_left (by omega)]
  simp only [mkSlot, controlSlot]
  rw [ite_eq_right]
  simp only [Bool.and_eq_true, bne_iff_ne, ne_eq, decide_eq_true_eq, not_and, Decidable.not_not]
  intro ⟨_, h⟩
  exact absurd (UInt8.toNat_inj.mp (by omega)) hidx

/-- Listening, data band: wherever node A has a data TX slot, a node B with
    the same band sizes that hears A as the only claimant of A's index has RX
    with A as the target. -/
theorem data_tx_heard (ctxA ctxB : Ctx) (nodesA nodesB : List NodeView) (plan : Plan)
    (hopA hopB : UInt8) (hdef : ctxA.defData = ctxB.defData) (hidx : ctxA.myIdx ≠ ctxB.myIdx)
    (haddr : ctxA.nodeAddress ≠ 0)
    (hall : ∀ m ∈ nodesB, m.heard = true → effIdx ctxB m = ctxA.myIdx → m.addr = ctxA.nodeAddress)
    (hex : ∃ m ∈ nodesB, m.heard = true ∧ effIdx ctxB m = ctxA.myIdx) (pos : Nat)
    (hA : (slotAt ctxA nodesA plan hopA pos).type = .tx) :
    slotAt ctxB nodesB plan hopB pos = mkSlot pos (.rx, ctxA.nodeAddress) := by
  rw [dataTx_iff] at hA
  obtain ⟨a1, a2, a3⟩ := hA
  have hci : dataControlIndex ctxB (pos - ((layout plan).n1 + (layout plan).n2)) = ctxA.myIdx := by
    rw [← a3]; simp only [dataControlIndex, hdef]
  simp only [slotAt]
  rw [ite_eq_right (by omega), ite_eq_right (by omega), ite_eq_left (by omega)]
  simp only [dataSlot, hci, owner_of_unique_claimant ctxB nodesB ctxA.myIdx ctxA.nodeAddress hall hex]
  rw [ite_eq_right (by simpa using hidx), ite_eq_left (by simpa using haddr)]

/-! ### Discovery tail -/

/-- The discovery slots are the last `dr` slots of the superframe, where
    `dr = min(discovery_slots, slot_count - sync - control - data written)`. -/
theorem discovery_tail (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8) (pos : Nat) :
    (slotAt ctx nodes plan hop pos).type = .discoveryRx ↔
      plan.slotCount.toNat - (layout plan).dr ≤ pos := by
  have hs := layout_sum plan
  simp only at hs
  simp only [slotAt]
  split
  · have := syncSlot_type ctx hop pos
    simp only [mkSlot]
    constructor
    · intro e; rw [e] at this; simp at this
    · intro _; omega
  · split
    · have := controlSlot_type ctx (pos - (layout plan).n1)
      simp only [mkSlot]
      constructor
      · intro e; rw [e] at this; simp at this
      · intro _; omega
    · split
      · have := dataSlot_type ctx nodes (pos - ((layout plan).n1 + (layout plan).n2))
        simp only [mkSlot]
        constructor
        · intro e; rw [e] at this; simp at this
        · intro _; omega
      · split
        · simp only [mkSlot, reduceCtorEq, false_iff]; omega
        · simp only [mkSlot, true_iff]; omega

/-- The discovery tail is complete exactly when sync, control and data leave
    room for it. When they fill the superframe there is no discovery slot. -/
theorem discovery_count (plan : Plan) :
    (layout plan).dr = min plan.discovery.toNat
      (plan.slotCount.toNat
        - min plan.slotCount.toNat
            (plan.syncBeacon.toNat + plan.control.toNat + plan.totalData.toNat)) := by
  simp only [layout]; omega

/-! ### Sync beacon band -/

/-- Slot 0 is the Network Manager's: it is the only node with SYNC_BEACON_TX
    there, every other node listens. -/
theorem sync_slot0 (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8)
    (h : 0 < (layout plan).n1) :
    (slotAt ctx nodes plan hop 0).type
      = if ctx.inNmState && ctx.networkManager == ctx.nodeAddress then .syncBeaconTx
        else .syncBeaconRx := by
  simp only [slotAt]; rw [ite_eq_left h]; simp [mkSlot, syncSlot]

/-- In sync slot `layer >= 1` a node transmits iff its hop distance is
    `layer`, and listens iff its hop distance is `layer + 1`. -/
theorem sync_layer (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8) (layer : Nat)
    (h0 : 0 < layer) (h : layer < (layout plan).n1) :
    ((slotAt ctx nodes plan hop layer).type = .syncBeaconTx ↔ hop.toNat = layer) ∧
    ((slotAt ctx nodes plan hop layer).type = .syncBeaconRx ↔ hop.toNat = layer + 1) := by
  simp only [slotAt]; rw [ite_eq_left h]
  simp only [mkSlot, syncSlot]
  rw [ite_eq_right (by omega)]
  constructor <;> (repeat' split) <;> simp_all <;> omega

/-- Two nodes at different hop distances never both forward the beacon in
    the same sync slot. -/
theorem sync_tx_same_hop (ctxA ctxB : Ctx) (nodesA nodesB : List NodeView) (plan : Plan)
    (hopA hopB : UInt8) (layer : Nat) (h0 : 0 < layer) (h : layer < (layout plan).n1)
    (hA : (slotAt ctxA nodesA plan hopA layer).type = .syncBeaconTx)
    (hB : (slotAt ctxB nodesB plan hopB layer).type = .syncBeaconTx) : hopA = hopB := by
  have a := ((sync_layer ctxA nodesA plan hopA layer h0 h).1).mp hA
  have b := ((sync_layer ctxB nodesB plan hopB layer h0 h).1).mp hB
  exact UInt8.toNat_inj.mp (by omega)

end LoRaMesher.Slots
