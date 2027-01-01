/-
  LoRaMesher.Formation.Numbers
  The durations the cold start of a network depends on, computed the way the
  firmware computes them (upstream main 6f8ef0a plus the beacon fix 38d36fd,
  read in the worktree `lm-fix-beacon`): the discovery timeout with its
  address-seeded jitter, the time a first beacon needs to reach a listening
  node, and the superframe of a network that has one node.

  Default configuration as in `Election/Numbers.lean`: bandwidth 125 kHz,
  coding rate 4/5, preamble 8, guard 50 ms, target duty cycle 1 %.
-/
import LoRaMesher.Election.Numbers

namespace LoRaMesher.Formation

open LoRaMesher.Election

/-! ## Discovery timeout, superframe_service.cpp:342-361 `GetDiscoveryTimeout` -/

/-- i_superframe_service.hpp:105, `DEFAULT_DISCOVERY_SLOT_COUNT`. -/
def discoverySlotCount : Nat := 10

/-- i_superframe_service.hpp:109, `DEFAULT_SLOT_DURATION_MS`. -/
def discoverySlotMs : Nat := 1000

-- mirrors: src/protocols/lora_mesh/services/superframe_service.cpp::SuperframeService::GetDiscoveryTimeout (partial)
/-- superframe_service.cpp:348, `total_slots_ * slot_duration_ms_ * 3` with
    the values `StartSuperframeDiscovery` (306-316) sets. It does not depend
    on the spreading factor. -/
def discoveryBaseMs : Nat := discoverySlotCount * discoverySlotMs * 3

/-- superframe_service.hpp:469, `discovery_jitter_max_ms_`. No caller of
    `SetDiscoveryJitter` exists in `src/`. -/
def discoveryJitterMaxMs : Nat := 5000

/-- Modulus and multiplier of `std::minstd_rand`
    (`linear_congruential_engine<uint_fast32_t, 48271, 0, 2147483647>`). -/
def minstdM : Nat := 2147483647
def minstdA : Nat := 48271

/-- Seeding of `std::minstd_rand` (increment 0): a seed that is 0 modulo the
    modulus becomes 1. -/
def minstdSeed (s : Nat) : Nat := if s % minstdM = 0 then 1 else s % minstdM

/-- One step of the generator. -/
def minstdNext (x : Nat) : Nat := minstdA * x % minstdM

/-- `std::uniform_int_distribution<uint32_t>(0, 5000)` as libstdc++ computes
    it when the generator range (2147483645) is larger than the requested
    range and is not a power of two: `scaling = urngrange / (range + 1)`. -/
def jitterScaling : Nat := (minstdM - 2) / (discoveryJitterMaxMs + 1)

/-- `past = (range + 1) * scaling`. A draw at or above it is rejected. -/
def jitterPast : Nat := (discoveryJitterMaxMs + 1) * jitterScaling

/-- The rejection loop of libstdc++ (`do ret = urng() - urng.min(); while
    (ret >= past); ret /= scaling`), started from generator state `x`. The
    fuel is never used up for a 16-bit seed (`jitter_first_draw`,
    `jitter_rejected_address`). -/
def jitterDraw : Nat → Nat → Nat
  | 0, _ => 0
  | fuel + 1, x =>
    let y := minstdNext x
    if y - 1 < jitterPast then (y - 1) / jitterScaling else jitterDraw fuel y

/-- The jitter term of `GetDiscoveryTimeout`:
    `std::minstd_rand rng(node_address_)` and one draw of
    `uniform_int_distribution<uint32_t>(0, discovery_jitter_max_ms_)`. The
    generator is created again on every call, so the value is a fixed
    function of the address. -/
def discoveryJitterMs (addr : Nat) : Nat := jitterDraw 4 (minstdSeed addr)

/-- `SuperframeService::GetDiscoveryTimeout()` for a node in DISCOVERY. -/
def discoveryTimeoutMs (addr : Nat) : Nat := discoveryBaseMs + discoveryJitterMs addr

theorem jitterDraw_le (fuel x : Nat) : jitterDraw fuel x ≤ discoveryJitterMaxMs := by
  induction fuel generalizing x with
  | zero => simp [jitterDraw]
  | succ n ih =>
    simp only [jitterDraw]
    split
    · rename_i h
      simp only [jitterPast, jitterScaling, discoveryJitterMaxMs, minstdM] at *
      omega
    · exact ih _

/-- The timeout lies between 30 s and 35 s for every address. -/
theorem discoveryTimeout_bounds (addr : Nat) :
    30000 ≤ discoveryTimeoutMs addr ∧ discoveryTimeoutMs addr ≤ 35000 := by
  have h := jitterDraw_le 4 (minstdSeed addr)
  simp only [discoveryTimeoutMs, discoveryJitterMs, discoveryBaseMs, discoverySlotCount,
    discoverySlotMs, discoveryJitterMaxMs] at *
  omega

/-- For addresses 1 to 44487 the first draw is accepted and the product does
    not reach the modulus, so the jitter is a linear function of the address
    cut to whole milliseconds: `(48271 * addr - 1) / 429410`. -/
