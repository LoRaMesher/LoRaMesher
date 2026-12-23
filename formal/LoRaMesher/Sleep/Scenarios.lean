/-
  LoRaMesher.Sleep.Scenarios
  The numbers at the defaults, evaluated by the kernel: SF7, SF9, SF12 with
  10 nodes (depth 2) and 50 nodes (depth 3), for the manager, a relay at
  hop 1 and a leaf at the deepest hop.

  Slot, airtime and superframe values are those of
  `LoRaMesher.Election.Numbers`. The traffic is the idle network: beacon and
  routing frames only, no data frame.
-/
import LoRaMesher.Sleep.Candidates

namespace LoRaMesher.Sleep

open LoRaMesher.Election LoRaMesher.Slots LoRaMesher.SlotOpt

/-- A default network. -/
structure Net where
  sf : Nat
  n : Nat
  depth : Nat
  deriving DecidableEq, Repr

/-- The routing frame of a control slot: as many entries as the network has
    other nodes, cut at the packet cap of the spreading factor. -/
def ctrlBytes (sf n : Nat) : Nat := min (routingBytes (n - 1)) (maxPacket sf)

def Net.times (w : Net) : Times :=
  ⟨slotMs w.sf, 50, toa w.sf syncBeaconBytes, toa w.sf (ctrlBytes w.sf w.n),
    toa w.sf (maxPacket w.sf)⟩

def Net.slots (w : Net) : Nat := superframeSlots w.sf w.n w.depth
def Net.totalMs (w : Net) : Nat := superframeMs w.sf w.n w.depth

/-- Preamble (8 symbols), sync word (4.25) and header (8): 20.25 symbols of
    `2^sf / 125` ms, rounded up. -/
def hdrMs (sf : Nat) : Nat := (81 * 2 ^ sf + 499) / 500

/-- Clock offset between two synchronised nodes over one superframe:
    24 ms of residual each (the resync is skipped below guard / 2,
    network_service.cpp:1606-1622) plus two crystals. ASSUMPTION: crystals
    within 20 ppm. -/
def offBound (superframeMs : Nat) : Nat := 2 * 24 + (2 * 20 * superframeMs + 999999) / 1000000

/-- `L` is `kTxStartLatencyBudgetMs`. -/
def Net.cut (w : Net) : Cut := ⟨100, offBound w.totalMs, hdrMs w.sf⟩

def manager (heard : Nat) : Node := ⟨0, heard, 0, 0⟩
def relay (heard : Nat) : Node := ⟨1, heard, 0, 0⟩
def leaf (depth : Nat) : Node := ⟨depth, 2, 0, 0⟩

def nets : List Net := [⟨7, 10, 2⟩, ⟨9, 10, 2⟩, ⟨12, 10, 2⟩, ⟨7, 50, 3⟩, ⟨9, 50, 3⟩, ⟨12, 50, 3⟩]

/-- Heard neighbours of the manager and of the relay: 3 with 10 nodes, 4
    with 50. The leaf hears 2. -/
def heardOf (w : Net) : Nat := if w.n ≤ 10 then 3 else 4

def roles (w : Net) : List Node := [manager (heardOf w), relay (heardOf w), leaf w.depth]

def simple : Opt := ⟨true, true, true, false⟩
def all : Opt := ⟨true, true, true, true⟩

/-- Today, one row per network and role: listening slots, TX slots, SLEEP
    slots, receive ms, transmit ms, superframe ms, receive share in tenths
    of a percent, average radio current in microamperes at 2 dBm. -/
def todayRow (w : Net) (x : Node) : List Nat :=
  let t := w.times
  let rx := rxTodayMs t w.n w.depth x
  let tx := txMs t x
  [listenSlots w.n w.depth x, txSlots, w.slots - listenSlots w.n w.depth x - txSlots, rx, tx,
    w.totalMs, rx * 1000 / w.totalMs, radioCurrent rx tx w.totalMs iTx2dBm / 10]

/-- After, one row per network and role: receive ms and radio current in
    microamperes with the three simple candidates, then with selective
    control RX added (no sweep), then with a sweep every 8 superframes. -/
