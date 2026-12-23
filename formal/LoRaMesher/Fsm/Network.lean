/-
  LoRaMesher.Fsm.Network
  Several nodes in mutual radio range, with no loss: a frame queued by one
  node is heard by every other node before the next timer fires. This is the
  setting of the property "in a connected network with no further loss, two
  nodes do not both remain network manager".

  The checker is a closure check in the style of `MeshSim/Check.lean`: a
  finite set of configurations that contains the start and is closed under
  every event contains every reachable configuration, so a property checked
  on the set holds on every run of any length (`closed_sound`).
-/
import LoRaMesher.Fsm.NodeDefects

namespace LoRaMesher.Fsm

/-- A node with one piece of timing bookkeeping. `blockers` lists the nodes
    that were in their NM_ELECTION window when this node's election backoff
    started and have not left that window since. The backoff is longer than
    the window (the backoff is at least 5 s and at least two superframes,
    network_service.cpp:4016-4034, the window is two slots, 2958-2967), so the
    backoff cannot expire while `blockers` is not empty. -/
structure GNode where
  node : Node
  blockers : List Addr := []
  deriving DecidableEq, Repr

/-- A configuration: the nodes. Frames are delivered inside a step. -/
abbrev Net := List GNode

/-- Timer events of the election, discovery and join phases. Left out on
    purpose: the discovery timeout (a node that surrendered waits up to six
    discovery windows for the winner's beacon, the model assumes the beacon
    comes first), reboot and role change. -/
inductive NetEvent where
  /-- Five superframes in a row without a beacon. -/
  | beaconLoss
  | backoffExpired
  | electionWindowClosed
  | beaconSlot
  | joinSlot
  | joinTimeout
  | taskTick
  deriving DecidableEq, Repr

def NetEvent.all : List NetEvent :=
  [.beaconLoss, .backoffExpired, .electionWindowClosed, .beaconSlot, .joinSlot, .joinTimeout,
   .taskTick]

/-- The node-level effect of a timer event. -/
def localStep (cfg : Cfg) (n : Node) : NetEvent → Node × List Msg
  | .beaconLoss =>
    (run cfg 0 n [.superframeNoBeacon, .superframeNoBeacon, .superframeNoBeacon,
      .superframeNoBeacon, .superframeNoBeacon], [])
  | .backoffExpired => step cfg 0 n .backoffExpired
  | .electionWindowClosed => step cfg 0 n .electionWindowClosed
  | .beaconSlot => step cfg 0 n .beaconSlot
  | .joinSlot => step cfg 0 n .joinSlot
  | .joinTimeout => step cfg 0 n .joinTimeout
  | .taskTick => step cfg 0 n .taskTick

/-- A beacon relayed by a member. All nodes hear the manager directly here,
    so relayed beacons are not delivered. -/
def isRelayedBeacon : Msg → Bool
  | .syncBeacon src nm _ => src != nm
  | _ => false

/-- One node hears one frame (not its own). Returns the node and what it
    queues, tagged with its address. -/
def hear (cfg : Cfg) (tx : Addr) (m : Msg) (n : Node) : Node × List (Addr × Msg) :=
  if n.addr = tx then (n, [])
  else
    let r := step cfg 0 n (.recv m 1)
    (r.1, (r.2.filter (fun x => !isRelayedBeacon x)).map (fun x => (n.addr, x)))

/-- Deliver every queued frame to every other node, then the frames that
    produces, until the air is quiet. `none` when `fuel` frames were not
    enough: the exchange did not end. -/
def deliver (cfg : Cfg) : Nat → List Node → List (Addr × Msg) → Option (List Node)
  | _, s, [] => some s
  | 0, _, _ :: _ => none
  | fuel + 1, s, (tx, m) :: rest =>
    let rs := s.map (hear cfg tx m)
    deliver cfg fuel (rs.map (·.1)) (rest ++ (rs.map (·.2)).flatten)

/-- Frames one event may set off before the exchange counts as endless. -/
def deliverFuel : Nat := 12

/-- Addresses of the nodes in NM_ELECTION. -/
def inElection (ns : List Node) : List Addr :=
  (ns.filter (fun n => n.state = PState.nmElection)).map (·.addr)

/-- Put the nodes back with their bookkeeping: a blocker that left
    NM_ELECTION is dropped, and node `i` gets new blockers when `restart`
    says its backoff has just started. -/
def rewrap (old : Net) (ns : List Node) (i : Nat) (restart : Bool) : Net :=
  let el := inElection ns
  (List.zip (List.zip old ns) (List.range ns.length)).map (fun x =>
    let g := x.1.1
    let n := x.1.2
    let k := x.2
    if k = i && restart then
      { node := n, blockers := el.filter (fun a => a != n.addr) }
    else
      { node := n, blockers := g.blockers.filter (fun a => el.contains a) })

