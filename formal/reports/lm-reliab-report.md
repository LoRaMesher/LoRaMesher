# LoRaMesher 2.0 model: reliable delivery, de-duplication and queues

Audited commit: 6f8ef0a (upstream main). Lean files: `LoRaMesher/Reliab/` (8 modules,
about 2000 lines, no `sorry`, no `native_decide`, no new axiom, no warning,
`lake build LoRaMesher` passes, the audit in `Audit.lean` checks every declaration).

Short verdict: two bugs that a normal application can trigger (an oversized broadcast
that blocks the TX queue for ever, and a reliable group message that is acknowledged
and never delivered), one bug that needs a thread race, and six fragile assumptions,
most of them consequences of the 8-bit sequence numbers. The core mechanisms (window
arithmetic, retry bound, timers, RTT arithmetic, TTL) are proven correct under
stated hypotheses.

## 1. What was modelled

| C++ | Lean | File |
|---|---|---|
| `utils::TimeReached` (time_utils.hpp:26-28) | `timeReached`, `toS32` | Time.lean |
| `HasRttSample`, `AddRttSample`, `ComputeRto` (rtt_estimator.hpp:23-71) | `hasRttSample`, `addRttSample`, `computeRto` | Rtt.lean |
| `ReliableMessaging::MaxReliableTimeout` (reliable_messaging.cpp:310-319) | `maxReliableTimeout` | Rtt.lean |
| backoff in `ReliableDelivery::Attempt` (reliable_delivery.cpp:123-129) | `backoff` | Rtt.lean |
| `MessageCache` `NextSeq`, `RecordLocked`, `ContainsLocked`, `RecordIfNew`, `Reset` (message_cache.hpp:34-144) | `nextSeq`, `seqAfter`, `Cache.record`, `Cache.contains`, `Cache.recordIfNew`, `Cache.empty` | Cache.lean |
| `DeliveryWindows::Accept`, `Start` for one stream (delivery_windows.cpp:24-56, 138-142) | `Stream.accept`, `Stream.touch`, `Stream.acceptCore`, `Stream.start`, `restarted` | Windows.lean |
| `DeliveryWindows::Find`, `Allocate`, `Accept` on the table (delivery_windows.cpp:14-57, 112-136) | `Windows.find`, `allocIdx`, `Windows.accept` | WindowsDefects.lean |
| reliable part of `ReliableMessaging::ProcessGroupMessage` (reliable_messaging.cpp:241-264) | `processGroup` | WindowsDefects.lean |
| `ReliableDelivery::Attempt`, `Tick` (reliable_delivery.cpp:93-134, 168-188) | `attempt`, `tick` | Delivery.lean |
| `PendingSeqSpan`, `AllocateMessageSeq` (reliable_delivery.cpp:285-296, reliable_messaging.cpp:417-424) | `pendingSeqSpan`, `allocateSeq` | Delivery.lean |
| `FindEntry`, duplicate test of `Track` (reliable_delivery.cpp:25-32, 63-66) | `findEntry`, `track` | Delivery.lean |
| `MessageQueueService::AddMessageToQueue`, `ExtractMessageOfType` (message_queue_service.cpp:20-84) | `enqueue`, `extract` | Queue.lean |
| `LoRaMeshProtocol::TrySendGuardedMessage` (lora_mesh_protocol.cpp:1424-1450) | `txSlot`, `txSlots` | Queue.lean |
| size tests of `SendData`, `SendBroadcast` (network_service.cpp:2445-2457, 2630-2667) | `sendData`, `sendBroadcast` | Queue.lean |
| `DataMessage::CreateForwarded`, `GroupMessage::CreateForwarded` | `forwardedTtl`, `forwardN` | Forward.lean |
| `ProcessDataMessage` with `ForwardDataMessage` (network_service.cpp:2296-2426) | `dataAction` | Forward.lean |
| `ProcessBroadcastMessage`, flood part of `ProcessGroupMessage` | `floodAction` | Forward.lean |
| `HopsFromTtl` (network_service.cpp:2524-2534) | `hopsFromTtl` | Forward.lean |

Left out: threads and mutexes (one race is modelled by hand as an interleaving),
payload bytes, the outcome callback batch, group membership tables, the group
acknowledgement windows of `ReliableMessaging` (argued by reading, section 4),
`GetPending` / `Restore` / snapshot code (persistence component), the wire codecs,
the routing table behind `FindNextHop`, radio loss.

