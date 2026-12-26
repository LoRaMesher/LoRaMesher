/-
  LoRaMesher.Persist.Snapshot
  The warm restart snapshot (`NetworkSnapshot`) and its binary codec.

  C++ mirrored: `src/types/storage/network_snapshot.hpp`,
  `src/types/storage/snapshot_codec.hpp/.cpp`, and the function that fills the
  snapshot, `NetworkService::CaptureSnapshot`
  (`src/protocols/lora_mesh/services/network_service.cpp:711-750`).
-/
import LoRaMesher.Persist.Bytes

namespace LoRaMesher.Persist

/-! ## Address classes -/

/-- `IsUnicast` of `snapshot_codec.cpp` as it was when this model was written
(file-local helper): every address except 0 and broadcast. It accepts the
group range. The firmware no longer has this helper: the codec now calls
`IsUnicastAddress`, so what is stated with `isUnicastCodec` is about the
earlier codec. -/
def isUnicastCodec (a : UInt16) : Bool := a != 0 && a != 0xFFFF

-- mirrors: src/types/messages/base_header.hpp::IsUnicastAddress
/-- `IsUnicastAddress` (`src/types/messages/base_header.hpp`): the
unicast range `[0x0001, 0x7FFF]`. -/
def isUnicastAddress (a : UInt16) : Bool := decide (1 ≤ a) && decide (a ≤ 0x7FFF)

/-- `IsGroupAddress` (`base_header.hpp:37-39`): `[0x8000, 0xFFFE]`. -/
def isGroupAddress (a : UInt16) : Bool := decide (0x8000 ≤ a) && decide (a ≤ 0xFFFE)

/-! ## The snapshot -/

/-- `storage::ControlSlotReservation` (`network_snapshot.hpp:23-31`). -/
structure Reservation where
  address : UInt16
  slot : UInt8
deriving DecidableEq, Repr

/-- `storage::NetworkSnapshot` (`network_snapshot.hpp:39-64`). -/
structure NetworkSnapshot where
  nodeAddress : UInt16
  wasManager : Bool
  networkId : UInt16
  lastSequence : UInt8
  networkDepth : UInt8
  superframeMs : UInt32
  reservations : List Reservation
deriving DecidableEq, Repr

/-- `SnapshotCodec::kMagic`, "LMS1". -/
def kSnapMagic : UInt32 := 0x31534D4C
/-- `SnapshotCodec::kFormatVersion`. -/
def kSnapVersion : UInt8 := 1

-- mirrors: src/types/storage/snapshot_codec.cpp::SnapshotCodec::IsValid
/-- The reservation loop of `SnapshotCodec::IsValid` (`snapshot_codec.cpp:43-60`).
`usedIdx` is the `std::bitset<256> used_indices`, `usedAddr` the
`std::set<AddressType> used_addresses`. -/
def resLoop (node : UInt16) : List UInt8 → List UInt16 → List Reservation → Bool
  | _, _, [] => true
  | usedIdx, usedAddr, r :: rs =>
    if !isUnicastCodec r.address || r.address == node then false
    else if r.slot == 0 || r.slot == 0xFF then false
    else if usedIdx.contains r.slot || usedAddr.contains r.address then false
    else resLoop node (r.slot :: usedIdx) (r.address :: usedAddr) rs

-- mirrors: src/types/storage/snapshot_codec.cpp::SnapshotCodec::IsValid
/-- `SnapshotCodec::IsValid` (`snapshot_codec.cpp:32-61`). -/
def isValid (s : NetworkSnapshot) : Bool :=
  isUnicastCodec s.nodeAddress &&
  decide (s.reservations.length ≤ 254) &&
  (s.wasManager || s.reservations.isEmpty) &&
  resLoop s.nodeAddress [] [] s.reservations

/-! ## Encode -/

/-- One reservation record: address (2), control slot (1). -/
def wRes (r : Reservation) : Bytes := wU16 r.address ++ wU8 r.slot

/-- The 17 header bytes (`snapshot_codec.cpp:71-80`). The count is written
with `static_cast<uint8_t>(size)`. -/
def snapHeader (s : NetworkSnapshot) : Bytes :=
  wU32 kSnapMagic ++ wU8 kSnapVersion ++ wU8 (if s.wasManager then 1 else 0) ++
  wU16 s.nodeAddress ++ wU16 s.networkId ++ wU8 s.lastSequence ++ wU8 s.networkDepth ++
  wU32 s.superframeMs ++ wU8 (UInt8.ofNat s.reservations.length)

