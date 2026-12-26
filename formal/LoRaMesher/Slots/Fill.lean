/-
  LoRaMesher.Slots.Fill
  The slot table: mirror of `SlotScheduler::FindDataSlotOwner` and
  `SlotScheduler::FillSlotTableLocked`
  (src/protocols/lora_mesh/services/slot_scheduler.cpp:215-329, commit 6f8ef0a).

  The table is the list of the first `slot_count_` entries of `slot_table_`.
  `fillSlotTable` follows the five loops of the C++ one write at a time.
  `fill_eq` then proves it equal to a closed form (`slotAt`), on which the
  properties are stated.
-/
import LoRaMesher.Slots.Plan

namespace LoRaMesher.Slots

/-- `SlotAllocation::SlotType` (slot_allocation.hpp:28-40). -/
inductive SlotType where
  | tx | rx | sleep | discoveryRx | discoveryTx | controlRx | controlTx
  | syncBeaconTx | syncBeaconRx
  deriving DecidableEq, Repr

/-- `SlotAllocation` (slot_allocation.hpp:23-45). -/
structure SlotAllocation where
  slotNumber : UInt16
  type : SlotType
  target : Addr
  deriving DecidableEq, Repr

-- mirrors: src/types/protocols/lora_mesh/slot_allocation.cpp::SlotAllocation::IsTxSlot
/-- `SlotAllocation::IsTxSlot` (slot_allocation.cpp:13-16). -/
def SlotType.isTx : SlotType → Bool
  | .tx | .discoveryTx | .controlTx | .syncBeaconTx => true
  | _ => false

/-- `kBroadcastAddress` (types/messages/base_header.hpp:23). -/
def kBroadcast : Addr := 0xFFFF

/-- Control index the scheduler attributes to a routing node
    (slot_scheduler.cpp:229-233): the Network Manager counts as index 0 when
    its index is unknown. -/
def effIdx (ctx : Ctx) (n : NodeView) : UInt8 :=
  if n.idx == 0xFF && n.addr == ctx.networkManager then 0 else n.idx

-- mirrors: src/protocols/lora_mesh/services/slot_scheduler.cpp::SlotScheduler::FindDataSlotOwner
/-- One iteration of the loop of `FindDataSlotOwner` (slot_scheduler.cpp:220-243).
    The state is `(owner, owner_last_seen)`. -/
def ownerStep (ctx : Ctx) (ci : UInt8) (o : Addr × UInt32) (n : NodeView) : Addr × UInt32 :=
  if !n.heard then o
  else if effIdx ctx n != ci then o
  else if o.1 == 0 || n.lastSeen > o.2 then (n.addr, n.lastSeen)
  else o

-- mirrors: src/protocols/lora_mesh/services/slot_scheduler.cpp::SlotScheduler::FindDataSlotOwner
/-- `SlotScheduler::FindDataSlotOwner` (slot_scheduler.cpp:215-245). -/
def findDataSlotOwner (ctx : Ctx) (nodes : List NodeView) (ci : UInt8) : Addr :=
  (nodes.foldl (ownerStep ctx ci) (0, 0)).1

/-- `SlotAllocation(slot_index, type, addr)`: the `size_t` index is narrowed
    to the 16-bit `slot_number` (slot_scheduler.cpp:258). -/
def mkSlot (pos : Nat) (ta : SlotType × Addr) : SlotAllocation :=
  ⟨pos.toUInt16, ta.1, ta.2⟩

/-- Phase 1 body (slot_scheduler.cpp:266-279). `hop` is `our_hop_distance`. -/
def syncSlot (ctx : Ctx) (hop : UInt8) (layer : Nat) : SlotType × Addr :=
  let t : SlotType :=
    if layer = 0 then
      if ctx.inNmState && ctx.networkManager == ctx.nodeAddress then .syncBeaconTx
      else .syncBeaconRx
    else if hop.toNat = layer then .syncBeaconTx
    else if hop.toNat = layer + 1 then .syncBeaconRx
    else .sleep
  (t, kBroadcast)

/-- Phase 2 body (slot_scheduler.cpp:285-292). -/
def controlSlot (ctx : Ctx) (i : Nat) : SlotType × Addr :=
  if ctx.myIdx != 0xFF && i = ctx.myIdx.toNat && ctx.networkManager != 0 then
    (.controlTx, ctx.nodeAddress)
  else (.controlRx, kBroadcast)

/-- Control index that owns data slot `k`: `static_cast<uint8_t>(k /
    default_data_slots)` with `k` a `uint16_t` (slot_scheduler.cpp:301-302). -/
def dataControlIndex (ctx : Ctx) (k : Nat) : UInt8 :=
  (k.toUInt16 / ctx.defData.toUInt16).toUInt8

