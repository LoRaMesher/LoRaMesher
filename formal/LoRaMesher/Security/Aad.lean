/-
  LoRaMesher.Security.Aad
  DESIGN STUDY, not a mirror of firmware code. Frame protection does not exist
  on `release/3.0.0`. This file fixes the encoding of the data that the
  integrity tag covers and proves that the encoding is injective.

  The cipher is not modelled. The tag function is an abstract function
  `mac : Bytes → Tag` for one fixed key. Every theorem that needs more than
  "the same input gives the same tag" states it as the hypothesis
  `Function.Injective mac`. A real 32-bit tag is not injective: that
  hypothesis stands for "no tag collision happened", which a 4-byte tag
  gives with probability `1 - 2^-32` for each forged frame. Nothing here is
  a statement about AES or CMAC.

  What the tag covers ("authenticated data"):

    domain(1) ‖ network_id(2) ‖ owner(2) ‖ time(4) ‖ slot(2) ‖ tx(2) ‖ frame

  `frame` is the frame as sent, from the first byte of the BaseHeader
  (destination, source, type, payload_size, payload). The 13 bytes in front
  are the context. In the slot-clock design none of them is sent: sender and
  receiver each take them from their own state.
-/
import LoRaMesher.Codec.Bytes

namespace LoRaMesher.Security

open LoRaMesher.Codec

/-- The context of one transmission. `owner` is the node that started the
    current term (the manager named in the beacons of that term). It stays
    defined during an election, until a beacon of a new term is confirmed.
    `time` is the network time: term in the high 20 bits, superframe counter
    in the low 12 bits. `tx` is reserved and sent as zero in stage 1. -/
structure Ctx where
  domain : UInt8
  netId : UInt16
  owner : UInt16
  time : UInt32
  slot : UInt16
  tx : UInt16
  deriving DecidableEq, Repr

/-- The 13 context bytes, little endian, fixed width. -/
def Ctx.encode (c : Ctx) : Bytes :=
  w8 c.domain ++ w16 c.netId ++ w16 c.owner ++ w32 c.time ++ w16 c.slot ++ w16 c.tx

/-- The input of the tag. -/
def aad (c : Ctx) (frame : Bytes) : Bytes := c.encode ++ frame

theorem ctx_encode_length (c : Ctx) : c.encode.length = 13 := rfl

/-- The context bytes determine the context. -/
theorem ctx_encode_inj {a b : Ctx} {fa fb : Bytes}
    (h : a.encode ++ fa = b.encode ++ fb) : a = b ∧ fa = fb := by
  obtain ⟨d1, n1, m1, t1, s1, x1⟩ := a
  obtain ⟨d2, n2, m2, t2, s2, x2⟩ := b
  simp only [Ctx.encode, w8, w16, w32, List.cons_append, List.nil_append,
    List.cons.injEq] at h
  obtain ⟨hd, hn0, hn1, hm0, hm1, ht0, ht1, ht2, ht3, hs0, hs1, hx0, hx1, hf⟩ := h
  have hn : n1 = n2 := w16_inj (by simp [w16, hn0, hn1])
  have hm : m1 = m2 := w16_inj (by simp [w16, hm0, hm1])
  have ht : t1 = t2 := w32_inj (by simp [w32, ht0, ht1, ht2, ht3])
  have hs : s1 = s2 := w16_inj (by simp [w16, hs0, hs1])
  have hx : x1 = x2 := w16_inj (by simp [w16, hx0, hx1])
  subst hd hn hm ht hs hx
  exact ⟨rfl, hf⟩

/-- PROVEN (encoding). Two tag inputs are equal only when the context and the
    frame are equal. No hypothesis. -/
theorem safe_aad_injective {a b : Ctx} {fa fb : Bytes} (h : aad a fa = aad b fb) :
    a = b ∧ fa = fb := ctx_encode_inj h

/-! ## The frame: BaseHeader then payload -/

/-- `BaseHeader` (6 bytes) followed by the payload, as on the wire. -/
def frameBytes (dst src : UInt16) (type : UInt8) (payload : Bytes) : Bytes :=
  w16 dst ++ w16 src ++ [type, UInt8.ofNat payload.length] ++ payload

/-- PROVEN (encoding). The frame bytes determine destination, source, message
    type and payload. No hypothesis. -/
