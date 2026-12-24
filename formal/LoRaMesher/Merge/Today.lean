/-
  LoRaMesher.Merge.Today
  What the firmware does today with a frame of another network. C++ read at
  upstream main 6f8ef0a plus the zero slot duration fix (worktree
  lm-fix-beacon), files under src/protocols/lora_mesh/.

  Only the decisions that depend on the network are mirrored: the gate at
  the top of `ProcessSyncBeacon`, the manager branch of `ProcessNMClaim`, and
  the part of `ProcessRoutingTableMessage` that inserts the sender and its
  control slot index. Timing, link quality and route selection are left out.

  A theorem here is about this reduced model. The two `defect_` theorems
  below were found by reading and are not confirmed by a GoogleTest yet.
-/
import LoRaMesher.Basic

namespace LoRaMesher.Merge

/-- i_network_service.hpp, `ProtocolState`. -/
inductive PState where
  | initializing | discovery | joining | normal | manager | faultRecovery | election
  deriving DecidableEq, Repr

/-- What `ProcessSyncBeacon` does with a beacon. `adopt`: it takes the network
    id, the manager, the slot count and the timing of the beacon. -/
inductive BeaconAction where
  | ignore | logOnly | adopt
  deriving DecidableEq, Repr

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ProcessSyncBeacon (reduced)
/-- services/network_service.cpp:3117-3194, `ProcessSyncBeacon`, with
    `kNetworkMergeEnabled = false` (network_service.hpp:56). `own` is
    `network_id_`, `bid` the id in the beacon. The branch of a manager that
    listens after a warm restart (3199-3214) is left out. -/
def beaconGate (st : PState) (own bid : UInt16) : BeaconAction :=
  if st = .manager then
    if own ≠ 0 ∧ bid ≠ 0 ∧ bid ≠ own then .logOnly else .ignore
  else if st = .initializing then .ignore
  else if own ≠ 0 ∧ bid ≠ 0 ∧ bid ≠ own ∧ (st = .normal ∨ st = .joining) then .ignore
  else .adopt

/-- A joined member drops the beacon of another network. Nothing is counted,
    nothing is reported to the application. -/
theorem today_member_drops_foreign_beacon (own bid : UInt16) (h0 : own ≠ 0) (hb : bid ≠ 0)
    (hne : bid ≠ own) :
    beaconGate .normal own bid = .ignore ∧ beaconGate .joining own bid = .ignore := by
  simp [beaconGate, h0, hb, hne]

/-- A manager never adopts anything from a beacon. For another network id it
    writes a debug log line. -/
theorem today_manager_logs_foreign_beacon (own bid : UInt16) (h0 : own ≠ 0) (hb : bid ≠ 0)
    (hne : bid ≠ own) : beaconGate .manager own bid = .logOnly := by
  simp [beaconGate, h0, hb, hne]

/-- Two managers with the same network id (the two halves of one network
    after a split) do not even log each other. -/
theorem today_manager_blind_to_same_id (own : UInt16) :
    beaconGate .manager own own = .ignore := by
  simp [beaconGate]

/-- A node without a network (discovery, fault recovery, election) adopts
    the beacon of any network, also when it still remembers another id. -/
theorem today_orphan_adopts_any_network (own bid : UInt16) :
    beaconGate .discovery own bid = .adopt ∧ beaconGate .faultRecovery own bid = .adopt ∧
    beaconGate .election own bid = .adopt := by
  simp [beaconGate]

/-- A member whose network split in two adopts the beacon of the other half:
    same id, so the gate lets it through whoever the manager is. -/
theorem today_member_adopts_same_id_other_manager (own : UInt16) :
    beaconGate .normal own own = .adopt := by
  simp [beaconGate]

/-- A beacon with network id 0, or a node whose own id is still 0, passes the
    gate in every state but manager and initializing. -/
