# LoRaMesher 2.0 in Lean: superframe timing and synchronisation

Audited C++ commit: 6f8ef0a (upstream main). Lean files: `LoRaMesher/Timing/`.
Build: `lake build LoRaMesher`. No `sorry`, no `native_decide`, no new axiom
(`LoRaMesher/Timing/Audit.lean` checks every declaration at each build).

Summary: four bugs, two fragile assumptions and one documentation error.
Three of the four bugs come from one cause, plain unsigned comparison of two
readings of the 32-bit millisecond clock. They show after 49.7 days of uptime,
and one of them also right after boot. The fourth is a missing check on a
received field that leads to a division by zero. The time on air function, the
guard time logic and the data slot timing API are proven correct.

## 1. What was modelled

All arithmetic uses the C++ widths (`UInt8`, `UInt16`, `UInt32`, `UInt64`) with
the same wraparound and the same casts. The clock reading is an argument `now`.

| C++ | Lean | File |
|---|---|---|
| `utils::TimeReached` (`time_utils.hpp:19-21`) | `timeReached` | `Clock.lean` |
| `utils::WrapToPeriod` (`time_utils.hpp:30-42`) | `wrapToPeriod` | `Clock.lean` |
| `SuperframeService::GetSuperframeDuration`, `GetSuperframeEndTime` (`superframe_service.cpp:318-325`) | `sfDuration`, `sfEnd` | `Superframe.lean` |
| `GetCurrentSlot`, auto-advance branch (`:363-394`), same formula as `Superframe::GetCurrentSlot` (`superframe.cpp:44-53`) | `currentSlot` | `Superframe.lean` |
| `GetSlotStartTime`, `GetSlotEndTime` (`:632-638`) | `slotStart`, `slotEnd` | `Superframe.lean` |
| `GetTimeInSlot` (`:451-466`), `GetTimeRemainingInSlot` (`:435-449`), `GetTimeSinceSuperframeStart` (`:984-996`) | `timeInSlot`, `timeRemainingInSlot`, `timeSinceStart` | `Superframe.lean` |
| `IsUnhandledSlot` (`:327-340`), `HandleNewSuperframe` (`:184-227`), `UpdateSuperframeState` (`:640-675`) | `isUnhandled`, `handleNew`, `step` | `Superframe.lean` |
| `CalculateNextEventTimeout` (`:867-925`) | `nextEventTimeout` | `Superframe.lean` |
| `UpdateSuperframeConfig` (`:276-304`), `SynchronizeWith` (`:468-582`) | `updateConfig`, `synchronizeWith` | `Sync.lean` |
| Pre-send callback of the beacon (`sync_beacon_service.cpp:24-44`) | `delayField` | `Sync.lean` |
| `IsPlausibleSyncBeacon` (`network_service.cpp:3098-3105`) | `isPlausible` | `Sync.lean` |
| Beacon limiter in `ProcessSyncBeacon` (`network_service.cpp:3166-3172`) | `beaconTooSoon` | `Sync.lean` |
| `PerformTimingSynchronization` (`network_service.cpp:1543-1679`) | `estimatedStart`, `resync`, `performSync` | `Sync.lean` |
| `ShouldForwardSyncBeacon` (`sync_beacon_service.cpp:156-177`), `CreateForwardedBeacon` (`sync_beacon_header.cpp:76-87`) | `shouldForward`, `forwarded` | `Sync.lean` |
| `FitsInSlot` (`slot_tx_budget.hpp:34-39`), `CanFitInSlot` (`lora_mesh_protocol.cpp:1391-1422`) | `fitsInSlot`, `canFitInSlot` | `Guard.lean` |
| `CalculateMinSlotDuration` (`network_service.cpp:1762-1776`) | `minSlotDuration` | `Guard.lean` |
| `ComputeWaitUntilSlot` (`lora_mesh_protocol.cpp:2030-2053`) | `computeWaitUntilSlot` | `Guard.lean` |
| `airtime::ShouldEnableLdro`, `airtime::CalculateTimeOnAirMs` (`lora_airtime.hpp`) | `shouldEnableLdro`, `calculateTimeOnAirMs` over an exact software model of IEEE 754 binary32 (`F32`) | `Airtime.lean` |

