/-
  LoRaMesher.Liveness.Loops
  Termination and bounds for the loops and retries of the protocol code whose
  length depends on an input (a received frame, a queue content, a random
  draw). The table of every loop is in
  docs/reports/lm-coverage-liveness-report.md.
-/
import LoRaMesher.Timing.Sync
import LoRaMesher.Timing.Guard

namespace LoRaMesher.Liveness

open LoRaMesher.Timing

/-! ### Relay of a sync beacon

A member forwards a beacon when `hop_count < max_hops`
(`ShouldForwardSyncBeacon`, sync_beacon_service.cpp:156-177) and the copy
carries `hop_count + 1` (`CreateForwardedBeacon`, sync_beacon_header.cpp:76-87).
No other test stops a relay chain inside a superframe, so the hop count is
what keeps two members from passing one beacon back and forth for ever. -/

/-- `k` relays in a row, each by a node that accepts to forward. `none` when
    some node on the way refuses. -/
def relay : Nat → Beacon → Option Beacon
  | 0, b => some b
  | k + 1, b => if shouldForward b then relay k (forwarded b 0) else none

/-- Hop count left before the relay stops. -/
def hopsLeft (b : Beacon) : Nat := b.maxHops.toNat - b.hop.toNat

theorem forwarded_hopsLeft (b : Beacon) (d : UInt32) (h : shouldForward b = true) :
    hopsLeft (forwarded b d) + 1 = hopsLeft b := by
  unfold shouldForward at h
  rw [decide_eq_true_iff, UInt8.lt_iff_toNat_lt] at h
  have hm := b.maxHops.toNat_lt
  have h1 : (1 : UInt8).toNat = 1 := rfl
  show b.maxHops.toNat - (b.hop + 1).toNat + 1 = b.maxHops.toNat - b.hop.toNat
  rw [UInt8.toNat_add, h1]
  omega

/-- A relay chain has at most `max_hops - hop_count` links, for every value
    of the two bytes of the frame, plausible or not. At most 255. -/
theorem relay_chain_bounded (k : Nat) (b : Beacon) (h : hopsLeft b < k) : relay k b = none := by
  induction k generalizing b with
  | zero => omega
  | succ k ih =>
    unfold relay
    by_cases hf : shouldForward b = true
    · simp only [hf, ite_true]
      apply ih
      have := forwarded_hopsLeft b 0 hf
      omega
    · simp only [hf, Bool.false_eq_true, ite_false]

/-- For a beacon that passes the plausibility test the chain has at most 16
    links (`kMaxHopsLimit`). A beacon of a dead manager cannot circulate
    among the members: after 17 relays nobody forwards it. -/
theorem relay_chain_at_most_16 (b : Beacon) (hp : isPlausible b = true) : relay 17 b = none := by
  apply relay_chain_bounded
  unfold isPlausible at hp
  have hm : ¬ b.maxHops > 16 := by intro h; simp [h] at hp
  rw [gt_iff_lt, UInt8.lt_iff_toNat_lt] at hm
  have h16 : (16 : UInt8).toNat = 16 := rfl
  unfold hopsLeft
  omega

/-! ### Requeue of a message that does not fit the slot

`ProcessSlotMessages` takes the head of the queue, tests `CanFitInSlot`, and
puts the message back when the test fails (lora_mesh_protocol.cpp:1424-1442,
1500-1510). There is no attempt counter. -/

/-- The retry ends for some arrival time in the slot exactly when the frame
    fits an empty slot: time on air plus guard plus 20 ms at most the slot. -/
theorem requeue_can_end_iff (toa guard slot : UInt32) :
    (∃ t : UInt32, canFitInSlot toa t guard slot = true) ↔
      toa.toNat + guard.toNat + 20 ≤ slot.toNat := by
  constructor
  · rintro ⟨t, h⟩
    have := guarded_tx_inside_slot toa t guard slot h
    omega
  · intro h
    refine ⟨0, ?_⟩
    unfold canFitInSlot
    have hgt : ¬ toa > slot := by rw [gt_iff_lt, UInt32.lt_iff_toNat_lt]; omega
    simp only [hgt, ite_false]
    rw [fitsInSlot_iff]
    unfold kRxProcessingMarginMs
    have : (0 : UInt32).toNat = 0 := rfl
    omega

