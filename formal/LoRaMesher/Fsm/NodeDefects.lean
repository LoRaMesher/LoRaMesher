/-
  LoRaMesher.Fsm.NodeDefects
  Fault recovery, liveness of the single-node state machine, and the defects
  that show on one node: each `defect_` theorem runs the audited firmware
  (`Cfg.firmware`) on a concrete input, each `fixed_` theorem states the
  property for the variant with the proposed fix.
-/
import LoRaMesher.Fsm.Local

namespace LoRaMesher.Fsm

open PState

/-- Case split on every `if` and `match`, then simplify. -/
local macro "crush" : tactic =>
  `(tactic| ((repeat' split) <;> (try simp_all) <;> (repeat' split) <;> (try simp_all)))

/-! ### Fault recovery -/

/-- A member that hears no beacon for five superframes in a row is in
    FAULT_RECOVERY, with an election pending unless it is NODE_ONLY. -/
theorem member_enters_fault_recovery (cfg : Cfg) (rnd : UInt16) (n : Node)
    (hs : n.state = normalOperation) (hm : n.missedBeacons = 0) :
    let n' := run cfg rnd n [.superframeNoBeacon, .superframeNoBeacon, .superframeNoBeacon,
      .superframeNoBeacon, .superframeNoBeacon]
    n'.state = faultRecovery ∧ n'.electionPending = decide (n.role ≠ .nodeOnly) := by
  rcases n with ⟨addr, role, state, nid, nm, prio, pend, sur, ret, sp, mb, cs, nf, nc⟩
  simp only at hs hm
  subst hs hm
  cases role <;> simp [run, step, superframeNoBeacon, startElectionBackoff] <;> decide

/-- FAULT_RECOVERY is left at the next wake-up of the protocol task (at most
    100 ms, `QUEUE_WAIT_TIMEOUT_MS`) when no election is pending. -/
theorem fault_recovery_without_election_leaves (cfg : Cfg) (rnd : UInt16) (n : Node)
    (hs : n.state = faultRecovery) (hp : n.electionPending = false) :
    (step cfg rnd n .taskTick).1.state =
      if n.role = .networkManager then networkManager else discovery := by
  simp [step, taskTick, hs, hp, startDiscovery_state]

theorem electionWindowClosed_leaves (cfg : Cfg) (rnd : UInt16) (n : Node)
    (hs : n.state = nmElection) :
    (electionWindowClosed cfg rnd n).state = networkManager ∨
      (electionWindowClosed cfg rnd n).state = discovery := by
  unfold electionWindowClosed; crush

/-- With an election pending, FAULT_RECOVERY is left when the backoff expires,
    and NM_ELECTION is left when the two-slot window closes. -/
theorem fault_recovery_with_election_leaves (cfg : Cfg) (rnd : UInt16) (n : Node)
    (hs : n.state = faultRecovery) (hp : n.electionPending = true) :
    let n1 := (step cfg rnd n .backoffExpired).1
    n1.state = nmElection ∧
      ((step cfg rnd n1 .electionWindowClosed).1.state = networkManager ∨
       (step cfg rnd n1 .electionWindowClosed).1.state = discovery) := by
  have h1 : (step cfg rnd n .backoffExpired).1.state = nmElection := by
    simp [step, electionBackoffExpired, hs, hp]
  exact ⟨h1, electionWindowClosed_leaves cfg rnd _ h1⟩

/-! ### No state is a trap -/

/-- Timeouts alone bring an AUTO node out of DISCOVERY: after at most six
    discovery windows (five re-arms after a surrender, then the timeout that
    creates the network) it manages a network. -/
theorem discovery_ends (cfg : Cfg) (rnd : UInt16) :
    ∀ (k : Nat) (n : Node), n.state = discovery → n.role = .auto →
      5 - n.surrenderRetries.toNat < k →
      (run cfg rnd n (List.replicate k .discoveryTimeout)).state = networkManager := by
  intro k
  induction k with
  | zero => intro n _ _ h; omega
  | succ k ih =>
    intro n hs hr hk
    simp only [List.replicate_succ, run, step]
    by_cases hsur : n.surrendered = true
    · by_cases hlt : n.surrenderRetries < 5
      · have hstep : discoveryTimeout cfg rnd n =
            { n with surrenderRetries := n.surrenderRetries + 1 } := by
          simp [discoveryTimeout, hs, hr, hsur, hlt]
        rw [hstep]
        apply ih
        · exact hs
        · exact hr
        · have h5 := UInt8.lt_iff_toNat_lt.mp hlt
          have : (5 : UInt8).toNat = 5 := rfl
          have h1 : (n.surrenderRetries + 1).toNat = n.surrenderRetries.toNat + 1 := by
            rw [UInt8.toNat_add]
            have : (1 : UInt8).toNat = 1 := rfl
            omega
          simp only [h1]; omega
      · have hstep : (discoveryTimeout cfg rnd n).state = networkManager := by
          simp [discoveryTimeout, hs, hr, hsur, hlt]
        exact run_manager_discoveryTimeout cfg rnd k _ hstep
    · have hstep : (discoveryTimeout cfg rnd n).state = networkManager := by
        simp [discoveryTimeout, hs, hr, hsur]
      exact run_manager_discoveryTimeout cfg rnd k _ hstep
where
  run_manager_discoveryTimeout (cfg : Cfg) (rnd : UInt16) :
      ∀ (k : Nat) (n : Node), n.state = networkManager →
        (run cfg rnd n (List.replicate k .discoveryTimeout)).state = networkManager := by
    intro k
    induction k with
    | zero => intro n h; exact h
    | succ k ih =>
      intro n h
      simp only [List.replicate_succ, run, step]
      apply ih
      simp [discoveryTimeout, h]

/-- Distance of a state from normal operation. -/
def rank : PState → Nat
  | normalOperation => 0
  | networkManager => 0
  | joining => 1
  | discovery => 2
  | nmElection => 3
  | faultRecovery => 4
  | initializing => 5

/-- No state is a trap: from every state outside normal operation some event
    other than a reboot brings the node strictly closer to it. The events are
    a timeout, a beacon, or an accepted JOIN_RESPONSE from the manager the node
    is joining. Holds for every role and for the firmware and the fixed
    variant alike. -/
theorem progress (cfg : Cfg) (rnd : UInt16) (n : Node) (h : 0 < rank n.state) :
    ∃ e : Event, e ≠ .reboot ∧ rank (step cfg rnd n e).1.state < rank n.state := by
  cases hst : n.state
  · refine ⟨.start, by decide, ?_⟩
    simp only [step, hst, ite_true]
    rw [startDiscovery_state]; split <;> decide
  · refine ⟨.recv (.syncBeacon 1 1 1) 0, by decide, ?_⟩
    have : (processSyncBeacon cfg n 1 1 1).1.state = joining := by
      unfold processSyncBeacon; simp [hst, startJoining]
    simp only [step, this]; decide
  · refine ⟨.recv (.joinResponse n.networkManager n.addr 0 0 .accepted n.networkId 0) 0,
      (by intro h; cases h), ?_⟩
    have : (processJoinResponse cfg n n.networkManager n.addr 0 0 .accepted n.networkId 0).1.state
        = normalOperation := by
      unfold processJoinResponse; simp [hst]
    simp only [step, this]; decide
  · rw [hst] at h; exact absurd h (by decide)
  · rw [hst] at h; exact absurd h (by decide)
  · by_cases hp : n.electionPending = true
    · refine ⟨.backoffExpired, by decide, ?_⟩
      have : (electionBackoffExpired n).1.state = nmElection := by
        simp [electionBackoffExpired, hst, hp]
      simp only [step, this]; decide
    · refine ⟨.taskTick, by decide, ?_⟩
      have hp' : n.electionPending = false := by simpa using hp
      have := fault_recovery_without_election_leaves cfg rnd n hst hp'
      rw [this]; split <;> decide
  · refine ⟨.electionWindowClosed, by decide, ?_⟩
    rcases electionWindowClosed_leaves cfg rnd n hst with h1 | h1 <;>
      simp only [step, h1] <;> decide

/-- A NODE_ONLY node that hears no network stays in DISCOVERY: the discovery
    timeout does nothing (PROTOCOL_SPEC.md 6.1.2). -/
theorem nodeOnly_stays_in_discovery (cfg : Cfg) (rnd : UInt16) (n : Node)
    (hr : n.role = .nodeOnly) : discoveryTimeout cfg rnd n = n := by
  unfold discoveryTimeout; crush

/-! ### Defect: NODE_ONLY node creates a network after a role change -/

/-- An AUTO member at 0x0005 of network 7. -/
def autoMember : Node :=
  { addr := 0x0005
    role := .auto
    state := PState.normalOperation
    networkId := 7
    networkManager := 0x0001
    controlSlot := 1
    networkFound := true }

/-- The application changes the role to NODE_ONLY while the election backoff
    runs (FAULT_RECOVERY). `ApplyRoleChange` (network_service.cpp:4292-4296)
    recomputes the priority and leaves `election_deadline_ms_` set. The
    backoff expires, the node claims with priority 0xFF, the window closes and
    `CreateNetwork` runs: a NODE_ONLY node is NETWORK_MANAGER. -/
theorem defect_node_only_creates_network :
    let n := run Cfg.firmware 0 autoMember
      [ .superframeNoBeacon, .superframeNoBeacon, .superframeNoBeacon, .superframeNoBeacon,
        .superframeNoBeacon, .roleChange .nodeOnly, .backoffExpired, .electionWindowClosed ]
    n.role = .nodeOnly ∧ n.state = PState.networkManager ∧ n.networkCreator = true := by
  decide

/-- The same happens when the role changes during the NM_ELECTION window. -/
theorem defect_node_only_creates_network_in_election :
    let n := run Cfg.firmware 0 autoMember
      [ .superframeNoBeacon, .superframeNoBeacon, .superframeNoBeacon, .superframeNoBeacon,
        .superframeNoBeacon, .backoffExpired, .roleChange .nodeOnly, .electionWindowClosed ]
    n.role = .nodeOnly ∧ n.state = PState.networkManager := by
  decide

/-- The invariant the fix restores: a NODE_ONLY node has no election pending
    and is neither in NM_ELECTION nor NETWORK_MANAGER. -/
def NodeOnlyOk (n : Node) : Prop :=
  n.role = .nodeOnly →
    n.electionPending = false ∧ n.state ≠ nmElection ∧ n.state ≠ networkManager

theorem nodeOnlyOk_reset (n : Node) : NodeOnlyOk (reset n) := by
  intro _; simp [reset]

/-- With the fix, every event keeps the invariant: a NODE_ONLY node never
    creates or manages a network, whatever frames it receives and whenever the
    role changes. -/
theorem fixed_node_only_never_manager (cfg : Cfg) (hfix : cfg.fixRole = true) (rnd : UInt16)
    (n : Node) (e : Event) (h : NodeOnlyOk n) : NodeOnlyOk (step cfg rnd n e).1 := by
  unfold NodeOnlyOk at *
  cases e with
  | recv m ctrl =>
    cases m with
    | syncBeacon s m' b =>
      simp only [step, processSyncBeacon, startJoining]
      cases hst : n.state <;> simp [hst] <;> crush
    | nmClaim s p i =>
      simp only [step, processNMClaim, electionBackoffExpired, surrender]
      crush
    | joinRequest s d sp nh => simpa [step] using h
    | joinResponse s d t nh st i c =>
      simp only [step, processJoinResponse]
      crush
  | roleChange r =>
    simp only [step, applyRoleChange, createNetwork]
    cases hst : n.state <;> cases r <;> simp [hfix] <;> crush
  | reboot => intro _; simp [step, reset]
  | start =>
    simp only [step, startDiscovery, createNetwork]; crush
  | discoveryTimeout =>
    simp only [step, discoveryTimeout, startElectionBackoff, createNetwork]; crush
  | joinTimeout => simp only [step, joinTimeout]; crush
  | taskTick => simp only [step, taskTick, startDiscovery, createNetwork]; crush
  | backoffExpired => simp only [step, electionBackoffExpired]; crush
  | electionWindowClosed =>
    simp only [step, electionWindowClosed, createNetwork, hfix]; crush
  | superframeNoBeacon =>
    simp only [step, superframeNoBeacon, startElectionBackoff]; crush
  | beaconSlot => simp only [step]; crush
  | joinSlot => simp only [step]; crush

/-- The fixed variant on the trigger of the defect: the node ends in
    DISCOVERY. -/
theorem fixed_node_only_trigger :
    (run Cfg.fixed 0 autoMember
      [ .superframeNoBeacon, .superframeNoBeacon, .superframeNoBeacon, .superframeNoBeacon,
        .superframeNoBeacon, .roleChange .nodeOnly, .backoffExpired, .taskTick,
        .electionWindowClosed ]).state = PState.discovery ∧
    (run Cfg.fixed 0 autoMember
      [ .superframeNoBeacon, .superframeNoBeacon, .superframeNoBeacon, .superframeNoBeacon,
        .superframeNoBeacon, .backoffExpired, .roleChange .nodeOnly,
        .electionWindowClosed ]).state = PState.discovery := by
  decide

/-! ### Defect: a configured manager yields to an AUTO member -/

/-- A NETWORK_MANAGER role node at 0x00C8 that created network 7. -/
def configuredManager : Node :=
  (step Cfg.firmware 0x00CF ({ addr := 0x00C8, role := .networkManager } : Node) Event.start).1

/-- The manager's own member 0x0002 (AUTO) loses the beacons for five
    superframes, its backoff expires and it sends NM_CLAIM with priority 65.
    The configured manager has priority 100, so it yields: it stops beaconing
    and goes to DISCOVERY (network_service.cpp:4127-4148). The specification
    says a NETWORK_MANAGER role node always beats AUTO. -/
theorem defect_configured_manager_yields_to_auto :
    configuredManager.state = PState.networkManager ∧
    configuredManager.electionPriority = 100 ∧
    (let member : Node := { autoMember with addr := 0x0002, networkManager := 0x00C8 }
     let r := step Cfg.firmware 0 (run Cfg.firmware 0 member
        [ .superframeNoBeacon, .superframeNoBeacon, .superframeNoBeacon, .superframeNoBeacon,
          .superframeNoBeacon ]) .backoffExpired
     r.2 = [.nmClaim 0x0002 65 7] ∧
     (step Cfg.firmware 0 configuredManager (.recv (.nmClaim 0x0002 65 7) 0)).1.state
        = PState.discovery) := by
  decide

/-- With non-overlapping ranges a manager with the NETWORK_MANAGER role never
    yields to the claim of an AUTO node: it keeps its state and answers with
    its own claim. Holds with and without the address tie-break. -/
theorem fixed_configured_manager_keeps_network (cfg : Cfg) (hfix : cfg.fixPriority = true)
    (n : Node) (b : Addr) (netId : UInt16)
    (hs : n.state = networkManager) (hr : n.role = .networkManager)
    (hp : n.electionPriority = prioOf cfg n.role n.addr) :
    processNMClaim cfg n b (prioOf cfg .auto b) netId = (n, [claimOf n]) := by
  have hlt := fixed_nm_role_beats_auto n.addr b
  have hy : yields cfg n (prioOf cfg .auto b) b = false := by
    simp only [yields, prioOf, hfix, ite_true, hp, hr]
    split
    · rw [Bool.eq_false_iff, ne_eq, yieldsToFixed_iff]
      rw [UInt8.lt_iff_toNat_lt] at hlt
      simp only; omega
    · simp only [yieldsTo, decide_eq_false_iff_not]
      rw [UInt8.lt_iff_toNat_lt] at *; omega
  simp [processNMClaim, hs, hy]

/-! ### Defect: join frames are not bound to the manager and network joined -/

/-- A joiner at 0x0005 that heard the beacon of network 0x1111 (manager
    0x0001) and is in JOINING. -/
def joiner : Node :=
  (step Cfg.firmware 0 ({ addr := 0x0005, role := .nodeOnly, state := PState.discovery } : Node)
    (Event.recv (.syncBeacon 0x0001 0x0001 0x1111) 0)).1

/-- A manager at 0x0009 of another network, 0x2222. -/
def otherManager : Node :=
  { addr := 0x0009
    role := .networkManager
    state := PState.networkManager
    networkId := 0x2222
    networkManager := 0x0009
    electionPriority := 4
    controlSlot := 0
    networkFound := true
    networkCreator := true }

/-- The manager of the joiner's own network, 0x1111, at 0x0001. -/
def homeManager : Node :=
  { addr := 0x0001
    role := .networkManager
    state := PState.networkManager
    networkId := 0x1111
    networkManager := 0x0001
    electionPriority := 0
    controlSlot := 0
    networkFound := true
    networkCreator := true }

/-- The JOIN_REQUEST of the joiner is addressed to manager 0x0001. The
    manager of the other network hears it and accepts it:
    `ProcessJoinRequest` (network_service.cpp:1876) checks
    `network_manager_ != node_address_` and never the destination. Its
    response goes to the sponsor named in the request, which relays it to the
    joiner without looking at its source or network id
    (`ForwardJoinResponseToSponsoredNode`, network_service.cpp:3710-3792). -/
theorem defect_manager_accepts_request_for_other_manager :
    joiner.state = PState.joining ∧ joiner.networkManager = 0x0001 ∧
    (step Cfg.firmware 0 joiner .joinSlot).2 = [.joinRequest 0x0005 0x0001 0x0001 0x0001] ∧
    (step Cfg.firmware 0 otherManager (.recv (.joinRequest 0x0005 0x0001 0x0001 0x0001) 3)).2
      = [.joinResponse 0x0009 0x0001 0x0005 0x0001 .accepted 0x2222 3] ∧
    (step Cfg.firmware 0 homeManager
        (.recv (.joinResponse 0x0009 0x0001 0x0005 0x0001 .accepted 0x2222 3) 0)).2
      = [.joinResponse 0x0009 0x0005 0 0x0005 .accepted 0x2222 3] := by
  decide

/-- The joiner accepts an ACCEPTED JOIN_RESPONSE from any source:
    `ProcessJoinResponse` (network_service.cpp:2119-2170) checks the
    destination and the JOINING state, it does not compare the source with
    the manager learnt from the beacon, and it reads the network id of the
    response only to log it. The joiner ends in NORMAL_OPERATION holding the
    network id of one network, the manager and the control slot index of
    another. -/
theorem defect_join_response_from_other_network :
    let n := (step Cfg.firmware 0 joiner
      (.recv (.joinResponse 0x0009 0x0005 0 0x0005 .accepted 0x2222 3) 0)).1
    n.state = PState.normalOperation ∧ n.networkId = 0x1111 ∧ n.networkManager = 0x0009 ∧
      n.controlSlot = 3 := by
  decide

/-- A manager that yielded (here to an NM_CLAIM, the same holds after a
    demotion) is in DISCOVERY and keeps `network_manager_ == node_address_`,
    so it still answers JOIN_REQUESTs with ACCEPTED. -/
theorem defect_yielded_manager_answers_join :
    let y := (step Cfg.firmware 0 otherManager (.recv (.nmClaim 0x0001 0 0x1111) 0)).1
    y.state = PState.discovery ∧ y.networkManager = y.addr ∧
    (step Cfg.firmware 0 y (.recv (.joinRequest 0x0005 0x0001 0 0) 3)).2
      = [.joinResponse 0x0009 0x0005 0 0 .accepted 0x1111 3] := by
  decide

/-- With the fix a node answers a JOIN_REQUEST as manager only in
    NETWORK_MANAGER state and only when it is the destination. -/
theorem fixed_manager_answers_own_requests_only (cfg : Cfg) (hfix : cfg.fixJoin = true)
    (n : Node) (src dest sponsor nextHop : Addr) (ctrl : UInt8)
    (src' dest' target nh : Addr) (st : JoinStatus) (id : UInt16) (c : UInt8)
    (h : Msg.joinResponse src' dest' target nh st id c ∈
      (processJoinRequest cfg n src dest sponsor nextHop ctrl).2) :
    n.state = networkManager ∧ dest = n.addr ∧ n.networkManager = n.addr := by
  unfold processJoinRequest at h
  revert h; crush

/-- With the fix, a join completes only on a response from the manager the
    node is joining, carrying the network id it is joining (or none). The node
    then holds the same network id and manager as the beacon that started the
    join. -/
theorem fixed_join_completes_consistently (cfg : Cfg) (hfix : cfg.fixJoin = true)
    (n : Node) (src dest target nextHop : Addr) (status : JoinStatus) (netId : UInt16)
    (ctrl : UInt8) (hj : n.state = joining)
    (h : (processJoinResponse cfg n src dest target nextHop status netId ctrl).1.state
      = normalOperation) :
    src = n.networkManager ∧ (netId = 0 ∨ netId = n.networkId) ∧
    (processJoinResponse cfg n src dest target nextHop status netId ctrl).1.networkManager
      = n.networkManager ∧
    (processJoinResponse cfg n src dest target nextHop status netId ctrl).1.networkId
      = n.networkId := by
  unfold processJoinResponse at h ⊢
  revert h; crush
  all_goals (by_cases h0 : netId = 0 <;> simp_all)

/-- The fixed variant on the triggers of the defect: the foreign manager
    stays silent and the foreign response is ignored. -/
theorem fixed_join_triggers :
    (step Cfg.fixed 0 otherManager (.recv (.joinRequest 0x0005 0x0001 0x0001 0x0001) 3)).2 = [] ∧
    (step Cfg.fixed 0 joiner (.recv (.joinResponse 0x0009 0x0005 0 0x0005 .accepted 0x2222 3) 0)).1
      = joiner ∧
    (step Cfg.fixed 0 joiner (.recv (.joinResponse 0x0001 0x0005 0 0 .accepted 0x1111 3) 0)).1.state
      = PState.normalOperation := by
  decide

end LoRaMesher.Fsm
