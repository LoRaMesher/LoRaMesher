# LoRaMesher network manager election: how it works today, where it fails, a design that is proven

Component folder: `LoRaMesher/Election/`. Audited C++ commit: 6f8ef0a.
Build: `lake build LoRaMesher`. No `sorry`, no `native_decide`, no new axioms, no warnings.
`LoRaMesher/Election/Audit.lean` prints the axioms of 48 theorems. All depend on `propext`,
`Classical.choice`, `Quot.sound` at most.

Every number in this report carries one of three marks.

- **P** proven in Lean as a theorem about the model.
- **C** computed from the code: the C++ formula is mirrored in Lean and the value is a
  kernel-checked evaluation for the default configuration.
- **E** estimated by hand from a formula, not checked by Lean.

Short form of the result.

1. Today the election ends with one manager only when every orphan that can be elected hears
   every other one and no claim is lost. A claim is sent once and never relayed. On a multi-hop
   network two orphans that do not hear each other both become manager, with no frame lost and
   with the address tie-break already in place. One direction of one link failing is enough too.
2. It is slow because the superframe is long. With the default configuration a superframe lasts
   99 s at SF7, 191.25 s at SF9 and 663 s at SF12 for 10 nodes. A new manager sends its
   first beacon up to 7 superframes after the last beacon of the old one, and all nodes then
   rejoin at 3 per superframe.
3. The proposed design keeps the TDMA schedule alive, lets the members take over in a fixed
   order given by the control slot index they already hold, and adds one byte (a term counter)
   to two frames. It is proven for any number of nodes: one manager, first beacon at most 5
   superframes after the last beacon of the dead manager with the default threshold, nobody
   rejoins.

Files.

| File | Content |
|---|---|
| `LoRaMesher/Election/Numbers.lean` | time on air, slot, superframe, backoff, as the firmware computes them |
| `LoRaMesher/Election/Today.lean` | today's election on topologies with hidden nodes and lost frames, time of today's election |
| `LoRaMesher/Election/Flood.lean` | merge rule of the design, any number of nodes, any topology |
| `LoRaMesher/Election/Succession.lean` | ranked succession on the surviving schedule, any number of nodes |
| `LoRaMesher/Election/Design.lean` | the design theorem, comparison on the wire, times of the candidates |
| `LoRaMesher/Election/Audit.lean` | axiom audit |

---

## Part 1. The election as it is today

All line numbers are in `src/protocols/lora_mesh/services/network_service.cpp` unless another
file is named.

### 1.1 Who can start an election and when

Only a member in NORMAL_OPERATION that stops hearing sync beacons, and only if its role is AUTO
or NETWORK_MANAGER. A NODE_ONLY node never elects (`StartElectionBackoff` 4004-4007).

| Step | Code | What happens |
|---|---|---|
| Missed beacon count | `HandleSuperframeStart` 3536-3561 | At each superframe start without a beacon in the last half superframe the counter `no_received_sync_beacon_count_` grows by one. A received beacon sets it to 0 (3413). |
| 2 missed | `kExpandListeningThreshold` = 2, slot_scheduler.hpp:35 | The node listens in every sync slot. |
| 5 missed | `kMaxNoReceivedSyncBeacons` = 5, network_service.hpp:50 | State FAULT_RECOVERY, `StartElectionBackoff()`. This is 5 superframes after the last beacon the node heard. |
| Backoff | `StartElectionBackoff` 4003-4047 | A one-shot timer. All slots become DISCOVERY_RX so a claim is heard in any slot. |
| Backoff expires | `CheckElectionBackoff` 4059-4073 | The node queues one NM_CLAIM and enters NM_ELECTION. |
| Counter-claim window | `GetNMElectionTimeout` 2958-2967 | Two slot durations. |
| Window closes | `PerformNMElection` 2969-2993 | `CreateNetwork()`: the node is NETWORK_MANAGER. |

The backoff in milliseconds (`backoffMs` in `Numbers.lean`, mirror of lines 4016-4034):

```
listen_window = max(5000, superframe_ms * (2 + 4 * (hops_to_nm - 1)))
backoff       = listen_window
              + role_bonus   (0 for role NETWORK_MANAGER, 5000 for AUTO)
              + addr_bonus   (5000 * (address & 0xFF) / 256, so 0 to 4980)
              + jitter       (random, 0 to 2500)
```

For an AUTO node the backoff lies between `listen_window + 5000` and `listen_window + 12480` ms
(**P**, `backoff_auto_bounds`). For superframes of 2.5 s or more the listen window is a whole
number of superframes: 2 for a node one hop from the old manager, 6 at two hops, 10 at three hops
(**P**, `listenWindow_superframes`). The comment in the code gives the reason: a manager that only
reset should be heard again before anyone replaces it, and each relay on the path has to rejoin
before it forwards beacons again.

Other ways into the same code: a surrendered node whose winner stayed silent for six discovery
windows (`PerformDiscovery` 2910-2934, `kMaxSurrenderDiscoveryRetries` = 5), and a role change to
NETWORK_MANAGER at run time (`ApplyRoleChange` 4220-4297).

### 1.2 What a claim carries

NM_CLAIM, type 0x47, 10 bytes on the air: base header (destination broadcast, source, type,
payload size, 6 bytes) plus `election_priority` (1 byte), `network_node_count` (1 byte) and
`network_id` (2 bytes) (`nm_claim_header.hpp:86-90`). It is queued for the DISCOVERY_TX slot type
and leaves in the next slot (`SendNMClaim` 4075-4098).

The priority is `ComputeElectionPriority` 3986-4001: 0xFF for NODE_ONLY, else a role base (0 for
NETWORK_MANAGER, 64 for AUTO) plus `(address & 0xFF) >> 1`. Lower wins.

`network_node_count` is written by the sender and read by nobody. The source address is read for
the log only. Both facts are in the earlier report ([lm-fsm-report.md](lm-fsm-report.md), defect 3.1).

