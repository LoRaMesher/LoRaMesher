/-
  LoRaMesher.Sleep.Audit
  Axiom audit of the sleep study, run at every build: every declaration of
  the listed modules depends only on `propext`, `Classical.choice` and
  `Quot.sound`. A `sorry` or a `native_decide` anywhere in them makes the
  build fail. Same method as `LoRaMesher/SlotOpt/Audit.lean`.
-/
import Lean
import LoRaMesher.Sleep.Today
import LoRaMesher.Sleep.Window
import LoRaMesher.Sleep.Candidates
import LoRaMesher.Sleep.Scenarios

open Lean Elab Command

namespace LoRaMesher.Sleep

elab "#assert_sleep_axioms " mods:ident* : command => do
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
  logInfo m!"sleep study: {count} declarations checked, no axiom beyond the three allowed"

#assert_sleep_axioms LoRaMesher.Sleep.Today LoRaMesher.Sleep.Window
  LoRaMesher.Sleep.Candidates LoRaMesher.Sleep.Scenarios
#print axioms today_useful_plus_idle
#print axioms safe_idle_cutoff
#print axioms safe_window
#print axioms degrades_to_today
#print axioms risk_idle_cutoff_late_sender
#print axioms risk_idle_cutoff_drift
#print axioms safe_close_on_done_unknown_owner
#print axioms risk_close_on_done_second_frame
#print axioms gain_idle_cutoff
#print axioms gain_close_on_done
#print axioms gain_sync_tx_sleep
#print axioms after_le_today
#print axioms sweep_between
#print axioms risk_beacon_skip_stale_layout
#print axioms risk_beacon_skip_table
#print axioms today_values
#print axioms after_values
#print axioms counts_match_slot_table

end LoRaMesher.Sleep
