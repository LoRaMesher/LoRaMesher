/-
  LoRaMesher.Routing.Model
  Lean mirror of the distance-vector routing table of LoRaMesher 2.0 at the
  audited commit 6f8ef0a. Every definition names the C++ it mirrors. Integer
  widths, wraparound, truncating casts and the order of operations follow the
  C++.

  Abbreviations of C++ files:
    DV   = src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp
    NNR  = src/types/protocols/lora_mesh/network_node_route.cpp
    PDR  = src/types/protocols/lora_mesh/sliding_window_pdr.hpp
    RTM  = src/types/messages/loramesher/routing_table_message.cpp
    NS   = src/protocols/lora_mesh/services/network_service.cpp

  Functions that exist in two versions take a flag `fx : Bool`. `fx = false`
  is the firmware as it is. `fx = true` is the proposed repair. The two
  differ only at the places marked `FIX`.
-/
import LoRaMesher.Basic

namespace LoRaMesher.Routing

/-! ## Sliding window PDR (PDR, `SlidingWindowPDR<16>`) -/

/-- PDR:124-126, the three private members. -/
structure Window where
  window : UInt32 := 0
  position : UInt8 := 0
  total : UInt8 := 0
deriving DecidableEq, Repr, Inhabited

-- mirrors: src/types/protocols/lora_mesh/sliding_window_pdr.hpp::SlidingWindowPDR::PopCount
/-- PDR:108-121 `PopCount`. The portable loop: add the low bit, shift right,
    at most 32 times. -/
def popCountGo : Nat → Nat → Nat
  | 0, _ => 0
  | f + 1, n => n % 2 + popCountGo f (n / 2)

-- mirrors: src/types/protocols/lora_mesh/sliding_window_pdr.hpp::SlidingWindowPDR::PopCount
def popCount (v : UInt32) : Nat := popCountGo 32 v.toNat

-- mirrors: src/types/protocols/lora_mesh/sliding_window_pdr.hpp::SlidingWindowPDR::Expect
/-- PDR:28-34 `Expect`. `(position_ + 1) % WindowSize` is computed in `int`. -/
def Window.expect (w : Window) : Window :=
  let p : UInt8 := ((w.position.toNat + 1) % 16).toUInt8
  { window := w.window &&& ~~~((1 : UInt32) <<< p.toUInt32)
    position := p
    total := if w.total < 16 then w.total + 1 else w.total }

-- mirrors: src/types/protocols/lora_mesh/sliding_window_pdr.hpp::SlidingWindowPDR::Received
/-- PDR:41 `Received`. -/
def Window.received (w : Window) : Window :=
  { w with window := w.window ||| ((1 : UInt32) <<< w.position.toUInt32) }

-- mirrors: src/types/protocols/lora_mesh/sliding_window_pdr.hpp::SlidingWindowPDR::GetPDR
/-- PDR:51-60 `GetPDR`. `count` is cast to `uint8_t`, the product and the
    quotient are computed in `int`, the result is cast to `uint8_t`. -/
def Window.pdr (w : Window) : UInt8 :=
  if w.total == 0 then 0
  else
    let count := popCount w.window % 256
    let eff := if w.total < 16 then w.total.toNat else 16
    (count * 255 / eff).toUInt8

-- mirrors: src/types/protocols/lora_mesh/sliding_window_pdr.hpp::SlidingWindowPDR::IsReady
/-- PDR:65 `IsReady`. -/
def Window.isReady (w : Window) : Bool := w.total ≥ 16

/-! ## Link quality statistics (NNR, `LinkQualityStats`) -/

/-- network_node_route.hpp:48-66. `last_rssi`, `last_snr` (floats, only
    logged) are left out. -/
structure Stats where
  expected : UInt32 := 0
  received : UInt32 := 0
  lastMessageTime : UInt32 := 0
  remoteQ : UInt8 := 0
  remoteAbsentStreak : UInt8 := 0
  localBroadcasts : UInt8 := 0
  consecutiveMissed : UInt8 := 0
  ewma : UInt8 := 64
  recovery : UInt8 := 0
  probe : UInt8 := 0
  alpha : UInt8 := 77
  window : Window := {}
deriving DecidableEq, Repr, Inhabited

-- mirrors: src/types/protocols/lora_mesh/network_node_route.cpp::NetworkNodeRoute::LinkQualityStats::IsUnidirectional
/-- NNR:52-55 `IsUnidirectional`. -/
def Stats.isUnidirectional (s : Stats) : Bool :=
  s.remoteQ == 0 && s.remoteAbsentStreak > 0 && s.expected ≥ 3

