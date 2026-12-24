# LoRaMesher 2.0: impact of more than one radio configuration

Role of this report: the sceptical engineer who read the code. It lists everything in the C++ firmware and in the specification that assumes one radio configuration for the whole network and for all time, and what it costs to lift each assumption.

Date: 2026-12-24. Method: code reading only. Nothing was built or run. The throughput figures in section 0 are my own arithmetic with the formulas found in the code and are marked as such.

## Baseline and how to read the references

- Source tree read: commit `bce7816` on branch `feat/slot-table-optimisations`, read-only. That is pull request #184, which is stacked on #161 (`feat/slot-config`). So the baseline here is #161 plus the three slot table commits of #184 (the `LookUpSlot` function and the ordered snapshot check come from #184). All line numbers refer to that commit.
- RadioLib was read from the copy in `.pio/libdeps/test_native/RadioLib` (version 7.7.1, the version pinned in `platformio.ini:13`). Claims about RadioLib are about that copy. Claims about what the chips do after a command are marked as unverified where I could not confirm them from code.

Short names used for files (each one is a link):

| Short name | File |
|---|---|
| `rl.cpp` / `rl.hpp` | `src/hardware/radiolib/radiolib_radio.cpp`, `src/hardware/radiolib/radiolib_radio.hpp` |
| `mod.hpp` | `src/hardware/radiolib/radiolib_modules/radiolib_module_base.hpp` |
| `hm.cpp` / `hm.hpp` | `src/hardware/hardware_manager.cpp`, `src/hardware/hardware_manager.hpp` |
| `ihm.hpp` | `src/types/hardware/i_hardware_manager.hpp` |
| `radio.hpp` | `src/types/radio/radio.hpp` |
| `rc.hpp` / `rc.cpp` | `src/types/configurations/radio_configuration.hpp`, `src/types/configurations/radio_configuration.cpp` |
| `pc.hpp` | `src/types/configurations/protocol_configuration.hpp` |
| `sc.hpp` | `src/types/configurations/slot_config.hpp` |
| `air.hpp` | `src/utils/lora_airtime.hpp` |
| `ns.cpp` / `ns.hpp` | `src/protocols/lora_mesh/services/network_service.cpp`, `src/protocols/lora_mesh/services/network_service.hpp` |
| `sf.cpp` | `src/protocols/lora_mesh/services/superframe_service.cpp` |
| `isf.hpp` | `src/protocols/lora_mesh/interfaces/i_superframe_service.hpp` |
| `sched.cpp` | `src/protocols/lora_mesh/services/slot_scheduler.cpp` |
| `plan.cpp` | `src/protocols/lora_mesh/services/slot_plan.cpp` |
| `sub.cpp` | `src/protocols/lora_mesh/services/subslot_scheduler.cpp` |
| `budget.hpp` | `src/protocols/lora_mesh/services/slot_tx_budget.hpp` |
| `sbs.cpp` | `src/protocols/lora_mesh/services/sync_beacon_service.cpp` |
| `sbh.cpp` / `sbh.hpp` | `src/types/messages/loramesher/sync_beacon_header.cpp`, `src/types/messages/loramesher/sync_beacon_header.hpp` |
| `rm.cpp` / `rm.hpp` | `src/protocols/lora_mesh/services/reliable_messaging.cpp`, `src/protocols/lora_mesh/services/reliable_messaging.hpp` |
| `mq.cpp` | `src/protocols/lora_mesh/services/message_queue_service.cpp` |
| `lmp.cpp` / `lmp.hpp` | `src/protocols/lora_mesh_protocol.cpp`, `src/protocols/lora_mesh_protocol.hpp` |
| `nnr.cpp` / `nnr.hpp` | `src/types/protocols/lora_mesh/network_node_route.cpp`, `src/types/protocols/lora_mesh/network_node_route.hpp` |
| `rs.hpp` / `rsc.cpp` | `src/types/storage/resume_snapshot.hpp`, `src/types/storage/resume_snapshot_codec.cpp` |
| `snap.hpp` | `src/types/storage/network_snapshot.hpp` |
| `lm.hpp` / `lm.cpp` | `src/loramesher.hpp`, `src/loramesher.cpp` |
| `vnet.hpp` | `test/utils/network_testing_impl.hpp` |
| `fixture.hpp` | `test/protocols/lora_mesh/services/test_integration/lora_mesh_test_fixture.hpp` |
| `SPEC` | `PROTOCOL_SPEC.md` |

Classification used everywhere below:

- **P** (already parameterised): the code takes the value as an argument, or reads a live value that already changes at run time. Nothing to do, or only a call site.
- **N** (needs a parameter): the code reads one global or member. The fix is mechanical: pass a rate or profile identifier.
- **R** (needs a redesign): the assumption is built into the arithmetic, the wire format or the control flow.

---

## 0. The three findings that frame everything else

**0.1 There is no run-time path to the radio configuration.** The configuration goes into the hardware once, in `HardwareManager::Start()` (`hm.cpp:51`). The radio interface has setters (`radio.hpp:82-138`), and `RadioLibRadio` implements them (`rl.cpp:365-440`), but nothing in the protocol calls them. A search of `src/` for callers finds only the classes that define them. The hardware manager interface exposes no setter at all (`ihm.hpp:77-287`). `HardwareManager::updateRadioConfig()` only stores the value (`hm.cpp:178-185`). The setters have never been exercised on hardware by this protocol, and reading them shows defects that would appear on first use (section 1.5).

**0.2 There is no large object support.** A frame carries at most 255 payload bytes because the base header has a one byte length (`base_message.hpp:39-40`, `base_header.hpp:154-159`). The word "fragment" appears in `src/` only for routing table slices (`ns.cpp:1370`). `SendData` rejects anything above `max_packet_size` (`ns.cpp:2439-2452`), and so do the reliable and group paths (`rm.cpp:469-475`, `rm.cpp:528-536`, `rm.cpp:171-176`). A data slot sends one frame (`lmp.cpp:1412-1438`: one `ExtractMessageOfType`, one `SendMessage`). The TX queue holds 10 frames per slot type (`lmp.cpp:1896`, `mq.cpp:37-48`) and the reliable layer tracks 8 pending messages (`reliable_delivery.hpp:153`). So an application that wants to send 50 kB today must cut it into pieces of at most 227 bytes at SF7 (242 minus 6 base, 4 data and 5 reliable prefix bytes, `SPEC:2911`), pace them at the number of data slots it owns per superframe (2 by default, `sc.hpp:44`), and reassemble and order them itself. A bulk mode with no transfer service on top only helps applications that already do this.

**0.3 The duty cycle target, and only that, bounds the throughput today.** The Network Manager sizes the superframe so that its own airtime stays under `target_duty_cycle` (`plan.cpp:57-71`, default 1 % at `sc.hpp:54`). Its airtime is one beacon, one routing frame and `default_data_slots` full frames (`ns.cpp:1744-1755`). More data slots give a proportionally longer superframe, so the bytes per second of a node do not move. My arithmetic with the code's formulas, for 5 nodes at depth 0 and defaults (not measured):

| Whole network at | ToA of a full frame | Slot | Superframe | Goodput per node | 50 kB, one hop |
|---|---|---|---|---|---|
| SF7 / 125 kHz | 379 ms (242 B) | 500 ms | about 92 s | about 5 B/s | about 2.8 h |
| SF7 / 250 kHz | 200 ms (255 B) | 300 ms | about 48 s | about 10 B/s | about 1.4 h |
| SF7 / 500 kHz | 100 ms (255 B) | 200 ms | about 24 s | about 20 B/s | about 42 min |
| SF9 / 125 kHz | 615 ms (115 B) | 750 ms | about 175 s | about 1.1 B/s | about 12 h |
| SF12 / 125 kHz | 2466 ms (51 B) | 2600 ms | about 874 s | about 0.1 B/s | about 7 days |

Consequences for the design question:

- A faster rate helps because it carries more bytes per second of airtime. It is the only lever on the LoRa side besides the legal duty cycle itself.
- A network that already runs SF7 at 125 kHz can gain a factor of 4 at most through bandwidth. SF6 is no option on a mixed fleet: RadioLib puts the SX127x into implicit header mode for SF6 (`SX1278.cpp:617-622` in the RadioLib copy), and the frame format relies on the explicit header.
- A network that runs SF10 to SF12 has a large theoretical gain, and it runs that slow because its links need it. A fast rate does not reach those links.
- A 1 MB firmware image at 1 % duty cycle is about 20 times the 50 kB row. No arrangement of slots makes that practical on LoRa. This is where the ESP32 WiFi or BLE radio wins by orders of magnitude.

---

## 1. The radio path

### 1.1 How a configuration reaches the hardware

