/-
  LoRaMesher.Liveness.Local
  Liveness of the per-node state machine of `LoRaMesher.Fsm.Node` under its
  own timers only: no frame is ever received.

  The question answered here: can a node wait forever on a frame that never
  comes? For every protocol state the firmware arms one timer
  (lora_mesh_protocol.cpp:1045-1077 and 1195-1243, network_service.cpp
  `HandleSuperframeStart` 3536-3561). `armedTimer` names that timer. `tick`
  fires it. The theorems say where a node ends when only `tick` happens.

  Fairness assumption of every theorem in this file: the armed timer fires.
  In the C++ the handlers of DISCOVERY, JOINING and FAULT_RECOVERY run only
  when the protocol task's queue wait times out, see
  `LoRaMesher.Liveness.Starvation` for the case where that never happens.
-/
import LoRaMesher.Fsm.Local

namespace LoRaMesher.Liveness

open LoRaMesher.Fsm
open LoRaMesher.Fsm.PState

/-- The timer armed in each protocol state.
    - INITIALIZING: none. `LoRaMeshProtocol::Start` is an API call
      (`Event.start`), listed here so that the schedule is total.
    - DISCOVERY: discovery window, 3 superframes plus jitter
      (superframe_service.cpp:342-360, `PerformDiscovery`).
    - JOINING: 13 superframes (`PerformJoining`, network_service.cpp:2940).
    - FAULT_RECOVERY: the election backoff when one is pending, else the next
      wake of the protocol task (lora_mesh_protocol.cpp:1214-1230).
    - NM_ELECTION: two slots (`PerformNMElection`).
    - NORMAL_OPERATION: the superframe start with no beacon heard.
    - NETWORK_MANAGER: its beacon slot. -/
def armedTimer (n : Node) : Event :=
  match n.state with
  | initializing => .start
  | discovery => .discoveryTimeout
  | joining => .joinTimeout
  | faultRecovery => if n.electionPending then .backoffExpired else .taskTick
  | nmElection => .electionWindowClosed
  | normalOperation => .superframeNoBeacon
  | networkManager => .beaconSlot

/-- The armed timer fires. Frames the node queues are dropped: nobody hears
    them. -/
def tick (cfg : Cfg) (rnd : UInt16) (n : Node) : Node := (step cfg rnd n (armedTimer n)).1

/-- `k` timer events in a row. -/
def ticks (cfg : Cfg) (rnd : UInt16) : Nat → Node → Node
  | 0, n => n
  | k + 1, n => ticks cfg rnd k (tick cfg rnd n)

/-! ### Measure -/

/-- Timer events left in DISCOVERY before the node creates a network. A node
    that surrendered waits `kMaxSurrenderDiscoveryRetries` more windows, and a
    NETWORK_MANAGER role then goes through one election. -/
def dCost (role : Role) (surr : Bool) (retries : UInt8) : Nat :=
  if surr then
    (if retries.toNat < 5 then 5 - retries.toNat else 0) + (if role = .networkManager then 3 else 1)
  else 1

/-- Timer events left in NM_ELECTION. -/
def eCost (role : Role) (surr : Bool) (retries : UInt8) : Nat :=
  if surr then 1 + dCost role true retries else 1

/-- Timer events left in FAULT_RECOVERY. -/
def fCost (role : Role) (pending surr : Bool) (retries : UInt8) : Nat :=
  if pending then 1 + eCost role surr retries
  else if role = .networkManager then 1
  else 1 + dCost role surr retries

/-- Superframes without beacon before a member enters FAULT_RECOVERY. The
    counter is a `uint8_t` compared with `>= 5` after the increment, so the
    value 255 wraps to 0 and needs six superframes. The firmware keeps the
    counter below 5 in NORMAL_OPERATION, the model proves the bound for every
    value. -/
def kCost (missed : UInt8) : Nat :=
  if missed.toNat = 255 then 6 else if 4 ≤ missed.toNat then 1 else 5 - missed.toNat

/-- Number of timer events before the node manages a network. -/
def mu (n : Node) : Nat :=
  match n.state with
  | networkManager => 0
  | discovery => dCost n.role n.surrendered n.surrenderRetries
  | nmElection => eCost n.role n.surrendered n.surrenderRetries
  | faultRecovery => fCost n.role n.electionPending n.surrendered n.surrenderRetries
  | joining => 1 + fCost n.role n.electionPending n.surrendered n.surrenderRetries
  | normalOperation => kCost n.missedBeacons + (1 + eCost n.role n.surrendered n.surrenderRetries)
  | initializing =>
    if n.role = .networkManager then 1 else 1 + dCost n.role n.surrendered n.surrenderRetries

