# LoRaMesher slot table: simple optimisations, proven on the Lean model

Question: is there a simple optimisation possible in the slot table?

Short answer: yes, three. One removes almost all of the uplink delay, one removes two thirds
of the listening time in a large network, one removes a quadratic walk of the table. None
needs a new message or a change of the frame formats.

Correction after the robustness study (section 10). The first idea was checked again for
nodes that are not synchronised and for an incomplete routing table. The result changes the
recommendation for idea 1 and adds one condition to idea 2.

- The valley order as first proposed is not safe as a simple change. It relies on a relay
  sending in the slot right after the one in which it received. The firmware's own checks do
  not guarantee that (P). When a relay is one slot late, the valley order loses one
  superframe every two hops in both directions, and the downlink becomes slower than today
  (P).
- The repaired variant is the interleaved order `0 3 1 2 2 1 3 0`. It keeps the uplink gain
  of `hops - 1` superframes, keeps the downlink inside one superframe, and tolerates a relay
  that is a full slot late (P, any network size). It needs no change in the send path. A
  request followed by its answer takes one superframe more than with the valley order.
- The gain is conditional in three ways. It needs a path whose indices follow the join
  order (a path that zigzags in index saved 1 superframe out of 3 in the example, P). It
  needs all nodes to hold the beacon values of the current superframe. A node with a stale
  node count or sync depth has no data slot of its own left until its next beacon, where
  today it keeps one of two, and it disturbs two other nodes where today it disturbs one
  (P). No order with the same gain avoids this (P).
- So the order should be enabled only after the beacon forwarding problem described in the
  maintainers' notes is closed, or together with the rule "no data TX in a
  superframe without beacon".
- Selective control RX needs the scan superframe as a mandatory part. Without it a link that
  fades for more than 3 superframes is never listened to again (P).
- Direct slot lookup is not affected.

Audited C++: upstream main 6f8ef0a. Open pull request checked: PR 161 (`feat/slot-config`).
Lean files: `LoRaMesher/SlotOpt/` (Order, Delay, Defaults, Energy, Lookup, Minor, Robust, Audit),
built by `lake build LoRaMesher`, no `sorry`, no `native_decide`, no new axiom, no warning.
`LoRaMesher/SlotOpt/Audit.lean` checks the axioms of every declaration at each build. No C++
was changed.

How to read the numbers. P: proven in Lean. C: computed from the code (a value the Lean model
evaluates, or a size read in the C++). E: estimated.

## 1. Ranked table

| # | Idea | Gain | Cost | Effort | Wire change | Status |
|---|---|---|---|---|---|---|
| 1 | Interleaved order of the data band (the repaired form of the valley order, section 10): first slot of each node where it is today, second slots by decreasing index | Uplink over h hops whose indices follow the join order: h - 1 superframes saved, also when a relay is one slot late. At the defaults that is 99 s (SF7) to 663 s (SF12) per hop after the first. Downlink unchanged. Request and answer: one superframe where the firmware needs h | All nodes of a network must switch together. A node with stale beacon values has no own data slot until its next beacon (today 1 of 2). To be enabled after the beacon forwarding problem is closed | 1 to 2 days, plus the hardware tests of section 10.7 | No. One configuration value that must match on all nodes, like `default_data_slots` | P (any network size, any hop count). Conditional, see section 10 |
| 2 | Selective control RX: sleep in the control slots of nodes that are known and not heard | 50 nodes, 4 neighbours: 67 listening slots per superframe become 22 (27.5 % of the time becomes 9.0 %) | A new link to an already known node is noticed up to k superframes later (k is the scan period) | 1 day | No. Mixed firmware works | P for the counts and for safety. The value of k is a choice |
| 3 | Direct slot lookup: read `slot_table_[current_slot]` and compute the discovery index by subtraction | 59 049 table visits per superframe become 243 (262 144 become 512 with PR 161) | None | 1 to 2 hours | No | P |
| 4 | Idle cut-off in data RX slots: sleep when no preamble arrived early in the slot | 63 % to 78 % of the listening time of every empty data slot | Needs a bound on how late a sender may start, and a radio test | 1 day plus tests | No | E |
| 5 | Deepest nodes forward the beacon only every k-th superframe | One beacon per leaf per superframe: 57 ms (SF7), 185 ms (SF9), 1319 ms (SF12) of airtime | A node that sits beyond the current depth finds the network up to k superframes later | Half a day | No | P for the fact, C for the airtime |
| 6 | Nodes at hop 2 or more sleep in sync slot 0 | 1 listening slot per superframe per such node | A deep node that does hear the manager loses its earliest beacon | 1 hour | No | P |
| 7 | Table on demand: no array, compute each slot from the five band sizes | 1536 bytes of RAM (3072 with PR 161) | Four functions edit the table in place and the resume snapshot stores it | 2 to 3 days | No | P for the closed form, C for the bytes |
| 8 | Alternate the direction of the data band per superframe | For `default_data_slots = 1` only: worst case one superframe more than idea 1, in both directions | Every node must know the parity of the superframe | 1 day | Yes, one bit in the sync beacon | P on the 4-node line |
| 9 | Reversed data band | Uplink as good as idea 1 | Downlink becomes as slow as the uplink is today | 1 hour | No | P. Superseded by idea 1 |

Ideas studied and not recommended: ordering the data band by hop distance (breaks exclusion,
section 5.1), rotating the control slots (section 5.2), spatial reuse of data slots (section
5.3), fewer discovery slots (PR 161 already makes it a setting, section 5.4).

## 2. Context: how long a superframe is at the defaults

Every delay below is counted in superframes, so the length of a superframe sets the scale.

| Setting | Largest packet | Time on air | Slot | Slots per superframe | Superframe |
|---|---|---|---|---|---|
| SF7, 10 nodes | 242 bytes (C) | 379 ms (P) | 500 ms (P) | 198 (C) | 99 s |
| SF7, 50 nodes | 242 bytes (C) | 379 ms (P) | 500 ms (P) | 243 (C) | 121.5 s |
| SF9, 10 or 50 nodes | 115 bytes (C) | 615 ms (P) | 750 ms (P) | 255 (C) | 191.25 s |
| SF12, 10 or 50 nodes | 51 bytes (C) | 2466 ms (P) | 2600 ms (P) | 255 (C) | 663 s |

Theorems: `default_max_toa`, `default_slot_ms`, `default_nm_tx_ms`, `default_duty_slots`,
`default_plans`, `default_superframe_ms`. The time on air is the firmware's own formula,
evaluated by the Lean kernel. The slot count comes from one float expression of
`ComputeBandSizes` (`ceil(tx_ms / 0.01 / slot_ms)`, capped at 255). The model treats float
results as inputs, so that step was done in exact arithmetic and checked by hand against
binary32 rounding. That is why the slot counts are marked C.

