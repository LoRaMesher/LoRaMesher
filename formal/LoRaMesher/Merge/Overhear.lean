/-
  LoRaMesher.Merge.Overhear
  When does a node of one network have its radio in receive while a node of
  another network transmits, and what does it cost to listen more.

  The slot table is the one of `SlotScheduler::FillSlotTableLocked`
  (services/slot_scheduler.cpp:247-329), reduced to three kinds of slot.
  The superframe sizes, slot durations and airtimes are those of
  `Election/Numbers.lean` (kernel evaluations of the firmware formulas).
  Counts are in whole slots: a frame is taken as heard when the slot in which
  it starts is a listening slot of the receiver. A frame that straddles the
  end of the last listening slot of a run is lost, so the real figures are a
  little lower (factor about (slot - guard - airtime) / slot for the last
  slot of each run, estimated, not modelled).

  Every `_values` theorem is a kernel evaluation. Nothing here was measured.
-/
import LoRaMesher.Election.Numbers

namespace LoRaMesher.Merge

open LoRaMesher.Election (slotMs toa superframeSlots superframeMs syncBeaconBytes maxPacket)

inductive Kind where
  | rx | tx | sleep
  deriving DecidableEq, Repr

/-- A node as the slot table sees it: hop distance to the manager (0 for the
    manager), control slot index, and the indices of the nodes it hears. -/
structure Node where
  hop : Nat
  idx : Nat
  heard : List Nat

-- mirrors: src/protocols/lora_mesh/services/slot_scheduler.cpp::SlotScheduler::FillSlotTableLocked (reduced)
/-- services/slot_scheduler.cpp:247-329. `S` slots, `n` control slots, depth
    `d`. Sync band `d + 1` slots, control band `n`, data band `2 n` (two
    slots per index, default_data_slots), sleep, discovery tail `2 (d + 1)`.
    The own SYNC_BEACON_TX slot of a member counts as listening: the radio
    receives during the whole slot except for its own forward
    (lora_mesh_protocol.cpp, see the sleep report 1.1). -/
def kind (S n d : Nat) (x : Node) (q : Nat) : Kind :=
  if q < d + 1 then
    if q = 0 then (if x.hop = 0 then .tx else .rx)
    else if x.hop = q then .rx
    else if x.hop = q + 1 then .rx
    else .sleep
  else if q < d + 1 + n then
    if q - (d + 1) = x.idx then .tx else .rx
  else if q < d + 1 + n + 2 * n then
    let c := (q - (d + 1 + n)) / 2
    if c = x.idx then .tx else if x.heard.contains c then .rx else .sleep
  else if S - 2 * (d + 1) ≤ q ∧ q < S then .rx
  else .sleep

def listens (S n d : Nat) (x : Node) (q : Nat) : Bool := kind S n d x q == .rx

/-- Listening slots per superframe. -/
def listenSlots (S n d : Nat) (x : Node) : Nat := (List.range S).countP (listens S n d x)

/-- Slots in which a node transmits in an idle network: its beacon (slot 0
    for the manager, slot `hop` for a member that forwards) and its routing
    frame in its control slot. Data frames add the two data slots. -/
def txSlots (d : Nat) (y : Node) : List Nat := [y.hop, d + 1 + y.idx]

/-- The receiver `x` hears at least one of the frames sent in slots `tx` of
    the other superframe when that superframe starts `q` slots after its
    own. Both superframes have `S` slots of the same length. -/
def hearsAt (S n d : Nat) (x : Node) (tx : List Nat) (q : Nat) : Bool :=
  tx.any (fun o => listens S n d x ((o + q) % S))

/-- Number of slot offsets, out of `S`, at which `x` hears the other node. -/
def goodPhases (S n d : Nat) (x : Node) (tx : List Nat) : Nat :=
  (List.range S).countP (hearsAt S n d x tx)

/-- Longest run of consecutive slot offsets at which `x` hears nothing, the
    superframe taken as a circle. -/
def longestDeafRun (S n d : Nat) (x : Node) (tx : List Nat) : Nat :=
  ((List.range (2 * S)).foldl (fun (acc : Nat × Nat) q =>
    if hearsAt S n d x tx (q % S) then (0, acc.2) else (acc.1 + 1, max acc.2 (acc.1 + 1)))
    (0, 0)).2

/-! ## The nodes of the scenarios -/

/-- 10 nodes, depth 2 (the scenario of the sleep report). -/
def leaf10 : Node := ⟨2, 9, [7, 8]⟩
def relay10 : Node := ⟨1, 1, [0, 2, 3]⟩
def manager10 : Node := ⟨0, 0, [1, 2, 3]⟩
/-- 50 nodes, depth 3. -/
def leaf50 : Node := ⟨3, 49, [47, 48]⟩
def relay50 : Node := ⟨1, 1, [0, 2, 3, 4]⟩
/-- The node of the other network that is in range: a leaf at hop 2 with
    control slot index 5. -/
