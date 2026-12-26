# LoRaMesher model report: protocol state machine, discovery, joining, election, merge

Component folder: `LoRaMesher/Fsm/`. Audited C++ commit: 6f8ef0a.
Build: `lake build LoRaMesher`. No `sorry`, no `native_decide`, no new axioms, no warnings.
`LoRaMesher/Fsm/Audit.lean` prints the axioms of 53 theorems. All depend on `propext`,
`Classical.choice`, `Quot.sound` at most.

Short form of the result. Six defects were found. Two of them are in the election arithmetic
that `docs/todo_network_merge.md` calls correct. None of them bites in the deployment the
documentation recommends today (one NETWORK_MANAGER, every other node NODE_ONLY, no role change
at run time), except defect 5 at the edge of capacity and defect 3 when two networks overlap.
All of them bite with the default role AUTO.

## 1. What was modelled

| C++ (network_service.cpp unless noted) | Lean definition | File |
|---|---|---|
| `ComputeElectionPriority` 3986-4001 | `computeElectionPriority` | Election.lean |
| `their_priority < election_priority_` 4127, 4182 | `yieldsTo` | Election.lean |
| `ProtocolState` (protocol_state.hpp) | `PState` | Node.lean |
| `ResetNetworkState` 3877-3943 | `reset` | Node.lean |
| `CreateNetwork` 1445-1541 | `createNetwork` | Node.lean |
| `StartDiscovery` 659-709 | `startDiscovery` | Node.lean |
| `StartElectionBackoff` 4003-4047 | `startElectionBackoff` | Node.lean |
| `CheckElectionBackoff` 4059-4073, `SendNMClaim` 4075-4098 | `electionBackoffExpired`, `claimOf` | Node.lean |
| `PerformDiscovery` 2878-2938 | `discoveryTimeout` | Node.lean |
| `PerformJoining` 2940-2956 | `joinTimeout` | Node.lean |
| protocol task, FAULT_RECOVERY branch (lora_mesh_protocol.cpp 1214-1230) | `taskTick` | Node.lean |
| `PerformNMElection` 2969-2993 | `electionWindowClosed` | Node.lean |
| `HandleSuperframeStart`, NORMAL_OPERATION branch 3536-3561 | `superframeNoBeacon` | Node.lean |
| `ProcessNMClaim` 4108-4218 | `processNMClaim`, `surrender` | Node.lean |
| `ProcessSyncBeacon` 3109-3424 (state and identity part) | `processSyncBeacon`, `startJoining` | Node.lean |
| `ProcessJoinResponse` 2075-2193, relay 3710-3871 | `processJoinResponse` | Node.lean |
| `ProcessJoinRequest` 1856-1897, `SendJoinResponse` 2195-2267 (who answers, to whom) | `processJoinRequest` | Node.lean |
| `ApplyRoleChange` 4220-4297 | `applyRoleChange` | Node.lean |
| `ProcessJoinRequest` 1901-2070 (admission) | `Join.processJoinRequest`, `Join.upsert` | Join.lean |
| `ShouldAcceptJoin` 3019-3055 | `Join.shouldAcceptJoin`, `committed`, `grant` | Join.lean |
| `GetAllocatedDataSlots` 3057-3078 | `Join.allocatedDataSlots` | Join.lean |
| `ApplyPendingJoin` 3586-3644 (pending list only) | `Join.superframeStart` | Join.lean |

The network model (Network.lean) puts several nodes in mutual range with no loss. A frame
queued by a node is heard by every other node before the next timer fires. One timing fact is
kept: an election backoff (at least 5 s and at least two superframes) is longer than a
counter-claim window (two slots), field `blockers`.

Each proposed fix is a flag of `Cfg` (`fixPriority`, `fixTie`, `fixJoin`, `fixRole`).
`Cfg.firmware` is the audited code, `Cfg.fixed` has all four.

Left out: warm restart and deep sleep resume (`manager_resume_deadline_ms_`, snapshots), timing
synchronisation, routing table content, slot tables, the plausibility and "too soon" filters of
`ProcessSyncBeacon` (both only drop beacons), join backoff counters, radio collisions. Timers
are events, not clocks.

## 2. Properties proven

