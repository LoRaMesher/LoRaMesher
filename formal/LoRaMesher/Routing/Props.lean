/-
  LoRaMesher.Routing.Props
  General properties of the entries loop, of eviction, of the cleanup and of
  the table invariants, with the defects they expose.
-/
import LoRaMesher.Routing.Arith

namespace LoRaMesher.Routing

/-! ## The entries loop on an existing node (DV:1027-1140) -/

theorem entryCaps_active (src : Addr) (e : Entry) (n : Node) : (entryCaps src e n).active = n.active := by
  unfold entryCaps; split <;> rfl
theorem entryCaps_nextHop (src : Addr) (e : Entry) (n : Node) : (entryCaps src e n).nextHop = n.nextHop := by
  unfold entryCaps; split <;> rfl
theorem entryCaps_hop (src : Addr) (e : Entry) (n : Node) : (entryCaps src e n).hop = n.hop := by
  unfold entryCaps; split <;> rfl
theorem entryCaps_q (src : Addr) (e : Entry) (n : Node) : (entryCaps src e n).q = n.q := by
  unfold entryCaps; split <;> rfl
theorem entryCaps_lastSeen (src : Addr) (e : Entry) (n : Node) : (entryCaps src e n).lastSeen = n.lastSeen := by
  unfold entryCaps; split <;> rfl

/-- What the repaired route decision can do to a node: take the advertised
    route through the source, leave the node untouched, or leave it inactive. -/
theorem entryRoute_fixed_cases (src : Addr) (ts : UInt32) (thr : UInt8) (alive : Bool)
    (hv aq : UInt8) (e : Entry) (n : Node) :
    let r := entryRoute true src ts thr alive hv aq e n
    (r.nextHop = src ∧ r.hop = hv ∧ r.q = aq ∧ r.active = true) ∨
    (r = n ∧ (n.active = true → n.nextHop ≠ src)) ∨
    (r.active = false ∧ n.active = false) := by
  intro r
  show (r.nextHop = src ∧ r.hop = hv ∧ r.q = aq ∧ r.active = true) ∨
    (r = n ∧ (n.active = true → n.nextHop ≠ src)) ∨ (r.active = false ∧ n.active = false)
  have hr : r = entryRoute true src ts thr alive hv aq e n := rfl
  unfold entryRoute at hr
  cases ha : n.active
  · -- inactive
    simp only [ha, Bool.not_false, Bool.true_and, ↓reduceIte, Bool.true_or] at hr
    by_cases hle : hv ≤ n.hop
    · simp only [hle, decide_true, Bool.not_true, Bool.false_eq_true, ↓reduceIte] at hr
      left; rw [hr]; split <;> simp [Node.updateRouteInfo]
    · simp only [hle, decide_false, Bool.not_false, ↓reduceIte] at hr
      by_cases hth : n.stats.recovery + 1 ≥ thr
      · simp only [hth, ↓reduceIte] at hr
        left; rw [hr]; simp [Node.updateRouteInfo]
      · simp only [hth, ↓reduceIte] at hr
        right; right; rw [hr]; simp
  · -- active
    simp only [ha, Bool.not_true, Bool.false_and, Bool.false_eq_true, ↓reduceIte, Bool.true_and] at hr
    by_cases hs : (n.nextHop == src || isBetterRoute true hv aq true n.hop n.q) = true
    · simp only [hs, ↓reduceIte] at hr
      left; rw [hr]; split <;> simp [Node.updateRouteInfo]
    · simp only [hs, Bool.false_eq_true, ↓reduceIte] at hr
      right; left; refine ⟨hr, ?_⟩
      intro _ hc
      apply hs; simp [hc]

/-- DEFECT (cause of the ghost route). In the firmware every advertisement
    that mentions a destination refreshes its `last_seen`, whoever sends it
    and whether or not the route changes. -/