**A claim is not relayed.** `ProcessNMClaim` 4108-4218 has no forwarding branch and no other code
handles `MessageType::NM_CLAIM` (the only dispatch is line 1204). A claim reaches the direct
neighbours of the claimant that are listening, once.

### 1.3 How a receiver compares (`ProcessNMClaim` 4108-4218)

| Receiver state | Their priority lower (stronger) | Their priority higher (weaker) | Equal |
|---|---|---|---|
| NETWORK_MANAGER | yields: adopts the network id, state DISCOVERY, stops beaconing | sends its own NM_CLAIM as counter-claim | counter-claim |
| FAULT_RECOVERY, backoff running | surrenders: cancels the backoff, `surrendered_in_election_`, state DISCOVERY | claims at once (queues NM_CLAIM, enters NM_ELECTION) | ignores |
| NM_ELECTION | surrenders, state DISCOVERY | ignores | ignores |
| DISCOVERY, JOINING, NORMAL_OPERATION, INITIALIZING | ignores | ignores | ignores |

The NETWORK_MANAGER row runs even though `kNetworkMergeEnabled` is false. The flag only gates
the call that would make a manager send a claim when it hears a foreign beacon (3120-3121).

### 1.4 What the winner and the losers do next

Winner (`CreateNetwork` 1445-1541): stops the superframe, keeps the old `network_id_` (it is not
0), sets itself as manager with control slot index 0, recomputes the slot duration, rebuilds the
slot table and starts a new superframe at that moment. The new superframe has no relation to
the phase of the old one. Its beacon goes out in slot 0.

Loser: it is in DISCOVERY and listens in every slot. On the winner's beacon it goes to JOINING
(`ProcessSyncBeacon` 3333-3377), synchronises to the new superframe, sends a JOIN_REQUEST in a
discovery slot and waits for the JOIN_RESPONSE. The manager admits at most `kMaxPendingJoins` = 3
requests per superframe and answers RETRY_LATER to the rest (network_service.hpp:1584, cpp 1920).
A node that is admitted goes to NORMAL_OPERATION and forwards the beacon of the next superframe
on. A join that gets no answer for 13 superframes goes to FAULT_RECOVERY (`kJoinTimeoutSuperframes`).

A surrendered node that hears no beacon keeps listening for six discovery windows of three
superframes each, then creates its own network (AUTO) or starts a new backoff (NETWORK_MANAGER
role).

An orphan that heard no claim and hears the new beacon while its backoff runs cancels the
backoff (3238-3246), the protocol task restarts discovery (`lora_mesh_protocol.cpp` 1214-1230)
and the next beacon starts the join.

The slot table of the old network is not reused. The routing frames do carry every node's
control slot index, with the comment "This lets any node reconstruct the full TDMA schedule if it
wins an election" (431-432), but `CreateNetwork` gives the winner index 0 and every other node
gets its index again through a join.

### 1.5 Disabled or unfinished today

| Item | Where | State |
|---|---|---|
| `kNetworkMergeEnabled` | network_service.hpp:56 | `false`. A manager that hears a beacon with another network id logs it and does nothing (3120-3127). |
| Same network id, two managers | `ProcessSyncBeacon` 3113-3130 | A manager ignores every beacon that carries its own network id. Nothing detects this state. `docs/todo_network_merge.md` lists it under "Same-id partitions". |
| Members between two managers of one id | 3215-3224 | A member takes `network_manager_` and the timing from whichever beacon it processes. |
| Merge design | `docs/network_merge_design.md` | Proposal with five new frame types, none implemented. `docs/todo_network_merge.md` replaces it by a sweeping listen slot, not implemented. |
| Skipped tests | `todo_network_merge.md` table | `NMMergeTests.BasicNetworkMerge`, `AutoRoleNMYieldsToConfiguredNM`, `ConfiguredNM_SurrendersInElection_JoinsNotCreates`, `ProcessForeignSyncBeaconAsNMTriggersNMClaim`, `PartitionHealTest.*` call `GTEST_SKIP()`. |
| `network_node_count` in NM_CLAIM | 4076-4079 | Sent, never read. |
| Role AUTO | `protocol_configuration.hpp:178-184` | Documented as unsafe to deploy. `Start()` logs a warning. |
| Topology hooks | 1432, 1709, 1735, 2834 | `TODO: IMPLEMENT THIS` stubs (network topology update, broadcast slot allocation). Not on the election path. |
| PROTOCOL_SPEC.md section 2 and 8.2.3 | | Do not describe NM_ELECTION (earlier report, 3.6). |

### 1.6 Durations with the default configuration

Default configuration: bandwidth 125 kHz, coding rate 4/5, preamble 8, `max_packet_size` 255 capped per spreading factor (see below), 2
data slots per node, guard 50 ms, `target_duty_cycle` 0.01, `min_sleep_fraction` 0.30, churn
margin 2 (`protocol_configuration.hpp:214-221, 735-739`).

Where each number comes from.

- Time on air: `lora_airtime.hpp`, mirrored in `Timing/Airtime.lean`, here `toa`.
- Largest packet: `Configure()` reduces `max_packet_size` to
  `min(max_packet_size, RadioConfig::GetMaxPacketSizeForSf(sf, bw))`
  (`radio_configuration.cpp:125-152`, `protocol_configuration.hpp:330-334`, PROTOCOL_SPEC.md 7.4).
  At 125 kHz the cap is 242 bytes at SF7 and SF8, 115 at SF9, 51 at SF10 to SF12. Here `maxPacket`.
- Slot: `CalculateMinSlotDuration` 1762-1776, time on air of the largest packet plus guard plus 50 ms,
  rounded up to 50 ms. Here `slotMs`.
- Superframe slots: `ComputeBandSizes`, slot_scheduler.cpp:82-185. The manager transmits a
  beacon, a routing frame and 2 data frames per superframe. The superframe is made long enough
  for that to stay under 1 % duty cycle. This term decides in every row below. The float
  arithmetic is mirrored exactly (`superframeSlots`).