Two facts follow.

- The superframe length is set by the 1 % TX duty target of the manager, not by the number
  of slots the network uses. With 10 nodes at depth 3 the active band is 42 slots out of 198
  (P, `default_plans`). The rest is sleep.
- `slotCount_is_duty` and `no_gain_shorter_active_band` (P, any input that fits under the
  duty term): two managers with the same duty-cycle slot count build superframes of the same
  length whatever their sync, control, data and discovery bands. So at the defaults an idea
  that removes slots from the active band shortens no delay. It only turns active slots into
  sleep slots. This decides sections 5.2 and 5.3.

With PR 161 the ceiling goes from 255 to 512 slots. The SF7 values stay. SF9 becomes 266
slots (199.5 s) with 10 nodes and 356 slots (267 s) with 50. SF12 becomes 399 slots (1037 s)
and 512 slots (1331 s) (C, `pr161_duty_slots`). Idea 1 gains more after PR 161.

## 3. The top three

### 3.1 Idea 1: valley order of the data band

Read section 10 with this one. It replaces the valley order by the interleaved order and
states when the gain holds. The analysis below is the idealised case: all nodes agree, and a
relay sends in the slot right after a reception.

What the model shows today. Data slot `k` belongs to control index `k / default_data_slots`
(slot_scheduler.cpp:301-302). The band is sorted by control index, and indices are handed out
in join order, so a parent nearly always has a lower index than its children. A relay sends a
received packet in its next TX slot (`ForwardDataMessage` queues it at once,
`TrySendGuardedMessage` sends one message per TX slot). So:

- Away from the manager (indices increase): every hop finds its slot later in the same band.
  The whole path is crossed in one superframe (`asc_increasing_same`, P).
