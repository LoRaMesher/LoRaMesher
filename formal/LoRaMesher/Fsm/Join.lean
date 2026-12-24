/-
  LoRaMesher.Fsm.Join
  Admission of a JOIN_REQUEST by the network manager: capacity and slot
  budget. Mirrors `NetworkService::ProcessJoinRequest`, `ShouldAcceptJoin`,
  `GetAllocatedDataSlots` and `ApplyPendingJoin`
  (src/protocols/lora_mesh/services/network_service.cpp, commit 6f8ef0a) with
  the widths of the C++ arithmetic.
-/
import LoRaMesher.Basic

namespace LoRaMesher.Fsm.Join

/-- A routing table entry as far as admission reads it
    (`NetworkNodeRoute`: destination, `allocated_data_slots`, `is_active`). -/
structure Entry where
  addr : Addr
  slots : UInt8
  active : Bool
  deriving DecidableEq, Repr

/-- `NetworkConfig` fields read by admission. Defaults of
    i_network_service.hpp:57-61. -/
structure JoinCfg where
  maxNetworkNodes : UInt8 := 50
  maxHops : UInt8 := 5
  maxDataSlots : UInt8 := 100
  deriving DecidableEq, Repr

/-- The manager's admission state. `pending` is `pending_joins_`: source and
    the slot count stored in the buffered request, which is the requested
    count (`SetRequestedSlots(requested_slots)`, network_service.cpp:1948). -/
structure Manager where
  addr : Addr
  table : List Entry
  pending : List (Addr × UInt8) := []
  /-- `local_allocated_data_slots_`. -/
  localSlots : UInt8
  deriving DecidableEq, Repr

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::GetAllocatedDataSlots
/-- network_service.cpp:3057-3078, `GetAllocatedDataSlots`: sum in
    `uint16_t`, clamp to `max_data_slots`, cast to `uint8_t`. -/
def allocatedDataSlots (cfg : JoinCfg) (m : Manager) : UInt8 :=
  let total : UInt16 :=
    m.table.foldl (fun acc e => if e.active then acc + e.slots.toUInt16 else acc) 0
  let selfActive := m.table.any (fun e => e.active && e.addr == m.addr)
  let total := if selfActive then total else total + m.localSlots.toUInt16
  (if total ≤ cfg.maxDataSlots.toUInt16 then total else cfg.maxDataSlots.toUInt16).toUInt8

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ShouldAcceptJoin
/-- network_service.cpp:3038-3041: `total_committed`, `int` arithmetic
    clamped to `max_data_slots`. -/
def committed (cfg : JoinCfg) (allocated pendingSlots : UInt8) : UInt8 :=
  if allocated.toNat + pendingSlots.toNat > cfg.maxDataSlots.toNat then cfg.maxDataSlots
  else allocated + pendingSlots

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ShouldAcceptJoin
/-- network_service.cpp:3049: `std::min(requested_slots, available_slots)`. -/
def grant (requested available : UInt8) : UInt8 :=
  if requested ≤ available then requested else available

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ShouldAcceptJoin
/-- network_service.cpp:3019-3055, `ShouldAcceptJoin`. The node count is
    `size_t` arithmetic. -/
def shouldAcceptJoin (cfg : JoinCfg) (m : Manager) (requested hops : UInt8)
    (pendingNodes : Nat) (pendingSlots : UInt8) : Bool × UInt8 :=
  if m.table.length + pendingNodes ≥ cfg.maxNetworkNodes.toNat then (false, 0)
  else if hops > cfg.maxHops then (false, 0)
  else if cfg.maxDataSlots - committed cfg (allocatedDataSlots cfg m) pendingSlots = 0 then
    (false, 0)
  else
    (true, grant requested
      (cfg.maxDataSlots - committed cfg (allocatedDataSlots cfg m) pendingSlots))

/-- What the manager answers. -/
inductive Verdict where
  /-- Same source already pending: no response is sent
      (network_service.cpp:1908-1917). -/
  | ignoredDuplicate
  | retryLater
  | rejected
  | accepted (slots : UInt8)
  deriving DecidableEq, Repr

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::UpdateNetworkNode (partial)
/-- `UpdateRoute` then `UpdateNetworkNode` (network_service.cpp:2043-2063):
    a new joiner becomes an active entry at once, before the superframe
    boundary. An existing entry gets the new slot count unless it is 0
    (`UpdateNodeInfo`, network_node_route.cpp:268-271). -/
