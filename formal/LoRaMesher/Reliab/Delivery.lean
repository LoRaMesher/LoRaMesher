/-
  LoRaMesher.Reliab.Delivery
  `ReliableDelivery` (src/protocols/reliability/reliable_delivery.cpp): the
  sender side. Retry budget of one tracked message, and the allocation of
  message sequences that keeps every unacknowledged message inside the
  receiver window.
-/
import LoRaMesher.Reliab.Windows
import LoRaMesher.Reliab.Rtt

namespace LoRaMesher.Reliab

/-- The fields of `ReliableDelivery::PendingEntry` that drive retransmission
    (reliable_delivery.hpp:256-271), with the policy fields used by them. -/
structure Entry where
  retriesLeft : UInt8
  requeue : Bool
  requeueIsRetry : Bool
  consecutiveRequeues : UInt8
  maxConsecutiveRequeues : UInt8
  collectMultiple : Bool
  deriving DecidableEq, Repr

/-- What one call did to the entry. -/
inductive Step where
  | finished          -- `Finish(entry, Outcome::Failed)`: entry erased, outcome reported
  | sent (e : Entry)  -- the host queued an attempt
  | kept (e : Entry)  -- no attempt left the node, entry still tracked
  deriving DecidableEq, Repr

-- mirrors: src/protocols/reliability/reliable_delivery.cpp::ReliableDelivery::Attempt
/-- `ReliableDelivery::Attempt` (reliable_delivery.cpp:93-134), deadlines and
    backoff left out (see `Time` and `Rtt`). `queued` is the result of
    `host_.send_attempt`. -/
def attempt (e : Entry) (isRetry queued : Bool) : Step :=
  if !queued then
    if e.maxConsecutiveRequeues.toNat ≤ e.consecutiveRequeues.toNat then Step.finished
    else Step.kept { e with consecutiveRequeues := e.consecutiveRequeues + 1,
                            requeue := true, requeueIsRetry := isRetry }
  else Step.sent { e with requeue := false, consecutiveRequeues := 0 }

-- mirrors: src/protocols/lora_mesh/services/reliable_messaging.cpp::ReliableMessaging::ProcessReliableTimers (called function)
-- mirrors: src/protocols/reliability/reliable_delivery.cpp::ReliableDelivery::Tick
/-- Body of the loop of `ReliableDelivery::Tick` for an entry whose deadline is
    reached (reliable_delivery.cpp:175-186). -/
def tick (e : Entry) (queued : Bool) : Step :=
  if e.requeue then attempt e e.requeueIsRetry queued
  else if 0 < e.retriesLeft.toNat then
    attempt { e with retriesLeft := e.retriesLeft - 1 } true queued
  else if !e.collectMultiple then Step.finished
  else Step.kept e   -- a group window stays open until its owner closes it

/-- Attempts that can still leave the node. -/
def sendsLeft (e : Entry) : Nat := e.retriesLeft.toNat + (if e.requeue then 1 else 0)

/-- Ticks the entry can still take: decreases at every due tick of a unicast
    entry, whatever the host answers. -/
def budget (e : Entry) : Nat :=
  sendsLeft e * (e.maxConsecutiveRequeues.toNat + 1) +
    (e.maxConsecutiveRequeues.toNat - e.consecutiveRequeues.toNat)

theorem toNat_pred (r : UInt8) (h : 0 < r.toNat) : (r - 1).toNat = r.toNat - 1 := by
  have := r.toNat_lt
  simp only [UInt8.toNat_sub]; simp; omega

theorem toNat_succ (c m : UInt8) (h : c.toNat < m.toNat) : (c + 1).toNat = c.toNat + 1 := by
  have := m.toNat_lt
  simp only [UInt8.toNat_add]; simp; omega

/-- A due tick that queues an attempt spends exactly one of the
    `max_retries + 1` attempts and clears the count of rejected attempts. -/
theorem tick_sent (e e' : Entry) (queued : Bool) (h : tick e queued = Step.sent e') :
    sendsLeft e' + 1 = sendsLeft e ∧
    e'.maxConsecutiveRequeues = e.maxConsecutiveRequeues ∧
    e'.consecutiveRequeues = 0 ∧ e'.collectMultiple = e.collectMultiple := by
  unfold tick attempt at h
  by_cases hq : e.requeue = true
  · cases queued
    · simp only [hq, ↓reduceIte, Bool.not_false] at h; split at h <;> cases h
    · simp only [hq, ↓reduceIte, Bool.not_true, Bool.false_eq_true, Step.sent.injEq] at h
      subst h; simp [sendsLeft, hq]
  · by_cases hr : 0 < e.retriesLeft.toNat
    · cases queued
      · simp only [hq, hr, ↓reduceIte, Bool.not_false, Bool.false_eq_true] at h
        split at h <;> cases h
      · simp only [hq, hr, ↓reduceIte, Bool.not_true, Bool.false_eq_true, Step.sent.injEq] at h
        subst h
        refine ⟨?_, rfl, rfl, rfl⟩
        simp only [sendsLeft, toNat_pred _ hr, hq, Bool.false_eq_true, ↓reduceIte]
        omega
    · simp only [hq, hr, ↓reduceIte, Bool.false_eq_true] at h
      split at h <;> cases h

