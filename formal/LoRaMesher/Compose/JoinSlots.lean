/-
  LoRaMesher.Compose.JoinSlots
  One composition theorem across three components that were proven apart:

    - join admission at the manager (`LoRaMesher.Slots.Join`, the fixed
      variant of pull request #176),
    - the join handshake of the state machine (`LoRaMesher.Fsm.Node`),
    - the slot table every node builds from the sync beacon
      (`LoRaMesher.Slots.Agreement`, `LoRaMesher.Slots.Properties`),
    - the guard time against clock offset (`LoRaMesher.Timing.Drift`).

  Statement, in words. A manager admits a joiner. The index it hands out is
  new, the joiner ends the handshake holding exactly that index, and in the
  superframe of the join and in the next one no two nodes of the network
  transmit in the same control or data slot. Frames sent in different slots
  do not overlap in time while the clock offset between the two senders
  stays within guard time plus 20 ms.

  What the theorem assumes, and no component proves:
    - H1. Every node that transmits in a superframe built its table from the
      beacon values of that superframe (`Follows`). A node that missed the
      beacon in which the values changed breaks this
      (`Slots.fragile_stale_depth_control_collision`).
    - H2. The index each member uses is the one the manager stored for it
      (`hidx`). The handshake below proves it for the joiner, for a direct
      join with no loss.
    - H3. The clock offset bound is an input. `Timing` proves what one
      resync achieves, no theorem carries the bound across a superframe.
-/
import LoRaMesher.Slots.Agreement
import LoRaMesher.Slots.Join
import LoRaMesher.Fsm.Node
import LoRaMesher.Timing.Drift

namespace LoRaMesher.Compose

open LoRaMesher.Slots

/-! ### Admission: every admitted node gets an index of its own -/

/-- What holds at the manager between joins: it owns index 0, the indices
    of its members are pairwise distinct, none is 0, and all are inside the
    control band limit. -/
structure Inv (st : NmJoinState) : Prop where
  mine : st.myIdx = 0
  nodup : (0 :: st.nodeIdx).Nodup
  inBand : ∀ i ∈ st.nodeIdx, i.toNat < st.maxNodes.toNat

theorem inv_fresh (maxNodes : UInt8) : Inv (freshNm maxNodes) :=
  ⟨rfl, by simp [freshNm], by simp [freshNm]⟩

/-- `FindLowestAvailableControlSlot` never returns an index in use, unless
    it returns 255 ("none free"). -/
theorem findLowest_not_used (st : NmJoinState) (h : findLowestAvailableControlSlot st ≠ 255) :
    findLowestAvailableControlSlot st ∉ usedIndices st := by
  unfold findLowestAvailableControlSlot at h ⊢
  cases hf : (List.range 255).find? (fun i => !(usedIndices st).contains i.toUInt8) with
  | none => rw [hf] at h; exact absurd rfl h
  | some i =>
    have hp := List.find?_some hf
    simp only [Bool.not_eq_true', List.contains_eq_mem, decide_eq_false_iff_not] at hp
    exact hp

/-- The index of an accepted join is new: it is no index of the manager and
    of no member, and it is inside the band. -/
theorem join_index_fresh (st : NmJoinState) (hinv : Inv st) (idx : UInt8)
    (hj : processJoinFixed st = some idx) :
    idx ∉ (0 :: st.nodeIdx) ∧ idx.toNat < st.maxNodes.toNat := by
  have hband := fixed_join_index_in_band st idx hj
  refine ⟨?_, hband⟩
  have hm := st.maxNodes.toNat_lt
  have hidx : idx = findLowestAvailableControlSlot st := by
    unfold processJoinFixed at hj
    split at hj
    · simp only at hj
      split at hj
      · simpa using hj.symm
      · simp at hj
    · simp at hj
  have hne : findLowestAvailableControlSlot st ≠ 255 := by
    rw [← hidx]; intro h; rw [h] at hband; simp at hband; omega
  have hnot := findLowest_not_used st hne
  rw [← hidx] at hnot
  intro hmem
  apply hnot
  unfold usedIndices
  rw [hinv.mine]
  rcases List.mem_cons.mp hmem with h0 | hin
  · rw [h0]; simp
  · apply List.mem_append_left
    apply List.mem_append_right
    apply List.mem_filter.mpr
    refine ⟨hin, ?_⟩
    have := hinv.inBand idx hin
    simp only [bne_iff_ne, ne_eq]
    intro h; rw [h] at this; simp at this; omega

/-- The invariant survives an accepted join and the superframe boundary, so
    it holds after any number of joins, for a network of any size. -/
theorem inv_afterJoin (st : NmJoinState) (hinv : Inv st) (idx : UInt8)
    (hj : processJoinFixed st = some idx) : Inv (afterBoundary (afterJoin st idx)) := by
  obtain ⟨hfresh, hband⟩ := join_index_fresh st hinv idx hj
  have hstored : (afterBoundary (afterJoin st idx)).nodeIdx = st.nodeIdx ++ [idx] := by
    simp only [afterBoundary, afterJoin]
    have : ¬ (idx.toNat ≥ st.maxNodes.toNat) := by omega
    simp [this]
  refine ⟨hinv.mine, ?_, ?_⟩
  · rw [hstored]
    have h0 := hinv.nodup
    rw [List.nodup_cons] at h0 ⊢
    refine ⟨?_, ?_⟩
    · intro hmem
      rcases List.mem_append.mp hmem with h | h
      · exact h0.1 h
      · simp only [List.mem_singleton] at h
        exact hfresh (by rw [← h]; simp)
    · rw [List.nodup_append]
      refine ⟨h0.2, by simp, ?_⟩
      intro a ha b hb
      simp only [List.mem_singleton] at hb
      intro hab
      exact hfresh (by rw [hb.symm, ← hab]; exact List.mem_cons_of_mem _ ha)
  · intro i hi
    rw [hstored] at hi
    rcases List.mem_append.mp hi with h | h
    · exact hinv.inBand i h
    · simp only [List.mem_singleton] at h; rw [h]; exact hband

/-- The index list right after the accepted join, before the boundary. -/
theorem nodup_afterJoin (st : NmJoinState) (hinv : Inv st) (idx : UInt8)
    (hj : processJoinFixed st = some idx) : (0 :: (afterJoin st idx).nodeIdx).Nodup :=
  (inv_afterJoin st hinv idx hj).nodup

/-! ### Handshake: the joiner holds the index the manager chose -/

open LoRaMesher.Fsm in
/-- Direct join, no loss, audited firmware or any fixed variant. The joiner
    sends its request in a discovery slot, the manager answers ACCEPTED with
    the control slot index `idx`, and the joiner ends in NORMAL_OPERATION
    holding `idx` and the manager's address. -/
theorem handshake_delivers_index (cfg : Cfg) (rnd : UInt16) (m j : Node) (idx : UInt8)
    (hm : m.networkManager = m.addr) (hms : m.state = .networkManager)
    (hjs : j.state = .joining) (hjm : j.networkManager = m.addr) (hsp : j.selectedSponsor = 0)
    (hid : j.networkId = m.networkId) :
    (step cfg rnd j .joinSlot).2 = [.joinRequest j.addr m.addr 0 0] ∧
    (step cfg rnd m (.recv (.joinRequest j.addr m.addr 0 0) idx)).2
      = [.joinResponse m.addr j.addr 0 0 .accepted m.networkId idx] ∧
    (step cfg rnd j (.recv (.joinResponse m.addr j.addr 0 0 .accepted m.networkId idx) 0)).1.state
      = .normalOperation ∧
    (step cfg rnd j
      (.recv (.joinResponse m.addr j.addr 0 0 .accepted m.networkId idx) 0)).1.controlSlot = idx ∧
    (step cfg rnd j
      (.recv (.joinResponse m.addr j.addr 0 0 .accepted m.networkId idx) 0)).1.networkManager
      = m.addr := by
  refine ⟨?_, ?_, ?_⟩
  · simp [step, hjs, hjm, hsp]
  · simp [step, processJoinRequest, hm, hms]
  · simp [step, processJoinResponse, hjs, hjm, hid]

/-! ### One superframe: everybody who follows the beacon is exclusive -/

/-- A node and what its slot scheduler reads. -/
structure View where
  ctx : Ctx
  nodes : List NodeView
  fl : FloatInputs
  hop : UInt8

/-- The band sizes the node computes (`ComputeBandSizes`). -/
def View.plan (v : View) : Plan := computeBandSizes v.ctx v.nodes v.fl

/-- The node's own table has a CONTROL_TX or a data TX slot at `pos`. -/
def View.txAt (v : View) (pos : Nat) : Prop :=
  (slotAt v.ctx v.nodes v.plan v.hop pos).type = .controlTx ∨
  (slotAt v.ctx v.nodes v.plan v.hop pos).type = .tx

/-- H1 for one node: `f` is a follower that holds the three values of the
    beacon the manager `nm` sent for this superframe (depth, node count,
    total slots) and the same three configured limits. -/
structure Follows (nm f : View) : Prop where
  follower : f.ctx.networkManager ≠ f.ctx.nodeAddress
  notCreator : f.ctx.networkCreator = false
  depth : f.ctx.depth = nm.ctx.depth
  count : f.ctx.beaconNodeCount = nm.plan.control
  slots : f.ctx.slotsPerSuperframe.toNat = nm.plan.slotCount.toNat
  maxNodes : f.ctx.maxNodes = nm.ctx.maxNodes
  maxData : f.ctx.maxData = nm.ctx.maxData
  defData : f.ctx.defData = nm.ctx.defData

/-- The node is the manager itself or one of its followers. -/
def InSuperframe (nm v : View) : Prop := v = nm ∨ Follows nm v

theorem layout_agrees (nm v : View) (hcn : nm.ctx.networkCreator = true)
    (h : InSuperframe nm v) :
    layout v.plan = layout nm.plan ∧ v.ctx.defData = nm.ctx.defData := by
  rcases h with rfl | h
  · exact ⟨rfl, rfl⟩
  · exact ⟨nm_follower_layout_agree nm.ctx v.ctx nm.nodes v.nodes nm.fl v.fl h.follower
      h.notCreator hcn h.depth h.count h.slots h.maxNodes h.maxData h.defData, h.defData⟩

/-- Two nodes of one superframe with different control indices never both
    transmit in the same control or data slot. -/
theorem pair_exclusive (nm a b : View) (hcn : nm.ctx.networkCreator = true)
    (ha : InSuperframe nm a) (hb : InSuperframe nm b) (hidx : a.ctx.myIdx ≠ b.ctx.myIdx)
    (pos : Nat) : ¬ (a.txAt pos ∧ b.txAt pos) := by
  rintro ⟨hA, hB⟩
  obtain ⟨la, da⟩ := layout_agrees nm a hcn ha
  obtain ⟨lb, db⟩ := layout_agrees nm b hcn hb
  unfold View.txAt at hA hB
  rw [slotAt_congr_layout a.ctx a.nodes _ _ a.hop la] at hA
  rw [slotAt_congr_layout b.ctx b.nodes _ _ b.hop lb] at hB
  exact tx_exclusion a.ctx b.ctx a.nodes b.nodes nm.plan a.hop b.hop (by rw [da, db]) hidx pos hA hB

/-- A whole superframe, any number of nodes: when every node is the manager
    or follows its beacon and the control indices are pairwise distinct, the
    control and data slots are exclusive. -/
theorem superframe_exclusive (nm : View) (hcn : nm.ctx.networkCreator = true) (vs : List View)
    (hall : ∀ v ∈ vs, InSuperframe nm v) (hidx : (vs.map (·.ctx.myIdx)).Nodup) :
    vs.Pairwise (fun a b => ∀ pos, ¬ (a.txAt pos ∧ b.txAt pos)) := by
  have hp : vs.Pairwise (fun a b => a.ctx.myIdx ≠ b.ctx.myIdx) := by
    unfold List.Nodup at hidx
    rw [List.pairwise_map] at hidx
    exact hidx
  exact hp.imp_of_mem (fun {a b} ha hb hne pos =>
    pair_exclusive nm a b hcn (hall a ha) (hall b hb) hne pos)

/-! ### The joiner gets its slot in the next superframe -/

private theorem fold_ge (ctx : Ctx) :
    ∀ (nodes : List NodeView) (m : UInt8),
      m.toNat ≤ (nodes.foldl
        (fun m n => if n.idx != 0xFF && n.idx < ctx.maxNodes && n.idx > m then n.idx else m)
        m).toNat ∧
      ∀ n ∈ nodes, n.idx ≠ 0xFF → n.idx.toNat < ctx.maxNodes.toNat →
        n.idx.toNat ≤ (nodes.foldl
          (fun m n => if n.idx != 0xFF && n.idx < ctx.maxNodes && n.idx > m then n.idx else m)
          m).toNat := by
  intro nodes
  induction nodes with
  | nil => intro m; exact ⟨Nat.le_refl _, by simp⟩
  | cons x rest ih =>
    intro m
    simp only [List.foldl_cons]
    have hstep : m.toNat ≤ (if x.idx != 0xFF && x.idx < ctx.maxNodes && x.idx > m then x.idx
        else m).toNat ∧
        (x.idx ≠ 0xFF → x.idx.toNat < ctx.maxNodes.toNat →
          x.idx.toNat ≤ (if x.idx != 0xFF && x.idx < ctx.maxNodes && x.idx > m then x.idx
            else m).toNat) := by
      cases hc : (x.idx != 0xFF && x.idx < ctx.maxNodes && x.idx > m) with
      | true =>
        simp only [↓reduceIte]
        simp only [Bool.and_eq_true, bne_iff_ne, ne_eq, decide_eq_true_eq, gt_iff_lt,
          UInt8.lt_iff_toNat_lt] at hc
        exact ⟨by omega, fun _ _ => Nat.le_refl _⟩
      | false =>
        simp only [Bool.false_eq_true, ↓reduceIte]
        refine ⟨Nat.le_refl _, fun h1 h2 => ?_⟩
        have hc' : ¬ ((x.idx != 0xFF && x.idx < ctx.maxNodes && x.idx > m) = true) := by
          rw [hc]; simp
        simp only [Bool.and_eq_true, bne_iff_ne, ne_eq, decide_eq_true_eq, gt_iff_lt,
          UInt8.lt_iff_toNat_lt, not_and, Nat.not_lt] at hc'
        exact hc' ⟨h1, h2⟩
    obtain ⟨i1, i2⟩ := ih (if x.idx != 0xFF && x.idx < ctx.maxNodes && x.idx > m then x.idx else m)
    refine ⟨by omega, ?_⟩
    intro n hn h1 h2
    rcases List.mem_cons.mp hn with rfl | hn'
    · have := hstep.2 h1 h2; omega
    · exact i2 n hn' h1 h2

/-- The manager's control band covers every member it knows with an index
    inside the limit. -/
theorem control_counts_member (ctx : Ctx) (nodes : List NodeView)
    (hnm : ctx.networkManager = ctx.nodeAddress) (n : NodeView) (hn : n ∈ nodes)
    (hidx : n.idx.toNat < ctx.maxNodes.toNat) :
    n.idx.toNat < (controlSlots ctx nodes).toNat := by
  rw [control_nm ctx nodes hnm]
  have hff : n.idx ≠ 0xFF := by
    intro h; rw [h] at hidx; have := ctx.maxNodes.toNat_lt; simp at hidx; omega
  have key : n.idx.toNat ≤ (nmMaxIndex ctx nodes).toNat := by
    unfold nmMaxIndex
    exact (fold_ge ctx nodes _).2 n hn hff hidx
  omega

/-- Every admitted node gets slots. In the superframe after the join the
    manager's table counts the joiner, the joiner follows the manager's
    beacon, and the joiner's own table has CONTROL_TX in slot
    `sync band + index`. The room hypothesis says the announced superframe
    holds the sync and control bands (`Validate()` does not enforce it, known
    item 3.3 of the slot report). -/
theorem joiner_gets_control_slot (nm j : View) (idx : UInt8)
    (hnm : nm.ctx.networkManager = nm.ctx.nodeAddress) (hfol : Follows nm j)
    (hjidx : j.ctx.myIdx = idx) (hjnm : j.ctx.networkManager ≠ 0)
    (hband : idx.toNat < nm.ctx.maxNodes.toNat)
    (hknown : ∃ n ∈ nm.nodes, n.idx = idx)
    (hroom : j.ctx.depth.toNat + 1 + j.ctx.beaconNodeCount.toNat ≤ j.plan.slotCount.toNat) :
    (rebuild j.ctx j.nodes j.fl j.hop)[j.ctx.depth.toNat + 1 + idx.toNat]?
      = some (mkSlot (j.ctx.depth.toNat + 1 + idx.toNat) (.controlTx, j.ctx.nodeAddress)) := by
  obtain ⟨n, hn, hni⟩ := hknown
  have hc := control_counts_member nm.ctx nm.nodes hnm n hn (by rw [hni]; exact hband)
  rw [hni] at hc
  have := fixed_join_member_has_control_slot j.ctx j.nodes j.fl j.hop hfol.follower hjnm
    (by rw [hjidx, hfol.maxNodes]; exact hband)
    (by rw [hjidx, hfol.count]; exact hc) hroom
  rw [hjidx] at this
  exact this

/-! ### Time: different slots, frames apart -/

/-- Frames in different slots do not overlap in time. Node A believes the
    superframe starts at `a`, node C at `c`. A sends in slot `p`, C in a
    later slot `q`. Each frame starts after its guard time and fits its slot
    (`Timing.guarded_tx_inside_slot`). When A is at most guard plus 20 ms
    late with respect to C, A's frame has ended when C's starts. -/
theorem frames_in_different_slots_disjoint (a c t t' guard toa slot : Int) (p q : Nat)
    (hpq : p < q) (hslot : 0 ≤ slot) (ht' : 0 ≤ t') (hfit : t + guard + toa + 20 ≤ slot)
    (hoff : a - c ≤ guard + 20) :
    a + p * slot + t + guard + toa ≤ c + q * slot + t' + guard := by
  have h1 : ((p : Int) + 1) * slot ≤ (q : Int) * slot :=
    Int.mul_le_mul_of_nonneg_right (by omega) hslot
  rw [Int.add_mul, Int.one_mul] at h1
  omega

/-! ### The composition -/

/-- Join admission, handshake, slot tables of two superframes and guard time
    together. `st` is the manager before the join, `vs0` are the nodes that
    transmit in the superframe of the join (manager view `nm0`), `vs1` those
    of the next superframe (manager view `nm1`, after `ApplyPendingJoin`).
    Both lists hold the manager, the old members and the joiner, with the
    indices the manager stored.

    Then: the joiner is in NORMAL_OPERATION with the index the manager
    chose, that index is new, and in each of the two superframes no two
    nodes share a control or data slot. -/
theorem join_exclusive_two_superframes
    (st : NmJoinState) (hinv : Inv st) (idx : UInt8) (hj : processJoinFixed st = some idx)
    (cfg : Fsm.Cfg) (rnd : UInt16) (m j : Fsm.Node)
    (hm : m.networkManager = m.addr) (hms : m.state = .networkManager)
    (hjs : j.state = .joining) (hjm : j.networkManager = m.addr) (hsp : j.selectedSponsor = 0)
    (hid : j.networkId = m.networkId)
    (nm0 nm1 : View) (hc0 : nm0.ctx.networkCreator = true) (hc1 : nm1.ctx.networkCreator = true)
    (vs0 vs1 : List View)
    (h0 : ∀ v ∈ vs0, InSuperframe nm0 v) (h1 : ∀ v ∈ vs1, InSuperframe nm1 v)
    (hidx0 : vs0.map (·.ctx.myIdx) = 0 :: (afterJoin st idx).nodeIdx)
    (hidx1 : vs1.map (·.ctx.myIdx) = 0 :: (afterJoin st idx).nodeIdx) :
    let j' := (Fsm.step cfg rnd j
      (.recv (.joinResponse m.addr j.addr 0 0 .accepted m.networkId idx) 0)).1
    j'.state = .normalOperation ∧ j'.controlSlot = idx ∧
    idx ∉ (0 :: st.nodeIdx) ∧
    vs0.Pairwise (fun a b => ∀ pos, ¬ (a.txAt pos ∧ b.txAt pos)) ∧
    vs1.Pairwise (fun a b => ∀ pos, ¬ (a.txAt pos ∧ b.txAt pos)) := by
  have hs := handshake_delivers_index cfg rnd m j idx hm hms hjs hjm hsp hid
  have hn := nodup_afterJoin st hinv idx hj
  exact ⟨hs.2.2.1, hs.2.2.2.1, (join_index_fresh st hinv idx hj).1,
    superframe_exclusive nm0 hc0 vs0 h0 (by rw [hidx0]; exact hn),
    superframe_exclusive nm1 hc1 vs1 h1 (by rw [hidx1]; exact hn)⟩

/-! ### The hypotheses are needed -/

/-- Without the fix of pull request #176 the admission of the audited
    firmware hands out index 3 in a network limited to 3 nodes
    (`Slots.defect_join_reached_by_three_joins`): the index is outside the
    band, so "every admitted node gets slots" fails for it. The composition
    above is stated for the fixed admission for this reason. -/
theorem risk_unfixed_admission_out_of_band :
    processJoin (afterBoundary (afterJoin (afterBoundary (afterJoin (freshNm 3) 1)) 2)) = some 3 ∧
    processJoinFixed (afterBoundary (afterJoin (afterBoundary (afterJoin (freshNm 3) 1)) 2))
      = none := by
  decide

end LoRaMesher.Compose
