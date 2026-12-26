/-
  LoRaMesher.Liveness.Starvation
  The protocol task and its state timers.

  The protocol task (lora_mesh_protocol.cpp:1020-1251) waits on its
  notification queue for at most `QUEUE_WAIT_TIMEOUT_MS` (100 ms,
  lora_mesh_protocol.hpp:825). The handlers of the state timers
  (`PerformDiscovery`, `PerformJoining`, the restart of discovery from
  FAULT_RECOVERY) run in the branch taken when that wait times out
  (lines 1193-1244). A notification that arrives first takes the other branch
  and the wait starts again. `STATE_TIMEOUT` (line 1091) would run the same
  handlers, and no code sends it.

  This file models that loop with one periodic source of notifications, the
  slot transition (lora_mesh_protocol.cpp:238-244, one per slot), and shows
  when the time-out branch is never taken. Times are milliseconds (`Nat`).
  The model has one task and no pre-emption: it is a reading of the loop, it
  is no model of FreeRTOS.
-/
import LoRaMesher.Liveness.Local

namespace LoRaMesher.Liveness

/-- State of the loop: `t` is the time at which the task starts to wait,
    `j` is the number of the next notification not yet consumed. Notification
    `j` arrives at `j * p`. -/
structure Loop where
  t : Nat
  j : Nat
  deriving DecidableEq, Repr

/-- One turn of the loop. `w` is the wait limit, `p` the period of the
    notifications, `d` the time the task spends on one notification. The
    result says whether the time-out branch ran. A notification that arrives
    exactly when the wait ends is counted as a time-out, the case most
    favourable to the firmware. -/
def turn (w p d : Nat) (s : Loop) : Bool × Loop :=
  if s.j * p < s.t + w then (false, { t := max s.t (s.j * p) + d, j := s.j + 1 })
  else (true, { t := s.t + w, j := s.j })

def turns (w p d : Nat) : Nat → Loop → Loop
  | 0, s => s
  | k + 1, s => turns w p d k (turn w p d s).2

/-- The next notification arrives before the current wait can end. -/
def Ahead (w p : Nat) (s : Loop) : Prop := s.j * p < s.t + w

theorem ahead_turn (w p d : Nat) (h : p < w + d) (s : Loop) (hs : Ahead w p s) :
    (turn w p d s).1 = false ∧ Ahead w p (turn w p d s).2 := by
  unfold Ahead at hs ⊢
  unfold turn
  simp only [hs, ite_true, true_and]
  rw [Nat.succ_mul]
  have := Nat.le_max_right s.t (s.j * p)
  omega

theorem ahead_turns (w p d : Nat) (h : p < w + d) (k : Nat) (s : Loop) (hs : Ahead w p s) :
    Ahead w p (turns w p d k s) := by
  induction k generalizing s with
  | zero => exact hs
  | succ k ih => exact ih _ (ahead_turn w p d h s hs).2

/-- Starvation of the state timers. When the notification period is at most
    the wait limit and handling a notification takes any time at all
    (`p < w + d`), the time-out branch never runs again, on no turn of the
    loop. With `w = 100` this is every slot duration of 100 ms or less. The
    discovery timeout, the join timeout and the restart of discovery from
    FAULT_RECOVERY then never happen. The election backoff and the election
    window are checked from the slot path too
    (network_service.cpp:3567, lora_mesh_protocol.cpp:1346) and are not
    affected. -/
theorem risk_state_timeout_starved (w p d : Nat) (h : p < w + d) (s : Loop) (hs : Ahead w p s)
    (k : Nat) : (turn w p d (turns w p d k s)).1 = false :=
  (ahead_turn w p d h _ (ahead_turns w p d h k s hs)).1

/-- The smallest slot the firmware computes for itself is 100 ms
    (`CalculateMinSlotDuration`, network_service.cpp:1762-1776, with a guard
    time of 0 and a time on air of 1 to 50 ms). With 1 ms of handling per
    slot the time-out branch is starved from the first slot on. -/
theorem risk_state_timeout_starved_at_100ms (k : Nat) :
    (turn 100 100 1 (turns 100 100 1 k { t := 1, j := 1 })).1 = false :=
  risk_state_timeout_starved 100 100 1 (by decide) _ (by unfold Ahead; decide) k

/-- A slot longer than the wait limit plus the handling time does not
    starve the timers: the wait that starts after a notification ends before
    the next one. Default radio settings give slots of 150 ms and more. -/
theorem slow_slots_do_not_starve (w p d : Nat) (h : w + d ≤ p) (j t : Nat) (ht : t ≤ j * p) :
    let s1 := (turn w p d { t := t, j := j }).2
    (turn w p d s1).1 = true ∨ (turn w p d { t := t, j := j }).1 = true := by
  simp only [turn]
  by_cases h1 : j * p < t + w
  · left
    simp only [h1, ite_true]
    have hmax : max t (j * p) = j * p := Nat.max_eq_right ht
    rw [hmax, Nat.succ_mul]
    have : ¬ (j * p + p < j * p + d + w) := by omega
    simp [this]
  · right; simp [h1]

/-! ### Fixed variant: check the deadline on every turn -/

/-- Time at the start of each turn grows by at least one millisecond per
    turn when the wait limit and the handling time are positive. -/
theorem turns_time_grows (w p d : Nat) (hw : 0 < w) (hd : 0 < d) (k : Nat) (s : Loop) :
    s.t + k ≤ (turns w p d k s).t := by
  induction k generalizing s with
  | zero => simp [turns]
  | succ k ih =>
    simp only [turns]
    have h1 := ih (turn w p d s).2
    have h2 : s.t + 1 ≤ (turn w p d s).2.t := by
      unfold turn; split
      · have := Nat.le_max_left s.t (s.j * p); simp only; omega
      · simp only; omega
    omega

/-- With the state timers checked on every turn of the loop, in both
    branches, any deadline is seen: some turn starts at or after it. -/
theorem fixed_state_timeout_checked_each_turn (w p d : Nat) (hw : 0 < w) (hd : 0 < d) (s : Loop)
    (deadline : Nat) : ∃ k, deadline ≤ (turns w p d k s).t :=
  ⟨deadline, by have := turns_time_grows w p d hw hd deadline s; omega⟩

end LoRaMesher.Liveness
