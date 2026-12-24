/-
  LoRaMesher.Timing.Airtime
  `src/utils/lora_airtime.hpp` compared with the exact Semtech time on air
  already formalised in this repository (`LoRaSpec.toaUs`, proven exact by
  `LoRaSpec.toa_exact`).

  The C++ computes in `float` (IEEE 754 binary32). It is modelled with a small
  exact software float: every operation is computed as an exact rational and
  rounded to 24 significant bits, ties to even, as IEEE 754 prescribes. All
  values here are positive and far from the overflow and subnormal ranges.
  ASSUMPTION: the compiler evaluates each `float` operation separately in
  binary32 (no fused multiply-add contraction, no extended precision).
-/
import LoRaSpec.Airtime
import LoRaMesher.Basic

namespace LoRaMesher.Timing

/-- A positive binary float: the value is `m * 2^e`. -/
structure F32 where
  m : Nat
  e : Int
  deriving Repr, DecidableEq

/-- Round the positive rational `n / d` to 24 significant bits, ties to even. -/
def F32.round (n d : Nat) : F32 :=
  -- scale so that the integer quotient has 27 or 28 bits
  let s : Int := 27 + (Nat.log2 d : Int) - (Nat.log2 n : Int)
  let num := if s ≥ 0 then n * 2 ^ s.toNat else n
  let den := if s ≥ 0 then d else d * 2 ^ (-s).toNat
  let q := num / den
  let sticky := num % den ≠ 0
  let k := Nat.log2 q + 1 - 24
  let m := q / 2 ^ k
  let r := q % 2 ^ k
  let half := 2 ^ (k - 1)
  let up := r > half ∨ (r = half ∧ (sticky ∨ m % 2 = 1))
  { m := if up then m + 1 else m, e := (k : Int) - s }

/-- The float nearest to `n * 2^e` (exact when `n < 2^24`). -/
def F32.ofScaled (n : Nat) (e : Int) : F32 :=
  if e ≥ 0 then F32.round (n * 2 ^ e.toNat) 1 else F32.round n (2 ^ (-e).toNat)

def F32.ofNat (n : Nat) : F32 := F32.ofScaled n 0

def F32.mul (a b : F32) : F32 := F32.ofScaled (a.m * b.m) (a.e + b.e)

def F32.div (a b : F32) : F32 :=
  let e := a.e - b.e
  if e ≥ 0 then F32.round (a.m * 2 ^ e.toNat) b.m else F32.round a.m (b.m * 2 ^ (-e).toNat)

def F32.add (a b : F32) : F32 :=
  let e := min a.e b.e
  F32.ofScaled (a.m * 2 ^ (a.e - e).toNat + b.m * 2 ^ (b.e - e).toNat) e

/-- `static_cast<uint32_t>(x)`: truncation. -/
def F32.trunc (a : F32) : Nat :=
  if a.e ≥ 0 then a.m * 2 ^ a.e.toNat else a.m / 2 ^ (-a.e).toNat

/-- `a >= b` on the exact values. -/
def F32.ge (a b : F32) : Bool :=
  let e := min a.e b.e
  decide (a.m * 2 ^ (a.e - e).toNat ≥ b.m * 2 ^ (b.e - e).toNat)

-- mirrors: src/utils/lora_airtime.hpp::ShouldEnableLdro
/-- `lora_airtime.hpp:18-25`, `ShouldEnableLdro`, for a positive bandwidth
  given in whole kHz: `float(1 << sf) / bandwidth_khz >= 16.0f`. -/
def shouldEnableLdro (sf bwKhz : Nat) : Bool :=
  (F32.div (F32.ofNat (2 ^ sf)) (F32.ofNat bwKhz)).ge (F32.ofNat 16)

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::CalculateTimeOnAir (called function)
-- mirrors: src/utils/lora_airtime.hpp::CalculateTimeOnAirMs
/-- `lora_airtime.hpp:43-78`, `CalculateTimeOnAirMs`, for a positive bandwidth
  given in whole kHz. The integer part (`numerator`, `denominator`, `blocks`,
  `payload_symbols`) is `int` arithmetic, here `Int`. -/
def calculateTimeOnAirMs (sf bwKhz crDenom payload preamble : Nat)
    (crc explicitHeader ldro : Bool) : Nat :=
  let bwHz := F32.mul (F32.ofNat bwKhz) (F32.ofNat 1000)
  let symMs := F32.mul (F32.div (F32.ofNat (2 ^ sf)) bwHz) (F32.ofNat 1000)
  let de : Int := if ldro then 1 else 0
  let ih : Int := if explicitHeader then 0 else 1
  let crcI : Int := if crc then 1 else 0
  let cr : Int := (crDenom : Int) - 4
  -- (float)preamble + 4.25f : 4.25 = 17 * 2^-2
  let preambleMs := F32.mul (F32.add (F32.ofNat preamble) (F32.ofScaled 17 (-2))) symMs
  let numerator : Int := 8 * (payload : Int) - 4 * sf + 28 + 16 * crcI - 20 * ih
  let denominator : Int := 4 * ((sf : Int) - 2 * de)
  let blocks : Int :=
    if numerator > 0 ∧ denominator > 0 then (numerator + denominator - 1).tdiv denominator
    else 0
  let payloadSymbols : Int := 8 + blocks * (cr + 4)
  let payloadMs := F32.mul (F32.ofNat payloadSymbols.toNat) symMs
  -- preamble_time_ms + payload_time_ms + 0.5f, then truncation
  (F32.add (F32.add preambleMs payloadMs) (F32.ofScaled 1 (-1))).trunc

