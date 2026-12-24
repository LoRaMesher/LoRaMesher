/-
  LoRaMesher.Election.Numbers
  The durations the network manager election depends on, computed the way the
  firmware computes them (commit 6f8ef0a): time on air, slot duration,
  superframe size and duration, the missed-beacon threshold, the election
  backoff and the counter-claim window.

  Every value named `..._sfN` below is a kernel-checked evaluation of the
  mirrored formula for the default configuration: bandwidth 125 kHz, coding
  rate 4/5, preamble 8, `max_packet_size` 255 capped per spreading factor by
  `Configure()` (242, 115, 51 at SF7, SF9, SF12), 2 data slots per node, guard
  50 ms, target duty cycle 1 %, minimum sleep fraction 0.30, churn margin 2.
-/
import LoRaMesher.Timing.Airtime
import LoRaMesher.Timing.Guard

namespace LoRaMesher.Election

open LoRaMesher.Timing

/-! ## Time on air and slot duration -/

/-- `RadioLibRadio::getTimeOnAir` with the default radio configuration
    (radio_configuration.hpp:46-49): the formula of `lora_airtime.hpp`. -/
def toa (sf payload : Nat) : Nat :=
  calculateTimeOnAirMs sf 125 5 payload 8 true true (shouldEnableLdro sf 125)

/-- radio_configuration.cpp:125-152, `RadioConfig::GetMaxPacketSizeForSf` at
    125 kHz. `LoRaMeshProtocolConfig::ApplySfDerivedDefaults`
    (protocol_configuration.hpp:330-334) reduces `max_packet_size` to
    `min(max_packet_size, cap)`, so the default 255 becomes this value. -/
def maxPacket (sf : Nat) : Nat :=
  if sf = 7 ∨ sf = 8 then 242 else if sf = 9 then 115 else 51

/-- network_service.cpp:1762-1776, `CalculateMinSlotDuration`, guard 50 ms,
    as a natural number. Agrees with `Timing.minSlotDuration`
    (`slotMs_matches_timing`). -/
def slotMs (sf : Nat) : Nat := ((toa sf (maxPacket sf) + 50 + 50 + 49) / 50) * 50

-- mirrors: src/types/messages/loramesher/routing_table_entry.hpp::RoutingTableEntry::Size
/-- Sizes of the frames used here, in bytes: base header 6
    (base_header.hpp:154-159), SYNC_BEACON fields 14
    (sync_beacon_header.hpp:166-175), NM_CLAIM fields 4
    (nm_claim_header.hpp:86-90), routing table fields 7 and 10 per entry
    (routing_table_entry.hpp:65-74). -/
def syncBeaconBytes : Nat := 6 + 14
def nmClaimBytes : Nat := 6 + 4
def routingBytes (entries : Nat) : Nat := min (6 + 7 + entries * 10) 255

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::CalculateNMTxTimeMs (design study)
/-- network_service.cpp:1750-1760, `CalculateNMTxTimeMs` for `n` control
    slots and 2 data slots of the manager. The routing frame is sized from
    the node count and capped at 255 bytes there, not at `max_packet_size`. -/
def nmTxMs (sf n : Nat) : Nat :=
  toa sf syncBeaconBytes + toa sf (routingBytes (n - 1)) + 2 * toa sf (maxPacket sf)

/-! ## Superframe size, slot_scheduler.cpp:82-185 `ComputeBandSizes` -/

/-- `std::ceil` of a positive float. -/
def F32.ceil (a : F32) : Nat :=
  if a.e ≥ 0 then a.m * 2 ^ a.e.toNat
  else (a.m + 2 ^ (-a.e).toNat - 1) / 2 ^ (-a.e).toNat

/-- The `float` literal `0.01f`. -/
def f001 : F32 := F32.round 1 100

/-- `1.0f - 0.30f`, the subtraction rounded as IEEE 754 does. -/
def f070 : F32 :=
  let x := F32.round 3 10
  F32.ofScaled (2 ^ (-x.e).toNat - x.m) x.e

/-- Active slots: sync band `depth + 1`, control band `n`, discovery band
    `2 (depth + 1)`, data band `min (2 n) 100`. -/
def activeSlots (n depth : Nat) : Nat := (depth + 1) + n + 2 * (depth + 1) + min (2 * n) 100

/-- Slots of the superframe a manager builds for `n` nodes and network depth
    `depth`: the largest of the duty cycle size, `kMinSlots` 16, the size
    that leaves 30 % of sleep and the active slots plus the churn margin,
    capped at 255. -/
def superframeSlots (sf n depth : Nat) : Nat :=
  let required := F32.div (F32.ofNat (nmTxMs sf n)) f001
  let computed := min (F32.ceil (F32.div required (F32.ofNat (slotMs sf)))) 255
  let act := activeSlots n depth
  let minSleep := min (F32.ceil (F32.div (F32.ofNat act) f070)) 255
  let minMargin := min (act + 2) 255
  min (max (max computed 16) (max minSleep minMargin)) 255

/-- Superframe duration in ms. -/
def superframeMs (sf n depth : Nat) : Nat := superframeSlots sf n depth * slotMs sf

/-! ## Election constants (network_service.hpp:50-73) and formulas -/