-- mirrors: src/types/protocols/lora_mesh/network_node_route.cpp::NetworkNodeRoute::LinkQualityStats::CalculateQuality
/-- NNR:15-50 `CalculateQuality`. -/
def Stats.quality (s : Stats) : UInt8 :=
  if s.received < 3 then
    let cap : UInt8 := if s.remoteQ > 0 then min s.remoteQ 64 else 64
    if s.expected > s.received + 1 then min cap s.ewma else cap
  else
    let localQ : UInt8 := if s.window.isReady then s.window.pdr else s.ewma
    if s.remoteQ > 0 then
      let bottleneck := (min localQ s.remoteQ).toNat
      let average := (localQ.toNat + s.remoteQ.toNat) / 2
      ((bottleneck * 7 + average * 3) / 10).toUInt8
    else if s.isUnidirectional then 1
    else localQ

-- mirrors: src/types/protocols/lora_mesh/network_node_route.cpp::NetworkNodeRoute::LinkQualityStats::RecordLocalBroadcast
/-- NNR:57-61 `RecordLocalBroadcast`. -/
def Stats.recordLocalBroadcast (s : Stats) : Stats :=
  if s.received > 0 && s.localBroadcasts < 255 then
    { s with localBroadcasts := s.localBroadcasts + 1 }
  else s

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ScheduleRoutingMessageExpectations
-- mirrors: src/types/protocols/lora_mesh/network_node_route.cpp::NetworkNodeRoute::LinkQualityStats::ExpectMessage
/-- NNR:77-88 `ExpectMessage`. The decay is computed in `int` and fits. The
    two increments wrap as `uint32_t` and `uint8_t`. -/
def Stats.expect (s : Stats) : Stats :=
  let ewma : UInt8 :=
    if s.consecutiveMissed > 0 then ((256 - s.alpha.toNat) * s.ewma.toNat / 256).toUInt8
    else s.ewma
  { s with ewma := ewma
           expected := s.expected + 1
           consecutiveMissed := s.consecutiveMissed + 1
           window := s.window.expect }

-- mirrors: src/types/protocols/lora_mesh/network_node_route.cpp::NetworkNodeRoute::LinkQualityStats::ReceivedMessage
/-- NNR:90-111 `ReceivedMessage`. -/
def Stats.receivedMsg (s : Stats) (now : UInt32) : Stats :=
  let s1 : Stats :=
    if s.received == 0 && s.expected == 0 then
      { s with expected := s.expected + 1, window := s.window.expect }
    else s
  { s1 with received := s1.received + 1
            lastMessageTime := now
            consecutiveMissed := 0
            ewma := ((s1.alpha.toNat * 255 + (256 - s1.alpha.toNat) * s1.ewma.toNat) / 256).toUInt8
            window := s1.window.received }

-- mirrors: src/types/protocols/lora_mesh/network_node_route.cpp::NetworkNodeRoute::LinkQualityStats::UpdateRemoteQuality
/-- NNR:113-152 `UpdateRemoteQuality`. `kRemoteUpAlpha = 51`,
    `kRemoteDownAlpha = 192`, `kUnidirectionalGraceBroadcasts = 4`. -/
def Stats.updateRemote (s : Stats) (quality absentThreshold : UInt8) : Stats :=
  if quality > 0 then
    let rq : UInt8 :=
      if s.remoteQ == 0 then quality
      else
        let alpha : Nat := if quality ≥ s.remoteQ then 51 else 192
        ((alpha * quality.toNat + (256 - alpha) * s.remoteQ.toNat) / 256).toUInt8
    { s with remoteQ := rq, remoteAbsentStreak := 0 }
  else if s.localBroadcasts < 4 then s
  else
    let streak : UInt8 :=
      if s.remoteAbsentStreak < 255 then s.remoteAbsentStreak + 1 else s.remoteAbsentStreak
    { s with remoteAbsentStreak := streak
             remoteQ := if streak ≥ absentThreshold then 0 else s.remoteQ }

/-! ## Wire entry and table node -/

/-- routing_table_entry.hpp:21-38 `RoutingTableEntry`, the 10 bytes on air. -/
structure Entry where
  dest : Addr := 0
  hop : UInt8 := 0
  q : UInt8 := 0
  slots : UInt8 := 0
  caps : UInt8 := 0
  csi : UInt8 := 0xFF
  rq : UInt8 := 0
  nextHop : Addr := 0
deriving DecidableEq, Repr, Inhabited