| Theorem | Statement | Hypotheses |
|---|---|---|
| `priority_networkManager`, `priority_auto` | priority is `(addr mod 256)/2`, plus 64 for AUTO | none |
| `priority_electable_lt_ff` | an electable node never announces 0xFF. The clamp to 0xFE is dead code | role not NODE_ONLY |
| `yieldsTo_irrefl`, `yieldsTo_asymm`, `yieldsTo_trans` | the C++ comparison is a strict partial order. A yields to B implies B does not yield to A | none |
| `step_transition` | every event except reboot keeps the state or takes one of 15 listed transitions | none |
| `no_direct_member_to_manager` | a member only ever goes to FAULT_RECOVERY | none |
| `joinResponse_ignored_unless_joining` | a JOIN_RESPONSE for this node acts in JOINING only | none |
| `joinResponse_other_destination` | a JOIN_RESPONSE for another node never changes this node | none |
| `joinResponse_duplicate_ignored` | a duplicate or late response after the join changes nothing | none |
| `nmClaim_ignored` | NM_CLAIM is ignored in INITIALIZING, DISCOVERY, JOINING, NORMAL_OPERATION | no warm restart |
| `syncBeacon_ignored_initializing`, `syncBeacon_foreign_ignored`, `syncBeacon_manager_ignores` | beacons are ignored where the code says so | merge disabled for the third |
| `beacon_only_from_manager_or_member` | a node outside NETWORK_MANAGER and NORMAL_OPERATION never sends a beacon | none |
| `member_enters_fault_recovery` | five superframes without beacon lead to FAULT_RECOVERY | counter starts at 0 |
| `fault_recovery_without_election_leaves`, `fault_recovery_with_election_leaves` | FAULT_RECOVERY is always left, to DISCOVERY, NM_ELECTION or NETWORK_MANAGER | none |
| `discovery_ends` | an AUTO node alone manages a network after at most 6 discovery windows | none |
| `progress` | no state is a trap: from every state some event brings the node strictly closer to normal operation | a network answers (beacon, accepted response) |
| `nodeOnly_stays_in_discovery` | NODE_ONLY never creates a network on discovery timeout | none |
| `Join.duplicate_while_pending_ignored`, `Join.upsert_no_second_entry` | a repeated request never makes a second table entry | none |
| `Join.accepted_within_budget` | granted slots are at most the request and fit in the budget, no wraparound | none |
| `closed_sound`, `closed_invariant` | soundness of the closure checker | none |
| `firmware_distinct_priorities_one_manager` | audited firmware, nodes 0x0002 and 0x0005 in range, no loss: never two managers, on runs of any length, and every frame exchange ends | two nodes, discovery timeout excluded |
| `loser_surrenders`, `winner_stays` | the node that yields goes to DISCOVERY, the other keeps its state | none |

## 3. Defects

### 3.1 Election tie: two nodes in range both become network manager

- Kind: bug.
- Location: `ComputeElectionPriority` network_service.cpp:3996-3997, `ProcessNMClaim` 4127, 4182,
  4203.
- Cause. The priority keeps 7 bits of the address, `(addr & 0xFF) >> 1`. Nodes of the same role
  whose addresses differ only in bit 0 or only in the high byte get the same priority
  (0x0002 and 0x0003, 0x1202 and 0x3402). The claimant address is in the NM_CLAIM, it is read at
  line 4116 and used for logging only. With equal priorities `their < ours` is false on both
  sides and `their > ours` too, so neither node yields.
- Trigger. AUTO nodes 0x0002 and 0x0003, members of one network, in range of each other, no
  frame lost. The manager dies. Both enter FAULT_RECOVERY in the same superframe. Their backoffs
  differ by the jitter (0 to 2500 ms) and 19 ms of address bonus. If they expire within one
  counter-claim window (two slots), each hears the other's claim, neither yields, both call
  `CreateNetwork`. Second path: 0x0002 wins alone, 0x0003 stays a member, later misses five
  beacons, claims, gets a counter-claim of equal priority, ignores it and creates a second
  network.
- Consequence. Two managers with the same network id in mutual range. Each ignores the other's
  beacon (line 3119 needs a different id). Members flip `network_manager_` and timing between the
  two. This state is permanent. In addition, any NM_CLAIM heard by both starts an endless
  exchange of counter-claims (line 4152) in the discovery slots.
