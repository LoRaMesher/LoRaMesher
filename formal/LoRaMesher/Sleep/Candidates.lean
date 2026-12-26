/-
  LoRaMesher.Sleep.Candidates
  The candidate changes, as a count of receive time per superframe, with the
  gain of each one for every network size, and the risks of the candidates
  that were dropped.

  Candidates (flags of `Opt`):
    cut     idle cut-off: close a single-sender listening slot at `W` when no
            header was detected (control RX, data RX, sync slot 0)
    done    close on RX done: close such a slot when the owner's frame has
            been received
    syncTx  a member sleeps in its own SYNC_BEACON_TX slot around its beacon
    sel     selective control RX of `LoRaMesher.SlotOpt.Energy` (the control
            slot of a known, unheard node becomes SLEEP)
  The subslotted slots (the sync slot of the layer above, the discovery
  tail) keep their whole window in this count.
-/
import LoRaMesher.Sleep.Window
import LoRaMesher.Timing.Drift
import LoRaMesher.SlotOpt.Energy

namespace LoRaMesher.Sleep

open LoRaMesher.Slots LoRaMesher.SlotOpt

structure Opt where
  cut : Bool
  done : Bool
  syncTx : Bool
  sel : Bool
  deriving DecidableEq, Repr

/-- `L` latest start of a guarded frame in its slot, `D` clock offset the
    window allows for, `hdr` preamble and header time. -/
structure Cut where
  L : Nat
  D : Nat
  hdr : Nat
  deriving DecidableEq, Repr

/-- Receive time of a slot with no frame. -/
def Times.W (t : Times) (c : Cut) : Nat := min t.T (t.g + c.L + c.D + c.hdr)

/-- Upper bound of the receive time of a slot whose frame lasts `toa`. -/
def Times.busyWin (t : Times) (c : Cut) (toa : Nat) : Nat := min t.T (t.g + c.L + c.D + toa)

def emptyWin (o : Opt) (t : Times) (c : Cut) : Nat := if o.cut then t.W c else t.T

def busy (o : Opt) (t : Times) (c : Cut) (toa : Nat) : Nat :=
  if o.done then t.busyWin c toa else t.T

/-- Radio in receive per superframe with the chosen candidates, ms. -/
def rxAfterMs (o : Opt) (t : Times) (c : Cut) (n depth : Nat) (x : Node) : Nat :=
  (if x.hop = 0 then 0 else if x.hop = 1 then busy o t c t.toaB else emptyWin o t c + t.T)
  + (if x.hop = 0 then 0 else if o.syncTx then 0 else t.T - t.toaB)
  + x.heard * busy o t c t.toaR
  + (n - 1 - x.heard) * (if o.sel then 0 else emptyWin o t c)
  + x.rxFrames * busy o t c t.toaD
  + (2 * x.heard - x.rxFrames) * emptyWin o t c
  + 2 * (depth + 1) * t.T

def none : Opt := ⟨false, false, false, false⟩

theorem W_le (t : Times) (c : Cut) : t.W c ≤ t.T := Nat.min_le_left _ _
theorem busyWin_le (t : Times) (c : Cut) (toa : Nat) : t.busyWin c toa ≤ t.T := Nat.min_le_left _ _
theorem emptyWin_le (o : Opt) (t : Times) (c : Cut) : emptyWin o t c ≤ t.T := by
  unfold emptyWin; split
  · exact W_le t c
  · exact Nat.le_refl _
theorem busy_le (o : Opt) (t : Times) (c : Cut) (toa : Nat) : busy o t c toa ≤ t.T := by
  unfold busy; split
  · exact busyWin_le t c toa
  · exact Nat.le_refl _

private theorem mul_split (a T W : Nat) (h : W ≤ T) : a * T = a * W + a * (T - W) := by
  rw [← Nat.mul_add]; congr 1; omega

