/-
  LoRaMesher.Reliab.Rtt
  Round-trip estimator and retransmission timeout (RFC 6298 style), with the
  exact 32/64-bit arithmetic of the firmware.
-/
import LoRaMesher.Reliab.Time

namespace LoRaMesher.Reliab

/-- `types::protocols::lora_mesh::PathRtt`. -/
structure PathRtt where
  srtt : UInt32 := 0
  rttvar : UInt32 := 0
  deriving DecidableEq, Repr

-- mirrors: src/protocols/reliability/rtt_estimator.hpp::HasRttSample
/-- `HasRttSample` (src/protocols/reliability/rtt_estimator.hpp:23-25). -/
def hasRttSample (rtt : PathRtt) : Bool := rtt.srtt != 0

/-- `std::max<uint32_t>(x, 1)`. -/
def atLeast1 (x : UInt32) : UInt32 := if x < 1 then 1 else x

theorem atLeast1_ne (x : UInt32) : (atLeast1 x != 0) = true := by
  unfold atLeast1
  split
  · decide
  · rename_i h
    rw [UInt32.lt_iff_toNat_lt] at h
    simp only [bne_iff_ne, ne_eq, ← UInt32.toNat_inj]
    simp at h ⊢; omega

theorem atLeast1_eq (x : UInt32) (h : 1 ≤ x.toNat) : atLeast1 x = x := by
  unfold atLeast1
  split
  · rename_i h'; rw [UInt32.lt_iff_toNat_lt] at h'; simp at h'; omega
  · rfl

-- mirrors: src/protocols/reliability/rtt_estimator.hpp::AddRttSample
/-- `AddRttSample` (rtt_estimator.hpp:36-51). The products are taken in
    64 bits (`3ull * ...`, `7ull * ...`) and cast back to 32 bits. -/
def addRttSample (rtt : PathRtt) (sample : UInt32) : PathRtt :=
  if !hasRttSample rtt then
    { srtt := atLeast1 sample, rttvar := atLeast1 sample / 2 }
  else
    let r := atLeast1 sample
    let deviation : UInt32 := if rtt.srtt > r then rtt.srtt - r else r - rtt.srtt
    { srtt := atLeast1 ((7 * rtt.srtt.toUInt64 + r.toUInt64) / 8).toUInt32,
      rttvar := ((3 * rtt.rttvar.toUInt64 + deviation.toUInt64) / 4).toUInt32 }

/-- `std::max<uint64_t>`. -/
def maxU64 (a b : UInt64) : UInt64 := if a < b then b else a
/-- `std::min<uint64_t>`. -/
def minU64 (a b : UInt64) : UInt64 := if b < a then b else a

theorem toNat_maxU64 (a b : UInt64) : (maxU64 a b).toNat = max a.toNat b.toNat := by
  unfold maxU64; split <;> rename_i h <;> rw [UInt64.lt_iff_toNat_lt] at h <;> omega
theorem toNat_minU64 (a b : UInt64) : (minU64 a b).toNat = min a.toNat b.toNat := by
  unfold minU64; split <;> rename_i h <;> rw [UInt64.lt_iff_toNat_lt] at h <;> omega

-- mirrors: src/protocols/reliability/rtt_estimator.hpp::ComputeRto
/-- `ComputeRto` (rtt_estimator.hpp:62-71). -/
def computeRto (rtt : PathRtt) (fallback floor max : UInt32) : UInt32 :=
  let rto : UInt64 :=
    if hasRttSample rtt then rtt.srtt.toUInt64 + 4 * rtt.rttvar.toUInt64
    else fallback.toUInt64
  (minU64 (maxU64 rto floor.toUInt64) max.toUInt64).toUInt32

/-- After any sample the estimate counts as holding a sample (SRTT is never 0). -/
theorem addRttSample_hasSample (rtt : PathRtt) (sample : UInt32) :
    hasRttSample (addRttSample rtt sample) = true := by
  unfold addRttSample
  split
  · exact atLeast1_ne _
  · exact atLeast1_ne _

/-- The 64-bit intermediate of the SRTT update fits 32 bits, so the cast back
    loses nothing, and the new SRTT lies between the old SRTT and the sample. -/
theorem addRttSample_srtt_between (rtt : PathRtt) (sample : UInt32)
    (hs : hasRttSample rtt = true) (h1 : 1 ≤ sample.toNat) :
    min rtt.srtt.toNat sample.toNat ≤ (addRttSample rtt sample).srtt.toNat ∧
    (addRttSample rtt sample).srtt.toNat ≤ max rtt.srtt.toNat sample.toNat := by
  have hs' : rtt.srtt.toNat ≠ 0 := by
    simpa [hasRttSample, ← UInt32.toNat_inj] using hs
  have := rtt.srtt.toNat_lt
  have := sample.toNat_lt
  have hv : ((7 * rtt.srtt.toUInt64 + sample.toUInt64) / 8).toUInt32.toNat
      = (7 * rtt.srtt.toNat + sample.toNat) / 8 := by
    simp only [UInt64.toNat_toUInt32, UInt64.toNat_div, UInt64.toNat_add, UInt64.toNat_mul,
      UInt32.toNat_toUInt64]
    simp
    omega
  unfold addRttSample
  simp only [hs, Bool.not_true, Bool.false_eq_true, ↓reduceIte, atLeast1_eq sample h1]
  rw [atLeast1_eq _ (by rw [hv]; omega), hv]
  omega

