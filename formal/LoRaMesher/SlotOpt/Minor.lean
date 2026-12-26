/-
  LoRaMesher.SlotOpt.Minor
  Numbers behind the smaller ideas of the report: the beacon of the deepest
  nodes, rotation of control slots, and an idle cut-off for data RX slots.
-/
import LoRaMesher.SlotOpt.Lookup

namespace LoRaMesher.SlotOpt

open LoRaMesher.Slots LoRaMesher.Timing

/-- Time on air of a sync beacon (20 bytes: 6 of base header, 14 of beacon
    fields): SF7 57 ms, SF9 185 ms, SF12 1319 ms. This is what each node of
    the deepest layer transmits per superframe in the last sync slot, where
    no member listens (`gain_last_sync_slot_unheard`). -/
theorem beacon_toa_ms :
    calculateTimeOnAirMs 7 125 5 20 8 true true (shouldEnableLdro 7 125) = 57 ∧
    calculateTimeOnAirMs 9 125 5 20 8 true true (shouldEnableLdro 9 125) = 185 ∧
    calculateTimeOnAirMs 12 125 5 20 8 true true (shouldEnableLdro 12 125) = 1319 := by
  decide +kernel

/-- The last sync slot is unheard by members, restated on the default plan:
    in the 4-node line the leaf (hop 3) transmits the beacon in slot 3 and
    none of the four nodes listens there. -/
theorem line_last_sync_slot :
    (slotAt (lineNode 3) [] linePlan 3 3).type = .syncBeaconTx ∧
    ([0, 1, 2, 3].map fun i : UInt8 => (slotAt (lineNode i) [] linePlan i 3).type)
      = [.sleep, .sleep, .sleep, .syncBeaconTx] := by
  decide

/-- Control band when each node takes a control slot every `k`-th
    superframe: `ceil(C / k)` slots. -/
def rotBand (C k : Nat) : Nat := (C + k - 1) / k

/-- ROTATION OF CONTROL SLOTS, the trade for 50 nodes. The band shrinks from
    50 slots to 25, 13 or 7 for `k` = 2, 4, 8. A route change then waits up
    to `k` superframes at every hop, so `k * h` superframes over `h` hops
    where today it needs at most `h`. At the defaults the superframe does
    not get shorter (`no_gain_shorter_active_band`), so the only gain is
    listening time, and selective control RX already brings the control
    listening down to the number of neighbours (4 in the example) with no
    cost in convergence. -/
theorem control_rotation_trade :
    (rotBand 50 1, rotBand 50 2, rotBand 50 4, rotBand 50 8) = (50, 25, 13, 7) ∧
    ([1, 2, 4, 8].map fun k => k * 3) = [3, 6, 12, 24] := by
  decide

/-- IDLE CUT-OFF, estimate. A data RX slot in which the owner sends nothing
    keeps the radio on for the whole slot. If a sender never starts later
    than guard (50) + start latency budget (100) + lateness (20) after the
    slot start, the listener can sleep once no preamble (12.25 symbols: 13,
    51, 402 ms) has been seen by then. Idle listening per empty slot:
    SF7 183 of 500 ms, SF9 221 of 750 ms, SF12 572 of 2600 ms. The firmware
    does not enforce the start bound today, so this is an estimate. -/
theorem rx_idle_cutoff_estimate :
    (50 + 100 + 20 + 13, 50 + 100 + 20 + 51, 50 + 100 + 20 + 402) = (183, 221, 572) ∧
    (500 - 183, 750 - 221, 2600 - 572) = (317, 529, 2028) := by
  decide

end LoRaMesher.SlotOpt
