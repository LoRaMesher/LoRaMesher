# Reliable Sequence Streams and Group Retries — Design Rationale

Status: **implemented (2026-09-29)** — commits `9c3c00f`, `6d114f6`, `bdebcd8`,
`e613e3b`; PROTOCOL_SPEC §3.2.6 updated. Follows the branch review of
`feature/load-aware-slot-allocation`.

## Problem

One 8-bit per-node counter (`MessageCache::NextSeq`) numbers every packet a node
sends: best-effort DATA, BROADCAST, GROUP, the reliable `msg_seq`, and the fresh
link seq of each retransmission. Reliable delivery is de-duplicated at the
destination in the same 32-entry FIFO `(source, seq)` cache used for link-level
dedup, with no message type and no age.

- **False Delivered.** A quiet receiver D keeps `(S, M)` while S spends 255
  sequence numbers on traffic D never records. S wraps, sends new reliable data
  with `msg_seq = M`, D ACKs it (ACK-before-dedup is intentional, so a lost ACK
  is re-sent) and drops it as a duplicate. S reports `Delivered`; the app never
  sees the data.
- **Best-effort loss.** D records the reliable `msg_seq` in the link cache, so a
  later best-effort DATA/BROADCAST/GROUP from S whose link seq equals it is
  dropped.
- **Why not an age bound.** The retry lifetime is ~(10h+1) superframes with
  backoff, or any length with a caller `timeout_ms`; S can wrap inside it. No
  age bound both outlives every retransmission and expires before a wrap.

`GroupSendOptions.max_retries` is accepted but never used:
`ReliableDelivery::Tick` skips group (`collect_multiple`) entries. Re-flooding
safely needs a delivery dedup that is independent of the link seq, which is the
same mechanism the fix above introduces.

## Design (no wire-format change)

### Sequence streams at the sender
- The node-wide counter numbers **link packets only**. Every attempt of a
  reliable message, including the first, takes a fresh link seq, so relays
  forward each attempt.
- `msg_seq` comes from a **stream**: one counter per unicast destination, and
  one shared counter for all acknowledged group sends (the ACK payload carries
  no group address, so group ACKs are matched by `was_group` + seq).
- The stream table holds every possible peer (254 entries, ~760 B) with no
  eviction: losing a sender counter risks a false `Delivered`. New streams start
  at a random value.
- **Span guard.** A new message is refused (`kInvalidId`, "stream busy") when
  `(uint8_t)(new_seq − oldest_pending_seq_of_stream) >= 32`, so every
  retransmission stays inside the receiver window. `kMaxPending = 8` alone does
  not bound the span: one message can sit in backoff while others to the same
  destination complete.

### MessageId
`MessageId{source, seq, dest}`: `dest` is the unicast destination or the group
address (at a receiver: the local node or the group). Sequence numbers are no
longer unique per source, so `ReliableDelivery` keys entries on all three
fields. `value()` becomes 64-bit; existing `{src, seq}` initialisers still
compile.

### Delivery windows at the receiver
`reliability::DeliveryWindows`: per `(source, kind)` anti-replay window,
`kind ∈ {unicast, group}`, 32 entries with LRU, window 32 (one `uint32_t`
bitmap).

```
Accept(src, kind, seq, ts, regression_ms) -> new?
  no entry            -> create {highest=seq, bitmap=1}; new
  ts < last_ts - regression_ms -> sender restarted: reset; new
  d = (uint8_t)(seq - highest)
  d == 0              -> duplicate
  d < 128             -> ahead: shift bitmap, highest = seq; new
  b = (uint8_t)(highest - seq)
  b >= 32             -> cannot be a retransmission (span guard): reset; new
  bit b set           -> duplicate
  else                -> set bit b; new
```

- Losing a receiver window only risks a duplicate delivery (the safe
  direction), so LRU eviction is acceptable there.
- `send_ts` (sender uptime, already in the reliable prefix) detects a sender
  reboot; `regression_ms` is `MaxReliableTimeout()`.
- Residual risk: a false duplicate still needs 224+ consecutive losses of one
  stream to one receiver.
- Link-level dedup (relays, flood loop prevention, best-effort delivery) keeps
  using `MessageCache` unchanged. The reliable prefix `msg_seq` is no longer
  recorded there.

### Group retries
- `interval = max(window_ms / (max_retries + 1), superframe)`, no backoff.
  Attempts at 0, I, …, R·I, each a full re-flood with a fresh link seq. The
  window still closes at `window_ms`.
- `Tick` retransmits group entries while `retries_left > 0` and never reports
  `Failed` for them.
- Retries never stop early: the sender does not know the member set.
- Members ACK every copy and deliver once (delivery window); each responder is
  counted once (`RecordResponder`).
- Cost: (R+1) floods plus up to (R+1)·members ACKs.

### Group ACK window
- `window_ms = 0` (the `GroupSendOptions` default) derives the window:
  `(R + 2·D + 1) · superframe`, `D` = current network depth (≥ 1), with
  attempts exactly one superframe apart. The last attempt at `R · superframe`
  then still has `2·D + 1` superframes, the same round-trip budget as the
  unicast timeout `(2·hops + 1) · superframe`.