| | SF7 | SF9 | SF12 | Mark |
|---|---|---|---|---|
| Largest packet | 242 bytes | 115 bytes | 51 bytes | C `maxPacket` |
| Time on air, largest packet | 379 ms | 615 ms | 2466 ms | C `toa_values` |
| Time on air, beacon (20 bytes) | 57 ms | 185 ms | 1319 ms | C `toa_values` |
| Time on air, NM_CLAIM (10 bytes) | 41 ms | 144 ms | 991 ms | C `toa_values` |
| Slot | 500 ms | 750 ms | 2600 ms | C `slotMs_values` |
| Manager TX time per superframe, 10 nodes | 989 ms | 1989 ms | 10355 ms | C `nmTxMs_values` |
| Superframe slots, 10 nodes | 198 | 255 (cap) | 255 (cap) | C `superframeSlots_values` |
| Superframe, 10 nodes | 99 s | 191.25 s | 663 s | C `superframeMs_values` |
| Manager TX time per superframe, 50 nodes | 1215 ms | 2665 ms | 15270 ms | C `nmTxMs_values` |
| Superframe slots, 50 nodes | 243 | 255 (cap) | 255 (cap) | C `superframeSlots_values` |
| Superframe, 50 nodes | 121.5 s | 191.25 s | 663 s | C `superframeMs_values` |
| Counter-claim window (2 slots) | 1 s | 1.5 s | 5.2 s | C |

A deployment with a higher duty cycle target or a smaller `max_packet_size` has shorter
superframes. Every result below is also given as a formula in the superframe duration T.

### 1.7 Timeline of a typical election, 10 nodes, one hop, no frame lost

Time 0 is the last beacon of the manager that dies. The candidates are AUTO nodes one hop from it.

| Event | Formula | SF7 | SF9 | SF12 | Mark |
|---|---|---|---|---|---|
| Members listen in all sync slots | 2 T | 198 s | 382.5 s | 1326 s | C |
| FAULT_RECOVERY, backoff starts | 5 T | 495 s | 956.25 s | 3315 s | C |
| First claim, earliest | 7 T + 5 s | 698 s | 1343.75 s | 4646 s | C |
| First claim, latest | 7 T + 12.48 s | 705.48 s | 1351.23 s | 4653.48 s | C |
| Winner creates the network and beacons, latest | 7 T + 12.48 s + 2 slots | 706.48 s | 1352.73 s | 4658.68 s | C `today_manager_latest_values` |
| The 9 orphans are back, lower bound counted from the death of a manager that dies just before a beacon | 6 T + 5 s + 2 slots + 3 T | 897 s | 1727.75 s | 5977.2 s | C `today_all_back_values` |

In plain words: with the defaults a new manager beacons 11.8 minutes after the last beacon at
SF7, 22.5 minutes at SF9 and 78 minutes at SF12. The network is whole again after 15 minutes, 29
minutes and 100 minutes at the earliest.

---

## Part 2. Does it always end with one manager, and how fast

### 2.1 Model

The per-node behaviour is the audited state machine of the earlier report, `LoRaMesher.Fsm.step`,
with `Cfg.fixed` (ties decided by the full address, NETWORK_MANAGER range below the AUTO range).
New here is the delivery: a frame reaches the nodes a link predicate allows, and the predicate
can change from one event to the next, which models loss (`Today.lean`, `runL`). The scenarios are
kernel-checked traces of that machine.

For statements about any number of nodes there is an abstraction of `ProcessNMClaim` with ties
broken: a claimant that hears the claim of a stronger claimant does not end as manager (this is
true in FAULT_RECOVERY, NM_ELECTION and NETWORK_MANAGER state, table 1.3). `winners` are the
claimants that no stronger claimant they hear has silenced.

### 2.2 Safety: never two managers in one connected network

| Setting | Result | Theorem |
|---|---|---|
| Any number of nodes, every claimant hears every other claimant, no loss, ties broken | At most one manager. **P** | `today_single_hop_at_most_one` |
| Any topology, no loss, ties broken | No two managers hear each other. This is all the rules give. **P** | `today_winners_not_neighbours` |
| Multi-hop, no loss, ties broken | **Refuted.** Two managers. **P** | `defect_hidden_claimants_two_managers` |
| Two nodes, one link direction dead | **Refuted.** Two managers. **P** | `defect_one_way_link_two_managers` |
| Multi-hop, many orphans | **Refuted** by the timers. **P** (arithmetic) | `defect_multihop_listen_window_too_short` |

The result for two nodes in range without loss and without the tie is in the earlier report
(`Fsm.firmware_distinct_priorities_one_manager`, exhaustive over all event orders).

#### Defect 1. Two claimants that do not hear each other both win

- Kind: bug in the protocol design. Not the tie of the earlier report: the model has the
  tie-break.
- Location: `ProcessNMClaim` 4108-4218 (no relay), `CheckElectionBackoff` 4059-4073,
  `PerformNMElection` 2969-2993.
- Scenario. Network id 0x1111, the manager dies. Orphans 0x0002, 0x0003, 0x0004, all AUTO.
  0x0002 and 0x0003 each hear 0x0004 only. The network of the three is connected.
  1. All three enter FAULT_RECOVERY.
  2. 0x0002 claims (priority 65). 0x0004 (priority 66) hears it and surrenders to DISCOVERY.
     0x0003 does not hear it.
  3. The window of 0x0002 closes, it creates the network.
  4. 0x0003 claims (priority 65, higher address). 0x0004 is in DISCOVERY and ignores claims.
     0x0002 does not hear it. The window closes, 0x0003 creates a network with the same id.
- Consequence. Two managers of network 0x1111 in one connected network, on two unrelated
  superframe phases. The node in the middle joins one, then hears the beacon of the other, which
  carries its own network id, and changes `network_manager_` and timing
  (`defect_hidden_claimants_member_flips`). Each manager ignores beacons with its own id, so the
  state is permanent.
