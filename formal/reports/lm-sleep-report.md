# LoRaMesher: the time the devices spend asleep, and how to sleep more

Question from the maintainers: look at the time the devices are sleeping, whether it can be
optimised better, but without making things much worse.

Short answer. Yes, the radio can sleep clearly more, with no new message and no change of
the frame formats. Today 85 % to 95 % of the receive time is spent with nothing on the air for
the node. One change, closing a receive slot early when no frame starts, removes 29 % to
52 % of the receive time and costs no delay as long as senders start on time. Two smaller
changes add a few percent. Listening to the beacon less often and listening for joiners less
often were studied and dropped: the first breaks the slot table, the second needs a wire
change and slows every join. The wake margins are already tuned and there is little left in
them.

Audited C++: upstream main 6f8ef0a, read only. Lean files:
[LoRaMesher/Sleep](../LoRaMesher/Sleep) ([Today.lean][today],
[Window.lean][window], [Candidates.lean][cand], [Scenarios.lean][scen], [Audit.lean][audit]),
built by `lake build LoRaMesher`: no `sorry`, no `native_decide`, no new axiom, no
warning. [Audit.lean][audit] checks the axioms of all 427 declarations at each build. No C++
was changed and nothing was run on hardware.

How to read the numbers. P: proven in Lean for every network size. C: computed, a value the
Lean kernel evaluates on the model at the defaults. E: estimated, outside the model.

## 1. Today

### 1.1 What each slot type does to the radio

Read in `ProcessSlotMessages`, `ProcessRadioEvents` and `SleepThroughSleepRun` of
[lora_mesh_protocol.cpp][proto] (lines 1518 to 1677, 1259 to 1337, 1726 to 1807) and in
`FillSlotTableLocked` of [slot_scheduler.cpp][sched] (lines 247 to 329).

| Slot type | Radio | MCU |
|---|---|---|
| CONTROL_RX, RX, SYNC_BEACON_RX | Receive from the start of the slot to its end. After a frame is received the radio goes back to receive | Awake |
| DISCOVERY_RX | Receive for the whole slot. A queued join answer is sent at a random subslot | Awake |
| SYNC_BEACON_TX of a member | Receive for the whole slot. The node sends its own forward of the beacon at its subslot and returns to receive | Awake |
| SYNC_BEACON_TX of the manager, CONTROL_TX, TX | Wait the guard (50 ms), send one frame, then radio sleep | Awake |
| SLEEP | Radio sleep | Light sleep once per run of SLEEP slots, when the application installed the sleep callbacks and no sleep hold applies. Deep sleep for long runs when the policy is on |

The MCU sleeps only in SLEEP slots. In every other slot it is awake for the whole slot.

Which slots a node gets (P, the slot model of the earlier study, checked again here by
`counts_match_slot_table`):

- Sync band, `depth + 1` slots. The manager transmits in slot 0. A member listens in slot 0
  and in the slot of the layer above it, and forwards in the slot of its own layer.
- Control band, one slot per node. A node transmits in its own and listens in all the
  others, heard or not.
- Data band, two slots per node. A node transmits in its own two and listens in the two
  slots of each node it hears. The slots of nodes it does not hear are SLEEP already.
- Discovery tail, `2 (depth + 1)` slots. Every joined node listens in all of them in every
  superframe.

The firmware makes no difference between a relay and a leaf. A leaf listens in every control
slot and forwards the beacon like a relay. The roles below differ only by hop and by the
number of neighbours.

### 1.2 Slots and time per superframe

Scenario. Default configuration, idle network (beacon and routing frames, no data frame).
10 nodes with depth 2 and 50 nodes with depth 3, as in [Numbers.lean][numbers]. The manager
and the relay (hop 1) hear 3 neighbours with 10 nodes and 4 with 50. The leaf sits at the
deepest hop and hears 2. Slot length, airtime and superframe length are the values of
[Numbers.lean][numbers]: slot 500, 750 and 2600 ms, superframe 99 s, 191.25 s and 663 s with
10 nodes, 121.5 s at SF7 with 50 nodes (`superframe_values`, `times_values`, C).

Every node has 4 TX slots (sync, control, two data). All values C (`today_values`).

