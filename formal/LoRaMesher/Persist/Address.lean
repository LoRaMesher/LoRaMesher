/-
  LoRaMesher.Persist.Address
  Derivation of the 16-bit node address.

  C++ mirrored: `src/utils/address_generator.cpp` (`GenerateFromHardwareId`
  lines 18-105, `GenerateFallback` 107-144, `IsValidAddress` 146-160,
  `FoldToUnicastRange` 162-169, `CalculateCRC16` 175-193, `CalculateFNV1a`
  195-208) and its two callers in `src/loramesher.cpp:599-654`.

  The random numbers of the fallback (`std::random_device`, the clock) are a
  parameter: `draws n` is the value of `dis(gen)` at attempt `n`.
-/
import LoRaMesher.Persist.Snapshot

namespace LoRaMesher.Persist

/-- `AddressGenerator::Config`. -/
structure AddrConfig where
  useHardwareId : Bool := true
  avoidReserved : Bool := true
  mask : UInt16 := 0xFFFF
  legacyMac : Bool := true
  restrictUnicast : Bool := true

-- mirrors: src/utils/address_generator.cpp::AddressGenerator::FoldToUnicastRange
/-- `FoldToUnicastRange`: clear the high bit, map 0 to 1. -/
def foldToUnicast (a : UInt16) : UInt16 :=
  if (a &&& 0x7FFF) == 0 then 1 else a &&& 0x7FFF

-- mirrors: src/utils/address_generator.cpp::AddressGenerator::IsValidAddress
/-- `IsValidAddress`. -/
def isValidAddress (a : UInt16) (avoidReserved restrictUnicast : Bool) : Bool :=
  !(avoidReserved && (a == 0 || a == 0xFFFF)) && !(restrictUnicast && isGroupAddress a)

-- mirrors: src/utils/address_generator.cpp::AddressGenerator::GenerateFromHardwareId
/-- The reserved and group-range handling applied to a raw address
(`address_generator.cpp:43-53` and `85-95`). -/
def adjust (cfg : AddrConfig) (a : UInt16) : UInt16 :=
  if cfg.restrictUnicast then foldToUnicast a
  else if cfg.avoidReserved then (if a == 0 then 1 else if a == 0xFFFF then 0xFFFE else a)
  else a

-- mirrors: src/utils/address_generator.cpp::AddressGenerator::GenerateFallback
/-- The loop of `GenerateFallback` with `fuel` attempts left out of 10. The
C++ counts `attempts` up and stops when the address is valid or `attempts`
reaches 10. Returns the address and the number of attempts made. -/
def fallbackLoop (cfg : AddrConfig) (draws : Nat → UInt16) : Nat → Nat → UInt16 × Nat
  | 0, attempts => (0, attempts)
  | fuel + 1, attempts =>
    let a0 := draws attempts &&& cfg.mask
    let a := if cfg.restrictUnicast then foldToUnicast a0 else a0
    if !isValidAddress a cfg.avoidReserved cfg.restrictUnicast && decide (attempts + 1 < 10)
    then fallbackLoop cfg draws fuel (attempts + 1)
    else (a, attempts + 1)

-- mirrors: src/loramesher.cpp::LoraMesher::ResolveNodeAddress (called function)
-- mirrors: src/utils/address_generator.cpp::AddressGenerator::GenerateFallback
/-- `GenerateFallback`: after the loop, `attempts >= max_attempts` replaces the
address by 0x0001 (also when the tenth attempt was valid). -/
def generateFallback (cfg : AddrConfig) (draws : Nat → UInt16) : UInt16 :=
  let r := fallbackLoop cfg draws 10 0
  if r.2 ≥ 10 then 1 else r.1

/-- One step of `CalculateCRC16` for one bit. -/
def crc16Bit (crc : UInt16) : UInt16 :=
  if (crc &&& 0x8000) != 0 then (crc <<< 1) ^^^ 0x1021 else crc <<< 1

/-- One byte of `CalculateCRC16`: `crc ^= byte << 8`, then eight bit steps. -/
def crc16Byte (crc : UInt16) (b : UInt8) : UInt16 :=
  crc16Bit (crc16Bit (crc16Bit (crc16Bit (crc16Bit (crc16Bit (crc16Bit (crc16Bit
    (crc ^^^ (b.toUInt16 <<< 8)))))))))