1. The application builds a `RadioConfig` (`rc.hpp:28-312`): type, frequency, spreading factor, bandwidth, coding rate, power, sync word, CRC, preamble length, TCXO voltage, current limit. The constructor validates and throws (`rc.cpp:8-26`). Every example does this once in `setup()` (for instance `examples/simple_example/src/main.cpp:175-196`) and hands it to the builder (`lm.hpp:559-561`).
2. `LoraMesher::InitializeProtocol()` creates the `HardwareManager` with that configuration (`lm.cpp:56`). The manager copies it into `radio_config_` (`hm.cpp:13-17`).
3. `HardwareManager::InitializeRadioModule()` creates the `RadioLibRadio` and calls `Configure()` (`hm.cpp:198-217`). `Configure()` creates the receive queue and the radio event task, creates the chip module, stores the configuration in `current_config_` and suspends the task (`rl.cpp:65-107`). No SPI yet.
4. `HardwareManager::Start()` calls `radio_->Begin(radio_config_)` and then `StartReceive()` (`hm.cpp:39-63`). `Begin()` stores the configuration again, calls the module's `Begin()`, fills the time on air cache and checks it against the Semtech formula (`rl.cpp:109-133`).
5. The module `Begin()` (`mod.hpp:54-94`) creates a new RadioLib `Module` and chip object (`mod.hpp:370-388`), calls the chip family `begin()` with frequency, bandwidth, SF, CR, sync word, power, preamble (`mod.hpp:415-422` for SX126x, `mod.hpp:451-457` for SX127x), applies the bandwidth a second time so that RadioLib recomputes the low data rate optimisation (`mod.hpp:69-74`), sets the current limit (`mod.hpp:76-85`) and the CRC (`mod.hpp:87-90`).

### 1.2 When it is applied, and whether it can change at run time

- Applied exactly once per `Start()`. `Start()` returns early when already running (`hm.cpp:45-47`).
- Three things look like a run-time path and none of them is one today:
  - `IRadio` setters for frequency, SF, bandwidth, CR, power, sync word, CRC, preamble (`radio.hpp:82-138`, implemented at `rl.cpp:365-440`, forwarded to RadioLib at `mod.hpp:144-226`). No caller in `src/` outside the radio classes.
  - `HardwareManager::updateRadioConfig()` stores the new value and does nothing else (`hm.cpp:178-185`). It would take effect on a later `Stop()` then `Start()`. That path builds a new RadioLib object and runs the full chip `begin()`, which resets and recalibrates the chip. The public `LoraMesher` class has no method that reaches it (`lm.hpp` has only `withRadioConfig` on the builder, line 559).
  - `IHardwareManager::getSpreadingFactor()` and `getBandwidth()` exist (`ihm.hpp:275-286`), are implemented from the stored start value (`hm.hpp:130-134`) and are read once, in `LoRaMeshProtocol::Configure()`, to clamp the packet size (`lmp.cpp:272-286`). The interface default returns SF7 and 125 kHz when a mock does not override it (`ihm.hpp:275`, `ihm.hpp:286`).
- So: there is an API at the lowest layer, there is none at the layer the protocol uses, and nothing changes the configuration after start.

### 1.3 What state the radio is in when the protocol runs

The radio is rarely idle, which matters for any reconfiguration.

- `RadioLibRadio::Send()` takes the radio mutex, clears the receive action, calls the module `Send()` and then calls `Sleep()` (`rl.cpp:174-208`). The module `Send()` is RadioLib's blocking `transmit()` (`mod.hpp:101`), which polls the interrupt pin until the frame is out (`SX126x.cpp:212-262` in the RadioLib copy). The mutex is held for the whole time on air. After every transmission the chip is put to sleep.
- The protocol task then decides the next state when it processes the "transmitted" event: receive when the slot is a listening window, sleep otherwise (`lmp.cpp:1301-1322`). The same decision follows every reception (`lmp.cpp:1283-1300`).
- Every slot transition sets the state again: receive for RX, CONTROL_RX, SYNC_BEACON_RX and discovery slots (`lmp.cpp:1569`, `1602`, `1623`, `1648`), sleep for SLEEP slots (`lmp.cpp:1716`).
- `StartReceive()` wakes the chip with `Standby()` when the tracked state is sleep (`rl.cpp:227-232`), installs the interrupt action and starts continuous receive (`rl.cpp:241-254`). It returns at once when the tracked state is already receive (`rl.cpp:216-220`).

A node therefore moves sleep, standby, receive, transmit, sleep many times per superframe, and a reconfiguration has to slot into that cycle.

### 1.4 Thread safety

Tasks that touch the radio: the protocol task (slot transitions, sends, state changes), the radio event task (`RadioLibRadio::ProcessEvents`, `rl.cpp:603-628`), and whatever thread calls `Start()` and `Stop()`. The superframe update task only posts slot transitions to a queue (`lmp.cpp:238-244`).

- All setters, `Send`, `StartReceive`, `Sleep` and the receive handler take `radio_mutex_` (`rl.cpp:66`, `178`, `211`, `268`, `366`, `372`, `522`). A setter called from the protocol task is serialised against the receive handler. That part is sound.
- `getTimeOnAir()` reads `toa_cache_ms_` with no lock (`rl.cpp:359-363`). `RefreshToACache()` rewrites the 256 entries under the lock (`rl.cpp:630-635`). With run-time setters, the protocol task or another reader can see a table that is half old and half new. Today the table is written once before the protocol starts, so the race is latent.
- A frame whose "receive done" interrupt is pending when the configuration changes is read after the change. Its sync arithmetic would then use the new time on air table (section 4.3). There is no tag on a radio event that says which configuration received it (`radio_event.hpp:54` stores only a timestamp, RSSI and SNR).
- `StartReceive()` and `Sleep()` suspend and resume the radio event task around SPI work (`rl.cpp:222-225`, `278-281`). The setters do not. The comment at `rl.cpp:597-599` records a past deadlock from suspending that task in the middle of an SPI transfer. Any new reconfiguration function has to follow the same discipline.

### 1.5 What a reconfiguration costs in code terms today

Calling `setSpreadingFactor`, `setBandwidth`, `setCodingRate`, `setFrequency` in sequence does this:

| Step | SX126x (SX1262, SX1268) | SX127x (SX1276, SX1278) |
|---|---|---|
| Mode before the write | RadioLib does not change the mode. `setSpreadingFactor` reads the packet type and issues `SetModulationParams` in whatever mode the chip is in (`SX126x_config.cpp:95-106`, `SX126x_commands.cpp:220-236`). | RadioLib forces standby before every write (`SX1278.cpp:601-609`, `611-631`, `633-641`, `SX127x.cpp:1076-1079`). |
| Effect on receive | Unverified. The Semtech documentation describes configuration from standby. I could not confirm from code what the chip does when the command arrives in receive. | Receive stops. Nothing restarts it. |
| Effect on the tracked state | If the chip was asleep, the first SPI transaction wakes it. `current_state_` still says sleep. | `current_state_` still says receive. A later `StartReceive()` returns at once (`rl.cpp:216-220`) and the node stays deaf until the next sleep and wake cycle. |
| Low data rate optimisation | Recomputed inside `setModulationParams` when automatic (`SX126x_commands.cpp:222-231`). | Recomputed in each setter (`SX1278.cpp:162-173`, `218-227`). |
| Frequency | A change of 20 MHz or more triggers image calibration (`SX1262.cpp:183-186`, threshold at `SX126x_commands.h:119`). Smaller steps are one command. | Three register writes after forcing standby (`SX127x.cpp:1073-1090`). |
| Blocking delays in RadioLib | None in the setters. `sleep()` has a 1 ms delay (`SX126x_commands.cpp:62`). | None in the setters. `sleep()` has a 1 ms delay (`SX127x.cpp:290`). |
| Time on air cache | Each of the SF, bandwidth, CR, CRC and preamble setters calls `RefreshToACache()` (`rl.cpp:375-377`, `385-387`, `395-397`, `423-425`, `436-438`). That is 256 calls of the chip's `getTimeOnAir`, and each call reads the packet type over SPI (`SX126x.cpp:810-811`). Three setters: 768 SPI reads under the mutex. | Each `getTimeOnAir` call reads the modem type and two preamble registers over SPI (`SX127x.cpp:1184-1196`). Three setters: about 2,300 SPI reads under the mutex. |
| Consistency check | `CheckTimeOnAirConsistency()` runs only in `Begin()` (`rl.cpp:130`). The setters skip it. | Same. |

Summary of this subsection:

- Receive is **not** restarted correctly after a reconfiguration. On SX127x it is silently stopped. On SX126x the tracked state can disagree with the chip.
- The reconfiguration time is dominated by the cache refresh, which is an artefact of this wrapper. `air.hpp:43-78` already computes time on air from parameters with no SPI, and the TODO at `rl.cpp:136-139` says it should become the single source. With that done, a switch is a handful of SPI commands plus the chip's own settling time, which the code cannot tell me and which must be measured.
- The two chip families differ in exactly the place that matters (standby forced or left alone), so one piece of reconfiguration code needs both behaviours handled and tested on both.
- The spec already hints at the cost: "SX126x/SX127x radios need setup time for frequency, spreading factor, and RX configuration" is the stated reason for the TX guard time (`SPEC:1824`).

### 1.6 Assumptions in the radio layer

