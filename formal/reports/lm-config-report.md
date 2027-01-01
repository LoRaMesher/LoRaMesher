# LoRaMesher 2.0: which configuration to choose

Question: given what an application needs (bytes, period, nodes, hops, tolerated delay,
battery or mains), which settings should it use, and what does it get?

Short answer. Four knobs do almost all the work: spreading factor, bandwidth,
`max_packet_size` and `default_data_slots`. Two more move the superframe length directly:
`target_duty_cycle` and `min_superframe_slots`. Sleep and delay pull in opposite directions
and the model proves that this cannot be escaped with the present slot order. Three settings
have no effect at all (`hello_interval`, `route_timeout`, `joining_timeout`).

Everything here is computed on a Lean model of the code. Nothing was measured on hardware.

- Model: [LoRaMesher/Config/](../LoRaMesher/Config).
- C++ read, never changed: pull request 161 `feat/slot-config` at c60c4b1. The differences
  to `main` (6f8ef0a) are listed in section 9. File paths in this report are paths of that
  branch.

How to read the marks. **T**: theorem for every value of the inputs. **K**: value evaluated by
the Lean kernel and stated as a theorem (`decide +kernel`). **E**: estimate or arithmetic done
by hand from K values. **R**: read in the C++ and left out of the model.

## 1. Decision table

Figures are for SF7 at 125 kHz with 10 nodes at depth 3 unless said otherwise. All K.

| If you want | Set | You get | You pay |
|---|---|---|---|
| More sleep on battery nodes | `min_superframe_slots` up to 512 through `setSlotConfig`, `setMaxPacketSize` as small as the payload allows, `setDefaultDataSlots(1)` | Idle leaf asleep 92.5 % of the time (defaults: 87.7 %). RX 7.2 % (defaults: 12.0 %) | Delay grows with the superframe. Fewer packets per day |
| Less delay | SF7, `setBandwidth(500)`, `setMaxPacketSize(64)`, `setDefaultDataSlots(1)`, `setMinSleepFraction(0)`, `min_superframe_slots = 1` | 5 nodes, 2 hops: superframe 7.05 s. Command from the manager arrives in 0.3 to 7.2 s | Leaf awake 32 % of the time. 6 dB less link budget (proxy) |
| Delay of a few seconds | The same and `setTargetDutyCycle(0.1)` | Superframe 3.15 s. Command arrives in 0.3 to 3.3 s | Planned duty 2.2 %. Legal only where 10 % is allowed (869.40 to 869.65 MHz in Europe) |
| More bytes per day | `setBandwidth(250)` or `(500)`, `setDefaultDataSlots(4)`, default `max_packet_size` | 925 kB (250 kHz) or 1.85 MB (500 kHz) per node per day at 1 %. Defaults: 405 kB | 3 dB or 6 dB less link budget (proxy). With 4 slots at most 25 nodes own data slots |
| More range | `setSpreadingFactor` one step up | About 2.5 dB more link budget per step (proxy) | A longer superframe: 99 s, 176 s, 200 s, 263 s, 560 s, 1053 s from SF7 to SF12 at the defaults. SF10 to SF12: 41 bytes per packet |
| More nodes | Keep `default_data_slots * nodes <= max_data_slots`. Raise `setMaxDataSlots` (up to 255) or lower the data slots | Every node owns its data slots | Each node adds one control slot that every other node listens to |
| Faster detection of a dead neighbour | `setConsecutiveMissedForInactivation(4)` | 4 superframes where the default needs 10 | More false alarms on a lossy link (not modelled) |
| A long idle period | Nothing. A lower `target_duty_cycle` stops helping at 512 slots | At most 512 slots of the slot length | Shorten the slot with a smaller `max_packet_size` to gain more |

Three rules of thumb, all proven or evaluated below.

1. A node listens in a fixed number of slots per superframe. That number depends on the
   network (nodes, neighbours, depth, data slots), never on the superframe length (T,
   `listen_independent_of_superframe`). So a longer superframe is the only way to a higher
   sleep fraction, and it costs delay one for one (T, `tradeoff_delay_sleep`).
2. At a 1 % target the duty term sets the superframe in 1664 of 1728 grid plans (K,
   `which_term_decides`). The superframe is then about 100 times the time on air the manager
   plans for itself. Everything that shortens that airtime shortens the superframe.
3. More data slots give more bytes per day but with strongly diminishing returns. No number
   of slots takes a node above `payload / ToA(packet) * duty` (T,
   `tradeoff_throughput_duty`). At SF7 and 125 kHz that is about 529 kB per day at 1 % (E).
   Two slots reach 405 kB, four reach 458 kB (K).

## 2. The knobs

Setters are methods of `LoRaMeshProtocolConfig`
(`src/types/configurations/protocol_configuration.hpp`)
or of `RadioConfig`
(`src/types/configurations/radio_configuration.cpp`).
The layout fields live in `SlotConfig`
(`src/types/configurations/slot_config.hpp`).
All nodes of a network must use the same radio settings, the same `max_packet_size` and the
same `SlotConfig`.

### 2.1 Radio

