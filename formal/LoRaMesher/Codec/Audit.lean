/-
  LoRaMesher.Codec.Audit
  Axiom audit of the codec model, run at every build: every declaration of
  the listed modules depends only on `propext`, `Classical.choice` and
  `Quot.sound`. A `sorry` (`sorryAx`) or a `native_decide`
  (`Lean.ofReduceBool`) anywhere in them makes the build fail. Same method
  as the other components.
-/
import Lean
import LoRaMesher.Codec.Improvements

open Lean Elab Command

elab "#assert_codec_axioms " mods:ident* : command => do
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
  if count < 200 then throwError "only {toString count} declarations checked"

#assert_codec_axioms LoRaMesher.Codec.Bytes LoRaMesher.Codec.Base LoRaMesher.Codec.Data
  LoRaMesher.Codec.Control LoRaMesher.Codec.Dispatch LoRaMesher.Codec.Spec
  LoRaMesher.Codec.Defects LoRaMesher.Codec.Improvements
