/-
  LoRaMesher.Security.Seal
  SYMBOLIC MODEL of the encryption stage of the authenticated mode
  (IMPLEMENTATION_SPEC section 20, PROTOCOL_SPEC 3.4.2.1, C++ in
  `src/security/frame_tag.cpp` and `security_engine.cpp` on the branch
  `feat/encrypted-data`). The model was written from the specification and
  the code. It is not generated from the code and nothing here is a
  statement about the C++.

  The two primitives are abstract functions:

    cmac : key → message → 16 bytes        (AES-CMAC)
    aes  : key → block → block             (one AES-128 block)

  Nothing is assumed about their strength. The only structural fact used is
  that `cmac` returns 16 bytes (`Prim.cmacLen`). Where a theorem needs "two
  different inputs gave two different outputs" it takes that as the named
  hypothesis `NoCollision f a b` for the two inputs in question. Such a
  hypothesis is a statement about one pair of inputs. For a 4-byte tag it
  fails with chance 2^-32 for a pair, for an 8-byte tag 2^-64, for the
  120 bits of a seed 2^-120, IF the primitive behaves like a random
  function. That "if" is not part of the model.

  What a frame looks like here: `head` (destination and source, 4 bytes),
  `type`, the size byte and `body` (the payload). The tag is appended. The
  wire form is a plain list of bytes, and `openWith` works on any list of
  bytes, so "a frame changed in any byte" is every list of bytes.

    tag    = first t bytes of cmac(K_tag, context ‖ tagged frame ‖ extra)
    seed   = cmac(K_seed, seed context ‖ type ‖ size ‖ tag), byte 15 := 0
    block i = aes(K_enc, seed with byte 15 := i), i = 0 .. 15
    head ^= stream[0..4), body[cl..) ^= stream[4..)

  `t` is 8 and `cl` is 1 for a sync beacon (domain 2), else 4 and 0. The
  seed context of a beacon is the domain byte and 12 zero bytes.
-/
import LoRaMesher.Security.Aad

namespace LoRaMesher.Security.Seal

open LoRaMesher.Codec LoRaMesher.Security

/-! ## Primitives and hypotheses -/

/-- The two primitives as abstract functions. `cmacLen` is the one
    structural fact used: a CMAC is 16 bytes long. -/
structure Prim where
  cmac : Bytes → Bytes → Bytes
  aes : Bytes → Bytes → Bytes
  cmacLen : ∀ k m, (cmac k m).length = 16

/-- HYPOTHESIS SHAPE. "The function `f` did not collide on the inputs `a`
    and `b`." Every theorem that needs it names the function and the two
    inputs. It is never assumed for all inputs: for a real truncated CMAC
    that would be false by counting. -/
def NoCollision (f : Bytes → Bytes) (a b : Bytes) : Prop := f a = f b → a = b

/-- "LMT1" ‖ 00, "LMV1" ‖ 00, "LME1" ‖ 00 (`frame_tag.cpp:97-102`,
    `kdf.cpp:15-21`). -/
def labelTag : Bytes := [0x4C, 0x4D, 0x54, 0x31, 0x00]
def labelSeed : Bytes := [0x4C, 0x4D, 0x56, 0x31, 0x00]
def labelEnc : Bytes := [0x4C, 0x4D, 0x45, 0x31, 0x00]

def kTag (P : Prim) (kn : Bytes) : Bytes := P.cmac kn labelTag
def kSeed (P : Prim) (kn : Bytes) : Bytes := P.cmac kn labelSeed
def kEnc (P : Prim) (kn : Bytes) : Bytes := P.cmac kn labelEnc

/-- PROVEN (encoding). The three derivation inputs are pairwise different.
    No hypothesis. -/
theorem safe_labels_distinct :
    labelTag ≠ labelSeed ∧ labelTag ≠ labelEnc ∧ labelSeed ≠ labelEnc := by decide

/-- PROVEN, hypothesis: the CMAC under the network key did not collide on
    the three labels. Then the three derived keys are pairwise different.
    This says nothing about the keys being independent or secret. -/