/-- network_node_route.hpp `NetworkNodeRoute`. `dest hop q slots caps rq` are
    the fields of `routing_entry` that are read back. `routing_entry.next_hop`
    and `routing_entry.control_slot_index` are always overwritten by
    `ToRoutingTableEntry` and are left out, as is `path_rtt`. -/
structure Node where
  dest : Addr := 0
  hop : UInt8 := 0
  q : UInt8 := 0
  slots : UInt8 := 0
  caps : UInt8 := 0
  rq : UInt8 := 0
  lastSeen : UInt32 := 0
  isNM : Bool := false
  nextHop : Addr := 0
  lastUpdated : UInt32 := 0
  active : Bool := false
  stats : Stats := {}
  csi : UInt8 := 0xFF
deriving DecidableEq, Repr, Inhabited

-- mirrors: src/types/protocols/lora_mesh/network_node_route.cpp::NetworkNodeRoute::IsExpired
/-- NNR:196-199 `IsExpired`. Unsigned 32-bit subtraction. -/
def Node.isExpired (n : Node) (now timeout : UInt32) : Bool :=
  now - n.lastSeen > timeout

-- mirrors: src/types/protocols/lora_mesh/network_node_route.cpp::NetworkNodeRoute::IsDirectNeighbor
/-- NNR:201-203 `IsDirectNeighbor`. -/
def Node.isDirectNeighbor (n : Node) : Bool := n.hop == 1 && n.active

-- mirrors: src/types/protocols/lora_mesh/network_node_route.cpp::NetworkNodeRoute::CalculateRouteCost
/-- NNR:211-222 `CalculateRouteCost`. `hop_count * 65536u` is `uint32_t`
    (at most 255 * 65536, no overflow). -/
def routeCost (hop q : UInt8) : UInt16 :=
  if q == 0 then 65535
  else (min (hop.toUInt32 * 65536 / q.toUInt32) 65535).toUInt16

-- mirrors: src/types/protocols/lora_mesh/network_node_route.cpp::NetworkNodeRoute::IsBetterRouteThan
/-- NNR:224-245 `IsBetterRouteThan`, `this` = (active₁, hop₁, q₁). -/
def isBetterRoute (a1 : Bool) (h1 q1 : UInt8) (a2 : Bool) (h2 q2 : UInt8) : Bool :=
  if a1 && !a2 then true
  else if !a1 && a2 then false
  else
    let c1 := routeCost h1 q1
    let c2 := routeCost h2 q2
    if c1 != c2 then c1 < c2 else h1 < h2

-- mirrors: src/types/protocols/lora_mesh/network_node_route.cpp::NetworkNodeRoute::UpdateRouteInfo
/-- NNR:280-312 `UpdateRouteInfo` (the `path_rtt` reset is left out). -/
def Node.updateRouteInfo (n : Node) (nh : Addr) (hop q : UInt8) (now : UInt32) : Node :=
  { n with nextHop := nh, hop := hop, q := q, lastSeen := now, lastUpdated := now, active := true }

-- mirrors: src/types/protocols/lora_mesh/network_node_route.cpp::NetworkNodeRoute::ToRoutingTableEntry
/-- NNR:374-385 `ToRoutingTableEntry`.
    FIX: `reception_quality` is cleared when there are fewer than
    `kMinSamplesForQuality` direct receptions. The firmware keeps whatever
    `routing_entry.reception_quality` holds. -/
def Node.toEntry (fx : Bool) (n : Node) : Entry :=
  { dest := n.dest, hop := n.hop, q := n.q, slots := n.slots, caps := n.caps
    csi := n.csi
    rq := if n.stats.received ≥ 3 then
            (if n.stats.window.isReady then n.stats.window.pdr else n.stats.ewma)
          else if fx then 0 else n.rq
    nextHop := n.nextHop }

/-! ## The table -/

/-- distance_vector_routing_table.hpp:253-320, the members that decide
    behaviour. `max_nodes_` and the cursors are `size_t` (modelled as `Nat`,
    they stay far below 2^32). The capability memory
    (`remembered_capabilities_`), the callback and the counters are left out. -/
structure Table where
  self : Addr
  nodes : List Node := []
  maxNodes : Nat := 50
  maxHops : UInt8 := 10
  ewmaAlpha : UInt8 := 77
  inactivationThreshold : UInt8 := 10
  reactivationThreshold : UInt8 := 2
  cursorNormal : Nat := 0
  cursorPriority : Nat := 0
  pendingNormal : Nat := 0
  pendingPriority : Nat := 0
