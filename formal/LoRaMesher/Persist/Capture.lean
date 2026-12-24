/-
  LoRaMesher.Persist.Capture
  What the firmware puts in a warm restart snapshot, and the address classes
  the codec accepts.

  C++ mirrored: `NetworkService::CaptureSnapshot`
  (`src/protocols/lora_mesh/services/network_service.cpp:711-750`).
-/
import LoRaMesher.Persist.Snapshot

namespace LoRaMesher.Persist

/-! ## CaptureSnapshot -/

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::CaptureSnapshot
/-- The lambda `add_member` (`network_service.cpp:726-739`). `used_indices`
starts with bit 0 set and gets the bit of every reservation added, so
`used_indices.test(index)` is `index == 0` or "some reservation has it". -/
def addMember (node : UInt16) (maxNodes : UInt8) (acc : List Reservation) (c : Reservation) :
    List Reservation :=
  if c.address == node || c.address == 0 || c.address == 0xFFFF ||
      decide (c.slot ≥ maxNodes) || c.slot == 0 || acc.any (fun r => r.slot == c.slot) then acc
  else if acc.any (fun r => r.address == c.address) then acc
  else acc ++ [c]

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::CaptureSnapshot
-- mirrors: src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::SaveState
/-- `NetworkService::CaptureSnapshot`. `tableNodes` are the (address, control
slot) pairs of the routing table in iteration order, `held` the reservations
the manager still holds from an earlier warm restart. A member returns before
the reservations are collected (`network_service.cpp:719-721`). -/
def capture (node : UInt16) (isManager : Bool) (networkId : UInt16) (lastSeq depth : UInt8)
    (superframeMs : UInt32) (maxNodes : UInt8) (tableNodes held : List Reservation) :
    NetworkSnapshot :=
  { nodeAddress := node, wasManager := isManager, networkId := networkId,
    lastSequence := lastSeq, networkDepth := depth, superframeMs := superframeMs,
    reservations :=
      if isManager then (tableNodes ++ held).foldl (addMember node maxNodes) [] else [] }

/-- Invariant of the reservations collected so far. -/
def ResInv (node : UInt16) (acc : List Reservation) : Prop :=
  (∀ r ∈ acc, isUnicastCodec r.address = true ∧ r.address ≠ node ∧ r.slot ≠ 0 ∧ r.slot ≠ 0xFF) ∧
  (acc.map (·.slot)).Nodup ∧ (acc.map (·.address)).Nodup

theorem addMember_inv (node : UInt16) (maxNodes : UInt8) (acc : List Reservation)
    (c : Reservation) (h : ResInv node acc) : ResInv node (addMember node maxNodes acc c) := by
  unfold addMember
  split
  · exact h
  · rename_i h1
    split
    · exact h
    · rename_i h2
      simp only [Bool.or_eq_true, beq_iff_eq, decide_eq_true_eq, List.any_eq_true, not_or,
        not_exists, not_and] at h1 h2
      obtain ⟨⟨⟨⟨⟨hn, h0⟩, hb⟩, hm⟩, hs0⟩, hdup⟩ := h1
      obtain ⟨hall, hns, hna⟩ := h
      refine ⟨?_, ?_, ?_⟩
      · intro r hr
        rcases List.mem_append.mp hr with hr | hr
        · exact hall r hr
        · simp only [List.mem_singleton] at hr; subst hr
          refine ⟨by simp [isUnicastCodec, h0, hb], hn, hs0, ?_⟩
          intro hff
          have : maxNodes.toNat ≤ 255 := by have := maxNodes.toNat_lt; omega
          have h255 : r.slot.toNat = 255 := by rw [hff]; rfl
          exact hm (UInt8.le_iff_toNat_le.mpr (by omega))
      · rw [List.map_append, List.nodup_append]
        refine ⟨hns, by simp, ?_⟩
        intro a ha b hb'
        simp only [List.map_cons, List.map_nil, List.mem_singleton] at hb'
        subst hb'
        obtain ⟨r, hr, rfl⟩ := List.mem_map.mp ha
        exact hdup r hr
      · rw [List.map_append, List.nodup_append]
        refine ⟨hna, by simp, ?_⟩
        intro a ha b hb'
        simp only [List.map_cons, List.map_nil, List.mem_singleton] at hb'
        subst hb'
        obtain ⟨r, hr, rfl⟩ := List.mem_map.mp ha
        exact h2 r hr