theorem safe_keys_distinct (P : Prim) (kn : Bytes)
    (h1 : NoCollision (P.cmac kn) labelTag labelSeed)
    (h2 : NoCollision (P.cmac kn) labelTag labelEnc)
    (h3 : NoCollision (P.cmac kn) labelSeed labelEnc) :
    kTag P kn ≠ kSeed P kn ∧ kTag P kn ≠ kEnc P kn ∧ kSeed P kn ≠ kEnc P kn :=
  ⟨fun h => safe_labels_distinct.1 (h1 h), fun h => safe_labels_distinct.2.1 (h2 h),
   fun h => safe_labels_distinct.2.2 (h3 h)⟩

/-! ## Frame, domains, tag input -/

/-- Tag length by domain: 8 bytes for a sync beacon (0x02), 4 otherwise
    (`security_engine.cpp:847,947`). -/
def tagLen (d : UInt8) : Nat := if d = 2 then 8 else 4

/-- Bytes of the body that stay clear: `ver_flags` of a sync beacon
    (`frame_tag.cpp:226-227`). -/
def clearLen (d : UInt8) : Nat := if d = 2 then 1 else 0

/-- The context that enters the seed: the tag context, and for a sync
    beacon the domain byte with every other field zero
    (`frame_tag.cpp:193-198`). -/
def seedCtx (c : Ctx) : Ctx := if c.domain = 2 then ⟨2, 0, 0, 0, 0, 0⟩ else c

/-- A plain frame: destination and source, plain type, payload. The size
    byte is the length of the body. -/
structure Plain where
  head : Bytes
  type : UInt8
  body : Bytes
  deriving DecidableEq, Repr

/-- What `FrameTagger::Seal` requires of a plain frame for a tag of `t`
    bytes (`frame_tag.cpp:143-149`): a 4-byte head, neither sealed type bit
    set, and at most 255 bytes with the tag. -/
structure Plain.WF (t : Nat) (f : Plain) : Prop where
  head4 : f.head.length = 4
  bits : f.type &&& 0x88 = 0
  size : 6 + f.body.length + t ≤ 255

/-- The frame as the tag covers it: both type bits set, the final size,
    nothing encrypted (`frame_tag.cpp:152-155`). -/
def tagged (t : Nat) (f : Plain) : Bytes :=
  f.head ++ [f.type ||| 0x88, UInt8.ofNat (f.body.length + t)] ++ f.body

/-- The input of the tag: context ‖ frame ‖ extra (`frame_tag.cpp:135-136`). -/
def tagInput (c : Ctx) (x : Bytes) (f : Plain) : Bytes :=
  c.encode ++ tagged (tagLen c.domain) f ++ x

/-- The tag function of one network key and one tag length. -/
def tagFn (P : Prim) (kn : Bytes) (t : Nat) (m : Bytes) : Bytes :=
  (P.cmac (kTag P kn) m).take t

def tagOf (P : Prim) (kn : Bytes) (c : Ctx) (x : Bytes) (f : Plain) : Bytes :=
  tagFn P kn (tagLen c.domain) (tagInput c x f)

theorem tagLen_le (d : UInt8) : tagLen d ≤ 16 := by unfold tagLen; split <;> omega

theorem tagFn_length (P : Prim) (kn : Bytes) (d : UInt8) (m : Bytes) :
    (tagFn P kn (tagLen d) m).length = tagLen d := by
  have := tagLen_le d
  simp only [tagFn, List.length_take, P.cmacLen]; omega

/-! ## Seed and keystream -/

/-- The input of the seed: seed context ‖ type ‖ size ‖ tag
    (`frame_tag.cpp:199-201`). Type and size are the bytes on the air. -/
def seedInput (sc : Ctx) (ty sz : UInt8) (tag : Bytes) : Bytes := sc.encode ++ [ty, sz] ++ tag

/-- The seed: CMAC under the seed key with byte 15 set to 0
    (`frame_tag.cpp:203-206`). -/
def seedFn (P : Prim) (kn : Bytes) (m : Bytes) : Bytes := (P.cmac (kSeed P kn) m).set 15 0