/-- The 64-bit intermediate of the RTTVAR update fits 32 bits before the cast. -/
theorem addRttSample_rttvar_fits (rttvar deviation : UInt32) :
    ((3 * rttvar.toUInt64 + deviation.toUInt64) / 4).toUInt32.toNat
      = (3 * rttvar.toNat + deviation.toNat) / 4 := by
  have := rttvar.toNat_lt
  have := deviation.toNat_lt
  simp only [UInt64.toNat_toUInt32, UInt64.toNat_div, UInt64.toNat_add, UInt64.toNat_mul,
    UInt32.toNat_toUInt64]
  simp
  omega

/-- The timeout never exceeds the upper bound. -/
theorem computeRto_le_max (rtt : PathRtt) (fallback floor max : UInt32) :
    (computeRto rtt fallback floor max).toNat ≤ max.toNat := by
  have := max.toNat_lt
  unfold computeRto
  simp only [UInt64.toNat_toUInt32, toNat_minU64, toNat_maxU64, UInt32.toNat_toUInt64]
  omega

/-- With `floor <= max` the timeout lies inside `[floor, max]`. The caller
    always passes `floor = 500` and `max = MaxReliableTimeout() >= 500`
    (reliable_messaging.cpp:326-327 and 310-319). -/
theorem computeRto_in_bounds (rtt : PathRtt) (fallback floor max : UInt32)
    (h : floor.toNat ≤ max.toNat) :
    floor.toNat ≤ (computeRto rtt fallback floor max).toNat ∧
    (computeRto rtt fallback floor max).toNat ≤ max.toNat := by
  refine ⟨?_, computeRto_le_max rtt fallback floor max⟩
  have := max.toNat_lt
  have := floor.toNat_lt
  unfold computeRto
  simp only [UInt64.toNat_toUInt32, toNat_minU64, toNat_maxU64, UInt32.toNat_toUInt64]
  omega

-- mirrors: src/protocols/lora_mesh/services/reliable_messaging.cpp::ReliableMessaging::MaxReliableTimeout
/-- `ReliableMessaging::MaxReliableTimeout` (reliable_messaging.cpp:310-319),
    with `kMaxTimeoutSuperframesPerHop = 4`, `kTimeoutFloorMs = 500` and
    `SuperframeOrDefault()` already applied to `superframe`. -/
def maxReliableTimeout (maxHops : UInt8) (superframe : UInt32) : UInt32 :=
  let hops : UInt32 := if maxHops.toUInt32 == 0 then 1 else maxHops.toUInt32
  let maxMs : UInt64 := hops.toUInt64 * 4 * superframe.toUInt64
  (minU64 (maxU64 maxMs 500) 0xFFFFFFFF).toUInt32

/-- The upper bound is never below the 500 ms floor, so `computeRto_in_bounds`
    applies to every adaptive timeout. -/
theorem maxReliableTimeout_ge_floor (maxHops : UInt8) (superframe : UInt32) :
    500 ≤ (maxReliableTimeout maxHops superframe).toNat := by
  unfold maxReliableTimeout
  simp only [UInt64.toNat_toUInt32, toNat_minU64, toNat_maxU64]
  simp
  omega

-- mirrors: src/protocols/reliability/reliable_delivery.cpp::ReliableDelivery::Attempt
/-- Exponential backoff of `ReliableDelivery::Attempt`
    (reliable_delivery.cpp:123-129). `maxTimeout = 0` means unbounded. -/
def backoff (current maxTimeout : UInt32) : UInt32 :=
  let doubled : UInt64 := current.toUInt64 * 2
  let doubled := if maxTimeout != 0 then minU64 doubled maxTimeout.toUInt64 else doubled
  doubled.toUInt32

/-- With a bound the backed-off timeout stays at or below it. The firmware
    always sets one together with backoff (reliable_messaging.cpp:486-487). -/
theorem backoff_le_max (current maxTimeout : UInt32) (h : maxTimeout ≠ 0) :
    (backoff current maxTimeout).toNat ≤ maxTimeout.toNat := by
  have := maxTimeout.toNat_lt
  unfold backoff
  simp only [bne_iff_ne, ne_eq, h, not_false_eq_true, ↓reduceIte, UInt64.toNat_toUInt32,
    toNat_minU64, UInt32.toNat_toUInt64]
  omega

/-- With a bound the backed-off timeout never shrinks below the smaller of the
    bound and the current timeout: no truncation to a small value. -/
theorem backoff_ge (current maxTimeout : UInt32) (h : maxTimeout ≠ 0) :
    min current.toNat maxTimeout.toNat ≤ (backoff current maxTimeout).toNat := by
  have := maxTimeout.toNat_lt
  have := current.toNat_lt
  unfold backoff
  simp only [bne_iff_ne, ne_eq, h, not_false_eq_true, ↓reduceIte, UInt64.toNat_toUInt32,
    toNat_minU64, UInt32.toNat_toUInt64, UInt64.toNat_mul]
  simp
  omega

/-- Fragile assumption, not reachable through the firmware API: the standalone
    state machine documents `max_timeout_ms = 0` as "unbounded", yet the
    doubled value is cast back to 32 bits, so the timeout wraps (here to 0). -/
theorem unbounded_backoff_wraps : backoff 0x80000000 0 = 0 := by decide

end LoRaMesher.Reliab