/-- Timer event `e` at node `i`, then all deliveries. The backoff of a node
    with blockers does not expire. -/
def netStep (cfg : Cfg) (s : Net) (i : Nat) (e : NetEvent) : Option Net :=
  match s[i]? with
  | none => some s
  | some g =>
    if e = .backoffExpired && !g.blockers.isEmpty then some s
    else
      let n := g.node
      let r := localStep cfg n e
      let restart := e = .beaconLoss && r.1.state = PState.faultRecovery &&
        n.state = PState.normalOperation
      match deliver cfg deliverFuel ((s.map (·.node)).set i r.1)
          ((r.2.filter (fun x => !isRelayedBeacon x)).map (fun x => (n.addr, x))) with
      | none => none
      | some ns => some (rewrap s ns i restart)

/-- Configurations reachable from `init` by timer events at the nodes. -/
inductive Reach (cfg : Cfg) (init : Net) : Net → Prop where
  | init : Reach cfg init init
  | step {s t : Net} (i : Nat) (e : NetEvent) :
      Reach cfg init s → netStep cfg s i e = some t → Reach cfg init t

/-- Every successor of `s`: each event at each node. -/
def succs (cfg : Cfg) (s : Net) : List (Option Net) :=
  (List.range s.length).flatMap (fun i => NetEvent.all.map (fun e => netStep cfg s i e))

/-- `S` is closed: every successor of a member exists (the frame exchange
    ended) and is a member. -/
def closed (cfg : Cfg) (S : List Net) : Bool :=
  S.all (fun s => (succs cfg s).all (fun o =>
    match o with
    | none => false
    | some t => S.contains t))

theorem NetEvent.mem_all (e : NetEvent) : e ∈ NetEvent.all := by
  cases e <;> simp [NetEvent.all]

theorem netStep_out_of_range (cfg : Cfg) (s : Net) (i : Nat) (e : NetEvent)
    (h : s.length ≤ i) : netStep cfg s i e = some s := by
  simp [netStep, List.getElem?_eq_none h]

/-- Soundness of the closure check: every reachable configuration is in a
    closed set that contains the start. -/
theorem closed_sound (cfg : Cfg) (init : Net) (S : List Net)
    (hinit : S.contains init = true) (hclosed : closed cfg S = true) :
    ∀ s, Reach cfg init s → s ∈ S := by
  intro s hr
  induction hr with
  | init => simpa using hinit
  | @step s t i e _ hstep ih =>
    by_cases hi : i < s.length
    · have hall := List.all_eq_true.mp hclosed s ih
      have hmem : netStep cfg s i e ∈ succs cfg s := by
        simp only [succs, List.mem_flatMap, List.mem_range, List.mem_map]
        exact ⟨i, hi, e, NetEvent.mem_all e, rfl⟩
      have := List.all_eq_true.mp hall _ hmem
      rw [hstep] at this
      simpa using this
    · rw [netStep_out_of_range cfg s i e (Nat.le_of_not_lt hi)] at hstep
      cases hstep; exact ih

/-- A property checked on a closed set holds on every reachable
    configuration, and from every reachable configuration every event ends
    its frame exchange. -/
theorem closed_invariant (cfg : Cfg) (init : Net) (S : List Net) (P : Net → Bool)
    (hinit : S.contains init = true) (hclosed : closed cfg S = true)
    (hP : S.all P = true) :
    ∀ s, Reach cfg init s → P s = true ∧ ∀ i e, netStep cfg s i e ≠ none := by
  intro s hr
  have hs := closed_sound cfg init S hinit hclosed s hr
  refine ⟨List.all_eq_true.mp hP s hs, ?_⟩
  intro i e
  by_cases hi : i < s.length
  · have hall := List.all_eq_true.mp hclosed s hs
    have hmem : netStep cfg s i e ∈ succs cfg s := by
      simp only [succs, List.mem_flatMap, List.mem_range, List.mem_map]
      exact ⟨i, hi, e, NetEvent.mem_all e, rfl⟩
    have := List.all_eq_true.mp hall _ hmem
    intro hnone
    rw [hnone] at this
    simp at this
  · rw [netStep_out_of_range cfg s i e (Nat.le_of_not_lt hi)]; simp

/-- Breadth-first exploration: `visited` grows by the successors not seen
    yet, `fuel` rounds. Used only to compute the candidate set, its result is
    then checked by `closed`. -/