| Network | Role | RX slots | SLEEP slots | RX time | RX share | TX time | TX share | Radio current |
|---|---|---|---|---|---|---|---|---|
| SF7, 10 nodes | manager | 21 | 173 | 10.5 s | 10.6 % | 0.23 s | 0.23 % | 1.34 mA |
| | relay | 22 | 172 | 11.4 s | 11.5 % | 0.23 s | 0.23 % | 1.45 mA |
| | leaf | 21 | 173 | 10.9 s | 11.0 % | 0.23 s | 0.23 % | 1.40 mA |
| SF9, 10 nodes | manager | 21 | 230 | 15.8 s | 8.2 % | 0.76 s | 0.40 % | 1.15 mA |
| | relay | 22 | 229 | 17.1 s | 8.9 % | 0.76 s | 0.40 % | 1.23 mA |
| | leaf | 21 | 230 | 16.3 s | 8.5 % | 0.76 s | 0.40 % | 1.18 mA |
| SF12, 10 nodes | manager | 21 | 230 | 54.6 s | 8.2 % | 3.79 s | 0.57 % | 1.23 mA |
| | relay | 22 | 229 | 58.5 s | 8.8 % | 3.79 s | 0.57 % | 1.30 mA |
| | leaf | 21 | 230 | 55.9 s | 8.4 % | 3.79 s | 0.57 % | 1.25 mA |
| SF7, 50 nodes | manager | 65 | 174 | 32.5 s | 26.7 % | 0.44 s | 0.36 % | 3.26 mA |
| | relay | 66 | 173 | 33.4 s | 27.5 % | 0.44 s | 0.36 % | 3.35 mA |
| | leaf | 63 | 176 | 31.9 s | 26.2 % | 0.44 s | 0.36 % | 3.20 mA |
| SF9, 50 nodes | manager | 65 | 186 | 48.8 s | 25.4 % | 0.80 s | 0.42 % | 3.14 mA |
| | relay | 66 | 185 | 50.1 s | 26.1 % | 0.80 s | 0.42 % | 3.22 mA |
| | leaf | 63 | 188 | 47.8 s | 25.0 % | 0.80 s | 0.42 % | 3.08 mA |
| SF12, 50 nodes | manager | 65 | 186 | 169.0 s | 25.4 % | 3.79 s | 0.57 % | 3.21 mA |
| | relay | 66 | 185 | 172.9 s | 26.0 % | 3.79 s | 0.57 % | 3.28 mA |
| | leaf | 63 | 188 | 165.1 s | 24.8 % | 3.79 s | 0.57 % | 3.14 mA |

The RX time of a member is its RX slots plus its own SYNC_BEACON_TX slot minus its beacon.

About the current. The audited repository gives no current figure. The radio currents are
taken from the maintainers' notes (SX1276 at 869.9 MHz):
receive 11.5 mA, transmit 46.71 mA at 2 dBm, sleep 17.7 uA measured. The column is the radio
alone. At 14 dBm (112.91 mA) the relay at SF7 with 10 nodes goes from 1.45 to 1.61 mA (E).

The MCU. With the sleep callbacks installed the MCU is awake in every slot that is not
SLEEP, so 13.3 s of 99 s for the relay at SF7 with 10 nodes and 35.1 s of 121.5 s with 50
nodes (`mcu_values`, C). No repository gives an MCU current. With an assumption of 30 mA
awake and 0.8 mA in light sleep (mine, to be replaced by a measurement) that is 4.7 mA and
9.2 mA on average, three times the radio. Without the sleep callbacks the MCU never sleeps
and the radio savings below are small next to it.

### 1.3 Awake with nothing to receive

`today_useful_plus_idle` (P, every size, depth, hop and neighbour count): the receive time is
the airtime of the frames meant for the node plus five kinds of idle listening. Values for
the relay (`idle_values`, C):

| Where the receive time goes | SF7, 10 nodes | SF7, 50 nodes | SF12, 10 nodes |
|---|---|---|---|
| A frame for the node is on the air | 0.58 s (5 %) | 1.57 s (5 %) | 8.72 s (15 %) |
| Control slots of nodes it does not hear | 3.00 s | 22.50 s | 15.60 s |
| Rest of the control slots of heard nodes | 0.98 s | 0.48 s | 0.40 s |
| Data slots of heard nodes, no traffic | 3.00 s | 4.00 s | 15.60 s |
| Sync band: rest of slot 0 and the own sync TX slot | 0.89 s | 0.89 s | 2.56 s |
| Discovery tail, nobody joining | 3.00 s | 4.00 s | 15.60 s |
| Total | 11.44 s | 33.44 s | 58.48 s |

Other places where the node is awake with nothing to do:

- Wake margin of the light sleep. The MCU wakes `wake_up_guard_ms` (20 ms) plus the sleep
  clock allowance before the next active slot. For the long SLEEP run that is 259 ms at SF7
  with 10 nodes, 506 ms at SF9 and 1705 ms at SF12 with a calibrated clock, and 815, 1640 and
  5636 ms before calibration (`wake_margin_values`, C).
- TX slots. The node waits the guard of 50 ms and is awake for the whole slot. The radio
  sleeps after the frame.
- Sleep holds. The MCU does not sleep before the node has joined, for 3 superframes after
  joining, and while it relays a join (`GetSleepHold`, [network_service.cpp][netsvc] lines
  984 to 1005). The radio still sleeps in SLEEP slots.
- After a deep sleep resume the radio listens in every slot until the first beacon
  (`IsAwaitingResync`).