def otherLeaf : Node := ⟨2, 5, []⟩
def otherManager : Node := ⟨0, 0, []⟩

/-- First superframe, counted from 0 and below `bound`, in which `x` hears
    the other node, when the other superframe starts `φ` slots after the own
    one and moves `step` slots further every superframe (`step` is the
    difference of the two superframe lengths). -/
def waitSuperframes (S n d : Nat) (x : Node) (tx : List Nat) (step bound φ : Nat) : Option Nat :=
  (List.range bound).find? (fun k => hearsAt S n d x tx ((φ + k * step) % S))

/-- Worst case over all starting offsets. `none`: some offset never hears
    within `bound` superframes. -/
def worstWait (S n d : Nat) (x : Node) (tx : List Nat) (step bound : Nat) : Option Nat :=
  (List.range S).foldl (fun acc φ =>
    match acc, waitSuperframes S n d x tx step bound φ with
    | some m, some k => some (max m k)
    | _, _ => none) (some 0)

/-! ## Evaluations: who listens when -/

/-- Listening slots per superframe, the own sync slot of a member included.
    The sleep study counts 21, 22, 21, 63 and 66 RX slots for the same
    nodes without that slot. -/
theorem listenSlots_values :
    listenSlots 198 10 2 leaf10 = 22 ∧ listenSlots 198 10 2 relay10 = 23 ∧
    listenSlots 198 10 2 manager10 = 21 ∧ listenSlots 243 50 3 leaf50 = 64 ∧
    listenSlots 243 50 3 relay50 = 67 := by
  decide +kernel

/-- A manager alone listens in 2 slots of its 173 (SF7): its discovery tail. -/
theorem lone_manager_listens_values :
    superframeSlots 7 1 0 = 173 ∧ listenSlots 173 1 0 ⟨0, 0, []⟩ = 2 := by
  decide +kernel

/-- EQUAL SUPERFRAMES. Slot offsets, out of all, at which a border leaf
    hears a border leaf of the other network (its forwarded beacon or its
    routing frame). The offset is fixed while both superframes have the same
    length, so this is the share of pairs that hear each other at once and
    the rest do not until the clocks drift. Beacon of the other manager
    alone: 22 of 198.
    10 nodes SF7: 32 of 198 (16 %). 10 nodes SF9 or SF12: 32 of 255 (13 %).
    50 nodes SF7: 76 of 243 (31 %). 50 nodes SF9 or SF12: 76 of 255 (30 %). -/
theorem goodPhases_values :
    goodPhases 198 10 2 leaf10 [0] = 22 ∧
    goodPhases 198 10 2 leaf10 (txSlots 2 otherLeaf) = 32 ∧
    goodPhases 255 10 2 leaf10 (txSlots 2 otherLeaf) = 32 ∧
    goodPhases 243 50 3 leaf50 (txSlots 3 otherLeaf) = 76 ∧
    goodPhases 255 50 3 leaf50 (txSlots 3 otherLeaf) = 76 := by
  decide +kernel

/-- Longest run of offsets, in slots, at which the border leaf hears nothing. -/
theorem longestDeafRun_values :
    longestDeafRun 198 10 2 leaf10 (txSlots 2 otherLeaf) = 155 ∧
    longestDeafRun 255 10 2 leaf10 (txSlots 2 otherLeaf) = 212 ∧
    longestDeafRun 243 50 3 leaf50 (txSlots 3 otherLeaf) = 88 ∧
    longestDeafRun 255 50 3 leaf50 (txSlots 3 otherLeaf) = 88 := by
  decide +kernel

/-- Hours for two superframe clocks with a relative error of `ppm` parts per
    million to slide `gapMs` against each other. The superframe length drops
    out. -/
def crossHours (gapMs ppm : Nat) : Nat := gapMs * 1000000 / ppm / 3600000

/-- DRIFT. Time to slide across the longest deaf run at 20 ppm between the
    two managers: 1076 h (45 days) at SF7 with 10 nodes, 2208 h at SF9,
    7655 h (319 days) at SF12, 611 h at SF7 with 50 nodes, 3177 h at SF12
    with 50 nodes. At 40 ppm half of that. Drift does not make two networks
    find each other in any useful time. -/