- Toward the manager (indices decrease): after each hop the next node's slots are already
  behind. The packet waits for the next superframe at every hop
  (`asc_decreasing_exact`, P, exact: arrival in superframe `n + hops - 1` when the packet is
  ready before the first node's slots, `n + hops` otherwise).

The change. In phase 3 of `SlotScheduler::FillSlotTableLocked` (slot_scheduler.cpp:299-313,
line 233 of the same file in PR 161) replace the computation of `control_index`:

```cpp
const uint16_t down = ctx.default_data_slots / 2;
const uint16_t up = ctx.default_data_slots - down;
const uint16_t down_band = plan.control_slots * down;
uint8_t control_index = (k < down_band)
    ? static_cast<uint8_t>(plan.control_slots - 1 - k / down)   // deepest first
    : static_cast<uint8_t>((k - down_band) / up);               // manager first
```

The first half band lists the indices in decreasing order (traffic toward the manager), the
second half band in increasing order (traffic away from it). With 4 nodes and 2 data slots
each the owners of the 8 data slots are `3 2 1 0 0 1 2 3` where the firmware has
`0 0 1 1 2 2 3 3` (`line_owners`, P). With `default_data_slots = 1` the first half band is
empty and the layout is the firmware's. Lean: `ownValley`, with the integer widths of the C++
(`ownValley_toNat` proves that no cast loses a bit).

The switch must be one network-wide setting. The natural place is a field of `SlotConfig`
(PR 161), for instance `data_band_order` with values ascending (default) and valley. PR 161
states for that struct that all nodes of a network must use the same values.

The gain, as theorems over the model.

- `gain_valley_uplink` (P, any number of nodes, any number of hops, any superframe length
  that holds the band, `default_data_slots >= 2`): for a path of `hops` transmitters with
  decreasing indices and a packet ready before the data band of superframe `n`, the firmware
  delivers in superframe `n + hops - 1` and the valley order in superframe `n`, inside the
  first half band. Saved: exactly `hops - 1` superframes.
- `gain_valley_uplink_slots` (P): in slots, the firmware needs more than
  `(hops - 1) * S` and the valley order at most `sync + control + half the data band`.
- `gain_valley_uplink_any_start` (P): for a packet produced at any moment, the firmware needs
  at least `hops - 1` further superframes and the valley order at most one.
- `valley_increasing_same`, `valley_increasing_next` (P): the downlink keeps crossing in one
  superframe. Nothing is lost in that direction.
- `valley_tree_path_same` (P): a path that climbs and then descends (two nodes of a tree
  through their common ancestor, or a request to the manager followed by the answer) is
  crossed in one superframe. The firmware needs one superframe per climbing hop.
- `gain_default_line` (P): the same for the default band, for every `N`, depth and `S`.

Numbers at the defaults. Uplink over a line, packet ready at the start of a superframe, time
saved per packet (P for the superframe count, C for the superframe length):

| Setting | 2 hops | 3 hops | 4 hops | 5 hops |
|---|---|---|---|---|
| SF7, 10 nodes | 99 s | 198 s | 297 s | 396 s |
| SF7, 50 nodes | 121.5 s | 243 s | 364.5 s | 486 s |
| SF9 | 191 s | 382 s | 574 s | 765 s |
| SF12 | 663 s | 1326 s | 1989 s | 2652 s |

Average and worst case over the moment the packet is produced (C: the Lean model evaluated
for every start slot of the superframe, 10 nodes, depth 3, line with indices h, .., 1):

| Setting, hops | Firmware average | Firmware worst | Valley average | Valley worst |
|---|---|---|---|---|
| SF7, 3 hops | 490 slots, 245 s | 589 slots, 294 s | 101 slots, 50 s | 200 slots, 100 s |
| SF7, 5 hops | 882 slots, 441 s | 981 slots, 490 s | 103 slots, 51 s | 202 slots, 101 s |
| SF9, 3 hops | 633 slots, 474 s | 760 slots, 570 s | 130 slots, 97 s | 257 slots, 192 s |
| SF9, 5 hops | 1139 slots, 854 s | 1266 slots, 949 s | 132 slots, 99 s | 259 slots, 194 s |
| SF12, 3 hops | 633 slots, 1645 s | 760 slots, 1976 s | 130 slots, 338 s | 257 slots, 668 s |
| SF12, 5 hops | 1139 slots, 2961 s | 1266 slots, 3291 s | 132 slots, 343 s | 259 slots, 673 s |

As formulas: the firmware's uplink takes about `(h - 1/2) * S` slots on average and
`h * S` in the worst case. The valley order takes about `S / 2 + h` on average and
`S + h` in the worst case. What remains is the wait for the first slot, which no order of a
single band can remove. The downlink differs by at most 3 slots between the two orders in
these cases (C). With 50 nodes at SF7, 5 hops: 542 s average becomes 63 s (C).

A tree. When every child has a higher index than its parent, a node at depth `h` pays
`h - 1` superframes on the uplink today and none with the valley order (P, the theorems above
apply to every branch). The average over the nodes is the average of `depth - 1`. For a
50-node tree with 3 children per node (depths 1, 2, 3, 4 hold 3, 9, 27, 10 nodes) that is 1.9
superframes, 231 s at SF7, and 3 superframes for the deepest nodes (C, by hand). Lean example:
`tree_cross_path` (P), node 3 to node 6 through the root of a 7-node tree, superframe 2 with
the firmware and superframe 0 with the valley order.

What must stay true, and is proven to stay true.

- The loops still write a closed form and the table keeps its length: `fillW_eq`,
  `tableW_length` (P, for every owner map).
- Exclusion: `tx_exclusionW` (P, for every owner map that both nodes share).
  `ownValley_agree` (P): the map is computed from the control band size and
  `default_data_slots` only, the two values every node already shares.
- Agreement between the manager and a follower: `nm_follower_exclusion_valley` (P), with
  exactly the hypotheses of `nm_follower_exclusion` of the firmware's layout. No new input.
- Listening: `control_tx_heardW`, `data_tx_heardW` (P, for every owner map).
- Coverage: `txValley_iff` (P). Each index keeps `default_data_slots` slots per superframe,
  `d / 2` in the first half band and `d - d / 2` in the second.
- Link between the delay model and the table: `slotAt_tx_iff`, `slotAtW_valley_tx_iff` (P).
  The TX positions the delay theorems use are the TX slots of the table.

Cost and risk.

- A node no longer has two consecutive slots. Today a relay whose first slot comes too early
  for a packet still has the second one right after. With the valley order the second slot
  is in the other half band. This matters when two neighbours hold consecutive positions:
  the relay must have queued the packet before its own slot starts. `TrySendGuardedMessage`
  takes the message from the queue at the slot start and then waits the guard time
  (lora_mesh_protocol.cpp:1428-1446). Moving the extraction after the guard wait gives the
  receive path 50 ms more. Now modelled in section 10.1 and 10.2.
- The gain depends on indices following the tree. An index recycled by
  `FindLowestAvailableControlSlot` can give a deep node a low index. Such a hop costs what it
  costs today. `valley_costs_at_most_4_slots_small` (P, exhaustive for 4 indices, every path
  of up to 3 hops in any order, every start slot): the valley order is never more than 4
  slots slower than the firmware's order, so it never costs a superframe.
- When `control * default_data_slots` exceeds `max_data_slots` the band is cut at its end.
  Today the highest indices lose their slots. With the valley order the cut falls on the
  second half band. The default limits do not cut (50 * 2 = 100).

Mixed firmware: breaks. `mixed_order_collides` (P): in the 4-node line a node with the valley
order and the manager with the firmware's order both transmit in slot 8. Ship the code with
the setting off and switch a network on as a whole.

PR 161: no functional conflict. Both touch phase 3 of `FillSlotTableLocked` (a rename there),
so a small merge. PR 161 makes the idea more valuable at SF9 and SF12 (section 2).

Effort: 1 to 2 days. About 10 lines in the scheduler, one configuration field, the unit tests
of `comprehensive_slot_allocation_test.cpp`, section 5.1 of the specification. The data slot
timing API (`GetTimeUntilNextDataSlot`) reads the table, so it follows.

### 3.2 Idea 2: selective control RX

What the model shows today. In a data slot a node listens only to an owner it hears, and
sleeps otherwise (`no_waste_data_rx`, P). In a control slot it listens to every other index,
heard or not, assigned or not (`waste_control_rx_everywhere`, P), with the radio in receive
for the whole slot (lora_mesh_protocol.cpp:1656-1670). In a 50-node network a node with 4
neighbours listens to 49 control slots, 45 of them for senders that are out of range.

The change. In phase 2 of `FillSlotTableLocked` (slot_scheduler.cpp:283-292), for a control
slot that is not the node's own:

```cpp
const uint8_t index = static_cast<uint8_t>(i);
const bool listen = scan_superframe ||
    FindDataSlotOwner(ctx, nodes, index) != 0 ||   // heard directly
    !AnyNodeHasControlIndex(ctx, nodes, index);    // unknown: a hole or a newcomer
AllocateSlot(listen ? SlotType::CONTROL_RX : SlotType::SLEEP,
             listen ? kBroadcastAddress : 0);
```

`scan_superframe` is true every k-th superframe, in every state other than NORMAL_OPERATION
and NETWORK_MANAGER (`SetJoiningSlots` relies on CONTROL_RX slots), and for a few superframes
after a new entry appeared in the routing table or the beacon's node count or depth changed. The node marks its table dirty when the flag
flips. Lean: `controlSlotSel`, `slotAtSel`.

The gain.

- `gain_selective_control_rx` (P, any input): outside a scan superframe a control slot whose
  index is claimed by a routing entry and by no heard node is SLEEP, where the firmware has
  CONTROL_RX.
- `gain_selective_50_nodes` (P): 50 nodes at SF7, a member at hop 2 with a converged routing
  table that hears 4 neighbours. Firmware: 67 listening slots per superframe (2 sync, 49
  control, 8 data, 8 discovery). Selective: 22 (2 sync, 4 control, 8 data, 8 discovery). The 4
  TX slots are the same.
- `gain_selective_10_nodes` (P): 10 nodes, 3 neighbours: 25 listening slots become 19.
- `gain_selective_ms` (P for the arithmetic, C for the slot length): at SF7 the radio is in
  receive 33.5 s per 121.5 s superframe today and 11 s after (27.5 % and 9.0 %). With 10
  nodes: 12.5 s and 9.5 s per 99 s (12.6 % and 9.5 %).
- With a scan every k-th superframe the average is `L_sel + (L_fw - L_sel) / k` listening
  slots. For 50 nodes and k = 8 that is 27.6 slots (C).

The gain grows with the size of the network and is small in a small one.

What stays true.

- `sel_differs_only_rx_to_sleep` (P): the only difference to the firmware's table is
  CONTROL_RX becoming SLEEP inside the control band.
- `sel_tx_same`, `tx_exclusion_sel` (P): no node changes when it transmits, so exclusion
  holds, also between a node with the change and a node without it.
- `control_tx_heard_sel` (P): a node still listens to the control slot of every neighbour it
  hears, of every index its routing table does not know, and of everyone in a scan
  superframe.
- `sel_scan_is_firmware` (P): in a scan superframe the table is the firmware's table.
- The data band, the sync band and the discovery tail are untouched.

Cost and risk. A node that is already in the routing table as a far node and then comes into
range (a moved node, a link that recovers after more than 3 superframes of silence) is heard
again only in the next scan superframe, so up to k superframes later. A node that has just
joined is not in the routing table, so its control slot is listened to at once. Its entry
can also arrive through another node's routing table before its own first control message.
It then counts as known and not heard, which is why a new routing entry must trigger a few
scan superframes. The right k was not studied. The "heard" flag of the model is one boolean per node. How the firmware
refreshes it is not modelled.

Mixed firmware: works. The change is local to a node.

PR 161: no conflict (phase 2 is not touched).

Effort: 1 day. One helper, one flag, unit tests on the table, a note in section 5.6 and 5.8
of the specification.

### 3.3 Idea 3: direct slot lookup

What the model shows today. `OnSlotTransition` (lora_mesh_protocol.cpp:1360-1367) calls
`ForEachSlot` at every slot. It visits the whole table through a `std::function`, under the
scheduler mutex, to find the entry whose `slot_number` equals the current slot and to count
the discovery slots before it.

- `gain_direct_lookup` (P, any input): in a rebuilt table the entry at array index `i` has
  `slot_number == i`.
- `gain_discovery_index_closed` (P, any input): the number of discovery slots before the
  current slot is `current_slot - (slot_count - discovery slots written)`, zero before the
  tail. `slotAt_ne_discoveryTx` (P): a rebuilt table has no DISCOVERY_TX slot. They appear
  only when a DISCOVERY_RX slot is converted in place, which does not change the count.

The change. Give `SlotScheduler` a method that returns `slot_table_[slot]` and the discovery
index by subtraction, and use it in `OnSlotTransition`. `SetDiscoverySlots` writes
`slot_number = i` too, so the lookup holds in discovery mode. A table restored by
`RestoreSchedule` keeps the entries in order, so it holds there as well (read, not modelled).

A second small point in the same area: phase 3 calls `FindDataSlotOwner` once per data slot.
The owner depends on the index only, so one call per index is enough. With 2 slots per node
that halves the passes over the routing table in a rebuild (100 passes become 50 with 50
nodes, C).

The gain: 243 * 243 = 59 049 visits per superframe become 243 lookups with 50 nodes at SF7.
With the 512-slot ceiling of PR 161 it is 262 144 visits (P for the arithmetic,
`gain_direct_lookup_work`). The time per visit on an ESP32 was not measured.

Cost and risk: none found. Mixed firmware: not concerned. PR 161: no conflict.

Effort: 1 to 2 hours.

## 4. The other ideas

### 4.1 Idea 4: idle cut-off in data RX slots (estimated)

A data RX slot in which the owner has nothing to send keeps the radio in receive for the
whole slot. If a sender is not allowed to start later than guard (50 ms) plus a start budget
(100 ms) plus its lateness (20 ms), a listener can sleep once no preamble was detected by
then plus the preamble length. Idle listening per empty slot: 183 of 500 ms at SF7, 221 of
750 ms at SF9, 572 of 2600 ms at SF12 (E, arithmetic in `rx_idle_cutoff_estimate`).

After idea 2 the data RX slots are 8 of the 22 listening slots of the 50-node example, and
most of them are empty in a lightly loaded network.

It does not apply to sync and discovery slots, where senders are spread over subslots on
purpose. The firmware does not bound the start of a transmission today: a message that fits
is sent however late the slot is handled. So the idea needs a sender rule as well, and a
check that the radio driver can time out on a missing preamble. Mixed firmware: an old
sender that starts late would be missed by a new listener. Effort: 1 day plus hardware
tests.

### 4.2 Idea 5: the last sync slot

`gain_last_sync_slot_unheard` (P, existing) and `line_last_sync_slot` (P): the deepest nodes
forward the beacon in the last sync slot and no member listens there. In the 4-node line the
slot holds `.. .. .. ST`. The airtime is one beacon per deepest node per superframe: 57 ms at
SF7, 185 ms at SF9, 1319 ms at SF12 (P, `beacon_toa_ms`).

The slot cannot be removed: it is how a node beyond the current depth finds the network. A
conservative version lets a deepest node forward only every k-th superframe. Joining at a
new depth then takes up to k superframes longer, which at 99 s to 663 s per superframe is a
high price for a small saving. Low priority.

### 4.3 Idea 6: sync slot 0

`waste_sync_slot0_deep_nodes` (P): every node that is not the manager listens in slot 0, also
a node at hop 2 or more, which by its own routing table does not hear the manager. One
listening slot per superframe. It may be intended (a deep node that does hear the manager
syncs one step earlier). From layer 1 on there is no such waste (`no_waste_sync_rx`, P).

### 4.4 Idea 7: no stored table

`gain_on_demand_table` (P): every entry of a rebuilt table is the closed form `slotAt`, a
function of five band sizes, the node's index and hop distance, plus one pass of
`FindDataSlotOwner` for a data slot.

RAM today: `SlotAllocation` is 6 bytes (a 16-bit slot number, a one-byte type, a 16-bit
address, alignment 2), the array has 256 entries: 1536 bytes. PR 161 sizes it for 512
entries: 3072 bytes (C, `table_ram_bytes`).

Against it: `SetJoiningSlots`, `ExpandSyncBeaconListening`, `RestoreSyncBeaconTxSlot` and
`ScheduleDiscoverySlotForwarding` edit the table in place, and the resume snapshot stores
it. All would become mode flags. Computing data slots on demand also repeats the owner
search every superframe (about 4900 entry tests with 50 nodes, C) where today it runs only on a
rebuild. Verdict: 2 to 3 days for 1.5 to 3 kB. Worth it only if RAM becomes tight. Idea 3
takes the cheap part.

Rebuild frequency and running slots (read in the C++, not modelled). The table is marked
dirty at seven places (a routing node changed, a node was removed, a join was accepted, a
beacon value changed). The rebuild itself runs when a sync beacon is processed
(network_service.cpp:3380), at the superframe start on the manager (:3495) and when a join
is applied (:3628). So at most about once per superframe, during the sync band. The type of
the running slot was read at its transition, so a rebuild does not cut the slot being
handled. It changes the slots that follow in the same superframe.

### 4.5 Ideas 8 and 9: alternating and reversed band

`desc_decreasing_same` and `desc_increasing_lower` (P): the reversed band makes the uplink
cross in one superframe and makes the downlink need `hops - 1` further superframes. It moves
the problem to the other direction. `line_uplink`, `line_downlink` (P) show it on the 4-node
line.

`line_alternate` (P): with the firmware's order in even superframes and the reversed order in
odd ones, each direction crosses in one superframe when it starts in its own parity and one
superframe later otherwise. Average on the 4-node line, 3 hops, over both parities of the
start: about 185 slots in either direction, against 93 with the valley order (C). It needs the parity of
the superframe on every node, which the sync beacon does not carry: one bit of wire change.
Its only use is `default_data_slots = 1`, where the valley order has no second slot.

## 5. Categories with no worthwhile idea

### 5.1 Ordering the data band by hop distance: refuted

The hop distance to the manager of the node itself is known (the sync band uses it). The
position of a node's slots in a band sorted by depth depends on the hop distance of every
other node. The beacon carries only the network depth. Each node holds the other distances
in its routing table, and routing tables differ while a change propagates, one hop per
superframe.

`hop_order_breaks_exclusion` (P): node 2 believes the hop distances are 0, 1, 2, 2. Node 3
already knows that node 2 moved to hop 1. Both hold a data TX slot at position 8. One
superframe of disagreement on one hop count is enough for a collision.

The firmware's order and the valley order depend on no routing table (`follower_plan_agree`,
`ownValley_agree`). The valley order gets the benefit of "deepest first" from the join order
with no extra knowledge.