Left out: the RTOS task and queue machinery of the update task, the
notification deduplication, `ResumeAt` (read, it already uses `TimeReached` and
wrapping subtraction), the non auto-advance branch of `GetCurrentSlot`, the
subslot scheduler, the sleep clock calibration, statistics, serialisation.

## 2. Properties proven

| Theorem | Statement | Hypotheses |
|---|---|---|
| `currentSlot_lt` | The slot index is below `total_slots` for every clock value | `total_slots ≠ 0` |
| `slot_arithmetic_no_wrap` | The slot contains `now`, time in slot is below one slot, time to next slot is positive and at most one slot, the two add up to the slot duration | `start ≤ now` as plain numbers, `now` inside the superframe, superframe end below 2^32 |
| `nextEventTimeout_range` | The update task waits between 1 ms and 5 s | none |
| `timeReached_shift`, `timeReached_across_wrap` | `TimeReached` is unchanged when both readings are shifted across the wrap | none |
| `wrapToPeriod_bound`, `wrapToPeriod_congr`, `wrapToPeriod_tests` | The wrapped offset is within half a period and differs by whole periods. The unit test values hold | period > 0 |
| `sync_estimate_error` | The receiver's estimate of the sender's superframe start is `S + lat - 1`, with `lat` the delay between frame end and timestamp. True for all 32-bit values | the sender did not wrap between its superframe start and the transmission |
| `sync_error_accumulates` | At hop 2 the estimate is `S + lat1 + lat2 - 2`. Each hop adds its latency minus 1 ms | same |
| `synchronizeWith_applies` | The start becomes the estimate | slot index valid, the fallback test not taken |
| `synchronizeWith_idempotent` | Applying the same beacon twice equals applying it once | none |
| `skip_only_when_offset_small` | A resync is skipped only when the configuration is unchanged and the offset is below guard/2 | none |
| `forwarded_hop_no_wrap` | The uint8 `hop_count + 1` of a forwarded beacon cannot wrap and is at most 16 | the beacon passed `IsPlausibleSyncBeacon` and `ShouldForwardSyncBeacon` |
| `fitsInSlot_iff`, `guarded_tx_inside_slot` | A guarded transmission starts at least `guard` after the slot start and its frame ends at least 20 ms before the slot end, or the code does not send | the wait lasts exactly `guard`, the frame lasts what the driver reports |
| `minSlotDuration_bounds`, `auto_slot_fits_within_30ms` | The automatic slot is a multiple of 50 ms, at least `ToA + guard + 50`. Every frame up to the largest fits when attempted within 30 ms of the slot start | no 32-bit overflow of `ToA + guard + 99` |
| `computeWait_pos` | The data slot API never answers 0 for a slot that has started or is too close | application guard below the superframe duration, superframe below 2^31 ms |
| `computeWait_le_superframe` | The answer is at most one superframe | the slot start is not more than one superframe ahead of the clock |
| `computeWait_wrap_test` | The unit test value across the wrap holds | none |
| `airtime_matches_exact` | For SF 7..12, BW 125/250/500 kHz, CR 4/5..4/8, payload 0..255, LDRO by the firmware's own rule, `CalculateTimeOnAirMs` equals the exact Semtech time on air (`LoRaSpec.toaUs`) rounded to the nearest millisecond. 18 432 cases checked by the Lean kernel | preamble 8, CRC on, explicit header. Each float operation is evaluated in binary32 on its own |
| `airtime_within_half_ms` | The result is within 0.5 ms of the exact value | same |
| `ldro_rule_matches` | `ShouldEnableLdro` equals the datasheet rule for the 18 SF and BW pairs | none |
| `rx_window_covers_tx`, `no_tx_overlap`, `rx_and_overlap_bounds_tight` | A listener receives the whole frame when the sender is at most `guard` early and at most 20 ms late. Frames of consecutive slots do not overlap when the offset is at most `guard + 20` ms. Both bounds are tight | the fit check passed |
| `maxPpmNoOverlap_sound`, `drift_limits_default`, `drift_limit_tight` | See the drift paragraph below | |