- The order of events is forced, not chosen. Two AUTO nodes at the same hop distance claim at
  most 7.48 s apart (**P**, `same_hop_claims_close`). A node admitted by the first manager forwards
  a beacon one superframe later at the earliest. For every superframe longer than 7.48 s the
  second claim comes first.
- When it does not happen: the node in the middle has a better priority than the first claimant.
  It then claims at once and both ends hear it (`line_strong_relay_one_manager`). A NODE_ONLY
  relay never helps (`defect_hidden_claimants_node_only_relay`).
- Likelihood. Role AUTO on a multi-hop network in which two electable nodes at the same distance
  from the manager do not hear each other. A manager in the middle of a deployment has such
  pairs on opposite sides as a rule. Given such a pair, the outcome depends only on the priority
  of the nodes between them, about 2 cases in 3 for random addresses (**E**). Not reachable
  with one NETWORK_MANAGER and NODE_ONLY elsewhere.
- Any number of nodes: the claimants that end as managers are exactly a set in which no two hear
  each other and which contains the strongest claimant (`today_winners_not_neighbours`,
  `today_strongest_wins`, `defect_winners_multi_hop`).

#### Defect 2. One direction of a link is enough

- Scenario. Orphans 0x0002 and 0x0003. 0x0002 hears 0x0003, 0x0003 does not hear 0x0002.
  0x0002 claims and creates the network. 0x0003 hears neither the claim nor the beacon. It
  claims. 0x0002 is manager, hears the weaker claim and answers with a counter-claim, which
  0x0003 does not hear. 0x0003 creates the network. **P**, `defect_one_way_link_two_managers`.
- With the link working both ways the counter-claim settles it (`pair_two_way_one_manager`).
- The same trace describes a two-way link that loses three frames in a row in one direction:
  the claim, the first beacon and the counter-claim. With an independent loss rate p per frame
  that is p cubed: 0.1 % at 10 % loss, 2.7 % at 30 % loss (**E**).
- Likelihood. Asymmetric links are normal in LoRa (different antennas, local noise at one end).
  The firmware knows it: the routing table carries a per-direction reception quality.

#### Defect 3. The listen window of a distant node ends before its relay has rejoined

- Location: `StartElectionBackoff` 4016-4024 (4 superframes per extra hop), `kMaxPendingJoins` = 3.
- A node two hops from the old manager claims at most `6 T + 12.48 s` after FAULT_RECOVERY. The
  new manager exists at `2 T + 5 s` at the earliest and admits 3 orphans per superframe. The
  orphan admitted as number j forwards a beacon `ceil(j / 3)` superframes later.
- **P** (`defect_multihop_listen_window_too_short`): for every superframe of 7.5 s or more, when
  the only relay of the two-hop node is the 13th orphan admitted or later, the two-hop node
  claims before it can hear a beacon. Its neighbours are in DISCOVERY, JOINING or
  NORMAL_OPERATION and ignore the claim (`Fsm.nmClaim_ignored`). It creates a second network with
  the same id (`defect_multihop_unanswered_claim_creates_network`).
- Likelihood. Needs more than 12 orphans one hop from the new manager and a two-hop node with
  one relay. With 50 nodes and a random admission order the relay is past position 12 in about 3
  cases out of 4 (**E**).

### 2.3 Liveness: at least one manager appears

Holds when at least one orphan has role AUTO or NETWORK_MANAGER.

- The strongest claimant always wins, on any topology, with no loss (**P**, `today_strongest_wins`).
- A node leaves FAULT_RECOVERY in every case (`Fsm.fault_recovery_with_election_leaves`), and a
  surrendered node whose winner never beacons creates a network after six discovery windows
  (`Fsm.discovery_ends`).
- With only NODE_ONLY orphans no manager ever appears. This is the documented intent.

### 2.4 Time

T is the superframe duration, `slot` the slot duration, N the number of nodes, h the number of
hops from the new manager to the farthest node. Time 0 is the last beacon of the dead manager.

(a) A new manager is beaconing, when an AUTO node one hop from the old manager exists and no
frame is lost:

```
5 T + 2 T + 5 s + 2 slot   <=   t_manager   <=   5 T + 2 T + 12.48 s + 2 slot
```

If the nearest electable node is `d` hops from the old manager, replace `2 T` by `(2 + 4 (d - 1)) T`.

(b) Every node back in NORMAL_OPERATION with a slot. Lower bound (**P** for the admission rate,
`Fsm.Join.gain_rejoin_rounds`):

```
t_all  >=  t_manager + ceil((N - 1) / 3) T
```

There is no upper bound: the join uses slotted ALOHA in the discovery slots, relays have to join
before the nodes behind them, and defect 3 can end the phase with a second manager. A network of
depth h needs at least h admission rounds in sequence on top (**E**).

| Nodes | Quantity | SF7 | SF9 | SF12 | Mark |
|---|---|---|---|---|---|
| 10 | new manager beaconing, latest | 706.48 s | 1352.73 s | 4658.68 s | C `today_manager_latest_values` |
| 10 | all back, earliest | 897 s | 1727.75 s | 5977.2 s | C `today_all_back_values` |
| 50 | new manager beaconing, latest | 863.98 s | 1352.73 s | 4658.68 s | C |
| 50 | all back, earliest | 2800.5 s | 4405.25 s | 15259.2 s | C |

For 50 nodes: 46.7 minutes at SF7, 73 minutes at SF9, 4.2 hours at SF12, at the earliest.

---

## Part 3. A design that works

### 3.1 Two facts that shape the design

**The schedule survives the manager.** Every member has the slot table, its control slot index
and a running superframe timer. The firmware already keeps free-running for 5 superframes before
it gives up. Nothing in the schedule depends on which node is the manager, except who sends the
beacon in sync slot 0.

