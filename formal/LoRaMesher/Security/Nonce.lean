/-
  LoRaMesher.Security.Nonce
  DESIGN STUDY, not a mirror of firmware code on `release/3.0.0`.
  What the encryption needs from the context when payload encryption is
  switched on, and what the audit defects "two transmitters in one slot"
  (issues 198, 211, 220) mean for it.

  A counter mode (CTR, CCM) needs a value that never repeats under one key:
  two different plaintexts under one such value expose their XOR. A tag
  alone (CMAC over `Aad.aad`) has no such need: the same input gives the
  same tag and nothing else leaks. So nonce uniqueness is a requirement of
  the encryption stage only.
-/
import LoRaMesher.Security.Aad

namespace LoRaMesher.Security

open LoRaMesher.Codec

/-- A nonce made of the slot clock alone: the slot owner is implied. -/
def nonceSlotOnly (c : Ctx) : UInt16 × UInt32 × UInt16 := (c.owner, c.time, c.slot)

/-- A nonce made of the slot clock and the transmitter address. -/
def nonceWithTx (c : Ctx) : UInt16 × UInt32 × UInt16 × UInt16 :=
  (c.owner, c.time, c.slot, c.tx)

/-- COUNTEREXAMPLE (issues 198, 211, 220). Two nodes that both believe they
    own slot 9 of the same superframe build the same nonce when the nonce is
    the slot clock alone. Both are honest. With a counter mode this is a
    nonce reuse across two senders. "Each slot has one owner" is an
    assumption that the audit showed to fail in the firmware, so the nonce
    must not rest on it. -/
theorem risk_two_owners_same_nonce_without_tx :
    ∃ c1 c2 : Ctx, c1.tx ≠ c2.tx ∧ nonceSlotOnly c1 = nonceSlotOnly c2 :=
  ⟨⟨1, 0xBEEF, 1, 70000, 9, 0x0A02⟩, ⟨1, 0xBEEF, 1, 70000, 9, 0x0A03⟩, by decide, rfl⟩

/-- PROVEN. With the transmitter address in the nonce, two transmitters with
    different addresses never share a nonce, whatever their slot tables say.
    Hypothesis: the addresses differ. -/
theorem safe_two_owners_distinct_with_tx (c1 c2 : Ctx) (h : c1.tx ≠ c2.tx) :
    nonceWithTx c1 ≠ nonceWithTx c2 := by
  intro he
  simp only [nonceWithTx, Prod.mk.injEq] at he
  exact h he.2.2.2

/-- COUNTEREXAMPLE. The hypothesis "addresses differ" is needed: two devices
    provisioned with one address share every nonce of a shared slot. -/
theorem risk_duplicate_address_same_nonce :
    ∃ c1 c2 : Ctx, c1.tx = c2.tx ∧ nonceWithTx c1 = nonceWithTx c2 :=
  ⟨⟨1, 0xBEEF, 1, 70000, 9, 0x0A02⟩, ⟨1, 0xBEEF, 1, 70000, 9, 0x0A02⟩, rfl, rfl⟩

/-- A forwarded data frame keeps the origin in the BaseHeader source. A
    nonce built from that field names the origin, not the transmitter. -/
def nonceWithSource (c : Ctx) (source : UInt16) : UInt16 × UInt32 × UInt16 × UInt16 :=
  (c.owner, c.time, c.slot, source)

/-- COUNTEREXAMPLE. Two relays that forward frames of one origin in one slot
    (a defect slot) build the same nonce when the nonce takes the address
    from the BaseHeader source. The transmitter address must come from
    somewhere else: 2 more bytes in a forwarded frame, or a mode that does
    not need a unique nonce (below). -/
theorem risk_source_field_is_not_the_transmitter :
    ∃ c1 c2 : Ctx, c1.tx ≠ c2.tx ∧
      ∀ origin, nonceWithSource c1 origin = nonceWithSource c2 origin :=
  ⟨⟨1, 0xBEEF, 1, 70000, 9, 0x0A02⟩, ⟨1, 0xBEEF, 1, 70000, 9, 0x0A03⟩, by decide, fun _ => rfl⟩

/-! ## Synthetic IV: encryption that survives a repeated context -/

section Siv
variable {Tag : Type} (mac : Bytes → Tag)

/-- Counter mode started from the context alone. -/
def ctrIv (c : Ctx) (_header _plaintext : Bytes) : Ctx := c

/-- Synthetic IV (the construction of RFC 5297, here with the context as
    associated data): the tag is computed over context, header and
    PLAINTEXT, and the counter mode is started from context and tag. -/
def sivIv (c : Ctx) (header plaintext : Bytes) : Ctx × Tag :=
  (c, mac (aad c (header ++ plaintext)))

/-- COUNTEREXAMPLE. Counter mode from the context alone: a repeated context
    gives the same keystream to two different plaintexts. -/
theorem risk_ctr_repeated_context (c : Ctx) (header : Bytes) :
    ∃ p1 p2 : Bytes, p1 ≠ p2 ∧ ctrIv c header p1 = ctrIv c header p2 :=
  ⟨[0], [1], by decide, rfl⟩

/-- PROVEN, hypotheses: no tag collision (`Function.Injective mac`) and both
    headers are the 6-byte BaseHeader. With a synthetic IV two frames get
    the same keystream only when context, header and plaintext are all
    equal, that is when they are the same frame. A repeated context (two
    transmitters in one slot, a clock that went back, a cold boot) then
    exposes nothing but "the same frame was sent twice". With a real 4-byte
    tag the hypothesis fails with probability 2^-32 for each pair of
    different frames that share a context. -/
theorem safe_siv_same_iv_same_frame (hmac : Function.Injective mac)
    {c1 c2 : Ctx} {h1 h2 p1 p2 : Bytes} (hl1 : h1.length = 6) (hl2 : h2.length = 6)
    (h : sivIv mac c1 h1 p1 = sivIv mac c2 h2 p2) : c1 = c2 ∧ h1 = h2 ∧ p1 = p2 := by
  simp only [sivIv, Prod.mk.injEq] at h
  obtain ⟨hc, ht⟩ := h
  have := (safe_aad_injective (hmac ht)).2
  have := List.append_inj this (by rw [hl1, hl2])
  exact ⟨hc, this.1, this.2⟩

end Siv

end LoRaMesher.Security
