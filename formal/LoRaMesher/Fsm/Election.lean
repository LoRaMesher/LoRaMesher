/-
  LoRaMesher.Fsm.Election
  Network manager election priority and the comparison that decides who
  yields. Mirrors `NetworkService::ComputeElectionPriority` and the two
  comparisons of `NetworkService::ProcessNMClaim`
  (src/protocols/lora_mesh/services/network_service.cpp, commit 6f8ef0a).
-/
import LoRaMesher.Basic

namespace LoRaMesher.Fsm

/-- `NodeRole` (AUTO, NETWORK_MANAGER, NODE_ONLY). -/
inductive Role where
  | auto
  | networkManager
  | nodeOnly
  deriving DecidableEq, Repr

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ComputeElectionPriority
/-- network_service.cpp:3986-4001, `ComputeElectionPriority`.
    Lower value wins. `role_base + addr_component` is computed in `int`, cast
    to `uint16_t`, clamped to 0xFE and cast to `uint8_t`. -/
def computeElectionPriority (role : Role) (addr : Addr) : UInt8 :=
  match role with
  | .nodeOnly => 0xFF
  | .networkManager =>
    let sum : UInt16 := (0 : UInt16) + ((addr &&& 0xFF) >>> 1).toUInt8.toUInt16
    (if sum ≤ 0xFE then sum else 0xFE).toUInt8
  | .auto =>
    let sum : UInt16 := (64 : UInt16) + ((addr &&& 0xFF) >>> 1).toUInt8.toUInt16
    (if sum ≤ 0xFE then sum else 0xFE).toUInt8

/-- Proposed fix: the NETWORK_MANAGER role keeps six bits of the address
    (`(addr & 0xFF) >> 2`, range 0 to 63) so its range no longer overlaps the
    AUTO range 64 to 191, as PROTOCOL_SPEC.md 5.9 states. -/
def computeElectionPriorityFixed (role : Role) (addr : Addr) : UInt8 :=
  match role with
  | .nodeOnly => 0xFF
  | .networkManager => ((addr &&& 0xFF) >>> 2).toUInt8
  | .auto => (64 : UInt8) + ((addr &&& 0xFF) >>> 1).toUInt8

/-! ### Value of the priority as a natural number -/

private theorem low7 (a : Addr) :
    (((a &&& 0xFF) >>> 1).toUInt8).toNat = (a.toNat % 256) / 2 := by
  have h : (a.toNat &&& 255) = a.toNat % 256 := Nat.and_two_pow_sub_one_eq_mod a.toNat 8
  simp [Nat.shiftRight_eq_div_pow, h]
  omega

private theorem low6 (a : Addr) :
    (((a &&& 0xFF) >>> 2).toUInt8).toNat = (a.toNat % 256) / 4 := by
  have h : (a.toNat &&& 255) = a.toNat % 256 := Nat.and_two_pow_sub_one_eq_mod a.toNat 8
  simp [Nat.shiftRight_eq_div_pow, h]
  omega

/-- The NETWORK_MANAGER priority is `(addr mod 256) / 2`, range 0 to 127. -/
theorem priority_networkManager (a : Addr) :
    (computeElectionPriority .networkManager a).toNat = (a.toNat % 256) / 2 := by
  have h := low7 a
  simp only [computeElectionPriority]
  generalize ((a &&& 0xFF) >>> 1).toUInt8 = c at h ⊢
  have hc := c.toNat_lt
  split <;> rename_i hle
  · simp only [UInt16.toNat_toUInt8, UInt16.toNat_add, UInt8.toNat_toUInt16]
    have : (0 : UInt16).toNat = 0 := rfl
    omega
  · exfalso; apply hle
    rw [UInt16.le_iff_toNat_le]
    simp only [UInt16.toNat_add, UInt8.toNat_toUInt16]
    have : (0 : UInt16).toNat = 0 := rfl
    have : (0xFE : UInt16).toNat = 254 := rfl
    omega

/-- The AUTO priority is `64 + (addr mod 256) / 2`, range 64 to 191. -/
theorem priority_auto (a : Addr) :
    (computeElectionPriority .auto a).toNat = 64 + (a.toNat % 256) / 2 := by
  have h := low7 a
  simp only [computeElectionPriority]
  generalize ((a &&& 0xFF) >>> 1).toUInt8 = c at h ⊢
  have hc := c.toNat_lt
  split <;> rename_i hle
  · simp only [UInt16.toNat_toUInt8, UInt16.toNat_add, UInt8.toNat_toUInt16]
    have : (64 : UInt16).toNat = 64 := rfl
    omega
  · exfalso; apply hle
    rw [UInt16.le_iff_toNat_le]
    simp only [UInt16.toNat_add, UInt8.toNat_toUInt16]
    have : (64 : UInt16).toNat = 64 := rfl
    have : (0xFE : UInt16).toNat = 254 := rfl
    omega