/-- The same radio settings as a `LoRaSpec.LoRaParams`. -/
def specParams (sf bwKhz crDenom preamble : Nat) (crc explicitHeader ldro : Bool) :
    LoRaSpec.LoRaParams :=
  { sf := sf, bwHz := bwKhz * 1000, cr := crDenom - 4, preamble := preamble,
    explicitHeader := explicitHeader, crc := crc, ldro := ldro }

/-- The exact time on air rounded to the nearest millisecond. -/
def exactRoundedMs (sf bwKhz crDenom payload preamble : Nat)
    (crc explicitHeader ldro : Bool) : Nat :=
  (LoRaSpec.toaUs (specParams sf bwKhz crDenom preamble crc explicitHeader ldro) payload + 500)
    / 1000

def allBelow (n : Nat) (p : Nat → Bool) : Bool :=
  match n with
  | 0 => true
  | k + 1 => p k && allBelow k p

theorem allBelow_spec (n : Nat) (p : Nat → Bool) (h : allBelow n p = true) :
    ∀ i, i < n → p i = true := by
  induction n with
  | zero => intro i hi; omega
  | succ k ih =>
    intro i hi
    simp only [allBelow, Bool.and_eq_true] at h
    rcases Nat.lt_succ_iff_lt_or_eq.mp hi with h' | h'
    · exact ih h.2 i h'
    · subst h'; exact h.1

/-- One (SF, BW) pair: every coding rate 4/5 to 4/8 and every payload 0..255. -/
def checkSfBw (sf bwKhz preamble : Nat) (crc explicitHeader : Bool) : Bool :=
  let ldro := shouldEnableLdro sf bwKhz
  allBelow 4 fun c => allBelow 256 fun pl =>
    calculateTimeOnAirMs sf bwKhz (c + 5) pl preamble crc explicitHeader ldro
      == exactRoundedMs sf bwKhz (c + 5) pl preamble crc explicitHeader ldro

/-! ## Exhaustive check, by kernel evaluation (`decide +kernel` adds no axiom)

  Preamble 8 symbols, CRC on, explicit header (what `CheckTimeOnAirConsistency`
  in `radiolib_radio.cpp:135-171` passes), LDRO as `ShouldEnableLdro` decides. -/

theorem airtime_sf7_bw125 : checkSfBw 7 125 8 true true = true := by decide +kernel
theorem airtime_sf7_bw250 : checkSfBw 7 250 8 true true = true := by decide +kernel
theorem airtime_sf7_bw500 : checkSfBw 7 500 8 true true = true := by decide +kernel
theorem airtime_sf8_bw125 : checkSfBw 8 125 8 true true = true := by decide +kernel
theorem airtime_sf8_bw250 : checkSfBw 8 250 8 true true = true := by decide +kernel
theorem airtime_sf8_bw500 : checkSfBw 8 500 8 true true = true := by decide +kernel
theorem airtime_sf9_bw125 : checkSfBw 9 125 8 true true = true := by decide +kernel
theorem airtime_sf9_bw250 : checkSfBw 9 250 8 true true = true := by decide +kernel
theorem airtime_sf9_bw500 : checkSfBw 9 500 8 true true = true := by decide +kernel
theorem airtime_sf10_bw125 : checkSfBw 10 125 8 true true = true := by decide +kernel
theorem airtime_sf10_bw250 : checkSfBw 10 250 8 true true = true := by decide +kernel
theorem airtime_sf10_bw500 : checkSfBw 10 500 8 true true = true := by decide +kernel
theorem airtime_sf11_bw125 : checkSfBw 11 125 8 true true = true := by decide +kernel
theorem airtime_sf11_bw250 : checkSfBw 11 250 8 true true = true := by decide +kernel
theorem airtime_sf11_bw500 : checkSfBw 11 500 8 true true = true := by decide +kernel
theorem airtime_sf12_bw125 : checkSfBw 12 125 8 true true = true := by decide +kernel
theorem airtime_sf12_bw250 : checkSfBw 12 250 8 true true = true := by decide +kernel
theorem airtime_sf12_bw500 : checkSfBw 12 500 8 true true = true := by decide +kernel

