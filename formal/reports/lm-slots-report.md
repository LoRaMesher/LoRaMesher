# LoRaMesher model: slot allocation and scheduling

Component: slot allocation and scheduling. Audited commit: 6f8ef0a (upstream main).
Lean files: `LoRaMesher/Slots/` (10 modules, built by `lake build LoRaMesher`, no `sorry`,
no `native_decide`, no new axiom, no warning). The axiom audit runs at every build in
`LoRaMesher/Slots/Audit.lean`.

Short answer: three findings in the C++ and one fragile assumption. The core allocation
algorithm (band sizes, table fill, exclusion, listening) is proven sound for every input.
The findings sit at its borders: join admission, the subslot search, and configuration
validation.

## 1. What was modelled

| C++ (commit 6f8ef0a) | Lean definition | File |
|---|---|---|
| `SlotScheduler::Context`, `SlotPlan` (slot_scheduler.hpp:58-82, 179-190) | `Ctx`, `Plan` | Plan.lean |
| `SlotScheduler::ComputeBandSizes` (slot_scheduler.cpp:82-213) | `computeBandSizes`, with `controlSlots`, `nmMaxIndex`, `bandData`, `bandSync`, `bandDiscovery`, `bandActive`, `superframeSlots`, `sleepSlots`, `slotCountOf` | Plan.lean |
| `SlotAllocation`, `SlotType`, `IsTxSlot` (slot_allocation.hpp:23-45, .cpp:13-16) | `SlotAllocation`, `SlotType`, `SlotType.isTx` | Fill.lean |
| `SlotScheduler::FindDataSlotOwner` (slot_scheduler.cpp:215-245) | `findDataSlotOwner`, `ownerStep`, `effIdx` | Fill.lean |
| `SlotScheduler::FillSlotTableLocked` (slot_scheduler.cpp:247-329) | `fillSlotTable` (loop by loop: `phaseLoop`, `plainLoop`), closed form `slotAt`, `layout` | Fill.lean |
| `SlotScheduler::RebuildSlotTable` (slot_scheduler.cpp:331-338) | `rebuild` | Fill.lean |
| `SlotScheduler::SetDiscoverySlots` (slot_scheduler.cpp:469-487) | `discoverySlotCount` | Modes.lean |
| `SlotScheduler::SetJoiningSlots`, the rewrite loop (slot_scheduler.cpp:511-569) | `joinStep`, `joiningSlots` | Modes.lean |
| Capacity test of `NetworkService::ShouldAcceptJoin` (network_service.cpp:3024-3028) | `capacityOk` | Join.lean |
| `NetworkService::FindLowestAvailableControlSlot` (network_service.cpp:3957-3978) | `findLowestAvailableControlSlot`, `usedIndices` | Join.lean |
| Index choice of `ProcessJoinRequest` for a new node (network_service.cpp:1960-2011, 2070) and `SetControlSlotIndex` (distance_vector_routing_table.cpp:606-621) | `processJoin`, `afterJoin`, `afterBoundary` | Join.lean |
| `SubslotScheduler::ComputeTiming` (subslot_scheduler.cpp:16-119) | `computeTiming`, with `computeLayout`, `trailingGuard`, `searchSubslots`, `timingFor` | Subslot.lean |
| `FitsInSlot` (slot_tx_budget.hpp:35-40) | `fitsInSlot` | Subslot.lean |
| `LoRaMeshProtocolConfig::Validate` (protocol_configuration.hpp:663-694) | read, not mirrored: it places no condition on the slot parameters, so they are free inputs | Config.lean |

Integer widths follow the C++ (`UInt8`, `UInt16`, `UInt32`, `UInt64`), with the same
wraparound and the same narrowing casts. Loop counters that are `size_t` in the C++ are `Nat`
(they stay below 65536, so no wrap is possible).

Left out:
- The three float computations of `ComputeBandSizes` (duty-cycle slots, minimum-sleep floor,
  logged duty cycle). Their results are free inputs (`FloatInputs`), so every theorem holds for
  whatever the float code returns. The float code itself is not checked.
