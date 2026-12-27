/-
  LoRaMesher.Slots.Agreement
  Which inputs the slot table depends on, and what happens when two nodes
  hold different values of them.
-/
import LoRaMesher.Slots.Properties

namespace LoRaMesher.Slots

/-- The table depends on the plan only through the bands written. -/
theorem slotAt_congr_layout (ctx : Ctx) (nodes : List NodeView) (p q : Plan) (hop : UInt8)
    (h : layout p = layout q) : slotAt ctx nodes p hop = slotAt ctx nodes q hop := by
  funext pos; simp only [slotAt, h]

/-- Determinism for followers. The band sizes of a node that is neither the
    Network Manager nor the creator depend only on five values: the three the
    sync beacon announces (depth, node count, total slots) and the configured
    `max_network_nodes`, `max_data_slots`, `default_data_slots`. The routing
    table, the node's own index and the float settings play no part. -/
theorem follower_plan_agree (a b : Ctx) (na nb : List NodeView) (fa fb : FloatInputs)
    (hfa : a.networkManager ≠ a.nodeAddress) (hfb : b.networkManager ≠ b.nodeAddress)
    (hca : a.networkCreator = false) (hcb : b.networkCreator = false)
    (hdepth : a.depth = b.depth) (hslots : a.slotsPerSuperframe = b.slotsPerSuperframe)
    (hcount : a.beaconNodeCount = b.beaconNodeCount) (hmax : a.maxNodes = b.maxNodes)
    (hmd : a.maxData = b.maxData) (hdd : a.defData = b.defData) :
    computeBandSizes a na fa = computeBandSizes b nb fb := by
  have ea : (a.networkManager == a.nodeAddress) = false := by simpa using hfa
  have eb : (b.networkManager == b.nodeAddress) = false := by simpa using hfb
  simp only [computeBandSizes, controlSlots, ea, eb, bandActive, bandSync, bandDiscovery, bandData,
    superframeSlots, slotCountOf, sleepSlots, hca, hcb, hdepth, hslots, hcount, hmax, hmd, hdd,
    Bool.false_eq_true, ite_false]

/-- Agreement between the Network Manager and a follower that received its
    beacon: when the follower holds the node count, the total slots and the
    depth of the manager's own plan, both lay out the same bands. -/
theorem nm_follower_layout_agree (nm f : Ctx) (nn nf : List NodeView) (fn ff : FloatInputs)
    (hf : f.networkManager ≠ f.nodeAddress) (hcf : f.networkCreator = false)
    (hcn : nm.networkCreator = true)
    (hdepth : f.depth = nm.depth)
    (hcount : f.beaconNodeCount = (computeBandSizes nm nn fn).control)
    (hslots : f.slotsPerSuperframe.toNat = (computeBandSizes nm nn fn).slotCount.toNat)
    (hmax : f.maxNodes = nm.maxNodes) (hmd : f.maxData = nm.maxData)
    (hdd : f.defData = nm.defData) :
    layout (computeBandSizes f nf ff) = layout (computeBandSizes nm nn fn) := by
  have hcontrol : controlSlots f nf = controlSlots nm nn := by
    apply UInt8.toNat_inj.mp
    rw [control_follower f nf hf, hcount, hmax]
    have := control_le_maxNodes nm nn
    simp only [computeBandSizes]; omega
  have hsc : (computeBandSizes f nf ff).slotCount = (computeBandSizes nm nn fn).slotCount := by
    apply UInt16.toNat_inj.mp
    rw [slotCount_follower f nf ff hcf, hslots]
    have := (slotCount_creator nm nn fn hcn).2
    omega
  have hsync : bandSync f = bandSync nm := by simp only [bandSync, hdepth]
  have hdisc : bandDiscovery f = bandDiscovery nm := by simp only [bandDiscovery, hdepth]
  have hdata : bandData f (controlSlots nm nn) = bandData nm (controlSlots nm nn) := by
    simp only [bandData, hmd, hdd]
  simp only [layout, hsc]
  simp only [computeBandSizes, hcontrol, hsync, hdisc, hdata]

