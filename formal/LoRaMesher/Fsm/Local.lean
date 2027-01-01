/-
  LoRaMesher.Fsm.Local
  Properties of one node's state machine (`LoRaMesher.Fsm.Node`) against
  PROTOCOL_SPEC.md section 2, and the defects visible on a single node.
-/
import LoRaMesher.Fsm.Node

namespace LoRaMesher.Fsm

open PState

/-- Case split on every `if` and `match`, then simplify. -/
local macro "crush" : tactic =>
  `(tactic| ((repeat' split) <;> (try simp_all) <;> (repeat' split) <;> (try simp_all)))

/-! ### State reached by each handler -/

@[simp] theorem createNetwork_state (cfg : Cfg) (rnd : UInt16) (n : Node) :
    (createNetwork cfg rnd n).state = networkManager := rfl

theorem startDiscovery_state (cfg : Cfg) (rnd : UInt16) (n : Node) :
    (startDiscovery cfg rnd n).state = if n.role = .networkManager then networkManager
      else discovery := by
  unfold startDiscovery; split <;> simp_all

@[simp] theorem startElectionBackoff_state (cfg : Cfg) (n : Node) :
    (startElectionBackoff cfg n).state = n.state := by
  unfold startElectionBackoff; split <;> rfl

theorem discoveryTimeout_state (cfg : Cfg) (rnd : UInt16) (n : Node) :
    (discoveryTimeout cfg rnd n).state = n.state ∨
      (n.state = discovery ∧ n.role ≠ .nodeOnly ∧
        ((discoveryTimeout cfg rnd n).state = networkManager ∨
         (discoveryTimeout cfg rnd n).state = faultRecovery)) := by
  unfold discoveryTimeout
  crush

theorem joinTimeout_state (n : Node) :
    (joinTimeout n).state = n.state ∨
      (n.state = joining ∧ (joinTimeout n).state = faultRecovery) := by
  unfold joinTimeout; split <;> simp_all

theorem taskTick_state (cfg : Cfg) (rnd : UInt16) (n : Node) :
    (taskTick cfg rnd n).state = n.state ∨
      (n.state = faultRecovery ∧ n.electionPending = false ∧
        (taskTick cfg rnd n).state = if n.role = .networkManager then networkManager
          else discovery) := by
  unfold taskTick; split
  · rename_i h; right
    simp only [Bool.and_eq_true, decide_eq_true_eq, Bool.not_eq_true'] at h
    refine ⟨h.1, h.2, ?_⟩
    rw [startDiscovery_state]
  · left; rfl

theorem electionBackoffExpired_state (n : Node) :
    (electionBackoffExpired n).1.state = n.state ∨
      (n.state = faultRecovery ∧ n.electionPending = true ∧
        (electionBackoffExpired n).1.state = nmElection) := by
  unfold electionBackoffExpired; split <;> simp_all

theorem electionWindowClosed_state (cfg : Cfg) (rnd : UInt16) (n : Node) :
    (electionWindowClosed cfg rnd n).state = n.state ∨
      (n.state = nmElection ∧
        ((electionWindowClosed cfg rnd n).state = discovery ∨
         (electionWindowClosed cfg rnd n).state = networkManager)) := by
  unfold electionWindowClosed
  crush

theorem superframeNoBeacon_state (cfg : Cfg) (n : Node) :
    (superframeNoBeacon cfg n).state = n.state ∨
      (n.state = normalOperation ∧ (superframeNoBeacon cfg n).state = faultRecovery) := by
  unfold superframeNoBeacon
  crush

theorem processNMClaim_state (cfg : Cfg) (n : Node) (src : Addr) (prio : UInt8) (netId : UInt16) :
    (processNMClaim cfg n src prio netId).1.state = n.state ∨
      ((n.state = networkManager ∨ n.state = faultRecovery ∨ n.state = nmElection) ∧
        (processNMClaim cfg n src prio netId).1.state = discovery) ∨
      (n.state = faultRecovery ∧ (processNMClaim cfg n src prio netId).1.state = nmElection) := by
  unfold processNMClaim
  split
  · split
    · right; left; simp_all [surrender]
    · left; rfl
  · split
    · left; rfl
    · have hs : n.state = faultRecovery ∨ n.state = nmElection := by
        cases hst : n.state <;> simp_all
      split
      · right; left; exact ⟨Or.inr hs, rfl⟩
      · split
        · rcases electionBackoffExpired_state n with h | ⟨h, _, h'⟩
          · left; exact h
          · right; right; exact ⟨h, h'⟩
        · left; rfl

theorem startJoining_state (n : Node) :
    (startJoining n).state = if n.state = normalOperation then normalOperation else joining := by
  unfold startJoining; split <;> simp_all

theorem processSyncBeacon_state (cfg : Cfg) (n : Node) (src nm : Addr) (bid : UInt16) :
    (processSyncBeacon cfg n src nm bid).1.state = n.state ∨
      ((n.state = discovery ∨ n.state = nmElection) ∧
        (processSyncBeacon cfg n src nm bid).1.state = joining) := by
  unfold processSyncBeacon
  cases hst : n.state <;> simp [startJoining, hst] <;> crush

theorem processJoinResponse_state (cfg : Cfg) (n : Node) (src dest target nextHop : Addr)
    (status : JoinStatus) (netId : UInt16) (ctrl : UInt8) :
    (processJoinResponse cfg n src dest target nextHop status netId ctrl).1.state = n.state ∨
      (n.state = joining ∧ dest = n.addr ∧
        ((processJoinResponse cfg n src dest target nextHop status netId ctrl).1.state
            = normalOperation ∧ status = .accepted ∨
         (processJoinResponse cfg n src dest target nextHop status netId ctrl).1.state
            = faultRecovery ∧ status = .rejected)) := by
  unfold processJoinResponse
  crush

@[simp] theorem processJoinRequest_node (cfg : Cfg) (n : Node) (src dest sponsor nextHop : Addr)
    (ctrl : UInt8) : (processJoinRequest cfg n src dest sponsor nextHop ctrl).1 = n := by
  unfold processJoinRequest
  crush

theorem applyRoleChange_state (cfg : Cfg) (rnd : UInt16) (n : Node) (r : Role) :
    (applyRoleChange cfg rnd n r).1.state = n.state ∨
      (r = .networkManager ∧ (applyRoleChange cfg rnd n r).1.state = networkManager ∧
        (n.state = initializing ∨ n.state = discovery ∨ n.state = faultRecovery ∨
          n.state = nmElection)) ∨
      (n.state = networkManager ∧ (applyRoleChange cfg rnd n r).1.state = discovery) ∨
      (cfg.fixRole = true ∧ r = .nodeOnly ∧ n.state = nmElection ∧
        (applyRoleChange cfg rnd n r).1.state = discovery) := by
  unfold applyRoleChange
  cases hst : n.state <;> simp <;> crush

/-! ### Transitions against PROTOCOL_SPEC.md section 2 -/

/-- Every change of protocol state the modelled handlers can make. -/
def codeTransitions : List (PState × PState) :=
  [ (initializing, discovery), (initializing, networkManager),
    (discovery, joining), (discovery, networkManager), (discovery, faultRecovery),
    (joining, normalOperation), (joining, faultRecovery),
    (normalOperation, faultRecovery),
    (networkManager, discovery),
    (faultRecovery, discovery), (faultRecovery, networkManager), (faultRecovery, nmElection),
    (nmElection, discovery), (nmElection, networkManager), (nmElection, joining) ]

/-- A reboot leads to INITIALIZING from anywhere. Every other event keeps the
    state or takes one of `codeTransitions`. -/
theorem step_transition (cfg : Cfg) (rnd : UInt16) (n : Node) (e : Event) (he : e ≠ .reboot) :
    (step cfg rnd n e).1.state = n.state ∨
      (n.state, (step cfg rnd n e).1.state) ∈ codeTransitions := by
  cases e with
  | reboot => exact absurd rfl he
  | start =>
    simp only [step]; split
    · rename_i h; right; rw [startDiscovery_state, h]; split <;> simp [codeTransitions]
    · left; rfl
  | discoveryTimeout =>
    rcases discoveryTimeout_state cfg rnd n with h | ⟨h, _, h' | h'⟩ <;>
      simp_all [step, codeTransitions]
  | joinTimeout =>
    rcases joinTimeout_state n with h | ⟨h, h'⟩ <;> simp_all [step, codeTransitions]
  | taskTick =>
    rcases taskTick_state cfg rnd n with h | ⟨h, _, h'⟩
    · left; exact h
    · right; simp only [step]; rw [h', h]; split <;> simp [codeTransitions]
  | backoffExpired =>
    rcases electionBackoffExpired_state n with h | ⟨h, _, h'⟩ <;>
      simp_all [step, codeTransitions]
  | electionWindowClosed =>
    rcases electionWindowClosed_state cfg rnd n with h | ⟨h, h' | h'⟩ <;>
      simp_all [step, codeTransitions]
  | superframeNoBeacon =>
    rcases superframeNoBeacon_state cfg n with h | ⟨h, h'⟩ <;> simp_all [step, codeTransitions]
  | beaconSlot => left; simp only [step]; split <;> rfl
  | joinSlot => left; simp only [step]; split <;> rfl
  | roleChange r =>
    rcases applyRoleChange_state cfg rnd n r with h | ⟨_, h', h | h | h | h⟩ | ⟨h, h'⟩ |
      ⟨_, _, h, h'⟩ <;> simp_all [step, codeTransitions]
  | recv m ctrl =>
    cases m with
    | syncBeacon src nm bid =>
      rcases processSyncBeacon_state cfg n src nm bid with h | ⟨h | h, h'⟩ <;>
        simp_all [step, codeTransitions]
    | nmClaim src prio netId =>
      rcases processNMClaim_state cfg n src prio netId with h | ⟨h | h | h, h'⟩ | ⟨h, h'⟩ <;>
        simp_all [step, codeTransitions]
    | joinRequest src dest sponsor nextHop => left; simp [step]
    | joinResponse src dest target nextHop status netId c =>
      rcases processJoinResponse_state cfg n src dest target nextHop status netId c with
        h | ⟨h, _, ⟨h', _⟩ | ⟨h', _⟩⟩ <;> simp_all [step, codeTransitions]

/-- The transitions PROTOCOL_SPEC.md allows, read generously: the table of
    section 2.3, the diagram of section 2.1 (NETWORK_MANAGER to FAULT_RECOVERY)
    and the text of section 2.2 (DISCOVERY to FAULT_RECOVERY on a critical
    error, and the three NM_ELECTION transitions). -/
def specTransitions : List (PState × PState) :=
  [ (initializing, discovery), (discovery, joining), (discovery, networkManager),
    (joining, normalOperation), (joining, faultRecovery),
    (normalOperation, networkManager), (normalOperation, faultRecovery),
    (networkManager, normalOperation), (faultRecovery, discovery),
    (networkManager, faultRecovery),
    (discovery, faultRecovery), (faultRecovery, nmElection),
    (nmElection, networkManager), (nmElection, discovery) ]

/-- Spec mismatch: four transitions the code takes are in no part of
    section 2. -/
theorem defect_spec_transitions_not_in_spec :
    codeTransitions.filter (fun t => !specTransitions.contains t) =
      [ (initializing, networkManager), (networkManager, discovery),
        (faultRecovery, networkManager), (nmElection, joining) ] := by
  decide

/-- Spec mismatch: three transitions of the specification are never taken by
    the code. -/
theorem defect_spec_transitions_never_taken :
    specTransitions.filter (fun t => !codeTransitions.contains t) =
      [ (normalOperation, networkManager), (networkManager, normalOperation),
        (networkManager, faultRecovery) ] := by
  decide

/-- An AUTO node at address 0x0080 that manages network 7. -/
def managerAt80 : Node :=
  { addr := 0x80
    role := .auto
    state := PState.networkManager
    electionPriority := 128
    networkManager := 0x80
    networkId := 7 }

/-- Each of the four unspecified transitions is really taken (audited
    firmware, concrete node). -/
theorem defect_spec_transition_witnesses :
    -- a NETWORK_MANAGER role node skips discovery
    (step Cfg.firmware 0 ({ addr := 1, role := .networkManager } : Node) Event.start).1.state
      = PState.networkManager ∧
    -- a manager that hears a better NM_CLAIM goes to DISCOVERY
    (step Cfg.firmware 0 managerAt80 (Event.recv (.nmClaim 2 65 7) 0)).1.state
      = PState.discovery ∧
    -- a NETWORK_MANAGER role node leaves FAULT_RECOVERY by creating a network
    (step Cfg.firmware 0 ({ addr := 1, role := .networkManager, state := PState.faultRecovery }
      : Node) Event.taskTick).1.state = PState.networkManager ∧
    -- a node in NM_ELECTION that hears a beacon starts joining
    (step Cfg.firmware 0 ({ addr := 5, role := .auto, state := PState.nmElection } : Node)
      (Event.recv (.syncBeacon 1 1 7) 0)).1.state = PState.joining := by
  decide

/-- No event other than a reboot leads to INITIALIZING, and a member never
    becomes manager without passing through FAULT_RECOVERY. -/
theorem no_direct_member_to_manager (cfg : Cfg) (rnd : UInt16) (n : Node) (e : Event)
    (he : e ≠ .reboot) (hn : n.state = normalOperation) :
    (step cfg rnd n e).1.state = normalOperation ∨
      (step cfg rnd n e).1.state = faultRecovery := by
  rcases step_transition cfg rnd n e he with h | h
  · left; rw [h, hn]
  · rw [hn] at h; simp [codeTransitions] at h; right; exact h

/-! ### Frames that must be ignored -/

/-- A JOIN_RESPONSE addressed to this node is acted on in JOINING only. -/
theorem joinResponse_ignored_unless_joining (cfg : Cfg) (n : Node) (src nextHop : Addr)
    (status : JoinStatus) (netId : UInt16) (ctrl : UInt8) (h : n.state ≠ joining) :
    processJoinResponse cfg n src n.addr 0 nextHop status netId ctrl = (n, []) := by
  unfold processJoinResponse; crush

/-- A JOIN_RESPONSE addressed to another node never changes this node. -/
theorem joinResponse_other_destination (cfg : Cfg) (n : Node) (src dest target nextHop : Addr)
    (status : JoinStatus) (netId : UInt16) (ctrl : UInt8) (h : dest ≠ n.addr) :
    (processJoinResponse cfg n src dest target nextHop status netId ctrl).1 = n := by
  unfold processJoinResponse; crush

/-- A duplicate or delayed accepted JOIN_RESPONSE that arrives after the join
    completed changes nothing. -/
theorem joinResponse_duplicate_ignored (cfg : Cfg) (n : Node) (src nextHop : Addr)
    (netId : UInt16) (ctrl ctrl' : UInt8) (src' nextHop' : Addr) (netId' : UInt16)
    (status' : JoinStatus) :
    let n1 := (processJoinResponse cfg n src n.addr 0 nextHop .accepted netId ctrl).1
    n1.state = normalOperation →
      processJoinResponse cfg n1 src' n1.addr 0 nextHop' status' netId' ctrl' = (n1, []) := by
  intro n1 h1
  apply joinResponse_ignored_unless_joining
  rw [h1]; decide

/-- An NM_CLAIM is ignored in INITIALIZING, DISCOVERY, JOINING and
    NORMAL_OPERATION. -/
theorem nmClaim_ignored (cfg : Cfg) (n : Node) (src : Addr) (prio : UInt8) (netId : UInt16)
    (h : n.state = initializing ∨ n.state = discovery ∨ n.state = joining ∨
      n.state = normalOperation) :
    processNMClaim cfg n src prio netId = (n, []) := by
  unfold processNMClaim
  rcases h with h | h | h | h <;> simp [h]

/-- A SYNC_BEACON is ignored in INITIALIZING. -/
theorem syncBeacon_ignored_initializing (cfg : Cfg) (n : Node) (src nm : Addr) (bid : UInt16)
    (h : n.state = initializing) : processSyncBeacon cfg n src nm bid = (n, []) := by
  unfold processSyncBeacon; simp [h]

/-- A member or a joiner ignores the beacon of another network. -/
theorem syncBeacon_foreign_ignored (cfg : Cfg) (n : Node) (src nm : Addr) (bid : UInt16)
    (hs : n.state = normalOperation ∨ n.state = joining)
    (h1 : n.networkId ≠ 0) (h2 : bid ≠ 0) (h3 : bid ≠ n.networkId) :
    processSyncBeacon cfg n src nm bid = (n, []) := by
  unfold processSyncBeacon
  rcases hs with h | h <;> simp [h, h1, h2, h3]

/-- With merge disabled (the audited configuration) a manager ignores every
    beacon. -/
theorem syncBeacon_manager_ignores (cfg : Cfg) (n : Node) (src nm : Addr) (bid : UInt16)
    (hm : cfg.mergeEnabled = false) (h : n.state = networkManager) :
    processSyncBeacon cfg n src nm bid = (n, []) := by
  unfold processSyncBeacon; simp [h, hm]

/-- Only a manager or a member transmits a SYNC_BEACON: a node in
    INITIALIZING, DISCOVERY, JOINING, FAULT_RECOVERY or NM_ELECTION never
    does, so a node that lost its manager stops beaconing in the old
    schedule. -/
theorem beacon_only_from_manager_or_member (cfg : Cfg) (rnd : UInt16) (n : Node) (e : Event)
    (src nm : Addr) (bid : UInt16)
    (h : Msg.syncBeacon src nm bid ∈ (step cfg rnd n e).2) :
    n.state = networkManager ∨ n.state = normalOperation := by
  cases e with
  | recv m ctrl =>
    cases m with
    | syncBeacon s m' b =>
      simp only [step, processSyncBeacon] at h
      cases hst : n.state <;> simp [hst] at h ⊢ <;> revert h <;> crush
    | nmClaim s p i =>
      simp only [step, processNMClaim, electionBackoffExpired, claimOf] at h
      revert h; crush
    | joinRequest s d sp nh =>
      simp only [step, processJoinRequest] at h
      revert h; crush
    | joinResponse s d t nh st i c =>
      simp only [step, processJoinResponse] at h
      revert h; crush
  | beaconSlot =>
    simp only [step] at h
    revert h; crush
  | roleChange r =>
    simp only [step, applyRoleChange, claimOf] at h
    revert h; crush
  | backoffExpired =>
    simp only [step, electionBackoffExpired, claimOf] at h
    revert h; crush
  | joinSlot => simp only [step] at h; revert h; crush
  | start => simp only [step] at h; revert h; crush
  | _ => simp [step] at h