Drift. The specification gives no crystal drift figure. The only statement is a
code comment, "normal crystal drift (~0.3 ms/superframe)". With the defaults
(guard 50 ms, resync skipped while the offset is below 25 ms, so up to 24 ms of
standing offset per node) the model gives, per node:

| Time since the last beacon | No overlap of consecutive frames | Listener hears the frame start |
|---|---|---|
| 8 s (one typical superframe) | 1375 ppm | 125 ppm |
| 40 s (5 missed beacons at 8 s, or one 40 s superframe) | 275 ppm | 25 ppm |
| 200 s (5 missed beacons at 40 s) | 55 ppm | 5 ppm |

A 10 to 20 ppm crystal is inside the collision bound in every case. The
"hears the frame start" bound is tight for long superframes because the standing
offsets already use 48 of the 50 ms of guard (see fragile assumption F2).

## 3. Defects, most severe first

### D1. After the clock wrap a node can ignore every sync beacon (bug)

- Location: `network_service.cpp:3166-3172`, `ProcessSyncBeacon`:
  `current_time < last_sync_beacon_received_ + GetSuperframeDuration() / 2 && last_sync_beacon_received_ != 0`.
- Trigger: superframe D = 20 s. The last beacon before the wrap is accepted at
  tick 2^32 - 15000. `last + D/2` = 2^32 - 5000 does not overflow. The next
  beacon arrives at tick 5000 (after the wrap). 5000 < 2^32 - 5000, so it is
  "too soon" and ignored. `last` is not updated, so every later beacon is
  ignored too, until the clock reaches 2^32 - 5000 again, 49.7 days later.
  The bad window is `[2^32 - D, 2^32 - D/2)`. Beacons come once per superframe,
  so the last one before the wrap falls in it half of the time.
- Consequence: the node counts missed beacons (`network_service.cpp:3536-3561`,
  the wrap-safe `ReceivedSyncBeaconWithin` sees none), enters FAULT_RECOVERY
  after 5 superframes and then NM_ELECTION with an NM_CLAIM, while the manager
  is alive. The limiter runs before the state handling, so the node cannot
  rejoin either. `last_sync_beacon_received_` is only cleared by
  `ResetNetworkState` (protocol stop). What the election then does to the rest
  of the network was not traced here.
- Likelihood: needs 49.7 days of uptime (deep sleep time counts, the tick is
  continued across it). Then about 1 node in 2, each at its own wrap.
- Lean: `defect_beacon_limiter_after_wrap`, `defect_beacons_ignored_after_wrap`,
  `fixed_beacon_limiter`, `fixed_beacon_limiter_shift`,
  `fixed_beacons_accepted_after_wrap` in `LoRaMesher/Timing/SyncDefects.lean`.
- Fix: `last_sync_beacon_received_ != 0 && current_time - last_sync_beacon_received_ < GetSuperframeDuration() / 2`.
- GoogleTest sketch: in a network service test, call
  `GetRTOS().ContinueTickCountFrom(UINT32_MAX - 15000)`, process a valid beacon,
  advance the mock clock by one superframe (20 s, across the wrap), process a
  second valid beacon with a different propagation delay and expect the
  superframe start to follow it (today it does not move and
  `no_received_sync_beacon_count_` keeps growing).

### D2. The superframe freezes or skips slots at the clock wrap (bug)

- Location: `superframe_service.cpp:371` and `:396` (`GetCurrentSlot`:
  `current_time < superframe_start_time_`), `:338` (`IsUnhandledSlot`:
  `getTickCount() >= GetSuperframeEndTime()`), `:200` (`HandleNewSuperframe`),
  `:461`, `:444`, `:905`, `:991`. Same pattern in `superframe.cpp:45` and `:68`.
