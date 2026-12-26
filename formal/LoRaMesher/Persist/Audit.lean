/-
  LoRaMesher.Persist.Audit
  Axiom audit of the persistence model, run at every build: every declaration
  of the listed modules depends only on `propext`, `Classical.choice` and
  `Quot.sound`. A `sorry` or a `native_decide` anywhere makes the build fail.
-/
import Lean
import LoRaMesher.Persist.Defects
import LoRaMesher.Persist.Capture
import LoRaMesher.Persist.Ideas
import LoRaMesher.Persist.Address
import LoRaMesher.Persist.Config

open Lean Elab Command

elab "#assert_persist_axioms " mods:ident* : command => do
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

#assert_persist_axioms LoRaMesher.Persist.Bytes LoRaMesher.Persist.Snapshot
  LoRaMesher.Persist.Capture LoRaMesher.Persist.Resume LoRaMesher.Persist.ResumeProofs
  LoRaMesher.Persist.ResumeFacts LoRaMesher.Persist.Defects LoRaMesher.Persist.Restore
  LoRaMesher.Persist.Address LoRaMesher.Persist.Config LoRaMesher.Persist.Ideas
