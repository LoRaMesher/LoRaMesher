# Model coverage

Written by `tools/coverage.py`. Do not edit by hand: run the script.

**Model coverage: 27% of functions mirrored (276 of 1040), 1618 theorems**

## What the numbers mean

- The first number is the share of non-trivial C++ functions for which the Lean model has
  a definition that mirrors them. A definition says which function it mirrors with a line
  `-- mirrors: src/<file>::<Class>::<Function>`.
- The second number is the share of those functions whose mirror is named in the statement
  of at least one theorem.
- The third is a checklist of protocol questions with the strength of the answer the model
  gives today.

What they do not mean. A mirror was written by a person or a tool that read the C++. Nothing
checks that the mirror and the function behave the same, and a mirror often covers only the
decision logic of a function (no locks, no task waits, no logging, no callbacks). A theorem is
a statement about the model. So these numbers measure how much of the firmware has a model.
They do not measure how correct the firmware is, and a high number is no proof that the
firmware has no defects.

## Which firmware the model describes

Read this section before any number below.

- The mirrors (every definition with a `-- mirrors:` line) were written against the firmware
  of 22 December 2026, commit `6f8ef0a`. The firmware has moved since. The script checks that
  every tag still names a function that exists. It does not check that the function still
  does what the mirror says.
- The folder `LoRaMesher/Security` is a hand model of the design of the mode with a network
  key. It has no `-- mirrors:` line, so the component "Security" counts 0 mirrored functions.
  It was written against the wire version 1 beacon of 33 bytes.
- Every result is **proved on the model**. No theorem says that the firmware is verified,
  correct or secure. A result reaches the firmware only as far as the model matches the code,
  and nothing checks that match by machine.

### Per area: what the model has and what it does not

"Lines changed" counts the lines added and removed, between `6f8ef0a` and the 3.0.0 wire
format branch of 26 December 2026, in the C++ files that have at least one mirror.

| Area | Proved on the model | Not in the model | Lines changed in the mirrored files |
|---|---|---|---|
| Routing | Distance vector update, link quality, table slicing, route timeout of the earlier routing frame | Today's routing frame: the sequence of a destination, the refresh entries of 4 bytes, the feasibility rule that uses the sequence | +1201 -520 in 2 of 3 files |
| Wire formats | Round trips and parsers of the wire version 1 frames, sync beacon fields of 14 bytes | The wire version 2 beacon bytes (`superframe_counter`, `manager_priority`, `nm_term`), the routing entry of 11 bytes, the refusal of another wire version | +1092 -267 in 17 of 27 files |
| Slots and superframe | Slot table, one transmitter per slot, join admission, subslots, guard time, time on air | The position groups of the sync beacon, the open superframe of a manager without members, the listening of a member after missed sync beacons, the listen windows inside a slot | +563 -274 in 6 of 7 files |
| Protocol core (state machine, join, election) | Exits of the state machine, direct join, election timers of the earlier firmware, two networks that meet (study) | The partition heal order (two halves of one network fall back to one manager), the manager term in the beacon, the duty hold (a node that waits for duty cycle budget), the sponsored join under loss, the turns of the timing renewal requests | +3733 -505 in 2 of 2 files |
| Reliability and queues | Delivery windows, retry, duplicate cache, forwarding decision | The message pool, the transmit path driven by interrupts | +294 -95 in 5 of 6 files |
| Persistence, power, address | Snapshot codec, warm restart, deep sleep resume, address generator | The security record of a node with a key (boot number, term) | +115 -23 in 2 of 6 files |
| Configuration | Validation of slot settings, cost study of the settings | The network presets, the settings of the mode with a network key, the task watchdog settings, the listen window switch | +506 -218 in 2 of 2 files |
| Security (frames with a network key) | See the next table | AES and CMAC themselves, unforgeability, secrecy, every probability, the wire version 2 beacon of 36 bytes, two or more managers in one execution | new since `6f8ef0a`, no mirror |
| Tasks, radio driver, operating system layer | Nothing. Out of scope | All of it. The model has no tasks, no locks and no interrupts | not counted |

### Security: what each part of the model stands for

None of these is a mirror. "Hand model" means a person wrote the Lean definition from the
design text and the C++, with abstract functions in place of AES and CMAC.

