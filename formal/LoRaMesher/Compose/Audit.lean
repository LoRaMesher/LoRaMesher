/-
  LoRaMesher.Compose.Audit
  Axiom audit of the composition theorem, run at every build: every
  declaration of the listed module depends only on `propext`,
  `Classical.choice` and `Quot.sound`. A `sorry` or a `native_decide` in it
  makes the build fail. Same method as `LoRaMesher/Sleep/Audit.lean`.
-/
import Lean
import LoRaMesher.Compose.JoinSlots

open Lean Elab Command

namespace LoRaMesher.Compose

elab "#assert_compose_axioms " mods:ident* : command => do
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
  if count < 15 then throwError "only {toString count} declarations checked"
  logInfo m!"composition: {count} declarations checked, no axiom beyond the three allowed"

#assert_compose_axioms LoRaMesher.Compose.JoinSlots
#print axioms join_index_fresh
#print axioms inv_afterJoin
#print axioms handshake_delivers_index
#print axioms superframe_exclusive
#print axioms joiner_gets_control_slot
#print axioms frames_in_different_slots_disjoint
#print axioms join_exclusive_two_superframes

end LoRaMesher.Compose
