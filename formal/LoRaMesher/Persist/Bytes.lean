/-
  LoRaMesher.Persist.Bytes
  Little-endian byte writers and readers used by the two snapshot codecs, and
  the CRC-32 that protects both blobs.

  C++ mirrored: `src/utils/byte_operations.h` (`ByteSerializer::WriteUint8/16/32`,
  `WriteBytes`, lines 60-115; `ByteDeserializer::ReadUint8/16/32`,
  `ReadBytesAsSpan`, lines 135-222) and `SnapshotCodec::Crc32`
  (`src/types/storage/snapshot_codec.cpp:142-151`).

  A blob is a `List UInt8`. A writer returns the bytes it appends. A reader is
  a function from the unread bytes to the value and the bytes left, or `none`
  when the buffer is too short. The firmware's `FieldReader`
  (`resume_snapshot_codec.cpp:105-138`) keeps reading zeros after the first
  failed read and reports the failure at the end (`ok()`, `AtEnd()`): every
  path with a failed read ends in `std::nullopt`, so a reader that fails at
  once returns the same result.
-/
import LoRaMesher.Basic

namespace LoRaMesher.Persist

abbrev Bytes := List UInt8

/-! ## Writers (little-endian) -/

/-- `ByteSerializer::WriteUint8`. -/
def wU8 (v : UInt8) : Bytes := [v]

/-- `ByteSerializer::WriteUint16`: `value & 0xFF`, then `(value >> 8) & 0xFF`. -/
def wU16 (v : UInt16) : Bytes :=
  [UInt8.ofNat (v.toNat % 256), UInt8.ofNat (v.toNat / 256 % 256)]

/-- `ByteSerializer::WriteUint32`: the four bytes, least significant first. -/
def wU32 (v : UInt32) : Bytes :=
  [UInt8.ofNat (v.toNat % 256), UInt8.ofNat (v.toNat / 256 % 256),
   UInt8.ofNat (v.toNat / 65536 % 256), UInt8.ofNat (v.toNat / 16777216 % 256)]

/-- A 64-bit value as the firmware writes it: low 32 bits, then high 32 bits
(`resume_snapshot_codec.cpp:493-495`). -/
def wU64 (v : UInt64) : Bytes :=
  wU32 (UInt32.ofNat (v.toNat % 4294967296)) ++ wU32 (UInt32.ofNat (v.toNat / 4294967296))

/-- A sequence of records, one after the other. -/
def wList {α : Type} (w : α → Bytes) (l : List α) : Bytes := l.flatMap w

@[simp] theorem wU8_length (v : UInt8) : (wU8 v).length = 1 := rfl
@[simp] theorem wU16_length (v : UInt16) : (wU16 v).length = 2 := rfl
@[simp] theorem wU32_length (v : UInt32) : (wU32 v).length = 4 := rfl
@[simp] theorem wU64_length (v : UInt64) : (wU64 v).length = 8 := rfl

theorem wList_length_const {α : Type} (w : α → Bytes) (k : Nat) (l : List α)
    (h : ∀ a ∈ l, (w a).length = k) : (wList w l).length = k * l.length := by
  induction l with
  | nil => simp [wList]
  | cons a t ih =>
    have h1 := h a (by simp)
    have h2 := ih (fun b hb => h b (by simp [hb]))
    simp only [wList, List.flatMap_cons, List.length_append, List.length_cons] at *
    rw [h1, h2, Nat.mul_succ]; omega

/-! ## Readers -/

/-- A reader: consumes a prefix of the unread bytes. -/
def P (α : Type) := Bytes → Option (α × Bytes)

