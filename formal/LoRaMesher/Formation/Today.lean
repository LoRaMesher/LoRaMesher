/-
  LoRaMesher.Formation.Today
  The cold start as the firmware does it today (baseline: upstream main with
  pull requests #168 and #172). A node with role AUTO listens for its
  discovery timeout and then calls `CreateNetwork` (network_service.cpp
  2878-2938, `PerformDiscovery`). No frame is sent before that moment and no
  NM_CLAIM is involved: the only thing that stops a node is a SYNC_BEACON it
  processes while still in DISCOVERY (`ProcessSyncBeacon` 3337-3381).

  Three parts.
  1. The race between nodes that are all listening: who ends as manager, as
     a function of the moments at which the timeouts expire.
  2. The node that is powered later: whether its listen window contains a
     beacon of the network that already exists.
  3. What the audited state machine (`Fsm.step`) does once two managers
     exist.

  Model limits. Time is in milliseconds. Every node in the race hears every
  beacon (full range, no loss). The 100 ms polling of the protocol task
  (lora_mesh_protocol.cpp:1033-1048, 1193-1203) and task latency are not
  modelled: they move each creation moment by up to about 100 ms.
-/
import LoRaMesher.Formation.Numbers
import LoRaMesher.Fsm.Network

namespace LoRaMesher.Formation

open LoRaMesher.Election

/-! ## Part 1. The race -/

section Race

variable {ι : Type}

/-- The rule of today's cold start for nodes that are all listening.
    `c i` is the moment the discovery timeout of node `i` expires. `w` is the
    time from `CreateNetwork` to a beacon processed by the others
    (`beaconHeardMs`). Node `i` creates a network exactly when no beacon of a
    manager reached it before its own timeout expired. A beacon that arrives
    in the same millisecond counts as in time. -/
def Consistent (c : ι → Nat) (w : Nat) (mgr : ι → Prop) : Prop :=
  ∀ i, mgr i ↔ ∀ j, mgr j → c i < c j + w

/-- The rule has one outcome only: the managers are the nodes whose timeout
    expires less than `w` after the first one. -/
theorem race_outcome {c : ι → Nat} {w : Nat} {mgr : ι → Prop} (hw : 0 < w) (m : ι)
    (hm : ∀ j, c m ≤ c j) (h : Consistent c w mgr) (i : ι) :
    mgr i ↔ c i < c m + w := by
  have hmm : mgr m := (h m).mpr (fun j _ => by have := hm j; omega)
  constructor
  · intro hi
    exact (h i).mp hi m hmm
  · intro hi
    exact (h i).mpr (fun j _ => by have := hm j; omega)

/-- That outcome does satisfy the rule, so the statements below are about
    something that exists. -/
theorem race_outcome_consistent (c : ι → Nat) (w : Nat) (hw : 0 < w) (m : ι)
    (hm : ∀ j, c m ≤ c j) : Consistent c w (fun i => c i < c m + w) := by
  intro i
  constructor
  · intro hi j hj
    have := hm j
    omega
  · intro hi
    exact hi m (by omega)

/-- Liveness: the node whose timeout expires first creates a network. -/
theorem race_first_creates {c : ι → Nat} {w : Nat} {mgr : ι → Prop} (hw : 0 < w) (m : ι)
    (hm : ∀ j, c m ≤ c j) (h : Consistent c w mgr) : mgr m :=
  (race_outcome hw m hm h m).mpr (by omega)

/-- Safety, as far as it goes: no node creates a network `w` or more after
    the first one did. All managers are created inside one window of `w`. -/
theorem race_no_late_manager {c : ι → Nat} {w : Nat} {mgr : ι → Prop} (hw : 0 < w) (m : ι)
    (hm : ∀ j, c m ≤ c j) (h : Consistent c w mgr) (i : ι) (hi : mgr i) :
    c i < c m + w :=
  (race_outcome hw m hm h i).mp hi

/-- One manager exactly when every other timeout expires at least `w` after
    the first. -/
theorem race_one_manager_iff {c : ι → Nat} {w : Nat} {mgr : ι → Prop} (hw : 0 < w) (m : ι)
    (hm : ∀ j, c m ≤ c j) (h : Consistent c w mgr) :
    (∀ i, mgr i → i = m) ↔ ∀ i, i ≠ m → c m + w ≤ c i := by
  constructor
  · intro h1 i hi
    apply Nat.le_of_not_lt
    intro hlt
    exact hi (h1 i ((race_outcome hw m hm h i).mpr hlt))
  · intro h2 i hi
    apply Classical.byContradiction
    intro hne
    have := h2 i hne
    have := (race_outcome hw m hm h i).mp hi
    omega

/-- Two timeouts closer than `w`: two managers. -/
theorem risk_race_two_managers {c : ι → Nat} {w : Nat} {mgr : ι → Prop} (hw : 0 < w) (m i : ι)
    (hm : ∀ j, c m ≤ c j) (h : Consistent c w mgr) (hi : c i < c m + w) :
    mgr m ∧ mgr i :=
  ⟨race_first_creates hw m hm h, (race_outcome hw m hm h i).mpr hi⟩

end Race

/-! ### The race with the firmware's timeout -/

/-- Two nodes, powered at `pa` and `pb`, addresses `a` and `b`. -/
def pairDeadline (pa pb a b : Nat) : Bool → Nat
  | true => pa + discoveryTimeoutMs a
  | false => pb + discoveryTimeoutMs b

/-- Two nodes powered at the same moment whose timeouts are closer than the
    beacon delay both create a network, whichever of the two is first. -/
theorem risk_pair_two_networks (p a b w : Nat) (mgr : Bool → Prop)
    (hclose : discoveryTimeoutMs a < discoveryTimeoutMs b + w ∧
      discoveryTimeoutMs b < discoveryTimeoutMs a + w)
    (h : Consistent (pairDeadline p p a b) w mgr) : mgr true ∧ mgr false := by
  have hw : 0 < w := by omega
  by_cases hab : discoveryTimeoutMs a ≤ discoveryTimeoutMs b
  · have hm : ∀ j, pairDeadline p p a b true ≤ pairDeadline p p a b j := by
      intro j; cases j <;> simp only [pairDeadline] <;> omega
    have := risk_race_two_managers hw true false hm h (by simp only [pairDeadline]; omega)
    exact this
  · have hm : ∀ j, pairDeadline p p a b false ≤ pairDeadline p p a b j := by
      intro j; cases j <;> simp only [pairDeadline] <;> omega
    have := risk_race_two_managers hw false true hm h (by simp only [pairDeadline]; omega)
    exact ⟨this.2, this.1⟩

/-- Addresses 0x0002 and 0x0003 powered together: two networks, at every
    spreading factor (the two timeouts are equal, so the size of the window
    does not matter). -/
theorem defect_cold_start_adjacent_addresses (p w : Nat) (hw : 0 < w) (mgr : Bool → Prop)
    (h : Consistent (pairDeadline p p 2 3) w mgr) : mgr true ∧ mgr false := by
  have hv := defect_low_addresses_same_timeout
  exact risk_pair_two_networks p 2 3 w mgr (by omega) h

/-- Any two addresses up to 44487 that are at most 942 apart, powered
    together, give two networks at SF7 (window 107 ms). 942 addresses are
    1.4 % of the address space on each side of a node. -/
theorem defect_cold_start_address_gap_sf7 (p a b : Nat) (ha : 1 ≤ a) (hab : a ≤ b)
    (hb : b ≤ 44487) (hgap : b - a ≤ 942) (mgr : Bool → Prop)
    (h : Consistent (pairDeadline p p a b) (beaconHeardMs 7) mgr) : mgr true ∧ mgr false := by
  have hg := jitter_gap a b ha hab hb
  have hv := beaconHeardMs_values
  apply risk_pair_two_networks p a b _ mgr _ h
  simp only [discoveryTimeoutMs]
  omega

/-- The same at SF12 (window 1369 ms) for addresses at most 12169 apart:
    18.6 % of the address space on each side. -/
theorem defect_cold_start_address_gap_sf12 (p a b : Nat) (ha : 1 ≤ a) (hab : a ≤ b)
    (hb : b ≤ 44487) (hgap : b - a ≤ 12169) (mgr : Bool → Prop)
    (h : Consistent (pairDeadline p p a b) (beaconHeardMs 12) mgr) : mgr true ∧ mgr false := by
  have hg := jitter_gap a b ha hab hb
  have hv := beaconHeardMs_values
  apply risk_pair_two_networks p a b _ mgr _ h
  simp only [discoveryTimeoutMs]
  omega

/-- When it works: the timeouts are at least one window apart and the node
    with the shorter timeout is the only manager. -/
theorem today_pair_one_network (p a b w : Nat) (hw : 0 < w) (mgr : Bool → Prop)
    (hfar : discoveryTimeoutMs a + w ≤ discoveryTimeoutMs b)
    (h : Consistent (pairDeadline p p a b) w mgr) : mgr true ∧ ¬ mgr false := by
  have hm : ∀ j, pairDeadline p p a b true ≤ pairDeadline p p a b j := by
    intro j; cases j <;> simp only [pairDeadline] <;> omega
  refine ⟨race_first_creates hw true hm h, ?_⟩
  intro hf
  have := race_no_late_manager hw true hm h false hf
  simp only [pairDeadline] at this
  omega

/-- A power-on offset can cancel any difference of jitter: for every pair of
    addresses there is an offset of at most 5 s that makes both timeouts
    expire in the same millisecond. -/
theorem risk_offset_cancels_jitter (a b w : Nat) (hw : 0 < w) :
    ∃ pa pb, pa ≤ 5000 ∧ pb ≤ 5000 ∧
      ∀ mgr : Bool → Prop, Consistent (pairDeadline pa pb a b) w mgr → mgr true ∧ mgr false := by
  have ha := discoveryTimeout_bounds a
  have hb := discoveryTimeout_bounds b
  refine ⟨discoveryTimeoutMs b - 30000, discoveryTimeoutMs a - 30000, by omega, by omega, ?_⟩
  intro mgr h
  have hm : ∀ j, pairDeadline (discoveryTimeoutMs b - 30000) (discoveryTimeoutMs a - 30000) a b
      true ≤ pairDeadline (discoveryTimeoutMs b - 30000) (discoveryTimeoutMs a - 30000) a b j := by
    intro j; cases j <;> simp only [pairDeadline] <;> omega
  exact risk_race_two_managers hw true false hm h (by simp only [pairDeadline]; omega)

/-! ## Part 2. The node that is powered later -/

/-- A manager created at `c` with superframe `s` starts beacon number `k` at
    `c + k * s + g` (guard `g`) and a listener has it at `c + k * s + w`. A
    node powered at `p` that listens for `d` processes one of them when it is
    listening from the start of the frame and the frame ends inside its
    window. -/
def HearsBeacon (c s g w p d : Nat) : Prop :=
  ∃ k, p ≤ c + k * s + g ∧ c + k * s + w ≤ p + d

/-- For a node powered between beacon `k0` and beacon `k0 + 1` only beacon
    `k0 + 1` can help, and it helps exactly when it ends inside the window. -/
theorem late_node_iff (c s g w p d k0 : Nat) (h1 : c + k0 * s + g < p) :
    HearsBeacon c s g w p d ↔ ∃ k, k0 + 1 ≤ k ∧ p ≤ c + k * s + g ∧ c + k * s + w ≤ p + d := by
  constructor
  · rintro ⟨k, hk1, hk2⟩
    refine ⟨k, ?_, hk1, hk2⟩
    apply Classical.byContradiction
    intro hlt
    have hle : k ≤ k0 := by omega
    have := Nat.mul_le_mul_right s hle
    omega
  · rintro ⟨k, _, hk1, hk2⟩
    exact ⟨k, hk1, hk2⟩

/-- A window shorter than the beacon period leaves a gap: a node powered
    just after a beacon started hears none and creates a second network. -/
theorem risk_late_node_misses (c s g w d k0 : Nat) (hd : d + g + 1 < s + w) :
    ¬ HearsBeacon c s g w (c + k0 * s + g + 1) d := by
  rw [late_node_iff c s g w _ d k0 (by omega)]
  rintro ⟨k, hk, _, hk2⟩
  have := Nat.mul_le_mul_right s hk
  rw [Nat.add_mul] at this
  omega

/-- A window that covers a whole beacon period plus one beacon never misses:
    every node powered after the manager was created hears a beacon. -/
theorem late_node_hears (c s g w p d : Nat) (hs : 0 < s) (hwd : w ≤ d)
    (hcover : s + w ≤ d + g) (hp : c ≤ p) : HearsBeacon c s g w p d := by
  by_cases h0 : p ≤ c + g
  · exact ⟨0, by omega, by omega⟩
  · refine ⟨(p - c - g + s - 1) / s, ?_, ?_⟩
    · have := Nat.lt_div_mul_add (a := p - c - g + s - 1) hs
      omega
    · have := Nat.div_mul_le_self (p - c - g + s - 1) s
      omega

/-- Today's numbers: at SF7, SF9 and SF12, for every address, a node powered
    51 ms after any beacon of a one-node network started hears no beacon
    during its whole discovery window. -/
theorem defect_late_node_second_network (c k0 addr : Nat) :
    (¬ HearsBeacon c (loneSuperframeMs 7) guardMs (beaconHeardMs 7)
        (c + k0 * loneSuperframeMs 7 + guardMs + 1) (discoveryTimeoutMs addr)) ∧
    (¬ HearsBeacon c (loneSuperframeMs 9) guardMs (beaconHeardMs 9)
        (c + k0 * loneSuperframeMs 9 + guardMs + 1) (discoveryTimeoutMs addr)) ∧
    (¬ HearsBeacon c (loneSuperframeMs 12) guardMs (beaconHeardMs 12)
        (c + k0 * loneSuperframeMs 12 + guardMs + 1) (discoveryTimeoutMs addr)) := by
  have hd := (discoveryTimeout_bounds addr).2
  have hs := loneSuperframe_values
  have hw := beaconHeardMs_values
  refine ⟨?_, ?_, ?_⟩ <;> apply risk_late_node_misses <;> simp only [guardMs] <;> omega

/-- Share of the power-on moments, in parts per thousand of one beacon
    period, at which a late node with discovery timeout `d` hears no beacon:
    the period minus the window plus one beacon time on air. -/
def missPermille (sf d : Nat) : Nat :=
  (loneSuperframeMs sf + toa sf syncBeaconBytes - d) * 1000 / loneSuperframeMs sf

/-- With the shortest timeout (30 s) and with the longest (35 s). -/
theorem missPermille_values :
    missPermille 7 30000 = 653 ∧ missPermille 7 35000 = 596 ∧
    missPermille 9 30000 = 811 ∧ missPermille 9 35000 = 780 ∧
    missPermille 12 30000 = 956 ∧ missPermille 12 35000 = 949 := by
  decide +kernel

/-! ## Part 3. Two managers stay two managers -/

open LoRaMesher.Fsm in
/-- The audited state machine with the fixes of pull requests #168 and #172
    switched on. Two AUTO nodes whose discovery timeouts both expire before a
    beacon arrives are both NETWORK_MANAGER, with different network ids. Each
    then ignores the beacon of the other, so the state is permanent. -/
theorem defect_two_cold_start_managers_stay :
    let a : Node := run Cfg.fixed 0x1111 { addr := 2, role := .auto } [.start, .discoveryTimeout]
    let b : Node := run Cfg.fixed 0x2222 { addr := 3, role := .auto } [.start, .discoveryTimeout]
    a.state = .networkManager ∧ b.state = .networkManager ∧ a.networkId ≠ b.networkId ∧
    step Cfg.fixed 0 a (.recv (.syncBeacon b.addr b.addr b.networkId) 0) = (a, []) ∧
    step Cfg.fixed 0 b (.recv (.syncBeacon a.addr a.addr a.networkId) 0) = (b, []) := by
  decide

open LoRaMesher.Fsm in
/-- A node in DISCOVERY ignores an NM_CLAIM, so no claim could settle a cold
    start today even if one were sent. -/
theorem today_discovery_ignores_claim (src : Addr) (prio : UInt8) (netId : UInt16) :
    let n : Node := run Cfg.fixed 0 { addr := 3, role := .auto } [.start]
    n.state = .discovery ∧ step Cfg.fixed 0 n (.recv (.nmClaim src prio netId) 0) = (n, []) := by
  refine ⟨by decide, ?_⟩
  exact nmClaim_ignored _ _ _ _ _ (by decide)

/-! ## Time until the network exists (formulas, evaluated by the kernel) -/

/-- Earliest moment, from power-on of all nodes together, at which a second
    node is a member: the shortest discovery timeout, then one superframe of
    the one-node network, because the JOIN_REQUEST and the JOIN_RESPONSE use
    the discovery band at the tail of the superframe
    (slot_scheduler.cpp:315-328). -/
def todayPairJoinedMs (sf : Nat) : Nat := discoveryBaseMs + loneSuperframeMs sf

/-- Earliest moment at which nine nodes have joined a tenth: the manager
    admits at most three requests per superframe (`kMaxPendingJoins`,
    `Fsm.Join.gain_rejoin_rounds`), so three superframes, of a network of 1,
    4 and 7 nodes. -/
def todayTenJoinedMs (sf : Nat) : Nat :=
  discoveryBaseMs + superframeMs sf 1 0 + superframeMs sf 4 1 + superframeMs sf 7 1

theorem todayJoined_values :
    todayPairJoinedMs 7 = 116500 ∧ todayPairJoinedMs 9 = 188250 ∧
    todayPairJoinedMs 12 = 693000 ∧
    todayTenJoinedMs 7 = 302000 ∧ todayTenJoinedMs 9 = 544500 ∧
    todayTenJoinedMs 12 = 2019000 := by
  decide +kernel

end LoRaMesher.Formation
