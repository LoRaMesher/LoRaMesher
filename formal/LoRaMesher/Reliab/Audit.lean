/-
  LoRaMesher.Reliab.Audit
  Axiom audit of the reliable-delivery, de-duplication and queue model, run at
  every build: every declaration of the listed modules depends only on
  `propext`, `Classical.choice` and `Quot.sound`. A missing proof or a
  compiled decision procedure anywhere in them makes the build fail.
-/
import Lean
import LoRaMesher.Reliab.Time
import LoRaMesher.Reliab.Rtt
import LoRaMesher.Reliab.Cache
import LoRaMesher.Reliab.Windows
import LoRaMesher.Reliab.WindowsDefects
import LoRaMesher.Reliab.Delivery
import LoRaMesher.Reliab.Queue
import LoRaMesher.Reliab.Forward

open Lean Elab Command

namespace LoRaMesher.Reliab

elab "#assert_reliab_axioms " mods:ident* : command => do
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

#assert_reliab_axioms LoRaMesher.Reliab.Time LoRaMesher.Reliab.Rtt LoRaMesher.Reliab.Cache
  LoRaMesher.Reliab.Windows LoRaMesher.Reliab.WindowsDefects LoRaMesher.Reliab.Delivery
  LoRaMesher.Reliab.Queue LoRaMesher.Reliab.Forward

end LoRaMesher.Reliab