/-- Exclusion across a whole network that agrees on the beacon values: the
    manager and any follower with another control index never both transmit
    in a control or data slot. -/
theorem nm_follower_exclusion (nm f : Ctx) (nn nf : List NodeView) (fn ff : FloatInputs)
    (hopN hopF : UInt8)
    (hf : f.networkManager ≠ f.nodeAddress) (hcf : f.networkCreator = false)
    (hcn : nm.networkCreator = true) (hdepth : f.depth = nm.depth)
    (hcount : f.beaconNodeCount = (computeBandSizes nm nn fn).control)
    (hslots : f.slotsPerSuperframe.toNat = (computeBandSizes nm nn fn).slotCount.toNat)
    (hmax : f.maxNodes = nm.maxNodes) (hmd : f.maxData = nm.maxData)
    (hdd : f.defData = nm.defData) (hidx : nm.myIdx ≠ f.myIdx) (pos : Nat)
    (hN : (slotAt nm nn (computeBandSizes nm nn fn) hopN pos).type = .controlTx ∨
          (slotAt nm nn (computeBandSizes nm nn fn) hopN pos).type = .tx)
    (hF : (slotAt f nf (computeBandSizes f nf ff) hopF pos).type = .controlTx ∨
          (slotAt f nf (computeBandSizes f nf ff) hopF pos).type = .tx) : False := by
  rw [slotAt_congr_layout f nf _ _ hopF
    (nm_follower_layout_agree nm f nn nf fn ff hf hcf hcn hdepth hcount hslots hmax hmd hdd)] at hF
  exact tx_exclusion nm f nn nf _ hopN hopF hdd.symm hidx pos hN hF

/-! ### What breaks when the beacon values differ (fragile assumption)

The two theorems below are not defects of the allocation algorithm. They
show that exclusion rests on every node holding the same three beacon values.
A node that misses the beacon of the superframe in which one of them changes
keeps the previous layout until its next beacon. -/

/-- A follower context for the witnesses: 24-slot superframe, 2 data slots
    per node, limits at their defaults. -/
def witnessCtx (addr : Addr) (depth count idx : UInt8) : Ctx :=
  { nodeAddress := addr, networkManager := 0x0001, inNmState := false, networkCreator := false,
    depth, slotsPerSuperframe := 24, beaconNodeCount := count, myIdx := idx, reservedMax := 0,
    maxNodes := 50, maxData := 100, defData := 2, churn := 2 }

def noFloat : FloatInputs := { dutySlots := 0, sleepFloor := none }

/-- Stale depth. Node A still believes the network is 1 hop deep, node B
    already knows it is 2 hops deep. A holds control index 2, B holds 1. Both
    have CONTROL_TX in slot 4. -/
theorem fragile_stale_depth_control_collision :
    let a := witnessCtx 0x000A 1 4 2
    let b := witnessCtx 0x000B 2 4 1
    (rebuild a [] noFloat 1)[4]?.map (·.type) = some .controlTx ∧
    (rebuild b [] noFloat 1)[4]?.map (·.type) = some .controlTx := by
  decide

/-- Stale node count. Node A missed the beacon that announced a fourth node,
    node B received it. A holds control index 2, B holds 1, in a 1-hop
    network. A's first data slot (2 + 3 + 2*2 = 9) is B's second
    (2 + 4 + 2*1 + 1 = 9): both have TX in slot 9. -/
theorem fragile_stale_count_data_collision :
    let a := witnessCtx 0x000A 1 3 2
    let b := witnessCtx 0x000B 1 4 1
    (rebuild a [] noFloat 1)[9]?.map (·.type) = some .tx ∧
    (rebuild b [] noFloat 1)[9]?.map (·.type) = some .tx := by
  decide

end LoRaMesher.Slots
