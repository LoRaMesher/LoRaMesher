/-
  LoRaMesher.Persist.Defects
  States the firmware can reach that the resume encoder refuses, and the
  memory budget of the resume blob.

  C++ mirrored: `MessageCache::RecordLocked`, `GetSeenMessages`
  (`src/protocols/lora_mesh/services/message_cache.hpp:93-103, 141-144`),
  the receive path of a broadcast
  (`NetworkService::ProcessBroadcastMessage`, `network_service.cpp:2589-2613`),
  `LoRaMeshProtocol::TryDeepSleep` (`lora_mesh_protocol.cpp:1809-1887`),
  `RtcStateStore::kCapacity` (`rtc_state_store.hpp:36`).
-/
import LoRaMesher.Persist.ResumeFacts

namespace LoRaMesher.Persist

/-! ## A frame with a non-unicast source keeps a member out of deep sleep -/

/-- The duplicate cache as `GetSeenMessages` returns it (oldest first) after
`Record`: the new entry goes last and only the newest 32 are kept
(`MessageCache::kCapacity = 32`). -/
def cacheRecord (cache : List SeenMessage) (m : SeenMessage) : List SeenMessage :=
  (cache ++ [m]).drop ((cache ++ [m]).length - 32)

-- mirrors: src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::TryDeepSleep
/-- `ProcessBroadcastMessage` as far as the cache is concerned
(`network_service.cpp:2603-2613`): the node ignores its own broadcasts and
records every other (source, sequence) pair it has not seen. The source
address is not checked (`BaseMessage::ValidateInputs`,
`src/types/messages/base_message.cpp:143-160`, leaves the address check as a
TODO). -/
def onBroadcast (node : UInt16) (cache : List SeenMessage) (src : UInt16) (seq : UInt8) :
    List SeenMessage :=
  if src == node then cache
  else if cache.contains ⟨src, seq⟩ then cache
  else cacheRecord cache ⟨src, seq⟩

/-- The encoder refuses every snapshot whose duplicate cache holds an entry
from a non-unicast source. -/
theorem encodeResume_none_of_foreign_seen (s : ResumeSnapshot)
    (h : ∃ m ∈ s.seen, isUnicastAddress m.source = false) : encodeResume s = none := by
  obtain ⟨m, hm, hu⟩ := h
  have : isValidResume s = false := by
    cases hv : isValidResume s with
    | false => rfl
    | true =>
      simp only [isValidResume, Bool.and_eq_true, List.all_eq_true] at hv
      have := hv.1.1.1.2 m hm
      rw [hu] at this; cases this
  simp [encodeResume, this]

/-- Same for a delivery window opened by a reliable message from a
non-unicast source (`DeliveryWindows::Accept`,
`src/protocols/reliability/delivery_windows.cpp:14-22`, allocates the stream
without looking at the address). -/
theorem encodeResume_none_of_foreign_delivery (s : ResumeSnapshot)
    (h : ∃ d ∈ s.deliveryStreams, isUnicastAddress d.source = false) : encodeResume s = none := by
  obtain ⟨d, hd, hu⟩ := h
  have : isValidResume s = false := by
    cases hv : isValidResume s with
    | false => rfl
    | true =>
      simp only [isValidResume, Bool.and_eq_true, List.all_eq_true] at hv
      have := (hv.1.1.1.1.1.1.2 d hd).1
      rw [hu] at this; cases this
  simp [encodeResume, this]

/-- Same for a routing table entry whose address is not unicast. -/
theorem encodeResume_none_of_foreign_route (s : ResumeSnapshot)
    (h : ∃ r ∈ s.routes, isUnicastAddress r.destination = false) : encodeResume s = none := by
  obtain ⟨r, hr, hu⟩ := h
  have : isValidResume s = false := by
    cases hv : isValidResume s with
    | false => rfl
    | true =>
      simp only [isValidResume, Bool.and_eq_true, List.all_eq_true] at hv
      have := hv.1.1.1.1.1.1.1.1.1.1.1.1.2 r hr
      rw [hu] at this; cases this
  simp [encodeResume, this]

theorem mem_cacheRecord_self (cache : List SeenMessage) (m : SeenMessage) :
    m ∈ cacheRecord cache m := by
  unfold cacheRecord
  rw [List.drop_append]
  apply List.mem_append_right
  have : (cache ++ [m]).length - 32 - cache.length = 0 := by simp
  rw [this]; simp

