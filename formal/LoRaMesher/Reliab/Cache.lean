/-
  LoRaMesher.Reliab.Cache
  `MessageCache` (src/protocols/lora_mesh/services/message_cache.hpp): the
  per-node 8-bit sequence counter and the 32-entry ring of recently seen
  `(source, seq)` pairs that de-duplicates best-effort DATA, DATA_BROADCAST,
  DATA_GROUP and every forwarded packet.
-/
import LoRaMesher.Reliab.Time

namespace LoRaMesher.Reliab

/-- Key of the duplicate cache: `(source, seq)`, 16 + 8 bits. Destination,
    message type and payload are not part of the key. -/
abbrev Key := Addr × UInt8

/-- `MessageCache::kCapacity`. -/
def cacheCap : Nat := 32

/-- `MessageCache` state: `entries_` (an entry is `none` when `valid` is
    false) and `head_`. Only indices below 32 are used. -/
structure Cache where
  entries : Nat → Option Key
  head : Nat

-- mirrors: src/protocols/lora_mesh/services/message_cache.hpp::MessageCache::Reset
/-- A cache after construction or `Reset()` (message_cache.hpp:84-88). -/
def Cache.empty : Cache := { entries := fun _ => none, head := 0 }

-- mirrors: src/protocols/lora_mesh/services/message_cache.hpp::MessageCache::Record
-- mirrors: src/protocols/lora_mesh/services/message_cache.hpp::MessageCache::RecordLocked
/-- `RecordLocked` (message_cache.hpp:141-144). -/
def Cache.record (c : Cache) (k : Key) : Cache :=
  { entries := fun i => if i = c.head then some k else c.entries i,
    head := (c.head + 1) % cacheCap }

-- mirrors: src/protocols/lora_mesh/services/message_cache.hpp::MessageCache::Contains
-- mirrors: src/protocols/lora_mesh/services/message_cache.hpp::MessageCache::ContainsLocked
/-- `ContainsLocked` (message_cache.hpp:132-139). -/
def Cache.contains (c : Cache) (k : Key) : Bool :=
  (List.range cacheCap).any (fun i => c.entries i == some k)

-- mirrors: src/protocols/lora_mesh/services/message_cache.hpp::MessageCache::RecordIfNew
/-- `RecordIfNew` (message_cache.hpp:68-75): the new cache and `true` when the
    entry was new. -/
def Cache.recordIfNew (c : Cache) (k : Key) : Cache × Bool :=
  if c.contains k then (c, false) else (c.record k, true)

-- mirrors: src/protocols/lora_mesh/services/message_cache.hpp::MessageCache::NextSeq
/-- `NextSeq` (message_cache.hpp:34-37): the counter after the call is also
    the value returned. -/
def nextSeq (last : UInt8) : UInt8 := last + 1

/-- The sequence returned by the `n`-th `NextSeq()` call after `last`. -/
def seqAfter (last : UInt8) : Nat → UInt8
  | 0 => last
  | n + 1 => nextSeq (seqAfter last n)

theorem contains_iff (c : Cache) (k : Key) :
    c.contains k = true ↔ ∃ i, i < cacheCap ∧ c.entries i = some k := by
  simp [Cache.contains]

/-- A recorded entry is in the cache. -/
theorem contains_record_self (c : Cache) (k : Key) (hh : c.head < cacheCap) :
    (c.record k).contains k = true := by
  rw [contains_iff]
  exact ⟨c.head, hh, by simp [Cache.record]⟩

/-- Key uniqueness, no cross-talk: recording `k` never makes another key
    `k'` appear. In particular two sources that use the same sequence value do
    not collide, and one source's two sequence values do not collide. -/