/-- Phase 3 body (slot_scheduler.cpp:301-312). -/
def dataSlot (ctx : Ctx) (nodes : List NodeView) (k : Nat) : SlotType × Addr :=
  let ci := dataControlIndex ctx k
  if ci == ctx.myIdx then (.tx, ctx.nodeAddress)
  else
    let owner := findDataSlotOwner ctx nodes ci
    if owner != 0 then (.rx, owner) else (.sleep, 0)

-- mirrors: src/protocols/lora_mesh/services/slot_scheduler.cpp::SlotScheduler::FillSlotTableLocked
/-- `for (i = 0; i < n && slot_index < slot_count_; i++) AllocateSlot(mk i)`:
    the loops of phases 1 to 3. `fuel` is `n - i`. The accumulator is the
    table written so far, so `slot_index` is its length. -/
def phaseLoop (slotCount : Nat) (mk : Nat → SlotType × Addr) :
    Nat → Nat → List SlotAllocation → List SlotAllocation
  | 0, _, acc => acc
  | fuel + 1, i, acc =>
    if acc.length < slotCount then
      phaseLoop slotCount mk fuel (i + 1) (acc ++ [mkSlot acc.length (mk i)])
    else acc

-- mirrors: src/protocols/lora_mesh/services/slot_scheduler.cpp::SlotScheduler::FillSlotTableLocked
/-- `for (i = 0; i < n; i++) AllocateSlot(type, 0)`: the loops of phases 4
    and 5, which do not test `slot_index` (slot_scheduler.cpp:321-328). -/
def plainLoop (ta : SlotType × Addr) : Nat → List SlotAllocation → List SlotAllocation
  | 0, acc => acc
  | n + 1, acc => plainLoop ta n (acc ++ [mkSlot acc.length ta])

-- mirrors: src/protocols/lora_mesh/services/slot_scheduler.cpp::SlotScheduler::FillSlotTableLocked
/-- `SlotScheduler::FillSlotTableLocked` (slot_scheduler.cpp:247-329). -/
def fillSlotTable (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8) :
    List SlotAllocation :=
  let sc := plan.slotCount.toNat
  let t1 := phaseLoop sc (syncSlot ctx hop) plan.syncBeacon.toNat 0 []
  let t2 := phaseLoop sc (controlSlot ctx) plan.control.toNat 0 t1
  let t3 := phaseLoop sc (dataSlot ctx nodes) plan.totalData.toNat 0 t2
  -- :316-320
  let remaining := if t3.length < sc then sc - t3.length else 0
  let discoveryReserve := min plan.discovery.toNat remaining
  let sleepToWrite := remaining - discoveryReserve
  let t4 := plainLoop (.sleep, 0) sleepToWrite t3
  plainLoop (.discoveryRx, 0) discoveryReserve t4

-- mirrors: src/protocols/lora_mesh/services/slot_scheduler.cpp::SlotScheduler::RebuildSlotTable
/-- `SlotScheduler::RebuildSlotTable` without logging and notification
    (slot_scheduler.cpp:331-338): plan, then fill. -/
def rebuild (ctx : Ctx) (nodes : List NodeView) (fl : FloatInputs) (hop : UInt8) :
    List SlotAllocation :=
  fillSlotTable ctx nodes (computeBandSizes ctx nodes fl) hop

/-! ### Closed form -/

/-- Sizes of the bands actually written, after the `slot_index < slot_count_`
    tests cut them. -/
structure Layout where
  sc : Nat   -- slot count
  n1 : Nat   -- sync slots written
  n2 : Nat   -- control slots written
  n3 : Nat   -- data slots written
  sl : Nat   -- sleep slots written
  dr : Nat   -- discovery slots written

def layout (plan : Plan) : Layout :=
  let sc := plan.slotCount.toNat
  let n1 := min plan.syncBeacon.toNat sc
  let n2 := min plan.control.toNat (sc - n1)
  let n3 := min plan.totalData.toNat (sc - (n1 + n2))
  let rem := sc - (n1 + n2 + n3)
  let dr := min plan.discovery.toNat rem
  { sc, n1, n2, n3, sl := rem - dr, dr }

/-- Content of slot `pos` of the table. -/
def slotAt (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8) (pos : Nat) :
    SlotAllocation :=
  let L := layout plan
  if pos < L.n1 then mkSlot pos (syncSlot ctx hop pos)
  else if pos < L.n1 + L.n2 then mkSlot pos (controlSlot ctx (pos - L.n1))
  else if pos < L.n1 + L.n2 + L.n3 then mkSlot pos (dataSlot ctx nodes (pos - (L.n1 + L.n2)))
  else if pos < L.n1 + L.n2 + L.n3 + L.sl then mkSlot pos (.sleep, 0)
  else mkSlot pos (.discoveryRx, 0)

