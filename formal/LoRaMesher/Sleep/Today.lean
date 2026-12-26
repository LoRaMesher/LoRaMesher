/-
  LoRaMesher.Sleep.Today
  What the radio and the MCU of one node do during one superframe in steady
  state, as the firmware does it at commit 6f8ef0a.

  Sources:
    - slot_scheduler.cpp:262-328 `FillSlotTableLocked`: which slot types a
      node gets (sync band by hop, control band, data band, discovery tail).
    - lora_mesh_protocol.cpp:1518-1677 `ProcessSlotMessages`: what each slot
      type makes the radio do.
        CONTROL_RX, RX, SYNC_BEACON_RX   radio in receive for the whole slot
                                         (:1656-1670, `in_rx_slot_`)
        DISCOVERY_RX                     receive for the whole slot (:1634-1655)
        SYNC_BEACON_TX of a member       receive for the whole slot, own
                                         beacon at its subslot (:1613-1626)
        SYNC_BEACON_TX of the manager,
        CONTROL_TX, TX                   wait the guard, one frame, then the
                                         radio sleeps (:1557-1578, :1317-1325)
        SLEEP                            radio asleep, MCU light sleep once
                                         per run of SLEEP slots (:1726-1807)
    - lora_mesh_protocol.cpp:1281-1303 `ProcessRadioEvents`: after a frame is
      received in a listening slot the radio goes back to receive.

  The model counts milliseconds per superframe. It is a counting model: the
  slot table itself is the one of `LoRaMesher.Slots`, and
  `Scenarios.counts_match_slot_table` checks the counts used here against it.
-/
import LoRaMesher.Election.Numbers

namespace LoRaMesher.Sleep

/-- The durations one superframe is made of, in ms. `T` slot, `g` TX guard
    (`guard_time_ms`, 50), `toaB` sync beacon, `toaR` the routing frame a
    node sends in its control slot, `toaD` a data frame. -/
structure Times where
  T : Nat
  g : Nat
  toaB : Nat
  toaR : Nat
  toaD : Nat
  deriving DecidableEq, Repr

/-- One node in steady state. `hop` is its distance to the manager (0: the
    manager). `heard` is the number of nodes it hears directly. `rxFrames`
    and `txFrames` are the data frames it receives and sends in a superframe. -/
structure Node where
  hop : Nat
  heard : Nat
  rxFrames : Nat
  txFrames : Nat
  deriving DecidableEq, Repr

/-- SYNC_BEACON_RX slots (slot_scheduler.cpp:263-280): slot 0 for every
    member, and the slot of the layer above for a member at hop 2 or more. -/
def syncRxSlots (hop : Nat) : Nat := if hop = 0 then 0 else if hop = 1 then 1 else 2

/-- Slots with the radio in receive for the whole slot: sync RX, the control
    slots of all other indices (:283-293), two data slots per heard node
    (:299-313), the discovery tail `2 (depth + 1)` (:122, :326-328). -/
def listenSlots (n depth : Nat) (x : Node) : Nat :=
  syncRxSlots x.hop + (n - 1) + 2 * x.heard + 2 * (depth + 1)

/-- Slots in which the node may transmit: its sync slot, its control slot and
    its two data slots. -/
def txSlots : Nat := 4

/-- Radio in receive per superframe today, ms. A member also listens in its
    own SYNC_BEACON_TX slot, apart from its own beacon. -/
def rxTodayMs (t : Times) (n depth : Nat) (x : Node) : Nat :=
  listenSlots n depth x * t.T + (if x.hop = 0 then 0 else t.T - t.toaB)

/-- Radio transmitting per superframe, ms: one beacon (sent or forwarded),
    one routing frame, the data frames. -/
def txMs (t : Times) (x : Node) : Nat := t.toaB + t.toaR + x.txFrames * t.toaD

/-! ### Where the receive time goes -/

/-- Receive time during which a frame for this node is on the air. A member
    at hop 2 or more is taken not to hear the manager in slot 0. -/
def usefulRxMs (t : Times) (x : Node) : Nat :=
  (if x.hop = 0 then 0 else t.toaB) + x.heard * t.toaR + x.rxFrames * t.toaD

/-- Control slots of nodes that are not heard. -/
def idleControlUnheard (t : Times) (n : Nat) (x : Node) : Nat := (n - 1 - x.heard) * t.T

/-- Rest of the control slots of heard nodes, around their frame. -/
def idleControlTail (t : Times) (x : Node) : Nat := x.heard * (t.T - t.toaR)

/-- Data slots of heard nodes with no frame, and the rest of the others. -/
def idleData (t : Times) (x : Node) : Nat :=
  (2 * x.heard - x.rxFrames) * t.T + x.rxFrames * (t.T - t.toaD)

/-- Sync band: the rest of the slot around the beacon, slot 0 for a deep
    member, and the member's own SYNC_BEACON_TX slot. -/
def idleSync (t : Times) (x : Node) : Nat :=
  if x.hop = 0 then 0
  else if x.hop = 1 then (t.T - t.toaB) + (t.T - t.toaB)
  else t.T + (t.T - t.toaB) + (t.T - t.toaB)

