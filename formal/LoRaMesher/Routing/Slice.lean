/-
  LoRaMesher.Routing.Slice
  Slicing of the table for broadcast (DV:430-508 `GetNextBroadcastSlice`).
-/
import LoRaMesher.Routing.Model

namespace LoRaMesher.Routing

/-! ## No read out of range, no slice above the budget -/

/-- DV:487, `priority[(cursor.priority + i) % priority.size()]` is reached
    only with a non-empty priority set, so the index is in range. -/
theorem priority_index_in_range (len c i : Nat) (h : 0 < len) : (c + i) % len < len :=
  Nat.mod_lt _ h

/-- DV:500-502, the window `[start, end)` copied from the normal set lies
    inside it, whatever the stored cursor is. -/
theorem normal_window_in_range (len cursorN nb : Nat) :
    let s := if cursorN ≥ len then 0 else cursorN
    let e := min (s + nb) len
    s ≤ e ∧ e ≤ len := by
  intro s e
  have hs : s ≤ len := by simp only [s]; split <;> omega
  simp only [e]; omega

theorem priorityPart_length (prio : List Entry) (hasNormal : Bool) (c m : Nat) :
    (priorityPart prio hasNormal c m).1.length ≤ m := by
  unfold priorityPart
  simp only
  generalize hpb : min (if hasNormal = true then min prio.length (m - 1) else prio.length) m = pb
  have hpbm : pb ≤ m := by rw [← hpb]; exact Nat.min_le_right _ _
  by_cases h0 : pb > 0
  · simp only [h0, ↓reduceIte]
    by_cases h1 : prio.length ≤ pb
    · simp only [h1, ↓reduceIte]; omega
    · simp only [h1, ↓reduceIte, List.length_map, List.length_range]; exact hpbm
  · simp [h0]

theorem normalPart_length (normal : List Entry) (c nb : Nat) :
    (normalPart normal c nb).1.length ≤ nb := by
  unfold normalPart
  split
  · simp only [List.length_take, List.length_drop]; omega
  · simp

/-- A slice never holds more entries than the budget, so the frame built
    from it cannot exceed `max_entries` entries. -/
theorem slice_length_le (fx : Bool) (t : Table) (ex : Addr) (m : Nat) :
    (t.nextSlice fx ex m).2.length ≤ m := by
  unfold Table.nextSlice
  extract_lets adv single prio normal p n
  split
  · simp
  · have h1 : p.1.length ≤ m := priorityPart_length prio (!normal.isEmpty) t.cursorPriority m
    have h2 : n.1.length ≤ m - p.1.length := normalPart_length normal t.cursorNormal (m - p.1.length)
    simp only [List.length_append]
    omega

/-! ## The normal rotation covers every entry -/

/-- DV:497-503, the normal cursor after one slice, for a normal set of `n`
    entries and `b` places. -/
def normalCursorStep (n b c : Nat) : Nat :=
  let s := if c ≥ n then 0 else c
  let e := min (s + b) n
  if e ≥ n then 0 else e

/-- The cursor after `k` slices, starting from 0. -/
def normalCursorAfter (n b : Nat) : Nat → Nat
  | 0 => 0
  | k + 1 => normalCursorStep n b (normalCursorAfter n b k)

theorem normalPart_cursor (normal : List Entry) (c nb : Nat) (hne : normal ≠ []) (hnb : 0 < nb) :
    (normalPart normal c nb).2 = normalCursorStep normal.length nb c := by
  unfold normalPart normalCursorStep
  have : normal.isEmpty = false := by simpa using hne
  simp [this, hnb]

theorem normalCursorAfter_eq (n b : Nat) : ∀ k, k * b < n → normalCursorAfter n b k = k * b := by
  intro k
  induction k with
  | zero => intro _; simp [normalCursorAfter]
  | succ k ih =>
    intro h
    have hk : k * b < n := by
      have : k * b ≤ (k + 1) * b := Nat.mul_le_mul_right _ (by omega)
      omega
    have e : (k + 1) * b = k * b + b := by rw [Nat.succ_mul]
    simp only [normalCursorAfter, ih hk, normalCursorStep]
    have h1 : ¬ k * b ≥ n := by omega
    simp only [h1, ↓reduceIte]
    have h2 : min (k * b + b) n = k * b + b := by omega
    rw [h2]
    have h3 : ¬ k * b + b ≥ n := by omega
    simp only [h3, ↓reduceIte]; omega

