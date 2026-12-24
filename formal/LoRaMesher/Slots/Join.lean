/-
  LoRaMesher.Slots.Join
  Control-slot index assignment at join time, and how it meets the slot
  table. Mirrors, in src/protocols/lora_mesh/services/network_service.cpp
  (commit 6f8ef0a):
    - the capacity test of `ShouldAcceptJoin` (:3019-3028)
    - `FindLowestAvailableControlSlot` (:3957-3978)
    - the index choice of `ProcessJoinRequest` for a new node (:1960-2011)
    - the storage of the index, `routing_table_->SetControlSlotIndex`
      (:2071, distance_vector_routing_table.cpp:606-621)
-/
import LoRaMesher.Slots.Properties

namespace LoRaMesher.Slots

/-- What the Network Manager holds when a join request arrives. -/
structure NmJoinState where
  maxNodes : UInt8          -- config_.max_network_nodes
  myIdx : UInt8             -- my_control_slot_index_ (0 on a manager)
  nodeIdx : List UInt8      -- control_slot_index of each routing-table node (0xFF: none)
  pending : Nat             -- pending_joins_.size()
  reservations : List UInt8 -- control_slot_reservations_ indices
  deriving DecidableEq, Repr

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::FindLowestAvailableControlSlot
/-- The bits set in `used_indices` (network_service.cpp:3958-3971). -/
def usedIndices (st : NmJoinState) : List UInt8 :=
  (if st.myIdx != 0xFF then [st.myIdx] else [])
    ++ st.nodeIdx.filter (· != 0xFF) ++ st.reservations

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::FindLowestAvailableControlSlot
/-- `NetworkService::FindLowestAvailableControlSlot`
    (network_service.cpp:3957-3978): lowest index in 0..254 not in use, else
    255. -/
def findLowestAvailableControlSlot (st : NmJoinState) : UInt8 :=
  match (List.range 255).find? (fun i => !(usedIndices st).contains i.toUInt8) with
  | some i => i.toUInt8
  | none => 255

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ShouldAcceptJoin
/-- Capacity test of `ShouldAcceptJoin` (network_service.cpp:3024-3028):
    `routing_table_->GetSize() + pending_node_count >= max_network_nodes`
    rejects. The sizes are `size_t`, compared without wrap. -/
def capacityOk (st : NmJoinState) : Bool :=
  !(st.nodeIdx.length + st.pending ≥ st.maxNodes.toNat)

/-- Join of a node the manager does not know and holds no reservation for:
    `some idx` is ACCEPTED with that control slot index, `none` is REJECTED.
    The data-slot budget test (:3037-3046) is assumed to pass. -/
def processJoin (st : NmJoinState) : Option UInt8 :=
  if capacityOk st then some (findLowestAvailableControlSlot st) else none

-- mirrors: src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::SetControlSlotIndex
/-- State after an accepted join. The routing table refuses an index at or
    above its node limit and keeps 0xFF
    (distance_vector_routing_table.cpp:611-614). -/
def afterJoin (st : NmJoinState) (idx : UInt8) : NmJoinState :=
  let stored : UInt8 :=
    if idx != 0xFF && st.maxNodes.toNat > 0 && idx.toNat ≥ st.maxNodes.toNat then 0xFF else idx
  { st with nodeIdx := st.nodeIdx ++ [stored], pending := st.pending + 1 }

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ApplyPendingJoin
/-- `ApplyPendingJoin` at the superframe boundary empties the pending list
    (network_service.cpp:3586-3640). -/
def afterBoundary (st : NmJoinState) : NmJoinState := { st with pending := 0 }

/-- A manager alone in its network. -/
def freshNm (maxNodes : UInt8) : NmJoinState :=
  { maxNodes, myIdx := 0, nodeIdx := [], pending := 0, reservations := [] }

/-! ### Defect -/

/-- The capacity test does not count the manager itself, so it accepts one
    node more than the control band holds. Whenever every index below
    `max_network_nodes` is in use and the test still passes, the node is
    ACCEPTED with an index outside the control band. -/
