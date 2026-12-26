# Model coverage

Written by `tools/coverage.py`. Do not edit by hand: run the script.

**Model coverage: 42% of functions mirrored (280 of 666), 1381 theorems**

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

## The three numbers

| Measure | Value |
|---|---|
| Function bodies found in scope | 1221 |
| Trivial, not counted | 555 |
| Non-trivial functions | 666 |
| 1. With a Lean mirror | 280 of 666 (42 %) |
| of which the tag itself says the mirror is partial or indirect | 29 |
| 2. Mirrored and with at least one theorem | 238 of 280 mirrored (85 %), which is 36 % of all non-trivial functions |
| 3. Protocol questions | 8 any size, 4 bounded, 1 examples, 1 not modelled |

Also: 366 mirror tags on 296 Lean definitions, 1381 theorems and 1157 definitions in 117 Lean files.
6 trivial functions also have a mirror. They are in no count above.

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
| Protocol core | 150 | 56 | 37 % | 52 | 91 |
| Routing | 65 | 32 | 49 % | 15 | 27 |
| Slots and superframe | 83 | 33 | 40 % | 26 | 39 |
| Reliability and queues | 81 | 26 | 32 % | 23 | 14 |
| Wire formats | 146 | 87 | 60 % | 82 | 172 |
| Persistence, power, address | 54 | 36 | 67 % | 31 | 24 |
| Configuration | 34 | 4 | 12 % | 3 | 120 |
| Time and air time helpers | 4 | 4 | 100 % | 4 | 0 |
| Other protocol code and public API | 49 | 2 | 4 % | 2 | 68 |
| **Total** | 666 | 280 | 42 % | 238 | 555 |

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
| Codec | 9 | 144 | 166 | 74 | 86 |
| Compose | 2 | 6 | 15 | 0 | 0 |
| Config | 10 | 112 | 78 | 5 | 6 |
| Election | 6 | 82 | 64 | 3 | 3 |
| Formation | 6 | 43 | 64 | 1 | 1 |
| Fsm | 7 | 85 | 101 | 28 | 24 |
| Liveness | 5 | 25 | 62 | 1 | 1 |
| Merge | 7 | 68 | 112 | 6 | 6 |
| Persist | 12 | 144 | 117 | 53 | 49 |
| Reliab | 9 | 78 | 106 | 31 | 39 |
| Routing | 11 | 84 | 98 | 42 | 38 |
| Sleep | 5 | 84 | 53 | 0 | 0 |
| SlotOpt | 8 | 59 | 149 | 0 | 0 |
| Slots | 10 | 74 | 95 | 22 | 15 |
| Timing | 10 | 69 | 101 | 30 | 36 |
| **Total** | 117 | 1157 | 1381 | 296 |  |

## The largest functions with no mirror

The next step to raise the first number. Sizes are lines of the whole definition, rounded
to tens.

| Function | Lines | Component |
|---|---|---|
| `src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::ProcessSlotMessages` | about 160 | Protocol core |
| `src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::Init` | about 110 | Protocol core |
| `src/protocols/lora_mesh/services/superframe_service.cpp::SuperframeService::UpdateTaskFunction` | about 100 | Slots and superframe |
| `src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::Configure` | about 90 | Protocol core |
| `src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::Start` | about 90 | Protocol core |
| `src/protocols/ping_pong_protocol.cpp::PingPongProtocol::Init` | about 90 | Other protocol code and public API |
| `src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ForwardJoinResponse` | about 80 | Protocol core |
| `src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ForwardJoinResponseToSponsoredNode` | about 80 | Protocol core |
| `src/protocols/lora_mesh/services/reliable_messaging.cpp::ReliableMessaging::SendGroupReliable` | about 80 | Reliability and queues |
| `src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::ProcessRadioEvents` | about 80 | Protocol core |
| `src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::SleepThroughSleepRun` | about 80 | Protocol core |
| `src/protocols/protocol_manager.cpp::ProtocolManager::CreateProtocolWithConfig` | about 80 | Other protocol code and public API |
| `src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ApplyResumeSnapshot` | about 70 | Protocol core |
| `src/protocols/lora_mesh/services/network_service.cpp::NetworkService::MakeReliableMessagingHost` | about 70 | Protocol core |
| `src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ForwardJoinRequest` | about 60 | Protocol core |
| `src/protocols/ping_pong_protocol.cpp::PingPongProtocol::ProcessReceivedRadioEvent` | about 60 | Other protocol code and public API |
| `src/protocols/protocol_manager.cpp::ProtocolManager::ConfigureProtocol` | about 60 | Other protocol code and public API |
| `src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::UpdateNode` | about 50 | Routing |
| `src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ProcessSlotRequest` | about 50 | Protocol core |
| `src/protocols/lora_mesh/services/network_service.cpp::NetworkService::SendJoinRequest` | about 50 | Protocol core |
| `src/protocols/lora_mesh/services/reliable_messaging.cpp::ReliableMessaging::SendReliableAttempt` | about 50 | Reliability and queues |
| `src/protocols/lora_mesh/services/superframe_service.cpp::SuperframeService::NotifyUpdateTask` | about 50 | Slots and superframe |
| `src/protocols/lora_mesh/services/superframe_service.cpp::SuperframeService::StartSuperframe` | about 50 | Slots and superframe |
| `src/protocols/lora_mesh_protocol.cpp::LoRaMeshProtocol::WireCallbacks` | about 50 | Protocol core |
| `src/loramesher.cpp::LoraMesher::GetClosestNodeByCapability` | about 40 | Other protocol code and public API |