/-- Everything the CRC covers: header and reservations. -/
def snapPayload (s : NetworkSnapshot) : Bytes := snapHeader s ++ wList wRes s.reservations

-- mirrors: src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::SaveState
-- mirrors: src/types/storage/snapshot_codec.cpp::SnapshotCodec::Encode
/-- `SnapshotCodec::Encode` (`snapshot_codec.cpp:63-90`). -/
def encode (s : NetworkSnapshot) : Option Bytes :=
  if isValid s then some (snapPayload s ++ wU32 (crc32 (snapPayload s))) else none

-- mirrors: src/types/storage/snapshot_codec.cpp::SnapshotCodec::EncodedSize
/-- `SnapshotCodec::EncodedSize` (`snapshot_codec.cpp:27-30`). -/
def encodedSize (s : NetworkSnapshot) : Nat := 17 + s.reservations.length * 3 + 4

/-! ## Decode -/

/-- Reader of one reservation (`snapshot_codec.cpp:125-130`). -/
def pRes : P Reservation := do
  let a ← u16
  let i ← u8
  pure ⟨a, i⟩

/-- The header reads of `SnapshotCodec::Decode` (`snapshot_codec.cpp:98-115`).
Returns the snapshot without reservations and the reservation count.
`(flags & ~kFlagWasNetworkManager) != 0` rejects the blob. -/
def pSnapHeader : P (NetworkSnapshot × UInt8) := do
  let magic ← u32
  let version ← u8
  P.guard (magic == kSnapMagic && version == kSnapVersion)
  let flags ← u8
  P.guard ((flags &&& 0xFE) == 0)
  let node ← u16
  let net ← u16
  let seq ← u8
  let depth ← u8
  let sf ← u32
  let count ← u8
  pure (⟨node, (flags &&& 1) != 0, net, seq, depth, sf, []⟩, count)

-- mirrors: src/types/storage/snapshot_codec.cpp::SnapshotCodec::Decode
/-- `SnapshotCodec::Decode` up to and including the CRC check
(`snapshot_codec.cpp:92-135`). -/
def decodeRaw (data : Bytes) : Option NetworkSnapshot :=
  if data.length < 21 then none else
  match pSnapHeader data with
  | none => none
  | some ((s, count), rest) =>
    if data.length != 17 + count.toNat * 3 + 4 then none else
    match rList pRes count.toNat rest with
    | none => none
    | some (res, rest2) =>
      match u32 rest2 with
      | none => none
      | some (crc, _) =>
        if crc != crc32 (data.take (17 + count.toNat * 3)) then none
        else some ⟨s.nodeAddress, s.wasManager, s.networkId, s.lastSequence, s.networkDepth,
          s.superframeMs, res⟩

-- mirrors: src/types/storage/snapshot_codec.cpp::SnapshotCodec::Decode
/-- `SnapshotCodec::Decode` (`snapshot_codec.cpp:92-140`): the content rules
are checked last. -/
def decode (data : Bytes) : Option NetworkSnapshot :=
  match decodeRaw data with
  | none => none
  | some s => if isValid s then some s else none

/-! ## Properties -/

theorem wRes_length (r : Reservation) : (wRes r).length = 3 := rfl

theorem snapHeader_length (s : NetworkSnapshot) : (snapHeader s).length = 17 := rfl

theorem snapPayload_length (s : NetworkSnapshot) :
    (snapPayload s).length = 17 + s.reservations.length * 3 := by
  simp only [snapPayload, List.length_append, snapHeader_length]
  rw [wList_length_const wRes 3 _ (fun a _ => wRes_length a)]; omega

/-- The blob has exactly the declared size. -/
theorem encode_length (s : NetworkSnapshot) (b : Bytes) (h : encode s = some b) :
    b.length = encodedSize s := by
  unfold encode at h
  split at h
  · injection h with h; subst h
    simp [snapPayload_length, encodedSize]
  · cases h