def explore (cfg : Cfg) : Nat → List Net → List Net → List Net
  | 0, _, visited => visited
  | fuel + 1, frontier, visited =>
    let next := frontier.flatMap (fun s => (succs cfg s).filterMap id)
    let fresh := next.foldl (fun acc t => if visited.contains t || acc.contains t then acc
                                         else acc ++ [t]) []
    if fresh.isEmpty then visited else explore cfg fuel fresh (visited ++ fresh)

/-- At most one node is in NETWORK_MANAGER state. -/
def atMostOneManager (s : Net) : Bool :=
  (s.filter (fun g => g.node.state = PState.networkManager)).length ≤ 1

/-- A member of network 7 whose manager 0x0001 has just died. -/
def orphan (addr : Addr) (role : Role := .auto) : Node :=
  { addr := addr
    role := role
    state := PState.normalOperation
    networkId := 7
    networkManager := 0x0001
    controlSlot := 1
    networkFound := true }

def tiePair : Net := [⟨orphan 0x0002, []⟩, ⟨orphan 0x0003, []⟩]
def distinctPair : Net := [⟨orphan 0x0002, []⟩, ⟨orphan 0x0005, []⟩]
def trio : Net := [⟨orphan 0x0002, []⟩, ⟨orphan 0x0003, []⟩, ⟨orphan 0x0104, []⟩]


/-- Run a list of (node, event) pairs. -/
def runNet (cfg : Cfg) : Net → List (Nat × NetEvent) → Option Net
  | s, [] => some s
  | s, (i, e) :: rest =>
    match netStep cfg s i e with
    | none => none
    | some t => runNet cfg t rest

theorem runNet_reach (cfg : Cfg) (init : Net) :
    ∀ (es : List (Nat × NetEvent)) (s t : Net), Reach cfg init s → runNet cfg s es = some t →
      Reach cfg init t := by
  intro es
  induction es with
  | nil => intro s t hr h; simp [runNet] at h; subst h; exact hr
  | cons x rest ih =>
    intro s t hr h
    obtain ⟨i, e⟩ := x
    simp only [runNet] at h
    cases hs : netStep cfg s i e with
    | none => simp [hs] at h
    | some u => simp only [hs] at h; exact ih u t (Reach.step i e hr hs) h

/-! ### Defect: two tied nodes both become network manager -/

/-- The run on which both backoffs expire within one two-slot window. -/
def tieRun : List (Nat × NetEvent) :=
  [(0, .beaconLoss), (1, .beaconLoss), (0, .backoffExpired), (1, .backoffExpired),
   (0, .electionWindowClosed), (1, .electionWindowClosed)]

/-- Audited firmware, nodes 0x0002 and 0x0003 (AUTO, same priority 65), in
    range of each other, no frame lost. Both lose the manager, both backoffs
    expire within the same two-slot window, each hears the other's NM_CLAIM,
    neither yields (`their_priority < election_priority_` is false both
    ways), both windows close: two managers of the same network id. -/
theorem defect_election_tie_two_managers :
    (runNet Cfg.firmware tiePair tieRun).map
        (fun s => s.map (fun g => (g.node.state, g.node.networkId, g.node.networkManager))) =
      some [(PState.networkManager, 7, 0x0002), (PState.networkManager, 7, 0x0003)] := by
  decide +kernel

/-- The same end without overlapping windows: 0x0002 is elected while 0x0003
    is still a member. Later 0x0003 misses five beacons, claims with the same
    priority, the manager answers with its own claim, the claimant does not
    yield to it, and 0x0003 creates a second network. -/
theorem defect_election_tie_member_becomes_second_manager :
    (runNet Cfg.firmware tiePair
        [(0, .beaconLoss), (0, .backoffExpired), (0, .electionWindowClosed),
         (1, .beaconLoss), (1, .backoffExpired), (1, .electionWindowClosed)]).map
        atMostOneManager = some false := by
  decide +kernel

/-- Once both are managers with the same network id nothing changes any
    more: each ignores the other's beacon (documented in
    docs/todo_network_merge.md, "Same-id partitions"). -/
theorem defect_two_managers_is_stable :
    runNet Cfg.firmware tiePair
        (tieRun ++ [(0, .beaconSlot), (1, .beaconSlot), (0, .taskTick), (1, .taskTick),
          (0, .backoffExpired), (1, .electionWindowClosed)]) =
      runNet Cfg.firmware tiePair tieRun := by
  decide +kernel

/-- A manager of network 7 with priority 65. -/
def tiedManager (addr : Addr) : Node :=
  { addr := addr
    role := .auto
    state := PState.networkManager
    networkId := 7
    networkManager := addr
    electionPriority := 65
    controlSlot := 0
    networkFound := true
    networkCreator := true }

