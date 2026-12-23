/-
  LoRaMesher.Sleep.Window
  The receive window of one slot, on the listener's clock, and what closing
  it early keeps and loses.

  Today (lora_mesh_protocol.cpp:1656-1670) the radio is in receive from the
  start of a listening slot to its end. A sender waits the guard and then
  sends (`TrySendGuardedMessage`, :1424-1450) when
  `time_in_slot + guard + toa + 20 <= slot` (`FitsInSlot`,
  slot_tx_budget.hpp:35-40). The firmware does not bound `time_in_slot`
  otherwise: a slot handled late still sends when the frame fits.

  Candidate "idle cut-off": the listener puts the radio to sleep at `W` ms
  into the slot when no header was detected by then.
  Candidate "close on RX done": the listener puts the radio to sleep when the
  frame of the slot's owner has been received.
-/
import LoRaMesher.Slots.Subslot
import LoRaMesher.Sleep.Today

namespace LoRaMesher.Sleep

/-- One frame in a single-sender slot, in ms. `off` is the sender's slot
    start minus the listener's (positive: the sender is late). `late` is the
    sender's `time_in_slot` when it handles the slot. `hdr` is the time from
    the first preamble symbol to the header interrupt. -/
structure Rx where
  T : Int
  g : Int
  off : Int
  late : Int
  toa : Int
  hdr : Int

/-- Start of the frame on the listener's clock. -/
def Rx.start (r : Rx) : Int := r.off + r.late + r.g
def Rx.detect (r : Rx) : Int := r.start + r.hdr
def Rx.stop (r : Rx) : Int := r.start + r.toa

/-- `FitsInSlot` on the sender's side. -/
def Rx.fits (r : Rx) : Prop := 0 ≤ r.late ∧ r.late + r.g + r.toa + 20 ≤ r.T

/-- Today: the frame is received when it starts after the listener opened
    and ends before the listener's slot ends. (What the next slot does with
    a frame that is still on the air is not modelled.) -/
def Rx.receivedToday (r : Rx) : Prop := 0 ≤ r.start ∧ r.stop ≤ r.T

/-- With the cut-off at `W`: the header must be detected by `W`. A radio
    that has detected a header stays in receive until the frame ends. -/
def Rx.receivedCut (r : Rx) (W : Int) : Prop := 0 ≤ r.start ∧ r.detect ≤ W ∧ r.stop ≤ r.T

instance (r : Rx) : Decidable r.fits := by unfold Rx.fits; infer_instance
instance (r : Rx) : Decidable r.receivedToday := by unfold Rx.receivedToday; infer_instance
instance (r : Rx) (W : Int) : Decidable (r.receivedCut W) := by
  unfold Rx.receivedCut; infer_instance

/-- The window the cut-off needs: guard, the latest start a sender is
    allowed (`L`), the largest clock offset (`D`), and the header time. -/
def cutWindow (g L D hdr : Int) : Int := g + L + D + hdr

/-- SAFE. Every frame received today is received with the cut-off, when the
    sender started at most `L` ms into its slot and the clocks differ by at
    most `D`. -/
theorem safe_idle_cutoff (r : Rx) (L D W : Int)
    (hlate : r.late ≤ L) (hoff : r.off ≤ D) (hW : cutWindow r.g L D r.hdr ≤ W)
    (h : r.receivedToday) : r.receivedCut W := by
  unfold Rx.receivedToday at h
  unfold Rx.receivedCut Rx.detect
  unfold cutWindow at hW
  unfold Rx.start at *
  omega

/-- The cut-off never receives a frame that today's window misses. -/
theorem cutoff_subset_today (r : Rx) (W : Int) (h : r.receivedCut W) : r.receivedToday :=
  ⟨h.1, h.2.2⟩

/-- RISK. Without a rule on the sender the cut-off loses frames. SF7 slot of
    500 ms, a 100 ms frame, a sender that handles its slot 300 ms late: the
    frame fits (470 <= 500) and is received today. A listener that closes at
    225 ms has already left. -/
def lateSender : Rx := ⟨500, 50, 0, 300, 100, 21⟩

theorem risk_idle_cutoff_late_sender :
    lateSender.fits ∧ lateSender.receivedToday ∧ ¬ lateSender.receivedCut 225 := by
  decide

/-- The sender rule that removes the risk: do not start a guarded frame
    later than `L` ms into the slot (`kTxStartLatencyBudgetMs` = 100 is the
    budget the firmware already uses to size routing frames,
    network_service.cpp:1351). -/
def Rx.mayStart (r : Rx) (L : Int) : Prop := r.late ≤ L

/-- SAFE with the sender rule: nothing that is sent and was received before
    is lost, for clocks within `D`. -/
theorem safe_idle_cutoff_sender_rule (r : Rx) (L D : Int)
    (hrule : r.mayStart L) (hoff : r.off ≤ D) (h : r.receivedToday) :
    r.receivedCut (cutWindow r.g L D r.hdr) :=
  safe_idle_cutoff r L D _ hrule hoff (Int.le_refl _) h