### 5.2 Control slots: rotation

One control slot per node per superframe carries the routing table slice. With a rotation of
period k (each node every k-th superframe):

- control band: `ceil(N / k)` slots where there are `N` (50 become 25, 13, 7 for k = 2, 4, 8,
  P, `control_rotation_trade`),
- superframe length: unchanged at the defaults (`no_gain_shorter_active_band`, P),
- routing convergence: a change waits up to k superframes at every hop, so up to `k * h`
  superframes over h hops where today it is at most h. Route timeouts must grow by the same
  factor. With 121.5 s superframes and k = 4 a change 3 hops away takes up to 24 minutes (C),
- listening: about `(N - 1) / k` control slots per superframe.

It also needs a superframe counter on every node (a wire change) and is a layout change, so
mixed firmware breaks. Idea 2 brings the control listening down to the number of neighbours
(4 in the example, below `(N - 1) / k` for every k up to 12) with no cost in convergence and
no wire change. Rotation is not worth it.

Is the rate of one control slot per superframe needed? For convergence, a lower rate costs
directly as above. For energy, idea 2 answers it.

### 5.3 Spatial reuse

Two nodes 3 or more hops apart could share a data slot. A node does not have the information
to do it safely: it knows its own hop distance and its routing table, not which pairs of
nodes are out of range of each other. The manager does not have it either (a distance-vector
table holds distances to itself, not between pairs). It needs a new protocol (neighbour
reports to the manager and an assignment message). Out of scope.