## 2. Candidates

The candidates carry the letters (a) to (g). Each one was read against the code first.

| Candidate | Verdict |
|---|---|
| (a) Early RX termination | Kept, in two forms: idle cut-off (rank 1) and close on RX done (rank 3) |
| (b) Skip data slots of non-neighbours | Already done by the firmware (`no_waste_data_rx` of the slot study). Skipping a neighbour that has nothing for the node needs a new signal. The idle cut-off gets most of it with no signal |
| (c) Selective control RX | Kept (rank 5). Its gain shrinks once the idle cut-off is in |
| (d) Beacon every k superframes | Dropped. Breaks the slot table after a join (`risk_beacon_skip_stale_layout`) and leaves the sleep clock uncorrected |
| (e) Leaf mode | Nothing to skip. No slot matters to relays only. The forward of the beacon by a node without children is what a joiner beyond it hears (idea 5 of the slot study) |
| (f) Wake margin and guard | Already done: the firmware uses the calibrated clock error (3000 ppm where it starts with 10000). What is left is at most 0.3 % of the sleep time (`little_gain_wake_margin`, P) |
| (g) Discovery slots less often | Dropped. Needs a superframe number shared by all nodes, so a wire change. PR 161 already makes the number of discovery slots a setting |
| New: sleep in the own SYNC_BEACON_TX slot | Kept (rank 2) |
| New: MCU sleep after an early close | Kept (rank 4), bounded by the sleep clock |

### 2.1 Idle cut-off (rank 1)

The change. In a listening slot with one possible sender (CONTROL_RX, RX, and sync slot 0),
the listener puts the radio to sleep at `W` ms into the slot when no header was detected.
`W = guard + L + D + header time`, where `L` is the latest start a sender is allowed and `D`
the clock offset the window allows for. The sender side gets one rule: a guarded frame is not
started later than `L` ms into the slot. It goes back to the queue as it does today when it
does not fit. `L = kTxStartLatencyBudgetMs = 100` is the budget the firmware already uses to
size routing frames ([network_service.cpp][netsvc] line 1351).

Why the window is what it is. The sender starts at `guard + late` on its own clock
(`TrySendGuardedMessage`, [lora_mesh_protocol.cpp][proto] lines 1424 to 1450). On the
listener's clock that is shifted by the offset between the two clocks. The header interrupt
comes 20.25 symbols after the start (preamble 8, sync word 4.25, header 8): 21 ms at SF7,
83 ms at SF9, 664 ms at SF12. For `D` I took 24 ms of residual on each node (the resync is
skipped below `guard / 2`) plus two crystals at 20 ppm over one superframe (my assumption):
52 to 75 ms. That gives `W` = 223 ms of 500 at SF7, 289 of 750 at SF9, 889 of 2600 at SF12
(`cut_values`, C).

Subslotted slots are excluded. In the sync slot of the layer above and in the discovery tail
senders start at subslot offsets. A window that covers every subslot is 499 of 500 ms at SF7
and 669 of 750 ms at SF9 (`subslot_starts_values`, `little_gain_subslot_cutoff`, C). Nothing
to gain there. Sync slot 0 has a single sender, the manager, which sends after the plain
guard, so the cut-off applies to it.

Gain.

- `gain_idle_cutoff` (P, every size, depth, hop, neighbour count and traffic): receive time
  after plus `empty slots * (T - W)` equals receive time today. The empty slots are the
  control slots of unheard nodes, the data slots without a frame, and slot 0 for a member at
  hop 2 or more.
- Values for the relay (`single_values`, C): 11.4 s becomes 8.1 s at SF7 with 10 nodes
  (29 % less), 33.4 s becomes 18.8 s with 50 nodes (44 % less), 58.5 s becomes 37.9 s at SF12
  with 10 nodes (35 % less), 172.9 s becomes 82.2 s at SF12 with 50 nodes (52 % less).

What stays safe.

- `safe_idle_cutoff` (P): every frame received today is received with the cut-off when the
  sender started at most `L` into its slot and the clocks differ by at most `D`.
- `safe_idle_cutoff_sender_rule` (P): with the sender rule nothing that is sent and was
  received before is lost, for clocks within `D`.
- `cutoff_subset_today` (P): the cut-off never receives something today's window misses, so
  no new collision or duplicate can come from it.
- `early_sender_same` (P): a sender that is early is treated as today.
- `degrades_to_today` (P): the window is the whole slot whenever the node is not joined, has
  missed a beacon, is still settling, waits for a beacon after a resume, or does not trust
  its sleep clock. `safe_window` (P) puts the two together. All five flags are values the
  firmware already keeps.
- The window does not read the routing table. A node with an incomplete routing table opens
  every control slot for `W` ms, so a new neighbour, a node that just joined and a link that
  comes back are heard in the same superframe as today. This is the difference to selective
  control RX.
