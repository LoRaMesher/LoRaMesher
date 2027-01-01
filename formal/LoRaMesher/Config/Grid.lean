/-
  LoRaMesher.Config.Grid
  The grid of configurations, the four objectives and the dominance order.
-/
import LoRaMesher.Config.Cost

namespace LoRaMesher.Config

/-- One grid point: SF, bandwidth, data slots per node, duty target
    `1 / dutyDen`, superframe ceiling. Everything else at its default. -/
def mk (sf bw d : Nat) (dutyDen : Nat := 100) (maxSlots : Nat := 512) : Config :=
  { radio := { sf, bw }, slots := { dataSlots := d, dutyDen, maxSlots } }

def sfs : List Nat := [7, 8, 9, 10, 11, 12]
def bws : List Nat := [125, 250, 500]
def ds : List Nat := [1, 2, 3, 4]
def duties : List Nat := [100, 10]
def caps : List Nat := [255, 512]
def nets : List (Nat × Nat) :=
  [(5, 1), (5, 3), (5, 5), (10, 1), (10, 3), (10, 5), (25, 1), (25, 3), (25, 5),
   (50, 1), (50, 3), (50, 5)]

/-- Every configuration of the grid: 6 x 3 x 4 x 2 x 2 = 288. -/
def configs : List Config :=
  sfs.flatMap fun sf => bws.flatMap fun bw => ds.flatMap fun d =>
    duties.flatMap fun dd => caps.map fun mx => mk sf bw d dd mx

theorem configs_length : configs.length = 288 := by decide +kernel

/-- The four objectives for a network of `n` nodes and depth `h`:
    bytes per day one node can originate (more is better), mean uplink delay
    over `h` hops in ms (less is better), sleep of an idle leaf at hop `h`
    that hears 2 neighbours in parts per thousand (more is better), range
    proxy (more is better). -/
structure Score where
  bytesDay : Nat
  delayMs : Nat
  sleepPm : Nat
  range : Int
  deriving DecidableEq, Repr

def score (k : Config) (n h : Nat) : Score :=
  { bytesDay := k.bytesPerDay n h
    delayMs := (k.upMs n h h).getD 1 0
    sleepPm := (k.radioPm n h h 2 0 0 false).getD 2 0
    range := rangeProxy k.radio }

/-- `a` is at least as good as `b` everywhere and better somewhere. -/
def dominates (a b : Score) : Bool :=
  decide (a.bytesDay ≥ b.bytesDay ∧ a.delayMs ≤ b.delayMs ∧ a.sleepPm ≥ b.sleepPm ∧
    a.range ≥ b.range) && decide (a ≠ b)

/-- A configuration is admissible when its own duty target is met (the
    superframe ceiling did not cut the duty term) and the active band fits. -/
def admissible (k : Config) (n h : Nat) : Bool :=
  k.targetMet n h && !(k.plan n h).truncated

/-- Admissible configurations with duty target `1 / dd`. -/
def pool (dd n h : Nat) : List Config :=
  configs.filter fun k => k.slots.dutyDen == dd && admissible k n h

/-- Not dominated inside its pool. -/
def paretoIn (ks : List Config) (n h : Nat) (k : Config) : Bool :=
  ks.all fun k' => !dominates (score k' n h) (score k n h)

def pareto (dd n h : Nat) : List Config :=
  let ks := pool dd n h
  let sc := ks.map fun k => (k, score k n h)
  (sc.filter fun (_, s) => sc.all fun (_, s') => !dominates s' s).map (·.1)

/-- Short label of a grid point: `[sf, bw, d, dutyDen, maxSlots]`. -/
def Config.tag (k : Config) : List Nat :=
  [k.radio.sf, k.radio.bw, k.slots.dataSlots, k.slots.dutyDen, k.slots.maxSlots]

/-- Both versions of the float expressions give the same plan on the whole
    grid and every network. -/
def floatAgrees : Bool :=
  configs.all fun k => nets.all fun (n, h) => k.plan n h true == k.plan n h false

end LoRaMesher.Config