Issue #148 confirmed in one line: `IsReadyToSend()` refuses at `queue size >= data
slots` (lora_mesh_protocol.cpp:763) while `AddMessageToQueue` refuses at
`max_queue_size_` (message_queue_service.cpp:37). Not reported again.

## 2. Properties proven

Timers (Time.lean)
- `deadline_reached_iff_elapsed`: a deadline `now + delay` is reached exactly when
  `delay` ms have elapsed, for any clock value, across the 32-bit wrap. Hypotheses:
  delay and elapsed time below 2^31 ms.
- `deadline_not_reached_at_once`: a delay of 1 to 2^31 - 1 ms is never reached at once.

RTT and timeout (Rtt.lean)
- `addRttSample_srtt_between`, `addRttSample_rttvar_fits`: the 64-bit intermediates fit
  32 bits, no truncation. The new SRTT lies between the old SRTT and the sample.
- `addRttSample_hasSample`: SRTT is never 0 after a sample.
- `computeRto_le_max`, `computeRto_in_bounds`: the timeout is at most `max`, and inside
  `[floor, max]` when `floor <= max`.
- `maxReliableTimeout_ge_floor`: the bound is at least 500 ms, so the previous theorem
  always applies in the firmware.
- `backoff_le_max`, `backoff_ge`: with a bound, the doubled timeout stays at or below it
  and does not shrink.

Duplicate cache (Cache.lean). The key is exactly `(source address, 8-bit sequence)`.
- `contains_record_other`, `two_sources_same_seq`: recording one key never makes another
  key appear. Two sources with the same sequence value do not collide.
- `recordIfNew_false_iff`: "duplicate" is answered exactly when the key is cached.
- `duplicate_detected_within_31`: a recorded pair is still a duplicate after up to 31
  further records.
- `forgotten_after_32`: after 32 records of other keys the pair is forgotten.
- `seqAfter_256`: the counter repeats every 256 packets.

Delivery windows (Windows.lean). Invariant `Stream.Wf` (bit 0 set), kept by `accept_wf`.
- `accept_false_iff`: exact condition of a "duplicate" verdict: no restart detected and
  the window remembers the sequence. Every false positive is an instance of it.
- `bitTest_eq`: the bit index of `1u << behind` is in range and reads bit `behind`.
- `core_seen`: exact effect of one arrival on what the window remembers.
- `at_most_once_in_window`, `duplicate_rejected_after`: once delivered, a sequence is
  not delivered again after any list of arrivals. Hypotheses (`Keeps`): no detected
  restart, no arrival a full window or more behind, the sequence stays within 31 of the
  highest.
- `accept_next`: the next sequence of a stream is always new, wrap included.
- `accept_touches_one_slot` (WindowsDefects.lean): a message of an existing stream
  changes that stream only. Key of a stream: `(source, unicast or group)`.

Sender (Delivery.lean)
- `tick_decreases`: every due tick of a unicast entry ends it or lowers a budget of at
  most `(retries + 1) * (requeues + 1) + requeues`. Every pending unicast entry is
  removed (acked or failed).
- `tick_sent`, `sends_bounded`: at most `max_retries + 1` attempts leave the node.
- `group_entry_stays`: a group entry is not failed by the timer (it is closed by its
  window, see limits).
- `allocate_keeps_window`: when a sequence is handed out, every unacknowledged message
  of the stream is at most 31 behind it, so retransmissions stay inside the receiver
  window.
- `ack_matches_same_id`, `track_nodup`: an ACK matches only the entry with the same
  source, sequence and destination, and pending ids are pairwise distinct.

Queues (Queue.lean)
- `enqueue_respects_limit`, `enqueue_some`, `extract_fifo`: limit respected, an add
  either reports full or appends, FIFO order. There is no priority in the firmware.
- `txSlot_cases`: without a concurrent producer a TX slot never drops a packet.
- `fixed_queue_drains`, `drains_prefix`: packets that fit leave in order, one per slot.

Forwarding (Forward.lean)
- `forwardedTtl_some`, `forward_bounded`: TTL goes down by exactly one, never wraps from
  0 to 255, a packet with TTL `t` is forwarded fewer than `t` times.
- `destination_never_forwards`: a packet addressed to this node is never forwarded.
- `forward_conditions`: every forward has TTL above 1, is not cached, and does not go
  to the original sender.
- `no_ping_pong`: a packet forwarded once and coming back is dropped (within 31 other
  records).
- `flood_relays_once`, `hopsFromTtl_eq`.

## 3. Defects, most severe first

### D1. `SendBroadcast` accepts a payload above `max_packet_size`, the packet then blocks the TX queue for ever
- Kind: bug.
- C++: `NetworkService::SendBroadcast` (network_service.cpp:2630-2667) has no size test.
  `SendData` has it (2445-2457), `SendGroup` and the reliable sends too
  (reliable_messaging.cpp:171, 471, 531). No test in `LoraMesher::SendBroadcast`
  (loramesher.cpp:190) or `LoRaMeshProtocol::SendBroadcast` (lora_mesh_protocol.cpp:584).
- Trigger: SF10 to SF12 at 125 kHz, where `max_packet_size` is capped to 51
  (radio_configuration.cpp:125-153) and the slot is sized for it
  (network_service.cpp:1762-1776). Call `SendBroadcast` with 60 bytes. It returns
  success (only limit: 251 bytes, broadcast_message.cpp:23). In each TX slot
  `TrySendGuardedMessage` extracts it, `CanFitInSlot` fails
  (lora_mesh_protocol.cpp:1403-1418), and it is put back (1433-1441). For ever.
- Consequence: the packet is never sent and never removed. Each time it is the head of
  the queue a TX slot is lost. The queue is never empty, so a node with one data slot
  gets `kQueueFull` from `IsReadyToSend()` for ever and a member cannot deep-sleep
  (lora_mesh_protocol.cpp:760-766). Only `Stop()` clears it.
- Likelihood: normal operation, one API call, no attacker. Needs a spreading factor
  whose cap is below the payload (SF9: above 105 bytes, SF10 to SF12: above 41 bytes).
- Related: for payloads of 246 to 251 bytes the total size is 256 to 261 and
  `static_cast<uint8_t>(message->GetTotalSize())` (lora_mesh_protocol.cpp:1431) wraps to
  0 to 5, so the fit test is done for a tiny packet. Not modelled, noted for the codec
  component.
- Lean: `defect_oversized_broadcast_accepted`, `defect_unsendable_packet_stays_forever`,
  `defect_unsendable_packet_blocks`, fixed `fixed_oversized_broadcast_refused`,
  `fixed_broadcast_fits`, `fixed_queue_drains` in `LoRaMesher/Reliab/Queue.lean`.
- Fix: in `SendBroadcast`, before allocating the sequence, the same test as `SendData`:
  `if (data.size() + BaseHeader::Size() + BroadcastMessage::kBroadcastFieldsSize > config_.max_packet_size) return kInvalidParameter;`.
  Defence in depth: drop a queued packet whose airtime alone exceeds the slot in
  `TrySendGuardedMessage` (the `toa_ms > slot_duration` branch) instead of re-queuing it.
- GoogleTest sketch: configure `max_packet_size = 51`, reach NORMAL_OPERATION,
  `EXPECT_EQ(service.SendBroadcast(std::vector<uint8_t>(60)).getErrorCode(), kInvalidParameter)`
  and `EXPECT_EQ(queue.GetQueueSize(SlotType::TX), 0)`. Fails today (success, size 1).

### D2. Reliable group message acknowledged by a member and not delivered to it
- Kind: bug (the code breaks the premise its own header states).
- C++: all acknowledged group sends of a node share one sequence counter
  (`AllocateMessageSeq`, reliable_messaging.cpp:400-425). A receiver feeds its window only
  for groups it is a member of (`ProcessGroupMessage`, reliable_messaging.cpp:251-257).
  delivery_windows.hpp:29-31 assumes "a receiver sees every sequence number of the
  stream it is part of". With two groups that is false.
- Trigger: node M is a member of G1 only. Sender S sends an acknowledged message to G1
  (sequence s), then 255 acknowledged messages to G2, then one to G1. Its sequence is
  s again. M: `EnqueueAck` (line 253), then `AcceptReliable` returns false
  (`ahead == 0`, delivery_windows.cpp:36-38), nothing is delivered. The send timestamp
  only went forward, so no restart is seen. The same happens for a gap of 225 to 255
  sends when the matching bit of the window is set.
- Consequence: S reports "delivered by M" for a message M's application never got.
- Likelihood: normal operation with two or more groups of different traffic. For a rare
  group next to a busy one, about 1 message in 256 of the rare group (more when several
  bits of the window are set). Silent.
- Lean: `defect_group_message_acked_not_delivered` (general, any 255 sends to other
  groups), fixed `fixed_group_stream_all_delivered`, in
  `LoRaMesher/Reliab/WindowsDefects.lean`.
- Fix (no wire change): in `ProcessGroupMessage`, call `AcceptReliable(source, kGroup,
  prefix->msg_seq, prefix->send_ts)` for every acknowledged group message that passed
  `RecordIfNew`, member or not. Membership then only decides `EnqueueAck` and delivery
  (`deliver = member && is_new`). Every node hears the flood since it relays it, so the
  window follows the whole stream. Cost: one stream slot per group sender on every node.
- GoogleTest sketch (reliable_messaging_test.cpp): receiver joined to G1. Feed a
  DATA_GROUP with request_acks from S to G1 with msg_seq 7, expect one delivery. Feed 255
  messages to G2 with msg_seq 8..6 (wrapping) and rising link sequences and timestamps.
  Feed one to G1 with msg_seq 7 and a new payload. `EXPECT_EQ(deliveries, 2)`. Fails
  today (1 delivery, 2 ACKs).

### D3. A packet can be destroyed when the put-back races with a send
- Kind: bug, needs a thread race.
- C++: `TrySendGuardedMessage` (lora_mesh_protocol.cpp:1428-1441, same pattern at
  1472-1509) extracts the head, and when it does not fit puts it back with
  `AddMessageToQueue`. Two separate critical sections.
- Trigger: TX queue full (20). Protocol task extracts the head (19 left). Application
  thread calls `SendData` (20 again). Put-back is refused with `kQueueFull`. The
  extracted packet (possibly a forwarded DATA or an ACK of another node) is freed. Only
  a log line.
- Also without any race: the put-back appends at the BACK, so the head is overtaken by
  every queued packet (`defect_requeue_reorders`). Best-effort messages of one flow can
  arrive out of order.
- Likelihood: low. Needs a full queue, a head that does not fit the rest of the slot,
  and a send from another thread in between. Applications that send until the queue is
  full make the first condition common.
- Lean: `defect_requeue_race_drops`, `defect_requeue_reorders`, fixed
  `fixed_requeue_keeps_order` in `LoRaMesher/Reliab/Queue.lean`.
- Fix: add `PeekMessageOfType` and pop only when the packet is sent, under one lock. Or
  a `RequeueFront` that pushes to the front and ignores the limit.
- GoogleTest sketch: queue with limit 2 holding [a, b]. Extract a, add c, try to put a
  back as the slot handler does. Expect a to be in the queue. Fails today (`kQueueFull`).

### D4. A new message dropped as a duplicate after a gap or a sender restart (delivery windows)
- Kind: fragile assumption (8-bit sequence, no ageing).
- C++: `DeliveryWindows::Accept` (delivery_windows.cpp:35-56). Exact condition:
  `accept_false_iff`.
- Triggers: (a) unicast: the destination is unreachable while the sender gives up on
  255 messages in a row (each failed message consumes a sequence), the first message
  after the outage is acknowledged and dropped (`defect_gap_of_256_dropped`). (b) the
  sender cold-starts, draws a random first sequence (reliable_messaging.cpp:439), and
  its clock is not more than `MaxReliableTimeout()` behind the last timestamp the
  receiver saw (for example the previous run was shorter than the new one). The random
  sequence falls on a remembered one with chance `popcount(bitmap) / 256`, up to 1/8,
  and the following messages too until they pass the old highest (example in
  WindowsDefects.lean, `restarted_iff`).
- Consequence: acknowledged, not delivered.
- Likelihood: (a) rare. (b) up to 12.5 % per undetected restart of a sender that had a
  busy stream, undetected whenever the new uptime is not clearly below the old one.
- Fix: needs wire information. A 1-byte stream epoch drawn at boot in the reliable
  prefix (the receiver restarts the stream when it changes), or a 16-bit `msg_seq`.
  Document the limit meanwhile.
- GoogleTest sketch: `Accept(seq 7, ts 5000)` true, then `Accept(seq 7, ts 90000)` for a
  NEW message expected true. Fails today. It cannot pass without the wire change.

### D5. A new best-effort packet dropped as a duplicate (message cache)
- Kind: fragile assumption.
- C++: `MessageCache` (message_cache.hpp): 32 entries, key `(source, 8-bit seq)`, no
  ageing. One counter numbers every packet a node originates.
- Trigger: receiver R records `(A, s)` (a broadcast of A). A then originates 255 packets
  R does not record (unicast DATA routed through others, reliable attempts) while R
  records at most 31 other packets. A's next broadcast has sequence s again:
  `RecordIfNew` false, not delivered, not relayed (network_service.cpp:2609, same for
  group at reliable_messaging.cpp:230, DATA at 2338, forwarding at 2358).
- Likelihood: normal operation at quiet nodes, low rate (cached entries of the source
  divided by 256 per packet, at most 12.5 %). The random start after a cold boot has the
  same chance against the neighbours' caches.
- Also: spec 6.5.2 says continuing at `last_sequence + 32` is "past every number a
  neighbour's duplicate cache may still hold". That holds only if the neighbour recorded
  all of the last 32 packets (spec mismatch, small).
- Lean: `defect_wrapped_sequence_dropped_as_duplicate`, fixed
  `fixed_wrapped_sequence_is_new`, `fixed_recent_duplicate_detected` in
  `LoRaMesher/Reliab/Cache.lean`.
- Fix: store `getTickCount()` with each entry and ignore entries older than the time a
  packet can stay in flight (a few superframes per hop of TTL). 4 more bytes per entry.
- GoogleTest sketch: `cache.Record(A, 5)`, advance the mock clock by one hour,
  `EXPECT_TRUE(cache.RecordIfNew(A, 5))`. Fails today.

### D6. Delivered twice: stream table of 32, stale copy, reordered attempts
- Kind: fragile assumption (documented parts of the design, consequences not stated).
- (a) `defect_stream_table_eviction_redelivers`: the receiver keeps 32 streams
  (delivery_windows.hpp:44), the sender side is sized for 254 peers
  (reliable_messaging.hpp:294). At a sink, 32 other senders between a delivery and its
  retransmission (lost ACK) evict the stream and the message is delivered again. Needs a
  network above 33 nodes with reliable traffic to one sink. Fix: capacity equal to
  `kMaxSeqStreams`, or a per-source table in the routing entry.
- (b) `defect_stale_copy_redelivers`: a copy 32 or more sequences behind restarts the
  stream (delivery_windows.cpp:46-50), which is delivered again and makes every pending
  retransmission be delivered again too. Needs a copy held in a relay queue while 32
  newer messages complete. Fix: drop such a copy (return false, keep the stream) when its
  timestamp is older than `last_ts`.
- (c) `defect_reordered_attempt_redelivers`: an older attempt arriving after a newer one
  with timestamps more than `MaxReliableTimeout()` apart looks like a restart. The
  caller-supplied timeout can be larger than that threshold
  (reliable_messaging.cpp:481-483). Rare.
- All in `LoRaMesher/Reliab/WindowsDefects.lean`.

### D7. A timeout or window above 2^31 ms expires at once
- Kind: fragile assumption (missing input clamp).
- C++: `timeout_override_ms` and `window_ms` go unchanged into `now + delay`
  (reliable_messaging.cpp:483, 573, reliable_delivery.cpp:133), tested with the signed
  `TimeReached`.
- Trigger: `SendReliable(dest, data, {retries 3, timeout_ms UINT32_MAX})`. Every tick
  (100 ms cadence) fires a retry, the message fails after 4 ticks. A group window of
  that size closes at the first tick.
- Likelihood: only with such a value, plausible as "no timeout".
- Lean: `defect_huge_delay_reached_at_once`, fixed
  `fixed_huge_delay_not_reached_at_once` in `LoRaMesher/Reliab/Time.lean`.
- Fix: clamp both to `INT32_MAX` in `SendReliable` / `SendGroupReliable`.
- GoogleTest sketch: track with timeout `0xFFFFFFFF`, advance 100 ms, `Tick()`,
  `EXPECT_EQ(attempts, 1)`. Fails today (2).

## 4. Candidates refuted

- Sequence wrap in the window during continuous traffic: correct (`accept_next`,
  `core_seen`, existing test `WrappedSequenceIsNewAfterAFullCycle`).
- Shift out of range in `bitmap << ahead` or `1u << behind`: both guarded below 32.
- RTT arithmetic overflow, timeout outside bounds: proven absent.
- TTL wrap from 0 to 255, forwarding a packet addressed to this node: proven absent.
- ACK acknowledging another message: needs the same `(seq, dest)` pending twice, which
  `Track` refuses and the 32-span rule prevents.
- Outcome batch overflow (16 entries): at most 8 failures plus 8 window closes per call.
- Unbounded backoff truncation (`unbounded_backoff_wraps`): real in the standalone
  class, not reachable from the firmware, which always sets a bound with backoff.
- Group entry never removed: every tracked group entry has a window with a deadline
  (`SendGroupReliable` registers it first and releases it when `Track` fails,
  `ResumeOpenMessages` refuses a group entry without a free window). Read, not proven.
- Random initial sequence missing on main: it is present at the audited commit
  (network_service.cpp:77-80).
- `SetMaxQueueSize` dropping the oldest entries: only called at configuration.
- A forged or late ACK feeding the RTT estimator: specified behaviour, the timeout stays
  clamped. One absurd sample keeps the timeout at the maximum for about 87 samples.

## 5. Limits of the model

- No concurrency. Mutex correctness is not covered. D3 is a hand-written interleaving.
- `fits` (slot fit test) is abstract. D1 assumes the slot is sized for `max_packet_size`,
  as the auto-calculation does. A manually larger slot hides D1.
- The restart test is modelled for a threshold below 2^31. At or above it the C++
  negation of an `int32_t` is not meaningful.
- Group windows of `ReliableMessaging`, the resume snapshot paths and
  `RecordResponder` are not modelled.
- At-most-once is proven under `Keeps`. Radio loss, relay queue delays and routing are
  outside, they only decide whether its hypotheses hold.
- Probabilities in section 3 are computed by hand from the exact conditions, not proven.
- No C++ was compiled or run. The GoogleTest sketches are not executed.

## 6. Improvement ideas

### I1. Queue an ACK at the front of the TX queue
- Change: `EnqueueAck` (reliable_messaging.cpp:635) uses a front insertion in
  `MessageQueueService` (ACKs only).
- Gain: `gain_ack_first_today` and `gain_ack_first` (Queue.lean). Today an ACK queued
  behind `n` packets is still waiting after `n` TX slots of the acker. At the front it
  leaves in the next TX slot. The sender's round trip drops by `n` TX slots of the acker
  (with one data slot per superframe: `n` superframes, up to 19 with a full queue).
- Cost or risk: data of the acker waits one slot more per ACK. An ACK is 16 bytes and
  there is at most one per reliable packet received, so the delay is bounded.
- How the model led there: the queue model proves that packets leave strictly in order,
  one per TX slot. The RTT model shows the timeout follows the measured round trip
  (`computeRto`). The ACK wait in the FIFO is part of that round trip, so a busy acker
  inflates the sender's timeout and triggers retransmissions that are not needed.

### I2. Send the first queued packet that fits the rest of the slot
- Change: in `TrySendGuardedMessage`, when the head does not fit, look for the first
  queued packet that does, send it, and leave the head in place.
- Gain: `gain_skip_today` and `gain_skip` (Queue.lean). Today a slot whose head does not
  fit sends nothing. With the change it sends one packet, and the head keeps its place.
  One TX slot (one superframe for a node with one data slot) saved each time it happens.
  It also removes D3 and the reordering, since nothing is extracted and put back.
- Cost or risk: a small packet overtakes a large one inside the same queue. A linear
  scan of at most 20 entries under the queue lock.
- How the model led there: `txSlot_cases` lists the only three outcomes of a slot. The
  third one (head put back, nothing sent) is pure loss, and the D3 defects come from the
  same branch. Writing the fixed variant showed that a peek solves both, and that the
  same scan can pick a packet that fits.

## 7. Verification against the firmware

After this report was written, its findings were checked on the C++ of the repository
`LoRaMesher/LoRaMesher`. A finding counts as confirmed once a GoogleTest fails on the real code
for the reason the report gives. The text above is kept as it was written. This section says
what the check confirmed and where the model or the report was inaccurate.

| Finding | Result on the C++ | Issue | Pull request |
|---|---|---|---|
| D1, a broadcast above `max_packet_size` blocks the queue | confirmed, fixed | #179 | #180 |
| D2, a group message is acknowledged without delivery | confirmed by failing tests, no fix yet, needs a design decision | none yet | none |
| D3 (requeue race), D4, D5, D6, D7 and the ideas of section 6 | not checked yet | | |

Where the report was inaccurate:

- D1. The problem on the code is wider than the case the model states. The codec report has
  the detail.
- D2. The trigger as written, with exactly 256 frames, does not reach the defect on the code.
  The duplicate cache blocks it first. The defect appears when the counters misalign.
