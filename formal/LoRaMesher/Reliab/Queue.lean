/-
  LoRaMesher.Reliab.Queue
  `MessageQueueService` (src/protocols/lora_mesh/services/
  message_queue_service.cpp) and the TX-slot consumer
  `LoRaMeshProtocol::TrySendGuardedMessage` (src/protocols/
  lora_mesh_protocol.cpp:1424-1450). One queue per slot type, no priorities:
  plain FIFO with a size limit.
-/
import LoRaMesher.Basic

namespace LoRaMesher.Reliab

/-- A queued packet, reduced to its total size on air in bytes
    (`BaseMessage::GetTotalSize()`: 6-byte base header plus payload). -/
abbrev Msg := Nat

-- mirrors: src/protocols/lora_mesh/services/message_queue_service.cpp::MessageQueueService::AddMessageToQueue
/-- `AddMessageToQueue` (message_queue_service.cpp:20-59) for one slot type.
    `none` is the `kQueueFull` result. `max = 0` means no limit. -/
def enqueue (max : Nat) (q : List Msg) (m : Msg) : Option (List Msg) :=
  if max > 0 ∧ q.length ≥ max then none else some (q ++ [m])

-- mirrors: src/protocols/lora_mesh/services/message_queue_service.cpp::MessageQueueService::ExtractMessageOfType
/-- `ExtractMessageOfType` (message_queue_service.cpp:61-84). -/
def extract (q : List Msg) : Option (Msg × List Msg) :=
  match q with
  | [] => none
  | m :: rest => some (m, rest)

