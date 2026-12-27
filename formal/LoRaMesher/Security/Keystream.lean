/-
  LoRaMesher.Security.Keystream
  SYMBOLIC MODEL, second part: when two sealed frames share a keystream,
  what the counter byte does, the alternatives that were not built, the
  sync beacon and the final join answer. Same primitives and the same
  caveats as `Seal.lean`: nothing here is a statement about AES, CMAC or
  the C++.

  The two hypotheses and what each one stands for:

  * `hseed : NoCollision (seedFn P kn) a b`. The seed function (CMAC under
    the seed key, byte 15 cleared, so 120 bits) gave different seeds for
    the two different seed inputs `a` and `b`. Chance of failure for one
    pair, if CMAC behaved like a random function: 2^-120.
  * `hcol : NoCollision (tagFn P kn t) a b`. The tag function gave
    different tags for the two different tag inputs. `t = 4`: the 2^-32
    case of two different frames of one seed context, type and size.
    `t = 8`: the 2^-64 case of two sync beacons, in any networks of the key.

  `safe_keystream_separation` needs `hseed` only.
  `safe_keystream_shared_only_same_frame` needs both.
  `risk_equal_tags_share_keystream` shows that `hcol` cannot be dropped.
-/
import LoRaMesher.Security.Seal
import LoRaMesher.Security.NetTime

namespace LoRaMesher.Security.Seal

open LoRaMesher.Codec LoRaMesher.Security

/-! ## Property 2: keystream separation -/

/-- The seed of a sealed frame. The keystream is a function of the seed and
    the keystream key alone (`sealF_stream`). -/
def seedOf (P : Prim) (kn : Bytes) (c : Ctx) (x : Bytes) (f : Plain) : Bytes :=
  seedFn P kn (seedInput (seedCtx c) (f.type ||| 0x88)
    (UInt8.ofNat (f.body.length + tagLen c.domain)) (tagOf P kn c x f))

theorem sealF_stream (P : Prim) (kn : Bytes) (c : Ctx) (x : Bytes) (f : Plain) :
    sealF P kn c x f =
      xorStream f.head (stream P kn (seedOf P kn c x f)) ++
        [f.type ||| 0x88, UInt8.ofNat (f.body.length + tagLen c.domain)] ++
        cryptBody (clearLen c.domain) ((stream P kn (seedOf P kn c x f)).drop 4) f.body ++
        tagOf P kn c x f := rfl

/-- PROVEN (encoding), no hypothesis. The seed input determines the seed
    context, the type byte, the size byte and the tag. -/
theorem safe_seed_input_injective {s1 s2 : Ctx} {t1 t2 z1 z2 : UInt8} {g1 g2 : Bytes}
    (h : seedInput s1 t1 z1 g1 = seedInput s2 t2 z2 g2) :
    s1 = s2 ∧ t1 = t2 ∧ z1 = z2 ∧ g1 = g2 := by
  unfold seedInput at h
  rw [List.append_assoc, List.append_assoc] at h
  obtain ⟨hc, hr⟩ := ctx_encode_inj h
  simp only [List.cons_append, List.nil_append, List.cons.injEq] at hr
  exact ⟨hc, hr.1, hr.2.1, hr.2.2⟩

theorem seedCtx_domain (c : Ctx) : (seedCtx c).domain = c.domain := by
  unfold seedCtx; split <;> simp_all

/-- PROVEN (model). Hypothesis `hseed`: no seed collision on the two seed
    inputs (the 2^-120 case). Two sealed frames have the same seed, and so
    the same keystream, only if seed context, type, size and tag are all
    equal. For frames that are not beacons the seed context is the whole
    tag context: network, owner, network time, slot. -/
theorem safe_keystream_separation (P : Prim) (kn : Bytes) (c1 c2 : Ctx) (x1 x2 : Bytes)
    (f1 f2 : Plain) (hw1 : f1.WF (tagLen c1.domain)) (hw2 : f2.WF (tagLen c2.domain))
    (h : seedOf P kn c1 x1 f1 = seedOf P kn c2 x2 f2)
    (hseed : NoCollision (seedFn P kn)
      (seedInput (seedCtx c1) (f1.type ||| 0x88)
        (UInt8.ofNat (f1.body.length + tagLen c1.domain)) (tagOf P kn c1 x1 f1))
      (seedInput (seedCtx c2) (f2.type ||| 0x88)
        (UInt8.ofNat (f2.body.length + tagLen c2.domain)) (tagOf P kn c2 x2 f2))) :
    seedCtx c1 = seedCtx c2 ∧ c1.domain = c2.domain ∧ f1.type = f2.type ∧
      f1.body.length = f2.body.length ∧ tagOf P kn c1 x1 f1 = tagOf P kn c2 x2 f2 := by
  obtain ⟨hc, hty, hsz, htag⟩ := safe_seed_input_injective (hseed h)
  have hd : c1.domain = c2.domain := by
    rw [← seedCtx_domain c1, ← seedCtx_domain c2, hc]
  refine ⟨hc, hd, type_or_inj hw1.bits hw2.bits hty, ?_, htag⟩
  have := congrArg UInt8.toNat hsz
  have s1 := hw1.size
  have s2 := hw2.size
  rw [ofNat_toNat_lt (by omega), ofNat_toNat_lt (by omega), hd] at this
  omega

