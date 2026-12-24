/-
  LoRaMesher.Config.Plan
  `SlotConfig`, `SlotConfig::Sanitized` and `ComputeSlotPlan` of pull request
  161 (`feat/slot-config`, c60c4b1), for the node that created the network.

  Two versions of the two float expressions are kept:
  - `...F`: the C++ `float` arithmetic, through the software binary32 of
    `LoRaMesher.Timing.Airtime`. This is the faithful one and every published
    figure is evaluated with it.
  - `...Q`: exact rational arithmetic. The general theorems are proven on it.
  `GridChecks.lean` checks by kernel evaluation that both give the same superframe
  on every configuration of the grid.

  All counts are `Nat`. The C++ uses `uint8_t` inputs and `uint16_t` results.
  `plan_fits_u16` shows that no cast wraps for inputs in the `uint8_t` range
  and a depth of at most 16 (`kMaxHopsLimit`).
-/
import LoRaMesher.Config.Radio

namespace LoRaMesher.Config

open LoRaMesher.Timing
open LoRaMesher.Election (F32.ceil)

/-- slot_config.hpp:42-61, `struct SlotConfig`, with its defaults. The two
    floats are kept as the decimal fraction the user writes
    (`target_duty_cycle = dutyNum / dutyDen`,
    `min_sleep_fraction = sleepNum / sleepDen`). -/
structure SlotConfig where
  dataSlots : Nat := 2
  maxDataSlots : Nat := 100
  maxNodes : Nat := 50
  discPerHop : Nat := 2
  churn : Nat := 2
  dutyNum : Nat := 1
  dutyDen : Nat := 100
  sleepNum : Nat := 3
  sleepDen : Nat := 10
  minSlots : Nat := 16
  maxSlots : Nat := 512
  deriving DecidableEq, Repr

/-- `LORAMESHER_MAX_SLOTS`, slot_config.hpp:13-15. -/
def kMaxSuperframeSlots : Nat := 512

/-- slot_config.hpp:71-83, `SlotConfig::Sanitized`. The clamps of the two
    floats are done on the fractions. `default_data_slots`,
    `max_data_slots`, `max_network_nodes` and `discovery_slots_per_hop` are
    not touched: zero stays zero. -/
def SlotConfig.sanitized (c : SlotConfig) : SlotConfig :=
  let maxS := max 1 (min c.maxSlots kMaxSuperframeSlots)
  let (dn, dd) :=
    if c.dutyNum * 1000 < c.dutyDen then (1, 1000)
    else if c.dutyDen < c.dutyNum then (1, 1) else (c.dutyNum, c.dutyDen)
  let (sn, sd) := if c.sleepDen * 9 < c.sleepNum * 10 then (9, 10) else (c.sleepNum, c.sleepDen)
  { c with churn := min c.churn 32, dutyNum := dn, dutyDen := dd, sleepNum := sn, sleepDen := sd,
           maxSlots := maxS, minSlots := max 1 (min c.minSlots maxS) }

/-- The layout that `main` (6f8ef0a) hard-codes in
    `SlotScheduler::ComputeBandSizes` (slot_scheduler.cpp:82-213): ceiling of
    255 slots, floor `kMinSlots` 16, 2 discovery slots per hop. -/
def SlotConfig.onMain (c : SlotConfig) : SlotConfig :=
  { c with maxSlots := 255, minSlots := 16, discPerHop := 2 }

/-! ## Frame sizes -/

/-- base_header.hpp:154-159: destination 2, source 2, type 1, size 1. -/
def kBaseHeader : Nat := 6
/-- sync_beacon_header.hpp:166-175 on the pull request (16-bit slot count):
    15 bytes of fields. On `main` the slot count has 8 bits and the frame is
    one byte shorter. -/