/-- COST of the sender rule. A frame that fits today and is handled later
    than `L` is not sent in this slot. It waits for the node's next slot of
    that kind. The range of `late` that is affected is `L < late` and
    `late <= T - g - toa - 20`. It is empty for frames longer than
    `T - g - L - 20`. -/
theorem cost_sender_rule_range (r : Rx) (L : Int) (hfit : r.fits) (hno : ¬ r.mayStart L) :
    L < r.late ∧ r.late ≤ r.T - r.g - r.toa - 20 := by
  unfold Rx.fits at hfit
  unfold Rx.mayStart at hno
  omega

theorem cost_sender_rule_none_for_long_frames (r : Rx) (L : Int) (hfit : r.fits)
    (hlong : r.T - r.g - L - 20 ≤ r.toa) : r.mayStart L := by
  unfold Rx.fits at hfit
  unfold Rx.mayStart
  omega

/-- RISK. Clock offset beyond `D`. Today a late sender is tolerated up to
    `T - late - g - toa`. With the cut-off the tolerance is
    `W - late - g - hdr`. -/
theorem tolerance_today (r : Rx) (h0 : 0 ≤ r.off + r.late + r.g) :
    r.receivedToday ↔ r.off ≤ r.T - r.late - r.g - r.toa := by
  unfold Rx.receivedToday Rx.stop Rx.start
  omega

theorem tolerance_cut (r : Rx) (W : Int) (h0 : 0 ≤ r.off + r.late + r.g)
    (hend : r.off ≤ r.T - r.late - r.g - r.toa) :
    r.receivedCut W ↔ r.off ≤ W - r.late - r.g - r.hdr := by
  unfold Rx.receivedCut Rx.detect Rx.stop Rx.start
  omega

/-- RISK, the example. SF7, a 100 ms frame sent 60 ms into its slot (inside
    the sender rule) by a node whose clock is 150 ms late (a sleep clock that
    drifted more than assumed). Received today, missed with a window built
    for 52 ms of offset. The unused part of `L` is slack: the same node
    sending at once is still received (`drift_slack`). -/
def driftedSender : Rx := ⟨500, 50, 150, 60, 100, 21⟩

theorem risk_idle_cutoff_drift :
    driftedSender.receivedToday ∧ ¬ driftedSender.receivedCut (cutWindow 50 100 52 21) := by
  decide

theorem drift_slack :
    (⟨500, 50, 150, 0, 100, 21⟩ : Rx).receivedCut (cutWindow 50 100 52 21) := by
  decide

/-- A sender that is early is lost today and with the cut-off alike: the
    cut-off changes nothing on that side. -/
theorem early_sender_same (r : Rx) (W : Int) (h : r.start < 0) :
    ¬ r.receivedToday ∧ ¬ r.receivedCut W := by
  unfold Rx.receivedToday Rx.receivedCut
  omega

/-! ### Degrading to today's behaviour -/

/-- What the node knows about its own health. All five are values the
    firmware already keeps: the protocol state, `no_received_sync_beacon_count_`,
    `settled_superframes_ >= kSettleSuperframes`, `IsAwaitingResync()`, and
    the calibration of the light sleep clock (or an MCU that does not sleep). -/
structure Health where
  joined : Bool          -- NORMAL_OPERATION or NETWORK_MANAGER
  missedBeacons : Nat
  settled : Bool
  awaitingResync : Bool
  clockTrusted : Bool
  deriving DecidableEq, Repr

/-- Steady state: the only state in which a window is shortened. -/
def Health.steady (h : Health) : Bool :=
  h.joined && h.missedBeacons == 0 && h.settled && !h.awaitingResync && h.clockTrusted

/-- The window a listener uses: the short one in steady state, the whole
    slot otherwise. -/
def window (h : Health) (T W : Int) : Int := if h.steady then min W T else T

/-- SAFE. A node that is not joined, has missed a beacon, is still settling,
    waits for a beacon after a resume or does not trust its sleep clock
    listens for the whole slot, as today. -/
theorem degrades_to_today (h : Health) (T W : Int)
    (hbad : h.joined = false ∨ h.missedBeacons ≠ 0 ∨ h.settled = false ∨
      h.awaitingResync = true ∨ h.clockTrusted = false) :
    window h T W = T := by
  have : h.steady = false := by
    unfold Health.steady
    rcases hbad with h1 | h1 | h1 | h1 | h1 <;> simp [h1]
  simp [window, this]

/-- With the whole slot as window the cut-off receives exactly what today's
    listener receives (the header is part of the frame). -/
theorem full_window_is_today (r : Rx) (hh : r.hdr ≤ r.toa) :
    r.receivedCut r.T ↔ r.receivedToday := by
  unfold Rx.receivedCut Rx.receivedToday Rx.detect Rx.stop
  omega