/-- PROVEN (model). Hypotheses `hseed` (2^-120) and `hcol` (2^-32 for a
    4-byte tag, 2^-64 for a beacon). Two sealed frames share a keystream
    only if they are the same frame in the same context with the same extra
    input. So a repeated context (two nodes in one slot, a network time
    used twice) exposes only that one frame was sent twice. -/
theorem safe_keystream_shared_only_same_frame (P : Prim) (kn : Bytes) (c1 c2 : Ctx)
    (x1 x2 : Bytes) (f1 f2 : Plain)
    (hw1 : f1.WF (tagLen c1.domain)) (hw2 : f2.WF (tagLen c2.domain))
    (h : seedOf P kn c1 x1 f1 = seedOf P kn c2 x2 f2)
    (hseed : NoCollision (seedFn P kn)
      (seedInput (seedCtx c1) (f1.type ||| 0x88)
        (UInt8.ofNat (f1.body.length + tagLen c1.domain)) (tagOf P kn c1 x1 f1))
      (seedInput (seedCtx c2) (f2.type ||| 0x88)
        (UInt8.ofNat (f2.body.length + tagLen c2.domain)) (tagOf P kn c2 x2 f2)))
    (hcol : NoCollision (tagFn P kn (tagLen c1.domain)) (tagInput c1 x1 f1) (tagInput c2 x2 f2)) :
    c1 = c2 ∧ x1 = x2 ∧ f1 = f2 := by
  obtain ⟨_, hd, _, _, htag⟩ := safe_keystream_separation P kn c1 c2 x1 x2 f1 f2 hw1 hw2 h hseed
  apply safe_tag_input_injective hw1 hw2
  apply hcol
  have := htag
  simp only [tagOf, ← hd] at this
  exact this

/-- THE 2^-32 CASE, stated as what it is (no hypothesis, every primitive).
    Two frames of one seed context, one type and one size whose tags are
    equal have the same seed and the same keystream. For different frames
    this is a tag collision. Nothing in the construction prevents it. -/
theorem risk_equal_tags_share_keystream (P : Prim) (kn : Bytes) (c1 c2 : Ctx) (x1 x2 : Bytes)
    (f1 f2 : Plain) (hc : seedCtx c1 = seedCtx c2) (hty : f1.type = f2.type)
    (hlen : f1.body.length = f2.body.length)
    (htag : tagOf P kn c1 x1 f1 = tagOf P kn c2 x2 f2) :
    seedOf P kn c1 x1 f1 = seedOf P kn c2 x2 f2 := by
  have hd : c1.domain = c2.domain := by rw [← seedCtx_domain c1, ← seedCtx_domain c2, hc]
  simp only [seedOf, hc, hty, hlen, htag, hd]

/-- THE 2^-64 CASE, stated as what it is (no hypothesis). The seed context
    of a sync beacon is a constant. Two beacons of different networks,
    managers and network times have the same keystream as soon as their
    8-byte tags are equal. All beacons ever sealed under one key are in one
    pool. -/
theorem risk_beacons_of_all_networks_share_one_seed_context (P : Prim) (kn : Bytes)
    (c1 c2 : Ctx) (f1 f2 : Plain) (h1 : c1.domain = 2) (h2 : c2.domain = 2)
    (hty : f1.type = f2.type) (hlen : f1.body.length = f2.body.length)
    (htag : tagOf P kn c1 [] f1 = tagOf P kn c2 [] f2) :
    seedOf P kn c1 [] f1 = seedOf P kn c2 [] f2 :=
  risk_equal_tags_share_keystream P kn c1 c2 [] [] f1 f2
    (by simp [seedCtx, h1, h2]) hty hlen htag

/-- Byte-wise XOR of two byte strings. -/
def xorBytes (a b : Bytes) : Bytes := List.zipWith (· ^^^ ·) a b

theorem xor_cancel_stream (a b s : UInt8) : (a ^^^ s) ^^^ (b ^^^ s) = a ^^^ b := by
  rw [UInt8.xor_assoc, UInt8.xor_comm b s, ← UInt8.xor_assoc s, UInt8.xor_self,
    UInt8.zero_xor]

/-- WHAT A SHARED KEYSTREAM GIVES AWAY (no hypothesis). The XOR of two
    ciphertexts made with one keystream is the XOR of the two plaintexts. -/
