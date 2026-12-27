/-
  LoRaMesher.Liveness.Cycles
  Livelocks of the per-node state machine: cycles of states a node goes round
  for ever without joining a network and without forming one.

  `LoRaMesher.Liveness.Local` shows that local timers alone always lead an
  electable node to a working state. The cycles below need frames: each
  round, a sync beacon arrives before the discovery window ends
  (one superframe against three, superframe_service.cpp:342-360), so the
  discovery timer that would end the cycle is re-armed and never fires
  (`StartDiscovery` writes `discovery_start_time_`, network_service.cpp:689).

  Both cycles hold for the audited firmware and for every fixed variant
  (`cfg` is free): no open pull request changes this path.
-/
import LoRaMesher.Liveness.Local

namespace LoRaMesher.Liveness

open LoRaMesher.Fsm
open LoRaMesher.Fsm.PState

/-- A node that is looking for network `bid` managed by `mgr` and has heard
    nothing yet in this discovery round. `join_retry_count_`, which the model
    leaves out, saturates at 255 and does not end the cycle. -/
structure Searching (n : Node) (mgr : Addr) (bid : UInt16) : Prop where
  state : n.state = discovery
  role : n.role ≠ .networkManager
  manager : n.networkManager = mgr
  netId : n.networkId = bid
  sponsor : n.selectedSponsor = 0
  missed : n.missedBeacons = 0
  pending : n.electionPending = false
  found : n.networkFound = false
  creator : n.networkCreator = false

/-- One round of a rejected join: the manager's beacon, its JOIN_RESPONSE
    with status REJECTED (network full, `ShouldAcceptJoin`
    network_service.cpp:3019-3055), then the next wake of the protocol task in
    FAULT_RECOVERY (lora_mesh_protocol.cpp:1214-1230). -/
def rejectedRound (n : Node) (mgr : Addr) (bid : UInt16) (ctrl : UInt8) : List Event :=
  [ .recv (.syncBeacon mgr mgr bid) 0,
    .joinSlot,
    .recv (.joinResponse mgr n.addr 0 0 .rejected bid ctrl) 0,
    .taskTick ]

/-- One round of an unanswered join: the beacon is heard (directly or
    relayed by `src`), the JOIN_REQUEST is sent, no JOIN_RESPONSE comes back
    (one-way link, or the request is lost every time), the join timeout
    fires, then the protocol task wakes in FAULT_RECOVERY. -/
def unansweredRound (mgr : Addr) (bid : UInt16) : List Event :=
  [ .recv (.syncBeacon mgr mgr bid) 0,
    .joinSlot,
    .joinTimeout,
    .taskTick ]

/-- Livelock, rejected join. After one round the node is in exactly the
    state it started from: DISCOVERY, JOINING, FAULT_RECOVERY, DISCOVERY. -/
