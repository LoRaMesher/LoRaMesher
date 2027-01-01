/-
  LoRaMesher.Reliab.Windows
  `DeliveryWindows` (src/protocols/reliability/delivery_windows.cpp): the
  per-stream sliding window that de-duplicates the delivery of reliable
  messages (DATA_RELIABLE and DATA_GROUP with request_acks) to the application.
-/
import LoRaMesher.Reliab.Time

namespace LoRaMesher.Reliab

/-- `DeliveryWindows::kWindow`. -/
def kWindow : Nat := 32

/-- `DeliveryWindows::Stream` without its table fields. -/
structure Stream where
  highest : UInt8
  bitmap : UInt32
  lastTs : UInt32
  deriving DecidableEq, Repr

-- mirrors: src/protocols/reliability/delivery_windows.cpp::DeliveryWindows::Start
/-- `DeliveryWindows::Start` (delivery_windows.cpp:138-142). -/
def Stream.start (seq : UInt8) (ts : UInt32) : Stream :=
  { highest := seq, bitmap := 1, lastTs := ts }

/-- The sender-restart test (delivery_windows.cpp:26-27):
    `ts_delta < -static_cast<int32_t>(restart_regression_ms)`. -/
def restarted (st : Stream) (ts regression : UInt32) : Bool :=
  decide (toS32 (ts - st.lastTs) < - toS32 regression)

/-- The timestamp update of delivery_windows.cpp:31-33. -/
def Stream.touch (st : Stream) (ts : UInt32) : Stream :=
  if 0 < toS32 (ts - st.lastTs) then { st with lastTs := ts } else st

/-- The sequence part of `Accept` (delivery_windows.cpp:35-56). The 8-bit
    comparisons are written on the values of the 8-bit differences. -/
def Stream.acceptCore (st : Stream) (seq : UInt8) (ts : UInt32) : Stream × Bool :=
  let ahead : UInt8 := seq - st.highest
  if ahead.toNat = 0 then (st, false)
  else if ahead.toNat < 128 then
    ({ st with
        bitmap := if 32 ≤ ahead.toNat then 1 else (st.bitmap <<< ahead.toUInt32) ||| 1,
        highest := seq }, true)
  else
    let behind : UInt8 := st.highest - seq
    if 32 ≤ behind.toNat then (Stream.start seq ts, true)
    else
      let bit : UInt32 := 1 <<< behind.toUInt32
      if st.bitmap &&& bit != 0 then (st, false)
      else ({ st with bitmap := st.bitmap ||| bit }, true)

-- mirrors: src/protocols/reliability/delivery_windows.cpp::DeliveryWindows::Accept
/-- `DeliveryWindows::Accept` for a stream that already exists
    (delivery_windows.cpp:24-56). Returns the stream and `true` when the
    message is new (to be delivered). -/
def Stream.accept (st : Stream) (seq : UInt8) (ts regression : UInt32) : Stream × Bool :=
  if restarted st ts regression then (Stream.start seq ts, true)
  else (st.touch ts).acceptCore seq ts

/-- What the window remembers: `q` is at most 31 behind `highest` and its bit
    is set ("Bit b set: highest - b has been seen", delivery_windows.hpp:82). -/
def Stream.seen (st : Stream) (q : UInt8) : Bool :=
  decide ((st.highest - q).toNat < kWindow) && st.bitmap.toNat.testBit (st.highest - q).toNat

/-- Invariant: the highest sequence itself is marked as seen (bit 0). `Start`
    establishes it, `Accept` keeps it, `RestoreStreams` refuses a stream
    without it (delivery_windows.cpp:85). -/
def Stream.Wf (st : Stream) : Prop := st.bitmap.toNat.testBit 0 = true

/-! ### Bit lemmas -/

theorem testBit_one (j : Nat) : Nat.testBit 1 j = decide (j = 0) := by
  have := @Nat.testBit_two_pow 0 j
  simp only [Nat.pow_zero] at this
  rw [this]; simp [eq_comm]

theorem and_two_pow_ne_zero (x b : Nat) : (x &&& 2 ^ b ≠ 0) ↔ x.testBit b = true := by
  constructor
  · intro h
    cases hb : x.testBit b with
    | true => rfl
    | false =>
      exfalso; apply h
      apply Nat.eq_of_testBit_eq
      intro i
      simp only [Nat.testBit_and, Nat.testBit_two_pow, Nat.zero_testBit]
      by_cases hi : b = i
      · subst hi; simp [hb]
      · simp [hi]
  · intro h h0
    have : (x &&& 2 ^ b).testBit b = true := by
      simp [Nat.testBit_and, h]
    rw [h0] at this; simp at this