| Id | Where | What it assumes | Class |
|---|---|---|---|
| R1 | `rl.hpp:369`, `rl.cpp:99`, `rl.cpp:116` | One `current_config_` member, set at `Configure` and `Begin` | N |
| R2 | `rl.hpp:390`, `rl.cpp:359-363`, `rl.cpp:630-635` | One 256 entry time on air table, filled from the chip over SPI, read with no lock | R (small: per profile tables computed with `air.hpp`) |
| R3 | `radio.hpp:271`, `ihm.hpp:221`, `hm.cpp:147-153` | `getTimeOnAir(length)` has no rate argument | N |
| R4 | `hm.cpp:13-17`, `hm.hpp:130-134`, `hm.cpp:178-185` | One stored `radio_config_`. SF and bandwidth getters return the start value | N |
| R5 | `rl.cpp:365-440`, `rl.cpp:216-220`, `rl.cpp:227-239` | Setters do not manage the mode or the tracked state. `StartReceive` trusts the tracked state | R (small: one atomic "apply profile" that goes to standby, writes, restores the previous mode) |
| R6 | `air.hpp:18-25`, `air.hpp:43-78` | Time on air and LDRO from explicit parameters | P |
| R7 | `rc.cpp:125-159` | Packet size cap from SF and bandwidth arguments | P |
| R8 | `mod.hpp:54-94` | `Begin` is the only place that applies a full configuration. It rebuilds the RadioLib objects | P for start, unusable as a fast switch |

---

## 2. Every place where timing is computed from THE radio configuration

### 2.1 Time on air

| Id | File, function, lines | What it computes | Source of the configuration | Class |
|---|---|---|---|---|
| T1 | `ns.cpp:1735-1742` `CalculateTimeOnAir(size)` | ToA of a frame of that size. Fallback of 10 ms per byte when there is no hardware manager | `hardware_manager_->getTimeOnAir(size)`, one table | N |
| T2 | `lmp.cpp:1385` in `CanFitInSlot` | ToA of the frame about to be sent | `hardware_->getTimeOnAir` | N |
| T3 | `lmp.cpp:1465` in `TrySendSubslottedMessage` | ToA of the discovery or forwarded beacon frame | `hardware_->getTimeOnAir` | N |
| T4 | `ns.cpp:1557-1560` in `PerformTimingSynchronization` | ToA of the received beacon, subtracted to find the manager's superframe start | `CalculateTimeOnAir(beacon size)`, the node's own current table | N, and a decision (section 4.3) |
| T5 | `ns.cpp:1744-1755` `CalculateNMTxTimeMs` | Manager airtime per superframe: beacon, routing frame, `nm_data_slots` full frames | `CalculateTimeOnAir` three times, one rate for all | N |
| T6 | `ns.cpp:1345-1349` in `ComputeBroadcastSliceCapacity` | ToA of a routing slice of `cap` entries | `CalculateTimeOnAir` | N (unchanged if control stays at the base rate) |
| T7 | `air.hpp:43-78` | The formula itself | arguments | P |
| T8 | `rl.cpp:135-172` | Check of the chip's ToA against the formula at 16, 32 and 48 bytes | `current_config_` | N |

### 2.2 Slot duration and superframe length

| Id | File, function, lines | What it computes | Source | Class |
|---|---|---|---|---|
| T9 | `ns.cpp:1757-1771` `CalculateMinSlotDuration` | `ceil50(ToA(max_packet_size) + guard + 50)` | `config_.max_packet_size`, `config_.guard_time_ms`, T1 | N |
| T10 | `ns.cpp:1504-1519` in `CreateNetwork` | Applies T9 once when the network is created | T9 | R for a mode change: the manager has no code path that changes the slot duration later. `notify_superframe` passes 0 for the duration (`ns.cpp:171-178`), which `UpdateSuperframeConfig` treats as "keep" (`sf.cpp:287-289`) |
| T11 | `sf.cpp:276-304` `UpdateSuperframeConfig` | Sets total slots and slot duration | arguments | P |
| T12 | `ns.cpp:1584-1586`, `1621-1625` in `PerformTimingSynchronization` | A member compares the beacon's slot count and slot duration with its own and, when they differ, stops the superframe, applies the new values and restarts | beacon | P. This is the one hook that already exists: a member follows a slot duration announced in a beacon it can hear |
| T13 | `sf.cpp:318-320`, `322-325` | Superframe duration and end as `total_slots * slot_duration_ms` | members `total_slots_`, `slot_duration_ms_` (`sf.cpp:26-27`) | P for one uniform duration, R for per band durations |
| T14 | `sf.cpp:363-411` `GetCurrentSlot` | `elapsed / slot_duration % total_slots` (line 380, also 401-409) | same members | R for per band durations |
| T15 | `sf.cpp:451-466` `GetTimeInSlot`, `sf.cpp:632-638` `GetSlotStartTime` and `GetSlotEndTime`, `sf.cpp:435-449` | `slot * slot_duration` | same | R for per band durations |
| T16 | `sf.cpp:867-925` `CalculateNextEventTimeout` | Next slot boundary as current slot start plus one slot (lines 886-888) | same | R for per band durations |
| T17 | `sf.cpp:468-582` `SynchronizeWith` | `external_slot * slot_duration` (489), superframe duration (523) | same | R for per band durations |
| T18 | `sf.cpp:119-152` `ResumeAt` | Superframes elapsed during deep sleep and the slot to resume in (134-146) | arguments from the snapshot | R for per band durations |
| T19 | `ns.cpp:1632-1637` | The manager's slot when the beacon was sent, as elapsed divided by slot duration | beacon | R for per band durations |
| T20 | `plan.cpp:28-118` `ComputeSlotPlan` | Band sizes and superframe length. Duty cycle slots from `tx_time / duty / slot_duration` (57-71), sleep floor (73-81), actual duty cycle (109-115) | `SlotPlanInput` fields | P for one duration and one rate. R when bands have different durations: the sleep fraction and the duty cycle are counted in slots |
| T21 | `sched.cpp:127-143` `ComputeBandSizes` | Fills the plan input | `host_.get_slot_duration()` (135), `host_.calculate_nm_tx_time` (139-140), both lambdas onto the superframe service and T5 (`ns.cpp:163-170`) | N |
| T22 | `sf.cpp:306-316`, `isf.hpp:105-109` | Discovery superframe: 10 slots of 1000 ms, fixed | constants | P. Independent of the radio. A decision for any design: discovery listens on one configuration only |
| T23 | `types/protocols/lora_mesh/superframe.cpp:40-64`, `227-242` | A second copy of the uniform slot arithmetic and a bit rate based slot formula | struct fields | Not reachable from the protocol as far as I could find. Only the type's tests use it. Flagged so nobody edits it by mistake |

### 2.3 Guard times, subslots and the fit check

| Id | File, function, lines | What it computes | Source | Class |
|---|---|---|---|---|
| T24 | `budget.hpp:16`, `budget.hpp:21` | 20 ms receiver processing margin, 100 ms TX start latency budget | constants in ms | P, and a decision: neither includes a radio switch |
| T25 | `budget.hpp:34-39` `FitsInSlot` | time in slot plus guard plus ToA plus margin against the slot | arguments | P |
| T26 | `lmp.cpp:1380-1410` `CanFitInSlot` | Calls T25 with the live slot duration and T2 | superframe service and hardware | N |
| T27 | `lmp.cpp:1412-1438` `TrySendGuardedMessage` | Waits `guard_time_ms` then sends one frame | `config_.getGuardTime()` (default 50 ms, `pc.hpp:221`, limits 10 to 500 at `pc.hpp:715-720`) | P for the guard. R if a slot must carry several fast frames |
| T28 | `sub.cpp:16-110` `ComputeTiming`, `sub.cpp:113-150` `ValidateConfig` | Subslot layout from slot duration, subslot count, guard and ToA. Trailing guard of 30 ms or a tenth of the slot (`sub.cpp:38`, `subslot_scheduler.hpp:52`) | arguments | P |
| T29 | `lmp.cpp:1457-1504` | Caller of T28 with the live slot duration and T3 | superframe service and hardware | N |
| T30 | `pc.hpp:437-441`, `783-790` | Subslot guard equals the TX guard. 5 subslots for beacons and for discovery | own configuration | P. Must be equal on all nodes by convention |
| T31 | `ns.cpp:1601-1617` | Skip the resync when the drift is under `guard_time / 2` | own configuration | P. See section 4.3 for why a wrong ToA table defeats it |
| T32 | `lmp.cpp:1748-1763`, `1806-1813` | Wake margin before the next active slot from `wake_up_guard` and the sleep clock allowance | own configuration, `GetTimeUntilSlot` (`lmp.cpp:1680-1684`) | P for the margins. Follows T15 for the slot start |

### 2.4 Timeouts derived from the superframe or the slot

All of these read the live superframe or slot duration at the moment they are evaluated. A uniform change of the slot duration moves every one of them at once. That makes them **P** in the mechanical sense and a list of **decisions** in the design sense, because a temporary mode with a shorter superframe shortens every timer below.