theorem dCost_le (role : Role) (surr : Bool) (r : UInt8) : dCost role surr r ≤ 8 := by
  unfold dCost; repeat' split
  all_goals omega

theorem mu_le (n : Node) : mu n ≤ 16 := by
  have hd := dCost_le n.role n.surrendered n.surrenderRetries
  have hd' := dCost_le n.role true n.surrenderRetries
  unfold mu eCost fCost kCost eCost
  repeat' split
  all_goals omega

/-! ### One timer event -/

private theorem u8_succ_lt (r : UInt8) (h : r.toNat < 5) : (r + 1).toNat = r.toNat + 1 := by
  rw [UInt8.toNat_add]; have : (1 : UInt8).toNat = 1 := rfl; omega

private theorem u8_ge5 (m : UInt8) : (m + 1 ≥ 5) ↔ (m.toNat ≠ 255 ∧ 4 ≤ m.toNat) := by
  rw [ge_iff_le, UInt8.le_iff_toNat_le, UInt8.toNat_add]
  have h1 : (1 : UInt8).toNat = 1 := rfl
  have h5 : (5 : UInt8).toNat = 5 := rfl
  have := m.toNat_lt
  rw [h1, h5]; omega

private theorem u8_lt5 (r : UInt8) : (r < 5) ↔ r.toNat < 5 := by
  rw [UInt8.lt_iff_toNat_lt]; rfl

theorem kCost_pos (m : UInt8) : 1 ≤ kCost m := by
  unfold kCost; repeat' split
  all_goals omega

/-- One more superframe without beacon, still below the threshold. -/
theorem kCost_succ (m : UInt8) (h : ¬ (m + 1 ≥ 5)) : kCost (m + 1) < kCost m := by
  have hn : ¬ (m.toNat ≠ 255 ∧ 4 ≤ m.toNat) := fun h' => h ((u8_ge5 m).mpr h')
  have hm := m.toNat_lt
  have h1 : (1 : UInt8).toNat = 1 := rfl
  have e : (m + 1).toNat = (m.toNat + 1) % 256 := by rw [UInt8.toNat_add, h1]
  unfold kCost
  rw [e]
  repeat' split
  all_goals omega

theorem dCost_succ (role : Role) (r : UInt8) (h : r < 5) :
    dCost role true (r + 1) < dCost role true r := by
  have h5 := (u8_lt5 r).mp h
  have e := u8_succ_lt r h5
  unfold dCost
  rw [e]
  simp only [ite_true]
  repeat' split
  all_goals omega

private theorem ifp {c : Prop} [Decidable c] {α : Type} (h : c) (a b : α) :
    (if c then a else b) = a := by simp [h]

private theorem ifn {c : Prop} [Decidable c] {α : Type} (h : ¬ c) (a b : α) :
    (if c then a else b) = b := by simp [h]

/-! What `tick` is in each state. -/

theorem tick_initializing (cfg : Cfg) (rnd : UInt16) (n : Node) (hs : n.state = initializing) :
    tick cfg rnd n = startDiscovery cfg rnd n := by simp [tick, armedTimer, hs, step]

theorem tick_discovery (cfg : Cfg) (rnd : UInt16) (n : Node) (hs : n.state = discovery) :
    tick cfg rnd n = discoveryTimeout cfg rnd n := by simp [tick, armedTimer, hs, step]

theorem tick_joining (cfg : Cfg) (rnd : UInt16) (n : Node) (hs : n.state = joining) :
    tick cfg rnd n = joinTimeout n := by simp [tick, armedTimer, hs, step]

theorem tick_normal (cfg : Cfg) (rnd : UInt16) (n : Node) (hs : n.state = normalOperation) :
    tick cfg rnd n = superframeNoBeacon cfg n := by simp [tick, armedTimer, hs, step]

theorem tick_election (cfg : Cfg) (rnd : UInt16) (n : Node) (hs : n.state = nmElection) :
    tick cfg rnd n = electionWindowClosed cfg rnd n := by simp [tick, armedTimer, hs, step]