**Beacons cannot settle a conflict between two managers on the same schedule.** Both send in
sync slot 0. Every neighbour of a manager receives that manager's beacon or a collision, never
the beacon of the other manager (**P**, `limit_manager_neighbours_hear_only_it`), so nothing that
is forwarded can tell a manager about the other one. The control slots do not have this problem:
each node owns one, and the routing frame sent there already carries the manager address.

### 3.2 Candidates

Parameters for the numbers: threshold 5 missed beacons, L = 2 (a node never misses 2 beacons in a
row of a live manager), h = 3 hops, k = 2 (a neighbour hears a control frame within 2 attempts).
Time 0 is the last beacon of the dead manager.

| | a. today plus tie-break plus relayed claims | b. succession by rank, new schedule | c. schedule kept, contest in control slots | d. schedule kept, succession by rank, term (chosen) |
|---|---|---|---|---|
| One manager on any connected topology | yes, by the merge theorem, if the claimant waits h k superframes | yes under the loss bound L | yes after h k superframes | yes under the loss bound L, and after h k superframes when the bound is broken |
| New manager beaconing | 7 T + 12.48 s + 2 slots + h k T | thr T | thr T (several managers at first) | thr T |
| One manager and all nodes following | add ceil((N-1)/3) T | add ceil((N-1)/3) T | thr T + h k T | (thr + L - 1) T |
| Rejoin | all orphans | all orphans | none | none |
| New frames on the air per election | 1 claim per claimant, relayed by every node, plus 2 (N-1) join frames | 2 (N-1) join frames | none | none |
| Wire change | relay flag or hop count in NM_CLAIM | none | 1 byte | 1 byte in 2 frames |
| State per node | as today plus a relay cache | as today minus backoff | 1 byte | 1 byte |

| Nodes | Candidate, all nodes following | SF7 | SF9 | SF12 | Mark |
|---|---|---|---|---|---|
| 10 | today, earliest | 897 s | 1727.75 s | 5977.2 s | C |
| 10 | a | 1597.48 s | 3073.98 s | 10625.68 s | C `candA_values` |
| 10 | b | 792 s | 1530 s | 5304 s | C `candB_values` |
| 10 | c | 1089 s | 2103.75 s | 7293 s | C `candD_fallback_values` |
| 10 | **d** | **594 s** | **1147.5 s** | **3978 s** | C `candD_all_values` |
| 50 | today, earliest | 2800.5 s | 4405.25 s | 15259.2 s | C |
| 50 | a | 3658.48 s | 5751.48 s | 19907.68 s | C |
| 50 | b | 2673 s | 4207.5 s | 14586 s | C |
| 50 | c | 1336.5 s | 2103.75 s | 7293 s | C |
| 50 | **d** | **729 s** | **1147.5 s** | **3978 s** | C |

First beacon of the new manager in design d: 495 s, 956.25 s, 3315 s for 10 nodes and 607.5 s,
956.25 s, 3315 s for 50 nodes (C, `candD_manager_values`). With a threshold of 3 missed
beacons these become 297 s, 573.75 s and 1989 s for 10 nodes (**E**, 3 T).

Candidate a fixes the safety problem and is the slowest. Candidate b is fast to a manager and
then pays the rejoin. Candidate c never rejoins but starts with every electable orphan beaconing
in slot 0 at once. Candidate d is c with the orphans taking turns, so the contest is normally
empty, and it keeps the contest rule of c as a safety net.

### 3.3 The chosen design: ranked succession on the surviving schedule

Each node keeps a **view**: `(term, manager address)`. The manager address is already in every
SYNC_BEACON and in every routing table header. The term is one new byte in each. A node is
manager exactly when its view names itself.

Rules.

1. **Keep the schedule.** A member that misses beacons keeps its slot table, its control slot,
   its data slots and its superframe timer. It keeps sending its routing frame in its control
   slot. It does not enter FAULT_RECOVERY.
2. **Take over by rank.** At each superframe start without a beacon the missed counter grows by
   one, as today. A member whose role is AUTO or NETWORK_MANAGER takes over when its counter
   reaches `base + index * w`, where `index` is its own control slot index. Taking over means:
   term plus one, manager is self, send the beacon of this superframe in sync slot 0 on the
   running schedule. No `CreateNetwork`, no new phase, the node keeps its own control slot index.
3. **Follow.** A member that receives a beacon whose view is its own or better adopts it, clears
   the counter, synchronises and forwards as today. A beacon with a worse view is ignored.
4. **Merge.** Any node, manager or not, that hears a strictly better view in a beacon or in a
   routing frame of its network adopts it. A manager that adopts another view is a member from
   that moment and keeps its control slot index. "Better" is: newer term, or same term and lower
   manager address.

Defaults: `w = 3` and `base = 2`, so the member with index 1 takes over at 5 missed beacons, the
same moment today's code enters FAULT_RECOVERY. Index 2 follows at 8, index 3 at 11.

Timeline, 10 nodes, the manager (index 0) dies, the member with index 1 is alive and electable.

| Superframe after the last beacon | Today | Design d |
|---|---|---|
| 1 to 4 | members count missed beacons | members count missed beacons, schedule runs, data flows between members |
| 5 | FAULT_RECOVERY, schedule dropped, all slots RX, backoff starts | index 1 takes over, term + 1, beacon in slot 0. Members that hear it follow |
| 6 | waiting | members that missed the first beacon follow (L = 2). Election finished |
| 7 | backoff ends, claim, new network on a new phase | normal operation |
| 8 to 10 | 9 orphans rejoin, 3 per superframe | |

### 3.4 What is proven

**Theorem `ranked_succession`** (`Design.lean`, built on `succession_one_manager` in
`Succession.lean`). For any type of nodes (any N), assume:

- members hold distinct control slot indices and distinct addresses,
- the threshold of a member is `base + index * w` with `2 L <= w + 1`,
- j is the electable member with the lowest index, and its threshold is at least L,
- when the manager died every member followed it in term t and had missed at most `L - 1` of
  its last beacons,
