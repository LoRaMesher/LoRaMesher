/-
  LoRaMesher.Routing.Invariants
  Two invariants of `ProcessRoutingTableMessage`, for the firmware and for
  the repaired version alike: no route to or through the node itself, and
  the table never grows past `max_nodes_`.
-/
import LoRaMesher.Routing.Table

namespace LoRaMesher.Routing

/-! ## List helpers -/

theorem modFirst_mem (a : Addr) (f : Node → Node) :
    ∀ (l : List Node) (n : Node), n ∈ modFirst a f l → n ∈ l ∨ ∃ m ∈ l, n = f m := by
  intro l
  induction l with
  | nil => intro n h; simp [modFirst] at h
  | cons x xs ih =>
    intro n h
    unfold modFirst at h
    split at h
    · rcases List.mem_cons.mp h with rfl | h'
      · exact Or.inr ⟨x, by simp, rfl⟩
      · exact Or.inl (by simp [h'])
    · rcases List.mem_cons.mp h with rfl | h'
      · exact Or.inl (by simp)
      · rcases ih n h' with h1 | ⟨m, hm, rfl⟩
        · exact Or.inl (by simp [h1])
        · exact Or.inr ⟨m, by simp [hm], rfl⟩

theorem modFirst_length (a : Addr) (f : Node → Node) (l : List Node) :
    (modFirst a f l).length = l.length := by
  induction l with
  | nil => rfl
  | cons x xs ih => unfold modFirst; split <;> simp [ih]

theorem eraseFirst_mem (a : Addr) : ∀ (l : List Node) (n : Node), n ∈ eraseFirst a l → n ∈ l := by
  intro l
  induction l with
  | nil => intro n h; simp [eraseFirst] at h
  | cons x xs ih =>
    intro n h
    unfold eraseFirst at h
    split at h
    · simp [h]
    · rcases List.mem_cons.mp h with rfl | h'
      · simp
      · simp [ih n h']

theorem eraseFirst_length (a : Addr) : ∀ (l : List Node), (∃ m ∈ l, m.dest = a) →
    (eraseFirst a l).length + 1 = l.length := by
  intro l
  induction l with
  | nil => intro ⟨m, hm, _⟩; simp at hm
  | cons x xs ih =>
    intro ⟨m, hm, hd⟩
    unfold eraseFirst
    by_cases hx : (x.dest == a) = true
    · simp [hx]
    · simp only [hx, Bool.false_eq_true, ↓reduceIte, List.length_cons]
      rcases List.mem_cons.mp hm with rfl | h'
      · exact absurd (by simpa using hd) hx
      · rw [ih ⟨m, h', hd⟩]

theorem oldestGo_bound : ∀ (l : List Node) (i : Nat) (t : UInt32) (b : Option Nat) (j : Nat),
    oldestGo l i t b = some j → b = some j ∨ (i ≤ j ∧ j < i + l.length) := by
  intro l
  induction l with
  | nil => intro i t b j h; simp [oldestGo] at h; exact Or.inl h
  | cons x xs ih =>
    intro i t b j h
    unfold oldestGo at h
    split at h
    · rcases ih _ _ _ _ h with h1 | h1
      · simp at h1; right; simp; omega
      · right; simp; omega
    · rcases ih _ _ _ _ h with h1 | h1
      · exact Or.inl h1
      · right; simp; omega

/-! ## `RemoveOldestNode` only removes -/

theorem removeOldest_self (fx : Bool) (now : UInt32) (p : Addr) (t : Table) :
    (t.removeOldest fx now p).1.self = t.self ∧ (t.removeOldest fx now p).1.maxNodes = t.maxNodes := by
  unfold Table.removeOldest
  split
  · split <;> simp
  · split <;> simp

theorem removeOldest_mem (fx : Bool) (now : UInt32) (p : Addr) (t : Table) (n : Node)
    (h : n ∈ (t.removeOldest fx now p).1.nodes) : n ∈ t.nodes := by
  unfold Table.removeOldest at h
  split at h
  · split at h
    · exact eraseFirst_mem _ _ _ h
    · exact h
  · split at h
    · exact List.mem_of_mem_eraseIdx h
    · exact h

theorem removeOldest_length_le (fx : Bool) (now : UInt32) (p : Addr) (t : Table) :
    (t.removeOldest fx now p).1.nodes.length ≤ t.nodes.length := by
  unfold Table.removeOldest
  split
  · split
    · rename_i m hm
      have := eraseFirst_length m.dest t.nodes ⟨m, (oldestFixed_spec now p t.nodes m hm).1, rfl⟩
      simp only; omega
    · simp
  · split
    · simp only [List.length_eraseIdx]; split <;> omega
    · simp

/-- A successful eviction frees exactly one place. -/
theorem removeOldest_length_ok (fx : Bool) (now : UInt32) (p : Addr) (t : Table)
    (hok : (t.removeOldest fx now p).2 = true) :
    (t.removeOldest fx now p).1.nodes.length + 1 = t.nodes.length := by
  cases fx
  · simp only [Table.removeOldest, Bool.false_eq_true, ↓reduceIte] at hok ⊢
    cases hi : oldestGo t.nodes 0 4294967295 none with
    | none => rw [hi] at hok; simp at hok
    | some i =>
      simp only [List.length_eraseIdx]
      rcases oldestGo_bound t.nodes 0 _ none i hi with h | h
      · simp at h
      · have : i < t.nodes.length := by omega
        simp only [this, ↓reduceIte]; omega
  · simp only [Table.removeOldest, ↓reduceIte] at hok ⊢
    cases hm : oldestFixed now p t.nodes with
    | none => rw [hm] at hok; simp at hok
    | some m =>
      exact eraseFirst_length m.dest t.nodes ⟨m, (oldestFixed_spec now p t.nodes m hm).1, rfl⟩

/-! ## No route to itself or through itself -/

/-- The node holds no entry for its own address and no entry whose next hop
    is its own address. -/
def Table.noSelf (t : Table) : Prop :=
  ∀ n ∈ t.nodes, n.dest ≠ t.self ∧ n.nextHop ≠ t.self

theorem entryRoute_dest_nextHop (fx : Bool) (src : Addr) (ts : UInt32) (thr : UInt8) (alive : Bool)
    (hv aq : UInt8) (e : Entry) (n : Node) :
    (entryRoute fx src ts thr alive hv aq e n).dest = n.dest ∧
    ((entryRoute fx src ts thr alive hv aq e n).nextHop = n.nextHop ∨
     (entryRoute fx src ts thr alive hv aq e n).nextHop = src) := by
  unfold entryRoute
  simp only
  repeat' split
  all_goals simp [Node.updateRouteInfo]

theorem entryUpdate_dest_nextHop (fx : Bool) (src : Addr) (ts : UInt32) (thr : UInt8) (alive : Bool)
    (hv aq : UInt8) (e : Entry) (n : Node) :
    (entryUpdate fx src ts thr alive hv aq e n).dest = n.dest ∧
    ((entryUpdate fx src ts thr alive hv aq e n).nextHop = n.nextHop ∨
     (entryUpdate fx src ts thr alive hv aq e n).nextHop = src) := by
  have h := entryRoute_dest_nextHop fx src ts thr alive hv aq e n
  have hd : ∀ m : Node, (entryCaps src e m).dest = m.dest := by
    intro m; unfold entryCaps; split <;> rfl
  unfold entryUpdate
  simp only
  split
  · split
    · simp only [hd, entryCaps_nextHop]; exact h
    · simp only [hd, entryCaps_nextHop]; exact h
  · simp only [hd, entryCaps_nextHop]; exact h

theorem processEntry_self (fx : Bool) (t : Table) (src : Addr) (ts : UInt32) (maxHops slq : UInt8)
    (e : Entry) :
    (t.processEntry fx src ts maxHops slq e).self = t.self ∧
    (t.processEntry fx src ts maxHops slq e).maxNodes = t.maxNodes := by
  unfold Table.processEntry
  simp only
  split
  · simp
  · split
    · simp
    · split
      · split <;> simp
      · split
        · simp
        · split
          · split
            · exact removeOldest_self fx ts src t
            · simp [(removeOldest_self fx ts src t).1, (removeOldest_self fx ts src t).2]
          · split <;> simp

theorem processEntry_noSelf (fx : Bool) (t : Table) (src : Addr) (ts : UInt32) (maxHops slq : UInt8)
    (e : Entry) (hsrc : src ≠ t.self) (h : t.noSelf) :
    (t.processEntry fx src ts maxHops slq e).noSelf := by
  unfold Table.noSelf
  have hself := (processEntry_self fx t src ts maxHops slq e).1
  rw [hself]
  unfold Table.processEntry
  simp only
  split
  · exact h
  · rename_i hd
    split
    · exact h
    · split
      · split
        · intro n hn
          rcases modFirst_mem _ _ _ _ hn with h1 | ⟨m, hm, rfl⟩
          · exact h n h1
          · have := h m hm
            split <;> simpa using this
        · exact h
      · split
        · intro n hn
          rcases modFirst_mem _ _ _ _ hn with h1 | ⟨m, hm, rfl⟩
          · exact h n h1
          · have hm' := h m hm
            have hu := fun alive => entryUpdate_dest_nextHop fx src ts t.reactivationThreshold
              alive (e.hop + 1) (min e.q slq) e m
            refine ⟨by rw [(hu _).1]; exact hm'.1, ?_⟩
            rcases (hu _).2 with h2 | h2
            · rw [h2]; exact hm'.2
            · rw [h2]; exact hsrc
        · split
          · split
            · intro n hn; exact h n (removeOldest_mem _ _ _ _ _ hn)
            · intro n hn
              simp only [List.mem_append, List.mem_singleton] at hn
              rcases hn with h1 | rfl
              · exact h n (removeOldest_mem _ _ _ _ _ h1)
              · simp only [Bool.or_eq_true, beq_iff_eq, not_or] at hd
                exact ⟨hd.1, hsrc⟩
          · split
            · intro n hn; exact h n hn
            · intro n hn
              simp only [List.mem_append, List.mem_singleton] at hn
              rcases hn with h1 | rfl
              · exact h n h1
              · simp only [Bool.or_eq_true, beq_iff_eq, not_or] at hd
                exact ⟨hd.1, hsrc⟩

theorem handleSource_self (fx : Bool) (t : Table) (src : Addr) (ts : UInt32) (llq c sl a : UInt8) :
    (t.handleSource fx src ts llq c sl a).self = t.self ∧
    (t.handleSource fx src ts llq c sl a).maxNodes = t.maxNodes := by
  unfold Table.handleSource
  split
  · simp
  · simp only
    have h := removeOldest_self fx ts src t
    split <;> split <;> simp [h.1, h.2]

theorem handleSource_noSelf (fx : Bool) (t : Table) (src : Addr) (ts : UInt32) (llq c sl a : UInt8)
    (hsrc : src ≠ t.self) (h : t.noSelf) : (t.handleSource fx src ts llq c sl a).noSelf := by
  unfold Table.noSelf
  rw [(handleSource_self fx t src ts llq c sl a).1]
  unfold Table.handleSource
  split
  · intro n hn
    rcases modFirst_mem _ _ _ _ hn with h1 | ⟨m, hm, rfl⟩
    · exact h n h1
    · obtain ⟨hd, hnh⟩ := h m hm
      dsimp only
      refine ⟨?_, ?_⟩ <;> (repeat' split) <;> first | exact hd | exact hnh | exact hsrc
  · simp only
    have hmem := removeOldest_mem fx ts src t
    split <;> split
    all_goals
      intro n hn
      first
        | exact h n (hmem n hn)
        | exact h n hn
        | (simp only [List.mem_append, List.mem_singleton] at hn
           rcases hn with h1 | rfl
           · first | exact h n (hmem n h1) | exact h n h1
           · exact ⟨hsrc, hsrc⟩)

/-- For the firmware and for the repaired version: if the frame does not
    carry the node's own address as source, processing a routing table never
    creates an entry for the node itself nor a route whose next hop is the
    node itself. The entries may hold any values (malformed frames included). -/
theorem process_noSelf (fx : Bool) (t : Table) (src : Addr) (entries : List Entry) (ts : UInt32)
    (llq maxHops c sl a : UInt8) (hsrc : src ≠ t.self) (h : t.noSelf) :
    (t.process fx src entries ts llq maxHops c sl a).noSelf := by
  unfold Table.process
  extract_lets t1 slq t2
  have h1s : t1.self = t.self := (handleSource_self fx t src ts llq c sl a).1
  have h1 : t1.noSelf := handleSource_noSelf fx t src ts llq c sl a hsrc h
  have h2 : t2.noSelf := by
    intro n hn
    simp only [t2, List.mem_map] at hn
    obtain ⟨m, hm, rfl⟩ := hn
    have := h1 m hm
    split <;> exact this
  have h2s : t2.self = t.self := h1s
  have key : ∀ (es : List Entry) (acc : Table), acc.self = t.self → acc.noSelf →
      (es.foldl (fun acc e => acc.processEntry fx src ts maxHops slq e) acc).noSelf := by
    intro es
    induction es with
    | nil => intro acc _ ha; exact ha
    | cons e es ih =>
      intro acc hs ha
      simp only [List.foldl_cons]
      apply ih
      · rw [(processEntry_self fx acc src ts maxHops slq e).1]; exact hs
      · exact processEntry_noSelf fx acc src ts maxHops slq e (by rw [hs]; exact hsrc) ha
  split
  · exact h2
  · split
    · exact h2
    · exact key entries t2 h2s h2

/-- FRAGILE. The hypothesis `src ≠ self` is needed: the routing table itself
    does not check it. A frame whose source is the node's own address (a
    duplicate address or a forged frame) makes the node its own neighbour. -/
theorem fragile_own_address_as_source :
    let t : Table := { self := 9 }
    (getNode (t.process false 9 [] 1000 0 5 0 0 1).nodes 9).map (fun n => (n.nextHop, n.hop, n.active))
      = some (9, 1, true) := by decide

/-! ## Capacity -/

/-- The table holds at most `max_nodes_` nodes (0 means no limit). -/
def Table.withinCap (t : Table) : Prop := t.maxNodes > 0 → t.nodes.length ≤ t.maxNodes

theorem processEntry_withinCap (fx : Bool) (t : Table) (src : Addr) (ts : UInt32) (maxHops slq : UInt8)
    (e : Entry) (h : t.withinCap) : (t.processEntry fx src ts maxHops slq e).withinCap := by
  unfold Table.withinCap
  rw [(processEntry_self fx t src ts maxHops slq e).2]
  intro hpos
  have hcap := h hpos
  unfold Table.processEntry
  simp only
  split
  · exact hcap
  · split
    · exact hcap
    · split
      · split
        · simp only [modFirst_length]; exact hcap
        · exact hcap
      · split
        · simp only [modFirst_length]; exact hcap
        · split
          · rename_i hex
            have hle := removeOldest_length_le fx ts src t
            split
            · omega
            · rename_i hok
              have := removeOldest_length_ok fx ts src t (by simpa using hok)
              simp only [List.length_append, List.length_singleton]; omega
          · rename_i hex
            split
            · exact hcap
            · simp only [List.length_append, List.length_singleton]
              simp only [Table.wouldExceed, Bool.and_eq_true, decide_eq_true_eq, not_and, Nat.not_le] at hex
              have := hex hpos
              omega

theorem handleSource_withinCap (fx : Bool) (t : Table) (src : Addr) (ts : UInt32) (llq c sl a : UInt8)
    (h : t.withinCap) : (t.handleSource fx src ts llq c sl a).withinCap := by
  unfold Table.withinCap
  rw [(handleSource_self fx t src ts llq c sl a).2]
  intro hpos
  have hcap := h hpos
  unfold Table.handleSource
  split
  · simp only [modFirst_length]; exact hcap
  · simp only
    have hle := removeOldest_length_le fx ts src t
    have hs := removeOldest_self fx ts src t
    split
    · split
      · rename_i hne
        simp only [Table.wouldExceed, hs.2, Bool.not_eq_true', Bool.and_eq_false_iff,
          decide_eq_false_iff_not, Nat.not_lt, Nat.not_le] at hne
        simp only [List.length_append, List.length_singleton]; omega
      · omega
    · split
      · rename_i hne
        simp only [Table.wouldExceed, Bool.not_eq_true', Bool.and_eq_false_iff,
          decide_eq_false_iff_not, Nat.not_lt, Nat.not_le] at hne
        simp only [List.length_append, List.length_singleton]; omega
      · exact hcap

/-- For the firmware and for the repaired version: processing a routing
    table, with any entries, never leaves more than `max_nodes_` nodes in the
    table. -/
theorem process_withinCap (fx : Bool) (t : Table) (src : Addr) (entries : List Entry) (ts : UInt32)
    (llq maxHops c sl a : UInt8) (h : t.withinCap) :
    (t.process fx src entries ts llq maxHops c sl a).withinCap := by
  unfold Table.process
  extract_lets t1 slq t2
  have h1 : t1.withinCap := handleSource_withinCap fx t src ts llq c sl a h
  have h2 : t2.withinCap := by
    intro hpos
    simp only [t2, List.length_map]
    exact h1 hpos
  have key : ∀ (es : List Entry) (acc : Table), acc.withinCap →
      (es.foldl (fun acc e => acc.processEntry fx src ts maxHops slq e) acc).withinCap := by
    intro es
    induction es with
    | nil => intro acc ha; exact ha
    | cons e es ih =>
      intro acc ha
      simp only [List.foldl_cons]
      exact ih _ (processEntry_withinCap fx acc src ts maxHops slq e ha)
  split
  · exact h2
  · split
    · exact h2
    · exact key entries t2 h2

end LoRaMesher.Routing