theorem priority_nodeOnly (a : Addr) : computeElectionPriority .nodeOnly a = 0xFF := rfl

/-- The clamp to 0xFE never acts, and a node that may be elected never
    announces 0xFF, the value reserved for NODE_ONLY. -/
theorem priority_electable_lt_ff (r : Role) (a : Addr) (h : r ≠ .nodeOnly) :
    (computeElectionPriority r a).toNat ≤ 191 := by
  cases r
  · rw [priority_auto]; omega
  · rw [priority_networkManager]; omega
  · exact absurd rfl h

/-- The priority depends on the low byte of the address only, and not on its
    lowest bit. -/
theorem priority_depends_on_seven_bits (r : Role) (a b : Addr)
    (h : (a.toNat % 256) / 2 = (b.toNat % 256) / 2) :
    computeElectionPriority r a = computeElectionPriority r b := by
  apply UInt8.toNat_inj.mp
  cases r
  · rw [priority_auto, priority_auto, h]
  · rw [priority_networkManager, priority_networkManager, h]
  · rfl

/-! ### Defect: the NETWORK_MANAGER role does not always beat AUTO -/

/-- PROTOCOL_SPEC.md 5.9 and the comment in `ComputeElectionPriority` say
    "NETWORK_MANAGER role: base 0-63 (always beats AUTO)". The code gives the
    NETWORK_MANAGER role the range 0 to 127. A configured manager at address
    0x00C8 gets priority 100 and an AUTO node at 0x0002 gets 65, so the AUTO
    node wins. -/
theorem defect_nm_role_loses_to_auto :
    computeElectionPriority .networkManager 0x00C8 = 100 ∧
    computeElectionPriority .auto 0x0002 = 65 ∧
    computeElectionPriority .auto 0x0002 < computeElectionPriority .networkManager 0x00C8 := by
  decide

/-- The ranges overlap for every manager address whose low byte is 0x80 or
    above: such a manager loses to the AUTO node 0x0001 (priority 64) or ties
    with it. -/
theorem defect_nm_role_overlap (a : Addr) (h : 128 ≤ a.toNat % 256) :
    ¬ (computeElectionPriority .networkManager a < computeElectionPriority .auto 0x0001) := by
  rw [UInt8.lt_iff_toNat_lt, priority_networkManager, priority_auto]
  have : (0x0001 : Addr).toNat = 1 := rfl
  rw [this]; omega

theorem priorityFixed_networkManager (a : Addr) :
    (computeElectionPriorityFixed .networkManager a).toNat = (a.toNat % 256) / 4 := by
  simp only [computeElectionPriorityFixed]; exact low6 a

theorem priorityFixed_auto (a : Addr) :
    (computeElectionPriorityFixed .auto a).toNat = 64 + (a.toNat % 256) / 2 := by
  have h := low7 a
  simp only [computeElectionPriorityFixed]
  rw [UInt8.toNat_add, h]
  have : (64 : UInt8).toNat = 64 := rfl
  rw [this]; omega

/-- With the fix, every NETWORK_MANAGER role node beats every AUTO node, and
    every AUTO node beats every NODE_ONLY node. -/
theorem fixed_nm_role_beats_auto (a b : Addr) :
    computeElectionPriorityFixed .networkManager a < computeElectionPriorityFixed .auto b := by
  rw [UInt8.lt_iff_toNat_lt, priorityFixed_networkManager, priorityFixed_auto]; omega

theorem fixed_auto_beats_nodeOnly (a b : Addr) :
    computeElectionPriorityFixed .auto a < computeElectionPriorityFixed .nodeOnly b := by
  rw [UInt8.lt_iff_toNat_lt, priorityFixed_auto]
  have : (computeElectionPriorityFixed .nodeOnly b).toNat = 255 := rfl
  rw [this]; omega

/-! ### The yield comparison -/

/-- What a claim carries about its sender, and what the receiver knows about
    itself: the 8-bit priority and the 16-bit address (`NMClaimMessage`
    source and priority fields). -/
structure Cand where
  prio : UInt8
  addr : Addr
  deriving DecidableEq, Repr

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ProcessNMClaim
/-- network_service.cpp:4127 and 4182: `their_priority < election_priority_`.
    `ours` yields to `theirs`. The address of the claimant is read
    (network_service.cpp:4116) and used for logging only. -/
def yieldsTo (ours theirs : Cand) : Bool := theirs.prio < ours.prio