- Likelihood. Normal operation with role AUTO. Per pair of best candidates the tie has
  probability about 1/128 for random addresses, and adjacent MAC addresses (same production
  batch, legacy formula `mac[4]<<8|mac[5]`) make it more likely. Given a tie, the chance that the
  backoffs fall in one window is 2 slots over a 2.5 s jitter spread, tens of percent for common
  slot lengths. Not reachable with the recommended roles (NODE_ONLY nodes never elect). The
  documentation already says AUTO can split the mesh, but it gives partitions and missing merge
  as the cause, and `docs/todo_network_merge.md` states "the election arithmetic itself is
  correct". This defect needs no partition and no loss.
- Lean: `defect_election_tie_distinct_nodes`, `defect_election_tie_general` (Election.lean),
  `defect_election_tie_two_managers`, `defect_election_tie_member_becomes_second_manager`,
  `defect_two_managers_is_stable`, `defect_tied_managers_claim_storm` (Network.lean).
  Fixed: `fixed_election_total` (exactly one of two distinct nodes yields),
  `fixed_exactly_one_yields`, `fixed_election_tie_one_manager` (never two managers on any run of
  the two-node instance), `fixed_election_tie_trace`, `fixed_tied_managers_claim_ends`.
- Suggested fix. Break ties with the full address in all three comparisons:
  `bool they_win = their_priority < election_priority_ || (their_priority == election_priority_ && claimant < node_address_);`
  and the mirrored expression for the "weaker claimant" branch at 4203.
  Existing test `ProcessNMClaimNetworkManagerWinsOnLowerPriority`
  (comprehensive_slot_allocation_test.cpp:1076) sends priority 0xFF from 0x2000 to a node whose
  priority is 0xFF. It keeps passing only if the node's address is below 0x2000, check it.
- GoogleTest sketch. In `nm_election_test.cpp`, copy `TwoAutoNodes_ExactlyOneWinsElection` with
  addresses 0x1002 and 0x1003 and loop over seeds 1 to 40. Expect exactly one node in
  NETWORK_MANAGER at the end. Unit form: node 0x1003 in NM_ELECTION (via `StartElectionBackoff`,
  expiry), feed `NMClaimMessage::Create(0x1002, 65, 2, net_id)`, expect state DISCOVERY. Today it
  stays in NM_ELECTION.

### 3.2 A NETWORK_MANAGER role node does not always beat an AUTO node

- Kind: bug and spec mismatch.
- Location: `ComputeElectionPriority` network_service.cpp:3994-4000.
- Cause. Comment, PROTOCOL_SPEC.md 5.9 and nm_merge_test.cpp say "NETWORK_MANAGER role: base
  0-63 (always beats AUTO)". The code adds a 7-bit address component (0 to 127) to base 0, so
  the range is 0 to 127 and overlaps AUTO (64 to 191). nm_election_test.cpp:413 even lists a
  NETWORK_MANAGER node with priority 127.
- Trigger. Configured manager at 0x00C8 (priority 100). Its AUTO member 0x0002 (priority 65)
  misses five beacons, for example behind an obstacle, its backoff expires, it sends NM_CLAIM.
  `ProcessNMClaim` in NETWORK_MANAGER state is not gated by `kNetworkMergeEnabled`, 65 < 100, the
  configured manager yields: it stops beaconing and enters DISCOVERY.
- Consequence. The configured manager gives its network to an AUTO node. All members lose sync
  and have to rejoin. In the other direction, `RequestNodeRoleChange(NETWORK_MANAGER)` on a member
  ("broadcasting NM_CLAIM to unseat incumbent", line 4266) fails silently when the incumbent
  AUTO manager has the lower value.
- Likelihood. Any manager whose low address byte is 0x80 or above loses or ties against AUTO
  node 0x..01 (`defect_nm_role_overlap`), half of all addresses. Needs AUTO nodes in the network,
  so not the recommended deployment.
- Lean: `defect_nm_role_loses_to_auto`, `defect_nm_role_overlap` (Election.lean),
  `defect_configured_manager_yields_to_auto` (NodeDefects.lean). Fixed:
  `fixed_nm_role_beats_auto`, `fixed_auto_beats_nodeOnly`, `fixed_configured_manager_keeps_network`.
- Suggested fix. `addr_component = (node_address_ & 0xFF) >> 2` for the NETWORK_MANAGER role
  (0 to 63), unchanged for AUTO. Together with the tie-break of 3.1 the coarser component costs
  nothing.