theorem jitter_first_draw (addr : Nat) (h1 : 1 ≤ addr) (h2 : addr ≤ 44487) :
    discoveryJitterMs addr = (48271 * addr - 1) / 429410 := by
  have hs : minstdSeed addr = addr := by
    have hm : addr % 2147483647 = addr := Nat.mod_eq_of_lt (by omega)
    simp only [minstdSeed, minstdM, hm]
    split <;> omega
  simp only [discoveryJitterMs, jitterDraw, hs, minstdNext, minstdA, minstdM, jitterPast,
    jitterScaling, discoveryJitterMaxMs]
  have hm : 48271 * addr % 2147483647 = 48271 * addr := Nat.mod_eq_of_lt (by omega)
  rw [hm]
  split
  · rfl
  · omega

/-- The slope is 0.1124 ms per address: two addresses at most `gap` apart get
    jitters at most `gap * 48271 / 429410 + 1` ms apart. -/
theorem jitter_gap (a b : Nat) (ha : 1 ≤ a) (hab : a ≤ b) (hb : b ≤ 44487) :
    discoveryJitterMs b - discoveryJitterMs a ≤ (b - a) * 48271 / 429410 + 1 ∧
    discoveryJitterMs a ≤ discoveryJitterMs b := by
  rw [jitter_first_draw a ha (by omega), jitter_first_draw b (by omega) hb]
  omega

/-- Neighbouring addresses get the same timeout or timeouts 1 ms apart. -/
theorem jitter_adjacent (a : Nat) (ha : 1 ≤ a) (hb : a + 1 ≤ 44487) :
    discoveryJitterMs (a + 1) - discoveryJitterMs a ≤ 1 := by
  have := (jitter_gap a (a + 1) ha (by omega) hb).1
  omega

/-- Addresses 1 to 8 all get jitter 0, so the same timeout of exactly 30 s.
    PROTOCOL_SPEC.md 6.1.1 says "Different nodes timeout at different times
    (spread over 5 seconds)". -/
theorem defect_low_addresses_same_timeout :
    discoveryTimeoutMs 1 = 30000 ∧ discoveryTimeoutMs 2 = 30000 ∧
    discoveryTimeoutMs 3 = 30000 ∧ discoveryTimeoutMs 8 = 30000 ∧
    discoveryTimeoutMs 9 = 30001 := by
  decide +kernel

/-- Address 44488 is the one 16-bit address whose first draw is rejected.
    The sequence wraps there: 44487 has the largest jitter, 44489 starts
    again near 0. -/
theorem jitter_rejected_address :
    discoveryJitterMs 44487 = 5000 ∧ discoveryJitterMs 44488 = 4618 ∧
    discoveryJitterMs 44489 = 0 ∧ discoveryJitterMs 65535 = 2365 := by
  decide +kernel

/-! ## From `CreateNetwork` to a beacon processed by a listening node -/

/-- lora_mesh_protocol.cpp:1424-1450, `TrySendGuardedMessage`: the manager
    waits `guard_time_ms` (default 50) in its SYNC_BEACON_TX slot, then sends.
    `CreateNetwork` (network_service.cpp:1445-1541) restarts the superframe,
    so slot 0 starts at the moment of creation. -/
def guardMs : Nat := 50

/-- Earliest moment, counted from `CreateNetwork`, at which another node has
    the whole first beacon: guard plus time on air. Task latency of the
    superframe update task (20 ms period) and of the receiver comes on top
    and is not in this number. -/
def beaconHeardMs (sf : Nat) : Nat := guardMs + toa sf syncBeaconBytes

theorem beaconHeardMs_values :
    beaconHeardMs 7 = 107 ∧ beaconHeardMs 9 = 235 ∧ beaconHeardMs 12 = 1369 := by
  decide +kernel

/-! ## The network of one node -/

/-- Superframe of a manager that is alone: one control slot, depth 0. -/
def loneSuperframeMs (sf : Nat) : Nat := superframeMs sf 1 0

/-- 86.5 s at SF7, 158.25 s at SF9 and 663 s at SF12. The duty cycle term
    decides: the budget counts one beacon, one routing frame and two data
    frames of the largest size, also for a manager that has nobody to send
    data to. -/
theorem loneSuperframe_values :
    superframeSlots 7 1 0 = 173 ∧ superframeSlots 9 1 0 = 211 ∧ superframeSlots 12 1 0 = 255 ∧
    loneSuperframeMs 7 = 86500 ∧ loneSuperframeMs 9 = 158250 ∧ loneSuperframeMs 12 = 663000 := by
  decide +kernel

/-- Largest superframe any network can announce at a spreading factor: the
    beacon carries the slot count in one byte (slot_scheduler.cpp:171-178). -/
def maxSuperframeMs (sf : Nat) : Nat := 255 * slotMs sf

theorem maxSuperframe_values :
    maxSuperframeMs 7 = 127500 ∧ maxSuperframeMs 9 = 191250 ∧ maxSuperframeMs 12 = 663000 := by
  decide +kernel

/-- The discovery window is shorter than the beacon period of the smallest
    network at every spreading factor. -/
theorem defect_window_shorter_than_superframe (addr : Nat) :
    discoveryTimeoutMs addr < loneSuperframeMs 7 ∧
    discoveryTimeoutMs addr < loneSuperframeMs 9 ∧
    discoveryTimeoutMs addr < loneSuperframeMs 12 := by
  have h := (discoveryTimeout_bounds addr).2
  have hv := loneSuperframe_values
  omega

end LoRaMesher.Formation