theorem risk_shared_keystream_reveals_xor :
    ∀ (a b s : Bytes), xorBytes (xorStream a s) (xorStream b s) = xorBytes a b
  | [], _, _ => by simp [xorBytes, xorStream]
  | _ :: _, [], _ => by cases ‹Bytes› <;> simp [xorBytes, xorStream]
  | _ :: _, _ :: _, [] => rfl
  | a :: as, b :: bs, s :: ss => by
    have ih := risk_shared_keystream_reveals_xor as bs ss
    simp only [xorBytes] at ih
    simp [xorBytes, xorStream, xor_cancel_stream, ih]

/-- A CMAC that returns 16 zero bytes and a block function that returns
    nothing: every tag collides. Used only to show that hypotheses are
    needed. -/
def collidingPrim : Prim := ⟨fun _ _ => List.replicate 16 0, fun _ _ => [], fun _ _ => rfl⟩

/-- COUNTEREXAMPLE that `hcol` is needed in
    `safe_keystream_shared_only_same_frame`: with colliding tags two
    different frames of one context have one seed. -/
theorem risk_keystream_shared_when_tags_collide :
    ∃ (c : Ctx) (f1 f2 : Plain), f1 ≠ f2 ∧ f1.WF 4 ∧ f2.WF 4 ∧
      seedOf collidingPrim [] c [] f1 = seedOf collidingPrim [] c [] f2 :=
  ⟨⟨1, 0xBEEF, 1, 5, 3, 0⟩, ⟨[1, 2, 3, 4], 0x11, [9]⟩, ⟨[1, 2, 3, 5], 0x11, [8]⟩,
    by decide, ⟨rfl, by decide, by decide⟩, ⟨rfl, by decide, by decide⟩, rfl⟩

/-! ## Property 4: the counter byte -/

theorem len16 {l : Bytes} (h : l.length = 16) :
    ∃ a0 a1 a2 a3 a4 a5 a6 a7 a8 a9 a10 a11 a12 a13 a14 a15,
      l = [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15] := by
  match l, h with
  | [a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15], _ =>
    exact ⟨a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, rfl⟩

theorem ofNat_inj_lt {i j : Nat} (hi : i < 256) (hj : j < 256)
    (h : UInt8.ofNat i = UInt8.ofNat j) : i = j := by
  have := congrArg UInt8.toNat h
  rwa [ofNat_toNat_lt hi, ofNat_toNat_lt hj] at this

/-- PROVEN (bytes), no hypothesis on the primitives. Inside one frame the
    counter blocks are pairwise different for block numbers below 256. -/
theorem safe_counter_blocks_distinct (seed : Bytes) (hl : seed.length = 16) (i j : Nat)
    (hi : i < 256) (hj : j < 256) (h : counterBlock seed i = counterBlock seed j) : i = j := by
  obtain ⟨a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, rfl⟩ := len16 hl
  simp only [counterBlock, List.set, List.cons.injEq, and_true, true_and] at h
  exact ofNat_inj_lt hi hj h

/-- PROVEN (arithmetic), no hypothesis. A frame that `Seal` takes needs at
    most 249 keystream bytes, which is 16 blocks, so the counter byte runs
    from 0 to at most 15 and never comes near 255. -/
theorem safe_counter_never_wraps (t cl : Nat) (f : Plain) (ht : 4 ≤ t) (hwf : f.WF t) :
    4 + (f.body.length - cl) ≤ 249 ∧ (4 + (f.body.length - cl) + 15) / 16 ≤ 16 ∧
      ∀ i, i < (4 + (f.body.length - cl) + 15) / 16 → i ≤ 15 := by
  have := hwf.size
  refine ⟨by omega, by omega, ?_⟩
  intro i hi
  omega

/-- PROVEN (bytes). Hypothesis: an AES block is 16 bytes. The 16 blocks of
    the model are 256 bytes, so every byte that is to be encrypted has a
    keystream byte. -/
theorem safe_stream_covers_frame (P : Prim) (kn seed : Bytes)
    (haes : ∀ k b, (P.aes k b).length = 16) (t cl : Nat) (f : Plain) (ht : 4 ≤ t)
    (hwf : f.WF t) :
    4 + (f.body.length - cl) ≤ (stream P kn seed).length := by
  have h16 : List.range 16 = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15] := by decide
  have hlen : (stream P kn seed).length = 256 := by
    simp [stream, h16, haes]
  have := (safe_counter_never_wraps t cl f ht hwf).1
  omega

/-- PROVEN (bytes), no hypothesis on the primitives. Clearing byte 15 keeps
    the counter blocks of two frames apart: two cleared seeds give a common
    counter block only if the seeds are equal and the block numbers are
    equal. So one frame's block 3 is never another frame's block 0. -/