- `ExpandSyncBeaconListening`, `RestoreSyncBeaconTxSlot`, `ScheduleDiscoverySlotForwarding`,
  `IsTDMANeighbor`, `LogSlotTable`, serialization of `SlotAllocation`, `RestoreSchedule`.
- `SubslotScheduler::ValidateConfig` (no caller in `src/`), `MixAddressFrame` (a hash, no
  arithmetic property at stake).
- Mutexes, task timing, and when a rebuild runs relative to a slot boundary.
- The "heard" test of a routing node (`IsDirectNeighbor() || HeardDirectlyWithin(...)`) is one
  boolean input per node.

## 2. Properties proven

All in `LoRaMesher/Slots/`. "Any input" means: every value of every field of `Ctx`, any routing
table, any float result.

Bounds and integer safety (Plan.lean, Properties.lean, Modes.lean):
- `bands_exact`: every band size equals its natural-number formula. No cast loses a bit, no sum
  wraps. Any input.
- `totalActive_le`: the active band is at most 1278, so the 16-bit sum cannot wrap. Any input.
- `slotCount_le_255`: `slot_count <= 255`. Any input.
- `rebuild_in_bounds`: a rebuild writes at most 255 of the 256 entries of `slot_table_`. Any
  input. This closes the question of `todos/slot_table_underflow.md` for commit 6f8ef0a.
- `sleep_no_underflow`: `sleep_slots` is the truncated difference, the ternary guard works.
- `table_length`, `table_get`, `slotNumber_eq`: the table has exactly `slot_count` entries,
  entry `i` has `slot_number = i`.
- `fill_eq`: the five loops of `FillSlotTableLocked` write exactly the closed form `slotAt`.
- `control_le_maxNodes`, `control_nm`, `control_follower`: the control band is
  `min(max index + 1, max_network_nodes)` on the manager and `min(node_count,
  max_network_nodes)` on a follower.
- `dataControlIndex_toNat`, `dataControlIndex_ne_ff`: the cast of `k / default_data_slots` to
  8 bits is exact, and a data slot is never attributed to index 0xFF.
- `discoverySlotCount_in_bounds`: `SetDiscoverySlots` stays in the table when the previous
  `slot_count_` was at most 256.

Determinism and agreement (Agreement.lean):
- `follower_plan_agree`: the band sizes of a follower depend only on the three beacon values
  (depth, node count, total slots) and on `max_network_nodes`, `max_data_slots`,
  `default_data_slots`. Not on its routing table, its index or the float settings.
- `nm_follower_layout_agree`: a follower that holds the manager's node count, slot count and
  depth lays out the same bands as the manager.

Exclusion and listening (Properties.lean, Agreement.lean):
- `tx_exclusion`: two nodes with the same band sizes, the same `default_data_slots` and
  different control indices never both transmit in a control or data slot. Nothing is assumed
  about their routing tables.
- `nm_follower_exclusion`: the same between the manager and a follower that received its beacon.
- `control_tx_heard`: wherever a node has CONTROL_TX, every node with the same bands and
  another index has CONTROL_RX.
- `data_tx_heard`: wherever A has a data TX slot, a node B that hears A as the only claimant of
  A's index has RX with target A. Hypothesis needed: unique claimant (the code picks the most
  recently seen when two claim the same index).
- `owner_of_unique_claimant`, `owner_none`: behaviour of `FindDataSlotOwner`.
- `sync_slot0`, `sync_layer`, `sync_tx_same_hop`: slot 0 is the manager's, layer `h` is
  transmitted by hop distance `h` and listened to by hop distance `h + 1`, two nodes at
  different hop distances never share a sync TX slot.

Coverage (Properties.lean, Join.lean):
- `control_turn`: a node whose index is inside the control band has CONTROL_TX in exactly slot
  `sync + index`. `controlTx_iff` shows it has no other.
- `data_turn`: a node whose `default_data_slots` slots lie in the data band has TX in each.
- `discovery_tail`, `discovery_count`: the discovery slots are the last
  `min(discovery, slot_count - sync - control - data)` slots.
- `joining_no_member_tx`: a joining node never transmits in a sync, control or data slot.

