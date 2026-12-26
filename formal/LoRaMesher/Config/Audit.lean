/-
  LoRaMesher.Config.Audit
  Axiom audit of the configuration study, run at every build: every
  declaration of the listed modules depends only on `propext`,
  `Classical.choice` and `Quot.sound`. A `sorry` or a `native_decide`
  anywhere in them makes the build fail. Same method as
  `LoRaMesher/SlotOpt/Audit.lean`.
-/
import Lean
import LoRaMesher.Config.Radio
import LoRaMesher.Config.Plan
import LoRaMesher.Config.Cost
import LoRaMesher.Config.Theorems
import LoRaMesher.Config.Grid
import LoRaMesher.Config.Recipes
import LoRaMesher.Config.Checks
import LoRaMesher.Config.GridChecks
import LoRaMesher.Config.Pareto

open Lean Elab Command

namespace LoRaMesher.Config

elab "#assert_config_axioms " mods:ident* : command => do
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

#assert_config_axioms LoRaMesher.Config.Radio LoRaMesher.Config.Plan LoRaMesher.Config.Cost
  LoRaMesher.Config.Theorems LoRaMesher.Config.Grid LoRaMesher.Config.Recipes
  LoRaMesher.Config.Checks LoRaMesher.Config.GridChecks LoRaMesher.Config.Pareto

end LoRaMesher.Config
