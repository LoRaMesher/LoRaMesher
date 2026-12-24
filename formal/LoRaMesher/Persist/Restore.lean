/-
  LoRaMesher.Persist.Restore
  Arithmetic of the two restore paths: the deep sleep resume (clock, sleep
  length, superframe phase) and the warm restart (sequence numbers).

  C++ mirrored: `LoRaMeshProtocol::ResumeAfterDeepSleep`
  (`src/protocols/lora_mesh_protocol.cpp:872-915`),
  `SleepClockCalibration::ToRealMs`, `ClockRate`, `RoundedDivide`
  (`src/types/power/sleep_clock_calibration.hpp:72-74, 118-124`),
  `SuperframeService::ResumeAt`
  (`src/protocols/lora_mesh/services/superframe_service.cpp:119-150`),
  `utils::TimeReached` (`src/utils/time_utils.hpp:19-21`),
  `NetworkService::ApplySnapshot` (`network_service.cpp:752-799`),
  `MessageCache::NextSeq`, `RestoreLastSeq` (`message_cache.hpp:34-49`).
-/
import LoRaMesher.Persist.ResumeFacts

namespace LoRaMesher.Persist

/-! ## Sleep clock correction -/

-- mirrors: src/types/power/sleep_clock_calibration.hpp::SleepClockCalibration::ClockRate
/-- `ClockRate()`: `uint64_t(int64_t(1000000) + ppm_)`. `bits` are the bits of
the `int32_t`. For a negative value the 64-bit sum is `1000000 + bits - 2^32`. -/
def clockRate (bits : UInt32) : UInt64 :=
  if bits ≤ 0x7FFFFFFF then 1000000 + bits.toUInt64 else 1000000 + bits.toUInt64 - 4294967296

-- mirrors: src/types/power/sleep_clock_calibration.hpp::SleepClockCalibration::RoundedDivide
/-- `RoundedDivide`: `(numerator + denominator / 2) / denominator` in 64 bits. -/
def roundedDivide (n d : UInt64) : UInt64 := (n + d / 2) / d

-- mirrors: src/types/power/sleep_clock_calibration.hpp::SleepClockCalibration::ToRealMs
/-- `ToRealMs`: `RoundedDivide(clock_ms * 1000000, ClockRate())`. -/
def toRealMs (bits : UInt32) (clockMs : UInt64) : UInt64 :=
  roundedDivide (clockMs * 1000000) (clockRate bits)

/-- For an error inside the accepted range the clock rate lies between
950000 and 1050000, so the division never divides by zero. -/
theorem clockRate_range (bits : UInt32) (h : ppmOk bits = true) :
    950000 ≤ (clockRate bits).toNat ∧ (clockRate bits).toNat ≤ 1050000 := by
  simp only [ppmOk, Bool.or_eq_true, decide_eq_true_eq, UInt32.le_iff_toNat_le] at h
  have hb := bits.toNat_lt
  have k1 : (0xFFFF3CB0 : UInt32).toNat = 4294917296 := rfl
  have k2 : (0x7FFFFFFF : UInt32).toNat = 2147483647 := rfl
  have k3 : (50000 : UInt32).toNat = 50000 := rfl
  rw [k1, k3] at h
  unfold clockRate
  split
  · rename_i hle
    rw [UInt32.le_iff_toNat_le, k2] at hle
    have e : (1000000 + bits.toUInt64).toNat = 1000000 + bits.toNat := by
      rw [UInt64.toNat_add]; simp only [UInt32.toNat_toUInt64]
      show (1000000 + bits.toNat) % 2 ^ 64 = _
      omega
    rw [e]
    omega
  · rename_i hle
    rw [UInt32.le_iff_toNat_le, k2] at hle
    have e : (1000000 + bits.toUInt64 - 4294967296).toNat = 1000000 + bits.toNat - 4294967296 := by
      rw [UInt64.toNat_sub, UInt64.toNat_add]; simp only [UInt32.toNat_toUInt64]
      show (2 ^ 64 - 4294967296 + (1000000 + bits.toNat) % 2 ^ 64) % 2 ^ 64 = _
      omega
    rw [e]
    omega