| C++ | Lean | Kind | Proved on the model | Not covered |
|---|---|---|---|---|
| `security/frame_tag.cpp`: `FrameTagger::Seal`, `Crypt`, `Verify`, `KeystreamSeed`, `ClassifyFrame` | `Security/Seal.lean`, `Security/Keystream.lean` | Hand model | Seal then open gives the frame back. An accepted frame is the exact sealing of something. Keystreams of two frames differ under the named "no collision" hypotheses | Strength of the primitives. A frame with new tag bytes. No test vector was run against the model |
| `security/kdf.cpp`: `DeriveKey` | `Seal.labelTag`, `labelSeed`, `labelEnc` | Constants | The three labels differ | Independence or secrecy of the keys |
| `security/security_engine.cpp`: `SecurityEngine::OpenBeacon` | `Seal.openBeacon`, `Rules.lean` | Hand model, wire version 1, 33 bytes | A wrong network id, manager or network time in the decrypted bytes is refused. The tag has 8 bytes | The 36 byte beacon of wire version 2, the check cap, the configuration hash |
| `security/security_engine.cpp`: `SecurityEngine::OpenFinalJoinResponse` | `Seal.openFinal`, `Compose.jstep` | Hand model | Accepted at most once per challenge, bound to its challenge and slot | The timing proof inside it, the counters |
| `security/timing_proof.hpp` | `Rules.provenSlotStart`, `answerDelay` | Hand model on unbounded integers | The proven slot start is never late. An answer delayed in the air cannot move the joiner | 32 bit ticks and their wrap |
| `security/timing_bound.hpp`: `TimingInBudget`, `TimingBooked` | `Rules.inBudget`, `booked` | Hand model | The bound of guard time plus two times the drift | The `spent` flag, renewal |
| `security/join_challenge.cpp`: `SponsorTable` | `Rules.remember`, `find`, `admits` | Hand model | An entry survives any `cap - 1` requests of other joiners | Which expired entry is dropped differs from the C++ |
| `network_service.cpp`: `PauseNetwork`, `IsJoinHeldOff` | `Rules.pauseNet`, `heldOff` | Hand model, bounded | Four dead networks cannot hold a joiner for five rounds | Rounds of unequal length |
| `security/tag_context.hpp`: `MakeNetTime` and the term and superframe fields | `Rules.mkTime`, `termOf`, `sfOf` | Arithmetic | Field split, order, no wrap inside a term | |
| `security/security_engine.cpp`: `ForwardMarkOf`, marks of `SealBeacon` | `Rules.forward` | Hand model | One mark per owner forwards a beacon once | With two marks and three managers a beacon is forwarded twice (counterexample on the model) |
| `security/time_gate.cpp` with manager and member | `Security/Compose.lean`, `SlotClock.lean`, `NetTime.lean` | Composition of the models above | One manager and any number of members: no stamp sealed twice, no frame accepted twice, no network time followed twice since the last cold boot | Two or more managers. Needs the hypotheses "durable flash write" and "no forged beacon" |

The "no collision" hypotheses are stated per pair of frames. The figures 2^-32 and 2^-64 that
the design text gives for them are not Lean results.

## The three numbers

| Measure | Value |
|---|---|
| Function bodies found in scope | 1883 |
| Trivial, not counted | 843 |
| Non-trivial functions | 1040 |
| 1. With a Lean mirror | 276 of 1040 (27 %) |
| of which the tag itself says the mirror is partial or indirect | 29 |
| 2. Mirrored and with at least one theorem | 234 of 276 mirrored (85 %), which is 22 % of all non-trivial functions |
| 3. Protocol questions | 8 any size, 4 bounded, 1 examples, 1 not modelled |

Also: 366 mirror tags on 296 Lean definitions, 1618 theorems and 1373 definitions in 131 Lean files.
10 trivial functions also have a mirror. They are in no count above.

A tag can end with a note in parentheses, for example `(partial)`, `(reduced)`,
`(called function)` or `(field layout)`. The note says that the definition mirrors only a
part of the function, a reduced form of it, or the function it calls. Such a function still
counts as mirrored, and the row above says how many have no other mirror.

## Scope and rule