/-- Counter block `i`: the seed with byte 15 set to `i`
    (`frame_tag.cpp:243-251`, the byte is incremented once per block). -/
def counterBlock (seed : Bytes) (i : Nat) : Bytes := seed.set 15 (UInt8.ofNat i)

/-- The keystream: 16 blocks, the most a frame can use. -/
def stream (P : Prim) (kn : Bytes) (seed : Bytes) : Bytes :=
  ((List.range 16).map fun i => P.aes (kEnc P kn) (counterBlock seed i)).flatten

/-- XOR of data with a keystream. Data beyond the keystream is left as it
    is, so no theorem below needs the length of an AES block. -/
def xorStream : Bytes → Bytes → Bytes
  | [], _ => []
  | d :: ds, [] => d :: ds
  | d :: ds, s :: ss => (d ^^^ s) :: xorStream ds ss

theorem xorStream_length : ∀ (d s : Bytes), (xorStream d s).length = d.length
  | [], _ => rfl
  | _ :: _, [] => rfl
  | _ :: ds, _ :: ss => by simp [xorStream, xorStream_length ds ss]

theorem xor_xor_cancel (a b : UInt8) : (a ^^^ b) ^^^ b = a := by
  rw [UInt8.xor_assoc, UInt8.xor_self, UInt8.xor_zero]

theorem xorStream_invol : ∀ (d s : Bytes), xorStream (xorStream d s) s = d
  | [], _ => rfl
  | _ :: _, [] => rfl
  | d :: ds, s :: ss => by simp [xorStream, xorStream_invol ds ss, xor_xor_cancel]

/-- The body under a keystream: the first `cl` bytes stay, the others are
    XORed (`frame_tag.cpp:256-258`). -/
def cryptBody (cl : Nat) (s : Bytes) (b : Bytes) : Bytes :=
  b.take cl ++ xorStream (b.drop cl) s

theorem cryptBody_length (cl : Nat) (s b : Bytes) : (cryptBody cl s b).length = b.length := by
  simp only [cryptBody, List.length_append, List.length_take, xorStream_length, List.length_drop]
  omega

theorem cryptBody_invol (cl : Nat) (s b : Bytes) (h : cl ≤ b.length) :
    cryptBody cl s (cryptBody cl s b) = b := by
  have hl : (b.take cl).length = cl := by simp [List.length_take]; omega
  unfold cryptBody
  rw [List.take_left' hl, List.drop_left' hl, xorStream_invol, List.take_append_drop]