def kMaxNoReceivedSyncBeacons : Nat := 5
def kElectionListenWindowMs : Nat := 5000
def kElectionListenSuperframes : Nat := 2
def kElectionListenSuperframesPerHop : Nat := 4
def kMaxSurrenderDiscoveryRetries : Nat := 5
def kMaxPendingJoins : Nat := 3

/-- network_service.cpp:4016-4024, `listen_window_ms` for a node `hops` hops
    from the manager (`max(hops, 1)`), superframe duration `t` ms. The clamp
    to `UINT32_MAX / 4` is not reached below 12 days. -/
def listenWindowMs (t hops : Nat) : Nat :=
  max kElectionListenWindowMs
    (t * (kElectionListenSuperframes + kElectionListenSuperframesPerHop * (max hops 1 - 1)))

/-- network_service.cpp:4025-4034, `backoff_ms`. `addrLow` is
    `node_address_ & 0xFF`, `jitter` is `GetRandom() % 2501`. -/
def backoffMs (t hops : Nat) (configuredManager : Bool) (addrLow jitter : Nat) : Nat :=
  listenWindowMs t hops + (if configuredManager then 0 else kElectionListenWindowMs)
    + kElectionListenWindowMs * addrLow / 256 + jitter

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::GetNMElectionTimeout (design study)
/-- network_service.cpp:2958-2967, the counter-claim window of NM_ELECTION. -/
def claimWindowMs (sf : Nat) : Nat := 2 * slotMs sf

/-- The backoff of an AUTO node lies between the listen window plus 5 s and
    the listen window plus 12.48 s. -/
theorem backoff_auto_bounds (t hops addrLow jitter : Nat) (ha : addrLow ≤ 255)
    (hj : jitter ≤ 2500) :
    listenWindowMs t hops + 5000 ≤ backoffMs t hops false addrLow jitter ∧
    backoffMs t hops false addrLow jitter ≤ listenWindowMs t hops + 12480 := by
  simp only [backoffMs, kElectionListenWindowMs]
  have : 5000 * addrLow / 256 ≤ 4980 := by omega
  constructor <;> simp <;> omega

/-- For superframes of 2.5 s or more the listen window is a whole number of
    superframes: 2 at one hop, 4 more per extra hop. -/
theorem listenWindow_superframes (t hops : Nat) (ht : 2500 ≤ t) (hh : 1 ≤ hops) :
    listenWindowMs t hops = t * (2 + 4 * (hops - 1)) := by
  simp only [listenWindowMs, kElectionListenWindowMs, kElectionListenSuperframes,
    kElectionListenSuperframesPerHop]
  have h1 : max hops 1 = hops := by omega
  rw [h1]
  have : t * 2 ≤ t * (2 + 4 * (hops - 1)) := Nat.mul_le_mul_left t (by omega)
  omega

/-! ## Evaluations for the default configuration -/

theorem toa_values :
    toa 7 (maxPacket 7) = 379 ∧ toa 9 (maxPacket 9) = 615 ∧ toa 12 (maxPacket 12) = 2466 ∧
    toa 7 syncBeaconBytes = 57 ∧ toa 9 syncBeaconBytes = 185 ∧ toa 12 syncBeaconBytes = 1319 ∧
    toa 7 nmClaimBytes = 41 ∧ toa 9 nmClaimBytes = 144 ∧ toa 12 nmClaimBytes = 991 := by
  decide +kernel

theorem slotMs_values : slotMs 7 = 500 ∧ slotMs 9 = 750 ∧ slotMs 12 = 2600 := by
  decide +kernel

theorem slotMs_matches_timing :
    (minSlotDuration 379 50).toNat = slotMs 7 ∧ (minSlotDuration 615 50).toNat = slotMs 9 ∧
    (minSlotDuration 2466 50).toNat = slotMs 12 := by
  decide +kernel

/-- Manager TX time per superframe, ms. -/
theorem nmTxMs_values :
    nmTxMs 7 10 = 989 ∧ nmTxMs 9 10 = 1989 ∧ nmTxMs 12 10 = 10355 ∧
    nmTxMs 7 50 = 1215 ∧ nmTxMs 9 50 = 2665 ∧ nmTxMs 12 50 = 15270 := by
  decide +kernel

/-- Superframe slots for 10 nodes (depth 2) and 50 nodes (depth 3). The duty
    cycle term decides in every case, so the depth does not matter here. At
    SF9 and SF12 the result is the cap of 255 slots. -/
theorem superframeSlots_values :
    superframeSlots 7 10 2 = 198 ∧ superframeSlots 9 10 2 = 255 ∧
    superframeSlots 12 10 2 = 255 ∧
    superframeSlots 7 50 3 = 243 ∧ superframeSlots 9 50 3 = 255 ∧
    superframeSlots 12 50 3 = 255 := by
  decide +kernel

/-- Superframe duration in ms: 99 s, 191.25 s and 663 s for 10 nodes,
    121.5 s, 191.25 s and 663 s for 50 nodes. -/
theorem superframeMs_values :
    superframeMs 7 10 2 = 99000 ∧ superframeMs 9 10 2 = 191250 ∧
    superframeMs 12 10 2 = 663000 ∧
    superframeMs 7 50 3 = 121500 ∧ superframeMs 9 50 3 = 191250 ∧
    superframeMs 12 50 3 = 663000 := by
  decide +kernel

end LoRaMesher.Election
