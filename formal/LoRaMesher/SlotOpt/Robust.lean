/-
  LoRaMesher.SlotOpt.Robust
  What the data band orders do when the nodes do NOT agree: stale beacon
  values, incomplete routing table, a table rebuilt in the middle of a
  superframe, and the real rule of the firmware for taking a packet from the
  queue. The firmware's order and the valley order are compared side by side,
  and a repaired order (interleaved) is defined and proved.

  Names: `risk_*` the valley order (or selective control RX) is worse than
  the firmware today, `safe_*` it is proven no worse, `fixed_*` a property of
  the repaired variant.

  C++ read for this file (upstream main 6f8ef0a):
    src/protocols/lora_mesh_protocol.cpp
      WireCallbacks 200-228, ProtocolTaskFunction 1079-1169,
      ProcessRadioEvents 1259-1337, OnSlotTransition 1339-1381,
      CanFitInSlot 1392-1422, TrySendGuardedMessage 1424-1450
    src/protocols/lora_mesh/services/slot_tx_budget.hpp 16-40
    src/protocols/lora_mesh/services/network_service.cpp
      CalculateMinSlotDuration 1762-1776, PerformTimingSynchronization
      1606-1621, ForwardDataMessage 2382-2424, ProcessSyncBeacon 3380
    src/protocols/lora_mesh/services/slot_scheduler.cpp 215-245, 281-312
-/
import LoRaMesher.SlotOpt.Energy

namespace LoRaMesher.SlotOpt

open LoRaMesher.Slots

/-! ## 1. Slot-start timing: can a packet received in slot k leave in slot k + 1

The path in the firmware. The sender takes the packet from its queue at the
start of its slot (`ExtractMessageOfType`, lora_mesh_protocol.cpp:1428),
checks `CanFitInSlot`, waits the guard time (1445) and transmits. The
receiver's radio callback puts the event in a queue and posts `RADIO_EVENT`
(200-228). The protocol task reads its notifications in order (1081) and for
`RADIO_EVENT` runs `ProcessRadioEvents`, which ends in `ForwardDataMessage`
putting the packet in the TX queue (network_service.cpp:2382-2424). The next
slot starts with `SLOT_TRANSITION` in the same notification queue, and the
relay takes its packet at that moment, BEFORE its own guard wait.

So the packet leaves in slot k + 1 exactly when it is in the TX queue before
the relay handles the transition to slot k + 1. All times in ms, measured on
the relay's clock from the start of slot k. -/

/-- `FitsInSlot` (slot_tx_budget.hpp:35-40). The four terms are `uint32_t`
    added in 64 bits, so the sum cannot wrap. `kRxProcessingMarginMs = 20`. -/
def fitsInSlot (timeInSlot guard toa slot : Nat) : Bool :=
  decide (timeInSlot + guard + toa + 20 ≤ slot)

/-- Moment at which the forwarded packet is in the relay's TX queue.
    `lat`: delay between the slot start and the sender's attempt (the code
    budgets up to `kTxStartLatencyBudgetMs = 100`). `ahead`: how far the
    relay's clock is ahead of the sender's (a drift below `guard / 2` is left
    uncorrected, network_service.cpp:1608-1620). `proc`: SPI read, task
    switch, `ProcessReceivedMessage`, logging. -/
def queuedAt (lat guard toa ahead proc : Nat) : Nat := lat + guard + toa + ahead + proc

/-- SAFE in the nominal case. With the default slot durations (500, 750 and
    2600 ms at SF7, SF9 and SF12, `default_slot_ms`) and a packet of the
    maximum size (379, 615 and 2466 ms, `default_max_toa`), the packet is
    queued before the next slot starts when latency, clock offset and
    processing together stay within 71, 85 and 84 ms. A shorter packet
    leaves more room. -/
theorem safe_next_slot_nominal (lat ahead proc : Nat) :
    (lat + ahead + proc ≤ 71 → queuedAt lat 50 379 ahead proc ≤ 500) ∧
    (lat + ahead + proc ≤ 85 → queuedAt lat 50 615 ahead proc ≤ 750) ∧
    (lat + ahead + proc ≤ 84 → queuedAt lat 50 2466 ahead proc ≤ 2600) := by
  simp only [queuedAt]; omega

/-- RISK. The firmware's own checks do not guarantee it. A transmission
    attempted 51 ms into a 500 ms slot passes `FitsInSlot`. With the relay's
    clock 24 ms ahead (below the 25 ms that triggers a resync) the packet
    ends 4 ms after the relay has started its next slot and looked at its
    queue, even with zero processing time. The packet then waits for the
    relay's following TX slot. -/
theorem risk_next_slot_not_guaranteed :
    fitsInSlot 51 50 379 500 = true ∧ 24 < 50 / 2 ∧ ¬ (queuedAt 51 50 379 24 0 ≤ 500) := by
  decide

/-- FIXED by a late dequeue: when the relay takes the packet from the queue
    AFTER its guard wait, every transmission that passes `FitsInSlot` is
    forwardable in the next slot, for any slot duration and packet size,
    provided the clock offset is at most `guard / 2` and the processing takes
    at most `20 + guard / 2` ms (45 ms with the default guard of 50). -/
theorem fixed_late_dequeue (lat guard toa slot ahead proc : Nat)
    (hfit : fitsInSlot lat guard toa slot = true) (hahead : ahead ≤ guard / 2)
    (hproc : proc ≤ 20 + guard / 2) :
    queuedAt lat guard toa ahead proc ≤ slot + guard := by
  simp only [fitsInSlot, decide_eq_true_eq] at hfit
  simp only [queuedAt]; omega

/-! ## 2. The delay with the real dequeue rule

`travel` of `Delay.lean` lets a relay send in the slot right after the one in
which it received. `travelG g` adds `g` slots: with `g = 1` a packet received
in slot q can leave in slot q + 2 at the earliest, which is what happens when
the packet reaches the queue after the relay has handled the transition. -/

def travelG (g : Nat) (tx : TxMap) (S : Nat) : List Nat → Nat × Nat → Nat × Nat
  | [], t => t
  | i :: rest, t => travelG g tx S rest ((depart tx S i t).1, (depart tx S i t).2 + 1 + g)