- Trigger 1, freeze: 20 slots of 1 s, superframe start at tick 2^32 - 500, slot
  0 handled (`last_slot_` = 0). After the wrap the clock is below the start, so
  `GetCurrentSlot` answers 0. `IsUnhandledSlot(0)` sees `current == last` and
  answers false. Nothing changes this until the clock passes the start again,
  49.7 days later. Happens when the wrap falls in slot 0, probability
  1/total_slots.
- Trigger 2, skipped slots: start at 2^32 - 5500, slot 5 handled. After the
  wrap the slot reads 0, which is below 5, and the superframe end (wrapped to
  14500) is not reached, so slots 6 to 19 never start. At 14500 the next
  superframe starts and the node recovers. Happens at every wrap that does not
  hit slot 0.
- Trigger 3, wrong beacon delay: `GetTimeSinceSuperframeStart` answers 0 after
  the wrap, so a beacon sent then carries a delay of 1 ms where the truth is,
  for example, 151 ms, and every receiver moves its superframe by 150 ms. For
  the manager the wrap must fall in the 50 ms guard before its beacon.
- Consequence: trigger 1 on the network manager: it never reaches slot 0 again
  and stops sending beacons. The network loses its manager and the frozen node
  stays in NETWORK_MANAGER state, polling every millisecond, until reboot.
  Trigger 1 on another node: frozen until a beacon forces a resync (which D1
  blocks half of the time). Trigger 2: one superframe of lost slots, no data,
  no routing update, no beacon forwarding from that node.
- Likelihood: needs 49.7 days of uptime. Trigger 2 then always, trigger 1 about
  5 % per node with 20 slots.
- Lean: `defect_slot_stuck_after_wrap`, `defect_slots_skipped_after_wrap`,
  `wrapStuck_reachable`, `defect_wrap_in_slot0_freezes_superframe`,
  `defect_wrap_in_slot0_freezes_manager`,
  `defect_wrap_mid_superframe_skips_slots`, `defect_wrap_time_remaining_zero`
  and the fixed side `fixed_slot_arithmetic_any_wrap` (main theorem),
  `fixed_step_shift`, `fixed_currentSlot_shift`, `fixed_wrap_in_slot0`,
  `fixed_wrap_mid_superframe` in `LoRaMesher/Timing/SuperframeWrap.lean`.
  `defect_sender_delay_after_wrap`, `fixed_sender_delay_after_wrap` in
  `LoRaMesher/Timing/SyncDefects.lean`.
- Fix: use the helper the code base already has. `current_time < start` becomes
  `!utils::TimeReached(current_time, start)` and `now >= end` becomes
  `utils::TimeReached(now, end)` at each listed line. The existing test
  `GetCurrentSlotBeforeStartTimeReturnsZero` (start in the near future gives
  slot 0) still passes.
- GoogleTest sketch: `ContinueTickCountFrom(UINT32_MAX - 500)`,
  `StartSuperframe()` with 20 slots of 1 s, advance the clock 1100 ms and
  expect `GetCurrentSlot() == 1` (today 0). Advance to 20 s and expect the
  superframe callback `(0, true)` to have fired once more (today never).

### D3. A sync beacon with slot duration 0 makes the receiver divide by zero (bug)

- Location: `network_service.cpp:1638-1641`
  (`nm_superframe_elapsed / slot_duration`). The field is not validated at
  reception: `SyncBeaconMessage::CreateFromBaseMessage`
  (`sync_beacon_message.cpp:89-121`) accepts any value and
  `IsPlausibleSyncBeacon` (`network_service.cpp:3098-3105`) checks only the
  depth and the slot count. The sender side does check
  (`CreateOriginal`, `sync_beacon_message.cpp:28-31`).
- Trigger: a SYNC_BEACON frame with `slot_duration_ms = 0`, `total_slots = 20`,
  `max_hops = 3`. It passes the plausibility check. `config_unchanged` is false
  because 0 differs from the receiver's slot duration, so the skip path is not
  taken. `UpdateSuperframeConfig(20, 0)` keeps the old duration, then line
  1640 divides by 0.