deriving DecidableEq, Repr

-- mirrors: src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::GetNode
-- mirrors: src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::GetNode#2
/-- DV:1189-1207 `GetNode`: first node with that destination. -/
def getNode (nodes : List Node) (a : Addr) : Option Node :=
  nodes.find? (fun n => n.dest == a)

/-- Write through the iterator returned by `GetNode`: apply `f` to the first
    node with destination `a`. -/
def modFirst (a : Addr) (f : Node → Node) : List Node → List Node
  | [] => []
  | n :: ns => if n.dest == a then f n :: ns else n :: modFirst a f ns

-- mirrors: src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::WouldExceedLimit
/-- DV:1257-1259 `WouldExceedLimit`. -/
def Table.wouldExceed (t : Table) : Bool :=
  t.maxNodes > 0 && t.nodes.length ≥ t.maxNodes

-- mirrors: src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::RemoveOldestNode
/-- DV:1266-1276, the search loop of `RemoveOldestNode`: index of the first
    non-manager node with the smallest raw `last_seen` below the running
    minimum, which starts at `UINT32_MAX`. -/
def oldestGo : List Node → Nat → UInt32 → Option Nat → Option Nat
  | [], _, _, best => best
  | n :: ns, i, t, best =>
    if !n.isNM && n.lastSeen < t then oldestGo ns (i + 1) n.lastSeen (some i)
    else oldestGo ns (i + 1) t best

/-- FIX for `RemoveOldestNode`: the node to evict is the non-manager node,
    other than `protect`, with the largest age `now - last_seen` (unsigned,
    correct across the wrap of the millisecond counter). First one wins ties. -/
def oldestFixed (now : UInt32) (protect : Addr) : List Node → Option Node
  | [] => none
  | n :: ns =>
    match oldestFixed now protect ns with
    | none => if !n.isNM && n.dest != protect then some n else none
    | some m =>
      if !n.isNM && n.dest != protect && now - n.lastSeen ≥ now - m.lastSeen then some n
      else some m

/-- Erase the first node with destination `a` (`nodes_.erase(it)`). -/
def eraseFirst (a : Addr) : List Node → List Node
  | [] => []
  | n :: ns => if n.dest == a then ns else n :: eraseFirst a ns

-- mirrors: src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::RemoveOldestNode
/-- DV:1261-1290 `RemoveOldestNode`. Returns the table and the C++ result.
    With `fx`, `now` is the current time and `protect` the address that must
    survive (the source of the message being processed, 0 for none). -/
def Table.removeOldest (fx : Bool) (now : UInt32) (protect : Addr) (t : Table) : Table × Bool :=
  if fx then
    match oldestFixed now protect t.nodes with
    | some m => ({ t with nodes := eraseFirst m.dest t.nodes }, true)
    | none => (t, false)
  else
    match oldestGo t.nodes 0 0xFFFFFFFF none with
    | some i => ({ t with nodes := t.nodes.eraseIdx i }, true)
    | none => (t, false)

-- mirrors: src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::CalculateComprehensiveLinkQuality
/-- DV:1292-1307 `CalculateComprehensiveLinkQuality`. -/
def comprehensiveQuality (nodes : List Node) (a : Addr) : UInt8 :=
  match getNode nodes a with
  | some n => if n.stats.received > 0 then n.stats.quality else n.q
  | none => 128

-- mirrors: src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::FindNextHop
-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::FindNextHop
/-- DV:32-63 `FindNextHop`. 0 means no route. -/
def Table.findNextHop (t : Table) (dst : Addr) : Addr :=
  if dst == t.self then t.self
  else
    let step := fun (acc : Addr × UInt16 × UInt8) (n : Node) =>
      if n.dest == dst && n.active then
        let cost := routeCost n.hop n.q
        if cost < acc.2.1 || (cost == acc.2.1 && n.hop < acc.2.2) then (n.nextHop, cost, n.hop)
        else acc
      else acc
    (t.nodes.foldl step (0, 65535, 255)).1

-- mirrors: src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::RemoveInactiveNodes
-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::RemoveInactiveNodes
/-- DV:333-375 `RemoveInactiveNodes`.
    FIX: when a direct neighbour is marked inactive by the timeout, the active
    multi-hop routes through it are marked inactive too, as
    `UpdateLinkStatistics` does (DV:762-772). The firmware leaves them. -/