theorem tick_fault_pending (cfg : Cfg) (rnd : UInt16) (n : Node) (hs : n.state = faultRecovery)
    (hp : n.electionPending = true) :
    tick cfg rnd n = { n with electionPending := false, state := nmElection } := by
  simp [tick, armedTimer, hs, hp, step, electionBackoffExpired]

theorem tick_fault_idle (cfg : Cfg) (rnd : UInt16) (n : Node) (hs : n.state = faultRecovery)
    (hp : n.electionPending = false) : tick cfg rnd n = startDiscovery cfg rnd n := by
  simp [tick, armedTimer, hs, hp, step, taskTick]

/-- A manager that hears nothing stays a manager: the working state is
    stable under local timers. -/
theorem tick_manager (cfg : Cfg) (rnd : UInt16) (n : Node) (h : n.state = networkManager) :
    tick cfg rnd n = n := by
  simp only [tick, armedTimer, h, step]
  split <;> rfl

private theorem createNetwork_role (cfg : Cfg) (rnd : UInt16) (n : Node) :
    (createNetwork cfg rnd n).role = n.role := rfl

private theorem startDiscovery_role (cfg : Cfg) (rnd : UInt16) (n : Node) :
    (startDiscovery cfg rnd n).role = n.role := by
  unfold startDiscovery; dsimp only; split <;> rfl

private theorem startElectionBackoff_role (cfg : Cfg) (n : Node) :
    (startElectionBackoff cfg n).role = n.role := by
  unfold startElectionBackoff; split <;> rfl

theorem tick_role (cfg : Cfg) (rnd : UInt16) (n : Node) : (tick cfg rnd n).role = n.role := by
  cases hs : n.state
  · rw [tick_initializing cfg rnd n hs, startDiscovery_role]
  · rw [tick_discovery cfg rnd n hs]
    unfold discoveryTimeout
    dsimp only
    repeat' split
    all_goals first | rfl | (rw [startElectionBackoff_role])
  · rw [tick_joining cfg rnd n hs]; unfold joinTimeout; split <;> rfl
  · rw [tick_normal cfg rnd n hs]
    unfold superframeNoBeacon
    dsimp only
    repeat' split
    all_goals first | rfl | (rw [startElectionBackoff_role])
  · rw [tick_manager cfg rnd n hs]
  · by_cases hp : n.electionPending = true
    · rw [tick_fault_pending cfg rnd n hs hp]
    · rw [tick_fault_idle cfg rnd n hs (by simpa using hp), startDiscovery_role]
  · rw [tick_election cfg rnd n hs]; unfold electionWindowClosed; repeat' split
    all_goals rfl

private theorem dec_initializing (cfg : Cfg) (rnd : UInt16) (n : Node)
    (hs : n.state = initializing) : mu (startDiscovery cfg rnd n) < mu n := by
  have hmu : mu n = if n.role = .networkManager then 1
      else 1 + dCost n.role n.surrendered n.surrenderRetries := by simp only [mu, hs]
  rw [hmu]
  unfold startDiscovery
  by_cases hnm : n.role = .networkManager
  · simp [hnm, createNetwork, mu]
  · simp [hnm, mu]

private theorem dec_discovery (cfg : Cfg) (rnd : UInt16) (n : Node) (hr : n.role ≠ .nodeOnly)
    (hs : n.state = discovery) : mu (discoveryTimeout cfg rnd n) < mu n := by
  have hmu : mu n = dCost n.role n.surrendered n.surrenderRetries := by simp only [mu, hs]
  rw [hmu]
  unfold discoveryTimeout
  rw [ifn (by simp [hs]), ifn hr]
  by_cases hsu : n.surrendered = true
  · rw [ifp hsu, hsu]
    by_cases hlt : n.surrenderRetries < 5
    · rw [ifp hlt]
      have := dCost_succ n.role n.surrenderRetries hlt
      simpa [mu, hs, hsu] using this
    · rw [ifn hlt]
      have h5 : ¬ n.surrenderRetries.toNat < 5 := fun h => hlt ((u8_lt5 _).mpr h)
      by_cases hnm : n.role = .networkManager
      · simp [hnm, startElectionBackoff, mu, fCost, eCost, dCost, h5]
      · simp [hnm, createNetwork, mu, dCost, h5]
  · rw [ifn hsu]
    have hf : n.surrendered = false := by simpa using hsu
    simp [createNetwork, mu, dCost, hf]

