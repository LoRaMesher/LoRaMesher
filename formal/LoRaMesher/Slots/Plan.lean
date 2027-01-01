/-
  LoRaMesher.Slots.Plan
  Band sizes of the superframe: mirror of `SlotScheduler::ComputeBandSizes`
  (src/protocols/lora_mesh/services/slot_scheduler.cpp:82-213, commit 6f8ef0a).

  Integer widths, casts and the order of operations are those of the C++.
  The three float computations (duty-cycle slots, minimum-sleep floor, the
  logged duty cycle) are not modelled bit for bit: their results enter the
  model as free inputs (`FloatInputs`), so every theorem below holds for any
  value the float code can return.
-/
import LoRaMesher.Basic

namespace LoRaMesher.Slots

/-- `std::min<uint16_t>(a, b)`: returns `b` when `b < a`, else `a`. -/
def min16 (a b : UInt16) : UInt16 := if b < a then b else a
/-- `std::max<uint16_t>(a, b)`: returns `b` when `a < b`, else `a`. -/
def max16 (a b : UInt16) : UInt16 := if a < b then b else a
/-- `std::min<uint8_t>(a, b)`. -/
def min8 (a b : UInt8) : UInt8 := if b < a then b else a
/-- `std::max<uint8_t>(a, b)`. -/
def max8 (a b : UInt8) : UInt8 := if a < b then b else a

/-- `kMinSlots` (slot_scheduler.hpp:38). -/
def kMinSlots : UInt16 := 16
/-- `kMaxSlots`, size of `slot_table_` (slot_scheduler.hpp:228, 236). -/
def kMaxSlots : Nat := 256

/-- The fields of `SlotScheduler::Context` (slot_scheduler.hpp:58-82) that
    the slot table depends on. `now_ms` and `direct_reception_window_ms` only
    feed the "heard" test of a routing node, which is an input of the model
    (`NodeView.heard`). -/
structure Ctx where
  nodeAddress : Addr
  networkManager : Addr
  inNmState : Bool
  networkCreator : Bool
  depth : UInt8               -- current_network_depth
  slotsPerSuperframe : UInt8  -- number_of_slots_per_superframe
  beaconNodeCount : UInt8
  myIdx : UInt8               -- my_control_slot_index (0xFF: none)
  reservedMax : UInt8         -- reserved_control_slot_max
  maxNodes : UInt8            -- max_network_nodes
  maxData : UInt8             -- max_data_slots
  defData : UInt8             -- default_data_slots
  churn : UInt8               -- churn_margin_slots
  deriving DecidableEq, Repr

/-- What the scheduler reads of a `NetworkNodeRoute`. `heard` stands for
    `IsDirectNeighbor() || HeardDirectlyWithin(now, window)`
    (slot_scheduler.cpp:222-225). -/
structure NodeView where
  addr : Addr
  idx : UInt8        -- control_slot_index (0xFF: none)
  heard : Bool
  lastSeen : UInt32
  deriving DecidableEq, Repr

/-- Results of the float code of `ComputeBandSizes` (slot_scheduler.cpp:152-164),
    left free. `dutySlots` is `computed_slots`. `sleepFloor` is `min_for_sleep`
    when `0 < min_sleep_fraction < 1` (`none`: the branch is not taken and
    `min_for_sleep` stays `total_active_slots`). -/
structure FloatInputs where
  dutySlots : UInt8
  sleepFloor : Option UInt16
  deriving DecidableEq, Repr

/-- `SlotScheduler::SlotPlan` (slot_scheduler.hpp:179-190), integer fields. -/
structure Plan where
  control : UInt8
  discovery : UInt16
  slotCount : UInt16
  syncBeacon : UInt16
  totalData : UInt8
  totalActive : UInt16
  totalSuperframe : UInt16
  sleep : UInt16
  deriving DecidableEq, Repr

/-- slot_scheduler.cpp:93-104: highest in-range control index the Network
    Manager knows. -/
