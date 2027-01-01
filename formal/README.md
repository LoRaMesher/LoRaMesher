# Formal model of LoRaMesher (Lean 4)

A model of the LoRaMesher firmware written in [Lean 4](https://lean-lang.org), one folder per
component. Each definition mirrors a C++ function and names it (file and lines at the audited
commit, `6f8ef0a`). Integer widths, wraparound, casts and comparisons are kept exactly as in
the C++, because that is where most defects hide. Each property of a component is a theorem
checked by the Lean kernel.

## Coverage

<!-- coverage:begin (written by tools/coverage.py, do not edit by hand) -->
**Model coverage: 27% of functions mirrored (276 of 1040), 1618 theorems**

| Measure | Value |
|---|---|
| Non-trivial C++ functions that have a Lean mirror | 276 of 1040 (27 %) |
| Mirrored functions with at least one theorem about their mirror | 234 of 276 (85 % of the mirrored, 22 % of all) |
| Protocol questions of the checklist (14) | 8 any size, 4 bounded, 1 examples, 1 not modelled |
| Theorems in the model | 1618 in 131 files |

These numbers count functions that have a model. They do not say that the model is
faithful, and a theorem is a statement about the model. The mirrors were written against
an earlier firmware. What the model does not have, and the details per component and per
file: [COVERAGE.md](COVERAGE.md).
<!-- coverage:end -->

## Components

Seven folders mirror the firmware as it was on 22 December 2026 (commit `6f8ef0a`). The
firmware has changed since. [COVERAGE.md](COVERAGE.md) says, per area, what the model has and
what it does not have. It does not have today's routing frame (sequence, refresh entries),
the wire version 2 beacon bytes, the position groups of the sync beacon, the partition heal
order, the duty hold, the open superframe or the listening after missed sync beacons.

| Folder | Component | C++ mirrored |
|---|---|---|
| `LoRaMesher/Routing` | distance-vector routing, link quality, table slicing | `distance_vector_routing_table.cpp`, `network_node_route.cpp` |
| `LoRaMesher/Slots` | slot table, join admission, subslots | `slot_scheduler.cpp`, `subslot_scheduler.cpp`, parts of `network_service.cpp` |
| `LoRaMesher/Timing` | superframe clock, synchronisation, guard time, time on air | `superframe_service.cpp`, `superframe.cpp`, `lora_airtime.hpp` |
| `LoRaMesher/Reliab` | reliable delivery, duplicate cache, queues, forwarding | `reliable_messaging.cpp`, `delivery_windows.cpp`, `message_cache.hpp` |
| `LoRaMesher/Codec` | wire formats and parsers | `types/messages/**`, `byte_operations.h` |
| `LoRaMesher/Fsm` | state machine, join, network manager election | `lora_mesh_protocol.cpp`, parts of `network_service.cpp` |
| `LoRaMesher/Persist` | snapshots, warm restart, deep sleep resume, addresses, configuration | `types/storage/**`, `address_generator.cpp` |

Two folders look at the model as a whole.

| Folder | Content | Builds on |
|---|---|---|
| `LoRaMesher/Liveness` | stuck states and loops: exits of the state machine under local timers, join cycles that never end, timers of the task loop, loops with a bound that depends on the input | `Fsm`, `Timing` |
| `LoRaMesher/Compose` | the first theorem that puts two components together: join admission, the join handshake and the slot tables | `Fsm`, `Slots`, `Timing` |

Six folders are design studies built on top of them.

| Folder | Study | Builds on |
|---|---|---|
| `LoRaMesher/Election` | the network manager election in a multi-hop network, and a succession design | `Fsm`, `Timing` |
| `LoRaMesher/SlotOpt` | simple optimisations of the slot table: order of the data band, selective listening, direct lookup | `Slots`, `Timing` |
| `LoRaMesher/Sleep` | the time a node spends awake, and ways to sleep more | `Slots`, `SlotOpt`, `Election`, `Timing` |
| `LoRaMesher/Config` | cost model of the configuration settings: throughput, delay, sleep, duty cycle | `Election`, and the slot plan of pull request #161 |
| `LoRaMesher/Formation` | the cold start: how a network forms today, where two networks appear, and a "hail and defer" design | `Fsm`, `Election`, `Merge` |
| `LoRaMesher/Merge` | two networks that meet: what the firmware does with foreign frames today, when one network hears the other, which network survives, a handshake and a timed switch | `Basic`, `Slots`, `Election` |

One folder is a hand model of the mode with a network key.

| Folder | Content | Builds on |
|---|---|---|
| `LoRaMesher/Security` | frame protection: tag input, seal and open, keystream separation, network time, the time gate of a slot, the join challenge, the timing proof and its bound, the composition of one manager with its members. AES and CMAC are abstract functions. It has no `-- mirrors:` line and was written against the wire version 1 beacon | `Codec`, `Config`, `Slots` |

`LoRaSpec/Airtime.lean` is the exact Semtech time on air formula that the timing model
compares the firmware against.

## Reading a result

- `defect_<name>`: a theorem that shows, on a concrete input, that the modelled firmware
  breaks a property. It is the formal statement of a bug report.
- `fixed_<name>`: the property that must hold once the firmware is fixed, proven for a
  corrected variant of the same function. It is the test the fix has to pass.
- `fragile_<name>`: an input that breaks a property but that no caller produces today.
- `gain_<name>`: a proven gain of a proposed improvement.
- `safe_<name>`, `risk_<name>`, `cost_<name>`: in the design studies, what a proposed change
  keeps, what it can break and what it costs.
- every other theorem is a property proven for the model.

Say "proved on the model" when you quote a result. No theorem here says that the firmware is
verified, correct or secure.

A line `-- mirrors: src/<file>::<Class>::<Function>` above a definition names the C++ function
the definition mirrors. [tools/coverage.py](tools/coverage.py) reads these lines.

The reports in `reports/` list, per component, what was modelled, what is proven, the
defects with their call paths, the candidates that were refuted, and the limits.

## Status

A theorem here is about the model. A defect counts only once a failing test on the real code
reproduces it. The model cannot show that the firmware has no defects.

### Findings checked on the C++

Issues and pull requests are those of the repository `LoRaMesher/LoRaMesher`.

| Finding | Component | Status on the C++ | Issue | Pull request |
|---|---|---|---|---|
| Sync beacon with slot duration 0 divides by zero | Timing/Fsm | confirmed, fixed | #162 | #164 |
| A neighbour's reception quality is relayed | Routing | confirmed, fixed | #163 | #165 |
| Election priority ties never resolve | Fsm | confirmed, fixed | #166 | #168 |
| NETWORK_MANAGER role can lose to AUTO | Fsm | confirmed, fixed | #167 | #168 |
| Subslot count ignores the TX window | Slots | confirmed, fixed. The first fix exposed that senders of one slot must share the layout | #169 | #170 |
| Join frames not bound to the manager | Fsm | confirmed, fixed. A REJECTED from a foreign manager was found on the code only | #171 | #172 |
| Manager admits one node more than the control band holds | Slots | confirmed, fixed | #174 | #176 |
| Join admission counts a joiner twice | Fsm | confirmed, fixed. The slot model called it harmless, which was wrong | #175 | #176 |
| Tick counter wrap breaks schedule, sync and join | Timing | confirmed, fixed. The model missed one comparison site and the join timeout | #177 | #178 |
| Broadcast above max_packet_size blocks the queue | Codec/Reliab | confirmed, fixed. Wider than the modelled 256-byte case | #179 | #180 |
| Ghost route kept alive by neighbours | Routing | confirmed, fixed. The model's suggested fix was not enough on real cleanup timing | #181 | #183 |
| Routing loop towards a node that left | Routing | confirmed, fixed by expiry. Adopting the longer path at once inflated the network depth at join time | #182 | #183 |
| Group acknowledged without delivery | Reliab | confirmed by failing tests, no fix yet, needs a design decision | #186 | none |

Each component report has a section "Verification against the firmware" that says what the check
confirmed and where the model or the report was inaccurate.

### Model findings not yet checked on the C++

No failing test on the real code exists for the items below. Each one is a statement about
the model until such a test exists.

- Routing ([report](reports/lm-routing-report.md)): a neighbour that times out leaves the
  routes through it active, with no cascade (D4). Eviction at capacity picks the wrong node
  after the tick wrap, and it can evict the source of the message being processed (D5). With
  a slice capacity of 1, priority routes are never broadcast (D6).
- Reliability ([report](reports/lm-reliab-report.md)): a packet destroyed when the requeue
  races with a send (D3). A new message dropped as a duplicate after a gap or a sender
  restart (D4). A new best-effort packet dropped as a duplicate (D5). Double delivery (D6).
  A timeout above 2^31 ms that expires at once (D7).
- Codec ([report](reports/lm-codec-report.md)): the group parser accepts a frame whose
  destination is no group address (defect 3). The fragile assumptions and the mismatches
  with PROTOCOL_SPEC.md.
- Slots ([report](reports/lm-slots-report.md)): `Validate()` accepts slot configurations
  whose network does not fit in the superframe (3.3). Exclusion rests on every node holding
  the same three beacon values (3.4).
- State machine ([report](reports/lm-fsm-report.md)): a NODE_ONLY node creates a network
  after a role change (3.4). The transitions of the code and of section 2 of the
  specification disagree (3.6).
- Persistence ([report](reports/lm-persist-report.md)): all five items. A frame with a
  non-unicast source keeps a member out of deep sleep (D1). The documented deep sleep
  capacity does not hold with a real slot table (D2). A refused blob stays in RTC memory
  (D3). `Validate()` skips five fields (D4). The warm restart codec accepts group addresses
  (D5).
- Timing ([report](reports/lm-timing-report.md)): the slot is sized for 30 ms of start
  latency where the code budgets 100 ms (F1). The resync threshold is larger than the margin
  after a frame (F2). The air time table of PROTOCOL_SPEC 9.3 is too low by about a factor
  2 (S1).
- Election ([report](reports/lm-election-report.md)): the three multi-hop scenarios that end
  with two managers. Two claimants that do not hear each other, a one-way link, and a listen
  window that ends before the relay has rejoined.
- The candidate lists at the end of the [slot optimisation](reports/lm-slotopt-report.md)
  (section 7), [sleep](reports/lm-sleep-report.md) (section 6) and
  [configuration](reports/lm-config-report.md) (section 8) reports.

The candidates below come from the three newest reports. Each one is being checked on the
C++ now, and no result is stated here.

| Candidate | Report | What the model or the reading says | Status |
|---|---|---|---|
| F1 | [formation](reports/lm-formation-report.md), 1.3 and 1.4 | The discovery jitter is a fixed function of the node address. Two nodes with close addresses that power up together both create a network, and they do so at every power-up | being checked |
| F2 | [formation](reports/lm-formation-report.md), 1.5 | The discovery window (30 to 35 s) is shorter than the beacon period of the smallest network. A node that starts later can miss every beacon and create a second network | being checked |
| F3 | [formation](reports/lm-formation-report.md), 1.4 | Two managers created this way have different network ids, each ignores the beacon of the other, and they stay two networks | being checked |
| D1 | [merge](reports/lm-merge-report.md), 3.2 | A ROUTE_TABLE frame of another network enters the routing table and changes the slot schedule | being checked |
| D2 | [merge](reports/lm-merge-report.md), 3.2 | An NM_CLAIM of another network makes a manager give up its network | being checked |
| N1 | [coverage and liveness](reports/lm-coverage-liveness-report.md), section 5 | A slot transition served late transmits in a slot of another node | being checked |
| N2 | same | A node that is never admitted goes round DISCOVERY, JOINING and FAULT_RECOVERY for ever | being checked |
| N3 | same | The discovery window is 30 s whatever the superframe of the network in range | being checked |
| N4 | same | The state timers do not run while notifications keep the task loop busy | being checked |
| N5 | same | One lost `RADIO_EVENT` notification delays every later frame until `Stop` | being checked |
| N6 | same | The manager stores the requested slot count where it granted fewer | being checked |
| N7 | same | A resumed manager can hand out a control slot index outside the band | being checked |
| N8 | same | The route update callback runs under `table_mutex_`, in two paths also under `network_mutex_` | being checked |
| N9 | same | Five smaller items: an interrupt during `Sleep()`, tasks deleted while they may own a mutex, callbacks replaced with no lock, the table of sequence streams that never frees an entry, a skipped `CONFIG_CHANGED` notification | being checked |

The labels F1 to F3 are given here. The formation report lists these items in its short form
(points 2 and 3) and in its section 1.7 without a label.

### Design studies

These are studies on the model. Nothing in them was measured on hardware.

- [Election](reports/lm-election-report.md): how the election works today, where it fails
  in a multi-hop network, and a ranked succession design with its proofs.
- [Slot optimisations](reports/lm-slotopt-report.md): three simple changes to the slot table.
  The valley order of the data band was replaced by the interleaved order after the
  robustness check.
- [Sleep](reports/lm-sleep-report.md): where the receive time goes and which changes let
  the radio sleep more.
- [Configuration](reports/lm-config-report.md): which settings to choose for a given
  application, with recipes.
- [Wire versioning](reports/lm-wire-versioning-proposal.md): a proposal for a version field
  in the sync beacon and the cost of a bigger beacon. The tables come from
  [beacon_cost.py](reports/beacon_cost.py).

- [Formation](reports/lm-formation-report.md): how a network forms from a cold start today,
  the ways it ends with two networks, and a "hail and defer" design with its proofs.
- [Merge](reports/lm-merge-report.md): how two networks could find each other and become one.
  Detection cost, decision rule, five proposals, and what is proven about each.
- [Coverage and liveness](reports/lm-coverage-liveness-report.md): which C++ functions have a
  mirror, which protocol questions have an answer, stuck states and loops in the model, and a
  reading of the task, lock and queue structure of the C++ (a reading, no proof).

The numbers of the election, slot optimisation, sleep and configuration studies for SF9 to
SF12 change with pull request #161 (512-slot cap, 21-byte beacon).

### Literature surveys and readings

These documents have no Lean model. They are background for the design studies.

- [How mesh and TDMA networks find each other and merge](reports/lm-merge-literature.md).
- [Automatic roles and energy-aware routing](reports/lm-energy-roles-literature.md).
- [Multi-rate slots and bulk transfer](reports/lm-multirate-literature.md).
- [Impact of more than one radio configuration](reports/lm-multirate-impact.md): a reading of
  the C++ that lists every place that assumes one radio configuration for the whole network,
  and what it costs to lift each assumption.

## How to raise coverage

1. Add a definition that mirrors a C++ function, in the folder of its component. Keep the
   integer widths, the casts and the order of operations of the C++. Above it (above its doc
   comment) write `-- mirrors: src/<file>::<Class>::<Function>`. For an overload add `#2`,
   `#3` after the name. When the definition covers only a part of the function, say so in
   parentheses after the tag, for example `(partial)`.
2. Prove a property of it, as a theorem whose statement names the definition.
3. Run `python formal/tools/coverage.py` and commit `COVERAGE.md`, `coverage.json` and this
   file with your change.

[COVERAGE.md](COVERAGE.md) lists the largest functions that have no mirror yet. When a C++
function is renamed or removed, the script fails and names the tag to fix. When an answer of
the protocol checklist changes, edit [tools/properties.json](tools/properties.json).

## Build

Lean 4.36 (installed by [elan](https://github.com/leanprover/elan) from `lean-toolchain`),
core library only.

```
cd formal
lake build LoRaMesher
```

`python formal/tools/coverage.py --check` (Python 3, no package needed) tells whether
`COVERAGE.md`, `coverage.json` and the coverage block of this file are up to date and whether
every mirror tag still names a C++ function. The workflow `.github/workflows/formal.yml` runs
both when `formal/` or `src/` changes.

The build prints no warning. No `sorry`, no `native_decide`, no added axiom: each component
has an `Audit.lean` that fails the build or prints the axioms when a declaration depends on
anything other than `propext`, `Classical.choice` and `Quot.sound`. A `sorry` does not stop
`lake build`: it prints a warning, and the workflow fails on any warning. A proof that does
not check stops the build. A full build of the 268 modules takes 9 to 14 minutes on a laptop
without the `Security` folder, and took 19 minutes with it on a laptop that ran a C++ test
tier at the same time. The slow parts are `LoRaMesher/Timing/Airtime.lean` (the kernel checks
18,432 radio settings) and the grid checks of `LoRaMesher/Config`.

## Limits

A proof here is a statement about the model. The model was written by reading the C++, so a
property of the firmware follows only as far as the model is faithful. The check on the C++
found several places where the model or a report was inaccurate, and the reports now list
them. The model has no concurrency (tasks, mutexes), no radio physics beyond time on air, and
floats only in the time on air check and in the superframe sizing. Network-level theorems
cover small networks. The reports say, for each component, what was left out.

The coverage figures count C++ functions that have a model. They do not say that a model is
faithful to its function.