| Id | File, lines | Timer |
|---|---|---|
| T33 | `rm.cpp:287-302` | Reliable timeout `(2 * hops + 1) * superframe`, floor 500 ms (`rm.hpp:265`) |
| T34 | `rm.cpp:310-319`, `rm.hpp:267` | Maximum reliable timeout: `max_hops * 4 * superframe` |
| T35 | `rm.cpp:480`, `rm.cpp:552` | Requeue delay of one superframe |
| T36 | `rm.cpp:538-549` | Group acknowledgement window and attempt spacing |
| T37 | `rm.cpp:321-328` | Adaptive timeout from the stored path round trip time. The samples live in the routing table (`ns.cpp:141-151`) and are not tagged with a rate |
| T38 | `ns.cpp:3076-3083`, `ns.hpp:1634` | Join timeout: 13 superframes |
| T39 | `sf.cpp:342-361` | Discovery timeout: 3 superframes of the current layout plus jitter |
| T40 | `ns.cpp:2954-2963`, `ns.cpp:4160-4167` | Election claim window: 2 slots |
| T41 | `ns.cpp:4016-4024`, `ns.hpp:65-73` | Election listen window: at least 5 s, else 2 superframes plus 4 per extra hop |
| T42 | `ns.cpp:759-789`, `ns.hpp:1664-1667` | Warm restart waits: 150 % of the saved superframe for a manager, 4 superframes per hop for a member |
| T43 | `ns.cpp:1006-1018` | Sleep hold for a relayed join: 2 superframes |
| T44 | `ns.cpp:1020-1027`, `3166-3172`, `3540-3543` | "Beacon belongs to this superframe" window: half a superframe |
| T45 | `ns.cpp:204-207`, `ns.hpp:84` | Direct reception window: 3 superframes |
| T46 | `ns.cpp:303-321`, `ns.hpp:80` | Route and node aging: at least 3 rotations of the routing broadcast, each rotation a number of superframes that depends on the slice capacity (T6) |
| T47 | `lmp.cpp:520-524`, `lmp.hpp:832-834` | Stop timeout: 3 slots, at least 5 s |
| T48 | `ns.cpp:958-964` | Sleep clock sample rejected when awake for more than half a superframe |

Fixed in milliseconds and independent of the rate: route cleanup every 60 s (`ns.hpp:75`), hello, route and node timeouts of 60, 180 and 300 s (`lmp.cpp:1885-1887`), protocol queue wait of 100 ms (`lmp.hpp:825`), superframe update interval of 20 ms (`lmp.cpp:1899`).

### 2.5 Packet size

| Id | File, lines | What it assumes | Class |
|---|---|---|---|
| T49 | `lmp.cpp:269-286`, `pc.hpp:332-335` | `max_packet_size` is clamped once, at configuration, to the cap for the start SF and bandwidth | N |
| T50 | `ns.cpp:2439-2452`, `rm.cpp:469-475`, `rm.cpp:528-536`, `rm.cpp:171-176`, `ns.cpp:1328-1336` | One `max_packet_size` is the MTU for data, reliable data, group data and routing slices | N, with a decision: a fast data band has a different sensible MTU from the control band |
| T51 | `SPEC:2890-2913` | The specification states one SF derived MTU per network | documentation |

### 2.6 Duty cycle

There is **no duty cycle accounting at run time**. A search of `src/` for "duty" finds only the planning value: the target in the slot configuration (`sc.hpp:54`, `pc.hpp:459-465`), the plan (`plan.cpp:57-71`, `109-115`) and the log lines of the scheduler (`sched.cpp:149-156`). Nothing counts the airtime a node actually used, per hour or per sub band. The plan covers the manager only and assumes every node has the same slots. A mode that gives one sender more airtime, or a second frequency in another regulatory sub band, has no existing counter to extend. It would have to be built. Class: **R** (new component).

---

## 3. Wire formats and stored structures

### 3.1 What is on the wire

| Id | Structure | Fields that carry or imply the configuration | Evidence |
|---|---|---|---|
| W1 | Base header, 6 bytes | Destination, source, type, payload length. No version, no flags, no rate | `base_header.hpp:154-159` |
| W2 | Sync beacon, 21 bytes | `network_id` (2), `total_slots` (2), `slot_duration_ms` (2), `network_manager` (2), `hop_count` (1), `propagation_delay_ms` (4), `max_hops` (1), `node_count` (1). The slot duration is 16 bits, so at most 65.5 s | `sbh.cpp:100-107`, `sbh.hpp:166-174`, `sbs.cpp:69-80` |
| W3 | Join request | Requested slots, next hop, sponsor, hop count. No timing, no radio | `join_request_header.hpp:124-127` |
| W4 | Join response | Network id, allocated slots, status, next hop, target, control slot index. No timing, no radio | `join_response_header.hpp:144-149` |
| W5 | Routing table header and entry | Header: manager, version, count, capabilities, data slots, control slot index. Entry, 9 bytes: destination, hops, link quality, allocated slots, capabilities, control slot index, reception quality, next hop. One quality value per neighbour, no rate | `routing_table_header.hpp:127-132`, `routing_table_entry.hpp:66-73` |
| W6 | Data header | Next hop, TTL, sequence. No rate | `data_header.hpp:102-104` |
| W7 | `config_hash` | **Absent.** A search of `src/` finds no such field. It exists only as an open proposal (the wire versioning note in this folder) | grep |

There is no slot map on the wire. Every node rebuilds the slot table locally from the beacon and from rules (`sched.cpp:197-279`): sync slots first, one per hop layer, then one control slot per node, then the data band where data slot `k` belongs to control index `k / default_data_slots` (`sched.cpp:249-263`), then sleep, then discovery at the end. This matters in two ways. A band is a contiguous range of slot numbers, so "the data band" is easy to identify by position. And the rules read values that every node must have configured identically (next subsection).

### 3.2 What a node learns from the beacon and what it assumes from its own configuration

Learned from the beacon (`ns.cpp:1572-1574`, `3219-3283`): network id, manager address, number of slots, slot duration, network depth, node count, and the time since the superframe start at the moment of transmission (the propagation delay field, written just before sending, `sbs.cpp:24-44`).

Assumed from its own configuration, and required to match by convention only:

- The whole radio configuration: frequency, SF, bandwidth, coding rate, sync word, preamble length, CRC. A node with another value hears nothing, and nothing detects the mismatch.
- The time on air of the beacon, which the receiver subtracts from its reception time (`ns.cpp:1557-1560`). It comes from the receiver's own table.
- `guard_time_ms`: used by the sender as a delay (`lmp.cpp:1432-1434`) and by everyone for the subslot layout (`pc.hpp:437-441`) and the drift threshold (`ns.cpp:1603`).
- The slot layout parameters `default_data_slots`, `discovery_slots_per_hop`, `max_data_slots`, `max_network_nodes` (`sc.hpp:42-61`, with the comment at line 40 that all nodes must use the same values).
- The subslot counts (`pc.hpp:783-790`).
- `max_packet_size`, which sets how many routing entries fit in a slice (`ns.cpp:1328-1353`) and so the rotation period used for route aging.

So the beacon already carries the two timing values a temporary mode would change (slot count and slot duration), and carries nothing about the radio.

### 3.3 Stored structures

| Id | Structure | Fields that carry or imply the configuration | Evidence |
|---|---|---|---|
| W8 | Warm restart snapshot (format version 1) | `superframe_duration_ms`, used to size the waits after a restart | `snap.hpp:39-64`, `snapshot_codec.cpp:79`, `114`, `ns.cpp:759-789` |
| W9 | Deep sleep resume snapshot (format version 5) | `slot_duration_ms`, `total_slots`, superframe start, the full slot table, routes with their link statistics, pending reliable messages with their timeouts in ms | `rs.hpp:28-53`, `61-92`, `98-104`, `154-190`, `rsc.cpp:505`, `602`, `resume_snapshot_codec.hpp:79` |
| W10 | Consistency check on resume | `total_slots * slot_duration_ms` must equal the saved superframe duration | `rsc.cpp:401-403` |
| W11 | Slot table entry | Slot number, type, target address. No rate, no channel | `slot_allocation.hpp:43-45`, `sched.cpp:206-210` |
| W12 | Link statistics | Delivery counters, a smoothed quality, the last RSSI and the last SNR. One set per neighbour | `nnr.hpp:36-70`, `nnr.cpp:63-111` |

Neither snapshot stores the radio configuration. After a deep sleep the ESP32 restarts and applies the configuration from `setup()`, which is the base one. The saved slot duration and slot table are whatever was in force when it went to sleep (`lmp.cpp:1837-1841`, restored at `lmp.cpp:899-901` and `ns.cpp:885-892`). A node that sleeps in one mode and wakes in another has a base radio and a stale schedule.

---

## 4. Per protocol function: what breaks or needs a decision

### 4.1 Slot table construction and lookup

- Construction is local and rule based (`sched.cpp:197-279`). A per band rate needs no new table content: the type of a slot already tells its band. A per link rate or per slot channel needs new fields in `SlotAllocation` (W11), in the resume snapshot (W9) and a way for the receiver of a slot to know the sender's rate. That is new wire content in the routing entry (W5) or the join response (W4).
- `FindDataSlotOwner` picks which data slots a node listens to from direct reception at any time in the last three superframes (`sched.cpp:165-195`, `ns.cpp:204-207`). "Heard" means heard at the control rate. A node would open data receive slots for a neighbour it can hear at the base rate and cannot decode at the fast one.
- Lookup by slot number (`sched.cpp:72-88`) is unaffected.
- Decision needed for any scope: who may change the rate of a band, and from which superframe. Today every layout change is taken from the beacon and applied at the next rebuild (`ns.cpp:3281-3283`, `3380-3386`).

### 4.2 The slot timer and the transition code