def nmMaxIndex (ctx : Ctx) (nodes : List NodeView) : UInt8 :=
  let m0 : UInt8 := if ctx.myIdx != 0xFF then ctx.myIdx else 0
  let m1 : UInt8 := if ctx.reservedMax < ctx.maxNodes then max8 m0 ctx.reservedMax else m0
  nodes.foldl
    (fun m n => if n.idx != 0xFF && n.idx < ctx.maxNodes && n.idx > m then n.idx else m) m1

/-- slot_scheduler.cpp:89-113: number of control slots. -/
def controlSlots (ctx : Ctx) (nodes : List NodeView) : UInt8 :=
  if ctx.networkManager == ctx.nodeAddress then
    (min16 ((nmMaxIndex ctx nodes).toUInt16 + 1) ctx.maxNodes.toUInt16).toUInt8
  else
    min8 ctx.beaconNodeCount ctx.maxNodes

/-- slot_scheduler.cpp:117-119: `total_data_slots`. -/
def bandData (ctx : Ctx) (control : UInt8) : UInt8 :=
  (min16 (control.toUInt16 * ctx.defData.toUInt16) ctx.maxData.toUInt16).toUInt8

/-- slot_scheduler.cpp:122: `discovery_slots = (max_hops_count + 1) * 2`. -/
def bandDiscovery (ctx : Ctx) : UInt16 := (ctx.depth.toUInt16 + 1) * 2

/-- slot_scheduler.cpp:125: `sync_beacon_slots = max_hops_count + 1`. -/
def bandSync (ctx : Ctx) : UInt16 := ctx.depth.toUInt16 + 1

/-- slot_scheduler.cpp:129-131: `total_active_slots`. -/
def bandActive (ctx : Ctx) (control : UInt8) : UInt16 :=
  bandSync ctx + control.toUInt16 + bandDiscovery ctx + (bandData ctx control).toUInt16

/-- slot_scheduler.cpp:133-181: `total_superframe_slots` after the 255 cap. -/
def superframeSlots (ctx : Ctx) (fl : FloatInputs) (totalActive : UInt16) : UInt16 :=
  let sf0 : UInt16 := max16 ctx.slotsPerSuperframe.toUInt16 kMinSlots
  let sf1 : UInt16 :=
    if ctx.networkCreator then
      let minForSleep : UInt16 := match fl.sleepFloor with
        | some v => v
        | none => totalActive
      let minWithMargin : UInt16 := min16 (totalActive + ctx.churn.toUInt16) 255
      max16 (max16 (max16 fl.dutySlots.toUInt16 kMinSlots) minForSleep) minWithMargin
    else sf0
  min16 sf1 255

/-- slot_scheduler.cpp:183-186: `sleep_slots`, with the ternary guard. -/
def sleepSlots (totalSuperframe totalActive : UInt16) : UInt16 :=
  if totalSuperframe > totalActive then totalSuperframe - totalActive else 0

/-- slot_scheduler.cpp:202-210: `slot_count`, never below the announced size. -/
def slotCountOf (ctx : Ctx) (totalSuperframe : UInt16) : UInt16 :=
  if totalSuperframe < ctx.slotsPerSuperframe.toUInt16 then ctx.slotsPerSuperframe.toUInt16
  else totalSuperframe

-- mirrors: src/protocols/lora_mesh/services/slot_scheduler.cpp::SlotScheduler::ComputeBandSizes
/-- `SlotScheduler::ComputeBandSizes` (slot_scheduler.cpp:82-213). -/
def computeBandSizes (ctx : Ctx) (nodes : List NodeView) (fl : FloatInputs) : Plan :=
  let control := controlSlots ctx nodes
  let totalActive := bandActive ctx control
  let totalSuperframe := superframeSlots ctx fl totalActive
  { control
    discovery := bandDiscovery ctx
    slotCount := slotCountOf ctx totalSuperframe
    syncBeacon := bandSync ctx
    totalData := bandData ctx control
    totalActive
    totalSuperframe
    sleep := sleepSlots totalSuperframe totalActive }