theorem safe_counter_blocks_disjoint_across_frames (P : Prim) (kn m1 m2 : Bytes) (i j : Nat)
    (hi : i < 256) (hj : j < 256)
    (h : counterBlock (seedFn P kn m1) i = counterBlock (seedFn P kn m2) j) :
    seedFn P kn m1 = seedFn P kn m2 ∧ i = j := by
  unfold seedFn at *
  obtain ⟨a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, e1⟩ :=
    len16 (P.cmacLen (kSeed P kn) m1)
  obtain ⟨b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, e2⟩ :=
    len16 (P.cmacLen (kSeed P kn) m2)
  rw [e1, e2] at h ⊢
  simp only [counterBlock, List.set, List.cons.injEq, and_true] at h ⊢
  obtain ⟨h0, h1, h2, h3, h4, h5, h6, h7, h8, h9, h10, h11, h12, h13, h14, h15⟩ := h
  exact ⟨⟨h0, h1, h2, h3, h4, h5, h6, h7, h8, h9, h10, h11, h12, h13, h14⟩,
    ofNat_inj_lt hi hj h15⟩

/-- The counter as the C++ loop computes it when byte 15 is NOT cleared
    first: byte 15 of the seed plus the block number, modulo 256. -/
def counterBlockRaw (seed : Bytes) (i : Nat) : Bytes :=
  seed.set 15 (seed.getD 15 0 + UInt8.ofNat i)

/-- COUNTEREXAMPLE for a seed whose byte 15 is not cleared. Two different
    seeds that differ in byte 15 only: block 1 of the first frame is block
    0 of the second. The two frames then share keystream bytes at a shift
    of 16 bytes. -/
theorem risk_seed_byte15_not_cleared :
    ∃ s1 s2 : Bytes, s1.length = 16 ∧ s2.length = 16 ∧ s1 ≠ s2 ∧
      counterBlockRaw s1 1 = counterBlockRaw s2 0 :=
  ⟨[7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 5], [7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 6],
    rfl, rfl, by decide, by decide⟩

/-- COUNTEREXAMPLE for a seed whose byte 15 is not cleared, inside ONE
    frame: with byte 15 at 250 the counter of block 6 is the counter of a
    seed with byte 15 at 0, block 0. The one-byte counter passes 255 before
    the 16 blocks are done. -/
theorem risk_seed_byte15_not_cleared_wraps :
    counterBlockRaw [7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 250] 6 =
      [7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 0] := by decide

/-- COUNTEREXAMPLE for more than 256 blocks: block 256 would use the
    counter block of block 0. The frame cap of 255 bytes (16 blocks) is
    what keeps the one-byte counter sound. -/
theorem risk_counter_wraps_at_256_blocks (seed : Bytes) :
    counterBlock seed 256 = counterBlock seed 0 := rfl

/-! ## Property 3: the alternatives -/

/-- ALTERNATIVE 1. A seed made from the stamp context alone, as an
    encrypt-then-authenticate design with a slot nonce would have it. -/
def seedCtxOnly (P : Prim) (kn : Bytes) (c : Ctx) (_x : Bytes) (_f : Plain) : Bytes :=
  seedFn P kn c.encode

/-- COUNTEREXAMPLE, every primitive, every key. Two nodes send two
    different frames in one slot under one context (subslots of a sync,
    discovery or control slot, or the defect slots of issues 198, 211,
    220). The context names no transmitter. With a seed from the context
    alone both frames get one keystream, and a listener gets the XOR of the
    two bodies. -/
theorem risk_keystream_from_context_two_senders (P : Prim) (kn : Bytes) (c : Ctx)
    (f1 f2 : Plain) :
    seedCtxOnly P kn c [] f1 = seedCtxOnly P kn c [] f2 ∧
    xorBytes (xorStream f1.body (stream P kn (seedCtxOnly P kn c [] f1)))
        (xorStream f2.body (stream P kn (seedCtxOnly P kn c [] f2))) =
      xorBytes f1.body f2.body :=
  ⟨rfl, risk_shared_keystream_reveals_xor _ _ _⟩

/-- The context of a frame in slot `s` of the superframe `(term, sf)`. -/
def ctxAt (netId owner : UInt16) (ts : Nat × Nat) (s : UInt16) : Ctx :=
  ⟨1, netId, owner, UInt32.ofNat (ts.1 * 4096 + ts.2), s, 0⟩

/-- COUNTEREXAMPLE, every primitive, every key. A manager whose store does
    not survive (erased flash, replaced board, key installed again: the run
    of `NetTime.risk_manager_term_in_ram`) opens the superframe (1, 0) in
    two lives. A frame of the first life and a different frame of the
    second life in the same slot then have one context, and with a seed
    from the context alone one keystream. The sender address in the nonce
    would not help here: it is the same node. -/
