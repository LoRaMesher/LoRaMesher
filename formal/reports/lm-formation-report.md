# LoRaMesher cold start: how a network forms today, where it fails, and a faster and safer design

Component folder: `LoRaMesher/Formation/`.
Firmware read: upstream main 6f8ef0a plus the beacon fix 38d36fd (pull request #164), with pull
requests #168 (election ties, role order) and #172 (join frames bound to the manager) taken as the baseline.
Build: `lake build LoRaMesher`. No `sorry`, no `native_decide`, no new axioms, no warnings.
`LoRaMesher/Formation/Audit.lean` prints the axioms of 58 theorems. All depend on `propext`, `Classical.choice`,
`Quot.sound` at most.

**Nothing in this report was measured on hardware.** No C++ was changed and no GoogleTest was written. The
statements about today's firmware are findings of a model built from reading the code. Each should be
confirmed by a test before it becomes an issue.

Every number carries one of three marks.

- **P** proven in Lean as a theorem about the model.
- **C** computed by the Lean kernel from the firmware's constants and formulas (time on air, slot, superframe).
- **E** estimated: by hand, or by a small Monte Carlo script on the same rules. Not checked by Lean.

Short form of the result.

1. Today an AUTO node listens for 30 to 35 s and then creates a network. No frame is exchanged before that.
   NM_CLAIM plays no part in a cold start: a node in DISCOVERY ignores it.
2. The 0 to 5 s of jitter is a fixed function of the node address, with a slope of 0.11 ms per address.
   Addresses 1 to 8 all wait exactly 30.000 s. Two nodes whose timeouts are closer than the time a first beacon
   needs to arrive (107 ms at SF7, 235 ms at SF9, 1369 ms at SF12) both create a network, and the same two
   devices do so at every power-up. Two managers ignore each other for ever.
3. The listen window is shorter than the beacon period of the smallest network (86.5 s, 158.25 s, 663 s). A
   node powered a minute after the first one hears no beacon in 60 to 65 % of the cases at SF7 and in 95 % at
   SF12, and creates a second network.
4. Recommended design, "hail and defer": each AUTO node sends three short hails (an NM_CLAIM frame, unchanged
   on the wire) at random positions and listens in between. A node that hears a hail from a lower address
   stops and waits for the beacon. The node left creates the network after 4.8 s at SF7, 8 s at SF9, 35.2 s
   at SF12 (17.6 s with four positions per round). A manager that has no member yet keeps listening for one
   maximum superframe and gives way to a better network, with the same order the merge study uses. That
   repairs the rare duplicate and it also closes point 3.
5. Deciding who is manager becomes fast. Every node being a member does not: the join uses the discovery
   slots at the end of the superframe and admits three nodes per superframe. That part is the same in every
   design and is the next lever.

Files.

| File | Content |
|---|---|
| `LoRaMesher/Formation/Numbers.lean` | discovery timeout with its jitter as the firmware computes it, beacon delay, superframe of a one-node network |
| `LoRaMesher/Formation/Today.lean` | today's cold start: the race, the late node, two managers stay two managers, time until joined |
| `LoRaMesher/Formation/Hail.lean` | the hail rule for any number of nodes, with collisions, loss and one-way links |
| `LoRaMesher/Formation/Lonely.lean` | the rule for a manager without members, and how long it has to listen |
| `LoRaMesher/Formation/Design.lean` | durations of the candidates |
| `LoRaMesher/Formation/Audit.lean` | axiom audit |

---

## Part 1. The cold start as it is today

Line numbers are in `src/protocols/lora_mesh/services/network_service.cpp` unless another file is named.

### 1.1 From power-up to manager or member

| Step | Code | What happens |
|---|---|---|
| Start | `LoRaMeshProtocol::Start` lora_mesh_protocol.cpp:344-429 | Hardware start, superframe start, `StartDiscovery()`. |
| Discovery schedule | `StartSuperframeDiscovery` superframe_service.cpp:306-316 | 10 slots of 1000 ms, whatever the spreading factor. All slots are DISCOVERY_RX, the radio listens all the time. |
| Role NETWORK_MANAGER | `StartDiscovery` 676-680 | `CreateNetwork()` at once. No listening at all. |
| Role AUTO or NODE_ONLY | `StartDiscovery` 682-708 | State DISCOVERY, `discovery_start_time_` is set. |
| Poll | protocol task, lora_mesh_protocol.cpp:1033-1048, 1193-1203 | Every 100 ms without a notification the task calls `PerformDiscovery`. |
| Timeout | `GetDiscoveryTimeout` superframe_service.cpp:342-361 | `10 * 1000 * 3` ms plus a jitter of 0 to `discovery_jitter_max_ms_` (5000). |
| NODE_ONLY | `PerformDiscovery` 2889-2892 | Never creates. Listens for ever. |
| AUTO, timeout reached | `PerformDiscovery` 2935-2937 | `CreateNetwork()`. No frame was sent before this moment. |
| Create | `CreateNetwork` 1445-1541 | Network id is `address XOR random`. Slot duration from the time on air. The superframe restarts, so slot 0 begins now. |
| First beacon | `TrySendGuardedMessage` lora_mesh_protocol.cpp:1424-1450 | Sent in slot 0 after a guard of 50 ms. |
| Other node hears it | `ProcessSyncBeacon` 3337-3381 | In DISCOVERY: state JOINING, synchronise, schedule a JOIN_REQUEST. |
| Join | `ScheduleJoinAttempt` 1136-1146, `HandleDiscoverySlotStart` 3573-3588 | The request goes out in a discovery slot. The discovery band is the tail of the superframe (slot_scheduler.cpp:315-328). The answer comes in the same band. |
| Admission | `ProcessJoinRequest` 1920-1925 | At most 3 requests per superframe (`kMaxPendingJoins`), the rest get RETRY_LATER. |
| Join lost | `HandleSuperframeStart` 3514-3539 | Retry after a random backoff of 0 to `2^retries - 1` superframes. After 13 superframes without success: FAULT_RECOVERY. |
| Manager meets a beacon | `ProcessSyncBeacon` 3117-3134 | Ignored. `kNetworkMergeEnabled` is false. |
| Node in DISCOVERY meets an NM_CLAIM | `ProcessNMClaim` 4170-4174 | Ignored (**P** `today_discovery_ignores_claim`). |

So the election with NM_CLAIM, backoff and counter-claim does not run at a cold start. It only runs when a
member loses its manager (the earlier election report). At power-up the only arbitration is: whose timer
ends first, and does its beacon arrive before the next timer ends.

### 1.2 Timers and their values

| Timer | Value | SF7 | SF9 | SF12 | Mark |
|---|---|---|---|---|---|
| Discovery base | 3 discovery superframes of 10 s | 30 s | 30 s | 30 s | C `discoveryBaseMs` |
| Discovery jitter | fixed function of the address, 0 to 5000 ms | same | same | same | P `discoveryTimeout_bounds` |
| Task poll | 100 ms | same | same | same | read in code |
| Create to beacon received (guard plus time on air of 20 bytes) | | 107 ms | 235 ms | 1369 ms | C `beaconHeardMs_values` |
| Slot of the new network | | 500 ms | 750 ms | 2600 ms | C (election report) |
| Superframe of a network of 1 node | | 86.5 s | 158.25 s | 663 s | C `loneSuperframe_values` |
| Largest superframe (255 slots) | | 127.5 s | 191.25 s | 663 s | C `maxSuperframe_values` |
| Join timeout | 13 superframes | | | | read in code |

The superframe of one node is that long because the duty cycle budget counts one beacon, one routing frame
and two data frames of the largest size per superframe, also for a manager that has nobody to send data to.

### 1.3 Where the randomness comes from

| Quantity | Source | Random? |
|---|---|---|
| Discovery jitter | `std::minstd_rand rng(node_address_)`, one draw of `uniform_int_distribution(0, 5000)`, superframe_service.cpp:353-357 | No. The generator is created again at every call with the address as seed. The value is the same at every boot of the same node. |
| Network id | `GetRandom()` which is `esp_random()` (rtos_freertos.hpp:470) | Yes. |
| Join: discovery slot, subslot, retry backoff | `esp_random()` | Yes. |
| Election backoff jitter | `esp_random()` | Yes, and not used at a cold start. |
| Power-on and boot time differences | hardware | Yes, a few ms on one switch (**E**). |

`esp_random()` returns true random numbers when the radio of the ESP32 (WiFi or Bluetooth) is on, or when
the bootloader entropy source is enabled. Otherwise it is a pseudo random sequence. This is the vendor's
documented behaviour quoted from memory, and a LoRa board usually runs with WiFi and Bluetooth off. It has to
be checked on the boards (Part 5).

The jitter was mirrored in Lean as libstdc++ computes it (`discoveryJitterMs`). For addresses 1 to 44487 it
is `(48271 * address - 1) / 429410` ms (**P** `jitter_first_draw`). Consequences:

- Neighbouring addresses differ by 0 or 1 ms (**P** `jitter_adjacent`).
- Addresses 1 to 8 all time out at exactly 30000 ms (**C** `defect_low_addresses_same_timeout`).
  PROTOCOL_SPEC.md 6.1.1 says "Different nodes timeout at different times (spread over 5 seconds)".
- The sequence wraps at address 44488 and starts again near 0 (**C** `jitter_rejected_address`).

Caveat: the mirror follows the libstdc++ algorithm as I know it, I did not read the header of the toolchain
that builds the firmware. The fact that the jitter depends on nothing but the address is in the C++ source
and does not rest on that. The slope of 0.11 ms per address does.

### 1.4 The race, proven

Model (`Today.lean`): all nodes are listening, every node receives every beacon, `c i` is the moment the
timeout of node `i` ends, `w` is the beacon delay of 1.2. A node creates a network exactly when no beacon of
a manager reached it before its own timeout ended.

| Statement | Theorem | Mark |
|---|---|---|
| The rule has one outcome: the managers are the nodes whose timeout ends less than `w` after the first one. | `race_outcome`, `race_outcome_consistent` | P |
| The node whose timeout ends first creates a network. | `race_first_creates` | P |
| No node creates a network `w` or later after the first one did. | `race_no_late_manager` | P |
| One manager exactly when every other timeout ends at least `w` after the first. | `race_one_manager_iff` | P |
| Two timeouts closer than `w`: two managers. | `risk_race_two_managers`, `risk_pair_two_networks` | P |
| Addresses 2 and 3 powered together: two networks at every spreading factor. | `defect_cold_start_adjacent_addresses` | P |
| Any two addresses up to 44487 at most 942 apart, powered together: two networks at SF7. | `defect_cold_start_address_gap_sf7` | P |
| The same at SF12 for addresses at most 12169 apart. | `defect_cold_start_address_gap_sf12` | P |
| For every pair of addresses there is a power-on offset of at most 5 s that gives two networks. | `risk_offset_cancels_jitter` | P |
| Two managers created this way have different network ids and each ignores the beacon of the other. | `defect_two_cold_start_managers_stay` (on the audited state machine `Fsm.step`) | P |

The safety that today's rule does give is the third row: all managers are created inside one window of `w`.
It needs every node to hear the first beacon. The 100 ms poll of the task is not in the model. It moves
each creation by up to 100 ms, so the real window is between `w` and `w + 100` ms.

### 1.5 The node that comes later, proven

A manager created at `c` sends a beacon every superframe `s`. A node powered at `p` listens for its timeout
`d`. It hears a beacon when one starts after `p` and ends before `p + d` (`HearsBeacon`).

| Statement | Theorem | Mark |
|---|---|---|
| If `d + guard + 1 < s + w`, a node powered just after a beacon started hears none and creates a second network. | `risk_late_node_misses` | P |
| At SF7, SF9 and SF12, for every address, such a moment exists after every beacon of a one-node network. | `defect_late_node_second_network`, `defect_window_shorter_than_superframe` | P |
| A window that covers a superframe plus a beacon never misses. | `late_node_hears` | P |
| Share of power-on moments at which the late node hears nothing, timeout 30 s and 35 s | `missPermille_values` | C |

| | SF7 | SF9 | SF12 |
|---|---|---|---|
| Late node misses the network (timeout 30 s) | 65.3 % | 81.1 % | 95.6 % |
| Late node misses the network (timeout 35 s) | 59.6 % | 78.0 % | 94.9 % |

I looked for another frame that would pull a discovering node into the network and found none: a routing
frame only fills `network_manager_` when it is 0 and does not change the state. I read that handler in part
only, so this is the point most worth a test (Part 6).

### 1.6 Timelines

All times count from the power-on of the first node. "Member" means NORMAL_OPERATION with a slot. The join
needs the discovery band at the end of the superframe, so the first member exists one superframe after the
manager. Join frame collisions are not in the earliest figures.

**Two AUTO nodes, same instant.**

| | SF7 | SF9 | SF12 | Mark |
|---|---|---|---|---|
| Manager exists, earliest and latest | 30 s, 35 s | 30 s, 35 s | 30 s, 35 s | P |
| Other node is JOINING | plus 107 ms | plus 235 ms | plus 1369 ms | C |
| One network, both in it, earliest | 116.5 s | 188.25 s | 693 s | C `todayJoined_values` |
| Same, latest without loss | 121.5 s | 193.25 s | 698 s | C plus 5 s of jitter |
| Each lost join frame | one more superframe, plus a random backoff of 0 or more superframes | | | read in code |
| Ends with two networks, random addresses | 4.7 % | 10.3 % | 50.6 % | E, script on the mirrored jitter |
| Same with the 100 ms poll counted | 9.0 % | 14.2 % | 53.6 % | E |
| Ends with two networks, addresses close together | always | always | always | P |
| Ends with zero networks | only when both are NODE_ONLY | | | read in code |

**Two AUTO nodes, the second powered T seconds later.** `dA` and `dB` are the two timeouts (30 to 35 s), `S`
the superframe of one node.

| T | What happens | Result |
|---|---|---|
| `T` within `w` of `dA - dB` | Both timers end inside one window (**P** `risk_offset_cancels_jitter`) | two networks |
| up to `dA`, outside that window | B is listening when A creates, hears the first beacon | one network, both members at `dA + S`: 116.5 to 121.5 s at SF7 |
| 10 s | as the row above | one network |
| 31 to 35 s | depends on whether A's beacon went out before B was on | either |
| 60 s at SF7 | A's beacons are at 30 to 35 s and at 116.5 to 121.5 s. B listens from 60 to 90 or 95 s. | two networks |
| 60 s at SF9 or SF12 | next beacon at 188 s or 693 s | two networks |
| 90 s at SF7 | B listens from 90 to 120 or 125 s, the beacon ends at 116.6 to 121.6 s | one network if it falls inside, else two |
| any `T > dA` | B's window must contain a beacon | two networks in 60 to 65 % of the cases at SF7, 78 to 81 % at SF9, 95 % at SF12 (**C**) |
| when B does hear a beacon | member one superframe after that beacon | best `S`, worst `dB + S` after B's power-on |

**Ten AUTO nodes within one second.**

| | SF7 | SF9 | SF12 | Mark |
|---|---|---|---|---|
| First manager | 30 to 36 s | 30 to 36 s | 30 to 36 s | P plus 1 s of spread |
| Two or more networks, random addresses, same instant | 25.4 % | 48.2 % | 99.0 % | E |
| Same with the 100 ms poll counted | 43.7 % | 61.6 % | 99.4 % | E |
| All nine joined, earliest (3 per superframe, superframes of 1, 4 and 7 nodes) | 302 s | 544.5 s | 2019 s | C `todayJoined_values` |
| All nine joined, realistic | several superframes more | | | E |

Why "several more": all nine joiners hear the same beacon and, with network depth 0, all use the same
discovery slot (`ScheduleJoinAttempt` 1137-1141 gives one pair). The slot has at most 5 random subslots. A
given request is alone in its subslot with probability `(4/5)^8`, about 17 % (**E**). The losers retry after
a random number of superframes. There is no upper bound on this phase. A spread of one second between the
power-on moments adds to the jitter difference and does not change the picture, since the jitter of random
addresses already spreads over 5 s.

**Mixed roles.**

| Nodes | What happens | Result |
|---|---|---|
| one NETWORK_MANAGER, others AUTO or NODE_ONLY, same instant | The manager creates at 0 s. The others are listening and hear the first beacon. | one network, first members at `S` |
| one NETWORK_MANAGER powered after an AUTO node created a network | It creates at once without listening. | two networks |
| two NETWORK_MANAGER nodes | Each creates at once. | two networks, always |
| AUTO and NODE_ONLY | The AUTO node creates at 30 to 35 s. A NODE_ONLY node listens for ever, so it always hears a beacon in the end. | one network |
| NODE_ONLY only | Nobody creates. | zero networks, by design |
| AUTO powered after a manager exists | The late node of 1.5. | two networks in most cases |

### 1.7 Every way to end wrong today

| Ending | Cause | Shown by |
|---|---|---|
| Two networks, simultaneous start | timeouts closer than the beacon delay | `risk_race_two_managers` |
| Two networks, the same pair every time | jitter is a function of the address | `defect_cold_start_adjacent_addresses`, `jitter_adjacent` |
| Two networks, staggered start | listen window shorter than the superframe | `defect_late_node_second_network` |
| Two networks, lost first beacon | one lost frame, the next beacon is a superframe away, after the timeout | consequence of the row above |
| Two networks, NETWORK_MANAGER role | no listening before `CreateNetwork` | `StartDiscovery` 676-680 |
| Two networks stay | a manager ignores every beacon | `defect_two_cold_start_managers_stay` |
| Zero networks | all NODE_ONLY | documented intent |

---

## Part 2. Candidate designs

### 2.1 What other systems do

Taken from the literature survey [lm-merge-literature.md](lm-merge-literature.md),
sections on DSME, TSCH, 802.11 IBSS, Thread and fast formation.

- Nobody guarantees a single starter. The pattern is: listen, then a randomised claim, then repair
  duplicates.
- 802.11 IBSS: each station draws a random beacon delay and cancels its beacon when it hears another first.
- openDSME: a node that hears fewer than two beacons becomes coordinator with probability one third per
  beacon interval.
- RFC 8180 (6TiSCH minimal): listen up to 180 s or until two neighbours are heard.
- Thread: several routers may become leader after a timeout. The merge rule cleans up, and it is cheap
  because a singleton partition always yields.
- ISA100.11a and 802.15.4: a joining device may ask for an advertisement (solicitation).

The survey's own inference for two auto-configured nodes is "a short solicitation followed by a randomised
claim", with the singleton rule for the case in which both claim. Candidate C below is that pattern, with
the address order added so that hearing one frame is enough to decide.

Two more ideas from my own reasoning: binary countdown on the address bits as in CAN bus arbitration
(candidate D), and the handshake of IPv4 link-local address claims (probe several times, defend when
challenged), which is where the three repeated hails come from. Both are quoted from memory, I did not look
them up for this study.

### 2.2 The candidates

**A. Random jitter in whole windows.** Keep today's listen-then-create. Draw the jitter once per boot from
`esp_random()` as a whole number of windows of `beacon delay + 150 ms`, 64 windows.

**B. Rank from the address, no frame.** Timeout is base plus `(address mod 64)` windows. Same cost as A with
no random number.

**C. Hail and defer, with the lonely manager rule (recommended).** Described in Part 3.

**D. Binary countdown on the address.** One synchronising hail, then 16 positions, one per address bit from
the top. A node whose bit is 0 transmits, a node whose bit is 1 listens and drops out when it detects
energy. The last node left has the lowest address.

**E. Immediate provisional network and repair.** Every AUTO node creates a network at power-up, keeps
listening while it has no member, and yields to a better network when it hears its beacon. This is Thread's
approach. It is the lonely manager rule of C without the hails.

| | Today | A random windows | B address rank | C hail and defer | D binary countdown | E provisional and repair |
|---|---|---|---|---|---|---|
| Frames | none | none | none | NM_CLAIM reused as hail, 10 bytes, 3 per node | new short frame or bare preamble, up to 17 per node | none |
| Change on the wire | | none | none | none in the format. New meaning for priority 0xFF with network id 0 | new frame type, needs channel activity detection | none in the format. A manager now reacts to beacons |
| Manager decided, SF7 / SF9 / SF12 | 30 to 35 s | up to 46.4 / 54.6 / 127.2 s (**C** `candA_values`) | same as A | 4.8 / 8 / 35.2 s, or 2.4 / 4 / 17.6 s with 4 positions (**C** `hailPhase_values`) | 2.55 / 4.25 / 18.7 s (**C** `candD_values`) | 0 s, and one network after up to 127.6 / 191.5 / 664.4 s (**C** `lonelyListen_values`) |
| 2 nodes, both members, earliest | 116.5 / 188.25 / 693 s | plus 0 to 16 s (SF7) | as A | 91.3 / 166.25 / 698.2 s (**C** `designJoined_values`) | 89 / 162.5 / 681.7 s (**E**) | one superframe after the repair (**E**) |
| 10 nodes, all members, earliest | 302 / 544.5 / 2019 s | as today plus the jitter | as A | 276.8 / 522.5 / 2024.2 s (**C**) | about 274 / 519 / 2008 s (**E**) | several superframes (**E**) |
| Two managers, 2 nodes, same instant | 4.7 to 9 % / 10 to 14 % / 51 to 54 % (**E**) | 1 in 64, 1.6 % (**E**) | 1 in 64 of the address pairs, and for those every time | (1/8)^3, 0.2 % before repair (**P** for "only when all positions agree", **E** for the figure) | none if all bits are detected | certain at first, repaired |
| Two or more managers, 10 nodes, same instant | 25 to 44 % / 48 to 62 % / 99 % (**E**) | about 13 % (**E**) | about 13 % of the groups, every time | 1.7 % before repair, 0.1 % with 16 positions (**E**, script) | none if all bits are detected | certain at first, repaired |
| Duplicate repaired | never | never | never | within 132 / 199 / 700 s of power-on (**C** `designRepaired_values`) | never, unless combined with E | yes, that is the design |
| One lost frame | two networks when it is the first beacon | same | same | no effect, two more hails follow (**P** `pair_defers`) | wrong winner or two winners | repair waits one more superframe |
| 20 % loss, 2 nodes | | | | 2.7 % before repair (**E**) | | |
| One-way link | two networks | two networks | two networks | two networks when the dead direction is low to high (**P** `limit_one_way_link`). The higher node could not join anyway | same | same |
| Late node next to a running network | second network in 60 to 95 % | same, a little less | same | joins: the lonely listen window always contains a beacon (**P** `fixed_late_node_hears`) | second network | joins |
| Air time per cold start and node | 0 | 0 | 0 | 123 / 432 / 2973 ms (**C** `hail_airtime`). 1 % of an hour is 36 s | up to 17 short bursts | 0 |
| Energy of a node that stays alone | 30 to 35 s of receive, then the normal schedule | up to 127 s of receive at SF12 | same | 5 to 35 s, then one window of 127.6 / 191.5 / 664.4 s of receive, then the normal schedule plus a repeat policy (3.6) | 3 to 19 s | as C without the hails |
| Next to nodes with today's firmware | | no effect | no effect | see 3.5: never worse than today | old nodes do not take part, they create their own network | old managers never yield |
| Main weakness | | still a timer race, slower, no repair | bad pairs are bad for ever | needs a random source that differs between boards | needs detection of colliding transmissions and tight synchronisation, neither exists in the firmware | every start costs one superframe of repair, and simultaneous starters send their beacons at the same instant and may not hear each other |

Candidate B is rejected because a failure that depends on the address pair repeats at every boot, which is
today's defect in a milder form. Candidate D is the only deterministic one and the fastest at SF12, and it
rests on two things the firmware does not have (channel activity detection, alignment within a fraction of
a symbol). Candidate A is a two-line fix worth doing on its own (Part 4) and it does not make formation fast.
Candidate E is correct and slow, and C contains it as its safety net.

---

## Part 3. Hail and defer

### 3.1 Rules

Parameters: `K` hail rounds (3), `B` positions per round (8). One position lasts the time on air of the hail
plus a guard before and after, rounded up to 50 ms: 150 ms at SF7, 250 ms at SF9, 1100 ms at SF12 (**C**
`posMs_values`).

1. **Hail.** An AUTO node that starts cold listens all the time, as today. In each of `K` rounds it draws a
   position with `esp_random()` and sends one hail there. The hail is an NM_CLAIM with priority 0xFF and
   network id 0.
2. **Defer.** A node that receives a hail from a lower address stops hailing and waits for a beacon. A node
   that receives a beacon joins, as today. A node that receives an NM_CLAIM with a network id that is not 0
   knows that a network exists: it stops hailing and waits for its beacon.
3. **Create.** A node that is still a candidate after `K` rounds listens one more round and then calls
   `CreateNetwork()`. The duration is `(K + 1) * B` positions for every node. There is no timer race left.
4. **Answer.** A manager that receives a hail answers with its normal NM_CLAIM (its network id, its node
   count) as soon as it can. It never yields to a hail.
5. **Lonely manager.** A manager with node count 1 keeps its receiver on in its sleep slots for one maximum
   superframe plus one beacon (127.6 s, 191.5 s, 664.4 s). If in that time it hears a beacon or a claim of
   a network with a better key, it gives its network up and joins. The key and its order are those of the
   merge study: class of the manager, then node count, then network id, then manager address.
6. **Deferred too long.** A node that deferred and hears no beacon within the lonely listen time starts the
   hail phase again.

The fifth rule relies on the same decision rule as the merge study (`LoRaMesher/Merge/Decision.lean`).
`Lonely.lean` imports that key (`Merge.Key`) and that order. The formation design adds one restriction
only: at formation, a manager acts on the order when it has no member. A manager with members never yields
because of a cold start next to it (**P** `populated_never_yields`). What two networks with members do is
the merge study's subject. If that study changes its order, the formation rule follows it, and none of the
hail theorems is affected.

### 3.2 What is proven

Model (`Hail.lean`): all nodes start in the same millisecond, the worst case for collisions. Two hails in
one position destroy each other for every listener. A node does not receive in the position in which it
transmits. Which frames arrive is an input (`link`), so range, loss and one-way links are all covered.

| Property | Statement | Assumptions written in the theorem | Theorem |
|---|---|---|---|
| Liveness | The lowest address creates a network. | none | `hail_lowest_creates` |
| Liveness, general | A node that receives no hail from a lower address creates a network. | that no such hail arrives | `hail_unheard_creates` |
| Safety | A node does not create a network if, in one round, the lowest address was alone in its position and that hail reached the node. | nodes listed once, that one frame received | `hail_defers` |
| One manager | The lowest address is the only manager. | every other node receives one such hail, in any round | `hail_one_manager` |
| Loss | With two nodes, one round with different positions whose hail arrives is enough. Other rounds may be lost. | that one frame received | `pair_defers` |
| Exact bad case | Two nodes, no loss: two managers exactly when both drew the same position in every round. | positions of the lower node are valid | `pair_two_managers_iff` |
| One-way link | Hails that never arrive from low to high: two managers. | | `limit_one_way_link` |
| Time | The hail phase lasts `(K + 1) * B * position` for every node. | by construction | `hailPhase_values` (C) |
| Repair | Two lonely managers that hear each other: exactly one yields. | different manager addresses | `lonely_exactly_one_yields` |
| Repair | Among lonely managers that all hear each other, at most one keeps its network, and the best key is never given up. | | `lonely_at_most_one_survivor`, `lonely_best_survives` |
| Repair, roles | A lonely elected manager yields to a configured NETWORK_MANAGER and to a network with members. A lonely configured manager does not yield to an elected network. | | `lonely_auto_yields_to_configured`, `lonely_yields_to_populated`, `lonely_configured_keeps` |
| Repair, time | Listening for the lonely listen time contains a whole beacon of every manager in range, for every superframe up to the largest. | beacons are periodic, not lost, and the listener does not transmit during that one | `lonely_listen_covers` |
| Late node | With that window, today's late node always hears a beacon. | same | `fixed_late_node_hears` |

Put together, with every assumption named: if every node receives at least one hail that the lowest address
sent alone, there is exactly one manager, at `(K + 1) * B` positions after power-on (4.8 s, 8 s, 35.2 s). If
that fails, the managers that result are lonely, and each one that receives a beacon or claim of a better
one within the lonely listen time gives up, so that 132 s, 199 s or 700 s after power-on at most one of
those that hear each other is left (**C** `designRepaired_values` for the times). The two halves are proven
separately. They are not composed into one timed model.

### 3.3 How often the repair is needed (estimated)

For two nodes without loss the hail phase fails exactly when all `K` positions agree. With independent
uniform draws that is `(1/B)^K`: 0.2 % for `K = 3`, `B = 8` (**E**, the event is **P**). With a frame loss
rate `p` it is `(1/B + (1 - 1/B) p)^K`: 2.7 % at 20 % loss (**E**).

For more nodes I ran the same rules as `Hail.lean` in a script, 20000 runs per cell, all nodes aligned.
Share of runs with more than one manager after the hail phase:

| Nodes | B | K | no loss | 20 % loss |
|---|---|---|---|---|
| 2 | 4 | 3 | 1.6 % | 6.6 % |
| 2 | 8 | 3 | 0.2 % | 2.7 % |
| 2 | 8 | 4 | 0.03 % | 0.9 % |
| 10 | 4 | 3 | 33 % | 57 % |
| 10 | 8 | 3 | 1.7 % | 13 % |
| 10 | 8 | 4 | 0.3 % | 4.4 % |
| 10 | 16 | 3 | 0.1 % | 5.4 % |

All **E**. Today's figures for the same situation are 25 to 44 % at SF7 and 99 % at SF12 with no repair at
all. Four positions are too few for ten nodes. The number of positions should be at least the number of
nodes expected on one switch.

Real starts are rarely aligned to the millisecond. An unaligned start was not modelled. Two hails overlap
only when they start within one time on air of each other, so I expect fewer collisions than in the aligned
case, and I cannot prove it.

### 3.4 Timeline of the design

Two AUTO nodes, same instant, SF7, addresses 0x0002 and 0x0003, `K = 3`, `B = 8`.

| Time | 0x0002 | 0x0003 |
|---|---|---|
| 0 to 1.2 s, round 1 | hails in position 5 | hails in position 2, hears the hail in position 5, defers |
| 1.2 to 3.6 s, rounds 2 and 3 | hails twice more | silent, listening |
| 3.6 to 4.8 s | listens | listening |
| 4.8 s | `CreateNetwork`, beacon 107 ms later | JOINING |
| 91.3 s | | member |

Today the same two nodes both time out at 30.000 s and form two networks.

### 3.5 Nodes with today's firmware nearby

The hail is an ordinary NM_CLAIM frame, so no parser changes.

| Old node is | What it does with a hail | Effect |
|---|---|---|
| in DISCOVERY | ignores it (**P** `today_discovery_ignores_claim`) | It keeps its 30 to 35 s timer. A new node creates after the hail phase, the old node is still listening, hears the beacon and joins. Better than two old nodes. |
| NETWORK_MANAGER, awake | priority 0xFF never outranks it, so it sends its own NM_CLAIM back (`ProcessNMClaim` manager branch) | The new node learns that a network exists and waits for the beacon. |
| NETWORK_MANAGER, asleep | hears nothing | The new node creates a network, listens for the lonely time and hears the old beacon. It joins when the old network has the better key. When the old manager is alone and has the worse key, two networks remain, which is today's result for that case. |
| orphan in FAULT_RECOVERY | a weaker claim makes it claim at once (existing rule) | Its election backoff is cut short. A side effect, only when a node cold-starts next to a network that has just lost its manager. |
| NODE_ONLY | nothing | none |

A new frame type would avoid the last side effect and would lose the helpful answer of old managers. I
recommend reusing NM_CLAIM. This table is reasoning over the code. It is not modelled in Lean, except the
first row.

### 3.6 Costs

- **Air time.** Three hails: 123 ms at SF7, 432 ms at SF9, 2973 ms at SF12 per cold start (**C**). Against a
  budget of 36 s per hour at 1 %.
- **Energy of a node that stays alone.** Today: 30 to 35 s of continuous receive, then a schedule that is
  active in 6 slots of 173 at SF7. Design: the hail phase, then one lonely listen window of 127.6 s, 191.5 s
  or 664.4 s of continuous receive. With a receive current of about 5 mA for an SX1262 (datasheet figure
  from memory) that is 0.18 mAh at SF7 and 0.9 mAh at SF12, once (**E**). If the ESP32 cannot sleep while the
  radio receives, its own current is several times larger and decides the cost (**E**).
- **Repeating the lonely window.** A node that stays alone for hours should listen again from time to time,
  or a network that arrives later is never noticed. How often is an open decision: every superframe costs
  the most energy, a doubling interval with a cap is the usual compromise. This is the same question as
  "how does a network notice another network" in the merge study and should get the same answer.

### 3.7 What the design does not do

- It does not make the join faster. After the manager exists, the first member still needs one superframe
  and ten nodes need three or more. A manager without members really transmits 103 ms, 350 ms and 2474 ms
  per superframe (beacon and an empty routing frame). A superframe sized for that at 1 % would be 10.3 s,
  35 s and 247.4 s in place of 86.5 s, 158.25 s and 663 s (**C** `shortSuperframe_values`). Sizing the
  superframe for the traffic that exists is a separate study, and it is the larger gain for "every node has
  joined".
- It does not handle two networks that both have members. That is the merge study.
- It does not help when the lower node cannot be heard at all (`limit_one_way_link`). Nothing can.
- Multi-hop formation is sequential: a node out of range of the manager joins through a member that
  forwards beacons, one hop per superframe at best. Not modelled.

---

## Part 4. Recommendation

**Adopt candidate C, hail and defer with the lonely manager rule, in two steps.**

Step 1, small and independent, worth doing now: draw the discovery jitter from `esp_random()` once per
discovery, in whole windows of beacon delay plus 150 ms, and make the window count configurable. About 15
lines in `SuperframeService::GetDiscoveryTimeout` and `StartSuperframeDiscovery`. It removes the "same pair
fails every time" defect. It leaves the timer race and the late node as they are.

Step 2: the design of Part 3 behind a configuration flag that is off at first.

Why C:

- It is the pattern every surveyed system converges on (listen, randomised claim, repair), with one
  addition that the address gives for free: a deterministic winner as soon as one frame is heard.
- It reuses a frame that exists and changes no parser.
- It is the only candidate that is fast, tolerates lost frames and repairs its own failures.
- Its repair step is the singleton rule of the merge study, so there is one tie-break in the firmware.
- It closes the late node defect as a side effect, with a proof.

What it costs: a receive window of 2 to 11 minutes for a node that finds itself alone, and three short
frames per cold start.

### C++ that would change (nothing was changed)

| Function | File | Change | Lines (rough) |
|---|---|---|---|
| constants and state | network_service.hpp | hail rounds and positions, hail state, lonely listen deadline | 30 |
| `GetDiscoveryTimeout`, `StartSuperframeDiscovery` | superframe_service.cpp 306-361 | hail phase duration from the time on air. The address-seeded generator goes | 25 |
| `StartDiscovery` | network_service.cpp 659-709 | draw the first position, reset hail state | 15 |
| `PerformDiscovery` | 2878-2938 | hail schedule: send at the position, count rounds, create after `K + 1` rounds. Deferred: wait, then restart | 60 |
| new `SendHail` next to `SendNMClaim` | 4079-4102 | NM_CLAIM with priority 0xFF and network id 0, sent directly, outside the slot queue | 30 |
| `ProcessNMClaim` | 4112-4218 | DISCOVERY branch: lower address or existing network means defer. Manager branch: answer a hail and never yield to it. Lonely manager: yield to a better key | 50 |
| `ProcessSyncBeacon`, manager branch | 3117-3134 | lonely manager: compare keys, yield and join | 30 |
| slot table of a lonely manager | slot_scheduler.cpp, `FillSlotTableLocked` | sleep slots become receive slots until the lonely deadline | 25 |
| protocol task | lora_mesh_protocol.cpp 1046-1057 | wake at the next hail position in place of the 100 ms poll | 20 |
| configuration | protocol_configuration.hpp | `hail_enabled`, `hail_rounds`, `hail_positions`, lonely listen policy | 35 |
| specification | PROTOCOL_SPEC.md 6.1 | new section, correct 6.1.1 | |
| tests | test/protocols/lora_mesh | see below | 350 |

About 320 lines of library code and 350 of tests.

### Tests to write

| Test | Setup | Expect |
|---|---|---|
| `ColdStart_AdjacentAddresses_Today` | addresses 0x0002 and 0x0003, started in the same tick, today's code | Shows the defect: two NETWORK_MANAGER. This is the test that should fail first. |
| `ColdStart_LateNode_Today` | second node started 60 s after the first, SF7 defaults | two networks today |
| `DiscoveryJitter_DiffersBetweenBoots` | step 1 | two calls after two starts give different values |
| `Hail_TwoNodes_LowerAddressCreates` | step 2, same tick | one manager, the lower address, at the hail phase duration |
| `Hail_SamePositions_RepairedByLonelyRule` | force equal positions | two managers first, one after the lonely listen time |
| `Hail_OneLostFrame_StillOneManager` | drop one hail | one manager |
| `Hail_ManagerAnswers_NewNodeDefers` | manager awake, new node hails | new node never creates |
| `Lonely_YieldsToPopulated_NeverReverse` | lonely manager hears a beacon with node count 3 | it joins. The populated manager does nothing. |
| `Hail_OldFirmwareNodeInDiscovery_Joins` | one node with the flag off | one network |

### What must be measured on hardware first

1. Reproduce today's defect: two boards with neighbouring addresses on one switch. Two networks expected.
2. Reproduce the late node: second board 60 s later at SF7. Two networks expected.
3. `esp_random()` with WiFi and Bluetooth off: do two boards powered together draw different values, and
   does one board draw different values on two boots.
4. Spread of the boot time between boards on one switch. It decides whether the aligned case is realistic.
5. Time from `CreateNetwork` to the beacon being processed by a neighbour. The model uses 107, 235 and
   1369 ms plus latency.
6. Whether one of two overlapping hails is still received (capture effect). The model assumes it is lost.
7. Turnaround between transmit and receive on the SX1262 and SX1276 boards. It sets the guard inside a
   position.
8. Current of a board that listens continuously for the lonely window, with the ESP32 in its lowest state
   that still receives.

---

## Part 5. Limits of the model

- Today's race: every node hears every beacon, time in ms, no 100 ms poll, no task latency. Collisions of
  two first beacons are not modelled. They do not matter for the outcome, since both senders are managers
  already.
- The jitter mirror follows libstdc++ as I remember it. The native test build may use another standard
  library and give other values.
- The superframe of one node comes from the float mirror of the election study, with its assumption that
  each `float` operation is evaluated in binary32.
- The hail model is aligned and synchronous. Unaligned starts, the answer of a manager (rule 4), the restart
  of a deferred node (rule 6) and old firmware are not in it.
- The hail model and the lonely rule are proven separately. The lonely rule is an order on keys and a
  listening window. The act of giving a network up and joining is today's join and is not modelled again.
- The probabilities are estimates from a script, with independent uniform draws and an independent loss rate.
- The key and the order of the lonely manager rule are those of the merge study (`Merge.Key`), imported.
- The `fixed_` and design theorems are about Lean definitions. They say the rules are sufficient in the
  model. They do not replace tests of an implementation.

## Part 6. Where I am unsure

1. Whether a discovering node really reacts to nothing but a beacon. If a routing frame or a data frame can
   start a join, the late node figures of 1.5 are too pessimistic. The test `ColdStart_LateNode_Today`
   settles it.
2. The exact jitter values on the ESP32 toolchain (see limits). The defect "function of the address only"
   does not depend on it.
3. How bad the aligned case is in practice. If boards on one switch boot more than one hail time apart, the
   failure rate of the hail phase is lower than the table in 3.3.
4. The join phase at SF12: how many subslots a discovery slot has there, and so how long ten nodes really
   need. I did not compute it.
5. Whether a manager can send an answer to a hail promptly. Today a queued NM_CLAIM leaves in the manager's
   next discovery slot, which can be a superframe away. Rule 4 needs a direct send path, and the lonely
   listen window is what makes the design safe if that answer is late.
6. The repeat policy of the lonely window and its energy cost over days. Left open on purpose, to be decided
   together with the merge study.