def upsert (table : List Entry) (src : Addr) (slots : UInt8) : List Entry :=
  if table.any (·.addr == src) then
    table.map (fun e => if e.addr == src && slots != 0 then { e with slots := slots } else e)
  else table ++ [⟨src, slots, true⟩]

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ProcessJoinRequest
/-- network_service.cpp:1901-1960 and 2025-2070, the manager branch of
    `ProcessJoinRequest`. `kMaxPendingJoins` is 3. `pending_slot_count` is a
    `uint8_t` accumulated with `+=`. `hopCount + 1` is a `uint8_t`. -/
def processJoinRequest (cfg : JoinCfg) (m : Manager) (src : Addr) (requested hopCount : UInt8) :
    Manager × Verdict :=
  if m.pending.any (·.1 == src) then (m, .ignoredDuplicate)
  else if m.pending.length ≥ 3 then (m, .retryLater)
  else
    let pendingSlots : UInt8 := m.pending.foldl (fun acc p => acc + p.2) 0
    match shouldAcceptJoin cfg m requested (hopCount + 1) m.pending.length pendingSlots with
    | (false, _) => (m, .rejected)
    | (true, alloc) =>
      ({ m with pending := m.pending ++ [(src, requested)], table := upsert m.table src alloc },
        .accepted alloc)

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::HandleSuperframeStart
-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ApplyPendingJoin
/-- network_service.cpp:3586-3644, `ApplyPendingJoin` at the superframe
    boundary, as far as admission sees it: the pending list is cleared. -/
def superframeStart (m : Manager) : Manager := { m with pending := [] }

/-- Proposed fix: admission of `src` is computed on the table without the
    entry of `src` itself, and without adding the pending joins a second time
    (they are in the table already). -/
def processJoinRequestFixed (cfg : JoinCfg) (m : Manager) (src : Addr)
    (requested hopCount : UInt8) : Manager × Verdict :=
  if m.pending.any (·.1 == src) then (m, .ignoredDuplicate)
  else if m.pending.length ≥ 3 then (m, .retryLater)
  else
    let others : Manager := { m with table := m.table.filter (fun e => !(e.addr == src)) }
    match shouldAcceptJoin cfg others requested (hopCount + 1) 0 0 with
    | (false, _) => (m, .rejected)
    | (true, alloc) =>
      ({ m with pending := m.pending ++ [(src, requested)], table := upsert m.table src alloc },
        .accepted alloc)

/-! ### Properties that hold -/

/-- The duplicate check: a second request from a source that is still
    pending changes nothing and allocates nothing. -/
theorem duplicate_while_pending_ignored (cfg : JoinCfg) (m : Manager) (src : Addr)
    (r h : UInt8) (hp : m.pending.any (·.1 == src) = true) :
    processJoinRequest cfg m src r h = (m, .ignoredDuplicate) := by
  simp [processJoinRequest, hp]

/-- A retry never adds a second table entry for the same address. -/
theorem upsert_no_second_entry (table : List Entry) (src : Addr) (slots : UInt8)
    (h : table.any (·.addr == src) = true) :
    (upsert table src slots).length = table.length := by
  simp [upsert, h]

theorem committed_le (cfg : JoinCfg) (al ps : UInt8) :
    (committed cfg al ps).toNat ≤ cfg.maxDataSlots.toNat := by
  unfold committed
  split
  · omega
  · rw [UInt8.toNat_add]; have := cfg.maxDataSlots.toNat_lt; omega

theorem grant_le (r av : UInt8) : (grant r av).toNat ≤ r.toNat ∧ (grant r av).toNat ≤ av.toNat := by
  unfold grant
  split <;> rename_i h <;> rw [UInt8.le_iff_toNat_le] at h <;> omega

/-- An accepted request never grants more than was requested, and never
    more than the slot budget left (no wraparound in the subtraction). -/