Scope: the `.cpp`, `.hpp` and `.h` files under `src/protocols/`, `src/types/`, and the files
`src/loramesher.cpp`, `src/utils/byte_operations.h`, `src/utils/address_generator.*`,
`src/utils/lora_airtime.hpp`, `src/utils/time_utils.hpp`. The hardware drivers, the operating
system layer, the mocks and the logging are out of scope.

A function is trivial, and is not counted, when it is a constructor, a destructor, an
operator, a test hook (name ends with `ForTest` or starts with `Test`), a text helper (name
ends with `String`, starts with `Log`, or is `Print`, `message` or `name`), a plain body (at
most one statement, no branch, no arithmetic, comparison, logic or bit operator), or a guarded
accessor (name starts with Get, Set, Is or Has, at most three statements, at most one branch,
no operator). Every other function is non-trivial. A function whose body is commented out is
trivial by this rule. The functions are found with regular expressions and brace matching, with no
C++ parser: lambdas belong to the function around them, bodies made by macros are not seen,
and overloads are told apart by their order in the file.

## Per component

| Component (C++ side) | Non-trivial functions | Mirrored | Share | With a theorem | Trivial, skipped |
|---|---|---|---|---|---|
| Protocol core | 287 | 56 | 20 % | 52 | 125 |
| Routing | 102 | 31 | 30 % | 14 | 36 |
| Slots and superframe | 97 | 33 | 34 % | 26 | 42 |
| Reliability and queues | 89 | 26 | 29 % | 23 | 19 |
| Wire formats | 165 | 85 | 52 % | 80 | 199 |
| Persistence, power, address | 55 | 35 | 64 % | 30 | 28 |
| Configuration | 42 | 4 | 10 % | 3 | 160 |
| Security (frames with a network key) | 143 | 0 | 0 % | 0 | 123 |
| Time and air time helpers | 8 | 4 | 50 % | 4 | 0 |
| Other protocol code and public API | 52 | 2 | 4 % | 2 | 111 |
| **Total** | 1040 | 276 | 27 % | 234 | 843 |

## Protocol questions

Status: **any size** (proven for every input or every network size, under the hypotheses of
the theorem), **bounded** (proven for a small or fixed instance), **examples** (checked on
concrete inputs only), **not modelled**. The list and its sources are in
`tools/properties.json`, the reasons are in section 2 of
[reports/lm-coverage-liveness-report.md](reports/lm-coverage-liveness-report.md).

| Status | Questions |
|---|---|
| any size | 8 |
| bounded | 4 |
| examples | 1 |
| not modelled | 1 |

