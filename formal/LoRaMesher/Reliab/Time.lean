/-
  LoRaMesher.Reliab.Time
  Wrap-safe deadline test on the 32-bit millisecond clock, as used by every
  retransmission timer and group window.
-/
import LoRaMesher.Basic

namespace LoRaMesher.Reliab

/-- Two's-complement reading of a 32-bit value, `static_cast<int32_t>(x)`. -/
def toS32 (x : UInt32) : Int :=
  if x.toNat < 2 ^ 31 then (x.toNat : Int) else (x.toNat : Int) - 2 ^ 32

/-- `utils::TimeReached` (src/utils/time_utils.hpp:26-28):
    `static_cast<int32_t>(now - deadline) >= 0`. -/
def timeReached (now deadline : UInt32) : Bool :=
  decide (0 ≤ toS32 (now - deadline))

theorem timeReached_iff (now deadline : UInt32) :
    timeReached now deadline = true ↔ (now - deadline).toNat < 2 ^ 31 := by
  have := (now - deadline).toNat_lt
  unfold timeReached toS32
  split
  · simp; omega
  · simp; omega

/-- A deadline `now + delay` set with `delay < 2^31` is reached exactly when
    `delay` milliseconds have elapsed, for every elapsed time below 2^31 ms
    (24.8 days), whatever the clock value, including across the wrap of the
    32-bit clock (ReliableDelivery::Attempt, reliable_delivery.cpp:117 and 133,
    ReliableMessaging::SendGroupReliable, reliable_messaging.cpp:573). -/
theorem deadline_reached_iff_elapsed (now delay e : UInt32)
    (hd : delay.toNat < 2 ^ 31) (he : e.toNat < 2 ^ 31) :
    timeReached (now + e) (now + delay) = true ↔ delay.toNat ≤ e.toNat := by
  rw [timeReached_iff]
  simp only [UInt32.toNat_sub, UInt32.toNat_add]
  have := now.toNat_lt
  omega

/-- A deadline is not reached before it was set (elapsed 0, delay 1..2^31-1). -/
theorem deadline_not_reached_at_once (now delay : UInt32)
    (h0 : 0 < delay.toNat) (hd : delay.toNat < 2 ^ 31) :
    timeReached now (now + delay) = false := by
  have h := deadline_reached_iff_elapsed now delay 0 hd (by decide)
  simp only [UInt32.add_zero] at h
  cases hr : timeReached now (now + delay) with
  | false => rfl
  | true => have := h.mp hr; simp at this; omega

/-- DEFECT (fragile assumption). A delay above 2^31 ms is reached at the very
    moment it is set. `SendReliable(dest, data, retries, timeout_override_ms)`
    and `SendGroupReliable(group, data, retries, window_ms)` copy the caller's
    value unchanged into the deadline (reliable_messaging.cpp:483 and 573), so
    a caller that passes `UINT32_MAX` to mean "wait as long as it takes" gets
    every retry fired on consecutive timer ticks, or the group window closed at
    the first tick. -/
theorem defect_huge_delay_reached_at_once (now delay : UInt32)
    (h : 2 ^ 31 < delay.toNat) : timeReached now (now + delay) = true := by
  rw [timeReached_iff]
  simp only [UInt32.toNat_sub, UInt32.toNat_add]
  have := now.toNat_lt
  have := delay.toNat_lt
  omega

/-- Fixed variant: the caller's delay is clamped to 2^31 - 1 ms. -/
def clampDelay (delay : UInt32) : UInt32 :=
  if delay < 0x80000000 then delay else 0x7FFFFFFF

/-- With the clamp, no positive delay is reached at once. -/
theorem fixed_huge_delay_not_reached_at_once (now delay : UInt32)
    (h0 : 0 < delay.toNat) :
    timeReached now (now + clampDelay delay) = false := by
  apply deadline_not_reached_at_once
  · unfold clampDelay; split
    · exact h0
    · decide
  · unfold clampDelay; split
    · rename_i h; exact UInt32.lt_iff_toNat_lt.mp h
    · decide

end LoRaMesher.Reliab