- Beacon listening is untouched in the sync slot of the layer above. In slot 0 a beacon of
  the manager starts inside the window. Missed beacons are counted as today, and from the
  first missed beacon the node is out of steady state and listens in full. Detection of a
  dead manager and the path to FAULT_RECOVERY are unchanged.
- Slot table changes arrive in beacons and control frames, which are received as before.

What gets worse.

- `risk_idle_cutoff_late_sender` (P): without the sender rule a frame is lost. SF7, a 100 ms
  frame, a sender that handles its slot 300 ms late: received today, missed by a listener
  that left at 225 ms. The firmware has no bound on that lateness today.
- `cost_sender_rule_range` (P): with the rule, a frame that fits and is handled later than
  `L` is held back. It waits for the node's next slot of that kind: the second data slot when
  the first was late, one superframe (99 s to 663 s) otherwise. Frames longer than
  `T - guard - L - 20` are never affected (`cost_sender_rule_none_for_long_frames`, P). How
  often a slot is handled more than 100 ms late is not known and must be measured.
- `risk_idle_cutoff_drift` (P): a clock offset beyond `D`. Today a late sender is tolerated
  up to `T - late - guard - toa`, with the cut-off up to `D` plus the unused part of `L`
  (`tolerance_today`, `tolerance_cut`, P). The example: a clock 150 ms late and a frame sent
  60 ms into the slot is received today and missed with the cut-off. The fallback is the
  `clockTrusted` flag of the steady state, see 2.4.
- A node with stale beacon values transmits in wrong slots today already. The cut-off does
  not change which of its frames land in someone's listening slot at a normal start time.
- Mixed firmware: a new listener and an old sender that starts late lose the frame. Ship the
  sender rule first, in all nodes, and switch the cut-off on afterwards.

Where in the code. `ProcessSlotMessages`, case RX, CONTROL_RX, SYNC_BEACON_RX (the latter for
slot 0 only): arm a deadline at `W`. `ProcessRadioEvents` or the protocol task: at the
deadline, when no header was seen, `setState(kSleep)` and clear `in_rx_slot_`.
`TrySendGuardedMessage`: one test of `GetTimeInSlot()` against the budget. The radio driver
is the real work: [radiolib_module_base.hpp][rlbase] only calls `startReceive()`, and the
event types `kPreambleDetected` and `kHeaderValid` of [radio_event.hpp][revent] are never
produced. Either the header interrupt is wired, or the radio's own receive timeout is used.
I did not check which of the two RadioLib offers for both chip families. About 80 to 120
lines plus the driver.

### 2.2 Sleep in the own SYNC_BEACON_TX slot (rank 2)

Today a member keeps the radio in receive for its whole sync TX slot and sends its forward of
the beacon at its subslot. It already has the beacon, since the forward is the beacon it
received. What it hears in that slot are the same beacon from other nodes of its layer.

The change. When a beacon was received in this superframe, the radio sleeps before and after
the node's own forward. When none was received the node has nothing to forward and listens
for the whole slot as today.

- `gain_sync_tx_sleep` (P, every size): one slot minus the beacon airtime per superframe for
  every member, nothing for the manager. 443 ms at SF7, 565 ms at SF9, 1281 ms at SF12 (C).
  That is 4 % of the receive time with 10 nodes and 1 % with 50.
- `safe_sync_tx_sleep` (P): a member that missed the beacon listens exactly as today. The
  beacon of a same-layer node stays its second chance to synchronise.
- `cost_sync_tx_sleep` (P): with the beacon in hand, the other forwards of the layer are no
  longer heard. I did not verify whether the firmware uses those receptions for link
  statistics or for the "heard directly" flag of the slot scheduler. If it does, each
  same-layer neighbour still gives one sample per superframe in its control slot.

Where: `ProcessSlotMessages`, case SYNC_BEACON_TX, member branch (lines 1613 to 1626), and
the two `in_subslotted_slot_` tests of `ProcessRadioEvents`. About 15 lines. Mixed firmware
works. No wire change.

### 2.3 Close on RX done (rank 3)

The change. In a single-sender listening slot, put the radio to sleep when a frame from the
owner of the slot has been received. The owner is the `target_address` of an RX slot, the
node whose control index is the slot's, or the manager in slot 0.

- `gain_close_on_done` (P, every size): each slot with a frame costs at most
  `guard + L + D + toa`. Values for the relay (`single_values`, C): 613 ms per superframe at
  SF7 with 10 nodes, 240 ms with 50 nodes, 359 ms at SF9 and 1056 ms at SF12. The count uses
  the latest possible start, so a typical slot saves more, up to `T - guard - toa`. At SF9
  and SF12 the routing frame nearly fills the slot and little is left.
- `safe_close_on_done_single` (P): with one frame in the slot the frame is received as today.
  The firmware sends at most one frame per CONTROL_TX or TX slot.