- The timer assumes equal slots (T13 to T19). A band with shorter slots needs a table of cumulative offsets in place of a multiplication, in eight functions of the superframe service and one in the network service. This is the core of the "enormous change" fear for scope M and L, and it is real: `sf.cpp` is 1,001 lines and close to half of it is this arithmetic.
- The transition code (`lmp.cpp:1336-1369`, `1506-1665`) sets the radio state from the slot type on every transition. A per band rate adds "ensure the profile for this slot type" before each state change. The switch has to finish before the first sender's guard time expires (50 ms by default) and before the 100 ms start latency budget (T24). The transition is already delivered through two queues and a 20 ms polling task (`lmp.cpp:238-244`, `lmp.cpp:1899`), and the code comments put 20 ms of detection latency in the slot margin (`ns.cpp:1763-1766`).
- A slot transition is processed by the protocol task, which also blocks for the guard time and for the whole transmission (`lmp.cpp:1432-1437`, `mod.hpp:101`). Transitions queue up behind a transmission and are drained afterwards (`lmp.cpp:1153-1165`). A radio switch that belongs to a boundary can therefore run late when the previous slot was a transmit slot.
- With equal slot durations and a fast data band, a data slot is mostly empty airtime. Filling it means sending several frames per slot, which changes `TrySendGuardedMessage` from one frame to a loop (T27) and makes the blocking transmit matter.

### 4.3 Sync and resync

- The offset estimate is `reception_time - propagation_delay - ToA(beacon)` (`ns.cpp:1556-1560`). The time on air comes from the receiver's single table (T4). A 21 byte beacon is about 57 ms on air at SF7 and 125 kHz and about 185 ms at SF9 (my arithmetic). If the table in force when the beacon is processed belongs to another rate, the estimate is off by the difference. Anything above `guard_time / 2` (25 ms) defeats the "small drift, skip the resync" shortcut (`ns.cpp:1601-1617`), so every beacon would trigger a full stop, synchronise and start (`ns.cpp:1620-1676`), which truncates the active slot each time. The comment at `ns.cpp:1580-1583` calls that cycle disruptive.
- Decision: the beacon rate must be fixed per network, or the radio event must carry the profile that received the frame. The second is a change to `RadioEvent` and to everything that creates one.
- The forwarded beacon is sent in a subslot of the next sync slot, with its own time on air lookup (`lmp.cpp:1465-1468`). Same table problem.
- The sleep clock calibration takes its samples from the drift measured at each beacon (`ns.cpp:1590-1599`, `945-979`). A systematic offset from a wrong time on air would be learned as clock error.
- A change of slot duration is applied by a member as a hard restart of the superframe (T12). With a mode announced by the manager, all members that heard the beacon do that in the same superframe. A member that did not hear it keeps the old layout (section 4.14).

### 4.4 Subslots and discovery

- The subslot layout is already a pure function of slot duration, count, guard and time on air (T28). It follows a slot duration change without code changes.
- Discovery is the hard part. A node in discovery listens continuously on its one configuration, with a fixed layout of 10 slots of 1000 ms (T22), and gives up after about 30 s plus jitter (T39), plus the warm restart extension when it has one. If no beacon is on the air at the base rate during that time, a node allowed to become manager creates its own network (the state machine in `lmp.cpp:1043-1054`, `1193-1200`). Any design in which the whole network leaves the base rate for longer than that produces a second network whenever a node boots or reboots meanwhile.

### 4.5 Join

- The joiner learns the timing from the first beacon it hears, switches to the joining layout (`sched.cpp:439-531`) and sends its request in a discovery slot. Request and response carry no radio information (W3, W4).
- Decisions: the rate of the discovery band (it has to be the rate a stranger listens on), whether a join is answered during a bulk mode, and how a node that joined during the mode learns that the mode exists and when it ends.
- The join timeout is 13 superframes (T38). A mode that shortens the superframe shortens it.

### 4.6 Routing table exchange and link quality

- Routing frames go in control slots. If control stays at the base rate, the exchange itself is untouched, including the slice capacity (T6).
- **There are no RSSI or SNR thresholds in the code.** RSSI and SNR are stored as the last sample per neighbour (`nnr.cpp:102-103`), saved in the resume snapshot (`rsc.cpp:78-79`), and reported to the application (`lm.cpp:483-484`). No decision reads them. The specification mentions a `MIN_SPONSOR_QUALITY` test (`SPEC:2638`) that I did not find in `src/`.
- Link quality is a delivery ratio of the routing broadcasts: each expected broadcast that is missed decays a smoothed value, each one received raises it (`nnr.cpp:77-111`). The thresholds are in units of that value or of consecutive misses: 10 misses to deactivate (`distance_vector_routing_table.hpp:259`), 2 receptions to reactivate (`:263`), a reactivation quality of 64 (`:267`), a provisional quality of 64 below 3 samples (`nnr.hpp:36-38`).
- What this means for a second rate: the route metric measures the link at the control rate and says nothing about the same link at a faster rate. Each step down in spreading factor needs roughly 2.5 dB more signal, and each doubling of bandwidth 3 dB. A route chosen on control traffic can be useless in a fast data band. The code has no margin estimate to gate on. Building one needs an averaged SNR per neighbour (only the last sample exists), a table of demodulation floors per rate, and a rule. That is new routing state, and for scope L new wire content.
- Scope S makes it worse in one specific way: if control frames also move to the fast rate, marginal neighbours stop being heard, their quality decays, routes flip, and after the mode ends everything has to converge again.

### 4.7 Reliable delivery

- Timeouts are computed when a message is submitted and then stored in the pending entry (`rm.cpp:477-488`, saved fields at `rs.hpp:162-166`). A message submitted before a mode change keeps timeouts from the old superframe length. Too long is slow. Too short produces duplicate transmissions, which the receive window suppresses (`delivery_windows.hpp:44-45`), at the price of airtime.
- The adaptive timeout learns the round trip time per destination (T37). Samples from two modes mix in one estimate.
- The window is 32 sequence numbers per stream and 8 pending messages in total (`delivery_windows.hpp:45`, `reliable_delivery.hpp:153`). A bulk sender is limited by the 8 long before the airtime.
- Acknowledgements travel in the sender's own data slots as ordinary frames in the TX queue (`rm.cpp:397`). In a fast data band the acknowledgement is at the fast rate too. On an asymmetric link the data may arrive and the acknowledgement may be lost.

### 4.8 Fragmentation and large objects

None exists (section 0.2). Every scope below needs a transfer service on top to be useful for images or firmware: segmentation, a selective acknowledgement scheme that does not spend one acknowledgement frame per data frame, resume after interruption, an integrity check over the whole object, and flow control against the 10 frame queue. I estimate that service at 600 to 1,000 lines of source and as many lines of tests, independent of the radio question, and it is the same work for all three scopes.

### 4.9 The TX queue

- There is one queue per slot type (`mq.cpp:20-58`). Data, broadcast, group, reliable frames and acknowledgements all go to the `TX` queue (`ns.cpp:2412`, `2488`, `2655`, `2678`, `rm.cpp:197`, `282`, `397`, `635`). Routing frames go to `CONTROL_TX` (`ns.cpp:466`). Join and election frames go to `DISCOVERY_TX` (`ns.cpp:1831`, `2234`, `3693`, `3779`, `3858`, `4087`). So "which rate was this frame built for" has a clean answer when the rate is a property of the band: the queue tells it.
- A queued frame was size checked against the MTU in force when it was queued (T50). If the mode changes and the frame no longer fits a slot, `CanFitInSlot` refuses it (`lmp.cpp:1391-1395`) and `TrySendGuardedMessage` puts it back at the end of the queue (`lmp.cpp:1420-1430`). Nothing ever drops it. It consumes one slot each time it reaches the front, for ever. Any mode change needs a rule for frames already queued.
- Broadcast and group floods are in the same queue as unicast data. In a fast data band they reach fewer neighbours than the routing layer believes they do.
- A queue of 10 frames is about 2.3 kB at SF7. A bulk sender needs back pressure towards the application. The API has `GetTxQueueSize` (`lmp.cpp:2053-2056`) and a wait helper for the next data slot (`lmp.cpp:1981-2008`), and no "space available" callback.

### 4.10 Duty cycle accounting

Nothing to break because nothing exists at run time (section 2.6). The planning formula uses one rate for all three kinds of manager transmissions (T5). With two rates it needs two time on air sources. With a bulk sender that gets more airtime than the manager, the plan no longer bounds the worst node, and a real counter per node is needed. With a second frequency in another sub band, the counter must be per sub band.

### 4.11 Sleep scheduling

- Light sleep: the node sleeps through a run of SLEEP slots until `wake margin` before the next active slot (`lmp.cpp:1714-1795`). The time to that slot comes from the uniform arithmetic (T15). It follows a uniform slot duration change automatically.
- Deep sleep: the snapshot freezes slot duration, slot count and the slot table (W9). A member only deep sleeps when it will listen to a beacon before it transmits (`lmp.cpp:1815-1818`, `1686-1712`) and stays receive only until a beacon confirms the schedule (`lmp.cpp:1523-1542`). That design saves it here: a node that wakes into a mode it does not know will listen and not transmit. It will listen at the base rate, though. If the beacon is at another rate it hears nothing, counts missed beacons and ends in fault recovery (section 4.12).
- Decision for scope S: forbid deep sleep while a mode is announced or active. `GetSleepHold` and `GetDeepSleepBlocker` are the existing places for that (`ns.cpp:905-923`, `981-1004`).
- Low power nodes are the ones that would pay for a second rate without using it: two extra radio switches per superframe at the band edges, on nodes that today wake for a beacon and a control slot.

