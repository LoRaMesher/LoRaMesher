/-
  LoRaMesher.Routing.Sim
  A small network of routing tables, to run the mirrored functions the way
  NetworkService drives them. Used by the scenario theorems.
-/
import LoRaMesher.Routing.Model

namespace LoRaMesher.Routing

/-- A network: one routing table per node. -/
abbrev Net := List Table

/-- Apply `f` to the table of node `a`. -/
def Net.at (net : Net) (a : Addr) (f : Table → Table) : Net :=
  net.map fun t => if t.self == a then f t else t

/-- The table of node `a`. -/
def Net.get (net : Net) (a : Addr) : Table :=
  (net.find? fun t => t.self == a).getD { self := a }

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::CreateRoutingTableMessage
/-- NS:1367-1405 `CreateRoutingTableMessage` with a slice capacity of 24
    entries (`kMaxRoutingEntries`), followed by the pre-send callback
    `NotifyLocalRoutingBroadcast`. Returns the sender and the entries. -/
def broadcastOf (fx : Bool) (s : Table) : Table × List Entry :=
  let r := s.nextSlice fx s.self 24
  (r.1.notifyLocalBroadcast, r.2)

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ProcessRoutingTableMessage
/-- NS:342-412 `NetworkService::ProcessRoutingTableMessage`: local link
    quality is read from the entries, the absent threshold is 1 when the table
    is not sliced, `max_hops` is the configured one. Source capabilities and
    data slots are 0 here. -/
def receive (fx : Bool) (maxHops : UInt8) (src : Addr) (es : List Entry) (ts : UInt32)
    (r : Table) : Table :=
  r.process fx src es ts (receptionQualityFor es r.self) maxHops 0 0 1

/-- Node `s` sends its table at time `ts`, the nodes in `rx` receive it. -/
def Net.send (fx : Bool) (maxHops : UInt8) (net : Net) (s : Addr) (rx : List Addr) (ts : UInt32) : Net :=
  let b := broadcastOf fx (net.get s)
  let net1 := net.at s fun _ => b.1
  rx.foldl (fun acc r => acc.at r (receive fx maxHops s b.2 ts)) net1

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::HandleSuperframeStart
/-- NS:3440-3464 `HandleSuperframeStart` on every node: link statistics, then
    route cleanup. -/
def Net.superframeStart (fx : Bool) (net : Net) (now routeTimeout nodeTimeout : UInt32) : Net :=
  net.map fun t => t.updateLinkStatistics.removeInactive fx now routeTimeout nodeTimeout

/-- One superframe: start-of-superframe work at `now`, then each listed
    transmission `(sender, receivers)` in order, 100 ms apart. -/
def Net.superframe (fx : Bool) (maxHops : UInt8) (routeTimeout nodeTimeout : UInt32)
    (net : Net) (now : UInt32) (txs : List (Addr × List Addr)) : Net :=
  let net0 := net.superframeStart fx now routeTimeout nodeTimeout
  (txs.foldl (fun (acc : Net × UInt32) tx =>
      (acc.1.send fx maxHops tx.1 tx.2 acc.2, acc.2 + 100)) (net0, now + 100)).1

/-- `k` superframes of `period` ms with the same transmissions. -/
def Net.run (fx : Bool) (maxHops : UInt8) (routeTimeout nodeTimeout period : UInt32)
    (txs : List (Addr × List Addr)) : Nat → Net → UInt32 → Net × UInt32
  | 0, net, now => (net, now)
  | k + 1, net, now =>
    Net.run fx maxHops routeTimeout nodeTimeout period txs k
      (net.superframe fx maxHops routeTimeout nodeTimeout now txs) (now + period)

/-- Short view of a table: (destination, next hop, hops, quality, active). -/
def Table.view (t : Table) : List (Addr × Addr × UInt8 × UInt8 × Bool) :=
  t.nodes.map fun n => (n.dest, n.nextHop, n.hop, n.q, n.active)

/-- The route a node holds for a destination, if active: (next hop, hops). -/
def Table.route (t : Table) (d : Addr) : Option (Addr × UInt8) :=
  match getNode t.nodes d with
  | some n => if n.active then some (n.nextHop, n.hop) else none
  | none => none

end LoRaMesher.Routing