/-- SAFE, the two together: whatever the node's health, a frame received
    today from a sender that obeys the rule, with clocks within `D`, is
    received with the window the node uses. -/
theorem safe_window (h : Health) (r : Rx) (L D : Int) (hh : r.hdr ≤ r.toa)
    (hrule : r.mayStart L) (hoff : r.off ≤ D) (hrx : r.receivedToday) :
    r.receivedCut (window h r.T (cutWindow r.g L D r.hdr)) := by
  unfold window
  split
  · have h1 := safe_idle_cutoff_sender_rule r L D hrule hoff hrx
    unfold Rx.receivedCut at *
    unfold Rx.receivedToday Rx.stop at hrx
    unfold Rx.detect at *
    omega
  · exact (full_window_is_today r hh).mpr hrx

/-! ### Close on RX done -/

/-- A frame as the listener sees it in one slot: start and end on its clock,
    whether it is received with the radio in receive all slot, and whether
    the listener recognises its sender as the owner of the slot (the RX
    slot's `target_address`, the node whose control index is the slot's, the
    manager in sync slot 0). -/
structure Fr where
  start : Int
  stop : Int
  ok : Bool
  fromOwner : Bool
  deriving DecidableEq, Repr

/-- Close on RX done: the radio sleeps when a frame of the recognised owner
    has been received. A later frame of the slot is lost. -/
def receivedDone (frames : List Fr) (f : Fr) : Prop :=
  f.ok = true ∧ ∀ o ∈ frames, o.ok = true → o.fromOwner = true → ¬ o.stop ≤ f.start

instance (frames : List Fr) (f : Fr) : Decidable (receivedDone frames f) := by
  unfold receivedDone; infer_instance

/-- SAFE. With one frame in the slot, the frame is received as today. The
    firmware sends at most one frame per CONTROL_TX or TX slot
    (`TrySendGuardedMessage` extracts one message). -/
theorem safe_close_on_done_single (f : Fr) (hlen : f.start < f.stop) :
    receivedDone [f] f ↔ f.ok = true := by
  unfold receivedDone
  constructor
  · exact fun h => h.1
  · intro h
    refine ⟨h, ?_⟩
    intro o ho _ _
    have : o = f := by simpa using ho
    subst this
    omega

/-- SAFE with an incomplete routing table: a node that does not recognise
    the owner of the slot never closes early, so it receives what it receives
    today. -/
theorem safe_close_on_done_unknown_owner (frames : List Fr) (f : Fr)
    (hunk : ∀ o ∈ frames, o.fromOwner = false) :
    receivedDone frames f ↔ f.ok = true := by
  unfold receivedDone
  constructor
  · exact fun h => h.1
  · intro h
    refine ⟨h, ?_⟩
    intro o ho _ hown
    rw [hunk o ho] at hown
    exact absurd hown (by decide)

/-- RISK. Two frames in one slot: the owner's frame, then a second one (two
    nodes claiming the same control index while a freed index is reassigned,
    slot_scheduler.cpp:237-238, with the second sender 200 ms late). Today
    both are received. With close on RX done the second one is lost. This is
    the case the comment at lora_mesh_protocol.cpp:1665-1668 keeps the radio
    on for. -/
def ownerFrame : Fr := ⟨50, 150, true, true⟩
def secondFrame : Fr := ⟨250, 350, true, false⟩

theorem risk_close_on_done_second_frame :
    ownerFrame.ok = true ∧ secondFrame.ok = true ∧
    receivedDone [ownerFrame, secondFrame] ownerFrame ∧
    ¬ receivedDone [ownerFrame, secondFrame] secondFrame := by
  decide

/-! ### The member's own SYNC_BEACON_TX slot -/

/-- Receive time of a member in its own SYNC_BEACON_TX slot. Candidate: with
    a beacon already received in this superframe the radio sleeps around the
    node's own forward. With no beacon received the node has nothing to
    forward and listens for the whole slot, as today: a beacon of a node of
    its own layer is then its second chance to synchronise. -/
def syncTxRxMs (candidate gotBeacon : Bool) (T toaB : Nat) : Nat :=
  if candidate && gotBeacon then 0 else if gotBeacon then T - toaB else T

/-- SAFE. A member that missed the beacon listens in its sync TX slot exactly
    as today. -/
theorem safe_sync_tx_sleep (T toaB : Nat) :
    syncTxRxMs true false T toaB = syncTxRxMs false false T toaB := by
  simp [syncTxRxMs]

/-- COST. With the beacon received, the node no longer hears the beacons of
    the other nodes of its layer in that slot. They repeat the beacon it
    already has. -/
theorem cost_sync_tx_sleep (T toaB : Nat) :
    syncTxRxMs true true T toaB = 0 ∧ syncTxRxMs false true T toaB = T - toaB := by
  simp [syncTxRxMs]

end LoRaMesher.Sleep