theorem defect_rumour_refreshes_last_seen (src : Addr) (ts : UInt32) (thr : UInt8) (alive : Bool)
    (hv aq : UInt8) (e : Entry) (n : Node) :
    (entryUpdate false src ts thr alive hv aq e n).lastSeen = ts := by
  simp [entryUpdate]

/-- DEFECT (cause of the permanent loop). Node 9 holds an active route to a
    destination through neighbour 1 with 2 hops. Neighbour 1 now advertises
    the destination with 4 hops, so the real distance through 1 is 5. The
    firmware keeps 2 hops through 1 and marks the route as just seen. -/
theorem defect_worse_metric_from_next_hop_ignored :
    let n : Node := { dest := 7, nextHop := 1, hop := 2, q := 200, active := true, lastSeen := 0 }
    let r := entryUpdate false 1 5000 2 true 5 200 { dest := 7, hop := 4, q := 200, nextHop := 3 } n
    r.nextHop = 1 ∧ r.hop = 2 ∧ r.active = true ∧ r.lastSeen = 5000 := by decide

/-- What the repaired processing of one entry can do to a node: the node
    ends with the advertised route through the source, or it is an active
    route through someone else that was not touched (same next hop, hops and
    `last_seen`), or it was inactive and stays inactive. -/
theorem entryUpdate_fixed_cases (src : Addr) (ts : UInt32) (thr : UInt8) (alive : Bool)
    (hv aq : UInt8) (e : Entry) (n : Node) :
    let u := entryUpdate true src ts thr alive hv aq e n
    (u.nextHop = src ∧ u.hop = hv ∧ u.q = aq ∧ u.active = true) ∨
    (u.nextHop ≠ src ∧ u.active = true ∧ n.active = true ∧ u.lastSeen = n.lastSeen ∧
      u.nextHop = n.nextHop ∧ u.hop = n.hop) ∨
    (u.active = false ∧ n.active = false) := by
  intro u
  have hu : u = (if (entryCaps src e (entryRoute true src ts thr alive hv aq e n)).nextHop == src then
        { entryCaps src e (entryRoute true src ts thr alive hv aq e n) with lastSeen := ts }
      else entryCaps src e (entryRoute true src ts thr alive hv aq e n)) := by
    simp [u, entryUpdate]
  have hc := entryRoute_fixed_cases src ts thr alive hv aq e n
  simp only at hc
  rcases hc with ⟨h1, h2, h3, h4⟩ | ⟨h1, h2⟩ | ⟨h1, h2⟩
  · left
    have : (entryCaps src e (entryRoute true src ts thr alive hv aq e n)).nextHop = src := by
      rw [entryCaps_nextHop]; exact h1
    rw [hu]; simp [this, entryCaps_hop, entryCaps_q, entryCaps_active, h2, h3, h4]
  · cases ha : n.active
    · right; right
      refine ⟨?_, rfl⟩
      rw [hu]; split <;> simp [entryCaps_active, h1, ha]
    · right; left
      have hne : n.nextHop ≠ src := h2 ha
      have : ((entryCaps src e (entryRoute true src ts thr alive hv aq e n)).nextHop == src) = false := by
        rw [entryCaps_nextHop, h1]; simpa using hne
      rw [hu]; simp only [this, Bool.false_eq_true, ↓reduceIte]
      rw [entryCaps_nextHop, entryCaps_active, entryCaps_lastSeen, entryCaps_hop, h1]
      simp [hne, ha]
  · right; right
    refine ⟨?_, h2⟩
    rw [hu]; split <;> simp [entryCaps_active, h1]

/-- With the repair, after an entry from `src` is processed, an active route
    through `src` carries exactly the advertised hop count plus one and the
    advertised quality. In particular a worse advertisement from the current
    next hop is adopted. -/