Subslots and TX budget (Subslot.lean):
- `fitsInSlot_iff`: `FitsInSlot` is exactly `t + guard + toa + 20 <= slot`, the 64-bit sum
  cannot wrap.
- `computeLayout_some`: a feasible layout has `n * (guard + tx_window) <= slot`, no wrap.
- `computeTiming_in_slot`: a valid timing has its TX window inside the slot, and with a known
  time on air the transmission ends inside the slot. Hypotheses needed: `num_subslots *
  guard_time_ms < 2^32` (a guard above 16 million ms breaks it, no validator forbids that for
  the subslot configs, no sane user sets it), slot below `2^32 - 30` ms.

Configuration (Config.lean):
- `default_config_fits`, `fixed_validated_config_fits`: see defect 3.3.
- `zero_data_slots_no_data_band`, `zero_max_nodes_no_control_band`: the validator accepts
  `default_data_slots = 0` and `max_network_nodes = 0`. Both give a network that cannot carry
  data or routing. No crash: the division by zero at slot_scheduler.cpp:302 is not reached.

## 3. Defects

### 3.1 The manager accepts one node more than the control band holds. The extra node can never transmit

Kind: bug. Happens in normal operation, as soon as a network reaches `max_network_nodes`.

C++ location: `NetworkService::ShouldAcceptJoin`, network_service.cpp:3024-3028, together with
the index choice at network_service.cpp:2004-2010 and the control band cap at
slot_scheduler.cpp:98-107.

Mechanism:
1. `ShouldAcceptJoin` rejects when `routing_table_->GetSize() + pending_node_count >=
   max_network_nodes`. The manager is not in its own routing table (`UpdateNode` refuses the
   local address, distance_vector_routing_table.cpp:264, and the `AddNode` of `CreateNetwork` is
   commented out, network_service.cpp:1496-1508). So the test allows `max_network_nodes`
   members besides the manager.
2. The manager holds control index 0 (network_service.cpp:1486). Members get the lowest free
   index (`FindLowestAvailableControlSlot`, :3957). With `max_network_nodes - 1` members the
   indices `0 .. max_network_nodes - 1` are all taken. The next joiner passes the capacity test
   and receives index `max_network_nodes` in an ACCEPTED JoinResponse (:2014-2016).
3. The manager's routing table refuses to store that index (`SetControlSlotIndex`,
   distance_vector_routing_table.cpp:611-614) and `ComputeBandSizes` skips indices at or above
   `max_network_nodes` (slot_scheduler.cpp:99-101) and caps the band (:105-107). The beacon keeps
   announcing `node_count = max_network_nodes`.
4. The joiner stores the index without a range check (network_service.cpp:2135) and enters
   NORMAL_OPERATION (:2148). In its slot table the control loop runs over indices
   `0 .. node_count - 1` and never reaches its own (slot_scheduler.cpp:283-286). Its data slots
   are those of control index `k / default_data_slots`, which is always below `node_count`
   (:301-303). It gets no CONTROL_TX and no TX slot.

Concrete trigger: `max_network_nodes = 3`. Manager plus nodes A and B join normally (indices 1
and 2). Node C sends a JoinRequest. Routing table size is 2, `2 + 0 >= 3` is false, C is
accepted with control slot index 3. With the default `max_network_nodes = 50` the same happens
to the 50th node that joins a manager (51st member).

Consequence: C believes it is a member. It hears beacons, so it never enters fault recovery. It
cannot send its routing table nor any application data, and the other nodes drop it when its
route times out. The spec (section 5.6) promises "each node gets exactly one CONTROL_TX slot per
superframe". We found no path in the scheduler that detects the situation. Whether another
service later evicts the node was not traced.

Likelihood: certain once the network is full by the documented meaning of `max_network_nodes`
("maximum number of nodes in the network"). Small values make it likely in practice, for
instance `max_network_nodes = 5` for a five-node deployment.

Existing tests: none covers admission at the limit. `routing_limits_test.cpp:188-194` only
checks the routing table size. In unit tests that call `SetState(NETWORK_MANAGER)` without
`CreateNetwork`, `my_control_slot_index_` stays 0xFF, the first joiner gets index 0 and the
defect is hidden.