/-- Coverage: with a table that does not change and a constant budget of
    `nb > 0` normal places, the entry at index `i` of the normal set is in
    the slice number `i / nb` (counted from the cursor at 0). Every normal
    entry is therefore broadcast once per rotation of
    `ceil(normal.length / nb)` slices. -/
theorem normal_rotation_covers (normal : List Entry) (nb i : Nat) (hnb : 0 < nb)
    (hi : i < normal.length) :
    normal[i] ∈ (normalPart normal (normalCursorAfter normal.length nb (i / nb)) nb).1 := by
  have hkb : i / nb * nb ≤ i := Nat.div_mul_le_self i nb
  have hlt : i < i / nb * nb + nb := by
    have := Nat.div_add_mod i nb
    have := Nat.mod_lt i hnb
    rw [Nat.mul_comm] at hkb ⊢
    omega
  rw [normalCursorAfter_eq _ _ _ (by omega)]
  unfold normalPart
  have hne : normal.isEmpty = false := by
    cases normal with
    | nil => simp at hi
    | cons _ _ => rfl
  have h1 : ¬ i / nb * nb ≥ normal.length := by omega
  simp only [hne, Bool.not_false, Bool.true_and, decide_eq_true_eq, hnb, ↓reduceIte, h1]
  apply List.mem_iff_getElem?.mpr
  refine ⟨i - i / nb * nb, ?_⟩
  rw [List.getElem?_take_of_lt (by omega), List.getElem?_drop]
  have : i / nb * nb + (i - i / nb * nb) = i := by omega
  rw [this]
  exact List.getElem?_eq_getElem hi

/-! ## Budget of one entry: priority entries are never sent -/

/-- With a budget of one entry and a non-empty normal set the priority part
    of the slice is empty, whatever the cursor. -/
theorem priorityPart_budget_one (prio : List Entry) (c : Nat) :
    (priorityPart prio true c 1).1 = [] := by
  simp [priorityPart]

/-- DEFECT. Table with a gateway (node 1, capabilities 0x01) and an ordinary
    node (2). With a slice capacity of one entry the firmware sends the
    ordinary node in every broadcast and the gateway in none: the first
    three slices are all `[2]`. PROTOCOL_SPEC.md 4.6 says priority entries
    are emitted in every slice. -/
theorem defect_priority_starved_budget_one :
    let t : Table := { self := 9, nodes :=
      [ { dest := 1, nextHop := 1, hop := 1, caps := 1, active := true },
        { dest := 2, nextHop := 2, hop := 1, active := true } ] }
    let r1 := t.nextSlice false 9 1
    let r2 := r1.1.notifyLocalBroadcast.nextSlice false 9 1
    let r3 := r2.1.notifyLocalBroadcast.nextSlice false 9 1
    r1.2.map (·.dest) = [2] ∧ r2.2.map (·.dest) = [2] ∧ r3.2.map (·.dest) = [2] := by decide

/-- With the repair the two routes alternate. -/
theorem fixed_priority_starved_budget_one :
    let t : Table := { self := 9, nodes :=
      [ { dest := 1, nextHop := 1, hop := 1, caps := 1, active := true },
        { dest := 2, nextHop := 2, hop := 1, active := true } ] }
    let r1 := t.nextSlice true 9 1
    let r2 := r1.1.notifyLocalBroadcast.nextSlice true 9 1
    let r3 := r2.1.notifyLocalBroadcast.nextSlice true 9 1
    r1.2.map (·.dest) = [1] ∧ r2.2.map (·.dest) = [2] ∧ r3.2.map (·.dest) = [1] := by decide

/-- With a budget of two or more, every slice holds a priority entry when
    there is one (the reservation of DV:468-470 leaves room). -/
theorem priorityPart_nonempty (prio : List Entry) (hasNormal : Bool) (c m : Nat)
    (hp : prio ≠ []) (hm : 2 ≤ m) : (priorityPart prio hasNormal c m).1 ≠ [] := by
  have hlen : 0 < prio.length := List.length_pos_iff.mpr hp
  unfold priorityPart
  simp only
  generalize hpb : min (if hasNormal = true then min prio.length (m - 1) else prio.length) m = pb
  have h0 : pb > 0 := by rw [← hpb]; split <;> omega
  simp only [h0, ↓reduceIte]
  by_cases h1 : prio.length ≤ pb
  · simp only [h1, ↓reduceIte]; exact hp
  · simp only [h1, ↓reduceIte]
    intro h
    have := congrArg List.length h
    simp only [List.length_map, List.length_range, List.length_nil] at this
    omega

end LoRaMesher.Routing