It would also gain nothing at the defaults: the superframe length does not depend on the size
of the data band (`no_gain_shorter_active_band`, P). The sync band already reuses space (all
nodes of a hop layer share one slot, separated by subslots).

### 5.4 Other wasted slots

- Data slots of unheard or absent owners: already SLEEP (`no_waste_data_rx`, P).
- Control slots of absent indices (holes): CONTROL_RX for everyone today
  (`waste_control_rx_everywhere`, P). Holes are few and are recycled by the next join. Idea 2
  keeps listening to them on purpose, because an unknown index may be a newcomer.
- Discovery slots: `2 * (depth + 1)` at the tail, 8 at depth 3 (P,
  `discovery_listening_cost`). Every member listens in all of them in every superframe. They
  are the second listening cost after the control band, and the first after idea 2. They
  cannot be dropped when the network is full, because NM_CLAIM is heard there. PR 161 turns
  the factor 2 into the setting `discovery_slots_per_hop`, so there is nothing to add.
- Sync slots beyond the real depth: none. The band has `depth + 1` slots and the depth is the
  current one from the beacon.
- Sleep padding: 156 of 198 slots with 10 nodes at SF7 (P, `default_plans`). It is the duty
  target at work (section 2). It is not a waste of energy. It is the reason every superframe
  of delay is expensive.

## 6. Out of scope (new protocol needed)

- Spatial reuse of data or control slots by a manager-computed colouring.
- A data band sorted by hop distance with the order distributed by the manager.
- Per-node data slot counts that follow the traffic (the `SLOT_REQUEST` of section 5.4.2).
- A second data band per superframe to cut the wait for the first slot.
- Sizing the superframe from the measured airtime of the manager and not from its worst
  case.

## 7. Things that look like defects (reported, not chased)

- A relay takes its message from the queue at the start of the TX slot and waits the guard
  time afterwards (lora_mesh_protocol.cpp:1428-1446). A packet whose reception ends up to 20
  ms before the slot boundary may not be queued yet. Today the second consecutive data slot
  hides it. It would show with idea 1.
- `RestoreSyncBeaconTxSlot` carries the comment "routing table updates do not trigger a slot
  table rebuild" (slot_scheduler.cpp:607-610). The sync TX layer of a node comes from its hop
  distance at the last rebuild. A node whose hop distance changes may forward the beacon in
  its old layer until something else marks the table dirty. Not traced.
- `ListensUntilSyncBeacon` (lora_mesh_protocol.cpp:1703) allocates a heap vector of
  `total_slots` entries at every call. With PR 161 that is up to 512 bytes per call.
- Every member listens in sync slot 0 whatever its hop distance (section 4.3). Possibly
  intended.
- At the defaults a superframe lasts 99 s to 663 s, and up to 1331 s with PR 161 (section 2).
  It follows from the 1 % duty target and two full-size data packets per superframe for the
  manager. It is a design consequence. It is worth a line in the specification because it
  sets every delay of the network.

## 8. Limits of this study

- The delay model is one packet in an unloaded network without loss. Sections 1 to 9 assume
  that a packet received in slot `q` is ready for the node's next TX slot after `q`. Section
  10 adds the case of a relay that is one slot late. Queues, retries and acknowledgements of
  reliable messages are not modelled.
- The interleaved owner map `ownInter` is written with the C++ widths and checked against the
  delay model on the 4-node line (`line_owners_inter`). The general no-overflow proof that
  `ownValley` has was not repeated for it.
- Section 10 counts slots. Whether two transmissions in one slot destroy each other depends
  on the radio (capture effect) and was not modelled.
- The float step of the superframe size was done by hand (section 2). The time on air and
  the slot duration are proven with the firmware's own formulas.
- The average and worst-case tables are evaluations of the Lean model, not theorems. The
  theorems give the exact superframe counts.
- "Heard" is one boolean per routing entry, as in the slot model.
- Nothing was run on hardware or in the firmware's tests. The C++ snippets were written from
  reading the code and were not compiled.
- Energy is given as listening slots and seconds of radio in receive. No current
  measurements.

## 9. How the model led to each idea

- Idea 1. To prove exclusion the slot model had to state the exact position of each node's
  data slots as a function of its index. That made the monotonic order visible
  (`gain_data_band_order` of the slot report). Here the order became a parameter of the
  table, and exclusion and listening turned out to hold for every order (`tx_exclusionW`).
  So the order is free to choose. A small delay model (`travel`) then gave the exact cost of
  the firmware's order and showed that a band folded in the middle serves both directions.
  Putting the decreasing half first came from the tree: a path between two nodes climbs
  first and descends after.
