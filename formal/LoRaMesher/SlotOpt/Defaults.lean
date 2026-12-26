/-
  LoRaMesher.SlotOpt.Defaults
  The numbers of the default configuration, and the small examples of the
  report.

  Default configuration (protocol_configuration.hpp:217-222, 721-735,
  radio_configuration.hpp:46-49): bandwidth 125 kHz, coding rate 4/5,
  preamble 8, guard 50 ms, `default_data_slots = 2`, `max_data_slots = 100`,
  `max_network_nodes = 50`, `churn_margin_slots = 2`, target TX duty cycle
  1 %, `max_packet_size` capped per spreading factor
  (`RadioConfig::GetMaxPacketSizeForSf`, radio_configuration.cpp:125-143:
  242 bytes at SF7, 115 at SF9, 51 at SF12).
-/
import LoRaMesher.Timing.Airtime
import LoRaMesher.Timing.Guard
import LoRaMesher.SlotOpt.Delay

namespace LoRaMesher.SlotOpt

open LoRaMesher.Slots LoRaMesher.Timing

/-! ### Slot duration and superframe length at the defaults -/

/-- Time on air of the largest packet, by the firmware's own formula
    (`CalculateTimeOnAirMs`). SF7: 379 ms, SF9: 615 ms, SF12: 2466 ms. -/
theorem default_max_toa :
    calculateTimeOnAirMs 7 125 5 242 8 true true (shouldEnableLdro 7 125) = 379 ∧
    calculateTimeOnAirMs 9 125 5 115 8 true true (shouldEnableLdro 9 125) = 615 ∧
    calculateTimeOnAirMs 12 125 5 51 8 true true (shouldEnableLdro 12 125) = 2466 := by
  decide +kernel

/-- Slot duration (`CalculateMinSlotDuration`): SF7 500 ms, SF9 750 ms,
    SF12 2600 ms. -/
theorem default_slot_ms :
    minSlotDuration 379 50 = 500 ∧ minSlotDuration 615 50 = 750 ∧
    minSlotDuration 2466 50 = 2600 := by
  decide

/-- Manager TX time per superframe as `CalculateNMTxTimeMs` computes it
    (network_service.cpp:1748-1759): one sync beacon (20 bytes), one routing
    table message (13 + 10 * (N - 1) bytes, at most 255) and
    `default_data_slots = 2` packets of the largest size. -/
def nmTxMs (sf maxPkt n : Nat) : Nat :=
  let toa := fun bytes => calculateTimeOnAirMs sf 125 5 bytes 8 true true (shouldEnableLdro sf 125)
  toa 20 + toa (min (13 + 10 * (n - 1)) 255) + 2 * toa maxPkt

theorem default_nm_tx_ms :
    nmTxMs 7 242 4 = 902 ∧ nmTxMs 7 242 10 = 989 ∧ nmTxMs 7 242 50 = 1215 ∧
    nmTxMs 9 115 10 = 1989 ∧ nmTxMs 9 115 50 = 2665 ∧
    nmTxMs 12 51 10 = 10355 ∧ nmTxMs 12 51 50 = 15270 := by
  decide +kernel

/-- `computed_slots` of `ComputeBandSizes` (slot_scheduler.cpp:152-156) in
    exact arithmetic: `min(ceil(tx_ms / 0.01 / slot_ms), 255)`. The firmware
    computes it in `float`. For the values below the float result was
    checked by hand to be the same (the closest case is 1215 ms at SF7, an
    exact 243.0). In the plan it enters as the free input
    `FloatInputs.dutySlots`. -/
def dutySlotsExact (txMs slotMs : Nat) : Nat := min ((txMs * 100 + slotMs - 1) / slotMs) 255

theorem default_duty_slots :
    dutySlotsExact 902 500 = 181 ∧ dutySlotsExact 989 500 = 198 ∧
    dutySlotsExact 1215 500 = 243 ∧
    dutySlotsExact 1989 750 = 255 ∧ dutySlotsExact 2665 750 = 255 ∧
    dutySlotsExact 10355 2600 = 255 ∧ dutySlotsExact 15270 2600 = 255 := by
  decide