Lean (`LoRaMesher/Slots/Join.lean`):
- `defect_join_index_out_of_band`: whenever every index below `max_network_nodes` is used and
  the capacity test passes, the join is accepted with an index at or above `max_network_nodes`.
- `defect_join_reached_by_three_joins`: the trigger above, step by step from an empty manager.
- `defect_join_default_config`: the same with 50.
- `out_of_band_index_is_mute`: a node with such an index has no CONTROL_TX and no TX slot, for
  any routing table and any beacon.
- `defect_manager_band_stays`, `defect_fourth_member_table`: the manager's band stays at 3, and
  the full 16-slot table of the fourth member.
- `fixed_join_index_in_band`, `fixed_join_three_nodes`, `fixed_join_still_accepts`,
  `fixed_join_member_has_control_slot`: with the fix every accepted index is below
  `max_network_nodes` and gets its control slot.

Suggested fix, in `ProcessJoinRequest` after the index is chosen (network_service.cpp:2010):

```cpp
if (control_slot_index >= config_.max_network_nodes) {
    LOG_WARNING("No control slot left for 0x%04X, rejecting", source);
    pending_joins_.pop_back();
    return SendJoinResponse(source, JoinResponseHeader::REJECTED, 0, sponsor_address);
}
```

Checking the index is safer than changing the count test to `GetSize() + pending + 1`, because
reservations (`control_slot_reservations_`) also occupy indices without being in the routing
table. A second guard on the joiner (ignore an ACCEPTED response whose index is at or above its
own `max_network_nodes`) would protect against a manager with a different configuration.

GoogleTest that fails today (fixture of `comprehensive_slot_allocation_test.cpp`, written from
reading the code, not compiled):

```cpp
TEST_F(ComprehensiveSlotAllocationTest, JoinNeverAssignsIndexOutsideControlBand) {
    NetworkConfig cfg;
    cfg.node_address = test_node_address_;
    cfg.max_network_nodes = 3;
    ASSERT_TRUE(network_service_->Configure(cfg).IsSuccess());
    network_service_->SetState(ProtocolState::NETWORK_MANAGER);
    network_service_->SetNetworkManager(test_node_address_);
    network_service_->SetMyControlSlotIndex(0);  // as CreateNetwork() does
    for (int i = 0; i < 3; ++i) {
        auto msg = JoinRequestMessage::Create(test_node_address_,
                                              static_cast<AddressType>(0x2001 + i), 2);
        ASSERT_TRUE(msg.has_value());
        network_service_->ProcessReceivedMessage(msg->ToBaseMessage(), 0);
        network_service_->ApplyPendingJoin();
    }
    // Every admitted member must hold a control index inside the band.
    for (const auto& node : network_service_->GetRoutingTable()->GetNodesCopy()) {
        EXPECT_LT(node.control_slot_index, cfg.max_network_nodes);
    }
    // Today: the third joiner is in the table with index 0xFF, after an
    // ACCEPTED response that carried index 3.
}
```

PR #161 (feat/slot-config): not fixed. The capacity test is only renamed to
`config_.slots.max_network_nodes`.

A variant with the same root cause (admission by counts, allocation by index), less likely and
not modelled: `ShouldAcceptJoin` budgets data slots by the sum of the slots of active nodes
(`GetAllocatedDataSlots`, :3048-3066), while the table gives index `c` the slots starting at
`c * default_data_slots`. An inactive node still holds its index but no longer counts, so a
joiner can be accepted with an index whose data slots lie beyond `max_data_slots` and get a
control slot but no data slot. The spec states that "an index whose slots would exceed
`max_data_slots` gets no data slots" but the JoinResponse still reports allocated slots.

### 3.2 `ComputeTiming` keeps a subslot count whose TX window is shorter than the message

Kind: bug (arithmetic of the search criterion). Depends on configuration and message size.

C++ location: `SubslotScheduler::ComputeTiming`, subslot_scheduler.cpp:60-75.