/-- With no candidate the count is today's count. -/
theorem after_none_is_today (t : Times) (c : Cut) (n depth : Nat) (x : Node)
    (hh : x.heard ≤ n - 1) (hf : x.rxFrames ≤ 2 * x.heard) :
    rxAfterMs none t c n depth x = rxTodayMs t n depth x := by
  have h1 : (n - 1) * t.T = x.heard * t.T + (n - 1 - x.heard) * t.T := by
    rw [← Nat.add_mul]; congr 1; omega
  have h3 : (2 * x.heard) * t.T = x.rxFrames * t.T + (2 * x.heard - x.rxFrames) * t.T := by
    rw [← Nat.add_mul]; congr 1; omega
  simp only [rxAfterMs, none, emptyWin, busy, rxTodayMs, listenSlots, syncRxSlots, Nat.add_mul,
    Bool.false_eq_true, ite_false]
  by_cases h0 : x.hop = 0
  · simp only [h0, ite_true]; omega
  · by_cases h1' : x.hop = 1
    · simp only [h1', ite_true]; simp; omega
    · simp only [h0, h1', ite_false]; omega

/-- Listening slots that carry no frame and have a single possible sender. -/
def emptySlots (n : Nat) (x : Node) : Nat :=
  (n - 1 - x.heard) + (2 * x.heard - x.rxFrames) + (if 2 ≤ x.hop then 1 else 0)

/-- GAIN of the idle cut-off, for every network size, depth, hop and
    neighbour count: each empty single-sender slot costs `W` where it costs
    the whole slot today. -/
theorem gain_idle_cutoff (t : Times) (c : Cut) (n depth : Nat) (x : Node)
    (hh : x.heard ≤ n - 1) (hf : x.rxFrames ≤ 2 * x.heard) :
    rxAfterMs ⟨true, false, false, false⟩ t c n depth x + emptySlots n x * (t.T - t.W c)
      = rxTodayMs t n depth x := by
  rw [← after_none_is_today t c n depth x hh hf]
  have hW := W_le t c
  have e1 := mul_split (n - 1 - x.heard) t.T (t.W c) hW
  have e2 := mul_split (2 * x.heard - x.rxFrames) t.T (t.W c) hW
  simp only [rxAfterMs, none, emptyWin, busy, emptySlots, Nat.add_mul, Bool.false_eq_true,
    ite_false, ite_true]
  by_cases h0 : x.hop = 0
  · simp only [h0, ite_true]; simp; omega
  · by_cases h1' : x.hop = 1
    · simp only [h1', ite_true]; simp; omega
    · have h2 : 2 ≤ x.hop := by omega
      simp only [h0, h1', h2, ite_false, ite_true]; omega

/-- GAIN of close on RX done: each slot with a frame costs at most
    `g + L + D + toa` where it costs the whole slot today. -/
theorem gain_close_on_done (t : Times) (c : Cut) (n depth : Nat) (x : Node)
    (hh : x.heard ≤ n - 1) (hf : x.rxFrames ≤ 2 * x.heard) :
    rxAfterMs ⟨false, true, false, false⟩ t c n depth x
        + x.heard * (t.T - t.busyWin c t.toaR) + x.rxFrames * (t.T - t.busyWin c t.toaD)
        + (if x.hop = 1 then t.T - t.busyWin c t.toaB else 0)
      = rxTodayMs t n depth x := by
  rw [← after_none_is_today t c n depth x hh hf]
  have e1 := mul_split x.heard t.T _ (busyWin_le t c t.toaR)
  have e2 := mul_split x.rxFrames t.T _ (busyWin_le t c t.toaD)
  have e3 := busyWin_le t c t.toaB
  simp only [rxAfterMs, none, emptyWin, busy, Bool.false_eq_true, ite_false, ite_true]
  by_cases h0 : x.hop = 0
  · simp only [h0, ite_true]; simp; omega
  · by_cases h1' : x.hop = 1
    · simp only [h1', ite_true]; simp; omega
    · simp only [h0, h1', ite_false]; omega

/-- GAIN of sleeping in the own SYNC_BEACON_TX slot: one slot minus the
    beacon, for every member. Nothing for the manager. -/
theorem gain_sync_tx_sleep (t : Times) (c : Cut) (n depth : Nat) (x : Node)
    (hh : x.heard ≤ n - 1) (hf : x.rxFrames ≤ 2 * x.heard) :
    rxAfterMs ⟨false, false, true, false⟩ t c n depth x
        + (if x.hop = 0 then 0 else t.T - t.toaB)
      = rxTodayMs t n depth x := by
  rw [← after_none_is_today t c n depth x hh hf]
  simp only [rxAfterMs, none, emptyWin, busy, Bool.false_eq_true, ite_false, ite_true]
  by_cases h0 : x.hop = 0
  · simp only [h0, ite_true]; omega
  · simp only [h0, ite_false]; omega

/-- No combination of the candidates listens longer than today. -/
theorem after_le_today (o : Opt) (t : Times) (c : Cut) (n depth : Nat) (x : Node)
    (hh : x.heard ≤ n - 1) (hf : x.rxFrames ≤ 2 * x.heard) :
    rxAfterMs o t c n depth x ≤ rxTodayMs t n depth x := by
  rw [← after_none_is_today t c n depth x hh hf]
  have a1 := Nat.mul_le_mul_left x.heard (busy_le o t c t.toaR)
  have a2 := Nat.mul_le_mul_left x.rxFrames (busy_le o t c t.toaD)
  have a3 := Nat.mul_le_mul_left (2 * x.heard - x.rxFrames) (emptyWin_le o t c)
  have a4 : (n - 1 - x.heard) * (if o.sel then 0 else emptyWin o t c)
      ≤ (n - 1 - x.heard) * t.T := by
    apply Nat.mul_le_mul_left
    split
    · exact Nat.zero_le _
    · exact emptyWin_le o t c
  have a5 := busy_le o t c t.toaB
  have a6 := emptyWin_le o t c
  have a7 : (if o.syncTx then 0 else t.T - t.toaB) ≤ t.T - t.toaB := by
    split
    · exact Nat.zero_le _
    · exact Nat.le_refl _
  simp only [rxAfterMs, none, emptyWin, busy, Bool.false_eq_true, ite_false] at *
  by_cases h0 : x.hop = 0
  · simp only [h0, ite_true] at *; omega
  · by_cases h1' : x.hop = 1
    · simp only [h1', ite_true] at *; simp at *; omega
    · simp only [h0, h1', ite_false] at *; omega

/-! ### Selective control RX and its full sweep -/

/-- Average receive time when one superframe in `k` is a full sweep (the
    firmware's table) and the others use selective control RX. -/
def sweepAvgMs (k rxSel rxFull : Nat) : Nat := ((k - 1) * rxSel + rxFull) / k

/-- The price of the sweep is inside the gain: the average lies between the
    selective count and today's. -/
theorem sweep_between (k rxSel rxFull : Nat) (hk : 0 < k) (h : rxSel ≤ rxFull) :
    rxSel ≤ sweepAvgMs k rxSel rxFull ∧ sweepAvgMs k rxSel rxFull ≤ rxFull := by
  unfold sweepAvgMs
  have e : (k - 1) * rxSel + rxSel = k * rxSel := by
    have : k = (k - 1) + 1 := by omega
    conv => rhs; rw [this, Nat.add_mul, Nat.one_mul]
  have e' : (k - 1) * rxFull + rxFull = k * rxFull := by
    have : k = (k - 1) + 1 := by omega
    conv => rhs; rw [this, Nat.add_mul, Nat.one_mul]
  have m := Nat.mul_le_mul_left (k - 1) h
  constructor
  · rw [Nat.le_div_iff_mul_le hk, Nat.mul_comm]; omega
  · apply Nat.div_le_of_le_mul; omega

/-! ### Dropped: listening to the sync beacon every k-th superframe -/

/-- Position of data slot `j` of control index `idx` in a network of depth
    `depth` whose control band has `n` slots (slot_scheduler.cpp:262-313:
    sync band `depth + 1`, control band `n`, two data slots per index). -/
def dataPos (depth n idx j : Nat) : Nat := (depth + 1) + n + 2 * idx + j

/-- RISK. The band sizes come from the beacon (`beacon_node_count`,
    slot_scheduler.cpp:111-112). A node that skipped the beacon in which the
    node count grew by one keeps the old layout: its first data TX slot is
    the second data TX slot of the index below it in everybody else's table.
    For every depth, size and index. -/
theorem risk_beacon_skip_stale_layout (depth n idx : Nat) (h : 1 ≤ idx) :
    dataPos depth n idx 0 = dataPos depth (n + 1) (idx - 1) 1 := by
  unfold dataPos; omega

/-- The same on the slot table model: a member with index 5 that still
    believes in 10 nodes and a member with index 4 that heard the beacon
    announcing 11 both hold a data TX slot at position 24. -/
theorem risk_beacon_skip_table :
    (slotAt (member 5 10 198) (fullTable 10 5 [4]) (memberPlan 5 10 198) 2 24).type = .tx ∧
    (slotAt (member 4 11 198) (fullTable 11 4 [5]) (memberPlan 4 11 198) 2 24).type = .tx := by
  decide +kernel

/-- Dropped candidate, gain side: one or two listening slots per superframe,
    `k - 1` superframes out of `k`. -/
def beaconSkipGainMs (k syncRx T : Nat) : Nat := (k - 1) * syncRx * T / k

/-! ### Dropped: listening in the discovery tail every k-th superframe -/

/-- COST. A joiner whose request falls in a superframe in which its sponsor
    does not listen waits for the next listening superframe: up to `k - 1`
    superframes more, at every hop of the path that is not aligned. -/
def discoverySkipExtraMs (k superframeMs : Nat) : Nat := (k - 1) * superframeMs

/-- Average receive time saved per superframe by listening in the discovery
    tail one superframe in `k`. -/
def discoverySkipGainMs (k depth T : Nat) : Nat := (k - 1) * (2 * (depth + 1) * T) / k

/-! ### Subslotted slots -/

/-- Start offsets of the subslots a frame of `toa` ms can use in a slot of
    `slot` ms with the default configuration (5 subslots, guard 50 ms),
    from the mirrored `SubslotScheduler::ComputeTiming`. -/
def subslotStarts (slot toa : UInt32) : List Nat :=
  (List.range 5).map fun id => (computeTiming slot ⟨5, 50⟩ id.toUInt16 toa).txStartOffsetMs.toNat

/-- Window a listener needs to cover every subslot: the last start, the
    clock offset, the header. -/
def subslotWindow (slot toa : UInt32) (D hdr : Nat) : Nat :=
  ((subslotStarts slot toa).foldl max 0) + D + hdr

end LoRaMesher.Sleep