/-- With `g = 0` it is the idealised rule. -/
theorem travelG_zero (tx : TxMap) (S : Nat) :
    ∀ (l : List Nat) (t : Nat × Nat), travelG 0 tx S l t = travel tx S l t := by
  intro l
  induction l with
  | nil => intro t; rfl
  | cons i rest ih => intro t; simp only [travelG, travel, Nat.add_zero, ih]

/-- CHAIN with a gap: when the TX positions along the path are more than `g`
    slots apart, the packet crosses the whole path in the same superframe. -/
theorem travelG_same (g : Nat) (tx : TxMap) (S n : Nat) (pos : Nat → Nat) (m : Nat) :
    ∀ (l : List Nat) (p : Nat), l.Pairwise (fun a b => pos a + g < pos b) →
      (∀ i ∈ l, tx n i (pos i) = true ∧ pos i < S ∧ p ≤ pos i ∧ pos i ≤ m) → l ≠ [] →
      ∃ p', travelG g tx S l (n, p) = (n, p') ∧ p < p' ∧ p' ≤ m + 1 + g := by
  intro l
  induction l with
  | nil => intro p _ _ h; exact absurd rfl h
  | cons i rest ih =>
    intro p hpw hall _
    obtain ⟨h1, h2, h3, h4⟩ := hall i List.mem_cons_self
    obtain ⟨q, hq, hq1, hq2, _⟩ := firstFrom_le (tx n i) S p (pos i) h3 h2 h1
    have hd : depart tx S i (n, p) = (n, q) := by simp only [depart, hq]
    simp only [travelG, hd]
    rcases rest with _ | ⟨j, r⟩
    · exact ⟨q + 1 + g, rfl, by omega, by omega⟩
    · have hpw' := List.pairwise_cons.mp hpw
      obtain ⟨p', e, e1, e2⟩ := ih (q + 1 + g) hpw'.2 (fun k hk => by
        obtain ⟨a, b, _, d⟩ := hall k (List.mem_cons_of_mem _ hk)
        have := hpw'.1 k hk
        exact ⟨a, b, by omega, d⟩) (by simp)
      exact ⟨p', e, by omega, e2⟩

/-! ### The repaired order: interleaved

Each index keeps the FIRST slot of its pair where the firmware has it, and
the second slots are handed out by decreasing index. For 4 nodes the owners
of the 8 data slots are `0 3 1 2 2 1 3 0` (firmware `0 0 1 1 2 2 3 3`, valley
`3 2 1 0 0 1 2 3`). Two consecutive hops of a path are always 2 slots apart,
in both directions, so a relay always has one full spare slot between the
reception and its own transmission. -/

/-- Owner of data slot `k` in the interleaved order. Proposed C++ for
    slot_scheduler.cpp:301-302, same widths as `ownValley`:

    ```
    const uint16_t per_node = ctx.default_data_slots;
    const uint16_t up = per_node - per_node / 2;
    const uint16_t block = k / per_node;
    uint8_t control_index = (k % per_node < up)
        ? static_cast<uint8_t>(block)
        : static_cast<uint8_t>(plan.control_slots - 1 - block);
    ```

    With `default_data_slots = 1` every slot takes the first branch and the
    layout is the firmware's. -/
def ownInter (ctx : Ctx) (control : UInt8) (k : Nat) : UInt8 :=
  let d : UInt16 := ctx.defData.toUInt16
  let up : UInt16 := d - d / 2
  let block : UInt16 := k.toUInt16 / d
  if k.toUInt16 % d < up then block.toUInt8 else (control.toUInt16 - 1 - block).toUInt8

theorem ownInter_agree (a b : Ctx) (c : UInt8) (h : a.defData = b.defData) :
    ownInter a c = ownInter b c := by
  funext k; simp only [ownInter, h]

/-- The interleaved order as a TX map. -/
def txInter (B : Band) (i q : Nat) : Bool :=
  decide (B.base ≤ q ∧ q < B.base + B.C * B.d ∧
    (if (q - B.base) % B.d < B.d - B.d / 2 then (q - B.base) / B.d
     else B.C - 1 - (q - B.base) / B.d) = i)

/-- The 4-node line: owners computed with the C++ widths, and the TX map of
    the delay model, give the same 8 slots `0 3 1 2 2 1 3 0`. -/
theorem line_owners_inter :
    (List.range 8).map (ownInter (lineNode 1) 4) = [0, 3, 1, 2, 2, 1, 3, 0] ∧
    (List.range 8).map (fun k => (List.range 4).filter fun i => txInter ⟨181, 8, 4, 2⟩ i (8 + k))
      = [[0], [3], [1], [2], [2], [1], [3], [0]] := by
  decide

/-- Slot of index `i` in the ascending sub-band: the firmware's first slot. -/
def posIU (B : Band) (i : Nat) : Nat := B.base + (0 + i * B.d)

/-- Slot of index `i` in the descending sub-band. -/
def posID (B : Band) (i : Nat) : Nat := B.base + ((B.d - B.d / 2) + (B.C - 1 - i) * B.d)

theorem txInter_posIU (B : Band) (i : Nat) (hd : 0 < B.d) (hi : i < B.C) :
    txInter B i (posIU B i) = true := by
  have h1 : (i + 1) * B.d ≤ B.C * B.d := Nat.mul_le_mul_right _ hi
  rw [Nat.succ_mul] at h1
  unfold txInter posIU
  rw [decide_eq_true_eq]
  refine ⟨by omega, by omega, ?_⟩
  rw [Nat.add_sub_cancel_left, Nat.add_mul_mod_self_right, Nat.add_mul_div_right _ _ hd,
    Nat.zero_mod, Nat.zero_div]
  split <;> omega