Mechanism: the search accepts the largest `n` for which the last subslot's transmission ends
inside the slot (`(n - 1) * subslot_duration + guard + toa <= slot`). It does not require
`toa <= tx_window`. The trailing guard (up to 30 ms) and the division remainder give a band of
up to 34 ms where the message is longer than its window. The header comment says the count "is
reduced so each subslot can hold one transmission (guard + ToA)" and the unit tests
`LowToaKeepsAllSubslots` and `ModerateToaCapsSubslotCount` assert `tx_window_ms >= toa`, so the
intent is clear.

Concrete triggers:
- Slot 1000 ms, 5 subslots, guard 10 ms (the validator's minimum, the value the unit tests
  use), ToA 200 ms. Result: valid, 5 subslots, `tx_window_ms = 184`, `subslot_duration_ms =
  194`. Subslot 0 transmits from 10 to 210 ms, subslot 1 starts at 204 ms. Neighbouring
  subslots overlap by 6 ms, up to 20 ms at ToA 214.
- Slot 1000 ms, 5 subslots, default guard 50 ms, ToA 170 ms. Result for subslot 4: valid, start
  826 ms. `TrySendSubslottedMessage` (lora_mesh_protocol.cpp:1483-1511) then calls
  `CanFitInSlot`, which needs `826 + 170 + 20 <= 1000` and fails. The fallback sends at once
  ("Subslot doesn't fit, sending immediately"), with no guard time and inside subslot 0's
  window. This happens to an on-time node, one identifier in five.

Consequence: the mechanism that separates same-hop sync beacon forwarders and discovery
senders does not separate them for these sizes. Overlapping LoRa frames of the same spreading
factor are usually lost. Sync beacon forwarding and join traffic become less reliable. No
crash, no out-of-slot transmission (`computeTiming_in_slot` proves the end stays in the slot).

Likelihood: narrow. The ToA must fall between `tx_window` and `tx_window + 34 ms`. Overlap of
neighbouring subslots needs a guard below 34 ms (accepted range 10 to 500). The second trigger
needs a ToA in a 20 ms band and exists with the default guard.

Lean (`LoRaMesher/Slots/Subslot.lean`): `defect_subslot_window_shorter_than_toa`,
`defect_subslot_overlap`, `defect_subslot_valid_but_never_fits`. Fixed variant
`computeTimingFixed`: `searchFixed_spec`, `fixed_subslot_window_holds_toa`,
`fixed_subslots_do_not_overlap` (two valid timings in different subslots are separated by at
least one guard time), `fixed_agrees_on_existing_tests` (same results on the four ToA unit
tests), `fixed_subslot_witnesses`.

Suggested fix: in the search loop replace the last-offset test by the window test.

```cpp
if (compute_layout(n, sd, txw) && toa_ms <= txw) {
    effective_subslots = n;
    break;
}
```

`toa <= txw` implies the old condition, because `n * subslot_duration + trailing_guard <=
slot`. With a trailing guard of at least 20 ms it also makes the last subslot pass
`FitsInSlot`.

GoogleTest that fails today (not compiled):

```cpp
TEST(SubslotSchedulerTest, WindowHoldsMessageNearTheLimit) {
    SubslotConfig config;
    config.num_subslots = 5;
    config.guard_time_ms = 10;
    auto t0 = SubslotScheduler::ComputeTiming(1000, config, 0, 200);
    auto t1 = SubslotScheduler::ComputeTiming(1000, config, 1, 200);
    ASSERT_TRUE(t0.is_valid);
    ASSERT_TRUE(t1.is_valid);
    EXPECT_GE(t0.tx_window_ms, 200u);                         // today 184
    EXPECT_GE(t1.tx_start_offset_ms, t0.tx_start_offset_ms + 200u);  // today 204 < 210
}
```

PR #161: not touched.

### 3.3 `Validate()` accepts configurations whose network does not fit in 255 slots

Kind: fragile assumption (missing validation). Needs a large network, about 84 nodes or more
with 2 data slots each.

C++ location: `LoRaMeshProtocolConfig::Validate`, protocol_configuration.hpp:663-694 (no check
of `max_network_nodes`, `max_data_slots`, `default_data_slots`), and the cap at
slot_scheduler.cpp:175-181.

