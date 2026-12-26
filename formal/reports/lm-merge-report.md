# LoRaMesher: how two networks could merge into one

Date: 2026-12-24. Design study. No C++ was changed, nothing was run on hardware.

Question from the maintainers: two groups of nodes each formed a LoRaMesher network, with its own manager, its own `network_id`, its own superframe timing and slot table. How can they find out about each other and become one network?

Sources. Firmware read only: upstream main 6f8ef0a plus the zero slot duration fix (pull request #164), and the branch of pull request #161. The two upstream notes on this subject: `docs/todo_network_merge.md` and `docs/network_merge_design.md`. Earlier reports: [election](lm-election-report.md), [sleep](lm-sleep-report.md), [state machine](lm-fsm-report.md), [wire versioning](lm-wire-versioning-proposal.md). Literature survey: [lm-merge-literature.md](lm-merge-literature.md).

Lean files, folder [LoRaMesher/Merge](../LoRaMesher/Merge): [Today.lean](../LoRaMesher/Merge/Today.lean), [Overhear.lean](../LoRaMesher/Merge/Overhear.lean), [Decision.lean](../LoRaMesher/Merge/Decision.lean), [Follow.lean](../LoRaMesher/Merge/Follow.lean), [Handshake.lean](../LoRaMesher/Merge/Handshake.lean), [Switch.lean](../LoRaMesher/Merge/Switch.lean), [Audit.lean](../LoRaMesher/Merge/Audit.lean). `lake build LoRaMesher`: 214 jobs, no `sorry`, no `native_decide`, no new axiom, no warning. 111 theorems, 96 of them listed in the audit, all within `propext`, `Classical.choice`, `Quot.sound`.

How to read the numbers. **P**: proven in Lean for every size. **C**: computed, a value the Lean kernel evaluates from the firmware formulas at the default configuration. **E**: estimated by me, outside the model. Nothing in this report was measured on hardware.

## 1. Summary

1. Today two networks never merge. A member drops the beacon of another network without telling anybody. A manager writes a debug line. Three other frame types carry no network id at all and are accepted from strangers: ROUTE_TABLE, NM_CLAIM and data broadcasts. Two of these are defects (section 3.2).
2. Two networks in radio range usually do not even notice each other. With equal superframes a border node hears the other network at 13 % to 31 % of the possible time offsets (C) and at the other offsets it hears nothing for 25 to 319 days, because the clocks drift too slowly (C). At SF12 every network has the same superframe length, so this is the normal case there.
3. The problem has three parts: detection, decision, execution. Detection is the expensive part because its cost is paid for ever. The decision can be made safe with a short handshake (P). The execution can be a rejoin of every node or a switch of the whole network at one instant (P that no slot gets two owners).
4. Five proposals were assembled (table below). Recommendation: do A now, then D, then E as a second mode of D. Reasons in section 8.
5. The most frequent merge is probably one node against a network: an AUTO node that created its own network because its discovery window (30 s) is shorter than the superframe of the network next to it. A rule "a network of one node always yields and listens a lot" solves that case with no new frame.

## 2. Comparison table

Proposals: **A** detect and report. **B** follow the better network (member led, dissolve and rejoin). **C** bridge, no merge. **D** manager handshake, then dissolve and rejoin. **E** manager handshake, then batch hand-over with a timed switch.

| | A. Detect and report | B. Follow the better network | C. Bridge | D. Handshake and rejoin | E. Handshake and batch switch |
|---|---|---|---|---|---|
| Who decides | The application | Every node alone, static order of `Decision.lean` | Nobody | The two managers, order with size, one grant | As D |
| New frames | None. One application event | None. 12 bytes of "pointer" in the routing header for a few superframes | None | MERGE_REQ and MERGE_GRANT, 16 bytes each. 9 bytes more in the beacon of the moving network for N superframes | As D. The grant carries an index base |
| State added per node | 12 bytes per foreign network seen (E) | 24 bytes (E) | A second slot table, a second superframe timer, about 2 kB (E) | 20 bytes, and 8 more on a manager (E) | 28 bytes, and 8 more on a manager (E) |
| First contact to one network, 5+5 nodes, SF7 / SF9 / SF12 | never | 8 min / 16 min / 55 min (E) | never one network. Cross traffic after 5 to 7 min / 10 to 13 min / 33 to 44 min (E) | 17 min / 32 min / 1.8 h (E) | 13 min / 26 min / 1.5 h (E) |
| The same, 25+25 nodes | never | 26 min / 41 min / 2.4 h (E) | as above | 36 min / 57 min / 3.3 h (E). At SF12 the join storm breaks 1 % at the manager, paced joins take about 5 h (E) | 16 min / 26 min / 1.5 h (E) |
| The same, 1+50 nodes | never | The lone node joins: 4 min / 6 min / 22 min (E). Refused at the default limit of 50 nodes | as above | as B | as B |
| Data outage of the moving network | none | Until each node has rejoined. Relays leave first, so up to the whole time above | none | The whole rejoin: 6 superframes for 5 nodes, 14 for 25 (E) | Traffic inside the moving network: at most 1 superframe (E). Slots keep their owners (P) |
| Duty cycle cost of the merge | none | One join exchange per node | Bridge node sends in two networks, 0.5 % to 1.1 % (E from C) | Two frames per manager pair, one join exchange per node, beacon 15 to 164 ms longer for N superframes (C) | As D without the joins |
| Safe against both sides dissolving | n/a | Yes, static order is total (P). A stale frame of a dead network can pull nodes out (`risk_stale_frame_splits`) unless a node leaves only after its join was accepted (`fixed_join_before_leave`, P) | n/a | Yes for any loss, delay, duplication and crossing (`no_mutual_commit`, P) | As D, and no index twice (`merged_indices_distinct`, P), no two transmitters (`switch_no_double_tx`, P, clocks within 121 ms) |
| Capacity check before anybody moves | no | No. Nodes that do not fit are rejected one by one | Routing tables must hold both networks | Yes, in the grant | Yes, in the grant, on the highest index |
| Works with nodes that do not know it | Yes | A node that does not know it stays behind and elects a manager | Yes, only the bridge changes | Old nodes miss the announcement, lose their beacons and rejoin through today's fault recovery | The manager grants batch mode only when every member advertises it, else mode D |
| Forged frame | Wrong event only | One forged beacon moves every node that hears it | Bridge joins a fake network | One forged grant moves a network | As D |
| Code and test effort (E) | 2 to 4 days | 1 to 2 weeks | 4 to 6 weeks, touches the single slot table and the sleep logic | 2 to 3 weeks | D plus 2 to 3 weeks |
| Closest prior system | Zigbee conflict report, WirelessHART provisioning | Thread partition merge, Vasudevan leader election | Bluetooth scatternet gateways, 6TiSCH backbone | Thread order, CottonCandy rejoin, Motorola announcement | Motorola US7649873 countdown |

Detection is common to all five and is compared on its own in section 5.1, because its cost is paid when no other network ever appears.

## 3. What happens today

### 3.1 Each reception path

`ProcessReceivedMessage` (`src/protocols/lora_mesh/services/network_service.cpp` line 1172) dispatches on the type only. No path checks the network before the handler.

| Frame | Carries `network_id` | What a node of another network does with it | Lines | Lean |
|---|---|---|---|---|
| SYNC_BEACON, receiver is a member (NORMAL_OPERATION, JOINING) | yes | Dropped after a debug log. No clock change, no counter, no event. The missed beacon counter is not reset, so a foreign network does not hide the loss of the own manager | 3181 to 3191, 3219 | `today_member_drops_foreign_beacon` (P) |
| SYNC_BEACON, receiver is a manager | yes | Debug log only, `kNetworkMergeEnabled` is false | 3117 to 3133 | `today_manager_logs_foreign_beacon` (P) |
| SYNC_BEACON, receiver has no network (DISCOVERY, FAULT_RECOVERY, NM_ELECTION) | yes | Adopted: network id, manager, slot count, timing. A pending election is cancelled. The node joins | 3192, 3226 to 3250, 3338 to 3381 | `today_orphan_adopts_any_network` (P) |
| SYNC_BEACON with the same id and another manager (two halves of one network) | yes | A manager ignores it without a log. A member adopts it and flips manager and timing | 3122, 3183 | `today_manager_blind_to_same_id`, `today_member_adopts_same_id_other_manager` (P) |
| ROUTE_TABLE | no. The header has the manager address | Accepted in every state. The sender becomes a direct neighbour, its control slot index is stored, the routes it advertises are taken once it counts as an active neighbour. The header manager is used only when the node has none | 342 to 460, and `src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp` 811 to 1075 | `defect_foreign_routing_frame_inflates_control_band` |
| NM_CLAIM, receiver is a manager | yes, but never tested | The manager yields when the priority value in the claim is lower: it stops its beacons, takes the network id of the claim and goes to DISCOVERY. Not gated by the merge flag | 4130 to 4159 | `defect_foreign_claim_dissolves_manager` |
| NM_CLAIM, receiver in FAULT_RECOVERY or NM_ELECTION | yes, but never tested | Surrenders to a lower value, as inside one network | 4180 to 4206 | state machine report |
| JOIN_REQUEST, JOIN_RESPONSE | response only, logged only | A manager answers a request addressed to another manager. A joiner accepts a response from any manager | 1876, 2119 to 2170 | defect 3.3 of the [state machine report](lm-fsm-report.md), already filed |
| DATA, DATA_RELIABLE | no | Taken only when `next_hop` is the node. A stranger never names it, unless routes leaked through ROUTE_TABLE | 2296 to 2307 | |
| DATA_BROADCAST | no | Delivered to the application and forwarded into the own network, from any sender | 2604 to 2625 | `today_foreign_broadcast_crosses` (P) |

Does a foreign frame resynchronise the clock? Only through a beacon and only for a node without a network. Does it pollute the routing table? Yes, through ROUTE_TABLE. Does it trigger an election? No. It can end one (a foreign beacon cancels the backoff) and a foreign claim can remove a manager.

### 3.2 Two defects in today's handling

Both were found by reading and are stated on the reduced model of [Today.lean](../LoRaMesher/Merge/Today.lean). Neither is confirmed by a failing GoogleTest yet. The audit rule of this project is that nothing is filed without one.

**D1. A ROUTE_TABLE frame of another network changes the schedule.** `ProcessRoutingTableMessage` has no test on the state or on the network. The comment at lines 371 to 378 shows that cross-network tables were seen, and the guard that was added protects only `network_manager_`.
- Trigger. Manager 0x0001 of a network of three nodes hears one routing frame of node 0x0B07 of another network, whose own control slot index is 30. Line 418 stores index 30 for the stranger. `ComputeBandSizes` (`src/protocols/lora_mesh/services/slot_scheduler.cpp` line 89 to 107) takes the highest index in the routing table.
- Consequence. The control band grows from 3 to 31 slots and the data band with it (`defect_foreign_routing_frame_inflates_control_band`, C on the model). Strangers and the routes they advertise take rows of the routing table, and `ShouldAcceptJoin` (line 3024) counts rows, so a small network next to a large one rejects joiners (`defect_foreign_routing_frames_block_joins`, C on the model). A border member that is not the manager stores the stranger's index too and forwards it in its own routing entries (lines 438 to 450). I did not trace whether the manager then takes it from there.
- Likelihood. Needs two networks in range whose offsets let the frame be heard: 13 % to 31 % of pairs with equal superframes, every pair within a few superframes when the sizes differ at SF7 (section 4).
- Fix. Drop a ROUTE_TABLE frame whose header manager differs from the own manager when the node has one (`fixed_foreign_routing_frame_dropped`, `fixed_control_band_unchanged`, P). During a change of manager inside one network the header differs for a short time, so the real fix must accept the old and the new manager for a few superframes, or test a network id once the frame has one.
- Test sketch. Service in NETWORK_MANAGER state with two members. Feed `RoutingTableMessage::Create` from source 0x0B07 with header manager 0x0B01 and own control slot index 30. Expect the slot plan to keep 3 control slots. Today I expect 31.

**D2. A claim of another network removes a manager.** Same root as defect 3.2 of the state machine report (the manager branch of `ProcessNMClaim` runs with merge disabled). The new point is that the network id in the claim is never compared, so the election of a neighbouring network is enough. `defect_foreign_claim_dissolves_manager`, `fixed_foreign_claim_ignored` (P).

One more observation, outside the foreign handling. A node in DISCOVERY listens for three superframes of 10 slots of 1000 ms, which is 30 s (`src/protocols/lora_mesh/interfaces/i_superframe_service.hpp` line 105 to 111, `src/protocols/lora_mesh/services/superframe_service.cpp` line 342). The superframe of a running network of 10 nodes is 99 s, 191 s and 663 s. The window covers 30 %, 16 % and 4.5 % of it (`discovery_window_share_values`, C). If this reading is right, an AUTO node switched on next to a running network creates a second network most of the time. I did not trace every start path and did not test it. It would be the most common source of two networks.

## 4. The physical side: when does one network hear the other

### 4.1 When the radio is in receive

Slot table of `FillSlotTableLocked` (`src/protocols/lora_mesh/services/slot_scheduler.cpp` line 247 to 329): sync band, control band, data band, sleep, discovery tail. A member listens in sync slot 0, in the sync slots of its own layer and the layer above, in every control slot but its own, in the data slots of the nodes it hears, and in the discovery tail. Everything else is sleep.

| Node | Listening slots per superframe (C, `listenSlots_values`) |
|---|---|
| Leaf, 10 nodes, SF7 | 22 of 198 |
| Relay, 10 nodes, SF7 | 23 of 198 |
| Manager, 10 nodes, SF7 | 21 of 198 |
| Leaf, 50 nodes, SF7 | 64 of 243 |
| Manager alone, SF7 | 2 of 173 (`lone_manager_listens_values`) |

A node of the other network transmits its forwarded beacon and its routing frame, in two slots that are a few slots apart, plus data when it has some.

### 4.2 Equal superframes: a fixed offset

When both superframes have the same length the offset between them is constant. Either a border node hears the other network in the first superframe, or it never does until drift moves the offset.

| Border leaf hears the frames of a border leaf of the other network | Offsets that hear, out of all (C, `goodPhases_values`) | Longest run of deaf offsets (C) | Time to drift across it at 20 ppm between the managers (C, `drift_cross_values`) |
|---|---|---|---|
| 10 nodes, SF7 | 32 of 198, 16 % | 155 slots | 1076 h, 45 days |
| 10 nodes, SF9 | 32 of 255, 13 % | 212 slots | 2208 h, 92 days |
| 10 nodes, SF12 | 32 of 255, 13 % | 212 slots | 7655 h, 319 days |
| 50 nodes, SF7 | 76 of 243, 31 % | 88 slots | 611 h, 25 days |
| 50 nodes, SF12 | 76 of 255, 30 % | 88 slots | 3177 h, 132 days |

The beacon of the other manager alone is heard at 22 of 198 offsets. The counts are in whole slots. A frame that starts in the last listening slot of a run and ends after it is lost, so the true shares are a little lower (E).

So the chance per superframe is no chance at all: it is 13 % to 31 % of the pairs for ever, and nothing for the rest (`equal_superframes_never`, C, 300 superframes checked). The 20 ppm is my assumption for two crystals. At 40 ppm the times halve. Each network follows the crystal of its manager, so one relative drift applies to the whole pair.

When are superframes equal? At SF12 always, because every size hits the cap of 255 slots. At SF9 from 10 nodes up. At SF7 only for equal node counts (`superframe_sizes_values`, C: 173, 184, 198, 242, 243 slots for 1, 5, 10, 25, 50 nodes). Pull request 161 raises the cap to 512, which makes superframes differ more often at SF9 and SF12.

### 4.3 Unequal superframes: the offset steps

At SF7 two networks of different size have different superframes and the offset moves by the difference every superframe. Worst case over all starting offsets (C, `unequal_wait_values`):

| Listener | Other network | Hears it within |
|---|---|---|
| Leaf of 10 nodes | leaf of a 50 node network | 13 superframes, 26 min |
| Leaf of 10 nodes | leaf of a 5 node network | 14 superframes, 21 min |
| Leaf of 10 nodes | manager alone | 31 superframes, 45 min |
| Leaf of 50 nodes | manager alone | 7 superframes, 10 min |
| Leaf of 50 nodes | leaf of a 10 node network | 5 superframes, 8 min |

In this case detection is free and fast. It is a property of the duty cycle sizing of the superframe, nobody designed it.

### 4.4 Damage while two networks overlap

- With unequal superframes a given frame is hit by a foreign frame with a probability of about the sum of the two airtimes over the superframe: about 0.1 % to 1 % per audible foreign node (E).
- With equal superframes the damage is all or nothing. At a few offsets a frame is destroyed in every superframe. When drift brings two beacons together at a border node the overlap lasts 57 superframes at SF7 and 198 at SF12 at 20 ppm (`beacon_jam_superframes_values`, C). A member leaves its network after 5 missed beacons. It then listens in every slot, hears the other network and joins it. So over months, border nodes change sides one at a time. The capture effect of LoRa may save the stronger beacon. I do not know how often.
- With D1, a border node that hears the other network keeps strangers in its routing table for as long as it hears them.

### 4.5 The cases

| Case | Today | What a merge needs |
|---|---|---|
| (a) Overlap at one border node | Nothing, or D1 when the offset lets frames through | Detection at that node, then everything goes through it. If it dies during the merge the networks are apart again |
| (b) Overlap at several border nodes | As (a), at each | A rule against two merges started at once. The handshake gives it (P) |
| (c) A new node switched on between two networks that cannot hear each other | It joins the first beacon it hears, or creates a third network after 30 s | The node is the only link. It can detect the second network later. A merge then makes it the only relay between two halves. A bridge is no worse here |
| (d) One network split by a dead relay, both halves have a manager, the relay returns | Same `network_id`, so the managers are blind to each other and members flip. Permanent | Compare the manager address when the ids are equal. The halves have different superframe starts after the election, so detection is needed as in (a) |
| (e) A node carried from one network to the other | After 5 missed beacons it goes to FAULT_RECOVERY, hears the new network and joins. With role AUTO it may create its own network first | Nothing new. The singleton rule repairs the AUTO case |
| (f) 1 node against 50 | The lone manager listens in 2 slots of 173 and hears nothing. The 50 hear it within 7 superframes (C) and ignore it | The lone node should yield and should listen much more. Size in the order |
| (g) Different configuration | Different SF, bandwidth, frequency or sync word: the radios do not demodulate each other, nothing is detected and little is disturbed. Same radio settings and different protocol settings: frames are parsed and D1 applies | The `config_hash` of the versioned beacon. A mismatch means: never merge, report "incompatible network on this channel" |

A merge is impossible, and should be refused with a report, when: the hash or the wire version differs, the sum of the nodes or the highest index exceeds `max_network_nodes`, the two networks do not share a key (once the security layer exists), or the radios cannot hear each other at all. In the last case nobody finds out. A scan on other spreading factors would cost one full scan per SF and I see no user for it.

## 5. The design space

### 5.1 Detection

| Option | How | Guarantee | Cost for ever |
|---|---|---|---|
| D0. Overhear by chance | Today's listening slots | None with equal superframes. Within 5 to 31 superframes with unequal ones (C) | 0 |
| D1. Every frame is evidence | A ROUTE_TABLE whose header names another manager is a sign of another network, like a beacon with another id. One more comparison per frame | Raises the hearing offsets from 22 to 32 of 198 (C) | 0 |
| D2. Full scan | Every K superframes the node stays in receive for the longest superframe its configuration allows, still sending in its own slots | Hears every periodic frame of every audible node, for any offset | Once a day: 16, 25, 88 µA on average at SF7, SF9, SF12 with the cap of 255 slots, 34, 51, 177 µA with 512 (`daily_scan_values`, C). That is 1.1 %, 2.1 % and 7.0 % of the radio current of a leaf today (1400, 1180, 1250 µA in the sleep report) |
| D3. Sweeping listen slot | One extra receive slot per superframe at a position that moves (the idea of the upstream note) | Covers the superframe once in 198 or 255 superframes (5.4 h, 13.5 h, 47 h), if the offset is stable | 58, 45, 45 µA (`sweep_slot_values`, C). The same energy per coverage as D2, in small pieces that also cut the long sleep of the MCU |
| D4. Stray beacon | One extra copy of the own beacon per superframe at a moving position. Every node of the other network listens in its discovery tail in every superframe, so the tail is a rendezvous window that is already paid | Reaches the tail within 40 superframes of 198 slots, 51 of 255 (`stray_beacon_bound_values`, C): 66 min at SF7, 2.7 h at SF9, 9.4 h at SF12. Against a manager alone 173 superframes | 26, 45, 92 µA and 0.06 %, 0.10 %, 0.20 % of duty cycle (`stray_beacon_values`, C) |
| D5. Always listening node | A node on mains power keeps the radio in receive in its SLEEP slots | Within one superframe of the other network | 0 for the battery nodes |
| D6. CAD and long preamble | Periodic channel activity detection, and a wake-up frame with a preamble as long as the CAD period (LoRaWAN relay pattern) | Bounded by the CAD period | Not costed. The long preamble is paid from the 1 % budget, CAD on SX127x sees preambles only. Needs hardware measurements |
| D7. A node in DISCOVERY that hears two networks | It joins one and reports the other | Only when such a node exists | 0 |

Notes.
- D2 with K chosen by the application is the simplest bounded detector. "Once a day" is an example. A scan every hour costs 24 times more: 27 %, 51 % and 169 % of today's radio current.
- D4 is cheaper in energy than D2 for the same latency (26 µA for 66 min against 16 µA for 24 h at SF7) and it uses duty cycle. The beacon already carries the time since the superframe start, so one stray copy tells the hearer the exact schedule of the sender. The hearer can then send into the sender's discovery tail. Detection in one direction is enough to talk in both.
- A network of one node has nothing else to do. It should scan often (for example one scan, then after 2, 4, 8 superframes, up to a cap) and yield by a plain join. This is the "singleton always yields" rule of Thread.
- The literature finds no cheap bounded detector for two sleeping networks under a transmit duty cycle limit. D4 is my candidate for that gap: bounded (C for the stated tail sizes) and 0.06 % to 0.2 % of duty cycle. It is bounded only for equal superframes. With unequal ones the wait is random with the same mean (E), and those are the cases where D0 already works.

### 5.2 Decision

Options for the order: larger node count, older network, lower `network_id`, class of the manager. [Decision.lean](../LoRaMesher/Merge/Decision.lean) studies two.

- **Full order**: class first (a node with role NETWORK_MANAGER beats an elected AUTO manager), then the larger network, then the lower `network_id`, then the lower manager address. The last step makes case (d) decidable.
- **Static order**: the same without the size. The key of a network never changes.

Proven for both: never both survive (`Key.better_asymm`), two different keys are always ordered (`Key.better_total`), different managers give different keys (`keys_differ_of_managers`), exactly one side yields for any pair (`exactly_one_yields`), both sides name the same winner from the same pair (`winner_comm`), a network never yields to its own frame (`never_yields_to_self`). All P.

| | Full order (with size) | Static order |
|---|---|---|
| Fewest nodes have to move | yes | no. One node with a lower id dissolves 50 (`limit_static_small_beats_large`) |
| A merged network beats the old frames of both parents | yes (`merged_beats_both_old_keys`, P) | ties with the survivor, beats the other (`static_merged_key`, P) |
| Three networks: survivor independent of the order of the merges | no (`risk_size_order_dependent_survivor`). One network remains either way | yes (`static_three_order_independent`, P) |
| Both sides can decide alone from one frame | no. With sizes read at different times both can yield (`risk_snapshot_both_yield`) or neither (`risk_snapshot_neither_yields`) | yes (`static_ignores_size`, P) |

Consequence. With the size in the order no side may dissolve on its own comparison. The handshake of section 5.3 removes the problem: the order then only says who should ask, and safety no longer depends on the two sides agreeing.

Check against Thread. Thread compares: more than one router beats a singleton, then the leader weight, then the partition id. `Key.betterThread` is that order with the class as weight. It is total too (P). The two orders agree that an elected singleton yields to an elected network (`singleton_yields_in_both`, P). They differ in two places (`thread_order_differs`, C): a configured manager that is still alone against an elected network of 50 (this study keeps the configured manager, Thread keeps the 50), and 6 nodes against 5 with a lower id (this study keeps the 6, Thread ignores sizes above one). The first difference is a real question for the maintainers. The Motorola patent sides with this study (fixed infrastructure never yields).

### 5.3 Execution

- **Dissolve and rejoin.** The moving nodes go to DISCOVERY and join one by one. Reuses the join code. The manager admits 3 joiners per superframe (`kMaxPendingJoins`), so 5, 25 and 50 nodes need at least 2, 9 and 17 superframes (`rejoinSuperframes_values`, C). Nodes in DISCOVERY keep the radio in receive the whole time.
- **Bridge.** A border node is a member of both networks and routes between them.
- **Batch hand-over.** The moving network keeps its members and indices. Every node adds an index base. One number carries the whole renumbering.
- **Timed switch.** The moving manager announces the switch N superframes ahead in its beacon with a countdown. All nodes that heard one announcement switch at the same superframe (`all_switch_together`, P).

The handshake ([Handshake.lean](../LoRaMesher/Merge/Handshake.lean)). The manager that should move sends MERGE_REQ with a fresh number. A manager that is idle may answer MERGE_GRANT with that number and then holds a reservation. The requester commits only on a grant for its current number. A request times out, a reservation expires. The model has any number of managers, and frames may be lost, late, doubled or reordered. Frames are assumed not forged.

- Two managers never commit into each other (`no_mutual_commit`, P). This holds whatever the keys said and however the requests crossed.
- No cycle among three (`no_commit_cycle3`, P). Along any chain of commits the request times grow (`commit_chain_later`, P), and the network that the last requester moved into does not move (`last_committed_target_stays`, P). So not every network dissolves.
- A grant for an old request can never be used (`stale_grant_unusable`, P). A committed manager takes no further step (`committed_is_final`, P).
- When both ask at once nobody can grant and nobody commits until a timeout (`crossed_requests_block`, P). No harm, a retry with a random delay follows.
- When the request and the grant arrive the requester is committed after three steps (`happy_path_three_steps`, P).

### 5.4 What happens to the rest

| Item | Rejoin (B, D) | Batch switch (E) |
|---|---|---|
| Addresses | Unchanged. They are unique by construction (MAC based), an assumption of every proposal | Unchanged |
| Control slot indices | New ones, in join order | Old index plus base. No index twice when the survivor kept its indices below the base (`merged_indices_distinct`, P), all in range when the block fits (`merged_indices_in_range`, P) |
| Data slots | Follow the new index | Follow the index, no rule of their own (`data_slot_one_owner`, P) |
| Routes | Lost on the moving side (`ResetNetworkState` clears the table), relearnt | Kept inside each side. Routes across the border arrive with the normal routing frames, about one hop per superframe (E) |
| Queued reliable messages | The firmware has resume and abandon paths for open reliable messages. I did not trace what a rejoin does to them | Stay queued. The retransmission timers see one late superframe (E) |
| Sync depth | Learnt at the join | The moved nodes do not know their hop distance to the new manager. They listen in the whole sync band until the first beacon (the firmware has `ExpandSyncBeaconListening`). The depth then grows and moves every slot after the sync band, which is the stale depth weakness the slot report already describes |
| Sleeping nodes | A node that slept through the announcement finds no beacon, goes to FAULT_RECOVERY and joins as today | The same. Until it notices, it transmits on the old schedule and can collide (`risk_straggler_overlaps`) for up to 5 superframes |
| Capacity | Nodes beyond `max_network_nodes` are rejected and stay homeless or elect again | Checked before anybody moves. 25+25 fits exactly in 50, 1+50 does not (`capacity_fits_values`, `risk_capacity_1_plus_50`). Sparse indices can overflow although the counts fit (`risk_sparse_indices_overflow`). Then fall back to rejoin |
| Superframe length | Grows join by join, each change is announced in the beacon | Grows once at the switch |

## 6. The five proposals

Common to B, D and E: the versioned beacon of the wire proposal (type 0x41, `wire_version`, `layout_flags`, `config_hash`). A merge is considered only when version, flags and hash are equal. A merge-capable node sets one capability bit in its routing header. Guards taken from the literature: a minimum link margin on the foreign frame, two foreign beacons in successive superframes before acting, at most one merge attempt per network pair per fixed number of superframes.

### A. Detect and report

- What. Fix D1 and D2. Count foreign frames. Raise one application event per foreign network: `network_id`, manager, node count, RSSI, compatible or the reason why it is refused. Optional full scan (D2) with a period the application sets, 0 by default. A node on mains may listen always (D5).
- Wire. Nothing. State: one record of about 12 bytes per foreign network.
- Time. Not applicable. The application decides: change channel, restart the smaller network, call a future merge API.
- Failure modes. A forged beacon produces a wrong event.
- Closest prior system. The Zigbee conflict report and the provisioning model of WirelessHART. It differs by doing nothing automatic.

### B. Follow the better network

- What. Every node knows the static rank of its network. A node that hears a beacon of a lower rank puts a pointer (id, manager, time offset of that network) in its routing header for a few superframes so that the rest of its network learns where to listen, then joins the better network through its discovery tail and leaves its own when the join is accepted. Its neighbours follow. The manager goes last.
- Proven ([Follow.lean](../LoRaMesher/Merge/Follow.lean), any number of nodes and networks, directed links). A node never goes back (`runEv_le`, P). No rank appears that was not there (`runEv_ge`, P). When every link delivers once per phase, after h phases every node within h links of the best network is in it (`follow_one_network`, P). The merged network stays whole under any reception among its nodes (`merged_is_stable`, P).
- Remains. A late or forged frame of a lower rank pulls a node out (`risk_stale_frame_splits`). Closed by "leave only after the new manager accepted the join" when no manager answers for a lower rank (`fixed_join_before_leave`, P). A one-way border link merges nothing when the better network is on the deaf side (`risk_one_way_border_no_merge`, P). No capacity check. Nodes that do not fit are rejected one at a time after their neighbours left. The static order lets a small network eat a large one. Relays leave before leaves, so the moving network falls apart and its AUTO members may elect managers during the move.
- Time (E). Border join 2 superframes, then 3 joins per superframe, plus one superframe per hop layer.
- Closest prior system. Thread: the border router reattaches and the change spreads ring by ring. It differs by the pointer (Thread routers listen always and need none) and by join-before-leave.

### C. Bridge, no merge

- What. A border node joins the second network as an ordinary member and stays in the first. It keeps two slot tables and two superframe timers and advertises the routes of each side to the other.
- For. No decision, no outage, no renumbering. If the bridge dies both networks are as before. It is the honest answer to case (c), where a merge would put the same single node between two halves anyway.
- Against. The firmware has one slot table, one superframe service and one sleep schedule per node. The bridge listens and sends in two schedules, so about double the radio energy and 0.5 % to 1.1 % of duty cycle (E from the TX shares of the sleep report). The two schedules overlap at the bridge at some offsets, and with drift the conflicts come and go. Each routing table must hold both networks, and `max_network_nodes` also caps the table. The two networks keep colliding with each other for ever (section 4.4). With D1 fixed, the fix must let the bridge's routes through.
- Closest prior system. Bluetooth scatternet gateways and the 6TiSCH backbone. The literature notes that a single channel TDMA node cannot bridge two timings without doubling its awake time. That matches.

### D. Manager handshake, then dissolve and rejoin

1. A border node detects a compatible foreign network and reports it to its manager (FOREIGN_REPORT, 16 bytes, or 10 bytes in the routing header).
2. The manager whose key loses sends MERGE_REQ through the border node into the discovery tail of the other network. A node there forwards it to its manager like a join request.
3. The other manager checks that it is idle and that the nodes fit. It answers MERGE_GRANT and holds the reservation.
4. The requester puts the announcement in its beacon for N superframes (N = 3): target id, target manager, time offset to the target superframe, countdown. Relays forward it with the beacon.
5. At the countdown end every node of the moving network goes to a MIGRATING state: it follows the target's sync band at the announced offset and joins when it hears a target beacon. Nodes far from the border wait for their neighbours to join first. No election runs in this state.

- Wire (C for the airtimes, `merge_frame_airtime_values`). MERGE_REQ, 6 + 10 bytes: request number 1, own network id 2, class and flags 1, node count 1, highest index 1, target id 2, target manager 2. MERGE_GRANT, 6 + 10 bytes: request number 1, status 1 (granted, no room, busy, incompatible), mode 1, index base 1, lifetime in superframes 1, network id 2, new slot count 2, new depth 1. Airtime of each 51, 165, 1319 ms at SF7, SF9, SF12. Beacon with the announcement: 30 bytes where today it has 21, airtime 72, 226, 1647 ms (21 bytes: 57, 185, 1483 ms). The 9 bytes: target id 2, target manager 2, index base 1, countdown 1, offset 3.
- Time (E). Handshake about 4 superframes, announcement 3, rejoin as in B.
- Duty cycle. The join storm is the cost. At SF12 one join answer is about 1.3 s of airtime per hop. 25 joins in 9 superframes add about 0.5 % to a manager that is already at its limit (the manager sits at 1.0 % to 1.15 % at SF12 per the versioning report). To stay legal the joins must be paced to about one per superframe, which is 25 superframes or 4.6 h (E). The literature found no source that costs this. It is the main argument for E on slow networks.
- Failure modes. Lost request or grant: timeout, retry, nothing changed (P). Border node dies after the grant: the moving network dissolves towards a network it can no longer hear. Its nodes stay in MIGRATING until a timeout, then elect as today. One-way border link: the request or the grant does not get through, no merge. Two border nodes act at once: one request number, one grant (P). A third network: section 5.3 (P). Flapping: a committed manager is final (P), a merged network beats the old keys (P), one attempt per pair per period.
- Closest prior system. The decision is Thread's order with size added. The announcement is Motorola's. The rejoin is CottonCandy's (14 nodes in 5 to 7 duty cycles). It differs by the grant with a capacity check before anybody leaves. No system in the survey has that step.

### E. Manager handshake, then batch hand-over with a timed switch

Steps 1 to 4 as D, with `mode = batch` and an index base in the grant. Step 5 changes: at the countdown end every moving node stops at its superframe boundary, waits the announced offset, and continues on the surviving network's schedule with its old index plus the base. No join. The surviving manager announces the new node count and slot count in its beacon from the same superframe on.

- Proven ([Switch.lean](../LoRaMesher/Merge/Switch.lean)). No index twice and all in range (P, hypotheses: distinct indices on each side, the survivor's indices below the base, the block fits). All nodes that heard one of the N announcements switch at the same superframe (P). No two nodes transmit at the same real time before, across and after the switch when their clocks differ by at most E and a frame plus E fits in a slot (`switch_no_double_tx`, P). With the largest frame E may be 121, 135 and 134 ms at SF7, SF9, SF12 (`clock_room_values`, C). The merge ends at most r + g + N superframes after first contact when the request arrives within r, the grant within g and each node hears one announcement (`batch_merge_terminates`, P). The reservation outlives the landing when its lifetime covers the grant delay and N + 1 superframes (`reservation_covers_landing`, P).
- Remains. A node that heard no announcement stays on the old schedule and can collide until it notices (`risk_straggler_overlaps`, C). A reservation that expires early gives one index to two nodes (`risk_reservation_expired_duplicate_index`, C). The offset is measured by the border node: an error above 50 ms in one direction or 71 to 85 ms in the other (`phase_room_values`, C) means the moved nodes are not received until their first beacon of the new manager corrects them. The moved nodes do not know their sync layer in the first superframe. Whether the firmware can change the control slot index, the node count and the superframe start of a running node without a reset is not known to me: today these are written only at join, resume and creation.
- Time (E). Handshake 4 superframes, announcement 3, one more for the first beacon. Independent of the size.
- Closest prior system. Motorola US7649873: merge flag, countdown, all resynchronise at one instant. It differs in three places: the grant and reservation before the announcement, the index block so that the slot table is carried over (the survey found nobody who merges two slot tables), and the proof.

## 7. Security

I did not read the draft security specification. I know it through the versioning report: a secured beacon carries a 3 byte counter and a 4 byte MIC.

- Today, without any merge, a forged NM_CLAIM with a low priority value removes a manager (D2) and a forged beacon captures every node that is in discovery.
- Every merge proposal adds a frame that can dissolve a network: a better beacon in B, a grant in D and E, the announcement in the beacon in D and E.
- What the merge needs. The MIC on the beacon, on MERGE_REQ and on MERGE_GRANT, under a key that both networks hold. A counter or the request number against replay. The request number already makes an old grant useless (P), a replayed announcement is ignored by nodes that have left that network.
- The key also answers the question "should these two networks merge at all". Two unrelated owners on the same channel must never merge. Thread says it this way: credentials define the network, radio contact defines the partition. Until the key exists, a merge should be off by default and enabled by a configured group id that goes into the `config_hash`.
- A 16 bit `network_id` collides between strangers. The manager address next to it (already in the beacon) is the longer identifier.

## 8. Discussion and recommendation

The users: small ESP32 networks, battery nodes, 1 % duty cycle, long superframes, a small team.

1. **Detection decides the energy bill, and most deployments will never see a second network.** So the default must cost nothing: D0 and D1. Bounded detection (D2 or D4) is a setting. A node on mains listens always (D5). A network of one node scans often.
2. **The most common case is the smallest.** One node that started alone, or a node carried elsewhere. For these the singleton rule is enough: it yields by a plain join. No handshake, no new frame. This step is worth doing before any real merge.
3. **Between real networks, a manager handshake is worth its two frames.** It gives the capacity check before anybody moves and removes "both dissolve" for any loss pattern (P). B has neither. B is the least code, and I would keep it only as the rule for case (d), where the two halves were one network and fit by construction.
4. **Rejoin is acceptable at SF7 and for small networks, and too slow at SF12.** 25 nodes at SF12 need 3 to 5 hours with radios in receive. The batch switch needs 1.5 hours with radios as usual, for any size (E). E costs more thought in the firmware: changing index, node count and superframe start on a running node.
5. **The bridge is the wrong default.** It doubles the cost of one battery node for ever and touches the parts of the firmware that are single by design. It remains the right answer when a merge is refused for capacity.

Recommended order.

| Step | Content | Why now |
|---|---|---|
| 0 | Fix D1 and D2 after confirming them with tests. Count and report foreign networks (proposal A). Decide the beacon fields before pull request 161 freezes the layout: one layout flag "merge announcement follows", one capability bit | Cheap, useful alone, and the beacon is about to break anyway |
| 1 | Singleton rule and optional scan: a network of one node scans with backoff and joins what it finds. Mains nodes listen in sleep slots. Check the 30 s discovery window | Covers cases (e), (f) and the cold start |
| 2 | Proposal D: REQ, GRANT, announcement, MIGRATING state. Off by default until a group id or the key exists | Covers (a), (b), (d) at SF7 and SF9 |
| 3 | Proposal E as `mode = batch` of the same grant | When SF12 or networks above about 15 nodes need it |

What must be measured on hardware.
- The relative drift of two managers, at room temperature and outdoors. Every time in section 4.2 scales with it.
- Whether a frame that spans two consecutive listening slots is received.
- How often a border node really hears a foreign network, with two networks of equal size at SF9 or SF12.
- The capture effect when two beacons overlap.
- The accuracy of a superframe offset measured from one received beacon. E needs better than 50 ms.
- The current of a full scan and of CAD on the boards in use.
- The time and airtime of 10 simultaneous rejoins. No estimate of the join storm in this report rests on a measurement.

What I do not know.
- Whether D1 shows on the real code as the model says. It needs the test.
- Whether the 30 s discovery window is as short in every start path as the constants say.
- How long a MERGE_REQ takes through a multi hop network. I assumed one superframe per direction per network.
- What the firmware does to open reliable messages on a rejoin.
- Whether the stray beacon (D4) disturbs the own network. The own members sleep at that time by construction, and a member that does hear it would have to ignore it by a flag.
- All times marked E. They are sums of superframes with assumed frame deliveries. Loss lengthens all of them.

## 9. Lean model: what is proven and what is not

| File | Content | Main results |
|---|---|---|
| [Today.lean](../LoRaMesher/Merge/Today.lean) | Beacon gate, manager branch of the claim, sender insertion of ROUTE_TABLE, control band of the manager | 6 `today_`, 3 `defect_`, 4 `fixed_` |
| [Overhear.lean](../LoRaMesher/Merge/Overhear.lean) | Slot kinds, hearing offsets, drift, cost of each detector | 16 `_values` theorems, all C |
| [Decision.lean](../LoRaMesher/Merge/Decision.lean) | Full order, static order, Thread order, merge of keys | Strict total order (P), agreement (P), 4 `risk_` or `limit_` |
| [Follow.lean](../LoRaMesher/Merge/Follow.lean) | Proposal B as a transition system | No return, termination in h phases, stability (P), 2 `risk_`, 1 `fixed_` |
| [Handshake.lean](../LoRaMesher/Merge/Handshake.lean) | REQ and GRANT among any number of managers, inductive invariant | No mutual commit, no 3 cycle, a survivor exists, stale grants useless (P) |
| [Switch.lean](../LoRaMesher/Merge/Switch.lean) | Index block, countdown, real time of transmissions | Distinct indices, one switch instant, no double transmitter, bounded end (P), 4 `risk_` |

Limits of the model.
- `Today.lean` mirrors three decisions and leaves out timing, link quality, route selection and `RemoveOldestNode`. Its defects are claims about the model until a test confirms them.
- `Overhear.lean` counts whole slots, idle networks and one pair of border nodes. Frames across slot ends, data traffic and several border pairs are not modelled. The node placements are examples.
- `Follow.lean`, `Handshake.lean` and `Switch.lean` are models of proposals that do not exist in C++. They show that the rules are consistent. They say nothing about an implementation.
- The handshake proof assumes that frames are not forged and that request numbers do not wrap. A one byte number wraps after 256 requests of one manager.
- The proofs of B, of the handshake and of the switch are separate. Nothing proves the combination, for example a manager election inside the moving network during the countdown.
- `switch_no_double_tx` covers nodes that all switch. It gives one transmission per node per superframe. Data slots follow the same argument through the index and are not written out.
- No theorem covers detection with drift, the join storm, or energy during a merge. Those are C or E.

## 10. Open questions for the maintainers

1. Should two networks merge automatically at all, or only inside one deployment? Until the security key exists, is a configured group id acceptable as the gate?
2. A configured NETWORK_MANAGER that is alone meets an elected network of 50. Who yields? This study keeps the configured manager, Thread would keep the 50.
3. Is "larger network survives" wanted, with the handshake it requires, or is "lower id survives" good enough for your deployments?
4. Detection budget for battery nodes: no scan, one scan a day (1 % to 7 % more radio energy), or the stray beacon (0.06 % to 0.2 % of duty cycle)?
5. Is spending duty cycle on a stray beacon acceptable at SF12, where the manager is already at its limit?
6. Should the beacon reserve the layout flag and the 9 byte announcement now, before pull request 161 fixes the layout? At SF9 the beacon has no free byte, so the announcement exists only while a merge runs.
7. Is the 30 s discovery window intended? If a cold AUTO node really creates a second network most of the time, lengthening the window to one maximal superframe would remove most merges before they are needed.
8. D1 and D2: do you want the tests written and the issues filed now, or together with step 0?
9. Is case (c), a single node between two networks, a real deployment for you? If yes the bridge deserves a second look for that case alone.