/-- A due tick of a unicast entry that queues nothing and keeps the entry
    counts one more rejected attempt, below the limit, and spends no attempt. -/
theorem tick_kept (e e' : Entry) (queued : Bool) (hu : e.collectMultiple = false)
    (h : tick e queued = Step.kept e') :
    sendsLeft e' = sendsLeft e ∧
    e'.maxConsecutiveRequeues = e.maxConsecutiveRequeues ∧
    e'.consecutiveRequeues.toNat = e.consecutiveRequeues.toNat + 1 ∧
    e.consecutiveRequeues.toNat < e.maxConsecutiveRequeues.toNat ∧
    e'.collectMultiple = false := by
  unfold tick attempt at h
  by_cases hq : e.requeue = true
  · cases queued
    · simp only [hq, ↓reduceIte, Bool.not_false] at h
      split at h
      · cases h
      · rename_i hlt
        simp only [Step.kept.injEq] at h; subst h
        have hlt' : e.consecutiveRequeues.toNat < e.maxConsecutiveRequeues.toNat := by omega
        refine ⟨?_, rfl, toNat_succ _ _ hlt', hlt', hu⟩
        simp [sendsLeft, hq]
    · simp only [hq, ↓reduceIte, Bool.not_true, Bool.false_eq_true] at h; cases h
  · by_cases hr : 0 < e.retriesLeft.toNat
    · cases queued
      · simp only [hq, hr, ↓reduceIte, Bool.not_false, Bool.false_eq_true] at h
        split at h
        · cases h
        · rename_i hlt
          simp only [Step.kept.injEq] at h; subst h
          have hlt' : e.consecutiveRequeues.toNat < e.maxConsecutiveRequeues.toNat := by omega
          refine ⟨?_, rfl, toNat_succ _ _ hlt', hlt', hu⟩
          simp only [sendsLeft, toNat_pred _ hr, hq, Bool.false_eq_true, ↓reduceIte]
          omega
      · simp only [hq, hr, ↓reduceIte, Bool.not_true, Bool.false_eq_true] at h; cases h
    · simp [hq, hr, hu] at h

/-- RETRIES ARE BOUNDED. A due tick of a unicast entry either ends it (failed)
    or strictly lowers its budget, whatever the host answers: after at most
    `budget e + 1` due ticks the entry is gone, unless an ACK removed it
    earlier. For a message just tracked the budget is at most
    `(max_retries + 1) * (max_consecutive_requeues + 1) + max_consecutive_requeues`. -/
theorem tick_decreases (e e' : Entry) (queued : Bool) (hu : e.collectMultiple = false)
    (h : tick e queued = Step.sent e' ∨ tick e queued = Step.kept e') :
    budget e' < budget e ∧ e'.collectMultiple = false := by
  rcases h with h | h
  · obtain ⟨h1, h2, h3, h4⟩ := tick_sent e e' queued h
    refine ⟨?_, by rw [h4, hu]⟩
    simp only [budget, h2, h3, ← h1, Nat.succ_mul, UInt8.toNat_zero]
    omega
  · obtain ⟨h1, h2, h3, h4, h5⟩ := tick_kept e e' queued hu h
    refine ⟨?_, h5⟩
    simp only [budget, h2, h3, h1]
    omega

/-- At most `max_retries + 1` attempts of a message leave the node: a due tick
    that queues an attempt lowers `sendsLeft` by one (`tick_sent`), and
    `sendsLeft` is `max_retries + 1` when `Track` makes the first attempt. An
    attempt the host refuses is repeated without spending one (`tick_kept`). -/
theorem sends_bounded (e e' : Entry) (queued : Bool) (h : tick e queued = Step.sent e') :
    sendsLeft e' < sendsLeft e := by
  have := (tick_sent e e' queued h).1; omega

/-- A group window is never failed by the timer once its retries are spent: it
    stays until `CloseGroup` (reliable_delivery.cpp:185-186). Its end is the
    window deadline kept by `ReliableMessaging::CloseExpiredGroupWindows`. -/
theorem group_entry_stays (e : Entry) (queued : Bool) (hg : e.collectMultiple = true)
    (hq : e.requeue = false) (hr : e.retriesLeft = 0) : tick e queued = Step.kept e := by
  simp [tick, hq, hr, hg]

/-! ### Sequence allocation -/

-- mirrors: src/protocols/reliability/reliable_delivery.cpp::ReliableDelivery::PendingSeqSpan
/-- `ReliableDelivery::PendingSeqSpan` (reliable_delivery.cpp:285-296) over the
    sequences of the pending messages of one stream. -/
def pendingSeqSpan (pending : List UInt8) (seq : UInt8) : UInt8 :=
  pending.foldl (fun span s => if span < seq - s then seq - s else span) 0

-- mirrors: src/protocols/lora_mesh/services/reliable_messaging.cpp::ReliableMessaging::AllocateMessageSeq
/-- `ReliableMessaging::AllocateMessageSeq` (reliable_messaging.cpp:417-424)
    for a stream whose counter is `next`: the sequence handed out and the new
    counter, or `none` when the stream is busy. -/
def allocateSeq (pending : List UInt8) (next : UInt8) : Option (UInt8 × UInt8) :=
  if (pendingSeqSpan pending next).toNat ≥ kWindow then none else some (next, next + 1)

theorem foldl_span_ge (pending : List UInt8) (seq init : UInt8) :
    init.toNat ≤ (pending.foldl (fun span s => if span < seq - s then seq - s else span) init).toNat
    ∧ ∀ s ∈ pending,
      (seq - s).toNat ≤
        (pending.foldl (fun span s => if span < seq - s then seq - s else span) init).toNat := by
  induction pending generalizing init with
  | nil => simp
  | cons a rest ih =>
    simp only [List.foldl_cons, List.mem_cons, forall_eq_or_imp]
    have h := ih (if init < seq - a then seq - a else init)
    have hstep : init.toNat ≤ (if init < seq - a then seq - a else init).toNat ∧
        (seq - a).toNat ≤ (if init < seq - a then seq - a else init).toNat := by
      split
      · rename_i hlt; have := UInt8.lt_iff_toNat_lt.mp hlt; omega
      · rename_i hlt
        have : ¬ init.toNat < (seq - a).toNat := fun x => hlt (UInt8.lt_iff_toNat_lt.mpr x)
        omega
    exact ⟨by omega, by omega, h.2⟩

/-- THE SENDER KEEPS EVERY UNACKNOWLEDGED MESSAGE INSIDE THE RECEIVER WINDOW.
    When a sequence is handed out, every pending message of the stream is at
    most 31 sequences behind it, so its retransmissions fall in the 32-sequence
    window of `DeliveryWindows` and are not taken for a new stream. -/
theorem allocate_keeps_window (pending : List UInt8) (next seq next' : UInt8)
    (h : allocateSeq pending next = some (seq, next')) :
    seq = next ∧ next' = next + 1 ∧ ∀ s ∈ pending, (seq - s).toNat < kWindow := by
  unfold allocateSeq at h
  split at h
  · cases h
  · rename_i hspan
    simp only [Option.some.injEq, Prod.mk.injEq] at h
    refine ⟨h.1.symm, h.2.symm, ?_⟩
    intro s hs
    have := (foldl_span_ge pending next 0).2 s hs
    rw [← h.1]
    unfold pendingSeqSpan at hspan
    omega

/-! ### Matching an acknowledgement -/

/-- `MessageId` (reliable_delivery.hpp:76-92). -/
structure MessageId where
  source : Addr
  seq : UInt8
  dest : Addr
  deriving DecidableEq, Repr

-- mirrors: src/protocols/lora_mesh/services/reliable_messaging.cpp::ReliableMessaging::ProcessAckMessage
-- mirrors: src/protocols/reliability/reliable_delivery.cpp::ReliableDelivery::FindEntry
/-- `ReliableDelivery::FindEntry` (reliable_delivery.cpp:25-32) over the ids of
    the valid entries. -/
def findEntry (pending : List MessageId) (id : MessageId) : Option MessageId :=
  pending.find? (fun e => e == id)

/-- AN ACK FOR SEQUENCE `s` NEVER ACKNOWLEDGES ANOTHER MESSAGE among the
    pending ones: the entry matched has the same source, sequence and
    destination (the acker for a unicast, the group of the open window for a
    group ACK, reliable_messaging.cpp:676-685). -/
theorem ack_matches_same_id (pending : List MessageId) (id e : MessageId)
    (h : findEntry pending id = some e) : e = id := by
  have := List.find?_some h
  simpa using this

-- mirrors: src/protocols/lora_mesh/services/reliable_messaging.cpp::ReliableMessaging::SendReliable (partial)
-- mirrors: src/protocols/reliability/reliable_delivery.cpp::ReliableDelivery::Track
/-- `Track` refuses an id that is already pending (reliable_delivery.cpp:
    63-66), so the pending ids stay pairwise distinct. -/
def track (pending : List MessageId) (id : MessageId) : Option (List MessageId) :=
  if (findEntry pending id).isSome then none else some (id :: pending)

theorem track_nodup (pending pending' : List MessageId) (id : MessageId)
    (hn : pending.Nodup) (h : track pending id = some pending') : pending'.Nodup := by
  unfold track at h
  split at h
  · cases h
  · rename_i hf
    cases h
    refine List.nodup_cons.mpr ⟨?_, hn⟩
    intro hmem
    apply hf
    simp only [findEntry, List.find?_isSome]
    exact ⟨id, hmem, by simp⟩

end LoRaMesher.Reliab