def kSyncBeaconBytes : Nat := kBaseHeader + 15
def kSyncBeaconBytesMain : Nat := kBaseHeader + 14
-- mirrors: src/types/messages/loramesher/routing_table_entry.hpp::RoutingTableEntry::Size
-- mirrors: src/types/messages/loramesher/routing_table_header.hpp::RoutingTableHeader::RoutingTableFieldsSize
/-- routing_table_header.hpp:126-133 (7 bytes) and
    routing_table_entry.hpp:65-74 (10 bytes per entry). -/
def routingBytes (entries : Nat) : Nat := kBaseHeader + 7 + entries * 10
-- mirrors: src/types/messages/loramesher/data_header.hpp::DataHeader::DataFieldsSize
/-- data_header.hpp:102-104: next hop 2, TTL 1, sequence 1 after the base
    header. `Send` rejects `size + 10 > max_packet_size`
    (network_service.cpp:2442-2452). -/
def kDataHeader : Nat := kBaseHeader + 4
/-- reliable_delivery.hpp:43: message sequence 1 and send time 4 more. -/
def kReliableHeader : Nat := kDataHeader + 5

/-- Largest application payload of one packet. -/
def payloadMax (pkt : Nat) (reliable : Bool := false) : Nat :=
  pkt - (if reliable then kReliableHeader else kDataHeader)

/-! ## Time on air the manager plans with -/

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::CalculateNMTxTimeMs (design study)
/-- network_service.cpp:1744-1755, `CalculateNMTxTimeMs(control, data)`:
    one beacon, one routing frame sized for `control - 1` entries and capped
    at 255 bytes (not at `max_packet_size`), and one largest packet per own
    data slot. -/
def nmTxMs (r : Radio) (pkt control dataSlots : Nat) (beacon : Nat := kSyncBeaconBytes) : Nat :=
  toa r beacon + toa r (min (routingBytes (control - 1)) 255) + dataSlots * toa r pkt

/-! ## The two float expressions -/

/-- `1.0f - x` for `0 < x < 1`. -/
def F32.oneMinus (x : F32) : F32 := F32.ofScaled (2 ^ (-x.e).toNat - x.m) x.e

/-- slot_plan.cpp:18-24 and 64-71: `CeilToSlots(tx / duty / slot, ceiling)`. -/
def dutySlotsF (c : SlotConfig) (txMs slotMs ceiling : Nat) : Nat :=
  if txMs = 0 ∨ c.dutyNum = 0 then 0
  else
    let duty := F32.round c.dutyNum c.dutyDen
    min (F32.ceil (F32.div (F32.div (F32.ofNat txMs) duty) (F32.ofNat slotMs))) ceiling

/-- slot_plan.cpp:73-81: `min(active, ceiling)` when the fraction is zero,
    `CeilToSlots(active / (1.0f - fraction), ceiling)` otherwise. -/
def sleepSlotsF (c : SlotConfig) (active ceiling : Nat) : Nat :=
  if c.sleepNum = 0 ∨ c.sleepDen ≤ c.sleepNum then min active ceiling
  else if active = 0 then 0
  else min (F32.ceil (F32.div (F32.ofNat active)
        (F32.oneMinus (F32.round c.sleepNum c.sleepDen)))) ceiling

/-- `ceil(a / b)` on naturals. -/
def ceilDiv (a b : Nat) : Nat := (a + b - 1) / b

def dutySlotsQ (c : SlotConfig) (txMs slotMs ceiling : Nat) : Nat :=
  if txMs = 0 ∨ c.dutyNum = 0 then 0
  else min (ceilDiv (txMs * c.dutyDen) (c.dutyNum * slotMs)) ceiling

def sleepSlotsQ (c : SlotConfig) (active ceiling : Nat) : Nat :=
  if c.sleepNum = 0 ∨ c.sleepDen ≤ c.sleepNum then min active ceiling
  else min (ceilDiv (active * c.sleepDen) (c.sleepDen - c.sleepNum)) ceiling

/-! ## `ComputeSlotPlan`, creator branch -/

/-- slot_plan.hpp:38-54, the fields this study uses. -/
structure Plan where
  control : Nat
  sync : Nat
  data : Nat
  discovery : Nat
  active : Nat
  dutySlots : Nat
  sleepFloor : Nat
  margin : Nat
  total : Nat
  truncated : Bool
  deriving DecidableEq, Repr