/-- The size limit is respected. -/
theorem enqueue_respects_limit (max : Nat) (q q' : List Msg) (m : Msg) (hmax : 0 < max)
    (hq : q.length ≤ max) (h : enqueue max q m = some q') : q'.length ≤ max := by
  unfold enqueue at h
  split at h
  · cases h
  · cases h; simp only [List.length_append, List.length_cons, List.length_nil]; omega

/-- Nothing is lost silently by `AddMessageToQueue`: it either reports
    `kQueueFull` or appends at the back (FIFO), and keeps every older entry. -/
theorem enqueue_some (max : Nat) (q q' : List Msg) (m : Msg)
    (h : enqueue max q m = some q') : q' = q ++ [m] := by
  unfold enqueue at h
  split at h
  · cases h
  · cases h; rfl

/-- FIFO: the oldest entry is extracted first. -/
theorem extract_fifo (max : Nat) (a : Msg) (q q' : List Msg) (m : Msg)
    (h : enqueue max (a :: q) m = some q') : extract q' = some (a, q ++ [m]) := by
  rw [enqueue_some max _ _ m h]; rfl

-- mirrors: src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::TrySendGuardedMessage
/-- One TX slot (`TrySendGuardedMessage`): the head is extracted, sent when
    `CanFitInSlot` holds, otherwise put back with `AddMessageToQueue`, at the
    BACK. Returns the queue, the packet transmitted, and the packet dropped
    when the put-back was refused. `fits` is `CanFitInSlot` at slot start. -/
def txSlot (fits : Msg → Bool) (max : Nat) (q : List Msg) : List Msg × Option Msg × Option Msg :=
  match extract q with
  | none => (q, none, none)
  | some (m, rest) =>
      if fits m then (rest, some m, none)
      else match enqueue max rest m with
        | some q' => (q', none, none)
        | none => (rest, none, some m)

/-- Without a concurrent producer the put-back never fails, and the slot
    changes the queue in one of three ways only. -/
theorem txSlot_cases (fits : Msg → Bool) (max : Nat) (q : List Msg)
    (hq : max = 0 ∨ q.length ≤ max) :
    txSlot fits max q = (q, none, none) ∧ q = [] ∨
    (∃ m rest, q = m :: rest ∧ fits m = true ∧ txSlot fits max q = (rest, some m, none)) ∨
    (∃ m rest, q = m :: rest ∧ fits m = false ∧ txSlot fits max q = (rest ++ [m], none, none)) := by
  cases q with
  | nil => left; exact ⟨rfl, rfl⟩
  | cons m rest =>
    right
    cases hf : fits m with
    | true => left; exact ⟨m, rest, rfl, hf, by simp [txSlot, extract, hf]⟩
    | false =>
      right
      refine ⟨m, rest, rfl, hf, ?_⟩
      have : enqueue max rest m = some (rest ++ [m]) := by
        unfold enqueue
        simp only [List.length_cons] at hq
        split
        · omega
        · rfl
      simp [txSlot, extract, hf, this]

/-- DEFECT (fragile assumption): FIFO order broken. A head that does not fit
    the rest of the slot is moved behind every queued packet, so a later packet
    of the same flow overtakes it. -/
theorem defect_requeue_reorders (fits : Msg → Bool) (a b : Msg) (ha : fits a = false) :
    (txSlot fits 20 [a, b]).1 = [b, a] := by
  simp [txSlot, extract, ha, enqueue]

/-- DEFECT (bug, needs a concurrent send): a packet dropped without any error
    returned to its sender. The extraction and the put-back are two separate
    critical sections. With the queue full, the protocol task extracts the
    head, the application thread queues a packet in between (the queue is full
    again), and the put-back is refused with `kQueueFull`: the extracted packet
    (a forwarded DATA, an ACK) is destroyed. -/
theorem defect_requeue_race_drops (max : Nat) (m c : Msg) (rest : List Msg)
    (hfull : (m :: rest).length = max) :
    ∃ q1, enqueue max rest c = some q1 ∧       -- application thread, after the extraction
      enqueue max q1 m = none := by             -- put-back of the extracted head
  refine ⟨rest ++ [c], ?_, ?_⟩
  · unfold enqueue
    simp only [List.length_cons] at hfull
    split
    · omega
    · rfl
  · unfold enqueue
    simp only [List.length_cons] at hfull
    simp only [List.length_append, List.length_cons, List.length_nil]
    split
    · rfl
    · omega

/-- Fixed variant of the slot: the head is only looked at, and removed when it
    is sent (one critical section, or a push to the front that ignores the
    limit). -/
def txSlotFixed (fits : Msg → Bool) (q : List Msg) : List Msg × Option Msg :=
  match q with
  | [] => (q, none)
  | m :: rest => if fits m then (rest, some m) else (q, none)

/-- Fixed: a slot that sends nothing leaves the queue as it was: same order,
    nothing dropped, whatever another thread appends meanwhile. -/
theorem fixed_requeue_keeps_order (fits : Msg → Bool) (q : List Msg)
    (h : (txSlotFixed fits q).2 = none) : (txSlotFixed fits q).1 = q := by
  cases q with
  | nil => rfl
  | cons m rest =>
    simp only [txSlotFixed] at h ⊢
    split
    · rename_i hf; simp [hf] at h
    · rfl

/-! ### A packet that can never be sent -/

/-- Run `n` TX slots. Returns the queue and the packets transmitted. -/
def txSlots (fits : Msg → Bool) (max : Nat) : Nat → List Msg → List Msg × List Msg
  | 0, q => (q, [])
  | n + 1, q =>
      let r := txSlot fits max q
      let rr := txSlots fits max n r.1
      (rr.1, (match r.2.1 with | some m => [m] | none => []) ++ rr.2)

theorem txSlot_keeps_unsendable (fits : Msg → Bool) (max : Nat) (q : List Msg) (p : Msg)
    (hq : max = 0 ∨ q.length ≤ max) (hp : p ∈ q) (hf : fits p = false) :
    p ∈ (txSlot fits max q).1 ∧ (max = 0 ∨ (txSlot fits max q).1.length ≤ max) := by
  rcases txSlot_cases fits max q hq with ⟨h, _⟩ | ⟨m, rest, hqe, hfm, h⟩ | ⟨m, rest, hqe, _, h⟩
  · rw [h]; exact ⟨hp, hq⟩
  · rw [h]; subst hqe
    simp only [List.mem_cons] at hp
    rcases hp with rfl | hp
    · rw [hf] at hfm; cases hfm
    · refine ⟨hp, ?_⟩
      show max = 0 ∨ rest.length ≤ max
      simp only [List.length_cons] at hq; omega
  · rw [h]; subst hqe
    simp only [List.mem_cons] at hp
    refine ⟨?_, ?_⟩
    · simp only [List.mem_append, List.mem_cons, List.not_mem_nil, or_false]
      rcases hp with rfl | hp
      · right; rfl
      · left; exact hp
    · simpa using hq

/-- DEFECT (bug): a packet that never fits a slot is never removed. It stays in
    the TX queue across any number of TX slots, and every time it is the head
    the slot is spent without a transmission. Nothing drops it: there is no
    age limit and no retry count on queue entries. -/
theorem defect_unsendable_packet_stays_forever (fits : Msg → Bool) (max : Nat) (n : Nat)
    (q : List Msg) (p : Msg) (hq : max = 0 ∨ q.length ≤ max) (hp : p ∈ q)
    (hf : fits p = false) : p ∈ (txSlots fits max n q).1 := by
  induction n generalizing q with
  | zero => exact hp
  | succ n ih =>
    have h := txSlot_keeps_unsendable fits max q p hq hp hf
    exact ih _ h.2 h.1

/-- With that packet alone in the queue the node never transmits again from
    this queue, and the queue is never empty (`IsReadyToSend` reports
    `kQueueFull` for a node with one data slot, and the node cannot deep-sleep,
    lora_mesh_protocol.cpp:760-766). -/
theorem defect_unsendable_packet_blocks (fits : Msg → Bool) (max : Nat) (n : Nat) (p : Msg)
    (hf : fits p = false) : txSlots fits max n [p] = ([p], []) := by
  induction n with
  | zero => rfl
  | succ n ih =>
    have : txSlot fits max [p] = ([p], none, none) := by
      have he : enqueue max [] p = some [p] := by
        unfold enqueue; split
        · rename_i h; simp at h; omega
        · rfl
      simp [txSlot, extract, hf, he]
    simp only [txSlots, this, ih, List.append_nil]

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::SendData
-- mirrors: src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::SendData (via the service)
/-- How such a packet gets in. `NetworkService::SendData`
    (network_service.cpp:2445-2457): the payload plus the 10 header bytes must
    fit `max_packet_size`. -/
def sendData (maxPacket max : Nat) (q : List Msg) (payload : Nat) : Option (List Msg) :=
  if payload + 10 > maxPacket then none else enqueue max q (payload + 10)

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::SendBroadcast
-- mirrors: src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::SendBroadcast (via the service)
/-- `NetworkService::SendBroadcast` (network_service.cpp:2630-2667): the only
    size test is the one of `BroadcastMessage::Create` (payload at most 251
    bytes, broadcast_message.cpp:23). `max_packet_size` is not consulted. -/
def sendBroadcast (max : Nat) (q : List Msg) (payload : Nat) : Option (List Msg) :=
  if payload > 251 then none else enqueue max q (payload + 10)

/-- Fixed variant: the same test as `SendData`. -/
def sendBroadcastFixed (maxPacket max : Nat) (q : List Msg) (payload : Nat) :
    Option (List Msg) :=
  if payload + 10 > maxPacket then none else sendBroadcast max q payload

/-- DEFECT (bug). `SendBroadcast` accepts a payload that `SendData` refuses.
    When the slot is sized for `max_packet_size` (so a larger packet does not
    fit, network_service.cpp:1762-1776 and lora_mesh_protocol.cpp:1403-1407),
    the call returns success and the packet then sits in the TX queue forever. -/
theorem defect_oversized_broadcast_accepted (maxPacket max : Nat) (fits : Msg → Bool)
    (payload : Nat)
    (hslot : ∀ m, m > maxPacket → fits m = false)   -- slot sized for max_packet_size
    (hbig : payload + 10 > maxPacket) (h251 : payload ≤ 251) :
    sendData maxPacket max [] payload = none ∧
    sendBroadcast max [] payload = some [payload + 10] ∧
    ∀ n, txSlots fits max n [payload + 10] = ([payload + 10], []) := by
  refine ⟨by simp [sendData, hbig], ?_, ?_⟩
  · unfold sendBroadcast enqueue
    have : ¬ payload > 251 := by omega
    simp only [this, ↓reduceIte, List.length_nil, List.nil_append]
    split
    · rename_i h; omega
    · rfl
  · intro n
    exact defect_unsendable_packet_blocks fits max n _ (hslot _ hbig)

/-- On numbers: `max_packet_size` 100 (for instance the cap of a slow
    spreading factor), a 150-byte broadcast. -/
example : sendData 100 20 [] 150 = none ∧ sendBroadcast 20 [] 150 = some [160] := by decide

/-- FIXED. With the size test, every packet a node originates fits the slot,
    and a queue of packets that fit drains in order, one per TX slot. -/
theorem fixed_oversized_broadcast_refused (maxPacket max : Nat) (q : List Msg) (payload : Nat)
    (hbig : payload + 10 > maxPacket) : sendBroadcastFixed maxPacket max q payload = none := by
  simp [sendBroadcastFixed, hbig]

theorem fixed_broadcast_fits (maxPacket max : Nat) (q q' : List Msg) (payload : Nat)
    (h : sendBroadcastFixed maxPacket max q payload = some q') :
    q' = q ++ [payload + 10] ∧ payload + 10 ≤ maxPacket := by
  unfold sendBroadcastFixed at h
  split at h
  · cases h
  · rename_i hle
    unfold sendBroadcast at h
    split at h
    · cases h
    · exact ⟨enqueue_some max q q' _ h, by omega⟩

theorem fixed_queue_drains (fits : Msg → Bool) (max : Nat) (q : List Msg)
    (hfit : ∀ m ∈ q, fits m = true) : txSlots fits max q.length q = ([], q) := by
  induction q with
  | nil => rfl
  | cons m rest ih =>
    have hm : fits m = true := hfit m List.mem_cons_self
    have : txSlot fits max (m :: rest) = (rest, some m, none) := by
      simp [txSlot, extract, hm]
    simp only [List.length_cons, txSlots, this,
      ih (fun x hx => hfit x (List.mem_cons_of_mem _ hx))]
    rfl

/-! ### Improvement ideas supported by the model -/

/-- A queue of packets that fit drains its first `q.length` entries in that
    many TX slots and leaves the rest untouched. -/
theorem drains_prefix (fits : Msg → Bool) (max : Nat) (q r : List Msg)
    (hfit : ∀ m ∈ q, fits m = true) : txSlots fits max q.length (q ++ r) = (r, q) := by
  induction q with
  | nil => rfl
  | cons m rest ih =>
    have hm : fits m = true := hfit m List.mem_cons_self
    have : txSlot fits max (m :: (rest ++ r)) = (rest ++ r, some m, none) := by
      simp [txSlot, extract, hm]
    simp only [List.length_cons, List.cons_append, txSlots, this,
      ih (fun x hx => hfit x (List.mem_cons_of_mem _ hx))]
    rfl

/-- IDEA 1, ACK first. Today an ACK is appended behind the `q.length` packets
    already queued (`EnqueueAck`, reliable_messaging.cpp:635), so after that
    many TX slots it is still waiting. -/
theorem gain_ack_first_today (fits : Msg → Bool) (max : Nat) (q : List Msg) (ack : Msg)
    (hfit : ∀ m ∈ q, fits m = true) :
    txSlots fits max q.length (q ++ [ack]) = ([ack], q) :=
  drains_prefix fits max q [ack] hfit

/-- IDEA 1. Queued at the front, the ACK leaves in the very next TX slot: the
    sender's round trip is shorter by `q.length` TX slots of the acker. -/
theorem gain_ack_first (fits : Msg → Bool) (max : Nat) (q : List Msg) (ack : Msg)
    (hack : fits ack = true) : txSlots fits max 1 (ack :: q) = (q, [ack]) := by
  simp [txSlots, txSlot, extract, hack]

/-- Slot handler that sends the first queued packet that fits what is left of
    the slot, and leaves every other packet in place. -/
def txSlotSkip (fits : Msg → Bool) (q : List Msg) : List Msg × Option Msg :=
  match q.find? fits with
  | none => (q, none)
  | some m => (q.erase m, some m)

/-- IDEA 2, no wasted slot. Today, when the head does not fit the rest of the
    slot, nothing is sent in that slot even if the next packet would fit. -/
theorem gain_skip_today (fits : Msg → Bool) (max : Nat) (a b : Msg) (rest : List Msg)
    (ha : fits a = false) : (txSlot fits max (a :: b :: rest)).2.1 = none := by
  simp only [txSlot, extract, ha, Bool.false_eq_true, ↓reduceIte]
  split <;> rfl

/-- IDEA 2. Sending the first packet that fits uses the slot, and the head
    keeps its place for the next slot. -/
theorem gain_skip (fits : Msg → Bool) (a b : Msg) (rest : List Msg)
    (ha : fits a = false) (hb : fits b = true) (hab : a ≠ b) :
    txSlotSkip fits (a :: b :: rest) = (a :: rest, some b) := by
  have hne : (a == b) = false := by simpa using hab
  simp [txSlotSkip, List.find?, ha, hb, List.erase, hne]

end LoRaMesher.Reliab