/-- After a broadcast from another address the cache holds an entry of that
address. -/
theorem onBroadcast_holds_source (node : UInt16) (cache : List SeenMessage) (src : UInt16)
    (seq : UInt8) (hne : src ≠ node) :
    ∃ m ∈ onBroadcast node cache src seq, m.source = src := by
  unfold onBroadcast
  have : (src == node) = false := by simpa using hne
  simp only [this, Bool.false_eq_true, ↓reduceIte]
  split
  · rename_i hc
    exact ⟨⟨src, seq⟩, by simpa using hc, rfl⟩
  · exact ⟨⟨src, seq⟩, mem_cacheRecord_self _ _, rfl⟩

/-- DEFECT. One received broadcast whose source address is 0, broadcast or in
the group range makes the resume encoder fail, whatever the rest of the
node's state is. `TryDeepSleep` then logs "No deep sleep: the state cannot be
encoded" and the member stays out of deep sleep. -/
theorem defect_foreign_source_blocks_deep_sleep (s : ResumeSnapshot) (src : UInt16) (seq : UInt8)
    (hsrc : isUnicastAddress src = false) (hne : src ≠ s.network.nodeAddress) :
    encodeResume { s with seen := onBroadcast s.network.nodeAddress s.seen src seq } = none := by
  apply encodeResume_none_of_foreign_seen
  obtain ⟨m, hm, hs⟩ := onBroadcast_holds_source s.network.nodeAddress s.seen src seq hne
  exact ⟨m, hm, by rw [hs]; exact hsrc⟩

/-- The same on a concrete state: a member whose snapshot encodes, then one
broadcast from address 0x8001 (group range), sequence 7. -/
def quietMember : ResumeSnapshot :=
  { network := ⟨0x0002, false, 0x1234, 5, 1, 20000, []⟩,
    timing := ⟨100000, 100000000, 130000, 90000, 4, 1000, 20⟩,
    member := ⟨0x0001, 20, 2, 1, 2, 3, 99000, 99000, 60000, ⟨0, 0⟩, ⟨0, 0⟩, 0⟩,
    schedule := ⟨[⟨0, 9, 0xFFFF⟩, ⟨1, 6, 0xFFFF⟩, ⟨2, 7, 0x0002⟩], 2, 2, false⟩,
    routes := [], seqStreams := [], groupNext := none, deliveryStreams := [],
    seen := [⟨0x0001, 9⟩], pending := [] }

theorem defect_foreign_source_example :
    isValidResume quietMember = true ∧
    encodeResume { quietMember with
      seen := onBroadcast 0x0002 quietMember.seen 0x8001 7 } = none := by
  refine ⟨by decide, ?_⟩
  exact defect_foreign_source_blocks_deep_sleep quietMember 0x8001 7 (by decide) (by decide)

/-- The entry leaves the cache only when 32 newer entries have been recorded:
after `k ≤ 31` further records it is still there. The cache has no time
limit (`message_cache.hpp`), so on a quiet network this lasts. -/
theorem foreign_entry_persists (cache : List SeenMessage) (bad : SeenMessage)
    (later : List SeenMessage) (hk : later.length ≤ 31) :
    bad ∈ later.foldl cacheRecord (cacheRecord cache bad) := by
  suffices h : ∀ (later : List SeenMessage) (c pre post : List SeenMessage),
      c = pre ++ bad :: post → post.length + later.length ≤ 31 →
      bad ∈ later.foldl cacheRecord c by
    have hm := mem_cacheRecord_self cache bad
    unfold cacheRecord at hm ⊢
    have hd : (cache ++ [bad]).drop ((cache ++ [bad]).length - 32) =
        cache.drop ((cache ++ [bad]).length - 32) ++ bad :: [] := by
      rw [List.drop_append]
      have : (cache ++ [bad]).length - 32 - cache.length = 0 := by simp
      rw [this]; simp
    exact h later _ _ [] hd (by simpa using hk)
  intro later
  induction later with
  | nil => intro c pre post hc _; simp [hc]
  | cons m t ih =>
    intro c pre post hc hlen
    simp only [List.foldl_cons, List.length_cons] at hlen ⊢
    apply ih (cacheRecord c m) (pre.drop ((c ++ [m]).length - 32)) (post ++ [m])
    · unfold cacheRecord
      subst hc
      have e : (pre ++ bad :: post ++ [m]) = pre ++ (bad :: (post ++ [m])) := by simp
      rw [e, List.drop_append]
      have : (pre ++ bad :: (post ++ [m])).length - 32 - pre.length = 0 := by
        simp only [List.length_append, List.length_cons, List.length_nil]; omega
      rw [this]; simp
    · simp only [List.length_append, List.length_cons, List.length_nil]; omega