- `safe_close_on_done_unknown_owner` (P): a node that does not recognise the owner, for
  instance with an incomplete routing table, never closes early.
- `risk_close_on_done_second_frame` (P): a second frame in the same slot is lost. This is the
  case the comment at lines 1665 to 1668 of [lora_mesh_protocol.cpp][proto] keeps the radio
  on for, and the case of two nodes claiming one control index while a freed index is
  reassigned ([slot_scheduler.cpp][sched] lines 237 to 238). The change reverses a decision
  the code documents, so it should be confirmed with the maintainers before it is written.

Where: `ProcessRadioEvents`, the `kReceived` branch (lines 1281 to 1303). About 20 lines.
Mixed firmware works. No wire change. An extension for the sync slot of the layer above
(sleep after the first valid beacon) would save about 200 ms per superframe at SF7 (E, not
modelled).

### 2.4 MCU sleep after an early close (rank 4)

Today the MCU sleeps only when the slot type is SLEEP. With the changes above the radio is
off for most of many active slots and the MCU is still awake. The change: after an early
close, run the same light sleep path as `SleepThroughSleepRun` for the rest of the slot.

- Values (`mcu_values`, C, with one wake margin charged per listening slot as the price):
  MCU awake 13.3 s becomes 9.8 s at SF7 with 10 nodes, 35.1 s becomes 21.7 s with 50 nodes,
  69.3 s becomes 48.4 s at SF12 with 10 nodes. With the assumed MCU currents: 4.7 mA becomes
  3.7 mA and 9.2 mA becomes 6.0 mA (E for the currents).
- The limit is the sleep clock. Light sleep runs on the RC clock. The firmware's own worst
  case for a calibrated clock is 3000 ppm. `sleep_budget` (C): the node may sleep 8.3 s on
  that clock between two beacons before the worst case reaches the resync threshold of
  25 ms. The beacon follows the long SLEEP run, so that run is corrected at once. Sleep
  inside the bands is not corrected until the next beacon.
- So the rule for this change and for the idle cut-off: count the light sleep since the last
  beacon, and when its allowance exceeds the budget, keep the MCU awake and treat the clock
  as not trusted (full windows). That is the `clockTrusted` flag of `degrades_to_today`.
- The real residual error after calibration is what decides. If it is 300 ppm the budget is
  83 s and the limit never bites. It must be measured.

Where: `SleepThroughSleepRun` and the early close of 2.1. About 30 lines.

### 2.5 Selective control RX on top (rank 5)

This is idea 2 of the slot study ([lm-slotopt-report.md][slotopt]): a control slot whose
index belongs to a known node that is not heard becomes SLEEP, with a full sweep every k
superframes. The safety theorems are there (`control_tx_heard_sel`, `sel_scan_is_firmware`).
What this study adds:

- Its gain after the idle cut-off is smaller than its gain alone. Each unheard control slot
  already costs `W` where it cost `T`. For the relay with 50 nodes at SF7: 33.4 s today,
  18.1 s with the three simple changes, 8.1 s with selective control RX added and 9.3 s with
  a sweep every 8 superframes (`after_values`, C). With 10 nodes: 7.1 s, 5.7 s and 5.9 s.
- `sweep_between` (P): the average with a sweep lies between the selective count and the
  count without it. The price of the fallback is inside the numbers above.
- `risk_selective_sleep_clock` (C): the 45 control slots it turns into SLEEP with 50 nodes
  are one run of 22.5 s on the sleep clock, right before the node's own control and data
  slots. The firmware's worst case over that run is 68 ms, above the guard of 50 ms. With MCU
  light sleep on, selective control RX needs the sleep budget of 2.4.
- Its risk stays: a new link to a node that is already in the routing table is noticed up to
  k superframes later. The idle cut-off has no such risk.

So: do the idle cut-off first. Add selective control RX for networks of some 30 nodes or
more, where the control band is still the largest part of what is left.

### 2.6 Dropped: beacon every k superframes

Gain: one or two listening slots per superframe, 750 ms per superframe for k = 4 at SF7
(`dropped_values`, C). Against it:

- `risk_beacon_skip_stale_layout` (P, every depth, size and index): the band sizes come from
  the beacon. A node that skipped the beacon in which the node count grew by one keeps the
  old layout, and its first data TX slot is the second data TX slot of the index below it in
  everybody else's table. `risk_beacon_skip_table` (C) shows it on the slot table model: two
  nodes with a TX slot at position 24. One join is enough.
- `risk_beacon_skip_drift` (C): with the residual the firmware tolerates, the crystal
  tolerance that still lets a listener hear the start of a frame is 10 ppm per node at SF7
  with 10 nodes and 1 ppm at SF12, with a beacon in every superframe. Every skipped beacon
  divides it: 5 ppm for k = 2 at SF7, none at SF12.