- Idea 2. Proving listening coverage needed a hypothesis for data slots (the owner must be
  heard) and none for control slots. The asymmetry is the finding: the data band already
  sleeps on unheard owners, the control band does not. Counting slot types on the default
  tables gave the size of it.
- Idea 3. `slotNumber_eq` and `discovery_tail` were proven in the slot model as sanity
  properties. Reading `OnSlotTransition` with them in hand showed that the walk computes two
  values that are already known in closed form.
- The negative results came from one theorem, `slotCount_is_duty`, found while computing the
  default superframe sizes: the active band does not appear in the superframe length.

## 10. Robustness: nodes that are not synchronised, routing table not complete

The maintainers' warning: there have been problems with nodes that are not synchronised and with
routing tables that are not complete yet, and such a state must not break message sending or
the construction of the slot table. The theorems of sections 1 to 9 assume that the nodes
agree. This section checks what happens when they do not. Lean file:
`LoRaMesher/SlotOpt/Robust.lean`. Names: `risk_*` worse than today, `safe_*` proven no worse,
`fixed_*` property of the repaired variant.

Three orders are compared for 4 nodes with 2 data slots each.

| Order | Owners of the 8 data slots |
|---|---|
| Today (firmware) | `0 0 1 1 2 2 3 3` |
| Valley (first proposal) | `3 2 1 0 0 1 2 3` |
| Interleaved (repaired) | `0 3 1 2 2 1 3 0` |

### 10.1 Slot-start timing: the most important question

How the firmware moves a packet through a relay.

1. The sender takes the packet from its queue at the start of its slot
   (`ExtractMessageOfType`, lora_mesh_protocol.cpp:1428), checks `CanFitInSlot`, waits the
   guard time (1445) and transmits.
2. The relay's radio callback puts the reception in a queue and posts `RADIO_EVENT`
   (lora_mesh_protocol.cpp:200-228).
3. The protocol task reads its notifications in order (1081). For `RADIO_EVENT` it runs
   `ProcessRadioEvents`, which ends in `ForwardDataMessage` putting the packet in the TX
   queue (network_service.cpp:2382-2424).
4. The next slot arrives as `SLOT_TRANSITION` in the same notification queue. The relay
   takes its packet from the queue at that moment, before its own guard wait.

So a packet received in slot k leaves in slot k + 1 exactly when it is in the TX queue before
the relay handles the transition to slot k + 1. In ms on the relay's clock, from the start of
slot k: `latency + guard + time on air + clock offset + processing` must not exceed the slot
duration.

| Setting | Slot (P) | Largest packet on air (P) | Room for latency, offset and processing together |
|---|---|---|---|
| SF7 | 500 ms | 379 ms | 71 ms (P, `safe_next_slot_nominal`) |
| SF9 | 750 ms | 615 ms | 85 ms (P) |
| SF12 | 2600 ms | 2466 ms | 84 ms (P) |

A shorter packet leaves more room. So in the nominal case the answer is yes, a packet
received in slot k is forwardable in slot k + 1.

It is not guaranteed by the code. `FitsInSlot` keeps 20 ms free at the end of the slot
(`kRxProcessingMarginMs`). The code budgets up to 100 ms between a slot start and the
transmission attempt (`kTxStartLatencyBudgetMs`). A clock drift below half the guard time
(25 ms) is left uncorrected (network_service.cpp:1608-1620). `risk_next_slot_not_guaranteed`
(P): a transmission attempted 51 ms into a 500 ms slot passes `FitsInSlot`. With the relay's
clock 24 ms ahead the packet ends 4 ms after the relay has looked at its queue, with zero
processing time. The packet then waits for the relay's next TX slot.

What a late relay costs in each order. The delay model has a second rule, `travelG g`: a
packet received in slot q can leave in slot `q + 1 + g`. `g = 0` is the idealised rule of
section 3.1, `g = 1` is a relay that is one slot late at every hop.

| Trip, superframe of arrival | Today | Valley | Interleaved |
|---|---|---|---|
| 4-node line, uplink, `g = 0` | 2 (P) | 0 (P) | 0 (C) |
| 4-node line, uplink, `g = 1` | 2 (C) | 1 (P) | 0 (P) |
| 4-node line, downlink, `g = 1` | 0 (P) | 1 (P) | 0 (P) |
| 8-node line, uplink, `g = 1` | 6 (P) | 3 (P) | 0 (P) |
| 8-node line, downlink, `g = 1` | 0 (P) | 3 (P) | 0 (P) |
| 4-node line, request and answer, `g = 0` | 3 (P) | 0 (P) | 1 (P) |
| 4-node line, request and answer, `g = 1` | 3 (P) | 2 (P) | 1 (P) |

Theorems: `risk_valley_missed_dequeue`, `fixed_inter_missed_dequeue`,
`line_round_trip_real_rule`.

Reading. Today a node has two consecutive slots, so a relay that misses the first one sends
in the second. `safe_firmware_downlink_gap` (P, any size): the downlink stays inside one
superframe with a late relay. With the valley order a node has one slot per half band and
the next hop owns the very next slot. A late relay misses it and falls back on its slot in
the other half band, and the hop after that waits for the next superframe. The "h - 1
superframes" of the first proposal are real only if no relay is ever late.

What is needed. One of two things.

- A gap slot between hops. The interleaved order gives it without using more slots
  (section 10.2). This is the recommended form.
- A late dequeue. The relay takes the packet from the queue after its guard wait.
  `fixed_late_dequeue` (P, any slot duration and packet size): every transmission that
  passes `FitsInSlot` is then forwardable in the next slot, when the clock offset is at most
  half the guard time and the processing takes at most `20 + guard / 2` ms (45 ms at the
  defaults). This is a change in `TrySendGuardedMessage`: wait the guard time first, then
  extract and check the fit with no additional delay. It helps every order, also today's.
  It still rests on a bound on the processing time that only hardware can confirm.

### 10.2 The repaired variant: interleaved order

Each node keeps the first slot of its pair where the firmware has it. The second slots are
handed out by decreasing index. Proposed C++ for the computation of `control_index` in phase
3 of `FillSlotTableLocked` (slot_scheduler.cpp:301-302):

```cpp
const uint16_t per_node = ctx.default_data_slots;
const uint16_t up = per_node - per_node / 2;
const uint16_t block = k / per_node;
uint8_t control_index = (k % per_node < up)
    ? static_cast<uint8_t>(block)                               // as today
    : static_cast<uint8_t>(plan.control_slots - 1 - block);     // deepest first
```