def Table.removeInactive (fx : Bool) (t : Table) (now routeTimeout nodeTimeout : UInt32) : Table :=
  let marked := t.nodes.map fun n =>
    if n.isExpired now routeTimeout && n.active then { n with active := false } else n
  let lost := (t.nodes.filter fun n =>
    n.isExpired now routeTimeout && n.active && n.hop == 1).map (·.dest)
  let cascaded :=
    if fx then
      marked.map fun o =>
        if o.active && o.hop > 1 && lost.contains o.nextHop then
          { o with active := false, stats := { o.stats with recovery := 0 } }
        else o
    else marked
  { t with nodes := cascaded.filter fun n => !n.isExpired now nodeTimeout }

-- mirrors: src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::RefreshRoute
/-- DV:321-331 `RefreshRoute`. -/
def Table.refreshRoute (t : Table) (dst : Addr) (now : UInt32) : Table :=
  match getNode t.nodes dst with
  | some n => if n.active then { t with nodes := modFirst dst (fun m => { m with lastSeen := now }) t.nodes } else t
  | none => t

-- mirrors: src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::DegradeRouteQuality
/-- DV:549-557 `DegradeRouteQuality`. -/
def Table.degradeRouteQuality (t : Table) (dst : Addr) (q : UInt8) : Table :=
  { t with nodes := modFirst dst (fun m => if m.q > q then { m with q := q } else m) t.nodes }

/-! ## Broadcast slicing -/

-- mirrors: src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::GetNextBroadcastSlice
/-- DV:465-492, the priority part of a slice: the entries and the next
    priority cursor. `hasNormal` reserves one place for the normal rotation. -/
def priorityPart (prio : List Entry) (hasNormal : Bool) (cursorP maxEntries : Nat) : List Entry × Nat :=
  let pb0 := prio.length
  let pb1 := if hasNormal then min pb0 (maxEntries - 1) else pb0
  let pb := min pb1 maxEntries
  if pb > 0 then
    if prio.length ≤ pb then (prio, 0)
    else
      let c := if cursorP ≥ prio.length then 0 else cursorP
      ((List.range pb).map (fun i => prio.getD ((c + i) % prio.length) {}),
       (c + pb) % prio.length)
  else ([], cursorP)

-- mirrors: src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::GetNextBroadcastSlice
/-- DV:494-504, the normal part of a slice with `nb` places left: the
    entries and the next normal cursor. -/
def normalPart (normal : List Entry) (cursorN nb : Nat) : List Entry × Nat :=
  if !normal.isEmpty && nb > 0 then
    let s := if cursorN ≥ normal.length then 0 else cursorN
    let e := min (s + nb) normal.length
    ((normal.drop s).take (e - s), if e ≥ normal.length then 0 else e)
  else ([], cursorN)

-- mirrors: src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::GetNextBroadcastSlice
/-- DV:430-508 `GetNextBroadcastSlice`. Returns the table (pending cursors
    written) and the slice. `prio.getD` never falls back to the default, see
    `Slice.lean`.
    FIX: with a budget of one entry per slice there is no room for both a
    priority entry and a rotating one, so all routes share one rotation. The
    firmware gives the single place to the normal set for ever. -/
def Table.nextSlice (fx : Bool) (t : Table) (exclude : Addr) (maxEntries : Nat) : Table × List Entry :=
  let adv := t.nodes.filter fun n => n.active && n.dest != exclude && n.dest != t.self
  let single := fx && maxEntries == 1
  let prio := if single then [] else (adv.filter fun n => n.caps != 0).map (Node.toEntry fx)
  let normal := if single then adv.map (Node.toEntry fx)
                else (adv.filter fun n => n.caps == 0).map (Node.toEntry fx)
  if (prio.isEmpty && normal.isEmpty) || maxEntries == 0 then
    ({ t with cursorNormal := 0, cursorPriority := 0, pendingNormal := 0, pendingPriority := 0 }, [])
  else
    let p := priorityPart prio (!normal.isEmpty) t.cursorPriority maxEntries
    let n := normalPart normal t.cursorNormal (maxEntries - p.1.length)
    ({ t with pendingNormal := n.2, pendingPriority := p.2 }, p.1 ++ n.1)

-- mirrors: src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::NotifyLocalRoutingBroadcast
/-- DV:793-799 `NotifyLocalRoutingBroadcast`. -/
def Table.notifyLocalBroadcast (t : Table) : Table :=
  { t with cursorNormal := t.pendingNormal, cursorPriority := t.pendingPriority
           nodes := t.nodes.map fun n => { n with stats := n.stats.recordLocalBroadcast } }