- GoogleTest sketch. Service with role NETWORK_MANAGER and address 0x10C8, `CreateNetwork()`,
  then `ProcessNMClaim(MakeNMClaim(0x1002, 65, id))`. Expect NETWORK_MANAGER. Today DISCOVERY.

### 3.3 Join frames are not bound to the manager and network being joined

- Kind: bug, and spec mismatch for the network id (PROTOCOL_SPEC.md 6.3.2 says
  `networkId = response.networkId`).
- Location: `ProcessJoinRequest` network_service.cpp:1876, `SendJoinResponse` 2201,
  `ProcessJoinResponse` 2119-2170, `ForwardJoinResponseToSponsoredNode` 3710-3792.
- Cause. Three missing checks.
  (a) A node handles a JOIN_REQUEST as manager when `network_manager_ == node_address_`. The
  destination of the request is never compared with its own address.
  (b) The same test ignores the protocol state. A manager that yielded (NM_CLAIM or demotion via
  `ApplyRoleChange`) is in DISCOVERY and still has `network_manager_ == node_address_`, so it keeps
  answering ACCEPTED. `HandleSuperframeStart` 3470 does test both state and field.
  (c) The joiner accepts an ACCEPTED response from any source. It does not compare the source
  with the manager learnt from the beacon, and the network id of the response is only logged
  (2126-2131). A sponsor relays a response without looking at its source either.
- Trigger. Networks A (id 0x1111, manager 0x0001) and B (id 0x2222, manager 0x0009) overlap. A
  joiner hears a beacon of A relayed by member S, so its request has destination 0x0001 and
  sponsor S. Manager B hears the request, accepts it, reserves slots and a control slot index,
  and answers to S. S relays it to the joiner. B's answer needs fewer hops than A's, so it tends
  to arrive first. The joiner enters NORMAL_OPERATION with `network_id_` of A, `network_manager_`
  of B and B's control slot index. A's later answer is ignored (not JOINING any more).
- Consequence. The next beacon of A sets the manager back to A, but `my_control_slot_index_` and
  the slot count stay those of B (written only at 2135, 869, 1486). The node transmits control
  frames in a slot A gave to another node or to nobody. B keeps a phantom member until its route
  times out. With (b), joiners can be admitted by a node that manages nothing.