- Why not a fixed default: a node transmits once per superframe, so each
  flood hop and each ACK hop can cost up to one superframe. A fixed window
  (it was 8 s) is shorter than one superframe in most configurations (about
  2 minutes for a small SF7 network at 1 % duty cycle), so it only ever
  collected ACKs from members answering in the same superframe, and a retry
  (≥ 1 superframe later) fired after the window had closed.
- The network depth is used rather than the configured `max_hops`: the member
  set is unknown, so the farthest node bounds the round trip, while
  `max_hops` would stretch the window far beyond the real network.
- Trade-off: the window closes later (3 superframes in a 1-hop network), so
  an application that sends the next message only after `GroupWindowClosed`
  is paced by it. Per-member `Delivered` outcomes are still reported as each
  ACK arrives; an application that knows its topology can set a shorter
  explicit `window_ms`.

### Locking
`DeliveryWindows` and the stream table live in `ReliableMessaging` under its
mutex. `AcceptReliable` calls no host closure, so it adds no lock-order edge.
Streams and windows are not reset in `ResetNetworkState` (which holds
`network_mutex_`; `ReliableMessaging::mutex_ → network_mutex_` already exists
via `FindNextHop`), and keeping the counters across a network reset is the safe
direction anyway.

## Stream epoch (added in 3.0.0, wire change)

The design above detects a sender restart only through `send_ts`: the sender
uptime must go back by more than `MaxReliableTimeout()`. A sender that cold
starts and sends again when its uptime is not that far below the last
timestamp is not detected. Its new streams start at random values. When a new
sequence falls in the remembered window, up to 32 messages in a row are
acknowledged and dropped, and the sender reports `Delivered`. The chance is up
to 32 in 256 per undetected restart of a busy stream.

- The reliable prefix becomes `[msg_seq:1][stream_epoch:1][send_ts:4]`. One
  epoch per sender and run, shared by its unicast streams and its group
  stream, because all of them are lost and redrawn together.
- `DeliveryWindows::Accept` compares the epoch first, for equality only. A
  different epoch starts the stream at this message, which is delivered. No
  ordering is assumed, so a wrap from 255 to 0 needs no special case.
- Epoch at the sender: stored epoch plus one after a warm restart
  (`NetworkSnapshot::stream_epoch`), unchanged after a deep-sleep resume
  (the streams continue, and a retransmission of an open message must still
  be a duplicate), drawn on a cold start. `Reset()` and
  `ResetNetworkState()` keep the streams, so they keep the epoch.
- Why a counter where state is stored, and a draw elsewhere: a counter makes
  two starts in a row differ for certain, but the library has stored state
  only after `SaveState()` or a deep sleep. The state store holds one blob
  that `Start()` consumes. Counting every boot would mean one store write per
  boot, also on flash, and a blob that stays in the store after a start, which
  the rule "a snapshot is never applied twice" forbids. The cold-start draw is
  the second byte of the draw that starts the link sequence, combined by XOR
  with the bytes of the persistent clock. The clock adds variation after a
  reset that keeps it running, should the random source repeat itself.
- The `send_ts` rule stays. It is free on the wire (`send_ts` is needed for
  the round-trip sample), its only effect is a stream restart (the safe
  direction), and it still catches a restart when the drawn epoch equals the
  stored one.
- The rules of the window are untouched: the span guard, the far-behind
  restart and the LRU eviction work inside one epoch as before.

Residual risks, all in addition to the one stated above (224+ consecutive
losses):
- A cold start draws the stored epoch (1 in 256). The old behaviour then
  applies: timestamp rule, then up to 32 in 256.
- A destination keeps a stream while the sender warm-restarts a multiple of
  256 times without the destination hearing any of the runs in between.
- A copy of the previous run that arrives after the first message of the new
  run restarts the stream twice, so a later retransmission can be delivered
  twice. This is the duplicate direction, as with an evicted window.
- The ACK payload has no epoch. An ACK for a message of the previous run
  matches an open message of the new run with the same sequence and
  destination. This needs a copy of the old message still in flight and a new
  stream that drew that sequence, and it existed before this change.

Snapshot formats: `NetworkSnapshot` version 2 stores the sender's epoch,
`ResumeSnapshot` version 6 stores the epoch of each delivery stream (13 bytes
per stream).
## Age of link-level cache entries (added in 3.0.0)

The link-level `MessageCache` now ignores an entry older than
`initial TTL x queue depth x superframe`, the longest time a copy of a packet
can still arrive (PROTOCOL_SPEC 3.2.6, duplicate lifetime). This removes the
drop of a best-effort packet whose sender came back to a cached number after
256 packets the node did not record.

The argument against an age bound above is about the delivery windows of
reliable messages and still holds for them: a retransmission can be later
than any bound that expires before the stream wraps. The windows stay
without an age. A link-level entry only has to outlive the copies of one
transmission, which the TTL and the queues bound, so an age works there.

## Commits
1. `MessageId` carries the destination.
2. Receiver `DeliveryWindows` (standalone, unit-tested).
3. Per-destination `msg_seq`, fresh link seq per attempt, window-based dedup.
4. Group retransmission inside the ACK window.
5. PROTOCOL_SPEC / group-ACK spec / README.