/-- With PR 161 (`feat/slot-config`) the ceiling of the superframe moves from
    255 to 512 slots (`max_superframe_slots`), so the duty-cycle term is cut
    later: SF9 266 slots (10 nodes) and 356 (50 nodes), SF12 399 and 512. The
    SF7 values stay. Superframe duration then: SF9 199.5 s and 267 s, SF12
    1037.4 s and 1331.2 s. -/
theorem pr161_duty_slots :
    let duty := fun txMs slotMs => min ((txMs * 100 + slotMs - 1) / slotMs) 512
    (duty 989 500, duty 1215 500, duty 1989 750, duty 2665 750, duty 10355 2600,
      duty 15270 2600) = (198, 243, 266, 356, 399, 512) ∧
    (266 * 750, 356 * 750, 399 * 2600, 512 * 2600) = (199500, 267000, 1037400, 1331200) := by
  decide

/-- THE SUPERFRAME IS SET BY THE DUTY CYCLE TERM. For the network creator,
    whenever the duty-cycle slot count is at least 16, at least the sleep
    floor, at least the active band plus the churn margin, and at least the
    announced size, the superframe has exactly `dutySlots` slots. The band
    sizes do not appear in the result. -/
theorem slotCount_is_duty (ctx : Ctx) (nodes : List NodeView) (fl : FloatInputs)
    (hc : ctx.networkCreator = true) (h16 : 16 ≤ fl.dutySlots.toNat)
    (hfloor : ∀ v, fl.sleepFloor = some v → v.toNat ≤ fl.dutySlots.toNat)
    (hact : (computeBandSizes ctx nodes fl).totalActive.toNat + ctx.churn.toNat
      ≤ fl.dutySlots.toNat)
    (hann : ctx.slotsPerSuperframe.toNat ≤ fl.dutySlots.toNat) :
    (computeBandSizes ctx nodes fl).slotCount.toNat = fl.dutySlots.toNat := by
  have hd := fl.dutySlots.toNat_lt
  have hch := ctx.churn.toNat_lt
  simp only [computeBandSizes] at hact ⊢
  generalize bandActive ctx (controlSlots ctx nodes) = act at hact ⊢
  have hsf : (superframeSlots ctx fl act).toNat = fl.dutySlots.toNat := by
    unfold superframeSlots
    simp only [hc, ite_true]
    cases hfl : fl.sleepFloor with
    | none =>
      simp only
      u2n
      rw [Nat.mod_eq_of_lt (by omega)]; omega
    | some v =>
      have := hfloor v hfl
      simp only
      u2n
      rw [Nat.mod_eq_of_lt (by omega)]; omega
  rw [slotCountOf_toNat, hsf]; omega

/-- NO GAIN IN SUPERFRAME LENGTH FROM A SHORTER ACTIVE BAND. Two managers
    with the same duty-cycle slot count build superframes of the same length
    whatever their control band, data band, depth or discovery band, as long
    as each fits under the duty-cycle term. So at the defaults removing a
    slot from the active band (a sync slot, a control slot by rotation, a
    data slot by spatial reuse) shortens no delay. It only turns an active
    slot into a sleep slot. -/
theorem no_gain_shorter_active_band (a b : Ctx) (na nb : List NodeView) (fa fb : FloatInputs)
    (hduty : fa.dutySlots = fb.dutySlots)
    (hca : a.networkCreator = true) (hcb : b.networkCreator = true)
    (h16 : 16 ≤ fa.dutySlots.toNat)
    (hfa : ∀ v, fa.sleepFloor = some v → v.toNat ≤ fa.dutySlots.toNat)
    (hfb : ∀ v, fb.sleepFloor = some v → v.toNat ≤ fb.dutySlots.toNat)
    (haa : (computeBandSizes a na fa).totalActive.toNat + a.churn.toNat ≤ fa.dutySlots.toNat)
    (hab : (computeBandSizes b nb fb).totalActive.toNat + b.churn.toNat ≤ fb.dutySlots.toNat)
    (hna : a.slotsPerSuperframe.toNat ≤ fa.dutySlots.toNat)
    (hnb : b.slotsPerSuperframe.toNat ≤ fb.dutySlots.toNat) :
    (computeBandSizes a na fa).slotCount = (computeBandSizes b nb fb).slotCount := by
  apply UInt16.toNat_inj.mp
  rw [slotCount_is_duty a na fa hca h16 hfa haa hna,
    slotCount_is_duty b nb fb hcb (by rw [← hduty]; exact h16) hfb hab hnb, hduty]