theorem phaseLoop_eq (sc : Nat) (mk : Nat → SlotType × Addr) :
    ∀ (fuel i : Nat) (acc : List SlotAllocation),
      phaseLoop sc mk fuel i acc
        = acc ++ (List.range' acc.length (min fuel (sc - acc.length))).map
            (fun pos => mkSlot pos (mk (i + (pos - acc.length)))) := by
  intro fuel
  induction fuel with
  | zero => intro i acc; simp [phaseLoop]
  | succ fuel ih =>
    intro i acc
    unfold phaseLoop
    split
    · rename_i h
      rw [ih]
      have hmin : min (fuel + 1) (sc - acc.length)
          = min fuel (sc - (acc.length + 1)) + 1 := by omega
      rw [hmin, List.range'_succ]
      simp only [List.length_append, List.length_cons, List.length_nil, Nat.zero_add,
        List.map_cons, Nat.sub_self, Nat.add_zero, List.append_assoc, List.cons_append,
        List.nil_append]
      congr 2
      apply List.map_congr_left
      intro a ha
      rw [List.mem_range'_1] at ha
      congr 2; omega
    · rename_i h
      have : min (fuel + 1) (sc - acc.length) = 0 := by omega
      simp [this]

theorem plainLoop_eq (ta : SlotType × Addr) :
    ∀ (n : Nat) (acc : List SlotAllocation),
      plainLoop ta n acc
        = acc ++ (List.range' acc.length n).map (fun pos => mkSlot pos ta) := by
  intro n
  induction n with
  | zero => intro acc; simp [plainLoop]
  | succ n ih =>
    intro acc
    unfold plainLoop
    rw [ih, List.range'_succ]
    simp

/-- The five loops of `FillSlotTableLocked` write exactly `slotAt` at every
    position below `slot_count_`. -/
theorem fill_eq (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8) :
    fillSlotTable ctx nodes plan hop
      = (List.range' 0 plan.slotCount.toNat).map (slotAt ctx nodes plan hop) := by
  unfold fillSlotTable
  simp only [phaseLoop_eq, plainLoop_eq, List.length_append, List.length_map, List.length_range',
    List.length_nil, List.nil_append, Nat.zero_add, Nat.sub_zero]
  -- name the lengths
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
  have e1 : (List.range' 0 n1).map (fun pos => mkSlot pos (syncSlot ctx hop pos))
      = (List.range' 0 n1).map (slotAt ctx nodes plan hop) := by
    apply List.map_congr_left; intro a ha; rw [List.mem_range'_1] at ha
    simp only [slotAt, hL1, hL2, hL3, hL4]; rw [ite_eq_left (by omega)]
  have e2 : (List.range' n1 n2).map (fun pos => mkSlot pos (controlSlot ctx (pos - n1)))
      = (List.range' n1 n2).map (slotAt ctx nodes plan hop) := by
    apply List.map_congr_left; intro a ha; rw [List.mem_range'_1] at ha
    simp only [slotAt, hL1, hL2, hL3, hL4]; rw [ite_eq_right (by omega), ite_eq_left (by omega)]
  have e3 : (List.range' (n1 + n2) n3).map
        (fun pos => mkSlot pos (dataSlot ctx nodes (pos - (n1 + n2))))
      = (List.range' (n1 + n2) n3).map (slotAt ctx nodes plan hop) := by
    apply List.map_congr_left; intro a ha; rw [List.mem_range'_1] at ha
    simp only [slotAt, hL1, hL2, hL3, hL4]; rw [ite_eq_right (by omega), ite_eq_right (by omega), ite_eq_left (by omega)]
  have e4 : (List.range' (n1 + n2 + n3) sl).map (fun pos => mkSlot pos (SlotType.sleep, (0 : Addr)))
      = (List.range' (n1 + n2 + n3) sl).map (slotAt ctx nodes plan hop) := by
    apply List.map_congr_left; intro a ha; rw [List.mem_range'_1] at ha
    simp only [slotAt, hL1, hL2, hL3, hL4]
    rw [ite_eq_right (by omega), ite_eq_right (by omega), ite_eq_right (by omega), ite_eq_left (by omega)]
  have e5 : (List.range' (n1 + n2 + n3 + sl) dr).map
        (fun pos => mkSlot pos (SlotType.discoveryRx, (0 : Addr)))
      = (List.range' (n1 + n2 + n3 + sl) dr).map (slotAt ctx nodes plan hop) := by
    apply List.map_congr_left; intro a ha; rw [List.mem_range'_1] at ha
    simp only [slotAt, hL1, hL2, hL3, hL4]
    rw [ite_eq_right (by omega), ite_eq_right (by omega), ite_eq_right (by omega), ite_eq_right (by omega)]
  rw [e1, e2, e3, e4, e5, hsplit]
  simp only [← List.map_append, List.append_assoc]
  congr 1
  rw [← List.range'_append_1, ← List.range'_append_1, ← List.range'_append_1,
    ← List.range'_append_1]
  simp [Nat.add_assoc]

end LoRaMesher.Slots