theorem foldl_addMember_inv (node : UInt16) (maxNodes : UInt8) (cands acc : List Reservation)
    (h : ResInv node acc) : ResInv node (cands.foldl (addMember node maxNodes) acc) := by
  induction cands generalizing acc with
  | nil => exact h
  | cons c t ih => exact ih _ (addMember_inv node maxNodes acc c h)

/-- Pigeonhole: distinct naturals below `n` are at most `n`. -/
theorem nodup_length_le (n : Nat) (l : List Nat) (hd : l.Nodup) (hb : ∀ x ∈ l, x < n) :
    l.length ≤ n := by
  induction n generalizing l with
  | zero =>
    cases l with
    | nil => simp
    | cons a t => exact absurd (hb a (by simp)) (by omega)
  | succ n ih =>
    have h1 : (l.erase n).length ≤ n := by
      apply ih
      · exact hd.erase n
      · intro x hx
        have hx' := (List.Nodup.mem_erase_iff hd).mp hx
        have := hb x hx'.2
        omega
    have h2 : l.length ≤ (l.erase n).length + 1 := by
      rw [List.length_erase]; split <;> omega
    omega

/-- The loop of `IsValid` accepts every list that meets the invariant. -/
theorem resLoop_of_inv (node : UInt16) (l : List Reservation) (ui : List UInt8)
    (ua : List UInt16)
    (hall : ∀ r ∈ l, isUnicastCodec r.address = true ∧ r.address ≠ node ∧ r.slot ≠ 0 ∧
      r.slot ≠ 0xFF ∧ r.slot ∉ ui ∧ r.address ∉ ua)
    (hs : (l.map (·.slot)).Nodup) (ha : (l.map (·.address)).Nodup) :
    resLoop node ui ua l = true := by
  induction l generalizing ui ua with
  | nil => rfl
  | cons r t ih =>
    obtain ⟨h1, h2, h3, h4, h5, h6⟩ := hall r (by simp)
    simp only [List.map_cons, List.nodup_cons] at hs ha
    unfold resLoop
    simp [h1, h2, h3, h4, h5, h6]
    apply ih
    · intro x hx
      obtain ⟨a1, a2, a3, a4, a5, a6⟩ := hall x (by simp [hx])
      refine ⟨a1, a2, a3, a4, ?_, ?_⟩
      · simp only [List.mem_cons, not_or]
        exact ⟨fun e => hs.1 (List.mem_map.mpr ⟨x, hx, e⟩), a5⟩
      · simp only [List.mem_cons, not_or]
        exact ⟨fun e => ha.1 (List.mem_map.mpr ⟨x, hx, e⟩), a6⟩
    · exact hs.2
    · exact ha.2

theorem inv_length_le (node : UInt16) (acc : List Reservation) (h : ResInv node acc) :
    acc.length ≤ 254 := by
  obtain ⟨hall, hs, _⟩ := h
  have hd : (0 :: acc.map (fun r => r.slot.toNat)).Nodup := by
    rw [List.nodup_cons]
    constructor
    · intro hm
      obtain ⟨r, hr, h0⟩ := List.mem_map.mp hm
      exact (hall r hr).2.2.1 (UInt8.toNat_inj.mp h0)
    · have : acc.map (fun r => r.slot.toNat) = (acc.map (·.slot)).map UInt8.toNat := by simp
      rw [this]
      exact List.Pairwise.map _ (fun a b hab e => hab (UInt8.toNat_inj.mp e)) hs
  have hb : ∀ x ∈ (0 :: acc.map (fun r => r.slot.toNat)), x < 255 := by
    intro x hx
    rcases List.mem_cons.mp hx with rfl | hx
    · omega
    · obtain ⟨r, hr, rfl⟩ := List.mem_map.mp hx
      have h255 := (hall r hr).2.2.2
      have := r.slot.toNat_lt
      have : r.slot.toNat ≠ 255 := fun e => h255 (UInt8.toNat_inj.mp e)
      omega
  have := nodup_length_le 255 _ hd hb
  simp only [List.length_cons, List.length_map] at this
  omega