/-- slot_plan.cpp:28-52: the bands. `control` is `ComputeControlSlots`
    (slot_scheduler.cpp:82-107) for a manager whose members hold the indices
    `0 .. n - 1`: `min(n, max_network_nodes)`. -/
def controlSlots (c : SlotConfig) (n : Nat) : Nat := min n c.maxNodes
def dataBand (c : SlotConfig) (control : Nat) : Nat := min (control * c.dataSlots) c.maxDataSlots
def activeSlots (c : SlotConfig) (control depth : Nat) : Nat :=
  (depth + 1) + control + (depth + 1) * c.discPerHop + dataBand c control

def ceilingOf (c : SlotConfig) : Nat := min c.maxSlots kMaxSuperframeSlots

/-- slot_plan.cpp:83-93: the largest of the four sizes, limited by the
    ceiling. `dutyS` and `sleepS` are the two float results. -/
def totalOf (c : SlotConfig) (active dutyS sleepS : Nat) : Nat :=
  let ceiling := ceilingOf c
  let floor := min c.minSlots ceiling
  let margin := min (active + c.churn) ceiling
  min (max (max dutyS floor) (max sleepS margin)) ceiling

/-- slot_plan.cpp:28-118, `ComputeSlotPlan` for `network_creator = true` and
    `announced_slots = 0` (a manager that created the network: its
    `number_of_slots_per_superframe_` starts at 0 and only a received beacon
    or a restored state writes it). `n` nodes hold control indices, `depth`
    is the hop distance of the farthest node. `fl = true` uses the float
    expressions, `false` the exact ones. -/
def computePlan (fl : Bool) (c : SlotConfig) (n depth txMs slotMs : Nat) : Plan :=
  let control := controlSlots c n
  let active := activeSlots c control depth
  let ceiling := ceilingOf c
  let slot := if slotMs = 0 then 1000 else slotMs
  let dutyS := if fl then dutySlotsF c txMs slot ceiling else dutySlotsQ c txMs slot ceiling
  let sleepS := if fl then sleepSlotsF c active ceiling else sleepSlotsQ c active ceiling
  let total := totalOf c active dutyS sleepS
  { control, sync := depth + 1, data := dataBand c control,
    discovery := (depth + 1) * c.discPerHop, active, dutySlots := dutyS, sleepFloor := sleepS,
    margin := min (active + c.churn) ceiling, total, truncated := decide (total < active) }

/-- A whole configuration: radio, requested packet size, guard time and the
    layout. protocol_configuration.hpp:216-222 gives the defaults. -/
structure Config where
  radio : Radio := {}
  maxPacket : Nat := 255
  guard : Nat := 50
  slots : SlotConfig := {}
  deriving DecidableEq, Repr

def Config.pkt (k : Config) : Nat := effPacket k.radio k.maxPacket
/-- Slot duration of the configuration, ms. -/
def Config.slotMs (k : Config) : Nat := _root_.LoRaMesher.Config.slotMs k.radio k.pkt k.guard

/-- Time on air the manager plans with, for `n` nodes. -/
def Config.txMs (k : Config) (n : Nat) (beacon : Nat := kSyncBeaconBytes) : Nat :=
  nmTxMs k.radio k.pkt (controlSlots k.slots n) k.slots.dataSlots beacon

def Config.plan (k : Config) (n depth : Nat) (fl : Bool := true) : Plan :=
  computePlan fl k.slots n depth (k.txMs n) k.slotMs

/-- Slots of the superframe. -/
def Config.sfSlots (k : Config) (n depth : Nat) : Nat := (k.plan n depth).total
/-- Duration of the superframe in ms. -/
def Config.sfMs (k : Config) (n depth : Nat) : Nat := k.sfSlots n depth * k.slotMs