/-- Proposed fix: equal priorities are decided by the full 16-bit address,
    lower address wins. -/
def yieldsToFixed (ours theirs : Cand) : Bool :=
  theirs.prio < ours.prio || (theirs.prio == ours.prio && theirs.addr < ours.addr)

theorem yieldsTo_irrefl (a : Cand) : yieldsTo a a = false := by
  simp [yieldsTo]

/-- Antisymmetry: if A yields to B then B does not yield to A. -/
theorem yieldsTo_asymm (a b : Cand) (h : yieldsTo a b = true) : yieldsTo b a = false := by
  simp only [yieldsTo, decide_eq_true_eq, decide_eq_false_iff_not] at *
  rw [UInt8.lt_iff_toNat_lt] at *; omega

theorem yieldsTo_trans (a b c : Cand) (h1 : yieldsTo a b = true) (h2 : yieldsTo b c = true) :
    yieldsTo a c = true := by
  simp only [yieldsTo, decide_eq_true_eq] at *
  rw [UInt8.lt_iff_toNat_lt] at *; omega

/-- Defect: the comparison is not total on distinct nodes. Two AUTO nodes
    whose addresses differ only in the lowest bit (0x0002 and 0x0003), or only
    in the high byte (0x1202 and 0x3402), have the same priority, so neither
    yields to the other and both win the election. -/
theorem defect_election_tie_distinct_nodes :
    let a : Cand := ⟨computeElectionPriority .auto 0x0002, 0x0002⟩
    let b : Cand := ⟨computeElectionPriority .auto 0x0003, 0x0003⟩
    let c : Cand := ⟨computeElectionPriority .auto 0x1202, 0x1202⟩
    let d : Cand := ⟨computeElectionPriority .auto 0x3402, 0x3402⟩
    a.addr ≠ b.addr ∧ yieldsTo a b = false ∧ yieldsTo b a = false ∧
    c.addr ≠ d.addr ∧ yieldsTo c d = false ∧ yieldsTo d c = false := by
  decide

/-- The tie is general: any two nodes of the same role whose low address
    bytes agree on their upper seven bits tie. -/
theorem defect_election_tie_general (r : Role) (a b : Addr)
    (h : (a.toNat % 256) / 2 = (b.toNat % 256) / 2) :
    yieldsTo ⟨computeElectionPriority r a, a⟩ ⟨computeElectionPriority r b, b⟩ = false ∧
    yieldsTo ⟨computeElectionPriority r b, b⟩ ⟨computeElectionPriority r a, a⟩ = false := by
  simp [yieldsTo, priority_depends_on_seven_bits r a b h]

theorem yieldsToFixed_iff (a b : Cand) :
    yieldsToFixed a b = true ↔
      (b.prio.toNat < a.prio.toNat ∨
        (b.prio.toNat = a.prio.toNat ∧ b.addr.toNat < a.addr.toNat)) := by
  simp only [yieldsToFixed, Bool.or_eq_true, Bool.and_eq_true, decide_eq_true_eq, beq_iff_eq]
  rw [UInt8.lt_iff_toNat_lt, UInt16.lt_iff_toNat_lt, ← UInt8.toNat_inj]

theorem yieldsToFixed_irrefl (a : Cand) : yieldsToFixed a a = false := by
  rw [Bool.eq_false_iff, ne_eq, yieldsToFixed_iff]; omega

theorem yieldsToFixed_asymm (a b : Cand) (h : yieldsToFixed a b = true) :
    yieldsToFixed b a = false := by
  rw [Bool.eq_false_iff, ne_eq, yieldsToFixed_iff]
  rw [yieldsToFixed_iff] at h; omega

theorem yieldsToFixed_trans (a b c : Cand) (h1 : yieldsToFixed a b = true)
    (h2 : yieldsToFixed b c = true) : yieldsToFixed a c = true := by
  rw [yieldsToFixed_iff] at *; omega

/-- With the fix the comparison is total on distinct addresses: of two
    different nodes exactly one yields, whatever their priorities are. This
    is the property the election needs so that two nodes cannot both win. -/
theorem fixed_election_total (a b : Cand) (h : a.addr ≠ b.addr) :
    yieldsToFixed a b = !yieldsToFixed b a := by
  have hne : a.addr.toNat ≠ b.addr.toNat := fun e => h (UInt16.toNat_inj.mp e)
  cases h1 : yieldsToFixed b a
  · have h1' : ¬ yieldsToFixed b a = true := by simp [h1]
    rw [yieldsToFixed_iff] at h1'
    show yieldsToFixed a b = true
    rw [yieldsToFixed_iff]; omega
  · exact yieldsToFixed_asymm b a h1

end LoRaMesher.Fsm
