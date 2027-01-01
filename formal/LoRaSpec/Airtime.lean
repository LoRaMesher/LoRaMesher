/-
  LoRa time on air, in whole microseconds.

  Formula of the Semtech SX127x datasheet (section 4.1.1.6) and AN1200.13:
    T_sym      = 2^SF / BW
    T_preamble = (n_preamble + 4.25) * T_sym
    n_payload  = 8 + max(ceil((8 PL - 4 SF + 28 + 16 CRC - 20 IH) / (4 (SF - 2 DE))) * (CR + 4), 0)
  with IH = 1 for implicit header and DE = 1 for low data rate optimisation.
  Valid for SF7 to SF12. Everything is counted in quarter symbols so the
  arithmetic stays in `Nat` and Lean can compute it exactly.
-/

namespace LoRaSpec

/-- Radio settings of one LoRa frame. `cr` is 1 to 4 for 4/5 to 4/8. -/
structure LoRaParams where
  sf : Nat
  bwHz : Nat
  cr : Nat
  preamble : Nat
  explicitHeader : Bool
  crc : Bool
  ldro : Bool
  deriving Repr, DecidableEq

def ceilDiv (a b : Nat) : Nat := (a + b - 1) / b

def b2n (b : Bool) : Nat := if b then 1 else 0

/-- The settings a real radio accepts (SF7 to SF12, standard bandwidths). -/
def LoRaParams.valid (p : LoRaParams) : Prop :=
  7 ≤ p.sf ∧ p.sf ≤ 12 ∧ 1 ≤ p.cr ∧ p.cr ≤ 4 ∧
  (p.bwHz = 125000 ∨ p.bwHz = 250000 ∨ p.bwHz = 500000)

/-- Symbol time in microseconds (exact for 125, 250 and 500 kHz). -/
def symUs (p : LoRaParams) : Nat := 2 ^ p.sf * 1000000 / p.bwHz

/-- Payload symbols after the preamble and the sync word. -/
def payloadSymbols (p : LoRaParams) (pl : Nat) : Nat :=
  let ih := if p.explicitHeader then 0 else 1
  let num := (8 * pl + 28 + 16 * b2n p.crc) - (4 * p.sf + 20 * ih)
  let den := 4 * (p.sf - 2 * b2n p.ldro)
  8 + ceilDiv num den * (p.cr + 4)

/-- Total frame length in quarter symbols: 4 * (n_preamble + 4.25 + n_payload). -/
def quarterSymbols (p : LoRaParams) (pl : Nat) : Nat :=
  4 * p.preamble + 17 + 4 * payloadSymbols p pl

/-- Time on air in microseconds of a frame with `pl` payload bytes. -/
def toaUs (p : LoRaParams) (pl : Nat) : Nat :=
  quarterSymbols p pl * 2 ^ p.sf * 1000000 / (4 * p.bwHz)

/-- Low data rate optimisation is mandatory when a symbol lasts 16 ms or more
  (SX1276 datasheet). A frame sent without it at those settings is invalid. -/
abbrev ldroRequired (p : LoRaParams) : Prop := 16000 ≤ symUs p

abbrev ldroOk (p : LoRaParams) : Prop := ldroRequired p → p.ldro = true

/-- Common settings: 125 kHz, CR 4/5, 8 preamble symbols, explicit header,
  CRC on, LDRO on exactly when required. -/
def std (sf : Nat) : LoRaParams :=
  { sf := sf, bwHz := 125000, cr := 1, preamble := 8, explicitHeader := true,
    crc := true, ldro := decide (11 ≤ sf) }

/-- For valid settings the symbol time divides exactly into microseconds:
  `4 * bw` divides `2^SF * 10^6`. -/
theorem sym_exact (p : LoRaParams) (h : p.valid) : 4 * p.bwHz ∣ 2 ^ p.sf * 1000000 := by
  obtain ⟨h1, h2, _, _, hb⟩ := h
  have hsf : p.sf = 7 ∨ p.sf = 8 ∨ p.sf = 9 ∨ p.sf = 10 ∨ p.sf = 11 ∨ p.sf = 12 := by omega
  rcases hb with hb | hb | hb <;> rw [hb] <;>
    rcases hsf with hs | hs | hs | hs | hs | hs <;> rw [hs] <;> decide

/-- THEOREM. For valid settings `toaUs` is the EXACT time on air, without
  rounding: it is an upper bound `τ̂ ≥ τ` as F1(f) asks, and a lower bound. -/
theorem toa_exact (p : LoRaParams) (h : p.valid) (pl : Nat) :
    toaUs p pl * (4 * p.bwHz) = quarterSymbols p pl * 2 ^ p.sf * 1000000 := by
  unfold toaUs
  have hd := sym_exact p h
  rw [Nat.mul_assoc (quarterSymbols p pl)]
  exact Nat.div_mul_cancel (Nat.dvd_trans hd (Nat.dvd_mul_left _ _))

/-! ### Checks (computed by Lean) -/

theorem sym_sf7 : symUs (std 7) = 1024 := by decide
theorem sym_sf12 : symUs (std 12) = 32768 := by decide

/-- LDRO is required from SF11 at 125 kHz and the standard settings set it. -/
theorem ldro_sf10 : ¬ ldroRequired (std 10) := by decide
theorem ldro_sf11 : ldroRequired (std 11) := by decide

/-- A 20-byte frame lasts 56.576 ms at SF7 and 1.318912 s at SF12. -/
theorem toa_sf7_20 : toaUs (std 7) 20 = 56576 := by decide
theorem toa_sf9_20 : toaUs (std 9) 20 = 185344 := by decide
theorem toa_sf12_20 : toaUs (std 12) 20 = 1318912 := by decide

/-- Each SF step roughly doubles the airtime of the same frame. -/
theorem toa_sf12_vs_sf7 : 23 * toaUs (std 7) 20 ≤ toaUs (std 12) 20 := by decide

end LoRaSpec