-- mirrors: src/utils/address_generator.cpp::AddressGenerator::CalculateCRC16
/-- `CalculateCRC16` (CCITT, start 0xFFFF). -/
def crc16 (data : List UInt8) : UInt16 := data.foldl crc16Byte 0xFFFF

-- mirrors: src/utils/address_generator.cpp::AddressGenerator::CalculateFNV1a
/-- `CalculateFNV1a` (16-bit variant of the code). -/
def fnv1a (data : List UInt8) : UInt16 :=
  data.foldl (fun h b => (h ^^^ b.toUInt16) * 0x0193) 0x2B4C

-- mirrors: src/loramesher.cpp::LoraMesher::GenerateAddressFromHardware (called function)
-- mirrors: src/loramesher.cpp::LoraMesher::ResolveNodeAddress (called function)
-- mirrors: src/utils/address_generator.cpp::AddressGenerator::GenerateFromHardwareId
/-- `GenerateFromHardwareId`. `hw = none` is a null pointer or zero length. -/
def generate (cfg : AddrConfig) (hw : Option (List UInt8)) (draws : Nat → UInt16) : UInt16 :=
  match hw with
  | none => generateFallback cfg draws
  | some id =>
    if id.length = 0 then generateFallback cfg draws
    else if !cfg.useHardwareId then generateFallback cfg draws
    else if cfg.legacyMac then
      if id.length < 6 then generateFallback cfg draws
      else
        let a := adjust cfg (((id.getD 4 0).toUInt16 <<< 8) ||| (id.getD 5 0).toUInt16)
        if !isValidAddress a cfg.avoidReserved cfg.restrictUnicast then generateFallback cfg draws
        else a
    else
      let a := adjust cfg ((crc16 id ^^^ fnv1a id) &&& cfg.mask)
      if !isValidAddress a cfg.avoidReserved cfg.restrictUnicast then generateFallback cfg draws
      else a

/-! ## Properties -/

/-- Folding always lands in the unicast range `[0x0001, 0x7FFF]`. -/
theorem foldToUnicast_unicast (a : UInt16) : isUnicastAddress (foldToUnicast a) = true := by
  have hb : (a &&& 0x7FFF).toNat ≤ 0x7FFF := by
    rw [UInt16.toNat_and]; exact Nat.and_le_right
  unfold foldToUnicast
  split
  · decide
  · rename_i h
    have hne : (a &&& 0x7FFF) ≠ 0 := by simpa using h
    have hne' : (a &&& 0x7FFF).toNat ≠ 0 := fun e => hne (UInt16.toNat_inj.mp e)
    simp only [isUnicastAddress, Bool.and_eq_true, decide_eq_true_eq, UInt16.le_iff_toNat_le]
    have k1 : (1 : UInt16).toNat = 1 := rfl
    have k2 : (0x7FFF : UInt16).toNat = 0x7FFF := rfl
    rw [k1, k2]; omega

/-- A unicast address passes `IsValidAddress` with any flags. -/
theorem isValidAddress_of_unicast (a : UInt16) (av rs : Bool) (h : isUnicastAddress a = true) :
    isValidAddress a av rs = true := by
  simp only [isUnicastAddress, Bool.and_eq_true, decide_eq_true_eq, UInt16.le_iff_toNat_le] at h
  have k1 : (1 : UInt16).toNat = 1 := rfl
  have k2 : (0x7FFF : UInt16).toNat = 0x7FFF := rfl
  rw [k1, k2] at h
  have n0 : (a == 0) = false := by
    simp only [beq_eq_false_iff_ne, ne_eq]; intro e; rw [e] at h; exact absurd h.1 (by decide)
  have nf : (a == 0xFFFF) = false := by
    simp only [beq_eq_false_iff_ne, ne_eq]; intro e; rw [e] at h; exact absurd h.2 (by decide)
  have ng : isGroupAddress a = false := by
    simp only [isGroupAddress, Bool.and_eq_false_iff, decide_eq_false_iff_not,
      UInt16.le_iff_toNat_le]
    have k3 : (0x8000 : UInt16).toNat = 0x8000 := rfl
    left; rw [k3]; omega
  simp [isValidAddress, n0, nf, ng]