### 4.12 The manager election

- A member that misses 5 beacons in a row enters fault recovery and starts an election backoff (`ns.cpp:3551-3557`, `ns.hpp:50-51`). The backoff is at least 5 s, else a few superframes (T41). The winner creates a network at whatever configuration it has.
- Network merge is disabled in this code (`ns.hpp:53-56`). Two networks that form this way stay apart until nodes fall back to discovery and happen to hear the other one.
- So every node that cannot follow a mode change (missed the announcement, asleep, out of range at the fast rate, old firmware) is, five superframes later, a candidate manager of a rival network on the base configuration. At SF7 and 125 kHz with defaults, five superframes are several minutes. With a shorter superframe in the fast mode on the other side, the two populations do not even agree on how long five superframes are.
- The election frames go in discovery slots (`ns.cpp:4087`), so the rate of the discovery band decides who can take part in an election.

### 4.13 Persistence

- Warm restart: the saved superframe duration sizes the waiting times (T42). A restart during a mode uses the mode's duration for a network that will have returned to the base one, or the reverse.
- Resume: section 4.11. The resume codec version is 5 and rises with every layout change (`resume_snapshot_codec.hpp:79`). The RTC store holds 4096 bytes (`rtc_state_store.hpp:36`), and #161 already raised the slot table to 512 entries.
- Decision for S: store the mode and its end, or refuse to sleep. For M and L the snapshot must carry the per band or per slot rate.

### 4.14 A node that missed the mode change

This is the case every design document underestimates, so it gets its own heading. With the code as it is, a member that does not hear the announcing beacon does the following, in order:

1. Keeps its slot table and its radio configuration. It transmits in what it believes are its control and data slots. If the rest of the network changed slot duration, those transmissions land at arbitrary positions of the new schedule. If the rest changed rate or frequency, nobody decodes them and they are interference at most.
2. After 2 superframes without a beacon it widens its beacon listening (`ns.cpp:3558-3561`, `sched.cpp:533-551`).
3. After 5 it enters fault recovery and an election (section 4.12).

The only robust protections are a beacon that never leaves the base configuration, or a bounded mode lifetime that every node knew **before** the switch. The second needs the announcement to be repeated over several superframes before the switch, which delays every bulk transfer by that long.

### 4.15 Application API and callbacks

- The API exposes timing in units the application can cache: `GetSuperframeDuration`, `GetTimeUntilNextDataSlot`, `GetDataSlotsPerSuperframe`, `GetSlotDuration` (`lmp.cpp:926-928`, `1981-2008`, `2035-2051`). The sleep callback gets a duration (`lmp.cpp:1758-1767`). Applications that computed a send period from these at start will be wrong after a mode change. There is no "timing changed" callback.
- Payload limits are discovered by a rejected send (`ns.cpp:2444-2452`). There is no getter for the current maximum payload. With two MTUs an application cannot size its pieces.
- New surface needed in any scope: request and end a bulk mode or session, observe its state, query the current payload limit, and a queue space signal.
- The routing table entry given to applications carries one RSSI and one SNR (`lm.cpp:483-484`). With several rates those need a label.

---

## 5. The test side

### 5.1 What the harness does today

- `VirtualNetwork` keeps one `RadioConfig` per node, given at registration (`vnet.hpp:227-244`, `813-824`). A transmission's time on air is computed from the **sender's** registered configuration (`vnet.hpp:348-353`). Per node time on air works, and the fixture passes each node's configuration (`fixture.hpp:197-207`, `404-409`).
- Delivery checks, in order: link active, per link loss, global loss, drop filter (`vnet.hpp:366-383`), collision with any other arrival that overlaps in time at that receiver (`vnet.hpp:677-689`), receiver transmitting during the frame (`vnet.hpp:690-695`), receiver in receive state with an empty buffer **at the end of the frame** (`vnet.hpp:1099-1108`, `1521-1526`).
- The receiver's configuration is never compared with the sender's. Two nodes at different spreading factors, bandwidths or frequencies hear each other perfectly.
- RSSI and SNR are constants, minus 65 dBm and 8 dB (`vnet.hpp:320-321`). Loss is per link and independent of the rate (`vnet.hpp:584-611`).
- The mock `Send` returns at once and sets the state to receive (`vnet.hpp:1455-1473`). The real `Send` blocks for the time on air and ends in sleep (section 1.3). The mock setters are plain gmock methods with no behaviour (`test/utils/mock_radio.hpp:28-35`). The adapter's time on air comes from a configuration copy that only `SetRadioConfig` changes (`vnet.hpp:1412-1423`, `1542`).
- There is a parameterised test that runs a three node line at each spreading factor (`test/protocols/lora_mesh/services/test_routing/spreading_factor_test.cpp:31-149`). All nodes share the factor. So "another configuration for the whole network" is covered. Two configurations in one network is not.
- The hardware wrapper tests (`test/test_hardware/radiolib_radio_test.cpp`, 699 lines, and the extended file, 542 lines) run against the mock module. They cannot see the standby and tracked state problems of section 1.5, because those live in RadioLib and in the chip.

Answer to the three questions: different airtime per frame, yes today, per node and fixed. Frames at different rates not hearing each other, no. Reconfiguration delay, no.

### 5.2 What has to be added before any implementation can be trusted

| Item | Why | Rough size |
|---|---|---|
| A current configuration per virtual radio that follows the mock setters or a new "apply profile" call, with a history so a frame is judged against the configuration during its whole airtime | Without it no multi rate test can fail | 120 to 180 lines |
| Delivery rule: frequency, SF and bandwidth of the receiver must equal the sender's from the first preamble symbol to the end, and the receiver must have been in receive for that whole interval | Models "did not hear it" and "switched too late" | 80 to 120 lines |
| Collision rule that only counts overlaps on the same frequency and SF (with an option for imperfect orthogonality) | Otherwise a fast band test reports false collisions, or hides real ones | 60 to 100 lines |
| A reconfiguration cost in virtual time, and a chip model that leaves an SX127x style radio in standby after a setter | Reproduces section 1.5 in the simulator | 80 to 120 lines |
| Transmit that occupies the sender for the time on air in virtual time | Needed as soon as a slot carries more than one frame | 60 to 100 lines |
| A signal model: SNR per link and a demodulation floor per rate, so a link can work at the base rate and fail at the fast one | The central failure of sections 4.6 and 4.12 cannot be shown without it | 200 to 350 lines for a table driven version, far more for a propagation model |
| Fixture helpers: nodes with a base and a bulk profile, assertions on "all nodes in the same mode at superframe N", a sniffer view that prints the rate of each frame | Every new test needs them | 150 to 250 lines |
| Tests of the harness itself | The existing harness has its own test files (`network_testing_impl_test.cpp`, 448 lines) | 200 to 300 lines |

Total: about 400 to 600 lines for scope S (the first four rows and the helpers), about 700 to 1,000 for M, 1,500 to 2,500 for L where the signal model has to be good enough to test rate adaptation.

Two limits no harness removes. The real settling time of both chip families and the real behaviour of an SX126x that receives `SetModulationParams` while in receive must be measured on hardware. And the Lean model in this repository proves its timing and slot results for equal slots and one airtime function (`LoRaMesher/Timing`, `LoRaMesher/Slots`). Those proofs do not carry over to a second rate and would have to be restated.

There are also simulator branches (`feature/lmsim`, `feature/fast-simulator`). I did not read them. If the team relies on them, they need the same additions.

---

## 6. Size estimates

Line counts are changed or added lines, from reading only. Treat them as plus or minus 40 %. Risk is the chance that the item causes a field failure or a redesign: low, medium, high. For scale: `src/` is 43,214 lines, and the protocol core (network service, protocol, superframe service, scheduler, routing table) is about 9,400.

Not included in any scope, and needed by all of them to move an image: the transfer service of section 4.8 (600 to 1,000 source lines, 600 to 1,000 test lines).

### 6.1 Scope S: temporary network wide bulk mode announced by the manager

Everything, beacon included, moves to a second profile for a bounded number of superframes and comes back.

