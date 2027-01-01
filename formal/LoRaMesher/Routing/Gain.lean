/-
  LoRaMesher.Routing.Gain
  One improvement the model supports: withdraw a lost route with an explicit
  "unreachable" advertisement so the neighbours do not wait for the route timeout.
-/
import LoRaMesher.Routing.Scenarios

namespace LoRaMesher.Routing

set_option maxRecDepth 1000000 in
/-- Baseline (repaired firmware, network of `ghostRun`, superframe 30 s,
    route timeout 180 s). A drops its route to the dead node D in superframe
    7. B, one hop further, still holds its route in superframe 12 and drops
    it in superframe 13: six superframes (the whole route timeout) after A
    knew. Each further hop adds one more route timeout. -/
theorem gain_baseline_withdraw_delay :
    ((ghostRun true 6).get 1).route 4 = some (4, 1) ∧
    ((ghostRun true 7).get 1).route 4 = none ∧
    ((ghostRun true 12).get 2).route 4 = some (1, 2) ∧
    ((ghostRun true 13).get 2).route 4 = none := by decide

/-- A table that reaches destination 4 through neighbour 1. -/
def poisonTable : Table := { self := 2, nodes :=
  [ { dest := 1, nextHop := 1, hop := 1, q := 200, active := true, lastSeen := 1000,
      stats := { received := 5, expected := 5, remoteQ := 200 } },
    { dest := 4, nextHop := 1, hop := 2, q := 200, active := true, lastSeen := 1000 } ] }

/-- Gain. If the next hop advertises the destination with hop count 255
    ("unreachable"), the repaired entries loop marks the route inactive on
    that one message. The delay per hop falls from the route timeout
    (`max(route_timeout_ms, 3 rotations)`, 6 superframes above) to one
    routing broadcast. -/
theorem gain_poison_withdraws_in_one_message :
    (poisonTable.process true 1 [{ dest := 4, hop := 255, nextHop := 0 }] 2000 200 5 0 0 1).route 4
      = none := by decide

/-- The firmware as it is skips such an entry (DV:1011) and keeps the route,
    so old nodes are not disturbed by the new advertisement. -/
theorem gain_poison_ignored_by_current_firmware :
    (poisonTable.process false 1 [{ dest := 4, hop := 255, nextHop := 0 }] 2000 200 5 0 0 1).route 4
      = some (1, 2) := by decide

/-- An "unreachable" advertisement from a node that is not the next hop
    changes nothing, so it cannot be used to break a working route. -/
theorem gain_poison_only_from_next_hop :
    (poisonTable.process true 1 [{ dest := 1, hop := 255, nextHop := 0 }] 2000 200 5 0 0 1).route 1
      = some (1, 1) := by decide

end LoRaMesher.Routing
