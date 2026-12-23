/-
  LoRaMesher.Routing.Table
  Eviction at capacity, cleanup, and the invariants of the table.
-/
import LoRaMesher.Routing.Props

namespace LoRaMesher.Routing

/-! ## Eviction (DV:1261-1290 `RemoveOldestNode`) -/

/-- DEFECT. `RemoveOldestNode` compares raw `last_seen` values. After the
    millisecond counter wraps (49.7 days of uptime) the entries seen after
    the wrap have small values and are taken for the oldest. Here the time is
    5000 ms after the wrap. Node 1 was seen 136 s ago, node 3 about 9 s ago,
    node 2 one second ago. The firmware evicts node 2, the freshest. -/
theorem defect_evicts_freshest_after_wrap :
    let t : Table := { self := 9, maxNodes := 3, nodes :=
      [ { dest := 1, nextHop := 1, hop := 1, active := true, lastSeen := 0xFFFE0000 },
        { dest := 2, nextHop := 2, hop := 1, active := true, lastSeen := 4000 },
        { dest := 3, nextHop := 3, hop := 1, active := true, lastSeen := 0xFFFFF000 } ] }
    (t.removeOldest false 5000 0).1.nodes.map (·.dest) = [1, 3] := by decide

/-- The repaired eviction compares ages `now - last_seen` and evicts node 1. -/
theorem fixed_evicts_freshest_after_wrap :
    let t : Table := { self := 9, maxNodes := 3, nodes :=
      [ { dest := 1, nextHop := 1, hop := 1, active := true, lastSeen := 0xFFFE0000 },
        { dest := 2, nextHop := 2, hop := 1, active := true, lastSeen := 4000 },
        { dest := 3, nextHop := 3, hop := 1, active := true, lastSeen := 0xFFFFF000 } ] }
    (t.removeOldest true 5000 0).1.nodes.map (·.dest) = [2, 3] := by decide

/-- The repaired choice, for every table: the evicted node is in the table,
    is not the network manager, is not the protected address, and no other
    candidate is older (ages are differences modulo 2^32). -/
theorem oldestFixed_spec (now : UInt32) (protect : Addr) :
    ∀ (l : List Node) (m : Node), oldestFixed now protect l = some m →
      m ∈ l ∧ m.isNM = false ∧ m.dest ≠ protect ∧
      ∀ n ∈ l, n.isNM = false → n.dest ≠ protect → now - n.lastSeen ≤ now - m.lastSeen := by
  intro l
  induction l with
  | nil => intro m h; simp [oldestFixed] at h
  | cons x xs ih =>
    intro m h
    unfold oldestFixed at h
    cases hrec : oldestFixed now protect xs with
    | none =>
      rw [hrec] at h
      simp only at h
      by_cases hc : (!x.isNM && x.dest != protect) = true
      · simp only [hc, ↓reduceIte, Option.some.injEq] at h
        subst h
        have hnm : x.isNM = false := by simp at hc; exact hc.1
        have hd : x.dest ≠ protect := by simp at hc; exact hc.2
        refine ⟨by simp, hnm, hd, ?_⟩
        intro n hn hnnm hnd
        rcases List.mem_cons.mp hn with rfl | hin
        · exact UInt32.le_refl _
        · -- no candidate in the tail
          exfalso
          clear ih hc hnm hd hn
          induction xs with
          | nil => simp at hin
          | cons y ys ih2 =>
            unfold oldestFixed at hrec
            cases hr2 : oldestFixed now protect ys with
            | none =>
              rw [hr2] at hrec; simp only at hrec
              rcases List.mem_cons.mp hin with rfl | hin2
              · simp [hnnm, hnd] at hrec
              · exact ih2 hr2 hin2
            | some z =>
              rw [hr2] at hrec; simp only at hrec
              split at hrec <;> simp at hrec
      · simp [hc] at h
    | some z =>
      rw [hrec] at h
      simp only at h
      obtain ⟨hz1, hz2, hz3, hz4⟩ := ih z hrec
      by_cases hc : (!x.isNM && x.dest != protect && decide (now - x.lastSeen ≥ now - z.lastSeen)) = true
      · simp only [hc, ↓reduceIte, Option.some.injEq] at h
        subst h
        simp only [Bool.and_eq_true, Bool.not_eq_eq_eq_not, Bool.not_true, bne_iff_ne, ne_eq,
          decide_eq_true_eq] at hc
        refine ⟨by simp, hc.1.1, hc.1.2, ?_⟩
        intro n hn hnnm hnd
        rcases List.mem_cons.mp hn with rfl | hin
        · exact UInt32.le_refl _
        · exact UInt32.le_trans (hz4 n hin hnnm hnd) hc.2
      · simp only [hc, Bool.false_eq_true, ↓reduceIte, Option.some.injEq] at h
        subst h
        refine ⟨by simp [hz1], hz2, hz3, ?_⟩
        intro n hn hnnm hnd
        rcases List.mem_cons.mp hn with rfl | hin
        · simp only [Bool.and_eq_true, Bool.not_eq_eq_eq_not, Bool.not_true, bne_iff_ne, ne_eq,
            decide_eq_true_eq, not_and] at hc
          have := hc ⟨hnnm, hnd⟩
          exact UInt32.le_of_lt (UInt32.not_le.mp this)
        · exact hz4 n hin hnnm hnd