Mechanism: the active band is `3 * (depth + 1) + N + min(N * default_data_slots,
max_data_slots)`. The superframe is capped at 255 slots because the beacon field is one byte.
When the active band is larger, the fill loops stop at `slot_count`: the tail of the data band
is cut and the discovery reserve becomes 0. Only a warning is logged.

Concrete trigger: `max_network_nodes = 120`, `max_data_slots = 240`, `default_data_slots = 2`,
1-hop network with 100 members. The manager needs 309 active slots. The table has 255: the
members with control indices 76 to 100 have no data slot although their joins were accepted,
and there is no DISCOVERY_RX slot left, so no node can join and no NM_CLAIM can be heard. The
spec (section 5.4) calls losing the discovery tail a break of mesh recovery.

Likelihood: low for typical deployments. The default configuration is safe at any hop limit
(`default_config_fits`).

Lean (`LoRaMesher/Slots/Config.lean`): `defect_accepted_config_overflows_superframe`,
`configFits` (proposed rule), `fixed_validated_config_fits` (under the rule the manager's
superframe always holds the whole active band and the full discovery tail).

Suggested fix: add to `Validate()`

```cpp
const unsigned active = 3u * (max_hops_ + 1u) + max_network_nodes_ +
    std::min<unsigned>(max_network_nodes_ * default_data_slots_, max_data_slots_) +
    churn_margin_slots_;
if (active > 255) return "Slot parameters do not fit in a 255-slot superframe";
if (default_data_slots_ == 0) return "default_data_slots must be at least 1";
if (max_network_nodes_ < 2) return "max_network_nodes must be at least 2";
```

GoogleTest that fails today: build a `LoRaMeshProtocolConfig` with the values above and
`EXPECT_FALSE(config.IsValid())`.

PR #161: partly addressed. The superframe ceiling becomes 512 slots by default
(`LORAMESHER_MAX_SLOTS`), the beacon field 16 bits, and the plan carries an
`active_band_truncated` flag that is logged. The worst case over all accepted values is still
larger (up to 3 * 17 + 255 + 255 = 561), and there is still no validation rule.

### 3.4 Exclusion rests on every node holding the same three beacon values

Kind: fragile assumption, known to the authors (the residual behaviour described in
`todos/slot_table_underflow.md`).

The slot of a node is `sync + index` (control) or `sync + node_count + index *
default_data_slots + j` (data). `sync` comes from the beacon's depth and `node_count` from the
beacon. A node that misses the beacon of the superframe in which the depth or the node count
changes (every join changes the node count) keeps the old offsets until its next beacon.

Lean (`LoRaMesher/Slots/Agreement.lean`): `fragile_stale_depth_control_collision` (depth 1
against depth 2: two nodes with indices 2 and 1 both have CONTROL_TX in slot 4),
`fragile_stale_count_data_collision` (node count 3 against 4: indices 2 and 1 both have TX in
slot 9). The positive side is `follower_plan_agree`: these values, plus three configuration
values, are the only inputs.

Not reported as a bug. A cheap hardening would be to skip data TX in a superframe whose beacon
was missed after the layout changed. Not designed here.

### 3.5 Minor observations

- Spec mismatch: section 5.8.2 gives "Beacon Slots = max_hops" and "Discovery Slots = min(5,
  max(2, ceil(N/3)))". The code and section 5.1 use `depth + 1` and `2 * (depth + 1)`. The
  pseudo-code of section 5.5.2 loops over `max_hops` layers, the code over `depth + 1`.
- An elected manager keeps `number_of_slots_per_superframe_` from its predecessor's beacons
  (`CreateNetwork` does not reset it, network_service.cpp:1445-1530), and `ComputeBandSizes`
  never goes below that value (slot_scheduler.cpp:206-210). Its superframe can therefore never
  shrink below the size the previous manager announced. Efficiency only, possibly intended.
- A join that arrives while another is pending is counted twice in the capacity test (the
  first joiner is already in the routing table and still in `pending_joins_`). It makes the
  manager reject one join too early during that superframe. Harmless.

