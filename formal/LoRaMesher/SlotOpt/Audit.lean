/-
  LoRaMesher.SlotOpt.Audit
  Axiom audit of the slot optimisation study, run at every build: every
  declaration of the listed modules depends only on `propext`,
  `Classical.choice` and `Quot.sound`. A `sorry` or a `native_decide`
  anywhere in them makes the build fail. Same method as
  `LoRaMesher/Slots/Audit.lean`.
-/
import Lean
import LoRaMesher.SlotOpt.Order
import LoRaMesher.SlotOpt.Delay
import LoRaMesher.SlotOpt.Defaults
import LoRaMesher.SlotOpt.Energy
import LoRaMesher.SlotOpt.Lookup
import LoRaMesher.SlotOpt.Minor
import LoRaMesher.SlotOpt.Robust

open Lean Elab Command

namespace LoRaMesher.SlotOpt

elab "#assert_slotopt_axioms " mods:ident* : command => do
  let env ← getEnv
  let allowed := [``propext, ``Classical.choice, ``Quot.sound]
  let modNames := mods.map (·.getId)
  let names := env.constants.map₁.fold (fun acc n _ => acc.push n) (#[] : Array Name)
  let mut count : Nat := 0
  for n in names do
    let some idx := env.getModuleIdxFor? n | continue
    let some modName := env.header.moduleNames[idx.toNat]? | continue
    unless modNames.contains modName do continue
    let axs ← liftCoreM <| collectAxioms n
    for a in axs do
      unless allowed.contains a do
        throwError "{n} depends on axiom {a}"
    count := count + 1
  if count < 100 then throwError "only {toString count} declarations checked"

#assert_slotopt_axioms LoRaMesher.SlotOpt.Order LoRaMesher.SlotOpt.Delay
  LoRaMesher.SlotOpt.Defaults LoRaMesher.SlotOpt.Energy LoRaMesher.SlotOpt.Lookup
  LoRaMesher.SlotOpt.Minor LoRaMesher.SlotOpt.Robust

/-! The main theorems, printed for the reader. -/

#print axioms fillW_eq
#print axioms tx_exclusionW
#print axioms data_tx_heardW
#print axioms nm_follower_exclusion_valley
#print axioms asc_decreasing_exact
#print axioms gain_valley_uplink
#print axioms gain_valley_uplink_any_start
#print axioms valley_tree_path_same
#print axioms desc_increasing_lower
#print axioms gain_default_line
#print axioms line_round_trip
#print axioms valley_costs_at_most_4_slots_small
#print axioms hop_order_breaks_exclusion
#print axioms slotCount_is_duty
#print axioms no_gain_shorter_active_band
#print axioms tx_exclusion_sel
#print axioms control_tx_heard_sel
#print axioms gain_selective_control_rx
#print axioms gain_selective_50_nodes
#print axioms gain_direct_lookup
#print axioms gain_discovery_index_closed

#print axioms risk_next_slot_not_guaranteed
#print axioms fixed_late_dequeue
#print axioms travelG_same
#print axioms fixed_inter_gain_uplink
#print axioms fixed_inter_downlink_gap
#print axioms risk_valley_missed_dequeue
#print axioms risk_valley_stale_count_keeps_no_slot
#print axioms risk_stale_values_blast_radius
#print axioms fixed_inter_exclusion
#print axioms safe_incomplete_rt_no_foreign_tx
#print axioms safe_rebuild_before_data_band
#print axioms risk_selective_sleeps_known_unheard

end LoRaMesher.SlotOpt