instance : Monad P where
  pure a := fun s => some (a, s)
  bind p f := fun s => match p s with
    | none => none
    | some (a, s') => f a s'

/-- A reader that rejects the blob. -/
def P.fail {α : Type} : P α := fun _ => none

/-- Reject the blob unless `b` holds. -/
def P.guard (b : Bool) : P Unit := fun s => if b then some ((), s) else none

@[simp] theorem P.pure_apply {α : Type} (a : α) (s : Bytes) :
    (pure a : P α) s = some (a, s) := rfl

@[simp] theorem P.bind_apply {α β : Type} (p : P α) (f : α → P β) (s : Bytes) :
    (p >>= f) s = match p s with
      | none => none
      | some (a, s') => f a s' := rfl

@[simp] theorem P.fail_apply {α : Type} (s : Bytes) : (P.fail : P α) s = none := rfl

@[simp] theorem P.guard_true (s : Bytes) : P.guard true s = some ((), s) := rfl
@[simp] theorem P.guard_false (s : Bytes) : P.guard false s = none := rfl

/-- `ByteDeserializer::ReadUint8`. -/
def u8 : P UInt8
  | b :: rest => some (b, rest)
  | [] => none

/-- `ByteDeserializer::ReadUint16`: `b0 | (b1 << 8)`. -/
def u16 : P UInt16
  | b0 :: b1 :: rest => some (UInt16.ofNat (b0.toNat + 256 * b1.toNat), rest)
  | _ => none

/-- `ByteDeserializer::ReadUint32`: `b0 | b1 << 8 | b2 << 16 | b3 << 24`. -/
def u32 : P UInt32
  | b0 :: b1 :: b2 :: b3 :: rest =>
    some (UInt32.ofNat (b0.toNat + 256 * b1.toNat + 65536 * b2.toNat + 16777216 * b3.toNat), rest)
  | _ => none

/-- A 64-bit value as the firmware reads it: `lo | (uint64_t(hi) << 32)`
(`resume_snapshot_codec.cpp:591-592`). -/
def u64 : P UInt64 := do
  let lo ← u32
  let hi ← u32
  pure (UInt64.ofNat (lo.toNat + 4294967296 * hi.toNat))

/-- `ByteDeserializer::ReadBytesAsSpan(n)`. -/
def bytesN (n : Nat) : P Bytes := fun s =>
  if n ≤ s.length then some (s.take n, s.drop n) else none

/-- Read `n` records with the reader `r`. -/
def rList {α : Type} (r : P α) : Nat → P (List α)
  | 0 => pure []
  | n + 1 => do
    let a ← r
    let t ← rList r n
    pure (a :: t)

/-! ## Read after write -/

@[simp] theorem u8_wU8 (v : UInt8) (rest : Bytes) : u8 (wU8 v ++ rest) = some (v, rest) := rfl

@[simp] theorem u16_wU16 (v : UInt16) (rest : Bytes) :
    u16 (wU16 v ++ rest) = some (v, rest) := by
  have h := v.toNat_lt
  simp only [wU16, u16, List.cons_append, List.nil_append, UInt8.toNat_ofNat']
  congr 2
  apply UInt16.toNat_inj.mp
  simp only [UInt16.toNat_ofNat']
  omega

@[simp] theorem u32_wU32 (v : UInt32) (rest : Bytes) :
    u32 (wU32 v ++ rest) = some (v, rest) := by
  have h := v.toNat_lt
  simp only [wU32, u32, List.cons_append, List.nil_append, UInt8.toNat_ofNat']
  congr 2
  apply UInt32.toNat_inj.mp
  simp only [UInt32.toNat_ofNat']
  omega

@[simp] theorem u64_wU64 (v : UInt64) (rest : Bytes) :
    u64 (wU64 v ++ rest) = some (v, rest) := by
  have h := v.toNat_lt
  simp only [wU64, u64, List.append_assoc, P.bind_apply, u32_wU32, P.pure_apply]
  congr 2
  apply UInt64.toNat_inj.mp
  simp only [UInt64.toNat_ofNat', UInt32.toNat_ofNat']
  omega

@[simp] theorem bytesN_append (b rest : Bytes) :
    bytesN b.length (b ++ rest) = some (b, rest) := by
  simp [bytesN]

theorem rList_wList {α : Type} (w : α → Bytes) (r : P α) (l : List α)
    (h : ∀ a ∈ l, ∀ rest, r (w a ++ rest) = some (a, rest)) (rest : Bytes) :
    rList r l.length (wList w l ++ rest) = some (l, rest) := by
  induction l with
  | nil => simp [rList, wList]
  | cons a t ih =>
    have h1 := h a (by simp)
    have h2 := ih (fun b hb => h b (by simp [hb]))
    simp only [wList, List.flatMap_cons, List.append_assoc, List.length_cons, rList,
      P.bind_apply, P.pure_apply] at *
    rw [h1]; simp only; rw [h2]

/-! ## Inversion: what a successful read says about the buffer -/

theorem P.bind_eq_some {α β : Type} {p : P α} {f : α → P β} {s : Bytes} {b : β} {rest : Bytes} :
    (p >>= f) s = some (b, rest) ↔ ∃ a s', p s = some (a, s') ∧ f a s' = some (b, rest) := by
  simp only [P.bind_apply]
  cases h : p s with
  | none => simp
  | some x =>
    obtain ⟨a, s'⟩ := x
    simp only [Option.some.injEq, Prod.mk.injEq]
    constructor
    · intro h; exact ⟨a, s', ⟨rfl, rfl⟩, h⟩
    · rintro ⟨_, _, ⟨rfl, rfl⟩, h⟩; exact h

theorem P.pure_eq_some {α : Type} {a b : α} {s rest : Bytes} :
    (pure a : P α) s = some (b, rest) ↔ (a, s) = (b, rest) := by
  simp [P.pure_apply]

theorem P.guard_eq_some {c : Bool} {s rest : Bytes} {u : Unit} :
    P.guard c s = some (u, rest) ↔ c = true ∧ rest = s := by
  cases c <;> simp [P.guard, eq_comm]

theorem u8_inv {s rest : Bytes} {v : UInt8} (h : u8 s = some (v, rest)) : s = v :: rest := by
  cases s with
  | nil => simp [u8] at h
  | cons a t => simp [u8] at h; simp [h]

theorem u16_inv {s rest : Bytes} {v : UInt16} (h : u16 s = some (v, rest)) :
    ∃ a b, s = a :: b :: rest := by
  rcases s with _ | ⟨a, _ | ⟨b, t⟩⟩ <;> simp [u16] at h
  exact ⟨a, b, by simp [h.2]⟩

theorem u32_inv {s rest : Bytes} {v : UInt32} (h : u32 s = some (v, rest)) :
    ∃ a b c d, s = a :: b :: c :: d :: rest := by
  rcases s with _ | ⟨a, _ | ⟨b, _ | ⟨c, _ | ⟨d, t⟩⟩⟩⟩ <;> simp [u32] at h
  exact ⟨a, b, c, d, by simp [h.2]⟩

/-! ## CRC-32 -/

/-- One bit step of the CRC: `crc = (crc >> 1) ^ (0xEDB88320 & (0 - (crc & 1)))`. -/
def crcBit (crc : UInt32) : UInt32 :=
  (crc >>> 1) ^^^ (0xEDB88320 &&& (0 - (crc &&& 1)))

/-- One byte step: `crc ^= byte`, then eight bit steps. -/
def crcByte (crc : UInt32) (b : UInt8) : UInt32 :=
  crcBit (crcBit (crcBit (crcBit (crcBit (crcBit (crcBit (crcBit (crc ^^^ b.toUInt32))))))))

-- mirrors: src/types/storage/snapshot_codec.cpp::SnapshotCodec::Crc32
/-- `SnapshotCodec::Crc32` (`snapshot_codec.cpp:142-151`): CRC-32 IEEE 802.3,
reflected, start `0xFFFFFFFF`, final complement. -/
def crc32 (data : Bytes) : UInt32 := ~~~ (data.foldl crcByte 0xFFFFFFFF)

/-- The standard check value: CRC-32 of the ASCII text "123456789". The
firmware test `Crc32MatchesTheStandardCheckValue` checks the same value. -/
theorem crc32_check_value :
    crc32 [0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39] = 0xCBF43926 := by decide +kernel

end LoRaMesher.Persist
