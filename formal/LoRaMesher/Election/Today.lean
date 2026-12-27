/-
  LoRaMesher.Election.Today
  The election of commit 6f8ef0a on a topology where not every node hears
  every other node, and with lost frames. The per-node behaviour is the
  audited state machine `LoRaMesher.Fsm.step`. Only the delivery of frames
  is new here: a frame reaches the nodes the link predicate allows.

  All scenarios use `Cfg.fixed`: equal priorities are already decided by the
  full address and the NETWORK_MANAGER range no longer overlaps AUTO. The
  failures below are therefore not the tie of the earlier report.

  An NM_CLAIM is broadcast once and never relayed: `ProcessNMClaim`
  (network_service.cpp:4108-4218) has no forwarding branch and no other code
  handles `MessageType::NM_CLAIM` (dispatch at network_service.cpp:1204).
-/
import LoRaMesher.Fsm.Network
import LoRaMesher.Election.Numbers

namespace LoRaMesher.Election

open LoRaMesher.Fsm

/-- `link tx rx`: a frame sent by `tx` is received by `rx`. -/
abbrev Link := Addr → Addr → Bool

/-- One node hears one frame if the link delivers it. Relayed beacons are
    not delivered again (the firmware forwards a beacon once per superframe
    and hop layer, `ShouldForwardSyncBeacon`). -/
def hearL (cfg : Cfg) (link : Link) (tx : Addr) (m : Msg) (n : Node) :
    Node × List (Addr × Msg) :=
  if n.addr = tx || !link tx n.addr then (n, [])
  else
    let r := step cfg 0 n (.recv m 1)
    (r.1, (r.2.filter (fun x => !isRelayedBeacon x)).map (fun x => (n.addr, x)))

/-- Deliver queued frames, then the frames that produces. `none` when the
    exchange did not end within `fuel` frames. -/
def deliverL (cfg : Cfg) (link : Link) : Nat → List Node → List (Addr × Msg) → Option (List Node)
  | _, s, [] => some s
  | 0, _, _ :: _ => none
  | fuel + 1, s, (tx, m) :: rest =>
    let rs := s.map (hearL cfg link tx m)
    deliverL cfg link fuel (rs.map (·.1)) (rest ++ (rs.map (·.2)).flatten)

/-- Event `e` at the node with address `a`, then all deliveries over `link`. -/
def act (cfg : Cfg) (link : Link) (s : List Node) (a : Addr) (e : Event) : Option (List Node) :=
  let rs := s.map (fun n => if n.addr = a then step cfg 0 n e else (n, []))
  deliverL cfg link 12 (rs.map (·.1))
    ((rs.map (fun r => (r.2.filter (fun x => !isRelayedBeacon x)).map (fun x => (r.1.addr, x)))).flatten)

/-- A run: each step names the link state at that moment, the node and its
    event. -/
def runL (cfg : Cfg) : List Node → List (Link × Addr × Event) → Option (List Node)
  | s, [] => some s
  | s, (link, a, e) :: rest =>
    match act cfg link s a e with
    | none => none
    | some t => runL cfg t rest

/-- A member of network 0x1111 whose manager 0x0001 has just died. -/
def orphan (a : Addr) (role : Role) (ctrl : UInt8) : Node :=
  { addr := a, role := role, state := .normalOperation, networkId := 0x1111,
    networkManager := 0x0001, controlSlot := ctrl, networkFound := true }

/-- Five superframes without a beacon at node `a`
    (`kMaxNoReceivedSyncBeacons`). -/
def missFive (link : Link) (a : Addr) : List (Link × Addr × Event) :=
  List.replicate 5 (link, a, Event.superframeNoBeacon)

def managers (s : List Node) : List Addr :=
  (s.filter (fun n => n.state = PState.networkManager)).map (·.addr)

def stateOf (s : List Node) (a : Addr) : Option PState := (s.find? (·.addr = a)).map (·.state)
def managerOf (s : List Node) (a : Addr) : Option Addr :=
  (s.find? (·.addr = a)).map (·.networkManager)