/-- Known class (issue #179, pull request #180). A message whose time on air
    plus guard plus 20 ms is above the slot duration fails the test at every
    arrival time, so the retry never ends and the message stays in the queue
    for ever. -/
theorem risk_requeue_never_ends (toa guard slot : UInt32)
    (h : slot.toNat < toa.toNat + guard.toNat + 20) (t : UInt32) :
    canFitInSlot toa t guard slot = false := by
  cases hc : canFitInSlot toa t guard slot with
  | false => rfl
  | true =>
    have := (requeue_can_end_iff toa guard slot).mp ⟨t, hc⟩
    omega

/-! ### Join backoff

`DrawJoinBackoff` (network_service.cpp:1148-1152) draws
`random % (1 << clamp(join_retry_count_, 1, 2))` and
`HandleSuperframeStart` adds 1 for a sponsored join (line 3523). The result is
stored in a `uint8_t` and counted down once per superframe. -/

/-- `std::clamp<uint8_t>(join_retry_count_, 1, kMaxJoinBackoffExponent)`. -/
def backoffExponent (retry : UInt8) : UInt8 := if retry < 1 then 1 else if 2 < retry then 2 else retry

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::DrawJoinBackoff
/-- `DrawJoinBackoff` plus the sponsored-join superframe. -/
def joinBackoff (retry : UInt8) (rnd : UInt32) (sponsored : Bool) : UInt8 :=
  (rnd % ((1 : UInt32) <<< (backoffExponent retry).toUInt32)).toUInt8 + (if sponsored then 1 else 0)

private theorem exponent_cases (retry : UInt8) :
    backoffExponent retry = 1 ∨ backoffExponent retry = 2 := by
  unfold backoffExponent
  by_cases h1 : retry < 1
  · simp [h1]
  · by_cases h2 : 2 < retry
    · simp [h1, h2]
    · simp only [h1, h2, ite_false]
      rw [UInt8.lt_iff_toNat_lt] at h1 h2
      have a : (1 : UInt8).toNat = 1 := rfl
      have b : (2 : UInt8).toNat = 2 := rfl
      have : retry.toNat = 1 ∨ retry.toNat = 2 := by omega
      rcases this with h | h
      · left; exact UInt8.toNat_inj.mp (by rw [h]; rfl)
      · right; exact UInt8.toNat_inj.mp (by rw [h]; rfl)

/-- The backoff is at most 4 superframes for every retry count, also the
    saturated count 255, and every random value. The `uint8_t` sum does not
    wrap. A joiner therefore sends a JOIN_REQUEST at least every 6
    superframes (backoff, the attempt, the superframe that counts it as
    unanswered), which leaves at least two attempts in the join timeout of 13
    superframes. The retry counter that grows across join rounds cannot
    silence a joiner. -/
theorem join_backoff_le_4 (retry : UInt8) (rnd : UInt32) (sponsored : Bool) :
    (joinBackoff retry rnd sponsored).toNat ≤ 4 := by
  unfold joinBackoff
  have hr := rnd.toNat_lt
  rcases exponent_cases retry with h | h <;> rw [h]
  · have e : ((1 : UInt32) <<< (1 : UInt8).toUInt32) = 2 := by decide
    rw [e]
    have hlt : (rnd % 2).toNat < 2 := by
      rw [UInt32.toNat_mod]; exact Nat.mod_lt _ (by decide)
    cases sponsored <;> simp [UInt8.toNat_add, UInt32.toNat_toUInt8] <;> omega
  · have e : ((1 : UInt32) <<< (2 : UInt8).toUInt32) = 4 := by decide
    rw [e]
    have hlt : (rnd % 4).toNat < 4 := by
      rw [UInt32.toNat_mod]; exact Nat.mod_lt _ (by decide)
    cases sponsored <;> simp [UInt8.toNat_add, UInt32.toNat_toUInt8] <;> omega

end LoRaMesher.Liveness