def afterRow (w : Net) (x : Node) : List Nat :=
  let t := w.times
  let tx := txMs t x
  let r1 := rxAfterMs simple t w.cut w.n w.depth x
  let r2 := rxAfterMs all t w.cut w.n w.depth x
  let r3 := sweepAvgMs 8 r2 r1
  [r1, radioCurrent r1 tx w.totalMs iTx2dBm / 10, r2, radioCurrent r2 tx w.totalMs iTx2dBm / 10,
    r3, radioCurrent r3 tx w.totalMs iTx2dBm / 10]

/-- Receive ms with one candidate alone: cut, done, syncTx. -/
def singleRow (w : Net) (x : Node) : List Nat :=
  let t := w.times
  [rxAfterMs ⟨true, false, false, false⟩ t w.cut w.n w.depth x,
    rxAfterMs ⟨false, true, false, false⟩ t w.cut w.n w.depth x,
    rxAfterMs ⟨false, false, true, false⟩ t w.cut w.n w.depth x]

/-- Idle listening today: useful, unheard control, control tails, data,
    sync, discovery (ms). -/
def idleRow (w : Net) (x : Node) : List Nat :=
  let t := w.times
  [usefulRxMs t x, idleControlUnheard t w.n x, idleControlTail t x, idleData t x, idleSync t x,
    idleDiscovery t w.depth]

/-- SLEEP slots of the long run before the discovery tail. -/
def Net.tailSlots (w : Net) : Nat := w.slots - activeSlots w.n w.depth

/-- MCU awake ms today (calibrated sleep clock), MCU awake ms when the MCU
    also sleeps each time the radio is closed early (one wake margin per
    listening slot as the price), and both as average MCU current in
    microamperes under the assumed MCU currents. -/
def mcuRow (w : Net) (x : Node) : List Nat :=
  let t := w.times
  let a0 := mcuAwakeTodayMs t w.n w.depth x w.tailSlots kCalibratedPpm
  let a1 := rxAfterMs simple t w.cut w.n w.depth x + txSlots * t.T
    + (listenSlots w.n w.depth x + 1) * wakeMarginMs t.T kCalibratedPpm
    + wakeMarginMs (w.tailSlots * t.T) kCalibratedPpm
  [a0, a1, mcuCurrent a0 w.totalMs / 10, mcuCurrent a1 w.totalMs / 10]

/-! ### Kernel-checked values -/

/-- Slot, guard, beacon, routing frame and data frame per network (ms). -/
theorem times_values :
    nets.map Net.times =
      [⟨500, 50, 57, 174, 379⟩, ⟨750, 50, 185, 574, 615⟩, ⟨2600, 50, 1319, 2466, 2466⟩,
       ⟨500, 50, 57, 379, 379⟩, ⟨750, 50, 185, 615, 615⟩, ⟨2600, 50, 1319, 2466, 2466⟩] := by
  decide +kernel

/-- Superframe slots, superframe ms and the long SLEEP run per network. They
    are the values of `Election.superframeSlots_values` and
    `Election.superframeMs_values`. -/
theorem superframe_values :
    nets.map (fun w => (w.slots, w.totalMs, w.tailSlots)) =
      [(198, 99000, 159), (255, 191250, 216), (255, 663000, 216),
       (243, 121500, 81), (255, 191250, 93), (255, 663000, 93)] := by
  decide +kernel

/-- The cut-off per network: `L`, `D`, header time, and the window `W`. -/
theorem cut_values :
    nets.map (fun w => (w.cut, w.times.W w.cut)) =
      [(⟨100, 52, 21⟩, 223), (⟨100, 56, 83⟩, 289), (⟨100, 75, 664⟩, 889),
       (⟨100, 53, 21⟩, 224), (⟨100, 56, 83⟩, 289), (⟨100, 75, 664⟩, 889)] := by
  decide +kernel

/-- TODAY. Per network (SF7, SF9, SF12 with 10 nodes, then with 50) and role
    (manager, relay, leaf): listening slots, TX slots, SLEEP slots, receive
    ms, transmit ms, superframe ms, receive share in tenths of a percent,
    average radio current in microamperes. -/
