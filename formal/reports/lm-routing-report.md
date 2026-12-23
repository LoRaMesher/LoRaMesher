# LoRaMesher 2.0 routing: Lean model report

Audited C++ commit: 6f8ef0a. Folder: `LoRaMesher/Routing/`.
Build: `lake build LoRaMesher` (about 2 minutes, most of it the scenario theorems). No `sorry`, no
`native_decide`, no warnings. `LoRaMesher/Routing/Audit.lean` checks at every build that all 617
declarations depend only on `propext`, `Classical.choice`, `Quot.sound`.

Abbreviations: DV = `src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp`,
NNR = `src/types/protocols/lora_mesh/network_node_route.cpp`,
PDR = `src/types/protocols/lora_mesh/sliding_window_pdr.hpp`,
RTM = `src/types/messages/loramesher/routing_table_message.cpp`,
NS = `src/protocols/lora_mesh/services/network_service.cpp`.

Functions that the repair touches take a flag `fx`. `fx = false` is the firmware as it is.
`fx = true` is the proposed repair. The two differ only at places marked `FIX` in `Model.lean`.

## 1. What was modelled

| C++ | Lean (`Model.lean` unless noted) |
|---|---|
| PDR:28-65 `Expect`, `Received`, `GetPDR`, `IsReady`, `PopCount` | `Window.expect`, `Window.received`, `Window.pdr`, `Window.isReady`, `popCount` |
| NNR:15-55 `CalculateQuality`, `IsUnidirectional` | `Stats.quality`, `Stats.isUnidirectional` |
| NNR:57-152 `RecordLocalBroadcast`, `ExpectMessage`, `ReceivedMessage`, `UpdateRemoteQuality` | `Stats.recordLocalBroadcast`, `Stats.expect`, `Stats.receivedMsg`, `Stats.updateRemote` |
| NNR:196-245 `IsExpired`, `IsDirectNeighbor`, `CalculateRouteCost`, `IsBetterRouteThan` | `Node.isExpired`, `Node.isDirectNeighbor`, `routeCost`, `isBetterRoute` |
| NNR:280-312 `UpdateRouteInfo`, NNR:374-385 `ToRoutingTableEntry` | `Node.updateRouteInfo`, `Node.toEntry` |
| DV:32-63 `FindNextHop` | `Table.findNextHop` |
| DV:65-216 `UpdateRoute` | `Table.updateRoute` |
| DV:321-375 `RefreshRoute`, `RemoveInactiveNodes` | `Table.refreshRoute`, `Table.removeInactive` |
| DV:430-508 `GetNextBroadcastSlice` | `priorityPart`, `normalPart`, `Table.nextSlice` |
| DV:549-557 `DegradeRouteQuality` | `Table.degradeRouteQuality` |
| DV:685-799 `UpdateLinkStatistics`, `NotifyLocalRoutingBroadcast` | `Table.linkStatsAt`, `Table.updateLinkStatistics`, `Table.notifyLocalBroadcast` |
| DV:801-1185 `ProcessRoutingTableMessage` | `Table.handleSource`, `entryRoute`, `entryCaps`, `entryUpdate`, `Table.processEntry`, `Table.process` |
| DV:1189-1307 `GetNode`, `WouldExceedLimit`, `RemoveOldestNode`, `CalculateComprehensiveLinkQuality` | `getNode`, `modFirst`, `Table.wouldExceed`, `oldestGo`, `Table.removeOldest`, `comprehensiveQuality` |
| RTM:213-228 `GetReceptionQualityFor` | `receptionQualityFor` |
| NS:342-412, NS:1367-1405, NS:3440-3464 (how NetworkService drives the table) | `Sim.lean`: `broadcastOf`, `receive`, `Net.send`, `Net.superframeStart`, `Net.superframe`, `Net.run` |

Integer widths follow the C++: `uint8_t` hop counts and qualities, `uint16_t` cost, `uint32_t`
timestamps and counters, with the same wraparound and the same truncating casts.