- Consequence: undefined behaviour. On Xtensa ESP32 chips an integer division
  by zero raises the IntegerDivideByZero exception and the node reboots. Every
  node in range that processes the beacon is hit: DISCOVERY, JOINING,
  FAULT_RECOVERY and NM_ELECTION accept any network id, NORMAL_OPERATION
  accepts its own network id or id 0. Only a node in NETWORK_MANAGER state
  returns before. The beacon must also pass the limiter, so it must arrive at
  least half a superframe after the last accepted one.
- Likelihood: needs a malformed or hostile frame. Sync beacons are not
  authenticated, so one frame repeated every superframe keeps every listener in
  a reboot loop.
- Lean: `defect_zero_slot_duration_divides_by_zero` (for every receiver state),
  `fixed_zero_slot_duration`, `fixed_zero_slot_duration_rejected` in
  `LoRaMesher/Timing/SyncDefects.lean`.
- Fix: reject `slot_duration_ms == 0` in `IsPlausibleSyncBeacon` (or in
  `CreateFromBaseMessage`, as `CreateOriginal` does).
- GoogleTest sketch: build a `SyncBeaconHeader` with slot duration 0 through
  the 10-argument constructor, serialise it, feed it to `ProcessSyncBeacon` of
  a node in DISCOVERY and expect a success result with the superframe
  unchanged (today the test process dies with SIGFPE).

### D4. A superframe start that lies before tick 0 is replaced by "now" (bug)

- Location: `superframe_service.cpp:523-543`, `SynchronizeWith`:
  `external_slot_start_time > current_time + superframe_duration` on unsigned
  values. The estimate comes from `network_service.cpp:1561-1565`.
- Trigger: a node receives its first beacon 900 ms after boot. The beacon was
  forwarded by a hop 2 node in slot 2 of a 20 x 500 ms superframe, so it carries
  a delay of 1061 ms, and its time on air is 57 ms. The estimate is
  900 - 1061 - 57 = -218, stored as 2^32 - 218. The test reads it as far in the
  future and sets the start to the current tick, 905.
- Consequence: the node's schedule is 1123 ms (more than two slots) behind the
  network for one superframe. It transmits its join request and listens in the
  wrong slots. The next beacon corrects it. The same branch is taken by any
  resync whose estimate lies before the clock wrap while "now" lies after it
  (119 ms error in the example, more than twice the guard).
- Likelihood: normal operation, low. Needs a beacon whose reception ends less
  than `delay + ToA` after boot. For a beacon from hop h that is about h slots,
  so a few percent of the joins behind a relay, more with long slots (SF11,
  SF12). Self-heals after one superframe.
- Lean: `defect_sync_start_before_boot`, `defect_sync_start_before_wrap`,
  `fixed_sync_applies`, `fixed_sync_start_before_boot`,
  `original_slot_on_start_before_boot` in `LoRaMesher/Timing/SyncDefects.lean`.
- Fix: test the signed distance,
  `!utils::TimeReached(current_time + superframe_duration, external_slot_start_time)`,
  and drop the "underflow" branch at `:503-521` (it compares a duration with an
  absolute tick and never changes the result). This fix needs the D2 fix too:
  with the start before tick 0 the current `GetCurrentSlot` answers 0.
- GoogleTest sketch: mock clock at 905, `SynchronizeWith(uint32_t(900 - 1061 - 57), 2)`
  with 20 slots of 500 ms, expect `GetSlotStartTime(0) == uint32_t(-218)` and
  `GetCurrentSlot() == 2` (today the start is 905 and the slot is 0).

### F1. The slot is sized for 30 ms of start latency, the code budgets 100 ms (fragile assumption)

- Location: `network_service.cpp:1768-1771` (`kProcessingMarginMs = 50`) against
  `slot_tx_budget.hpp:16-21` (`kRxProcessingMarginMs = 20`,
  `kTxStartLatencyBudgetMs = 100`).
- Trigger: largest frame 100 ms, guard 50 ms, slot = 200 ms. A largest frame
  attempted 31 ms into the slot gives 31 + 50 + 100 + 20 = 201 > 200 and is not
  sent. At the firmware's own latency budget of 100 ms it never fits, for any
  radio setting.