-- mirrors: src/types/messages/loramesher/routing_table_message.cpp::RoutingTableMessage::GetReceptionQualityFor
/-- RTM:213-228 `GetReceptionQualityFor`. -/
def receptionQualityFor (entries : List Entry) (a : Addr) : UInt8 :=
  match entries.find? (fun e => e.dest == a && e.rq > 0) with
  | some e => e.rq
  | none => 0

/-! ## Link statistics, once per superframe -/

-- mirrors: src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::UpdateLinkStatistics
/-- DV:688-790, the body of the loop of `UpdateLinkStatistics` for the node at
    index `i`. `kMaxInactiveProbes = 32`, `kMinExpectedForDegradation = 5`,
    `kMinMessagesBeforeInvalidation = 1`, `kReactivationQualityThreshold = 64`.
    The two inner loops over `other` never touch node `i` itself (they need
    `hop_count > 1`, node `i` has `hop_count == 1` there). -/
def Table.linkStatsAt (t : Table) (i : Nat) : Table :=
  match t.nodes[i]? with
  | none => t
  | some n0 =>
    let isProbing := !n0.active && n0.hop == 1 && n0.stats.probe > 0 && n0.stats.probe < 32
    -- steps 1 and 2
    let (n2, others) : Node × List Node :=
      if n0.hop == 1 && (n0.active || isProbing) then
        let (n1, others1) : Node × List Node :=
          if n0.stats.expected ≥ 5 && n0.stats.received ≥ 1 then
            let na : Node := { n0 with q := n0.stats.quality }
            let nb : Node :=
              if isProbing && na.q ≥ 64 then
                { na with active := true, stats := { na.stats with recovery := 0, probe := 0 } }
              else na
            let os :=
              if nb.active then
                t.nodes.map fun o =>
                  if o.nextHop == nb.dest && o.active && o.hop > 1 && o.q > nb.q then { o with q := nb.q }
                  else o
              else t.nodes
            (nb, os)
          else (n0, t.nodes)
        if n1.active && n1.stats.consecutiveMissed ≥ t.inactivationThreshold then
          let nc : Node := { n1 with active := false, stats := { n1.stats with recovery := 0 } }
          let os := others1.map fun o =>
            if o.nextHop == nc.dest && o.active && o.hop > 1 then
              { o with active := false, stats := { o.stats with recovery := 0 } }
            else o
          (nc, os)
        else (n1, others1)
      else (n0, t.nodes)
    -- step 3
    let n3 : Node :=
      if n2.hop == 1 then
        if n2.active then { n2 with stats := ({ n2.stats with probe := 0 } : Stats).expect }
        else if n2.stats.probe < 32 then
          { n2 with stats := ({ n2.stats with probe := n2.stats.probe + 1 } : Stats).expect }
        else n2
      else if n2.active && n2.stats.received > 0 then { n2 with stats := n2.stats.expect }
      else n2
    { t with nodes := others.set i n3 }

-- mirrors: src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::UpdateLinkStatistics
/-- DV:685-791 `UpdateLinkStatistics`. -/
def Table.updateLinkStatistics (t : Table) : Table :=
  (List.range t.nodes.length).foldl Table.linkStatsAt t

/-! ## Processing a received routing table -/

-- mirrors: src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::ProcessRoutingTableMessage
/-- DV:811-963, the first part of `ProcessRoutingTableMessage`: the source as
    a direct neighbour. `prev_hop_it` is looked up after the source node was
    written, but it only reads `hop_count`, `is_active` and `next_hop`, which
    are still the old values there, so the lookup is done on the old list. -/
def Table.handleSource (fx : Bool) (t : Table) (src : Addr) (ts : UInt32) (llq : UInt8)
    (srcCaps srcSlots absentThr : UInt8) : Table :=
  match getNode t.nodes src with
  | some n =>
    let wasInactive := !n.active
    let st := (n.stats.receivedMsg ts).updateRemote llq absentThr
    let directQ := st.quality
    let directCost := routeCost 1 directQ
    let currentCost := routeCost n.hop n.q
    let uni := st.isUnidirectional
    let trusted := st.received ≥ 3
    let usable := currentCost < 65535 &&
      (match getNode t.nodes n.nextHop with
       | some p => p.isDirectNeighbor && p.nextHop == n.nextHop
       | none => false)
    let useDirect := wasInactive || n.nextHop == src ||
      (!uni && (!usable || (directCost ≤ currentCost && trusted)))
    let upd := fun (m : Node) =>
      let m1 : Node := { m with stats := st, lastSeen := ts, caps := srcCaps, slots := srcSlots }
      let m2 : Node := if useDirect then { m1 with q := directQ, nextHop := src, hop := 1 } else m1
      if wasInactive then
        { m2 with active := true, stats := { m2.stats with recovery := 0, probe := 0 } }
      else m2
    { t with nodes := modFirst src upd t.nodes }
  | none =>
    let t1 := if t.wouldExceed then (t.removeOldest fx ts src).1 else t
    if !t1.wouldExceed then
      let st0 : Stats := { alpha := t.ewmaAlpha }
      -- NNR:391-402 ReceivedRoutingMessage, absent_threshold defaults to 1
      let st := (st0.receivedMsg ts).updateRemote llq 1
      let n : Node :=
        { dest := src, nextHop := src, hop := 1, caps := srcCaps, slots := srcSlots
          active := true, stats := st, q := st.quality, lastSeen := ts, lastUpdated := ts }
      { t1 with nodes := t1.nodes ++ [n] }
    else t1