/-- No wraparound in `ToRealMs` for any sleep below `2^44` ms (557 years):
the 64-bit result is the mathematical rounded quotient. -/
theorem toRealMs_exact (bits : UInt32) (clockMs : UInt64) (h : ppmOk bits = true)
    (hc : clockMs.toNat < 2 ^ 44) :
    (toRealMs bits clockMs).toNat =
      (clockMs.toNat * 1000000 + (clockRate bits).toNat / 2) / (clockRate bits).toNat := by
  obtain ⟨h1, h2⟩ := clockRate_range bits h
  unfold toRealMs roundedDivide
  rw [UInt64.toNat_div, UInt64.toNat_add, UInt64.toNat_mul, UInt64.toNat_div]
  have e1 : (1000000 : UInt64).toNat = 1000000 := rfl
  have e2 : (2 : UInt64).toNat = 2 := rfl
  rw [e1, e2]
  clear e1 e2
  generalize (clockRate bits).toNat = r at *
  generalize clockMs.toNat = c at *
  have hc' : c < 17592186044416 := hc
  have b : c * 1000000 % 18446744073709551616 = c * 1000000 := by omega
  have hr2 : r / 2 ≤ 525000 := by omega
  have hcm : c * 1000000 ≤ 17592186044416000000 := by omega
  have d : (c * 1000000 + r / 2) % 18446744073709551616 = c * 1000000 + r / 2 :=
    Nat.mod_eq_of_lt (by omega)
  show (c * 1000000 % 18446744073709551616 + r / 2) % 18446744073709551616 / r = _
  rw [b, d]

/-- An uncalibrated clock (`ppm = 0`) leaves the time as counted. -/
theorem toRealMs_zero_ppm (clockMs : UInt64) (hc : clockMs.toNat < 2 ^ 44) :
    toRealMs 0 clockMs = clockMs := by
  apply UInt64.toNat_inj.mp
  rw [toRealMs_exact 0 clockMs (by decide) hc]
  have : (clockRate 0).toNat = 1000000 := by decide +kernel
  rw [this]
  omega

/-! ## Resume decision -/

-- mirrors: src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::ResumeAfterDeepSleep
/-- `ResumeAfterDeepSleep` up to `ContinueTickCountFrom`
(`lora_mesh_protocol.cpp:874-896`). Returns the protocol clock the node
continues from and the corrected sleep length, or `none` when it does not
resume. `deepPpm` is the learned deep-sleep clock error of the snapshot. -/
def resumeClock (t : Timing) (deepPpm : UInt32) (nowUs : UInt64) : Option (UInt32 × UInt64) :=
  if nowUs < t.persistentUs then none else
  let slept := toRealMs deepPpm ((nowUs - t.persistentUs) / 1000)
  let planned : UInt64 := (t.wakeDeadline - t.tickAtSave).toUInt64
  let superframe : UInt64 := t.totalSlots.toUInt64 * t.slotDurationMs.toUInt64
  if slept > planned + superframe then none
  else some (t.tickAtSave + slept.toUInt32, slept)

/-- A persistent clock that restarted (reads less than at save time) never
resumes. -/
theorem resumeClock_clock_restarted (t : Timing) (ppm : UInt32) (nowUs : UInt64)
    (h : nowUs < t.persistentUs) : resumeClock t ppm nowUs = none := by
  simp [resumeClock, h]

/-- The sleep length is compared in 64 bits, so a sleep longer than the 32-bit
millisecond clock (49.7 days) cannot alias to a short one: whenever the node
resumes, the corrected sleep is at most the planned sleep plus one superframe. -/
theorem resumeClock_bound (t : Timing) (ppm : UInt32) (nowUs : UInt64) (tick : UInt32)
    (slept : UInt64) (h : resumeClock t ppm nowUs = some (tick, slept)) :
    slept.toNat ≤ (t.wakeDeadline - t.tickAtSave).toNat +
      t.totalSlots.toNat * t.slotDurationMs.toNat := by
  unfold resumeClock at h
  split at h
  · cases h
  · simp only at h
    split at h
    · cases h
    · rename_i hgt
      injection h with h; injection h with h1 h2
      subst h2
      rw [UInt64.not_lt, UInt64.le_iff_toNat_le] at hgt
      have a := t.totalSlots.toNat_lt
      have b := t.slotDurationMs.toNat_lt
      have c := (t.wakeDeadline - t.tickAtSave).toNat_lt
      have hm : t.totalSlots.toNat * t.slotDurationMs.toNat < 2 ^ 16 * 2 ^ 32 :=
        Nat.mul_lt_mul'' a b
      rw [UInt64.toNat_add, UInt64.toNat_mul] at hgt
      simp only [UInt32.toNat_toUInt64, UInt16.toNat_toUInt64] at hgt
      omega