/-- The fix on the receive side: a frame whose source is not a unicast
address is dropped before it reaches the cache. -/
def onBroadcastFixed (node : UInt16) (cache : List SeenMessage) (src : UInt16) (seq : UInt8) :
    List SeenMessage :=
  if !isUnicastAddress src then cache else onBroadcast node cache src seq

theorem cacheRecord_length_le (cache : List SeenMessage) (m : SeenMessage)
    (h : cache.length ≤ 32) : (cacheRecord cache m).length ≤ 32 := by
  unfold cacheRecord
  simp only [List.length_drop, List.length_append, List.length_cons, List.length_nil]
  omega

theorem mem_cacheRecord (cache : List SeenMessage) (m x : SeenMessage)
    (h : x ∈ cacheRecord cache m) : x ∈ cache ∨ x = m := by
  unfold cacheRecord at h
  have := List.mem_of_mem_drop h
  simpa using this

/-- FIXED. With the receive-side check, the cache part of the content rules
is an invariant of the receive path: it holds after every broadcast, from any
source, if it held before. -/
theorem fixed_foreign_source_blocks_deep_sleep (node : UInt16) (cache : List SeenMessage)
    (src : UInt16) (seq : UInt8)
    (hlen : cache.length ≤ 32) (hall : ∀ m ∈ cache, isUnicastAddress m.source = true) :
    (onBroadcastFixed node cache src seq).length ≤ 32 ∧
    ∀ m ∈ onBroadcastFixed node cache src seq, isUnicastAddress m.source = true := by
  unfold onBroadcastFixed
  split
  · exact ⟨hlen, hall⟩
  · rename_i hu
    have hu : isUnicastAddress src = true := by simpa using hu
    unfold onBroadcast
    split
    · exact ⟨hlen, hall⟩
    · split
      · exact ⟨hlen, hall⟩
      · refine ⟨cacheRecord_length_le _ _ hlen, ?_⟩
        intro m hm
        rcases mem_cacheRecord _ _ _ hm with h | h
        · exact hall m h
        · subst h; exact hu

/-! ## Memory budget: 50 direct neighbours and the slot table of their network -/

/-- A direct neighbour with link history, as in the firmware test
`FiftyNeighboursFitInRtcMemoryBudget` (`resume_snapshot_codec_test.cpp:284`). -/
def budgetRoute (i : Nat) : Route :=
  { destination := UInt16.ofNat (0x4000 + i), nextHop := UInt16.ofNat (0x4000 + i),
    hopCount := 1, linkQuality := 200, allocatedDataSlots := 2, capabilities := 0,
    advControlSlot := 0xFF, receptionQuality := 200, advNextHop := 0, controlSlot := 0xFF,
    isManager := false, isActive := true, lastSeen := 1000, lastUpdated := 1000,
    stats := { LinkStats.initial with messagesExpected := 10, messagesReceived := 9 },
    srttMs := 0, rttvarMs := 0 }

/-- The population of that test (50 neighbours with history, 50 sequence
streams, 32 delivery windows, 32 cache entries) with one change: the slot
table of a 50 node network. With the default configuration such a network has
at least 50 control slots, 100 data slots, 1 sync slot and 2 discovery slots
(`SlotScheduler::ComputeBandSizes`, `slot_scheduler.cpp:82-133`), 153 slots.
The firmware test uses a 3 slot table. -/
def budgetWitness : ResumeSnapshot :=
  { network := ⟨0x0002, false, 0x1234, 5, 1, 153000, []⟩,
    timing := ⟨100000, 100000000, 130000, 90000, 4, 1000, 153⟩,
    member := ⟨0x0001, 153, 50, 1, 2, 3, 99000, 99000, 60000, ⟨0, 0⟩, ⟨0, 0⟩, 0⟩,
    schedule := ⟨(List.range 153).map (fun i => ⟨UInt16.ofNat i, 3, 0⟩), 50, 2, false⟩,
    routes := (List.range 50).map budgetRoute,
    seqStreams := (List.range 50).map (fun i => ⟨UInt16.ofNat (0x4000 + i), 1⟩),
    groupNext := none,
    deliveryStreams := (List.range 32).map (fun i => ⟨UInt16.ofNat (0x4000 + i), false, 1, 1, 1⟩),
    seen := List.replicate 32 ⟨0x4000, 1⟩, pending := [] }