/-- THEOREM. For every SF 7..12, bandwidth 125/250/500 kHz, coding rate 4/5..4/8
  and payload 0..255 bytes, with LDRO chosen by `ShouldEnableLdro`,
  `CalculateTimeOnAirMs` equals the exact Semtech time on air rounded to the
  nearest millisecond. -/
theorem airtime_matches_exact (sf bwKhz c pl : Nat)
    (hsf : 7 ≤ sf ∧ sf ≤ 12) (hbw : bwKhz = 125 ∨ bwKhz = 250 ∨ bwKhz = 500)
    (hc : c < 4) (hpl : pl < 256) :
    calculateTimeOnAirMs sf bwKhz (c + 5) pl 8 true true (shouldEnableLdro sf bwKhz)
      = exactRoundedMs sf bwKhz (c + 5) pl 8 true true (shouldEnableLdro sf bwKhz) := by
  have key : checkSfBw sf bwKhz 8 true true = true := by
    have h : sf = 7 ∨ sf = 8 ∨ sf = 9 ∨ sf = 10 ∨ sf = 11 ∨ sf = 12 := by omega
    rcases h with h | h | h | h | h | h <;> subst h <;>
      rcases hbw with hb | hb | hb <;> subst hb
    · exact airtime_sf7_bw125
    · exact airtime_sf7_bw250
    · exact airtime_sf7_bw500
    · exact airtime_sf8_bw125
    · exact airtime_sf8_bw250
    · exact airtime_sf8_bw500
    · exact airtime_sf9_bw125
    · exact airtime_sf9_bw250
    · exact airtime_sf9_bw500
    · exact airtime_sf10_bw125
    · exact airtime_sf10_bw250
    · exact airtime_sf10_bw500
    · exact airtime_sf11_bw125
    · exact airtime_sf11_bw250
    · exact airtime_sf11_bw500
    · exact airtime_sf12_bw125
    · exact airtime_sf12_bw250
    · exact airtime_sf12_bw500
  unfold checkSfBw at key
  have h1 := allBelow_spec 4 _ key c hc
  have h2 := allBelow_spec 256 _ h1 pl hpl
  exact eq_of_beq h2

/-- Consequence: the value is within half a millisecond of the exact time on
  air. It can be below it, by less than 0.5 ms (rounding to nearest, where a
  bound that never underestimates needs rounding up). The slot budget keeps 20
  ms after the frame (`kRxProcessingMarginMs`), so this is not a defect. -/
theorem airtime_within_half_ms (sf bwKhz c pl : Nat)
    (hsf : 7 ≤ sf ∧ sf ≤ 12) (hbw : bwKhz = 125 ∨ bwKhz = 250 ∨ bwKhz = 500)
    (hc : c < 4) (hpl : pl < 256) :
    let exactUs := LoRaSpec.toaUs
      (specParams sf bwKhz (c + 5) 8 true true (shouldEnableLdro sf bwKhz)) pl
    let ms := calculateTimeOnAirMs sf bwKhz (c + 5) pl 8 true true (shouldEnableLdro sf bwKhz)
    exactUs < 1000 * ms + 500 ∧ 1000 * ms ≤ exactUs + 500 := by
  simp only
  rw [airtime_matches_exact sf bwKhz c pl hsf hbw hc hpl]
  unfold exactRoundedMs
  omega

/-- The underestimate does happen: 20 bytes at SF7/125 kHz last 56.576 ms and
  the function answers 57, but 16 bytes last 51.456 ms and it answers 51. -/
theorem airtime_underestimate_example :
    LoRaSpec.toaUs (specParams 7 125 5 8 true true false) 16 = 51456 ∧
    calculateTimeOnAirMs 7 125 5 16 8 true true false = 51 := by decide +kernel

/-- `ShouldEnableLdro` agrees with the datasheet rule (symbol time of 16 ms or
  more) for every SF 7..12 and bandwidth 125/250/500 kHz. -/
theorem ldro_rule_matches :
    (allBelow 6 fun i =>
      [125, 250, 500].all fun bw =>
        shouldEnableLdro (i + 7) bw
          == decide (LoRaSpec.ldroRequired (specParams (i + 7) bw 5 8 true true false))) = true := by
  decide +kernel

/-- SPEC MISMATCH. PROTOCOL_SPEC 9.3 lists, for BW 125 kHz, CR 4/5 and preamble
  8: 20 bytes = 25 ms at SF7 and 658 ms at SF12, 255 bytes = 185 ms at SF7 and
  4.9 s at SF12. The firmware's own function, which matches the exact formula,
  gives 57, 1319, 400 and 9019 ms. The table is too low by about a factor 2. -/
theorem spec_9_3_table_mismatch :
    calculateTimeOnAirMs 7 125 5 20 8 true true false = 57 ∧
    calculateTimeOnAirMs 12 125 5 20 8 true true true = 1319 ∧
    calculateTimeOnAirMs 7 125 5 255 8 true true false = 400 ∧
    calculateTimeOnAirMs 12 125 5 255 8 true true true = 9019 := by decide +kernel

end LoRaMesher.Timing