/-- DEFECT. A full table (3 nodes) holds neighbour 1 and two routes through
    it. Neighbour 1 sends a table that lists the two known destinations and a
    new one (4). Every entry now has the same `last_seen`, the first in table
    order is neighbour 1 itself, and the firmware evicts it to make room. The
    new route to 4 goes through a neighbour that is no longer in the table. -/
theorem defect_evicts_source_of_message :
    let t : Table := { self := 9, maxNodes := 3, nodes :=
      [ { dest := 1, nextHop := 1, hop := 1, q := 200, active := true, lastSeen := 1000,
          stats := { received := 5, expected := 5, remoteQ := 200 } },
        { dest := 2, nextHop := 1, hop := 2, q := 200, active := true, lastSeen := 1000 },
        { dest := 3, nextHop := 1, hop := 2, q := 200, active := true, lastSeen := 1000 } ] }
    let es : List Entry :=
      [ { dest := 2, hop := 1, q := 200, nextHop := 2 }, { dest := 3, hop := 1, q := 200, nextHop := 3 },
        { dest := 4, hop := 1, q := 200, nextHop := 4 } ]
    let r := t.process false 1 es 2000 200 5 0 0 1
    getNode r.nodes 1 = none ∧ (getNode r.nodes 4).map (fun n => (n.nextHop, n.hop, n.active)) = some (1, 2, true) := by
  decide

/-- The repaired eviction never removes the source of the message. -/
theorem fixed_evicts_source_of_message :
    let t : Table := { self := 9, maxNodes := 3, nodes :=
      [ { dest := 1, nextHop := 1, hop := 1, q := 200, active := true, lastSeen := 1000,
          stats := { received := 5, expected := 5, remoteQ := 200 } },
        { dest := 2, nextHop := 1, hop := 2, q := 200, active := true, lastSeen := 1000 },
        { dest := 3, nextHop := 1, hop := 2, q := 200, active := true, lastSeen := 1000 } ] }
    let es : List Entry :=
      [ { dest := 2, hop := 1, q := 200, nextHop := 2 }, { dest := 3, hop := 1, q := 200, nextHop := 3 },
        { dest := 4, hop := 1, q := 200, nextHop := 4 } ]
    let r := t.process true 1 es 2000 200 5 0 0 1
    (getNode r.nodes 1).map (fun n => (n.nextHop, n.hop, n.active)) = some (1, 1, true) ∧
    (getNode r.nodes 4).map (fun n => (n.nextHop, n.hop, n.active)) = some (1, 2, true) := by
  decide

/-! ## Cleanup (DV:333-375 `RemoveInactiveNodes`) -/

/-- DEFECT. Neighbour 1 was last heard 181 s ago and has missed 9 tables.
    Destination 2 is reached through it and was mentioned 31 s ago. The
    cleanup (route timeout 180 s) marks neighbour 1 inactive and leaves the
    route to 2 active through it. At the next superframe the tenth miss does
    not trigger the cascade of `UpdateLinkStatistics`, which runs only for
    active neighbours (DV:755). Traffic for 2 is still sent to neighbour 1. -/
theorem defect_timeout_without_cascade :
    let t : Table := { self := 9, nodes :=
      [ { dest := 1, nextHop := 1, hop := 1, q := 200, active := true, lastSeen := 0,
          stats := { received := 5, expected := 14, consecutiveMissed := 9 } },
        { dest := 2, nextHop := 1, hop := 2, q := 200, active := true, lastSeen := 150000 } ] }
    let r := (t.removeInactive false 181000 180000 300000).updateLinkStatistics
    (getNode r.nodes 1).map (·.active) = some false ∧
    (getNode r.nodes 2).map (fun n => (n.nextHop, n.active)) = some (1, true) ∧
    r.findNextHop 2 = 1 := by decide

/-- With the repair the route through the timed-out neighbour is marked
    inactive in the same cleanup. -/
theorem fixed_timeout_without_cascade :
    let t : Table := { self := 9, nodes :=
      [ { dest := 1, nextHop := 1, hop := 1, q := 200, active := true, lastSeen := 0,
          stats := { received := 5, expected := 14, consecutiveMissed := 9 } },
        { dest := 2, nextHop := 1, hop := 2, q := 200, active := true, lastSeen := 150000 } ] }
    let r := t.removeInactive true 181000 180000 300000
    (getNode r.nodes 2).map (·.active) = some false ∧ r.findNextHop 2 = 0 := by decide

/-- Aging bound: an entry that is not refreshed is inactive after the route
    timeout and gone after the node timeout, also across the 32-bit wrap. -/
theorem aging_removes_unrefreshed (fx : Bool) (t : Table) (e routeTimeout nodeTimeout : UInt32)
    (n : Node) (hn : n ∈ (t.removeInactive fx (n.lastSeen + e) routeTimeout nodeTimeout).nodes) :
    ¬ e > nodeTimeout := by
  unfold Table.removeInactive at hn
  simp only [List.mem_filter] at hn
  have h2 := hn.2
  rw [isExpired_wrap_correct] at h2
  simpa using h2

end LoRaMesher.Routing