- `risk_beacon_skip_light_sleep` (C): the beacon is what corrects the sleep clock after the
  long SLEEP run. The worst case over that run is 239 ms at SF7.
- It would also need a change of the missed-beacon counter, which decides expanded
  listening and FAULT_RECOVERY.

A fallback (transmit nothing in a superframe whose beacon was skipped) removes the purpose.
Dropped.

### 2.7 Dropped: discovery tail every k superframes

The discovery tail is 3 s of the relay's 11.4 s at SF7 with 10 nodes, and the largest single
part once the changes above are in (3.0 of 7.1 s). Listening one superframe in 4 would save
2.25 s per superframe (`dropped_values`, C).

A join request is forwarded hop by hop inside one discovery tail. All nodes on the path must
listen in the same superframe. Nodes do not share a superframe number: the beacon does not
carry one. So this needs a wire change. Without alignment the joiner waits up to k - 1 more
superframes at each hop, 297 s for k = 4 at SF7. NM_CLAIM frames are heard in the same slots,
so the election would slow down too. Dropped. What exists: PR 161 makes the number of
discovery slots per hop a setting.

### 2.8 Wake margin and guard: little to gain

The firmware already wakes by the calibrated clock error: 259 ms where the uncalibrated
margin is 815 ms at SF7 with 10 nodes (`wake_margin_values`, C). `wake_up_guard_ms` is 20 ms
in the code ([protocol_configuration.hpp][pconf] line 220). `little_gain_wake_margin` (P):
the calibrated margin is at most 0.3 % of the sleep plus 21 ms. Removing it entirely would
save less than that. A lower `calibrated_drift_ppm` is a one-line setting once the residual
is measured, and it also widens the sleep budget of 2.4, which is the better reason to
measure it.

The TX guard of 50 ms enters `W` millisecond for millisecond. The timing study covers what a
smaller guard needs. It was not redone here.

### 2.9 Larger ideas

- MCU light sleep during a receive window, woken by the radio's interrupt line. It would
  remove most of the MCU awake time. It needs a GPIO wake source and a check of the latency
  from interrupt to timestamp, which the beacon synchronisation depends on. E only.
- Channel activity detection at the start of each subslot of the discovery tail. Radio work,
  E only.

## 3. Ranked recommendation

Relay, radio only, idle network. "RX" is receive time per superframe. Current is the radio's
average at 2 dBm with the maintainers' figures.

| # | Change | Where | RX saved, SF7 10 nodes | RX saved, SF7 50 nodes | RX saved, SF12 10 nodes | Cost | Risk and fallback | All nodes | Wire |
|---|---|---|---|---|---|---|---|---|---|
| 1 | Idle cut-off plus sender rule | `ProcessSlotMessages`, `ProcessRadioEvents`, `TrySendGuardedMessage`, radio driver. 80 to 120 lines plus driver | 3.3 s of 11.4 s (C) | 14.6 s of 33.4 s (C) | 20.5 s of 58.5 s (C) | A frame handled more than 100 ms late waits for the next slot | Late old sender, clock beyond `D`. Full window outside steady state (P) | Sender rule in all nodes first | No |
| 2 | Sleep in the own sync TX slot | `ProcessSlotMessages` SYNC_BEACON_TX. 15 lines | 0.44 s (P) | 0.44 s (P) | 1.28 s (P) | Same-layer beacons no longer overheard | None found. Listens as today when the beacon was missed (P) | Mixed works | No |
| 3 | Close on RX done | `ProcessRadioEvents`. 20 lines | 0.61 s, more in typical slots (C) | 0.24 s (C) | 1.06 s (C) | None in delay | A second frame in the slot is lost (P). Only close on the recognised owner | Mixed works | No |
| 4 | MCU sleep after an early close | `SleepThroughSleepRun`. 30 lines | MCU awake 13.3 s to 9.8 s (C) | 35.1 s to 21.7 s (C) | 69.3 s to 48.4 s (C) | One wake margin per slot, included | Sleep clock error inside the bands. Sleep budget of 8.3 s at 3000 ppm (C) | Mixed works | No |
| 5 | Selective control RX with sweep | `FillSlotTableLocked` phase 2. 1 day (slot study) | 1.2 s more (C) | 8.8 s more, k = 8 (C) | 4.7 s more (C) | New link to a known node seen up to k superframes later | Sweep every k, full table outside steady state (P, slot study) | Mixed works | No |
| 6 | Lower `calibrated_drift_ppm` | One setting | Below 0.3 % of the sleep time (P) | same | same | None | Late wake when the residual is underestimated | Mixed works | No |

Changes 1 to 3 together, all roles (`after_values`, C):