theorem defect_join_index_out_of_band (st : NmJoinState)
    (hcap : st.nodeIdx.length + st.pending < st.maxNodes.toNat)
    (hfull : ∀ i : Nat, i < st.maxNodes.toNat → i.toUInt8 ∈ usedIndices st) :
    ∃ idx, processJoin st = some idx ∧ st.maxNodes.toNat ≤ idx.toNat := by
  have hc : capacityOk st = true := by simp [capacityOk]; omega
  refine ⟨findLowestAvailableControlSlot st, by simp [processJoin, hc], ?_⟩
  have hm := st.maxNodes.toNat_lt
  unfold findLowestAvailableControlSlot
  split
  · rename_i i hfind
    have hp := List.find?_some hfind
    have hi := List.mem_of_find?_eq_some hfind
    simp only [List.mem_range] at hi
    have : (i.toUInt8).toNat = i := by
      simp only [Nat.toUInt8, UInt8.toNat_ofNat']; omega
    rw [this]
    rcases Nat.lt_or_ge i st.maxNodes.toNat with hlt | hge
    · have := hfull i hlt
      simp only [Bool.not_eq_eq_eq_not, Bool.not_true, List.contains_eq_mem,
        decide_eq_false_iff_not] at hp
      exact absurd this hp
    · exact hge
  · simp; omega

/-- The situation is reached by plain joins. With `max_network_nodes = 3`:
    the first two joiners get indices 1 and 2, the third is ACCEPTED with
    index 3. The manager holds index 0, so the network now has four members
    and the fourth index is outside the three-slot control band. -/
theorem defect_join_reached_by_three_joins :
    let s0 := freshNm 3
    processJoin s0 = some 1 ∧
    (let s1 := afterBoundary (afterJoin s0 1)
     processJoin s1 = some 2 ∧
     (let s2 := afterBoundary (afterJoin s1 2)
      processJoin s2 = some 3 ∧
      (let s3 := afterBoundary (afterJoin s2 3)
       s3.nodeIdx = [1, 2, 0xFF] ∧ processJoin s3 = none))) := by
  decide

/-- Same with the default `max_network_nodes = 50`: with 49 members besides
    the manager, the next node is ACCEPTED with index 50. -/
theorem defect_join_default_config :
    processJoin { maxNodes := 50, myIdx := 0,
                  nodeIdx := (List.range 49).map (fun i => (i + 1).toUInt8),
                  pending := 0, reservations := [] } = some 50 := by
  decide

/-- Consequence in the slot table: a node whose index is at or above
    `max_network_nodes` has no CONTROL_TX and no data TX slot, on any node
    (manager or follower), for any routing table and any beacon. It is a
    member that can never send its routing table nor application data. -/
theorem out_of_band_index_is_mute (ctx : Ctx) (nodes : List NodeView) (fl : FloatInputs)
    (hop : UInt8) (hout : ctx.maxNodes.toNat ≤ ctx.myIdx.toNat) :
    ∀ s ∈ rebuild ctx nodes fl hop, s.type ≠ .controlTx ∧ s.type ≠ .tx := by
  intro s hs
  simp only [rebuild, fill_eq, List.mem_map] at hs
  obtain ⟨pos, _, rfl⟩ := hs
  have hc := control_le_maxNodes ctx nodes
  have hb := bands_exact ctx nodes fl
  simp only at hb
  apply index_out_of_band_is_mute
  · simp only [computeBandSizes]; omega
  · rw [hb.2.2.2.1]; exact Nat.min_le_left _ _

/-- The manager of the three-node example. -/
def witnessNm : Ctx where
  nodeAddress := 1
  networkManager := 1
  inNmState := true
  networkCreator := true
  depth := 1
  slotsPerSuperframe := 0
  beaconNodeCount := 1
  myIdx := 0
  reservedMax := 0
  maxNodes := 3
  maxData := 100
  defData := 2
  churn := 2

/-- The fourth member of the three-node example, holding index 3. -/
def witnessFourth : Ctx where
  nodeAddress := 0x0D
  networkManager := 1
  inNmState := false
  networkCreator := false
  depth := 1
  slotsPerSuperframe := 16
  beaconNodeCount := 3
  myIdx := 3
  reservedMax := 0
  maxNodes := 3
  maxData := 100
  defData := 2
  churn := 2

/-- The manager does not widen the control band for the out-of-band index:
    its routing table stored 0xFF for that node, and an index at or above
    `max_network_nodes` is skipped anyway (slot_scheduler.cpp:98-104). After
    the third join of `defect_join_reached_by_three_joins` the manager still
    plans three control slots. -/
theorem defect_manager_band_stays :
    let nm : Ctx := witnessNm
    controlSlots nm [⟨0x0A, 1, true, 0⟩, ⟨0x0B, 2, true, 0⟩, ⟨0x0C, 0xFF, true, 0⟩] = 3 ∧
    controlSlots nm [⟨0x0A, 1, true, 0⟩, ⟨0x0B, 2, true, 0⟩, ⟨0x0C, 3, true, 0⟩] = 3 := by
  decide

/-- The whole defect on one concrete table: the fourth member, index 3, in
    a 16-slot superframe (2 sync, 3 control, 6 data, 1 sleep, 4 discovery). Its table has no transmit slot besides the sync
    beacon forwarding slot. -/
theorem defect_fourth_member_table :
    let x : Ctx := witnessFourth
    (rebuild x [⟨1, 0, true, 0⟩] { dutySlots := 0, sleepFloor := none } 1).map (·.type)
      = [.syncBeaconRx, .syncBeaconTx,
         .controlRx, .controlRx, .controlRx,
         .rx, .rx, .sleep, .sleep, .sleep, .sleep,
         .sleep,
         .discoveryRx, .discoveryRx, .discoveryRx, .discoveryRx] := by
  decide

/-! ### Fixed variant -/

/-- Proposed fix: reject the join when the lowest free index does not fit
    the control band. -/
def processJoinFixed (st : NmJoinState) : Option UInt8 :=
  if capacityOk st then
    let idx := findLowestAvailableControlSlot st
    if idx.toNat < st.maxNodes.toNat then some idx else none
  else none

/-- With the fix every accepted index is inside the control band limit. -/
theorem fixed_join_index_in_band (st : NmJoinState) (idx : UInt8)
    (h : processJoinFixed st = some idx) : idx.toNat < st.maxNodes.toNat := by
  unfold processJoinFixed at h
  split at h
  · simp only at h
    split at h
    · rename_i h2; simp only [Option.some.injEq] at h; rw [← h]; exact h2
    · simp at h
  · simp at h

/-- With the fix the fourth joiner of the three-node example is rejected. -/
theorem fixed_join_three_nodes :
    processJoinFixed (afterBoundary (afterJoin (afterBoundary (afterJoin (freshNm 3) 1)) 2))
      = none := by
  decide

/-- The fix keeps accepting while an index is free inside the band. -/
theorem fixed_join_still_accepts :
    processJoinFixed (freshNm 3) = some 1 ∧
    processJoinFixed (afterBoundary (afterJoin (freshNm 3) 1)) = some 2 := by
  decide

/-- An accepted index inside the band gets its control turn: a follower
    whose index is below the announced node count, in a superframe that holds
    the sync and control bands, has CONTROL_TX in slot `sync + index`. -/
theorem fixed_join_member_has_control_slot (ctx : Ctx) (nodes : List NodeView) (fl : FloatInputs)
    (hop : UInt8) (hf : ctx.networkManager ≠ ctx.nodeAddress) (hnm : ctx.networkManager ≠ 0)
    (hmax : ctx.myIdx.toNat < ctx.maxNodes.toNat)
    (hcount : ctx.myIdx.toNat < ctx.beaconNodeCount.toNat)
    (hroom : ctx.depth.toNat + 1 + ctx.beaconNodeCount.toNat
              ≤ (computeBandSizes ctx nodes fl).slotCount.toNat) :
    (rebuild ctx nodes fl hop)[ctx.depth.toNat + 1 + ctx.myIdx.toNat]?
      = some (mkSlot (ctx.depth.toNat + 1 + ctx.myIdx.toNat) (.controlTx, ctx.nodeAddress)) := by
  have hb := bands_exact ctx nodes fl
  simp only at hb
  have hcf := control_follower ctx nodes hf
  have hm := ctx.maxNodes.toNat_lt
  have hidx : ctx.myIdx ≠ 0xFF := by
    intro h; rw [h] at hmax; simp at hmax; omega
  have hn1 : (layout (computeBandSizes ctx nodes fl)).n1 = ctx.depth.toNat + 1 := by
    simp only [layout, hb.2.1]; omega
  have hn2 : ctx.myIdx.toNat < (layout (computeBandSizes ctx nodes fl)).n2 := by
    simp only [layout, hb.2.1, hb.1, hcf]; omega
  have := control_turn ctx nodes (computeBandSizes ctx nodes fl) hop hidx hnm hn2
  rw [hn1] at this
  rw [rebuild, table_get _ _ _ _ _ (by omega), this]

end LoRaMesher.Slots
