/-
  LoRaMesher.Timing.Improvements
  Small theorems behind the improvement ideas of the report (section 6).
-/
import LoRaMesher.Timing.SyncDefects
import LoRaMesher.Timing.Drift

namespace LoRaMesher.Timing

/-- The sync error adds up hop by hop. A node at hop 1 sets its start to
  `S + lat1 - 1` (`sync_estimate_error`). When it forwards the beacon, a node at
  hop 2 gets `S + lat1 + lat2 - 2`. Each hop adds its reception latency minus
  1 ms. -/
theorem sync_error_accumulates (S lat1 lat2 t toa : UInt32)
    (relay : Sf) (hrelay : relay.start = S + lat1 - 1) (hs : ¬ t < relay.start) :
    estimatedStart (t + toa + lat2) (delayField relay t) toa = S + lat1 + lat2 - 2 := by
  rw [sync_estimate_error relay t toa lat2 hs, hrelay]
  grind

/-- GAIN. Subtracting a measured reception latency `comp` from the reception
  timestamp (the constant `RECEPTION_PROCESSING_DELAY_MS`, today 0, at
  `network_service.cpp:1556-1558`) removes it from the estimate. With
  `comp = lat - 1` the estimate is exactly the sender's start, at every hop. -/
theorem gain_latency_compensation (sender : Sf) (t toa lat comp : UInt32)
    (hs : ¬ t < sender.start) :
    estimatedStart (t + toa + lat - comp) (delayField sender t) toa
      = sender.start + lat - 1 - comp := by
  unfold estimatedStart delayField timeSinceStart
  simp only [hs, ↓reduceIte]
  grind

theorem gain_latency_compensation_exact (sender : Sf) (t toa lat : UInt32)
    (hs : ¬ t < sender.start) :
    estimatedStart (t + toa + lat - (lat - 1)) (delayField sender t) toa = sender.start := by
  rw [gain_latency_compensation sender t toa lat (lat - 1) hs]
  grind

/-- GAIN. The guard has to cover the worst early sender: twice the residual
  offset plus the drift since the last beacon. With the resync threshold at
  guard/2 the residuals use 48 of the 50 ms and leave 2 ms for drift. With a
  threshold of 10 ms (residual up to 9 ms) a guard of 20 ms leaves the same
  2 ms: the guard can be 30 ms shorter in every transmit slot for the same
  drift tolerance. -/
theorem gain_guard_from_resync_threshold :
    50 - 2 * 24 = 2 ∧ 20 - 2 * 9 = 2 ∧
    maxPpmRxStart 50 24 8000 = maxPpmRxStart 20 9 8000 := by decide

/-- GAIN. The automatic slot is rounded up to 50 ms and wastes up to 49 ms per
  slot. Rounded up to 10 ms it wastes at most 9 ms. -/
theorem gain_slot_rounding (maxToa guard : UInt32) (h0 : maxToa ≠ 0)
    (hno : maxToa.toNat + guard.toNat + 99 < 2 ^ 32) :
    (minSlotDuration maxToa guard).toNat - (maxToa.toNat + guard.toNat + 50) ≤ 49 := by
  have := minSlotDuration_bounds maxToa guard h0 hno
  omega

theorem gain_slot_rounding_example :
    minSlotDuration 101 50 = 250 ∧ ((101 + 50 + 50 + 9) / 10) * 10 = 210 := by decide

end LoRaMesher.Timing