private theorem dec_joining (n : Node) (hs : n.state = joining) : mu (joinTimeout n) < mu n := by
  have hmu : mu n = 1 + fCost n.role n.electionPending n.surrendered n.surrenderRetries := by
    simp only [mu, hs]
  rw [hmu]
  unfold joinTimeout
  rw [ifp hs]
  simp [mu]

private theorem dec_normal (cfg : Cfg) (n : Node) (hr : n.role ≠ .nodeOnly)
    (hs : n.state = normalOperation) : mu (superframeNoBeacon cfg n) < mu n := by
  have hmu : mu n = kCost n.missedBeacons + (1 + eCost n.role n.surrendered n.surrenderRetries) := by
    simp only [mu, hs]
  rw [hmu]
  have hp := kCost_pos n.missedBeacons
  unfold superframeNoBeacon
  rw [ifn (by simp [hs])]
  by_cases hge : n.missedBeacons + 1 ≥ 5
  · simp only [hge, ite_true]
    unfold startElectionBackoff
    rw [ifn hr]
    simp only [mu, fCost, ite_true]
    omega
  · simp only [hge, ite_false]
    have := kCost_succ n.missedBeacons hge
    simp only [mu, hs]
    omega

private theorem dec_fault (cfg : Cfg) (rnd : UInt16) (n : Node) (hs : n.state = faultRecovery) :
    mu (tick cfg rnd n) < mu n := by
  have hmu : mu n = fCost n.role n.electionPending n.surrendered n.surrenderRetries := by
    simp only [mu, hs]
  rw [hmu]
  by_cases hp : n.electionPending = true
  · rw [tick_fault_pending cfg rnd n hs hp]
    simp [hp, mu, fCost]
  · have hf : n.electionPending = false := by simpa using hp
    rw [tick_fault_idle cfg rnd n hs hf]
    unfold startDiscovery
    by_cases hnm : n.role = .networkManager
    · simp [hf, hnm, createNetwork, mu, fCost]
    · simp [hf, hnm, mu, fCost]

private theorem dec_election (cfg : Cfg) (rnd : UInt16) (n : Node) (hr : n.role ≠ .nodeOnly)
    (hs : n.state = nmElection) : mu (electionWindowClosed cfg rnd n) < mu n := by
  have hmu : mu n = eCost n.role n.surrendered n.surrenderRetries := by simp only [mu, hs]
  rw [hmu]
  unfold electionWindowClosed
  rw [ifn (by simp [hs])]
  by_cases hsu : n.surrendered = true
  · simp [hsu, mu, eCost]
  · have hf : n.surrendered = false := by simpa using hsu
    simp [hf, hr, createNetwork, mu, eCost]

/-- Every timer event brings an electable node strictly closer to managing a
    network. No state other than NETWORK_MANAGER is kept for ever, and no
    cycle of states exists under local timers. -/
theorem tick_decreases (cfg : Cfg) (rnd : UInt16) (n : Node) (hr : n.role ≠ .nodeOnly)
    (hs : n.state ≠ networkManager) : mu (tick cfg rnd n) < mu n := by
  cases hst : n.state with
  | networkManager => exact absurd hst hs
  | initializing => rw [tick_initializing cfg rnd n hst]; exact dec_initializing cfg rnd n hst
  | discovery => rw [tick_discovery cfg rnd n hst]; exact dec_discovery cfg rnd n hr hst
  | joining => rw [tick_joining cfg rnd n hst]; exact dec_joining n hst
  | normalOperation => rw [tick_normal cfg rnd n hst]; exact dec_normal cfg n hr hst
  | faultRecovery => exact dec_fault cfg rnd n hst
  | nmElection => rw [tick_election cfg rnd n hst]; exact dec_election cfg rnd n hr hst

/-! ### Runs -/

theorem ticks_role (cfg : Cfg) (rnd : UInt16) (k : Nat) (n : Node) :
    (ticks cfg rnd k n).role = n.role := by
  induction k generalizing n with
  | zero => rfl
  | succ k ih => simp only [ticks]; rw [ih, tick_role]