/-- DEFECT (specification and test). PROTOCOL_SPEC 5.8.4 says "50 direct
neighbours with their statistics fit in the 4 KB `RtcStateStore`". The valid
snapshot above encodes to 4250 bytes. `RtcStateStore::Save` refuses more than
4096, so this member never deep-sleeps. -/
theorem defect_rtc_budget_fifty_neighbours :
    isValidResume budgetWitness = true ∧ budgetWitness.routes.length = 50 ∧
    ∃ b, encodeResume budgetWitness = some b ∧ b.length = 4250 ∧ 4096 < b.length := by
  have hv : isValidResume budgetWitness = true := by decide +kernel
  obtain ⟨b, hb⟩ := encodeResume_isSome budgetWitness hv
  have hl := encodeResume_length _ _ hb
  have hs : resumeEncodedSize budgetWitness = 4250 := by decide +kernel
  exact ⟨hv, by decide, b, hb, by omega, by omega⟩

/-- FIXED (a budget that does hold). Every valid snapshot with at most 40
routes, the largest slot table a beacon can announce (255 slots), a full
duplicate cache and no reliable messaging state fits the store. -/
theorem fixed_rtc_budget (s : ResumeSnapshot) (b : Bytes) (h : encodeResume s = some b)
    (hr : s.routes.length ≤ 40) (hsl : s.schedule.slots.length ≤ 255)
    (hq : s.seqStreams = []) (hd : s.deliveryStreams = []) (hp : s.pending = []) :
    b.length ≤ 4096 := by
  have hv : isValidResume s = true := by
    cases hv : isValidResume s with
    | true => rfl
    | false => simp [encodeResume, hv] at h
  have hl := encodeResume_length s b h
  have hle := resumeEncodedSize_le s hv
  have hseen := (valid_table_sizes s hv).2.2.2.2.1
  simp only [hq, hd, hp, List.length_nil, List.map_nil, List.sum_nil] at hle
  omega

/-! ## A blob the store refuses to load is not erased -/

-- mirrors: src/types/storage/rtc_state_store.cpp::ResetKeepsRtcMemory
/-- `esp_reset_reason()` as `RtcStateStore::Load` sees it
(`rtc_state_store.cpp:34-37`). -/
inductive ResetReason
  | deepSleep
  | software
  | other
deriving DecidableEq, Repr

-- mirrors: src/types/storage/rtc_state_store.cpp::RtcStateStore::Load
/-- `RtcStateStore::Load` (`rtc_state_store.cpp:53-62`). `buf` is the content
of the RTC buffer when it carries a valid marker, `none` otherwise. -/
def rtcLoad (reason : ResetReason) (buf : Option Bytes) : Option Bytes :=
  if reason = .deepSleep ∨ reason = .software then buf else none

-- mirrors: src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::RestoreState
/-- The store side of `LoRaMeshProtocol::RestoreState`
(`lora_mesh_protocol.cpp:826-836`): returns the blob handed to the decoder
and the RTC buffer afterwards. `Clear()` runs only after a successful
`Load()`. -/
def restoreStore (reason : ResetReason) (buf : Option Bytes) : Option Bytes × Option Bytes :=
  match rtcLoad reason buf with
  | none => (none, buf)
  | some b => (some b, none)

/-- DEFECT (fragile assumption). A blob is saved, the node restarts for
another reason (reset pin, watchdog, brownout) and starts cold: the blob stays
in RTC memory. At the next software reset, however much later, `Load` hands
out that old blob and the node applies it. The class comment says "memory
left over from an unrelated reset is never used"
(`rtc_state_store.hpp:22-24`). -/
theorem defect_stale_blob_after_refused_load (b : Bytes) :
    (restoreStore .other (some b)).1 = none ∧
    (restoreStore .software (restoreStore .other (some b)).2).1 = some b := by
  constructor <;> rfl

/-- `RestoreState` with `Clear()` also when `Load()` returns nothing. -/
def restoreStoreFixed (reason : ResetReason) (buf : Option Bytes) :
    Option Bytes × Option Bytes :=
  match rtcLoad reason buf with
  | none => (none, none)
  | some b => (some b, none)

/-- FIXED. Whatever the first start does with the buffer, no later start is
handed a blob that was saved before it: a snapshot is used at the first start
after it was saved, or never. -/
theorem fixed_stale_blob_after_refused_load (r1 r2 : ResetReason) (buf : Option Bytes) :
    (restoreStoreFixed r2 (restoreStoreFixed r1 buf).2).1 = none := by
  cases r1 <;> cases r2 <;> cases buf <;> rfl

/-- The two blob kinds cannot be confused: `RestoreState` dispatches on the
magic, and the two magics differ. -/
theorem magics_distinct : kSnapMagic ≠ kResumeMagic := by decide

end LoRaMesher.Persist