/-- The C++ bit test `(bitmap & (1u << behind)) != 0` reads bit `behind`. -/
theorem bitTest_eq (bm : UInt32) (b : UInt8) (hb : b.toNat < 32) :
    (bm &&& ((1 : UInt32) <<< b.toUInt32) != 0) = bm.toNat.testBit b.toNat := by
  have h2 : (2 : Nat) ^ b.toNat < 2 ^ 32 := Nat.pow_lt_pow_right (by decide) hb
  have hv : (bm &&& ((1 : UInt32) <<< b.toUInt32)).toNat = bm.toNat &&& 2 ^ b.toNat := by
    simp only [UInt32.toNat_and, UInt32.toNat_shiftLeft, UInt8.toNat_toUInt32]
    rw [Nat.mod_eq_of_lt hb]
    simp only [UInt32.toNat_one, Nat.one_shiftLeft]
    rw [Nat.mod_eq_of_lt h2]
  cases ht : bm.toNat.testBit b.toNat with
  | true =>
    have := (and_two_pow_ne_zero bm.toNat b.toNat).mpr ht
    simp only [bne_iff_ne, ne_eq, ← UInt32.toNat_inj, hv]
    simpa using this
  | false =>
    have : bm.toNat &&& 2 ^ b.toNat = 0 := by
      cases h0 : decide (bm.toNat &&& 2 ^ b.toNat = 0) with
      | true => simpa using h0
      | false =>
        have := (and_two_pow_ne_zero bm.toNat b.toNat).mp (by simpa using h0)
        rw [ht] at this; cases this
    simp [bne, ← UInt32.toNat_inj, hv, this]

theorem toNat_shift_or_one (bm : UInt32) (a : UInt8) (ha : a.toNat < 32) (j : Nat) (hj : j < 32) :
    ((bm <<< a.toUInt32) ||| 1).toNat.testBit j
      = ((decide (a.toNat ≤ j) && bm.toNat.testBit (j - a.toNat)) || decide (j = 0)) := by
  simp only [UInt32.toNat_or, UInt32.toNat_shiftLeft, UInt8.toNat_toUInt32, UInt32.toNat_one,
    Nat.testBit_or, Nat.testBit_mod_two_pow, Nat.testBit_shiftLeft, testBit_one]
  rw [Nat.mod_eq_of_lt ha]
  simp [hj]

theorem toNat_or_bit (bm : UInt32) (b : UInt8) (hb : b.toNat < 32) (j : Nat) :
    (bm ||| ((1 : UInt32) <<< b.toUInt32)).toNat.testBit j
      = (bm.toNat.testBit j || decide (b.toNat = j)) := by
  have h2 : (2 : Nat) ^ b.toNat < 2 ^ 32 := Nat.pow_lt_pow_right (by decide) hb
  simp only [UInt32.toNat_or, UInt32.toNat_shiftLeft, UInt8.toNat_toUInt32, UInt32.toNat_one,
    Nat.testBit_or, Nat.one_shiftLeft]
  rw [Nat.mod_eq_of_lt hb, Nat.mod_eq_of_lt h2, Nat.testBit_two_pow]

/-! ### Exact behaviour of `Accept` -/

@[simp] theorem touch_highest (st : Stream) (ts : UInt32) : (st.touch ts).highest = st.highest := by
  unfold Stream.touch; split <;> rfl
@[simp] theorem touch_bitmap (st : Stream) (ts : UInt32) : (st.touch ts).bitmap = st.bitmap := by
  unfold Stream.touch; split <;> rfl

theorem core_dup (st : Stream) (seq : UInt8) (ts : UInt32)
    (h0 : (seq - st.highest).toNat = 0) : st.acceptCore seq ts = (st, false) := by
  simp [Stream.acceptCore, h0]

theorem core_ahead_far (st : Stream) (seq : UInt8) (ts : UInt32)
    (h1 : 32 ≤ (seq - st.highest).toNat) (h2 : (seq - st.highest).toNat < 128) :
    st.acceptCore seq ts = ({ st with bitmap := 1, highest := seq }, true) := by
  have h0 : (seq - st.highest).toNat ≠ 0 := by omega
  simp [Stream.acceptCore, h0, h1, h2]