theorem frameBytes_inj {d1 d2 s1 s2 : UInt16} {t1 t2 : UInt8} {p1 p2 : Bytes}
    (h : frameBytes d1 s1 t1 p1 = frameBytes d2 s2 t2 p2) :
    d1 = d2 ∧ s1 = s2 ∧ t1 = t2 ∧ p1 = p2 := by
  simp only [frameBytes, w16, List.cons_append, List.nil_append, List.cons.injEq] at h
  obtain ⟨hd0, hd1, hs0, hs1, ht, _, hp⟩ := h
  exact ⟨w16_inj (by simp [w16, hd0, hd1]), w16_inj (by simp [w16, hs0, hs1]), ht, hp⟩

/-! ## Tag and verification over an abstract MAC -/

section Mac
variable {Tag : Type} (mac : Bytes → Tag)

/-- The tag of a frame sent in context `c`. -/
def tagOf (c : Ctx) (frame : Bytes) : Tag := mac (aad c frame)

/-- A receiver whose own context is `c` accepts `frame` with tag `t`. -/
def verifies (c : Ctx) (frame : Bytes) (t : Tag) : Prop := mac (aad c frame) = t

/-- PROVEN. An honest frame verifies at a receiver with the same context.
    No hypothesis on the MAC. -/
theorem safe_honest_tag_verifies (c : Ctx) (frame : Bytes) :
    verifies mac c frame (tagOf mac c frame) := rfl

/-- PROVEN, hypothesis: no tag collision (`Function.Injective mac`).
    Domain separation. A tag made for one context and frame verifies only
    for the same context and the same frame. So a frame made for one
    network id, term owner, network time, slot, transmitter, message type,
    destination, source or payload is not accepted as another. -/
theorem safe_domain_separation (hmac : Function.Injective mac)
    {c1 c2 : Ctx} {d1 d2 s1 s2 : UInt16} {t1 t2 : UInt8} {p1 p2 : Bytes}
    (h : verifies mac c2 (frameBytes d2 s2 t2 p2) (tagOf mac c1 (frameBytes d1 s1 t1 p1))) :
    c1 = c2 ∧ d1 = d2 ∧ s1 = s2 ∧ t1 = t2 ∧ p1 = p2 := by
  have h1 := safe_aad_injective (hmac h)
  have h2 := frameBytes_inj h1.2
  exact ⟨h1.1.symm, h2.1.symm, h2.2.1.symm, h2.2.2.1.symm, h2.2.2.2.symm⟩

/-- PROVEN, same hypothesis. A recorded frame does not verify in another
    slot or at another network time: the replay is refused by the tag
    itself. -/
theorem safe_replay_other_slot_refused (hmac : Function.Injective mac)
    {c1 c2 : Ctx} {frame : Bytes}
    (hdiff : c1.time ≠ c2.time ∨ c1.slot ≠ c2.slot) :
    ¬ verifies mac c2 frame (tagOf mac c1 frame) := by
  intro h
  have h1 := (safe_aad_injective (hmac h)).1
  rcases hdiff with h' | h' <;> exact h' (by rw [h1])

end Mac

/-! ## Encodings that do not separate (counterexamples) -/

/-- A context encoding without the slot number. -/
def Ctx.encodeNoSlot (c : Ctx) : Bytes :=
  w8 c.domain ++ w16 c.netId ++ w16 c.owner ++ w32 c.time ++ w16 c.tx

/-- COUNTEREXAMPLE. Without the slot in the tag input, a frame recorded in
    slot 3 has the same tag input in slot 7 of the same superframe. -/
theorem risk_aad_without_slot :
    ∃ c1 c2 : Ctx, c1.slot ≠ c2.slot ∧
      ∀ frame : Bytes, c1.encodeNoSlot ++ frame = c2.encodeNoSlot ++ frame :=
  ⟨⟨1, 0xBEEF, 1, 5, 3, 2⟩, ⟨1, 0xBEEF, 1, 5, 7, 2⟩, by decide, fun _ => rfl⟩

/-- A tag input that covers the payload and leaves the BaseHeader out. -/
def aadPayloadOnly (c : Ctx) (payload : Bytes) : Bytes := c.encode ++ payload

/-- COUNTEREXAMPLE. If the tag covers only the payload, a payload sealed as
    message type 0x11 (DATA) has the same tag input as type 0x45
    (SLOT_ALLOCATION). The type byte must be inside the tag input. -/
theorem risk_aad_without_header (c : Ctx) (payload : Bytes) :
    frameBytes 1 2 0x11 payload ≠ frameBytes 1 2 0x45 payload ∧
      aadPayloadOnly c payload = aadPayloadOnly c payload := by
  refine ⟨?_, rfl⟩
  intro h
  have := (frameBytes_inj h).2.2.1
  exact absurd this (by decide)

end LoRaMesher.Security