| Files | Change | Lines | Risk |
|---|---|---|---|
| `radio.hpp`, `rl.cpp`, `rl.hpp`, `mod.hpp` | One atomic "apply profile": standby, write, restore mode, correct tracked state. Time on air tables per profile from `air.hpp`, no SPI refresh | 200 to 300 | Medium. Chip behaviour unverified, two families |
| `ihm.hpp`, `hm.cpp`, `hm.hpp`, `src/mocks/mock_radio.*`, `test/utils/mock_radio.hpp` | Profile aware `getTimeOnAir`, apply profile pass through | 90 to 140 | Low |
| `rc.hpp`, `rc.cpp`, `pc.hpp` | A bulk profile in the configuration, validation, MTU per profile | 120 to 200 | Low |
| `sbh.*`, `sync_beacon_message.*` | Mode identifier, countdown to the switch, lifetime. Beacon grows from 21 to about 24 bytes | 100 to 160 | High. Wire compatibility, no version field, collides with #161 and the open versioning decision |
| `ns.cpp`, `ns.hpp` | Mode state machine for manager and member, switch at a superframe boundary, new slot duration from the bulk profile (T9, T10), revert, rule for a node that hears nothing, guards on election, fault recovery, join and sleep | 350 to 550 | High |
| `sf.cpp` | A clean "change duration at this boundary" on the manager side | 20 to 40 | Medium |
| `lmp.cpp`, `lmp.hpp` | Apply the profile at the boundary, MTU per mode, purge or hold queued frames, API pass through | 120 to 180 | Medium |
| `rm.cpp` | Timeouts across a switch, MTU | 40 to 80 | Medium |
| `mq.cpp` and its interface | Remove frames that no longer fit | 30 to 50 | Low |
| `rs.hpp`, `rsc.cpp` or a sleep hold | Either store the mode or refuse deep sleep during it | 10 to 60 | Low |
| `lm.hpp`, `lm.cpp`, examples | Request, observe, payload limit getter, one example | 180 to 270 | Low |
| `SPEC`, README, MIGRATION, CHANGELOG | New sections on modes, updated beacon layout, timer table | 300 to 400 | Low |
| Test harness (section 5.2) | | 400 to 600 | Medium |
| Tests | Radio wrapper state machine, beacon codec, mode agreement, missed announcement, join during mode, election suppression, sleep, reliable across a switch | 1,200 to 2,000 | |

**Total S: about 1,100 to 1,700 source lines, 1,600 to 2,600 test and harness lines, 300 to 400 documentation lines. About 3,000 to 4,700 lines.**

The number is moderate. The risk is the point. Scope S is the only one in which the beacon leaves the base configuration, so it is the only one in which discovery (4.4), join (4.5), a node that missed the change (4.14) and the election (4.12) all fail open. The honest way to make S safe is to keep a beacon at the base rate, and that is the first step of scope M.

### 6.2 Scope M: a faster data band, beacon and control at the base rate

| Files | Change | Lines | Risk |
|---|---|---|---|
| Radio layer and hardware manager (as in S) | | 300 to 450 | Medium, and now exercised twice per superframe on every node |
| `sf.cpp`, `superframe_service.hpp`, `isf.hpp` | Either per band slot durations (T13 to T18: cumulative offsets in eight functions) or equal durations with several frames per data slot | 250 to 400 for per band durations, 0 for the equal duration variant | High for per band durations |
| `lmp.cpp`, `lmp.hpp` | Profile per slot type at each transition, receive restart, fit check per profile, a send loop for several frames per slot in the equal duration variant, late switch handling after a blocking transmit | 250 to 400 | High |
| `plan.cpp`, `slot_plan.hpp`, `sched.cpp`, `slot_scheduler.hpp` | Duty cycle and sleep floor with two rates, data slot ownership gated by fast band reachability | 150 to 250 | High |
| `ns.cpp`, `ns.hpp` | Two time on air domains, sync arithmetic pinned to the base profile, two MTUs, announcement of the data band profile, enabling and disabling the band, timers | 500 to 800 | High |
| `distance_vector_routing_table.*`, `nnr.*` | A per neighbour estimate of whether the fast band works: averaged SNR and a floor per rate, or probe counters | 150 to 300 | High. Collides with #183 and #185 |
| `rm.cpp` | Acknowledgement path at the fast rate, timeouts | 60 to 120 | Medium |
| `sbh.*`, `sync_beacon_message.*` | Data band profile identifier, and the data slot duration if bands differ | 80 to 150 | High (wire) |
| `rs.hpp`, `rsc.cpp`, `resume_snapshot_codec.hpp` | Band profile in the snapshot, version 6 | 60 to 120 | Medium |
| `pc.hpp`, `rc.*`, `sc.hpp` | Profiles, validation, MTU per band | 120 to 200 | Low |
| `lm.*`, examples | API | 150 to 250 | Low |
| Documentation | | 500 to 700 | Low |
| Test harness | | 700 to 1,000 | Medium |
| Tests | | 2,500 to 4,000 | |

**Total M: about 2,100 to 3,400 source lines, 3,200 to 5,000 test and harness lines, 500 to 700 documentation lines. About 5,800 to 9,100 lines.** The equal duration variant saves the superframe service rewrite and about 300 source lines, and moves the difficulty into the send loop.

M keeps discovery, join, sync and election on the base rate, so it fails closed where S fails open. Its own hard problem is 4.6: data sent to a neighbour that the routing layer trusts and the fast rate does not reach.

### 6.3 Scope L: per link rate and per slot channel

Everything in M, plus:

| Files | Change | Lines | Risk |
|---|---|---|---|
| `slot_allocation.*`, `sched.cpp`, `rsc.cpp` | Rate and channel per slot table entry, in memory and in the snapshot | 300 to 500 | High |
| `routing_table_entry.*`, `routing_table_message.*`, routing table | Rate per neighbour on the wire (entry grows from 9 to 10 bytes, fewer entries per slice at high SF), a rate adaptation algorithm with hysteresis | 600 to 1,000 | Very high. Collides with #183 and #185 |
| New module | Channel plan, hopping rule that all nodes derive identically, image calibration handling, regulatory sub bands | 500 to 900 | Very high |
| New module | Run time duty cycle counter per node and per sub band (none exists) | 300 to 500 | High |
| `ns.cpp`, `rm.cpp` | Broadcast and group floods when neighbours listen at different rates, acknowledgements on asymmetric rates | 200 to 400 | High |
| Join and discovery | A fixed control channel and rate that strangers can find | 150 to 300 | High |
| `RadioEvent` and all producers | The profile that received each frame | 80 to 150 | Medium |

**Total L: about 4,500 to 7,500 source lines, 6,500 to 10,500 test and harness lines, 1,000 or more documentation lines. About 12,000 to 19,000 lines.** That is a volume comparable to half of the current protocol core being touched or added. It is a new MAC version. I would not call it a feature.

### 6.4 Conflicts with open pull requests

Mapping of pull requests to branches: #161 `feat/slot-config`, #164 `fix/sync-beacon-zero-slot-duration`, #170 `fix/subslot-tx-window`, #178 `fix/clock-wraparound-superframe`, #183 `fix/routing-ghost-route`, #184 `feat/slot-table-optimisations`, #185 `refactor/process-routing-table-message`. Footprints are from `git diff --stat` against `loramesher/main`.

| PR | Touches | S | M | L |
|---|---|---|---|---|
| #161 slot configuration, 16 bit slot count, 21 byte beacon | Beacon header and message, `plan.cpp` (new), `sched.cpp` (168 lines), `ns.cpp` (74), `pc.hpp` (78), resume codec, spec (63). 18 files, 537 added | **Conflict**: beacon fields, slot duration handling in `ns.cpp` | **Conflict**: same, plus `plan.cpp` and `sched.cpp` | **Conflict**: all of it |
| #164 zero slot duration in a beacon | `ns.cpp` (12 lines in beacon validation), spec | Small textual conflict in beacon processing | Same | Same |
| #170 subslot TX window | `sub.cpp` (55), its header, `lmp.cpp` (21 in the send path) | Low | **Conflict** in the send path and the time on air lookup | **Conflict** |
| #178 tick counter wrap | `sf.cpp` (37), `ns.cpp` (8), `superframe.cpp` (5) | Low, near the same lines | **Conflict** if slot durations become per band: the same eight functions are rewritten | **Conflict** |
| #183 ghost route expiry | `distance_vector_routing_table.cpp` (24), `nnr.cpp` (3) | None | **Conflict** if a fast band reachability estimate is added to the link statistics | **Conflict** |
| #184 slot table optimisations (the commit this report read) | `sched.cpp`, its header, `lmp.cpp`, `ns.hpp`, resume codec | Low | **Conflict**: slot lookup and the saved schedule | **Conflict** |
| #185 split of `ProcessRoutingTableMessage` | `distance_vector_routing_table.cpp` rewritten (960 lines), header (246) | None | **Conflict** with any routing change | **Conflict**, the largest one |

Also open and relevant: the wire versioning decision for the beacon of the [wire versioning proposal](lm-wire-versioning-proposal.md) (type code, `max_hops`, `config_hash`, election term byte). Any multi rate field in the beacon should go through that decision once, since the beacon has no version byte today (W1, W2) and an old node cannot tell a longer beacon from a corrupt one. Another branch that would overlap: `feat/security-frame-codec` (adds bytes to every frame, so it changes every time on air above).

Recommendation on order: nothing multi rate before #161, #178 and #185 are merged or closed. All three scopes edit the same lines as those three.

---

## 7. Sceptical conclusions

### 7.1 The five things most likely to go wrong