theorem core_ahead_near (st : Stream) (seq : UInt8) (ts : UInt32)
    (h0 : (seq - st.highest).toNat ≠ 0) (h1 : (seq - st.highest).toNat < 32) :
    st.acceptCore seq ts =
      ({ st with bitmap := (st.bitmap <<< (seq - st.highest).toUInt32) ||| 1, highest := seq },
        true) := by
  have h2 : (seq - st.highest).toNat < 128 := by omega
  have h3 : ¬ 32 ≤ (seq - st.highest).toNat := by omega
  simp [Stream.acceptCore, h0, h2, h3]

theorem core_far_behind (st : Stream) (seq : UInt8) (ts : UInt32)
    (h2 : 128 ≤ (seq - st.highest).toNat) (h3 : 32 ≤ (st.highest - seq).toNat) :
    st.acceptCore seq ts = (Stream.start seq ts, true) := by
  have h0 : (seq - st.highest).toNat ≠ 0 := by omega
  have h1 : ¬ (seq - st.highest).toNat < 128 := by omega
  simp [Stream.acceptCore, h0, h1, h3]

theorem core_behind (st : Stream) (seq : UInt8) (ts : UInt32)
    (h2 : 128 ≤ (seq - st.highest).toNat) (h3 : (st.highest - seq).toNat < 32) :
    st.acceptCore seq ts =
      if st.bitmap.toNat.testBit (st.highest - seq).toNat then (st, false)
      else ({ st with bitmap := st.bitmap ||| ((1 : UInt32) <<< (st.highest - seq).toUInt32) },
        true) := by
  have h0 : (seq - st.highest).toNat ≠ 0 := by omega
  have h1 : ¬ (seq - st.highest).toNat < 128 := by omega
  have h4 : ¬ 32 ≤ (st.highest - seq).toNat := by omega
  simp only [Stream.acceptCore, h0, h1, h4, ↓reduceIte, bitTest_eq _ _ h3]