theorem mu_zero_iff (n : Node) (hr : n.role ≠ .nodeOnly) : mu n = 0 ↔ n.state = networkManager := by
  constructor
  · intro h
    by_cases hs : n.state = networkManager
    · exact hs
    · have := tick_decreases Cfg.firmware 0 n hr hs; omega
  · intro h; simp [mu, h]

theorem ticks_mu (cfg : Cfg) (rnd : UInt16) (k : Nat) (n : Node) (hr : n.role ≠ .nodeOnly) :
    mu (ticks cfg rnd k n) ≤ mu n - k := by
  induction k generalizing n with
  | zero => simp [ticks]
  | succ k ih =>
    simp only [ticks]
    have hr' : (tick cfg rnd n).role ≠ .nodeOnly := by rw [tick_role]; exact hr
    have h1 := ih (tick cfg rnd n) hr'
    by_cases hs : n.state = networkManager
    · rw [tick_manager cfg rnd n hs] at h1 ⊢
      have := (mu_zero_iff n hr).mpr hs
      omega
    · have := tick_decreases cfg rnd n hr hs
      omega

/-- Main liveness theorem for one node. An electable node (role AUTO or
    NETWORK_MANAGER) that receives no frame at all manages a network after at
    most 16 timer events, from every value of every field, in the audited
    firmware and in every fixed variant. In particular a node that loses its
    manager and every neighbour ends as a working one-node network. -/