/-- The default manager: control index 0, network depth `depth`. The number
    of control indices in use comes from its routing table (`topNode`). -/
def defaultNm (depth : UInt8) : Ctx :=
  { nodeAddress := 1, networkManager := 1, inNmState := true, networkCreator := true,
    depth, slotsPerSuperframe := 0, beaconNodeCount := 1, myIdx := 0, reservedMax := 0,
    maxNodes := 50, maxData := 100, defData := 2, churn := 2 }

/-- A routing table whose highest control index is `n - 1`: `n` control
    indices in use. -/
def topNode (n : UInt8) : List NodeView := [⟨0x100, n - 1, true, 0⟩]

/-- Sleep floor `ceil(active / 0.7)` of the default `min_sleep_fraction`,
    in exact arithmetic. It never decides the size in the cases below. -/
def sleepFloorExact (active : Nat) : UInt16 := ((active * 10 + 6) / 7).toUInt16

/-- The manager's plan at the defaults: `n` nodes, depth 3, duty-cycle slot
    count `duty`, `active` active slots (for the sleep floor). -/
def defaultPlan (n : UInt8) (duty : UInt8) (active : Nat) : Plan :=
  computeBandSizes (defaultNm 3) (topNode n) ⟨duty, some (sleepFloorExact active)⟩

/-- Sync, control, data, discovery, active, total, sleep. -/
def planRow (p : Plan) : List Nat :=
  [p.syncBeacon.toNat, p.control.toNat, p.totalData.toNat, p.discovery.toNat,
   p.totalActive.toNat, p.slotCount.toNat, p.sleep.toNat]

/-- Plans of the default configuration at depth 3: the 4-node line of the
    report, 10 nodes and 50 nodes at SF7, 10 and 50 nodes at SF9 or SF12
    (255 slots). Columns: sync, control, data, discovery, active, total,
    sleep. -/
theorem default_plans :
    planRow (defaultPlan 4 181 24) = [4, 4, 8, 8, 24, 181, 157] ∧
    planRow (defaultPlan 10 198 42) = [4, 10, 20, 8, 42, 198, 156] ∧
    planRow (defaultPlan 50 243 162) = [4, 50, 100, 8, 162, 243, 81] ∧
    planRow (defaultPlan 10 255 42) = [4, 10, 20, 8, 42, 255, 213] ∧
    planRow (defaultPlan 50 255 162) = [4, 50, 100, 8, 162, 255, 93] := by
  decide

/-- Superframe duration in milliseconds at the defaults (slots times slot
    duration): SF7 with 10 nodes 99 s, SF7 with 50 nodes 121.5 s, SF9
    191.25 s, SF12 663 s. -/
theorem default_superframe_ms :
    198 * 500 = 99000 ∧ 243 * 500 = 121500 ∧ 255 * 750 = 191250 ∧ 255 * 2600 = 663000 := by
  decide

/-! ### The gain in seconds -/

/-- Band of the default configuration: `n` nodes, depth `depth`, superframe
    of `S` slots. -/
def defaultBand (S n depth : Nat) : Band := { S, base := depth + 1 + n, C := n, d := 2 }

/-- The band of the delay model is the band of the firmware's plan (10 nodes
    and 50 nodes at SF7). -/
theorem defaultBand_is_plan :
    bandOf (defaultNm 3) (defaultPlan 10 198 42) = defaultBand 198 10 3 ∧
    bandOf (defaultNm 3) (defaultPlan 50 243 162) = defaultBand 243 50 3 := by
  decide