theorem drift_cross_values :
    crossHours (155 * slotMs 7) 20 = 1076 ∧ crossHours (212 * slotMs 9) 20 = 2208 ∧
    crossHours (212 * slotMs 12) 20 = 7655 ∧ crossHours (88 * slotMs 7) 20 = 611 ∧
    crossHours (88 * slotMs 12) 20 = 3177 := by
  decide +kernel

/-- UNEQUAL SUPERFRAMES. When the two networks have different sizes at SF7
    their superframes differ and the offset steps every superframe. Worst
    case over all starting offsets, in superframes of the other network:
    a leaf of 10 nodes (198 slots) hears a leaf of a 50 node network (243)
    within 13, a leaf of a 5 node network (184) within 14, a manager that is
    alone (173) within 31. A leaf of the 50 node network hears the lone
    manager within 7 and a leaf of the 10 node network within 5. -/
theorem unequal_wait_values :
    worstWait 198 10 2 leaf10 [2, 9] 45 60 = some 12 ∧
    worstWait 198 10 2 leaf10 [2, 8] 184 200 = some 13 ∧
    worstWait 198 10 2 leaf10 [0, 1] 173 200 = some 30 ∧
    worstWait 243 50 3 leaf50 [0, 1] 173 250 = some 6 ∧
    worstWait 243 50 3 leaf50 [2, 8] 198 250 = some 4 := by
  decide +kernel

/-- With equal superframes the offset never moves: some offsets never hear,
    however long the wait (300 superframes checked). -/
theorem equal_superframes_never :
    worstWait 198 10 2 leaf10 (txSlots 2 otherLeaf) 198 300 = none := by
  decide +kernel

/-- The superframe sizes that make the difference: at SF7 they follow the
    node count, at SF12 every network sits at the cap of 255 slots and all
    networks have equal superframes. -/
theorem superframe_sizes_values :
    superframeSlots 7 1 0 = 173 ∧ superframeSlots 7 5 1 = 184 ∧ superframeSlots 7 10 2 = 198 ∧
    superframeSlots 7 25 2 = 242 ∧ superframeSlots 7 50 3 = 243 ∧
    superframeSlots 9 1 0 = 211 ∧ superframeSlots 9 5 1 = 233 ∧ superframeSlots 9 10 2 = 255 ∧
    superframeSlots 12 1 0 = 255 ∧ superframeSlots 12 5 1 = 255 ∧ superframeSlots 12 25 2 = 255 := by
  decide +kernel

/-- Superframe durations in ms used in the time estimates of the report. -/
theorem superframe_ms_values :
    superframeMs 7 1 0 = 86500 ∧ superframeMs 7 5 1 = 92000 ∧ superframeMs 7 25 2 = 121000 ∧
    superframeMs 7 50 3 = 121500 ∧ superframeMs 9 1 0 = 158250 ∧ superframeMs 9 5 1 = 174750 ∧
    superframeMs 9 25 2 = 191250 ∧ superframeMs 12 5 1 = 663000 := by
  decide +kernel

/-! ## Evaluations: what detection costs when nothing is ever found -/

/-- Average current in µA of a radio state held `onMs` out of every
    `periodMs`. Currents are the maintainers' SX1276 figures quoted in the sleep
    report: receive 11.5 mA, transmit 46.71 mA at 2 dBm. -/
def avgMicroAmp (onMs periodMs currentUA : Nat) : Nat := onMs * currentUA / periodMs

/-- FULL SCAN once a day: the node stays in receive for the longest
    superframe its configuration allows. Cap of 255 slots (main): 16, 25 and
    88 µA at SF7, SF9, SF12. Cap of 512 slots (pull request 161): 34, 51 and
    177 µA. The radio of a leaf draws 1400, 1180 and 1250 µA today (sleep
    report), so the scan adds 1.1 %, 2.1 % and 7.0 % (main). -/
theorem daily_scan_values :
    avgMicroAmp (255 * slotMs 7) 86400000 11500 = 16 ∧
    avgMicroAmp (255 * slotMs 9) 86400000 11500 = 25 ∧
    avgMicroAmp (255 * slotMs 12) 86400000 11500 = 88 ∧
    avgMicroAmp (512 * slotMs 7) 86400000 11500 = 34 ∧
    avgMicroAmp (512 * slotMs 9) 86400000 11500 = 51 ∧
    avgMicroAmp (512 * slotMs 12) 86400000 11500 = 177 := by
  decide +kernel

/-- SWEEPING LISTEN SLOT: one extra receive slot per superframe at a moving
    position, 10 nodes: 58, 45 and 45 µA. It covers the whole superframe
    once every 198 or 255 superframes (5.4 h, 13.5 h, 47 h). -/