theorem today_zero_id_passes (own : UInt16) : beaconGate .normal own 0 = .adopt := by
  simp [beaconGate]

/-! ## NM_CLAIM received by a manager -/

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ProcessNMClaim (reduced)
/-- services/network_service.cpp:4130-4159, `ProcessNMClaim` in state
    NETWORK_MANAGER. The manager yields when the priority value of the claim
    is lower. The network id of the claim and `kNetworkMergeEnabled` are not
    tested. The flag only gates the claim a manager would send (3123). -/
def managerYieldsToClaim (ownPriority claimPriority : UInt8) (_ownId _claimId : UInt16) : Bool :=
  claimPriority < ownPriority

/-- DEFECT (same root as defect 3.2 of the state machine report, here across
    networks): a claim sent during the election of another network makes this
    manager stop its beacons and go to discovery, with merge disabled. -/
theorem defect_foreign_claim_dissolves_manager :
    managerYieldsToClaim 100 65 0x1111 0x2222 = true := by
  decide

/-- The manager branch with the test that is missing. -/
def managerYieldsToClaimFixed (mergeEnabled : Bool) (ownPriority claimPriority : UInt8)
    (ownId claimId : UInt16) : Bool :=
  (mergeEnabled || claimId == ownId) && claimPriority < ownPriority

theorem fixed_foreign_claim_ignored (p q : UInt8) (a b : UInt16) (h : b ≠ a) :
    managerYieldsToClaimFixed false p q a b = false := by
  simp [managerYieldsToClaimFixed, h]

/-! ## ROUTE_TABLE received from a node of another network -/

/-- A routing table row reduced to the address and the control slot index
    (0xFF: none). -/
structure RtNode where
  addr : UInt16
  idx : UInt8
  deriving DecidableEq, Repr

/-- The ROUTE_TABLE header fields used here (routing_table_header.hpp:145-150).
    The frame carries the manager address of the sender and no network id. -/
structure RtFrame where
  src : UInt16
  hdrManager : UInt16
  srcIdx : UInt8

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ProcessRoutingTableMessage (reduced)
/-- services/network_service.cpp:342-428 and
    routing/distance_vector_routing_table.cpp:811-960, reduced. The header
    manager is used only when the node has no manager yet (379). The sender
    is inserted as a direct neighbour when the table has room (929-960) and
    its own control slot index is stored when it is below
    `max_network_nodes` (418-421, table 606-621). No state and no network is
    tested. `RemoveOldestNode` on a full table is left out. -/
def processRouting (maxNodes : Nat) (table : List RtNode) (f : RtFrame) : List RtNode :=
  let idx := if f.srcIdx ≠ 0xFF ∧ f.srcIdx.toNat < maxNodes then f.srcIdx else 0xFF
  if table.any (fun n => n.addr == f.src) then
    table.map (fun n => if n.addr == f.src ∧ idx ≠ 0xFF then { n with idx := idx } else n)
  else if table.length < maxNodes then table ++ [⟨f.src, idx⟩]
  else table

-- mirrors: src/protocols/lora_mesh/services/slot_scheduler.cpp::SlotScheduler::ComputeBandSizes (reduced)
/-- services/slot_scheduler.cpp:89-107, `ComputeBandSizes`, manager branch:
    the control band is the highest index in the routing table plus one,
    capped at `max_network_nodes`. Reservations are left out. -/
def controlBand (maxNodes : Nat) (myIdx : UInt8) (table : List RtNode) : Nat :=
  let m := table.foldl (fun acc n =>
    if n.idx ≠ 0xFF ∧ n.idx.toNat < maxNodes ∧ acc < n.idx.toNat then n.idx.toNat else acc)
    (if myIdx ≠ 0xFF then myIdx.toNat else 0)
  min (m + 1) maxNodes

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ShouldAcceptJoin (reduced)
/-- services/network_service.cpp:3024-3028, `ShouldAcceptJoin`: the capacity
    test counts every row of the routing table. -/