/-- GAIN AT THE DEFAULTS, uplink over a line of `h + 1` hops whose
    transmitters hold the indices `h + 1, h, .., 1` (the manager, index 0, is
    the destination), packet ready at the start of superframe `n`, any
    network of `N` nodes with a superframe of `S` slots that holds the
    active band. Firmware's order: arrival in superframe `n + h`. Valley
    order: arrival in superframe `n`. Saved: `h` superframes, one per hop
    after the first. -/
theorem gain_default_line (S N depth h n : Nat) (hh : h + 1 < N)
    (hS : depth + 1 + N + N * 2 ≤ S) :
    (travel (fun _ => txAsc (defaultBand S N depth)) S (List.range' 1 (h + 1)).reverse (n, 0)).1
      = n + h ∧
    (travel (fun _ => txValley (defaultBand S N depth)) S (List.range' 1 (h + 1)).reverse
      (n, 0)).1 = n := by
  have hpath : (List.range' 1 (h + 1)).reverse = (h + 1) :: (List.range' 1 h).reverse := by
    rw [List.range'_concat, List.reverse_append]
    simp only [List.reverse_cons, List.reverse_nil, List.nil_append, List.cons_append]
    congr 1; omega
  have hpw : ((List.range' 1 (h + 1)).reverse).Pairwise (fun a b => b < a) := by
    rw [List.pairwise_reverse]
    exact List.pairwise_lt_range'
  have hall : ∀ k ∈ (List.range' 1 (h + 1)).reverse, k < (defaultBand S N depth).C := by
    intro k hk
    simp only [List.mem_reverse, List.mem_range'_1] at hk
    show k < N
    omega
  rw [hpath] at hpw hall ⊢
  have := gain_valley_uplink (defaultBand S N depth) (Nat.le_refl 2) hS (h + 1)
    (List.range' 1 h).reverse n 0 hpw hall (Nat.zero_le _)
  simp only [List.length_reverse, List.length_range'] at this
  exact ⟨this.1, this.2.1⟩

/-- Seconds saved per packet, uplink, at the defaults: `(h - 1)` superframes.
    Rows: SF7 10 nodes, SF7 50 nodes, SF9, SF12. Columns: 2, 3, 4, 5 hops.
    In milliseconds. -/
theorem gain_default_ms :
    ([198 * 500, 243 * 500, 255 * 750, 255 * 2600].map
      fun sfMs => [1, 2, 3, 4].map (fun k => k * sfMs))
    = [[99000, 198000, 297000, 396000], [121500, 243000, 364500, 486000],
       [191250, 382500, 573750, 765000], [663000, 1326000, 1989000, 2652000]] := by
  decide

/-! ### The 4-node line of the report -/

/-- A member of the 4-node line: control index `idx`, hop distance `idx`,
    beacon values of the manager's plan (181 slots, 4 nodes, depth 3). -/
def lineNode (idx : UInt8) : Ctx :=
  { nodeAddress := 1 + idx.toUInt16, networkManager := 1, inNmState := idx == 0,
    networkCreator := idx == 0, depth := 3, slotsPerSuperframe := 181, beaconNodeCount := 4,
    myIdx := idx, reservedMax := 0, maxNodes := 50, maxData := 100, defData := 2, churn := 2 }

def linePlan : Plan := computeBandSizes (lineNode 1) [] ⟨0, none⟩

/-- Owners of the 8 data slots of the 4-node line. Firmware: 0 0 1 1 2 2 3 3.
    Reversed: 3 3 2 2 1 1 0 0. Valley: 3 2 1 0 0 1 2 3. -/
theorem line_owners :
    (List.range 8).map (dataControlIndex (lineNode 1)) = [0, 0, 1, 1, 2, 2, 3, 3] ∧
    (List.range 8).map (ownDesc (lineNode 1) 4) = [3, 3, 2, 2, 1, 1, 0, 0] ∧
    (List.range 8).map (ownValley (lineNode 1) 4) = [3, 2, 1, 0, 0, 1, 2, 3] := by
  decide

/-- The data band of the line starts at slot 8 (4 sync, 4 control) and the
    superframe has 181 slots. -/
theorem line_band : bandOf (lineNode 1) linePlan = ⟨181, 8, 4, 2⟩ := by decide

/-- The 4-node line, node 3 sends to the manager (transmitters 3, 2, 1),
    packet ready at the start of superframe 0.
    Firmware: the manager has it at slot 11 of superframe 2, 373 slots later.
    Valley: at slot 11 of superframe 0, 11 slots later.
    Reversed: at slot 13 of superframe 0. -/
theorem line_uplink :
    travel (fun _ => txAsc ⟨181, 8, 4, 2⟩) 181 [3, 2, 1] (0, 0) = (2, 11) ∧
    travel (fun _ => txValley ⟨181, 8, 4, 2⟩) 181 [3, 2, 1] (0, 0) = (0, 11) ∧
    travel (fun _ => txDesc ⟨181, 8, 4, 2⟩) 181 [3, 2, 1] (0, 0) = (0, 13) := by
  decide +kernel

/-- The manager answers node 3 (transmitters 0, 1, 2).
    Firmware and valley: inside one superframe. Reversed: two superframes
    later. -/
theorem line_downlink :
    travel (fun _ => txAsc ⟨181, 8, 4, 2⟩) 181 [0, 1, 2] (0, 0) = (0, 13) ∧
    travel (fun _ => txValley ⟨181, 8, 4, 2⟩) 181 [0, 1, 2] (0, 0) = (0, 15) ∧
    travel (fun _ => txDesc ⟨181, 8, 4, 2⟩) 181 [0, 1, 2] (0, 0) = (2, 11) := by
  decide +kernel

/-- Request from node 3 to the manager and answer back to node 3
    (transmitters 3, 2, 1, then 0, 1, 2). Firmware: the answer arrives at
    slot 13 of superframe 3. Valley: at slot 15 of superframe 0. At SF7 that
    is 278 s against 7.5 s. -/
theorem line_round_trip :
    travel (fun _ => txAsc ⟨181, 8, 4, 2⟩) 181 [3, 2, 1, 0, 1, 2] (0, 0) = (3, 13) ∧
    travel (fun _ => txValley ⟨181, 8, 4, 2⟩) 181 [3, 2, 1, 0, 1, 2] (0, 0) = (0, 15) ∧
    absT 181 (3, 13) * 500 = 278000 ∧ absT 181 (0, 15) * 500 = 7500 := by
  decide +kernel

/-- MIXED FIRMWARE BREAKS. In the 4-node line, node 3 with the valley order
    and the manager with the firmware's order both hold a data TX slot at
    position 8. A change of order must reach every node of a network before
    it is switched on. -/
theorem mixed_order_collides :
    (slotAtW (ownValley (lineNode 3) 4) (lineNode 3) [] linePlan 3 8).type = .tx ∧
    (slotAt (lineNode 0) [] linePlan 0 8).type = .tx := by
  decide

/-! ### A tree -/

/-- A 7-node tree in join order: 0 is the manager, 1 and 2 its children, 3
    and 4 children of 1, 5 and 6 children of 2. Node 3 sends to node 6
    through the root (transmitters 3, 1, 0, 2). 7 nodes, depth 2, 190-slot
    superframe. Firmware: arrival in superframe 2. Valley: in superframe 0. -/
theorem tree_cross_path :
    (travel (fun _ => txAsc ⟨190, 10, 7, 2⟩) 190 [3, 1, 0, 2] (0, 0)).1 = 2 ∧
    (travel (fun _ => txValley ⟨190, 10, 7, 2⟩) 190 [3, 1, 0, 2] (0, 0)).1 = 0 := by
  decide +kernel

/-! ### What the valley order can cost -/

/-- Every path of 1 to 3 hops over distinct control indices. -/
def pathsUpTo (C : Nat) : Nat → List (List Nat)
  | 0 => [[]]
  | k + 1 => (pathsUpTo C k).flatMap fun l =>
      l :: (List.range C).filterMap fun i => if l.contains i then none else some (i :: l)

/-- EXHAUSTIVE CHECK on a small network (4 control indices, 2 data slots
    each, 20-slot superframe): for every path of up to 3 hops, in any order
    of indices, and every start slot, the valley order delivers at most 4
    slots later than the firmware's order. It never costs a superframe. The
    4 slots are a packet that just misses a slot that the firmware's order
    places later in the band. -/
theorem valley_costs_at_most_4_slots_small :
    (pathsUpTo 4 3).all (fun l => (List.range 20).all fun p =>
      absT 20 (travel (fun _ => txValley ⟨20, 6, 4, 2⟩) 20 l (0, p))
        ≤ absT 20 (travel (fun _ => txAsc ⟨20, 6, 4, 2⟩) 20 l (0, p)) + 4) = true := by
  decide +kernel

/-! ### Alternating the direction per superframe (needs a superframe counter) -/

/-- Firmware's order in even superframes, reversed in odd ones. Every node
    must know the parity of the superframe, which the sync beacon does not
    carry today. -/
def txAlt (B : Band) : TxMap := fun n => if n % 2 = 0 then txAsc B else txDesc B

/-- The 4-node line with alternation: the uplink packet arrives in the same
    superframe when it starts in a reversed one and one superframe later
    otherwise. The same holds for the downlink with the parities swapped. So
    the worst case is one superframe more than the valley order, for both
    directions. Its use is the case `default_data_slots = 1`, where the
    valley order has no second slot to work with. -/
theorem line_alternate :
    travel (txAlt ⟨181, 8, 4, 2⟩) 181 [3, 2, 1] (1, 0) = (1, 13) ∧
    travel (txAlt ⟨181, 8, 4, 2⟩) 181 [3, 2, 1] (0, 0) = (1, 13) ∧
    travel (txAlt ⟨181, 8, 4, 2⟩) 181 [0, 1, 2] (0, 0) = (0, 13) ∧
    travel (txAlt ⟨181, 8, 4, 2⟩) 181 [0, 1, 2] (1, 0) = (2, 13) := by
  decide +kernel

/-! ### Ordering by hop distance breaks exclusion -/

/-- Insert `x` before the first element with a strictly smaller key. -/
def insertByKey (key : Nat → Nat) (x : Nat) : List Nat → List Nat
  | [] => [x]
  | y :: r => if key y < key x then x :: y :: r else y :: insertByKey key x r

/-- Control indices sorted by decreasing hop distance, ties by index. -/
def hopOrder (hops : List Nat) : List Nat :=
  (List.range hops.length).foldl (fun acc i => insertByKey (fun j => hops.getD j 0) i acc) []

/-- Owner map "deepest first": data slot `k` belongs to the
    `k / default_data_slots`-th index of the hop order. `hops` is the hop
    distance to the manager that THIS node holds for every control index, from
    its own routing table. -/
def ownHop (ctx : Ctx) (hops : List Nat) (k : Nat) : UInt8 :=
  ((hopOrder hops).getD (k / ctx.defData.toNat) 255).toUInt8

/-- REFUTED IDEA. Ordering the data band by hop distance needs every node
    to hold the same hop distance for every other node. The beacon carries
    only the depth, and routing tables differ while a change propagates (one
    hop per superframe). Witness: node 2 believes the hop distances are
    0, 1, 2, 2. Node 3 already knows that node 2 moved to hop 1 (0, 1, 1, 2).
    Both have a data TX slot at position 8. With the firmware's order, and
    with the valley order, the owner depends on no routing table
    (`tx_exclusionW`, `ownValley_agree`). -/
theorem hop_order_breaks_exclusion :
    (slotAtW (ownHop (lineNode 2) [0, 1, 2, 2]) (lineNode 2) [] linePlan 2 8).type = .tx ∧
    (slotAtW (ownHop (lineNode 3) [0, 1, 1, 2]) (lineNode 3) [] linePlan 2 8).type = .tx := by
  decide

end LoRaMesher.SlotOpt