| Knob | Setter | Default | Range accepted | What it changes |
|---|---|---|---|---|
| Spreading factor | `RadioConfig::setSpreadingFactor` | 7 | 6 to 12 | Time on air (about double per step), packet cap, range |
| Bandwidth | `RadioConfig::setBandwidth` (kHz) | 125 | any positive value | Time on air (half per doubling), packet cap (double per doubling up to 255), range |
| Coding rate | `RadioConfig::setCodingRate` | 5 (4/5) | 5 to 8 | Time on air: 4/8 costs 57 % more than 4/5 at SF7 (E from the model's airtime). Robustness not modelled |
| Preamble | `RadioConfig::setPreambleLength` | 8 | not validated | Time on air. The model fixes 8 |
| TX power | `RadioConfig::setPower` | 17 dBm | up to 20 | Range and current only. No effect on timing. Note |
| Frequency | `RadioConfig::setFrequency` | 869.9 MHz | 137 to 1020 | Which duty limit applies. Note |

Packet cap per spreading factor and bandwidth, bytes (K, `cap_table`, from
`GetMaxPacketSizeForSf`, radio_configuration.cpp:125-159):

| | 125 kHz | 250 kHz | 500 kHz |
|---|---|---|---|
| SF7, SF8 | 242 | 255 | 255 |
| SF9 | 115 | 230 | 255 |
| SF10, SF11, SF12 | 51 | 102 | 204 |

Slot duration with the default packet cap and the 50 ms guard, ms (evaluated by `slotTable`,
the 125 kHz column is K through `slot_matches_numbers`):

| | 125 kHz | 250 kHz | 500 kHz |
|---|---|---|---|
| SF7 | 500 | 300 | 200 |
| SF8 | 800 | 500 | 300 |
| SF9 | 750 | 700 | 450 |
| SF10 | 750 | 650 | 600 |
| SF11 | 1450 | 1050 | 1000 |
| SF12 | 2600 | 2200 | 1700 |

### 2.2 Packet and layout

| Knob | Setter | Default | Range accepted | What it changes |
|---|---|---|---|---|
| `max_packet_size` | `setMaxPacketSize` | 255, then cut to the cap | 0 to 255, no check | Slot duration, payload per packet (minus 10 bytes, 15 for reliable), routing entries per control frame |
| `default_data_slots` | `setDefaultDataSlots` | 2 | 0 to 255, no check | Packets a node may send per superframe. Planned airtime, so superframe length. Listening slots of its neighbours |
| `max_data_slots` | `setMaxDataSlots` | 100 | 0 to 255, no check | Cut of the data band. Nodes above `max / per node` own nothing |
| `max_network_nodes` | `setMaxNetworkNodes` | 50 | 0 to 255, no check | Ceiling of the control band |
| `target_duty_cycle` | `setTargetDutyCycle` | 0.01 | 0.001 to 1 (clamped) | Superframe length: planned airtime divided by this |
| `min_sleep_fraction` | `setMinSleepFraction` | 0.30 | 0 to 0.9 (clamped) | Floor of the superframe: active slots divided by `1 - fraction` |
| `churn_margin_slots` | `setChurnMarginSlots` | 2 | 0 to 32 (clamped) | Floor of the superframe: active slots plus this. No effect at the default sleep floor (T) |
| `discovery_slots_per_hop` | only `setSlotConfig` | 2 | 0 to 255, no check | Discovery slots, each one a listening slot for every node |
| `min_superframe_slots` | only `setSlotConfig` | 16 | 1 to the maximum (clamped) | Floor of the superframe. The direct knob for sleep |
| `max_superframe_slots` | only `setSlotConfig` | 512 | 1 to 512 (clamped) | Ceiling of the superframe |
| Guard time | `setGuardTime` | 50 ms | 10 to 500 | Added to every slot |
| Wake-up guard | `setWakeUpGuardTime` | 20 ms | up to 500 | MCU wake-up lead. No radio effect (R) |
| `max_hops` | `setMaxHops` | 5 | 1 to 16 | Route length limit and TTL. Does not size the superframe (R) |
| Missed frames for inactivation | `setConsecutiveMissedForInactivation` | 10 | 4 to 30 (clamped) | Superframes until a silent neighbour is dropped |
| Role | `setNodeRole` | AUTO | 3 values | Who creates the network. The header warns against AUTO |
| Deep sleep | `setDeepSleepPolicy` | off | validated | MCU deep sleep in runs of SLEEP slots. Studied by the sleep agent |
| Reliable delivery | per call: `ReliableOptions{timeout_ms, max_retries}` | 3 retries | none | Each ACK uses a data slot of the receiver and of each relay. Payload 5 bytes smaller (R) |
| `hello_interval` | `setHelloInterval` | 60 s | 5 s to 1 h | Nothing. See section 8 |
| `route_timeout` | `setRouteTimeout` | 180 s | above hello | Nothing. See section 8 |
| `joining_timeout` | `setJoiningTimeout` | 30 s | none | Nothing. See section 8 |

`setSlotConfig` replaces the whole struct. To change one field: take
`SlotConfig s = protocol.getSlotConfig()`, change the field, call `protocol.setSlotConfig(s)`.

## 3. The cost model

Files: [Radio.lean](../LoRaMesher/Config/Radio.lean),
[Plan.lean](../LoRaMesher/Config/Plan.lean),
[Cost.lean](../LoRaMesher/Config/Cost.lean),
[Theorems.lean](../LoRaMesher/Config/Theorems.lean).

### 3.1 What is mirrored

| C++ | Lean | Notes |
|---|---|---|
| `GetMaxPacketSizeForSf`, radio_configuration.cpp:125-159 | `sfPacketCap` | |
| `ApplySfDerivedDefaults`, protocol_configuration.hpp:332-336 | `effPacket` | `min(requested, cap)` |
| `CalculateTimeOnAirMs`, lora_airtime.hpp | `toa`, reusing `Timing.calculateTimeOnAirMs` | float arithmetic modelled bit by bit |
| `CalculateMinSlotDuration`, network_service.cpp:1757-1771 | `slotMs` | |
| `CalculateNMTxTimeMs`, network_service.cpp:1744-1755 | `nmTxMs` | beacon 21 bytes on the pull request, 20 on `main` |
| `SlotConfig`, `Sanitized`, slot_config.hpp:42-83 | `SlotConfig`, `SlotConfig.sanitized` | |
| `ComputeSlotPlan`, slot_plan.cpp:28-118, creator branch | `computePlan` | float version and exact version |
| `ComputeBroadcastSliceCapacity`, network_service.cpp:1328-1353 | `sliceCap` | |
| Slot table rules, slot_scheduler.cpp:195-260 | `listenSlots`, `txSlots`, `ownSlots` | counts only. The table itself is in `LoRaMesher/Slots` |

The two float expressions of `ComputeSlotPlan` are computed with the software binary32 of
`Timing/Airtime.lean`. The exact version gives the same plan on all 288 configurations and
12 networks of the grid (K, `float_agrees_on_grid`). The general theorems are proven on the
exact version.

Header sizes used. Base header 6 bytes (base_header.hpp:154-159). Data header 4 more
(data_header.hpp:102-104), so 10 bytes per packet. `Send` rejects
`size + 10 > max_packet_size` (network_service.cpp:2442-2452). Reliable data 5 more
(reliable_delivery.hpp:43). Sync beacon 6 + 15 (sync_beacon_header.hpp:166-175). Routing
frame 6 + 7 + 10 per entry (routing_table_header.hpp:126-133, routing_table_entry.hpp:65-74).

### 3.2 Formulas

- **Slot**: `ceil50(ToA(max_packet_size) + guard + 50 ms)`.
- **Superframe slots**: the largest of four sizes, cut at the ceiling. Duty term
  `ceil(planned_tx / target / slot)`. Floor `min_superframe_slots`. Sleep floor
  `ceil(active / (1 - min_sleep_fraction))`. Margin `active + churn`. Here
  `active = (depth + 1) * (1 + discovery_per_hop) + nodes + min(nodes * data_slots,
  max_data_slots)`.
- **Planned TX** of the manager: one beacon, one routing frame of `min(13 + 10 (n - 1), 255)`
  bytes, one largest packet per own data slot.
- **Throughput of one node**: `data_slots * (packet - 10)` bytes per superframe
  (`bytesPerSf`, `bytesPerDay`). One packet per TX slot (R, lora_mesh_protocol.cpp:1425).
- **Capacity at a sink**: every packet for the manager is sent last by one of its direct
  neighbours. Each has `data_slots` packets per superframe, its own traffic included. So the
  sink receives at most `relays * data_slots` packets per superframe (T,
  `sink_capacity_bound`). With one relay and `n - 1` sources each source gets
  `data_slots / (n - 1)` packets per superframe (`fairBytesPerDay`). This is an upper bound.
  Queues hold 10 messages and `IsReadyToSend` refuses when the queue holds `data_slots`
  messages (R, lora_mesh_protocol.cpp:760-764).
- **Needed data slots** for `bytes` every `period`:
  `ceil(ceil(bytes / payload) * superframe / period)` (`neededSlots`). T, `neededSlots_spec`:
  this is exactly the smallest sufficient count. The spreading factor enters only through
  the payload and the superframe. The superframe itself grows with the data slots, so the
  value must be checked again after the change.
- **Delay**, in slots, for a line whose node at hop `j` holds control index `j`. Downlink
  over `h` hops: the whole path is crossed in one data band. Uplink over `h` hops: one more
  superframe per hop after the first. Closed forms `upDelay` and `downDelay`, checked against
  the forwarding model of the slot study for every start slot (K,
  `delay_closed_form_checked`). Best, mean and worst are taken over every start slot of the
  superframe.
- **Radio time**. A member listens for the whole slot in: sync slot 0 and the sync slot of
  its parent layer, every control slot but its own, the data slots of the neighbours it
  hears, every discovery slot. It also listens around its own beacon in its sync TX slot.
  TX time is the airtime of its beacon, one routing slice and the packets it sends. The rest
  is sleep. An unused TX data slot is counted as sleep (see section 10).
- **Duty**. Planned duty is planned TX over the superframe. The duty of a node that fills
  all its data slots uses the routing frame it really sends (`txRealMs`). Every node sends
  the same three things, so the manager's figure also bounds a relay.
- **Join** (E, from reading network_service.cpp:1127-1143, 2008, 3380, 3476): 1 to 2
  superframes for a direct join once a beacon is heard. A cold node first listens 30 to 35 s.
- **Dead neighbour**: `consecutive_missed_for_inactivation` superframes without its routing
  frame, default 10 (R). **Manager lost**: fault recovery at the fifth superframe start
  without a beacon (R, `kMaxNoReceivedSyncBeacons`).

### 3.3 General theorems

| Theorem | Statement | Hypotheses |
|---|---|---|
| `superframe_mono_dataSlots` | More data slots per node never shorten the superframe | exact model |
| `nmTxMs_mono` | The planned airtime grows with the data slots | none |
| `bytesPerSf_mono` | More data slots never lower the bytes per superframe | none |
| `grid_throughput_mono` (K) | One more data slot never lowers bytes per day and never shortens the superframe | the grid with the 512-slot ceiling, float model |
| `superframe_mono_duty` | A lower duty target never shortens the superframe | exact model, positive slot |
| `grid_duty_mono` (K) | The same for 10 %, 1 %, 0.1 % | the grid with the 512-slot ceiling, float model |
| `dutySlotsQ_mono_tx`, `sleepSlotsQ_mono`, `total_mono` | Each term is monotone in its input | exact model |
| `duty_met_of_uncapped` | When the ceiling does not cut the duty term, planned TX is within the target | exact model |
| `duty_missed_when_capped` | When `target * ceiling * slot < planned TX`, the target is missed | both models |
| `neededSlots_spec` | `neededSlots` is the smallest sufficient number of data slots | positive period |
| `sink_capacity_bound` | Relays deliver at most `relays * data_slots` packets per superframe | none |
| `upDelay_worst_ge` | The worst uplink over `h >= 2` hops is at least `h - 1` superframes | present slot order |
| `tradeoff_throughput_duty` | Bytes per superframe times `ToA(packet)` is at most payload times target times superframe | planned TX within the target |
| `tradeoff_delay_duty` | Worst uplink delay times target is at least `(h - 1)` times planned TX | planned TX within the target |
| `tradeoff_delay_sleep` | Worst uplink delay times awake fraction is at least `(h - 1) * L` slots, `L` the listening slots | present slot order |
| `listen_independent_of_superframe` | The listening slots do not depend on the superframe length | none |
| `churn_default_no_effect` | With sleep floor 0.30 and churn at most 2 the margin term never decides | at least 3 active slots |
| `plan_fits_u16` | No `uint16_t` wraps in the plan | inputs in `uint8_t` range, depth at most 16 |

The monotonicity of bytes per day in the data slots is proven per superframe and checked on
the grid per day. A general proof per day would need a slack of one slot, because the
superframe is rounded up to whole slots. That general statement was not proven.

## 4. Pareto analysis

File: [Grid.lean](../LoRaMesher/Config/Grid.lean), checks in
[Pareto.lean](../LoRaMesher/Config/Pareto.lean) and
[GridChecks.lean](../LoRaMesher/Config/GridChecks.lean).

Grid: SF 7 to 12, bandwidth 125, 250, 500 kHz, data slots 1 to 4, target 1 % and 10 %,
ceiling 255 and 512. That is 288 configurations. Networks: 5, 10, 25, 50 nodes at depth 1, 3
and 5. Coding rate 4/5, default packet cap, default guard.

Objectives: bytes per day of one node, mean uplink delay over the depth, sleep fraction of an
idle leaf that hears 2 neighbours, range proxy. A configuration is admissible when it meets
its own duty target and the active band fits.

The range proxy is `2.5 dB * (SF - 7) - 3 dB * log2(BW / 125)`. It is the usual sensitivity
rule from the SX127x data sheet. It ignores coding rate, antennas and the real radio. Use it
to order choices. It gives no distance.

Results (K).

- 10 nodes, depth 3, target 1 %: 100 of 144 configurations are admissible and **none is
  dominated** (`pareto_counts_10_3`). The defaults are among them
  (`default_not_dominated`). Every step of every knob buys one objective with another.
- 50 nodes, depth 3, target 1 %: 77 admissible, 73 not dominated (`pareto_counts_50_3`).
- 10 nodes, depth 3, target 10 %: all 144 admissible, 130 not dominated. The 14 dominated
  ones are a higher spreading factor at a wider bandwidth against a lower spreading factor
  at half that bandwidth. Example: SF8 at 500 kHz equals SF7 at 250 kHz in bytes, delay and
  sleep, with 0.5 dB less range proxy (`sf8_bw500_dominated`).
- The 44 configurations that are not admissible at 1 % for 10 nodes are almost all the
  255-slot ceiling of `main`. With the 512-slot ceiling only SF10, SF11 and SF12 at 125 kHz
  with 4 data slots miss the target (evaluated only, no theorem).

Since nearly nothing is dominated, the useful output is the direction of each knob. For
10 nodes at depth 3 and 1 % (evaluated on the grid):

| Step | Bytes per day | Mean uplink delay | Leaf sleep | Range proxy |
|---|---|---|---|---|
| SF7 to SF8 at 125 kHz, 2 slots | 405 kB to 228 kB | 245 s to 436 s | 87.7 % to 88.9 % | +2.5 dB |
| SF7 to SF12 at 125 kHz, 2 slots | 405 kB to 6.7 kB | 245 s to 2621 s | 87.7 % to 93.8 % | +12.5 dB |
| 125 to 250 kHz at SF7, 2 slots | 405 kB to 820 kB | 245 s to 128 s | 87.7 % to 85.8 % | -3 dB |
| 125 to 500 kHz at SF7, 2 slots | 405 kB to 1641 kB | 245 s to 64 s | 87.7 % to 81.2 % | -6 dB |
| 2 to 1 data slots at SF7, 125 kHz | 405 kB to 329 kB | 245 s to 152 s | 87.7 % to 81.6 % | same |
| 2 to 4 data slots at SF7, 125 kHz | 405 kB to 458 kB | 245 s to 432 s | 87.7 % to 91.9 % | same |
| Target 1 % to 10 % at SF7, 125 kHz, 2 slots | 405 kB to 1336 kB | 245 s to 73 s | 87.7 % to 59.4 % | same |

The delay figures assume that a relay forwards a packet in the first data slot it owns after
the reception. The slot study is checking that assumption.

## 5. Recipes

File: [Recipes.lean](../LoRaMesher/Config/Recipes.lean). Each
recipe has a theorem `fig_<name>` with all its figures (K). Delays are best, mean and worst
over the moment the packet is produced. **Every delay figure assumes that a relay forwards in
the first data slot it owns after the reception, that control indices follow the hop order,
and that no packet is lost.** RX, TX and sleep are fractions of the superframe for an idle
leaf at the deepest hop unless said otherwise. "Per day" is what one node can originate when
its slots are all its own.

### 5.1 Battery sensor, 20 bytes every 15 minutes, 10 nodes, 3 hops

Settings: `radio.setSpreadingFactor(7)`, `radio.setBandwidth(125)`,
`protocol.setMaxPacketSize(100)`, `protocol.setDefaultDataSlots(1)`, and through
`setSlotConfig`: `min_superframe_slots = 300`.

| | `sensor` (this recipe) | Without the 300-slot floor | Defaults |
|---|---|---|---|
| Superframe | 300 slots of 300 ms, 90 s | 135 slots, 40.5 s | 198 slots of 500 ms, 99 s |
| Payload per packet | 90 bytes | 90 bytes | 232 bytes |
| Per node per day | 86 kB | 192 kB | 405 kB |
| Uplink, 3 hops | 180 / 225 / 269 s | 81 / 101 / 121 s | 196 / 245 / 295 s |
| Downlink, 3 hops | 0.9 / 46 / 91 s | 0.9 / 21 / 41 s | 2 / 51 / 101 s |
| Leaf RX / TX / sleep | 7.2 % / 0.1 % / 92.5 % | 16.1 % / 0.4 % / 83.4 % | 12.0 % / 0.2 % / 87.7 % |
| Manager planned duty | 0.45 % | 1.00 % | 1.00 % |
| Dead neighbour, manager lost | 15 min, 7.5 min | 6.8 min, 3.4 min | 16.5 min, 8.3 min |

Theorems: `fig_sensor_10`, `fig_sensorShort_10`, `fig_dflt_10`.

What breaks first.

- A relay carries 10 sources at one packet per 15 minutes, itself included (K,
  `sensor_relay_limits`). In a line where one node relays for the 9 others that is just
  enough. With an eleventh node behind the same relay it is not.
- A 100-byte packet carries 5 routing entries per control frame (K, `avoid_small_slice`).
  Nine routes need two superframes to be announced once. Smaller packets make this worse.

### 5.2 The same with 50 nodes

Settings: as 5.1, with `min_superframe_slots = 512` when the topology allows it.

| | `sensorLong` (512 slots) | `sensorShort` (no floor) | Defaults |
|---|---|---|---|
| Superframe | 512 slots of 300 ms, 153.6 s | 211 slots, 63.3 s | 243 slots of 500 ms, 121.5 s |
| Per node per day | 51 kB | 123 kB | 330 kB |
| Uplink, 3 hops | 307 / 384 / 460 s | 126 / 158 / 189 s | 241 / 302 / 362 s |
| Downlink, 3 hops | 0.9 / 78 / 154 s | 0.9 / 32 / 64 s | 2 / 63 / 123 s |
| Leaf RX / TX / sleep (4 neighbours) | 12.4 % / 0.1 % / 87.4 % | 30.2 % / 0.2 % / 69.4 % | 27.9 % / 0.3 % / 71.7 % |
| Manager planned duty | 0.41 % | 1.00 % | 1.00 % |
| Sources one relay carries at 1 packet per 15 min | 5 | 14 | 14 with 2 slots (E) |

Theorems: `fig_sensorLong_50`, `fig_sensorShort_50`, `fig_dflt_50`, `sensor_relay_limits`.

What breaks first.

- The relays next to the sink. With `sensorLong` the 49 sources need 10 relays at hop 1.
  With `sensorShort` they need 4 (E from the K values). If the topology has fewer, lengthen
  the reporting period or give up the long superframe.
- Listening. Every node listens to the 49 control slots of the others. That is why the leaf
  is in RX 28 % to 30 % of the time without the long superframe. Idea 2 of the slot study
  (selective control RX) attacks exactly this.

### 5.3 Low-delay control, 5 nodes, 2 hops

Settings: `radio.setSpreadingFactor(7)`, `radio.setBandwidth(500)`,
`protocol.setMaxPacketSize(64)`, `protocol.setDefaultDataSlots(1)`,
`protocol.setMinSleepFraction(0)`, and through `setSlotConfig`: `min_superframe_slots = 1`.
Variant for a 10 % band: add `protocol.setTargetDutyCycle(0.1)`.

| | `control` (1 %) | `control10` (10 % target) | `control`, 10 nodes |
|---|---|---|---|
| Superframe | 47 slots of 150 ms, 7.05 s | 21 slots, 3.15 s | 59 slots, 8.85 s |
| Payload per packet | 54 bytes | 54 bytes | 54 bytes |
| Downlink, 2 hops (a command) | 0.3 / 3.75 / 7.2 s | 0.3 / 1.8 / 3.3 s | 0.3 / 4.65 / 9.0 s |
| Uplink, 2 hops | 7.05 / 10.5 / 13.95 s | 3.15 / 4.65 / 6.15 s | 8.85 / 13.2 / 17.55 s |
| Leaf RX / TX / sleep | 31.7 % / 0.4 % / 67.8 % | 70.9 % / 0.9 % / 28.0 % | 35.4 % / 0.3 % / 64.2 % |
| Manager planned duty | 0.99 % | 2.22 % | 0.99 % |
| Dead neighbour, manager lost | 71 s, 35 s | 32 s, 16 s | 89 s, 44 s |

Theorems: `fig_control_5`, `fig_control10_5`, `fig_control_10`.

What breaks first.

- The 1 % rule. With `control10` the planned duty is 2.2 %. Use it only in a band that allows
  10 %. The firmware has no run-time duty limiter (R).
- Size. Each node adds a control slot, a data slot and 10 bytes of planned routing frame.
- The uplink still costs one superframe per hop after the first. A sensor reading that must
  cross 2 hops quickly is twice as slow as a command.
- Range. SF7 at 500 kHz has 6 dB less link budget than the defaults (proxy).
- With 64-byte packets a control frame carries one routing entry.

### 5.4 Bulk transfer, 5 nodes, 2 hops

Settings: `radio.setSpreadingFactor(7)`, `radio.setBandwidth(500)`,
`protocol.setDefaultDataSlots(4)`, default `max_packet_size` (255 at this setting).

| | `bulk` (1 %) | `bulk10` (10 % target) |
|---|---|---|
| Superframe | 220 slots of 200 ms, 44 s | 49 slots, 9.8 s |
| Per superframe | 4 packets of 245 bytes | the same |
| Per node per day | 1.92 MB | 8.64 MB |
| Through one shared relay, per source | 481 kB per day | 2.16 MB per day |
| Uplink, 2 hops | 43 / 65 / 87 s | 8.6 / 13.4 / 18.2 s |
| Leaf RX / TX / sleep | 9.5 % / 0.0 % / 90.3 % | 42.7 % / 0.4 % / 56.8 % |
| Manager planned duty | 1.00 % | 4.49 % |

Theorems: `fig_bulk_5`, `fig_bulk10_5`. A 1 MB image takes about 12.5 hours at 1 % and about
2.8 hours with the 10 % target (E).

What breaks first.

- The firmware does not fragment (R). The application must cut the image into 245-byte
  pieces and number them. Reliable delivery leaves 240 bytes and each ACK takes a data slot
  of the receiver.
- With 4 data slots only 25 nodes own data slots under the default `max_data_slots = 100`
  (K, `avoid_data_cap_starves_nodes`). `setMaxDataSlots(255)` allows 63.
- The ceiling of the trade-off: no setting gives more than payload over airtime times the
  duty (T, `tradeoff_throughput_duty`).

### 5.5 Long range, sparse network

Settings: `radio.setSpreadingFactor(12)` or `(11)`, `radio.setBandwidth(125)`,
`protocol.setDefaultDataSlots(1)`.

| | SF12, 5 nodes, 2 hops | SF11, 5 nodes, 2 hops | SF12, 10 nodes, 3 hops |
|---|---|---|---|
| Superframe | 247 slots of 2.6 s, 10.7 min | 233 slots of 1.45 s, 5.6 min | 310 slots, 13.4 min |
| Payload per packet | 41 bytes | 41 bytes | 41 bytes |
| Per node per day | 5.5 kB | 10.5 kB | 4.4 kB |
| Uplink | 10.7 / 16.0 / 21.4 min | 5.6 / 8.4 / 11.2 min | 26.8 / 33.5 / 40.2 min |
| Downlink | 5 s / 5.4 min / 10.7 min | 3 s / 2.9 min / 5.7 min | 8 s / 6.8 min / 13.5 min |
| Leaf RX / TX / sleep | 5.8 % / 0.5 % / 93.5 % | 6.2 % / 0.5 % / 93.2 % | 6.9 % / 0.4 % / 92.6 % |
| Manager planned duty | 1.00 % | 1.00 % | 1.00 % |
| Dead neighbour, manager lost | 107 min, 54 min | 56 min, 28 min | 134 min, 67 min |

Theorems: `fig_longRange_5`, `fig_longRange11_5`, `fig_longRange_10`. The range proxy is
+12.5 dB for SF12 and +10 dB for SF11 over the defaults.

What breaks first.

- Time. A join takes 1 to 2 superframes, so 11 to 21 minutes at SF12 (E). A dead neighbour
  is noticed after almost two hours.
- The routing slice is 3 entries per control frame (K, `avoid_small_slice`).
- Size. With 2 data slots and 50 nodes the superframe reaches the 512-slot ceiling (K,
  `avoid_sf10_to_sf12_50_nodes`).
- The superframe is about 19 % longer than the duty target needs, because of a planning
  overestimate (section 8, finding 1).

### 5.6 Camera trap, 10 nodes, 3 to 5 hops, a few kB per event

Settings: `radio.setSpreadingFactor(7)`, `radio.setBandwidth(250)`,
`protocol.setDefaultDataSlots(4)`, default `max_packet_size`. If the links are too weak for
250 kHz, keep 125 kHz.

| | `camera`, 250 kHz, 5 hops | `camera`, 3 hops | `cameraRange`, 125 kHz, 5 hops |
|---|---|---|---|
| Superframe | 305 slots of 300 ms, 91.5 s | 91.5 s | 350 slots of 500 ms, 175 s |
| Per superframe | 4 packets of 245 bytes | the same | 4 packets of 232 bytes |
| Per node per day, slots all its own | 925 kB | 925 kB | 458 kB |
| Per source through one shared relay | 103 kB per day | 103 kB per day | 51 kB per day |
| Uplink per packet | 6.0 / 6.8 / 7.5 min | 3.0 / 3.8 / 4.5 min | 11.5 / 13.0 / 14.4 min |
| Downlink | 4 / 50 / 95 s | 2 / 47 / 93 s | 7 / 94 / 182 s |
| Leaf RX / TX / sleep (3 neighbours) | 11.7 % / 0.1 % / 88.1 % | 10.4 % / 0.1 % / 89.4 % | 10.2 % / 0.1 % / 89.6 % |
| Relay that fills its slots: RX / TX / sleep | 11.4 % / 1.0 % / 87.5 % | 10.1 % / 1.0 % / 88.8 % | 9.9 % / 0.9 % / 89.0 % |
| Manager planned duty | 1.00 % | 1.00 % | 1.00 % |

Theorems: `fig_camera_10`, `fig_camera_10_h3`, `fig_cameraRange_10`, `camera_event`.

One 4000-byte thumbnail is 17 packets at 250 kHz, so 5 superframes of the node's own slots:
about 7.6 minutes to leave the node, then the path delay of the last packets (E from K). At
125 kHz it is 18 packets, 5 superframes, about 14.6 minutes. When all 9 cameras report
through one relay each gets about 25 thumbnails per day at 250 kHz and about 12 at 125 kHz
(E).

What breaks first.

- The relay next to the sink. It has 4 packets per superframe for everyone behind it, its
  own events included. Two nodes in range of the sink double the capacity.
- The uplink costs one superframe per hop after the first. The valley order of the slot
  study would remove that cost. With it a 5-hop packet would need about one superframe.
- Bursts. `IsReadyToSend` refuses a new message while the queue holds 4 (R). The application
  must feed the pieces one superframe at a time and keep the image itself.
- No fragmentation and no end-to-end reassembly in the firmware (R).
- If the 10 % band can be used, `setTargetDutyCycle(0.1)` shortens the superframe to 29.4 s
  and gives 2.88 MB per day (evaluated, no theorem), with the leaf awake 37 % of the time.

### 5.7 Mains-powered backbone with battery leaves, 25 nodes, 3 hops

Settings: defaults (SF7, 125 kHz, 2 data slots) or `radio.setSpreadingFactor(8)` for range.
Manager: `protocol.setNodeRole(NodeRole::NETWORK_MANAGER)` on a mains node. Others:
`protocol.setNodeRole(NodeRole::NODE_ONLY)`. Leaves: `protocol.setStateStore(...)` and
`protocol.setDeepSleepPolicy(...)`.

| | Defaults, SF7 | SF8 |
|---|---|---|
| Superframe | 242 slots of 500 ms, 121 s | 267 slots of 800 ms, 213.6 s |
| Per node per day | 331 kB | 188 kB |
| Per source through one shared relay | 13.8 kB per day | 7.8 kB per day |
| Uplink, 3 hops | 240 / 300 / 361 s | 424 / 530 / 637 s |
| Downlink, 3 hops | 2 / 62 / 123 s | 3 / 110 / 216 s |
| Leaf RX / TX / sleep (4 neighbours) | 17.7 % / 0.3 % / 81.9 % | 16.0 % / 0.3 % / 83.6 % |
| Manager planned duty | 1.00 % | 1.00 % |

Theorems: `fig_backbone_25`, `fig_backbone8_25`.

What breaks first.

- The firmware has no leaf role. A battery leaf listens to all 24 control slots and all 8
  discovery slots like a relay, and it forwards the beacon (R, slot_scheduler.cpp:195-260).
  The layout is one for the whole network, so a leaf cannot be given fewer slots than a
  backbone node. Its sleep fraction is the figure above whatever its power source.
- Growth. At 50 nodes the leaf is in RX 28 % of the time (K, `fig_dflt_50`).
- For leaves that must sleep more, lengthen the superframe for everybody with
  `min_superframe_slots` and accept the delay.

## 6. Configurations to avoid

All K, in [Checks.lean](../LoRaMesher/Config/Checks.lean)
and [Pareto.lean](../LoRaMesher/Config/Pareto.lean).

| # | Configuration | What happens | Theorem |
|---|---|---|---|
| 1 | `main` (255-slot ceiling), defaults, SF9 to SF12, 10 nodes | The superframe stops at 255 slots. Planned duty 1.04 %, 1.37 %, 1.51 %, 1.56 %. A node that fills both data slots in every superframe is above 1 % with the frame it really sends too | `avoid_main_sf9_to_sf12`, `avoid_main_real_duty` |
| 2 | Pull request, defaults, SF10 to SF12, 50 nodes | The superframe stops at 512 slots. Planned duty 1.02 %, 1.13 %, 1.16 %. The real duty of a full node stays at 0.56 % to 0.64 %, because the planned routing frame is never sent that long | `avoid_sf10_to_sf12_50_nodes` |
| 3 | `setMaxPacketSize` below 23 | No routing entry fits in a control frame. No route is ever announced. 23 bytes leave 13 bytes of payload | `avoid_packet_below_23` |
| 4 | `setTargetDutyCycle(0.001)` to sleep more | The ceiling stops the superframe at 512 slots. Planned duty 0.39 % where 0.1 % was asked. Nothing reports it except a debug line | `avoid_unreachable_target`, `duty_missed_when_capped` (T) |
| 5 | 3 or 4 data slots with 50 nodes and `max_data_slots = 100` | Control indices from 34 (3 slots) or 25 (4 slots) own no data slot. Those nodes can never send | `avoid_data_cap_starves_nodes` |
| 6 | `setMinSleepFraction(0.9)` | The superframe is pinned at the ceiling from 52 active slots on. 25 nodes: 512 slots where the active band is 87 | `avoid_sleep_fraction_09` |
| 7 | Small packets in a large network | 40 bytes: 1 routing entry per control frame. 64 bytes: 2. A table of 49 routes then needs 49 or 25 superframes to be announced once | `avoid_small_slice` |
| 8 | SF8 at 500 kHz, SF11 at 500 kHz, SF12 at 250 or 500 kHz | Dominated in the 10 % pool by one spreading factor less at half the bandwidth | `sf8_bw500_dominated`, `pareto_counts_10_3` |
| 9 | `default_data_slots = 0` or `discovery_slots_per_hop = 0` | Accepted. No node can send, or no node can join | `finding_zero_slots_accepted` |

## 7. How the figures compare with `main`

`main_matches_numbers` (K): with the 255-slot ceiling and the 20-byte beacon the model gives
exactly the superframes of `Election/Numbers.lean`. 198, 255 and 255 slots for 10 nodes at
SF7, SF9, SF12. 243, 255, 255 for 50 nodes. That is 99 s, 191.25 s, 663 s and 121.5 s.
`slot_matches_numbers`, `toa_matches_numbers` and `cap_matches_numbers` (K) do the same for
the slot, the airtime and the packet cap.

Default superframes in slots, 10 nodes and 50 nodes at depth 3 (K, `default_superframes`):

| | Pull request, 10 | Pull request, 50 | `main`, 10 | `main`, 50 |
|---|---|---|---|---|
| SF7 | 198 | 243 | 198 | 243 |
| SF8 | 220 | 268 | 220 | 255 |
| SF9 | 266 | 356 | 255 | 255 |
| SF10 | 351 | 512 | 255 | 255 |
| SF11 | 386 | 512 | 255 | 255 |
| SF12 | 405 | 512 | 255 | 255 |

## 8. Findings about the configuration code

Candidates for the maintainers. No fix was written. Line numbers are those of the pull request
branch unless said otherwise.

1. **The superframe is sized with a routing frame nobody sends.** Kind: dominated default.
   `CalculateNMTxTimeMs`
   (`src/protocols/lora_mesh/services/network_service.cpp`:1744-1755)
   assumes a routing frame of `min(13 + 10 (n - 1), 255)` bytes. `ComputeBroadcastSliceCapacity`
   (same file, 1328-1353) limits the real frame to `max_packet_size` and to the slot. At SF10,
   SF11 and SF12 with 10 nodes the planned frame of 103 bytes lasts 1026, 2216 and 4104 ms,
   longer than the slot of 750, 1450 and 2600 ms. The superframe is 351, 386 and 405 slots
   where the real airtime needs 286, 312 and 329 (K,
   `finding_planned_routing_frame_too_long`). That is about 19 % of delay for nothing. It
   also causes entry 2 of section 6.
2. **`hello_interval`, `route_timeout` and `joining_timeout` have no effect.** Kind: parameter
   without effect. `getHelloInterval`, `getRouteTimeout` and `getJoiningTimeout` are never
   called. `CreateServiceConfig`
   (`src/protocols/lora_mesh_protocol.cpp`:1887-1911)
   writes the constants 60000 and 180000. The routing frame goes out once per superframe.
   `Validate` still rejects a hello interval under 5 s or a route timeout that is not above
   it (protocol_configuration.hpp:700-708). The real "hello interval" is the superframe.
3. **`churn_margin_slots` has no effect at the default sleep floor.** Kind: parameter without
   effect. T, `churn_default_no_effect`. It only matters when `min_sleep_fraction` is lowered
   or the margin is raised above about 43 % of the active band.
4. **`Validate` and `Sanitized` accept values that cannot work.** Kind: validation gap.
   `default_data_slots = 0` (nothing can be sent, `Send` still queues).
   `discovery_slots_per_hop = 0` (no slot to join in). `max_network_nodes = 0`.
   `max_data_slots` below `default_data_slots`. `max_packet_size` from 0 to 22 (no routing
   frame, K `avoid_packet_below_23`). `Validate` is at protocol_configuration.hpp:694-725,
   `Sanitized` at slot_config.hpp:71-83.
5. **`default_data_slots * nodes` above `max_data_slots` is accepted silently.** Kind:
   validation gap. The data band is cut and the highest control indices own nothing (K,
   `avoid_data_cap_starves_nodes`). Related to the defect `defect_accepted_config_overflows_superframe`
   of the slots study.
6. **An unreachable duty target is not reported.** Kind: validation gap. When the ceiling cuts
   the duty term the firmware only prints the actual duty cycle in a debug line
   (`src/protocols/lora_mesh/services/slot_scheduler.cpp`:137).
   T, `duty_missed_when_capped`. A warning, like the one for a truncated active band, would
   tell the user.
7. **`target_duty_cycle` only sizes the superframe.** Kind: fragile assumption (R). There is no
   run-time limiter. A relay that also forwards the beacon and fills its slots is covered by
   the plan, because the plan assumes exactly that. A node that sends more than its data
   slots cannot exist. So the plan is a true bound as long as the ceiling does not cut it.
8. **`discovery_slots_per_hop` other than 2 does not match the join code.** Kind: fragile
   assumption (R, outside the model). `ScheduleJoinAttempt` (network_service.cpp:1133-1143) picks
   discovery index `2 * (random % (depth + 1))`. With one slot per hop half of those indices
   do not exist. The field has no individual setter, only `setSlotConfig`.
9. **README against code on `max_packet_size`.** Kind: spec mismatch.
   `README.md` lines 508 to 526
   say a value above the cap "is preserved" and show `setMaxPacketSize(200)` kept at SF10.
   `ApplySfDerivedDefaults` (protocol_configuration.hpp:332-336) takes the minimum, so 200
   becomes 51.
10. **`SendBroadcast` does not check `max_packet_size`.** Kind: validation gap (R).
    `Send` checks it at network_service.cpp:2442-2452. `SendBroadcast` (2625 and on) does not.
    A broadcast longer than the slot allows can never fit.
11. **The packet cap makes SF9 a step in payload.** Kind: design note (E). The cap at SF9 and 125 kHz is 115 bytes, giving a 750 ms slot, shorter than
    the 800 ms slot of SF8. The step from SF8 to SF9 therefore costs payload (232 to 105
    bytes) where the other steps cost time. This is a design choice of the cap table. It
    makes SF9 a poor choice for bulk data and a good one for small reports.

Items 2, 8 and 10 were read in the code by a helper and the key lines were checked again by
hand (`CreateServiceConfig`, `ScheduleJoinAttempt`, the absence of a size check between
lines 2625 and 2663). They are not modelled in Lean.

Candidates refuted.

- A division by zero with `default_data_slots = 0` at slot_scheduler.cpp:234. The data band is
  then empty and the loop never runs (R).
- A real breach of 1 % on the pull request at SF10 to SF12 with 50 nodes. The planned duty is
  above the target, but the frame really sent keeps a full node at 0.56 % to 0.64 % (K,
  `avoid_sf10_to_sf12_50_nodes`).
- A beacon that does not fit a slot sized for a very small packet. At SF7 the 21-byte beacon
  lasts 57 ms and the smallest slot is 150 ms (E from evaluated values).
- A relay exceeding the duty plan by forwarding. A relay sends one packet per data slot it
  owns, which is what the plan already counts (R, lora_mesh_protocol.cpp:1425).


## 9. Where `main` differs from the pull request

| | `main` (6f8ef0a) | Pull request 161 |
|---|---|---|
| Sizing code | inline in `ComputeBandSizes`, slot_scheduler.cpp:82-213 | `ComputeSlotPlan`, slot_plan.cpp:28-118 |
| Ceiling | 255 slots, fixed | `max_superframe_slots`, at most 512 |
| Floor | `kMinSlots = 16`, fixed | `min_superframe_slots`, default 16 |
| Discovery slots | 2 per hop layer, fixed | `discovery_slots_per_hop`, default 2 |
| Beacon | 20 bytes, slot count in 8 bits | 21 bytes, slot count in 16 bits. Not compatible on air |
| Setters | no way to set the floor, the ceiling or the discovery slots | through `setSlotConfig` |

In the model `SlotConfig.onMain` and `Config.planMain` give the `main` behaviour. On `main`
the recipes of sections 5.1, 5.2 (`sensorLong`) and 5.3 cannot be configured, because they
need `min_superframe_slots`.

## 10. Limits of the model

- No loss, no retransmission, no collision. Reliable delivery is described from the code and
  not modelled. Its ACKs take data slots that the throughput figures give to data.
- Queues are ideal. One packet in the network at a time for the delay figures. Capacity
  figures are upper bounds.
- **Delay assumption.** A relay forwards a packet in the first data slot it owns after the
  reception. The reception and queueing must finish before that slot starts. The slot study
  is checking this. If it fails for adjacent slots, the downlink figures grow by up to one
  superframe per hop where it fails.
- Control indices are assumed to follow the hop order (a parent has a lower index than its
  children), which is the join order in a network that grows outward. A recycled index can
  make a downlink hop cost a superframe and an uplink hop cost none.
- The delay closed forms are checked against the forwarding model for every start slot on a
  6-node band with 1, 2 and 3 slots per node and 1 to 5 hops. They are not proven equal for
  every band.
- The topology is a line for delays, and "one relay" or a given number of relays for
  capacity. Real trees lie between.
- Radio time counts whole slots of listening, as the firmware does today. An unused TX data
  slot is counted as sleep. In the firmware the radio keeps the state of the previous slot
  there (R, lora_mesh_protocol.cpp:1425-1427), so the real RX time of a node that does not
  fill its slots can be higher by up to `default_data_slots` slots per superframe. The sleep
  study covers this.
- MCU sleep, wake-up guards and deep sleep are not in these figures. "Sleep" here means the
  radio is neither in RX nor in TX.
- The manager is a network creator with no earlier announced size. A manager that took over
  a network keeps at least the announced size (slot_plan.cpp:95-98).
- The float arithmetic assumes binary32 operations one by one, with no fused multiply-add.
- Interactions not read from the code: how `max_packet_size` changes the route convergence
  time beyond the slice size, and how a slot shorter than about 200 ms behaves with the
  100 ms start latency budget of the control frame.
- The range proxy is a rule of thumb. The 1 % and 10 % limits are quoted as usual European
  values. Check the band plan for the frequency and the power in use. The
  model only compares the airtime with 1 % and 10 %.
- Join, dead-neighbour and manager-lost times are read from the code and multiplied by the
  superframe. They are not derived from the state machine models.

## 11. Files and build

- [Radio.lean](../LoRaMesher/Config/Radio.lean): airtime,
  packet cap, slot, range proxy.
- [Plan.lean](../LoRaMesher/Config/Plan.lean): `SlotConfig`,
  `Sanitized`, `ComputeSlotPlan`.
- [Cost.lean](../LoRaMesher/Config/Cost.lean): throughput,
  capacity, delay, radio time, duty, detection times.
- [Theorems.lean](../LoRaMesher/Config/Theorems.lean):
  monotonicity and trade-offs.
- [Grid.lean](../LoRaMesher/Config/Grid.lean): grid, scores,
  dominance.
- [Recipes.lean](../LoRaMesher/Config/Recipes.lean): profiles
  and their figures.
- [Checks.lean](../LoRaMesher/Config/Checks.lean): the model
  against `main`, configurations to avoid, findings.
- [GridChecks.lean](../LoRaMesher/Config/GridChecks.lean):
  float against exact, monotonicity on the grid.
- [Pareto.lean](../LoRaMesher/Config/Pareto.lean): which term
  decides, Pareto counts.
- [Audit.lean](../LoRaMesher/Config/Audit.lean): axiom audit
  at every build.

Build: `lake build LoRaMesher`. Result: build completed, no warning, no
`sorry`, no `native_decide`. The audit checks 503 declarations of the nine model files: each depends
only on `propext`, `Classical.choice` and `Quot.sound`. The grid files take about three
minutes of kernel evaluation.

## 12. Verification against the firmware

This report is a study on the model. Nothing in it was measured on hardware. Of the findings
of section 8, only finding 10 was checked by a test on the C++.

- The model follows the branch of pull request #161 (512-slot cap, 21-byte beacon). The
  numbers for SF9 to SF12 therefore differ from `main` and from the election, slot and sleep
  reports, which use the 255-slot cap and the 20-byte beacon. Sections 7 and 9 give the
  differences.
- Finding 10 of section 8 (`SendBroadcast` does not check `max_packet_size`) is the broadcast
  defect of the codec and reliability reports. That one was confirmed and fixed (#179, #180).
