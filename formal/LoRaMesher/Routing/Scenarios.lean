/-
  LoRaMesher.Routing.Scenarios
  Three defects of the routing table, each shown on a small network that runs
  the mirrored firmware functions (`fx = false`), next to the same run with
  the proposed repair (`fx = true`).

  Common setting: superframe of 30 s, `max_hops = 5` (NetworkConfig default),
  `route_timeout_ms = 180000`, `node_timeout_ms = 300000` (defaults), tables
  small enough to fit one broadcast (no slicing). Every node runs
  `UpdateLinkStatistics` and `RemoveInactiveNodes` at each superframe start.
-/
import LoRaMesher.Routing.Sim

namespace LoRaMesher.Routing

/-! ## Defect 1: a route to a dead node never ages out

  Nodes A = 1, B = 2, C = 3, D = 4. Radio links: D-A, A-B, A-C, B-C.
  B and C both reach D through A (2 hops). D is switched off.
  A notices (10 missed tables), drops D and stops advertising it. B and C keep
  advertising D to each other. Each advertisement is worse than the route the
  receiver holds, so the route is not changed, but DV:1140 refreshes
  `last_seen` anyway. Neither B nor C ever expires D. -/

def ghostStart : Net := [{ self := 1 }, { self := 2 }, { self := 3 }, { self := 4 }]

/-- D alive: D is heard by A, A by B, C and D, B by A and C, C by A and B. -/
def ghostAlive : List (Addr × List Addr) := [(4, [1]), (1, [2, 3, 4]), (2, [1, 3]), (3, [1, 2])]

/-- D switched off. -/
def ghostDead : List (Addr × List Addr) := [(1, [2, 3]), (2, [1, 3]), (3, [1, 2])]

/-- 8 superframes with D alive, then `k` superframes with D off. -/
def ghostRun (fx : Bool) (k : Nat) : Net :=
  let p := Net.run fx 5 180000 300000 30000 ghostAlive 8 ghostStart 0
  (Net.run fx 5 180000 300000 30000 ghostDead k p.1 p.2).1

set_option maxRecDepth 1000000 in
/-- Before D is switched off the network has converged: A reaches D
    directly, B and C through A. -/
theorem ghost_converged :
    ((ghostRun false 0).get 1).route 4 = some (4, 1) ∧
    ((ghostRun false 0).get 2).route 4 = some (1, 2) ∧
    ((ghostRun false 0).get 3).route 4 = some (1, 2) := by decide

set_option maxRecDepth 1000000 in
/-- DEFECT. 40 superframes (20 minutes) after D was switched off, with a
    route timeout of 3 minutes and a node timeout of 5 minutes, A has removed
    D from its table, yet B and C still hold an active route to D through A. -/
theorem defect_ghost_route :
    getNode ((ghostRun false 40).get 1).nodes 4 = none ∧
    ((ghostRun false 40).get 2).route 4 = some (1, 2) ∧
    ((ghostRun false 40).get 3).route 4 = some (1, 2) := by decide

set_option maxRecDepth 1000000 in
/-- With the repair, 40 superframes after D was switched off no node holds
    D any more. -/
theorem fixed_ghost_route :
    getNode ((ghostRun true 40).get 1).nodes 4 = none ∧
    getNode ((ghostRun true 40).get 2).nodes 4 = none ∧
    getNode ((ghostRun true 40).get 3).nodes 4 = none := by decide

set_option maxRecDepth 1000000 in
/-- The repair does not change the converged state while D is alive. -/
theorem fixed_ghost_converged :
    ((ghostRun true 0).get 1).route 4 = some (4, 1) ∧
    ((ghostRun true 0).get 2).route 4 = some (1, 2) ∧
    ((ghostRun true 0).get 3).route 4 = some (1, 2) := by decide