theorem contains_record_other (c : Cache) (k k' : Key) (hne : k' ≠ k)
    (h : (c.record k).contains k' = true) : c.contains k' = true := by
  rw [contains_iff] at h ⊢
  obtain ⟨i, hi, he⟩ := h
  refine ⟨i, hi, ?_⟩
  simp only [Cache.record] at he
  split at he
  · exact absurd (Option.some.inj he).symm hne
  · exact he

/-- `RecordIfNew` answers "duplicate" exactly when the key is cached, and a
    duplicate leaves the cache untouched. -/
theorem recordIfNew_false_iff (c : Cache) (k : Key) :
    (c.recordIfNew k).2 = false ↔ c.contains k = true := by
  unfold Cache.recordIfNew; split <;> simp_all

/-- Two sources with the same sequence value: both are accepted as new. -/
theorem two_sources_same_seq (a b : Addr) (s : UInt8) (hab : b ≠ a) :
    ((Cache.empty.record (a, s)).recordIfNew (b, s)).2 = true := by
  cases h : ((Cache.empty.record (a, s)).recordIfNew (b, s)).2 with
  | true => rfl
  | false =>
    rw [recordIfNew_false_iff] at h
    have h2 := contains_record_other Cache.empty (a, s) (b, s)
      (fun e => hab (Prod.mk.inj e).1) h
    simp [Cache.contains, Cache.empty] at h2

/-- Folding `record` over a list of keys. -/
def Cache.recordAll (c : Cache) (ks : List Key) : Cache := ks.foldl Cache.record c

theorem head_record_lt (c : Cache) (k : Key) : (c.record k).head < cacheCap := by
  simp only [Cache.record, cacheCap]; omega

/-- The entry in slot `i` survives as long as fewer records arrive than the
    ring distance from `head` to `i`. -/
theorem entry_survives (ks : List Key) (c : Cache) (i : Nat) (k : Key)
    (hi : i < cacheCap) (hh : c.head < cacheCap) (he : c.entries i = some k)
    (hd : ks.length ≤ (i + cacheCap - c.head) % cacheCap) :
    (c.recordAll ks).entries i = some k := by
  induction ks generalizing c with
  | nil => exact he
  | cons k' ks ih =>
    simp only [Cache.recordAll, List.foldl_cons]
    simp only [List.length_cons, cacheCap] at hd hi hh
    apply ih
    · exact head_record_lt c k'
    · simp only [Cache.record]
      split
      · rename_i heq; subst heq; omega
      · exact he
    · simp only [Cache.record, cacheCap]; omega

/-- Duplicate detection holds for the 31 records that follow: a `(source,
    seq)` pair that was recorded is still reported as a duplicate after up to
    31 further records of any keys. -/
theorem duplicate_detected_within_31 (c : Cache) (k : Key) (ks : List Key)
    (hh : c.head < cacheCap) (hl : ks.length ≤ 31) :
    ((c.record k).recordAll ks).contains k = true := by
  rw [contains_iff]
  refine ⟨c.head, hh, ?_⟩
  apply entry_survives ks (c.record k) c.head k hh (head_record_lt c k)
  · simp [Cache.record]
  · simp only [Cache.record, cacheCap] at hh ⊢; omega

/-- Slots within `j` positions behind `head` do not hold `k`. -/
def CleanBehind (c : Cache) (k : Key) (j : Nat) : Prop :=
  ∀ i, i < cacheCap → (c.head + (cacheCap - 1) - i) % cacheCap < j → c.entries i ≠ some k

theorem cleanBehind_recordAll (ks : List Key) (c : Cache) (k : Key) (j : Nat)
    (hh : c.head < cacheCap) (hc : CleanBehind c k j) (hne : ∀ k' ∈ ks, k' ≠ k) :
    CleanBehind (c.recordAll ks) k (j + ks.length) := by
  induction ks generalizing c j with
  | nil => simpa [Cache.recordAll] using hc
  | cons k' ks ih =>
    simp only [Cache.recordAll, List.foldl_cons, List.length_cons]
    have := ih (c.record k') (j + 1) (head_record_lt c k') ?_
      (fun x hx => hne x (List.mem_cons_of_mem _ hx))
    · simpa [Cache.recordAll, Nat.add_assoc, Nat.add_comm 1] using this
    · intro i hi hlt
      simp only [Cache.record, cacheCap] at hlt hi hh ⊢
      split
      · intro e; exact hne k' (List.mem_cons_self) (Option.some.inj e)
      · apply hc i hi
        simp only [cacheCap]; omega

/-- Eviction: after 32 records of other keys the pair is forgotten, whatever
    the cache held. A copy of that packet arriving later is taken as new
    (delivered or forwarded a second time). -/
theorem forgotten_after_32 (c : Cache) (k : Key) (ks : List Key)
    (hh : c.head < cacheCap) (hl : ks.length = 32) (hne : ∀ k' ∈ ks, k' ≠ k) :
    (c.recordAll ks).contains k = false := by
  have h := cleanBehind_recordAll ks c k 0 hh (fun _ _ h => absurd h (Nat.not_lt_zero _)) hne
  cases hc : (c.recordAll ks).contains k with
  | false => rfl
  | true =>
    rw [contains_iff] at hc
    obtain ⟨i, hi, he⟩ := hc
    exact absurd he (h i hi (by simp only [hl, cacheCap]; omega))

theorem seqAfter_eq (last : UInt8) (n : Nat) : seqAfter last n = last + UInt8.ofNat n := by
  induction n with
  | zero => simp [seqAfter]
  | succ n ih =>
    simp only [seqAfter, nextSeq, ih]
    apply UInt8.toNat_inj.mp
    simp [UInt8.toNat_add, UInt8.toNat_ofNat']
    omega

/-- The 8-bit counter returns the same value every 256 packets. -/
theorem seqAfter_256 (last : UInt8) (n : Nat) : seqAfter last (n + 256) = seqAfter last n := by
  rw [seqAfter_eq, seqAfter_eq]
  apply UInt8.toNat_inj.mp
  simp [UInt8.toNat_add, UInt8.toNat_ofNat']

/-- DEFECT (fragile assumption): a NEW message dropped as a duplicate.
    Entries never age. A receiver records `(src, seq)` of one packet of `src`,
    then records up to 31 other things while `src` originates 255 packets the
    receiver does not record (unicast DATA routed through other nodes, reliable
    attempts addressed to this node, which use the delivery windows). The 256th
    packet carries the same 8-bit sequence and is a different message, yet
    `RecordIfNew` reports a duplicate: the broadcast, group message or
    best-effort DATA is neither delivered nor forwarded. -/
theorem defect_wrapped_sequence_dropped_as_duplicate (c : Cache) (src : Addr) (last : UInt8)
    (others : List Key) (hh : c.head < cacheCap) (hl : others.length ≤ 31) :
    let first := (src, seqAfter last 1)      -- packet number 1 of `src`
    let later := (src, seqAfter last 257)    -- packet number 257 of `src`, another message
    (((c.record first).recordAll others).recordIfNew later).2 = false := by
  intro first later
  have : later = first := by simp only [first, later, seqAfter_256 last 1]
  rw [this, recordIfNew_false_iff]
  exact duplicate_detected_within_31 c first others hh hl

/-! ### Fixed variant: entries carry the time they were recorded and expire. -/

/-- Cache whose entries carry the tick count at which they were recorded. -/
structure TimedCache where
  entries : Nat → Option (Key × UInt32)
  head : Nat

def TimedCache.record (c : TimedCache) (k : Key) (now : UInt32) : TimedCache :=
  { entries := fun i => if i = c.head then some (k, now) else c.entries i,
    head := (c.head + 1) % cacheCap }

/-- An entry counts only while younger than `ttl` ms (wrap-safe difference). -/
def TimedCache.contains (c : TimedCache) (k : Key) (now ttl : UInt32) : Bool :=
  (List.range cacheCap).any (fun i =>
    match c.entries i with
    | some (k', t) => k' == k && decide ((now - t).toNat < ttl.toNat)
    | none => false)

/-- Fixed: a pair whose every cached record is at least `ttl` old is new. With
    `ttl` set to the time a packet can stay in flight (a few superframes per
    hop of TTL), far below the time a node needs to originate 256 packets, a
    wrapped sequence is no longer taken for a duplicate. -/
theorem fixed_wrapped_sequence_is_new (c : TimedCache) (k : Key) (now ttl : UInt32)
    (hold : ∀ i t, i < cacheCap → c.entries i = some (k, t) → ttl.toNat ≤ (now - t).toNat) :
    c.contains k now ttl = false := by
  cases h : c.contains k now ttl with
  | false => rfl
  | true =>
    simp only [TimedCache.contains, List.any_eq_true, List.mem_range] at h
    obtain ⟨i, hi, hm⟩ := h
    split at hm
    · rename_i k' t he
      simp only [Bool.and_eq_true, beq_iff_eq, decide_eq_true_eq] at hm
      have := hold i t hi (by rw [he, hm.1])
      omega
    · simp at hm

/-- Fixed: a real duplicate inside the lifetime is still detected right after
    it was recorded. -/
theorem fixed_recent_duplicate_detected (c : TimedCache) (k : Key) (t now ttl : UInt32)
    (hh : c.head < cacheCap) (hrecent : (now - t).toNat < ttl.toNat) :
    (c.record k t).contains k now ttl = true := by
  simp only [TimedCache.contains, List.any_eq_true, List.mem_range]
  exact ⟨c.head, hh, by simp [TimedCache.record, hrecent]⟩

end LoRaMesher.Reliab