## 4. Candidates refuted

- Unsigned underflow of `sleep_slots` (the old note): fixed in this commit, proven
  (`sleep_no_underflow`, `rebuild_in_bounds`).
- Out-of-bounds write when the active band exceeds the superframe: every loop is bounded
  (`table_length`, `fill_eq`), including the sleep and discovery loops that do not test
  `slot_index`.
- Division by zero with `default_data_slots = 0` (slot_scheduler.cpp:302): the loop runs zero
  times.
- Narrowing casts in `ComputeBandSizes` (`uint16` to `uint8` for control and data): exact
  (`bands_exact`), thanks to the `std::min` before each cast.
- A node without index (0xFF) taking data slot TX because `control_index == 0xFF`: impossible
  (`dataControlIndex_ne_ff`).
- `std::bitset<0xFF>::set` out of range in `FindLowestAvailableControlSlot`: every index set
  is guarded to be below 255 (code reading: :3959, :3963, reservations filtered at :730).
- Beacon announcing `min(depth, max_hops)` while the manager lays out with `depth`: the
  routing table refuses hop counts above `max_hops` (distance_vector_routing_table.cpp:76,
  :1021), so both are equal. This relies on the routing component.
- Corrupt beacon with a huge depth or node count: `IsPlausibleSyncBeacon`
  (network_service.cpp:3098-3105) and the clamp at :3272 stop it.
- A manager that is not the creator and so never grows its superframe: every path to the
  manager role goes through `CreateNetwork`, which sets `network_creator_`.
- `uint8_t` loop counter underflow in the subslot search (`n >= 1; --n`): the `if (n == 1)
  break` prevents it.
- Overflow in `FitsInSlot`: the sum is 64-bit (`fitsInSlot_iff`).
- `SetDiscoverySlots` writing past the table: bounded by the previous `slot_count_`
  (`discoverySlotCount_in_bounds`).

## 5. Limits of the model

- Float code is not modelled. In particular `static_cast<uint8_t>` of a NaN is undefined
  behaviour in C++. It needs `target_duty_cycle` to be NaN, which `setTargetDutyCycle` lets
  through (`std::clamp` returns a NaN argument unchanged) only if the application passes NaN.
- The closed form `slotAt` is proven equal to a loop-by-loop transcription of
  `FillSlotTableLocked`. The transcription itself was done by hand from the source.
- The join model covers a new node with no reservation and assumes the data-slot budget test
  passes. Reservations, re-joins and sponsor forwarding are not modelled. Defect 3.1 was
  confirmed by reading the C++ path, not by running the firmware or its tests. The GoogleTest
  sketches were not compiled.
- Exclusion theorems are about tables built from equal inputs. They say nothing about when each
  node rebuilds, about clock offsets, or about the radio.
- Subslot theorems take the time on air as an input. The values in the defect witnesses are
  arithmetic examples, not measured airtimes of specific LoRa settings.
- `kMaxSlots` is 256 but the beacon field holds 255. `RestoreSchedule` accepts 256 entries
  from a persisted snapshot. Not followed (persistence component).

## 6. Improvement ideas

Two ideas, both read directly off the closed form of the table. Theorems in
`LoRaMesher/Slots/Improve.lean`. Neither was simulated or measured.

### 6.1 Order the data band so that traffic toward the manager crosses several hops per superframe

What the model shows: `gain_data_band_order`. The data band is sorted by control index. Every
data slot of a lower index comes before every data slot of a higher index. A relay can forward
in the same superframe only a packet it received before its own slot, so only from a
neighbour with a lower index.

Why it matters: indices are handed out in join order, and a node can only join through nodes
that are already members. So a parent nearly always has a lower index than its children. Data
going away from the manager (index 0) flows with the slot order and can cross every hop in one
superframe. Data going toward the manager flows against it: each hop waits for the next
superframe.

Gain (formula, from the order alone): for a path of `h` hops toward the manager whose indices
decrease at every hop, the end-to-end delay is about `h - 1` superframes plus a fraction today.
With the data band laid out in decreasing index order it is under one superframe. For a
sensor-to-gateway deployment at depth 3 and a 30 s superframe that is roughly 60 s saved per
packet. The opposite direction pays the same price, so the gain is real only when one direction
dominates.