- a beacon that a node processes was originated by a node that is manager in that superframe,
- loss assumption: from the superframe in which j takes over, every other node processes a
  beacon of j at least once in every window of L superframes.

Then:

1. no node other than j is manager in any superframe (safety),
2. j is manager and sends its first beacon at most `base + index_j * w` superframes after the
   last beacon of the dead manager (liveness and time),
3. at most `L - 1` superframes later every node follows j in term `t + 1`,
4. every node has the control slot index it had before (no rejoin). This last point holds for
   every run of the model with no assumption at all (`succession_keeps_slots`).

The topology is inside the loss assumption: the beacon of j travels through the sync slots as
beacons do today, and the assumption says that this flood reaches each node at least once in L
superframes. That is the condition the network already needs to stay up, since a member that
misses 5 beacons in a row leaves it today.

The assumptions are consistent: for every static configuration that meets the first four, the
worst oracle the loss bound allows (every node loses `L - 1` of every L beacons) satisfies all of
them (`setting_consistent`).

The gap `w >= 2 L - 1` is tight. With L = 2 and `w = 2` one lost beacon of the old manager plus
one lost beacon of the successor give two managers (`limit_gap_two_tight`), and with `w = 1` one
lost beacon is enough (`limit_gap_too_small_two_managers`).

**Theorem `flood_one_manager`** (`Flood.lean`), the merge rule. For any type of nodes, any
directed link relation E (so asymmetric links are covered), any initial views:

- addresses are distinct,
- m is a manager whose view is the best in the network,
- every node is within h links of m along E,
- time is cut into phases, and in every phase every link of E delivers at least one frame.

Then from phase h on, every node holds the view of m, m is the only manager, and this stays so
under any further receptions. With "each frame is heard by each neighbour within k attempts" a
phase is k superframes, so the bound is `h * k` superframes. Views are sent in every control
slot, so no frame is added.

This one theorem covers the hard cases, because it does not care how the views arose.

- **Two successors** after the loss bound was broken: same term, the lower address wins, the
  other one is a member again after `h k` superframes. Nobody rejoins.
- **Partition.** The half without the manager elects a successor in term `t + 1`. When the
  halves hear each other again the view with the newer term is the best one and wins everywhere
  within `h k` superframes, and the manager of the old term becomes a member. If both halves
  lost their manager and elected in the same term, the lower manager address wins.
- **The old manager comes back** with its stored term t while the network is at `t + 1`: it
  adopts the successor and is a member, the successor stays (`old_manager_returns_yields`).

The minimal merge rule is therefore rule 4 and nothing else: compare `(term, manager address)`,
adopt the better one, keep the slot.

### 3.5 What is assumed, and limits

| Limit | Shown by | Consequence |
|---|---|---|
| The loss bound L is an assumption, not a fact. | | When a node with the next rank misses L beacons of the successor in a row it takes over too. The merge rule removes the second manager within h k superframes. |
| The beacon flood needs every hop of a path in the same superframe. | | With loss rate p per link and d hops a node misses a beacon with probability `1 - (1 - p)^d`. For p = 10 % and d = 3 that is 27 %, so 2 in a row 7.3 %, 3 in a row 2 %, 4 in a row 0.5 % (**E**). Choose L, and with it `w = 2 L - 1`, from the measured loss. |
| The best view can name a dead node. | `limit_best_view_of_dead_manager` | A successor elected by one half that dies before the halves meet: everyone follows a dead manager, then the succession timer runs once more. Cost: one more succession. |
| The term byte wraps. | `limit_term_wraps`, `newerTerm_matches` | The byte comparison equals the model as long as two live terms are fewer than 128 apart. A partition would need 128 successions on one side. |
| No takeover while the merge rule converges. | not modelled together | The two theorems are proven separately. For the merge to finish before another member times out, `h k` should be below the threshold gap w times the number of ranks involved. |
| Free-running clocks. | Timing report, drift table | The design asks members to hold the schedule for `base + index * w` superframes without a beacon. Index 1 needs 5 superframes, which the firmware already does today. Later ranks need longer and long superframes at SF12 leave little margin (earlier report: 5 ppm for "hears the frame start" at 200 s). Not modelled here. |
| Two halves on different phases. | not modelled | After a long partition the halves drift apart and do not hear each other's control slots. Detecting the other half is the problem `docs/todo_network_merge.md` describes (sweeping listen slot). The rule to apply once they hear each other is rule 4, and the losing side then has to resynchronise. Nodes that joined one half during the partition may hold an index the other half also handed out, they need a rejoin. |
| Ranks with gaps. | | A member with index i waits `base + i w` superframes even when lower indices are dead or NODE_ONLY. See open question 2. |
| Collisions in sync slot 0 while two managers exist. | `limit_manager_neighbours_hear_only_it` | Nodes between them may miss beacons during the `h k` superframes of the merge. They keep their schedule. |

### 3.6 How the model led here

Writing today's election as a function of who hears whom showed that the outcome is "a set of
claimants no two of which hear each other" (`today_winners_not_neighbours`). That is one manager
only on a single-hop network. Any repair inside the claim scheme needs the claim to travel h
hops, and each hop costs a control slot turn, so the contest cannot be shorter than `h k`
superframes. The alternative is to avoid the contest. The routing frames already give every
member a unique small number, the control slot index, and the beacon already reaches every node
in one superframe, so "the lowest index that is alive sends the next beacon" needs no new frame.
The arithmetic of the proof gave the spacing between ranks: `2 L - 1` superframes, with a
counterexample one below it. The rejoin cost of the earlier report (`ceil((N-1)/3)` superframes)
disappears because no rule of the design touches the slot table (`succession_keeps_slots`).

Gain for "every node following the new manager", design d against the earliest possible outcome
today (C, `gain_all_back`): 303 s for 10 nodes at SF7, 2071.5 s for 50 nodes at SF7, 11281.2 s
(3.1 hours) for 50 nodes at SF12.