| Network | Role | RX today | RX after | Radio current today | after | with 5, k = 8 |
|---|---|---|---|---|---|---|
| SF7, 10 nodes | manager | 10.5 s | 6.8 s | 1.34 mA | 0.92 mA | 0.78 mA |
| | relay | 11.4 s | 7.1 s | 1.45 mA | 0.95 mA | 0.81 mA |
| | leaf | 10.9 s | 6.9 s | 1.40 mA | 0.93 mA | 0.77 mA |
| SF9, 10 nodes | manager | 15.8 s | 10.2 s | 1.15 mA | 0.82 mA | 0.73 mA |
| | relay | 17.1 s | 10.6 s | 1.23 mA | 0.84 mA | 0.75 mA |
| | leaf | 16.3 s | 10.2 s | 1.18 mA | 0.82 mA | 0.71 mA |
| SF12, 10 nodes | manager | 54.6 s | 34.1 s | 1.23 mA | 0.87 mA | 0.79 mA |
| | relay | 58.5 s | 35.6 s | 1.30 mA | 0.90 mA | 0.82 mA |
| | leaf | 55.9 s | 34.1 s | 1.25 mA | 0.87 mA | 0.78 mA |
| SF7, 50 nodes | manager | 32.5 s | 17.9 s | 3.26 mA | 1.87 mA | 1.04 mA |
| | relay | 33.4 s | 18.1 s | 3.35 mA | 1.90 mA | 1.07 mA |
| | leaf | 31.9 s | 17.1 s | 3.20 mA | 1.81 mA | 0.94 mA |
| SF9, 50 nodes | manager | 48.8 s | 24.3 s | 3.14 mA | 1.67 mA | 0.99 mA |
| | relay | 50.1 s | 24.7 s | 3.22 mA | 1.70 mA | 1.01 mA |
| | leaf | 47.8 s | 23.3 s | 3.08 mA | 1.61 mA | 0.90 mA |
| SF12, 50 nodes | manager | 169.0 s | 78.3 s | 3.21 mA | 1.64 mA | 1.03 mA |
| | relay | 172.9 s | 79.9 s | 3.28 mA | 1.67 mA | 1.06 mA |
| | leaf | 165.1 s | 74.8 s | 3.14 mA | 1.58 mA | 0.95 mA |

`after_le_today` (P): no combination of the changes listens longer than today, for any
network.

What is proven, computed and estimated.

- Proven for every network size: the decomposition of today's receive time, the gain
  formulas of changes 1 to 3, the safety and risk statements of the window model, the stale
  layout after a skipped beacon, the bound on the wake margin.
- Computed on the model at the defaults: every number in seconds, slots or milliamperes in
  the tables, the window lengths, the subslot offsets, the sleep budget.
- Estimated: the MCU currents, the 20 ppm of the crystals inside `D`, the header time of
  20.25 symbols, the typical saving of close on RX done, everything in 2.9.

What must be measured on hardware before any of this is switched on.

1. How late a sender starts: the distribution of `time_in_slot` at the send, on a loaded
   node and after a light sleep wake. It decides `L` and how often the sender rule holds a
   frame back.
2. The clock offset between two neighbours through a superframe, with light sleep on. It
   decides `D`.
3. The residual error of the calibrated sleep clock. It decides the sleep budget.
4. The time from the first preamble symbol to the header or preamble interrupt on SX1262
   and SX1276, and that the radio's receive timeout does not cut a frame in progress.
5. The current of the board awake with the radio off, and in light sleep.
6. Frames lost per thousand with the cut-off on and off, in the same test.

## 4. The states the maintainers warned about

| State | Idle cut-off | Close on RX done | Sync TX sleep | Selective control RX |
|---|---|---|---|---|
| Not joined, joining | Full window (`degrades_to_today`) | Off (same flag) | Not a member yet, no sync TX slot | Scan superframe (slot study) |
| Missed a beacon | Full window from the first miss | Off | Listens in the whole slot (`safe_sync_tx_sleep`) | Scan superframe |
| Settling, resumed from deep sleep | Full window | Off | As today | Scan superframe |
| Incomplete routing table | Not concerned, the window does not read it | Does not close on an unknown owner (`safe_close_on_done_unknown_owner`) | Not concerned | Unknown index is listened to (`control_tx_heard_sel`) |
| Stale beacon values | Same frames received as today | Same | Same | Same |
| Clock drifted more than assumed | Frames lost beyond `D` (`risk_idle_cutoff_drift`). Fallback: sleep budget, then full window | Not concerned | Not concerned | Worse with MCU sleep (`risk_selective_sleep_clock`) |
| Dead manager | Detected as today | As today | As today | As today |
| New neighbour, new node | Heard in the same superframe | Same | Same | Known unheard node: up to k superframes |

None of the kept changes can make a node permanently deaf. The idle cut-off and close on RX
done still open every slot the node opens today. The sync TX sleep applies only with a
beacon in hand. Selective control RX has its sweep.