/-- DV:1027-1140, what one advertised entry does to the node `n` that already
    holds its destination. `hv` is `entry.hop_count + 1`, `aq` the quality
    through the source, `oldAlive` whether the old next hop is an active node.

    FIX 1: an advertisement from the current next hop is always adopted, even
           when it is worse (the firmware adopts it only when it is better).
    FIX 2: `last_seen` is refreshed only when the route goes through the
           source (the firmware refreshes it on every mention of the
           destination, DV:1140).
    FIX 3: an inactive route that reaches the re-activation threshold takes
           the advertised route (the firmware re-activates the old route when
           the old next hop is an active node, without hearing it from it). -/
def entryRoute (fx : Bool) (src : Addr) (ts : UInt32) (reactThr : UInt8) (oldAlive : Bool)
    (hv aq : UInt8) (e : Entry) (n : Node) : Node :=
  let viaSrc := fx && n.nextHop == src
  let shouldUpdate :=
    if !n.active then decide (hv ≤ n.hop)
    else viaSrc || isBetterRoute true hv aq n.active n.hop n.q
  if !n.active && !shouldUpdate then
    let m : Node := { n with stats := { n.stats with recovery := n.stats.recovery + 1 }, lastSeen := ts }
    if m.stats.recovery ≥ reactThr then
      let m2 : Node :=
        if fx || (!oldAlive && src != m.nextHop) then m.updateRouteInfo src hv aq ts
        else { m with active := true }
      { m2 with stats := { m2.stats with recovery := 0, probe := 0 } }
    else m
  else if shouldUpdate then
    let m : Node := { (n.updateRouteInfo src hv aq ts) with slots := e.slots }
    if (m.caps == 0 && e.caps != 0) || (m.nextHop == src && e.caps != 0 && e.caps != m.caps) then
      { m with caps := e.caps }
    else m
  else n

/-- DV:1126-1136, capability propagation after the route decision. -/
def entryCaps (src : Addr) (e : Entry) (n1 : Node) : Node :=
  if n1.active && e.caps != 0 && e.caps != n1.caps && (n1.caps == 0 || n1.nextHop == src) then
    { n1 with caps := e.caps }
  else n1

-- mirrors: src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::ProcessRoutingTableMessage
/-- DV:1027-1140 in full: route decision (`entryRoute`, DV:1033-1124),
    capability propagation, then the refresh of `last_seen` (DV:1140). -/
def entryUpdate (fx : Bool) (src : Addr) (ts : UInt32) (reactThr : UInt8) (oldAlive : Bool)
    (hv aq : UInt8) (e : Entry) (n : Node) : Node :=
  let n2 := entryCaps src e (entryRoute fx src ts reactThr oldAlive hv aq e n)
  if fx then (if n2.nextHop == src then { n2 with lastSeen := ts } else n2)
  else { n2 with lastSeen := ts }

-- mirrors: src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::ProcessRoutingTableMessage
/-- DV:995-1182, the body of the entries loop of `ProcessRoutingTableMessage`.
    `RecallCapabilities` is modelled as 0 (capability memory left out).

    FIX 1b: when the current next hop advertises the destination beyond the
            hop limit, the route is marked inactive (the firmware skips the
            entry and keeps the old metric).
    The new node copies the whole wire entry, including `reception_quality`
    (DV:1150). -/