Left out: the capability memory (`RememberCapabilities`, `RecallCapabilities`, modelled as "nothing
remembered"), `path_rtt`, RSSI and SNR floats, callbacks, logging, statistics counters, the mutex,
`AddNode`, `UpdateNode`, `RemoveNode`, `SetMaxNodes`, `Clear`, serialisation. The TDMA-aware part of
`NetworkService::FindNextHop` (NS:482-571) and the degrade step of
`ScheduleRoutingMessageExpectations` (NS:1688-1697) need the slot scheduler and are left out.
There are no routing sequence numbers in this firmware (`table_version` is written and logged, never
compared), so there is no freshness order to verify.

## 2. Properties proven

All hold for the firmware as it is unless the name starts with `fixed_`.

Metric and arithmetic (`Arith.lean`)
- `routeCost_toNat`: for quality not 0 the cost is exactly `min (hop * 65536 / quality) 65535`. The 32-bit product does not overflow and the 16-bit cast loses nothing.
- `routeCost_quality_zero`: quality 0 always has the worst cost 65535.
- `routeCost_ge_hops`: cost is at least `256 * hops`. No route looks better than a perfect path of its length. The cost never wraps.
- `routeCost_mono_hop`, `routeCost_anti_quality`: more hops never cost less, better quality never costs more.
- `hopViaSource_no_wrap`, `installed_hop_exceeds_advertised` (`Props.lean`): in `ProcessRoutingTableMessage` the `+ 1` on the hop count cannot wrap (guard at DV:1011), and the installed hop count is strictly above the advertised one.
- `isExpired_wrap_correct`: `IsExpired` is exact across the 2^32 ms wrap, if `last_seen` is not ahead of the current time.
- `ewma_decay_in_range`, `ewma_boost_in_range`, `remote_blend_in_range`, `bottleneck_in_range`: no cast to `uint8_t` in the link quality code truncates.

PDR window (`Pdr.lean`)
- `Window.ok_init`, `Window.ok_expect`, `Window.ok_received`: invariant of the window through `Reset`, `Expect`, `Received`. Hypothesis for `Received`: at least one slot was opened, which `ReceivedMessage` ensures (NNR:95-98).
- `Window.popCount_le_effective`, `Window.pdr_in_range`: set bits never exceed slots filled, so `GetPDR` is the true ratio in 0..255 with no truncation.

Entries loop (`Props.lean`)
- `entryUpdate_fixed_cases`, `fixed_route_via_source_has_advertised_metric`, `fixed_refresh_only_via_source`, `fixed_reactivation_only_via_source`: for every input, the repaired loop leaves an active route through the source only with exactly the advertised metric plus one hop, refreshes `last_seen` of an active route only through its next hop, and re-activates a route only through the sender.

Table (`Table.lean`, `Invariants.lean`)
- `aging_removes_unrefreshed`: an entry not refreshed for more than the node timeout is not in the table after `RemoveInactiveNodes`, also across the wrap.
- `oldestFixed_spec`: the repaired eviction picks a non-manager, non-protected node of maximal age, for every table.
- `process_noSelf`: for any entries, also malformed, if the frame source is not the node's own address then `ProcessRoutingTableMessage` never creates an entry for the node itself nor a route through itself.
- `process_withinCap`: for any entries, the table never holds more than `max_nodes_` nodes after `ProcessRoutingTableMessage`.

Slicing (`Slice.lean`)
- `priority_index_in_range`, `normal_window_in_range`: no read out of range in `GetNextBroadcastSlice`, whatever the stored cursors.
- `slice_length_le`: a slice never exceeds `max_entries`.
- `normal_rotation_covers`: with an unchanged table and a constant budget `nb > 0`, normal entry `i` is in slice number `i / nb`. Every normal entry is sent once per rotation.
- `priorityPart_nonempty`: with a budget of 2 or more, every slice carries a priority entry when one exists.

## 3. Defects

### D1. A route to a dead node never ages out (ghost route)
- Kind: bug. Likelihood: normal operation, any mesh where two neighbours share a next hop.
- C++: DV:1138-1140, `node_it->UpdateLastSeen(reception_timestamp)` runs for every advertised entry whose destination exists, whoever sent it and whether or not the route changed. The comment says the mention "proves it's still alive". It does not: the advertiser may hold the same stale route.
- Trigger (`Scenarios.lean`): nodes A, B, C, D. Links D-A, A-B, A-C, B-C. B and C reach D through A. D is switched off. A drops D and stops advertising it. B advertises D (2 hops, next hop A) to C and C does the same to B. Split horizon does not apply (next hop is A, not the receiver). The advertised route is worse than the held one, so nothing changes except `last_seen`. Neither B nor C ever expires D.
- Call path: radio frame, NS:1186 `ProcessReceivedMessage`, NS:409 `ProcessRoutingTableMessage`, DV:995 entries loop, DV:1027 node found, DV:1041 `IsBetterRoute` false, DV:1140 refresh. Aging at NS:3463, NS:328, DV:343 then never fires.
- Consequence: the dead node stays an active route in B and C for ever. `GetRoutingEntries` keeps advertising it, DATA for D is sent to A and dropped there (NS:2386 no route), the node count and anything derived from the table (slot table, rotation period) never shrink.
- Lean: `ghost_converged`, `defect_ghost_route` (40 superframes, 20 minutes after the death, timeouts 3 and 5 minutes: A has no entry, B and C still route to D), `defect_rumour_refreshes_last_seen` (general cause), `fixed_ghost_route`, `fixed_ghost_converged`, `fixed_refresh_only_via_source`.
- Suggested fix: refresh `last_seen` at DV:1140 only when `node_it->next_hop == source_address`. An accepted update already sets it in `UpdateRouteInfo`.
- GoogleTest sketch (fails today): add `kRemoteNode` through `kNeighbor1` (2 hops). Also add `kNeighbor2`. Then, 100 times, advance time by 10 s and feed a table from `kNeighbor2` holding `{kRemoteNode, hop 1, next_hop kNeighbor1}` plus an empty table from `kNeighbor1`, calling `RemoveInactiveNodes(now, 180000, 300000)` each round. Expect `FindNextHop(kRemoteNode) == 0` at the end. Today it returns `kNeighbor1`.

### D2. A relayed `reception_quality` hides a one-way link
- Kind: bug and spec mismatch (PROTOCOL_SPEC 4.3: "`reception_quality` is left at 0 in advertised entries so peers cannot inflate via us"). Likelihood: normal operation whenever a node learns a destination from a relay that already hears it, and the direct link is one-way or not yet heard.
- C++: DV:1150 `new_node.routing_entry = entry` copies the sender's `reception_quality` into the new node. NNR:378-383 `ToRoutingTableEntry` overwrites the field only when `messages_received >= kMinSamplesForQuality`, otherwise the copied value goes out. RTM:219-223 `GetReceptionQualityFor` treats any non-zero value as "this sender hears me".
- Trigger (`Scenarios.lean`): A and D hear each other. A and B hear each other. D hears B, B never hears D. A and D run 5 superframes, then B appears. B learns D from A's table with A's reception quality (231), and advertises D with 231 although B has 0 receptions from D. D reads 231 as B's reception of D, sets `remote_link_quality = 231`, never judges the link one-way and keeps B as a direct neighbour with quality 234.
- Consequence: unidirectional link detection is defeated in exactly the case it exists for. D sends everything for B (and for routes through B) into a link B cannot hear. The stale value also stays frozen for the life of the entry.
- Lean: `defect_reception_quality_echo`, `fixed_reception_quality_echo` (D judges the link one-way, quality 1, and reaches B through A), `fixed_reception_quality_needs_receptions` (general: a non-zero advertised value implies 3 direct receptions).
- Suggested fix: in `ToRoutingTableEntry` set `entry.reception_quality = 0` before the `if`, and clear `new_node.routing_entry.reception_quality` at DV:1150.
- GoogleTest sketch: on a fresh table call `ProcessRoutingTableMessage(kNeighbor1, {entry})` where `entry` is `{kRemoteNode, hop 1, reception_quality 200}`. Then `GetRoutingEntries(0)` must report `reception_quality == 0` for `kRemoteNode`. Today it reports 200.

### D3. A worse metric from the current next hop is ignored: permanent routing loop
- Kind: bug. Likelihood: normal operation with one lossy link (packet delivery about 50 %) in a triangle. No attacker needed.
- C++: DV:1041 and DV:1075, a route is updated only when `IsBetterRoute` holds, also when the advertisement comes from the route's own next hop. DV:1044-1074, an inactive route is taken from any third party after `reactivation_threshold_` tables. DV:1140 keeps all of them fresh (D1).
- Trigger (`Scenarios.lean`): A, B, E, D. Links D-A, A-B, B-E good, A-E works every second superframe. E reaches D through B (3 hops, cost 815) because the 2-hop path over the weak link costs 1032. D is switched off. A marks D inactive. A hears E advertise D (3 hops, next hop B) twice and installs D through E with 4 hops (DV:1055-1064). B hears A advertise D with 4 hops, worse than its 2 hops through A, and ignores it. Result: A to E to B to A, hop counts 4, 3, 2, stable.
- Consequence: three nodes hold a dead destination for ever and every DATA packet for it circles until its TTL (2 * max_hops, NS:2466) runs out, burning airtime in three TX slots per lap. PROTOCOL_SPEC 4.2 and 4.6 claim split horizon prevents loops. It only prevents two-node loops.
- Lean: `loop_converged`, `defect_routing_loop` (30 minutes after the death), `defect_routing_loop_walk` (path 3, 2, 1, 3, 2, 1 from node 1), `defect_routing_loop_early` (12 minutes), `defect_worse_metric_from_next_hop_ignored`, `defect_reactivation_on_hearsay`, `fixed_routing_loop`, `fixed_loop_converged`, `fixed_route_via_source_has_advertised_metric`, `fixed_reactivation_only_via_source`.
- Suggested fix, three parts in the entries loop: (1) when `node_it->next_hop == source_address` always call `UpdateRouteInfo` with the advertised metric, and when that metric is beyond `max_hops` (or `hop_count == 255`) mark the route inactive. (2) the D1 fix. (3) at the re-activation threshold always take the advertised route through the source. Part 3 changes behaviour that the existing test `ProcessRoutingMessageInactiveEntryWorseHopsReActivates` asserts (it expects the old 2-hop route to come back on the word of another neighbour), so that test must change. The `fixed_` theorems are proven with the three parts together. I did not prove which subset is enough.
- Honest limit of the fix: it does not make distance-vector routing loop free. Transient loops remain possible and are bounded by `max_hops` (the metric now counts up and the route is dropped) and by the TTL.
- GoogleTest sketch: install `kRemoteNode` through `kNeighbor1` with 2 hops. Feed a table from `kNeighbor1` with `{kRemoteNode, hop 3, next_hop kNeighbor2}`. Expect the stored hop count to be 4. Today it stays 2.

### D4. `RemoveInactiveNodes` leaves active routes through a timed-out neighbour
- Kind: bug and spec mismatch (PROTOCOL_SPEC 4.3: "every multi-hop route's next hop is an active direct neighbor"). Likelihood: depends on configuration. It needs the scaled route timeout to be shorter than `inactivation_threshold_` superframes: with the defaults (180 s, 10 misses, rotation of 1) a superframe longer than 18 s.
- C++: DV:342-351 marks the neighbour inactive with no cascade. DV:755 runs the cascade of `UpdateLinkStatistics` only for neighbours that are still active, so it never happens afterwards.
- Trigger: neighbour 1 last heard 181 s ago with 9 misses, destination 2 reached through it and mentioned 31 s ago. After cleanup and the next `UpdateLinkStatistics`, neighbour 1 is inactive and the route to 2 is still active through it. With D1 the route can stay for ever.
- Lean (`Table.lean`): `defect_timeout_without_cascade`, `fixed_timeout_without_cascade`. The network of `Scenarios.lean` (superframe 30 s) takes this path too.
- Suggested fix: in the first loop of `RemoveInactiveNodes`, when a node with `hop_count == 1` is marked inactive, also mark inactive the active routes with `next_hop` equal to it and `hop_count > 1`.
- GoogleTest sketch: add `kNeighbor1` at time 0, add `kRemoteNode` through it with `last_seen` 150000 (a second advertisement at that time), call `RemoveInactiveNodes(181000, 180000, 300000)`. Expect `FindNextHop(kRemoteNode) == 0`. Today it returns `kNeighbor1`.

### D5. Eviction at capacity picks the wrong node
- Kind: bug. Two triggers.
- (a) Needs 49.7 days of uptime and a full table. DV:1272 compares raw `last_seen` values. After the millisecond counter wraps, the freshest entries have the smallest values and are evicted first. Lean: `defect_evicts_freshest_after_wrap`, `fixed_evicts_freshest_after_wrap`, `oldestFixed_spec`.
- (b) Needs a full table that one neighbour's message can refresh completely (so `max_network_nodes` of at most about 25, or equal timestamps). All entries then carry the same `last_seen`, the strict `<` keeps the first in table order, and that can be the sender itself. Its entry is erased in the middle of processing its own table and the new route is installed through a neighbour that is no longer in the table. Lean: `defect_evicts_source_of_message`, `fixed_evicts_source_of_message`.
- Suggested fix: pass the current time to `RemoveOldestNode`, compare `now - last_seen`, and never evict the source of the message being processed.
- GoogleTest sketch for (a): `SetMaxNodes(3)`, add three neighbours with `last_seen` 0xFFFE0000, 4000, 0xFFFFF000, then add a fourth at time 5000. Expect the node with 0xFFFE0000 to be gone. Today the node with 4000 is gone.

### D6. With a slice capacity of one entry, priority (gateway) routes are never broadcast
- Kind: bug and spec mismatch (4.6: priority entries are emitted in every slice). Likelihood: low, needs `ComputeBroadcastSliceCapacity()` to return 1 (very small `max_packet_size`, or a control slot so short that the loop at NS:1349-1355 shrinks the slice to 1). At SF12 with 51 bytes the capacity is 3 and the defect does not occur.
- C++: DV:468-470 caps the priority budget at `max_entries - 1 = 0` whenever a normal entry exists.
- Lean (`Slice.lean`): `priorityPart_budget_one` (general), `defect_priority_starved_budget_one`, `fixed_priority_starved_budget_one`.
- Suggested fix: when `max_entries == 1` rotate all routes in one set.

### Fragile assumptions (no reachable trigger found from valid frames)
- `fragile_routeCost_hop_zero`, `fragile_hop_increment_wraps`: hop count 0 has cost 0 and beats every real route. `UpdateRoute` (DV:76) has no lower bound, and `NetworkService::UpdateRouteEntry` (NS:583) computes `hop_count + 1` in 8 bits so 255 becomes 0 and passes the limit. `UpdateRouteEntry` has no caller inside the library. The join and sync-beacon callers (NS:3298, NS:3613) also add to a hop count taken from a frame without a wrap check.
- `fragile_own_address_as_source`: `process_noSelf` needs the frame source to differ from the node's address. The routing path (NS:1186, NS:409, DV:812) has no such check, so a duplicate address or a forged frame makes the node its own neighbour.
- `fragile_isExpired_last_seen_ahead`: a `last_seen` ahead of the current time by 1 ms looks 49.7 days old. Relevant for restored snapshots.
- `fragile_pdr_restored_state`: `SetState` accepts windows that `Expect` and `Received` never produce, for which `GetPDR` truncates.
- `consecutive_missed` and `recovery_counter` are `uint8_t` and wrap. I found no consequence.

## 4. Candidates refuted
- Hop count overflow in `ProcessRoutingTableMessage`: refuted, DV:1011 guards it (`hopViaSource_no_wrap`).
- Cost overflow or a wrapped cost that looks good: refuted (`routeCost_toNat`, `routeCost_ge_hops`).
- Quality 0 or "unreachable" used as a route: cost is 65535. `FindNextHop` still returns such a route when it is the only one (best cost starts at 65535 with hop 255, and a real hop count is lower), which looks intended (last resort).
- Aging broken by the 32-bit wrap: refuted for `IsExpired` (`isExpired_wrap_correct`). Only eviction is wrong (D5a).
- Out-of-range read or oversized slice in `GetNextBroadcastSlice`: refuted (`Slice.lean`).
- Table growing past `max_nodes_`: refuted (`process_withinCap`).
- Route to self or through self from a received table: refuted under the source hypothesis (`process_noSelf`).
- PDR above 255 or truncated in normal operation: refuted (`Window.pdr_in_range`).
- Sequence number wraparound: not applicable, routing has no sequence numbers.

## 5. Limits of the model
- The scenario theorems use small networks with ideal slot timing, no slicing (tables fit one frame), cleanup at every superframe (the firmware runs it every 60 s at most) and links that are either heard or not heard in a superframe.
- The TDMA-aware part of `NetworkService::FindNextHop` and the degrade step for next hops without a slot are not modelled. They could change which next hop a packet takes, not what the table holds.
- The capability memory is not modelled. It only affects the `capabilities` byte of a re-learned node.
- Concurrency (mutex, tasks) and the real radio are not modelled.
- The `fixed_` theorems show the repair works on the scenarios and state its general per-entry properties. They do not prove global loop freedom, which distance-vector routing without sequence numbers cannot give.
- The repair is a Lean function, not C++. The C++ patch must be written and tested separately. One existing unit test changes (see D3).
- I could not run the C++ tests. Every claim about the C++ rests on reading the code at the lines cited.

## 6. Improvement ideas

### Withdraw lost routes explicitly (route poisoning)
- Change in the C++: when a route goes inactive, keep advertising it for a few slices with `hop_count = 255`. With the D3 repair the receiver marks its route inactive when that advertisement comes from its next hop. PROTOCOL_SPEC 10.6 already lists poisoning as future work, and the "Route Poisoning" heading in 4.2 is empty.
- Gain the model supports: today (with the repairs) each hop away from the failure waits one full route timeout, `max(route_timeout_ms, 3 * rotation_period)`, after the hop before it. In the scenario A drops the route in superframe 7 and B in superframe 13, six superframes later (`gain_baseline_withdraw_delay`). With a poisoned entry B drops it on the first table from A (`gain_poison_withdraws_in_one_message`). Failure detection at distance h goes from about h route timeouts to about h superframes (times the rotation length when the table is sliced).
- Cost and risk: inactive entries take slice space for a few broadcasts. Current firmware skips `hop_count >= 255` (`gain_poison_ignored_by_current_firmware`), so old nodes are not disturbed. A poisoned entry from a node that is not the next hop changes nothing (`gain_poison_only_from_next_hop`).
- How the model led to it: after repairing D1 the ghost route no longer lives for ever, but running the repaired network showed B still routing to the dead node for six more superframes. The only thing B waits for is silence, because A simply stops mentioning D. The repaired entries loop already had to handle "my next hop now says the destination is too far", and an advertisement with 255 hops is the extreme case of that. So the receiver side comes for free with the repair and only the sender side is new.

No other improvement is claimed. The model gave no evidence for smaller broadcasts or shorter paths.

## 7. Verification against the firmware

After this report was written, its findings were checked on the C++ of the repository
`LoRaMesher/LoRaMesher`. A finding counts as confirmed once a GoogleTest fails on the real code
for the reason the report gives. The text above is kept as it was written. This section says
what the check confirmed and where the model or the report was inaccurate.

| Finding | Result on the C++ | Issue | Pull request |
|---|---|---|---|
| D1, ghost route kept alive by neighbours | confirmed, fixed | #181 | #183 |
| D2, a neighbour's reception quality is relayed | confirmed, fixed | #163 | #165 |
| D3, routing loop towards a node that left | confirmed, fixed by expiry | #182 | #183 |
| D4, D5, D6 and the fragile assumptions | not checked yet | | |

Where the report was inaccurate:

- D1. The suggested fix refreshes `last_seen` only through the route's own next hop. On the
  real cleanup timing that change alone was not enough, and the pull request had to do more.
- D2. The copy of the advertised reception quality happens only in the branch that adds a new
  node to the table. An entry for a node that is already known does not take the value.
- D3. Part 1 of the suggested fix adopts the longer path from the next hop at once. On the
  code this inflated the network depth at join time. The merged fix expires such a route.
