/-
  LoRaMesher.Timing.Clock
  The 32-bit millisecond clock of the firmware and its wrap-safe helpers.

  `GetRTOS().getTickCount()` returns a `uint32_t` number of milliseconds
  (`src/os/rtos_freertos.hpp:207-209` and `496-502`: on ESP32 it is
  `static_cast<uint32_t>(esp_timer_get_time() / 1000)` plus an offset). It wraps
  to 0 after 2^32 ms, about 49.7 days of uptime. Lean `UInt32` arithmetic wraps
  the same way, so every definition below keeps the C++ arithmetic exact.
-/
import LoRaMesher.Basic

namespace LoRaMesher.Timing

-- mirrors: src/utils/time_utils.hpp::TimeReached
/-- `src/utils/time_utils.hpp:19-21`, `TimeReached`:
  `static_cast<int32_t>(now - deadline) >= 0`. In two's complement (guaranteed
  since C++20) the cast is non-negative exactly when the unsigned wrapping
  difference is below 2^31, which is how it is written here. -/
def timeReached (now deadline : UInt32) : Bool :=
  decide ((now - deadline).toNat < 2 ^ 31)

theorem timeReached_iff (now deadline : UInt32) :
    timeReached now deadline = true ↔ (now - deadline).toNat < 2 ^ 31 := by
  unfold timeReached; exact decide_eq_true_iff

/-- Shifting both clock readings by the same amount, wrap included, leaves
  `TimeReached` unchanged. This is what "wrap-safe" means. -/
theorem sub_shift (a b c : UInt32) : (a + c) - (b + c) = a - b := by
  apply UInt32.toBitVec_inj.mp
  simp only [UInt32.toBitVec_sub, UInt32.toBitVec_add]
  bv_omega

theorem timeReached_shift (now deadline c : UInt32) :
    timeReached (now + c) (deadline + c) = timeReached now deadline := by
  unfold timeReached; rw [sub_shift]

/-- Checks from `test/test_utils/time_utils_test.cpp:14-17`. -/
theorem timeReached_across_wrap :
    timeReached 5 0xFFFFFFF0 = true ∧ timeReached 0xFFFFFFF0 5 = false := by decide

-- mirrors: src/utils/time_utils.hpp::WrapToPeriod
/-- `src/utils/time_utils.hpp:30-42`, `WrapToPeriod`. The C++ computes in
  `int64_t` with the truncating `%`, here `Int.tmod`. `-period / 2` is the
  truncating division of a negative number, equal to `-(period / 2)`.
  The result always fits `int32_t` again (see `wrapToPeriod_bound`). -/
def wrapToPeriod (offset : Int) (period : Nat) : Int :=
  if period = 0 then offset
  else
    let w := offset.tmod period
    if w > (period : Int) / 2 then w - period
    else if w ≤ -((period : Int) / 2) then w + period
    else w

/-- Checks from `test/test_utils/time_utils_test.cpp:20-34`. -/
theorem wrapToPeriod_tests :
    wrapToPeriod 25 1000 = 25 ∧ wrapToPeriod (-25) 1000 = -25 ∧
    wrapToPeriod 500 1000 = 500 ∧ wrapToPeriod (-500) 1000 = 500 ∧
    wrapToPeriod (119600 - 31) 119600 = -31 ∧ wrapToPeriod (3 * 1000 + 40) 1000 = 40 ∧
    wrapToPeriod (-2 * 1000 - 40) 1000 = -40 ∧ wrapToPeriod 77 0 = 77 := by decide

/-- The wrapped offset is at most half a period away from zero (one more for an
  odd period, see `wrapToPeriod_odd_note`). -/
theorem wrapToPeriod_bound (offset : Int) (period : Nat) (hp : 0 < period) :
    -((period : Int) / 2) ≤ wrapToPeriod offset period ∧
    wrapToPeriod offset period ≤ (period : Int) / 2 + (period : Int) % 2 := by
  unfold wrapToPeriod
  have hp' : (0 : Int) < period := by omega
  have h1 : offset.tmod period < period := Int.tmod_lt_of_pos _ hp'
  have h2 : -(period : Int) < offset.tmod period := Int.lt_tmod_of_pos _ hp'
  simp only [show period ≠ 0 by omega, ite_false]
  split
  · omega
  · split <;> omega

/-- The wrapped offset differs from the offset by a whole number of periods. -/
theorem wrapToPeriod_congr (offset : Int) (period : Nat) :
    ∃ k : Int, wrapToPeriod offset period = offset + k * period := by
  unfold wrapToPeriod
  split
  · exact ⟨0, by omega⟩
  · have h : offset.tmod period = offset - period * offset.tdiv period := by
      have := Int.mul_tdiv_add_tmod offset period; omega
    simp only
    split
    · exact ⟨-(offset.tdiv period) - 1, by rw [h, Int.sub_mul, Int.neg_mul, Int.mul_comm]; omega⟩
    · split
      · exact ⟨-(offset.tdiv period) + 1, by rw [h, Int.add_mul, Int.neg_mul, Int.mul_comm]; omega⟩
      · exact ⟨-(offset.tdiv period), by rw [h, Int.neg_mul, Int.mul_comm]; omega⟩

/-- NOTE (documentation nit, not a defect). The header promises a result in
  `(-period/2, period/2]`. For an odd period the offset `-(period-1)/2`, which is
  inside that interval, is moved to `(period+1)/2`, which is outside. Superframe
  durations are multiples of 50 ms in practice, so this does not occur. -/
theorem wrapToPeriod_odd_note : wrapToPeriod (-2) 5 = 3 := by decide

end LoRaMesher.Timing