/-! ## Defect 2: a permanent routing loop

  Nodes A = 1, B = 2, E = 3, D = 4. Radio links: D-A, A-B, B-E good, A-E
  weak (works every second superframe, in both directions). E therefore
  reaches D through B (3 hops, cost 3 * 65536 / 241) and not through A
  (2 hops over the weak link, cost 2 * 65536 / 127).
  D is switched off. A marks D inactive. A then hears E advertise D
  (3 hops, next hop B, so the split-horizon test does not apply). After
  `reactivation_threshold_ = 2` such tables A installs D through E with 4
  hops. Now A -> E -> B -> A. B hears A advertise D with 4 hops, which is
  worse than the 2 hops B holds through A, so B ignores it. The three routes
  refresh each other for ever. -/

def loopStart : Net := [{ self := 1 }, { self := 2 }, { self := 3 }, { self := 4 }]

def loopAliveGood : List (Addr × List Addr) := [(4, [1]), (1, [2, 3, 4]), (2, [1, 3]), (3, [1, 2])]
def loopAliveBad : List (Addr × List Addr) := [(4, [1]), (1, [2, 4]), (2, [1, 3]), (3, [2])]
def loopDeadGood : List (Addr × List Addr) := [(1, [2, 3]), (2, [1, 3]), (3, [1, 2])]
def loopDeadBad : List (Addr × List Addr) := [(1, [2]), (2, [1, 3]), (3, [2])]

/-- `k` pairs of superframes, the first with the A-E link working, the
    second without. -/
def runAlt (fx : Bool) (a b : List (Addr × List Addr)) : Nat → Net → UInt32 → Net × UInt32
  | 0, net, now => (net, now)
  | k + 1, net, now =>
    let n1 := net.superframe fx 5 180000 300000 now a
    let n2 := n1.superframe fx 5 180000 300000 (now + 30000) b
    runAlt fx a b k n2 (now + 60000)

/-- 10 minutes with D alive, then `k` minutes with D off. -/
def loopRun (fx : Bool) (k : Nat) : Net :=
  let p := runAlt fx loopAliveGood loopAliveBad 10 loopStart 0
  (runAlt fx loopDeadGood loopDeadBad k p.1 p.2).1

/-- Follow next hops toward `dst` from `start` for `k` steps (the path a
    DATA packet takes, `FindNextHop` at each node). -/
def Net.walk (net : Net) (dst : Addr) : Nat → Addr → List Addr
  | 0, _ => []
  | k + 1, a =>
    let nh := (net.get a).findNextHop dst
    nh :: Net.walk net dst k nh

set_option maxRecDepth 1000000 in
/-- Converged state with D alive: A direct, B through A, E through B. -/
theorem loop_converged :
    ((loopRun false 0).get 1).route 4 = some (4, 1) ∧
    ((loopRun false 0).get 2).route 4 = some (1, 2) ∧
    ((loopRun false 0).get 3).route 4 = some (2, 3) := by decide

set_option maxRecDepth 1000000 in
/-- DEFECT. 30 minutes after D was switched off the three nodes hold active
    routes to D that form a cycle: A through E (4 hops), E through B
    (3 hops), B through A (2 hops). The hop count does not decrease along the
    next hops: B (2 hops) points to A (4 hops). -/
theorem defect_routing_loop :
    ((loopRun false 30).get 1).route 4 = some (3, 4) ∧
    ((loopRun false 30).get 3).route 4 = some (2, 3) ∧
    ((loopRun false 30).get 2).route 4 = some (1, 2) := by decide

set_option maxRecDepth 1000000 in
/-- DEFECT, as a packet sees it: a DATA packet for D that starts at A is
    forwarded A -> E -> B -> A -> E -> B -> A. It dies only when its TTL
    (2 * max_hops) runs out. -/
theorem defect_routing_loop_walk :
    (loopRun false 30).walk 4 6 1 = [3, 2, 1, 3, 2, 1] := by decide

set_option maxRecDepth 1000000 in
/-- The loop is already there 12 minutes after D was switched off. -/
theorem defect_routing_loop_early :
    (loopRun false 12).walk 4 3 1 = [3, 2, 1] := by decide

set_option maxRecDepth 1000000 in
/-- With the repair, 30 minutes after D was switched off no node holds D. -/
theorem fixed_routing_loop :
    getNode ((loopRun true 30).get 1).nodes 4 = none ∧
    getNode ((loopRun true 30).get 2).nodes 4 = none ∧
    getNode ((loopRun true 30).get 3).nodes 4 = none := by decide

