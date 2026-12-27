/-
  LoRaMesher.SlotOpt.Energy
  Slots in which a node keeps its radio on for nothing, and a local change
  that removes most of them.

  What the firmware does (lora_mesh_protocol.cpp:1656-1670): in an RX,
  CONTROL_RX or SYNC_BEACON_RX slot the radio stays in receive for the whole
  slot. In a data slot a node listens only to an owner it hears
  (slot_scheduler.cpp:306-312). In a control slot it listens to EVERY other
  index (slot_scheduler.cpp:283-292), heard or not, assigned or not.

  Proposed change, local to one node ("selective control RX"): in a control
  slot whose index belongs to a node that is in the routing table but is not
  heard directly, sleep. Keep listening to heard indices, to indices no
  routing entry claims (a hole or a node that has just joined), and to all
  indices in a periodic "scan" superframe. No node changes when it
  transmits.
-/
import LoRaMesher.SlotOpt.Defaults

namespace LoRaMesher.SlotOpt

open LoRaMesher.Slots

/-! ### Counting slots -/

def countType (t : List SlotAllocation) (ty : SlotType) : Nat := t.countP (fun s => s.type == ty)

/-- Slots per superframe with the radio in receive. -/
def listening (t : List SlotAllocation) : Nat :=
  countType t .syncBeaconRx + countType t .controlRx + countType t .rx + countType t .discoveryRx

/-- Slots per superframe in which the node may transmit. -/
def transmitting (t : List SlotAllocation) : Nat :=
  countType t .syncBeaconTx + countType t .controlTx + countType t .tx

/-! ### Selective control RX -/

/-- Some routing entry claims control index `ci`. -/
def knownIdx (ctx : Ctx) (nodes : List NodeView) (ci : UInt8) : Bool :=
  nodes.any (fun m => effIdx ctx m == ci)

/-- Phase 2 body with selective listening. Proposed C++ for the `else`
    branch of slot_scheduler.cpp:289-292:

    ```
    const uint8_t index = static_cast<uint8_t>(i);
    const bool listen = scan_superframe ||
        FindDataSlotOwner(ctx, nodes, index) != 0 ||   // heard directly
        !AnyNodeHasControlIndex(ctx, nodes, index);    // unknown: hole or newcomer
    AllocateSlot(listen ? CONTROL_RX : SLEEP, listen ? kBroadcastAddress : 0);
    ```

    `scan` must be true in every state other than NORMAL_OPERATION and
    NETWORK_MANAGER, because `SetJoiningSlots` relies on CONTROL_RX slots. -/
def controlSlotSel (scan : Bool) (ctx : Ctx) (nodes : List NodeView) (i : Nat) :
    SlotType × Addr :=
  if ctx.myIdx != 0xFF && i = ctx.myIdx.toNat && ctx.networkManager != 0 then
    (.controlTx, ctx.nodeAddress)
  else if scan || findDataSlotOwner ctx nodes i.toUInt8 != 0 || !knownIdx ctx nodes i.toUInt8 then
    (.controlRx, kBroadcast)
  else (.sleep, 0)

/-- The table with selective control RX. -/
def fillSel (scan : Bool) (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8) :
    List SlotAllocation :=
  fillG (syncSlot ctx hop) (controlSlotSel scan ctx nodes) (dataSlot ctx nodes) plan

def slotAtSel (scan : Bool) (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8)
    (pos : Nat) : SlotAllocation :=
  slotAtG (syncSlot ctx hop) (controlSlotSel scan ctx nodes) (dataSlot ctx nodes) plan pos