def joinHasRoom (maxNodes : Nat) (table : List RtNode) (pending : Nat) : Bool :=
  table.length + pending < maxNodes

/-- DEFECT (model, to confirm with a test): manager 0x0001 of a network of
    three nodes hears one ROUTE_TABLE frame of node 0x0B07 of another network
    (manager 0x0B01, control slot index 30). The stranger enters the routing
    table and the control band grows from 3 slots to 31. The data band grows
    with it (two slots per index). -/
theorem defect_foreign_routing_frame_inflates_control_band :
    let table : List RtNode := [⟨0x0002, 1⟩, ⟨0x0003, 2⟩]
    let frame : RtFrame := ⟨0x0B07, 0x0B01, 30⟩
    controlBand 50 0 table = 3 ∧ controlBand 50 0 (processRouting 50 table frame) = 31 := by
  decide

/-- DEFECT, second consequence: strangers take rows of the table, and the
    join capacity test counts them. With 48 rows of strangers a network of
    three nodes rejects a fourth. -/
theorem defect_foreign_routing_frames_block_joins :
    let table : List RtNode := [⟨0x0002, 1⟩, ⟨0x0003, 2⟩]
    let strangers : List RtFrame := (List.range 48).map (fun i => ⟨(0x0B00 + i).toUInt16, 0x0B01, 0xFF⟩)
    joinHasRoom 50 table 0 = true ∧
    joinHasRoom 50 (strangers.foldl (processRouting 50) table) 0 = false := by
  decide

/-- The fix: a node that has a manager drops a ROUTE_TABLE frame whose header
    names another manager. With a network id in the frame the test would be
    on the id. During a change of manager inside one network the header
    differs for a short time, so the firmware fix has to accept the old and
    the new manager for a few superframes. -/
def processRoutingFixed (ownManager : UInt16) (maxNodes : Nat) (table : List RtNode)
    (f : RtFrame) : List RtNode :=
  if ownManager ≠ 0 ∧ f.hdrManager ≠ ownManager then table else processRouting maxNodes table f

theorem fixed_foreign_routing_frame_dropped (own : UInt16) (maxNodes : Nat) (table : List RtNode)
    (f : RtFrame) (h0 : own ≠ 0) (hne : f.hdrManager ≠ own) :
    processRoutingFixed own maxNodes table f = table := by
  simp [processRoutingFixed, h0, hne]

theorem fixed_own_routing_frame_unchanged (own : UInt16) (maxNodes : Nat) (table : List RtNode)
    (f : RtFrame) (h : f.hdrManager = own) :
    processRoutingFixed own maxNodes table f = processRouting maxNodes table f := by
  simp [processRoutingFixed, h]

theorem fixed_control_band_unchanged :
    let table : List RtNode := [⟨0x0002, 1⟩, ⟨0x0003, 2⟩]
    let frame : RtFrame := ⟨0x0B07, 0x0B01, 30⟩
    controlBand 50 0 (processRoutingFixed 0x0001 50 table frame) = 3 := by
  decide

/-! ## Data frames -/

/-- services/network_service.cpp:2296-2307 (unicast) and 2604-2613
    (broadcast). A data frame carries no network id. Unicast is taken when
    `next_hop` is the node. A broadcast is taken from any sender, delivered to
    the application and forwarded, unless the pair (source, sequence) was
    seen. -/
def unicastTaken (me nextHop src : UInt16) : Bool := src != me && nextHop == me

def broadcastTaken (me src : UInt16) (seen : Bool) : Bool := src != me && !seen

/-- A broadcast of another network that a border node hears is delivered to
    its application and forwarded into its own network. -/
theorem today_foreign_broadcast_crosses (me src : UInt16) (h : src ≠ me) :
    broadcastTaken me src false = true := by
  simp [broadcastTaken, h]

end LoRaMesher.Merge