## 5. Limits of the model

- It is a counting model. The slot counts are checked against the slot table model on six
  cases (`counts_match_slot_table`), and the times come from the firmware's own airtime and
  slot formulas. The per-slot behaviour of the radio was read in the C++ and written as
  definitions. It was not derived from a state machine of the radio.
- A member at hop 2 or more is taken not to hear the manager in slot 0.
- The network is idle. Data frames appear in the general theorems as parameters and are zero
  in the tables. Routing frames are taken at their largest size.
- A slot with a frame is counted with the latest allowed start, so the gain of close on RX
  done is a lower bound.
- The window model takes a frame as received when it starts after the listener opened and
  ends before the listener's slot ends. A frame that runs into the next slot is not
  modelled. A detected header is assumed to keep the radio in receive until the frame ends.
- The sync slot of the layer above and the discovery tail keep their whole window in every
  count.
- The MCU count charges whole TX slots and leaves out the wake margins of short SLEEP runs.
- The health flags are booleans. How the firmware sets them was read in the code and is outside the model.
- Radio currents are the maintainers' figures for the SX1276. MCU currents are my assumption.
- Collisions, loss and retries are not modelled. The safety statements say that a frame
  received before is still received, under the stated bounds on lateness and clock offset.

## 6. Things that looked like defects (a list, none of them pursued)

- Sleep clock inside the data band. With 50 nodes at SF7 a node that hears 4 neighbours has
  90 SLEEP slots in the data band, 45 s of light sleep with no beacon in between. The
  firmware's own worst case for a calibrated clock over that time is 135 ms, and the guard
  is 50 ms (`note_sleep_clock_inside_data_band`, C). Whether it shows depends on the real
  residual error.
- At SF12 a sync beacon leaves one subslot: every forwarder of a layer starts at 50 ms
  (`subslot_starts_values`, C). At SF9 three subslots are left for five identifiers.
- A member keeps the radio in receive for its whole SYNC_BEACON_TX slot. Possibly intended
  as a second chance to synchronise. It is change 2 above.
- `kPreambleDetected` and `kHeaderValid` exist as event types in [radio_event.hpp][revent]
  and nothing produces them.
- [PROTOCOL_SPEC.md][spec] section 5.8.2 gives the discovery band as `min(5, max(2,
  ceil(N/3)))` and the beacon band as `max_hops`. The code uses `2 (depth + 1)` and
  `depth + 1`. Spec mismatch.
- The maintainers' notes on sleep say `wake_up_guard_ms` is still 100. The
  audited code has 20.
- The clock offset bound used here (52 to 75 ms) is above the guard of 50 ms. That is the
  timing study's finding on the resync threshold, seen again.
- At SF9 and SF12 a largest frame sent at the latency budget does not fit its slot
  (`guard + L + toa` is above `T`). Also a finding of the timing study.

## 7. Files

- [Today.lean][today]: slot counts per role, receive, transmit and MCU awake time, the
  decomposition of idle listening, the wake margin, the current figures.
- [Window.lean][window]: the receive window, `safe_`, `risk_` and `cost_` theorems of the
  idle cut-off, the steady state, close on RX done, the sync TX slot.
- [Candidates.lean][cand]: receive time with each candidate, `gain_` theorems for every
  network size, the sweep, the dropped candidates.
- [Scenarios.lean][scen]: the values at the defaults and the check against the slot table.
- [Audit.lean][audit]: axiom audit.

## 8. Verification against the firmware

This report is a study on the model. Nothing in it was measured on hardware, and none of the
changes was checked by a test on the C++.

- The numbers for SF9 to SF12 change with pull request #161, which raises the superframe cap
  to 512 slots and makes the beacon 21 bytes long. The tables above use the 255-slot cap and
  the 20-byte beacon of `main` at 6f8ef0a.
- The items of section 6 are candidates. None has a failing test on the real code.

[today]: ../LoRaMesher/Sleep/Today.lean
[window]: ../LoRaMesher/Sleep/Window.lean
[cand]: ../LoRaMesher/Sleep/Candidates.lean
[scen]: ../LoRaMesher/Sleep/Scenarios.lean
[audit]: ../LoRaMesher/Sleep/Audit.lean
[numbers]: ../LoRaMesher/Election/Numbers.lean
[slotopt]: lm-slotopt-report.md
[proto]: ../../src/protocols/lora_mesh_protocol.cpp
[sched]: ../../src/protocols/lora_mesh/services/slot_scheduler.cpp
[netsvc]: ../../src/protocols/lora_mesh/services/network_service.cpp
[pconf]: ../../src/types/configurations/protocol_configuration.hpp
[rlbase]: ../../src/hardware/radiolib/radiolib_modules/radiolib_module_base.hpp
[revent]: ../../src/types/radio/radio_event.hpp
[spec]: ../../PROTOCOL_SPEC.md