theorem risk_join_rejected_round_is_a_cycle (cfg : Cfg) (rnd : UInt16) (n : Node) (mgr : Addr)
    (bid : UInt16) (ctrl : UInt8) (h : Searching n mgr bid) :
    run cfg rnd n (rejectedRound n mgr bid ctrl) = n := by
  obtain ⟨addr, role, state, nid, nm, prio, pending, surr, retries, sponsor, missed, ctrl', found,
    creator⟩ := n
  obtain ⟨h1, h2, h3, h4, h5, h6, h7, h8, h9⟩ := h
  simp only at h1 h2 h3 h4 h5 h6 h7 h8 h9
  subst h1 h3 h4 h5 h6 h7 h8 h9
  cases role <;> first | exact absurd rfl h2 | skip
  all_goals
    simp [rejectedRound, run, step, processSyncBeacon, startJoining, processJoinResponse, taskTick,
      startDiscovery]
  all_goals (repeat' split) <;> simp_all

/-- Livelock, unanswered join. Same cycle through the join timeout. -/
theorem risk_join_unanswered_round_is_a_cycle (cfg : Cfg) (rnd : UInt16) (n : Node) (mgr : Addr)
    (bid : UInt16) (h : Searching n mgr bid) :
    run cfg rnd n (unansweredRound mgr bid) = n := by
  obtain ⟨addr, role, state, nid, nm, prio, pending, surr, retries, sponsor, missed, ctrl', found,
    creator⟩ := n
  obtain ⟨h1, h2, h3, h4, h5, h6, h7, h8, h9⟩ := h
  simp only at h1 h2 h3 h4 h5 h6 h7 h8 h9
  subst h1 h3 h4 h5 h6 h7 h8 h9
  cases role <;> first | exact absurd rfl h2 | skip
  all_goals
    simp [unansweredRound, run, step, processSyncBeacon, startJoining, joinTimeout, taskTick,
      startDiscovery]
  all_goals (repeat' split) <;> simp_all

/-- `k` rounds in a row. -/
def rounds (round : List Event) : Nat → List Event
  | 0 => []
  | k + 1 => round ++ rounds round k

theorem run_append (cfg : Cfg) (rnd : UInt16) (n : Node) (a b : List Event) :
    run cfg rnd n (a ++ b) = run cfg rnd (run cfg rnd n a) b := by
  induction a generalizing n with
  | nil => rfl
  | cons e es ih => simp only [List.cons_append, run]; exact ih _

theorem run_rounds (cfg : Cfg) (rnd : UInt16) (n : Node) (round : List Event)
    (h : run cfg rnd n round = n) (k : Nat) : run cfg rnd n (rounds round k) = n := by
  induction k with
  | zero => rfl
  | succ k ih => simp only [rounds]; rw [run_append, h, ih]

/-- The rejected-join cycle never ends: after any number of rounds the node
    is still in DISCOVERY, never a member and never a manager. A node in
    range of a full network, also an AUTO node, never forms its own network.
    The manager answers one JOIN_REQUEST per round for ever. -/
theorem risk_join_rejected_forever (cfg : Cfg) (rnd : UInt16) (n : Node) (mgr : Addr)
    (bid : UInt16) (ctrl : UInt8) (h : Searching n mgr bid) (k : Nat) :
    (run cfg rnd n (rounds (rejectedRound n mgr bid ctrl) k)).state = discovery := by
  rw [run_rounds cfg rnd n _ (risk_join_rejected_round_is_a_cycle cfg rnd n mgr bid ctrl h) k]
  exact h.state

/-- The unanswered-join cycle never ends either. A node that hears the
    beacons of a network whose manager never answers it (one-way link) keeps
    trying for ever and never forms its own network. -/
theorem risk_join_unanswered_forever (cfg : Cfg) (rnd : UInt16) (n : Node) (mgr : Addr)
    (bid : UInt16) (h : Searching n mgr bid) (k : Nat) :
    (run cfg rnd n (rounds (unansweredRound mgr bid) k)).state = discovery := by
  rw [run_rounds cfg rnd n _ (risk_join_unanswered_round_is_a_cycle cfg rnd n mgr bid h) k]
  exact h.state

/-- The states of one rejected round, on a concrete AUTO node. -/
theorem risk_join_rejected_trace :
    let n : Node := { addr := 5, role := .auto, state := discovery, networkManager := 1,
                      networkId := 0x1111 }
    let ev := rejectedRound n 1 0x1111 0xFF
    (run Cfg.firmware 0 n (ev.take 1)).state = joining ∧
    (run Cfg.firmware 0 n (ev.take 3)).state = faultRecovery ∧
    (run Cfg.firmware 0 n ev) = n ∧
    (run Cfg.fixed 0 n ev) = n := by
  decide

/-! ### What ends the cycle

A bound on consecutive failed joins. `failed` counts the rounds that ended in
FAULT_RECOVERY without a join. After `limit` such rounds an electable node
stops answering beacons of that network for one discovery window, so the
discovery timer fires and the node creates its own network. This is one
possible fix, stated to show that a bounded variant exists. -/

/-- The proposed rule, as a function of the counter: `true` means "ignore
    the beacon this round". -/
def giveUp (limit failed : Nat) : Bool := decide (limit ≤ failed)

/-- One round with the rule: either the round fails again and the counter
    grows, or the node ignores the beacon and the discovery timer fires. -/
def boundedRound (cfg : Cfg) (rnd : UInt16) (limit : Nat) (mgr : Addr) (bid : UInt16)
    (s : Node × Nat) : Node × Nat :=
  if giveUp limit s.2 then (run cfg rnd s.1 [.discoveryTimeout], 0)
  else (run cfg rnd s.1 (unansweredRound mgr bid), s.2 + 1)

def boundedRounds (cfg : Cfg) (rnd : UInt16) (limit : Nat) (mgr : Addr) (bid : UInt16) :
    Nat → Node × Nat → Node × Nat
  | 0, s => s
  | k + 1, s => boundedRounds cfg rnd limit mgr bid k (boundedRound cfg rnd limit mgr bid s)

/-- With the rule an AUTO node that is never admitted manages its own
    network after `limit + 1` rounds. -/
theorem fixed_join_rounds_bounded (cfg : Cfg) (rnd : UInt16) (n : Node) (mgr : Addr)
    (bid : UInt16) (h : Searching n mgr bid) (ha : n.role = .auto) (hsurr : n.surrendered = false)
    (limit : Nat) :
    (boundedRounds cfg rnd limit mgr bid (limit + 1) (n, 0)).1.state = networkManager := by
  have hcyc := risk_join_unanswered_round_is_a_cycle cfg rnd n mgr bid h
  have key : ∀ (j f : Nat), f + j = limit →
      (boundedRounds cfg rnd limit mgr bid (j + 1) (n, f)).1.state = networkManager := by
    intro j
    induction j with
    | zero =>
      intro f hf
      have hg : giveUp limit f = true := by simp [giveUp]; omega
      simp only [boundedRounds, boundedRound, hg, ite_true, run, step]
      simp [discoveryTimeout, h.state, ha, hsurr, createNetwork]
    | succ j ih =>
      intro f hf
      have hg : giveUp limit f = false := by simp [giveUp]; omega
      have : boundedRound cfg rnd limit mgr bid (n, f) = (n, f + 1) := by
        simp only [boundedRound, hg, Bool.false_eq_true, ite_false, hcyc]
      show (boundedRounds cfg rnd limit mgr bid (j + 1)
        (boundedRound cfg rnd limit mgr bid (n, f))).1.state = networkManager
      rw [this]
      exact ih (f + 1) (by omega)
  exact key limit 0 (by omega)

end LoRaMesher.Liveness