With `default_data_slots = 1` every slot takes the first branch and the layout is the
firmware's. Lean: `ownInter` (C++ widths), `txInter` (delay model), `line_owners_inter` (P).

What is proven.

- Exclusion: `fixed_inter_exclusion` (P), with exactly the hypotheses of
  `nm_follower_exclusion`. Listening: `control_tx_heardW`, `data_tx_heardW` hold for every
  owner map (P).
- Uplink: `fixed_inter_gain_uplink` (P, any network size, any hop count). A path with
  decreasing indices, packet ready before the data band. Today: superframe `n + hops - 1`.
  Interleaved, with every relay up to `default_data_slots - 1` slots late: superframe `n`.
  So `gain_valley_uplink` is kept, and it no longer depends on the timing of 10.1.
- Downlink: `fixed_inter_downlink_gap` (P): inside one superframe, with the same tolerance.
- Each node's ascending slot is a slot it already owns today (`fixed_inter_keeps_first_slot`,
  P).
- A packet ready before the data band never arrives later than today
  (`safe_inter_never_later_small`, P, exhaustive for 4 indices and paths of up to 3 hops). A
  packet that becomes ready inside the data band can wait one superframe more than today for
  some start slots (`risk_inter_start_inside_band`, P), and one less for others. The data
  band is 8 to 100 slots out of 181 to 243.

What it gives up against the valley order: the turn at the manager. The manager's ascending
slot comes before the descending slots, so an answer leaves one superframe after the request
arrived. On the 4-node line a request and its answer take 193 slots, 96.5 s at SF7 (C),
where the firmware needs 278 s (P) and the idealised valley order 7.5 s (P). A network that
needs the answer inside the same superframe needs the valley order together with the late
dequeue, and the hardware measurement of 10.7.

### 10.3 Stale beacon values

A follower rebuilds its table only when it processes a beacon (`UpdateSlotTableIfDirty` in
`ProcessSyncBeacon`, network_service.cpp:3380). A node that misses the beacon of a superframe
in which the node count or the sync depth changed keeps the previous table until it hears a
beacon again. The first data slot is `(depth + 1) + count`, so both values move the data
band in every order. The maintainers' notes report an edge node that
received the beacon in 75 of 167 superframes, with the depth flapping between 2 and 3. So
this state is frequent on real networks today.

The warning was that one stale node may now collide with every other node. The count says
no. A node has two data slots, so it can transmit in at most two slots that are not its own.

| 10 nodes at the defaults, per stale node | Today | Valley | Interleaved |
|---|---|---|---|
| Own data slots still used, stale count (9 where the truth is 10) | 1 of 2 (P) | 0 of 2 (P) | 0 of 2, the two middle indices keep 1 (P) |
| Slots that are not its own in which it transmits | 1 (P) | 2 (P) | 2 (P) |
| Of those, slots that belong to another node (two transmitters). Sum over the 9 stale indices | 8 of 9 (P) | 17 of 18 (P) | 15 of 16 (P) |
| Own data slots still used, stale depth (one too high) | 1 of 2 (P) | 0 of 2, the manager excepted (P) | 0 of 2, one middle index keeps 1 (P) |

Theorems: `risk_stale_values_blast_radius` (the table), and for any network size
`safe_firmware_stale_keeps_one_slot`, `risk_valley_stale_count_keeps_no_slot`,
`risk_valley_stale_depth_keeps_no_slot`, `risk_inter_stale_keeps_no_slot` (P).

A stale total slot count changes the length of the node's superframe. Its next superframe
then starts some slots early or late, which is a shift of the whole table, the same case as
a stale depth (C, not modelled further).

Verdict: worse than today, in a bounded way. The blast radius doubles (2 slots, 2 other
nodes, where today 1 and 1). The stale node itself loses all its data capacity until its next
beacon, where today it loses half.

Can an order repair it. No. `risk_single_slots_lose_any_shift` (P): any order in which the
two slots of a node are not adjacent loses both under a shift of one slot. The tolerance of
today's order comes from the adjacent pair, and an adjacent pair is what makes the uplink
wait. Anchoring the descending half at a fixed boundary does not help either. The whole band
starts at `(depth + 1) + count`, so its first slot moves with the count in any layout that
keeps the control band in front of the data band.

What repairs it is outside the order.

- Close the beacon forwarding problem first (`sync_beacon_forwarding.md`, and the two other
  notes: timing sync skipped after a failed table build, start-time anchor not reset on a
  manager change). With a beacon in nearly every superframe the stale state lasts one
  superframe after a join, a leave or a depth change.
- Or add the rule: a node sends data only in a superframe whose beacon it has received. Then
  every transmitting node satisfies the hypotheses of `fixed_inter_exclusion` (P), so the
  stale case disappears for any order, today's included. The price is the data slots of
  every superframe without beacon, also when nothing changed. On the edge node of the note
  above that would be more than half of its superframes, so this rule is only acceptable
  once beacons arrive reliably.

### 10.4 Incomplete routing table

The type of a data slot is decided from the owner index alone (slot_scheduler.cpp:301-312):
TX when the index is the node's own, RX when a directly heard routing entry carries that
index, SLEEP otherwise. An order only changes which slot has which owner index.

- `safe_incomplete_rt_same_decision` (P): two slots with the same owner index get the same
  type and address in any two orders, with any routing table. A node that does not know or
  does not hear the index of its next hop sleeps through that node's slots in every order.
  The packet is lost today and lost with the new orders, the same packets.
- `safe_incomplete_rt_no_foreign_tx` (P): whatever the routing table holds, a node transmits
  in a data slot only when the slot is its own. An incomplete or wrong routing table cannot
  make a node transmit in another node's slot.
- `safe_empty_rt_sleeps` (P): a node with an empty routing table sleeps in every data slot
  that is not its own. It can send and cannot relay, as today.
- The node's own control index comes from the join response, not from the routing table, so
  the construction of the slot table itself does not depend on the routing table being
  complete, in any order.

The chain condition. The control index is the join order. A route follows the radio links.
The gain exists where the indices decrease along the uplink path.

| Path (8 nodes, 190 slots), superframe of arrival | Today | Valley | Interleaved |
|---|---|---|---|
| Line in join order, uplink from the far end | 6 (P) | 0 (P) | 0 (P) |
| Line whose physical order is `0 2 1 4 3 6 5 7`, uplink from the far end | 3 (P) | 2 (P) | 2 (P) |
| Line built in the reverse of the join order `0 7 6 5 4 3 2 1`, uplink from the far end | 0 (P) | 0 (P) | 0 (P) |