theorem txInter_posID (B : Band) (i : Nat) (hd : 2 ≤ B.d) (hi : i < B.C) :
    txInter B i (posID B i) = true := by
  have h1 : (B.C - 1 - i + 1) * B.d ≤ B.C * B.d := Nat.mul_le_mul_right _ (by omega)
  rw [Nat.succ_mul] at h1
  unfold txInter posID
  rw [decide_eq_true_eq]
  refine ⟨by omega, by omega, ?_⟩
  have hpos : 0 < B.d := by omega
  have hm : (B.d - B.d / 2) % B.d = B.d - B.d / 2 := Nat.mod_eq_of_lt (by omega)
  have hq : (B.d - B.d / 2) / B.d = 0 := Nat.div_eq_of_lt (by omega)
  rw [Nat.add_sub_cancel_left, Nat.add_mul_mod_self_right, Nat.add_mul_div_right _ _ hpos, hm, hq]
  split <;> omega

/-- The ascending slot of the interleaved order is a slot the node already
    owns in the firmware's order. -/
theorem fixed_inter_keeps_first_slot (B : Band) (i : Nat) (hd : 0 < B.d) (hi : i < B.C) :
    txAsc B i (posIU B i) = true ∧ txInter B i (posIU B i) = true := by
  refine ⟨?_, txInter_posIU B i hd hi⟩
  have h1 : (i + 1) * B.d ≤ B.C * B.d := Nat.mul_le_mul_right _ hi
  rw [Nat.succ_mul] at h1
  unfold txAsc posIU
  rw [decide_eq_true_eq]
  refine ⟨by omega, by omega, ?_⟩
  rw [Nat.add_sub_cancel_left, Nat.add_mul_div_right _ _ hd, Nat.zero_div, Nat.zero_add]

private theorem posIU_gap (B : Band) (g : Nat) (hg : g + 1 ≤ B.d) {a b : Nat} (h : a < b) :
    posIU B a + g < posIU B b := by
  have h1 : (a + 1) * B.d ≤ b * B.d := Nat.mul_le_mul_right _ h
  rw [Nat.succ_mul] at h1
  simp only [posIU]; omega

private theorem posID_gap (B : Band) (g : Nat) (hg : g + 1 ≤ B.d) {a b : Nat} (ha : a < B.C)
    (h : b < a) : posID B a + g < posID B b := by
  have h1 : (B.C - 1 - a + 1) * B.d ≤ (B.C - 1 - b) * B.d := Nat.mul_le_mul_right _ (by omega)
  rw [Nat.succ_mul] at h1
  simp only [posID]; omega

private theorem posIU_lt (B : Band) (hd : 0 < B.d) {a : Nat} (ha : a < B.C) :
    posIU B a < B.base + B.C * B.d := by
  have h1 : (a + 1) * B.d ≤ B.C * B.d := Nat.mul_le_mul_right _ ha
  rw [Nat.succ_mul] at h1
  simp only [posIU]; omega

private theorem posID_lt (B : Band) (hd : 2 ≤ B.d) {a : Nat} (ha : a < B.C) :
    posID B a < B.base + B.C * B.d := by
  have h1 : (B.C - 1 - a + 1) * B.d ≤ B.C * B.d := Nat.mul_le_mul_right _ (by omega)
  rw [Nat.succ_mul] at h1
  simp only [posID]; omega

/-- FIXED, uplink. In the interleaved order a path with decreasing indices
    is crossed inside the same superframe even when every relay needs `g`
    spare slots after a reception, for any `g` up to `d - 1`. With the
    default `d = 2` that is one full slot: a packet that reaches the queue
    after the relay has handled the next slot transition is still sent in
    the same superframe. -/
theorem fixed_inter_uplink_gap (B : Band) (g : Nat) (hd : 2 ≤ B.d) (hg : g + 1 ≤ B.d)
    (hS : B.base + B.C * B.d ≤ B.S) (l : List Nat) (n p : Nat)
    (hpw : l.Pairwise (fun a b => b < a)) (hall : ∀ k ∈ l, k < B.C) (hne : l ≠ [])
    (hp : p ≤ B.base) :
    (travelG g (fun _ => txInter B) B.S l (n, p)).1 = n := by
  obtain ⟨p', e, _, _⟩ := travelG_same g (fun _ => txInter B) B.S n (posID B) B.S l p
    (List.Pairwise.imp_of_mem (fun {a b} ha _ h => posID_gap B g hg (hall a ha) h) hpw)
    (fun k hk => by
      have := posID_lt B hd (hall k hk)
      refine ⟨txInter_posID B k hd (hall k hk), by omega, ?_, by omega⟩
      simp only [posID]; omega) hne
  rw [e]

/-- FIXED, downlink: the same for a path with increasing indices. -/
theorem fixed_inter_downlink_gap (B : Band) (g : Nat) (hd : 0 < B.d) (hg : g + 1 ≤ B.d)
    (hS : B.base + B.C * B.d ≤ B.S) (l : List Nat) (n p : Nat)
    (hpw : l.Pairwise (fun a b => a < b)) (hall : ∀ k ∈ l, k < B.C) (hne : l ≠ [])
    (hp : p ≤ B.base) :
    (travelG g (fun _ => txInter B) B.S l (n, p)).1 = n := by
  obtain ⟨p', e, _, _⟩ := travelG_same g (fun _ => txInter B) B.S n (posIU B) B.S l p
    (List.Pairwise.imp_of_mem (fun {a b} _ _ h => posIU_gap B g hg h) hpw)
    (fun k hk => by
      have := posIU_lt B hd (hall k hk)
      refine ⟨txInter_posIU B k hd (hall k hk), by omega, ?_, by omega⟩
      simp only [posIU]; omega) hne
  rw [e]

/-- SAFE today, downlink: the firmware's order has the same tolerance, its
    two consecutive slots per node give the relay a spare slot. -/
theorem safe_firmware_downlink_gap (B : Band) (g : Nat) (hd : 0 < B.d) (hg : g + 1 ≤ B.d)
    (hS : B.base + B.C * B.d ≤ B.S) (l : List Nat) (n p : Nat)
    (hpw : l.Pairwise (fun a b => a < b)) (hall : ∀ k ∈ l, k < B.C) (hne : l ≠ [])
    (hp : p ≤ B.base) :
    (travelG g (fun _ => txAsc B) B.S l (n, p)).1 = n := by
  obtain ⟨p', e, _, _⟩ := travelG_same g (fun _ => txAsc B) B.S n (posIU B) B.S l p
    (List.Pairwise.imp_of_mem (fun {a b} _ _ h => posIU_gap B g hg h) hpw)
    (fun k hk => by
      have := posIU_lt B hd (hall k hk)
      refine ⟨(fixed_inter_keeps_first_slot B k hd (hall k hk)).1, by omega, ?_, by omega⟩
      simp only [posIU]; omega) hne
  rw [e]