/-- Whatever the routing table and the held reservations contain, the
snapshot `CaptureSnapshot` builds passes `IsValid`, as long as the node's own
address is not 0 and not broadcast. So `SaveState()` never fails with "Network
state cannot be encoded" on a node with a legal address. -/
theorem capture_valid (node : UInt16) (isManager : Bool) (networkId : UInt16)
    (lastSeq depth : UInt8) (superframeMs : UInt32) (maxNodes : UInt8)
    (tableNodes held : List Reservation) (hnode : isUnicastCodec node = true) :
    isValid (capture node isManager networkId lastSeq depth superframeMs maxNodes
      tableNodes held) = true := by
  cases isManager with
  | false => simp [capture, isValid, hnode, resLoop]
  | true =>
    have hinv := foldl_addMember_inv node maxNodes (tableNodes ++ held) []
      ⟨by simp, by simp, by simp⟩
    have hlen := inv_length_le node _ hinv
    obtain ⟨hall, hs, ha⟩ := hinv
    have hloop := resLoop_of_inv node _ [] []
      (fun r hr => by
        obtain ⟨a1, a2, a3, a4⟩ := hall r hr
        exact ⟨a1, a2, a3, a4, by simp, by simp⟩) hs ha
    simp only [capture, isValid, hnode, Bool.true_and, Bool.true_or, Bool.and_true, ↓reduceIte,
      decide_eq_true_eq, Bool.and_eq_true]
    exact ⟨hlen, hloop⟩

/-- Consequence: the encoder succeeds on every captured snapshot. -/
theorem capture_encodes (node : UInt16) (isManager : Bool) (networkId : UInt16)
    (lastSeq depth : UInt8) (superframeMs : UInt32) (maxNodes : UInt8)
    (tableNodes held : List Reservation) (hnode : isUnicastCodec node = true) :
    ∃ b, encode (capture node isManager networkId lastSeq depth superframeMs maxNodes
      tableNodes held) = some b := by
  simp [encode, capture_valid node isManager networkId lastSeq depth superframeMs maxNodes
    tableNodes held hnode]

/-! ## Spec mismatch: the snapshot codec calls the group range "unicast" -/

/-- `SnapshotCodec::IsValid` accepts a node address in the group range
`[0x8000, 0xFFFE]`, which `IsUnicastAddress` (the definition of PROTOCOL_SPEC
section 1.2.1 and of the configuration validator) rejects. The codec uses its
own helper `IsUnicast` (`snapshot_codec.cpp:21-23`). -/
theorem defect_snapshot_accepts_group_address :
    isValid ⟨0x8000, true, 1, 0, 0, 1000, [⟨0x9000, 1⟩]⟩ = true ∧
    isUnicastAddress 0x8000 = false ∧ isUnicastAddress 0x9000 = false := by decide

/-- The loop with `IsUnicastAddress` in place of the local helper. -/
def resLoopFixed (node : UInt16) : List UInt8 → List UInt16 → List Reservation → Bool
  | _, _, [] => true
  | usedIdx, usedAddr, r :: rs =>
    if !isUnicastAddress r.address || r.address == node then false
    else if r.slot == 0 || r.slot == 0xFF then false
    else if usedIdx.contains r.slot || usedAddr.contains r.address then false
    else resLoopFixed node (r.slot :: usedIdx) (r.address :: usedAddr) rs

/-- `IsValid` with `IsUnicastAddress`. -/
def isValidFixed (s : NetworkSnapshot) : Bool :=
  isUnicastAddress s.nodeAddress &&
  decide (s.reservations.length ≤ 254) &&
  (s.wasManager || s.reservations.isEmpty) &&
  resLoopFixed s.nodeAddress [] [] s.reservations

theorem resLoopFixed_unicast (node : UInt16) (ui : List UInt8) (ua : List UInt16)
    (l : List Reservation) (h : resLoopFixed node ui ua l = true) :
    ∀ r ∈ l, isUnicastAddress r.address = true := by
  induction l generalizing ui ua with
  | nil => simp
  | cons r t ih =>
    unfold resLoopFixed at h
    split at h
    · cases h
    · rename_i h1
      split at h
      · cases h
      · split at h
        · cases h
        · intro x hx
          rcases List.mem_cons.mp hx with rfl | hx
          · simp only [Bool.or_eq_true, Bool.not_eq_true', not_or] at h1
            simpa using h1.1
          · exact ih _ _ h x hx

/-- With the fix every address in an accepted snapshot is a unicast address
in the sense of the specification. -/
theorem fixed_snapshot_accepts_group_address (s : NetworkSnapshot)
    (h : isValidFixed s = true) :
    isUnicastAddress s.nodeAddress = true ∧
    ∀ r ∈ s.reservations, isUnicastAddress r.address = true := by
  simp only [isValidFixed, Bool.and_eq_true] at h
  exact ⟨h.1.1.1, resLoopFixed_unicast _ _ _ _ h.2⟩

end LoRaMesher.Persist