/-- The clock continues exactly: when the planned sleep plus one superframe is
below `2^32` ms, the cast `static_cast<uint32_t>(slept_ms)` loses nothing, so
the new clock is the saved clock plus the time slept (modulo `2^32`, as the
clock itself). -/
theorem resumeClock_tick_exact (t : Timing) (ppm : UInt32) (nowUs : UInt64) (tick : UInt32)
    (slept : UInt64) (h : resumeClock t ppm nowUs = some (tick, slept)) :
    tick.toNat = (t.tickAtSave.toNat + slept.toNat) % 2 ^ 32 := by
  unfold resumeClock at h
  split at h
  · cases h
  · simp only at h
    split at h
    · cases h
    · injection h with h; injection h with h1 h2
      subst h2; subst h1
      rw [UInt32.toNat_add, UInt64.toNat_toUInt32]
      omega

/-! ## Superframe phase -/

/-- `utils::TimeReached`: `static_cast<int32_t>(now - deadline) >= 0`. -/
def timeReached (now deadline : UInt32) : Bool := decide ((now - deadline).toNat < 2 ^ 31)

/-- What `ResumeAt` sets. -/
structure SuperframeState where
  start : UInt32
  completed : UInt32
  lastSlot : UInt16
deriving DecidableEq, Repr

-- mirrors: src/protocols/lora_mesh/services/superframe_service.cpp::SuperframeService::ResumeAt
/-- `SuperframeService::ResumeAt` (`superframe_service.cpp:119-150`), without
the `is_running_` test. All arithmetic is 32-bit, as in the C++
(`total_slots * slot_duration_ms` promotes the 16-bit count to 32 bits). -/
def resumeAt (now lastStart : UInt32) (totalSlots : UInt16) (slotMs completed : UInt32) :
    Option SuperframeState :=
  if totalSlots == 0 || slotMs == 0 || !timeReached now lastStart then none else
  let superframe : UInt32 := totalSlots.toUInt32 * slotMs
  let elapsed : UInt32 := (now - lastStart) / superframe
  let start : UInt32 := lastStart + elapsed * superframe
  some ⟨start, completed + elapsed, ((now - start) / slotMs).toUInt16⟩

/-- After `ResumeAt`, with a superframe that fits 32 bits (which the content
rules guarantee, `valid_superframe`): the new start is the saved start moved
by whole superframes, the present lies inside the superframe that starts
there, and the slot index is the slot the present falls in. This holds for
any time slept below `2^31` ms, whole number of superframes or not. -/
theorem resumeAt_phase (now lastStart : UInt32) (totalSlots : UInt16) (slotMs completed : UInt32)
    (st : SuperframeState)
    (hfit : totalSlots.toNat * slotMs.toNat < 2 ^ 32)
    (h : resumeAt now lastStart totalSlots slotMs completed = some st) :
    (st.start - lastStart).toNat =
      ((now - lastStart).toNat / (totalSlots.toNat * slotMs.toNat)) *
        (totalSlots.toNat * slotMs.toNat) ∧
    (now - st.start).toNat = (now - lastStart).toNat % (totalSlots.toNat * slotMs.toNat) ∧
    (now - st.start).toNat < totalSlots.toNat * slotMs.toNat ∧
    st.lastSlot.toNat =
      ((now - lastStart).toNat % (totalSlots.toNat * slotMs.toNat)) / slotMs.toNat ∧
    st.lastSlot.toNat < totalSlots.toNat := by
  unfold resumeAt at h
  split at h
  · cases h
  · rename_i hc
    simp only [Bool.or_eq_true, beq_iff_eq, not_or] at hc
    obtain ⟨⟨hts, hsm⟩, _⟩ := hc
    injection h with h; subst h
    have hts' : totalSlots.toNat ≠ 0 := fun e => hts (UInt16.toNat_inj.mp e)
    have hsm' : slotMs.toNat ≠ 0 := fun e => hsm (UInt32.toNat_inj.mp e)
    have hsfpos : 0 < totalSlots.toNat * slotMs.toNat :=
      Nat.mul_pos (Nat.pos_of_ne_zero hts') (Nat.pos_of_ne_zero hsm')
    have esf : (totalSlots.toUInt32 * slotMs).toNat = totalSlots.toNat * slotMs.toNat := by
      rw [UInt32.toNat_mul, UInt16.toNat_toUInt32]; omega
    have hd := (now - lastStart).toNat_lt
    have hdnat : (now - lastStart).toNat = (2 ^ 32 - lastStart.toNat + now.toNat) % 2 ^ 32 := by
      rw [UInt32.toNat_sub]
    have ht := totalSlots.toNat_lt
    have hn := now.toNat_lt
    have hl := lastStart.toNat_lt
    have eel : ((now - lastStart) / (totalSlots.toUInt32 * slotMs)).toNat =
        (now - lastStart).toNat / (totalSlots.toNat * slotMs.toNat) := by
      rw [UInt32.toNat_div, esf]
    generalize hsfd : totalSlots.toNat * slotMs.toNat = sf at *
    generalize hdd : (now - lastStart).toNat = d at *
    have hle : d / sf * sf ≤ d := Nat.div_mul_le_self d sf
    have eprod : ((now - lastStart) / (totalSlots.toUInt32 * slotMs) *
        (totalSlots.toUInt32 * slotMs)).toNat = d / sf * sf := by
      rw [UInt32.toNat_mul, eel, esf]; omega
    have hmod : d - d / sf * sf = d % sf := by
      have := Nat.div_add_mod d sf
      rw [Nat.mul_comm] at this; omega
    have hmodlt : d % sf < sf := Nat.mod_lt d hsfpos
    have e1 : (lastStart + (now - lastStart) / (totalSlots.toUInt32 * slotMs) *
        (totalSlots.toUInt32 * slotMs) - lastStart).toNat = d / sf * sf := by
      rw [UInt32.toNat_sub, UInt32.toNat_add, eprod]; omega
    have e2 : (now - (lastStart + (now - lastStart) / (totalSlots.toUInt32 * slotMs) *
        (totalSlots.toUInt32 * slotMs))).toNat = d % sf := by
      rw [UInt32.toNat_sub, UInt32.toNat_add, eprod]; omega
    have hslot : d % sf / slotMs.toNat < totalSlots.toNat := by
      apply Nat.div_lt_of_lt_mul
      rw [Nat.mul_comm, hsfd]; exact hmodlt
    refine ⟨e1, e2, by rw [e2]; exact hmodlt, ?_, ?_⟩
    · simp only [UInt32.toNat_toUInt16, UInt32.toNat_div, e2]
      exact Nat.mod_eq_of_lt (by omega)
    · simp only [UInt32.toNat_toUInt16, UInt32.toNat_div, e2]
      rw [Nat.mod_eq_of_lt (by omega)]; exact hslot