theorem seen_congr (st st' : Stream) (q : UInt8) (hh : st'.highest = st.highest)
    (hb : st'.bitmap = st.bitmap) : st'.seen q = st.seen q := by
  simp [Stream.seen, hh, hb]

@[simp] theorem touch_seen (st : Stream) (ts : UInt32) (q : UInt8) :
    (st.touch ts).seen q = st.seen q :=
  seen_congr _ _ _ (touch_highest st ts) (touch_bitmap st ts)

theorem start_seen (seq : UInt8) (ts : UInt32) (q : UInt8) :
    (Stream.start seq ts).seen q = decide (q = seq) := by
  simp only [Stream.seen, Stream.start, UInt32.toNat_one, testBit_one, kWindow]
  have hsub := UInt8.toNat_sub seq q
  have := seq.toNat_lt; have := q.toNat_lt
  by_cases h : q = seq
  · subst h; simp
  · have hne : q.toNat ≠ seq.toNat := fun e => h (UInt8.toNat_inj.mp e)
    have : (seq - q).toNat ≠ 0 := by rw [hsub]; omega
    simp [h, this]

/-- What the sequence part answers and what it remembers afterwards, for a
    well-formed stream: the verdict is "duplicate" exactly when the sequence is
    remembered. -/
theorem core_false_iff (st : Stream) (hwf : st.Wf) (seq : UInt8) (ts : UInt32) :
    (st.acceptCore seq ts).2 = false ↔ st.seen seq = true := by
  have hsub := UInt8.toNat_sub seq st.highest
  have hsub' := UInt8.toNat_sub st.highest seq
  have := seq.toNat_lt; have := st.highest.toNat_lt
  by_cases h0 : (seq - st.highest).toNat = 0
  · rw [core_dup st seq ts h0]
    have hz : (st.highest - seq).toNat = 0 := by omega
    simp only [Stream.seen, hz, kWindow, true_iff]
    simpa [Stream.Wf] using hwf
  · by_cases h2 : (seq - st.highest).toNat < 128
    · have hn : ¬ (st.highest - seq).toNat < 32 := by omega
      by_cases h1 : 32 ≤ (seq - st.highest).toNat
      · rw [core_ahead_far st seq ts h1 h2]; simp [Stream.seen, kWindow, hn]
      · rw [core_ahead_near st seq ts h0 (by omega)]; simp [Stream.seen, kWindow, hn]
    · by_cases h3 : 32 ≤ (st.highest - seq).toNat
      · rw [core_far_behind st seq ts (by omega) h3]
        have hn : ¬ (st.highest - seq).toNat < 32 := by omega
        simp [Stream.seen, kWindow, hn]
      · have h3' : (st.highest - seq).toNat < 32 := by omega
        rw [core_behind st seq ts (by omega) h3']
        cases hbit : st.bitmap.toNat.testBit (st.highest - seq).toNat <;>
          simp [Stream.seen, kWindow, h3', hbit]

/-- EXACT CONDITION OF A "DUPLICATE" VERDICT. `Accept` reports a message as a
    duplicate (not delivered) exactly when no sender restart is detected and
    the window remembers that sequence value. Every false positive (a new
    message dropped) and every true positive is an instance of this. -/
theorem accept_false_iff (st : Stream) (hwf : st.Wf) (seq : UInt8) (ts regression : UInt32) :
    (st.accept seq ts regression).2 = false ↔
      (restarted st ts regression = false ∧ st.seen seq = true) := by
  unfold Stream.accept
  by_cases hr : restarted st ts regression = true
  · simp [hr]
  · have hwf' : (st.touch ts).Wf := by simpa [Stream.Wf] using hwf
    simp only [hr, Bool.false_eq_true, ↓reduceIte, core_false_iff _ hwf', touch_seen]
    simp

theorem core_wf (st : Stream) (hwf : st.Wf) (seq : UInt8) (ts : UInt32) :
    (st.acceptCore seq ts).1.Wf := by
  have hsub := UInt8.toNat_sub seq st.highest
  have hsub' := UInt8.toNat_sub st.highest seq
  have := seq.toNat_lt; have := st.highest.toNat_lt
  have hwf0 : st.bitmap.toNat.testBit 0 = true := hwf
  by_cases h0 : (seq - st.highest).toNat = 0
  · rw [core_dup st seq ts h0]; exact hwf
  · by_cases h2 : (seq - st.highest).toNat < 128
    · by_cases h1 : 32 ≤ (seq - st.highest).toNat
      · rw [core_ahead_far st seq ts h1 h2]; simp [Stream.Wf]
      · rw [core_ahead_near st seq ts h0 (by omega)]
        simp only [Stream.Wf]
        rw [toNat_shift_or_one _ _ (by omega) 0 (by decide)]; simp
    · by_cases h3 : 32 ≤ (st.highest - seq).toNat
      · rw [core_far_behind st seq ts (by omega) h3]; simp [Stream.Wf, Stream.start]
      · have h3' : (st.highest - seq).toNat < 32 := by omega
        rw [core_behind st seq ts (by omega) h3']
        split
        · exact hwf
        · simp only [Stream.Wf]
          rw [toNat_or_bit _ _ h3', hwf0]; rfl

/-- `Accept` keeps the invariant. -/
theorem accept_wf (st : Stream) (hwf : st.Wf) (seq : UInt8) (ts regression : UInt32) :
    (st.accept seq ts regression).1.Wf := by
  unfold Stream.accept
  split
  · simp [Stream.Wf, Stream.start]
  · exact core_wf _ (by simpa [Stream.Wf] using hwf) seq ts

/-- How the sequence part changes what the window remembers, when the arrival
    is not a full window or more behind: the new sequence is added, and an old
    one stays exactly when it is still within 31 of the highest. -/
theorem core_seen (st : Stream) (hwf : st.Wf) (seq : UInt8) (ts : UInt32) (q : UInt8)
    (hfar : ¬ (128 ≤ (seq - st.highest).toNat ∧ 32 ≤ (st.highest - seq).toNat)) :
    (st.acceptCore seq ts).1.seen q
      = (decide (q = seq) && decide (((st.acceptCore seq ts).1.highest - q).toNat < kWindow)
          || (st.seen q && decide (((st.acceptCore seq ts).1.highest - q).toNat < kWindow))) := by
  have hsub := UInt8.toNat_sub seq st.highest
  have hsub' := UInt8.toNat_sub st.highest seq
  have hq := UInt8.toNat_sub st.highest q
  have hsq := UInt8.toNat_sub seq q
  have := seq.toNat_lt; have := st.highest.toNat_lt; have := q.toNat_lt
  have hwf0 : st.bitmap.toNat.testBit 0 = true := hwf
  have hqs : (q = seq) ↔ (seq - q).toNat = 0 := by
    constructor
    · intro e; subst e; simp
    · intro e; apply UInt8.toNat_inj.mp; rw [hsq] at e; omega
  by_cases h0 : (seq - st.highest).toNat = 0
  · rw [core_dup st seq ts h0]
    have e : seq = st.highest := by apply UInt8.toNat_inj.mp; omega
    subst e
    simp only [Stream.seen, kWindow]
    by_cases hqe : q = st.highest
    · rw [hqe]; simp [hwf0]
    · by_cases hlt : (st.highest - q).toNat < 32 <;> simp [hqe, hlt]
  · by_cases h2 : (seq - st.highest).toNat < 128
    · by_cases h1 : 32 ≤ (seq - st.highest).toNat
      · rw [core_ahead_far st seq ts h1 h2]
        simp only [Stream.seen, kWindow, UInt32.toNat_one, testBit_one]
        by_cases hq0 : (seq - q).toNat = 0
        · simp [hqs.mpr hq0]
        · have hne : ¬ q = seq := fun e => hq0 (hqs.mp e)
          by_cases hb : (seq - q).toNat < 32
          · have ha : ¬ (st.highest - q).toNat < 32 := by omega
            simp [hne, hq0, ha]
          · simp [hne, hq0, hb]
      · have h1' : (seq - st.highest).toNat < 32 := by omega
        rw [core_ahead_near st seq ts h0 h1']
        simp only [Stream.seen, kWindow]
        by_cases hb : (seq - q).toNat < 32
        · rw [toNat_shift_or_one _ _ h1' _ hb]
          simp only [hb, decide_true, Bool.true_and, Bool.and_true]
          by_cases hq0 : (seq - q).toNat = 0
          · simp [hqs.mpr hq0]
          · have hne : ¬ q = seq := fun e => hq0 (hqs.mp e)
            simp only [hq0, decide_false, Bool.or_false, hne, Bool.false_or]
            by_cases hge : (seq - st.highest).toNat ≤ (seq - q).toNat
            · have e : (st.highest - q).toNat = (seq - q).toNat - (seq - st.highest).toNat := by
                omega
              rw [e]
              have : (seq - q).toNat - (seq - st.highest).toNat < 32 := by omega
              simp [hge, this]
            · have : ¬ (st.highest - q).toNat < 32 := by omega
              simp [hge, this]
        · simp [hb]
    · have h3' : (st.highest - seq).toNat < 32 := by omega
      rw [core_behind st seq ts (by omega) h3']
      have hqs2 : (q = seq) ↔ (st.highest - seq).toNat = (st.highest - q).toNat := by
        constructor
        · intro e; subst e; rfl
        · intro e; apply UInt8.toNat_inj.mp; omega
      split
      · rename_i hbit
        simp only [Stream.seen, kWindow]
        by_cases hqe : q = seq
        · subst hqe; simp [h3', hbit]
        · by_cases hlt : (st.highest - q).toNat < 32 <;> simp [hqe, hlt]
      · simp only [Stream.seen, kWindow]
        rw [toNat_or_bit _ _ h3']
        by_cases hqe : q = seq
        · subst hqe; simp [h3']
        · have hx : ¬ (st.highest - seq).toNat = (st.highest - q).toNat :=
            fun e => hqe (hqs2.mpr e)
          by_cases hlt : (st.highest - q).toNat < 32 <;> simp [hqe, hlt, hx]

/-- AT MOST ONCE INSIDE THE WINDOW. Once the window remembers `q`, any number
    of later arrivals leave it remembered, provided no step is a detected
    restart, no step is a sequence a full window or more behind, and `q` stays
    within 31 of the highest sequence. -/
def Keeps (q : UInt8) (regression : UInt32) : Stream → List (UInt8 × UInt32) → Prop
  | _, [] => True
  | st, (seq, ts) :: rest =>
      restarted st ts regression = false ∧
      ¬ (128 ≤ (seq - st.highest).toNat ∧ 32 ≤ (st.highest - seq).toNat) ∧
      ((st.accept seq ts regression).1.highest - q).toNat < kWindow ∧
      Keeps q regression (st.accept seq ts regression).1 rest

/-- Run a list of arrivals through one stream. -/
def Stream.run (st : Stream) (regression : UInt32) : List (UInt8 × UInt32) → Stream
  | [] => st
  | (seq, ts) :: rest => Stream.run (st.accept seq ts regression).1 regression rest

theorem seen_step (st : Stream) (hwf : st.Wf) (q seq : UInt8) (ts regression : UInt32)
    (hs : st.seen q = true)
    (hr : restarted st ts regression = false)
    (hfar : ¬ (128 ≤ (seq - st.highest).toNat ∧ 32 ≤ (st.highest - seq).toNat))
    (hin : ((st.accept seq ts regression).1.highest - q).toNat < kWindow) :
    (st.accept seq ts regression).1.seen q = true := by
  unfold Stream.accept at hin ⊢
  simp only [hr, Bool.false_eq_true, ↓reduceIte] at hin ⊢
  rw [core_seen _ (by simpa [Stream.Wf] using hwf) seq ts q (by simpa using hfar)]
  simp [hin, hs]

theorem at_most_once_in_window (q : UInt8) (regression : UInt32)
    (arrivals : List (UInt8 × UInt32)) (st : Stream) (hwf : st.Wf)
    (hs : st.seen q = true) (hk : Keeps q regression st arrivals) :
    (st.run regression arrivals).Wf ∧ (st.run regression arrivals).seen q = true := by
  induction arrivals generalizing st with
  | nil => exact ⟨hwf, hs⟩
  | cons a rest ih =>
    obtain ⟨seq, ts⟩ := a
    obtain ⟨hr, hfar, hin, hrest⟩ := hk
    exact ih _ (accept_wf st hwf seq ts regression)
      (seen_step st hwf q seq ts regression hs hr hfar hin) hrest

/-- Consequence: a later copy of `q` is not delivered again. -/
theorem duplicate_rejected_after (q : UInt8) (regression : UInt32)
    (arrivals : List (UInt8 × UInt32)) (st : Stream) (hwf : st.Wf)
    (hs : st.seen q = true) (hk : Keeps q regression st arrivals) (ts : UInt32)
    (hr : restarted (st.run regression arrivals) ts regression = false) :
    ((st.run regression arrivals).accept q ts regression).2 = false := by
  have h := at_most_once_in_window q regression arrivals st hwf hs hk
  exact (accept_false_iff _ h.1 q ts regression).mpr ⟨hr, h.2⟩

/-- After `Accept`, whatever the verdict, the window remembers the sequence. -/
theorem accept_then_seen (st : Stream) (hwf : st.Wf) (seq : UInt8) (ts regression : UInt32) :
    (st.accept seq ts regression).1.seen seq = true := by
  unfold Stream.accept
  split
  · simp [start_seen]
  · have hsub := UInt8.toNat_sub seq (st.touch ts).highest
    have hsub' := UInt8.toNat_sub (st.touch ts).highest seq
    have := seq.toNat_lt; have := (st.touch ts).highest.toNat_lt
    by_cases hfar : 128 ≤ (seq - (st.touch ts).highest).toNat ∧
        32 ≤ ((st.touch ts).highest - seq).toNat
    · rw [core_far_behind _ seq ts hfar.1 hfar.2]; simp [start_seen]
    · rw [core_seen _ (by simpa [Stream.Wf] using hwf) seq ts seq hfar]
      have : (((st.touch ts).acceptCore seq ts).1.highest - seq).toNat < kWindow := by
        simp only [kWindow]
        by_cases h0 : (seq - (st.touch ts).highest).toNat = 0
        · rw [core_dup _ seq ts h0]; simp only; omega
        · by_cases h2 : (seq - (st.touch ts).highest).toNat < 128
          · by_cases h1 : 32 ≤ (seq - (st.touch ts).highest).toNat
            · rw [core_ahead_far _ seq ts h1 h2]; simp
            · rw [core_ahead_near _ seq ts h0 (by omega)]; simp
          · have h3' : ((st.touch ts).highest - seq).toNat < 32 := by omega
            rw [core_behind _ seq ts (by omega) h3']
            split <;> simpa using h3'
      simp [this]

/-- The next sequence of the stream (highest + 1) is always new. -/
theorem accept_next (st : Stream) (ts regression : UInt32)
    (hr : restarted st ts regression = false) :
    (st.accept (st.highest + 1) ts regression).2 = true ∧
    (st.accept (st.highest + 1) ts regression).1.highest = st.highest + 1 := by
  have h1 : (st.highest + 1 - (st.touch ts).highest).toNat = 1 := by
    have := st.highest.toNat_lt
    simp only [touch_highest, UInt8.toNat_sub, UInt8.toNat_add]; simp; omega
  unfold Stream.accept
  simp only [hr, Bool.false_eq_true, ↓reduceIte]
  rw [core_ahead_near _ _ ts (by omega) (by omega)]
  exact ⟨rfl, rfl⟩

end LoRaMesher.Reliab
