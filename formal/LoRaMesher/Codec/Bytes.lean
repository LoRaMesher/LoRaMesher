/-
  LoRaMesher.Codec.Bytes
  The serializer and deserializer primitives of the firmware
  (`src/utils/byte_operations.h`), little endian.

  Representation. The C++ `ByteDeserializer` holds a buffer and a cursor
  `offset_`. Here a reader state is the unread suffix of the buffer
  (`buffer.drop offset`). The C++ bounds check
  `offset + n > buffer.size()` (CheckAvailable, lines 34-39) is then
  `rest.length < n`. All sizes are at most 255 + 6, so the `size_t` sums of
  the firmware cannot wrap. A read that fails returns `none`
  (`std::nullopt`) and a read that succeeds only ever touches bytes of the
  suffix: reading past the end of the buffer is impossible by construction
  of these functions, which is exactly what `CheckAvailable` enforces.
-/
import LoRaMesher.Basic

namespace LoRaMesher.Codec

/-- A byte string: a radio frame, a payload, or a part of one. -/
abbrev Bytes := List UInt8

/-! ## Serializer (`ByteSerializer`, byte_operations.h:47-131) -/

-- mirrors: src/utils/byte_operations.h::ByteSerializer::WriteUint8
/-- `ByteSerializer::WriteUint8`, byte_operations.h:99-104. -/
def w8 (v : UInt8) : Bytes := [v]

-- mirrors: src/utils/byte_operations.h::ByteSerializer::WriteUint16
/-- `ByteSerializer::WriteUint16`, byte_operations.h:71-77:
`data[o++] = value & 0xFF; data[o++] = (value >> 8) & 0xFF`. -/
def w16 (v : UInt16) : Bytes := [v.toUInt8, (v >>> 8).toUInt8]

-- mirrors: src/utils/byte_operations.h::ByteSerializer::WriteUint32
/-- `ByteSerializer::WriteUint32`, byte_operations.h:84-92. -/
def w32 (v : UInt32) : Bytes :=
  [v.toUInt8, (v >>> 8).toUInt8, (v >>> 16).toUInt8, (v >>> 24).toUInt8]

/-! ## Deserializer (`ByteDeserializer`, byte_operations.h:137-260) -/

-- mirrors: src/utils/byte_operations.h::ByteDeserializer::ReadUint8
/-- `ByteDeserializer::ReadUint8`, byte_operations.h:166-172. -/
def r8 : Bytes → Option (UInt8 × Bytes)
  | b :: r => some (b, r)
  | [] => none

-- mirrors: src/utils/byte_operations.h::ByteDeserializer::ReadUint16
/-- `ByteDeserializer::ReadUint16`, byte_operations.h:150-159:
`buffer[o] | (buffer[o+1] << 8)`. -/
def r16 : Bytes → Option (UInt16 × Bytes)
  | b0 :: b1 :: r => some (b0.toUInt16 ||| (b1.toUInt16 <<< 8), r)
  | _ => none

-- mirrors: src/utils/byte_operations.h::ByteDeserializer::ReadUint32
/-- `ByteDeserializer::ReadUint32`, byte_operations.h:179-190. -/
def r32 : Bytes → Option (UInt32 × Bytes)
  | b0 :: b1 :: b2 :: b3 :: r =>
      some (b0.toUInt32 ||| (b1.toUInt32 <<< 8) ||| (b2.toUInt32 <<< 16) |||
        (b3.toUInt32 <<< 24), r)
  | _ => none

-- mirrors: src/utils/byte_operations.h::ByteDeserializer::ReadBytes
-- mirrors: src/utils/byte_operations.h::ByteDeserializer::ReadBytesAsSpan
/-- `ByteDeserializer::ReadBytesAsSpan` / `ReadBytes`,
byte_operations.h:197-224. -/
def rBytes (n : Nat) (bs : Bytes) : Option (Bytes × Bytes) :=
  if bs.length < n then none else some (bs.take n, bs.drop n)

/-! ## Arithmetic of the little-endian encodings -/

private theorem orAdd (i a b : Nat) (h : b < 2 ^ i) :
    b ||| 2 ^ i * a = b + 2 ^ i * a := by
  rw [Nat.or_comm, Nat.mul_comm, ← Nat.shiftLeft_eq,
    ← Nat.shiftLeft_add_eq_or_of_lt h]
  omega

theorem le16_toNat (a b : UInt8) :
    (a.toUInt16 ||| (b.toUInt16 <<< 8)).toNat = a.toNat + 256 * b.toNat := by
  have ha := a.toNat_lt
  have hb := b.toNat_lt
  have h8 : b.toNat <<< 8 % 65536 = 256 * b.toNat := by
    rw [Nat.shiftLeft_eq]; omega
  simp only [UInt16.toNat_or, UInt16.toNat_shiftLeft, UInt8.toNat_toUInt16,
    UInt16.toNat_ofNat, Nat.reducePow, Nat.reduceMod, h8]
  rw [orAdd 8 b.toNat a.toNat (by omega)]

