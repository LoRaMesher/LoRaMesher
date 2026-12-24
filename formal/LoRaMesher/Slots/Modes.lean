/-
  LoRaMesher.Slots.Modes
  The two other table layouts of the scheduler (commit 6f8ef0a):
    - `SlotScheduler::SetDiscoverySlots` (slot_scheduler.cpp:469-487)
    - `SlotScheduler::SetJoiningSlots` (slot_scheduler.cpp:489-581), the
      rewrite of the table after the rebuild
-/
import LoRaMesher.Slots.Properties

namespace LoRaMesher.Slots

/-- `ISuperframeService::DEFAULT_DISCOVERY_SLOT_COUNT`
    (i_superframe_service.hpp:105). -/
def kDefaultDiscoverySlotCount : UInt32 := 10

-- mirrors: src/protocols/lora_mesh/services/slot_scheduler.cpp::SlotScheduler::SetDiscoverySlots
/-- New `slot_count_` of `SetDiscoverySlots` (slot_scheduler.cpp:471-475):
    `static_cast<uint16_t>(std::max(10u, static_cast<uint32_t>(slot_count_)))`. -/
def discoverySlotCount (slotCount : UInt16) : UInt16 :=
  (if kDefaultDiscoverySlotCount < slotCount.toUInt32 then slotCount.toUInt32
   else kDefaultDiscoverySlotCount).toUInt16

/-- `SetDiscoverySlots` writes entries `0 .. count-1`. It stays inside the
    256-entry table as long as the previous `slot_count_` did, which every
    writer of `slot_count_` guarantees (`Reset`: 0, rebuild: at most 255,
    `RestoreSchedule`: at most 256). -/
theorem discoverySlotCount_in_bounds (slotCount : UInt16) (h : slotCount.toNat ≤ kMaxSlots) :
    (discoverySlotCount slotCount).toNat ≤ kMaxSlots ∧
    10 ≤ (discoverySlotCount slotCount).toNat := by
  unfold discoverySlotCount kDefaultDiscoverySlotCount kMaxSlots at *
  split <;> rename_i h1 <;>
    simp only [UInt32.lt_iff_toNat_lt, UInt16.toNat_toUInt32, UInt32.toNat_toUInt16,
      UInt32.toNat_ofNat, Nat.reducePow, Nat.reduceMod] at h1 ⊢ <;> omega

-- mirrors: src/protocols/lora_mesh/services/slot_scheduler.cpp::SlotScheduler::SetJoiningSlots
/-- One iteration of the loop of `SetJoiningSlots` (slot_scheduler.cpp:511-569).
    The flag is `discovery_tx_added != 0`. -/
def joinStep (nm : Addr) (added : Bool) (s : SlotAllocation) : Bool × SlotAllocation :=
  match s.type with
  | .syncBeaconRx => (added, s)
  | .syncBeaconTx => (added, { s with type := .syncBeaconRx })
  | .controlRx => (added, s)
  | .controlTx => (added, { s with type := .controlRx })
  | .discoveryRx =>
    if added then (added, s) else (true, { s with type := .discoveryTx, target := nm })
  | .discoveryTx => (added, s)
  | .tx | .rx => (added, { s with type := .sleep, target := 0 })
  | .sleep => (added, s)

-- mirrors: src/protocols/lora_mesh/services/slot_scheduler.cpp::SlotScheduler::SetJoiningSlots
/-- The loop of `SetJoiningSlots` over the active slots. -/
def joiningSlots (nm : Addr) : Bool → List SlotAllocation → List SlotAllocation
  | _, [] => []
  | added, s :: rest => (joinStep nm added s).2 :: joiningSlots nm (joinStep nm added s).1 rest

/-- A joining node never transmits in a sync, control or data slot. -/
theorem joining_no_member_tx (nm : Addr) :
    ∀ (table : List SlotAllocation) (added : Bool),
      ∀ s ∈ joiningSlots nm added table,
        s.type ≠ .tx ∧ s.type ≠ .controlTx ∧ s.type ≠ .syncBeaconTx := by
  intro table
  induction table with
  | nil => intro added s hs; simp [joiningSlots] at hs
  | cons x rest ih =>
    intro added s hs
    simp only [joiningSlots, List.mem_cons] at hs
    rcases hs with rfl | hs
    · unfold joinStep
      split <;> (try split) <;> simp_all
    · exact ih _ s hs

/-- The joining table has the same length as the network's table. -/
theorem joining_length (nm : Addr) :
    ∀ (table : List SlotAllocation) (added : Bool),
      (joiningSlots nm added table).length = table.length := by
  intro table
  induction table with
  | nil => intro _; rfl
  | cons x rest ih => intro added; simp [joiningSlots, ih]

end LoRaMesher.Slots
