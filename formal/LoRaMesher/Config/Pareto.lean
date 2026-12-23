/-
  LoRaMesher.Config.Pareto
  Which term sizes the superframe on the grid, and the Pareto counts.
  Every theorem here is `decide +kernel`: an evaluation of the model by the
  Lean kernel, no axiom added.
-/
import LoRaMesher.Config.Recipes

namespace LoRaMesher.Config

/-- Which term decides the size. Of the 1728 plans with a 1 % target the
    duty term decides 1664. Of the 1728 plans with a 10 % target it decides
    28: there the 30 % sleep floor sets the superframe. -/
theorem which_term_decides :
    (((configs.filter fun k => k.slots.dutyDen == 100).flatMap fun k =>
        nets.map fun (n, h) => k.plan n h).countP fun p => p.total == p.dutySlots) = 1664 ∧
    (((configs.filter fun k => k.slots.dutyDen == 10).flatMap fun k =>
        nets.map fun (n, h) => k.plan n h).countP fun p => p.total == p.dutySlots) = 28 := by
  decide +kernel

/-! ## Pareto counts -/

/-- 10 nodes, depth 3. With a 1 % target 100 of the 144 configurations meet
    it and none of them is dominated. With a 10 % target all 144 meet it and
    130 are not dominated. -/
theorem pareto_counts_10_3 :
    [(pool 100 10 3).length, (pareto 100 10 3).length, (pool 10 10 3).length,
     (pareto 10 10 3).length] = [100, 100, 144, 130] := by
  decide +kernel

/-- 50 nodes, depth 3: 77 admissible at 1 %, 73 of them not dominated. -/
theorem pareto_counts_50_3 :
    [(pool 100 50 3).length, (pareto 100 50 3).length] = [77, 73] := by
  decide +kernel

/-- A dominated choice: SF8 at 500 kHz against SF7 at 250 kHz, 10 % target.
    Same bytes per day, same delay, same sleep, 0.5 dB less range proxy. -/
theorem sf8_bw500_dominated :
    dominates (score (mk 7 250 2 10) 10 3) (score (mk 8 500 2 10) 10 3) = true ∧
    score (mk 7 250 2 10) 10 3 = ⟨2352000, 43650, 595, -30⟩ ∧
    score (mk 8 500 2 10) 10 3 = ⟨2352000, 43650, 595, -35⟩ := by
  decide +kernel

/-- The defaults are not dominated in the 1 % pool for 10 nodes at depth 3. -/
theorem default_not_dominated : paretoIn (pool 100 10 3) 10 3 (mk 7 125 2) = true := by
  decide +kernel

end LoRaMesher.Config