theorem accepted_within_budget (cfg : JoinCfg) (m : Manager) (requested hops : UInt8)
    (pn : Nat) (ps : UInt8) (a : UInt8)
    (h : shouldAcceptJoin cfg m requested hops pn ps = (true, a)) :
    a.toNat ≤ requested.toNat ∧
      a.toNat + (committed cfg (allocatedDataSlots cfg m) ps).toNat ≤ cfg.maxDataSlots.toNat := by
  unfold shouldAcceptJoin at h
  split at h
  · simp at h
  split at h
  · simp at h
  split at h
  · simp at h
  have ha := (Prod.mk.inj h).2
  subst ha
  have hc := committed_le cfg (allocatedDataSlots cfg m) ps
  have hg := grant_le requested
    (cfg.maxDataSlots - committed cfg (allocatedDataSlots cfg m) ps)
  rw [UInt8.toNat_sub] at hg
  have := cfg.maxDataSlots.toNat_lt
  omega

/-! ### Defect: a joiner is counted twice -/

/-- A manager at 0x0001 with `k` members of 2 data slots each and 2 slots of
    its own (the defaults: `default_data_slots = 2`). -/
def managerWith (k : Nat) : Manager :=
  { addr := 0x0001
    table := (List.range k).map (fun i => ⟨(0x0100 + i).toUInt16, 2, true⟩)
    localSlots := 2 }

/-- Default configuration, 48 members: 98 of the 100 data slots are in use.
    Joiner 0x0A00 asks for 2 slots and is accepted with 2. The JOIN_RESPONSE
    is lost. The joiner retries in a later superframe. The manager now counts
    the joiner's own 2 slots as taken, finds 0 available and answers REJECTED:
    the node that holds the last slots is refused them. -/
theorem defect_join_retry_rejected_slots :
    let m0 := managerWith 48
    let r1 := processJoinRequest {} m0 0x0A00 2 0
    let m1 := superframeStart r1.1
    let r2 := processJoinRequest {} m1 0x0A00 2 0
    allocatedDataSlots {} m0 = 98 ∧ r1.2 = .accepted 2 ∧ r2.2 = .rejected ∧
      r2.1.table.any (fun e => e.addr == 0x0A00 && e.slots == 2 && e.active) = true := by
  decide +kernel

/-- The same with the node count. Capacity 4, three members: the fourth node
    is accepted, its response is lost, its retry is refused because the table
    already holds four entries, one of them its own. -/
theorem defect_join_retry_rejected_capacity :
    let cfg : JoinCfg := { maxNetworkNodes := 4 }
    let m0 := managerWith 3
    let r1 := processJoinRequest cfg m0 0x0A00 2 0
    let r2 := processJoinRequest cfg (superframeStart r1.1) 0x0A00 2 0
    r1.2 = .accepted 2 ∧ r2.2 = .rejected := by
  decide +kernel

/-- With 3 slots left the retry is not refused but shrunk: accepted with 2,
    then accepted with 1, and the table entry is rewritten to 1. -/
theorem defect_join_retry_shrinks_allocation :
    let cfg : JoinCfg := { maxDataSlots := 101 }
    let m0 := managerWith 48
    let r1 := processJoinRequest cfg m0 0x0A00 2 0
    let r2 := processJoinRequest cfg (superframeStart r1.1) 0x0A00 2 0
    r1.2 = .accepted 2 ∧ r2.2 = .accepted 1 := by
  decide +kernel

/-- Two joiners in one superframe. The first is accepted and is in the table
    at once, and it is also in `pending_joins_`, so the second request sees
    its 2 slots twice: 96 + 2 in the table plus 2 pending is 100, nothing is
    left, REJECTED, with 2 slots free. -/
theorem defect_pending_join_counted_twice :
    let m0 := managerWith 47
    let r1 := processJoinRequest {} m0 0x0A00 2 0
    let r2 := processJoinRequest {} r1.1 0x0B00 2 0
    allocatedDataSlots {} m0 = 96 ∧ r1.2 = .accepted 2 ∧
      allocatedDataSlots {} r1.1 = 98 ∧ r2.2 = .rejected := by
  decide +kernel

/-- `pending_slot_count` is a `uint8_t`: two pending requests of 128 slots
    each sum to 0. Needs requests far above any sensible configuration, so
    this is reachable only with a malformed or hostile JOIN_REQUEST. -/