theorem risk_keystream_from_context_repeated_time (P : Prim) (kn : Bytes)
    (netId owner s : UInt16) (f1 f2 : Plain) :
    let lives := (NetTime.mrun { durable := false } {}
      [.reserve 0, .activate, .beacon, .crash, .reserve 0, .activate, .beacon]).emitted
    lives = [(1, 0), (1, 0)] ∧
    ∀ t1 ∈ lives, ∀ t2 ∈ lives,
      seedCtxOnly P kn (ctxAt netId owner t1 s) [] f1 =
        seedCtxOnly P kn (ctxAt netId owner t2 s) [] f2 := by
  have h := NetTime.risk_manager_term_in_ram
  refine ⟨h, ?_⟩
  intro t1 h1 t2 h2
  rw [h] at h1 h2
  simp only [List.mem_cons, List.not_mem_nil, or_false, or_self] at h1 h2
  rw [h1, h2]
  rfl

/-- PROVEN (model), the same two situations with the seed that was built.
    Hypotheses `hseed` and `hcol` for the pair. Two frames sealed under ONE
    context, by two nodes or by one node in two lives, share a keystream
    only if they are the same frame. -/
theorem safe_repeated_context_same_frame_only (P : Prim) (kn : Bytes) (c : Ctx)
    (f1 f2 : Plain) (hw1 : f1.WF (tagLen c.domain)) (hw2 : f2.WF (tagLen c.domain))
    (h : seedOf P kn c [] f1 = seedOf P kn c [] f2)
    (hseed : NoCollision (seedFn P kn)
      (seedInput (seedCtx c) (f1.type ||| 0x88)
        (UInt8.ofNat (f1.body.length + tagLen c.domain)) (tagOf P kn c [] f1))
      (seedInput (seedCtx c) (f2.type ||| 0x88)
        (UInt8.ofNat (f2.body.length + tagLen c.domain)) (tagOf P kn c [] f2)))
    (hcol : NoCollision (tagFn P kn (tagLen c.domain)) (tagInput c [] f1) (tagInput c [] f2)) :
    f1 = f2 :=
  (safe_keystream_shared_only_same_frame P kn c c [] [] f1 f2 hw1 hw2 h hseed hcol).2.2

/-- ALTERNATIVE 2 and 3. The seed without the size byte, and without the
    type byte. -/
def seedNoSize (P : Prim) (kn : Bytes) (c : Ctx) (x : Bytes) (f : Plain) : Bytes :=
  seedFn P kn ((seedCtx c).encode ++ [f.type ||| 0x88] ++ tagOf P kn c x f)

def seedNoType (P : Prim) (kn : Bytes) (c : Ctx) (x : Bytes) (f : Plain) : Bytes :=
  seedFn P kn ((seedCtx c).encode ++ [UInt8.ofNat (f.body.length + tagLen c.domain)] ++
    tagOf P kn c x f)

def pad16 (m : Bytes) : Bytes := (m ++ List.replicate 16 0).take 16

theorem pad16_length (m : Bytes) : (pad16 m).length = 16 := by
  simp only [pad16, List.length_take, List.length_append, List.length_replicate]; omega

/-- A primitive whose tags always collide and whose seeds do not: under the
    seed key (and the network key `[1]`) the "CMAC" is the first 16 bytes
    of the message, under every other key it is 16 zero bytes. Used only
    for the two counterexamples below. -/
def tagCollidingPrim : Prim where
  cmac k m := if k = [1] ∨ k = pad16 labelSeed then pad16 m else List.replicate 16 0
  aes _ _ := []
  cmacLen k m := by
    show List.length (if _ then _ else _) = 16
    split
    · exact pad16_length m
    · exact List.length_replicate

/-- COUNTEREXAMPLE for a seed without the size byte. Two frames of one
    context and type with different sizes whose tags collide: without the
    size they share a seed, with the size they do not. What the size byte
    buys is exactly this: a tag collision between frames of different size
    no longer gives a shared keystream. It buys nothing more. -/
theorem risk_seed_without_size :
    ∃ (c : Ctx) (f1 f2 : Plain), f1.WF 4 ∧ f2.WF 4 ∧ f1.body.length ≠ f2.body.length ∧
      seedNoSize tagCollidingPrim [1] c [] f1 = seedNoSize tagCollidingPrim [1] c [] f2 ∧
      seedOf tagCollidingPrim [1] c [] f1 ≠ seedOf tagCollidingPrim [1] c [] f2 :=
  ⟨⟨1, 0xBEEF, 1, 5, 3, 0⟩, ⟨[1, 2, 3, 4], 0x11, [9]⟩, ⟨[1, 2, 3, 4], 0x11, [9, 9]⟩,
    ⟨rfl, by decide, by decide⟩, ⟨rfl, by decide, by decide⟩, by decide, by decide, by decide⟩

/-- COUNTEREXAMPLE for a seed without the type byte, in the same way: two
    frames of one context and size with different types whose tags
    collide. -/
