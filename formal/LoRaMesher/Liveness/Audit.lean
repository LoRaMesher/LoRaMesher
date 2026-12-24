/-
  LoRaMesher.Liveness.Audit
  Axiom audit of the liveness study, run at every build: every declaration
  of the listed modules depends only on `propext`, `Classical.choice` and
  `Quot.sound`. A `sorry` or a `native_decide` anywhere in them makes the
  build fail. Same method as `LoRaMesher/Sleep/Audit.lean`.
-/
import Lean
import LoRaMesher.Liveness.Local
import LoRaMesher.Liveness.Cycles
import LoRaMesher.Liveness.Starvation
import LoRaMesher.Liveness.Loops

open Lean Elab Command

namespace LoRaMesher.Liveness

elab "#assert_liveness_axioms " mods:ident* : command => do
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
  if count < 60 then throwError "only {toString count} declarations checked"
  logInfo m!"liveness study: {count} declarations checked, no axiom beyond the three allowed"

#assert_liveness_axioms LoRaMesher.Liveness.Local LoRaMesher.Liveness.Cycles
  LoRaMesher.Liveness.Starvation LoRaMesher.Liveness.Loops
#print axioms isolated_node_manages_network
#print axioms tick_decreases
#print axioms bound_16_is_tight
#print axioms risk_node_only_waits_forever
#print axioms node_only_returns_to_discovery
#print axioms risk_join_rejected_forever
#print axioms risk_join_unanswered_forever
#print axioms fixed_join_rounds_bounded
#print axioms risk_state_timeout_starved
#print axioms fixed_state_timeout_checked_each_turn
#print axioms relay_chain_at_most_16
#print axioms requeue_can_end_iff
#print axioms risk_requeue_never_ends
#print axioms join_backoff_le_4

end LoRaMesher.Liveness