def Table.processEntry (fx : Bool) (t : Table) (src : Addr) (ts : UInt32) (maxHops slq : UInt8)
    (e : Entry) : Table :=
  if e.dest == t.self || e.dest == 0 then t
  else if e.nextHop == t.self then t
  else
    let tooFar := e.hop ≥ 255 || e.hop + 1 > maxHops
    if tooFar then
      if fx then
        let off := fun (n : Node) =>
          if n.active && n.nextHop == src && n.hop > 1 then
            { n with active := false, stats := { n.stats with recovery := 0 } }
          else n
        { t with nodes := modFirst e.dest off t.nodes }
      else t
    else
      let hv := e.hop + 1
      let aq := min e.q slq
      match getNode t.nodes e.dest with
      | some n =>
        let oldAlive := (getNode t.nodes n.nextHop).any (·.active)
        let upd := entryUpdate fx src ts t.reactivationThreshold oldAlive hv aq e
        { t with nodes := modFirst e.dest upd t.nodes }
      | none =>
        let (t1, ok) := if t.wouldExceed then t.removeOldest fx ts src else (t, true)
        if !ok then t1
        else
          let n : Node :=
            { dest := e.dest, hop := hv, q := aq, slots := e.slots, caps := e.caps, rq := e.rq
              nextHop := src, lastUpdated := ts, lastSeen := ts, active := true }
          { t1 with nodes := t1.nodes ++ [n] }

-- mirrors: src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::ProcessRoutingTableMessage
-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ProcessRoutingTableMessage
/-- DV:801-1185 `ProcessRoutingTableMessage`. -/
def Table.process (fx : Bool) (t : Table) (src : Addr) (entries : List Entry) (ts : UInt32)
    (llq maxHops srcCaps srcSlots absentThr : UInt8) : Table :=
  let t1 := t.handleSource fx src ts llq srcCaps srcSlots absentThr
  let slq := comprehensiveQuality t1.nodes src
  let t2 : Table := { t1 with nodes := t1.nodes.map fun n =>
    if n.nextHop == src && n.active && n.hop > 1 && n.q > slq then { n with q := slq } else n }
  match getNode t2.nodes src with
  | none => t2
  | some s =>
    if !s.isDirectNeighbor || s.nextHop != src then t2
    else entries.foldl (fun acc e => acc.processEntry fx src ts maxHops slq e) t2

/-! ## `UpdateRoute` (join and sync-beacon callers) -/

-- mirrors: src/protocols/lora_mesh/routing/distance_vector_routing_table.cpp::DistanceVectorRoutingTable::UpdateRoute
/-- DV:65-216 `UpdateRoute`. The existing-node branch is the same code as in
    the entries loop except that `last_seen` is only written by the three
    branches (no unconditional refresh), so it is modelled apart. -/
def Table.updateRoute (t : Table) (src dst : Addr) (hop lq slots caps : UInt8) (now : UInt32) : Table :=
  let aq := min lq (comprehensiveQuality t.nodes src)
  if hop > t.maxHops then t
  else
    match getNode t.nodes dst with
    | some n =>
      let oldAlive := (getNode t.nodes n.nextHop).any (·.active)
      let upd := fun (n : Node) =>
        let shouldUpdate := if !n.active then hop ≤ n.hop else isBetterRoute true hop aq n.active n.hop n.q
        let n1 : Node :=
          if !n.active && !shouldUpdate then
            let m : Node := { n with stats := { n.stats with recovery := n.stats.recovery + 1 }, lastSeen := now }
            if m.stats.recovery ≥ t.reactivationThreshold then
              let m2 : Node :=
                if !oldAlive && src != m.nextHop then m.updateRouteInfo src hop aq now
                else { m with active := true }
              { m2 with stats := { m2.stats with recovery := 0, probe := 0 } }
            else m
          else if shouldUpdate then
            let m : Node := { (n.updateRouteInfo src hop aq now) with slots := slots }
            if (m.caps == 0 && caps != 0) || (m.nextHop == src && caps != 0 && caps != m.caps) then
              { m with caps := caps }
            else m
          else if n.active then { n with lastSeen := now }
          else n
        if n1.active && caps != 0 && caps != n1.caps && (n1.caps == 0 || n1.nextHop == src) then
          { n1 with caps := caps }
        else n1
      { t with nodes := modFirst dst upd t.nodes }
    | none =>
      let (t1, ok) := if t.wouldExceed then t.removeOldest false now 0 else (t, true)
      if !ok then t1
      else
        let n : Node :=
          { dest := dst, nextHop := src, hop := hop, q := aq, slots := slots, caps := caps
            lastSeen := now, lastUpdated := now, active := true }
        { t1 with nodes := t1.nodes ++ [n] }

end LoRaMesher.Routing