theorem isolated_node_manages_network (cfg : Cfg) (rnd : UInt16) (n : Node)
    (hr : n.role ≠ .nodeOnly) : (ticks cfg rnd 16 n).state = networkManager := by
  have hr' : (ticks cfg rnd 16 n).role ≠ .nodeOnly := by rw [ticks_role]; exact hr
  apply (mu_zero_iff _ hr').mp
  have := ticks_mu cfg rnd 16 n hr
  have := mu_le n
  omega

/-- The same with the exact count: after `mu n` timer events. -/
theorem isolated_node_manages_network_after (cfg : Cfg) (rnd : UInt16) (n : Node)
    (hr : n.role ≠ .nodeOnly) (k : Nat) (hk : mu n ≤ k) :
    (ticks cfg rnd k n).state = networkManager := by
  have hr' : (ticks cfg rnd k n).role ≠ .nodeOnly := by rw [ticks_role]; exact hr
  apply (mu_zero_iff _ hr').mp
  have := ticks_mu cfg rnd k n hr
  omega

/-- The bound 16 is reached: a NETWORK_MANAGER role member that surrendered
    earlier, with the beacon counter at 255, needs exactly 16 events. -/
theorem bound_16_is_tight :
    let n : Node := { addr := 2, role := .networkManager, state := normalOperation,
                      missedBeacons := 255, surrendered := true }
    (ticks Cfg.firmware 0 15 n).state ≠ networkManager ∧
    (ticks Cfg.firmware 0 16 n).state = networkManager := by
  decide

/-! ### NODE_ONLY -/

/-- A NODE_ONLY node in DISCOVERY has no local exit. It waits for a sync
    beacon for ever (network_service.cpp:2889-2892). This is the documented
    design (PROTOCOL_SPEC.md 6.1.2), and it is the one state of the machine
    whose exit depends on a received frame. -/
theorem risk_node_only_waits_forever (cfg : Cfg) (rnd : UInt16) (n : Node)
    (hr : n.role = .nodeOnly) (hs : n.state = discovery) (k : Nat) :
    ticks cfg rnd k n = n := by
  induction k with
  | zero => rfl
  | succ k ih =>
    simp only [ticks]
    have : tick cfg rnd n = n := by
      rw [tick_discovery cfg rnd n hs]; simp [discoveryTimeout, hs, hr]
    rw [this, ih]

/-- Timer events before a NODE_ONLY node without a network is back in
    DISCOVERY. -/
def nu (n : Node) : Nat :=
  match n.state with
  | faultRecovery => 1
  | joining => 2
  | normalOperation => kCost n.missedBeacons + 1
  | _ => 0

/-- The states a NODE_ONLY member moves through after it loses its network.
    A NODE_ONLY node holds no pending election outside NORMAL_OPERATION
    (`StartElectionBackoff` clears it, network_service.cpp:4007-4011). The
    role-change path that breaks this is finding 3.4 of the state machine
    report. -/
def NodeOnlyLost (n : Node) : Prop :=
  n.role = .nodeOnly ∧
  (n.state = discovery ∨ n.state = normalOperation ∨
    ((n.state = joining ∨ n.state = faultRecovery) ∧ n.electionPending = false))

theorem nodeOnly_tick (cfg : Cfg) (rnd : UInt16) (n : Node) (h : NodeOnlyLost n) :
    NodeOnlyLost (tick cfg rnd n) ∧ (nu n ≠ 0 → nu (tick cfg rnd n) < nu n) := by
  obtain ⟨hr, hs | hs | ⟨hs | hs, hp⟩⟩ := h
  · have h1 := risk_node_only_waits_forever cfg rnd n hr hs 1
    simp only [ticks] at h1
    rw [h1]
    exact ⟨⟨hr, Or.inl hs⟩, by simp [nu, hs]⟩
  · rw [tick_normal cfg rnd n hs]
    unfold superframeNoBeacon
    rw [ifn (by simp [hs])]
    by_cases hge : n.missedBeacons + 1 ≥ 5
    · simp only [hge, ite_true]
      unfold startElectionBackoff
      rw [ifp hr]
      have := kCost_pos n.missedBeacons
      exact ⟨⟨hr, Or.inr (Or.inr ⟨Or.inr rfl, rfl⟩)⟩, by intro _; simp only [nu, hs]; omega⟩
    · simp only [hge, ite_false]
      have := kCost_succ n.missedBeacons hge
      exact ⟨⟨hr, Or.inr (Or.inl hs)⟩, by intro _; simp only [nu, hs]; omega⟩
  · rw [tick_joining cfg rnd n hs]
    unfold joinTimeout
    rw [ifp hs]
    exact ⟨⟨hr, Or.inr (Or.inr ⟨Or.inr rfl, hp⟩)⟩, by intro _; simp [nu, hs]⟩
  · rw [tick_fault_idle cfg rnd n hs hp]
    unfold startDiscovery
    simp only [hr, reduceCtorEq, ite_false]
    exact ⟨⟨rfl, Or.inl rfl⟩, by intro _; simp [nu, hs]⟩

theorem nu_le (n : Node) : nu n ≤ 7 := by
  unfold nu kCost; repeat' split
  all_goals omega

theorem nodeOnly_ticks (cfg : Cfg) (rnd : UInt16) (k : Nat) (n : Node) (h : NodeOnlyLost n) :
    NodeOnlyLost (ticks cfg rnd k n) ∧ nu (ticks cfg rnd k n) ≤ nu n - k := by
  induction k generalizing n with
  | zero => exact ⟨h, by simp [ticks]⟩
  | succ k ih =>
    simp only [ticks]
    have h1 := nodeOnly_tick cfg rnd n h
    have h2 := ih (tick cfg rnd n) h1.1
    refine ⟨h2.1, ?_⟩
    by_cases hz : nu n = 0
    · have hs : n.state = discovery := by
        obtain ⟨_, hs | hs | ⟨hs | hs, _⟩⟩ := h
        · exact hs
        · have := kCost_pos n.missedBeacons; simp [nu, hs] at hz
        · simp [nu, hs] at hz
        · simp [nu, hs] at hz
      have := risk_node_only_waits_forever cfg rnd n h.1 hs 1
      simp only [ticks] at this
      rw [this] at h2 ⊢
      omega
    · have := h1.2 hz; omega

/-- A NODE_ONLY member that loses its network is back in DISCOVERY, listening
    for a beacon, after at most 7 timer events. It does not stay in JOINING,
    FAULT_RECOVERY or NORMAL_OPERATION without a network. Holds for the
    audited firmware and every fixed variant. -/
theorem node_only_returns_to_discovery (cfg : Cfg) (rnd : UInt16) (n : Node)
    (h : NodeOnlyLost n) : (ticks cfg rnd 7 n).state = discovery := by
  have h1 := nodeOnly_ticks cfg rnd 7 n h
  have h7 := nu_le n
  have hz : nu (ticks cfg rnd 7 n) = 0 := by omega
  obtain ⟨_, hs | hs | ⟨hs | hs, _⟩⟩ := h1.1
  · exact hs
  · have := kCost_pos (ticks cfg rnd 7 n).missedBeacons; simp [nu, hs] at hz
  · simp [nu, hs] at hz
  · simp [nu, hs] at hz

end LoRaMesher.Liveness