/-! ## Defect 1: two claimants that do not hear each other both win -/

/-- The line 0x0002 - 0x0004 - 0x0002's hidden peer 0x0003: 0x0002 and
    0x0003 each hear 0x0004 only. -/
def lineLink : Link := fun a b =>
  (a == 0x0002 && b == 0x0004) || (a == 0x0004 && b == 0x0002) ||
  (a == 0x0003 && b == 0x0004) || (a == 0x0004 && b == 0x0003)

def lineStart : List Node :=
  [orphan 0x0002 .auto 1, orphan 0x0003 .auto 2, orphan 0x0004 .auto 3]

/-- The election of the three orphans. Every frame arrives where the
    topology allows it. -/
def lineElection : List (Link × Addr × Event) :=
  missFive lineLink 0x0002 ++ missFive lineLink 0x0003 ++ missFive lineLink 0x0004 ++
  [(lineLink, 0x0002, .backoffExpired), (lineLink, 0x0002, .electionWindowClosed),
   (lineLink, 0x0003, .backoffExpired), (lineLink, 0x0003, .electionWindowClosed)]

/-- DEFECT. Connected network 0x0002 - 0x0004 - 0x0003, no frame lost, ties
    already broken by address. 0x0002 claims, 0x0004 hears it and surrenders,
    0x0003 does not hear it. 0x0003 claims later, 0x0004 is in DISCOVERY and
    ignores the claim, 0x0002 does not hear it. Both become network manager
    of network 0x1111. -/
theorem defect_hidden_claimants_two_managers :
    (runL Cfg.fixed lineStart lineElection).map managers = some [0x0002, 0x0003] ∧
    (runL Cfg.fixed lineStart lineElection).map (fun s => s.map (·.networkId)) =
      some [0x1111, 0x1111, 0x1111] ∧
    (runL Cfg.fixed lineStart lineElection).bind (fun s => stateOf s 0x0004) =
      some PState.discovery := by
  decide +kernel

/-- What follows: the node in the middle joins 0x0002, then hears the beacon
    of 0x0003 with the same network id and changes its manager to 0x0003.
    Both managers stay. -/
def lineAfter : List (Link × Addr × Event) :=
  lineElection ++
  [(lineLink, 0x0002, .beaconSlot), (lineLink, 0x0004, .joinSlot),
   (lineLink, 0x0003, .beaconSlot)]

theorem defect_hidden_claimants_member_flips :
    (runL Cfg.fixed lineStart (lineElection ++ [(lineLink, 0x0002, .beaconSlot),
        (lineLink, 0x0004, .joinSlot)])).bind (fun s => managerOf s 0x0004) = some 0x0002 ∧
    (runL Cfg.fixed lineStart lineAfter).bind (fun s => stateOf s 0x0004) =
      some PState.normalOperation ∧
    (runL Cfg.fixed lineStart lineAfter).bind (fun s => managerOf s 0x0004) = some 0x0003 ∧
    (runL Cfg.fixed lineStart lineAfter).map managers = some [0x0002, 0x0003] := by
  decide +kernel

/-- The same with a NODE_ONLY node in the middle: it never claims, so it
    cannot carry the result from one side to the other either. -/
theorem defect_hidden_claimants_node_only_relay :
    (runL Cfg.fixed [orphan 0x0002 .auto 1, orphan 0x0003 .auto 2, orphan 0x0004 .nodeOnly 3]
      lineElection).map managers = some [0x0002, 0x0003] := by
  decide +kernel

/-- When the node in the middle has the best priority the election ends
    with one manager: it claims as soon as it hears the weaker claim and both
    ends hear it. The defect needs the relay to be weaker than the first
    claimant. -/