theorem today_values :
    nets.map (fun w => (roles w).map (todayRow w)) =
      [[[21, 4, 173, 10500, 231, 99000, 106, 1344],
        [22, 4, 172, 11443, 231, 99000, 115, 1453],
        [21, 4, 173, 10943, 231, 99000, 110, 1395]],
       [[21, 4, 230, 15750, 759, 191250, 82, 1148],
        [22, 4, 229, 17065, 759, 191250, 89, 1227],
        [21, 4, 230, 16315, 759, 191250, 85, 1182]],
       [[21, 4, 230, 54600, 3785, 663000, 82, 1229],
        [22, 4, 229, 58481, 3785, 663000, 88, 1297],
        [21, 4, 230, 55881, 3785, 663000, 84, 1252]],
       [[65, 4, 174, 32500, 436, 121500, 267, 3256],
        [66, 4, 173, 33443, 436, 121500, 275, 3345],
        [63, 4, 176, 31943, 436, 121500, 262, 3204]],
       [[65, 4, 186, 48750, 800, 191250, 254, 3139],
        [66, 4, 185, 50065, 800, 191250, 261, 3218],
        [63, 4, 188, 47815, 800, 191250, 250, 3083]],
       [[65, 4, 186, 169000, 3785, 663000, 254, 3211],
        [66, 4, 185, 172881, 3785, 663000, 260, 3278],
        [63, 4, 188, 165081, 3785, 663000, 248, 3143]]] := by
  decide +kernel

/-- TODAY, where the receive time goes: useful, unheard control slots, rest
    of heard control slots, data slots, sync band, discovery tail (ms). -/
theorem idle_values :
    nets.map (fun w => (roles w).map (idleRow w)) =
      [[[522, 3000, 978, 3000, 0, 3000], [579, 3000, 978, 3000, 886, 3000],
        [405, 3500, 652, 2000, 1386, 3000]],
       [[1722, 4500, 528, 4500, 0, 4500], [1907, 4500, 528, 4500, 1130, 4500],
        [1333, 5250, 352, 3000, 1880, 4500]],
       [[7398, 15600, 402, 15600, 0, 15600], [8717, 15600, 402, 15600, 2562, 15600],
        [6251, 18200, 268, 10400, 5162, 15600]],
       [[1516, 22500, 484, 4000, 0, 4000], [1573, 22500, 484, 4000, 886, 4000],
        [815, 23500, 242, 2000, 1386, 4000]],
       [[2460, 33750, 540, 6000, 0, 6000], [2645, 33750, 540, 6000, 1130, 6000],
        [1415, 35250, 270, 3000, 1880, 6000]],
       [[9864, 117000, 536, 20800, 0, 20800], [11183, 117000, 536, 20800, 2562, 20800],
        [6251, 122200, 268, 10400, 5162, 20800]]] := by
  decide +kernel

/-- AFTER, one candidate alone: receive ms with the idle cut-off, with close
    on RX done, with the sleep in the own sync TX slot. -/
theorem single_values :
    nets.map (fun w => (roles w).map (singleRow w)) =
      [[[7176, 10128, 10500], [8119, 10830, 11000], [7619, 10695, 10500]],
       [[10218, 15750, 15750], [11533, 16706, 16500], [10783, 16315, 15750]],
       [[34068, 54600, 54600], [37949, 57425, 57200], [35349, 55881, 54600]],
       [[17872, 32500, 32500], [18815, 33203, 33000], [17591, 31943, 31500]],
       [[24317, 48750, 48750], [25632, 49706, 49500], [23843, 47815, 47250]],
       [[78317, 169000, 169000], [82198, 171825, 171600], [76109, 165081, 163800]]] := by
  decide +kernel

/-- AFTER. Receive ms and average radio current (microamperes) with the
    three simple candidates, with selective control RX added, and with
    selective control RX and a full sweep every 8 superframes. -/
theorem after_values :
    nets.map (fun w => (roles w).map (afterRow w)) =
      [[[6804, 915, 5466, 760, 5633, 779], [7063, 945, 5725, 790, 5892, 810],
        [6928, 930, 5367, 749, 5562, 771]],
       [[10218, 816, 8484, 712, 8700, 725], [10609, 839, 8875, 735, 9091, 748],
        [10218, 816, 8195, 695, 8447, 710]],
       [[34068, 874, 28734, 781, 29400, 793], [35612, 901, 30278, 808, 30944, 820],
        [34068, 874, 27845, 766, 28622, 779]],
       [[17872, 1874, 7792, 921, 9052, 1040], [18132, 1898, 8052, 946, 9312, 1065],
        [17148, 1805, 6620, 810, 7936, 935]],
       [[24317, 1672, 11312, 892, 12937, 989], [24708, 1696, 11703, 915, 13328, 1013],
        [23278, 1610, 9695, 795, 11392, 896]],
       [[78317, 1640, 38312, 947, 43312, 1034], [79861, 1667, 39856, 974, 44856, 1061],
        [74828, 1580, 33045, 856, 38267, 946]]] := by
  decide +kernel