theorem fragile_pending_slot_count_wraps :
    ([((0x0A00 : Addr), (128 : UInt8)), (0x0B00, 128)].foldl (fun acc p => acc + p.2) 0 : UInt8)
      = 0 := by
  decide

/-! ### The fixed variant -/

private theorem filter_other (table : List Entry) (src : Addr)
    (h : ∀ e ∈ table, e.addr ≠ src) :
    table.filter (fun e => !(e.addr == src)) = table := by
  rw [List.filter_eq_self]
  intro e he
  simp [h e he]

/-- With the fix a retry gets the verdict of the first attempt. Stated for a
    first request from a node the manager does not know yet, with no other
    join pending: the request is accepted with `a` slots, the superframe
    boundary passes, the same request arrives again and is accepted with the
    same `a`, and the table is unchanged when `a` is not 0. -/
theorem fixed_join_retry_same_verdict (cfg : JoinCfg) (m : Manager) (src : Addr)
    (requested hop a : UInt8)
    (hnew : ∀ e ∈ m.table, e.addr ≠ src) (hp : m.pending = [])
    (h1 : (processJoinRequestFixed cfg m src requested hop).2 = .accepted a) :
    (processJoinRequestFixed cfg
        (superframeStart (processJoinRequestFixed cfg m src requested hop).1)
        src requested hop).2 = .accepted a := by
  rcases m with ⟨maddr, table, pending, ls⟩
  simp only at hnew hp
  subst hp
  have hf := filter_other table src hnew
  have hany : table.any (·.addr == src) = false := by
    rw [List.any_eq_false]; intro e he; simp [hnew e he]
  cases hs : shouldAcceptJoin cfg ⟨maddr, table, [], ls⟩ requested (hop + 1) 0 0 with
  | mk ok alloc =>
    cases ok
    · simp [processJoinRequestFixed, hf, hs] at h1
    · simp [processJoinRequestFixed, hf, hs] at h1
      subst h1
      simp [processJoinRequestFixed, hf, hs, superframeStart, upsert, hany]

/-- The fixed variant on the four triggers above. -/
theorem fixed_join_triggers :
    (let r1 := processJoinRequestFixed {} (managerWith 48) 0x0A00 2 0
     (processJoinRequestFixed {} (superframeStart r1.1) 0x0A00 2 0).2 = .accepted 2) ∧
    (let cfg : JoinCfg := { maxNetworkNodes := 4 }
     let r1 := processJoinRequestFixed cfg (managerWith 3) 0x0A00 2 0
     (processJoinRequestFixed cfg (superframeStart r1.1) 0x0A00 2 0).2 = .accepted 2) ∧
    (let cfg : JoinCfg := { maxDataSlots := 101 }
     let r1 := processJoinRequestFixed cfg (managerWith 48) 0x0A00 2 0
     (processJoinRequestFixed cfg (superframeStart r1.1) 0x0A00 2 0).2 = .accepted 2) ∧
    (let r1 := processJoinRequestFixed {} (managerWith 47) 0x0A00 2 0
     (processJoinRequestFixed {} r1.1 0x0B00 2 0).2 = .accepted 2) := by
  decide +kernel

/-! ### Improvement idea: rejoin rounds after an election -/

/-- At most `kMaxPendingJoins = 3` requests are accepted between two
    superframe boundaries: a request that finds three pending gets
    RETRY_LATER. So `n` orphans that rejoin after an election need at least
    `n / 3` superframes (rounded up), whatever the slot budget is. -/
theorem gain_rejoin_rounds (cfg : JoinCfg) (m : Manager) (src : Addr) (r h a : UInt8)
    (hacc : (processJoinRequest cfg m src r h).2 = .accepted a) :
    m.pending.length < 3 ∧ (processJoinRequest cfg m src r h).1.pending.length ≤ 3 := by
  unfold processJoinRequest at hacc ⊢
  split at hacc
  · simp at hacc
  split at hacc
  · simp at hacc
  rename_i h1 h2
  simp only [h1, h2, Bool.false_eq_true, ↓reduceIte]
  split <;> simp_all <;> omega

end LoRaMesher.Fsm.Join