---

## Part 4. Implementation sketch for the C++

No C++ was changed. This is the list of what a pull request would touch.

### 4.1 Frames

| Frame | Change | Bytes | Old firmware |
|---|---|---|---|
| SYNC_BEACON | append `nm_term` (uint8) after `node_count` | 20 to 21 | The parser checks `payload.size() <` the field size (`sync_beacon_message.cpp`), so a longer payload is read as before and the byte is ignored. |
| ROUTING_TABLE | append `nm_term` (uint8) after the last entry | 13 + 10 n to 14 + 10 n | Same check against `entry_count` (`routing_table_message.cpp`), the trailing byte is ignored. |
| NM_CLAIM | unchanged, no longer used by the succession | 10 | |

Appending at the end, not inside the header, is what keeps old parsers working. A new node that
receives a frame without the byte treats the term as unknown.

Air time of the extra byte (C, `term_byte_airtime`): none at SF7 and SF9 for both frames, 164 ms
on the beacon at SF12, none on the routing header at SF12.

### 4.2 Configuration

| Name | Default | Meaning |
|---|---|---|
| `succession_enabled` | false at first | Turns the design on. With false the firmware behaves as today. |
| `succession_gap_superframes` (w) | 3 | Superframes between ranks. Must be at least `2 L - 1`. 3 tolerates one lost beacon in a row. |
| `succession_base_missed_beacons` (base) | 2 | Threshold is `base + index * w`. With 2 and 3 the member with index 1 takes over at 5, today's `kMaxNoReceivedSyncBeacons`. |

### 4.3 Functions

| Function | Change |
|---|---|
| `NetworkService` state | new `uint8_t nm_term_`. Stored in the snapshot next to `network_manager_`. |
| `HandleSuperframeStart` 3536-3561 | With succession on: at the threshold `base + my_control_slot_index_ * w` call the new `TakeOverNetwork()`. Never `SetState(FAULT_RECOVERY)` and never `SetDiscoverySlots()` for a member that has a control slot index. NODE_ONLY keeps counting and stays put. |
| new `TakeOverNetwork()` | `nm_term_++`, `SetNetworkManager(node_address_)`, `network_creator_ = true`, state NETWORK_MANAGER, mark the slot table dirty. No `StopSuperframe`, no `StartSuperframe`, no change of `my_control_slot_index_`, no change of slot duration or slot count. Seed `control_slot_reservations_` from the routing table (the indices are already there, lines 416-450). |
| `ProcessSyncBeacon` 3109-3424 | Read `nm_term`. Member: accept when the view is the own one or better, ignore when worse. Manager: when the view is better, call the new `YieldToView()`. Today a manager returns at line 3130 for every beacon of its own network id. |
| `ProcessRoutingTableMessage` 371-384 | Read `nm_term`. When the header carries a strictly better view, adopt it (`YieldToView()` for a manager). Today the manager field of a routing frame is used only while `network_manager_ == 0`. The reason given in the comment, tables of a foreign network, is covered by checking the network id first, which needs the network id in the comparison or the existing foreign-beacon guard. |
| new `YieldToView(term, manager)` | `nm_term_ = term`, `SetNetworkManager(manager)`, state NORMAL_OPERATION, keep `my_control_slot_index_`, mark the slot table dirty. |
| `SendSyncBeacon`, `ForwardSyncBeacon`, `CreateRoutingTableMessage` 1384-1391 | Write `nm_term_`. |
| `SlotScheduler::FillSlotTableLocked` 249-262, `FindDataSlotOwner` 230-232, `ComputeBandSizes` 89-107 | Remove the assumption "the manager holds control index 0". Sync slot 0 is TX for the node whose view names itself, whatever its index. The manager listens in sync slots 1 and up. The control band size comes from the highest index in the routing table. |
| `CreateNetwork` 1445-1541 | Unchanged for a first network. Set `nm_term_ = 0`. Not called on succession. |
| `StartElectionBackoff`, `CheckElectionBackoff`, `PerformNMElection`, `ProcessNMClaim` | Unused with succession on. Keep for `succession_enabled = false`. |
| Manager restart (`ResumeNetworkAsManager`, the 1.5 superframe listen) | Keep. A resumed manager that hears a newer term yields through `YieldToView`. |
| `ApplyRoleChange` 4262-4268, promotion in NORMAL_OPERATION | Replace "broadcast NM_CLAIM to unseat the incumbent" by `TakeOverNetwork()`, which is the same operation with a term. See open question 1. |

### 4.4 Mixed firmware

- Old members in a network whose manager is new: they ignore the extra byte. When the manager
  dies, a new member takes over at 5 missed beacons. Old members enter FAULT_RECOVERY at the
  same moment, hear the beacon of the successor before their backoff of 2 superframes ends,
  cancel the election and rejoin through the normal join. The successor already has them in its
  table and hands out the same control slot index (re-join path, lines 1966-1970). So old nodes
  rejoin as today and new nodes do not.
- An old node as first in rank: it does nothing at its threshold. The next new node takes over w
  superframes later. If the old node's backoff ends first it creates a network on a new phase,
  as today.
- A new node that hears a beacon without the term byte treats the network as a legacy network
  and uses today's rules for it.
- None of this is modelled. Keep `succession_enabled` false until every node is upgraded, then
  switch it on.

### 4.5 Test plan (GoogleTest, the multi-node harness of `nm_election_test.cpp`)