/-- The same on `main`: ceiling 255 and the 20-byte beacon. -/
def Config.planMain (k : Config) (n depth : Nat) : Plan :=
  computePlan true k.slots.onMain n depth (k.txMs n kSyncBeaconBytesMain) k.slotMs

/-! ## General facts, exact model -/

theorem total_le_ceiling (c : SlotConfig) (a d s : Nat) : totalOf c a d s ≤ ceilingOf c := by
  simp only [totalOf]; omega

theorem total_le_512 (c : SlotConfig) (a d s : Nat) : totalOf c a d s ≤ 512 := by
  have := total_le_ceiling c a d s
  simp only [ceilingOf, kMaxSuperframeSlots] at this; omega

/-- The superframe never gets shorter when any of its four inputs grows. -/
theorem total_mono (c : SlotConfig) (a a' d d' s s' : Nat) (ha : a ≤ a') (hd : d ≤ d')
    (hs : s ≤ s') : totalOf c a d s ≤ totalOf c a' d' s' := by
  simp only [totalOf]; omega

/-- No `uint16_t` wraps for inputs of the firmware's range. -/
theorem plan_fits_u16 (fl : Bool) (c : SlotConfig) (n depth tx slot : Nat)
    (h1 : c.maxDataSlots ≤ 255) (h2 : c.maxNodes ≤ 255) (h3 : c.discPerHop ≤ 255)
    (hd : depth ≤ 16) :
    (computePlan fl c n depth tx slot).active < 65536 ∧
    (computePlan fl c n depth tx slot).total ≤ 512 := by
  refine ⟨?_, total_le_512 _ _ _ _⟩
  simp only [computePlan, activeSlots, dataBand, controlSlots]
  have : (depth + 1) * c.discPerHop ≤ 17 * 255 := Nat.mul_le_mul (by omega) h3
  omega

theorem ceilDiv_mono (a a' b : Nat) (h : a ≤ a') : ceilDiv a b ≤ ceilDiv a' b := by
  unfold ceilDiv; exact Nat.div_le_div_right (by omega)

theorem ceilDiv_mul_ge (a b : Nat) (hb : 0 < b) : a ≤ ceilDiv a b * b := by
  unfold ceilDiv
  have h1 := Nat.div_add_mod (a + b - 1) b
  have h2 := Nat.mod_lt (a + b - 1) hb
  have h3 : (a + b - 1) / b * b = b * ((a + b - 1) / b) := Nat.mul_comm _ _
  omega

theorem ceilDiv_le_of (a b q : Nat) (hb : 0 < b) (h : a ≤ q * b) : ceilDiv a b ≤ q := by
  unfold ceilDiv
  have : a + b - 1 < (q + 1) * b := by rw [Nat.succ_mul]; omega
  exact Nat.lt_succ_iff.mp ((Nat.div_lt_iff_lt_mul hb).mpr this)

theorem ceilDiv_pred_mul_lt (a b : Nat) (hb : 0 < b) (ha : 0 < a) :
    (ceilDiv a b - 1) * b < a := by
  unfold ceilDiv
  have h := Nat.div_mul_le_self (a + b - 1) b
  rw [Nat.sub_mul]; omega

/-- `a / b <= a' / b'` as fractions gives the same order after rounding up. -/
theorem ceilDiv_le_cross (a b a' b' : Nat) (hb : 0 < b) (hb' : 0 < b')
    (h : a * b' ≤ a' * b) : ceilDiv a b ≤ ceilDiv a' b' := by
  apply ceilDiv_le_of a b _ hb
  have h1 := ceilDiv_mul_ge a' b' hb'
  have h2 : a * b' ≤ ceilDiv a' b' * b * b' := by
    calc a * b' ≤ a' * b := h
      _ ≤ ceilDiv a' b' * b' * b := Nat.mul_le_mul_right b h1
      _ = ceilDiv a' b' * b * b' := by rw [Nat.mul_assoc, Nat.mul_comm b' b, Nat.mul_assoc]
  exact Nat.le_of_mul_le_mul_right h2 hb'

end LoRaMesher.Config
