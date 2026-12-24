/-
  LoRaMesher.Persist.ResumeFacts
  Size of the resume blob against the store capacity, what the content rules
  give the restore path, and the states the encoder refuses.
-/
import LoRaMesher.Persist.ResumeProofs

namespace LoRaMesher.Persist

/-! ## Size -/

theorem wList_length {α : Type} (w : α → Bytes) (l : List α) :
    (wList w l).length = (l.map (fun a => (w a).length)).sum := by
  induction l with
  | nil => simp [wList]
  | cons a t ih =>
    simp only [wList, List.flatMap_cons, List.length_append, List.map_cons, List.sum_cons] at *
    omega

-- mirrors: src/types/storage/resume_snapshot_codec.cpp::RouteSize
/-- `RouteSize` (`resume_snapshot_codec.cpp:164-173`). -/
def routeSize (r : Route) : Nat :=
  22 + (if hasHistory r.stats then 33 else 0) + (if hasRtt r.srttMs r.rttvarMs then 8 else 0)

-- mirrors: src/types/storage/resume_snapshot_codec.cpp::PendingReliableSize
/-- `PendingReliableSize` (`resume_snapshot_codec.cpp:263-271`). -/
def pendingSize (p : Pending) : Nat :=
  29 + p.payload.length + (if isGroupAddress p.destination then 5 + p.responders.length * 2 else 0)

-- mirrors: src/types/storage/resume_snapshot_codec.cpp::ResumeSnapshotCodec::EncodedSize
/-- `ResumeSnapshotCodec::EncodedSize` (`resume_snapshot_codec.cpp:367-381`):
`kPrefixSize = 6`, `kStateSize = 69`, three count bytes, the CRC, two more
count bytes. -/
def resumeEncodedSize (s : ResumeSnapshot) : Nat :=
  6 + encodedSize s.network + 69 + 1 + 1 + 1 + 4 +
  (s.routes.map routeSize).sum + (s.pending.map pendingSize).sum +
  s.schedule.slots.length * 5 + 1 + 1 +
  s.seqStreams.length * 3 + s.deliveryStreams.length * 12 + s.seen.length * 3

theorem wRoute_length (r : Route) : (wRoute r).length = routeSize r := by
  simp only [wRoute, routeSize, List.length_append, wU16_length, wU8_length, wU32_length]
  cases hasHistory r.stats <;> cases hasRtt r.srttMs r.rttvarMs <;> simp [wStats]

theorem wPending_length (p : Pending) : (wPending p).length = pendingSize p := by
  simp only [wPending, pendingSize, List.length_append, wU16_length, wU8_length, wU32_length]
  cases isGroupAddress p.destination
  · simp
  · simp only [↓reduceIte, List.length_append, wU32_length, wU8_length]
    rw [wList_length_const wU16 2 _ (fun a _ => wU16_length a)]; omega

/-- The blob has exactly the size `EncodedSize` declares. -/
theorem encodeResume_length (s : ResumeSnapshot) (b : Bytes) (h : encodeResume s = some b) :
    b.length = resumeEncodedSize s := by
  unfold encodeResume at h
  split at h
  · cases h
  · split at h
    · cases h
    · rename_i nb hnb
      split at h
      · cases h
      · injection h with h; subst h
        have hn := encode_length _ _ hnb
        have e1 : (wList wSlot s.schedule.slots).length = 5 * s.schedule.slots.length :=
          wList_length_const wSlot 5 _ (fun _ _ => rfl)
        have e2 : (wList wSeq s.seqStreams).length = 3 * s.seqStreams.length :=
          wList_length_const wSeq 3 _ (fun _ _ => rfl)
        have e3 : (wList wDelivery s.deliveryStreams).length = 12 * s.deliveryStreams.length :=
          wList_length_const wDelivery 12 _ (fun _ _ => rfl)
        have e4 : (wList wSeen s.seen).length = 3 * s.seen.length :=
          wList_length_const wSeen 3 _ (fun _ _ => rfl)
        have e5 : (wList wRoute s.routes).length = (s.routes.map routeSize).sum := by
          rw [wList_length]; congr 1
          exact List.map_congr_left (fun a _ => wRoute_length a)
        have e6 : (wList wPending s.pending).length = (s.pending.map pendingSize).sum := by
          rw [wList_length]; congr 1
          exact List.map_congr_left (fun a _ => wPending_length a)
        have e7 : (wTiming s.timing).length = 30 := rfl
        have e8 : (wMember s.member).length = 31 := rfl
        have e9 : (wGroup s.groupNext).length = 2 := rfl
        simp only [resumePayload, wBody, List.length_append, wU32_length, wU8_length, wU16_length,
          e1, e2, e3, e4, e5, e6, e7, e8, e9, hn, resumeEncodedSize]
        omega