Theorems: `risk_zigzag_path_small_gain`, `safe_reverse_join_order_line`. A path that is not
monotone in index pays a superframe at some of its turns, in the new orders as today. For a
packet that is ready before the data band, the new orders are never a superframe slower than
today on any path (P for small networks: `valley_costs_at_most_4_slots_small`,
`safe_inter_never_later_small`). So a tree built in another order than the join order gets a
smaller gain and no loss.

### 10.5 A table rebuilt in the middle of a superframe

The slot handler reads the table at every slot transition. A rebuild at position c means the
old table up to c and the new one from c.

- Where the firmware rebuilds: a follower while it processes the beacon, so inside the sync
  band (network_service.cpp:3380). The manager at the superframe start (3495, 3628). Routing
  changes and timeouts only mark the table dirty.
- `safe_rebuild_before_data_band` with `no_data_tx_before_band` (P): a rebuild before the
  first data slot changes nothing in any of the three orders. The node transmits exactly in
  the slots of the new table, twice per superframe.
- A rebuild inside the data band can only happen to a node whose clock is far off, so that a
  beacon reaches it while it believes it is in its data band (the start-time anchor note).
  `risk_mid_band_rebuild` (P, 4-node line, worst position): rebuilt for a fifth node, a node
  transmits up to 3 times in that superframe today and up to 4 times with the valley or the
  interleaved order. Rebuilt for a longer sync band: 3 times in the three orders. When the
  band shrinks: at least 1 time today, 0 with the new orders.

Verdict: the same as today in the cases the firmware produces by design. One transmission
more in one superframe for a node that was already desynchronised.

### 10.6 The same disturbances for ideas 2 and 3

Selective control RX.

- Stale values and rebuilds: `safe_selective_tx_unchanged` (P). The idea changes no
  transmission, so it is disturbed exactly as today's control band. A control slot is slot
  `sync + index`. It does not depend on the node count. With a stale depth the whole control
  band is one slot off. Today the node listens in every control slot and still hears all
  frames but one. With selective listening it listens only in the shifted slots of its
  neighbours, so it can miss the control frames of all of them until its next beacon (C).
- Incomplete routing table: an index that no routing entry carries is listened to, so a node
  that just joined, or a node that does not know the network yet, loses nothing (P,
  `control_tx_heard_sel`).
- The trap: `risk_selective_sleeps_known_unheard` (P). Outside a scan superframe a node
  sleeps in the control slot of every index it knows and does not hear. A neighbour that
  fades for more than 3 superframes stops being heard (`HeardDirectlyWithin`,
  slot_scheduler.cpp:224). If its routing entry survives through another neighbour, it is
  never listened to again in the control band. The same for a link that appears between two
  nodes that already know each other through the routing table. Today the firmware listens
  to every index and recovers at the next frame that gets through.
- What is lost and for how long: the direct link, and the routes that would use it. The
  routes through other neighbours keep being refreshed, because those neighbours are heard.
  With a scan superframe every K superframes the link is listened to again at most `K - 1`
  superframes later (`fixed_selective_scan_period`, P). Without the scan superframe: for
  ever.

So the scan superframe is a mandatory part of idea 2. With K = 4 the saving on the 50-node
network goes from 45 control slots per superframe to about 34 on average (C), and a lost
link is retried within 3 superframes.

Direct slot lookup reads the same table as today's walk. Every disturbance acts on the table
and reaches both the same way (`gain_direct_lookup`, P).

### 10.7 Summary and what to test on hardware

| Situation | Today | Valley (first proposal) | Interleaved (repaired) |
|---|---|---|---|
| Stale node count or sync depth on one node | keeps 1 of 2 own data slots, 1 foreign slot | worse: 0 own slots, 2 foreign slots | worse: the same as valley |
| Routing table incomplete | sleeps through unknown owners, never transmits in a foreign slot | no worse (P) | no worse (P) |
| Path not in join order | waits at every hop to a lower index | no worse, smaller gain | no worse, smaller gain |
| Rebuild before the data band (the designed case) | 2 TX | no worse (P) | no worse (P) |
| Rebuild inside the data band (desynchronised node) | up to 3 TX | worse: up to 4 TX | worse: up to 4 TX |
| Relay one slot late | no effect | worse: 1 superframe per 2 hops, downlink slower than today | no worse (P) |
| Request and answer on the 4-node line, no relay late | superframe 3 | better: superframe 0 | better: superframe 1 |

Corrected recommendation.

1. Idea 1: do the repaired variant, the interleaved order. Do not do the valley order as
   first proposed. Keep it behind a configuration value that is off by default and equal on
   all nodes. Enable it on a network only after the beacon forwarding problem is closed, or
   together with the rule "no data TX in a superframe without beacon".
2. Idea 2: do it as proposed, with the scan superframe as a mandatory part and a scan also
   when the sync depth changes.
3. Idea 3: do it as proposed.
4. Independent of the order: the late dequeue in `TrySendGuardedMessage` is worth doing. It
   removes the case of `risk_next_slot_not_guaranteed` for today's firmware as well.

What must be tested on hardware before enabling the new order.

1. Relay timing. On a 3-node line with full-size packets at SF7 and SF12, log at the relay
   the time of the TX queue insertion in `ForwardDataMessage` and the time of the next
   `Slot transition`. Count the forwarded packets that reach the queue after the transition.
   With the interleaved order the packet must leave two slots after its reception in every
   case.
2. Beacon loss. Reproduce the line of `sync_beacon_forwarding.md` with a weak last link.
   Count the superframes without beacon per node and the changes of depth and node count.
   Under the interleaved order, compare the delivery of the edge node's data with today's
   order during the flapping.
3. Join under traffic. A 4-hop uplink flow runs, a node joins. Count lost and duplicated
   data packets in the two superframes after the join, today's order against the
   interleaved one.
4. Path not in join order. Power the nodes of a line in a scrambled order and measure the
   end-to-end delay in both directions.
5. Configuration mismatch. One node with the other order: the test must show the collision
   that `mixed_order_collides` predicts, so that the setting is treated as network-wide.
6. Manager change and warm restart with the new order, because the start-time anchor note
   applies to them.
7. Selective control RX. Remove a link for more than 3 superframes while another route
   exists, restore it, and check that the direct link is back within K superframes.

## 11. Verification against the firmware

This report is a study on the model. Nothing in it was measured on hardware, and none of the
ideas was checked by a test on the C++.

- The valley order of section 3.1 was replaced by the interleaved order of section 10.2 after
  the robustness check. Read section 3.1 with that in mind.
- The numbers for SF9 to SF12 change with pull request #161, which raises the superframe cap
  to 512 slots and makes the beacon 21 bytes long. Section 2 gives the new superframe lengths.
- The items of section 7 are candidates. None has a failing test on the real code.
