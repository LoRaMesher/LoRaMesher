/-
  LoRaMesher.Security.Mixed
  DESIGN STUDY. What a node does with a frame of the other kind when a
  protected and an unprotected network, or two firmware generations, share
  the air. The signal is one bit of the type byte (bit 7, "S", as in the
  draft specification S3.1) and, in the versioned beacon, one bit of
  `layout_flags` that says the same inside the tagged payload.

  The rule of the standards (survey section 3.4): decide on one early
  field, drop in silence, never answer, never stay awake for it.
-/
namespace LoRaMesher.Security.Mixed

/-- The switch of the node. `off` is the default of 3.0.0. -/
inductive Mode | off | on
  deriving DecidableEq, Repr

/-- What arrives. `protectedFrame ok flag`: the S bit is set, `ok` says
    whether the tag verifies under this node's key and clock, `flag` is the
    protection bit of `layout_flags` when the frame is a beacon (true for
    every other frame). -/
inductive Rx
  | plainFrame
  | protectedFrame (tagOk : Bool) (flag : Bool)
  deriving DecidableEq, Repr

inductive Verdict
  /-- Parse and process. -/
  | accept
  /-- Drop in the header parser, count, no answer, no state change. -/
  | dropCount
  deriving DecidableEq, Repr

def decide' : Mode → Rx → Verdict
  | .off, .plainFrame => .accept
  | .off, .protectedFrame _ _ => .dropCount
  | .on, .plainFrame => .dropCount
  | .on, .protectedFrame true true => .accept
  | .on, .protectedFrame _ _ => .dropCount

/-- PROVEN (decision table). A node accepts a frame only of its own kind,
    and a protected node only with a valid tag and a consistent flag. There
    is no mixed mode and no downgrade: a protected node never processes a
    plain frame, a plain node never processes a protected one. -/
theorem safe_mixed_accept_only_own_kind (m : Mode) (r : Rx) (h : decide' m r = .accept) :
    (m = .off ∧ r = .plainFrame) ∨ (m = .on ∧ r = .protectedFrame true true) := by
  rcases r with _ | ⟨a, b⟩
  · cases m <;> simp_all [decide']
  · cases m <;> cases a <;> cases b <;> simp_all [decide']

/-- PROVEN (decision table). With the switch off, a plain frame is handled
    exactly as before: the feature changes nothing for an unprotected
    network. -/
theorem safe_off_is_transparent : decide' .off .plainFrame = .accept := rfl

/-- The type byte of a protected frame: bit 7 set (draft S3.1). -/
def wireType (plainType : UInt8) : UInt8 := 0x80 ||| plainType

/-- The category check of `message_type::IsValidType`
    (`message_type.hpp:143-161` on release/3.0.0 accepts the categories
    1 to 4 and a subtype other than 0). Category 5 is allowed here as well,
    for a later key message category, so the result below is the stronger
    one. -/
def plainParserAccepts (type : UInt8) : Bool :=
  decide ((1 : UInt8) ≤ type >>> 4) && decide (type >>> 4 ≤ (5 : UInt8))

/-- COMPUTED over all 256 type bytes. Every protected type byte has a
    category of 8 or more, so a parser that accepts categories 1 to 5
    refuses it. This is the reason a node with the switch off, and a 2.0.0
    node, drop protected frames at the type check. That
    `BaseHeader::Deserialize` calls this check for every received frame is
    a statement about the C++ that a test must confirm. -/
theorem safe_protected_type_refused_by_plain_parser :
    ∀ t : UInt8, plainParserAccepts (wireType t) = false := by decide

end LoRaMesher.Security.Mixed