- Consequence: a data packet near `max_packet_size` is put back in the queue
  each time the node reaches its TX slot more than 30 to 79 ms late (the range
  comes from the rounding to 50 ms). The routing table slices were already
  shrunk for this reason (`ComputeBroadcastSliceCapacity`), data packets were
  not.
- Likelihood: normal operation, depends on the real slot start latency of the
  board. Only frames close to the maximum size.
- Lean: `fragile_slot_margin_below_latency_budget`,
  `fragile_largest_frame_never_fits_at_budget`, `auto_slot_fits_within_30ms`,
  `fixed_slot_margin_covers_budget` in `LoRaMesher/Timing/Guard.lean`.
- Fix: size the slot with the two constants,
  `max_toa + guard + kTxStartLatencyBudgetMs + kRxProcessingMarginMs`.
- GoogleTest sketch: with a mock time on air of 100 ms for 255 bytes, start a
  manager, move the clock 40 ms into a TX slot and expect `CanFitInSlot(255, 50)`
  to be true.

### F2. The resync threshold (guard/2) is larger than the margin after a frame (fragile assumption)

- Location: `network_service.cpp:1606-1622` (skip when the offset is below
  `guard_time_ms / 2`, 25 ms by default) against `kRxProcessingMarginMs = 20`.
- Trigger: node A is 24 ms late and node B 24 ms early with respect to the
  manager. Neither resyncs. A sends a largest frame that passes its own check
  (100 ms frame, 200 ms slot, 30 ms into the slot). The frame ends 28 ms after
  B's slot has ended. No crystal drift is needed.
- Consequence: the tail of a full-size frame falls into the listener's next
  slot. If that slot is SLEEP or TX for the listener the frame is lost. Frames
  shorter than the maximum by 30 ms or more are not affected.
- Likelihood: normal operation, low. Needs standing offsets of opposite sign
  and a frame close to the maximum size.
- Lean: `fragile_skip_threshold_exceeds_rx_margin`, `rx_window_covers_tx`,
  `rx_and_overlap_bounds_tight` in `LoRaMesher/Timing/Drift.lean`.
- Fix: skip the resync only below `kRxProcessingMarginMs / 2` (10 ms), or apply
  the measured offset without the stop and start cycle.

### S1. The air time table of PROTOCOL_SPEC 9.3 is too low by about a factor 2 (spec mismatch)

- The table says, for BW 125 kHz, CR 4/5, preamble 8: 20 bytes take 25 ms at
  SF7 and 658 ms at SF12, 255 bytes take 185 ms at SF7 and 4.9 s at SF12.
  `CalculateTimeOnAirMs`, which matches the exact Semtech formula, gives 57 ms,
  1319 ms, 400 ms and 9019 ms. The "50 bytes" row of the table is close to the
  real 20 byte values (103, 185, 371, 741 ms at SF8 to SF11).
- Consequence: documentation only. Someone who sizes duty cycle or slots from
  the table is wrong by a factor 2.
- Lean: `spec_9_3_table_mismatch`, `airtime_matches_exact` in
  `LoRaMesher/Timing/Airtime.lean`.

Smaller mismatches between PROTOCOL_SPEC and the code, not modelled further:
5.7.3 and 5.7.4 describe a delay field that accumulates guard and time on air
per hop, the code writes the time since the sender's superframe start plus 1 ms.
5.3.2 describes hard and soft clock adjustment with `syncTolerance`, the code
has one threshold, guard/2. 9.1 gives a slot duration of 500 to 5000 ms, the
automatic value goes from 150 ms to more than 9 s. 5.7.5 gives a maximum guard
of 100 ms, the configuration accepts 500. 5.10.4 points to section 5.6 for the
guard, it is 5.7.

## 4. Candidates refuted

- `lora_airtime.hpp` underestimates the air time: no. It equals the exact value
  rounded to the nearest millisecond in all 18 432 cases, so it can be low by
  less than 0.5 ms (`airtime_underestimate_example`), far inside the 20 ms
  margin. It is also only used for a warning
  (`RadioLibRadio::CheckTimeOnAirConsistency`). The slot logic uses the driver
  value, `raw_us / 1000`, low by less than 1 ms.