theorem le32_toNat (a b c d : UInt8) :
    (a.toUInt32 ||| (b.toUInt32 <<< 8) ||| (c.toUInt32 <<< 16) |||
        (d.toUInt32 <<< 24)).toNat
      = a.toNat + 256 * b.toNat + 65536 * c.toNat + 16777216 * d.toNat := by
  have ha := a.toNat_lt
  have hb := b.toNat_lt
  have hc := c.toNat_lt
  have hd := d.toNat_lt
  have h8 : b.toNat <<< 8 % 4294967296 = 256 * b.toNat := by
    rw [Nat.shiftLeft_eq]; omega
  have h16 : c.toNat <<< 16 % 4294967296 = 65536 * c.toNat := by
    rw [Nat.shiftLeft_eq]; omega
  have h24 : d.toNat <<< 24 % 4294967296 = 16777216 * d.toNat := by
    rw [Nat.shiftLeft_eq]; omega
  simp only [UInt32.toNat_or, UInt32.toNat_shiftLeft, UInt8.toNat_toUInt32,
    UInt32.toNat_ofNat, Nat.reducePow, Nat.reduceMod, h8, h16, h24]
  rw [orAdd 8 b.toNat a.toNat (by omega), orAdd 16 c.toNat _ (by omega),
    orAdd 24 d.toNat _ (by omega)]

private theorem b0_16 (v : UInt16) : v.toUInt8.toNat = v.toNat % 256 := by simp
private theorem b1_16 (v : UInt16) : (v >>> 8).toUInt8.toNat = v.toNat / 256 := by
  have := v.toNat_lt
  simp [UInt16.toNat_shiftRight, Nat.shiftRight_eq_div_pow]; omega
private theorem b0_32 (v : UInt32) : v.toUInt8.toNat = v.toNat % 256 := by simp
private theorem b1_32 (v : UInt32) :
    (v >>> 8).toUInt8.toNat = v.toNat / 256 % 256 := by
  simp [UInt32.toNat_shiftRight, Nat.shiftRight_eq_div_pow]
private theorem b2_32 (v : UInt32) :
    (v >>> 16).toUInt8.toNat = v.toNat / 65536 % 256 := by
  simp [UInt32.toNat_shiftRight, Nat.shiftRight_eq_div_pow]
private theorem b3_32 (v : UInt32) :
    (v >>> 24).toUInt8.toNat = v.toNat / 16777216 := by
  have := v.toNat_lt
  simp [UInt32.toNat_shiftRight, Nat.shiftRight_eq_div_pow]; omega

/-! ## Read after write -/

@[simp] theorem r8_cons (b : UInt8) (r : Bytes) : r8 (b :: r) = some (b, r) := rfl

/-- Reading a 16-bit value just written returns it and leaves the rest. -/
@[simp] theorem r16_w16 (v : UInt16) (r : Bytes) : r16 (w16 v ++ r) = some (v, r) := by
  have h : v.toUInt8.toUInt16 ||| ((v >>> 8).toUInt8.toUInt16 <<< 8) = v := by
    apply UInt16.toNat_inj.mp
    rw [le16_toNat, b0_16, b1_16]; omega
  show some (v.toUInt8.toUInt16 ||| ((v >>> 8).toUInt8.toUInt16 <<< 8), r) = some (v, r)
  rw [h]

/-- Reading a 32-bit value just written returns it and leaves the rest. -/
@[simp] theorem r32_w32 (v : UInt32) (r : Bytes) : r32 (w32 v ++ r) = some (v, r) := by
  have h : v.toUInt8.toUInt32 ||| ((v >>> 8).toUInt8.toUInt32 <<< 8) |||
      ((v >>> 16).toUInt8.toUInt32 <<< 16) |||
      ((v >>> 24).toUInt8.toUInt32 <<< 24) = v := by
    apply UInt32.toNat_inj.mp
    rw [le32_toNat, b0_32, b1_32, b2_32, b3_32]; omega
  show some (v.toUInt8.toUInt32 ||| ((v >>> 8).toUInt8.toUInt32 <<< 8) |||
      ((v >>> 16).toUInt8.toUInt32 <<< 16) |||
      ((v >>> 24).toUInt8.toUInt32 <<< 24), r) = some (v, r)
  rw [h]

@[simp] theorem r16_w16_nil (v : UInt16) : r16 (w16 v) = some (v, []) := by
  simpa using r16_w16 v []