| # | Question | Status | Note |
|---|---|---|---|
| 1 | No two transmitters in one control or data slot | any size | Under the hypothesis that every node holds the beacon values of the superframe and control indices are distinct. Sync beacon slots are shared on purpose. |
| 2 | Every joined node gets slots | any size | For the fixed admission. The audited admission had a defect (#174, fixed in #176). Room in the superframe is a hypothesis. |
| 3 | A join always terminates | bounded | Direct join without loss ends in 2 frames. Two counter-examples show a join that never ends. No model of the sponsored join or of loss. |
| 4 | The state machine has no state without an exit | any size | For the model of one node with local timers. NODE_ONLY in DISCOVERY has no local exit by design. |
| 5 | Every timer that is started is stopped or fires | not modelled | Timers are events in the state machine model. One model of the task loop shows a condition under which they never run. |
| 6 | Routing converges after a change | bounded | Fixed small topologies only. No bound on convergence time. |
| 7 | No routing loop that persists | bounded | Fixed small topologies, with a confirmed defect (#182, fixed by expiry in #183). Loop freedom for any topology is not proven. |
| 8 | A reliable message is delivered or reported failed in bounded time | any size | For one sender entry. End to end over several hops is not modelled. |
| 9 | Every queue is bounded and drains | any size | For the bound. The drain had a defect (#179, fixed in #180). Task notification queues are not modelled. |
| 10 | Clock offset between neighbours stays below the guard time | any size | As an implication: the bound on the offset itself is an assumption. No theorem sums the error over several hops. |
| 11 | A node that loses the manager ends in a working network | bounded | Any size for one node alone, proven for two nodes in range, examples with two managers in multi-hop cases. |
| 12 | Parsers reject every malformed frame | any size | Per message type. Three deserialisers and the slot allocation message have no mirror. |
| 13 | No integer overflow or wrap changes a decision | examples | Per mirrored function, where a property about it is proven. No global statement. Functions with no mirror are unchecked. |
| 14 | Persistence round trip | any size | For the codecs. The copy between the live services and the blob has no mirror. |

## Per Lean folder

"Functions mirrored" counts the non-trivial C++ functions that a definition of the folder
mirrors. A function mirrored from two folders counts in both. A design study mirrors few
functions or none: it models a proposed change.

| Folder | Files | Definitions | Theorems | Tagged definitions | Functions mirrored |
|---|---|---|---|---|---|
| Codec | 9 | 144 | 166 | 74 | 83 |
| Compose | 2 | 6 | 15 | 0 | 0 |
| Config | 10 | 112 | 78 | 5 | 6 |
| Election | 6 | 82 | 64 | 3 | 3 |
| Formation | 6 | 43 | 64 | 1 | 1 |
| Fsm | 7 | 85 | 101 | 28 | 24 |
| Liveness | 5 | 25 | 62 | 1 | 1 |
| Merge | 7 | 68 | 112 | 6 | 6 |
| Persist | 12 | 144 | 117 | 53 | 49 |
| Reliab | 9 | 78 | 106 | 31 | 39 |
| Routing | 11 | 84 | 98 | 42 | 37 |
| Security | 14 | 216 | 237 | 0 | 0 |
| Sleep | 5 | 84 | 53 | 0 | 0 |
| SlotOpt | 8 | 59 | 149 | 0 | 0 |
| Slots | 10 | 74 | 95 | 22 | 15 |
| Timing | 10 | 69 | 101 | 30 | 36 |
| **Total** | 131 | 1373 | 1618 | 296 |  |

## The largest functions with no mirror

The next step to raise the first number. Sizes are lines of the whole definition, rounded
to tens.

| Function | Lines | Component |
|---|---|---|
| `src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::ProcessSlotMessages` | about 220 | Protocol core |
| `src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::ApplyAdvertisedEntry` | about 140 | Routing |
| `src/security/security_engine.cpp::SecurityEngine::OpenFinalJoinResponse` | about 140 | Security (frames with a network key) |
| `src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::Configure` | about 130 | Protocol core |
| `src/security/security_engine.cpp::SecurityEngine::OnBeacon` | about 130 | Security (frames with a network key) |
| `src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::FillNextBroadcastFrame` | about 110 | Routing |
| `src/protocols/lora_mesh/services/slot_plan.cpp::ComputeSlotPlan` | about 110 | Protocol core |
| `src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::Init` | about 110 | Protocol core |
| `src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::SleepThroughSleepRun` | about 110 | Protocol core |
| `src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::Start` | about 110 | Protocol core |
| `src/security/security_engine.cpp::SecurityEngine::Open` | about 110 | Security (frames with a network key) |
| `src/security/security_engine.cpp::SecurityEngine::Seal` | about 110 | Security (frames with a network key) |
| `src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ForwardJoinResponseToSponsoredNode` | about 100 | Protocol core |
| `src/protocols/lora_mesh/services/superframe_service.cpp::SuperframeService::UpdateTaskFunction` | about 100 | Slots and superframe |
| `src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::ArmListenWindow` | about 90 | Protocol core |
| `src/types/configurations/network_preset.cpp::NetworkPresetConfig::Validate` | about 90 | Configuration |
| `src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::FillSliceLocked` | about 80 | Routing |
| `src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ApplyResumeSnapshot` | about 80 | Protocol core |
| `src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ForwardJoinResponse` | about 80 | Protocol core |
| `src/protocols/lora_mesh/services/network_service.cpp::NetworkService::SendJoinRequest` | about 80 | Protocol core |
| `src/protocols/lora_mesh/services/reliable_messaging.cpp::ReliableMessaging::SendGroupReliable` | about 80 | Reliability and queues |
| `src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::DispatchReceivedMessage` | about 80 | Protocol core |
| `src/security/security_engine.cpp::SecurityEngine::Restore` | about 80 | Security (frames with a network key) |
| `src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ForwardJoinRequest` | about 70 | Protocol core |
| `src/protocols/lora_mesh/services/network_service.cpp::NetworkService::MakeReliableMessagingHost` | about 70 | Protocol core |

## Per source file

| File | Non-trivial functions | Mirrored | Share | With a theorem | Trivial, skipped |
|---|---|---|---|---|---|
| `src/protocols/lora_mesh/services/network_service.cpp` | 150 | 45 | 30 % | 41 | 47 |
| `src/protocols/lora_mesh_protocol.cpp` | 97 | 11 | 11 % | 11 | 32 |
| `src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp` | 70 | 14 | 20 % | 8 | 12 |
| `src/security/security_engine.cpp` | 43 | 0 | 0 % | 0 | 6 |
| `src/protocols/lora_mesh/services/reliable_messaging.cpp` | 37 | 5 | 14 % | 5 | 8 |
| `src/protocols/lora_mesh/services/superframe_service.cpp` | 35 | 16 | 46 % | 11 | 7 |
| `src/types/storage/resume_snapshot_codec.cpp` | 26 | 17 | 65 % | 17 | 6 |
| `src/loramesher.cpp` | 25 | 2 | 8 % | 2 | 33 |
| `src/protocols/lora_mesh/services/slot_scheduler.cpp` | 23 | 6 | 26 % | 6 | 5 |
| `src/types/protocols/lora_mesh/network_node_route.cpp` | 21 | 12 | 57 % | 3 | 12 |
| `src/security/timing_bound.hpp` | 18 | 0 | 0 % | 0 | 1 |
| `src/protocols/lora_mesh/services/message_queue_service.cpp` | 15 | 2 | 13 % | 2 | 3 |
| `src/protocols/reliability/reliable_delivery.cpp` | 15 | 5 | 33 % | 4 | 1 |
| `src/types/protocols/lora_mesh/superframe.cpp` | 14 | 4 | 29 % | 3 | 2 |
| `src/utils/byte_operations.h` | 14 | 8 | 57 % | 8 | 6 |
| `src/types/configurations/network_preset.cpp` | 12 | 0 | 0 % | 0 | 2 |
| `src/types/configurations/protocol_configuration.hpp` | 12 | 3 | 25 % | 2 | 96 |
| `src/security/frame_tag.cpp` | 11 | 0 | 0 % | 0 | 3 |
| `src/types/messages/base_message.cpp` | 11 | 4 | 36 % | 4 | 13 |
| `src/protocols/lora_mesh/services/listen_window.hpp` | 10 | 0 | 0 % | 0 | 2 |
| `src/protocols/lora_mesh/services/message_cache.hpp` | 10 | 7 | 70 % | 6 | 4 |
| `src/protocols/lora_mesh/services/slot_plan.cpp` | 10 | 0 | 0 % | 0 | 0 |
| `src/types/messages/loramesher/data_message.cpp` | 10 | 5 | 50 % | 5 | 12 |
| `src/types/messages/message_type.hpp` | 10 | 1 | 10 % | 1 | 0 |
| `src/security/security_engine.hpp` | 9 | 0 | 0 % | 0 | 68 |
| `src/security/time_gate.cpp` | 9 | 0 | 0 % | 0 | 0 |
| `src/types/messages/loramesher/broadcast_message.cpp` | 9 | 5 | 56 % | 5 | 2 |
| `src/types/messages/loramesher/routing_table_message.cpp` | 9 | 6 | 67 % | 5 | 11 |
| `src/types/messages/loramesher/sync_beacon_message.cpp` | 9 | 7 | 78 % | 7 | 23 |
| `src/types/protocols/lora_mesh/slot_allocation.cpp` | 9 | 1 | 11 % | 0 | 5 |
| `src/types/error_codes/result.hpp` | 8 | 0 | 0 % | 0 | 12 |
| `src/types/messages/loramesher/group_message.cpp` | 8 | 4 | 50 % | 4 | 2 |
| `src/protocols/lora_mesh/services/sync_beacon_position.cpp` | 7 | 0 | 0 % | 0 | 0 |
| `src/protocols/protocol_manager.cpp` | 7 | 0 | 0 % | 0 | 1 |
| `src/security/aes_modes.cpp` | 7 | 0 | 0 % | 0 | 0 |
| `src/types/messages/loramesher/sync_beacon_header.cpp` | 7 | 3 | 43 % | 3 | 3 |
| `src/types/protocols/lora_mesh/sliding_window_pdr.hpp` | 7 | 5 | 71 % | 3 | 1 |
| `src/types/radio/message_pool.hpp` | 7 | 0 | 0 % | 0 | 4 |
| `src/protocols/reliability/delivery_windows.cpp` | 6 | 4 | 67 % | 3 | 0 |
| `src/security/crypto_backend.hpp` | 6 | 0 | 0 % | 0 | 2 |
| `src/types/configurations/radio_configuration.cpp` | 6 | 1 | 17 % | 1 | 16 |
| `src/types/messages/loramesher/join_request_message.cpp` | 6 | 5 | 83 % | 5 | 8 |
| `src/types/messages/loramesher/join_response_message.cpp` | 6 | 5 | 83 % | 5 | 9 |
| `src/types/messages/loramesher/routing_table_entry.hpp` | 6 | 3 | 50 % | 3 | 1 |
| `src/types/power/sleep_clock_calibration.hpp` | 6 | 3 | 50 % | 2 | 4 |
| `src/utils/address_generator.cpp` | 6 | 6 | 100 % | 4 | 1 |
| `src/utils/lora_airtime.hpp` | 6 | 2 | 33 % | 2 | 0 |
| `src/protocols/lora_mesh/services/network_service.hpp` | 5 | 0 | 0 % | 0 | 34 |
| `src/protocols/lora_mesh/services/subslot_scheduler.cpp` | 5 | 1 | 20 % | 1 | 0 |
| `src/protocols/lora_mesh/services/sync_beacon_service.cpp` | 5 | 4 | 80 % | 4 | 1 |
| `src/protocols/lora_mesh/services/timing_renewal_schedule.hpp` | 5 | 0 | 0 % | 0 | 1 |
| `src/security/join_challenge.cpp` | 5 | 0 | 0 % | 0 | 0 |
| `src/security/security_store.cpp` | 5 | 0 | 0 % | 0 | 0 |
| `src/types/messages/loramesher/nm_claim_message.hpp` | 5 | 5 | 100 % | 5 | 7 |
| `src/types/messages/loramesher/sync_beacon_header.hpp` | 5 | 1 | 20 % | 0 | 20 |
| `src/types/storage/snapshot_codec.cpp` | 5 | 5 | 100 % | 5 | 0 |
| `src/security/join_challenge.hpp` | 4 | 0 | 0 % | 0 | 2 |
| `src/security/tag_context.hpp` | 4 | 0 | 0 % | 0 | 4 |
| `src/security/timing_proof.hpp` | 4 | 0 | 0 % | 0 | 0 |
| `src/types/messages/base_header.cpp` | 4 | 3 | 75 % | 3 | 2 |
| `src/types/messages/loramesher/nm_claim_header.hpp` | 4 | 2 | 50 % | 2 | 4 |
| `src/types/messages/wire_version.hpp` | 4 | 0 | 0 % | 0 | 0 |
| `src/types/radio/radio_event.hpp` | 4 | 0 | 0 % | 0 | 15 |
| `src/types/storage/rtc_state_store.cpp` | 4 | 2 | 50 % | 1 | 0 |
| `src/protocols/reliability/reliable_delivery.hpp` | 3 | 0 | 0 % | 0 | 3 |
| `src/protocols/reliability/rtt_estimator.hpp` | 3 | 3 | 100 % | 3 | 0 |
| `src/security/memory_security_store.hpp` | 3 | 0 | 0 % | 0 | 5 |
| `src/security/network_key.hpp` | 3 | 0 | 0 % | 0 | 3 |
| `src/types/configurations/loramesher_configuration.cpp` | 3 | 0 | 0 % | 0 | 7 |
| `src/types/configurations/slot_config.hpp` | 3 | 0 | 0 % | 0 | 1 |
| `src/types/messages/base_header.hpp` | 3 | 1 | 33 % | 1 | 5 |
| `src/types/messages/loramesher/ack_payload.hpp` | 3 | 2 | 67 % | 2 | 0 |
| `src/types/messages/loramesher/data_header.hpp` | 3 | 1 | 33 % | 0 | 3 |
| `src/types/messages/loramesher/group_message.hpp` | 3 | 0 | 0 % | 0 | 7 |
| `src/types/messages/loramesher/join_request_header.hpp` | 3 | 1 | 33 % | 0 | 4 |
| `src/types/messages/loramesher/join_response_header.cpp` | 3 | 2 | 67 % | 2 | 2 |
| `src/types/messages/loramesher/routing_table_header.cpp` | 3 | 2 | 67 % | 2 | 1 |
| `src/types/messages/loramesher/slot_allocation_message.cpp` | 3 | 0 | 0 % | 0 | 3 |
| `src/types/messages/loramesher/slot_request_message.cpp` | 3 | 3 | 100 % | 3 | 4 |
| `src/types/storage/memory_state_store.hpp` | 3 | 0 | 0 % | 0 | 3 |
| `src/types/storage/nvs_state_store.cpp` | 3 | 0 | 0 % | 0 | 1 |
| `src/protocols/lora_mesh/services/manager_rank.hpp` | 2 | 0 | 0 % | 0 | 0 |
| `src/protocols/lora_mesh/services/slot_scheduler.hpp` | 2 | 0 | 0 % | 0 | 2 |
| `src/protocols/lora_mesh/services/slot_tx_budget.hpp` | 2 | 1 | 50 % | 1 | 0 |
| `src/security/net_time.hpp` | 2 | 0 | 0 % | 0 | 0 |
| `src/security/nvs_security_store.cpp` | 2 | 0 | 0 % | 0 | 1 |
| `src/security/software_aes128.cpp` | 2 | 0 | 0 % | 0 | 2 |
| `src/security/time_gate.hpp` | 2 | 0 | 0 % | 0 | 16 |
| `src/types/configurations/pin_configuration.cpp` | 2 | 0 | 0 % | 0 | 6 |
| `src/types/messages/base_message.hpp` | 2 | 0 | 0 % | 0 | 16 |
| `src/types/messages/loramesher/data_header.cpp` | 2 | 2 | 100 % | 2 | 2 |
| `src/types/messages/loramesher/join_request_header.cpp` | 2 | 2 | 100 % | 2 | 4 |
| `src/types/messages/loramesher/join_response_header.hpp` | 2 | 1 | 50 % | 0 | 6 |
| `src/types/messages/loramesher/routing_table_header.hpp` | 2 | 1 | 50 % | 1 | 6 |
| `src/types/power/power_types.hpp` | 2 | 2 | 100 % | 1 | 0 |
| `src/types/protocols/lora_mesh/network_node_route.hpp` | 2 | 0 | 0 % | 0 | 3 |
| `src/utils/time_utils.hpp` | 2 | 2 | 100 % | 2 | 0 |
| `src/protocols/lora_mesh/interfaces/i_routing_table.hpp` | 1 | 0 | 0 % | 0 | 6 |
| `src/protocols/lora_mesh/routing/broadcast_slice_layout.hpp` | 1 | 0 | 0 % | 0 | 0 |
| `src/protocols/lora_mesh_protocol.hpp` | 1 | 0 | 0 % | 0 | 6 |
| `src/security/fail_counter.hpp` | 1 | 0 | 0 % | 0 | 2 |
| `src/security/i_crypto_backend.hpp` | 1 | 0 | 0 % | 0 | 1 |
| `src/security/kdf.cpp` | 1 | 0 | 0 % | 0 | 0 |
| `src/security/mbedtls_aes128.hpp` | 1 | 0 | 0 % | 0 | 3 |
| `src/types/configurations/duty_cycle_config.hpp` | 1 | 0 | 0 % | 0 | 0 |
| `src/types/configurations/pin_configuration.hpp` | 1 | 0 | 0 % | 0 | 10 |
| `src/types/configurations/radio_configuration.hpp` | 1 | 0 | 0 % | 0 | 12 |
| `src/types/configurations/task_watchdog_config.hpp` | 1 | 0 | 0 % | 0 | 0 |
| `src/types/messages/loramesher/broadcast_message.hpp` | 1 | 0 | 0 % | 0 | 5 |
| `src/types/protocols/lora_mesh/slot_allocation.hpp` | 1 | 0 | 0 % | 0 | 1 |
| `src/types/protocols/lora_mesh/superframe.hpp` | 1 | 0 | 0 % | 0 | 2 |
| `src/types/radio/radio.hpp` | 1 | 0 | 0 % | 0 | 19 |

21 more files in scope have only trivial functions or none.

The full list, one entry per non-trivial function with its mirrors and theorems, is in
[coverage.json](coverage.json).