/-- Largest blob: 783 bytes. It fits `RtcStateStore::kCapacity` (4096,
`rtc_state_store.hpp:36`) with room to spare. -/
theorem encode_fits_rtc (s : NetworkSnapshot) (b : Bytes) (h : encode s = some b) :
    b.length ≤ 783 ∧ b.length ≤ 4096 := by
  have hl := encode_length s b h
  unfold encode at h
  split at h
  · rename_i hv
    simp only [isValid, Bool.and_eq_true, decide_eq_true_eq] at hv
    simp only [encodedSize] at hl; omega
  · cases h

theorem pRes_wRes (r : Reservation) (rest : Bytes) : pRes (wRes r ++ rest) = some (r, rest) := by
  simp [pRes, wRes, List.append_assoc]

/-- Round trip: every valid snapshot decodes to itself. -/
theorem decode_encode (s : NetworkSnapshot) (b : Bytes) (h : encode s = some b) :
    decode b = some s := by
  have hlen := encode_length s b h
  unfold encode at h
  split at h
  case isFalse => cases h
  case isTrue hv =>
  injection h with h; subst h
  have hv' := hv
  simp only [isValid, Bool.and_eq_true, decide_eq_true_eq] at hv'
  obtain ⟨⟨⟨_, hn⟩, _⟩, _⟩ := hv'
  have hcount : (UInt8.ofNat s.reservations.length).toNat = s.reservations.length := by
    simp only [UInt8.toNat_ofNat']; omega
  have hflag : (((if s.wasManager then (1 : UInt8) else 0) &&& 0xFE) == 0) = true := by
    cases s.wasManager <;> decide
  have hflag2 : bne ((if s.wasManager then (1 : UInt8) else 0) &&& 1) 0 = s.wasManager := by
    cases s.wasManager <;> decide
  have hhdr : pSnapHeader (snapPayload s ++ wU32 (crc32 (snapPayload s))) =
      some (({ s with reservations := [] }, UInt8.ofNat s.reservations.length),
        wList wRes s.reservations ++ wU32 (crc32 (snapPayload s))) := by
    simp [pSnapHeader, snapPayload, snapHeader, List.append_assoc, hflag, hflag2]
  have htake : (snapPayload s ++ wU32 (crc32 (snapPayload s))).take
      (17 + s.reservations.length * 3) = snapPayload s := by
    rw [← snapPayload_length s]; simp
  have hu : u32 (wU32 (crc32 (snapPayload s))) = some (crc32 (snapPayload s), []) := by
    have := u32_wU32 (crc32 (snapPayload s)) []; simpa using this
  simp only [encodedSize] at hlen
  have hlt : ¬ ((snapPayload s ++ wU32 (crc32 (snapPayload s))).length < 21) := by omega
  have hne : ((snapPayload s ++ wU32 (crc32 (snapPayload s))).length !=
      17 + s.reservations.length * 3 + 4) = false := by
    rw [hlen]; simp
  have hres := rList_wList wRes pRes s.reservations (fun a _ rest => pRes_wRes a rest)
    (wU32 (crc32 (snapPayload s)))
  unfold decode decodeRaw
  simp only [hlt, hhdr, hne, hcount, hres, hu, htake, bne_self_eq_false, Bool.false_eq_true,
    ↓reduceIte]
  show (if isValid s = true then some s else none) = some s
  simp only [hv, ↓reduceIte]

/-- Arbitrary bytes: whatever `Decode` accepts satisfies the content rules. -/
theorem decode_isValid (b : Bytes) (s : NetworkSnapshot) (h : decode b = some s) :
    isValid s = true := by
  unfold decode at h
  split at h
  · cases h
  · split at h
    · injection h with h; subst h; assumption
    · cases h

theorem rList_length {α : Type} (r : P α) (n : Nat) (s : Bytes) (l : List α) (rest : Bytes)
    (h : rList r n s = some (l, rest)) : l.length = n := by
  induction n generalizing s l with
  | zero => simp [rList] at h; simp [h.1.symm]
  | succ n ih =>
    simp only [rList, P.bind_apply, P.pure_apply] at h
    split at h
    · cases h
    · split at h
      · cases h
      · rename_i t s'' ht
        injection h with h; injection h with h1 h2; subst h1; subst h2
        simp [ih _ _ ht]

/-- An accepted blob has exactly the length its reservation count announces. -/
theorem decode_length (b : Bytes) (s : NetworkSnapshot) (h : decode b = some s) :
    b.length = 21 + 3 * s.reservations.length := by
  unfold decode at h
  split at h
  · cases h
  · rename_i s' hraw
    split at h
    case isFalse => cases h
    case isTrue =>
    injection h with h; subst h
    unfold decodeRaw at hraw
    split at hraw
    · cases hraw
    · split at hraw
      · cases hraw
      · split at hraw
        · cases hraw
        · rename_i hlen
          split at hraw
          · cases hraw
          · rename_i res rest2 hres
            split at hraw
            · cases hraw
            · split at hraw
              · cases hraw
              · injection hraw with hraw; subst hraw
                have := rList_length _ _ _ _ _ hres
                simp only [this]
                simp at hlen; omega

/-- The reservation count is byte 16 of the blob. -/
theorem pSnapHeader_count (b : Bytes) (s : NetworkSnapshot) (c : UInt8) (rest : Bytes)
    (h : pSnapHeader b = some ((s, c), rest)) : b[16]? = some c := by
  simp only [pSnapHeader, P.bind_eq_some, P.pure_eq_some, P.guard_eq_some] at h
  obtain ⟨_, s1, h1, _, s2, h2, _, s3, ⟨_, h3⟩, _, s4, h4, _, s5, ⟨_, h5⟩, _, s6, h6, _, s7, h7,
    _, s8, h8, _, s9, h9, _, s10, h10, c', s11, h11, h12, _⟩ := h
  obtain ⟨_, _, _, _, rfl⟩ := u32_inv h1
  have := u8_inv h2; subst this; subst h3
  have := u8_inv h4; subst this; subst h5
  obtain ⟨_, _, rfl⟩ := u16_inv h6
  obtain ⟨_, _, rfl⟩ := u16_inv h7
  have := u8_inv h8; subst this
  have := u8_inv h9; subst this
  obtain ⟨_, _, _, _, rfl⟩ := u32_inv h10
  have := u8_inv h11; subst this
  simp

/-- An accepted blob announces its own length in byte 16. -/
theorem decode_count (b : Bytes) (s : NetworkSnapshot) (h : decode b = some s) :
    ∃ c : UInt8, b[16]? = some c ∧ b.length = 21 + 3 * c.toNat := by
  unfold decode at h
  split at h
  · cases h
  · rename_i s' hraw
    unfold decodeRaw at hraw
    split at hraw
    · cases hraw
    · split at hraw
      · cases hraw
      · rename_i hdr cnt rest hh
        split at hraw
        · cases hraw
        · rename_i hlen
          refine ⟨cnt, pSnapHeader_count _ _ _ _ hh, ?_⟩
          simp at hlen; omega

/-- Truncation: no proper prefix of an accepted blob is accepted. This does
not rely on the CRC. -/
theorem truncated_rejected (b : Bytes) (s : NetworkSnapshot) (n : Nat)
    (h : decode b = some s) (hn : n < b.length) : decode (b.take n) = none := by
  cases hd : decode (b.take n) with
  | none => rfl
  | some s' =>
    exfalso
    obtain ⟨c, hc, hl⟩ := decode_count b s h
    obtain ⟨c', hc', hl'⟩ := decode_count _ s' hd
    have hlen : (b.take n).length = n := by simp; omega
    have h16 : 16 < n := by omega
    rw [List.getElem?_take_of_lt h16] at hc'
    rw [hc] at hc'
    injection hc' with hc'; subst hc'
    omega

/-- Extension: no blob that extends an accepted blob with extra bytes is
accepted. -/
theorem extended_rejected (b x : Bytes) (s : NetworkSnapshot)
    (h : decode b = some s) (hx : x ≠ []) : decode (b ++ x) = none := by
  cases hd : decode (b ++ x) with
  | none => rfl
  | some s' =>
    exfalso
    obtain ⟨c, hc, hl⟩ := decode_count b s h
    obtain ⟨c', hc', hl'⟩ := decode_count _ s' hd
    rw [List.getElem?_append_left (by omega)] at hc'
    rw [hc] at hc'
    injection hc' with hc'; subst hc'
    have : x.length = 0 := by simp at hl'; omega
    exact hx (List.eq_nil_of_length_eq_zero this)

end LoRaMesher.Persist