- `ComputeWaitUntilSlot` breaks at the wrap: no, proven for all values.
- `total_slots * slot_duration` overflows 32 bits: not with beacon fields
  (uint8 times uint16) nor with the automatic slot duration.
  `SyncBeaconHeader::GetSuperframeDuration` does truncate the product to
  uint16, but its only caller logs the value (`network_service.cpp:1577-1583`).
- `hop_count + 1` wraps in a forwarded beacon: no (`forwarded_hop_no_wrap`).
- `propagation_delay + processing_delay` overflows in `CreateForwardedBeacon`:
  possible only with a garbage delay, and the pre-send callback overwrites the
  field before transmission.
- `GetTimeRemainingInSlot` answers 0 in the slot whose end wraps: true
  (`defect_wrap_time_remaining_zero`) but the function has no caller outside
  the service.
- A beacon with more hops is preferred over a better one: the code has no hop
  comparison. The limiter takes the first beacon of each superframe, and with
  hop-layered sync slots the first one heard is the one with the fewest hops.
  Every hop reports the time since its own superframe start, so a later hop is
  less accurate only by the accumulated latency (`sync_error_accumulates`).
- `WrapToPeriod` leaves its documented interval: only for an odd period, by one
  (`wrapToPeriod_odd_note`). Superframe durations are multiples of 50 ms.
- The subslot fallback sends with no guard at all (`TrySendSubslottedMessage`,
  `pre_tx_delay = 0`): documented in PROTOCOL_SPEC 5.7.7, needs a frame that
  barely fits the slot. Not counted.
- `ComputeWaitUntilSlot` can exceed one superframe or answer 0: only when the
  slot start is more than one superframe ahead, or the application guard is
  longer than the superframe (`note_wait_exceeds_superframe_when_start_far_ahead`,
  `note_wait_zero_when_guard_exceeds_superframe`). No honest caller does this.

## 5. Limits of the model

- One call of a C++ function is one clock reading. The firmware reads the
  clock several times inside a function and other tasks run in between. Races
  between the update task, the protocol task and the radio task are not
  modelled.
- The update step is modelled, the FreeRTOS queue wait around it is not. The
  freeze of D2 was traced by hand through `CalculateNextEventTimeout` (it
  answers 1 ms and the loop calls `UpdateSuperframeState` again).
- Division by zero is modelled as a `crash` result. What the hardware does is
  taken from the Xtensa behaviour (exception). On RISC-V chips the division
  returns all ones and the node only loses that beacon.
- The float model assumes IEEE 754 binary32 with each operation rounded on its
  own. A compiler that fuses the multiply and the add could change a result by
  one unit in the last place. The margin to the rounding boundary is at least
  0.004 ms, so a different result is unlikely, but it is not proven.
- The time on air check covers preamble 8, CRC on, explicit header, the three
  standard bandwidths. Other bandwidths (62.5 kHz and below) are not covered.
- Guard and drift theorems take the time on air and the delays as exact. Radio
  start-up time, SPI time and the RTOS tick are not modelled.
- The drift table assumes both neighbours are corrected against the same
  reference. Across several hops the standing offsets add up per hop.
- What the rest of the network does after D1 or D2 (election, claims) belongs
  to the state machine component and was not traced.
- A stall of the update task of exactly one superframe leaves the start one
  superframe behind (slot 0 equals the last handled slot 0). This was seen in
  the model but not pursued, no caller was found that stalls that long.

## 6. Improvement ideas

### I1. Compensate the reception latency: lower sync error per hop

- Change: `RECEPTION_PROCESSING_DELAY_MS` (`network_service.cpp:1556-1558`) is
  0 while its comment estimates 40 to 50 ms. Measure the real delay between the
  end of the frame and the timestamp on each radio and set the constant to that
  value minus 1.