theorem risk_seed_without_type :
    ∃ (c : Ctx) (f1 f2 : Plain), f1.WF 4 ∧ f2.WF 4 ∧ f1.type ≠ f2.type ∧
      seedNoType tagCollidingPrim [1] c [] f1 = seedNoType tagCollidingPrim [1] c [] f2 ∧
      seedOf tagCollidingPrim [1] c [] f1 ≠ seedOf tagCollidingPrim [1] c [] f2 :=
  ⟨⟨1, 0xBEEF, 1, 5, 3, 0⟩, ⟨[1, 2, 3, 4], 0x11, [9]⟩, ⟨[1, 2, 3, 4], 0x13, [9]⟩,
    ⟨rfl, by decide, by decide⟩, ⟨rfl, by decide, by decide⟩, by decide, by decide, by decide⟩

/-- The seed with neither type nor size: seed context and tag. -/
def seedTagOnly (P : Prim) (kn : Bytes) (c : Ctx) (x : Bytes) (f : Plain) : Bytes :=
  seedFn P kn ((seedCtx c).encode ++ tagOf P kn c x f)

/-- A LIMIT OF WHAT TYPE AND SIZE ADD (proven, model). Under the two
    hypotheses "no seed collision" and "no tag collision" for the pair, a
    seed made of the seed context and the tag alone separates frames just
    as well: the tag already depends on type and size. Type and size in the
    seed input matter only in the case where the tag hypothesis fails. -/
theorem tradeoff_seed_type_and_size_redundant_without_tag_collision (P : Prim) (kn : Bytes)
    (c1 c2 : Ctx) (x1 x2 : Bytes) (f1 f2 : Plain)
    (hw1 : f1.WF (tagLen c1.domain)) (hw2 : f2.WF (tagLen c2.domain))
    (h : seedTagOnly P kn c1 x1 f1 = seedTagOnly P kn c2 x2 f2)
    (hseed : NoCollision (seedFn P kn) ((seedCtx c1).encode ++ tagOf P kn c1 x1 f1)
      ((seedCtx c2).encode ++ tagOf P kn c2 x2 f2))
    (hcol : NoCollision (tagFn P kn (tagLen c1.domain)) (tagInput c1 x1 f1) (tagInput c2 x2 f2)) :
    c1 = c2 ∧ x1 = x2 ∧ f1 = f2 := by
  obtain ⟨hc, htag⟩ := ctx_encode_inj (hseed h)
  have hd : c1.domain = c2.domain := by rw [← seedCtx_domain c1, ← seedCtx_domain c2, hc]
  apply safe_tag_input_injective hw1 hw2
  apply hcol
  have := htag
  simp only [tagOf, ← hd] at this
  exact this

/-! ## Property 5: nothing decrypted decides before the tag check -/

/-- PROVEN (model), no hypothesis. Whether a wire is refused before any key
    operation depends on its length, its type byte and its size byte and on
    nothing else. -/
theorem safe_shape_reads_clear_bytes_only (t cl : Nat) (w1 w2 : Bytes)
    (hl : w1.length = w2.length) (h4 : w1.getD 4 0 = w2.getD 4 0)
    (h5 : w1.getD 5 0 = w2.getD 5 0) : Shape t cl w1 ↔ Shape t cl w2 := by
  simp only [Shape, hl, h4, h5]

/-- PROVEN (model), no hypothesis. Decryption gives a result exactly when
    the shape check passes: no decrypted byte takes part in that decision. -/
theorem safe_decrypt_refuses_on_shape_only (P : Prim) (kn : Bytes) (sc : Ctx) (t cl : Nat)
    (w : Bytes) : (decryptWire P kn sc t cl w).isSome ↔ Shape t cl w := by
  unfold decryptWire
  split <;> simp_all

/-! ### The sync beacon -/

def rd16 (b : Bytes) (i : Nat) : UInt16 :=
  (b.getD i 0).toUInt16 ||| ((b.getD (i + 1) 0).toUInt16 <<< 8)

def rd32 (b : Bytes) (i : Nat) : UInt32 :=
  (b.getD i 0).toUInt32 ||| ((b.getD (i + 1) 0).toUInt32 <<< 8) |||
    ((b.getD (i + 2) 0).toUInt32 <<< 16) ||| ((b.getD (i + 3) 0).toUInt32 <<< 24)

/-- The tag context of a beacon, read from its decrypted body: network id
    at frame offset 8, manager at 14, network time at 21
    (`security_engine.hpp:40-42`, `security_engine.cpp:1008-1010`), so body
    offsets 2, 8 and 15. Slot and tx are 0. -/
def beaconCtx (body : Bytes) : Ctx := ⟨2, rd16 body 2, rd16 body 8, rd32 body 15, 0, 0⟩

/-- The constant seed context of every beacon. -/
def beaconSeedCtx : Ctx := ⟨2, 0, 0, 0, 0, 0⟩