/-- MCU. Awake ms today, awake ms when the MCU also sleeps after each early
    close, and the average MCU current (microamperes) of both under the
    ASSUMED currents of `Today.iMcuAwakeAssumed`. -/
theorem mcu_values :
    nets.map (fun w => (roles w).map (mcuRow w)) =
      [[[12759, 9547, 4563, 3615], [13259, 9828, 4710, 3698], [12759, 9671, 4563, 3652]],
       [[19256, 14230, 3740, 2972], [20006, 14644, 3854, 3035], [19256, 14230, 3740, 2972]],
       [[66705, 46789, 3737, 2860], [69305, 48361, 3852, 2929], [66705, 46789, 3737, 2860]],
       [[34642, 21466, 9125, 5958], [35142, 21748, 9245, 6026], [33642, 20698, 8885, 5774]],
       [[51980, 29065, 8736, 5237], [52730, 29479, 8850, 5300], [50480, 27980, 8507, 5071]],
       [[180146, 91311, 8734, 4821], [182746, 92883, 8848, 4890],
        [174946, 87766, 8505, 4665]]] := by
  decide +kernel

/-- The counts of `Today.listenSlots` are the counts of the slot table model
    (`Slots.fillSlotTable`): manager, relay and leaf with 50 nodes at depth 3
    and with 10 nodes at depth 2. Each pair is (listening slots, TX slots). -/
theorem counts_match_slot_table :
    let p50 := memberPlan 1 50 243
    let c10 (idx : UInt8) : Ctx := { member idx 10 198 with depth := 2 }
    let p10 := computeBandSizes (c10 1) [] ⟨0, .none⟩
    let cnt (t : List SlotAllocation) := (listening t, transmitting t)
    cnt (fillSlotTable { member 0 50 243 with inNmState := true } (fullTable 50 0 [1, 2, 3, 4])
        p50 0) = (listenSlots 50 3 (manager 4), txSlots) ∧
    cnt (fillSlotTable (member 1 50 243) (fullTable 50 1 [0, 5, 6, 7]) p50 1)
      = (listenSlots 50 3 (relay 4), txSlots) ∧
    cnt (fillSlotTable (member 20 50 243) (fullTable 50 20 [5, 21]) p50 3)
      = (listenSlots 50 3 (leaf 3), txSlots) ∧
    cnt (fillSlotTable { c10 0 with inNmState := true } (fullTable 10 0 [1, 2, 3]) p10 0)
      = (listenSlots 10 2 (manager 3), txSlots) ∧
    cnt (fillSlotTable (c10 1) (fullTable 10 1 [0, 4, 5]) p10 1)
      = (listenSlots 10 2 (relay 3), txSlots) ∧
    cnt (fillSlotTable (c10 5) (fullTable 10 5 [1, 6]) p10 2)
      = (listenSlots 10 2 (leaf 2), txSlots) := by
  decide +kernel

/-! ### Subslotted slots: little to gain -/

/-- Subslot starts of a sync beacon at SF7, SF9 and SF12 (identifiers 0 to
    4). SF7 keeps 5 subslots, SF9 keeps 3, SF12 keeps 1. -/
theorem subslot_starts_values :
    [subslotStarts 500 57, subslotStarts 750 185, subslotStarts 2600 1319] =
      [[50, 144, 238, 332, 426], [50, 290, 530, 50, 290], [50, 50, 50, 50, 50]] := by
  decide +kernel

/-- LITTLE TO GAIN. A window that covers every subslot of a sync slot is
    499 of 500 ms at SF7 and 669 of 750 ms at SF9. Only at SF12, where one
    subslot is left, the window is short (789 of 2600 ms). -/
theorem little_gain_subslot_cutoff :
    [subslotWindow 500 57 52 21, subslotWindow 750 185 56 83, subslotWindow 2600 1319 75 664]
      = [499, 669, 789] := by
  decide +kernel

