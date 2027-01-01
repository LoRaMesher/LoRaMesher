/-
  LoRaMesher.Timing.Drift
  How far two neighbours' schedules may be apart before a frame is lost or two
  frames overlap, and what crystal drift that allows.

  Geometry on a common time axis, in milliseconds (`Int`). `a`, `b`, `c` are the
  instants at which nodes A, B, C believe the same slot starts. A owns the slot
  and transmits, B listens, C owns the next slot.
  From `TrySendGuardedMessage` and `FitsInSlot` (see `Guard.lean`): A starts
  its frame at `a + t + guard` with `t ≥ 0`, and `t + guard + toa + 20 ≤ slot`.
  B listens from `b` to `b + slot`. C starts its own frame at
  `c + slot + t' + guard` with `t' ≥ 0`.
-/
import LoRaMesher.Timing.Guard

namespace LoRaMesher.Timing

/-- B receives A's whole frame when A is at most `guard` early and at most 20
  ms (`kRxProcessingMarginMs`) late with respect to B. -/
theorem rx_window_covers_tx (a b t guard toa slot : Int)
    (ht : 0 ≤ t) (hfit : t + guard + toa + 20 ≤ slot)
    (hearly : b - a ≤ guard) (hlate : a - b ≤ 20) :
    b ≤ a + t + guard ∧ a + t + guard + toa ≤ b + slot := by omega

/-- A's frame ends before C's frame starts when A is at most `guard + 20` ms
  late with respect to C. -/
theorem no_tx_overlap (a c t t' guard toa slot : Int)
    (ht' : 0 ≤ t') (hfit : t + guard + toa + 20 ≤ slot)
    (hoff : a - c ≤ guard + 20) :
    a + t + guard + toa ≤ c + slot + t' + guard := by omega

/-- Both bounds are tight: one millisecond more and a frame that exactly fills
  its budget is cut by the listener, or overlaps the next frame. -/
theorem rx_and_overlap_bounds_tight :
    -- A 21 ms late: frame ends 1 ms after B's slot
    ¬ ((21 : Int) + 30 + 50 + 100 ≤ 0 + 200) ∧
    -- A 71 ms late: frame ends 1 ms after C's frame starts (t' = 0)
    ¬ ((71 : Int) + 30 + 50 + 100 ≤ 0 + 200 + 0 + 50) := by decide

/-- Offset between two nodes, scaled by 10^6 to stay in whole numbers. Each
  node keeps a residual offset of at most `resid` ms to the network schedule
  after a beacon, and its crystal is within `ppm` parts per million for the
  `sinceSync` ms since then. -/
def offsetBoundScaled (resid ppm sinceSync : Nat) : Nat :=
  2 * resid * 1000000 + 2 * ppm * sinceSync

/-- No two frames of consecutive slots overlap as long as the offset bound
  stays within `guard + 20` ms. -/
theorem drift_no_overlap (a c t t' guard toa slot : Int) (resid ppm sinceSync : Nat)
    (ht' : 0 ≤ t') (hfit : t + guard + toa + 20 ≤ slot)
    (hoff : (a - c) * 1000000 ≤ offsetBoundScaled resid ppm sinceSync)
    (hb : (offsetBoundScaled resid ppm sinceSync : Int) ≤ (guard + 20) * 1000000) :
    a + t + guard + toa ≤ c + slot + t' + guard := by
  apply no_tx_overlap a c t t' guard toa slot ht' hfit
  omega

/-- The largest drift (ppm, each node) for which frames of consecutive slots
  cannot overlap. `resid` is the residual offset the firmware tolerates. -/
def maxPpmNoOverlap (guard resid sinceSync : Nat) : Nat :=
  ((guard + 20 - 2 * resid) * 1000000) / (2 * sinceSync)

/-- The largest drift for which a listener still hears the start of the frame
  (sender early by at most `guard`). -/
def maxPpmRxStart (guard resid sinceSync : Nat) : Nat :=
  ((guard - 2 * resid) * 1000000) / (2 * sinceSync)

theorem maxPpmNoOverlap_sound (guard resid sinceSync ppm : Nat) (hs : 0 < sinceSync)
    (hr : 2 * resid ≤ guard + 20) (hp : ppm ≤ maxPpmNoOverlap guard resid sinceSync) :
    offsetBoundScaled resid ppm sinceSync ≤ (guard + 20) * 1000000 := by
  unfold maxPpmNoOverlap at hp
  unfold offsetBoundScaled
  have h1 : ppm * (2 * sinceSync) ≤ (guard + 20 - 2 * resid) * 1000000 :=
    (Nat.le_div_iff_mul_le (by omega)).mp hp
  have h2 : 2 * ppm * sinceSync = ppm * (2 * sinceSync) := by
    rw [Nat.mul_comm 2 ppm, Nat.mul_assoc]
  have h3 : (guard + 20 - 2 * resid) * 1000000 + 2 * resid * 1000000
      = (guard + 20) * 1000000 := by
    rw [← Nat.add_mul]; congr 1; omega
  omega

/-- Numbers for the defaults. Guard 50 ms. The resync is skipped while the
  offset is below guard/2 = 25 ms (`network_service.cpp:1606-1622`), so the
  residual is up to 24 ms per node. One beacon per superframe. After 5
  superframes without a beacon the node leaves normal operation
  (`kMaxNoReceivedSyncBeacons`).
  No overlap of consecutive frames: 1375 ppm with a beacon every 8 s superframe,
  275 ppm across 5 such superframes, 55 ppm across 5 superframes of 40 s.
  Hearing the start of the frame: 125, 25 and 5 ppm for the same cases. -/
theorem drift_limits_default :
    maxPpmNoOverlap 50 24 8000 = 1375 ∧ maxPpmNoOverlap 50 24 40000 = 275 ∧
    maxPpmNoOverlap 50 24 200000 = 55 ∧
    maxPpmRxStart 50 24 8000 = 125 ∧ maxPpmRxStart 50 24 40000 = 25 ∧
    maxPpmRxStart 50 24 200000 = 5 := by decide

/-- The limit is the largest: 1376 ppm over 8 s exceeds the 70 ms allowed. -/
theorem drift_limit_tight :
    offsetBoundScaled 24 1375 8000 ≤ 70 * 1000000 ∧
    ¬ offsetBoundScaled 24 1376 8000 ≤ 70 * 1000000 := by decide

/-- FRAGILE ASSUMPTION. The resync threshold (guard/2 = 25 ms) is larger than
  the margin kept after a frame (20 ms). Two neighbours that are each inside
  the threshold, A 24 ms late and B 24 ms early, never resync, and with no
  crystal drift at all a largest frame that A's own check accepts (100 ms
  frame, slot 200 ms, attempted 30 ms into the slot) ends 28 ms after B's slot
  has ended. -/
theorem fragile_skip_threshold_exceeds_rx_margin :
    let a : Int := 24
    let b : Int := -24
    canFitInSlot 100 30 50 (minSlotDuration 100 50) = true ∧
    a.natAbs < 50 / 2 ∧ b.natAbs < 50 / 2 ∧
    (a + 30 + 50 + 100) - (b + 200) = 28 := by decide

end LoRaMesher.Timing
