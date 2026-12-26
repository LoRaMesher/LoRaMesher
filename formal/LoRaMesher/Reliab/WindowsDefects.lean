/-
  LoRaMesher.Reliab.WindowsDefects
  Where the delivery windows break "delivered at most once" or "a new message
  is never dropped", on concrete inputs, with the fixed variants.
-/
import LoRaMesher.Reliab.Windows
import LoRaMesher.Reliab.Cache

namespace LoRaMesher.Reliab

/-! ## 1. Reliable group message acknowledged and not delivered

The sender numbers ALL its acknowledged group sends from one counter
(`AllocateMessageSeq(group, /*group_stream=*/true)`, reliable_messaging.cpp:
400-425, "one counter shared by all acknowledged group sends"). A receiver
feeds its window only with the messages of groups it is a member of
(`ProcessGroupMessage`, reliable_messaging.cpp:251-257). The window therefore
does not see every sequence of the stream, against the premise written in
delivery_windows.hpp:29-31 ("a receiver sees every sequence number of the
stream it is part of"). -/

/-- One reliable group message as it reaches a node: whether the node is a
    member of its group, the message sequence and the send timestamp. -/
abbrev GroupArrival := Bool × UInt8 × UInt32

-- mirrors: src/protocols/lora_mesh/services/reliable_messaging.cpp::ReliableMessaging::ProcessGroupMessage
/-- Reliable part of `ReliableMessaging::ProcessGroupMessage`
    (reliable_messaging.cpp:241-264) for the stream of one sender. Returns the
    stream, whether an ACK is queued and whether the payload is delivered. -/
def processGroup (regression : UInt32) (st : Stream) (m : GroupArrival) : Stream × Bool × Bool :=
  if m.1 then
    let r := st.accept m.2.1 m.2.2 regression
    (r.1, true, r.2)      -- EnqueueAck, then deliver = AcceptReliable(...)
  else (st, false, false) -- not a member: window untouched, relay only

/-- Fixed variant: the window follows every acknowledged group message of the
    sender that the node hears (every node hears the flood, it relays it).
    Membership only decides the ACK and the delivery. -/
def processGroupFixed (regression : UInt32) (st : Stream) (m : GroupArrival) :
    Stream × Bool × Bool :=
  let r := st.accept m.2.1 m.2.2 regression
  (r.1, m.1, m.1 && r.2)

/-- Run a list of arrivals, collecting (ack, delivered) of each. -/
def runGroup (step : Stream → GroupArrival → Stream × Bool × Bool) :
    Stream → List GroupArrival → Stream × List (Bool × Bool)
  | st, [] => (st, [])
  | st, m :: rest =>
      let r := step st m
      let rr := runGroup step r.1 rest
      (rr.1, r.2 :: rr.2)

/-- The messages a sender puts on its group stream after one with sequence
    `s`: sequences `s+1, s+2, ...`, one per entry of `l` (membership of the
    receiving node in the destination group, send timestamp). -/
def groupStream (s : UInt8) : List (Bool × UInt32) → List GroupArrival
  | [] => []
  | (member, ts) :: rest => (member, s + 1, ts) :: groupStream (s + 1) rest

theorem runGroup_nonmember (regression : UInt32) (st : Stream) (l : List GroupArrival)
    (h : ∀ m ∈ l, m.1 = false) : (runGroup (processGroup regression) st l).1 = st := by
  induction l with
  | nil => rfl
  | cons m rest ih =>
    have hm : m.1 = false := h m List.mem_cons_self
    simp only [runGroup, processGroup, hm, Bool.false_eq_true, ↓reduceIte]
    exact ih (fun x hx => h x (List.mem_cons_of_mem _ hx))

/-- DEFECT (bug). A node that is a member of group G1 only has delivered the
    sender's message with sequence `s`. The sender then sends 255 acknowledged
    messages to other groups (any timestamps) and one more to G1. That message
    carries sequence `s + 256 = s`. The node acknowledges it and does not
    deliver it: the sender reports "delivered" for a message the application
    never received. -/
theorem defect_group_message_acked_not_delivered (regression : UInt32) (st : Stream)
    (others : List GroupArrival) (hlen : others.length = 255)
    (hother : ∀ m ∈ others, m.1 = false) (ts : UInt32)
    (hr : restarted st ts regression = false) :
    let seq := st.highest + UInt8.ofNat (others.length + 1)   -- 256 sends later
    processGroup regression (runGroup (processGroup regression) st others).1 (true, seq, ts)
      = (st.touch ts, true, false) := by
  intro seq
  have hseq : seq = st.highest := by
    simp only [seq, hlen]
    apply UInt8.toNat_inj.mp; simp
  rw [runGroup_nonmember regression st others hother, hseq]
  have h0 : (st.highest - (st.touch ts).highest).toNat = 0 := by simp
  simp only [processGroup, ↓reduceIte, Stream.accept, hr, Bool.false_eq_true,
    core_dup _ _ ts h0]

/-- The same on numbers: stream of sender 0x0010 at the node holds sequence 7
    (bitmap 1). After 255 sends to other groups the next message to G1 carries
    sequence 7 again, 10 minutes later: ACK queued, nothing delivered. -/
example :
    processGroup 20000 { highest := 7, bitmap := 1, lastTs := 5000 } (true, 7, 605000)
      = ({ highest := 7, bitmap := 1, lastTs := 605000 }, true, false) := by decide

/-- No sender restart is detected along a run of the fixed variant. -/
def Tame (regression : UInt32) : Stream → List GroupArrival → Prop
  | _, [] => True
  | st, m :: rest =>
      restarted st m.2.2 regression = false ∧
      Tame regression (processGroupFixed regression st m).1 rest

/-- FIXED. When the window follows the whole stream, every message of the
    stream that the node hears in order is new, however many messages go to
    other groups in between: each message to a group the node is a member of
    is acknowledged and delivered, each other one is neither. -/
theorem fixed_group_stream_all_delivered (regression : UInt32)
    (l : List (Bool × UInt32)) (st : Stream)
    (ht : Tame regression st (groupStream st.highest l)) :
    (runGroup (processGroupFixed regression) st (groupStream st.highest l)).2
      = l.map (fun m => (m.1, m.1)) := by
  induction l generalizing st with
  | nil => rfl
  | cons m rest ih =>
    obtain ⟨member, ts⟩ := m
    obtain ⟨hr, hrest⟩ := ht
    have hn := accept_next st ts regression hr
    simp only [groupStream, runGroup, processGroupFixed, List.map_cons, hn.1, Bool.and_true]
    simp only [processGroupFixed] at hrest
    have := ih (st.accept (st.highest + 1) ts regression).1 (by rw [hn.2]; exact hrest)
    rw [hn.2] at this
    rw [this]

/-! ## 2. The same window verdict after a gap or a sender restart

`accept_false_iff` gives the exact condition. Two more ways to reach it with a
NEW message, both without any membership mismatch. -/

/-- FRAGILE ASSUMPTION. Unicast stream: the destination was unreachable while
    the sender gave up on 255 messages in a row (each one consumes a sequence
    of the per-destination stream, reliable_messaging.cpp:423). The first
    message that gets through has the sequence of the last one delivered before
    the outage: it is acknowledged and dropped. Any sequence whose bit is set
    in the window does the same after 225 to 255 lost messages. -/
theorem defect_gap_of_256_dropped (st : Stream) (hwf : st.Wf) (ts regression : UInt32)
    (hr : restarted st ts regression = false) :
    (st.accept (st.highest + UInt8.ofNat 256) ts regression).2 = false := by
  have e : st.highest + UInt8.ofNat 256 = st.highest := by
    apply UInt8.toNat_inj.mp; simp
  rw [e, accept_false_iff st hwf]
  refine ⟨hr, ?_⟩
  simpa [Stream.seen, kWindow, Stream.Wf] using hwf

/-- FRAGILE ASSUMPTION. Sender restart that the timestamp test does not see.
    A cold start draws a random first sequence (reliable_messaging.cpp:439,
    444-446) and restarts the tick clock at 0. The receiver takes it for the
    old stream unless the timestamp went BACK by more than the regression
    threshold. Here the previous run of the sender lasted 60 s, the new run is
    90 s old, the random first sequence falls on a remembered one (chance
    `popcount(bitmap) / 256`, up to 1/8): acknowledged, not delivered. -/
example :
    ({ highest := 40, bitmap := 0xFFFFFFFF, lastTs := 60000 } : Stream).accept 23 90000 20000
      = ({ highest := 40, bitmap := 0xFFFFFFFF, lastTs := 90000 }, false) := by decide

/-- The restart test passes exactly when the timestamp went back by more than
    the threshold (threshold below 2^31, as `MaxReliableTimeout()` is in
    practice). A restarted sender whose clock is already past
    `lastTs - regression` is not recognised. -/
theorem restarted_iff (st : Stream) (ts regression : UInt32) :
    restarted st ts regression = true ↔ toS32 (ts - st.lastTs) < - toS32 regression := by
  simp [restarted]

/-! ## 3. Delivered twice -/

/-- FRAGILE ASSUMPTION. A copy that is a full window or more behind restarts
    the stream (delivery_windows.cpp:46-50, documented). The stream then also
    forgets everything else, so a late copy of message 5 (first delivery, 35
    messages ago) is delivered again, and after it the retransmission of
    message 40, already delivered, is delivered again too. -/
theorem defect_stale_copy_redelivers :
    let st : Stream := { highest := 40, bitmap := 0xFFFFFFFF, lastTs := 9000 }
    -- 40 and 5 were delivered: 40 is the highest, 5 left the window
    let r1 := st.accept 5 9100 20000     -- stale copy of 5
    let r2 := r1.1.accept 40 9200 20000  -- retransmission of 40 (its ACK was lost)
    r1.2 = true ∧ r2.2 = true := by decide

/-- FRAGILE ASSUMPTION. Attempts of one message that arrive out of order by
    more than the regression threshold: the late, older attempt looks like a
    sender restart and is delivered a second time. The threshold is the
    receiver's `MaxReliableTimeout()`, the sender's retry spacing can be larger
    (caller-supplied timeout "used unchanged", reliable_messaging.cpp:481-483). -/
theorem defect_reordered_attempt_redelivers :
    let st := Stream.start 9 100000                    -- attempt 2 (sent at 100 s) arrived first
    (st.accept 9 70000 20000).2 = true := by decide    -- attempt 1 (sent at 70 s) arrives late

/-! ## 4. The table of streams: 32 slots, least recently used replaced -/

/-- `DeliveryWindows::Stream` with its table fields. `group` is `StreamKind`. -/
structure Slot where
  valid : Bool
  source : Addr
  group : Bool
  st : Stream
  lastUsed : UInt32
  deriving DecidableEq, Repr

/-- `DeliveryWindows`: `streams_` (32 slots) and `use_clock_`. -/
structure Windows where
  slots : List Slot
  useClock : UInt32
  deriving DecidableEq, Repr

def Slot.free : Slot :=
  { valid := false, source := 0, group := false, st := ⟨0, 0, 0⟩, lastUsed := 0 }

/-- A table after construction: `kCapacity = 32` free slots. -/
def Windows.empty : Windows := { slots := List.replicate 32 Slot.free, useClock := 0 }

-- mirrors: src/protocols/reliability/delivery_windows.cpp::DeliveryWindows::Find
/-- `DeliveryWindows::Find` (delivery_windows.cpp:112-120). -/
def Windows.find (w : Windows) (source : Addr) (group : Bool) : Option Nat :=
  w.slots.findIdx? (fun s => s.valid && s.source == source && s.group == group)

-- mirrors: src/protocols/reliability/delivery_windows.cpp::DeliveryWindows::Allocate
/-- The slot chosen by `DeliveryWindows::Allocate` (delivery_windows.cpp:
    122-132): the first free slot, otherwise the first one with the smallest
    `last_used`. -/
def allocIdx : List Slot → Nat → Nat → UInt32 → Nat
  | [], _, oldest, _ => oldest
  | s :: rest, i, oldest, oldestUsed =>
      if !s.valid then i
      else if s.lastUsed < oldestUsed then allocIdx rest (i + 1) i s.lastUsed
      else allocIdx rest (i + 1) oldest oldestUsed

-- mirrors: src/protocols/reliability/delivery_windows.cpp::DeliveryWindows::Accept
/-- `DeliveryWindows::Accept` (delivery_windows.cpp:14-57). -/
def Windows.accept (w : Windows) (source : Addr) (group : Bool) (seq : UInt8)
    (ts regression : UInt32) : Windows × Bool :=
  match w.find source group with
  | none =>
      let i := allocIdx w.slots 0 0 ((w.slots.headD Slot.free).lastUsed)
      let clock := w.useClock + 1
      ({ slots := w.slots.set i
            { valid := true, source := source, group := group,
              st := Stream.start seq ts, lastUsed := clock },
         useClock := clock }, true)
  | some i =>
      let s := w.slots.getD i Slot.free
      let clock := w.useClock + 1
      let r := s.st.accept seq ts regression
      ({ slots := w.slots.set i { s with st := r.1, lastUsed := clock }, useClock := clock }, r.2)

/-- The key of a stream is (source, kind). A message of an existing stream
    changes that slot only: two sources that use the same sequence value, and
    the unicast and group streams of one source, never interfere. -/
theorem accept_touches_one_slot (w : Windows) (source : Addr) (group : Bool) (seq : UInt8)
    (ts regression : UInt32) (i : Nat) (hf : w.find source group = some i) (j : Nat)
    (hj : j ≠ i) : (w.accept source group seq ts regression).1.slots[j]? = w.slots[j]? := by
  simp only [Windows.accept, hf]
  exact List.getElem?_set_ne (Ne.symm hj)

/-- Two sources, same sequence value, both new. And the copy of each is a
    duplicate. -/
example :
    let w0 := Windows.empty
    let r1 := w0.accept 0x0010 false 7 1000 20000
    let r2 := r1.1.accept 0x0020 false 7 1000 20000
    let r3 := r2.1.accept 0x0010 false 7 1500 20000
    let r4 := r3.1.accept 0x0020 false 7 1500 20000
    (r1.2, r2.2, r3.2, r4.2) = (true, true, false, false) := by decide

/-- Feed one first message from each of `n` other sources (addresses
    0x0100 + k), one sequence each. -/
def feedOthers (w : Windows) : Nat → Windows
  | 0 => w
  | n + 1 =>
      feedOthers (w.accept (0x0100 + UInt16.ofNat n) false 1 2000 20000).1 n

/-- FRAGILE ASSUMPTION: delivered twice at a busy sink. The table keeps 32
    streams, the sender side is sized for 254 peers (`kMaxSeqStreams`,
    reliable_messaging.hpp:294). A sink delivers message 7 of node 0x0010, its
    ACK is lost, then 32 other nodes each deliver one message to the sink
    before the retransmission arrives: the stream of 0x0010 was replaced and
    the retransmission is delivered again. -/
theorem defect_stream_table_eviction_redelivers :
    let r1 := Windows.empty.accept 0x0010 false 7 1000 20000   -- first delivery
    let w := feedOthers r1.1 32                                -- 32 other senders
    r1.2 = true ∧ (w.accept 0x0010 false 7 4000 20000).2 = true := by decide

/-- With at most 31 other senders in between the retransmission is still a
    duplicate. -/
example :
    let r1 := Windows.empty.accept 0x0010 false 7 1000 20000
    let w := feedOthers r1.1 31
    (w.accept 0x0010 false 7 4000 20000).2 = false := by decide

end LoRaMesher.Reliab
