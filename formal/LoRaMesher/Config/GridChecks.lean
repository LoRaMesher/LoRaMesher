/-
  LoRaMesher.Config.GridChecks
  Agreement of the float and the exact plan on the grid, and monotonicity
  in the data slots and in the duty target.
  Every theorem here is `decide +kernel`: an evaluation of the model by the
  Lean kernel, no axiom added.
-/
import LoRaMesher.Config.Recipes

namespace LoRaMesher.Config

/-! ## Float against exact -/

/-- The C++ `float` expressions and the exact ones give the same plan for
    all 288 configurations and all 12 networks of the grid. So the general
    theorems of `Theorems.lean` speak about the plans the firmware computes
    there. -/
theorem float_agrees_on_grid : floatAgrees = true := by decide +kernel

/-! ## Monotonicity on the grid, float model -/

def gridMonoData : Bool :=
  sfs.all fun sf => bws.all fun bw => duties.all fun dd =>
    nets.all fun (n, h) => [1, 2, 3].all fun d =>
      decide ((mk sf bw d dd).sfSlots n h ≤ (mk sf bw (d + 1) dd).sfSlots n h ∧
        (mk sf bw d dd).bytesPerDay n h ≤ (mk sf bw (d + 1) dd).bytesPerDay n h)

/-- One more data slot per node never shortens the superframe and never
    lowers the bytes per day of a node, everywhere on the grid (512-slot
    ceiling). -/
theorem grid_throughput_mono : gridMonoData = true := by decide +kernel

def gridMonoDuty : Bool :=
  sfs.all fun sf => bws.all fun bw => ds.all fun d =>
    nets.all fun (n, h) =>
      decide ((mk sf bw d 10).sfSlots n h ≤ (mk sf bw d 100).sfSlots n h ∧
        (mk sf bw d 100).sfSlots n h ≤ (mk sf bw d 1000).sfSlots n h)

/-- A lower duty target never shortens the superframe: 10 %, 1 %, 0.1 %
    (512-slot ceiling). -/
theorem grid_duty_mono : gridMonoDuty = true := by decide +kernel

end LoRaMesher.Config