## Per source file

| File | Non-trivial functions | Mirrored | Share | With a theorem | Trivial, skipped |
|---|---|---|---|---|---|
| `src/protocols/lora_mesh/services/network_service.cpp` | 93 | 45 | 48 % | 41 | 44 |
| `src/protocols/lora_mesh_protocol.cpp` | 54 | 11 | 20 % | 11 | 26 |
| `src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp` | 35 | 15 | 43 % | 9 | 8 |
| `src/protocols/lora_mesh/services/reliable_messaging.cpp` | 34 | 5 | 15 % | 5 | 6 |
| `src/protocols/lora_mesh/services/superframe_service.cpp` | 33 | 16 | 48 % | 11 | 7 |
| `src/types/storage/resume_snapshot_codec.cpp` | 24 | 17 | 71 % | 17 | 6 |
| `src/loramesher.cpp` | 22 | 2 | 9 % | 2 | 23 |
| `src/types/protocols/lora_mesh/network_node_route.cpp` | 21 | 12 | 57 % | 3 | 12 |
| `src/protocols/lora_mesh/services/slot_scheduler.cpp` | 16 | 6 | 38 % | 6 | 4 |
| `src/protocols/reliability/reliable_delivery.cpp` | 15 | 5 | 33 % | 4 | 1 |
| `src/types/protocols/lora_mesh/superframe.cpp` | 14 | 4 | 29 % | 3 | 2 |
| `src/utils/byte_operations.h` | 13 | 8 | 62 % | 8 | 5 |
| `src/protocols/ping_pong_protocol.cpp` | 12 | 0 | 0 % | 0 | 4 |
| `src/protocols/lora_mesh/services/message_queue_service.cpp` | 11 | 2 | 18 % | 2 | 2 |
| `src/types/configurations/radio_configuration.cpp` | 11 | 1 | 9 % | 1 | 9 |
| `src/protocols/lora_mesh/services/message_cache.hpp` | 9 | 7 | 78 % | 6 | 2 |
| `src/types/configurations/protocol_configuration.hpp` | 9 | 3 | 33 % | 2 | 77 |
| `src/types/messages/loramesher/sync_beacon_message.cpp` | 9 | 7 | 78 % | 7 | 16 |
| `src/types/protocols/lora_mesh/slot_allocation.cpp` | 9 | 1 | 11 % | 0 | 5 |
| `src/types/messages/message_type.hpp` | 8 | 1 | 12 % | 1 | 0 |
| `src/protocols/protocol_manager.cpp` | 7 | 0 | 0 % | 0 | 1 |
| `src/types/messages/loramesher/data_message.cpp` | 7 | 6 | 86 % | 6 | 11 |
| `src/types/messages/loramesher/routing_table_message.cpp` | 7 | 6 | 86 % | 5 | 10 |
| `src/types/protocols/lora_mesh/sliding_window_pdr.hpp` | 7 | 5 | 71 % | 3 | 1 |
| `src/protocols/reliability/delivery_windows.cpp` | 6 | 4 | 67 % | 3 | 0 |
| `src/types/configurations/loramesher_configuration.cpp` | 6 | 0 | 0 % | 0 | 3 |
| `src/types/configurations/pin_configuration.cpp` | 6 | 0 | 0 % | 0 | 2 |
| `src/types/messages/base_message.cpp` | 6 | 4 | 67 % | 4 | 7 |
| `src/types/messages/loramesher/broadcast_message.cpp` | 6 | 6 | 100 % | 6 | 1 |
| `src/types/messages/loramesher/join_request_message.cpp` | 6 | 5 | 83 % | 5 | 8 |
| `src/types/messages/loramesher/join_response_message.cpp` | 6 | 5 | 83 % | 5 | 9 |
| `src/types/power/sleep_clock_calibration.hpp` | 6 | 3 | 50 % | 2 | 4 |
| `src/types/storage/snapshot_codec.cpp` | 6 | 6 | 100 % | 6 | 0 |
| `src/utils/address_generator.cpp` | 6 | 6 | 100 % | 4 | 1 |
| `src/types/messages/loramesher/group_message.cpp` | 5 | 5 | 100 % | 5 | 1 |
| `src/types/messages/loramesher/nm_claim_message.hpp` | 5 | 5 | 100 % | 5 | 7 |
| `src/types/messages/loramesher/sync_beacon_header.cpp` | 5 | 3 | 60 % | 3 | 2 |
| `src/types/messages/loramesher/sync_beacon_header.hpp` | 5 | 1 | 20 % | 0 | 9 |
| `src/types/messages/ping_pong/ping_pong_message.cpp` | 5 | 0 | 0 % | 0 | 9 |
| `src/protocols/lora_mesh/services/subslot_scheduler.cpp` | 4 | 1 | 25 % | 1 | 0 |
| `src/protocols/lora_mesh/services/sync_beacon_service.cpp` | 4 | 4 | 100 % | 4 | 1 |
| `src/types/error_codes/result.hpp` | 4 | 0 | 0 % | 0 | 13 |
| `src/types/messages/base_header.cpp` | 4 | 3 | 75 % | 3 | 2 |
| `src/types/messages/loramesher/nm_claim_header.hpp` | 4 | 2 | 50 % | 2 | 4 |
| `src/types/messages/ping_pong/ping_pong_header.cpp` | 4 | 0 | 0 % | 0 | 1 |
| `src/types/radio/radio_event.hpp` | 4 | 0 | 0 % | 0 | 15 |
| `src/types/storage/rtc_state_store.cpp` | 4 | 2 | 50 % | 1 | 0 |
| `src/protocols/lora_mesh/services/network_service.hpp` | 3 | 0 | 0 % | 0 | 18 |
| `src/protocols/reliability/reliable_delivery.hpp` | 3 | 0 | 0 % | 0 | 3 |
| `src/protocols/reliability/rtt_estimator.hpp` | 3 | 3 | 100 % | 3 | 0 |
| `src/types/messages/base_header.hpp` | 3 | 0 | 0 % | 0 | 5 |
| `src/types/messages/loramesher/ack_payload.hpp` | 3 | 2 | 67 % | 2 | 0 |
| `src/types/messages/loramesher/data_header.hpp` | 3 | 1 | 33 % | 0 | 3 |
| `src/types/messages/loramesher/join_request_header.hpp` | 3 | 1 | 33 % | 0 | 4 |
| `src/types/messages/loramesher/join_response_header.cpp` | 3 | 2 | 67 % | 2 | 2 |
| `src/types/messages/loramesher/routing_table_entry.hpp` | 3 | 3 | 100 % | 3 | 1 |
| `src/types/messages/loramesher/routing_table_header.cpp` | 3 | 2 | 67 % | 2 | 1 |
| `src/types/messages/loramesher/slot_allocation_message.cpp` | 3 | 0 | 0 % | 0 | 3 |
| `src/types/messages/loramesher/slot_request_message.cpp` | 3 | 3 | 100 % | 3 | 4 |
| `src/types/storage/memory_state_store.hpp` | 3 | 0 | 0 % | 0 | 1 |
| `src/types/storage/nvs_state_store.cpp` | 3 | 0 | 0 % | 0 | 1 |
| `src/types/messages/loramesher/data_header.cpp` | 2 | 2 | 100 % | 2 | 2 |
| `src/types/messages/loramesher/group_message.hpp` | 2 | 0 | 0 % | 0 | 7 |
| `src/types/messages/loramesher/join_request_header.cpp` | 2 | 2 | 100 % | 2 | 4 |
| `src/types/messages/loramesher/join_response_header.hpp` | 2 | 1 | 50 % | 0 | 6 |
| `src/types/messages/loramesher/routing_table_header.hpp` | 2 | 1 | 50 % | 1 | 6 |
| `src/types/messages/ping_pong/ping_pong_header.hpp` | 2 | 0 | 0 % | 0 | 3 |
| `src/types/power/power_types.hpp` | 2 | 2 | 100 % | 1 | 0 |
| `src/types/protocols/lora_mesh/network_node_route.hpp` | 2 | 0 | 0 % | 0 | 3 |
| `src/utils/lora_airtime.hpp` | 2 | 2 | 100 % | 2 | 0 |
| `src/utils/time_utils.hpp` | 2 | 2 | 100 % | 2 | 0 |
| `src/protocols/lora_mesh/services/slot_tx_budget.hpp` | 1 | 1 | 100 % | 1 | 0 |
| `src/types/configurations/pin_configuration.hpp` | 1 | 0 | 0 % | 0 | 10 |
| `src/types/configurations/radio_configuration.hpp` | 1 | 0 | 0 % | 0 | 12 |
| `src/types/messages/base_message.hpp` | 1 | 0 | 0 % | 0 | 6 |
| `src/types/messages/loramesher/broadcast_message.hpp` | 1 | 0 | 0 % | 0 | 5 |
| `src/types/protocols/lora_mesh/slot_allocation.hpp` | 1 | 0 | 0 % | 0 | 1 |
| `src/types/protocols/lora_mesh/superframe.hpp` | 1 | 0 | 0 % | 0 | 2 |

19 more files in scope have only trivial functions or none.

The full list, one entry per non-trivial function with its mirrors and theorems, is in
[coverage.json](coverage.json).