/-- A member's embedded warm restart blob is 21 bytes: a valid resume
snapshot has no reservations. -/
theorem valid_member_no_reservations (s : ResumeSnapshot) (h : isValidResume s = true) :
    s.network.reservations = [] := by
  simp only [isValidResume, Bool.and_eq_true] at h
  obtain ⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨hn, hm⟩, _⟩, _⟩, _⟩, _⟩, _⟩, _⟩, _⟩, _⟩, _⟩, _⟩, _⟩, _⟩, _⟩, _⟩, _⟩, _⟩,
    _⟩, _⟩, _⟩, _⟩, _⟩ := h
  simp only [isValid, Bool.and_eq_true, Bool.or_eq_true, List.isEmpty_iff] at hn
  simp only [Bool.not_eq_true'] at hm
  rcases hn.1.2 with h1 | h1
  · rw [hm] at h1; cases h1
  · exact h1

/-- The encoder never fails on a snapshot that passes the content rules: the
embedded blob always fits its one byte length. -/
theorem encodeResume_isSome (s : ResumeSnapshot) (h : isValidResume s = true) :
    ∃ b, encodeResume s = some b := by
  have hres := valid_member_no_reservations s h
  have hnv : isValid s.network = true := by
    simp only [isValidResume, Bool.and_eq_true] at h
    exact h.1.1.1.1.1.1.1.1.1.1.1.1.1.1.1.1.1.1.1.1.1.1
  have henc : encode s.network = some (snapPayload s.network ++ wU32 (crc32 (snapPayload s.network))) := by
    simp [encode, hnv]
  have hlen := encode_length _ _ henc
  simp only [encodedSize, hres, List.length_nil] at hlen
  unfold encodeResume
  simp only [h, henc, Bool.not_true, Bool.false_eq_true, ↓reduceIte]
  rw [hlen]
  exact ⟨_, rfl⟩

/-- Upper bound of the blob size from the table sizes alone. -/
theorem resumeEncodedSize_le (s : ResumeSnapshot) (h : isValidResume s = true) :
    resumeEncodedSize s ≤ 105 + 63 * s.routes.length + (s.pending.map pendingSize).sum +
      5 * s.schedule.slots.length + 3 * s.seqStreams.length + 12 * s.deliveryStreams.length +
      3 * s.seen.length := by
  have hres := valid_member_no_reservations s h
  have hr : (s.routes.map routeSize).sum ≤ 63 * s.routes.length := by
    generalize s.routes = l
    induction l with
    | nil => simp
    | cons a t ih =>
      simp only [List.map_cons, List.sum_cons, List.length_cons]
      have : routeSize a ≤ 63 := by
        simp only [routeSize]; split <;> split <;> omega
      omega
  simp only [resumeEncodedSize, encodedSize, hres, List.length_nil]
  omega

/-! ## What the content rules give the restore path -/

/-- The superframe of a valid snapshot has slots of non-zero duration and its
duration fits 32 bits. `SuperframeService::ResumeAt` computes
`total_slots * slot_duration_ms` in 32 bits (`superframe_service.cpp:133`):
with this fact the product does not wrap and is not zero. -/
theorem valid_superframe (s : ResumeSnapshot) (h : isValidResume s = true) :
    s.timing.totalSlots ≠ 0 ∧ s.timing.slotDurationMs ≠ 0 ∧
    s.timing.totalSlots.toNat * s.timing.slotDurationMs.toNat = s.network.superframeMs.toNat ∧
    0 < s.timing.totalSlots.toNat * s.timing.slotDurationMs.toNat ∧
    s.timing.totalSlots.toNat * s.timing.slotDurationMs.toNat < 4294967296 := by
  simp only [isValidResume, Bool.and_eq_true, decide_eq_true_eq, bne_iff_ne, ne_eq] at h
  obtain ⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨_, _⟩, _⟩, _⟩, h1⟩, h2⟩, h3⟩, _⟩, _⟩, _⟩, _⟩, _⟩, _⟩, _⟩, _⟩, _⟩, _⟩, _⟩,
    _⟩, _⟩, _⟩, _⟩, _⟩ := h
  refine ⟨h1, h2, h3, ?_, ?_⟩
  · have a : s.timing.totalSlots.toNat ≠ 0 := fun e => h1 (UInt16.toNat_inj.mp e)
    have b : s.timing.slotDurationMs.toNat ≠ 0 := fun e => h2 (UInt32.toNat_inj.mp e)
    exact Nat.mul_pos (Nat.pos_of_ne_zero a) (Nat.pos_of_ne_zero b)
  · rw [h3]; exact s.network.superframeMs.toNat_lt

/-- Every table of an accepted blob fits the fixed-size array the restore
path copies it into: 256 slots (`SlotScheduler::kMaxSlots`), 32 cache entries
(`MessageCache::kCapacity`), 32 delivery windows, 8 open messages. -/
theorem valid_table_sizes (s : ResumeSnapshot) (h : isValidResume s = true) :
    s.schedule.slots.length ≤ 256 ∧ s.routes.length ≤ 255 ∧ s.seqStreams.length ≤ 254 ∧
    s.deliveryStreams.length ≤ 32 ∧ s.seen.length ≤ 32 ∧ s.pending.length ≤ 8 := by
  simp only [isValidResume, Bool.and_eq_true, decide_eq_true_eq] at h
  obtain ⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨_, _⟩, _⟩, _⟩, _⟩, _⟩, _⟩, a⟩, _⟩, b⟩, _⟩, _⟩, c⟩, _⟩, _⟩, d⟩, _⟩, _⟩,
    e⟩, _⟩, f⟩, _⟩, _⟩ := h
  exact ⟨a, b, c, d, e, f⟩

end LoRaMesher.Persist