| Test | Setup | Expect |
|---|---|---|
| `Succession_OneHop_LowestIndexTakesOver` | 5 AUTO nodes in range, stop the manager | Exactly one NETWORK_MANAGER, the node with control index 1, at most 5 superframes after the last beacon. No node passes through DISCOVERY or JOINING. Every `my_control_slot_index_` unchanged. |
| `Succession_HiddenPair_OneManager` | The line of defect 1: 0x0002 and 0x0003 hear only 0x0004 | One manager. Today's code gives two (`defect_hidden_claimants_two_managers`). |
| `Succession_OneWayLink_OneManager` | Defect 2: drop every frame from A to B | One manager once the routing frame of B's neighbourhood reaches A, or A stays manager and B follows. Never two for longer than `h k` superframes. |
| `Succession_SkipsDeadAndNodeOnly` | Index 1 stopped together with the manager, index 2 NODE_ONLY, index 3 AUTO | Index 3 takes over at `base + 3 w` superframes. |
| `Succession_LostFirstBeacon_NoSecondManager` | Drop the first beacon of the successor at the node with index 2 | Index 2 does not take over (w = 3). With `succession_gap_superframes = 1` it does, and the merge test below must then bring it back. |
| `Merge_SameTerm_LowerAddressWins` | Force two managers with the same term on one schedule | After `h k` superframes one manager, the lower address. The other is in NORMAL_OPERATION with its index. |
| `Merge_NewerTermWins_OldManagerReturns` | Stop the manager, wait for the succession, restart the old manager warm (snapshot) | The old manager ends in NORMAL_OPERATION following the successor. |
| `Merge_PartitionHeals` | The relay outage of `PartitionHealTest.RelayOutageHealsToSingleManager` (skipped today) | One manager after the heal. |
| `Succession_DataFlowsDuringOrphanPeriod` | Send data between two members during superframes 1 to 5 after the manager stops | Delivered. Today delivery stops at superframe 5. |
| `Wire_TermByteIgnoredByOldParser` | Parse a 21 byte beacon and a routing frame with one trailing byte using the current parsers | Accepted, fields unchanged. |
| `Wire_TermSerialCompare` | Terms 255 and 0, 0 and 127, 0 and 128 | 0 is newer than 255, 127 is newer than 0, neither of 0 and 128 is newer (`limit_term_wraps`). |
| `Scheduler_ManagerWithNonZeroIndex` | Manager with control index 3 | Sync slot 0 is TX, control slot 3 is TX, data slots of index 3 are TX. |

---

## Open questions for the maintainers

1. **Should a configured NETWORK_MANAGER get the network back?** With terms, a returning old
   manager and the manager of the older half of a partition become members, whatever their role.
   If a NETWORK_MANAGER role node should lead again, it can take over on purpose (term plus one)
   once it has followed the successor for some superframes. That costs nothing on the air and
   the merge theorem covers it. It is not safe with two NETWORK_MANAGER role nodes in one
   network, they would take the network from each other in turns. Decision needed: allow the
   reclaim, and with which rule against two such nodes.
2. **Rank from the control slot index, or a successor named by the manager?** The index costs no
   byte and is proven. Its weakness: when the low indices are dead or NODE_ONLY the first
   electable member waits `w` superframes per skipped index. A 2 byte "successor" field in the
   beacon would give that node rank 0. It needs care when the manager changes its choice while a
   node misses beacons, which the term and the merge rule would then have to repair.
3. **Threshold.** 5 missed beacons matches today's detection and drops the 2 superframe listen
   window that exists so a manager that only rebooted is heard again. With the design a reboot
   of the manager costs one succession and no rejoin, and the manager comes back as a member
   (question 1). If the listen window should stay, set `base` to 4 (takeover at 7). A threshold
   of 3 gives 297 s at SF7 but needs L at most 3 to hold in the field.
4. **Loss bound.** `w = 3` assumes a node never misses 2 beacons in a row of a live manager. The
   real figure depends on the links and the depth. Field logs of `no_received_sync_beacon_count_`
   would settle the default.
5. **Superframe length.** The election time is a small number of superframes in every design,
   and the superframe is 99 s at SF7 and 11 minutes at SF12 with the defaults because of the
   1 % duty cycle target (at SF9 and SF12 it is the cap of 255 slots that stops it growing further). That is the largest lever on the absolute time and
   it is outside the election.
6. **Fix today's scheme meanwhile?** Defects 1 to 3 are in upstream main for role AUTO. They are
   inside the documented warning "do not deploy AUTO", so an issue is justified only as an
   addition to `docs/todo_network_merge.md`: the document names partitions and the missing merge
   as the cause, and these three need neither.

## Limits of the model

- Today's election: per-node behaviour is the audited machine, delivery is by events, timers are
  events. The order of events in defect 1 is justified by `same_hop_claims_close`, in defect 3 by
  the arithmetic theorem. No radio collisions.
- The claim-resolution abstraction (`winners`) covers the comparison only. It assumes every
  claim is heard by the listening neighbours within the counter-claim window, or later by a
  manager that answers.
- The design is a model of rules, not of C++. Time is in whole superframes. The sync band is
  the oracle `rx`: which beacon a node processes in a superframe. The merge model has receptions
  as events and no timers. The two models share the view order and are not composed.
- Slot tables are one number per node (the control slot index). That every member derives the
  same data slots from it is the result of the slots component (`lm-slots-report.md`).
- The numbers of Part 1 assume the default radio and protocol configuration and that the
  compiler evaluates each `float` operation in binary32 (same assumption as the timing report).

## Verification against the firmware

This report is a study on the model. Nothing in it was measured on hardware.

- The two election defects of the FSM report that Part 1 refers to were confirmed on the C++
  and fixed: priority ties (#166) and the NETWORK_MANAGER role losing to AUTO (#167), both in
  pull request #168.
- Defects 1 to 3 of Part 2 (two managers in a multi-hop network) have not been checked on the
  C++ yet. No failing test exists for them.
- The timing numbers of section 1.6 were first computed with a 255-byte packet and 7-byte
  routing entries. Both were wrong. The firmware caps the packet per spreading factor and a
  routing entry has 10 bytes. The tables above hold the corrected values.
- The numbers for SF9 to SF12 change with pull request #161, which raises the superframe cap
  to 512 slots and makes the beacon 21 bytes long. The SF7 numbers stay.