/-- `SecurityEngine::OpenBeacon` as far as bytes go: decrypt from the wire
    alone, read the three fields, check the 8-byte tag with them. The
    decrypted bytes go to the tag check and nowhere else: this function has
    no other output. -/
def openBeacon (P : Prim) (kn : Bytes) (w : Bytes) : Option Plain :=
  (decryptWire P kn beaconSeedCtx 8 1 w).bind fun o => verify P kn (beaconCtx o.body) [] o

theorem verify_body {P : Prim} {kn : Bytes} {c : Ctx} {x : Bytes} {o : Opened} {f : Plain}
    (h : verify P kn c x o = some f) : f.body = o.body := by
  unfold verify at h
  split at h
  · injection h with h; rw [← h]
  · cases h

theorem openBeacon_openWith (P : Prim) (kn : Bytes) (w : Bytes) (f : Plain)
    (h : openBeacon P kn w = some f) : openWith P kn (beaconCtx f.body) [] w = some f := by
  unfold openBeacon at h
  unfold openWith
  have e1 : seedCtx (beaconCtx f.body) = beaconSeedCtx := rfl
  have e2 : tagLen (beaconCtx f.body).domain = 8 := rfl
  have e3 : clearLen (beaconCtx f.body).domain = 1 := rfl
  rw [e1, e2, e3]
  cases hd : decryptWire P kn beaconSeedCtx 8 1 w with
  | none => rw [hd] at h; cases h
  | some o =>
    rw [hd] at h
    simp only [Option.bind_some] at h ⊢
    rw [verify_body h]
    exact h

/-- PROVEN (model), no hypothesis. A wire is accepted as a beacon only if
    it is, byte for byte, the sealing of the accepted frame under the
    context that the frame's own fields give. The three fields that were
    read before the tag check are bytes the tag covers, and they are also
    the context of that tag. -/
theorem safe_beacon_open_only_sealed (P : Prim) (kn : Bytes) (w : Bytes) (f : Plain)
    (h : openBeacon P kn w = some f) :
    w = sealF P kn (beaconCtx f.body) [] f ∧ f.WF 8 ∧ 1 ≤ f.body.length :=
  safe_open_only_sealed P kn (beaconCtx f.body) [] w f (openBeacon_openWith P kn w f h)

/-- PROVEN (model). Hypothesis `hcol`: no collision of the 8-byte tag on
    the pair (the 2^-64 case). An honest node seals the beacon `f` under
    its context `c`. Any wire that carries that tag is accepted by
    `openBeacon` only if it is the honest wire unchanged, and then the
    context the receiver read from the decrypted bytes is the sender's. So
    a wrong network id, manager or network time in the decrypted bytes
    (changed ciphertext, changed `ver_flags`, changed type or size, which
    change the keystream) leads to refusal and to nothing else. -/