1. **A split network.** A node that cannot follow the fast configuration (missed the announcement, asleep, a marginal link, a joiner, old firmware) counts five missed beacons and starts an election (`ns.cpp:3551-3557`). Merge is disabled (`ns.hpp:53-56`). A booting node gives up discovery after about 30 s (`sf.cpp:342-361`) and may create its own network. Scope S invites this directly. M and L invite it for any design that moves beacons or discovery.
2. **Sync breaks quietly.** The clock offset uses the receiver's one time on air table (`ns.cpp:1557-1560`). With the wrong table the offset is wrong by tens to hundreds of milliseconds, every beacon forces a superframe restart (`ns.cpp:1601-1625`), the active slot is truncated each time, and the sleep clock calibration learns the error (`ns.cpp:1590-1599`). The symptom in the field is "lossy network", with no error logged.
3. **A deaf radio after a switch.** On SX127x every RadioLib setter forces standby and the wrapper still believes it is receiving, so `StartReceive` does nothing (`rl.cpp:216-220`). On SX126x a setter sent to a sleeping chip wakes it while the wrapper believes it sleeps. The mock based tests cannot see either. The first hardware test of any scope will hit this.
4. **Routes that the fast rate cannot use.** Link quality is a delivery ratio of control frames at the base rate (`nnr.cpp:77-111`), and the code has no SNR threshold anywhere. Data goes to a next hop that looks perfect and is below the floor at the fast rate. Unreliable data disappears. Reliable data retries at one attempt per superframe or slower (`rm.cpp:480`), so the "fast" mode can be slower than the base mode.
5. **The switch does not fit the timing budget.** The guard time is 50 ms, the slot detection runs on a 20 ms tick, the start latency budget is 100 ms (`budget.hpp:21`), and the protocol task is blocked for the whole previous transmission (`mod.hpp:101`). Each setter today also refreshes a 256 entry table over SPI (`rl.cpp:630-635`). The first slot after each band edge is the one at risk, twice per superframe, on every node.

A sixth that is cheap to prevent and certain to appear if forgotten: a queued frame that no longer fits after a mode change is put back in the queue for ever (`lmp.cpp:1420-1430`).

### 7.2 Hidden costs a design document would overlook

- **The node that missed the change** (section 4.14). Every protection costs either a base rate beacon for ever, or several superframes of announcement before each bulk transfer.
- **No thresholds exist to start from.** The question assumes hard coded RSSI or SNR thresholds per spreading factor. There are none. A link margin model has to be invented, calibrated on real hardware and maintained. Only the last SNR sample per neighbour is kept (`nnr.cpp:102-103`).
- **No run time duty cycle counter.** The legal limit is the actual throughput bound (section 0.3), and the code only plans for it, for the manager, at one rate. A bulk mode that gives one node more airtime needs enforcement that does not exist. Wider bandwidths and other frequencies also raise the question of which regulatory sub band they fit in. I did not check regulation. Someone must.
- **No large object support** (section 0.2). The mode alone moves no image.
- **Debugging and field support.** Today one sniffer on one configuration sees the whole network, and a log line `PKT_RX` or `PKT_TX` (`rl.cpp:574-580`, `hm.cpp:119-123`) is enough to reason about a trace. With a configuration that changes over time or per band, a sniffer misses the frames at the other rate, the log lines do not say which profile was active, and "what configuration is the network in right now" becomes a question a field engineer cannot answer by looking. The log analyzer in the repository and every saved trace format need a profile column.
- **Mixed hardware limits the profile set.** SF6 means implicit header on SX127x in RadioLib. SF5 exists only on SX126x. The 500 kHz bandwidth has a known sensitivity workaround on SX126x (`fixSensitivity`, `SX126x.cpp:1275` in the RadioLib copy). The usable fast profiles for a mixed fleet are few.
- **Low power nodes pay for a mode they do not use.** Two more radio switches per superframe, no deep sleep while a mode is announced, more listening after a missed beacon.
- **Mixed firmware versions.** No version byte in the base header or the beacon. A network cannot be upgraded node by node to a beacon with more fields without a compatibility plan, and the obvious use of a bulk mode is the firmware update itself.
- **Every proof and every timing test assumes equal slots and one airtime function.** The Lean results on slots and timing, the 1,573 line superframe service test file and the slot allocation tests (1,901 lines) encode that assumption. Scope M with per band durations invalidates them as stated.
- **Application code caches timing.** Send periods computed from `GetSuperframeDuration` at start go wrong silently.

### 7.3 The cheapest alternatives that already work in the code as it is

1. **A faster configuration for the whole network, chosen at build time.** One constructor argument (`rc.hpp:44-49`). Slot duration, MTU, superframe size, routing slices and all timers follow automatically (`ns.cpp:1504-1519`, `lmp.cpp:269-286`). Tested per spreading factor in the existing suite. Cost: nothing. Limit: it trades range for the whole network, permanently. From the table in section 0.3, SF7 at 250 kHz doubles the throughput of SF7 at 125 kHz and SF7 at 500 kHz quadruples it.
2. **A higher duty cycle target where the law allows it.** `setTargetDutyCycle` (`pc.hpp:463-465`). The superframe shrinks in proportion (`plan.cpp:57-71`), down to the sleep floor and the active slot count. This is the lever with the largest effect, since the duty cycle is the binding constraint. A tenfold target gives close to tenfold throughput with zero protocol change.
3. **More data slots per node.** `default_data_slots` (`sc.hpp:44`), up to `max_data_slots` of 100. This works today and is network wide: every node gets the same number (`sched.cpp:249-256`). On its own it changes nothing because the superframe grows with it (section 0.3). It is useful together with alternative 2. Giving more slots to one sender only is **not** available: the join request carries a requested slot count (`join_request_header.hpp:124`) but the layout ignores it.
4. **Larger packets.** Already at the ceiling at SF7 and SF8 (242 of 255 bytes). At SF9 to SF12 the cap is a table in one function (`rc.cpp:125-159`) and the user cannot raise it, because `Configure` clamps to it (`lmp.cpp:277-285`). Raising the table lengthens every slot of the superframe, since slots are equal. Small gain, and only at the slow rates.
5. **WiFi or BLE for firmware updates and large files.** The firmware uses WiFi only to read the MAC address (`arduino_hal.hpp:151-153`). The mesh can carry what it is good at: a reliable or group message that says "image X is available, open your access point" or "connect to this one". A megabyte moves in seconds over WiFi and in days over LoRa at 1 %. For OTA this is the answer, and it needs no protocol change. It does need nodes within WiFi or BLE range of something, which a camera trap in a forest may not have.
6. **Not in the code, smaller than S, worth costing before S:** a pairwise bulk session in the sleep band. Two neighbours agree, over the existing reliable messages, to meet at another rate or channel during slots that are SLEEP for both. The sleep band is at least 30 % of the superframe by configuration (`sc.hpp:56`) and above 90 % at a 1 % duty cycle. Both nodes return to the base profile before their next active slot. The superframe, the beacon, discovery, join, the election and all other nodes are untouched, and a session that fails harms only itself. It needs the atomic "apply profile" of scope S, a two node handshake, the transfer service, and a real duty cycle counter. I put it at 800 to 1,200 source lines plus the transfer service. It is single hop per session, so a multi hop transfer is a chain of sessions.

### 7.4 What evidence would change my mind

1. **A measured switch time** on an SX1262 and an SX1276, from "profile requested" to "receiving at the new profile", under 10 ms with the SPI table refresh removed, and a clear answer to what an SX126x does when reconfigured from receive and from sleep.
2. **A link margin survey from a real deployment.** The firmware already logs RSSI and SNR for every received frame (`rl.cpp:574-580`). If most links in the target networks show enough spare SNR for the proposed fast profile (roughly 2.5 dB per spreading factor step, 3 dB per bandwidth doubling), failure 4 of section 7.1 shrinks. If they do not, a fast band helps nobody who needs it.
3. **A use case where the duty cycle is not the bound**, or where the object is small. With a legal 10 % sub band or a region without the limit, and objects up to about 100 kB, a fast profile turns hours into minutes. For megabyte firmware images I do not expect any evidence to make LoRa competitive with WiFi.
4. **A harness that can fail.** The additions of section 5.2, then a test that reproduces the split network of 4.14 on the current code plus a naive mode switch, then the same test passing with the proposed design. Plus a statement in the Lean model of "all nodes that hear beacon k are in the same mode at superframe k plus n, and a node that hears nothing returns to the base mode within a bound without starting an election".
5. **A measured goodput comparison** of the proposed mode against alternatives 1 and 2 on the same multi hop topology. If the mode does not beat "whole network one step faster" by a factor of 3 or more end to end, it is not worth a wire format change.
6. **Proof that the beacon can stay at the base rate** in the chosen design, so that discovery, join, sync and election never depend on the fast profile. A design that needs the beacon to move is one I would reject as it stands.

### 7.5 Bottom line

The maintainers' concern is justified for per link rates and per slot channels (L), which is a new MAC. It is half justified for a fast data band (M): the line count is manageable and the hard parts are the equal slot arithmetic in the superframe service and the missing link margin model. A temporary network wide mode (S) is the smallest in lines and the most dangerous in behaviour, because it is the only one that takes the beacon away from nodes that did not follow.

Before any of them: fix the radio wrapper so that one call applies a profile and leaves the radio in a known state, compute time on air without SPI, and add a "profile" dimension to the test harness. Those three steps are about 500 to 800 lines, are needed by every option including the pairwise session, conflict with none of the open pull requests, and would let the team measure instead of estimate.

For images and firmware specifically, raise the duty cycle target where legal, pick the fastest whole network configuration the links allow, add a transfer service, and use WiFi or BLE for firmware. That set works on the code as it is today.