@[simp] theorem r32_w32_nil (v : UInt32) : r32 (w32 v) = some (v, []) := by
  simpa using r32_w32 v []

@[simp] theorem rBytes_append (p r : Bytes) :
    rBytes p.length (p ++ r) = some (p, r) := by
  simp [rBytes]

/-! ## Write after read: a successful read consumed exactly the encoding -/

theorem r8_some {bs : Bytes} {v : UInt8} {r : Bytes} (h : r8 bs = some (v, r)) :
    bs = w8 v ++ r := by
  cases bs with
  | nil => simp [r8] at h
  | cons b t => simp [r8] at h; simp [w8, h]

theorem r16_some {bs : Bytes} {v : UInt16} {r : Bytes} (h : r16 bs = some (v, r)) :
    bs = w16 v ++ r := by
  match bs, h with
  | b0 :: b1 :: t, h =>
    simp only [r16, Option.some.injEq, Prod.mk.injEq] at h
    obtain ⟨hv, rfl⟩ := h
    subst hv
    have h0 : (b0.toUInt16 ||| (b1.toUInt16 <<< 8)).toUInt8 = b0 := by
      apply UInt8.toNat_inj.mp
      have := b0.toNat_lt
      rw [b0_16, le16_toNat]; omega
    have h1 : ((b0.toUInt16 ||| (b1.toUInt16 <<< 8)) >>> 8).toUInt8 = b1 := by
      apply UInt8.toNat_inj.mp
      have := b0.toNat_lt
      rw [b1_16, le16_toNat]; omega
    simp [w16, h0, h1]

theorem r32_some {bs : Bytes} {v : UInt32} {r : Bytes} (h : r32 bs = some (v, r)) :
    bs = w32 v ++ r := by
  match bs, h with
  | b0 :: b1 :: b2 :: b3 :: t, h =>
    simp only [r32, Option.some.injEq, Prod.mk.injEq] at h
    obtain ⟨hv, rfl⟩ := h
    subst hv
    have l0 := b0.toNat_lt
    have l1 := b1.toNat_lt
    have l2 := b2.toNat_lt
    have l3 := b3.toNat_lt
    have h0 : (b0.toUInt32 ||| (b1.toUInt32 <<< 8) ||| (b2.toUInt32 <<< 16) |||
        (b3.toUInt32 <<< 24)).toUInt8 = b0 := by
      apply UInt8.toNat_inj.mp; rw [b0_32, le32_toNat]; omega
    have h1 : ((b0.toUInt32 ||| (b1.toUInt32 <<< 8) ||| (b2.toUInt32 <<< 16) |||
        (b3.toUInt32 <<< 24)) >>> 8).toUInt8 = b1 := by
      apply UInt8.toNat_inj.mp; rw [b1_32, le32_toNat]; omega
    have h2 : ((b0.toUInt32 ||| (b1.toUInt32 <<< 8) ||| (b2.toUInt32 <<< 16) |||
        (b3.toUInt32 <<< 24)) >>> 16).toUInt8 = b2 := by
      apply UInt8.toNat_inj.mp; rw [b2_32, le32_toNat]; omega
    have h3 : ((b0.toUInt32 ||| (b1.toUInt32 <<< 8) ||| (b2.toUInt32 <<< 16) |||
        (b3.toUInt32 <<< 24)) >>> 24).toUInt8 = b3 := by
      apply UInt8.toNat_inj.mp; rw [b3_32, le32_toNat]; omega
    simp [w32, h0, h1, h2, h3]

theorem rBytes_some {n : Nat} {bs p r : Bytes} (h : rBytes n bs = some (p, r)) :
    bs = p ++ r ∧ p.length = n := by
  unfold rBytes at h
  split at h
  · simp at h
  · simp only [Option.some.injEq, Prod.mk.injEq] at h
    obtain ⟨rfl, rfl⟩ := h
    constructor
    · simp
    · simp; omega

/-! ## Lengths and injectivity of the encodings -/

@[simp] theorem w8_length (v : UInt8) : (w8 v).length = 1 := rfl
@[simp] theorem w16_length (v : UInt16) : (w16 v).length = 2 := rfl
@[simp] theorem w32_length (v : UInt32) : (w32 v).length = 4 := rfl

theorem w16_inj {a b : UInt16} (h : w16 a = w16 b) : a = b := by
  have ha := r16_w16 a []
  rw [h, r16_w16] at ha
  simpa using ha.symm

theorem w32_inj {a b : UInt32} (h : w32 a = w32 b) : a = b := by
  have ha := r32_w32 a []
  rw [h, r32_w32] at ha
  simpa using ha.symm

end LoRaMesher.Codec