Change in the C++: in phase 3 of `FillSlotTableLocked` (slot_scheduler.cpp:299-313) compute
`control_index = (control_slots - 1) - k / default_data_slots` when a network-wide flag says
"uplink first". The flag has to be the same on all nodes (a configuration value like
`default_data_slots`, or one bit in the sync beacon). A stronger version gives each node one
slot in each direction when `default_data_slots >= 2`: first slot in increasing order, second
in decreasing order, so both directions cross in one superframe with half the capacity each.

Cost and risk: exclusion and listening are untouched (`tx_exclusion` and `data_tx_heard` only
need a common, injective map from slots to indices). A network with mixed settings would
collide, as with any layout parameter. Index order is only a proxy for depth: a node that
joined early but sits deep gets no benefit.

How the model led here: to prove exclusion I had to write the exact position of each node's
data slots, `sync + control + index * default_data_slots + j`. Seeing the position as a function
of the index alone made the monotonic order obvious, and the join rule (lowest free index)
ties that order to the tree. The theorem states the order. The delay figures follow from it by
counting superframes and are not proven in Lean.

### 6.2 The last sync beacon slot has no listener among the members

What the model shows: `gain_last_sync_slot_unheard`. Sync slot `h` is transmitted by nodes at
hop distance `h` and listened to by nodes at hop distance `h + 1` (`sync_layer`). The band has
`depth + 1` slots, so the last one is transmitted by the deepest nodes and no member at hop
distance `depth` or less listens to it.

Gain: one slot per superframe and one beacon transmission per deepest node per superframe.
With `sync = depth` slots the active band shrinks from `3 * (depth + 1) + ...` by one slot, and
the airtime of the leaf nodes drops by one beacon each superframe, which is most of what a
quiet leaf transmits.

Change in the C++: none that is safe as a plain removal. The slot is what lets a node beyond
the current depth find the network (a joining node, or a member in expanded listening after
missed beacons). A conservative version keeps the slot but lets a deepest node forward the
beacon only every `k`-th superframe, or only while the discovery slots showed activity
recently. That saves the leaf airtime and keeps the slot.

Cost and risk: joining at a new depth becomes slower by up to `k` superframes. If the depth
grows only through this slot, removing it would freeze the network depth, so removal is not
proposed.

How the model led here: the sync band properties were stated as "who transmits and who listens
in each layer". Writing the listening condition for the last layer gave `hop = depth + 1`, a
set that is empty by the definition of depth. The theorem records that fact. The value of the
slot for joiners comes from reading `SetJoiningSlots` and `ExpandSyncBeaconListening`, which
the model does not cover in detail.

## 7. Verification against the firmware

After this report was written, its findings were checked on the C++ of the repository
`LoRaMesher/LoRaMesher`. A finding counts as confirmed once a GoogleTest fails on the real code
for the reason the report gives. The text above is kept as it was written. This section says
what the check confirmed and where the model or the report was inaccurate.

| Finding | Result on the C++ | Issue | Pull request |
|---|---|---|---|
| 3.1, the manager admits one node more than the control band holds | confirmed, fixed | #174 | #176 |
| 3.2, the subslot count ignores the TX window | confirmed, fixed | #169 | #170 |
| 3.5, third item, a pending join is counted twice | confirmed, fixed | #175 | #176 |
| 3.3 (validation of the slot configuration), 3.4 and the other items of 3.5 | not checked yet | | |

Where the report was inaccurate:

- 3.2. The report gives the likelihood as narrow. That was wrong. The band is hit by the
  default configuration at SF7 with 125 kHz, where the fifth subslot of a sync beacon slot
  fails the fit check.
- 3.2. The first fix showed a condition that the model does not state. All senders of one slot
  must compute the same subslot layout. The pull request makes them share it.
- 3.5. The report calls the double count of a pending join harmless. That was wrong. A joiner
  that retries at the edge of capacity is rejected for minutes (FSM report, 3.5).