theorem cryptBody_take (cl : Nat) (s b : Bytes) (h : cl ≤ b.length) :
    (cryptBody cl s b).take cl = b.take cl := by
  have hl : (b.take cl).length = cl := by simp [List.length_take]; omega
  unfold cryptBody
  rw [List.take_left' hl]

/-! ## Seal -/

/-- The keystream of a frame, from the bytes that are clear on the air. -/
def streamOf (P : Prim) (kn : Bytes) (sc : Ctx) (ty sz : UInt8) (tag : Bytes) : Bytes :=
  stream P kn (seedFn P kn (seedInput sc ty sz tag))

/-- `FrameTagger::Seal` then `FrameTagger::Crypt`: the bytes on the air. -/
def sealF (P : Prim) (kn : Bytes) (c : Ctx) (x : Bytes) (f : Plain) : Bytes :=
  let t := tagLen c.domain
  let ty := f.type ||| 0x88
  let sz := UInt8.ofNat (f.body.length + t)
  let tag := tagOf P kn c x f
  let s := streamOf P kn (seedCtx c) ty sz tag
  xorStream f.head s ++ [ty, sz] ++ cryptBody (clearLen c.domain) (s.drop 4) f.body ++ tag

/-! ## Open -/

/-- What is checked on clear bytes before any key operation
    (`ClassifyFrame`, `frame_tag.cpp:34-51`, and the guards of `Crypt`,
    `frame_tag.cpp:218-230`): at most 255 bytes, both type bits, the size
    byte equal to the length, room for the tag and the clear body bytes. -/
def Shape (t cl : Nat) (w : Bytes) : Prop :=
  6 ≤ w.length ∧ w.length ≤ 255 ∧ w.getD 4 0 &&& 0x88 = 0x88 ∧
  w.length = 6 + (w.getD 5 0).toNat ∧ cl + t ≤ (w.getD 5 0).toNat

instance (t cl : Nat) (w : Bytes) : Decidable (Shape t cl w) := by
  unfold Shape; exact inferInstance

/-- A frame after decryption and before the tag check. -/
structure Opened where
  head : Bytes
  ty : UInt8
  sz : UInt8
  body : Bytes
  tag : Bytes
  deriving DecidableEq, Repr

/-- Shape check and decryption. Reads the type, the size and the tag from
    the wire and nothing else of it before the keystream exists. `sc` is the
    seed context. -/
def decryptWire (P : Prim) (kn : Bytes) (sc : Ctx) (t cl : Nat) (w : Bytes) : Option Opened :=
  if Shape t cl w then
    let ty := w.getD 4 0
    let sz := w.getD 5 0
    let rest := w.drop 6
    let ebody := rest.take (rest.length - t)
    let tag := rest.drop (rest.length - t)
    let s := streamOf P kn sc ty sz tag
    some ⟨xorStream (w.take 4) s, ty, sz, cryptBody cl (s.drop 4) ebody, tag⟩
  else none

/-- The tag check on the decrypted frame (`FrameTagger::Verify`), then
    `StripTag`. The only output is the plain frame or nothing. -/
def verify (P : Prim) (kn : Bytes) (c : Ctx) (x : Bytes) (o : Opened) : Option Plain :=
  if tagFn P kn (tagLen c.domain) (c.encode ++ (o.head ++ [o.ty, o.sz] ++ o.body) ++ x) = o.tag
  then some ⟨o.head, o.ty &&& 0x77, o.body⟩ else none

/-- Open of a frame whose context the receiver holds: an ordinary frame
    (domain 1) or the final join answer (domain 3, `x` the challenge). -/
def openWith (P : Prim) (kn : Bytes) (c : Ctx) (x : Bytes) (w : Bytes) : Option Plain :=
  (decryptWire P kn (seedCtx c) (tagLen c.domain) (clearLen c.domain) w).bind (verify P kn c x)

/-! ## Byte lemmas -/

theorem type_strip : ∀ t : UInt8, t &&& 0x88 = 0 → (t ||| 0x88) &&& 0x77 = t := by decide
theorem type_set : ∀ t : UInt8, t &&& 0x88 = 0x88 → (t &&& 0x77) ||| 0x88 = t := by decide
theorem type_bits_set : ∀ t : UInt8, (t ||| 0x88) &&& 0x88 = 0x88 := by decide
theorem type_bits_clear : ∀ t : UInt8, (t &&& 0x77) &&& 0x88 = 0 := by decide

theorem len4 {l : Bytes} (h : l.length = 4) : ∃ a b c d, l = [a, b, c, d] := by
  match l, h with
  | [a, b, c, d], _ => exact ⟨a, b, c, d, rfl⟩

theorem ofNat_toNat_lt {n : Nat} (h : n < 256) : (UInt8.ofNat n).toNat = n := by
  simp [UInt8.toNat_ofNat']; omega

/-- A wire of at least 6 bytes is its 4-byte head, type, size and rest. -/
theorem split6 {w : Bytes} (h : 6 ≤ w.length) :
    w = w.take 4 ++ [w.getD 4 0, w.getD 5 0] ++ w.drop 6 := by
  match w, h with
  | a :: b :: c :: d :: e :: f :: r, _ => simp

/-- The parts of a wire that was put together from a 4-byte head. -/
theorem parts {H B T : Bytes} {ty sz : UInt8} (h : H.length = 4) :
    let w := H ++ [ty, sz] ++ B ++ T
    w.take 4 = H ∧ w.getD 4 0 = ty ∧ w.getD 5 0 = sz ∧ w.drop 6 = B ++ T ∧
      w.length = 6 + B.length + T.length := by
  obtain ⟨a, b, c, d, rfl⟩ := len4 h
  simp
  omega

/-! ## Property 1: round trip, and what a changed frame meets -/

/-- PROVEN (model), no hypothesis on the primitives. Open of a sealed frame
    gives the frame back, for every key, context, extra input and frame
    that `Seal` takes, with the clear body bytes inside the body. -/
theorem safe_open_seal (P : Prim) (kn : Bytes) (c : Ctx) (x : Bytes) (f : Plain)
    (hwf : f.WF (tagLen c.domain)) (hcl : clearLen c.domain ≤ f.body.length) :
    openWith P kn c x (sealF P kn c x f) = some f := by
  obtain ⟨hh, hb, hs⟩ := hwf
  have hT : (tagOf P kn c x f).length = tagLen c.domain := tagFn_length P kn _ _
  have hsz : (UInt8.ofNat (f.body.length + tagLen c.domain)).toNat
      = f.body.length + tagLen c.domain := ofNat_toNat_lt (by omega)
  generalize hs' : streamOf P kn (seedCtx c) (f.type ||| 0x88)
    (UInt8.ofNat (f.body.length + tagLen c.domain)) (tagOf P kn c x f) = s
  have hH : (xorStream f.head s).length = 4 := by rw [xorStream_length, hh]
  have hB := cryptBody_length (clearLen c.domain) (s.drop 4) f.body
  have hp := parts (H := xorStream f.head s) (B := cryptBody (clearLen c.domain) (s.drop 4) f.body)
    (T := tagOf P kn c x f) (ty := f.type ||| 0x88)
    (sz := UInt8.ofNat (f.body.length + tagLen c.domain)) hH
  simp only at hp
  obtain ⟨h1, h2, h3, h4, h5⟩ := hp
  have hw : sealF P kn c x f = xorStream f.head s ++ [f.type ||| 0x88,
      UInt8.ofNat (f.body.length + tagLen c.domain)] ++
      cryptBody (clearLen c.domain) (s.drop 4) f.body ++ tagOf P kn c x f := by
    simp only [sealF, hs']
  have hshape : Shape (tagLen c.domain) (clearLen c.domain) (sealF P kn c x f) := by
    rw [hw]
    refine ⟨?_, ?_, ?_, ?_, ?_⟩
    · rw [h5]; omega
    · rw [h5, hB, hT]; omega
    · rw [h2]; exact type_bits_set _
    · rw [h5, h3, hsz, hB, hT]; omega
    · rw [h3, hsz]; omega
  have hlen : (cryptBody (clearLen c.domain) (s.drop 4) f.body ++ tagOf P kn c x f).length
      - tagLen c.domain = (cryptBody (clearLen c.domain) (s.drop 4) f.body).length := by
    rw [List.length_append, hT]; omega
  have htk := List.take_left' (l₁ := cryptBody (clearLen c.domain) (s.drop 4) f.body)
    (l₂ := tagOf P kn c x f) rfl
  have hdr := List.drop_left' (l₁ := cryptBody (clearLen c.domain) (s.drop 4) f.body)
    (l₂ := tagOf P kn c x f) rfl
  unfold openWith decryptWire
  simp only [hshape, ↓reduceIte]
  rw [hw, h1, h2, h3, h4]
  simp only [hlen, htk, hdr, hs', Option.bind_some, verify, xorStream_invol,
    cryptBody_invol _ _ _ hcl]
  have ht : tagFn P kn (tagLen c.domain) (c.encode ++ (f.head ++ [f.type ||| 0x88,
      UInt8.ofNat (f.body.length + tagLen c.domain)] ++ f.body) ++ x) = tagOf P kn c x f := rfl
  simp only [ht, ↓reduceIte, type_strip _ hb]

/-- PROVEN (model), no hypothesis on the primitives. Open is the inverse of
    Seal and of nothing else: a list of bytes is accepted under a context
    and an extra input only if it is, byte for byte, the sealing of the
    frame that comes out, under that context and that extra input. So a
    wire changed in any clear or encrypted byte is either refused or is the
    exact sealing of another frame. What this does NOT say: that nobody
    without the key can produce such a sealing. -/
theorem safe_open_only_sealed (P : Prim) (kn : Bytes) (c : Ctx) (x : Bytes) (w : Bytes)
    (f : Plain) (h : openWith P kn c x w = some f) :
    w = sealF P kn c x f ∧ f.WF (tagLen c.domain) ∧ clearLen c.domain ≤ f.body.length := by
  unfold openWith decryptWire at h
  by_cases hshape : Shape (tagLen c.domain) (clearLen c.domain) w
  · simp only [hshape, ↓reduceIte, Option.bind_some, verify] at h
    obtain ⟨h6, h255, hty, hlen, hroom⟩ := hshape
    generalize hty' : w.getD 4 0 = ty at *
    generalize hsz' : w.getD 5 0 = sz at *
    have hrest : (w.drop 6).length = sz.toNat := by rw [List.length_drop]; omega
    generalize hr : w.drop 6 = rest at *
    generalize hE : rest.take (rest.length - tagLen c.domain) = ebody at *
    generalize hG : rest.drop (rest.length - tagLen c.domain) = tag at *
    have hEl : ebody.length = sz.toNat - tagLen c.domain := by
      rw [← hE, List.length_take]; omega
    have hGl : tag.length = tagLen c.domain := by rw [← hG, List.length_drop]; omega
    generalize hs' : streamOf P kn (seedCtx c) ty sz tag = s at *
    split at h
    · rename_i hv
      injection h with h
      subst h
      have hw4 : (w.take 4).length = 4 := by rw [List.length_take]; omega
      have hbl : (cryptBody (clearLen c.domain) (s.drop 4) ebody).length = ebody.length :=
        cryptBody_length _ _ _
      have hszeq : UInt8.ofNat (ebody.length + tagLen c.domain) = sz := by
        rw [hEl, show sz.toNat - tagLen c.domain + tagLen c.domain = sz.toNat by omega]
        exact UInt8.ofNat_toNat
      have htag : tagOf P kn c x ⟨xorStream (w.take 4) s, ty &&& 0x77,
          cryptBody (clearLen c.domain) (s.drop 4) ebody⟩ = tag := by
        simp only [tagOf, tagInput, tagged, hbl, hszeq, type_set _ hty]
        exact hv
      refine ⟨?_, ⟨?_, type_bits_clear _, ?_⟩, ?_⟩
      · simp only [sealF, hbl, hszeq, type_set _ hty, htag, hs', xorStream_invol,
          cryptBody_invol _ _ _ (show clearLen c.domain ≤ ebody.length by omega)]
        have : w = w.take 4 ++ [w.getD 4 0, w.getD 5 0] ++ w.drop 6 := split6 h6
        rw [hty', hsz', hr] at this
        rw [← hE, ← hG, List.append_assoc, List.take_append_drop]
        exact this
      · simp only [xorStream_length, hw4]
      · simp only [hbl]; omega
      · simp only [hbl]; omega
    · cases h
  · simp only [hshape, ↓reduceIte, Option.bind_none] at h
    cases h

/-- PROVEN (model), no hypothesis. Two different wires never open to the
    same frame under one context and extra input. -/
theorem safe_open_injective (P : Prim) (kn : Bytes) (c : Ctx) (x : Bytes) (w1 w2 : Bytes)
    (f : Plain) (h1 : openWith P kn c x w1 = some f) (h2 : openWith P kn c x w2 = some f) :
    w1 = w2 := by
  rw [(safe_open_only_sealed P kn c x w1 f h1).1, (safe_open_only_sealed P kn c x w2 f h2).1]

/-! ## The tag input is injective -/

theorem type_or_inj {a b : UInt8} (ha : a &&& 0x88 = 0) (hb : b &&& 0x88 = 0)
    (h : a ||| 0x88 = b ||| 0x88) : a = b := by
  rw [← type_strip a ha, ← type_strip b hb, h]

/-- PROVEN (encoding), no hypothesis. The tag input determines the context,
    the frame and the extra input, for frames that `Seal` takes. The tag
    length follows from the domain, the domain is the first byte, and the
    size byte inside the frame says where the frame ends and the extra
    input starts. -/
theorem safe_tag_input_injective {c1 c2 : Ctx} {x1 x2 : Bytes} {f1 f2 : Plain}
    (hw1 : f1.WF (tagLen c1.domain)) (hw2 : f2.WF (tagLen c2.domain))
    (h : tagInput c1 x1 f1 = tagInput c2 x2 f2) : c1 = c2 ∧ x1 = x2 ∧ f1 = f2 := by
  unfold tagInput at h
  rw [List.append_assoc, List.append_assoc] at h
  obtain ⟨hc, hr⟩ := ctx_encode_inj h
  subst hc
  obtain ⟨h1, b1, s1⟩ := hw1
  obtain ⟨h2, b2, s2⟩ := hw2
  obtain ⟨hd1, ty1, bd1⟩ := f1
  obtain ⟨hd2, ty2, bd2⟩ := f2
  simp only at h1 h2 b1 b2 s1 s2
  obtain ⟨p1, p2, p3, p4, rfl⟩ := len4 h1
  obtain ⟨q1, q2, q3, q4, rfl⟩ := len4 h2
  simp only [tagged, List.cons_append, List.nil_append, List.cons.injEq] at hr
  obtain ⟨e1, e2, e3, e4, ety, esz, ebx⟩ := hr
  have hlen : bd1.length = bd2.length := by
    have := congrArg UInt8.toNat esz
    rw [ofNat_toNat_lt (by omega), ofNat_toNat_lt (by omega)] at this
    omega
  have := List.append_inj ebx hlen
  subst e1 e2 e3 e4
  rw [type_or_inj b1 b2 ety, this.1, this.2]
  exact ⟨rfl, rfl, rfl⟩

/-- COUNTEREXAMPLE for a tag input without the rule "the domain fixes the
    tag length". A frame with an 8-byte tag and 4 extra bytes, and a frame
    with a 4-byte tag, 4 more body bytes and no extra bytes, have the same
    bytes after the context. Only the domain byte in front keeps the two
    inputs apart. -/
theorem risk_tag_input_without_domain_is_ambiguous :
    ∃ (f1 f2 : Plain) (x1 x2 : Bytes), f1 ≠ f2 ∧ f1.WF 8 ∧ f2.WF 4 ∧
      tagged 8 f1 ++ x1 = tagged 4 f2 ++ x2 :=
  ⟨⟨[1, 2, 3, 4], 0x13, [9]⟩, ⟨[1, 2, 3, 4], 0x13, [9, 7, 7, 7, 7]⟩, [7, 7, 7, 7], [],
    by decide, ⟨rfl, by decide, by decide⟩, ⟨rfl, by decide, by decide⟩, by decide⟩

/-! ## Property 1, second half: a changed frame under "no tag collision" -/

/-- PROVEN (model). Hypothesis `hcol`: the tag function did not collide on
    the tag input of the honest frame and the tag input of what the changed
    wire decrypts to. For a 4-byte tag this hypothesis stands for the 2^-32
    case, for a beacon's 8-byte tag for the 2^-64 case.

    A wire that carries the tag of an honestly sealed frame is accepted, by
    any receiver context `c'` with the same tag length and any extra input, only
    if it is that sealed frame unchanged, the receiver's context is the
    sender's and the extra input is the sender's. So: a change of any
    encrypted byte, of the type, of the size or of `ver_flags` is refused,
    and so is the unchanged frame in another slot, superframe, network or
    under another challenge.

    Not covered: a wire whose tag bytes were also changed. For that case
    the model only has `safe_open_only_sealed`. That a party without the
    key cannot find the right tag is a property of CMAC that is not
    modelled. -/
theorem safe_changed_frame_refused (P : Prim) (kn : Bytes) (c c' : Ctx) (x x' : Bytes)
    (f f' : Plain) (w' : Bytes) (hwf : f.WF (tagLen c.domain))
    (hopen : openWith P kn c' x' w' = some f')
    (hdom : tagLen c'.domain = tagLen c.domain)
    (hsame : tagOf P kn c' x' f' = tagOf P kn c x f)
    (hcol : NoCollision (tagFn P kn (tagLen c.domain)) (tagInput c' x' f') (tagInput c x f)) :
    c' = c ∧ x' = x ∧ f' = f ∧ w' = sealF P kn c x f := by
  obtain ⟨hw, hwf', _⟩ := safe_open_only_sealed P kn c' x' w' f' hopen
  have hin : tagInput c' x' f' = tagInput c x f := by
    apply hcol
    have := hsame
    simp only [tagOf, hdom] at this
    exact this
  obtain ⟨rfl, rfl, rfl⟩ := safe_tag_input_injective hwf' hwf hin
  exact ⟨rfl, rfl, rfl, hw⟩

/-- The tag that a wire carries: its last `t` bytes. -/
def wireTag (t : Nat) (w : Bytes) : Bytes := w.drop (w.length - t)

theorem sealF_wireTag (P : Prim) (kn : Bytes) (c : Ctx) (x : Bytes) (f : Plain) :
    wireTag (tagLen c.domain) (sealF P kn c x f) = tagOf P kn c x f := by
  have hT : (tagOf P kn c x f).length = tagLen c.domain := tagFn_length P kn _ _
  unfold wireTag sealF
  simp only
  rw [List.length_append, hT, Nat.add_sub_cancel, List.drop_left' rfl]

/-- PROVEN (model), same hypothesis in the form "the tag bytes were left
    alone". An attacker records the honest wire `sealF c x f` and sends any
    wire `w'` with the same last bytes. Whatever else was changed, and
    whatever context with that tag length the receiver is in, acceptance means
    nothing was changed and the receiver is in the sender's context. -/
theorem safe_same_tag_other_bytes_refused (P : Prim) (kn : Bytes) (c c' : Ctx) (x x' : Bytes)
    (f f' : Plain) (w' : Bytes) (hwf : f.WF (tagLen c.domain))
    (hopen : openWith P kn c' x' w' = some f')
    (hdom : tagLen c'.domain = tagLen c.domain)
    (htag : wireTag (tagLen c.domain) w' = wireTag (tagLen c.domain) (sealF P kn c x f))
    (hcol : NoCollision (tagFn P kn (tagLen c.domain)) (tagInput c' x' f') (tagInput c x f)) :
    c' = c ∧ x' = x ∧ w' = sealF P kn c x f := by
  have hw := (safe_open_only_sealed P kn c' x' w' f' hopen).1
  have hsame : tagOf P kn c' x' f' = tagOf P kn c x f := by
    rw [← sealF_wireTag, ← sealF_wireTag, ← hw, hdom]
    exact htag
  obtain ⟨h1, h2, _, h4⟩ := safe_changed_frame_refused P kn c c' x x' f f' w' hwf hopen hdom hsame hcol
  exact ⟨h1, h2, h4⟩

/-- COUNTEREXAMPLE that the hypothesis is needed. With a tag function that
    collides (here: a CMAC that returns 16 zero bytes for every input and a
    block function that returns the empty keystream), a wire with a changed
    body byte is accepted as another frame. This is the 2^-32 case made
    certain. -/
theorem risk_tag_collision_accepts_changed_frame :
    ∃ (P : Prim) (kn : Bytes) (c : Ctx) (f f' : Plain) (w' : Bytes),
      f.WF 4 ∧ f' ≠ f ∧ w' ≠ sealF P kn c [] f ∧
      wireTag 4 w' = wireTag 4 (sealF P kn c [] f) ∧ openWith P kn c [] w' = some f' :=
  ⟨⟨fun _ _ => List.replicate 16 0, fun _ _ => [], fun _ _ => rfl⟩, [],
    ⟨1, 0xBEEF, 1, 5, 3, 0⟩, ⟨[1, 2, 3, 4], 0x11, [9]⟩, ⟨[1, 2, 3, 4], 0x11, [8]⟩,
    [1, 2, 3, 4, 0x99, 5, 8, 0, 0, 0, 0],
    ⟨rfl, by decide, by decide⟩, by decide, by decide, by decide, by decide⟩

end LoRaMesher.Security.Seal
