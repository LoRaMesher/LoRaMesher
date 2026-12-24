# LoRaMesher model report: coverage and liveness audit

Firmware read: commit 38d36fd (upstream main 6f8ef0a plus the zero slot duration fix of pull
request #164). New Lean folders: `LoRaMesher/Liveness` and `LoRaMesher/Compose`.
Build: `lake build LoRaMesher`. No `sorry`, no `native_decide`, no new axiom, no warning. The
two `Audit.lean` files fail the build when a declaration of the new modules depends on anything
other than `propext`, `Classical.choice` and `Quot.sound` (273 and 100 declarations checked).

## 0. The question and the short answer

The maintainers asked: "Is the whole protocol tested with Lean, are all main parts verified to work and
to be mathematically valid? Does none of them get stuck in a loop or stop making sense under some
conditions?"

The answer is "partly", and this report says which part.

- About 45 % of the non-trivial protocol functions have a Lean mirror (284 of 624, counted by hand in this audit.
  [COVERAGE.md](../COVERAGE.md) recomputes the figure with a script and a mechanical rule for
  "non-trivial", so its numbers differ a little). The parts
  with a mirror are the decisions: priorities, admission, slot tables, timing arithmetic, wire
  formats, windows, storage codecs. The parts without a mirror are the glue: the task loops, the
  order of work at a superframe start, the multi-hop join relay, the copy between live services
  and snapshots.
- Each proof is about one component. Until today no theorem put two components together. This
  audit adds the first one (`Compose.join_exclusive_two_superframes`), and it shows which
  assumptions the pieces leave open.
- On "stuck in a loop": the state machine model now has a proof that local timers alone always
  lead an electable node to a working state in at most 16 timer events. It also has two proven
  cycles in which a node keeps trying to join for ever, and one condition under which the timers
  of the real task loop never run. These three are candidates until a test on the C++ confirms
  them.
- The model has no concurrency. Everything about tasks, mutexes and queues in section 3c is a
  code reading. It is no proof.

Nothing in this report says the firmware is free of defects. A theorem here is about the model.


## 1. Coverage map, from the code side

This table goes through the C++ sources file by file and says, for every function with a body, whether the Lean model has a definition that mirrors it, which theorems are proven about that definition, and what the model leaves out.

How it was built. The function list was extracted mechanically from `src/` at commit 38d36fd (upstream main plus the sync beacon fix), every definition with a body in the `.cpp` files and every inline body in the headers. The Lean side was matched through the comments that each Lean definition carries (C++ file, function, line range), then the rows of the twenty main files were checked by hand. Every theorem and definition name in the tables was checked to exist in the model.

How to read it.

- Line numbers are those of the checkout named above. The Lean comments cite commit 6f8ef0a. The two differ only in `network_service.cpp`, by 3 lines after line 3092 and by 4 lines after line 3157.
- "Mirrored" means a Lean definition reproduces the decision logic of the function. A row that starts with "none (...)" has no mirror of its own and the parenthesis says where a related piece lives. Such rows count as unmirrored.
- The theorem column lists at most four names, with `defect_` and `fragile_` results among them when they exist. A theorem here is a statement about the model.
- A mirrored function is covered only as far as the "not covered" column is empty. Locks, task waits, queues between tasks, logging and callbacks are outside the model everywhere, also where the column does not repeat it.
- Plain getters, setters, constructors, operators, string helpers and test hooks are listed as "trivial, skipped" under each table, so every extracted function appears once.
- The design study folders (`Election`, `SlotOpt`, `Sleep`, `Config`) are cited only where they are the single place that touches a function. They model costs and proposed changes. They do not mirror the firmware line by line.

Totals over `src/protocols/**`, `src/types/**`, the four helper files of `src/utils` and `src/loramesher.cpp`: 1205 function bodies, 581 trivial, 624 non-trivial, of which 284 have a Lean mirror and 340 have none.

The two files that hold most of the protocol logic also have the largest number of unmirrored functions (73 in `network_service.cpp`, 46 in `lora_mesh_protocol.cpp`).

| File | Non-trivial functions | Mirrored | Trivial, skipped |
|---|---|---|---|
| `src/protocols/lora_mesh/services/network_service.cpp` | 117 | 44 | 20 |
| `src/protocols/lora_mesh_protocol.cpp` | 57 | 11 | 23 |
| `src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp` | 36 | 15 | 7 |
| `src/protocols/lora_mesh/services/superframe_service.cpp` | 33 | 15 | 7 |
| `src/protocols/lora_mesh/services/reliable_messaging.cpp` | 33 | 6 | 7 |
| `src/types/protocols/lora_mesh/network_node_route.cpp` | 21 | 12 | 12 |
| `src/loramesher.cpp` | 21 | 2 | 24 |
| `src/types/storage/resume_snapshot_codec.cpp` | 18 | 17 | 4 |
| `src/protocols/lora_mesh/services/slot_scheduler.cpp` | 15 | 6 | 5 |
| `src/types/protocols/lora_mesh/superframe.cpp` | 14 | 4 | 2 |
| `src/protocols/reliability/reliable_delivery.cpp` | 13 | 5 | 3 |
| `src/protocols/ping_pong_protocol.cpp` | 12 | 0 | 4 |
| `src/utils/byte_operations.h` | 11 | 8 | 4 |
| `src/protocols/lora_mesh/services/message_cache.hpp` | 10 | 8 | 1 |
| `src/types/messages/loramesher/sync_beacon_message.cpp` | 9 | 7 | 16 |
| `src/protocols/lora_mesh/services/message_queue_service.cpp` | 8 | 2 | 5 |
| `src/types/protocols/lora_mesh/sliding_window_pdr.hpp` | 7 | 5 | 1 |
| `src/types/configurations/protocol_configuration.hpp` | 7 | 3 | 78 |
| `src/protocols/reliability/delivery_windows.cpp` | 6 | 4 | 0 |
| `src/types/messages/base_message.cpp` | 6 | 4 | 7 |
| `src/types/messages/loramesher/broadcast_message.cpp` | 6 | 6 | 1 |
| `src/types/messages/loramesher/data_message.cpp` | 6 | 6 | 12 |
| `src/types/messages/loramesher/routing_table_message.cpp` | 6 | 6 | 11 |
| `src/types/storage/snapshot_codec.cpp` | 6 | 6 | 0 |
| `src/utils/address_generator.cpp` | 6 | 6 | 1 |
| `src/protocols/protocol_manager.cpp` | 6 | 0 | 2 |
| `src/types/protocols/lora_mesh/slot_allocation.cpp` | 5 | 1 | 9 |
| `src/types/messages/base_header.cpp` | 5 | 4 | 1 |
| `src/types/messages/loramesher/group_message.cpp` | 5 | 5 | 1 |
| `src/types/messages/loramesher/join_request_message.cpp` | 5 | 5 | 9 |
| `src/types/messages/loramesher/join_response_message.cpp` | 5 | 5 | 10 |
| `src/types/messages/loramesher/nm_claim_message.hpp` | 5 | 5 | 7 |
| `src/types/messages/loramesher/slot_request_message.cpp` | 5 | 5 | 2 |
| `src/types/messages/loramesher/sync_beacon_header.cpp` | 5 | 3 | 2 |
| `src/types/power/sleep_clock_calibration.hpp` | 5 | 3 | 4 |
| `src/protocols/lora_mesh/services/subslot_scheduler.cpp` | 4 | 1 | 0 |
| `src/protocols/lora_mesh/services/sync_beacon_service.cpp` | 4 | 4 | 1 |
| `src/types/messages/loramesher/slot_allocation_message.cpp` | 4 | 0 | 2 |
| `src/types/messages/message_type.hpp` | 4 | 1 | 4 |
| `src/types/messages/ping_pong/ping_pong_message.cpp` | 4 | 0 | 10 |
| `src/types/storage/rtc_state_store.cpp` | 4 | 2 | 0 |
| `src/types/configurations/radio_configuration.cpp` | 4 | 1 | 16 |
| `src/types/error_codes/result.hpp` | 4 | 0 | 12 |
| `src/types/radio/radio_event.hpp` | 4 | 0 | 15 |
| `src/protocols/reliability/rtt_estimator.hpp` | 3 | 3 | 0 |
| `src/types/messages/loramesher/join_response_header.cpp` | 3 | 2 | 2 |
| `src/types/messages/loramesher/routing_table_entry.hpp` | 3 | 3 | 1 |
| `src/types/messages/loramesher/routing_table_header.cpp` | 3 | 2 | 1 |
| `src/types/messages/loramesher/sync_beacon_header.hpp` | 3 | 1 | 11 |
| `src/types/messages/ping_pong/ping_pong_header.cpp` | 3 | 0 | 2 |
| `src/types/storage/memory_state_store.hpp` | 3 | 0 | 1 |
| `src/types/storage/nvs_state_store.cpp` | 3 | 0 | 1 |

The remaining 45 files have fewer than three non-trivial functions each (29 functions, 20 mirrored). Their tables are below with the others.

### Protocol core


#### `src/protocols/lora_mesh/services/network_service.cpp`

117 functions, 44 mirrored. 20 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `NetworkService::MakeReliableMessagingHost` (89-153) | none |  | callback wiring between the service and `ReliableMessaging` |
| `NetworkService::MakeSlotSchedulerHost` (155-180) | none |  | callback wiring between the service and `SlotScheduler` |
| `NetworkService::MakeSyncBeaconHost` (182-188) | none |  | callback wiring |
| `NetworkService::MakeSlotContext` (190-214) | none |  | the Lean `Slots/Plan: Ctx` takes these values as free inputs, how the service computes them is unchecked |
| `NetworkService::MakeSyncContext` (216-229) | none |  | the beacon context values are free inputs of the timing model |
| `NetworkService::UpdateNetworkNode` (231-271) | Fsm/Join: `upsert` (partial) | `upsert_no_second_entry` | link quality, capabilities and slot fields of the update |
| `NetworkService::UpdateNetwork` (273-287) | none |  | not modelled |
| `NetworkService::RemoveInactiveNodes` (303-340) | Routing/Model: `Table.removeInactive` | `defect_timeout_without_cascade`, `fixed_timeout_without_cascade`, `aging_removes_unrefreshed` | what the service does after the table call (slot table refresh, notifications) |
| `NetworkService::ProcessRoutingTableMessage` (342-460) | Routing/Sim: `receive`, Routing/Model: `Table.process` | `process_noSelf`, `process_withinCap`, `defect_evicts_source_of_message`, `defect_reception_quality_echo` | the service-level checks before the table call, the slot table refresh after it |
| `NetworkService::SendRoutingTableUpdate` (462-480) | none |  | queueing of the routing frame |
| `NetworkService::FindNextHop` (482-575) | Routing/Model: `Table.findNextHop`, Reliab/Forward: `dataAction` | `destination_never_forwards`, `forward_conditions`, `no_ping_pong` | the service-level fallbacks around the table lookup |
| `NetworkService::UpdateRouteEntry` (577-604) | none (wrapper of `DistanceVectorRoutingTable::UpdateRoute`, mirrored) | `fragile_hop_increment_wraps`, `hopViaSource_no_wrap` |  |
| `NetworkService::SetLocalNodeCapabilities` (614-626) | none |  | local bookkeeping |
| `NetworkService::SetLocalAllocatedDataSlots` (634-645) | none |  | local bookkeeping |
| `NetworkService::GetNodeCapabilities` (647-657) | none |  | lookup |
| `NetworkService::StartDiscovery` (659-709) | Fsm/Node: `startDiscovery` | `startDiscovery_state`, `discovery_ends` | the warm restart branch, the switch of the slot table to discovery mode |
| `NetworkService::CaptureSnapshot` (711-750) | Persist/Capture: `capture`, `addMember` | `capture_valid`, `capture_encodes`, `defect_snapshot_accepts_group_address`, `fixed_snapshot_accepts_group_address` |  |
| `NetworkService::ApplySnapshot` (752-799) | Persist/Restore: `warmRestartSeq` (sequence part only) | `warm_restart_seq_fresh`, `warm_restart_seq_margin` | the restore of state, reservations and timers into the live service |
| `NetworkService::CaptureResumeSnapshot` (801-833) | none (its output type is Persist/Resume: ResumeSnapshot) |  | which live fields are copied, and whether the copy is taken under the right locks |
| `NetworkService::ApplyResumeSnapshot` (835-906) | none (the blob it receives is checked by Persist/Resume: isValidResume, the clock part is mirrored under `ResumeAfterDeepSleep` and `ResumeAt`) | `decodeResume_isValid` | the restore of routes, members and streams into the live services |
| `NetworkService::GetDeepSleepBlocker` (908-926) | none |  | the list of conditions that keep a node out of deep sleep |
| `NetworkService::ResumeOpenReliableMessages` (928-931) | none |  | thin wrapper |
| `NetworkService::AbandonOpenReliableMessages` (933-936) | none |  | thin wrapper |
| `NetworkService::RecordSleepForCalibration` (938-946) | none |  | not modelled |
| `NetworkService::RecordSleepClockDrift` (948-982) | none |  | the drift measurement that feeds `AddSample` |
| `NetworkService::GetSleepHold` (984-1007) | none |  | the sleep study takes holds as inputs |
| `NetworkService::HoldSleepForRelayedJoin` (1009-1021) | none |  | not modelled |
| `NetworkService::HeardSyncBeaconThisSuperframe` (1023-1030) | none |  | not modelled |
| `NetworkService::ReceivedSyncBeaconWithin` (1032-1037) | none |  | tick difference (not modelled) |
| `NetworkService::GetManagerResumeDelayRemaining` (1039-1048) | none |  | not modelled |
| `NetworkService::ResumeNetworkAsManager` (1050-1054) | none |  | named in the election report, no definition |
| `NetworkService::PruneControlSlotReservations` (1056-1077) | none |  | the reservation list with expiry after a warm restart is not in the model |
| `NetworkService::FindReservedControlSlot` (1079-1087) | none |  | same |
| `NetworkService::GetHighestReservedControlSlot` (1089-1096) | none |  | same |
| `NetworkService::StartJoining` (1098-1134) | Fsm/Node: `startJoining` | `startJoining_state` | sponsor selection, slot table switch to joining mode |
| `NetworkService::ScheduleJoinAttempt` (1136-1146) | none (cost only, Config/Cost: joinSuperframes) |  | the random choice of the discovery slot, the `% pairs` arithmetic |
| `NetworkService::DrawJoinBackoff` (1148-1152) | none |  | the random backoff exponent and its clamp |
| `NetworkService::ProcessReceivedMessage` (1172-1233) | Codec/Dispatch: `decode` (type dispatch), Fsm/Node: `step` (events) | `decode_safe`, `decode_toBase`, `step_transition` | the per state filtering done here before each handler is called |
| `NetworkService::NotifySuperframeOfNetworkChanges` (1235-1243) | none |  | not modelled |
| `NetworkService::SetState` (1249-1255) | none (a field write in every Fsm/Node transition) |  | the state change callback |
| `NetworkService::SetNetworkManager` (1261-1279) | none |  | not modelled |
| `NetworkService::Configure` (1281-1323) | none |  | not modelled |
| `NetworkService::CalculateLinkQuality` (1329-1331) | none |  | thin wrapper |
| `NetworkService::ComputeBroadcastSliceCapacity` (1333-1358) | Config/Cost: `sliceCap` (design study) | `avoid_small_slice`, `avoid_packet_below_23` | no mirror in Routing, the slice capacity is a free input of `Table.nextSlice` |
| `NetworkService::ComputeRotationSteps` (1360-1364) | none |  | not modelled |
| `NetworkService::CreateRoutingTableMessage` (1366-1405) | Routing/Sim: `broadcastOf` | `priorityPart_length`, `slice_length_le`, `normal_rotation_covers` | header fields of the frame |
| `NetworkService::JoinNetwork` (1407-1424) | none |  | not modelled |
| `NetworkService::SlotTableToSuperframe` (1426-1443) | none |  | not modelled |
| `NetworkService::CreateNetwork` (1445-1541) | Fsm/Node: `createNetwork` | `createNetwork_state`, `defect_node_only_creates_network`, `fixed_node_only_never_manager` | superframe start, slot table build, the random network id draw is an input |
| `NetworkService::PerformTimingSynchronization` (1543-1682) | Timing/Sync: `performSync`, `estimatedStart`, `resync` | `skip_only_when_offset_small`, `sync_estimate_error`, `defect_sync_start_before_boot`, `defect_zero_slot_duration_divides_by_zero` | float steps of the estimate, the logging branches |
| `NetworkService::ScheduleRoutingMessageExpectations` (1684-1698) | Routing/Model: `Stats.expect` (via Routing/Sim: Net.superframeStart) | `Window.ok_expect` | which neighbours are selected for an expectation |
| `NetworkService::ResetLinkQualityStats` (1700-1706) | none |  | not modelled |
| `NetworkService::UpdateNetworkTopology` (1708-1738) | none |  | not modelled |
| `NetworkService::CalculateTimeOnAir` (1740-1747) | Timing/Airtime: `calculateTimeOnAirMs` (called function) | `airtime_matches_exact`, `airtime_within_half_ms` | the wrapper itself |
| `NetworkService::CalculateNMTxTimeMs` (1749-1760) | Election/Numbers: `nmTxMs`, Config/Plan: `nmTxMs` (design studies) | `nmTxMs_values`, `nmTxMs_mono` | no mirror in the seven firmware folders |
| `NetworkService::CalculateMinSlotDuration` (1762-1776) | Timing/Guard: `minSlotDuration` | `minSlotDuration_bounds`, `auto_slot_fits_within_30ms`, `fragile_slot_margin_below_latency_budget`, `fragile_largest_frame_never_fits_at_budget` |  |
| `NetworkService::CalculateLinkStability` (1778-1802) | none |  | not modelled |
| `NetworkService::SendJoinRequest` (1806-1854) | none (frame size only, Codec/Control: JoinRequestMsg) | `fragile_join_request_size_wraps` | when the request is sent, which sponsor is addressed |
| `NetworkService::ProcessJoinRequest` (1856-2073) | Fsm/Join: `processJoinRequest`, Fsm/Node: `processJoinRequest` | `duplicate_while_pending_ignored`, `defect_pending_join_counted_twice`, `defect_manager_accepts_request_for_other_manager`, `fixed_join_retry_same_verdict` | relay branches (sponsor forwards), reservation lookup, retry handling details |
| `NetworkService::ProcessJoinResponse` (2075-2193) | Fsm/Node: `processJoinResponse` | `processJoinResponse_state`, `joinResponse_ignored_unless_joining`, `defect_join_response_from_other_network`, `fixed_join_completes_consistently` | relay branches, retry and backoff on REJECTED or RETRY_LATER |
| `NetworkService::SendJoinResponse` (2195-2267) | Fsm/Node: `processJoinRequest` (output message only) | `fragile_join_response_size_wraps`, `processJoinRequest_node` | queueing, the superframe info written in the response |
| `NetworkService::ProcessDataMessage` (2271-2380) | Reliab/Forward: `dataAction`, `forwardedTtl` | `forward_conditions`, `destination_never_forwards`, `forward_bounded`, `no_ping_pong` | delivery to the application, reliable hand-off to `ReliableMessaging` |
| `NetworkService::ForwardDataMessage` (2382-2425) | Reliab/Forward: `forwardedTtl`, `dataAction` | `forwardedTtl_some`, `forwardedTtl_zero`, `forward_bounded` | queue full on forward |
| `NetworkService::SendData` (2427-2501) | Reliab/Queue: `sendData` | `enqueue_respects_limit`, `enqueue_some` | route lookup failure paths |
| `NetworkService::SendReliable` (2507-2512) | none (wrapper, see `ReliableMessaging::SendReliable`) |  |  |
| `NetworkService::HopsFromTtl` (2524-2534) | Reliab/Forward: `hopsFromTtl` | `hopsFromTtl_eq` |  |
| `NetworkService::DeliverToApp` (2536-2547) | none |  | application callbacks |
| `NetworkService::ProcessReliableTimers` (2549-2551) | none (wrapper) |  |  |
| `NetworkService::ProcessAckMessage` (2553-2555) | none (wrapper) |  |  |
| `NetworkService::JoinGroup` (2559-2561) | none (wrapper) |  |  |
| `NetworkService::LeaveGroup` (2563-2565) | none (wrapper) |  |  |
| `NetworkService::SendGroup` (2575-2578) | none (wrapper) |  |  |
| `NetworkService::SendGroupReliable` (2580-2585) | none (wrapper) |  |  |
| `NetworkService::ProcessBroadcastMessage` (2589-2628) | Reliab/Forward: `floodAction` (the duplicate check is Reliab/Cache: Cache.recordIfNew) | `flood_relays_once`, `recordIfNew_false_iff`, `defect_wrapped_sequence_dropped_as_duplicate` | delivery to the application |
| `NetworkService::SendBroadcast` (2630-2668) | Reliab/Queue: `sendBroadcast`, Codec/Defects: `sendBroadcast` | `defect_oversized_broadcast_accepted`, `defect_broadcast_accepts_over_mtu`, `defect_broadcast_frame_size_wraps`, `fixed_broadcast_within_mtu` |  |
| `NetworkService::ForwardBroadcastMessage` (2670-2691) | none (decision in Reliab/Forward: floodAction) | `flood_relays_once` | the rebuilt frame and its queueing |
| `NetworkService::ProcessSlotRequest` (2695-2747) | none |  | not modelled (only the frame codec, Codec/Control: SlotRequestMsg) |
| `NetworkService::ProcessSlotAllocation` (2749-2784) | none |  | not modelled |
| `NetworkService::SendSlotRequest` (2786-2807) | none |  | not modelled |
| `NetworkService::UpdateSlotTable` (2809-2811) | none (wrapper of `SlotScheduler::RebuildSlotTable`) |  |  |
| `NetworkService::UpdateSlotTableIfDirty` (2813-2815) | none (wrapper) |  | the dirty flag and when the rebuild really runs |
| `NetworkService::SetDiscoverySlots` (2817-2819) | none (wrapper) |  |  |
| `NetworkService::SetJoiningSlots` (2821-2823) | none (wrapper) |  |  |
| `NetworkService::ExpandSyncBeaconListening` (2825-2827) | none (wrapper) |  |  |
| `NetworkService::RestoreSyncBeaconTxSlot` (2829-2831) | none (wrapper) |  |  |
| `NetworkService::BroadcastSlotAllocation` (2833-2874) | none |  | not modelled |
| `NetworkService::PerformDiscovery` (2878-2938) | Fsm/Node: `discoveryTimeout` | `discoveryTimeout_state`, `nodeOnly_stays_in_discovery`, `discovery_ends` | the timeout comparison itself (tick arithmetic), the branch taken before the window ends |
| `NetworkService::PerformJoining` (2940-2956) | Fsm/Node: `joinTimeout` | `joinTimeout_state` | the timeout comparison, retries inside the window |
| `NetworkService::GetNMElectionTimeout` (2958-2967) | Election/Numbers: `claimWindowMs` (design study) |  | no mirror in Fsm, the window is an abstract event there |
| `NetworkService::PerformNMElection` (2969-2993) | Fsm/Node: `electionWindowClosed` | `electionWindowClosed_state`, `electionWindowClosed_leaves` | the timeout comparison |
| `NetworkService::GetHopDistanceToNM` (3003-3015) | none |  | not modelled |
| `NetworkService::ShouldAcceptJoin` (3019-3055) | Fsm/Join: `shouldAcceptJoin`, `grant`, `committed`, Slots/Join: `capacityOk` | `accepted_within_budget`, `committed_le`, `grant_le`, `fragile_pending_slot_count_wraps` |  |
| `NetworkService::GetAllocatedDataSlots` (3057-3078) | Fsm/Join: `allocatedDataSlots` | `accepted_within_budget` |  |
| `NetworkService::GetJoinTimeout` (3080-3087) | none |  | the value is an abstract timer in Fsm |
| `IsPlausibleSyncBeacon` (3098-3108) | Timing/Sync: `isPlausible`, Codec/Defects: `isPlausibleSyncBeacon` | `defect_sync_beacon_zero_slot_duration`, `fixed_sync_beacon_zero_slot_duration`, `fixed_sync_beacon_keeps_valid`, `fixed_zero_slot_duration_rejected` | the model is of commit 6f8ef0a, this checkout already has the zero slot duration guard (the `Fixed` variant) |
| `NetworkService::ProcessSyncBeacon` (3112-3428) | Fsm/Node: `processSyncBeacon`, Timing/Sync: `beaconTooSoon`, Codec/Defects: `processSyncBeaconTiming` | `processSyncBeacon_state`, `syncBeacon_foreign_ignored`, `defect_beacon_limiter_after_wrap`, `defect_beacons_ignored_after_wrap` | 316 lines, of which the model keeps the state effect, the rate limiter and the timing call. Sponsor selection, missed-beacon counters, hop and node count updates, merge logic are not modelled |
| `NetworkService::SendSyncBeacon` (3430-3432) | none (wrapper of `SyncBeaconService::SendSyncBeacon`) |  |  |
| `NetworkService::ForwardSyncBeacon` (3434-3438) | none (wrapper) |  |  |
| `NetworkService::ShouldForwardSyncBeacon` (3440-3443) | none (wrapper, see Timing/Sync: shouldForward) |  |  |
| `NetworkService::HandleSuperframeStart` (3445-3571) | Fsm/Node: `superframeNoBeacon`, Fsm/Join: `superframeStart`, Routing/Sim: `Net.superframeStart` | `superframeNoBeacon_state`, `member_enters_fault_recovery` | 126 lines. The model keeps three effects in three separate folders (missed beacon count to fault recovery, pending join applied, routing expectations). Their order and interaction inside one call is not modelled |
| `NetworkService::HandleDiscoverySlotStart` (3573-3588) | none (the join request send is an output of Fsm/Node: step) |  | discovery slot index match, join backoff countdown |
| `NetworkService::ApplyPendingJoin` (3590-3648) | Fsm/Join: `superframeStart`, Slots/Join: `afterBoundary` | `defect_join_index_out_of_band`, `fixed_join_index_in_band`, `fixed_join_three_nodes`, `fixed_join_member_has_control_slot` |  |
| `NetworkService::ForwardJoinRequest` (3650-3712) | none | `fragile_join_request_size_wraps` | sponsor relay of a join request (multi-hop join) is not modelled |
| `NetworkService::ForwardJoinResponseToSponsoredNode` (3714-3796) | none | `fragile_join_response_size_wraps` | sponsor relay of a join response is not modelled |
| `NetworkService::ForwardJoinResponse` (3798-3875) | none | `fragile_join_response_size_wraps` | relay of a join response along the route is not modelled |
| `NetworkService::ScheduleDiscoverySlotForwarding` (3877-3879) | none (wrapper) |  |  |
| `NetworkService::ResetNetworkState` (3881-3947) | Fsm/Node: `reset` | `nodeOnlyOk_reset` | clearing of tables, queues and timers |
| `NetworkService::GetMaxHopsFromRoutingTable` (3949-3959) | none |  | not modelled, the depth is a free input of Slots/Plan |
| `NetworkService::FindLowestAvailableControlSlot` (3961-3984) | Slots/Join: `findLowestAvailableControlSlot`, `usedIndices` | `defect_join_index_out_of_band`, `defect_join_reached_by_three_joins`, `fixed_join_index_in_band` | the reservation list as a third source of used indices |
| `NetworkService::ComputeElectionPriority` (3990-4005) | Fsm/Election: `computeElectionPriority` | `priority_networkManager`, `priority_auto`, `defect_nm_role_loses_to_auto`, `defect_nm_role_overlap` |  |
| `NetworkService::StartElectionBackoff` (4007-4051) | Fsm/Node: `startElectionBackoff` | `startElectionBackoff_state` | the backoff length (studied in Election/Numbers: backoffMs, `backoff_auto_bounds`) |
| `NetworkService::GetElectionBackoffRemaining` (4053-4061) | none |  | tick difference (not modelled) |
| `NetworkService::CheckElectionBackoff` (4063-4077) | Fsm/Node: `electionBackoffExpired` | `electionBackoffExpired_state` | the deadline comparison |
| `NetworkService::SendNMClaim` (4079-4102) | Fsm/Node: `claimOf` | `defect_tied_managers_claim_storm`, `fixed_tied_managers_claim_ends` | queueing |
| `NetworkService::HandleForeignBeacon` (4104-4110) | none |  | not modelled (`kNetworkMergeEnabled` is false in the audited commit) |
| `NetworkService::ProcessNMClaim` (4112-4222) | Fsm/Node: `processNMClaim`, `surrender`, Fsm/Election: `yieldsTo` | `processNMClaim_state`, `defect_election_tie_general`, `defect_configured_manager_yields_to_auto`, `loser_surrenders` | the warm restart branch |
| `NetworkService::ApplyRoleChange` (4224-4301) | Fsm/Node: `applyRoleChange` | `applyRoleChange_state`, `defect_node_only_creates_network` |  |

Trivial, skipped: `NetworkService`, `IsNodeInNetwork`, `GetNetworkNodes`, `GetNetworkSize`, `SetRouteUpdateCallback`, `SetDataReceivedCallback`, `GetLocalNodeCapabilities`, `IsSponsoredJoin`, `ResetJoinRetryState`, `IsNetworkFound`, `IsNetworkCreator`, `GetState`, `GetNetworkManagerAddress`, `GetConfig`, `SetDeliveryCallback`, `SetDataReceivedExCallback`, `IsMemberOfGroup`, `GetGroups`, `SetNumberOfSlotsPerSuperframe`, `SetMaxHopCount`.

#### `src/protocols/lora_mesh/services/network_service.hpp`

1 functions, 0 mirrored. 20 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `EnqueueForTransmission` (1540-1546) | none (see `MessageQueueService::AddMessageToQueue`) |  |  |

Trivial, skipped: `GetRoutingTable`, `GetLocalAllocatedDataSlots`, `IsAwaitingResync`, `GetSleepClockCalibration`, `GetNetworkId`, `GetMyControlSlotIndex`, `GetMissedSyncBeaconCount`, `GetAllocatedControlSlots`, `IsSynchronized`, `GetReliablePendingCount`, `GetJoinRetryCount`, `GetSlotTable`, `ForEachSlot`, `SetBeaconNodeCount`, `SetMyControlSlotIndex`, `SetStateChangeCallback`, `IsElectionPending`, `GetNodeRole`, `MarkSlotTableDirty`, `GetSlotCount`.

#### `src/protocols/lora_mesh_protocol.cpp`

57 functions, 11 mirrored. 23 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `LoRaMeshProtocol::~LoRaMeshProtocol` (32-77) | none |  | teardown order of tasks and services |
| `LoRaMeshProtocol::Init` (79-184) | none |  | creation of services, queues and the protocol task |
| `LoRaMeshProtocol::BindNetworkServiceCallbacks` (186-198) | none |  | wiring |
| `LoRaMeshProtocol::WireCallbacks` (200-247) | none |  | wiring |
| `LoRaMeshProtocol::UnwireCallbacks` (249-256) | none |  | wiring |
| `LoRaMeshProtocol::Configure` (258-342) | none |  | not modelled |
| `LoRaMeshProtocol::Start` (344-433) | none (the Fsm model starts after it, at `reset`) |  | task start, restore from the state store |
| `LoRaMeshProtocol::RollbackStart` (435-443) | none |  | not modelled |
| `LoRaMeshProtocol::Stop` (445-455) | none |  | not modelled |
| `LoRaMeshProtocol::StopLocked` (457-492) | none |  | not modelled |
| `LoRaMeshProtocol::ParkProtocolTask` (494-505) | none |  | task parking, a concurrency question |
| `LoRaMeshProtocol::ShutdownProtocolTask` (507-521) | none |  | task shutdown, a concurrency question |
| `LoRaMeshProtocol::StopTimeoutMs` (523-527) | none |  | not modelled |
| `LoRaMeshProtocol::SendMessage` (529-572) | none |  | type dispatch of an outgoing message |
| `LoRaMeshProtocol::SendData` (574-582) | Reliab/Queue: `sendData` (via the service) | `enqueue_respects_limit` |  |
| `LoRaMeshProtocol::SendBroadcast` (584-591) | Reliab/Queue: `sendBroadcast` (via the service) | `defect_oversized_broadcast_accepted`, `fixed_oversized_broadcast_refused` |  |
| `LoRaMeshProtocol::SendReliable` (593-601) | none (wrapper) |  |  |
| `LoRaMeshProtocol::SendGroup` (603-610) | none (wrapper) |  |  |
| `LoRaMeshProtocol::SendGroupReliable` (612-620) | none (wrapper) |  |  |
| `LoRaMeshProtocol::JoinGroup` (622-628) | none (wrapper) |  |  |
| `LoRaMeshProtocol::LeaveGroup` (630-636) | none (wrapper) |  |  |
| `LoRaMeshProtocol::Pause` (663-693) | none |  | not modelled |
| `LoRaMeshProtocol::Resume` (695-710) | none |  | not modelled |
| `LoRaMeshProtocol::IsSynchronized` (716-734) | none |  | not modelled |
| `LoRaMeshProtocol::IsReadyToSend` (736-769) | none | `defect_unsendable_packet_blocks` | the readiness predicate itself |
| `LoRaMeshProtocol::IsReadyToSend` (771-787) | none | `defect_unsendable_packet_blocks` | the readiness predicate itself |
| `LoRaMeshProtocol::SaveState` (797-824) | Persist/Capture: `capture` then Persist/Snapshot: `encode` | `capture_encodes`, `encode_fits_rtc`, `warm_restart_seq_fresh` | the store write, when a save is triggered |
| `LoRaMeshProtocol::RestoreState` (826-859) | Persist/Defects: `restoreStore` | `defect_stale_blob_after_refused_load`, `fixed_stale_blob_after_refused_load`, `decode_isValid`, `truncated_rejected` |  |
| `LoRaMeshProtocol::ApplyWarmRestart` (861-870) | none |  | not modelled |
| `LoRaMeshProtocol::ResumeAfterDeepSleep` (872-917) | Persist/Restore: `resumeClock` | `resumeClock_bound`, `resumeClock_tick_exact`, `resumeClock_clock_restarted`, `gain_resume_after_reset` | the order of the restore steps |
| `LoRaMeshProtocol::RequestNodeRoleChange` (971-979) | none (the effect is Fsm/Node: applyRoleChange) | `applyRoleChange_state` | hand-over of the request to the protocol task |
| `LoRaMeshProtocol::ProtocolTaskFunction` (993-1257) | Fsm/Node: `taskTick`, `discoveryTimeout` (state effects only) | `taskTick_state`, `discoveryTimeout_state`, `progress` | 265 lines. The task loop, its waits, the notification handling and the order of work inside one wake-up are not modelled |
| `LoRaMeshProtocol::ProcessRadioEvents` (1259-1337) | none (awake time only, Sleep/Today: Times) |  | dequeue of radio events, a concurrency question |
| `LoRaMeshProtocol::OnSlotTransition` (1339-1381) | none (SlotOpt/Lookup and SlotOpt/Robust study a replacement) | `gain_direct_lookup`, `safe_rebuild_before_data_band` | the slot callback as it is today |
| `LoRaMeshProtocol::OnStateChange` (1383-1390) | none |  | not modelled |
| `LoRaMeshProtocol::CanFitInSlot` (1392-1422) | Timing/Guard: `canFitInSlot`, Codec/Defects: `canFitInSlot` | `fitsInSlot_iff`, `guarded_tx_inside_slot`, `never_fits`, `fragile_largest_frame_never_fits_at_budget` |  |
| `LoRaMeshProtocol::TrySendGuardedMessage` (1424-1450) | Reliab/Queue: `txSlot`, Codec/Defects: `trySendGuarded` | `txSlot_cases`, `defect_requeue_reorders`, `defect_requeue_race_drops`, `defect_unsendable_packet_stays_forever` |  |
| `LoRaMeshProtocol::ComputeSubslotIdentifier` (1452-1467) | none |  | not modelled |
| `LoRaMeshProtocol::TrySendSubslottedMessage` (1469-1516) | Slots/Subslot: `computeTiming`, `fitsInSlot` | `computeTiming_in_slot`, `defect_subslot_window_shorter_than_toa`, `defect_subslot_overlap`, `defect_subslot_valid_but_never_fits` | the wait until the subslot start, the requeue path |
| `LoRaMeshProtocol::ProcessSlotMessages` (1518-1677) | none (awake time only, Sleep/Today and Sleep/Window) |  | 160 lines. What is sent or received in each slot type, as one function, is not modelled. Pieces of it are (`txSlot`, `canFitInSlot`) |
| `LoRaMeshProtocol::GetNextActiveSlot` (1679-1690) | none (SlotOpt/Lookup studies a replacement) |  | not modelled |
| `LoRaMeshProtocol::GetTimeUntilSlot` (1692-1696) | none |  | not modelled |
| `LoRaMeshProtocol::ListensUntilSyncBeacon` (1698-1724) | none |  | not modelled |
| `LoRaMeshProtocol::SleepThroughSleepRun` (1726-1807) | none (Sleep/Today: wakeMarginMs) | `wake_margin_values` | light sleep entry and wake-up (not modelled) |
| `LoRaMeshProtocol::TryDeepSleep` (1809-1888) | Persist/Config: `deepSleepLength`, Persist/Defects: `onBroadcast` | `deepSleepLength_sound`, `defect_foreign_source_blocks_deep_sleep`, `defect_rtc_budget_fifty_neighbours` | the sequence capture, save, sleep |
| `LoRaMeshProtocol::CreateServiceConfig` (1890-1918) | none |  | not modelled |
| `LoRaMeshProtocol::CreateServiceConfigForTest` (1922-1950) | none |  | test helper |
| `LoRaMeshProtocol::StartDiscovery` (1953-1974) | none (wrapper of `NetworkService::StartDiscovery`) | `startDiscovery_state` |  |
| `LoRaMeshProtocol::GetDiscoveryTimeout` (1976-1982) | none |  | the value is an abstract timer in Fsm |
| `LoRaMeshProtocol::GetJoinTimeout` (1984-1991) | none |  | same |
| `LoRaMeshProtocol::GetTimeUntilNextDataSlot` (2001-2028) | none |  | not modelled |
| `LoRaMeshProtocol::ComputeWaitUntilSlot` (2030-2053) | Timing/Guard: `computeWaitUntilSlot` | `computeWait_pos`, `computeWait_le_superframe`, `computeWait_wrap_test`, `note_wait_exceeds_superframe_when_start_far_ahead` |  |
| `LoRaMeshProtocol::GetDataSlotsPerSuperframe` (2055-2065) | none |  | not modelled |
| `LoRaMeshProtocol::AddRoutingMessageToQueueService` (2083-2111) | none |  | not modelled |
| `LoRaMeshProtocol::DrainRadioEventQueue` (2113-2128) | none |  | a loop over a queue (not modelled) |
| `LoRaMeshProtocol::DrainProtocolQueues` (2130-2143) | none |  | a loop over queues (not modelled) |
| `LoRaMeshProtocol::NotifyProtocolTask` (2145-2164) | none |  | task notification, a concurrency question |

Trivial, skipped: `LoRaMeshProtocol`, `IsMemberOfGroup`, `GetGroups`, `SetDeliveryCallback`, `SetDataReceivedExCallback`, `GetState`, `GetNetworkManager`, `GetNetworkId`, `GetCurrentSlot`, `GetTimeSinceLastSync`, `GetSlotDuration` x2, `SetRouteUpdateCallback`, `SetDataReceivedCallback`, `SetNodeCapabilities`, `GetLocalNodeCapabilities`, `GetNodeCapabilities`, `GetNetworkNodes`, `GetNodeRole`, `GetServiceConfiguration`, `GetSuperframeDuration`, `GetTxQueueSize`, `GetRxQueueSize`.

#### `src/protocols/lora_mesh_protocol.hpp`

0 functions, 0 mirrored. 3 more are trivial and were skipped.


Trivial, skipped: `GetNetworkServiceForTest`, `GetSuperframeServiceForTest`, `GetSlotTable`.

### Routing


#### `src/protocols/lora_mesh/interfaces/i_routing_table.hpp`

0 functions, 0 mirrored. 1 more are trivial and were skipped.


Trivial, skipped: `SetLogRoutingCapabilities`.

#### `src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp`

36 functions, 15 mirrored. 7 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `DistanceVectorRoutingTable::FindNextHop` (32-63) | Routing/Model: `Table.findNextHop` | `no_ping_pong`, `destination_never_forwards` |  |
| `DistanceVectorRoutingTable::UpdateRoute` (65-216) | Routing/Model: `Table.updateRoute` | `fragile_routeCost_hop_zero` |  |
| `DistanceVectorRoutingTable::AddNode` (218-254) | none |  | not mirrored as its own function (named in the routing, slots and persist reports) |
| `DistanceVectorRoutingTable::UpdateNode` (256-302) | none |  | not mirrored as its own function |
| `DistanceVectorRoutingTable::RemoveNode` (304-319) | none |  | not modelled |
| `DistanceVectorRoutingTable::RefreshRoute` (321-331) | Routing/Model: `Table.refreshRoute` |  |  |
| `DistanceVectorRoutingTable::RemoveInactiveNodes` (333-375) | Routing/Model: `Table.removeInactive` | `defect_timeout_without_cascade`, `fixed_timeout_without_cascade`, `aging_removes_unrefreshed` |  |
| `DistanceVectorRoutingTable::FindNode` (383-390) | none |  | lookup (see `GetNode`) |
| `DistanceVectorRoutingTable::ForEachNode` (392-397) | none |  | iteration helper |
| `DistanceVectorRoutingTable::GetNodesCopy` (400-403) | none |  | copy under the mutex |
| `DistanceVectorRoutingTable::GetRoutingEntries` (410-428) | none |  | not modelled |
| `DistanceVectorRoutingTable::GetNextBroadcastSlice` (431-508) | Routing/Model: `Table.nextSlice`, `priorityPart`, `normalPart` | `slice_length_le`, `normal_rotation_covers`, `defect_priority_starved_budget_one`, `fixed_priority_starved_budget_one` |  |
| `DistanceVectorRoutingTable::GetLinkQuality` (510-519) | none |  | lookup |
| `DistanceVectorRoutingTable::GetDirectLinkQuality` (521-534) | none |  | lookup |
| `DistanceVectorRoutingTable::HasUnidirectionalRisk` (536-547) | none (the predicate is Routing/Model: Stats.isUnidirectional) |  |  |
| `DistanceVectorRoutingTable::DegradeRouteQuality` (549-557) | Routing/Model: `Table.degradeRouteQuality` |  |  |
| `DistanceVectorRoutingTable::SetMaxNodes` (570-583) | none |  | shrinking of a table that is already larger |
| `DistanceVectorRoutingTable::GetPathRtt` (586-593) | none |  | lookup |
| `DistanceVectorRoutingTable::SetPathRtt` (595-604) | none |  | not modelled |
| `DistanceVectorRoutingTable::SetControlSlotIndex` (606-621) | Slots/Join: `afterJoin` | `defect_join_index_out_of_band`, `fixed_join_index_in_band` |  |
| `DistanceVectorRoutingTable::Clear` (623-640) | none |  | not modelled |
| `DistanceVectorRoutingTable::GetStatistics` (642-669) | none |  | statistics |
| `DistanceVectorRoutingTable::SetLinkQualityParams` (671-683) | none |  | not modelled |
| `DistanceVectorRoutingTable::UpdateLinkStatistics` (685-791) | Routing/Model: `Table.updateLinkStatistics`, `Table.linkStatsAt` |  |  |
| `DistanceVectorRoutingTable::NotifyLocalRoutingBroadcast` (793-799) | Routing/Model: `Table.notifyLocalBroadcast` |  |  |
| `DistanceVectorRoutingTable::ProcessRoutingTableMessage` (801-1185) | Routing/Model: `Table.process`, `Table.handleSource`, `Table.processEntry`, `entryUpdate` | `process_noSelf`, `process_withinCap`, `defect_rumour_refreshes_last_seen`, `defect_worse_metric_from_next_hop_ignored` | 385 lines, the largest function of the table. Float RSSI and SNR handling is left out |
| `DistanceVectorRoutingTable::GetNode` (1190-1197) | Routing/Model: `getNode` |  |  |
| `DistanceVectorRoutingTable::GetNode` (1200-1207) | Routing/Model: `getNode` |  |  |
| `DistanceVectorRoutingTable::RememberCapabilities` (1209-1245) | none |  | the capability memory is not modelled |
| `DistanceVectorRoutingTable::RecallCapabilities` (1247-1255) | none |  | same |
| `DistanceVectorRoutingTable::WouldExceedLimit` (1257-1259) | Routing/Model: `Table.wouldExceed` |  |  |
| `DistanceVectorRoutingTable::RemoveOldestNode` (1261-1290) | Routing/Model: `Table.removeOldest`, `oldestGo` | `oldestGo_bound`, `removeOldest_length_ok`, `defect_evicts_freshest_after_wrap`, `defect_evicts_source_of_message` |  |
| `DistanceVectorRoutingTable::CalculateComprehensiveLinkQuality` (1292-1307) | Routing/Model: `comprehensiveQuality` |  |  |
| `DistanceVectorRoutingTable::IsBetterRoute` (1309-1314) | none (see `NetworkNodeRoute::IsBetterRouteThan`) |  |  |
| `DistanceVectorRoutingTable::NotifyRouteUpdate` (1316-1323) | none |  | callback |
| `DistanceVectorRoutingTable::FormatRouteEntry` (1329-1352) | none |  | not modelled |

Trivial, skipped: `DistanceVectorRoutingTable`, `IsNodePresent`, `GetSize`, `SetRouteUpdateCallback`, `SetMaxHops`, `SetLogRoutingCapabilities`, `LogRouteEntry`.

#### `src/protocols/lora_mesh/routing/distance_vector_routing_table.hpp`

0 functions, 0 mirrored. 1 more are trivial and were skipped.


Trivial, skipped: `IsLoggingCapabilities`.

#### `src/protocols/lora_mesh/routing/routing_table_factory.cpp`

1 functions, 0 mirrored. 0 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `CreateDistanceVectorRoutingTable` (13-17) | none |  | factory |

#### `src/types/protocols/lora_mesh/network_node_route.cpp`

21 functions, 12 mirrored. 12 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `LinkQualityStats::CalculateQuality` (15-50) | Routing/Model: `Stats.quality` | `remote_blend_in_range`, `bottleneck_in_range` |  |
| `LinkQualityStats::IsUnidirectional` (52-55) | Routing/Model: `Stats.isUnidirectional` |  |  |
| `LinkQualityStats::RecordLocalBroadcast` (57-61) | Routing/Model: `Stats.recordLocalBroadcast` |  |  |
| `LinkQualityStats::Reset` (63-75) | none |  | not modelled |
| `LinkQualityStats::ExpectMessage` (77-88) | Routing/Model: `Stats.expect` | `Window.ok_expect` |  |
| `LinkQualityStats::ReceivedMessage` (90-111) | Routing/Model: `Stats.receivedMsg` | `ewma_boost_in_range`, `Window.ok_received` |  |
| `LinkQualityStats::UpdateRemoteQuality` (113-152) | Routing/Model: `Stats.updateRemote` | `remote_blend_in_range`, `ewma_decay_in_range` |  |
| `NetworkNodeRoute::IsExpired` (196-199) | Routing/Model: `Node.isExpired` | `isExpired_wrap_correct`, `fragile_isExpired_last_seen_ahead` |  |
| `NetworkNodeRoute::IsDirectNeighbor` (201-203) | Routing/Model: `Node.isDirectNeighbor` |  |  |
| `NetworkNodeRoute::HeardDirectlyWithin` (205-209) | none |  | tick difference (not modelled) |
| `NetworkNodeRoute::CalculateRouteCost` (211-222) | Routing/Model: `routeCost` | `routeCost_toNat`, `routeCost_ge_hops`, `routeCost_mono_hop`, `fragile_routeCost_hop_zero` |  |
| `NetworkNodeRoute::IsBetterRouteThan` (224-245) | Routing/Model: `isBetterRoute` |  |  |
| `NetworkNodeRoute::UpdateNodeInfo` (251-278) | none |  | not mirrored (Fsm/Join: upsert abstracts the caller) |
| `NetworkNodeRoute::UpdateRouteInfo` (280-312) | Routing/Model: `Node.updateRouteInfo` |  |  |
| `NetworkNodeRoute::UpdateFromRoutingTableEntry` (314-351) | none |  | not modelled |
| `NetworkNodeRoute::UpdateAllocatedSlots` (353-361) | none |  | not modelled |
| `NetworkNodeRoute::UpdateCapabilities` (363-372) | none |  | not modelled |
| `NetworkNodeRoute::ToRoutingTableEntry` (374-385) | Routing/Model: `Node.toEntry` |  |  |
| `NetworkNodeRoute::ReceivedRoutingMessage` (391-402) | none (calls `ReceivedMessage`, mirrored above) |  |  |
| `NetworkNodeRoute::Serialize` (416-428) | none |  | this byte format is not in the codec model |
| `NetworkNodeRoute::Deserialize` (430-463) | none |  | same, a parser with no proof |

Trivial, skipped: `NetworkNodeRoute` x4, `UpdateLastSeen`, `ExpectRoutingMessage`, `GetLinkQuality`, `GetRemoteLinkQuality`, `ResetLinkStats`, `operator==`, `operator!=`, `operator<`.

#### `src/types/protocols/lora_mesh/network_node_route.hpp`

0 functions, 0 mirrored. 5 more are trivial and were skipped.


Trivial, skipped: `GetAddress`, `GetAllocatedDataSlots`, `HasCapability`, `GetCapabilities`, `SerializedSize`.

#### `src/types/protocols/lora_mesh/sliding_window_pdr.hpp`

7 functions, 5 mirrored. 1 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `Expect` (28-34) | Routing/Model: `Window.expect` | `Window.ok_expect` |  |
| `Received` (41-41) | Routing/Model: `Window.received` | `Window.ok_received` |  |
| `GetPDR` (51-60) | Routing/Model: `Window.pdr` | `Window.pdr_in_range`, `pdr_no_truncation`, `Window.popCount_le_effective` |  |
| `IsReady` (65-65) | Routing/Model: `Window.isReady` |  |  |
| `Reset` (70-74) | none |  | not modelled |
| `SetState` (97-108) | none (validity as Persist/Resume: windowOk) | `fragile_pdr_restored_state` |  |
| `PopCount` (111-123) | Routing/Model: `popCount`, `popCountGo` | `popCountGo_le`, `popCountGo_zero` |  |

Trivial, skipped: `GetState`.

No function body (declarations, constants or types only): `src/types/protocols/lora_mesh/path_rtt.hpp`.

### Slots and superframe


#### `src/protocols/lora_mesh/services/slot_scheduler.cpp`

15 functions, 6 mirrored. 5 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `SlotScheduler::UpdateSlotTableIfDirty` (22-27) | none |  | the dirty flag |
| `SlotScheduler::Reset` (29-32) | none |  | not modelled |
| `SlotScheduler::GetSchedule` (34-43) | none |  | capture for the resume snapshot |
| `SlotScheduler::RestoreSchedule` (45-57) | none (the restored table is checked by Persist/Resume: isValidResume) | `valid_table_sizes` | the write into the live scheduler |
| `SlotScheduler::ForEachSlot` (64-70) | none |  | iteration helper |
| `SlotScheduler::ComputeBandSizes` (82-213) | Slots/Plan: computeBandSizes and its band functions | `bands_exact`, `slotCount_le_255`, `sleep_no_underflow`, `creator_fits` | the float duty cycle inputs enter as `FloatInputs`, their computation is not mirrored |
| `SlotScheduler::FindDataSlotOwner` (215-245) | Slots/Fill: `findDataSlotOwner`, `ownerStep` | `owner_of_unique_claimant`, `owner_none`, `owner_fold` |  |
| `SlotScheduler::FillSlotTableLocked` (247-329) | Slots/Fill: `fillSlotTable`, `phaseLoop`, `plainLoop` | `tx_exclusion`, `table_length`, `control_turn`, `data_turn` | the mutex |
| `SlotScheduler::RebuildSlotTable` (331-359) | Slots/Fill: `rebuild` | `rebuild_in_bounds`, `out_of_band_index_is_mute`, `fixed_join_member_has_control_slot` |  |
| `SlotScheduler::SetDiscoverySlots` (469-487) | Slots/Modes: `discoverySlotCount` | `discoverySlotCount_in_bounds` |  |
| `SlotScheduler::SetJoiningSlots` (489-581) | Slots/Modes: `joiningSlots`, `joinStep` | `joining_no_member_tx`, `joining_length` |  |
| `SlotScheduler::ExpandSyncBeaconListening` (583-601) | none |  | named in the slots report as left out |
| `SlotScheduler::RestoreSyncBeaconTxSlot` (603-629) | none |  | same |
| `SlotScheduler::ScheduleDiscoverySlotForwarding` (631-650) | none (SlotOpt/Lookup studies it) |  | the table edit that lets a sponsor forward in a discovery slot |
| `SlotScheduler::IsTDMANeighbor` (652-661) | none |  | not modelled |

Trivial, skipped: `SlotScheduler`, `GetSlotTable`, `GetSlotCount`, `GetAllocatedControlSlots`, `LogSlotTable`.

#### `src/protocols/lora_mesh/services/slot_scheduler.hpp`

0 functions, 0 mirrored. 2 more are trivial and were skipped.


Trivial, skipped: `MarkDirty`, `ActiveSlotsLocked`.

#### `src/protocols/lora_mesh/services/slot_tx_budget.hpp`

1 functions, 1 mirrored. 0 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `FitsInSlot` (34-39) | Timing/Guard: `fitsInSlot`, Slots/Subslot: `fitsInSlot` | `fitsInSlot_iff`, `guarded_tx_inside_slot` |  |

#### `src/protocols/lora_mesh/services/subslot_scheduler.cpp`

4 functions, 1 mirrored. 0 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `SubslotScheduler::ComputeTiming` (16-111) | Slots/Subslot: `computeTiming`, `computeLayout`, `searchSubslots`, `timingFor` | `computeTiming_in_slot`, `defect_subslot_window_shorter_than_toa`, `defect_subslot_overlap`, `fixed_subslots_do_not_overlap` |  |
| `SubslotScheduler::ValidateConfig` (113-153) | none (the type is Slots/Subslot: SubslotConfig) | `defect_subslot_valid_but_never_fits` | the validator itself is not mirrored |
| `SubslotScheduler::IsSubslottedSlotType` (155-161) | none |  | not modelled |
| `SubslotScheduler::MixAddressFrame` (163-171) | none |  | the hash that picks a subslot is a free input (`assignedSubslot` takes the identifier) |

#### `src/protocols/lora_mesh/services/superframe_service.cpp`

33 functions, 15 mirrored. 7 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `SuperframeService::~SuperframeService` (49-64) | none |  | task teardown |
| `SuperframeService::StartSuperframe` (66-117) | none (state as Timing/Superframe: Sf) |  | task creation, first notification |
| `SuperframeService::ResumeAt` (119-152) | Persist/Restore: `resumeAt` | `resumeAt_phase`, `resumeAt_accepts` |  |
| `SuperframeService::StopSuperframe` (154-182) | none |  | task stop, a concurrency question |
| `SuperframeService::HandleNewSuperframe` (184-227) | Timing/Superframe: `handleNew` | `handleNewFixed_shift`, `defect_wrap_in_slot0_freezes_superframe` | the superframe callback call |
| `SuperframeService::ResetForRestart` (234-247) | none |  | not modelled |
| `SuperframeService::IsSynchronized` (249-263) | none |  | not modelled |
| `SuperframeService::SetSynchronized` (265-274) | none |  | not modelled |
| `SuperframeService::UpdateSuperframeConfig` (276-304) | Timing/Sync: `updateConfig` |  |  |
| `SuperframeService::StartSuperframeDiscovery` (306-316) | none |  | not modelled |
| `SuperframeService::GetSuperframeDuration` (318-320) | Timing/Superframe: `sfDuration` | `sfDuration_shift`, `slot_arithmetic_no_wrap` |  |
| `SuperframeService::GetSuperframeEndTime` (322-325) | Timing/Superframe: `sfEnd` | `sfEnd_shift` |  |
| `SuperframeService::IsUnhandledSlot` (327-340) | Timing/Superframe: `isUnhandled` | `isUnhandledFixed_shift`, `defect_slots_skipped_after_wrap` |  |
| `SuperframeService::GetDiscoveryTimeout` (342-361) | none |  | the timeout value is abstract in Fsm |
| `SuperframeService::GetCurrentSlot` (363-411) | Timing/Superframe: `currentSlot` | `currentSlot_lt`, `defect_slot_stuck_after_wrap`, `fixed_currentSlot_shift`, `original_slot_on_start_before_boot` |  |
| `SuperframeService::GetCurrentSlotType` (413-427) | none |  | lookup |
| `SuperframeService::GetTimeRemainingInSlot` (435-449) | Timing/Superframe: `timeRemainingInSlot` | `defect_wrap_time_remaining_zero`, `fixed_timeRemaining_shift` |  |
| `SuperframeService::GetTimeInSlot` (451-466) | Timing/Superframe: `timeInSlot` | `fixed_timeInSlot_shift` |  |
| `SuperframeService::SynchronizeWith` (468-582) | Timing/Sync: `synchronizeWith` | `synchronizeWith_applies`, `synchronizeWith_idempotent`, `defect_sync_start_before_boot`, `fixed_sync_applies` |  |
| `SuperframeService::GetSuperframeStats` (594-615) | none |  | statistics |
| `SuperframeService::NeedsResynchronization` (617-630) | none |  | not modelled |
| `SuperframeService::GetSlotStartTime` (632-634) | Timing/Superframe: `slotStart` |  |  |
| `SuperframeService::GetSlotEndTime` (636-638) | Timing/Superframe: `slotEnd` |  |  |
| `SuperframeService::UpdateSuperframeState` (640-675) | Timing/Superframe: `step` | `fixed_step_shift`, `defect_slot_stuck_after_wrap`, `defect_wrap_mid_superframe_skips_slots`, `fixed_slot_arithmetic_any_wrap` |  |
| `SuperframeService::SetUpdateInterval` (677-686) | none |  | not modelled |
| `SuperframeService::CreateUpdateTask` (688-710) | none |  | task creation |
| `SuperframeService::DeleteUpdateTask` (712-732) | none |  | task deletion, a concurrency question |
| `SuperframeService::UpdateTaskFunction` (734-828) | none (one iteration is Timing/Superframe: step) |  | 95 lines. The task loop, the wait with timeout and the notification are not modelled |
| `SuperframeService::CheckForNewSuperframe` (830-843) | none (inside Timing/Superframe: step) |  |  |
| `SuperframeService::UpdateTimingStats` (850-865) | none |  | statistics |
| `SuperframeService::CalculateNextEventTimeout` (867-925) | Timing/Superframe: `nextEventTimeout` | `nextEventTimeout_range`, `defect_wrap_time_remaining_zero` |  |
| `SuperframeService::NotifyUpdateTask` (931-982) | none |  | task notification, a concurrency question |
| `SuperframeService::GetTimeSinceSuperframeStart` (984-996) | Timing/Superframe: `timeSinceStart` | `defect_sender_delay_after_wrap`, `fixed_sender_delay_after_wrap` |  |

Trivial, skipped: `SuperframeService`, `DoNotUpdateStartTimeOnNewSuperframe`, `IsInSlotType`, `SetSuperframeCallback`, `GetSuperframeCallback`, `UpdateSynchronizationStatus`, `NotifyWokeUp`.

#### `src/protocols/lora_mesh/services/superframe_service.hpp`

1 functions, 0 mirrored. 14 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `UpdateSlotDuration` (158-162) | none |  | not modelled |

Trivial, skipped: `IsRunning`, `GetTotalSlots`, `GetSlotDuration`, `GetUpdateInterval`, `SetAutoAdvance`, `IsAutoAdvanceEnabled`, `SetNodeAddress`, `SetDiscoveryJitter`, `GetDiscoveryJitter`, `TestCheckForNewSuperframe`, `TestSetSuperframeStartTime`, `TestSetAutoAdvance`, `TestSetSyncInProgress`, `TestGetUpdateTask`.

#### `src/protocols/lora_mesh/services/sync_beacon_service.cpp`

4 functions, 4 mirrored. 1 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `SyncBeaconService::SetSyncBeaconPreSendCallback` (24-44) | Timing/Sync: `delayField` | `sync_estimate_error`, `sync_error_accumulates`, `gain_latency_compensation` |  |
| `SyncBeaconService::SendSyncBeacon` (46-106) | Codec/Defects: `beaconSlotDuration`, Codec/Control: `SyncBeaconMsg.createOriginal` | `beacon_slot_duration_exact`, `fragile_beacon_slot_duration_truncates` | queueing |
| `SyncBeaconService::ForwardSyncBeacon` (108-154) | Timing/Sync: `forwarded` | `forwarded_hop_no_wrap` | queueing |
| `SyncBeaconService::ShouldForwardSyncBeacon` (156-177) | Timing/Sync: `shouldForward` |  |  |

Trivial, skipped: `SyncBeaconService`.

#### `src/types/protocols/lora_mesh/slot_allocation.cpp`

5 functions, 1 mirrored. 9 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `SlotAllocation::IsTxSlot` (13-16) | Slots/Fill: `SlotType.isTx` | `controlTx_iff`, `dataTx_iff` |  |
| `SlotAllocation::Serialize` (39-45) | none |  | this byte format is not in the codec model |
| `SlotAllocation::Deserialize` (47-66) | none |  | same, a parser with no proof |
| `StringToSlotType` (108-130) | none |  | string parser (not modelled) |
| `IsValidSlotType` (132-147) | none (Persist/Resume: isKnownSlotType mirrors the codec's own check) |  |  |

Trivial, skipped: `IsRxSlot`, `IsControlSlot`, `IsDiscoverySlot`, `IsSyncBeaconSlot`, `GetTypeString`, `operator==`, `operator!=`, `operator<`, `SlotTypeToString`.

#### `src/types/protocols/lora_mesh/slot_allocation.hpp`

0 functions, 0 mirrored. 1 more are trivial and were skipped.


Trivial, skipped: `SerializedSize`.

#### `src/types/protocols/lora_mesh/superframe.cpp`

14 functions, 4 mirrored. 2 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `Superframe::Validate` (17-38) | none |  | the validator of the `Superframe` struct is not mirrored (Config has `finding_zero_slots_accepted` on a related check) |
| `Superframe::GetSuperframeDuration` (40-42) | Timing/Superframe: `sfDuration` | `sfDuration_shift` |  |
| `Superframe::GetCurrentSlot` (44-53) | Timing/Superframe: `currentSlot` | `currentSlot_lt`, `defect_slot_stuck_after_wrap` |  |
| `Superframe::GetSlotStartTime` (55-61) | Timing/Superframe: `slotStart` |  |  |
| `Superframe::GetSlotEndTime` (63-65) | Timing/Superframe: `slotEnd` |  |  |
| `Superframe::IsNewSuperframe` (67-77) | none |  | not modelled |
| `Superframe::AdvanceToNextSuperframe` (79-88) | none |  | not modelled |
| `Superframe::GetSlotDistribution` (90-103) | none |  | not modelled |
| `Superframe::Serialize` (105-114) | none |  | this byte format is not in the codec model |
| `Superframe::Deserialize` (116-142) | none |  | same, a parser with no proof |
| `CreateDefaultSuperframe` (158-167) | none |  | not modelled |
| `CreateOptimizedSuperframe` (169-199) | none |  | not modelled |
| `ValidateSlotDistribution` (201-225) | none |  | not modelled |
| `CalculateOptimalSlotDuration` (227-242) | none |  | not modelled |

Trivial, skipped: `operator==`, `operator!=`.

#### `src/types/protocols/lora_mesh/superframe.hpp`

0 functions, 0 mirrored. 3 more are trivial and were skipped.


Trivial, skipped: `superframe_start_time` x2, `SerializedSize`.

No function body (declarations, constants or types only): `src/protocols/lora_mesh/interfaces/i_superframe_service.hpp`, `src/protocols/lora_mesh/services/subslot_scheduler.hpp`, `src/protocols/lora_mesh/services/sync_beacon_service.hpp`, `src/types/protocols/lora_mesh/protocol_state.hpp`, `src/types/protocols/lora_mesh/subslot_config.hpp`.

### Reliability and queues


#### `src/protocols/lora_mesh/services/message_cache.hpp`

10 functions, 8 mirrored. 1 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `NextSeq` (34-37) | Reliab/Cache: `nextSeq` | `seqAfter_eq`, `seqAfter_256` |  |
| `RestoreLastSeq` (47-49) | Persist/Restore: `warmRestartSeq` | `warm_restart_seq_fresh`, `warm_restart_seq_margin` |  |
| `Contains` (52-55) | Reliab/Cache: `Cache.contains` | `contains_iff` |  |
| `Record` (58-61) | Reliab/Cache: `Cache.record` | `contains_record_self`, `entry_survives`, `forgotten_after_32` |  |
| `RecordIfNew` (68-75) | Reliab/Cache: `Cache.recordIfNew` | `recordIfNew_false_iff`, `duplicate_detected_within_31`, `defect_wrapped_sequence_dropped_as_duplicate`, `fixed_wrapped_sequence_is_new` | the mutex |
| `Reset` (84-88) | Reliab/Cache: `Cache.empty` |  |  |
| `GetSeenMessages` (93-103) | none (Persist/Defects: cacheRecord abstracts the content) | `foreign_entry_persists` |  |
| `RestoreSeenMessages` (112-123) | none |  | the write into the live cache |
| `ContainsLocked` (132-139) | Reliab/Cache: `Cache.contains` | `contains_iff` |  |
| `RecordLocked` (141-144) | Reliab/Cache: `Cache.record` | `contains_record_self`, `head_record_lt` |  |

Trivial, skipped: `LastSeq`.

#### `src/protocols/lora_mesh/services/message_queue_service.cpp`

8 functions, 2 mirrored. 5 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `MessageQueueService::AddMessageToQueue` (20-58) | Reliab/Queue: `enqueue` | `enqueue_respects_limit`, `enqueue_some` | the mutex |
| `MessageQueueService::ExtractMessageOfType` (60-82) | Reliab/Queue: `extract` | `extract_fifo` | the mutex |
| `MessageQueueService::GetQueueSize` (96-106) | none |  | not modelled |
| `MessageQueueService::ClearAllQueues` (108-116) | none |  | not modelled |
| `MessageQueueService::SetMaxQueueSize` (118-135) | none |  | shrinking below the current fill |
| `MessageQueueService::ClearQueue` (141-152) | none |  | not modelled |
| `MessageQueueService::HasMessage` (177-188) | none |  | not modelled |
| `MessageQueueService::RemoveMessage` (190-205) | none |  | not modelled |

Trivial, skipped: `MessageQueueService`, `IsQueueEmpty`, `GetMaxQueueSize`, `HasAnyMessages`, `GetTotalMessageCount`.

#### `src/protocols/lora_mesh/services/reliable_messaging.cpp`

33 functions, 6 mirrored. 7 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `ReliableMessaging::BuildReliableHost` (45-54) | none |  | wiring |
| `ReliableMessaging::RunLocked` (57-78) | none |  | the lock discipline |
| `ReliableMessaging::DispatchOutcomes` (80-95) | none |  | delivery callbacks run after the lock is released |
| `ReliableMessaging::JoinGroup` (99-117) | none |  | group membership table |
| `ReliableMessaging::LeaveGroup` (119-134) | none |  | same |
| `ReliableMessaging::SendGroup` (158-198) | none |  | not modelled |
| `ReliableMessaging::AcceptReliable` (200-207) | none (calls `DeliveryWindows::Accept`, mirrored) | `at_most_once_in_window` |  |
| `ReliableMessaging::ProcessGroupMessage` (209-272) | Reliab/WindowsDefects: `processGroup`, Reliab/Forward: `floodAction` | `defect_group_message_acked_not_delivered`, `fixed_group_stream_all_delivered`, `runGroup_nonmember` |  |
| `ReliableMessaging::ForwardGroupMessage` (274-283) | none |  | not modelled |
| `ReliableMessaging::ComputeReliableTimeout` (287-302) | none |  | not mirrored as its own function |
| `ReliableMessaging::MaxReliableTimeout` (310-319) | Reliab/Rtt: `maxReliableTimeout` | `maxReliableTimeout_ge_floor` |  |
| `ReliableMessaging::ComputeAdaptiveTimeout` (321-328) | none (calls `ComputeRto`, mirrored) | `computeRto_in_bounds` |  |
| `ReliableMessaging::RecordRttSample` (330-344) | none (calls `AddRttSample`, mirrored) | `addRttSample_srtt_between` | which samples are accepted (retransmission ambiguity) |
| `ReliableMessaging::SendReliableAttempt` (346-398) | none |  | frame build and queueing of one attempt |
| `ReliableMessaging::AllocateMessageSeq` (400-425) | Reliab/Delivery: `allocateSeq` | `allocate_keeps_window`, `defect_gap_of_256_dropped` |  |
| `ReliableMessaging::FindOrCreateSeqStream` (427-442) | none |  | the stream table and its eviction on the sender side |
| `ReliableMessaging::RandomSeq` (444-446) | none |  | random input |
| `ReliableMessaging::SendReliable` (448-510) | Reliab/Delivery: `track` (partial) | `track_nodup`, `sends_bounded` | payload size check, the first attempt |
| `ReliableMessaging::SendGroupReliable` (512-589) | none |  | not modelled |
| `ReliableMessaging::ComputeGroupWindow` (591-603) | none |  | not modelled |
| `ReliableMessaging::EnqueueAck` (605-640) | none (order studied in Reliab/Queue) | `gain_ack_first_today`, `gain_ack_first` | ACK build and queueing |
| `ReliableMessaging::ProcessAckMessage` (642-698) | Reliab/Delivery: `findEntry` | `ack_matches_same_id` | the RTT sample taken from the ACK, group responders |
| `ReliableMessaging::ProcessReliableTimers` (700-705) | Reliab/Delivery: `tick` (called function) | `tick_sent`, `tick_kept`, `tick_decreases`, `sends_bounded` |  |
| `ReliableMessaging::FindGroupWindow` (707-715) | none |  | not modelled |
| `ReliableMessaging::CloseExpiredGroupWindows` (717-726) | none | `group_entry_stays` | the close itself |
| `ReliableMessaging::OnReliableOutcome` (728-739) | none |  | not modelled |
| `ReliableMessaging::QueueOutcome` (741-749) | none |  | not modelled |
| `ReliableMessaging::CaptureResumeState` (751-777) | none |  | capture for deep sleep |
| `ReliableMessaging::ApplyResumeState` (779-814) | none |  | restore after deep sleep |
| `ReliableMessaging::ResumeOpenMessages` (816-841) | none |  | not modelled |
| `ReliableMessaging::AbandonOpenMessages` (843-850) | none |  | not modelled |
| `ReliableMessaging::ReportEnded` (852-860) | none |  | not modelled |
| `ReliableMessaging::Reset` (862-867) | none |  | not modelled |

Trivial, skipped: `ReliableMessaging`, `IsMemberOfGroup`, `IsMemberOfGroupLocked`, `GetGroups`, `SuperframeOrDefault`, `SetDeliveryCallback`, `GetReliablePendingCount`.

#### `src/protocols/reliability/delivery_windows.cpp`

6 functions, 4 mirrored. 0 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `DeliveryWindows::Accept` (14-57) | Reliab/Windows: `Stream.accept`, Reliab/WindowsDefects: `Windows.accept` | `at_most_once_in_window`, `duplicate_rejected_after`, `accept_wf`, `defect_stream_table_eviction_redelivers` |  |
| `DeliveryWindows::GetStreams` (59-77) | none |  | capture for deep sleep |
| `DeliveryWindows::RestoreStreams` (79-110) | none (validity as Reliab/Windows: Stream.Wf) |  |  |
| `DeliveryWindows::Find` (112-120) | Reliab/WindowsDefects: `Windows.find` |  |  |
| `DeliveryWindows::Allocate` (122-136) | Reliab/WindowsDefects: `allocIdx` | `accept_touches_one_slot` |  |
| `DeliveryWindows::Start` (138-142) | Reliab/Windows: `Stream.start` | `start_seen` |  |

#### `src/protocols/reliability/reliable_delivery.cpp`

13 functions, 5 mirrored. 3 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `ReliableDelivery::FindEntry` (25-32) | Reliab/Delivery: `findEntry` | `ack_matches_same_id` |  |
| `ReliableDelivery::FindFreeSlot` (34-41) | none |  | not mirrored (the model keeps a list) |
| `ReliableDelivery::RecordResponder` (43-54) | none |  | group responders are not modelled |
| `ReliableDelivery::Track` (56-91) | Reliab/Delivery: `track` | `track_nodup` |  |
| `ReliableDelivery::Attempt` (93-134) | Reliab/Delivery: `attempt`, Reliab/Rtt: `backoff` | `backoff_le_max`, `backoff_ge`, `unbounded_backoff_wraps`, `deadline_reached_iff_elapsed` |  |
| `ReliableDelivery::OnAck` (136-166) | none |  | the ACK path of the engine is not mirrored (only the entry match) |
| `ReliableDelivery::Tick` (168-188) | Reliab/Delivery: `tick` | `tick_sent`, `tick_kept`, `tick_decreases`, `sends_bounded` |  |
| `ReliableDelivery::Finish` (190-197) | none (a result of Reliab/Delivery: Step) |  |  |
| `ReliableDelivery::CloseGroup` (199-205) | none | `group_entry_stays` | not modelled |
| `ReliableDelivery::AbortAll` (207-215) | none |  | not modelled |
| `ReliableDelivery::GetPending` (217-246) | none |  | capture for deep sleep |
| `ReliableDelivery::Restore` (248-283) | none (validity as Persist/Resume: isValidPending) | `pPending_wPending` | the write into the live engine |
| `ReliableDelivery::PendingSeqSpan` (285-296) | Reliab/Delivery: `pendingSeqSpan` | `foldl_span_ge`, `allocate_keeps_window` |  |

Trivial, skipped: `ReliableDelivery`, `Now`, `PendingCount`.

#### `src/protocols/reliability/reliable_delivery.hpp`

2 functions, 0 mirrored. 4 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `Write` (49-52) | none |  | the `MessageId` wire form |
| `Read` (55-67) | none |  | same |

Trivial, skipped: `value`, `operator==`, `operator!=`, `MaxReliablePayload`.

#### `src/protocols/reliability/rtt_estimator.hpp`

3 functions, 3 mirrored. 0 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `HasRttSample` (23-25) | Reliab/Rtt: `hasRttSample` | `addRttSample_hasSample` |  |
| `AddRttSample` (36-51) | Reliab/Rtt: `addRttSample` | `addRttSample_srtt_between`, `addRttSample_rttvar_fits` |  |
| `ComputeRto` (62-71) | Reliab/Rtt: `computeRto` | `computeRto_le_max`, `computeRto_in_bounds` |  |

No function body (declarations, constants or types only): `src/protocols/lora_mesh/interfaces/i_message_queue_service.hpp`, `src/protocols/lora_mesh/interfaces/i_network_service.hpp`, `src/protocols/lora_mesh/services/message_queue_service.hpp`, `src/protocols/lora_mesh/services/reliable_messaging.hpp`, `src/protocols/reliability/delivery_windows.hpp`.

### Wire formats


#### `src/types/messages/base_header.cpp`

5 functions, 4 mirrored. 1 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `BaseHeader::SetHeader` (19-37) | none |  | not modelled |
| `BaseHeader::Serialize` (39-46) | Codec/Base: `BaseHeader.write` | `BaseHeader.write_length`, `BaseHeader.read_write`, `layout_base_header` |  |
| `BaseHeader::Serialize` (48-54) | Codec/Base: `BaseHeader.write` | `BaseHeader.write_length`, `BaseHeader.read_write`, `layout_base_header` |  |
| `BaseHeader::Deserialize` (56-91) | Codec/Base: `BaseHeader.read` | `BaseHeader.read_write`, `BaseHeader.read_some` |  |
| `BaseHeader::IsValidMessageType` (93-100) | Codec/Base: `isValidType` | `defined_types_valid`, `valid_type_count` |  |

Trivial, skipped: `BaseHeader`.

#### `src/types/messages/base_header.hpp`

0 functions, 0 mirrored. 8 more are trivial and were skipped.


Trivial, skipped: `IsGroupAddress`, `IsUnicastAddress`, `GetDestination`, `GetSource`, `GetType`, `GetPayloadSize`, `Size`, `GetSize`.

#### `src/types/messages/base_message.cpp`

6 functions, 4 mirrored. 7 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `BaseMessage::SetMessage` (70-85) | none |  | not modelled |
| `BaseMessage::Create` (87-99) | Codec/Base: `BaseMessage.create`, `BaseMessage.Valid` |  |  |
| `BaseMessage::CreateFromSerialized` (101-124) | Codec/Base: `BaseMessage.parse` | `BaseMessage.parse_serialize`, `BaseMessage.parse_sound`, `BaseMessage.parse_short`, `BaseMessage.parse_payload_le` |  |
| `BaseMessage::Serialize` (126-141) | Codec/Base: `BaseMessage.serialize` | `BaseMessage.serialize_length`, `BaseMessage.serialize_inj`, `BaseMessage.parse_serialize` |  |
| `BaseMessage::ValidateInputs` (143-160) | Codec/Base: `BaseMessage.Valid` |  |  |
| `BaseMessage::InvokePreSendCallback` (167-173) | none |  | not modelled |

Trivial, skipped: `BaseMessage` x3, `operator=` x2, `SetHeader`, `SetPreSendCallback`.

#### `src/types/messages/base_message.hpp`

1 functions, 1 mirrored. 6 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `MutablePayload` (153-155) | Codec/Base: `BaseMessage` | `defect_broadcast_oversize_never_leaves_queue`, `fixed_broadcast_within_mtu`, `fixed_broadcast_is_sent`, `fixed_group_parser_address` |  |

Trivial, skipped: `GetHeader`, `GetPayload`, `GetTotalSize`, `GetDestination`, `GetSource`, `GetType`.

#### `src/types/messages/loramesher/ack_payload.hpp`

2 functions, 2 mirrored. 1 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `Serialize` (48-55) | Codec/Data: `AckPayload.write` | `AckPayload.write_length`, `layout_ack` |  |
| `Deserialize` (63-76) | Codec/Data: `AckPayload.read` | `AckPayload.read_write`, `AckPayload.read_sound` |  |

Trivial, skipped: `WasGroup`.

#### `src/types/messages/loramesher/broadcast_message.cpp`

6 functions, 6 mirrored. 1 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `BroadcastMessage::Create` (19-32) | Codec/Data: `BroadcastMsg.Valid` | `BroadcastMsg.toBase_valid`, `defect_broadcast_frame_size_wraps`, `broadcast_frame_fits_iff` |  |
| `BroadcastMessage::CreateFromSerialized` (34-90) | Codec/Base: `BaseMessage.parse` then Codec/Data: `BroadcastMsg.fromBase` | `BroadcastMsg.wire_roundtrip`, `BroadcastMsg.fromBase_sound` |  |
| `BroadcastMessage::CreateFromBaseMessage` (92-125) | Codec/Data: `BroadcastMsg.fromBase` | `BroadcastMsg.fromBase_toBase`, `BroadcastMsg.fromBase_sound`, `BroadcastMsg.fromBase_valid` |  |
| `BroadcastMessage::CreateForwarded` (127-136) | Reliab/Forward: `forwardedTtl` | `forwardedTtl_some`, `forwardedTtl_zero` |  |
| `BroadcastMessage::ToBaseMessage` (138-159) | Codec/Data: `BroadcastMsg.toBase` | `BroadcastMsg.toBase_valid` |  |
| `BroadcastMessage::Serialize` (161-183) | Codec/Data: `BroadcastMsg.serialize` | `BroadcastMsg.serialize_eq`, `BroadcastMsg.serialize_length`, `BroadcastMsg.wire_roundtrip`, `layout_broadcast` |  |

Trivial, skipped: `BroadcastMessage`.

#### `src/types/messages/loramesher/broadcast_message.hpp`

0 functions, 0 mirrored. 6 more are trivial and were skipped.


Trivial, skipped: `GetSource`, `GetDestination`, `GetTTL`, `GetSeqNum`, `GetPayload`, `GetTotalSize`.

#### `src/types/messages/loramesher/data_header.cpp`

2 functions, 2 mirrored. 2 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `DataHeader::Serialize` (23-36) | Codec/Data: `DataMsg.fields` (field layout) | `layout_data` |  |
| `DataHeader::Deserialize` (38-86) | Codec/Data: `DataMsg.fromBase` (field parse, inlined) | `DataMsg.fromBase_toBase`, `DataMsg.fromBase_sound` |  |

Trivial, skipped: `DataHeader`, `SetNextHop`.

#### `src/types/messages/loramesher/data_header.hpp`

1 functions, 1 mirrored. 5 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `DataFieldsSize` (102-104) | Codec/Data: `kDataFieldsSize`, Config/Plan: `kDataHeader` |  |  |

Trivial, skipped: `IsDataHeaderType`, `GetNextHop`, `GetTTL`, `GetSeqNum`, `GetSize`.

#### `src/types/messages/loramesher/data_message.cpp`

6 functions, 6 mirrored. 12 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `DataMessage::Create` (18-41) | Codec/Data: `DataMsg.create`, `DataMsg.Valid` | `DataMsg.create_valid`, `DataMsg.toBase_valid` |  |
| `DataMessage::CreateForwarded` (47-58) | Reliab/Forward: `forwardedTtl` | `forwardedTtl_some`, `forwardedTtl_zero` |  |
| `DataMessage::CreateFromSerialized` (60-93) | Codec/Base: `BaseMessage.parse` then Codec/Data: `DataMsg.fromBase` | `DataMsg.wire_roundtrip`, `DataMsg.fromBase_sound` |  |
| `DataMessage::CreateFromBaseMessage` (95-131) | Codec/Data: `DataMsg.fromBase` | `DataMsg.fromBase_toBase`, `DataMsg.fromBase_sound`, `DataMsg.fromBase_valid` |  |
| `DataMessage::ToBaseMessage` (173-194) | Codec/Data: `DataMsg.toBase` | `DataMsg.toBase_valid` |  |
| `DataMessage::Serialize` (196-214) | Codec/Data: `DataMsg.serialize` | `DataMsg.serialize_eq`, `DataMsg.serialize_length`, `DataMsg.wire_roundtrip`, `layout_data` |  |

Trivial, skipped: `DataMessage`, `GetType`, `GetDestination`, `GetSource`, `GetNextHop`, `GetTTL`, `GetSeqNum`, `GetPayload`, `GetHeader`, `GetMutableHeader`, `GetTotalSize`, `SetNextHop`.

#### `src/types/messages/loramesher/group_message.cpp`

5 functions, 5 mirrored. 1 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `GroupMessage::Create` (24-43) | Codec/Data: `GroupMsg.create`, `GroupMsg.Valid` | `GroupMsg.toBase_valid` |  |
| `GroupMessage::CreateFromBaseMessage` (45-79) | Codec/Data: `GroupMsg.fromBase` | `GroupMsg.fromBase_toBase`, `GroupMsg.fromBase_sound`, `defect_group_parser_accepts_non_group_address`, `fixed_group_parser_address` |  |
| `GroupMessage::CreateForwarded` (81-90) | Reliab/Forward: `forwardedTtl` | `forwardedTtl_some`, `forwardedTtl_zero` |  |
| `GroupMessage::ToBaseMessage` (92-110) | Codec/Data: `GroupMsg.toBase` | `GroupMsg.toBase_valid` |  |
| `GroupMessage::Serialize` (112-135) | Codec/Data: `GroupMsg.serialize` | `GroupMsg.serialize_eq`, `GroupMsg.serialize_length`, `GroupMsg.wire_roundtrip`, `layout_group` |  |

Trivial, skipped: `GroupMessage`.

#### `src/types/messages/loramesher/group_message.hpp`

0 functions, 0 mirrored. 9 more are trivial and were skipped.


Trivial, skipped: `GetSource`, `GetDestination`, `GetGroup`, `GetTTL`, `GetFlags`, `RequestAcks`, `GetSeqNum`, `GetPayload`, `GetTotalSize`.

#### `src/types/messages/loramesher/join_request_header.cpp`

2 functions, 2 mirrored. 4 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `JoinRequestHeader::Serialize` (30-44) | Codec/Control: `JoinRequestMsg.fields` (field layout) | `layout_join_request` |  |
| `JoinRequestHeader::Deserialize` (46-80) | Codec/Control: `JoinRequestMsg.fromBase` (field parse, inlined) | `JoinRequestMsg.fromBase_toBase`, `JoinRequestMsg.fromBase_sound` |  |

Trivial, skipped: `JoinRequestHeader`, `SetJoinRequestInfo`, `SetRequestedSlots`, `SetSponsorAddress`.

#### `src/types/messages/loramesher/join_request_header.hpp`

2 functions, 1 mirrored. 5 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `IncrementHopCount` (72-72) | none |  | the increment can wrap, no theorem |
| `JoinRequestFieldsSize` (123-128) | Codec/Control: `kJoinRequestFieldsSize` |  |  |

Trivial, skipped: `GetRequestedSlots`, `GetNextHop`, `GetSponsorAddress`, `GetHopCount`, `GetSize`.

#### `src/types/messages/loramesher/join_request_message.cpp`

5 functions, 5 mirrored. 9 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `JoinRequestMessage::Create` (19-30) | Codec/Control: `JoinRequestMsg.Valid` | `JoinRequestMsg.toBase_valid` |  |
| `JoinRequestMessage::CreateFromSerialized` (32-66) | Codec/Base: `BaseMessage.parse` then Codec/Control: `JoinRequestMsg.fromBase` | `JoinRequestMsg.wire_roundtrip`, `JoinRequestMsg.fromBase_sound` |  |
| `JoinRequestMessage::CreateFromBaseMessage` (68-106) | Codec/Control: `JoinRequestMsg.fromBase` | `JoinRequestMsg.fromBase_toBase`, `JoinRequestMsg.fromBase_sound`, `JoinRequestMsg.fromBase_valid` |  |
| `JoinRequestMessage::ToBaseMessage` (140-164) | Codec/Control: `JoinRequestMsg.toBase` | `JoinRequestMsg.toBase_valid`, `fragile_join_request_size_wraps` |  |
| `JoinRequestMessage::Serialize` (166-184) | Codec/Control: `JoinRequestMsg.serialize` | `JoinRequestMsg.serialize_eq`, `JoinRequestMsg.wire_roundtrip`, `layout_join_request` |  |

Trivial, skipped: `JoinRequestMessage`, `GetRequestedSlots`, `GetHopCount`, `GetAdditionalInfo`, `GetSource`, `GetDestination`, `GetHeader`, `GetTotalSize`, `SetRequestedSlots`.

#### `src/types/messages/loramesher/join_response_header.cpp`

3 functions, 2 mirrored. 2 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `JoinResponseHeader::SetJoinResponseInfo` (25-33) | none |  | not modelled |
| `JoinResponseHeader::Serialize` (35-51) | Codec/Control: `JoinResponseMsg.fields` (field layout) | `layout_join_response` |  |
| `JoinResponseHeader::Deserialize` (53-94) | Codec/Control: `JoinResponseMsg.fromBase` (field parse, inlined) | `JoinResponseMsg.fromBase_toBase`, `JoinResponseMsg.fromBase_sound` |  |

Trivial, skipped: `JoinResponseHeader`, `SetTargetAddress`.

#### `src/types/messages/loramesher/join_response_header.hpp`

1 functions, 1 mirrored. 7 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `JoinResponseFieldsSize` (143-150) | Codec/Control: `kJoinResponseFieldsSize` |  |  |

Trivial, skipped: `GetNetworkId`, `GetAllocatedSlots`, `GetStatus`, `GetNextHop`, `GetTargetAddress`, `GetControlSlotIndex`, `GetSize`.

#### `src/types/messages/loramesher/join_response_message.cpp`

5 functions, 5 mirrored. 10 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `JoinResponseMessage::Create` (19-31) | Codec/Control: `JoinResponseMsg.Valid` | `JoinResponseMsg.toBase_valid` |  |
| `JoinResponseMessage::CreateFromSerialized` (33-67) | Codec/Base: `BaseMessage.parse` then Codec/Control: `JoinResponseMsg.fromBase` | `JoinResponseMsg.wire_roundtrip`, `JoinResponseMsg.fromBase_sound` |  |
| `JoinResponseMessage::CreateFromBaseMessage` (69-112) | Codec/Control: `JoinResponseMsg.fromBase` | `JoinResponseMsg.fromBase_toBase`, `JoinResponseMsg.fromBase_sound`, `JoinResponseMsg.fromBase_valid` |  |
| `JoinResponseMessage::ToBaseMessage` (150-179) | Codec/Control: `JoinResponseMsg.toBase` | `JoinResponseMsg.toBase_valid`, `JoinResponseMsg.toBase_eq`, `fragile_join_response_size_wraps` |  |
| `JoinResponseMessage::Serialize` (181-190) | Codec/Control: `JoinResponseMsg.serialize` | `JoinResponseMsg.wire_roundtrip`, `layout_join_response` |  |

Trivial, skipped: `JoinResponseMessage`, `GetNetworkId`, `GetAllocatedSlots`, `GetStatus`, `GetSuperframeInfo`, `GetControlSlotIndex`, `GetSource`, `GetDestination`, `GetHeader`, `GetTotalSize`.

#### `src/types/messages/loramesher/nm_claim_header.hpp`

2 functions, 2 mirrored. 6 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `Serialize` (48-56) | Codec/Control: `NMClaimMsg.fields` (field layout) | `layout_nm_claim` |  |
| `Deserialize` (61-81) | Codec/Control: `NMClaimMsg.fromBase` (field parse, inlined) | `NMClaimMsg.fromBase_toBase`, `NMClaimMsg.fromBase_sound` |  |

Trivial, skipped: `network_id_`, `GetPriority`, `GetNetworkNodeCount`, `GetNetworkId`, `NMClaimFieldsSize`, `GetSize`.

#### `src/types/messages/loramesher/nm_claim_message.hpp`

5 functions, 5 mirrored. 7 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `Create` (32-39) | Codec/Control: `NMClaimMsg` (structure) | `NMClaimMsg.toBase_valid` |  |
| `CreateFromBaseMessage` (47-71) | Codec/Control: `NMClaimMsg.fromBase` | `NMClaimMsg.fromBase_toBase`, `NMClaimMsg.fromBase_sound` |  |
| `CreateFromSerialized` (76-90) | Codec/Base: `BaseMessage.parse` then Codec/Control: `NMClaimMsg.fromBase` | `NMClaimMsg.wire_roundtrip`, `NMClaimMsg.fromBase_sound` |  |
| `ToBaseMessage` (106-117) | Codec/Control: `NMClaimMsg.toBase` | `NMClaimMsg.toBase_valid` |  |
| `Serialize` (119-126) | Codec/Control: `NMClaimMsg.serialize` | `NMClaimMsg.serialize_eq`, `NMClaimMsg.serialize_length`, `NMClaimMsg.wire_roundtrip`, `layout_nm_claim` |  |

Trivial, skipped: `GetPriority`, `GetNetworkNodeCount`, `GetNetworkId`, `GetSource`, `GetHeader`, `GetTotalSize`, `NMClaimMessage`.

#### `src/types/messages/loramesher/routing_table_entry.hpp`

3 functions, 3 mirrored. 1 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `Size` (65-74) | Election/Numbers: `syncBeaconBytes`, Config/Plan: `routingBytes` | `toa_values` |  |
| `Serialize` (82-92) | Codec/Control: `RoutingEntry.write` | `RoutingEntry.write_length`, `RoutingEntry.read_write`, `layout_routing_entry` |  |
| `Deserialize` (100-122) | Codec/Control: `RoutingEntry.read` | `RoutingEntry.read_write`, `RoutingEntry.read_some` |  |

Trivial, skipped: `control_slot_index`.

#### `src/types/messages/loramesher/routing_table_header.cpp`

3 functions, 2 mirrored. 1 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `RoutingTableHeader::SetRoutingTableInfo` (25-33) | none |  | not modelled |
| `RoutingTableHeader::Serialize` (35-51) | Codec/Control: `RoutingMsg.fields` (field layout) | `layout_routing` |  |
| `RoutingTableHeader::Deserialize` (53-93) | Codec/Control: `RoutingMsg.fromBase` (field parse, inlined) | `RoutingMsg.fromBase_toBase`, `RoutingMsg.fromBase_sound` |  |

Trivial, skipped: `RoutingTableHeader`.

#### `src/types/messages/loramesher/routing_table_header.hpp`

1 functions, 1 mirrored. 7 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `RoutingTableFieldsSize` (126-133) | Codec/Control: `kRoutingFieldsSize`, Config/Plan: `routingBytes` |  |  |

Trivial, skipped: `GetNetworkManager`, `GetTableVersion`, `GetEntryCount`, `GetSourceCapabilities`, `GetSourceAllocatedDataSlots`, `GetSourceControlSlotIndex`, `GetSize`.

#### `src/types/messages/loramesher/routing_table_message.cpp`

6 functions, 6 mirrored. 11 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `RoutingTableMessage::CreateFromBaseMessage` (23-88) | Codec/Control: `RoutingMsg.fromBase` | `RoutingMsg.fromBase_toBase`, `RoutingMsg.fromBase_sound` |  |
| `RoutingTableMessage::Create` (90-119) | Codec/Control: `RoutingMsg.Valid` | `RoutingMsg.toBase_valid` |  |
| `RoutingTableMessage::CreateFromSerialized` (121-175) | Codec/Base: `BaseMessage.parse` then Codec/Control: `RoutingMsg.fromBase` | `RoutingMsg.wire_roundtrip`, `RoutingMsg.fromBase_sound` |  |
| `RoutingTableMessage::GetReceptionQualityFor` (213-228) | Routing/Model: `receptionQualityFor` |  |  |
| `RoutingTableMessage::ToBaseMessage` (238-270) | Codec/Control: `RoutingMsg.toBase` | `RoutingMsg.toBase_valid`, `RoutingMsg.payload_length` |  |
| `RoutingTableMessage::Serialize` (272-302) | Codec/Control: `RoutingMsg.serialize` | `RoutingMsg.serialize_eq`, `RoutingMsg.wire_roundtrip`, `layout_routing` |  |

Trivial, skipped: `RoutingTableMessage`, `GetNetworkManager`, `GetTableVersion`, `GetEntries`, `GetSource`, `GetDestination`, `GetHeader`, `GetSourceCapabilities`, `GetSourceAllocatedDataSlots`, `GetSourceControlSlotIndex`, `GetTotalPayloadSize`.

#### `src/types/messages/loramesher/slot_allocation_message.cpp`

4 functions, 0 mirrored. 2 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `SlotAllocationMessage::Create` (24-30) | none |  | the slot allocation frame has no codec model, only its type code |
| `SlotAllocationMessage::CreateFromSerialized` (33-59) | none |  | the slot allocation frame has no codec model, only its type code |
| `SlotAllocationMessage::ToBaseMessage` (66-88) | none |  | the slot allocation frame has no codec model, only its type code |
| `SlotAllocationMessage::Serialize` (90-101) | none |  | the slot allocation frame has no codec model, only its type code |

Trivial, skipped: `SlotAllocationMessage`, `GetTotalSize`.

#### `src/types/messages/loramesher/slot_allocation_message.hpp`

0 functions, 0 mirrored. 5 more are trivial and were skipped.


Trivial, skipped: `GetNetworkId`, `GetAllocatedSlots`, `GetTotalNodes`, `GetSource`, `GetDestination`.

#### `src/types/messages/loramesher/slot_request_message.cpp`

5 functions, 5 mirrored. 2 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `SlotRequestMessage::Create` (16-20) | Codec/Control: `SlotRequestMsg` (structure) | `SlotRequestMsg.toBase_valid` |  |
| `SlotRequestMessage::CreateFromSerialized` (22-40) | Codec/Base: `BaseMessage.parse` then Codec/Control: `SlotRequestMsg.fromBase` | `SlotRequestMsg.wire_roundtrip`, `SlotRequestMsg.fromBase_sound` |  |
| `SlotRequestMessage::CreateFromBaseMessage` (42-59) | Codec/Control: `SlotRequestMsg.fromBase` | `SlotRequestMsg.fromBase_toBase`, `SlotRequestMsg.fromBase_sound` |  |
| `SlotRequestMessage::ToBaseMessage` (66-81) | Codec/Control: `SlotRequestMsg.toBase` | `SlotRequestMsg.toBase_valid`, `SlotRequestMsg.toBase_eq` |  |
| `SlotRequestMessage::Serialize` (83-86) | Codec/Control: `SlotRequestMsg.toBase` then Codec/Base: `BaseMessage.serialize` | `SlotRequestMsg.wire_roundtrip`, `layout_slot_request` |  |

Trivial, skipped: `SlotRequestMessage`, `GetTotalSize`.

#### `src/types/messages/loramesher/slot_request_message.hpp`

0 functions, 0 mirrored. 3 more are trivial and were skipped.


Trivial, skipped: `GetRequestedSlots`, `GetSource`, `GetDestination`.

#### `src/types/messages/loramesher/sync_beacon_header.cpp`

5 functions, 3 mirrored. 2 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `SyncBeaconHeader::SetSyncInfo` (40-58) | none |  | field setter with no check |
| `SyncBeaconHeader::SetForwardingInfo` (60-74) | none |  | field setter |
| `SyncBeaconHeader::CreateForwardedBeacon` (76-87) | Timing/Sync: `forwarded` | `forwarded_hop_no_wrap` |  |
| `SyncBeaconHeader::Serialize` (89-107) | Codec/Control: `SyncBeaconMsg.fields` (field layout) | `layout_sync_beacon`, `SyncBeaconMsg.fields_length` |  |
| `SyncBeaconHeader::Deserialize` (109-151) | Codec/Control: `SyncBeaconMsg.fromBase` (field parse, inlined) | `SyncBeaconMsg.fromBase_toBase`, `SyncBeaconMsg.fromBase_sound`, `defect_sync_beacon_parser_accepts_zero_slot_duration`, `spec_sync_beacon_size_zero_rejected` | the parser accepts a slot duration of 0 (the guard added in this checkout sits in the service) |

Trivial, skipped: `SyncBeaconHeader` x2.

#### `src/types/messages/loramesher/sync_beacon_header.hpp`

3 functions, 1 mirrored. 11 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `AddPropagationDelay` (110-112) | none |  | the addition can wrap, no theorem |
| `IncrementHopCount` (129-129) | none (see Timing/Sync: forwarded) | `forwarded_hop_no_wrap` |  |
| `SyncBeaconFieldsSize` (166-175) | Codec/Control: `kSyncBeaconFieldsSize` | `SyncBeaconMsg.fields_length`, `spec_sync_beacon_payload_size` |  |

Trivial, skipped: `GetNetworkId`, `GetTotalSlots`, `GetSlotDuration`, `GetNetworkManager`, `GetHopCount`, `GetPropagationDelay`, `GetMaxHops`, `GetNodeCount`, `GetSuperframeDuration`, `SetPropagationDelay`, `GetSize`.

#### `src/types/messages/loramesher/sync_beacon_message.cpp`

9 functions, 7 mirrored. 16 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `SyncBeaconMessage::CreateOriginal` (17-40) | Codec/Control: `SyncBeaconMsg.createOriginal`, `SyncBeaconMsg.Valid` | `SyncBeaconMsg.toBase_valid` |  |
| `SyncBeaconMessage::CreateForwarded` (42-60) | Timing/Sync: `forwarded` | `forwarded_hop_no_wrap` | the new delay field of the forwarded beacon |
| `SyncBeaconMessage::CreateFromSerialized` (62-85) | Codec/Base: `BaseMessage.parse` then Codec/Control: `SyncBeaconMsg.fromBase` | `SyncBeaconMsg.wire_roundtrip`, `SyncBeaconMsg.fromBase_sound` |  |
| `SyncBeaconMessage::CreateFromBaseMessage` (87-120) | Codec/Control: `SyncBeaconMsg.fromBase` | `SyncBeaconMsg.fromBase_toBase`, `SyncBeaconMsg.fromBase_sound` |  |
| `SyncBeaconMessage::UpdatePropagationDelay` (153-155) | none |  | not modelled |
| `SyncBeaconMessage::CreateForwardedBeacon` (181-190) | Timing/Sync: `forwarded` | `forwarded_hop_no_wrap` | the new delay field of the forwarded beacon |
| `SyncBeaconMessage::CalculateOriginalTiming` (192-196) | none (see Timing/Sync: estimatedStart) | `sync_estimate_error` |  |
| `SyncBeaconMessage::ToBaseMessage` (202-228) | Codec/Control: `SyncBeaconMsg.toBase` | `SyncBeaconMsg.toBase_valid`, `SyncBeaconMsg.toBase_eq` |  |
| `SyncBeaconMessage::Serialize` (230-243) | Codec/Control: `SyncBeaconMsg.serialize` | `SyncBeaconMsg.serialize_eq`, `SyncBeaconMsg.serialize_length`, `SyncBeaconMsg.wire_roundtrip`, `layout_sync_beacon` |  |

Trivial, skipped: `SyncBeaconMessage`, `GetNetworkId`, `GetTotalSlots`, `GetSlotDuration`, `GetNetworkManager`, `GetSuperframeDuration`, `GetHopCount`, `GetPropagationDelay`, `GetMaxHops`, `GetNodeCount`, `GetSource`, `GetDestination`, `GetHeader`, `GetTotalSize`, `IsOriginalBeacon`, `Print`.

#### `src/types/messages/message_type.hpp`

4 functions, 1 mirrored. 4 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `GetMainType` (71-73) | none (bit masks inlined in Codec/Base: isValidType) |  |  |
| `GetSubtype` (81-83) | none (same) |  |  |
| `CreateType` (132-135) | none |  | not modelled |
| `IsValidType` (143-161) | Codec/Base: `isValidType` | `defined_types_valid`, `valid_type_count`, `spec_type_space` |  |

Trivial, skipped: `IsDataMessage`, `IsControlMessage`, `IsRoutingMessage`, `IsSystemMessage`.

#### `src/types/messages/ping_pong/ping_pong_header.cpp`

3 functions, 0 mirrored. 2 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `PingPongHeader::SetPingPongInfo` (22-36) | none |  | the PingPong protocol is not modelled |
| `PingPongHeader::Serialize` (38-50) | none |  | the PingPong protocol is not modelled |
| `PingPongHeader::Deserialize` (52-88) | none |  | the PingPong protocol is not modelled |

Trivial, skipped: `PingPongHeader`, `IsValidSubtype`.

#### `src/types/messages/ping_pong/ping_pong_header.hpp`

1 functions, 0 mirrored. 4 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `PingPongFieldsSize` (102-105) | none |  | the PingPong protocol is not modelled |

Trivial, skipped: `GetSubtype`, `GetSequenceNumber`, `GetTimestamp`, `GetSize`.

#### `src/types/messages/ping_pong/ping_pong_message.cpp`

4 functions, 0 mirrored. 10 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `PingPongMessage::Create` (17-34) | none |  | the PingPong protocol is not modelled |
| `PingPongMessage::CreateFromSerialized` (36-57) | none |  | the PingPong protocol is not modelled |
| `PingPongMessage::ToBaseMessage` (96-120) | none |  | the PingPong protocol is not modelled |
| `PingPongMessage::Serialize` (122-131) | none |  | the PingPong protocol is not modelled |

Trivial, skipped: `PingPongMessage`, `SetInfo`, `GetSubtype`, `GetSequenceNumber`, `GetTimestamp`, `GetSource`, `GetDestination`, `GetHeader`, `CalculateRTT`, `GetTotalSize`.

#### `src/utils/byte_operations.h`

11 functions, 8 mirrored. 4 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `CheckAvailable` (32-38) | none (folded into every Codec/Bytes reader as the `Option` result) | `r8_some`, `r16_some` |  |
| `WriteUint16` (70-76) | Codec/Bytes: `w16` | `w16_length`, `r16_w16`, `w16_inj` |  |
| `WriteUint32` (83-91) | Codec/Bytes: `w32` | `w32_length`, `r32_w32`, `w32_inj` |  |
| `WriteUint8` (97-102) | Codec/Bytes: `w8` | `w8_length` |  |
| `WriteBytes` (109-115) | none (list append in the model) |  |  |
| `ReadUint16` (147-156) | Codec/Bytes: `r16` | `r16_w16`, `r16_some` |  |
| `ReadUint8` (162-168) | Codec/Bytes: `r8` | `r8_cons`, `r8_some` |  |
| `ReadUint32` (175-186) | Codec/Bytes: `r32` | `r32_w32`, `r32_some` |  |
| `ReadBytes` (193-204) | Codec/Bytes: `rBytes` | `rBytes_append`, `rBytes_some` |  |
| `ReadBytesAsSpan` (212-221) | Codec/Bytes: `rBytes` | `rBytes_append`, `rBytes_some` |  |
| `Skip` (228-237) | none |  | not modelled |

Trivial, skipped: `getOffset` x2, `getBytesLeft`, `hasMore`.

No function body (declarations, constants or types only): `src/types/messages/loramesher/data_message.hpp`, `src/types/messages/loramesher/join_request_message.hpp`, `src/types/messages/loramesher/join_response_message.hpp`, `src/types/messages/loramesher/routing_table_message.hpp`, `src/types/messages/loramesher/sync_beacon_message.hpp`, `src/types/messages/ping_pong/ping_pong_message.hpp`.

### Persistence, power, address


#### `src/types/power/power_types.hpp`

2 functions, 2 mirrored. 0 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `SleepClockAllowanceMs` (91-99) | Persist/Config: `sleepClockAllowanceMs` | `sleep_budget`, `note_sleep_clock_inside_data_band` |  |
| `WakeMarginMs` (109-116) | Persist/Config: `wakeMarginMs` | `wakeMargin_exact`, `deepSleepLength_sound` |  |

#### `src/types/power/sleep_clock_calibration.hpp`

5 functions, 3 mirrored. 4 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `ToRealMs` (72-74) | Persist/Restore: `toRealMs` | `toRealMs_exact`, `toRealMs_zero_ppm` |  |
| `ToClockMs` (79-81) | none |  | the inverse conversion is not mirrored |
| `AddSample` (91-108) | none (range kept as Persist/ResumeProofs: WellFormed) |  | the calibration arithmetic |
| `ClockRate` (118-120) | Persist/Restore: `clockRate` | `clockRate_range` |  |
| `RoundedDivide` (122-124) | Persist/Restore: `roundedDivide` | `toRealMs_exact` |  |

Trivial, skipped: `GetPpm`, `GetSamples`, `IsCalibrated`, `operator==`.

#### `src/types/storage/i_state_store.hpp`

0 functions, 0 mirrored. 1 more are trivial and were skipped.


Trivial, skipped: `AllowsFrequentWrites`.

#### `src/types/storage/memory_state_store.hpp`

3 functions, 0 mirrored. 1 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `Save` (24-29) | none |  | test store |
| `Load` (31-34) | none |  | not modelled |
| `Clear` (36-39) | none |  | not modelled |

Trivial, skipped: `GetSaveCount`.

#### `src/types/storage/network_snapshot.hpp`

0 functions, 0 mirrored. 2 more are trivial and were skipped.


Trivial, skipped: `operator==` x2.

#### `src/types/storage/nvs_state_store.cpp`

3 functions, 0 mirrored. 1 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `NvsStateStore::Save` (20-34) | none |  | flash write, hardware side |
| `NvsStateStore::Load` (36-52) | none |  | flash read |
| `NvsStateStore::Clear` (54-63) | none |  | not modelled |

Trivial, skipped: `NvsStateStore`.

#### `src/types/storage/nvs_state_store.hpp`

0 functions, 0 mirrored. 1 more are trivial and were skipped.


Trivial, skipped: `AllowsFrequentWrites`.

#### `src/types/storage/resume_snapshot.hpp`

0 functions, 0 mirrored. 6 more are trivial and were skipped.


Trivial, skipped: `operator==` x6.

#### `src/types/storage/resume_snapshot_codec.cpp`

18 functions, 17 mirrored. 4 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `FloatBits` (55-59) | Persist/Resume: `Timing` | `gain_resume_after_reset`, `resumeClock_clock_restarted`, `resumeClock_bound`, `resumeClock_tick_exact` |  |
| `FloatFromBits` (61-65) | Persist/Resume: `Timing` | `gain_resume_after_reset`, `resumeClock_clock_restarted`, `resumeClock_bound`, `resumeClock_tick_exact` |  |
| `WriteLinkStats` (67-84) | Persist/Resume: `wStats` | `pStats_wStats` |  |
| `EncodeLinkStats` (88-93) | none |  | float to fixed point conversion |
| `ReadLinkStats` (140-162) | Persist/Resume: `pStats` | `pStats_wStats` |  |
| `RouteSize` (164-173) | Persist/ResumeFacts: `routeSize` | `wRoute_length` |  |
| `WriteRoute` (175-205) | Persist/Resume: `routeFlags`, Persist/Resume: `wRoute` | `wRoute_length`, `pRoute_wRoute` |  |
| `ReadRoute` (207-245) | Persist/Resume: `pRoute` | `pRoute_wRoute` |  |
| `WriteSleepClock` (247-251) | Persist/Resume: `wClock` | `pClock_wClock` |  |
| `ReadSleepClock` (253-261) | Persist/Resume: `ppmOk` | `clockRate_range`, `toRealMs_exact`, `pMember_wMember` |  |
| `PendingReliableSize` (263-271) | Persist/ResumeFacts: `pendingSize` | `wPending_length`, `resumeEncodedSize_le` |  |
| `WritePendingReliable` (273-303) | Persist/Resume: `wPending` | `wPending_length`, `pPending_wPending` |  |
| `ReadPendingReliable` (305-340) | Persist/Resume: `pPending` | `pPending_wPending` |  |
| `IsValidPendingReliable` (343-363) | Persist/Resume: `isValidPending` | `pPending_wPending` |  |
| `ResumeSnapshotCodec::EncodedSize` (367-381) | Persist/ResumeFacts: `resumeEncodedSize` | `encodeResume_length`, `resumeEncodedSize_le` |  |
| `ResumeSnapshotCodec::IsValid` (391-472) | Persist/Resume: `isValidResume` | `decodeResume_isValid`, `valid_table_sizes`, `valid_superframe`, `valid_member_no_reservations` |  |
| `ResumeSnapshotCodec::Encode` (474-561) | Persist/Resume: `encodeResume`, `wBody` | `encodeResume_length`, `encodeResume_isSome`, `resumeEncodedSize_le`, `defect_rtc_budget_fifty_neighbours` |  |
| `ResumeSnapshotCodec::Decode` (563-710) | Persist/Resume: `decodeResume`, `pResume` | `decodeResume_encodeResume`, `decodeResume_isValid`, `pResume_payload` | no theorem that every malformed blob is rejected, only the round trip and validity of what is accepted |

Trivial, skipped: `IsKnownSlotType`, `HasLinkHistory`, `HasPathRtt`, `HasMagic`.

#### `src/types/storage/rtc_state_store.cpp`

4 functions, 2 mirrored. 0 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `ResetKeepsRtcMemory` (34-37) | Persist/Defects: `ResetReason` |  |  |
| `RtcStateStore::Save` (41-51) | none | `defect_rtc_budget_fifty_neighbours` | the write to RTC memory |
| `RtcStateStore::Load` (53-62) | Persist/Defects: `rtcLoad` | `defect_stale_blob_after_refused_load`, `fixed_stale_blob_after_refused_load` |  |
| `RtcStateStore::Clear` (64-68) | none (used by Persist/Defects: restoreStoreFixed) |  |  |

#### `src/types/storage/snapshot_codec.cpp`

6 functions, 6 mirrored. 0 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `IsUnicast` (21-23) | Persist/Snapshot: `isUnicastCodec` | `defect_snapshot_accepts_group_address` |  |
| `SnapshotCodec::EncodedSize` (27-30) | Persist/Snapshot: `encodedSize` | `encode_length`, `encode_fits_rtc` |  |
| `SnapshotCodec::IsValid` (32-61) | Persist/Snapshot: `isValid`, `resLoop` | `decode_isValid`, `capture_valid`, `defect_snapshot_accepts_group_address`, `fixed_snapshot_accepts_group_address` |  |
| `SnapshotCodec::Encode` (63-90) | Persist/Snapshot: `encode` | `encode_length`, `decode_encode` |  |
| `SnapshotCodec::Decode` (92-140) | Persist/Snapshot: `decode`, `decodeRaw` | `decode_encode`, `decode_isValid`, `truncated_rejected`, `extended_rejected` |  |
| `SnapshotCodec::Crc32` (142-151) | Persist/Bytes: `crc32` | `crc32_check_value` |  |

#### `src/utils/address_generator.cpp`

6 functions, 6 mirrored. 1 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `AddressGenerator::GenerateFromHardwareId` (18-105) | Persist/Address: `generate`, `adjust` | `generate_unicast`, `generate_deterministic`, `legacy_collision_example` |  |
| `AddressGenerator::GenerateFallback` (107-144) | Persist/Address: `generateFallback`, `fallbackLoop` | `generateFallback_unicast` |  |
| `AddressGenerator::IsValidAddress` (146-160) | Persist/Address: `isValidAddress` | `isValidAddress_of_unicast` |  |
| `AddressGenerator::FoldToUnicastRange` (162-169) | Persist/Address: `foldToUnicast` | `foldToUnicast_unicast`, `fold_collision`, `fold_four_to_one` |  |
| `AddressGenerator::CalculateCRC16` (175-193) | Persist/Address: `crc16` |  |  |
| `AddressGenerator::CalculateFNV1a` (195-208) | Persist/Address: `fnv1a` |  |  |

Trivial, skipped: `GetLastGenerationSource`.

#### `src/utils/address_generator.hpp`

0 functions, 0 mirrored. 1 more are trivial and were skipped.


Trivial, skipped: `restrict_to_unicast_range`.

No function body (declarations, constants or types only): `src/types/storage/resume_snapshot_codec.hpp`, `src/types/storage/rtc_state_store.hpp`, `src/types/storage/snapshot_codec.hpp`.

### Configuration


#### `src/types/configurations/loramesher_configuration.cpp`

1 functions, 0 mirrored. 8 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `Config::Validate` (61-76) | none |  | calls the three validators (not mirrored) |

Trivial, skipped: `Config`, `setPinConfig`, `setRadioConfig`, `setProtocolConfig`, `setSleepDuration`, `setDeepSleepEnabled`, `CreateDefault`, `IsValid`.

#### `src/types/configurations/loramesher_configuration.hpp`

0 functions, 0 mirrored. 7 more are trivial and were skipped.


Trivial, skipped: `getPinConfig`, `getRadioConfig`, `getProtocolConfig`, `getSleepDuration`, `getDeepSleepEnabled`, `getAutoAddressFromHardware`, `setAutoAddressFromHardware`.

#### `src/types/configurations/pin_configuration.cpp`

1 functions, 0 mirrored. 7 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `PinConfig::Validate` (54-65) | none |  | hardware configuration |

Trivial, skipped: `PinConfig`, `setNss`, `setReset`, `setDio0`, `setDio1`, `CreateDefault`, `IsValid`.

#### `src/types/configurations/pin_configuration.hpp`

0 functions, 0 mirrored. 11 more are trivial and were skipped.


Trivial, skipped: `getNss`, `getReset`, `getDio0`, `getDio1`, `getSck`, `getMiso`, `getMosi`, `setSck`, `setMiso`, `setMosi`, `HasCustomSpiPins`.

#### `src/types/configurations/protocol_configuration.hpp`

7 functions, 3 mirrored. 78 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `Validate` (74-74) | none |  | base class validator |
| `Validate` (154-165) | none |  | PingPong validator |
| `ApplySfDerivedDefaults` (330-334) | Persist/Config: `maxPacketSizeForSf` (called function) | `maxPacketSizeForSf_range` | the rule for when the default replaces the user value |
| `Validate` (663-694) | Persist/Config: `accepted`, Slots/Config: `configFits` | `defect_validator_accepts_degenerate`, `fixed_validator_accepts_degenerate`, `defect_accepted_config_overflows_superframe`, `fixed_validated_config_fits` | the validator checks few fields, see the persist report D4 |
| `ValidateDeepSleepPolicy` (697-715) | Persist/Config: `deepSleepAccepted` |  |  |
| `ProtocolConfig` (793-812) | none |  | configuration builder |
| `Validate` (965-970) | none |  | dispatch to the active protocol validator |

Trivial, skipped: `getNodeAddress` x2, `setNodeAddress` x2, `IsValid` x4, `retry_count_`, `getProtocolType` x3, `getDefaultTimeout`, `setDefaultTimeout`, `getRetryCount`, `setRetryCount`, `wake_up_guard_ms_`, `getHelloInterval`, `setHelloInterval`, `getRouteTimeout`, `setRouteTimeout`, `getMaxHops`, `setMaxHops`, `getMaxPacketSize`, `setMaxPacketSize`, `IsMaxPacketSizeUserSet`, `getDefaultDataSlots`, `setDefaultDataSlots`, `getJoiningTimeout`, `setJoiningTimeout`, `getMaxNetworkNodes`, `setMaxNetworkNodes`, `getMaxDataSlots`, `setMaxDataSlots`, `getGuardTime`, `setGuardTime`, `getWakeUpGuardTime`, `setWakeUpGuardTime`, `getTargetDutyCycle`, `setTargetDutyCycle`, `getMinSleepFraction`, `setMinSleepFraction`, `getLogRoutingCapabilities`, `setLogRoutingCapabilities`, `getChurnMarginSlots`, `setChurnMarginSlots`, `getLinkQualityEwmaAlpha`, `setLinkQualityEwmaAlpha`, `getConsecutiveMissedForInactivation`, `setConsecutiveMissedForInactivation`, `getMinConsecutiveForReactivation`, `setMinConsecutiveForReactivation`, `getNodeRole`, `setNodeRole`, `getPrepareSleepCallback`, `getWakeUpCallback`, `getNodeCapabilities`, `setPrepareSleepCallback`, `setWakeUpCallback`, `setNodeCapabilities`, `setStateStore`, `getStateStore`, `setDeepSleepPolicy`, `getDeepSleepPolicy`, `getSyncBeaconSubslotConfig`, `setSyncBeaconSubslotConfig`, `getDiscoverySubslotConfig`, `setDiscoverySubslotConfig`, `config_` x3, `operator=` x2, `setPingPongConfig`, `setLoRaMeshConfig`, `getPingPongConfig`, `getLoRaMeshConfig`, `CreateDefault`.

#### `src/types/configurations/radio_configuration.cpp`

4 functions, 1 mirrored. 16 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `RadioConfig::setCurrentLimit` (113-123) | none |  | radio configuration |
| `RadioConfig::GetMaxPacketSizeForSf` (125-159) | Persist/Config: `maxPacketSizeForSf`, Config/Radio: `sfPacketCap` | `maxPacketSizeForSf_range`, `cap_table`, `cap_matches_numbers` |  |
| `RadioConfig::RecommendedCurrentLimit` (161-184) | none |  | hardware side |
| `RadioConfig::Validate` (200-220) | none |  | the radio validator is not mirrored |

Trivial, skipped: `RadioConfig`, `setFrequency`, `setSpreadingFactor`, `setBandwidth`, `setCodingRate`, `setPower`, `CreateDefaultSx1276`, `CreateDefaultSx1278`, `CreateDefaultSx1262`, `CreateDefaultSx1268`, `getRadioTypeString`, `setSyncWord`, `setCRC`, `setPreambleLength`, `setTcxoVoltage`, `IsValid`.

#### `src/types/configurations/radio_configuration.hpp`

0 functions, 0 mirrored. 13 more are trivial and were skipped.


Trivial, skipped: `getRadioType`, `getFrequency`, `getSpreadingFactor`, `getBandwidth`, `getCodingRate`, `getSyncWord`, `getPower`, `getPreambleLength`, `getCRC`, `getTcxoVoltage`, `getCurrentLimit`, `IsCurrentLimitAuto`, `setRadioType`.

### Time and air time helpers


#### `src/utils/lora_airtime.hpp`

2 functions, 2 mirrored. 0 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `ShouldEnableLdro` (18-25) | Timing/Airtime: `shouldEnableLdro` | `ldro_rule_matches` |  |
| `CalculateTimeOnAirMs` (43-78) | Timing/Airtime: `calculateTimeOnAirMs` | `airtime_matches_exact`, `airtime_within_half_ms`, `airtime_underestimate_example`, `spec_9_3_table_mismatch` | checked on the 18,432 settings of the grid, with a model of 32-bit floats |

#### `src/utils/time_utils.hpp`

2 functions, 2 mirrored. 0 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `TimeReached` (19-21) | Timing/Clock: `timeReached` | `timeReached_iff`, `timeReached_shift`, `timeReached_across_wrap` |  |
| `WrapToPeriod` (30-42) | Timing/Clock: `wrapToPeriod` | `wrapToPeriod_bound`, `wrapToPeriod_congr`, `wrapToPeriod_tests`, `wrapToPeriod_odd_note` |  |

### Other protocol code and public API


#### `src/loramesher.cpp`

21 functions, 2 mirrored. 24 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `LoraMesher::Initialize` (26-44) | none |  | public API wrapper that forwards to the protocol |
| `LoraMesher::InitializeProtocol` (46-75) | none |  | public API wrapper that forwards to the protocol |
| `LoraMesher::Start` (77-106) | none |  | public API wrapper that forwards to the protocol |
| `LoraMesher::Stop` (108-131) | none |  | public API wrapper that forwards to the protocol |
| `LoraMesher::SendMessage` (133-155) | none |  | public API wrapper that forwards to the protocol |
| `LoraMesher::Send` (163-188) | none |  | public API wrapper that forwards to the protocol |
| `LoraMesher::SendBroadcast` (190-203) | none |  | public API wrapper that forwards to the protocol |
| `LoraMesher::SetDataCallback` (223-234) | none |  | public API wrapper that forwards to the protocol |
| `LoraMesher::SendReliable` (236-248) | none |  | public API wrapper that forwards to the protocol |
| `LoraMesher::SendGroup` (250-271) | none |  | public API wrapper that forwards to the protocol |
| `LoraMesher::JoinGroup` (273-280) | none |  | public API wrapper that forwards to the protocol |
| `LoraMesher::LeaveGroup` (282-289) | none |  | public API wrapper that forwards to the protocol |
| `LoraMesher::SetNodeRole` (325-336) | none |  | public API wrapper that forwards to the protocol |
| `LoraMesher::GetClosestNodeByCapability` (362-403) | none |  | search over the routing table copy |
| `LoraMesher::SaveState` (437-444) | none |  | public API wrapper that forwards to the protocol |
| `LoraMesher::GetRoutingTable` (460-489) | none |  | public API wrapper that forwards to the protocol |
| `LoraMesher::GetNetworkStatus` (491-515) | none |  | public API wrapper that forwards to the protocol |
| `LoraMesher::GetSlotTable` (518-526) | none |  | public API wrapper that forwards to the protocol |
| `LoraMesher::OnRadioEvent` (561-598) | none |  | hand-over of a radio event to the active protocol |
| `LoraMesher::GenerateAddressFromHardware` (600-620) | Persist/Address: `generate` (called function) | `generate_unicast` |  |
| `LoraMesher::ResolveNodeAddress` (622-662) | Persist/Address: `generate`, `generateFallback` (called functions) | `generate_unicast`, `generateFallback_unicast` | the choice between configured, hardware and fallback address |

Trivial, skipped: `LoraMesher`, `~LoraMesher`, `GetNodeAddress`, `IsReadyToSend` x2, `IsMemberOfGroup`, `GetGroups`, `SetDeliveryCallback`, `SetDataCallbackEx`, `SetNodeCapabilities`, `GetNodeRole`, `GetNodeCapabilities` x2, `GetClosestGateway`, `GetTimeUntilNextDataSlot`, `GetDataSlotsPerSuperframe`, `GetSuperframeDuration`, `GetNetworkId`, `GetTxQueueSize`, `GetRxQueueSize`, `GetActiveProtocolType`, `GetPingPongProtocol`, `GetLoRaMeshProtocol` x2.

#### `src/protocols/ping_pong_protocol.cpp`

12 functions, 0 mirrored. 4 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `PingPongProtocol::Start` (32-51) | none |  | the PingPong protocol is not modelled |
| `PingPongProtocol::Stop` (53-80) | none |  | the PingPong protocol is not modelled |
| `PingPongProtocol::Init` (82-170) | none |  | the PingPong protocol is not modelled |
| `PingPongProtocol::MessageProcessTaskFunction` (177-214) | none |  | the PingPong protocol is not modelled |
| `PingPongProtocol::TimeoutCheckTaskFunction` (216-240) | none |  | the PingPong protocol is not modelled |
| `PingPongProtocol::ProcessReceivedRadioEvent` (242-297) | none |  | the PingPong protocol is not modelled |
| `PingPongProtocol::SendMessage` (299-309) | none |  | the PingPong protocol is not modelled |
| `PingPongProtocol::SendPing` (311-346) | none |  | the PingPong protocol is not modelled |
| `PingPongProtocol::CheckTimeouts` (348-389) | none |  | the PingPong protocol is not modelled |
| `PingPongProtocol::SendPong` (391-407) | none |  | the PingPong protocol is not modelled |
| `PingPongProtocol::ProcessPing` (409-412) | none |  | the PingPong protocol is not modelled |
| `PingPongProtocol::ProcessPong` (414-452) | none |  | the PingPong protocol is not modelled |

Trivial, skipped: `PingPongProtocol`, `~PingPongProtocol`, `GetNextSequenceNumber`, `GetCurrentTimestamp`.

#### `src/protocols/protocol_manager.cpp`

6 functions, 0 mirrored. 2 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `ProtocolManager::CreateProtocol` (17-57) | none |  | protocol creation and start (not modelled) |
| `ProtocolManager::CreateProtocolWithConfig` (59-139) | none |  | protocol creation and start (not modelled) |
| `ProtocolManager::ConfigureProtocol` (141-202) | none |  | protocol creation and start (not modelled) |
| `ProtocolManager::InitAllProtocols` (212-231) | none |  | protocol creation and start (not modelled) |
| `ProtocolManager::StartAllProtocols` (233-249) | none |  | protocol creation and start (not modelled) |
| `ProtocolManager::StopAllProtocols` (251-267) | none |  | protocol creation and start (not modelled) |

Trivial, skipped: `Create`, `GetProtocol`.

#### `src/protocols/protocol_manager.hpp`

0 functions, 0 mirrored. 1 more are trivial and were skipped.


Trivial, skipped: `GetProtocolAs`.

#### `src/types/error_codes/loramesher_error_codes.hpp`

0 functions, 0 mirrored. 3 more are trivial and were skipped.


Trivial, skipped: `GetInstance`, `name`, `message`.

#### `src/types/error_codes/result.hpp`

4 functions, 0 mirrored. 12 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `GetErrorMessage` (98-110) | none |  | error type helper |
| `AddError` (118-121) | none |  | error type helper |
| `MergeErrors` (150-156) | none |  | error type helper |
| `AsErrorCode` (163-166) | none |  | error type helper |

Trivial, skipped: `Result` x3, `IsSuccess`, `getErrorCode`, `GetAllErrorCodes`, `HasError`, `GetErrorCount`, `bool`, `Success`, `Error`, `InvalidArgument`.

#### `src/types/hardware/i_hardware_manager.hpp`

0 functions, 0 mirrored. 2 more are trivial and were skipped.


Trivial, skipped: `getSpreadingFactor`, `getBandwidth`.

#### `src/types/protocols/protocol.hpp`

0 functions, 0 mirrored. 2 more are trivial and were skipped.


Trivial, skipped: `GetProtocolType`, `GetNodeAddress`.

#### `src/types/radio/radio.hpp`

0 functions, 0 mirrored. 3 more are trivial and were skipped.


Trivial, skipped: `Standby`, `setCurrentLimit`, `SetLocalAddress`.

#### `src/types/radio/radio_event.hpp`

4 functions, 0 mirrored. 15 more are trivial and were skipped.

| Function (lines) | Lean mirror | Theorems | Not covered |
|---|---|---|---|
| `CreateReceivedEvent` (224-231) | none |  | radio event container |
| `CreateTransmittedEvent` (241-246) | none |  | radio event container |
| `CreateReceivedTimeoutEvent` (255-258) | none |  | radio event container |
| `CreateTransmittedTimeoutEvent` (267-271) | none |  | radio event container |

Trivial, skipped: `timestamp_` x2, `RadioEvent`, `operator=`, `getType`, `getMessage`, `TakeMessage`, `setRssi`, `getRssi`, `setSnr`, `getSnr`, `setTimestamp`, `getTimestamp`, `HasMessage`, `EventTypeToString`.

No function body (declarations, constants or types only): `src/protocols/ping_pong_protocol.hpp`, `src/types/application/application_types.hpp`, `src/types/node_capabilities.hpp`, `src/types/radio/radio_state.hpp`.

### Hardware abstraction and operating system layer, by name only

None of these files has a Lean mirror. The model treats the radio as "a frame of N bytes takes the computed time on air and is received or lost", and the operating system as a tick counter of 32 bits plus a source of random numbers.

| File | Function bodies | What it holds |
|---|---|---|
| `src/hardware/hardware_manager.cpp`, `hardware_manager.hpp` | 22 | `Initialize`, `Start`, `Stop`, `SendMessage`, `StartReceive`, `getTimeOnAir`, `updateRadioConfig`, `ValidateConfiguration`, accessors |
| `src/hardware/radiolib/radiolib_radio.cpp`, `radiolib_radio.hpp` | 42 | `Begin`, `Configure`, `Send`, `StartReceive`, `Sleep`, `HandleInterrupt`, `HandleInterruptStatic`, `ProcessEvents`, `RefreshToACache`, `CheckTimeOnAirConsistency`, `getTimeOnAir`, radio setters and getters |
| `src/hardware/radiolib/radiolib_modules/radiolib_module_base.hpp` | 42 | `Begin`, `ModemBegin`, `InitializeHardware`, `Configure`, `Send`, `readData`, `StartReceive`, `Standby`, `Sleep`, `ApplyCrc`, `ApplyCurrentLimit`, radio setters and getters |
| `src/hardware/radiolib/radiolib_modules/sx1262.hpp`, `sx1268.hpp`, `sx1276.hpp`, `sx1278.hpp`, `radio_lib_code_errors.hpp` | 1 | chip bindings, `ConvertStatus` |
| `src/hardware/hal.hpp`, `hal_factory.hpp`, `arduino/arduino_hal.hpp`, `native/native_hal.hpp` | 11 | `millis`, `delay`, `getSPI`, `GetHardwareUniqueId`, `createHal` |
| `src/hardware/SPIMock.cpp`, `SPIMock.hpp` | 10 | SPI stub for native builds |
| `src/os/rtos.hpp`, `rtos.cpp` | 7 | RTOS interface, `ContinueTickCountFrom`, `DeepSleep`, `GetPersistentTimeUs`, `registerClassISR` |
| `src/os/rtos_freertos.hpp` | 43 | `CreateTask`, `DeleteTask`, `SuspendTask`, `ResumeTask`, `CreateQueue`, `SendToQueue`, `SendToQueueISR`, `ReceiveFromQueue`, semaphores, `NotifyTask`, `NotifyTaskFromISR`, `WaitForNotify`, `LightSleep`, `DeepSleep`, `GetRandom`, `ShouldStopOrPause`, `delay` |
| `src/os/rtos_mock.hpp` | 99 | the same interface for native tests, with virtual time |
| `src/os/task_run_gate.hpp` | 19 | `RequestRun`, `RequestPark`, `RequestExit`, `Park`, `WaitParked`, `WaitExited`, `WaitForDeletion`, `ShouldExit`, `SignalExited` |
| `src/os/freertos_hooks.cpp`, `os_port.hpp`, `src/config/system_config.hpp`, `task_config.hpp` | 0 | hooks and constants |
| `src/mocks/mock_radio.cpp` and helpers | 35 | radio mock for tests |

Two functions of this layer carry protocol-relevant arithmetic that the model takes on trust. `RadioLibRadio::getTimeOnAir` with `RefreshToACache` and `CheckTimeOnAirConsistency` is the time on air the protocol really uses at run time, while the model checks `utils::CalculateTimeOnAirMs`. `ContinueTickCountFrom` and `GetPersistentTimeUs` are the clock the deep sleep resume relies on.

### The fifteen most important unmirrored functions

Ranked by how much protocol behaviour depends on them. "Unmirrored" includes functions of which the model keeps only a state effect or a called helper.

1. `LoRaMeshProtocol::ProtocolTaskFunction` (`lora_mesh_protocol.cpp` 993-1257). The main task loop. The model has its state effects as separate events (`taskTick`, `discoveryTimeout`). The loop, its waits and the order of work inside one wake-up have no model. Every liveness question about the node passes through it.
2. `LoRaMeshProtocol::ProcessSlotMessages` (1518-1677). Decides what is sent or received in each slot type. Pieces are mirrored (`txSlot`, `canFitInSlot`). The function as a whole has no mirror.
3. `NetworkService::HandleSuperframeStart` (`network_service.cpp` 3445-3571). Three of its effects are mirrored in three folders that do not import each other. The order and interaction inside one call are unchecked.
4. `NetworkService::ProcessSyncBeacon` (3112-3428). The model keeps the state effect, the rate limiter and the timing call. Sponsor selection, missed-beacon counters, hop count and node count updates have no mirror.
5. `NetworkService::ForwardJoinRequest`, `ForwardJoinResponseToSponsoredNode`, `ForwardJoinResponse` (3650-3875). The whole multi-hop join through a sponsor. The join model is one hop from the manager.
6. `NetworkService::HandleDiscoverySlotStart`, `ScheduleJoinAttempt`, `DrawJoinBackoff` (3573-3588, 1136-1152). When a join request is sent and how long a rejected node waits. Any claim that a join terminates rests on these.
7. `SuperframeService::UpdateTaskFunction` and `NotifyUpdateTask` (`superframe_service.cpp` 734-828, 931-982). The second task of the protocol. One iteration is mirrored (`step`). The wait and the notification are a concurrency question.
8. `LoRaMeshProtocol::ProcessRadioEvents`, `DrainRadioEventQueue`, `NotifyProtocolTask` (1259-1337, 2113-2164). The hand-over of received frames from the radio task to the protocol task.
9. `ReliableDelivery::OnAck` (`reliable_delivery.cpp` 136-166). The acknowledgement path of the reliable engine. Only the entry match (`findEntry`) is mirrored.
10. `ReliableMessaging::SendGroupReliable`, `ComputeGroupWindow`, `CloseExpiredGroupWindows`, `ReliableDelivery::RecordResponder`, `CloseGroup`. Reliable group delivery on the sender side.
11. `NetworkService::PruneControlSlotReservations`, `FindReservedControlSlot`, `GetHighestReservedControlSlot` (1056-1096). The reservation list after a warm restart is a third source of used control slots that the slot model does not have.
12. `NetworkService::MakeSlotContext`, `GetMaxHopsFromRoutingTable`, `GetHopDistanceToNM`. They compute the inputs of the slot plan. The exclusion theorems assume that all nodes hold the same inputs and nothing checks how each node derives them.
13. `NetworkService::ProcessSlotRequest`, `ProcessSlotAllocation`, `SendSlotRequest`, `BroadcastSlotAllocation` (2695-2874) and `slot_allocation_message.cpp`. The slot request path has no model beyond the request frame codec.
14. `DistanceVectorRoutingTable::AddNode`, `UpdateNode`, `RemoveNode`, `SetMaxNodes`. Direct edits of the table outside a routing message. The table invariants (`process_noSelf`, `process_withinCap`) are proven only for the message path.
15. `NetworkService::CaptureResumeSnapshot`, `ApplyResumeSnapshot`, `ReliableMessaging::CaptureResumeState`, `ApplyResumeState`, `ReliableDelivery::Restore`, `DeliveryWindows::RestoreStreams`. The codec of the deep sleep blob is proven to round trip. The copy from the live services into the blob and back has no mirror.

Just below this list: the parsers `NetworkNodeRoute::Deserialize`, `Superframe::Deserialize` and `SlotAllocation::Deserialize` (no proof of any kind), the validators `Superframe::Validate`, `RadioConfig::Validate` and `SubslotScheduler::ValidateConfig`, the subslot hash `SubslotScheduler::MixAddressFrame`, and the sleep entry functions `SleepThroughSleepRun` and `TryDeepSleep` as sequences.

## 2. Coverage map, from the property side

Each row is a question a protocol designer asks. The status is one of four:
**any size** (proven for every input or every network size, under the hypotheses listed),
**bounded** (proven for a small or fixed instance), **examples** (checked on concrete inputs
only), **not modelled**.

| # | Question | Status | Theorems | What is missing |
|---|---|---|---|---|
| 1 | No two transmitters in one control or data slot | any size, under hypotheses | `Slots.tx_exclusion`, `Slots.nm_follower_exclusion`, new `Compose.superframe_exclusive` (a list of nodes of any length) | Hypothesis H1: every node holds the three beacon values of the superframe (`Slots.fragile_stale_depth_control_collision` shows what happens otherwise). Hypothesis: distinct control indices. Sync beacon slots are shared on purpose by nodes of one hop layer (`Slots.sync_tx_same_hop`), separation there rests on subslots. Discovery slots are slotted ALOHA, collisions are expected. A node that acts in a slot late (section 3c, C2) is outside the model |
| 2 | Every joined node gets slots | any size for the fixed admission, defect for the audited one | `Slots.fixed_join_member_has_control_slot`, `Slots.control_turn`, `Slots.data_turn`, new `Compose.joiner_gets_control_slot`, `Compose.inv_afterJoin`. Defect: `Slots.defect_join_index_out_of_band` (#174, PR #176) | Room in the superframe is a hypothesis (`Validate()` does not enforce it, slot report 3.3). Control slot reservations of a resumed manager are not in the admission model (section 5, K1) |
| 3 | A join always terminates | bounded and examples. It does not always terminate | new `Compose.handshake_delivers_index` (direct join, no loss, ends in 2 frames), `Liveness.join_backoff_le_4`. Counter-examples: new `Liveness.risk_join_rejected_forever`, `Liveness.risk_join_unanswered_forever` | Sponsored and multi-hop join relay has no model. Loss is not modelled, so no bound on the number of attempts under loss |
| 4 | The state machine has no state without an exit | any size (every value of every field), for the model | new `Liveness.tick_decreases`, `Liveness.isolated_node_manages_network`, `Liveness.node_only_returns_to_discovery`, earlier `Fsm.progress`, `Fsm.step_transition` | One state has no local exit by design: NODE_ONLY in DISCOVERY (`Liveness.risk_node_only_waits_forever`). INITIALIZING leaves only by the API call `Start`. The warm restart branches are not modelled |
| 5 | Every timer that is started is stopped or fires | not modelled. One model of the task loop | new `Liveness.risk_state_timeout_starved`, `Liveness.fixed_state_timeout_checked_each_turn` | Timers are events in `Fsm`. No theorem covers arming and cancelling. `CreateNetwork` leaves `election_deadline_ms_` set (state machine report 3.7). The tick wrap sites are #177 and PR #178 |
| 6 | Routing converges after a change | bounded | `Routing.ghost_converged`, `Routing.loop_converged`, `Routing.fixed_ghost_converged`, `Routing.fixed_loop_converged` (fixed small topologies) | No convergence theorem for an arbitrary topology. No bound on convergence time |
| 7 | No routing loop that persists | bounded, with a confirmed defect | `Routing.defect_routing_loop` (#182, fixed by expiry in PR #183), `Routing.fixed_routing_loop`, `Routing.process_noSelf` | Loop freedom for any topology is not proven. Count to infinity is bounded only by route expiry |
| 8 | A reliable message is delivered or reported failed in bounded time | any size for one sender entry | `Reliab.sends_bounded`, `Reliab.tick_decreases`, `Reliab.at_most_once_in_window` | End to end over several hops is not modelled. Group delivery acknowledges without delivery (#186). A timeout above 2^31 ms expires at once (reliability D7, waiting for a C++ check) |
| 9 | Every queue is bounded and drains | any size for the bound, defect for the drain | `Reliab.enqueue_respects_limit`, `Reliab.fixed_queue_drains`, `Reliab.defect_unsendable_packet_stays_forever` (#179, PR #180), new `Liveness.requeue_can_end_iff` | A queue limit of 0 means no limit. The notification queues of the tasks are in the reading of 3c only |
| 10 | Clock offset between neighbours stays below the guard time | any size as an implication, the bound itself is an assumption | `Timing.drift_no_overlap`, `Timing.maxPpmNoOverlap_sound`, `Timing.sync_estimate_error`, new `Compose.frames_in_different_slots_disjoint` | No theorem carries the offset through a superframe of real execution. `Timing.fragile_skip_threshold_exceeds_rx_margin` (timing F2). Relayed beacons add error per hop and no theorem sums it |
| 11 | A node that loses the manager ends in a working network | any size for one node alone, bounded for two, examples with defects beyond | new `Liveness.isolated_node_manages_network`, `Fsm.firmware_distinct_priorities_one_manager` (two nodes), `Election.defect_hidden_claimants_two_managers`, `Election.defect_one_way_link_two_managers` | "Working" for one node means it manages its own network. That several orphans end in one network is proven for two nodes in range only. Multi-hop cases end with two managers in the model (election report, waiting for a C++ check) |
| 12 | Parsers reject every malformed frame | any size per message type | `Codec.decode_safe`, `Codec.RoutingMsg.fromBase_sound`, `Codec.DataMsg.fromBase_sound`, `Persist.truncated_rejected`, `Persist.extended_rejected` | The group parser accepts a non-group destination (codec defect 3, waiting for a C++ check). `NetworkNodeRoute::Deserialize`, `Superframe::Deserialize`, `SlotAllocation::Deserialize` and the slot allocation message have no mirror |
| 13 | No integer overflow or wrap changes a decision | per function, examples for the known wraps | `Routing/Arith.lean`, `Timing/SuperframeWrap.lean`, `Fsm.fragile_pending_slot_count_wraps`, `Timing.forwarded_hop_no_wrap`, new `Liveness.join_backoff_le_4`, `Liveness.kCost_succ` (missed beacon counter) | No global statement. Each mirrored function keeps the C++ widths, so a wrap shows up when a property about that function is proven. Functions with no mirror are unchecked (section 1) |
| 14 | Persistence round trip | any size for the codecs | `Persist.decode_encode`, `Persist.decodeResume_encodeResume`, `Persist.decodeResume_isValid` | The copy between the live services and the blob (`CaptureResumeSnapshot`, `ApplyResumeSnapshot`) has no mirror. Five persistence items wait for a C++ check |

### Composition properties that are missing

The existing proofs are per component. The list below is what no theorem states today.

1. **Join, slots and sync together.** New in this audit: `Compose.join_exclusive_two_superframes`
   for one direct join without loss. Still missing: several joins in one superframe, a join
   through a sponsor, a lost JOIN_RESPONSE with a retry (the admission then counts the joiner
   twice, #175).
2. **Beacon propagation and slot tables.** Exclusion assumes every node holds the beacon values
   of the superframe. No theorem says that a node that hears the beacon of superframe k has
   rebuilt its table before its first TX slot of superframe k. No theorem covers the superframe
   in which the values change and one node misses the beacon.
3. **Sync error and guard time over several hops.** `Timing.sync_estimate_error` is one hop.
   The error after h relays, added to crystal drift over a superframe, is not composed with
   `Timing.drift_no_overlap`.
4. **Routing and reliable delivery.** `Reliab.sends_bounded` is about one sender entry. That a
   retried message reaches its destination while the route changes is not stated.
5. **Routing and slot tables.** The scheduler reads the routing table to find the owner of a
   data slot (`FindDataSlotOwner`). Eviction of a routing entry at capacity (routing D5) changes
   the slot table of that node. No theorem links the two.
6. **Election and join.** After an election every loser rejoins through the join path with a
   limit of three pending joins. `Fsm.Join.gain_rejoin_rounds` gives a lower bound. No theorem
   says the network re-forms.
7. **Sleep and everything else.** The sleep study computes awake time. That a node is awake in
   every slot in which the other proofs expect it to listen is not stated.
8. **The superframe start.** `HandleSuperframeStart` does route cleanup, reservation pruning,
   pending join application, depth update, table rebuild, join retry bookkeeping and the missed
   beacon count in one call. Its effects are mirrored in three folders that do not import each
   other. Their order is unchecked.
9. **The task structure.** No model has two tasks. Every property above assumes a handler runs
   to completion at the instant of its event (section 3c).


## 3. Stuck states and loops

### 3a. State machine: transition graph, local exits, livelocks

#### The graph of the code

Read from `lora_mesh_protocol.cpp:1020-1251` (protocol task), `network_service.cpp`
(`StartDiscovery` 659, `StartJoining` 1098, `CreateNetwork` 1445, `ProcessJoinResponse` 2075,
`PerformDiscovery` 2878, `PerformJoining` 2940, `PerformNMElection` 2969, `ProcessSyncBeacon`
3112, `HandleSuperframeStart` 3445, `StartElectionBackoff` 4007, `CheckElectionBackoff` 4063,
`ProcessNMClaim`, `ApplyRoleChange`). Line numbers are those of commit 38d36fd.

| State | Timer armed | Where the timer is checked | Exit by timer | Exit by frame or API |
|---|---|---|---|---|
| INITIALIZING | none | | none | `Start()` leads to DISCOVERY, or to NETWORK_MANAGER for the NETWORK_MANAGER role |
| DISCOVERY | discovery window: 3 times the superframe of the discovery schedule (10 slots of 1000 ms, so 30 s) plus a jitter of 0 to 5 s seeded by the address (`superframe_service.cpp:342-360`). A surrendered node waits 6 windows. A warm-restarted manager waits its resume deadline | time-out branch of the task loop only (`lora_mesh_protocol.cpp:1196`) | NETWORK_MANAGER (AUTO and NETWORK_MANAGER roles), FAULT_RECOVERY (NETWORK_MANAGER role after 6 surrendered windows). NODE_ONLY: none | sync beacon leads to JOINING. Role change to NETWORK_MANAGER creates a network |
| JOINING | join timeout: 13 superframes of the network being joined (`kJoinTimeoutSuperframes`) | time-out branch only (line 1205). Compared with `>=` on raw ticks (line 2949, known, #177 and PR #178) | FAULT_RECOVERY | JOIN_RESPONSE: ACCEPTED leads to NORMAL_OPERATION, REJECTED to FAULT_RECOVERY, RETRY_LATER stays with a new backoff |
| NORMAL_OPERATION | missed beacon counter at each superframe start, threshold 5 | slot path (`HandleSuperframeStart` 3536-3561) | FAULT_RECOVERY, with an election backoff unless NODE_ONLY | none (a beacon resets the counter) |
| NETWORK_MANAGER | none | | none. This is a working state | NM_CLAIM from a stronger node leads to DISCOVERY. Role change away leads to DISCOVERY |
| FAULT_RECOVERY | election backoff when one is pending. Without one: the next time-out of the task loop | backoff: time-out branch and slot path (line 3567). Restart of discovery: time-out branch only (line 1214-1230) | NM_ELECTION (backoff expired), DISCOVERY (no election pending), NETWORK_MANAGER (NETWORK_MANAGER role without election) | NM_CLAIM from a stronger node leads to DISCOVERY. A beacon cancels the election, the next time-out then restarts discovery |
| NM_ELECTION | counter-claim window: 2 slots | time-out branch and every slot transition (line 1346) | NETWORK_MANAGER, or DISCOVERY for a node that surrendered | stronger NM_CLAIM leads to DISCOVERY. A beacon leads to JOINING |

Comparison with the `Fsm` model: the 15 transitions of `Fsm.codeTransitions` are exactly the
ones above. The model leaves out the warm restart branches, the join backoff counters and the
place where each timer is checked. That last point matters, see "Timers that never run" below.

#### Exits that depend only on local timers

Result, proven on the model for every value of every field of the node and for the audited
firmware as well as every fixed variant:

- `Liveness.tick_decreases`: for a node of role AUTO or NETWORK_MANAGER outside
  NETWORK_MANAGER state, firing the timer armed in its state lowers a measure `mu` by at least
  one. So no state other than NETWORK_MANAGER is kept for ever and no cycle of states exists
  under local timers.
- `Liveness.isolated_node_manages_network`: such a node that receives no frame at all is in
  NETWORK_MANAGER state after at most 16 timer events. `Liveness.bound_16_is_tight` shows a node
  that needs exactly 16.
- `Liveness.tick_manager`: NETWORK_MANAGER is stable under local timers.
- NODE_ONLY: `Liveness.risk_node_only_waits_forever` (DISCOVERY has no local exit, by design,
  PROTOCOL_SPEC 6.1.2) and `Liveness.node_only_returns_to_discovery` (a NODE_ONLY member that
  loses its network is back in DISCOVERY within 7 timer events, so it listens again).

The fairness assumption of these theorems is "the armed timer fires". The measure also covers
the `uint8_t` wrap of the missed beacon counter: a counter at 255 needs six superframes where
a counter at 4 needs one (`Liveness.kCost`).

So the answer to "can a node wait for ever on a frame that never comes" is: in the model, only a
NODE_ONLY node in DISCOVERY, which is the documented design, and a node in INITIALIZING whose
application never calls `Start`.

#### Livelocks found

**Cycle 1, rejected join.** DISCOVERY, beacon, JOINING, JOIN_RESPONSE REJECTED, FAULT_RECOVERY,
next wake of the task, DISCOVERY. `Liveness.risk_join_rejected_round_is_a_cycle` proves that
after one round the model node is in exactly the state it started from, and
`Liveness.risk_join_rejected_forever` that any number of rounds leaves it in DISCOVERY. It
holds for every `cfg`, so no open pull request changes it. The discovery timer that would let
an AUTO node form its own network is re-armed in each round by `StartDiscovery`
(`network_service.cpp:689`) and the beacon comes first as long as the network's superframe is
shorter than the discovery window. In the C++ the round lasts about two superframes: the
rejection does not raise `join_retry_count_`, so no backoff grows. The code comment at the
REJECTED branch reads "TODO: Check this" (`network_service.cpp:2187`).

**Cycle 2, unanswered join.** DISCOVERY, beacon, JOINING, join timeout, FAULT_RECOVERY,
DISCOVERY. `Liveness.risk_join_unanswered_forever`. A node that hears beacons of a network
that never answers it (one-way link, or a relay that does not forward) goes round for ever. One
round is 13 superframes plus the discovery wait. `Liveness.join_backoff_le_4` shows the retry
counter cannot silence the joiner: the backoff is at most 4 superframes for every counter
value.

`Liveness.fixed_join_rounds_bounded` states one way out: after `limit` failed rounds an AUTO
node ignores the beacon for one discovery window and creates its own network after `limit + 1`
rounds. This is a design decision for the maintainers. A NODE_ONLY node has no such way out by
design.

**Fault recovery to discovery to joining to fault recovery.** This is cycle 1 or cycle 2. No
third form exists in the model: every other path through FAULT_RECOVERY lowers `mu`.

**Two nodes that keep deferring to each other.** Not found. `Fsm.yieldsTo_asymm` (earlier
work) shows that two nodes cannot both yield in one exchange. A node that yielded waits in
DISCOVERY with `surrendered` set, and `Liveness.tick_decreases` covers that state: after 6
windows it stops deferring. The equal priority case, where neither yields, is the known
election tie (#166, PR #168).

**A node that resynchronises to a stale beacon each superframe.** Not found. A beacon is
forwarded only while `hop_count < max_hops` and each relay adds one. `Liveness.relay_chain_bounded`
proves that a relay chain has at most `max_hops - hop_count` links for every value of the two
bytes, and `Liveness.relay_chain_at_most_16` that a plausible beacon stops after 16. By
reading, a forwarded beacon that missed its slot is dropped at the next superframe start
(`network_service.cpp:3451`). The `Fsm` model itself has no hop count, so two model members
could echo a beacon. The bound comes from the `Timing` model of the beacon.

**Join rejected for ever when the network is full, through a wrong count.** Two earlier
findings make cycle 1 reachable in a network that is not full: the double count of a joiner
(#175, PR #176) and candidate K2 of section 5 (the stored request count).

#### Timers that never run

The handlers `PerformDiscovery`, `PerformJoining` and the restart of discovery from
FAULT_RECOVERY run only in the branch of the task loop taken when the wait on the notification
queue times out (`lora_mesh_protocol.cpp:1193`). The wait is at most 100 ms and each
notification starts it again. `STATE_TIMEOUT` would run the same handlers (line 1091). No code
sends it.

`Liveness.risk_state_timeout_starved` models the loop with one periodic notification and proves:
when the period is below the wait limit plus the time spent on one notification, the time-out
branch is never taken again. A slot transition is such a notification, one per slot. The
smallest slot the firmware computes for itself is 100 ms
(`Liveness.risk_state_timeout_starved_at_100ms`). Radio events are notifications too, so a slot
of 150 or 200 ms with a frame in each slot leaves no quiet gap of 100 ms either.

What this stops: the join timeout in JOINING (the node keeps retrying, which is mild) and the
restart of discovery in FAULT_RECOVERY for a node with no election pending. The second is
serious for a NODE_ONLY member: after five missed beacons it sits in FAULT_RECOVERY, a beacon
of the returning manager does not move it out (only DISCOVERY starts a join), and the handler
that would move it to DISCOVERY never runs. In DISCOVERY the schedule has 1000 ms slots, so
only foreign traffic can starve the discovery timeout there.

`Liveness.slow_slots_do_not_starve` gives the other side: with a period of at least the wait
limit plus the handling time, a time-out happens between two notifications. Default radio
settings with the default guard of 50 ms give slots of 150 ms and more, so the periodic source
alone does not starve the default configuration. `Liveness.fixed_state_timeout_checked_each_turn`
shows that checking the state timers on every turn of the loop removes the problem.


### 3b. Loops, retries and recursion (code reading)

This section is a reading of the C++ at commit 38d36fd (`src/protocols/**`, `src/types/**`, `src/utils/address_generator.cpp`, `src/utils/byte_operations.h`, `src/loramesher.cpp`). It is a reading and no proof. Paths below are relative to `src/`. Short names: `dv.cpp` is `protocols/lora_mesh/routing/distance_vector_routing_table.cpp`, `ns.cpp` is `protocols/lora_mesh/services/network_service.cpp`, `proto.cpp` is `protocols/lora_mesh_protocol.cpp`, `sf.cpp` is `protocols/lora_mesh/services/superframe_service.cpp`, `ss.cpp` is `protocols/lora_mesh/services/slot_scheduler.cpp`, `rm.cpp` is `protocols/lora_mesh/services/reliable_messaging.cpp`, `rd.cpp` is `protocols/reliability/reliable_delivery.cpp`, `dw.cpp` is `protocols/reliability/delivery_windows.cpp`.

The search found 146 `for` statements, 14 `while` statements and 1 `do` loop in 19 files. No function calls itself. The two hits of a search for self calls (`IsReadyToSend` at `proto.cpp:772`, `Serialize` at `types/messages/base_header.cpp:52`) are calls to another overload. Indirect recursion through callbacks was not traced in full.

#### Loops that need a look

| Location | Loop | What bounds it | Verdict |
|---|---|---|---|
| `proto.cpp:1020` | protocol task `while (!gate.ShouldExit())` | runs for the life of the task, by design | obvious (task loop) |
| `sf.cpp:762` | superframe update task `while (!gate.ShouldExit())` | runs for the life of the task. Each turn waits `CalculateNextEventTimeout()` ms, minimum 1 | obvious (task loop), see the next row for its wait |
| `sf.cpp:867-925` | not a loop statement, it sets the pace of the loop above | `current_time >= next_event_time` at line 905 and `current_time < superframe_start_time_` at lines 371, 396 and 991 compare raw ticks | input-dependent (tick difference). When `next_event_time` has wrapped past 2^32 and `current_time` has not, line 905 is true on every turn and the task wakes every 1 ms and calls `UpdateSuperframeState()` until the tick counter wraps too. Known class (#177, PR #178). Check that the fix covers lines 905 and 991 |
| `proto.cpp:1160` | drain of `slot_transition_queue_`, calls `OnSlotTransition` per item | queue length 4 (`proto.cpp:144`). The superframe task can add items while the drain runs | bounded by counter in practice. It keeps going only if handling one slot takes longer than one slot, and then other notifications wait |
| `proto.cpp:2121`, `2135`, `2140`, `sf.cpp:93` | drains with timeout 0 | queue length (10, the notification queue size, 4, 32) | bounded by counter |
| `proto.cpp:1424-1442`, `1500-1510` | retry across slots: a message that does not fit in the slot is taken from the head and put back at the tail | nothing. There is no attempt counter and no drop | input-dependent. A message whose time on air is above the slot duration (`CanFitInSlot` line 1403 returns false every time) is requeued in every slot forever. `HasAnyMessages()` then stays true. The size passed is `static_cast<uint8_t>(GetTotalSize())` (lines 1432, 1476). Known class (#179, PR #180). Check that the fix also drops a message that can never fit |
| `rd.cpp:93-121` with `rd.cpp:171-187` | retry of a reliable message whose attempt could not be queued | `consecutive_requeues >= max_consecutive_requeues` then `Finish(Failed)`. Real retries are bounded by `retries_left` | bounded by counter |
| `rd.cpp:182-186` | a group entry with no retries left stays valid | closed only by `CloseExpiredGroupWindows` (`rm.cpp:717`) when `TimeReached(now, deadline_ms)` | bounded by a timer of the owner. A restored entry takes `window_deadline_ms` from the snapshot (`rm.cpp:836`) |
| `ns.cpp:1350` | `while (cap > 1 && !FitsInSlot(...)) --cap` | `cap` starts at 24 or less (`kMaxRoutingEntries`, line 1341) and decreases | bounded by counter |
| `ns.cpp:3978` | `for (uint8_t i = 0; i < 255; i++)` | 255 turns, `i` never needs to reach 256 | bounded by counter. The fallback return value 255 is the "unassigned" marker, see candidate C1 |
| `ns.cpp:1931` | sum of `GetRequestedSlots()` over `pending_joins_` into a `uint8_t` | 3 entries (`kMaxPendingJoins`) | bounded by counter. The sum can wrap, see candidate C3 |
| `ns.cpp:2911` | discovery window re-armed after a surrender | `surrender_discovery_retries_ < 5` | bounded by counter |
| `ns.cpp:3519`, `1148-1151` | join retry and backoff | `join_retry_count_` saturates at 255, exponent clamped to 2 | bounded by counter. Whether the join as a whole ends is a state machine question (Part 2a) |
| `ns.cpp:3549-3560` | `no_received_sync_beacon_count_++` | leaves NORMAL_OPERATION when it reaches `kMaxNoReceivedSyncBeacons` | bounded by counter |
| `dv.cpp:578` | `while (max_nodes_ > 0 && nodes_.size() > max_nodes_)` | each turn erases one node or breaks when `RemoveOldestNode()` returns false | bounded by counter |
| `dv.cpp:995-1182` | loop over the entries of a received routing table. Inside it `nodes_.push_back` (1174) and `RemoveOldestNode()` (1144) change `nodes_` | at most 24 entries (parser check `routing_table_message.cpp:55`, `146`). `node_it` is fetched again on each turn and `source_route_it` is used only before the loop | input-dependent on the frame, bounded at 24. The eviction inside the loop can remove the sender of the frame (known, Routing D5) |
| `dv.cpp:688-791` | loop over `nodes_` with inner loops over `nodes_` (740, 763) | table size squared, no insert or erase inside | obvious. The route callback is called inside with `table_mutex_` held (note for Part 2c) |
| `dv.cpp:342-364` | expiry pass, then `remove_if` and `erase` | table size. `IsExpired` uses the tick difference | obvious for termination. Tick wrap effects are known (#177, Routing D5) |
| `dv.cpp:485` | `for (i < priority_budget)` with modulo `priority.size()` | `priority_budget <= max_entries`, and the branch runs only when `priority.size() > priority_budget >= 1` | bounded by counter |
| `ss.cpp:263`, `283`, `299`, `321`, `326` | the five phases that fill the slot table | each stops at `slot_index < slot_count_` or at `remaining`. `slot_count_` is 255 or less (line 181), the array holds 256 | bounded by counter |
| `ss.cpp:299-302` | `k / ctx.default_data_slots` | the loop runs only when `total_data_slots > 0`, which needs `default_data_slots > 0` (line 117) | bounded by counter, no division by zero found |
| `ss.cpp:431`, `440` | log formatting, two nested `while` over the slot table | `i` grows on every path | obvious |
| `ss.cpp:589` | `for (uint16_t i < limit)` | `limit = min(depth + 1, slot_count_)` | bounded by counter |
| `protocols/lora_mesh/services/subslot_scheduler.cpp:62` | `for (uint8_t n = num_subslots; n >= 1; --n)` | explicit `if (n == 1) break` at line 73. With `num_subslots == 0` the body does not run | bounded by counter |
| `proto.cpp:1710` | `for (uint16_t i < total)` | `total` is the slot count, 255 or less, and `total == 0` returns before | bounded by counter |
| `types/messages/loramesher/routing_table_message.cpp:72`, `164` | `for (uint8_t i < entry_count)` | `entry_count` is a field of the received frame, rejected above 24 (lines 55, 146) and checked against the payload size (lines 63, 154) | input-dependent, guarded |
| `types/storage/resume_snapshot_codec.cpp:332`, `633`, `650`, `660`, `669`, `685`, `697` | loops on count fields of a stored blob | each count is a `uint8_t` or a `uint16_t` checked against `kMaxSlots`, and each loop also stops at `in.ok()` | input-dependent, guarded. At most 255 turns per loop |
| `types/storage/snapshot_codec.cpp:125` | `for (uint8_t i < reservation_count)` | exact size check at line 120 before the loop | input-dependent, guarded |
| `utils/address_generator.cpp:125-133` | `do { ... } while (!IsValidAddress(...) && attempts < 10)` | 10 attempts, then the address 0x0001 | bounded by counter. Two nodes that both fall back get the same address 0x0001 |
| `types/protocols/lora_mesh/sliding_window_pdr.hpp:117` | `while (v) v >>= 1` (used only without a compiler builtin) | 32 shifts | obvious |
| `protocols/ping_pong_protocol.cpp:194`, `230` | task loops of the ping-pong demo protocol | life of the task | obvious (task loop) |
| `protocols/ping_pong_protocol.cpp:352-384` | erase inside two nested iterator loops | `erase` returns the next iterator on both levels | obvious. The callback at line 369 runs inside the loop, and a callback that sends a new ping changes the map being walked |

#### Plain loops, summarised per file

Every loop below walks a fixed array or a local container once, with no insert or erase inside. Verdict "obvious" for all.

| File | Count | Bound |
|---|---|---|
| `dv.cpp` (lines 47, 394, 418, 445, 539, 627, 646, 680, 796, 972, 1217, 1226, 1236, 1249, 1270) | 15 | routing table size (`max_nodes_`), or 16 remembered capabilities |
| `protocols/lora_mesh/services/message_cache.hpp` (96, 118, 133) | 3 | 32 entries |
| `protocols/lora_mesh/services/message_queue_service.cpp` (111, 125, 157, 170, 180, 181, 192) | 7 | 10 queues, each of `max_queue_size_` messages |
| `ns.cpp` (438, 511, 733, 746, 775, 882, 1081, 1092, 1270, 1690, 1909, 3604, 3640, 3973) | 14 | routing table size, 3 pending joins, the reservation list, 24 entries of a frame |
| `rm.cpp` (92, 105, 125, 142, 430, 709, 719, 755, 766, 770, 786, 792, 807, 819, 823, 846) | 16 | 16 outcomes, 8 groups, 254 sequence streams, 8 windows, snapshot lists |
| `ss.cpp` (67, 98, 220, 417, 422, 476, 511, 635, 654) | 9 | slot count, routing table size |
| `sf.cpp` (419), `proto.cpp` (2014, 2059) | 3 | slot count |
| `dw.cpp` (61, 72, 84, 88, 98, 114, 124) | 7 | 32 streams |
| `rd.cpp` (26, 35, 44, 171, 208, 219, 288, 300) | 8 | 8 pending entries, 254 responders |
| `protocols/protocol_manager.cpp` (217, 236, 254) | 3 | registered protocols |
| `types/error_codes/result.hpp` (87, 103, 130) | 3 | error list of one result |
| `types/messages/loramesher/routing_table_message.cpp` (219, 262, 293) | 3 | own entry count, 24 or less |
| `types/storage/resume_snapshot_codec.cpp` (299, 356, 370, 373, 410, 420, 431, 442, 452, 463, 521, 531, 535, 540, 548, 553) | 16 | snapshot lists being written |
| `types/storage/snapshot_codec.cpp` (45, 81, 144, 146) | 4 | reservation list, bytes and bits of the checksum |
| `utils/address_generator.cpp` (180, 183, 202) | 3 | buffer length, 8 bits |
| `loramesher.cpp` (375, 473) | 2 | copy of the node list |

No loop was found that follows `next_hop` from table entry to table entry, so a cycle in the routing table cannot hold a loop of the code. `FindNextHop` is a single lookup.

### 3c. Waits, locks, queues and task notifications (code reading)

This part is a reading of the C++ at commit 38d36fd. It is no proof. The Lean model has no tasks, no mutexes and no queues, so nothing below is backed by a theorem. Every candidate is a candidate until a test on the real code reproduces it. The files read are `lora_mesh_protocol.cpp`, `protocol_manager.cpp`, `superframe_service.cpp`, `message_queue_service.cpp`, `reliable_messaging.cpp`, the locked regions of `network_service.cpp` and `distance_vector_routing_table.cpp`, `loramesher.cpp`, `hardware_manager.cpp`, `radiolib_radio.cpp`, `ping_pong_protocol.cpp`, `logger.cpp`, `rtos_freertos.hpp` and `task_run_gate.hpp`. The slot scheduler, the message cache and the task monitor were only searched for their lock sites.

#### Tasks

| Task | Created at | Priority | Blocks on |
|---|---|---|---|
| Radio event task (`ProcessEvents`) | `radiolib_radio.cpp:78` | 15 | task notification from the DIO interrupt, infinite wait |
| Superframe update task (`UpdateTaskFunction`) | `superframe_service.cpp:699` | 14 | its notification queue, timeout up to the next slot boundary, capped at 5000 ms |
| Protocol task (`ProtocolTaskFunction`) | `lora_mesh_protocol.cpp:159` | 10 | its notification queue, timeout at most 100 ms |
| Application tasks | user code | below 10 by intent | the public API (`Send`, `Start`, `Stop`, `Pause`, getters) |

On FreeRTOS `ShouldStopOrPause()` always returns false (`rtos_freertos.hpp:457`). A task loop therefore ends only through its `TaskRunGate` exit flag or through `vTaskDelete`.

#### Blocking waits

| Site | Task | Timeout | Woken by | Verdict |
|---|---|---|---|---|
| `radiolib_radio.cpp:619` `WaitForNotify(MAX_DELAY)` | radio event | infinite | `NotifyTaskFromISR` at `radiolib_radio.cpp:517` | Intended. The task has no other work. A second interrupt before the first is handled is merged into one (`eSetValueWithoutOverwrite`, `rtos_freertos.hpp:280`), which matches a radio that holds one frame. See candidate C6 for a notification that stays pending across a radio sleep. |
| `lora_mesh_protocol.cpp:1081` `ReceiveFromQueue(protocol_notification_queue_, timeout_ms)` | protocol | at most 100 ms (`QUEUE_WAIT_TIMEOUT_MS`), shorter in DISCOVERY, JOINING, FAULT_RECOVERY, NM_ELECTION | `NotifyProtocolTask` | Bounded. The state timers (`PerformDiscovery`, `PerformJoining`, `CheckElectionBackoff`, `PerformNMElection`) run only in the `kTimeout` branch (`lora_mesh_protocol.cpp:1193`). `STATE_TIMEOUT` is handled at line 1091 but no code sends it. See C5. |
| `superframe_service.cpp:778` `ReceiveFromQueue(notification_queue_, timeout_ms)` | superframe | 1 to 5000 ms (`CalculateNextEventTimeout`, lines 867 to 925) | `NotifyUpdateTask`, `StopSuperframe`, `DeleteUpdateTask` | Bounded. A lost notification delays the task by at most the old timeout. |
| `task_run_gate.hpp:147` `TakeSemaphore(run_sem_, 1000)` in `Park()` | protocol, superframe | 1000 ms, in a loop that rechecks the flags | `RequestRun`, `RequestExit` | Bounded poll. The flags carry the state, so a lost semaphore token costs at most one second. |
| `task_run_gate.hpp:172` `TakeSemaphore(run_sem_, 1000)` in `WaitForDeletion()` | protocol, superframe | loops until the task is deleted | `vTaskDelete` by the owner | Intended. The loop never ends on FreeRTOS by itself. |
| `task_run_gate.hpp:193` `WaitForFlag` | owner (application task, or protocol task for the superframe gate) | caller value: 2000 ms at Init (`lora_mesh_protocol.cpp:168`), `StopTimeoutMs()` = max(5000, 3 slots) at Stop and Pause (line 499) and at shutdown (line 514), 2000 ms for the superframe task (`superframe_service.cpp:173`, `:724`) | the task reaching `Park()` or `SignalExited()` | Bounded. On timeout Stop returns `kTimeout` and sets `stop_pending_`. |
| `lora_mesh_protocol.cpp:1445` `delay(guard_time_ms)` | protocol | guard time | timer | Bounded. `CanFitInSlot` was checked before the delay. |
| `lora_mesh_protocol.cpp:1495` `delay(subslot_delay)` | protocol | below one slot | timer | Bounded. The protocol task handles no radio event and no state timer during the delay. |
| `radiolib_radio.cpp:195` `current_module_->Send` under `radio_mutex_` | protocol | one time on air | radio driver | Bounded by the driver. Every other user of `radio_mutex_` waits for the whole transmission. |
| `lora_mesh_protocol.cpp:1792` `LightSleep(requested_ms)` | protocol (the MCU stops) | sleep length | timer or another wake source | Bounded. FreeRTOS ticks stand still, so the superframe task needs the `WOKE_UP` notice (`superframe_service.cpp:927`) to recompute its wait. |
| `logger.cpp:43` `TakeSystemSemaphore(logger_semaphore_, 100)` | every task, also under other mutexes | 100 ms | the task that logs | Bounded. On timeout the log line is dropped without a trace. Each log call can add up to 100 ms inside a locked region. |
| `ping_pong_protocol.cpp:196`, `:235` | ping pong tasks | finite | queue, timer | Bounded. `Stop()` deletes both tasks from outside (`:65`, `:70`) with no handshake. |

No queue receive and no semaphore take in the protocol code uses an infinite timeout. The only infinite wait is the radio event task waiting for the interrupt.

#### Queues

| Queue | Size | Send site and timeout | On full | Verdict |
|---|---|---|---|---|
| `radio_event_queue_` | 10 (`lora_mesh_protocol.hpp:822`) | `lora_mesh_protocol.cpp:219`, 10 ms, from the radio event task under `radio_mutex_` (received frames) and from the protocol task itself (transmitted events, through `hardware_manager.cpp:141`) | the event is deleted and an error is logged | Bounded wait, work dropped. The protocol task takes one event per `RADIO_EVENT` notification (`if` at line 1263). See C1. |
| `protocol_notification_queue_` | 16 (`lora_mesh_protocol.hpp:823`) | `lora_mesh_protocol.cpp:2154`, 0 ms, from all three tasks and from application tasks | the notification is dropped with a warning | No task blocks. A dropped `RADIO_EVENT` is never made up for. See C1. A dropped `SLOT_TRANSITION` is made up for by the next one, because line 1160 drains the whole slot queue. |
| `slot_transition_queue_` | 4 (`lora_mesh_protocol.cpp:144`) | `lora_mesh_protocol.cpp:242`, 0 ms, result ignored | the slot transition is dropped with no log | No task blocks. A dropped transition means that slot is never served (no transmission, radio not armed). Entries that stay in the queue are served late. See C2. |
| superframe `notification_queue_` | 32 (`superframe_service.hpp:503`) | `superframe_service.cpp:970`, 0 ms. The sender also drops on its own when 30 entries wait (line 960) | dropped with a warning | No task blocks. The consumer has priority 14 and only recomputes a timeout, so the queue should stay near empty. |
| radio `receive_queue_` | 32 (`radiolib_radio.cpp:29`) | never written | not applicable | Dead code. The check "Receive queue full" at `radiolib_radio.cpp:583` reads a queue that nothing fills, so it can never fire. The real hand over is the callback at line 594. |
| per slot type message queues (`std::vector`) | `max_queue_size_` | `message_queue_service.cpp:34`, under `queue_mutex_` | `kQueueFull` returned | No task blocks. The requeue after a failed fit check can fail when an application thread filled the queue in between. Known, see C8. |

#### Mutexes and what is called while each is held

| Mutex | Where | Held across |
|---|---|---|
| `lifecycle_mutex_` | `lora_mesh_protocol.cpp:362`, `:453`, `:671`, `:696` | the whole of Start, Stop, Pause, Resume, including the gate wait of at least 5000 ms and the hardware start. Start, Stop and Pause refuse to run on the protocol task (`IsCurrentTask`, lines 356, 447, 665). |
| `radio_mutex_` | `radiolib_radio.cpp`, every public method | the blocking transmit (line 195), `SuspendTask` and `ResumeTask` of the radio event task (lines 224, 252, 261, 280, 292), and in `HandleInterrupt` (lines 522 to 600) the SPI read, the parse, the receive callback with its 10 ms queue send, and log calls. |
| ReliableMessaging `mutex_` | `reliable_messaging.cpp:57` to `78` and the getters | host closures: `max_hops` and `max_packet_size` (take `network_mutex_`), `find_next_hop` (takes `network_mutex_`, then the table and slot scheduler mutexes), `enqueue` (takes `queue_mutex_`). Delivery outcomes are collected and reported after release (line 66, 75). |
| `network_mutex_` | `network_service.cpp:239`, `275`, `290`, `299`, `304`, `380`, `483`, `590`, `615` to `648`, `859`, `1262`, `1295`, `1368`, `3222`, `3899` | routing table calls (take `table_mutex_`), slot scheduler calls, and through the routing table the route update callback. See C3. |
| `reservations_mutex_` | `network_service.cpp:745`, `773`, `1058`, `1080`, `1090`, `3212`, `3913`, `3972` | short container operations only |
| `table_mutex_` | every public method of `distance_vector_routing_table.cpp` | `NotifyRouteUpdate` (for example lines 312, 347, 628), which runs the route update callback. See C3. |
| slot scheduler `mutex_` | `slot_scheduler.cpp` | no host closure by its header note (`slot_scheduler.hpp:45`). Not reread line by line. |
| `queue_mutex_` | `message_queue_service.cpp` | container operations and log calls |
| message cache `mutex_` | `message_cache.hpp` | container operations |
| `callback_mutex_` | `superframe_service.cpp:585`, `:590` | a copy of the callback only. The callback runs after release. |
| logger semaphore | `logger.cpp:43` | the log handler write |

#### Lock order

| Outer | Inner | Evidence |
|---|---|---|
| `lifecycle_mutex_` | everything below | `StopLocked` at `lora_mesh_protocol.cpp:457` to `492` |
| ReliableMessaging `mutex_` | `network_mutex_` | `network_service.cpp:116` to `123` called from `reliable_messaging.cpp:353`, `:613` |
| ReliableMessaging `mutex_` | `network_mutex_`, then `table_mutex_` and the slot scheduler mutex | `find_next_hop` at `reliable_messaging.cpp:383`, `:607` into `network_service.cpp:483` to `522` |
| ReliableMessaging `mutex_` | `queue_mutex_` | `enqueue` at `reliable_messaging.cpp:397`, `:635` |
| `network_mutex_` | `table_mutex_` | `network_service.cpp:244`, `291`, `300`, `328`, `485`, `595`, `655`, `1270` |
| `network_mutex_` | slot scheduler `mutex_` | `network_service.cpp:488`, `492`, `521` |
| `network_mutex_`, `table_mutex_` | route update callback | `network_service.cpp:328`, `595` into `distance_vector_routing_table.cpp:347`, `1316` |
| `radio_mutex_` | FreeRTOS queues (10 ms and 0 ms), logger semaphore | `radiolib_radio.cpp:594` into `lora_mesh_protocol.cpp:219`, `:228` |
| any of the above | logger semaphore (100 ms) | log calls inside locked regions |

In the regions read no path takes two library mutexes in opposite orders. This agrees with the order written at `network_service.hpp:1771`. The calls into `reliable_messaging_` from `network_service.cpp` (lines 830, 850, 930, 935, 1222, 2331, 2334, 2510, 2550, 2554, 3895) all sit outside the `network_mutex_` regions. The protocol task never holds a protocol mutex when it takes `radio_mutex_` in the paths read (`setState` at lines 1288, 1547, 1581, 1660 and `SendMessage` at 1449, 1515 are called with no lock held). One sentence of that header comment does not hold for one callback, see C3.

#### Task notification, suspend and delete

| Site | What happens | Verdict |
|---|---|---|
| `radiolib_radio.cpp:224`, `:280` `SuspendTask(processing_task_)` under `radio_mutex_` | The caller holds `radio_mutex_`, and the radio event task takes no lock outside `HandleInterrupt`, so the task cannot be frozen while it owns a lock. | Sound in the paths read. The comment at line 597 states this intent. |
| `radiolib_radio.cpp:235` to `244` | `StartReceive` returns early on a failed `ClearActionReceive` or `setActionReceive` after the suspend at line 224, with no resume. | The radio event task stays suspended until a later `StartReceive` succeeds. Recoverable. Low. |
| `radiolib_radio.cpp:204`, `:283` to `295` | `Send` sets `kTransmit`, then calls `Sleep`. If the module sleep fails the state stays `kTransmit` and every later `Send` returns `kBusyError` (line 185) until a `StartReceive` succeeds. | Recoverable at the next receive slot. Low. |
| `radiolib_radio.cpp:47` `DeleteTask(processing_task_)` in the destructor | The delete happens with no lock and no handshake. | See C7. |
| `lora_mesh_protocol.cpp:519`, `superframe_service.cpp:729` | The owner deletes the task after `WaitExited`. On a timeout it logs and deletes anyway. | See C7. |
| `rtos_freertos.hpp:279` | `xHigherPriorityTaskWoken` is overwritten with the return value of `xTaskNotifyFromISR`. The ISR then yields whenever the notify passed. | Harmless for blocking. A small coding slip worth a fix. |

#### Start, Stop, Pause, Resume

- `Start` (`lora_mesh_protocol.cpp:344`): drains the three queues, wires the callbacks, starts the hardware, starts the superframe and discovery, then releases the task. Each failure path rolls back. Bounded.
- `Stop` (line 445): parks the protocol task first (wait of at least 5000 ms), then the superframe task (2000 ms), unwires the callbacks, resets state and drains the queues. A park timeout returns `kTimeout`, keeps `started_` true and sets `stop_pending_`. `LoraMesher::Stop` then logs "LoraMesher keeps running" and returns (`loramesher.cpp:119`). The next `Start` first completes the stop. Bounded, and the caller learns the result only through the log because `LoraMesher::Stop` returns void.
- `Pause` (line 663): parks the protocol task, stops auto advance and puts the radio to sleep. The superframe task keeps running and keeps posting slot transitions. `Resume` (line 695) releases the task and drains nothing. See C2.
- `Init` (line 79): a park timeout at line 168 returns `kTimeout` after the task handle is stored, so a second `Init` with the same arguments returns success without a parked task being confirmed. Low.

#### Radio interrupt to protocol task

1. DIO interrupt: `HandleInterruptStatic` (`radiolib_radio.cpp:515`) notifies the radio event task. It needs `receive_queue_` to be non null, which holds after `Configure`.
2. Radio event task: `HandleInterrupt` (line 521) takes `radio_mutex_`, reads the frame, parses it, builds a `RadioEvent` whose timestamp is the tick count at that moment (`radio_event.hpp:54`), and calls the receive callback under the lock.
3. Callback (`lora_mesh_protocol.cpp:203`): sends the pointer to `radio_event_queue_` with a 10 ms timeout, then posts `RADIO_EVENT` with no wait.
4. Protocol task: `ProcessRadioEvents` (line 1259) takes one event.

When `radio_event_queue_` is full the radio event task waits 10 ms under `radio_mutex_`, deletes the event and logs. Nothing blocks for longer. When the notification queue is full the event stays in the radio queue with no notification of its own.

#### Candidates

Each item is a candidate from reading. "Known" means it matches an item of the list "Model findings not yet checked" or a confirmed finding. "New" means it is on neither list.

**C1. One lost `RADIO_EVENT` notification delays every later frame, with no recovery. New.**
Call path: `NotifyProtocolTask` drops a notification when 16 wait (`lora_mesh_protocol.cpp:2154` to `2159`). The event itself is already in `radio_event_queue_` (line 219). `ProcessRadioEvents` removes exactly one event per notification (`if` at line 1263, no loop), and the timeout branch of the task loop (line 1193) does not look at the radio queue.
Interleaving: the protocol task is busy (a subslot delay plus a transmission, a slow user callback, a burst of log output) while slot transitions, state changes and radio events fill the 16 places. The radio event task then queues event E and its notification is dropped. From then on the radio queue holds one event more than there are notifications. Frame n is handled when the notification of frame n+1 arrives. Each further drop adds one. After 10 drops the radio queue stays full and new events are deleted at line 223.
Consequence: join responses, acknowledgements and sync beacons are handled one or more frames late, until `Stop` drains the queue. The beacon keeps its own reception timestamp, so the clock correction stays right, but the reaction (radio state after the frame, replies) is late. Transmitted events share the queue, so the "return to receive after TX" step at line 1308 is delayed too.
Likelihood: needs 16 pending notifications once. Rare, and permanent after it happens.
Suggested fix: drain `radio_event_queue_` in a loop, and also in the timeout branch.

**C2. A slot transition served late transmits in a slot that belongs to another node. New.**
Call path: the superframe task posts `{slot, new_superframe, time_in_slot}` (`lora_mesh_protocol.cpp:240` to `243`). The protocol task drains every queued transition (line 1160) and calls `OnSlotTransition(data.slot, ...)`. That function looks up the type of `data.slot` (line 1360) and calls `ProcessSlotMessages`. `TrySendGuardedMessage` checks `CanFitInSlot`, which reads the time inside the slot that is current now (`superframe_service_->GetTimeInSlot()`, line 1398). Nothing compares `data.slot` with the current slot. `current_slot_arrival_time_ms_` is written at line 1163 and read nowhere.
Trigger A: the protocol task is held past a slot boundary (a data received, delivery, pre send or prepare sleep callback that takes longer than the rest of the slot, or a wake from light sleep that comes late). The queued transition for its own TX slot k is served at the start of slot k+1, the fit check passes because slot k+1 has just begun, and the frame goes out in slot k+1.
Trigger B: `Pause()` for longer than one slot, then `Resume()`. The superframe task keeps posting during the pause, the first four transitions stay in the queue, and `Resume` (line 695) drains nothing. The protocol task replays up to four stale slots at once.
Consequence: a transmission outside the node's own slot, so a possible collision with the owner of the current slot. For stale receive slots the radio is armed in a slot the table marks as sleep.
Likelihood: trigger B is a plain API sequence. Trigger A needs a stall longer than the rest of a slot.
Suggested fix: in the drain loop, drop a transition whose slot differs from `GetCurrentSlot()`, and drain the queues in `Resume`.
Relation to the proofs: the slot exclusion theorems of the `Slots` folder assume that a node acts in the slot the table gives it. This path breaks that assumption outside the model.

**C3. The route update callback runs while `table_mutex_` and often `network_mutex_` are held. New, fragile assumption.**
Call path: `LoraMesher::GetLoRaMeshProtocol()` (`loramesher.hpp:187`) gives the application `LoRaMeshProtocol::SetRouteUpdateCallback` (`lora_mesh_protocol.cpp:933`). The routing table calls it from `NotifyRouteUpdate` inside its locked methods (`distance_vector_routing_table.cpp:312`, `347`, `628` and twelve more sites). Two of the callers hold `network_mutex_` as well (`network_service.cpp:304` to `329`, `590` to `597`).
Trigger: a callback that calls back into the library, for example `GetNetworkNodes()` (`table_mutex_`), `IsNodeInNetwork` or `Send` (both reach `network_mutex_` through `FindNextHop`, line 483). `std::mutex` is not recursive.
Consequence: the protocol task blocks forever on a mutex it already owns. Every application call that needs the same mutex blocks too. `Stop` returns `kTimeout` after 5 s and the node never recovers without a reset.
The comment at `network_service.hpp:1774` says user callbacks never run under `network_mutex_`. `ResetNetworkState` follows that rule on purpose (line 3885). The two paths above do not.
Likelihood: only for an application that sets this callback and queries the library from it. The default callback only logs.
Suggested fix: collect route changes under the lock and report them after release, as `ReliableMessaging::RunLocked` already does.

**C4. Callbacks are replaced with no lock while the protocol task may call them. New, low.**
`route_update_callback_`, `data_received_callback_`, `data_received_ex_callback_` and `state_change_callback_` are plain `std::function` members written at `network_service.cpp:607`, `611`, `2521` and `network_service.hpp:1216` with no lock, and called from the protocol task. Setting one after `Start` races with a call in progress. The delivery callback is handled correctly (copied under the mutex, `reliable_messaging.cpp:84` to `88`). Consequence: undefined behaviour on a narrow window. Set callbacks before `Start`, or guard them the same way.

**C5. State timers run only when the notification queue stays empty for the whole wait. New, low.**
`PerformDiscovery`, `PerformJoining`, `CheckElectionBackoff` and the timeout form of `PerformNMElection` are reached only from the `kTimeout` branch (`lora_mesh_protocol.cpp:1193`), since no code sends `STATE_TIMEOUT`. Each notification restarts the wait of up to 100 ms. A node that receives a notification more often than once per wait (short slots, heavy foreign traffic in discovery) postpones its discovery and join timeouts for as long as that lasts. `PerformNMElection` is also called at every slot transition (line 1348), so the election is not affected. Consequence: a late timeout, no deadlock. This is the concurrency side of the liveness question of part 2a: the model fires a timer when its deadline passes, the code fires it at the first quiet wait after the deadline.

**C6. An interrupt that arrives while the radio is being put to sleep is handled after the next `StartReceive`. New, low confidence, needs hardware.**
Interleaving: the protocol task is inside `Sleep()` with `radio_mutex_` held (`radiolib_radio.cpp:268`). A frame completes, the ISR notifies the radio event task, the task wakes and blocks on `radio_mutex_` at line 522, and `Sleep()` suspends it at line 280. The notification, or the blocked call, survives the sleep. At the next `StartReceive` the task is resumed at line 252 and runs `HandleInterrupt`: `getPacketLength()` and `readData()` on a radio that has slept and restarted receive since the interrupt.
Consequence: depends on what the chip returns. If the length reads 0 the frame is lost with "No data received", which is the mild outcome. If the chip still returns the old frame, the event gets a timestamp one sleep period late (`radio_event.hpp:54`), and a sync beacon handled that way would move the superframe start by that amount. The reading cannot decide which happens.
Suggested fix: clear the pending notification in `Sleep()` and `StartReceive()` before the resume.

**C7. Tasks deleted while they may own a mutex. New, teardown only.**
(a) `~RadioLibRadio` deletes the radio event task with no lock (`radiolib_radio.cpp:47`). If the task is inside `HandleInterrupt` it owns `radio_mutex_` and may own the SPI bus lock. The `lock_guard` at line 54 then blocks forever.
(b) `ShutdownProtocolTask` and `DeleteUpdateTask` delete the task after a logged timeout (`lora_mesh_protocol.cpp:514` to `519`, `superframe_service.cpp:724` to `729`). A task stuck in a user callback under a lock is deleted with the lock held, and the destructor then calls `UnwireCallbacks` (`radio_mutex_`, `callback_mutex_`).
(c) `PingPongProtocol::Stop` deletes both tasks with no handshake (`ping_pong_protocol.cpp:65`, `:70`).
Consequence: a hang in the destructor. It matters for unit tests and for applications that destroy and recreate the object. A firmware that never destroys the object does not meet it.

**C8. A message destroyed when the requeue fails. Known (Reliability D3).**
`TrySendGuardedMessage` and `TrySendSubslottedMessage` extract a message, find that it does not fit, and put it back with `AddMessageToQueue` (`lora_mesh_protocol.cpp:1428` to `1441`, `1472` to `1509`). An application thread can fill the queue between the two calls, the requeue returns `kQueueFull`, and the `unique_ptr` destroys the message. The requeue also appends at the back, so the message loses its place. The reading confirms the path that the model report describes. No new information beyond the lock sites.

**C9. Notifications to the superframe task that are skipped. New, low.**
`NotifyUpdateTask` skips a `CONFIG_CHANGED` when the last notification sent was also `CONFIG_CHANGED` (`superframe_service.cpp:947`), even when the earlier one was consumed long ago. It also drops any notification when 30 wait (line 960), which includes `WOKE_UP` after a light sleep. Consequence: the superframe task keeps a wait computed from the old slot duration, or from before the sleep, for at most one old slot or 5000 ms. Slots in that window start late. Self healing.

**C10. Minor.**
- `CalculateNextEventTimeout` returns 1 ms when the superframe is not running (`superframe_service.cpp:868`). The comment says one second. With the gate parked the value is unused.
- The logger drops a line when its semaphore is busy for 100 ms (`logger.cpp:43`). A missing log line during a fault is therefore no evidence that the code path did not run.
- The outcome batch of `ReliableMessaging` holds `2 * kMaxPending` results and drops the rest with an error log (`reliable_messaging.cpp:743`). One locked call does not seem able to produce more, so this looks unreachable.
- `HardwareManager::SendMessage` calls the event callback on the protocol task, which then sends to its own `radio_event_queue_` with a 10 ms wait (`hardware_manager.cpp:141`). When that queue is full the protocol task waits 10 ms for itself and drops the transmitted event. This is part of C1.

#### Summary of 2c

No infinite wait exists in the protocol tasks apart from the radio event task waiting for its interrupt. Every queue send is bounded (0 or 10 ms) and every gate wait has a timeout. In the regions read no two library mutexes are taken in opposite orders. A task can still block forever in one way that the reading found: a user route update callback that calls back into the library (C3). Work is dropped or served late without recovery in two ways: a lost radio notification (C1) and a slot transition served in a later slot (C2). C2 matters most for the formal results, because the slot exclusion proofs assume a node acts in the slot its table gives it.

### 3d. Counters that only grow and resources that are only allocated (code reading)

| Item | Location | Width or capacity | At wrap or when full | Can a remote node fill it |
|---|---|---|---|---|
| Per node packet sequence `seq_` | `message_cache.hpp:33-36`, `152` | atomic `uint8_t`, wraps 255 to 0 | Same `(source, seq)` pair comes back after 256 sends. A receiver that still holds the old pair drops the new packet as a duplicate. Known (Reliability D4, D5) | no, it is the local send counter |
| Seen cache `entries_` | `message_cache.hpp:150` | ring of 32 pairs for all sources together, oldest overwritten | A busy network pushes a pair out after 32 other records, and a late copy is then accepted again. Known (Reliability D6) | yes. 32 frames with distinct pairs empty it of older entries |
| Unicast sequence streams `seq_streams_` | `reliable_messaging.hpp:294`, `310`, `rm.cpp:427-441` | 254 entries, never evicted, saved in the resume snapshot | From the 255th distinct destination on, `AllocateMessageSeq` returns `nullopt` and reliable sends to new destinations fail until `ApplyResumeState` replaces the table. Candidate C4 | no, only the local application |
| Stream sequence `next`, `group_next_seq_` | `rm.cpp:417-423` | `uint8_t`, wraps | Guarded by `PendingSeqSpan(...) >= 32` (line 419). A restored pending entry with a far sequence blocks new sends on that stream until the entry ends | no |
| Reliable pending table `entries_` | `reliable_delivery.hpp:153`, `285`, `rd.cpp:68-72` | 8 entries | `Track` returns `kQueueFull`. Unicast entries end by ack or by retries. Group entries end when their window closes | no. Senders are local |
| Group responders | `rd.cpp:43-54` | 254 per entry, `responder_count` is `uint8_t` | further acks are ignored | yes, bounded and harmless |
| Group windows `group_windows_` | `reliable_messaging.hpp:317` | 8 | tied to the pending table | no |
| Outcome batch | `reliable_messaging.hpp:236-241`, `rm.cpp:741-749` | 16 results per locked section | an extra outcome is logged and dropped. `Tick` plus `CloseExpiredGroupWindows` can produce at most 8 plus 8 | no |
| Delivery windows `streams_` | `delivery_windows.hpp:44`, `91`, `dw.cpp:122-136` | 32 streams, least recently used evicted | A sender whose stream was evicted starts a new window, so an old copy of its message is delivered again. Related to known Reliability D6 | yes. Reliable frames from 33 source addresses evict any stream |
| `use_clock_`, `last_used` | `delivery_windows.hpp:84`, `92` | `uint32_t`, plus one per accepted frame | After 2^32 frames the newest stream looks oldest. Out of practical reach | not in practice |
| Bitmap shift | `dw.cpp:39-41`, `51` | shift count below 32 on both paths | no wrap found | not applicable |
| `restart_regression_ms` negation | `dw.cpp:27` | `-static_cast<int32_t>(x)` | A value of 2^31 or more turns the comparison around. Depends on configuration, same family as known Reliability D7 | no |
| TX queues `message_queues_` | `message_queue_service.cpp:37-50` | 10 vectors, each limited to `max_queue_size_` (default 10, `lora_mesh_protocol.hpp:43`). A limit of 0 means no limit | New messages are refused when full. A message that never fits its slot is never removed (see the retry row in Part 2b). Known class (#179) | yes. Forwarded data and join traffic use the same queues as local traffic |
| Pending joins `pending_joins_` | `ns.cpp:1920`, `1955`, `3645` | 3. Cleared at the superframe boundary only while the node is manager (`ns.cpp:3592`) | RETRY_LATER is sent. A node that stops being manager keeps the entries until `ns.cpp:3933` clears them | yes. Three join requests from three source addresses fill it for one superframe |
| `pending_slot_count` | `ns.cpp:1930-1933` | `uint8_t` sum of up to 3 requested counts, each a raw `uint8_t` of the frame (`join_request_header.cpp:64`) | wraps at 256. Candidate C3 | yes |
| Control slot reservations | `ns.cpp:774-781`, `1056-1077` | filled once from the snapshot, entries dropped at `expires_at_ms` or when the member is back | bounded by the snapshot | no |
| Control slot indices | `ns.cpp:3961-3984` | `bitset<0xFF>`, lowest free index | returns an index at or above `max_network_nodes` when table plus reservations use all lower ones. Candidate C1 | partly. It needs a warm restarted manager and one new joiner |
| Routing table `nodes_` | `dv.cpp:178`, `240`, `280`, `931`, `1143`, `1257` | `max_nodes_` (set from `max_network_nodes`, `ns.cpp:1303`). With `max_nodes_ == 0` there is no limit | the node with the smallest `last_seen` that is not manager is evicted. Known (Routing D5) | yes. An active direct neighbour can advertise 24 new destinations per frame |
| Remembered capabilities | `dv.cpp:1209-1245` | 16, farthest evicted when the newcomer is closer | bounded | yes, harmless |
| `table_version_` | `ns.cpp:1384` | `uint8_t`, modulo 256 | No comparison of versions found on the receive path (`ns.cpp:356-366` only logs it), so the wrap changes no decision | not applicable |
| `consecutive_missed` | `network_node_route.cpp:86`, `.hpp:62` | `uint8_t`, no saturation | For a direct neighbour it stops growing at the inactivation threshold plus 32 probes. For an active node at two or more hops that was heard once (`dv.cpp:788`) it wraps every 256 superframes. One decay step is skipped at the wrap. No changed decision found | no |
| `messages_expected`, `messages_received` | `network_node_route.hpp:54-55` | `uint32_t` | out of practical reach | no |
| `remote_absent_streak`, `local_broadcasts`, `join_retry_count_`, `settled_superframes_`, `inactive_probe_count` | `network_node_route.cpp:58`, `146`, `ns.cpp:3519`, `3420`, `dv.cpp:783` | `uint8_t`, each saturates by an explicit test | no wrap | no |
| `superframes_completed_`, `timing_samples_`, `total_timing_error_ms_`, `sync_drift_accumulator_` | `superframe_service.hpp:494-498`, `sf.cpp:190`, `564`, `863` | atomic `uint32_t`, never reset while running | `NeedsResynchronization` (`sf.cpp:617-630`) divides the lifetime sum of drift by the lifetime count, so the average reacts less and less with uptime. A wrap of the sum needs about 2^32 ms of summed drift | a peer that sends beacons with shifted timing adds to the sum |
| Ping-pong `current_sequence_number_`, `pending_pings_` | `ping_pong_protocol.cpp:342`, `455`, `.hpp:177` | `uint16_t` counter, map with no size limit, entries removed at timeout or at the answer | a reused sequence overwrites the pending entry and its callback | no. Demo protocol outside the mesh protocol |
| RTOS queues | `proto.cpp:128`, `135`, `144`, `sf.cpp:42` | 10 radio events, the protocol notifications, 4 slot transitions, 32 superframe notifications | what happens to a dropped item is a question for Part 2c | radio events: yes |

#### Candidates from the reading of 3b and 3d

Each item is a candidate from reading the code. None has a failing test. "Known" refers to the findings list of `formal/README.md`.

1. **C1, new (related to #174 and PR #176, and to the warm restart reservations).** A manager that resumed after a warm restart can hand out a control slot index at or above `max_network_nodes`. Input: `max_network_nodes = 4`, snapshot with reservations for three members at indices 1, 2, 3. Before those members rejoin, a new node D sends a join request. Path: `ProcessJoinRequest` calls `ShouldAcceptJoin` (`ns.cpp:3024`), which counts the routing table size (0) plus pending joins (0) and ignores the reservations, so D is accepted. `FindLowestAvailableControlSlot` (`ns.cpp:3961-3984`) sees indices 0 to 3 used and returns 4. The ACCEPTED response carries index 4 (`ns.cpp:2015`). `SetControlSlotIndex` refuses the value (`dv.cpp:611-613`) and its result is ignored (`ns.cpp:2070`). `ComputeBandSizes` ignores indices at or above the limit (`ss.cpp:99-107`). D then holds an index outside the control band. With 255 indices in use the function returns 255, which is the "unassigned" marker. Check whether PR #176 changes the admission count.
2. **C2, new (same function as #175).** The manager stores the requested slot count where it granted a smaller one. `ns.cpp:1949` calls `SetRequestedSlots(requested_slots)` with the value read at line 1902, so the buffered request keeps the joiner's own number. `ApplyPendingJoin` reads it back as `allocated_slots` (`ns.cpp:3606`) and writes it to the route (`ns.cpp:3619-3621`), over the granted value written at `ns.cpp:2048`. Input: 1 data slot left, a join request with `requested_slots = 200`. The response grants 1, the route records 200 one superframe later. `GetAllocatedDataSlots` (`ns.cpp:3057-3078`) then reports the budget as used up and every later join gets REJECTED with "No slots available". This reading assumes that `UpdateRoute` stores its `allocated_data_slots` argument for an existing node, which should be checked first. `requested_slots` has no upper bound in the parser (`join_request_header.cpp:64`).
3. **C3, new.** `pending_slot_count` is a `uint8_t` sum (`ns.cpp:1930-1933`) of the stored requested counts. Input: two buffered join requests with `requested_slots` 128 and 128 from two source addresses in one superframe, then a third request. The sum is 0, so `ShouldAcceptJoin` sees no slots committed to pending joins and can grant slots that are already promised. Needs C2 (the stored value is the raw request) and frames with large counts, so a malformed or hostile sender.
4. **C4, new, low.** The table of unicast sequence streams has 254 entries and never frees one (`rm.cpp:427-441`). A node whose application has sent reliable messages to 254 distinct destinations cannot send a reliable message to any further destination. The table is saved and restored with the resume snapshot. Out of reach for a network of 50 nodes unless addresses change over time.
5. **Known class, to check against the open pull requests.** The requeue of a message that does not fit (`proto.cpp:1434`, `1502`) has no limit, so a message whose time on air is above the slot duration stays queued forever (#179, PR #180). The raw tick comparisons at `sf.cpp:905` and `sf.cpp:991` turn the superframe task into a 1 ms poll around the tick wrap (#177, PR #178).
6. **Known.** Sequence reuse after 256 sends and the 32-entry caches (Reliability D4, D5, D6). Eviction of the oldest routing entry while a frame is processed (Routing D5).
7. **Note for Part 2c, outside this reading.** The route update callback runs with `table_mutex_` held (`dv.cpp:347`, `728`, `759`, `768`, `1071`, `1120`, `1177`, `1283`, through `NotifyRouteUpdate` at `dv.cpp:1316`). The mutex is a `std::mutex`. An application callback that calls back into the routing table would block on the same mutex.
8. **Refuted.** `bitset<0xFF>::set(255)` at `ns.cpp:3974` cannot be reached, because reservations are stored only with an index below `max_network_nodes` (`ns.cpp:776`) and routing entries with 0xFF are skipped. Division by zero at `ss.cpp:302` cannot be reached, because the data band is empty when `default_data_slots` is 0. `IsPlausibleSyncBeacon` accepts `total_slots == 0` (`ns.cpp:3107`), and the superframe service rejects that value itself (`sf.cpp:128`, `280`). The `uint8_t` loop at `subslot_scheduler.cpp:62` ends through its explicit break at `n == 1`.


The candidates of 3b, 3c and 3d are numbered C1 and up inside each reading. Section 5 ranks them together with those of 3a and gives the final "new" or "known" mark, which in three places corrects the mark given in the reading.

## 4. New theorems

All in `LoRaMesher/Liveness` and `LoRaMesher/Compose`. Naming as in the [README](../README.md): `risk_` for
what can go wrong in a design as it is, `fixed_` for a corrected variant, no prefix for a
property that holds.

### `LoRaMesher/Liveness/Local.lean`: liveness under local timers

| Theorem | Statement | Hypotheses |
|---|---|---|
| `tick_role` | a timer event never changes the role | none |
| `tick_manager` | a manager that hears nothing stays a manager | none |
| `mu_le` | the measure is at most 16 | none |
| `tick_decreases` | a timer event lowers the measure by at least 1 | role AUTO or NETWORK_MANAGER, state other than NETWORK_MANAGER |
| `isolated_node_manages_network` | after 16 timer events the node is in NETWORK_MANAGER state, for every start state and every field value, every `cfg` | role AUTO or NETWORK_MANAGER |
| `isolated_node_manages_network_after` | the same after `mu n` events | same |
| `bound_16_is_tight` | a concrete node needs exactly 16 | none |
| `kCost_succ`, `dCost_succ` | the missed beacon counter and the surrender retry counter make progress with `uint8_t` arithmetic, including the wrap at 255 | below the threshold |
| `risk_node_only_waits_forever` | NODE_ONLY in DISCOVERY never leaves by a timer | role NODE_ONLY |
| `node_only_returns_to_discovery` | a NODE_ONLY member without network is in DISCOVERY after 7 timer events | no pending election outside NORMAL_OPERATION |

### `LoRaMesher/Liveness/Cycles.lean`: livelocks

| Theorem | Statement | Hypotheses |
|---|---|---|
| `risk_join_rejected_round_is_a_cycle` | beacon, join request, REJECTED, task wake: the node is back in the same state, field by field | node searching, role AUTO or NODE_ONLY, every `cfg` |
| `risk_join_rejected_forever` | after any number of such rounds the node is in DISCOVERY | same |
| `risk_join_unanswered_round_is_a_cycle`, `risk_join_unanswered_forever` | the same through the join timeout | same |
| `risk_join_rejected_trace` | the states of one round on a concrete node, firmware and fixed | none |
| `fixed_join_rounds_bounded` | with a limit on failed rounds an AUTO node manages a network after `limit + 1` rounds | role AUTO and `surrendered` false |

### `LoRaMesher/Liveness/Starvation.lean`: the task loop and its timers

| Theorem | Statement | Hypotheses |
|---|---|---|
| `risk_state_timeout_starved` | the time-out branch is never taken on any later turn | period below wait limit plus handling time, next notification ahead of the wait |
| `risk_state_timeout_starved_at_100ms` | the case of 100 ms slots, 100 ms wait, 1 ms handling | none |
| `slow_slots_do_not_starve` | with a period of at least wait limit plus handling time, one of two turns in a row times out | wait started no later than the notification |
| `fixed_state_timeout_checked_each_turn` | when both branches check the timers, every deadline is seen | wait limit and handling time positive |

### `LoRaMesher/Liveness/Loops.lean`: input-dependent loops

| Theorem | Statement | Hypotheses |
|---|---|---|
| `relay_chain_bounded` | a beacon is relayed at most `max_hops - hop_count` times | none, every byte value |
| `relay_chain_at_most_16` | at most 16 times for a plausible beacon | `isPlausible` |
| `requeue_can_end_iff` | the requeue of a message that does not fit can end exactly when time on air plus guard plus 20 ms is at most the slot | none |
| `risk_requeue_never_ends` | otherwise the fit test fails at every arrival time (known class, #179) | frame larger than the slot allows |
| `join_backoff_le_4` | the join backoff is at most 4 superframes for every retry count and random value, no `uint8_t` wrap | none |

### `LoRaMesher/Compose/JoinSlots.lean`: one composition theorem

Why this one: "no two transmitters in one slot" is the safety property of a TDMA mesh, and it
was proven only inside `Slots` under the hypothesis "distinct indices, same beacon values".
Where the indices come from (admission) and how a node gets its index (the state machine) were
separate proofs with no link.

| Theorem | Statement | Hypotheses |
|---|---|---|
| `findLowest_not_used` | `FindLowestAvailableControlSlot` never returns an index in use | result other than 255 |
| `join_index_fresh` | the index of an accepted join belongs to no node and is inside the band | invariant `Inv`, fixed admission |
| `inv_fresh`, `inv_afterJoin` | the invariant (manager holds 0, indices pairwise distinct and in band) holds at the start and after every accepted join, so after any number of joins | fixed admission |
| `handshake_delivers_index` | request, ACCEPTED response, joiner in NORMAL_OPERATION holding the manager's index, every `cfg` | direct join, no loss, joiner knows manager and network id |
| `pair_exclusive`, `superframe_exclusive` | nodes that are the manager or follow its beacon, with distinct indices, never share a control or data slot. Any number of nodes | H1, creator flag of the manager |
| `control_counts_member`, `joiner_gets_control_slot` | in the next superframe the joiner's table has CONTROL_TX at `sync band + index` | the manager knows the joiner, room in the superframe |
| `frames_in_different_slots_disjoint` | frames in different slots do not overlap in time | offset at most guard plus 20 ms, each frame fits its slot |
| `join_exclusive_two_superframes` | the composition: after the handshake the joiner holds a new index, and in the superframe of the join and in the next one no two nodes share a control or data slot | H1 for both superframes, H2 (members use the stored indices), fixed admission |
| `risk_unfixed_admission_out_of_band` | the audited admission hands out index 3 in a 3-node network, the fixed one refuses | none |

What the composition showed while it was written. Three assumptions had to be stated because
no component proves them: H1 (every transmitter holds the beacon values of the superframe), H2
(a member uses the index the manager stored) and H3 (the clock offset bound). H1 is the weak
point: the joiner enters NORMAL_OPERATION at the JOIN_RESPONSE, with the beacon values it took
when it synchronised, and nothing in the model orders the manager's table rebuild at the next
boundary against the joiner's first TX slot. The theorem is therefore conditional on H1 in each
of the two superframes. Section 6 says what would remove the condition.


## 5. Candidates, ranked

Every item is a candidate. None has a failing test on the C++. Confirmation needs such a test,
which is written separately. "New" means the item is on neither list of `formal/README.md`
(findings checked, model findings not yet checked) and no open pull request (#164, #165, #168,
#170, #172, #176, #178, #180, #183) addresses it. The rank weighs consequence, how ordinary the
trigger is, and how sure the reading is.

### New candidates

**N1. A slot transition served late transmits in a slot of another node.** New. Source: code
reading (3c, C2). No Lean model.
- Input and path: `Pause()` for longer than one slot, then `Resume()`. The superframe task
  keeps posting transitions (`lora_mesh_protocol.cpp:240-243`), up to four stay queued,
  `Resume` (line 695) drains nothing, and the protocol task replays them
  (`lora_mesh_protocol.cpp:1160-1166`). `OnSlotTransition(data.slot)` looks up the type of the
  queued slot and `CanFitInSlot` (line 1398) reads the time inside the slot that is current now.
  `current_slot_arrival_time_ms_` is written at line 1163 and read nowhere. Second trigger: any
  stall of the protocol task past a slot boundary (a slow user callback, a late wake).
- Consequence: a frame leaves in a slot the table gives to another node. This is the one path
  found that breaks hypothesis "a node acts in the slot of its table", on which every exclusion
  theorem rests.
- Test sketch: mock RTOS, node with a TX slot k, `Pause()`, advance time by two slots across k,
  `Resume()`, expect no transmission outside slot k.

**N2. A node that is never admitted goes round DISCOVERY, JOINING, FAULT_RECOVERY for ever.**
New. Source: Lean, `Liveness.risk_join_rejected_forever`, `Liveness.risk_join_unanswered_forever`.
- Input and path (rejected): a network at `max_network_nodes` or with no data slot left, a
  further node X of role AUTO or NODE_ONLY in range. Beacon (`ProcessSyncBeacon`, DISCOVERY
  branch, `network_service.cpp:3337-3380`), `StartJoining` (1098), JOIN_REQUEST in a discovery
  slot (3573), REJECTED (`ShouldAcceptJoin` 3019, `ProcessJoinRequest` 1943), state
  FAULT_RECOVERY (2189), task time-out with no election pending
  (`lora_mesh_protocol.cpp:1214-1230`), `StartDiscovery` (659, timer re-armed at 689), next
  beacon. One round is about two superframes and the retry counter does not grow.
- Input and path (unanswered): X hears beacons of the network and the manager never answers it
  (one-way link, a sponsor that does not relay). Same cycle through `PerformJoining` (2940),
  13 superframes per round.
- Consequence: X never joins and, when AUTO, never forms its own network. The manager answers a
  JOIN_REQUEST from X every round for ever, in the discovery slots that real joiners need. With
  several such nodes the join path of the network is loaded without end.
- Likelihood: normal operation at the capacity limit. Before PR #176 also below the limit
  (the double count, #175).
- Is it intended? Partly. A full network must refuse. No back-off and no give-up exists, and
  the branch carries "TODO: Check this" (`network_service.cpp:2187`).
- Suggested direction: grow a backoff across rejected rounds, and let an AUTO node form its own
  network after a number of failed rounds (`Liveness.fixed_join_rounds_bounded`).
- Test sketch: manager with `max_network_nodes = 2` and one member, a third AUTO node, run 40
  superframes, expect the third node to stop asking or to manage a network. Today it sends a
  JOIN_REQUEST about every second superframe.

**N3. The discovery window is 30 s whatever the superframe of the network in range.** New.
Source: code reading, no Lean model. Confidence medium.
- Input and path: `LoRaMeshProtocol::StartDiscovery` (`lora_mesh_protocol.cpp:1953-1974`) calls
  `StartSuperframeDiscovery`, which sets 10 slots of 1000 ms
  (`superframe_service.cpp:306-316`). `GetDiscoveryTimeout` returns three such superframes plus
  a jitter of 0 to 5 s (342-360). An AUTO node that starts in range of a network whose
  superframe is longer than about 30 s and hears no beacon inside its window calls
  `CreateNetwork` (`network_service.cpp:2937`).
- Consequence: a second network next to the first. Merge is disabled
  (`kNetworkMergeEnabled = false`), so the two stay apart.
- Likelihood: role AUTO only. For a superframe of T seconds the chance is about 1 - 32/T per
  cold start (60 s gives about one start in two). The recommended deployment (one
  NETWORK_MANAGER, NODE_ONLY for the rest) is not affected. PROTOCOL_SPEC 6.1.1 calls the
  window "typically ~30 seconds" and does not relate it to the superframe of the network.
- Test sketch: manager with a 60 s superframe, AUTO node started at 20 random phases, expect
  every run to end in NORMAL_OPERATION.

**N4. The state timers do not run while notifications keep the task loop busy.** New. Source:
Lean `Liveness.risk_state_timeout_starved` plus code reading (3c, C5).
- Input and path: slot duration of 100 ms (guard time below 50 ms and a short time on air), or
  slots of up to about 200 ms with a frame in every slot. The wait at
  `lora_mesh_protocol.cpp:1081` returns `kOk` every time, so the branch at 1193 never runs.
  `STATE_TIMEOUT` (1091) is never sent.
- Consequence: a NODE_ONLY member that lost five beacons stays in FAULT_RECOVERY and does not
  rejoin when the manager returns. A joiner never times out.
- Likelihood: low with default settings (slots of 150 ms and more, quiet gaps exist).
- Suggested fix: run the state timer checks on every turn of the loop.
- Test sketch: mock RTOS with 100 ms slots, NODE_ONLY member, stop the manager's beacons for
  six superframes, restart them, expect NORMAL_OPERATION again.

**N5. One lost `RADIO_EVENT` notification delays every later frame until `Stop`.** New. Source:
code reading (3c, C1).
- Path: `NotifyProtocolTask` drops when 16 notifications wait (`lora_mesh_protocol.cpp:2154`).
  `ProcessRadioEvents` takes one event per notification (line 1263) and the time-out branch
  does not look at the radio queue. After one drop, frame n is handled when frame n+1 arrives.
- Consequence: join responses, acknowledgements and beacons handled one frame late for the
  rest of the run. After ten drops the radio queue stays full.
- Suggested fix: drain the radio queue in a loop, also in the time-out branch.

**N6. The manager stores the requested slot count where it granted fewer.** Seen in the state
machine report as an unconfirmed note, on no list. Source: code reading (3d, C2).
- Path: `network_service.cpp:1949` buffers `requested_slots`, `ApplyPendingJoin` (3606,
  3619-3621) writes it to the route over the granted value of line 2048. Input: one data slot
  left and a request for 200.
- Consequence: `GetAllocatedDataSlots` reports the budget as used up, every later join is
  REJECTED, and those joiners enter cycle N2.
- Open point: whether `UpdateRoute` overwrites the allocation of an existing entry. Check
  first.

**N7. A resumed manager can hand out a control slot index outside the band.** New, related to
#174 and PR #176. Source: code reading (3d, C1).
- Path: `ShouldAcceptJoin` (`network_service.cpp:3024`) counts the routing table and pending
  joins and ignores control slot reservations. `FindLowestAvailableControlSlot` (3961-3984)
  counts them. Input: `max_network_nodes = 4`, a warm-restarted manager with reservations 1, 2,
  3, a new node that joins before the old members return. It gets index 4.
- Consequence: the joiner holds an index its table never serves
  (`Slots.index_out_of_band_is_mute`). `Compose.join_index_fresh` needs the fixed admission for
  this reason. Check whether PR #176 bounds the index or only the count.

**N8. The route update callback runs under `table_mutex_`, in two paths also under
`network_mutex_`.** New, fragile assumption. Source: code reading (3c, C3).
- An application callback set through `SetRouteUpdateCallback` that calls `GetNetworkNodes`,
  `IsNodeInNetwork` or `Send` blocks the protocol task for ever on a `std::mutex` it owns
  (`distance_vector_routing_table.cpp:312, 347, 628`, `network_service.cpp:304-329, 590-597`).
  The comment at `network_service.hpp:1774` promises the opposite.

**N9. Smaller items, new, low.**
- An interrupt during `Sleep()` is handled after the next `StartReceive`, with a timestamp taken
  then (3c, C6). Needs hardware to decide.
- Tasks deleted at teardown while they may own a mutex (3c, C7).
- Callbacks replaced with no lock after `Start` (3c, C4).
- The table of 254 unicast sequence streams never frees an entry (3d, C4).
- The superframe task skips a `CONFIG_CHANGED` notification when the previous one was the same
  kind (3c, C9).

### Candidates that match known items

| Item | Where it is known |
|---|---|
| Requeue of a message that can never fit (`Liveness.risk_requeue_never_ends`) | #179, PR #180. Check that the fix drops such a message |
| Raw tick comparisons in the superframe task (`superframe_service.cpp:905, 991`) and in `PerformJoining` (2949) | #177, PR #178 |
| Message destroyed when the requeue finds the queue full (3c, C8) | reliability D3, waiting for a C++ check |
| Seen cache of 32 pairs, sequence reuse, eviction of a delivery stream | reliability D4, D5, D6, waiting for a C++ check |
| Eviction of the routing entry of the frame's sender | routing D5, waiting for a C++ check |
| `pending_slot_count` wraps at 256 | in the model since the state machine report (`Fsm.Join.fragile_pending_slot_count_wraps`), on no list |
| Admission accepts an index outside the band, joiner counted twice | #174, #175, PR #176 |
| Election tie, role overlap | #166, #167, PR #168 |
| NODE_ONLY node with a pending election after a role change (excluded by hypothesis in `Liveness.node_only_returns_to_discovery`) | state machine 3.4, waiting for a C++ check |

### Refuted in this audit

- "A beacon of a dead manager circulates among members." Refuted: `Liveness.relay_chain_bounded`.
- "Two nodes defer to each other for ever." Refuted: `Fsm.yieldsTo_asymm` with
  `Liveness.tick_decreases`.
- "The saturated join retry counter silences a joiner." Refuted: `Liveness.join_backoff_le_4`.
- "The `uint8_t` missed beacon counter can wrap and keep a member in NORMAL_OPERATION."
  Refuted: `Liveness.kCost_succ`, six superframes at most from the value 255.
- "A routing table cycle can hang a loop." Refuted by reading: no loop follows `next_hop`
  chains (3b).
- "A lock order inversion exists between library mutexes." Not found in the regions read (3c).

## 6. What it would take to claim more

In order of value per week of work.

1. **Failing tests for N1 to N7.** One or two days each with the mock RTOS. This turns
   candidates into defects or removes them. It is the cheapest gain.
2. **Model checking of the composed system.** Three to five nodes, each with the `Fsm` node,
   a slot table, a clock offset and a lossy channel, explored exhaustively with the closure
   checker of `Fsm/Network.lean` or with an external model checker (TLA+ or a Promela model
   derived from the Lean definitions). It answers "does the network re-form after any single
   failure" for small sizes and would have found N2 and N3 mechanically. Two to four weeks.
3. **A model of the task structure.** Three tasks (radio event, superframe, protocol), their
   queues with real sizes and their mutexes, as a transition system. N1, N4 and N5 live there
   and no current theorem can see them. Two to three weeks for the model, more for proofs.
4. **Remove H1 from the composition.** Model the superframe start (`HandleSuperframeStart`) as
   one function across `Fsm`, `Slots` and `Routing`, and prove that a node that received the
   beacon of superframe k has the table of superframe k before its first TX slot. One to two
   weeks.
5. **Carry the clock offset through execution.** Compose `Timing.sync_estimate_error` over
   relays and add drift over a superframe, to turn H3 into a theorem with numbers per spreading
   factor. One week.
6. **Refinement from C++ to Lean.** Today the link is "the model was written by reading the
   code". Stronger links, cheapest first: differential tests (run the C++ function and the Lean
   definition on the same generated inputs and compare, a few days per component), then
   extraction of test vectors from Lean into GoogleTest, then a verified translation of chosen
   functions (months, and no tool does this for C++20 today).
7. **Hardware in the loop.** Clock drift, radio latency, interrupt timing during sleep (N9) and
   real time on air cannot be decided by a model. A bench of three to five boards with a logic
   analyser on the radio lines, running the join, manager loss and rejoin scenarios of this
   report.

## 7. Limits of this audit

- The coverage map of section 1 was built mechanically and curated by hand for the large files.
  The "not covered" notes of the big service functions are generic where the body was not
  reread.
- Sections 3b, 3c and 3d are code readings by one reader each. A reading can miss a guard, and
  it can miss a path.
- The liveness theorems are about the `Fsm` model: timers are events, frames arrive or do not,
  and there is one node. "Fairness" means the armed timer fires. N4 is exactly the case where
  the real task loop breaks that assumption.
- The composition theorem covers one direct join without loss and is conditional on H1, H2 and
  the fixed admission.
- Lean comments of the new folders cite line numbers of commit 38d36fd where a line
  was reread for this audit, and of 6f8ef0a where they repeat a citation of the `Fsm` model.
  The two differ by 3 to 7 lines in `network_service.cpp` after line 3092.