theorem sweep_slot_values :
    avgMicroAmp (slotMs 7) (superframeMs 7 10 2) 11500 = 58 ∧
    avgMicroAmp (slotMs 9) (superframeMs 9 10 2) 11500 = 45 ∧
    avgMicroAmp (slotMs 12) (superframeMs 12 10 2) 11500 = 45 := by
  decide +kernel

/-- STRAY BEACON: one extra copy of the beacon per superframe sent at a
    moving position, 10 nodes: 26, 45 and 92 µA, and 575, 967 and 1989 parts
    per million of duty cycle (0.06 %, 0.10 %, 0.20 %). -/
theorem stray_beacon_values :
    avgMicroAmp (toa 7 syncBeaconBytes) (superframeMs 7 10 2) 46710 = 26 ∧
    avgMicroAmp (toa 9 syncBeaconBytes) (superframeMs 9 10 2) 46710 = 45 ∧
    avgMicroAmp (toa 12 syncBeaconBytes) (superframeMs 12 10 2) 46710 = 92 ∧
    toa 7 syncBeaconBytes * 1000000 / superframeMs 7 10 2 = 575 ∧
    toa 9 syncBeaconBytes * 1000000 / superframeMs 9 10 2 = 967 ∧
    toa 12 syncBeaconBytes * 1000000 / superframeMs 12 10 2 = 1989 := by
  decide +kernel

/-- A stray beacon whose position moves `step` slots per superframe lands,
    within `bound` superframes and from every starting offset, in a slot of
    the other network's discovery tail (`tail` slots at the end of its `S`)
    that is followed by another tail slot, so the frame is heard whole. -/
def strayHits (S tail step bound : Nat) : Bool :=
  (List.range S).all (fun φ => (List.range bound).any (fun k =>
    let p := (φ + k * step) % S
    decide (S - tail ≤ p ∧ p + 1 < S)))

/-- BOUNDED DETECTION with equal superframes: every node of the other
    network listens in its discovery tail, 6 slots at depth 2. A step of 5
    slots reaches it within 40 superframes of 198 slots (66 min at SF7) and
    within 51 superframes of 255 slots (2.7 h at SF9, 9.4 h at SF12). 39 are
    not enough. Against a manager alone (tail of 2 slots) the step must be 1
    slot: 173 superframes. -/
theorem stray_beacon_bound_values :
    strayHits 198 6 5 40 = true ∧ strayHits 198 6 5 39 = false ∧ strayHits 255 6 5 51 = true ∧
    strayHits 243 8 7 35 = true ∧ strayHits 173 2 1 173 = true := by
  decide +kernel

/-! ## Evaluations: damage while two networks overlap -/

/-- Superframes during which two beacons keep overlapping at a border node
    once drift has brought them together, at 20 ppm: 57 at SF7 and 198 at
    SF12. The member leaves its network after 5 missed beacons
    (`kMaxNoReceivedSyncBeacons`), so such a passage costs the border node
    its network unless the stronger frame captures the receiver. -/
theorem beacon_jam_superframes_values :
    (2 * toa 7 syncBeaconBytes) * 1000000 / (superframeMs 7 10 2 * 20) = 57 ∧
    (2 * toa 12 syncBeaconBytes) * 1000000 / (superframeMs 12 10 2 * 20) = 198 := by
  decide +kernel

/-- A node in discovery listens for 30 s (three superframes of 10 slots of
    1000 ms, i_superframe_service.hpp:105-111) before an AUTO node creates
    its own network. Share of the superframe of a running network of 10
    nodes that this window covers, in thousandths: 303 at SF7, 156 at SF9,
    45 at SF12. Read from the constants, not traced through every start path
    and not tested. -/
theorem discovery_window_share_values :
    30000 * 1000 / superframeMs 7 10 2 = 303 ∧ 30000 * 1000 / superframeMs 9 10 2 = 156 ∧
    30000 * 1000 / superframeMs 12 10 2 = 45 := by
  decide +kernel

/-- Airtime of the frames of the proposals, ms at SF7, SF9, SF12: a 16 byte
    MERGE_REQ or MERGE_GRANT (51, 165, 1319), the 21 byte beacon of pull
    request 161 (57, 185, 1483), a 30 byte beacon with the switch
    announcement (72, 226, 1647). -/
theorem merge_frame_airtime_values :
    toa 7 16 = 51 ∧ toa 9 16 = 165 ∧ toa 12 16 = 1319 ∧
    toa 7 21 = 57 ∧ toa 9 21 = 185 ∧ toa 12 21 = 1483 ∧
    toa 7 30 = 72 ∧ toa 9 30 = 226 ∧ toa 12 30 = 1647 := by
  decide +kernel

end LoRaMesher.Merge
