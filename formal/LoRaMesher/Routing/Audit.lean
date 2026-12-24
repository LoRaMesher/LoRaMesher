/-
  LoRaMesher.Routing.Audit
  Axiom audit of the routing model, run at every build: every declaration of
  the listed modules depends only on `propext`, `Classical.choice` and
  `Quot.sound`. A `sorry` or a `native_decide` anywhere makes the build fail.
  Same check as the other components.
-/
import Lean
import LoRaMesher.Routing.Scenarios
import LoRaMesher.Routing.Pdr
import LoRaMesher.Routing.Slice
import LoRaMesher.Routing.Invariants
import LoRaMesher.Routing.Gain

open Lean Elab Command

elab "#assert_routing_axioms " mods:ident* : command => do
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

#assert_routing_axioms LoRaMesher.Routing.Model LoRaMesher.Routing.Sim LoRaMesher.Routing.Arith
  LoRaMesher.Routing.Pdr LoRaMesher.Routing.Props LoRaMesher.Routing.Table
  LoRaMesher.Routing.Slice LoRaMesher.Routing.Invariants LoRaMesher.Routing.Scenarios
  LoRaMesher.Routing.Gain