theorem fixed_route_via_source_has_advertised_metric (src : Addr) (ts : UInt32) (thr : UInt8)
    (alive : Bool) (hv aq : UInt8) (e : Entry) (n : Node)
    (hact : (entryUpdate true src ts thr alive hv aq e n).active = true)
    (hvia : (entryUpdate true src ts thr alive hv aq e n).nextHop = src) :
    (entryUpdate true src ts thr alive hv aq e n).hop = hv ∧
    (entryUpdate true src ts thr alive hv aq e n).q = aq := by
  rcases entryUpdate_fixed_cases src ts thr alive hv aq e n with ⟨_, h2, h3, _⟩ | ⟨h1, _⟩ | ⟨h1, _⟩
  · exact ⟨h2, h3⟩
  · exact absurd hvia h1
  · rw [h1] at hact; exact absurd hact (by simp)

/-- With the repair, an active route whose `last_seen` was refreshed goes
    through the sender of the advertisement: third parties cannot keep a
    route alive. -/
theorem fixed_refresh_only_via_source (src : Addr) (ts : UInt32) (thr : UInt8)
    (alive : Bool) (hv aq : UInt8) (e : Entry) (n : Node)
    (hact : (entryUpdate true src ts thr alive hv aq e n).active = true)
    (hchg : (entryUpdate true src ts thr alive hv aq e n).lastSeen ≠ n.lastSeen) :
    (entryUpdate true src ts thr alive hv aq e n).nextHop = src := by
  rcases entryUpdate_fixed_cases src ts thr alive hv aq e n with ⟨h1, _⟩ | ⟨_, _, _, h4, _⟩ | ⟨h1, _⟩
  · exact h1
  · exact absurd h4 hchg
  · rw [h1] at hact; exact absurd hact (by simp)

/-- With the repair, a route that was inactive and is active afterwards goes
    through the sender with the advertised metric: no re-activation of an old
    route on hearsay. -/
theorem fixed_reactivation_only_via_source (src : Addr) (ts : UInt32) (thr : UInt8)
    (alive : Bool) (hv aq : UInt8) (e : Entry) (n : Node) (hin : n.active = false)
    (hact : (entryUpdate true src ts thr alive hv aq e n).active = true) :
    (entryUpdate true src ts thr alive hv aq e n).nextHop = src ∧
    (entryUpdate true src ts thr alive hv aq e n).hop = hv := by
  rcases entryUpdate_fixed_cases src ts thr alive hv aq e n with ⟨h1, h2, _⟩ | ⟨_, _, h3, _⟩ | ⟨h1, _⟩
  · exact ⟨h1, h2⟩
  · rw [hin] at h3; exact absurd h3 (by simp)
  · rw [h1] at hact; exact absurd hact (by simp)

/-- DEFECT. The firmware re-activates an inactive route with its old next
    hop and old hop count on the word of a third party: node 9 holds an
    inactive 2-hop route through 1, neighbour 3 advertises the destination
    twice with 5 hops, and the route through 1 with 2 hops is active again. -/
theorem defect_reactivation_on_hearsay :
    let n : Node := { dest := 7, nextHop := 1, hop := 2, q := 200, active := false }
    let e : Entry := { dest := 7, hop := 4, q := 200, nextHop := 8 }
    let r := entryUpdate false 3 6000 2 true 5 200 e (entryUpdate false 3 5000 2 true 5 200 e n)
    r.active = true ∧ r.nextHop = 1 ∧ r.hop = 2 := by decide

/-- The hop count installed through a source is strictly larger than the
    hop count the source advertised (no wrap), the local form of "the metric
    decreases along next hops". It holds for both versions at the moment of
    installation. Only the repaired version keeps it when the source later
    advertises a larger value (`fixed_route_via_source_has_advertised_metric`). -/
theorem installed_hop_exceeds_advertised (e : Entry) (h : ¬ e.hop ≥ 255) :
    e.hop.toNat < (e.hop + 1).toNat := by
  rw [hopViaSource_no_wrap e.hop h]; omega

end LoRaMesher.Routing