- Likelihood. Needs two networks on the same radio settings in range, or a manager that has
  just yielded. Overlap is a documented steady state while merge is disabled ("the two networks
  coexist"). Low to medium.
- Lean (NodeDefects.lean): `defect_manager_accepts_request_for_other_manager`,
  `defect_join_response_from_other_network`, `defect_yielded_manager_answers_join`. Fixed:
  `fixed_manager_answers_own_requests_only`, `fixed_join_completes_consistently`,
  `fixed_join_triggers`.
- Suggested fix. In `ProcessJoinRequest`, take the manager branch only if
  `state_ == NETWORK_MANAGER && message.GetDestination() == node_address_`. In
  `ProcessJoinResponse`, before acting in JOINING, require
  `source == network_manager_ && (network_id == 0 || network_id == network_id_)`. Clear or keep
  consistent `network_manager_` when a manager yields.
- GoogleTest sketch. (1) Service in NETWORK_MANAGER state with address 0x0009, feed
  `JoinRequestMessage::Create(0x0001, 0x0005, 2, ...)`, expect no JOIN_RESPONSE queued and no new
  route. (2) Joiner in JOINING after a beacon of manager 0x0001 and id 0x1111, feed an ACCEPTED
  response from 0x0009 with id 0x2222, expect state JOINING. Today NORMAL_OPERATION.

### 3.4 A NODE_ONLY node creates a network after a role change

- Kind: bug.
- Location: `ApplyRoleChange` network_service.cpp:4292-4296, `PerformNMElection` 2969-2993,
  `CheckElectionBackoff` 4059-4073.
- Cause. A change to NODE_ONLY outside NETWORK_MANAGER state recomputes the priority (0xFF) and
  leaves `election_deadline_ms_` and the NM_ELECTION state untouched. Neither
  `CheckElectionBackoff` nor `PerformNMElection` nor `CreateNetwork` looks at the role.
- Trigger. AUTO member loses its manager, enters FAULT_RECOVERY, backoff of 10 s or more starts.
  The application calls `RequestNodeRoleChange(NodeRole::NODE_ONLY)` during the backoff or during
  the NM_ELECTION window. The backoff expires, the node sends NM_CLAIM with priority 0xFF, the
  window closes, `CreateNetwork` runs.
- Consequence. A node configured NODE_ONLY is NETWORK_MANAGER, against PROTOCOL_SPEC.md 6.1.2
  ("They will never call CreateNetwork()").
- Likelihood. Needs a role change at run time inside a window of 10 to 20 s after a manager
  loss. Low, but it is exactly the moment an operator would use the call to stop an unwanted
  election.
- Lean (NodeDefects.lean): `defect_node_only_creates_network`,
  `defect_node_only_creates_network_in_election`. Fixed: `fixed_node_only_never_manager`
  (invariant kept by every event), `fixed_node_only_trigger`.
- Suggested fix. In `ApplyRoleChange`, when the new role is NODE_ONLY: `election_deadline_ms_.reset()`
  and, in NM_ELECTION, enter DISCOVERY as the surrender code does. Guard `PerformNMElection` with
  the role as well.
- GoogleTest sketch. In role_change_test.cpp: form a network, fail the manager, wait for
  FAULT_RECOVERY on an AUTO node, `RequestNodeRoleChange(NODE_ONLY)`, advance the election budget,
  expect the node never to be NETWORK_MANAGER.

### 3.5 Join admission counts a joiner twice

- Kind: bug.
- Location: `ProcessJoinRequest` network_service.cpp:1927-1938 and 2043-2063, `ShouldAcceptJoin`
  3024-3046.
- Cause. An accepted joiner is written to the routing table at once (lines 2043-2063) and also
  kept in `pending_joins_`. `ShouldAcceptJoin` adds the pending count and the pending slots to
  table values that already contain them. After the boundary the entry stays, so a retry of the
  same node is checked against its own entry and its own slots.
- Trigger A (lost response). Defaults (100 data slots, 2 per node), 48 members, 98 slots used.
  Joiner asks for 2, is accepted with 2, the JOIN_RESPONSE is lost (slotted ALOHA). The retry in a
  later superframe finds 100 used, 0 available, answer REJECTED. The node goes to FAULT_RECOVERY
  and is rejected on every attempt until its entry at the manager ages out (route timeout, 180 s
  by default, or more). With 3 slots free the retry is granted 1 slot in place of 2. Same with
  the node count: capacity 4, fourth node accepted, retry rejected.
- Trigger B (same superframe). 47 members, 96 slots used. Two joiners in one superframe. The
  first gets 2. For the second, 98 in the table plus 2 pending is 100, REJECTED, with 2 slots
  free.
- Consequence. Wrong REJECTED at the edge of capacity, a lockout of minutes for the node that
  holds the last slots.
- Likelihood. Only when the network is within one or two nodes of its node or slot limit.
- Lean (Join.lean): `defect_join_retry_rejected_slots`, `defect_join_retry_rejected_capacity`,
  `defect_join_retry_shrinks_allocation`, `defect_pending_join_counted_twice`. Fixed:
  `fixed_join_retry_same_verdict` (a retry gets the verdict of the first attempt),
  `fixed_join_triggers`.
- Suggested fix. Compute admission on the table without the entry of the requesting node, and
  drop the `pending_node_count` and `pending_slot_count` terms, or stop inserting the joiner
  before the boundary. One of the two, not both.
- GoogleTest sketch. Manager service with `max_data_slots = 6`, two members of 2 slots. Feed a
  JOIN_REQUEST from 0x0A00, expect ACCEPTED with 2. Call `HandleSuperframeStart()`. Feed the same
  request again, expect ACCEPTED with 2. Today REJECTED.

### 3.6 The code and section 2 of the specification disagree on transitions

- Kind: spec mismatch.
- Four transitions the code takes are in no part of section 2
  (`defect_spec_transitions_not_in_spec`, witnesses in `defect_spec_transition_witnesses`):
  INITIALIZING to NETWORK_MANAGER (NETWORK_MANAGER role skips discovery, described in 6.1.2 only),
  NETWORK_MANAGER to DISCOVERY (yield, demotion), FAULT_RECOVERY to NETWORK_MANAGER
  (NETWORK_MANAGER role, role change), NM_ELECTION to JOINING (beacon heard in the window).
- Three transitions of the specification do not exist in the code
  (`defect_spec_transitions_never_taken`): NORMAL_OPERATION to NETWORK_MANAGER, NETWORK_MANAGER
  to NORMAL_OPERATION, NETWORK_MANAGER to FAULT_RECOVERY.
- Section 2.1 says "six distinct states", there are seven. The table of 2.3 has no NM_ELECTION
  rows. Section 8.2.3 says "After 5 missed beacons ... returns to DISCOVERY", an AUTO node goes
  to NM_ELECTION.
- Fix: update the diagram and the table of PROTOCOL_SPEC.md section 2.

### 3.7 Fragile assumptions (no issue proposed)

- `PerformJoining` network_service.cpp:2947 compares `current_time >= end_time` directly where
  the other timers use `utils::TimeReached`. During the last join timeout (13 superframes) before
  the 49.7 day tick wrap, `end_time` wraps and every join times out at its first check. The node
  recovers after the wrap. Not modelled in Lean (timers are events), found by reading.
- `pending_slot_count` is a `uint8_t` summed with `+=` (line 1932). Two pending requests of 128
  slots give 0 (`Join.fragile_pending_slot_count_wraps`). Needs a hostile or absurd request.
- Address collisions. Addresses are a 16-bit hash of the hardware id
  (address_generator.cpp). Nothing detects two nodes with one address. The manager treats the
  second JOIN_REQUEST as a re-join of the first node and hands out the same control slot index
  (lines 1966-1970), so both transmit in the same slots. For 50 nodes the birthday chance of a
  collision is about 1.9 %. The specification does not mention the case.
- `CreateNetwork` does not reset `election_deadline_ms_`. A deadline left by a promotion in
  FAULT_RECOVERY stays set and can fire much later after a failed join. Convoluted path, kept
  faithfully in the model (`electionPending`), no trace written.

## 4. Candidates refuted

- "Two nodes with different priorities can both win when in range without loss." Refuted for
  the two-node instance: `firmware_distinct_priorities_one_manager`. A first version of the model
  showed two managers here. The run needed a backoff (10 s or more) to expire inside another
  node's two-slot window after starting in it, which the real timers exclude. The `blockers`
  bookkeeping encodes that fact and the violation disappears.
- "Merge decision not antisymmetric, ping-pong A joins B while B joins A." Refuted:
  `yieldsTo_asymm`. Both sides compare the same two bytes, one carried in the claim and one
  local. The only failure is the tie (3.1), where neither joins.
- "Same-id partitions never merge" and "merge can pick the wrong winner". True but documented in
  `docs/todo_network_merge.md` and PROTOCOL_SPEC.md 5.9, 6.1.2. Not reported as new.
- "A duplicate or delayed JOIN_RESPONSE moves a node to a wrong state." Refuted for a node that
  is no longer JOINING (`joinResponse_duplicate_ignored`). It holds only through 3.3 for a node
  that is JOINING again.
- "A retried JOIN_REQUEST creates a second table entry." Refuted: `Join.upsert_no_second_entry`.
  The double counting of 3.5 is in the admission check, not in the table.
- "ApplyPendingJoin grants the requested count where the response said less" (the buffered
  request keeps the requested count, line 1948). `UpdateRoute` overwrites the slot count only
  when the route is better or the entry is new or inactive. Depends on `IsBetterRoute`, outside
  this component. Not confirmed, passed to the routing and slot reports.
- "FAULT_RECOVERY can trap a node." Refuted: `progress` and the two `fault_recovery_*` theorems.
- "The clamp to 0xFE can make an electable node announce a NODE_ONLY value." Refuted:
  `priority_electable_lt_ff`, the maximum is 191.

## 5. Limits of the model

- Timers are events. Only one timing relation is encoded (backoff longer than window). The
  probability figures in section 3 come from reading the backoff formula, not from Lean.
- The network results are for two nodes, full range, no loss, no collision, with the discovery
  timeout excluded (a node that surrendered is assumed to hear the winner's beacon within its
  six discovery windows). A three-node instance (0x0002, 0x0003, 0x0104) was explored with
  `#eval` on the fixed variant: 592 configurations, no state with two managers. That run is not
  a kernel-checked theorem and is not in the build.
- Radio collisions are absent. Two claims sent in the same slot collide on a real channel and
  the fixed tie-break does not help then.
- Warm restart, deep sleep resume, multi-hop beacon relaying and the routing table are
  abstracted. The control slot index a manager assigns is an input of the model.
- The `fixed_` theorems are about the Lean variants. They say the proposed change is sufficient
  in the model, they do not replace the C++ tests.

## 6. Improvement ideas

### 6.1 Rejoin after an election takes at least (N-1)/3 superframes

- What the model shows. After an election every orphan that heard the winner's claim surrenders,
  goes to DISCOVERY and must run a full join. The manager accepts at most `kMaxPendingJoins = 3`
  requests per superframe and answers RETRY_LATER to the rest (`Join.gain_rejoin_rounds`). So a
  network of N nodes needs at least ceil((N-1)/3) superframes to re-form, 17 superframes for 50
  nodes, before counting slotted ALOHA losses.
- Change. Either raise `kMaxPendingJoins` (network_service.hpp:1584), or let a node that
  surrendered to a claim carrying its own network id go back to NORMAL_OPERATION on the winner's
  first beacon without a join, since the winner was a member and already has the node in its
  routing table.
- Gain. Rejoin phase from ceil((N-1)/3) superframes down to ceil((N-1)/k) for a pending limit k,
  or to 1 superframe with the second option.
- Cost and risk. A larger pending buffer costs RAM (static array of join requests) and more
  JOIN_RESPONSE airtime in the discovery slots. The second option needs the winner's table to
  hold valid control slot indices for the old members, which this component does not check.
- How the model led here. The join admission function was written out to look for double
  allocation. Its second branch returns RETRY_LATER as soon as three requests are pending, with
  no relation to free slots. The election model shows that all losers pass through that function
  at the same time. Putting the two together gives the bound.

### 6.2 The address bonus and jitter are no longer needed for correctness once ties are broken

- What the model shows. With the tie-break of 3.1, `fixed_election_tie_one_manager` holds for
  every order of the two backoff expiries, including both in one window. The stagger of the
  backoffs (address bonus up to 4.98 s, jitter up to 2.5 s, network_service.cpp:4028-4034) is
  then not what prevents two winners.
- Change. Shrink the address bonus, for example to `kElectionListenWindowMs/4`.
- Gain. Mean election delay drops by about `kElectionListenWindowMs * 3/8`, 1.9 s with today's
  constants, for uniformly spread addresses. Formula from the code, not a Lean theorem.
- Cost and risk. The model has no collisions. The stagger also keeps two claims out of the same
  slot. Keep the jitter, and test on air before shortening anything. This is the weaker of the
  two ideas.
- How the model led here. The closure check explores every interleaving of the timers, so it
  shows that the result does not depend on who expires first when the comparison is total. In
  the firmware variant the same check fails exactly when the expiries are close, which is what
  the stagger tries to avoid by timing alone.

## 7. Verification against the firmware

After this report was written, its findings were checked on the C++ of the repository
`LoRaMesher/LoRaMesher`. A finding counts as confirmed once a GoogleTest fails on the real code
for the reason the report gives. The text above is kept as it was written. This section says
what the check confirmed and where the model or the report was inaccurate.

| Finding | Result on the C++ | Issue | Pull request |
|---|---|---|---|
| 3.1, election priority ties never resolve | confirmed, fixed | #166 | #168 |
| 3.2, the NETWORK_MANAGER role can lose to AUTO | confirmed, fixed | #167 | #168 |
| 3.3, join frames are not bound to the manager | confirmed, fixed | #171 | #172 |
| 3.5, join admission counts a joiner twice | confirmed, fixed | #175 | #176 |
| Sync beacon with slot duration 0 (timing report, D3) | confirmed, fixed | #162 | #164 |
| 3.4 (NODE_ONLY creates a network after a role change), 3.6 (transitions against the specification), 3.7 | not checked yet | | |

Where the report was inaccurate:

- 3.3. The check on the code found one more case that the model does not have. A joiner also
  acted on a REJECTED response that came from a foreign manager.
- 3.3. The report calls the missing network id check a mismatch with PROTOCOL_SPEC.md 6.3.2.
  That section does not require the join checks, so the spec mismatch part of the finding
  does not hold. The bug does.
- 3.5. The slot report lists the same double count as harmless. That was wrong. The retry of
  a joiner at the edge of capacity is rejected, as this report says.
- Where this report or the timing report says that a beacon with network id 0 passes, the
  statement is slightly too strong. It does not pass in every state.