/-- Two tied managers and one NM_CLAIM in the air (from either of them): each
    claim is answered by a counter-claim (network_service.cpp:4149-4153), so
    the exchange never ends. 200 frames later it is still running. -/
theorem defect_tied_managers_claim_storm :
    deliver Cfg.firmware 200 [tiedManager 0x0002, tiedManager 0x0003]
      [(0x0002, claimOf (tiedManager 0x0002))] = none := by
  decide +kernel

/-- With the tie-break the same exchange ends after one frame: 0x0003
    yields. -/
theorem fixed_tied_managers_claim_ends :
    (deliver Cfg.fixed 200 [tiedManager 0x0002, tiedManager 0x0003]
      [(0x0002, claimOf (tiedManager 0x0002))]).map (fun s => s.map (·.state)) =
      some [PState.networkManager, PState.discovery] := by
  decide +kernel

/-! ### The fixed variant: one manager, on every run -/

/-- The set of configurations reachable from two tied orphans. -/
def tieSet : List Net := explore Cfg.fixed 60 [tiePair] [tiePair]

/-- With the address tie-break, two tied nodes in range never both manage a
    network, on any run of any length, whatever the order of beacon losses,
    backoff expiries, window closings, beacons, join attempts and join
    timeouts, and every frame exchange ends. -/
theorem fixed_election_tie_one_manager :
    ∀ s, Reach Cfg.fixed tiePair s →
      atMostOneManager s = true ∧ ∀ i e, netStep Cfg.fixed s i e ≠ none :=
  closed_invariant Cfg.fixed tiePair tieSet atMostOneManager
    (by decide +kernel) (by decide +kernel) (by decide +kernel)

/-- The fixed variant on the run that gives two managers today: 0x0003
    surrenders, hears the beacon of 0x0002, joins and is a member. -/
theorem fixed_election_tie_trace :
    (runNet Cfg.fixed tiePair (tieRun ++ [(0, .beaconSlot), (1, .joinSlot)])).map
        (fun s => s.map (fun g => (g.node.state, g.node.networkId, g.node.networkManager))) =
      some [(PState.networkManager, 7, 0x0002), (PState.normalOperation, 7, 0x0002)] := by
  decide +kernel

/-- The audited firmware is correct when the priorities differ: nodes 0x0002
    and 0x0005 never both manage a network. -/
theorem firmware_distinct_priorities_one_manager :
    ∀ s, Reach Cfg.firmware distinctPair s →
      atMostOneManager s = true ∧ ∀ i e, netStep Cfg.firmware s i e ≠ none :=
  closed_invariant Cfg.firmware distinctPair
    (explore Cfg.firmware 60 [distinctPair] [distinctPair]) atMostOneManager
    (by decide +kernel) (by decide +kernel) (by decide +kernel)

/-! ### The claim exchange, for any two nodes -/

/-- With the tie-break, of two nodes with different addresses exactly one
    yields to the other's claim, whatever their priorities, roles and
    states. -/
theorem fixed_exactly_one_yields (cfg : Cfg) (hfix : cfg.fixTie = true) (a b : Node)
    (hab : a.addr ≠ b.addr) :
    yields cfg a b.electionPriority b.addr = !yields cfg b a.electionPriority a.addr := by
  simp only [yields, hfix, ite_true]
  exact fixed_election_total ⟨a.electionPriority, a.addr⟩ ⟨b.electionPriority, b.addr⟩ hab

/-- The node that yields leaves the election or gives up its network: from
    FAULT_RECOVERY, NM_ELECTION and NETWORK_MANAGER it goes to DISCOVERY. -/
theorem loser_surrenders (cfg : Cfg) (n : Node) (src : Addr) (prio : UInt8) (netId : UInt16)
    (hs : n.state = PState.faultRecovery ∨ n.state = PState.nmElection ∨
      n.state = PState.networkManager)
    (hy : yields cfg n prio src = true) :
    (processNMClaim cfg n src prio netId).1.state = PState.discovery := by
  unfold processNMClaim
  rcases hs with h | h | h <;> simp [h, hy, surrender]

/-- The node that does not yield keeps its candidacy or its network. -/
theorem winner_stays (cfg : Cfg) (n : Node) (src : Addr) (prio : UInt8) (netId : UInt16)
    (hs : n.state = PState.nmElection ∨ n.state = PState.networkManager)
    (hy : yields cfg n prio src = false) :
    (processNMClaim cfg n src prio netId).1.state = n.state := by
  unfold processNMClaim
  rcases hs with h | h <;> simp [h, hy]

end LoRaMesher.Fsm