/-! ### Properties -/

theorem min16_toNat (a b : UInt16) : (min16 a b).toNat = min a.toNat b.toNat := by
  unfold min16; split <;> rename_i h <;> simp only [UInt16.lt_iff_toNat_lt] at h <;> omega
theorem max16_toNat (a b : UInt16) : (max16 a b).toNat = max a.toNat b.toNat := by
  unfold max16; split <;> rename_i h <;> simp only [UInt16.lt_iff_toNat_lt] at h <;> omega
theorem min8_toNat (a b : UInt8) : (min8 a b).toNat = min a.toNat b.toNat := by
  unfold min8; split <;> rename_i h <;> simp only [UInt8.lt_iff_toNat_lt] at h <;> omega
theorem max8_toNat (a b : UInt8) : (max8 a b).toNat = max a.toNat b.toNat := by
  unfold max8; split <;> rename_i h <;> simp only [UInt8.lt_iff_toNat_lt] at h <;> omega

/-- Rewrites fixed-width arithmetic to natural numbers with explicit `%`. -/
macro "u2n" : tactic => `(tactic|
  simp only [min16_toNat, max16_toNat, min8_toNat, max8_toNat, UInt16.toNat_add, UInt16.toNat_mul,
    UInt8.toNat_toUInt16, UInt16.toNat_toUInt8, UInt16.lt_iff_toNat_lt, UInt16.le_iff_toNat_le,
    UInt8.lt_iff_toNat_lt, UInt8.le_iff_toNat_le, UInt16.toNat_ofNat, UInt8.toNat_ofNat,
    Nat.reducePow, Nat.reduceMod, gt_iff_lt, ge_iff_le, kMinSlots] at *)

/-- The control band never exceeds `max_network_nodes`. -/
theorem control_le_maxNodes (ctx : Ctx) (nodes : List NodeView) :
    (controlSlots ctx nodes).toNat ≤ ctx.maxNodes.toNat := by
  have := (nmMaxIndex ctx nodes).toNat_lt
  have := ctx.maxNodes.toNat_lt
  unfold controlSlots
  split <;> u2n <;> omega

/-- The NM's control band is one more than the highest index it counts,
    capped by `max_network_nodes` (no narrowing loss in the cast). -/
theorem control_nm (ctx : Ctx) (nodes : List NodeView)
    (h : ctx.networkManager = ctx.nodeAddress) :
    (controlSlots ctx nodes).toNat
      = min ((nmMaxIndex ctx nodes).toNat + 1) ctx.maxNodes.toNat := by
  have := (nmMaxIndex ctx nodes).toNat_lt
  have := ctx.maxNodes.toNat_lt
  unfold controlSlots
  simp only [h, beq_self_eq_true, ite_true]
  u2n; omega

/-- A follower's control band is the beacon's node count, capped. -/
theorem control_follower (ctx : Ctx) (nodes : List NodeView)
    (h : ctx.networkManager ≠ ctx.nodeAddress) :
    (controlSlots ctx nodes).toNat = min ctx.beaconNodeCount.toNat ctx.maxNodes.toNat := by
  unfold controlSlots
  have : (ctx.networkManager == ctx.nodeAddress) = false := by simpa using h
  simp only [this]; exact min8_toNat _ _

private theorem mul_lt_65536 {a b : Nat} (ha : a < 256) (hb : b < 256) : a * b < 65536 :=
  Nat.lt_of_le_of_lt (Nat.mul_le_mul (Nat.le_of_lt_succ ha) (Nat.le_of_lt_succ hb)) (by decide)

theorem bandSync_toNat (ctx : Ctx) : (bandSync ctx).toNat = ctx.depth.toNat + 1 := by
  have := ctx.depth.toNat_lt
  unfold bandSync; u2n; omega

theorem bandDiscovery_toNat (ctx : Ctx) : (bandDiscovery ctx).toNat = 2 * (ctx.depth.toNat + 1) := by
  have := ctx.depth.toNat_lt
  unfold bandDiscovery; u2n; omega

theorem bandData_toNat (ctx : Ctx) (c : UInt8) :
    (bandData ctx c).toNat = min (c.toNat * ctx.defData.toNat) ctx.maxData.toNat := by
  have hm := ctx.maxData.toNat_lt
  have hmul := mul_lt_65536 c.toNat_lt ctx.defData.toNat_lt
  unfold bandData; u2n
  rw [Nat.mod_eq_of_lt hmul]; omega

theorem bandActive_toNat (ctx : Ctx) (c : UInt8) :
    (bandActive ctx c).toNat
      = (ctx.depth.toNat + 1) + c.toNat + 2 * (ctx.depth.toNat + 1)
        + min (c.toNat * ctx.defData.toNat) ctx.maxData.toNat := by
  have h1 := bandSync_toNat ctx
  have h2 := bandDiscovery_toNat ctx
  have h3 := bandData_toNat ctx c
  have := ctx.depth.toNat_lt
  have := c.toNat_lt
  have := ctx.maxData.toNat_lt
  unfold bandActive
  simp only [UInt16.toNat_add, UInt8.toNat_toUInt16, h1, h2, h3]
  omega

/-- Exact value of every band, as natural numbers: no cast in
    `ComputeBandSizes` loses information and no sum wraps. -/
theorem bands_exact (ctx : Ctx) (nodes : List NodeView) (fl : FloatInputs) :
    let p := computeBandSizes ctx nodes fl
    p.control = controlSlots ctx nodes ∧
    p.syncBeacon.toNat = ctx.depth.toNat + 1 ∧
    p.discovery.toNat = 2 * (ctx.depth.toNat + 1) ∧
    p.totalData.toNat = min (p.control.toNat * ctx.defData.toNat) ctx.maxData.toNat ∧
    p.totalActive.toNat
      = p.syncBeacon.toNat + p.control.toNat + p.discovery.toNat + p.totalData.toNat := by
  simp only [computeBandSizes]
  refine ⟨trivial, bandSync_toNat ctx, bandDiscovery_toNat ctx, bandData_toNat ctx _, ?_⟩
  rw [bandActive_toNat, bandSync_toNat, bandDiscovery_toNat, bandData_toNat]

theorem superframeSlots_le (ctx : Ctx) (fl : FloatInputs) (a : UInt16) :
    (superframeSlots ctx fl a).toNat ≤ 255 := by
  unfold superframeSlots; u2n; omega

theorem superframeSlots_follower (ctx : Ctx) (fl : FloatInputs) (a : UInt16)
    (h : ctx.networkCreator = false) :
    (superframeSlots ctx fl a).toNat = max ctx.slotsPerSuperframe.toNat 16 := by
  have := ctx.slotsPerSuperframe.toNat_lt
  unfold superframeSlots; simp only [h, Bool.false_eq_true, ite_false]; u2n; omega

theorem superframeSlots_creator (ctx : Ctx) (fl : FloatInputs) (a : UInt16)
    (h : ctx.networkCreator = true) (ha : a.toNat + ctx.churn.toNat < 65536) :
    min (a.toNat + ctx.churn.toNat) 255 ≤ (superframeSlots ctx fl a).toNat ∧
    16 ≤ (superframeSlots ctx fl a).toNat := by
  unfold superframeSlots; simp only [h, ite_true]; u2n
  rw [Nat.mod_eq_of_lt ha]; omega

theorem slotCountOf_toNat (ctx : Ctx) (sf : UInt16) :
    (slotCountOf ctx sf).toNat = max sf.toNat ctx.slotsPerSuperframe.toNat := by
  unfold slotCountOf; split <;> u2n <;> omega

/-- The slot count always fits the slot table (`kMaxSlots` = 256) and the
    one-byte wire field of the sync beacon. -/
theorem slotCount_le_255 (ctx : Ctx) (nodes : List NodeView) (fl : FloatInputs) :
    (computeBandSizes ctx nodes fl).slotCount.toNat ≤ 255 := by
  have := ctx.slotsPerSuperframe.toNat_lt
  have := superframeSlots_le ctx fl (bandActive ctx (controlSlots ctx nodes))
  simp only [computeBandSizes, slotCountOf_toNat]; omega

/-- A node that is not the creator of the network uses exactly the announced
    superframe size, raised to `kMinSlots`: the size depends on nothing else. -/
theorem slotCount_follower (ctx : Ctx) (nodes : List NodeView) (fl : FloatInputs)
    (h : ctx.networkCreator = false) :
    (computeBandSizes ctx nodes fl).slotCount.toNat = max ctx.slotsPerSuperframe.toNat 16 := by
  simp only [computeBandSizes, slotCountOf_toNat, superframeSlots_follower ctx fl _ h]; omega

/-- Worst case over every configuration: the active band can need up to 1278
    slots (it is never more, so the 16-bit sum cannot wrap). -/
theorem totalActive_le (ctx : Ctx) (nodes : List NodeView) (fl : FloatInputs) :
    (computeBandSizes ctx nodes fl).totalActive.toNat ≤ 1278 := by
  have hc := (controlSlots ctx nodes).toNat_lt
  have hdep := ctx.depth.toNat_lt
  have hm := ctx.maxData.toNat_lt
  simp only [computeBandSizes, bandActive_toNat]; omega

/-- The creator sizes the superframe to hold every active slot plus the churn
    margin, up to the 255-slot ceiling, and never below `kMinSlots`. -/
theorem slotCount_creator (ctx : Ctx) (nodes : List NodeView) (fl : FloatInputs)
    (h : ctx.networkCreator = true) :
    let p := computeBandSizes ctx nodes fl
    min (p.totalActive.toNat + ctx.churn.toNat) 255 ≤ p.slotCount.toNat ∧
    16 ≤ p.slotCount.toNat := by
  have ha := totalActive_le ctx nodes fl
  have hch := ctx.churn.toNat_lt
  simp only [computeBandSizes] at ha ⊢
  have := superframeSlots_creator ctx fl (bandActive ctx (controlSlots ctx nodes)) h (by omega)
  simp only [slotCountOf_toNat]; omega

/-- When the creator's active slots fit under 255, the whole active band
    fits in the superframe: nothing is cut off. -/
theorem creator_fits (ctx : Ctx) (nodes : List NodeView) (fl : FloatInputs)
    (h : ctx.networkCreator = true)
    (hfit : (computeBandSizes ctx nodes fl).totalActive.toNat ≤ 255) :
    let p := computeBandSizes ctx nodes fl
    p.totalActive.toNat ≤ p.slotCount.toNat := by
  have := (slotCount_creator ctx nodes fl h).1
  simp only at this ⊢; omega

/-- The sleep count is computed without unsigned underflow (the defect of the
    old note `todos/slot_table_underflow.md`): it is the truncated difference. -/
theorem sleep_no_underflow (ctx : Ctx) (nodes : List NodeView) (fl : FloatInputs) :
    let p := computeBandSizes ctx nodes fl
    p.sleep.toNat = p.totalSuperframe.toNat - p.totalActive.toNat := by
  simp only [computeBandSizes, sleepSlots]
  split <;> rename_i h
  · rw [UInt16.toNat_sub_of_le]
    simp only [gt_iff_lt, UInt16.lt_iff_toNat_lt] at h
    simp only [UInt16.le_iff_toNat_le]; omega
  · simp only [gt_iff_lt, UInt16.lt_iff_toNat_lt, Nat.not_lt] at h
    simp only [UInt16.toNat_ofNat, Nat.reducePow, Nat.reduceMod]; omega

end LoRaMesher.Slots
