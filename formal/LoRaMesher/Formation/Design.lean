/-
  LoRaMesher.Formation.Design
  Design study. The numbers of the candidate designs, evaluated by the
  kernel from the firmware's time on air and superframe formulas, and the
  comparison with today's cold start. The rules themselves are in `Hail.lean`
  and `Lonely.lean`.
-/
import LoRaMesher.Formation.Hail
import LoRaMesher.Formation.Lonely

namespace LoRaMesher.Formation

open LoRaMesher.Election

/-! ## Recommended design: hail and defer, K = 3, B = 8 -/

/-- Earliest moment at which a second node is a member: hail phase, then one
    superframe of the one-node network for the join, as today. -/
def designPairJoinedMs (sf : Nat) : Nat := hailPhaseMs sf 3 8 + loneSuperframeMs sf

/-- Nine joiners at three per superframe, as today. -/
def designTenJoinedMs (sf : Nat) : Nat :=
  hailPhaseMs sf 3 8 + superframeMs sf 1 0 + superframeMs sf 4 1 + superframeMs sf 7 1

theorem designJoined_values :
    designPairJoinedMs 7 = 91300 ∧ designPairJoinedMs 9 = 166250 ∧
    designPairJoinedMs 12 = 698200 ∧
    designTenJoinedMs 7 = 276800 ∧ designTenJoinedMs 9 = 522500 ∧
    designTenJoinedMs 12 = 2024200 := by
  decide +kernel

/-- The manager is decided 25.2 s earlier at SF7 and 22 s earlier at SF9
    than with the shortest timeout of today. At SF12 it is 5.2 s later with
    eight positions and 12.4 s earlier with four. -/
theorem manager_time_compared :
    discoveryBaseMs - hailPhaseMs 7 3 8 = 25200 ∧ discoveryBaseMs - hailPhaseMs 9 3 8 = 22000 ∧
    hailPhaseMs 12 3 8 - discoveryBaseMs = 5200 ∧ discoveryBaseMs - hailPhaseMs 12 3 4 = 12400 := by
  decide +kernel

/-- Worst time until a duplicate starter has been removed by the lonely
    rule, counted from power-on: hail phase plus the lonely listen window. -/
def designRepairedMs (sf : Nat) : Nat := hailPhaseMs sf 3 8 + lonelyListenMs sf

theorem designRepaired_values :
    designRepairedMs 7 = 132407 ∧ designRepairedMs 9 = 199485 ∧ designRepairedMs 12 = 699569 := by
  decide +kernel

/-! ## Candidate A: random jitter in whole windows, no new frame -/

/-- One window of candidate A and B: beacon delay plus 150 ms for the 100 ms
    polling of the protocol task and task latency. -/
def raceWindowMs (sf : Nat) : Nat := beaconHeardMs sf + 150

/-- Latest creation with 64 windows of jitter after today's 30 s. -/
def candAManagerMs (sf : Nat) : Nat := discoveryBaseMs + 64 * raceWindowMs sf

theorem candA_values :
    raceWindowMs 7 = 257 ∧ raceWindowMs 9 = 385 ∧ raceWindowMs 12 = 1519 ∧
    candAManagerMs 7 = 46448 ∧ candAManagerMs 9 = 54640 ∧ candAManagerMs 12 = 127216 := by
  decide +kernel

/-! ## Candidate D: binary countdown on the 16 address bits -/

/-- One synchronising hail and one position per address bit. -/
def candDManagerMs (sf : Nat) : Nat := 17 * posMs sf

theorem candD_values :
    candDManagerMs 7 = 2550 ∧ candDManagerMs 9 = 4250 ∧ candDManagerMs 12 = 18700 := by
  decide +kernel

/-! ## The join after the manager exists -/

/-- What a manager without members really transmits per superframe: the
    beacon and a routing frame with no entry. The superframe is sized for
    this plus two data frames of the largest size (`nmTxMs`). -/
def loneControlTxMs (sf : Nat) : Nat := toa sf syncBeaconBytes + toa sf (routingBytes 0)

/-- Superframe that keeps `loneControlTxMs` at 1 %, with the minimum of 16
    slots. An idea for a later study, nothing here depends on it. -/
def shortSuperframeMs (sf : Nat) : Nat := max (16 * slotMs sf) (loneControlTxMs sf * 100)

theorem shortSuperframe_values :
    loneControlTxMs 7 = 103 ∧ loneControlTxMs 9 = 350 ∧ loneControlTxMs 12 = 2474 ∧
    shortSuperframeMs 7 = 10300 ∧ shortSuperframeMs 9 = 35000 ∧
    shortSuperframeMs 12 = 247400 := by
  decide +kernel

end LoRaMesher.Formation