theorem safe_beacon_wrong_field_refused (P : Prim) (kn : Bytes) (c : Ctx) (f f' : Plain)
    (w' : Bytes) (hd : c.domain = 2) (hwf : f.WF 8)
    (hopen : openBeacon P kn w' = some f')
    (htag : wireTag 8 w' = wireTag 8 (sealF P kn c [] f))
    (hcol : NoCollision (tagFn P kn 8) (tagInput (beaconCtx f'.body) [] f') (tagInput c [] f)) :
    beaconCtx f'.body = c ∧ w' = sealF P kn c [] f := by
  have e : tagLen c.domain = 8 := by rw [hd]; rfl
  have := safe_same_tag_other_bytes_refused P kn c (beaconCtx f'.body) [] [] f f' w'
    (by rw [e]; exact hwf) (openBeacon_openWith P kn w' f' hopen) (by rw [e]; rfl)
    (by rw [e]; exact htag) (by rw [e]; exact hcol)
  exact ⟨this.1, this.2.2⟩

/-- PROVEN (model), no hypothesis. The byte `ver_flags`, which the receiver
    judges in clear before any key operation, is the first body byte of the
    accepted frame: the decision made on the clear byte was made on a byte
    the tag covers. -/
theorem safe_beacon_clear_flags_are_tagged (P : Prim) (kn : Bytes) (w : Bytes) (f : Plain)
    (h : openBeacon P kn w = some f) : w.getD 6 0 = f.body.getD 0 0 := by
  obtain ⟨hw, hwf, hb⟩ := safe_beacon_open_only_sealed P kn w f h
  rw [hw, sealF_stream]
  generalize stream P kn (seedOf P kn (beaconCtx f.body) [] f) = s
  have hH : (xorStream f.head s).length = 4 := by rw [xorStream_length, hwf.head4]
  obtain ⟨a, b, c, d, e⟩ := len4 hH
  rw [e]
  match hbody : f.body, hb with
  | b0 :: r, _ =>
    have e3 : clearLen (beaconCtx (b0 :: r)).domain = 1 := rfl
    simp [cryptBody, e3]

/-! ### The final join answer -/

inductive FinalVerdict
  /-- The tag verified with the pending challenge. -/
  | accepted (f : Plain)
  /-- The tag verified with the challenge before the pending one. -/
  | stale
  /-- Neither verified, or the shape was wrong. No failed check is counted. -/
  | ignored
  deriving DecidableEq, Repr

/-- `SecurityEngine::OpenFinalJoinResponse` as far as bytes go: one
    decryption, then the tag check with the pending and with the previous
    challenge (`security_engine.cpp:1058-1085`). `c` has domain 3. -/
def openFinal (P : Prim) (kn : Bytes) (c : Ctx) (pending : Bytes) (previous : Option Bytes)
    (w : Bytes) : FinalVerdict :=
  match decryptWire P kn (seedCtx c) (tagLen c.domain) (clearLen c.domain) w with
  | none => .ignored
  | some o =>
    match verify P kn c pending o with
    | some f => .accepted f
    | none =>
      match previous with
      | some p => if (verify P kn c p o).isSome then .stale else .ignored
      | none => .ignored

/-- PROVEN (model), no hypothesis. A final answer is accepted exactly when
    `openWith` accepts it with the pending challenge as extra input. The
    one decryption serves both tag checks because the keystream is made
    from clear bytes and not from the challenge. -/
theorem safe_final_accept_iff (P : Prim) (kn : Bytes) (c : Ctx) (pending : Bytes)
    (previous : Option Bytes) (w : Bytes) (f : Plain) :
    openFinal P kn c pending previous w = .accepted f ↔ openWith P kn c pending w = some f := by
  unfold openFinal openWith
  cases decryptWire P kn (seedCtx c) (tagLen c.domain) (clearLen c.domain) w with
  | none => simp
  | some o =>
    simp only [Option.bind_some]
    cases hv : verify P kn c pending o with
    | some g => simp
    | none =>
      cases previous with
      | none => simp
      | some p => by_cases hp : (verify P kn c p o).isSome <;> simp [hp]

/-- PROVEN (model). Hypothesis `hcol`: no collision of the 4-byte tag on
    the pair (the 2^-32 case). A sponsor seals the answer `f` under the
    context `c` and the challenge `x`. A node with the pending challenge
    `x'` and its own context `c'` of domain 3 accepts a wire with that tag
    only if `x' = x`, `c' = c` and the wire is unchanged. So an answer made
    for another challenge, an answer of another slot or network time, and
    a frame that was sealed as an ordinary frame (domain 1) are all
    refused. -/
theorem safe_final_answer_bound_to_challenge (P : Prim) (kn : Bytes) (c c' : Ctx) (x x' : Bytes)
    (previous : Option Bytes) (f f' : Plain) (w' : Bytes) (hwf : f.WF (tagLen c.domain))
    (hd : tagLen c'.domain = tagLen c.domain)
    (hacc : openFinal P kn c' x' previous w' = .accepted f')
    (htag : wireTag (tagLen c.domain) w' = wireTag (tagLen c.domain) (sealF P kn c x f))
    (hcol : NoCollision (tagFn P kn (tagLen c.domain)) (tagInput c' x' f') (tagInput c x f)) :
    c' = c ∧ x' = x ∧ w' = sealF P kn c x f :=
  safe_same_tag_other_bytes_refused P kn c c' x x' f f' w' hwf
    ((safe_final_accept_iff P kn c' x' previous w' f').1 hacc) hd htag hcol

/-- PROVEN (model). Hypothesis `hseed` for the pair. The keystream of a
    final join answer (domain 3) is never the keystream of an ordinary
    frame (domain 1) of the same slot, whatever the tags are: the domain
    byte is in the seed input. -/
theorem safe_final_answer_keystream_own_domain (P : Prim) (kn : Bytes) (c1 c3 : Ctx)
    (x : Bytes) (f1 f3 : Plain) (hw1 : f1.WF (tagLen c1.domain)) (hw3 : f3.WF (tagLen c3.domain))
    (h1 : c1.domain = 1) (h3 : c3.domain = 3)
    (hseed : NoCollision (seedFn P kn)
      (seedInput (seedCtx c1) (f1.type ||| 0x88)
        (UInt8.ofNat (f1.body.length + tagLen c1.domain)) (tagOf P kn c1 [] f1))
      (seedInput (seedCtx c3) (f3.type ||| 0x88)
        (UInt8.ofNat (f3.body.length + tagLen c3.domain)) (tagOf P kn c3 x f3))) :
    seedOf P kn c1 [] f1 ≠ seedOf P kn c3 x f3 := by
  intro h
  have := (safe_keystream_separation P kn c1 c3 [] x f1 f3 hw1 hw3 h hseed).2.1
  rw [h1, h3] at this
  exact absurd this (by decide)

end LoRaMesher.Security.Seal