/-- GAIN of the repaired order, uplink, under the real dequeue rule. A path
    with decreasing indices, packet ready before the data band of superframe
    `n`. Firmware's order, even with the idealised rule: superframe
    `n + hops - 1`. Interleaved order with one spare slot per relay:
    superframe `n`. -/
theorem fixed_inter_gain_uplink (B : Band) (g : Nat) (hd : 2 ≤ B.d) (hg : g + 1 ≤ B.d)
    (hS : B.base + B.C * B.d ≤ B.S) (i : Nat) (rest : List Nat) (n p : Nat)
    (hpw : (i :: rest).Pairwise (fun a b => b < a)) (hall : ∀ k ∈ i :: rest, k < B.C)
    (hp : p ≤ B.base) :
    (travel (fun _ => txAsc B) B.S (i :: rest) (n, p)).1 = n + rest.length ∧
    (travelG g (fun _ => txInter B) B.S (i :: rest) (n, p)).1 = n :=
  ⟨(gain_valley_uplink B hd hS i rest n p hpw hall hp).1,
   fixed_inter_uplink_gap B g hd hg hS (i :: rest) n p hpw hall (by simp) hp⟩

/-! ### The same lines as in `Defaults.lean`, with a missed dequeue at every relay -/

/-- RISK. The 4-node line (181 slots) and an 8-node line (190 slots), every
    relay one slot late (`g = 1`).
    Valley, 4 nodes: uplink arrives in superframe 1 (0 with the idealised
    rule), downlink in superframe 1 where the firmware's order arrives in
    superframe 0.
    Valley, 8 nodes: uplink in superframe 3, downlink in superframe 3. The
    firmware's order: uplink in superframe 6, downlink in superframe 0.
    So with the plain valley order a late relay costs one superframe every
    two hops in BOTH directions, and the downlink becomes slower than
    today. -/
theorem risk_valley_missed_dequeue :
    travelG 1 (fun _ => txValley ⟨181, 8, 4, 2⟩) 181 [3, 2, 1] (0, 0) = (1, 12) ∧
    travelG 1 (fun _ => txValley ⟨181, 8, 4, 2⟩) 181 [0, 1, 2] (0, 0) = (1, 11) ∧
    travelG 1 (fun _ => txAsc ⟨181, 8, 4, 2⟩) 181 [0, 1, 2] (0, 0) = (0, 14) ∧
    (travelG 1 (fun _ => txValley ⟨190, 16, 8, 2⟩) 190 [7, 6, 5, 4, 3, 2, 1] (0, 0)).1 = 3 ∧
    (travelG 1 (fun _ => txValley ⟨190, 16, 8, 2⟩) 190 [0, 1, 2, 3, 4, 5, 6] (0, 0)).1 = 3 ∧
    (travelG 1 (fun _ => txAsc ⟨190, 16, 8, 2⟩) 190 [7, 6, 5, 4, 3, 2, 1] (0, 0)).1 = 6 ∧
    (travelG 1 (fun _ => txAsc ⟨190, 16, 8, 2⟩) 190 [0, 1, 2, 3, 4, 5, 6] (0, 0)).1 = 0 := by
  decide +kernel

/-- FIXED. The same lines in the interleaved order, every relay one slot
    late: every one-way trip stays inside superframe 0. -/
theorem fixed_inter_missed_dequeue :
    travelG 1 (fun _ => txInter ⟨181, 8, 4, 2⟩) 181 [3, 2, 1] (0, 0) = (0, 15) ∧
    travelG 1 (fun _ => txInter ⟨181, 8, 4, 2⟩) 181 [0, 1, 2] (0, 0) = (0, 14) ∧
    (travelG 1 (fun _ => txInter ⟨190, 16, 8, 2⟩) 190 [7, 6, 5, 4, 3, 2, 1] (0, 0)).1 = 0 ∧
    (travelG 1 (fun _ => txInter ⟨190, 16, 8, 2⟩) 190 [0, 1, 2, 3, 4, 5, 6] (0, 0)).1 = 0 := by
  decide +kernel

/-- Request and answer on the 4-node line (transmitters 3, 2, 1, then 0, 1,
    2), superframe of arrival. Idealised rule: firmware 3, valley 0,
    interleaved 1. Every relay one slot late: firmware 3, valley 2,
    interleaved 1. The interleaved order pays one superframe for the turn at
    the manager, whose ascending slot comes before the descending slots. -/
theorem line_round_trip_real_rule :
    (travelG 0 (fun _ => txAsc ⟨181, 8, 4, 2⟩) 181 [3, 2, 1, 0, 1, 2] (0, 0)).1 = 3 ∧
    (travelG 0 (fun _ => txValley ⟨181, 8, 4, 2⟩) 181 [3, 2, 1, 0, 1, 2] (0, 0)).1 = 0 ∧
    (travelG 0 (fun _ => txInter ⟨181, 8, 4, 2⟩) 181 [3, 2, 1, 0, 1, 2] (0, 0)).1 = 1 ∧
    (travelG 1 (fun _ => txAsc ⟨181, 8, 4, 2⟩) 181 [3, 2, 1, 0, 1, 2] (0, 0)).1 = 3 ∧
    (travelG 1 (fun _ => txValley ⟨181, 8, 4, 2⟩) 181 [3, 2, 1, 0, 1, 2] (0, 0)).1 = 2 ∧
    (travelG 1 (fun _ => txInter ⟨181, 8, 4, 2⟩) 181 [3, 2, 1, 0, 1, 2] (0, 0)).1 = 1 := by
  decide +kernel

/-! ### Paths that do not follow the join order

The control index is the join order. A route follows the radio links. -/