/-! ### Wake margin: already calibrated, little left -/

/-- Wake margin of the long SLEEP run per network, ms: with the calibrated
    sleep clock (3000 ppm, what the firmware uses after three samples) and
    before calibration (10000 ppm). -/
theorem wake_margin_values :
    nets.map (fun w => (wakeMarginMs (w.tailSlots * w.times.T) kCalibratedPpm,
        wakeMarginMs (w.tailSlots * w.times.T) kUncalibratedPpm)) =
      [(259, 815), (506, 1640), (1705, 5636), (142, 425), (230, 718), (746, 2438)] := by
  decide +kernel

/-- LITTLE TO GAIN. Whatever the sleep, the calibrated margin is at most
    0.3 % of it plus 21 ms. Removing it entirely could not save more. -/
theorem little_gain_wake_margin (u : Nat) :
    wakeMarginMs u kCalibratedPpm * 1000 ≤ 3 * u + 21000 := by
  have := allowance_bound u kCalibratedPpm
  unfold wakeMarginMs kWakeUpGuardMs
  unfold kCalibratedPpm at *
  omega

/-- NOTE. The firmware's own worst case for a calibrated sleep clock, over
    the SLEEP slots of the data band of a 50-node network at SF7 (90 slots
    of 500 ms for a node that hears 4 neighbours), is 135 ms. The TX guard
    is 50 ms. No beacon corrects the clock inside the data band. -/
theorem note_sleep_clock_inside_data_band :
    sleepClockAllowanceMs (90 * 500) kCalibratedPpm = 135 ∧ 50 < 135 := by
  decide

/-- The sleep a node may take on the sleep clock between two beacons while
    the firmware's calibrated worst case stays below the resync threshold of
    25 ms: 8.3 s. Sleeping the MCU after each early close counts against
    this budget, like today's SLEEP slots inside the bands. -/
theorem sleep_budget :
    sleepClockAllowanceMs 8333 kCalibratedPpm ≤ 25 ∧
    ¬ sleepClockAllowanceMs 8334 kCalibratedPpm ≤ 25 := by
  decide

/-- RISK of selective control RX with MCU light sleep. The 45 control slots
    it turns into SLEEP in a 50-node network at SF7 are one run of 22.5 s on
    the sleep clock, right before the node's own control and data slots:
    worst case 68 ms, above the guard of 50 ms. -/
theorem risk_selective_sleep_clock :
    sleepClockAllowanceMs (45 * 500) kCalibratedPpm = 68 ∧ 50 < 68 := by
  decide

/-! ### The dropped candidates, in numbers -/

/-- RISK of skipping beacons. Crystal tolerance (ppm per node) that still
    lets a listener hear the start of a frame when the beacon is heard every
    superframe, every 2nd, 3rd and 4th (`Timing.maxPpmRxStart`, guard 50 ms,
    residual 24 ms). Every skipped beacon divides an already thin margin. -/
theorem risk_beacon_skip_drift :
    nets.map (fun w => (List.range 4).map fun k =>
        LoRaMesher.Timing.maxPpmRxStart 50 24 ((k + 1) * w.totalMs)) =
      [[10, 5, 3, 2], [5, 2, 1, 1], [1, 0, 0, 0], [8, 4, 2, 2], [5, 2, 1, 1], [1, 0, 0, 0]] := by
  decide +kernel

/-- RISK of skipping beacons with MCU light sleep. The beacon is what
    corrects the sleep clock after the long SLEEP run. Its worst-case error
    over that run (calibrated) is 239 ms at SF7 with 10 nodes, against a
    guard of 50 ms. -/
theorem risk_beacon_skip_light_sleep :
    sleepClockAllowanceMs (159 * 500) kCalibratedPpm = 239 ∧ 50 < 239 := by
  decide

/-- Gain of skipping beacons (k = 4, leaf with 2 sync RX slots) and of
    listening in the discovery tail one superframe in 4, per superframe, and
    the extra join wait of the latter, for SF7 with 10 nodes: 750 ms, 2250 ms
    and 297 s. -/
theorem dropped_values :
    (beaconSkipGainMs 4 2 500, discoverySkipGainMs 4 2 500, discoverySkipExtraMs 4 99000)
      = (750, 2250, 297000) := by
  decide

end LoRaMesher.Sleep