set_option maxRecDepth 1000000 in
/-- The repair does not change the converged state while D is alive. -/
theorem fixed_loop_converged :
    ((loopRun true 0).get 1).route 4 = some (4, 1) ∧
    ((loopRun true 0).get 2).route 4 = some (1, 2) ∧
    ((loopRun true 0).get 3).route 4 = some (2, 3) := by decide

/-! ## Defect 3: a relayed `reception_quality` hides a one-way link

  Nodes A = 1, B = 2, D = 4. A hears D and D hears A. A and B hear each
  other. D hears B, but B never hears D (one-way link).
  A and D run alone for 5 superframes, so A advertises D with a non-zero
  `reception_quality` (A's own reception rate of D). Then B appears. B learns
  D from A's table and copies the whole wire entry (DV:1150), including A's
  `reception_quality`. `ToRoutingTableEntry` overwrites that field only after
  3 direct receptions, so B advertises D with A's value. D reads the value as
  "B hears me" (`GetReceptionQualityFor`), never judges the link one-way and
  keeps B as a direct neighbour. Everything D sends to B is lost. -/

def echoStart : Net := [{ self := 1 }, { self := 2 }, { self := 4 }]
def echoPre : List (Addr × List Addr) := [(4, [1]), (1, [4])]
def echoTx : List (Addr × List Addr) := [(4, [1]), (1, [2, 4]), (2, [1, 4])]

/-- 5 superframes with A and D only, then `k` superframes with B. -/
def echoRun (fx : Bool) (k : Nat) : Net :=
  let p := Net.run fx 5 180000 300000 30000 echoPre 5 echoStart 0
  (Net.run fx 5 180000 300000 30000 echoTx k p.1 p.2).1

/-- Direct receptions node `a` has counted from `b`, and the
    `reception_quality` node `a` advertises for `b`. -/
def heardAndAdvertised (fx : Bool) (net : Net) (a b : Addr) : Option (UInt32 × UInt8) :=
  (getNode (net.get a).nodes b).map fun n => (n.stats.received, (n.toEntry fx).rq)

/-- What node `a` believes about its link to `b`:
    (remote quality, judged one-way, link quality). -/
def linkBelief (net : Net) (a b : Addr) : Option (UInt8 × Bool × UInt8) :=
  (getNode (net.get a).nodes b).map fun n =>
    (n.stats.remoteQ, n.stats.isUnidirectional, n.stats.quality)

set_option maxRecDepth 1000000 in
/-- DEFECT. After 12 superframes B has received nothing from D (0 direct
    receptions) and still advertises a reception quality of 231 for D. D
    believes B hears it (remote quality 231, not one-way, link quality 234)
    and routes to B directly. -/
theorem defect_reception_quality_echo :
    heardAndAdvertised false (echoRun false 12) 2 4 = some (0, 231) ∧
    linkBelief (echoRun false 12) 4 2 = some (231, false, 234) ∧
    ((echoRun false 12).get 4).route 2 = some (2, 1) := by decide

set_option maxRecDepth 1000000 in
/-- With the repair B advertises 0 for D, D judges the link one-way (link
    quality 1) and reaches B through A. -/
theorem fixed_reception_quality_echo :
    heardAndAdvertised true (echoRun true 12) 2 4 = some (0, 0) ∧
    linkBelief (echoRun true 12) 4 2 = some (0, true, 1) ∧
    ((echoRun true 12).get 4).route 2 = some (1, 2) := by decide

/-- The repaired `ToRoutingTableEntry` advertises a reception quality only
    for a node heard directly at least `kMinSamplesForQuality` times. This is
    the sentence of PROTOCOL_SPEC.md section 4.3 ("`reception_quality` is left
    at 0 in advertised entries"), for every node state. -/
theorem fixed_reception_quality_needs_receptions (n : Node) (h : (n.toEntry true).rq ≠ 0) :
    n.stats.received ≥ 3 := by
  unfold Node.toEntry at h
  by_cases h3 : n.stats.received ≥ 3
  · exact h3
  · simp [h3] at h

end LoRaMesher.Routing