theorem fillSel_eq (scan : Bool) (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8) :
    fillSel scan ctx nodes plan hop
      = (List.range' 0 plan.slotCount.toNat).map (slotAtSel scan ctx nodes plan hop) :=
  fillG_eq _ _ _ plan

/-- In a scan superframe the table is the firmware's table. -/
theorem sel_scan_is_firmware (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8) :
    slotAtSel true ctx nodes plan hop = slotAt ctx nodes plan hop := by
  funext pos
  have : controlSlotSel true ctx nodes = controlSlot ctx := by
    funext i; simp only [controlSlotSel, controlSlot, Bool.true_or, ite_true]
  simp only [slotAtSel, slotAtG, slotAt, this]

/-- Where the selective table differs from the firmware's: only inside the
    control band, and only by CONTROL_RX becoming SLEEP. Every slot in which
    the node transmits is unchanged, so is every sync, data and discovery
    slot. -/
theorem sel_differs_only_rx_to_sleep (scan : Bool) (ctx : Ctx) (nodes : List NodeView)
    (plan : Plan) (hop : UInt8) (pos : Nat) :
    slotAtSel scan ctx nodes plan hop pos = slotAt ctx nodes plan hop pos ∨
    ((slotAt ctx nodes plan hop pos).type = .controlRx ∧
     (slotAtSel scan ctx nodes plan hop pos).type = .sleep) := by
  simp only [slotAtSel, slotAtG, slotAt]
  split
  · left; rfl
  · split
    · simp only [mkSlot, controlSlotSel, controlSlot]
      split
      · left; rfl
      · split
        · left; rfl
        · right; exact ⟨rfl, rfl⟩
    · left; rfl

/-- Transmission is untouched: the selective table has CONTROL_TX or TX
    exactly where the firmware's table has it. -/
theorem sel_tx_same (scan : Bool) (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8)
    (pos : Nat) :
    ((slotAtSel scan ctx nodes plan hop pos).type = .controlTx
      ↔ (slotAt ctx nodes plan hop pos).type = .controlTx) ∧
    ((slotAtSel scan ctx nodes plan hop pos).type = .tx
      ↔ (slotAt ctx nodes plan hop pos).type = .tx) := by
  rcases sel_differs_only_rx_to_sleep scan ctx nodes plan hop pos with h | ⟨h1, h2⟩
  · rw [h]; exact ⟨Iff.rfl, Iff.rfl⟩
  · rw [h1, h2]; simp

/-- Exclusion is kept, also between a node that runs the change and a node
    that does not (mixed firmware): the hypotheses are those of
    `tx_exclusion`. -/
theorem tx_exclusion_sel (scanA scanB : Bool) (ctxA ctxB : Ctx) (nodesA nodesB : List NodeView)
    (plan : Plan) (hopA hopB : UInt8) (hdef : ctxA.defData = ctxB.defData)
    (hidx : ctxA.myIdx ≠ ctxB.myIdx) (pos : Nat)
    (hA : (slotAtSel scanA ctxA nodesA plan hopA pos).type = .controlTx ∨
          (slotAtSel scanA ctxA nodesA plan hopA pos).type = .tx)
    (hB : (slotAtSel scanB ctxB nodesB plan hopB pos).type = .controlTx ∨
          (slotAtSel scanB ctxB nodesB plan hopB pos).type = .tx) : False := by
  rw [(sel_tx_same scanA ctxA nodesA plan hopA pos).1,
    (sel_tx_same scanA ctxA nodesA plan hopA pos).2] at hA
  rw [(sel_tx_same scanB ctxB nodesB plan hopB pos).1,
    (sel_tx_same scanB ctxB nodesB plan hopB pos).2] at hB
  exact tx_exclusion ctxA ctxB nodesA nodesB plan hopA hopB hdef hidx pos hA hB

/-- Listening that is kept: wherever node A has CONTROL_TX, a node B listens
    if it hears a claimant of A's index, or if no entry of its routing table
    claims that index, or if it is in a scan superframe. -/
theorem control_tx_heard_sel (scan : Bool) (ctxA ctxB : Ctx) (nodesA nodesB : List NodeView)
    (plan : Plan) (hopA hopB : UInt8) (hidx : ctxA.myIdx ≠ ctxB.myIdx) (pos : Nat)
    (hA : (slotAt ctxA nodesA plan hopA pos).type = .controlTx)
    (hlisten : scan = true ∨ findDataSlotOwner ctxB nodesB ctxA.myIdx ≠ 0
      ∨ knownIdx ctxB nodesB ctxA.myIdx = false) :
    (slotAtSel scan ctxB nodesB plan hopB pos).type = .controlRx := by
  rw [controlTx_iff] at hA
  obtain ⟨a1, a2, a3, a4, a5⟩ := hA
  have hcast : (pos - (layout plan).n1).toUInt8 = ctxA.myIdx := by
    rw [a4]; exact UInt8.ofNat_toNat
  simp only [slotAtSel, slotAtG]
  rw [ite_eq_right (by omega), ite_eq_left (by omega)]
  simp only [mkSlot, controlSlotSel, hcast]
  rw [ite_eq_right]
  · rw [ite_eq_left]
    rcases hlisten with h | h | h
    · simp [h]
    · simp [h]
    · simp [h]
  · simp only [Bool.and_eq_true, bne_iff_ne, ne_eq, decide_eq_true_eq, not_and, Decidable.not_not]
    intro ⟨_, h⟩
    exact absurd (UInt8.toNat_inj.mp (by omega)) hidx

/-- GAIN. Outside a scan superframe, a control slot whose index is claimed
    by a routing entry and by no heard node is SLEEP, where the firmware has
    CONTROL_RX with the radio on for the whole slot and nobody in range to
    hear. -/
theorem gain_selective_control_rx (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8)
    (i : Nat) (hi : i < (layout plan).n2) (hme : i ≠ ctx.myIdx.toNat)
    (hknown : knownIdx ctx nodes i.toUInt8 = true)
    (hno : ∀ m ∈ nodes, m.heard = true → effIdx ctx m ≠ i.toUInt8) :
    (slotAt ctx nodes plan hop ((layout plan).n1 + i)).type = .controlRx ∧
    (slotAtSel false ctx nodes plan hop ((layout plan).n1 + i)).type = .sleep := by
  have hown := owner_none ctx nodes i.toUInt8 hno
  constructor
  · simp only [slotAt]
    rw [ite_eq_right (by omega), ite_eq_left (by omega), Nat.add_sub_cancel_left]
    simp only [mkSlot, controlSlot]
    rw [ite_eq_right]
    simp only [Bool.and_eq_true, bne_iff_ne, ne_eq, decide_eq_true_eq, not_and, Decidable.not_not]
    intro ⟨_, h⟩; exact absurd h hme
  · simp only [slotAtSel, slotAtG]
    rw [ite_eq_right (by omega), ite_eq_left (by omega), Nat.add_sub_cancel_left]
    simp only [mkSlot, controlSlotSel, hown, hknown]
    rw [ite_eq_right]
    · simp
    · simp only [Bool.and_eq_true, bne_iff_ne, ne_eq, decide_eq_true_eq, not_and,
        Decidable.not_not]
      intro ⟨_, h⟩; exact absurd h hme

/-! ### The numbers at the defaults -/

/-- A member of a default network: control index `idx`, hop distance set by
    the caller, `n` nodes, `slots` slots per superframe, depth 3. -/
def member (idx n : UInt8) (slots : UInt8) : Ctx :=
  { nodeAddress := 1 + idx.toUInt16, networkManager := 1, inNmState := false,
    networkCreator := false, depth := 3, slotsPerSuperframe := slots, beaconNodeCount := n,
    myIdx := idx, reservedMax := 0, maxNodes := 50, maxData := 100, defData := 2, churn := 2 }

/-- A converged routing table: one entry per other node of the network, of
    which those in `heard` are heard directly. -/
def fullTable (n self : Nat) (heard : List Nat) : List NodeView :=
  ((List.range n).filter (· != self)).map
    fun i => ⟨(1 + i).toUInt16, i.toUInt8, heard.contains i, 1⟩

def memberPlan (idx n slots : UInt8) : Plan := computeBandSizes (member idx n slots) [] ⟨0, none⟩

/-- 50 nodes at SF7 (243 slots), a member at hop 2 that hears 4 neighbours.
    Firmware: 67 listening slots per superframe (2 sync, 49 control, 8 data,
    8 discovery), 4 TX slots, 172 sleep slots.
    Selective control RX: 22 listening slots (2 sync, 4 control, 8 data,
    8 discovery), the same 4 TX slots, 217 sleep slots. -/
theorem gain_selective_50_nodes :
    let ctx := member 20 50 243
    let rt := fullTable 50 20 [5, 21, 22, 30]
    let plan := memberPlan 20 50 243
    let fw := fillSlotTable ctx rt plan 2
    let sel := fillSel false ctx rt plan 2
    (listening fw, countType fw .controlRx, transmitting fw, countType fw .sleep)
      = (67, 49, 4, 172) ∧
    (listening sel, countType sel .controlRx, transmitting sel, countType sel .sleep)
      = (22, 4, 4, 217) := by
  decide +kernel

/-- 10 nodes at SF7 (198 slots), a member at hop 2 that hears 3 neighbours:
    25 listening slots become 19. -/
theorem gain_selective_10_nodes :
    let ctx := member 5 10 198
    let rt := fullTable 10 5 [2, 6, 7]
    let plan := memberPlan 5 10 198
    let fw := fillSlotTable ctx rt plan 2
    let sel := fillSel false ctx rt plan 2
    (listening fw, countType fw .controlRx, transmitting fw, countType fw .sleep)
      = (25, 9, 4, 169) ∧
    (listening sel, countType sel .controlRx, transmitting sel, countType sel .sleep)
      = (19, 3, 4, 175) := by
  decide +kernel

/-- The 4-node line of the report, node 3 (the leaf, hears node 2 only).
    Control band, firmware: CR CR CR CT. Selective: .. .. CR CT. -/
theorem line_selective_control :
    let ctx := lineNode 3
    let rt := fullTable 4 3 [2]
    ((List.range' 4 4).map fun pos => (slotAt ctx rt linePlan 3 pos).type)
      = [.controlRx, .controlRx, .controlRx, .controlTx] ∧
    ((List.range' 4 4).map fun pos => (slotAtSel false ctx rt linePlan 3 pos).type)
      = [.sleep, .sleep, .controlRx, .controlTx] := by
  decide +kernel

/-- Radio-on time in receive per superframe, in milliseconds, at SF7
    (500 ms slots): 50 nodes 33.5 s against 11 s, 10 nodes 12.5 s against
    9.5 s. As a share of the superframe: 27.5 % against 9.0 %, and 12.6 %
    against 9.5 % (in tenths of a percent below, rounded down). -/
theorem gain_selective_ms :
    (67 * 500, 22 * 500, 25 * 500, 19 * 500) = (33500, 11000, 12500, 9500) ∧
    (67 * 1000 / 243, 22 * 1000 / 243, 25 * 1000 / 198, 19 * 1000 / 198) = (275, 90, 126, 95) := by
  decide

/-! ### Slots that nobody can use, as they are today -/

/-- Every control slot other than a node's own is CONTROL_RX in the
    firmware, whatever the routing table says: also for an index that no
    node holds (a hole left by a departed node) and for an index whose
    holder is out of range. -/
theorem waste_control_rx_everywhere (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8)
    (i : Nat) (hi : i < (layout plan).n2) (hme : i ≠ ctx.myIdx.toNat) :
    (slotAt ctx nodes plan hop ((layout plan).n1 + i)).type = .controlRx := by
  simp only [slotAt]
  rw [ite_eq_right (by omega), ite_eq_left (by omega), Nat.add_sub_cancel_left]
  simp only [mkSlot, controlSlot]
  rw [ite_eq_right]
  simp only [Bool.and_eq_true, bne_iff_ne, ne_eq, decide_eq_true_eq, not_and, Decidable.not_not]
  intro ⟨_, h⟩; exact absurd h hme

/-- The data band has no such waste: a data slot whose owner is not heard is
    SLEEP already. -/
theorem no_waste_data_rx (ctx : Ctx) (nodes : List NodeView) (k : Nat)
    (hme : dataControlIndex ctx k ≠ ctx.myIdx)
    (hno : ∀ m ∈ nodes, m.heard = true → effIdx ctx m ≠ dataControlIndex ctx k) :
    (dataSlot ctx nodes k).1 = .sleep := by
  simp only [dataSlot, owner_none ctx nodes _ hno]
  rw [ite_eq_right (by simpa using hme)]
  simp

/-- The sync band from layer 1 on has no such waste: a node listens in the
    layer above its own, transmits in its own, and sleeps in the others. -/
theorem no_waste_sync_rx (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8)
    (layer : Nat) (h0 : 0 < layer) (h : layer < (layout plan).n1)
    (h1 : hop.toNat ≠ layer) (h2 : hop.toNat ≠ layer + 1) :
    (slotAt ctx nodes plan hop layer).type = .sleep := by
  simp only [slotAt]; rw [ite_eq_left h]
  simp only [mkSlot, syncSlot]
  rw [ite_eq_right (by omega), ite_eq_right h1, ite_eq_right h2]

/-- Small waste in sync slot 0: every node that is not the manager listens
    there, also a node at hop distance 2 or more, which by its own routing
    table does not hear the manager. One listening slot per superframe. It
    may be intended (a deep node that does hear the manager syncs earlier). -/
theorem waste_sync_slot0_deep_nodes (ctx : Ctx) (nodes : List NodeView) (plan : Plan)
    (hop : UInt8) (h : 0 < (layout plan).n1) (hnm : ctx.networkManager ≠ ctx.nodeAddress) :
    (slotAt ctx nodes plan hop 0).type = .syncBeaconRx := by
  rw [sync_slot0 ctx nodes plan hop h]
  have : (ctx.networkManager == ctx.nodeAddress) = false := by simpa using hnm
  simp [this]

/-- Discovery slots: `2 * (depth + 1)` slots at the tail in which every
    member listens in every superframe (8 slots at depth 3). They are the
    second largest listening cost after the control band. They cannot be
    dropped when the network is full, because NM_CLAIM is heard there. PR 161
    turns the factor 2 into the setting `discovery_slots_per_hop`. -/
theorem discovery_listening_cost :
    (planRow (defaultPlan 10 198 42)).getD 3 0 = 8 ∧
    (planRow (defaultPlan 50 243 162)).getD 3 0 = 8 := by
  decide

end LoRaMesher.SlotOpt