/-- An 8-node line whose physical order is `0 2 1 4 3 6 5 7`: the node next
    to the manager joined after the second one, and so on. Uplink from the
    far end (transmitters 7, 5, 6, 3, 4, 1, 2). Superframe of arrival,
    idealised rule: firmware 3, valley 2, interleaved 2. Every relay one slot
    late: firmware 3, valley 2, interleaved 2. On such a path the new orders
    save one superframe out of three, where they save all of them on a path
    in join order. -/
theorem risk_zigzag_path_small_gain :
    (travelG 0 (fun _ => txAsc ⟨190, 16, 8, 2⟩) 190 [7, 5, 6, 3, 4, 1, 2] (0, 0)).1 = 3 ∧
    (travelG 0 (fun _ => txValley ⟨190, 16, 8, 2⟩) 190 [7, 5, 6, 3, 4, 1, 2] (0, 0)).1 = 2 ∧
    (travelG 0 (fun _ => txInter ⟨190, 16, 8, 2⟩) 190 [7, 5, 6, 3, 4, 1, 2] (0, 0)).1 = 2 ∧
    (travelG 1 (fun _ => txAsc ⟨190, 16, 8, 2⟩) 190 [7, 5, 6, 3, 4, 1, 2] (0, 0)).1 = 3 ∧
    (travelG 1 (fun _ => txValley ⟨190, 16, 8, 2⟩) 190 [7, 5, 6, 3, 4, 1, 2] (0, 0)).1 = 2 ∧
    (travelG 1 (fun _ => txInter ⟨190, 16, 8, 2⟩) 190 [7, 5, 6, 3, 4, 1, 2] (0, 0)).1 = 2 := by
  decide +kernel

/-- A line built in the reverse of the join order (`0 7 6 5 4 3 2 1`): the
    uplink from the far end has INCREASING indices (transmitters 1 to 7).
    All three orders cross it inside superframe 0. Nothing is gained, and
    nothing is lost. -/
theorem safe_reverse_join_order_line :
    (travelG 0 (fun _ => txAsc ⟨190, 16, 8, 2⟩) 190 [1, 2, 3, 4, 5, 6, 7] (0, 0)).1 = 0 ∧
    (travelG 0 (fun _ => txValley ⟨190, 16, 8, 2⟩) 190 [1, 2, 3, 4, 5, 6, 7] (0, 0)).1 = 0 ∧
    (travelG 1 (fun _ => txInter ⟨190, 16, 8, 2⟩) 190 [1, 2, 3, 4, 5, 6, 7] (0, 0)).1 = 0 := by
  decide +kernel

/-! ## 3. Stale beacon values

A follower rebuilds its table only when it processes a beacon
(`UpdateSlotTableIfDirty(false)` in `ProcessSyncBeacon`,
network_service.cpp:3380). A node that misses the beacon of a superframe in
which the node count or the sync depth changed keeps the previous table.
Both values move the first data slot: `base = (depth + 1) + count`. -/

/-- Slots in which a node holding the stale band `B'` transmits and that are
    still its own in the true band `B`. -/