theorem line_strong_relay_one_manager :
    (runL Cfg.fixed [orphan 0x0005 .auto 1, orphan 0x0006 .auto 2, orphan 0x0004 .auto 3]
      (missFive (fun _ _ => true) 0x0005 ++ missFive (fun _ _ => true) 0x0006 ++
       missFive (fun _ _ => true) 0x0004 ++
       (let l : Link := fun a b => (a == 0x0004) || (b == 0x0004)
        [(l, 0x0005, .backoffExpired), (l, 0x0005, .electionWindowClosed),
         (l, 0x0004, .electionWindowClosed), (l, 0x0006, .backoffExpired),
         (l, 0x0006, .electionWindowClosed)]))).map managers = some [0x0004] := by
  decide +kernel

/-- Two AUTO nodes at the same hop distance from the dead manager claim at
    most 7.48 s apart. A node admitted by the first of them forwards a beacon
    one superframe later at the earliest, so for every superframe longer than
    7.48 s the second claim comes first. The order of events in
    `lineElection` is therefore the only possible one for such a pair. -/
theorem same_hop_claims_close (t hops a1 j1 a2 j2 : Nat) (h1 : a1 ≤ 255) (h2 : j1 ≤ 2500)
    (h3 : a2 ≤ 255) (h4 : j2 ≤ 2500) :
    backoffMs t hops false a1 j1 ≤ backoffMs t hops false a2 j2 + 7480 := by
  have b1 := backoff_auto_bounds t hops a1 j1 h1 h2
  have b2 := backoff_auto_bounds t hops a2 j2 h3 h4
  omega

/-! ## Defect 2: one direction of a link is enough to get two managers -/

/-- 0x0003 is heard by 0x0002, 0x0002 is not heard by 0x0003. -/
def oneWay : Link := fun a b => a == 0x0003 && b == 0x0002

def pairStart : List Node := [orphan 0x0002 .auto 1, orphan 0x0003 .auto 2]

def pairElection : List (Link × Addr × Event) :=
  missFive oneWay 0x0002 ++ missFive oneWay 0x0003 ++
  [(oneWay, 0x0002, .backoffExpired), (oneWay, 0x0002, .electionWindowClosed),
   (oneWay, 0x0002, .beaconSlot),
   (oneWay, 0x0003, .backoffExpired), (oneWay, 0x0003, .electionWindowClosed)]

/-- DEFECT. Two nodes, the link from 0x0002 to 0x0003 delivers nothing (or
    loses three frames in a row: the claim, the first beacon and the
    counter-claim of 0x0002). 0x0002 becomes manager. 0x0003 claims, 0x0002
    hears it and answers with a counter-claim that is lost. Both are
    manager. -/
theorem defect_one_way_link_two_managers :
    (runL Cfg.fixed pairStart pairElection).map managers = some [0x0002, 0x0003] := by
  decide +kernel

/-- With the link working in both directions the same events give one
    manager: the counter-claim of the manager makes the late claimant
    surrender. -/
theorem pair_two_way_one_manager :
    (runL Cfg.fixed pairStart (pairElection.map (fun x => ((fun _ _ => true : Link), x.2)))).map
      managers = some [0x0002] := by
  decide +kernel

/-! ## Claim resolution for any number of nodes

  An abstraction of `ProcessNMClaim` with ties broken: a node that hears a
  claim of a stronger node (lower key) does not end as manager, in
  FAULT_RECOVERY, NM_ELECTION and NETWORK_MANAGER state alike. With no loss a
  node hears the claims of its neighbours. `winners` are the claimants no
  stronger neighbouring claimant silenced. -/

def winners (hears : Nat → Nat → Bool) (claimants : List Nat) : List Nat :=
  claimants.filter (fun i => claimants.all (fun j => !(hears j i && decide (j < i))))

/-- No two winners hear each other. This is all the present rules give on a
    multi-hop topology. -/