/-- `ResumeAt` accepts whenever the present is at most `2^31 - 1` ms after the
saved superframe start. -/
theorem resumeAt_accepts (now lastStart : UInt32) (totalSlots : UInt16) (slotMs completed : UInt32)
    (hts : totalSlots ≠ 0) (hsm : slotMs ≠ 0) (hd : (now - lastStart).toNat < 2 ^ 31) :
    (resumeAt now lastStart totalSlots slotMs completed).isSome = true := by
  unfold resumeAt
  simp [hts, hsm, timeReached, hd]

/-! ## Sequence numbers -/

-- mirrors: src/protocols/lora_mesh/services/message_cache.hpp::MessageCache::RestoreLastSeq
-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ApplySnapshot (sequence part only)
/-- `ApplySnapshot`, warm restart: `RestoreLastSeq(uint8_t(last_sequence + kCapacity))`,
`kCapacity = 32` (`network_service.cpp:758-761`). -/
def warmRestartSeq (snapshotLast : UInt8) : UInt8 := snapshotLast + 32

/-- The `j`-th sequence number sent after a warm restart (`NextSeq` returns
the stored value plus one). -/
def warmSeqAfter (snapshotLast : UInt8) (j : Nat) : UInt8 :=
  warmRestartSeq snapshotLast + 1 + UInt8.ofNat j

/-- Warm restart: say the node used `k ≤ 32` more numbers between `SaveState()`
and the reset. A neighbour's duplicate cache holds 32 entries, so of this node
it can hold at most the last 32 numbers used: `last + k - i` for `i < 32`. The
first 192 numbers sent after the restart are all different from those, so none
of them is dropped as a duplicate. -/
theorem warm_restart_seq_fresh (last : UInt8) (k i j : Nat) (hk : k ≤ 32) (hi : i < 32)
    (hj : j < 192) :
    warmSeqAfter last j ≠ last + UInt8.ofNat k - UInt8.ofNat i := by
  intro h
  have := congrArg UInt8.toNat h
  simp only [warmSeqAfter, warmRestartSeq, UInt8.toNat_add, UInt8.toNat_sub,
    UInt8.toNat_ofNat'] at this
  have hl := last.toNat_lt
  have e32 : (32 : UInt8).toNat = 32 := rfl
  have e1 : (1 : UInt8).toNat = 1 := rfl
  rw [e32, e1] at this
  omega

/-- The margin is exactly 32: a node that sends 33 messages after `SaveState()`
and before the reset reuses a number a neighbour may still cache. The
specification asks to call `SaveState()` right before the reset, so this is a
hypothesis, not a defect. -/
theorem warm_restart_seq_margin :
    ∃ last : UInt8, warmSeqAfter last 0 = last + UInt8.ofNat 33 - UInt8.ofNat 0 := ⟨0, by decide⟩

end LoRaMesher.Persist