- Gain: the sync error per hop goes from `lat - 1` ms to `lat - 1 - comp`, and
  to 0 with `comp = lat - 1`. At hop h the error today is the sum of the h
  latencies minus h. Theorems `sync_estimate_error`, `sync_error_accumulates`,
  `gain_latency_compensation`, `gain_latency_compensation_exact`
  (`Improvements.lean`).
- Cost and risk: a constant that is too large makes nodes early. Early is the
  safer side up to the guard (50 ms), late is safe only up to 20 ms.
- How the model led here: the sync estimate was written as a formula over the
  sender's start, the transmit time and the reception latency. Lean reduced it
  to "sender start plus latency minus one" for every 32-bit value. That shows
  the only error term left is the latency, and that it adds up hop by hop. The
  code already has a constant for it, set to zero.

### I2. A lower resync threshold allows a shorter guard

- Change: resync when the offset reaches 10 ms (today guard/2 = 25 ms) and
  apply the correction without stopping the superframe. Then lower the default
  guard from 50 to 20 ms.
- Gain: 30 ms less in every transmit slot for the same drift tolerance
  (`gain_guard_from_resync_threshold`: 2 ms of the guard are left for drift in
  both settings, 125 ppm over an 8 s superframe). It also removes F2.
- Cost and risk: more corrections. Today a correction stops and restarts the
  superframe and cuts the running slot, so the correction must first become a
  plain update of the start time. The guard also covers the receiver's radio
  start-up, which the model does not include, so 20 ms must be checked on
  hardware.
- How the model led here: the reception condition was written as two
  inequalities, sender at most `guard` early and at most 20 ms late. The
  offset between two nodes is twice the standing offset plus drift. With the
  threshold at guard/2 the standing offsets alone use 48 of the 50 ms. The
  guard is therefore spent on the threshold, not on drift, and both can shrink
  together.

### I3. Round the automatic slot to 10 ms

- Change: `kRoundMs = 10` in `CalculateMinSlotDuration`.
- Gain: up to 40 ms per slot (`gain_slot_rounding`, example 250 ms to 210 ms in
  `gain_slot_rounding_example`). With 20 slots that is up to 0.8 s per
  superframe, so lower end to end delay.
- Cost and risk: none found in the model. The beacon carries the duration in
  whole milliseconds. Combine with F1, which asks for more margin, so the net
  slot length may not go down.
- How the model led here: the bounds proven for the slot duration show it lies
  between `ToA + guard + 50` and that plus 49. The 49 is pure rounding.

### I4. First synchronisation right after boot

- Change: the D4 fix.
- Gain: a node that hears a relayed beacon in its first seconds is on the right
  slot at once (`fixed_sync_start_before_boot`). Today it loses one superframe.
- Cost and risk: needs the D2 fix as well.
- How the model led here: the concrete case of D4 was computed with the fixed
  functions and gave slot 2 at 123 ms, the true position.

## 7. Verification against the firmware

After this report was written, its findings were checked on the C++ of the repository
`LoRaMesher/LoRaMesher`. A finding counts as confirmed once a GoogleTest fails on the real code
for the reason the report gives. The text above is kept as it was written. This section says
what the check confirmed and where the model or the report was inaccurate.

| Finding | Result on the C++ | Issue | Pull request |
|---|---|---|---|
| D1, D2 and D4, the tick counter wrap breaks the schedule and the synchronisation | confirmed, fixed | #177 | #178 |
| D3, a sync beacon with slot duration 0 divides by zero | confirmed, fixed | #162 | #164 |
| F1, F2, S1 (the air time table of the specification) and the ideas of section 6 | not checked yet | | |

Where the report was inaccurate:

- Tick counter wrap. The model missed one comparison site. It also missed the join timeout,
  which compared the tick with its deadline in the same unsafe way. A join started shortly
  before the wrap timed out at once. Both are part of the fix.
- Tick counter wrap. One numeric sketch of the wrap cases (called W3 during the check) reaches
  the bad branch only under an extra condition that the sketch does not state.
- D3. The sentence about which receiver states accept the beacon is slightly too strong where
  it says that network id 0 passes. It does not pass in every state.