theorem today_winners_not_neighbours (hears : Nat → Nat → Bool) (c : List Nat) (i j : Nat)
    (hi : i ∈ winners hears c) (hj : j ∈ winners hears c) (hne : i ≠ j)
    (hsym : hears i j = true → hears j i = true) : hears i j = false := by
  simp only [winners, List.mem_filter, List.all_eq_true, Bool.not_eq_true',
    Bool.and_eq_false_iff, decide_eq_false_iff_not] at hi hj
  cases h : hears i j
  · rfl
  · have h1 := hj.2 i hi.1
    have h2 := hi.2 j hj.1
    have h' := hsym h
    rcases h1 with h1 | h1
    · rw [h] at h1; cases h1
    · rcases h2 with h2 | h2
      · rw [h'] at h2; cases h2
      · omega

/-- SAFETY TODAY, single hop: when every claimant hears every other claimant
    there is at most one winner, for any number of nodes. -/
theorem today_single_hop_at_most_one (hears : Nat → Nat → Bool) (c : List Nat) (i j : Nat)
    (hi : i ∈ winners hears c) (hj : j ∈ winners hears c)
    (hall : ∀ a ∈ c, ∀ b ∈ c, a ≠ b → hears a b = true) : i = j := by
  apply Decidable.byContradiction
  intro hne
  have hci : i ∈ c := (List.mem_filter.mp hi).1
  have hcj : j ∈ c := (List.mem_filter.mp hj).1
  have := today_winners_not_neighbours hears c i j hi hj hne
    (fun _ => hall j hcj i hci (fun e => hne e.symm))
  rw [hall i hci j hcj hne] at this
  cases this

/-- LIVENESS TODAY: the strongest claimant always wins, on any topology. -/
theorem today_strongest_wins (hears : Nat → Nat → Bool) (c : List Nat) (m : Nat) (hm : m ∈ c)
    (hmin : ∀ j ∈ c, m ≤ j) : m ∈ winners hears c := by
  simp only [winners, List.mem_filter, List.all_eq_true, Bool.not_eq_true',
    Bool.and_eq_false_iff, decide_eq_false_iff_not]
  exact ⟨hm, fun j hj => Or.inr (by have := hmin j hj; omega)⟩

/-- REFUTED in general: on the line 2 - 4 - 3 where only 2 and 3 claim (4
    surrendered to the first claim), both are winners. -/
theorem defect_winners_multi_hop :
    winners (fun a b => (a == 4 || b == 4) && a != b) [2, 3] = [2, 3] := by decide

/-! ## Defect 3: the listen window of a distant node ends before its relay
  has rejoined -/

/-- Latest time, in ms after the common entry into FAULT_RECOVERY, at which a
    node two hops from the dead manager sends its own claim (superframe `t`). -/
def hop2ClaimLatestMs (t : Nat) : Nat := listenWindowMs t 2 + 12480

/-- Earliest time, in ms after the common entry into FAULT_RECOVERY, at which
    the `j`-th orphan admitted by the new manager forwards a beacon. The
    manager is created no earlier than the shortest one-hop AUTO backoff, it
    admits `kMaxPendingJoins` = 3 nodes per superframe
    (`Fsm.Join.gain_rejoin_rounds`), and a node admitted in one superframe
    forwards the beacon of the next. `t'` is the new superframe duration. -/
def relayForwardsEarliestMs (t t' j : Nat) : Nat :=
  listenWindowMs t 1 + 5000 + ((j + 2) / 3) * t'

/-- DEFECT (arithmetic). When the only relay of a two-hop node is the 13th
    orphan to be admitted or later, the two-hop node sends its claim before
    it can hear a beacon of the new manager, for every superframe of 7.5 s
    or more. Nobody near it is in FAULT_RECOVERY or NM_ELECTION any more
    (`Fsm.nmClaim_ignored`), so it becomes a second manager. -/
theorem defect_multihop_listen_window_too_short (t t' j : Nat) (ht : 7500 ≤ t) (ht' : t ≤ t')
    (hj : 13 ≤ j) : hop2ClaimLatestMs t < relayForwardsEarliestMs t t' j := by
  simp only [hop2ClaimLatestMs, relayForwardsEarliestMs]
  rw [listenWindow_superframes t 2 (by omega) (by omega),
    listenWindow_superframes t 1 (by omega) (by omega)]
  have h5 : 5 ≤ (j + 2) / 3 := by omega
  have h1 : 5 * t' ≤ (j + 2) / 3 * t' := Nat.mul_le_mul_right t' h5
  have h2 : t * (2 + 4 * (2 - 1)) = 6 * t := by omega
  have h3 : t * (2 + 4 * (1 - 1)) = 2 * t := by omega
  omega

/-- The two-hop node alone: nobody answers its claim, it creates a network
    with the old network id. -/
theorem defect_multihop_unanswered_claim_creates_network :
    (runL Cfg.fixed [orphan 0x0009 .auto 7]
      (missFive (fun _ _ => true) 0x0009 ++
        [((fun _ _ => true : Link), 0x0009, .backoffExpired),
         ((fun _ _ => true : Link), 0x0009, .electionWindowClosed)])).map managers
      = some [0x0009] := by
  decide +kernel

/-! ## Time, in ms after the last beacon of the dead manager

  `t` is the superframe duration, `slot` the slot duration. A member enters
  FAULT_RECOVERY at its fifth superframe start without a beacon
  (`Fsm.member_enters_fault_recovery`), between 4 and 5 superframes after the
  manager stopped. -/

/-- Latest first beacon of a new manager when an AUTO node one hop from the
    old manager exists and no frame is lost: detection, backoff, the
    counter-claim window. `CreateNetwork` starts the superframe at once and
    slot 0 carries the beacon. -/
def todayManagerLatestMs (t slot : Nat) : Nat := 5 * t + (listenWindowMs t 1 + 12480) + 2 * slot

/-- Earliest first beacon of a new manager (AUTO nodes). -/
def todayManagerEarliestMs (t slot : Nat) : Nat := 4 * t + (listenWindowMs t 1 + 5000) + 2 * slot

/-- Lower bound for "every node is back in NORMAL_OPERATION": the `n - 1`
    orphans rejoin at 3 per superframe. -/
def todayAllBackEarliestMs (t slot n : Nat) : Nat :=
  todayManagerEarliestMs t slot + ((n - 1 + 2) / 3) * t

theorem today_manager_latest_values :
    todayManagerLatestMs (superframeMs 7 10 2) (slotMs 7) = 706480 ∧
    todayManagerLatestMs (superframeMs 9 10 2) (slotMs 9) = 1352730 ∧
    todayManagerLatestMs (superframeMs 12 10 2) (slotMs 12) = 4658680 ∧
    todayManagerLatestMs (superframeMs 7 50 3) (slotMs 7) = 863980 ∧
    todayManagerLatestMs (superframeMs 9 50 3) (slotMs 9) = 1352730 ∧
    todayManagerLatestMs (superframeMs 12 50 3) (slotMs 12) = 4658680 := by
  decide +kernel

theorem today_manager_earliest_values :
    todayManagerEarliestMs (superframeMs 7 10 2) (slotMs 7) = 600000 ∧
    todayManagerEarliestMs (superframeMs 9 10 2) (slotMs 9) = 1154000 ∧
    todayManagerEarliestMs (superframeMs 12 10 2) (slotMs 12) = 3988200 := by
  decide +kernel

theorem today_all_back_values :
    todayAllBackEarliestMs (superframeMs 7 10 2) (slotMs 7) 10 = 897000 ∧
    todayAllBackEarliestMs (superframeMs 9 10 2) (slotMs 9) 10 = 1727750 ∧
    todayAllBackEarliestMs (superframeMs 12 10 2) (slotMs 12) 10 = 5977200 ∧
    todayAllBackEarliestMs (superframeMs 7 50 3) (slotMs 7) 50 = 2800500 ∧
    todayAllBackEarliestMs (superframeMs 9 50 3) (slotMs 9) 50 = 4405250 ∧
    todayAllBackEarliestMs (superframeMs 12 50 3) (slotMs 12) 50 = 15259200 := by
  decide +kernel

end LoRaMesher.Election