def ownKept (tx : Band → Nat → Nat → Bool) (B B' : Band) (i : Nat) : Nat :=
  (List.range B.S).countP fun q => tx B' i q && tx B i q

/-- Slots in which the stale node transmits and that are NOT its own: they
    belong to another index, or lie outside the data band. -/
def foreignTx (tx : Band → Nat → Nat → Bool) (B B' : Band) (i : Nat) : Nat :=
  (List.range B.S).countP fun q => tx B' i q && !tx B i q

/-- Of those, the slots that belong to another index: two transmitters. -/
def collideTx (tx : Band → Nat → Nat → Bool) (B B' : Band) (i : Nat) : Nat :=
  (List.range B.S).countP fun q =>
    tx B' i q && (List.range B.C).any fun j => j != i && tx B j q

/-- Any order in which the two slots of a node are not adjacent loses BOTH
    slots under a shift of one slot. The tolerance of the firmware's order
    comes from the adjacent pair and from nothing else. -/
theorem risk_single_slots_lose_any_shift (a b q : Nat) (h1 : a + 1 ≠ b) (h2 : b + 1 ≠ a)
    (hq : q = a + 1 ∨ q = b + 1) : q ≠ a ∧ q ≠ b := by
  omega

/-- TODAY, any network size, `d = 2`. A node whose first data slot is one
    slot late (stale count one too high, or stale depth one too high) still
    transmits in one slot that is its own: the second of its pair. -/
theorem safe_firmware_stale_keeps_one_slot (S b C C' i : Nat) (hi : i < C) (hi' : i < C') :
    txAsc ⟨S, b + 1, C', 2⟩ i (b + 2 * i + 1) = true ∧
    txAsc ⟨S, b, C, 2⟩ i (b + 2 * i + 1) = true := by
  simp only [txAsc, decide_eq_true_eq]
  omega

/-- RISK, any network size, `d = 2`, stale node count. In the valley order a
    node whose table was built for one node more (or, read the other way,
    one node less) than the true count transmits in NO slot of its own. -/
theorem risk_valley_stale_count_keeps_no_slot (S b C i q : Nat) :
    ¬ (txValley ⟨S, b + 1, C + 1, 2⟩ i q = true ∧ txValley ⟨S, b, C, 2⟩ i q = true) := by
  simp only [txValley, decide_eq_true_eq, Nat.reduceDiv, Nat.reduceSub, Nat.div_one,
    Nat.mul_one]
  intro ⟨⟨_, _, h1⟩, ⟨_, _, h2⟩⟩
  split at h1 <;> split at h2 <;> omega

/-- RISK, any network size, `d = 2`, stale sync depth. The same for a table
    built with a sync band one slot longer or shorter, for every index but
    0 (the manager, which never holds stale values). -/
theorem risk_valley_stale_depth_keeps_no_slot (S b C i q : Nat) (h0 : 0 < i) :
    ¬ (txValley ⟨S, b + 1, C, 2⟩ i q = true ∧ txValley ⟨S, b, C, 2⟩ i q = true) := by
  simp only [txValley, decide_eq_true_eq, Nat.reduceDiv, Nat.reduceSub, Nat.div_one,
    Nat.mul_one]
  intro ⟨⟨_, _, h1⟩, ⟨_, _, h2⟩⟩
  split at h1 <;> split at h2 <;> omega

/-- The interleaved order has the same weakness, for the same reason. The
    only exceptions are the at most two indices in the middle of the band,
    whose stale slot falls on their own other slot. -/
theorem risk_inter_stale_keeps_no_slot (S b C i q : Nat) (hm1 : 2 * i + 1 ≠ C)
    (hm2 : 2 * i ≠ C + 1) :
    ¬ (txInter ⟨S, b + 1, C + 1, 2⟩ i q = true ∧ txInter ⟨S, b, C, 2⟩ i q = true) := by
  intro ⟨h1, h2⟩
  unfold txInter at h1 h2
  rw [decide_eq_true_eq] at h1 h2
  dsimp only at h1 h2
  obtain ⟨a1, a2, h1⟩ := h1
  obtain ⟨b1, b2, h2⟩ := h2
  split at h1 <;> split at h2 <;> omega

/-- COUNT, 10 nodes at the defaults (198 slots, data band from slot 14). For
    each index: slots of its own that the stale node still uses, slots that
    are not its own in which it transmits, and how many of those belong to
    another node (two transmitters). The others lie outside the data band,
    where nobody listens for data.

    Stale count 9 where the truth is 10 (a join was missed), indices 0 to 8:
    - firmware: 1 kept, 1 foreign. 8 of the 9 foreign slots have an owner.
    - valley: 0 kept, 2 foreign. 17 of the 18 foreign slots have an owner.
    - interleaved: 0 kept, 2 foreign, but the two middle indices keep 1.
    Stale depth one too high, indices 0 to 9: the same picture, the manager
    excepted.

    So one stale node never collides with every other node. It has two data
    slots and can disturb two owners where today it disturbs one. What it
    loses is its own traffic: none of its data slots is heard as its own
    until it receives a beacon again, where today one of two is. -/
theorem risk_stale_values_blast_radius :
    (List.range 9).map (fun i => (ownKept txAsc ⟨198, 14, 10, 2⟩ ⟨198, 13, 9, 2⟩ i,
        foreignTx txAsc ⟨198, 14, 10, 2⟩ ⟨198, 13, 9, 2⟩ i,
        collideTx txAsc ⟨198, 14, 10, 2⟩ ⟨198, 13, 9, 2⟩ i))
      = [(1, 1, 0), (1, 1, 1), (1, 1, 1), (1, 1, 1), (1, 1, 1), (1, 1, 1), (1, 1, 1), (1, 1, 1),
         (1, 1, 1)] ∧
    (List.range 9).map (fun i => (ownKept txValley ⟨198, 14, 10, 2⟩ ⟨198, 13, 9, 2⟩ i,
        foreignTx txValley ⟨198, 14, 10, 2⟩ ⟨198, 13, 9, 2⟩ i,
        collideTx txValley ⟨198, 14, 10, 2⟩ ⟨198, 13, 9, 2⟩ i))
      = [(0, 2, 2), (0, 2, 2), (0, 2, 2), (0, 2, 2), (0, 2, 2), (0, 2, 2), (0, 2, 2), (0, 2, 2),
         (0, 2, 1)] ∧
    (List.range 9).map (fun i => (ownKept txInter ⟨198, 14, 10, 2⟩ ⟨198, 13, 9, 2⟩ i,
        foreignTx txInter ⟨198, 14, 10, 2⟩ ⟨198, 13, 9, 2⟩ i,
        collideTx txInter ⟨198, 14, 10, 2⟩ ⟨198, 13, 9, 2⟩ i))
      = [(0, 2, 1), (0, 2, 2), (0, 2, 2), (0, 2, 2), (1, 1, 1), (1, 1, 1), (0, 2, 2), (0, 2, 2),
         (0, 2, 2)] ∧
    (List.range 10).map (fun i => (ownKept txAsc ⟨198, 14, 10, 2⟩ ⟨198, 15, 10, 2⟩ i,
        foreignTx txAsc ⟨198, 14, 10, 2⟩ ⟨198, 15, 10, 2⟩ i))
      = [(1, 1), (1, 1), (1, 1), (1, 1), (1, 1), (1, 1), (1, 1), (1, 1), (1, 1), (1, 1)] ∧
    (List.range 10).map (fun i => (ownKept txValley ⟨198, 14, 10, 2⟩ ⟨198, 15, 10, 2⟩ i,
        foreignTx txValley ⟨198, 14, 10, 2⟩ ⟨198, 15, 10, 2⟩ i))
      = [(1, 1), (0, 2), (0, 2), (0, 2), (0, 2), (0, 2), (0, 2), (0, 2), (0, 2), (0, 2)] ∧
    (List.range 10).map (fun i => (ownKept txInter ⟨198, 14, 10, 2⟩ ⟨198, 15, 10, 2⟩ i,
        foreignTx txInter ⟨198, 14, 10, 2⟩ ⟨198, 15, 10, 2⟩ i))
      = [(0, 2), (0, 2), (0, 2), (0, 2), (0, 2), (1, 1), (0, 2), (0, 2), (0, 2), (0, 2)] := by
  decide +kernel

/-- FIXED, the part that an order can fix: with the beacon values of the
    current superframe the interleaved order has the exclusion property of
    the firmware's layout. The manager and any follower with another control
    index never both transmit in a control or data slot. Same hypotheses as
    `nm_follower_exclusion` and `nm_follower_exclusion_valley`.

    A node that transmits data only in a superframe whose beacon it has
    received satisfies these hypotheses in every superframe in which it
    transmits. That rule (one test on `no_received_sync_beacon_count_` before
    a data TX) removes the stale case for every order, at the price of the
    data slots of the superframes without beacon. -/
theorem fixed_inter_exclusion (nm f : Ctx) (nn nf : List NodeView) (fn ff : FloatInputs)
    (hopN hopF : UInt8)
    (hf : f.networkManager ≠ f.nodeAddress) (hcf : f.networkCreator = false)
    (hcn : nm.networkCreator = true) (hdepth : f.depth = nm.depth)
    (hcount : f.beaconNodeCount = (computeBandSizes nm nn fn).control)
    (hslots : f.slotsPerSuperframe.toNat = (computeBandSizes nm nn fn).slotCount.toNat)
    (hmax : f.maxNodes = nm.maxNodes) (hmd : f.maxData = nm.maxData)
    (hdd : f.defData = nm.defData) (hidx : nm.myIdx ≠ f.myIdx) (pos : Nat)
    (hN : let p := computeBandSizes nm nn fn
          (slotAtW (ownInter nm p.control) nm nn p hopN pos).type = .controlTx ∨
          (slotAtW (ownInter nm p.control) nm nn p hopN pos).type = .tx)
    (hF : let p := computeBandSizes f nf ff
          (slotAtW (ownInter f p.control) f nf p hopF pos).type = .controlTx ∨
          (slotAtW (ownInter f p.control) f nf p hopF pos).type = .tx) : False := by
  simp only at hN hF
  rw [nm_follower_control_agree nm f nn nf fn ff hf hcount hmax,
    ownInter_agree f nm _ hdd,
    slotAtW_congr_layout _ f nf _ _ hopF
      (nm_follower_layout_agree nm f nn nf fn ff hf hcf hcn hdepth hcount hslots hmax hmd hdd)]
    at hF
  exact tx_exclusionW _ nm f nn nf _ hopN hopF hidx pos hN hF

/-- Before the data band the interleaved order is never later than the
    firmware's order: every path of 1 to 3 hops over 4 indices, every start
    slot up to the first data slot (20-slot superframe, data band from slot
    6). The valley order can be up to 4 slots later
    (`valley_costs_at_most_4_slots_small`). -/
theorem safe_inter_never_later_small :
    (pathsUpTo 4 3).all (fun l => (List.range 7).all fun p =>
      absT 20 (travel (fun _ => txInter ⟨20, 6, 4, 2⟩) 20 l (0, p))
        ≤ absT 20 (travel (fun _ => txAsc ⟨20, 6, 4, 2⟩) 20 l (0, p))) = true := by
  decide +kernel

/-- A packet that becomes ready INSIDE the data band can wait one superframe
    more than today: index 2, ready at slot 11. Firmware: sent in slot 11,
    its second slot. Interleaved: both slots of index 2 (9 and 10) are over,
    sent in the next superframe. The reverse cases exist too, each order has
    its own bad start slots. -/
theorem risk_inter_start_inside_band :
    travel (fun _ => txAsc ⟨20, 6, 4, 2⟩) 20 [2] (0, 11) = (0, 12) ∧
    travel (fun _ => txInter ⟨20, 6, 4, 2⟩) 20 [2] (0, 11) = (1, 10) := by
  decide +kernel

/-! ## 4. Incomplete routing table

The type of a data slot is decided from the owner index alone
(slot_scheduler.cpp:301-312): TX when the index is the node's own, RX when a
directly heard routing entry carries that index (`FindDataSlotOwner`), SLEEP
otherwise. The order only changes WHICH slot has which owner index. -/

/-- SAFE. Two slots with the same owner index get the same type and the same
    address, in any two orders, with any routing table. A node that does not
    know or does not hear an index sleeps through the slots of that index in
    every order, and loses the same packets. -/
theorem safe_incomplete_rt_same_decision (own1 own2 : Nat → UInt8) (ctx : Ctx)
    (nodes : List NodeView) (k k' : Nat) (h : own1 k = own2 k') :
    dataSlotW own1 ctx nodes k = dataSlotW own2 ctx nodes k' := by
  simp only [dataSlotW, h]

/-- SAFE. Whatever the routing table holds, a node transmits in a data slot
    only when the owner map gives it its own control index. An incomplete or
    wrong routing table cannot make a node transmit in the slot of another
    node, in any order. -/
theorem safe_incomplete_rt_no_foreign_tx (own : Nat → UInt8) (ctx : Ctx)
    (nodes : List NodeView) (k : Nat) :
    (dataSlotW own ctx nodes k).1 = .tx ↔ own k = ctx.myIdx := by
  unfold dataSlotW
  by_cases h : own k = ctx.myIdx
  · simp [h]
  · simp only [beq_iff_eq, h, ite_false]
    split <;> simp

/-- SAFE. With an empty routing table a node sleeps in every data slot that
    is not its own, in any order: it can send, it cannot relay. -/
theorem safe_empty_rt_sleeps (own : Nat → UInt8) (ctx : Ctx) (k : Nat)
    (h : own k ≠ ctx.myIdx) : dataSlotW own ctx [] k = (.sleep, 0) := by
  have : findDataSlotOwner ctx [] (own k) = 0 := rfl
  simp [dataSlotW, h, this]

/-! ## 5. A table rebuilt in the middle of a superframe

The slot handler reads the table at every slot transition (`ForEachSlot` in
`OnSlotTransition`, lora_mesh_protocol.cpp:1361). A rebuild at position `c`
means: the old table up to `c`, the new one from `c`. -/

/-- Data transmissions of one node in a superframe in which it follows `tx1`
    before position `c` and `tx2` from `c`. -/
def mixedTx (tx1 tx2 : Nat → Bool) (S c : Nat) : Nat :=
  (List.range S).countP fun q => if q < c then tx1 q else tx2 q

/-- SAFE. A rebuild before the first data slot of both tables changes
    nothing: the node transmits exactly in the slots of the new table. This
    is where the firmware rebuilds: a follower while it processes the beacon
    (network_service.cpp:3380), the manager at the superframe start (3495,
    3628). -/
theorem safe_rebuild_before_data_band (tx1 tx2 : Nat → Bool) (S c : Nat)
    (h : ∀ q, q < c → tx1 q = false ∧ tx2 q = false) :
    mixedTx tx1 tx2 S c = (List.range S).countP tx2 := by
  unfold mixedTx
  apply List.countP_congr
  intro q _
  by_cases hq : q < c
  · simp [hq, (h q hq).2, (h q hq).1]
  · simp [hq]

/-- The three orders have no data TX before the data band. -/
theorem no_data_tx_before_band (B : Band) (i q : Nat) (hq : q < B.base) :
    txAsc B i q = false ∧ txValley B i q = false ∧ txInter B i q = false := by
  refine ⟨?_, ?_, ?_⟩
  · cases h : txAsc B i q with
    | false => rfl
    | true => unfold txAsc at h; rw [decide_eq_true_eq] at h; exact absurd h.1 (by omega)
  · cases h : txValley B i q with
    | false => rfl
    | true => unfold txValley at h; rw [decide_eq_true_eq] at h; exact absurd h.1 (by omega)
  · cases h : txInter B i q with
    | false => rfl
    | true => unfold txInter at h; rw [decide_eq_true_eq] at h; exact absurd h.1 (by omega)

/-- RISK, only if a rebuild ever lands inside the data band (a node whose
    clock is far off, see the maintainers' note on the start-time anchor). The
    4-node line, rebuilt for a fifth node at the worst position (every
    position up to slot 20, past the end of both data bands). Most data
    transmissions of one node in that superframe: firmware 3, valley 4,
    interleaved 4, where 2 is the normal number. Rebuilt for a sync band one
    slot longer: 3 in the three orders. Fewest, when the band shrinks from 5
    nodes to 4: firmware 1, valley 0, interleaved 0. -/
theorem risk_mid_band_rebuild :
    let worst := fun (tx : Band → Nat → Nat → Bool) (B B' : Band) =>
      ((List.range 4).flatMap fun i => (List.range 21).map fun c =>
        mixedTx (tx B i) (tx B' i) 181 c).foldl max 0
    let least := fun (tx : Band → Nat → Nat → Bool) (B B' : Band) =>
      ((List.range 4).flatMap fun i => (List.range 21).map fun c =>
        mixedTx (tx B i) (tx B' i) 181 c).foldl min 99
    [worst txAsc ⟨181, 8, 4, 2⟩ ⟨181, 9, 5, 2⟩, worst txValley ⟨181, 8, 4, 2⟩ ⟨181, 9, 5, 2⟩,
     worst txInter ⟨181, 8, 4, 2⟩ ⟨181, 9, 5, 2⟩] = [3, 4, 4] ∧
    [worst txAsc ⟨181, 8, 4, 2⟩ ⟨181, 9, 4, 2⟩, worst txValley ⟨181, 8, 4, 2⟩ ⟨181, 9, 4, 2⟩,
     worst txInter ⟨181, 8, 4, 2⟩ ⟨181, 9, 4, 2⟩] = [3, 3, 3] ∧
    [least txAsc ⟨181, 9, 5, 2⟩ ⟨181, 8, 4, 2⟩, least txValley ⟨181, 9, 5, 2⟩ ⟨181, 8, 4, 2⟩,
     least txInter ⟨181, 9, 5, 2⟩ ⟨181, 8, 4, 2⟩] = [1, 0, 0] := by
  decide +kernel

/-! ## 6. Selective control RX under the same disturbances

`controlSlotSel` (Energy.lean) listens in a control slot when the superframe
is a scan superframe, or the index is heard directly, or no routing entry
carries the index. -/

/-- RISK. Outside a scan superframe a node sleeps in the control slot of
    every index that it knows through the routing table and does not hear
    directly. This is the intended saving, and it is also a trap: a neighbour
    that fades for 3 superframes stops being "heard"
    (`HeardDirectlyWithin`, slot_scheduler.cpp:224), keeps its routing entry
    through another neighbour, and from then on is never listened to in the
    control band. The firmware today listens to every index and recovers the
    link at the next frame that gets through. The same holds for a link that
    appears between two nodes that already know each other through the
    routing table. -/
theorem risk_selective_sleeps_known_unheard (ctx : Ctx) (nodes : List NodeView) (i : Nat)
    (hme : i ≠ ctx.myIdx.toNat) (hknown : knownIdx ctx nodes i.toUInt8 = true)
    (hunheard : findDataSlotOwner ctx nodes i.toUInt8 = 0) :
    controlSlotSel false ctx nodes i = (.sleep, 0) ∧
    (controlSlot ctx i).1 = .controlRx := by
  constructor
  · simp [controlSlotSel, hme, hknown, hunheard]
  · simp [controlSlot, hme]

/-- FIXED by the scan superframe: in a scan superframe the table is the
    firmware's table, so every index is listened to again
    (`sel_scan_is_firmware`). With one scan superframe every `K`, a link that
    appears or comes back at any superframe `t` is listened to at most
    `K - 1` superframes later, where the firmware listens at once. -/
theorem fixed_selective_scan_period (K t : Nat) (hK : 0 < K) :
    ∃ j, j < K ∧ (t + j) % K = 0 := by
  refine ⟨(K - t % K) % K, Nat.mod_lt _ hK, ?_⟩
  have h1 := Nat.mod_lt t hK
  by_cases h0 : t % K = 0
  · rw [h0, Nat.sub_zero, Nat.mod_self, Nat.add_zero]; exact h0
  · rw [Nat.mod_eq_of_lt (by omega : K - t % K < K), Nat.add_mod,
      Nat.mod_eq_of_lt (by omega : K - t % K < K)]
    have : t % K + (K - t % K) = K := by omega
    rw [this, Nat.mod_self]

/-- SAFE. Selective control RX changes no transmission, so stale beacon
    values and a mid-superframe rebuild disturb it exactly as they disturb
    the firmware's control band today (`sel_tx_same`). The control slot of
    index `i` is slot `sync + i`: it does not depend on the node count, only
    on the sync depth. -/
theorem safe_selective_tx_unchanged (scan : Bool) (ctx : Ctx) (nodes : List NodeView)
    (plan : Plan) (hop : UInt8) (pos : Nat) :
    ((slotAtSel scan ctx nodes plan hop pos).type = .controlTx
      ↔ (slotAt ctx nodes plan hop pos).type = .controlTx) ∧
    ((slotAtSel scan ctx nodes plan hop pos).type = .tx
      ↔ (slotAt ctx nodes plan hop pos).type = .tx) :=
  sel_tx_same scan ctx nodes plan hop pos

end LoRaMesher.SlotOpt