/-- Discovery tail when nobody is joining. -/
def idleDiscovery (t : Times) (depth : Nat) : Nat := 2 * (depth + 1) * t.T

/-- Today's receive time is the useful part plus five kinds of idle
    listening. For every network size, depth, hop and neighbour count. -/
theorem today_useful_plus_idle (t : Times) (n depth : Nat) (x : Node)
    (hB : t.toaB ≤ t.T) (hR : t.toaR ≤ t.T) (hD : t.toaD ≤ t.T)
    (hh : x.heard ≤ n - 1) (hf : x.rxFrames ≤ 2 * x.heard) :
    rxTodayMs t n depth x =
      usefulRxMs t x + idleControlUnheard t n x + idleControlTail t x + idleData t x
        + idleSync t x + idleDiscovery t depth := by
  have h1 : (n - 1) * t.T = x.heard * t.T + (n - 1 - x.heard) * t.T := by
    rw [← Nat.add_mul]; congr 1; omega
  have h2 : x.heard * t.T = x.heard * t.toaR + x.heard * (t.T - t.toaR) := by
    rw [← Nat.mul_add]; congr 1; omega
  have h3 : (2 * x.heard) * t.T = (2 * x.heard - x.rxFrames) * t.T + x.rxFrames * t.T := by
    rw [← Nat.add_mul]; congr 1; omega
  have h4 : x.rxFrames * t.T = x.rxFrames * t.toaD + x.rxFrames * (t.T - t.toaD) := by
    rw [← Nat.mul_add]; congr 1; omega
  simp only [rxTodayMs, listenSlots, usefulRxMs, idleControlUnheard, idleControlTail, idleData,
    idleSync, idleDiscovery, syncRxSlots, Nat.add_mul]
  by_cases h0 : x.hop = 0
  · simp only [h0, ite_true]; omega
  · by_cases h1' : x.hop = 1
    · simp only [h1', ite_true]; simp; omega
    · simp only [h0, h1', ite_false]; omega

/-! ### The MCU -/

/-- `DeepSleepPolicy::SleepClockAllowanceMs` (power_types.hpp:86-94): the
    worst-case error of the sleep clock over a sleep, rounded up. `ppm` is
    `calibrated_drift_ppm` (3000) once the clock is calibrated and
    `clock_drift_ppm` (10000) before. -/
def sleepClockAllowanceMs (untilActiveMs ppm : Nat) : Nat :=
  (untilActiveMs * ppm + 999999) / 1000000

def kCalibratedPpm : Nat := 3000
def kUncalibratedPpm : Nat := 10000

/-- `wake_up_guard_ms` (protocol_configuration.hpp:220). -/
def kWakeUpGuardMs : Nat := 20

/-- lora_mesh_protocol.cpp:1762-1765, the light sleep wake margin: the MCU
    wakes this long before the next active slot. -/
def wakeMarginMs (untilActiveMs ppm : Nat) : Nat :=
  kWakeUpGuardMs + sleepClockAllowanceMs untilActiveMs ppm

/-- MCU awake per superframe today, ms, for an application that installed the
    sleep callbacks: every slot that is not SLEEP, plus the wake margin of
    the long SLEEP run before the discovery tail (`tailSlots` slots). The
    short runs inside the bands add `kWakeUpGuardMs` each and are left out. -/
def mcuAwakeTodayMs (t : Times) (n depth : Nat) (x : Node) (tailSlots ppm : Nat) : Nat :=
  (listenSlots n depth x + txSlots) * t.T + wakeMarginMs (tailSlots * t.T) ppm

/-- The allowance is the share `ppm / 10^6` of the sleep, plus at most 1 ms. -/
theorem allowance_bound (u ppm : Nat) :
    sleepClockAllowanceMs u ppm * 1000000 < u * ppm + 1000000 := by
  unfold sleepClockAllowanceMs
  have := Nat.div_mul_le_self (u * ppm + 999999) 1000000
  omega

/-! ### Average current -/

/-- Radio currents in tenths of a microampere, from the
    maintainers' notes (SX1276 at 869.9 MHz):
    receive 11.5 mA, transmit 46.71 mA at
    2 dBm, sleep 17.7 uA measured. The audited firmware repository gives no
    current figure. -/
def iRx : Nat := 115000
def iTx2dBm : Nat := 467100
def iTx14dBm : Nat := 1129100
def iSleep : Nat := 177

/-- Average radio current over a superframe of `total` ms, in tenths of a
    microampere. -/
def radioCurrent (rx tx total itx : Nat) : Nat :=
  (rx * iRx + tx * itx + (total - rx - tx) * iSleep) / total

/-- MCU currents in tenths of a microampere. ASSUMPTION of this study, not a
    value from either repository: an ESP32 awake with the modem off 30 mA,
    in light sleep 0.8 mA. Replace with a measurement of the board. -/
def iMcuAwakeAssumed : Nat := 300000
def iMcuLightSleepAssumed : Nat := 8000

/-- Average MCU current, tenths of a microampere. -/
def mcuCurrent (awake total : Nat) : Nat :=
  (awake * iMcuAwakeAssumed + (total - awake) * iMcuLightSleepAssumed) / total

end LoRaMesher.Sleep