theorem generateFallback_unicast (cfg : AddrConfig) (draws : Nat → UInt16)
    (h : cfg.restrictUnicast = true) : isUnicastAddress (generateFallback cfg draws) = true := by
  unfold generateFallback
  simp only
  split
  · decide
  · have hv := isValidAddress_of_unicast _ cfg.avoidReserved cfg.restrictUnicast
      (foldToUnicast_unicast (draws 0 &&& cfg.mask))
    simp [fallbackLoop, h] at *
    simp [hv, foldToUnicast_unicast]

/-- With `restrict_to_unicast_range` set, which is the default and what both
callers in `loramesher.cpp` use, every address the generator returns is a
unicast address: never 0, never broadcast, never in the group range. This
holds for every hardware id, every mask and every random draw. -/
theorem generate_unicast (cfg : AddrConfig) (hw : Option (List UInt8)) (draws : Nat → UInt16)
    (h : cfg.restrictUnicast = true) : isUnicastAddress (generate cfg hw draws) = true := by
  have hf := generateFallback_unicast cfg draws h
  unfold generate
  split
  · exact hf
  · split
    · exact hf
    · split
      · exact hf
      · split
        · split
          · exact hf
          · simp only [adjust, h, ↓reduceIte]
            split
            · exact hf
            · exact foldToUnicast_unicast _
        · simp only [adjust, h, ↓reduceIte]
          split
          · exact hf
          · exact foldToUnicast_unicast _

/-- Determinism: with a hardware id of at least 6 bytes and the default
configuration, the address depends only on bytes 4 and 5 of the id, not on
the random draws. -/
theorem generate_deterministic (id : List UInt8) (d1 d2 : Nat → UInt16) (h : 6 ≤ id.length) :
    generate {} (some id) d1 = generate {} (some id) d2 ∧
    generate {} (some id) d1 =
      foldToUnicast (((id.getD 4 0).toUInt16 <<< 8) ||| (id.getD 5 0).toUInt16) := by
  have hv : ∀ x, isValidAddress (foldToUnicast x) true true = true :=
    fun x => isValidAddress_of_unicast _ true true (foldToUnicast_unicast x)
  have h0 : id.length ≠ 0 := by omega
  have h6 : ¬ id.length < 6 := by omega
  simp [generate, adjust, h0, h6, hv]

/-- Collisions: folding clears bit 15, so two devices whose last two MAC bytes
differ only in that bit get the same address. -/
theorem fold_collision (a : UInt16) : foldToUnicast (a ^^^ 0x8000) = foldToUnicast a := by
  have hbv : ∀ x : BitVec 16, (x ^^^ 0x8000#16) &&& 0x7FFF#16 = x &&& 0x7FFF#16 := by
    intro x
    have e : (0x7FFF#16) = ~~~ (0x8000#16) := by decide
    rw [e]
    generalize (0x8000#16) = m
    ext i hi
    simp only [BitVec.getElem_and, BitVec.getElem_xor, BitVec.getElem_not]
    cases x[i] <;> cases m[i] <;> rfl
  have : (a ^^^ 0x8000) &&& 0x7FFF = a &&& 0x7FFF := by
    apply UInt16.eq_of_toBitVec_eq
    simp only [UInt16.toBitVec_and, UInt16.toBitVec_xor]
    exact hbv a.toBitVec
  unfold foldToUnicast
  rw [this]

/-- Address 0x0001 is the image of four raw values: 0x0000, 0x0001, 0x8000
and 0x8001. Every other address is the image of two. -/
theorem fold_four_to_one :
    foldToUnicast 0x0000 = 1 ∧ foldToUnicast 0x0001 = 1 ∧ foldToUnicast 0x8000 = 1 ∧
    foldToUnicast 0x8001 = 1 := by decide

/-- A concrete collision: MAC suffixes `12:34` and `92:34`. -/
theorem legacy_collision_example (d : Nat → UInt16) :
    generate {} (some [0, 0, 0, 0, 0x12, 0x34]) d = generate {} (some [1, 1, 1, 1, 0x92, 0x34]) d := by
  rw [(generate_deterministic _ d d (by decide)).2, (generate_deterministic _ d d (by decide)).2]
  decide

end LoRaMesher.Persist
