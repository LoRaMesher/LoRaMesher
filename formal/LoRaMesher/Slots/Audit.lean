/-
  LoRaMesher.Slots.Audit
  Axiom audit of the slot component, run at every build: every declaration
  of the listed modules depends only on `propext`, `Classical.choice` and
  `Quot.sound`. A `sorry` or a `native_decide` anywhere in them makes the
  build fail. Same method as the other components.
-/
import Lean
import LoRaMesher.Slots.Plan
import LoRaMesher.Slots.Fill
import LoRaMesher.Slots.Properties
import LoRaMesher.Slots.Agreement
import LoRaMesher.Slots.Join
import LoRaMesher.Slots.Subslot
import LoRaMesher.Slots.Config
import LoRaMesher.Slots.Modes
import LoRaMesher.Slots.Improve

open Lean Elab Command

namespace LoRaMesher.Slots

elab "#assert_slots_axioms " mods:ident* : command => do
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

#assert_slots_axioms LoRaMesher.Slots.Plan LoRaMesher.Slots.Fill LoRaMesher.Slots.Properties
  LoRaMesher.Slots.Agreement LoRaMesher.Slots.Join LoRaMesher.Slots.Subslot
  LoRaMesher.Slots.Config LoRaMesher.Slots.Modes LoRaMesher.Slots.Improve

/-! The main theorems, printed for the reader. -/

#print axioms rebuild_in_bounds
#print axioms fill_eq
#print axioms tx_exclusion
#print axioms nm_follower_exclusion
#print axioms data_tx_heard
#print axioms control_turn
#print axioms defect_join_index_out_of_band
#print axioms defect_join_reached_by_three_joins
#print axioms out_of_band_index_is_mute
#print axioms fixed_join_index_in_band
#print axioms fixed_join_member_has_control_slot
#print axioms defect_subslot_window_shorter_than_toa
#print axioms defect_subslot_overlap
#print axioms defect_subslot_valid_but_never_fits
#print axioms fixed_subslots_do_not_overlap
#print axioms computeTiming_in_slot
#print axioms defect_accepted_config_overflows_superframe
#print axioms fixed_validated_config_fits
#print axioms gain_data_band_order
#print axioms gain_last_sync_slot_unheard

end LoRaMesher.Slots
