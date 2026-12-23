/-
  LoRaMesher.SlotOpt.Lookup
  Cost of holding and reading the slot table.

  Today (lora_mesh_protocol.cpp:1360-1367) every slot transition walks the
  whole table through a `std::function` to find the entry whose
  `slot_number` equals the current slot and to count the discovery slots
  before it. `GetNextActiveSlot` (:1679-1690) and `ListensUntilSyncBeacon`
  (:1698-1724, with a heap vector of `total` entries) walk it again.

  The model shows that the walk is not needed: entry `i` has slot number `i`
  and the discovery slots are the tail, so both answers are one array read
  and one subtraction. It also shows that the table itself is a function of
  five band sizes (`fill_eq`), so it could be computed slot by slot with no
  array at all.
-/
import LoRaMesher.SlotOpt.Energy

namespace LoRaMesher.SlotOpt

open LoRaMesher.Slots

/-- GAIN, direct lookup. In a rebuilt table the entry at array index `i` is
    the one with `slot_number == i`. The search of `OnSlotTransition` can be
    replaced by `slot_table_[current_slot]`. -/
theorem gain_direct_lookup (ctx : Ctx) (nodes : List NodeView) (fl : FloatInputs) (hop : UInt8)
    (i : Nat) (h : i < (computeBandSizes ctx nodes fl).slotCount.toNat) :
    ((rebuild ctx nodes fl hop)[i]?).map (·.slotNumber.toNat) = some i := by
  have h255 := slotCount_le_255 ctx nodes fl
  simp only [rebuild, table_get _ _ _ _ _ h, Option.map_some,
    slotNumber_eq _ _ _ _ _ (show i < 65536 by omega)]

/-- GAIN, table on demand. Every entry of a rebuilt table is the closed form
    `slotAt`, which reads the five band sizes, the node's index and hop
    distance, and for a data slot one pass of `FindDataSlotOwner`. No array
    is needed to answer "what is slot `i`". -/
theorem gain_on_demand_table (ctx : Ctx) (nodes : List NodeView) (fl : FloatInputs) (hop : UInt8)
    (i : Nat) (h : i < (computeBandSizes ctx nodes fl).slotCount.toNat) :
    (rebuild ctx nodes fl hop)[i]? = some (slotAt ctx nodes (computeBandSizes ctx nodes fl) hop i) :=
  table_get _ _ _ _ _ h

/-- A rebuilt table holds no DISCOVERY_TX slot. They only appear when
    `SetJoiningSlots` or `ScheduleDiscoverySlotForwarding` converts a
    DISCOVERY_RX slot in place, which does not change the count below. -/
theorem slotAt_ne_discoveryTx (ctx : Ctx) (nodes : List NodeView) (plan : Plan) (hop : UInt8)
    (pos : Nat) : (slotAt ctx nodes plan hop pos).type ≠ .discoveryTx := by
  simp only [slotAt]
  split
  · have := syncSlot_type ctx hop pos
    intro e; simp only [mkSlot] at e; rw [e] at this; simp at this
  · split
    · have := controlSlot_type ctx (pos - (layout plan).n1)
      intro e; simp only [mkSlot] at e; rw [e] at this; simp at this
    · split
      · have := dataSlot_type ctx nodes (pos - ((layout plan).n1 + (layout plan).n2))
        intro e; simp only [mkSlot] at e; rw [e] at this; simp at this
      · split <;> simp [mkSlot]

private theorem countP_window (a c : Nat) :
    ∀ n, (List.range' 0 n).countP (fun q => decide (a ≤ q ∧ q < c)) = min c n - a := by
  intro n
  induction n with
  | zero => simp
  | succ n ih =>
    rw [List.range'_concat, List.countP_append, ih]
    simp only [Nat.zero_add, List.countP_cons, List.countP_nil]
    split <;> rename_i h <;> simp only [decide_eq_true_eq] at h <;> omega

/-- `SlotAllocation::IsDiscoverySlot`. -/
def isDiscovery (s : SlotAllocation) : Bool := s.type == .discoveryRx || s.type == .discoveryTx

/-- GAIN, discovery index without a walk. The value that `OnSlotTransition`
    computes by counting the discovery slots before the current slot is
    `current_slot - (slot_count - discovery slots written)`, zero before the
    tail. -/
theorem gain_discovery_index_closed (ctx : Ctx) (nodes : List NodeView) (plan : Plan)
    (hop : UInt8) (cur : Nat) (hcur : cur ≤ plan.slotCount.toNat) :
    (fillSlotTable ctx nodes plan hop).countP
        (fun s => decide (s.slotNumber.toNat < cur) && isDiscovery s)
      = cur - (plan.slotCount.toNat - (layout plan).dr) := by
  have hsc := plan.slotCount.toNat_lt
  rw [fill_eq, List.countP_map]
  rw [List.countP_congr (q := fun q => decide (plan.slotCount.toNat - (layout plan).dr ≤ q ∧ q < cur))]
  · rw [countP_window]; omega
  · intro q hq
    rw [List.mem_range'_1] at hq
    have hnum := slotNumber_eq ctx nodes plan hop q (by omega)
    have htail := discovery_tail ctx nodes plan hop q
    have hntx := slotAt_ne_discoveryTx ctx nodes plan hop q
    simp only [Function.comp, isDiscovery, hnum, Bool.and_eq_true, decide_eq_true_eq,
      Bool.or_eq_true, beq_iff_eq]
    constructor
    · intro ⟨a, b⟩
      rcases b with b | b
      · exact ⟨htail.mp b, a⟩
      · exact absurd b hntx
    · intro ⟨a, b⟩; exact ⟨b, Or.inl (htail.mpr a)⟩

/-- Work per superframe of the walk in `OnSlotTransition`: one visit per
    table entry at every slot. 243 slots (50 nodes, SF7): 59 049 visits. 255
    slots: 65 025. 512 slots (the ceiling of PR 161): 262 144. Direct lookup:
    one read per slot. -/
theorem gain_direct_lookup_work :
    243 * 243 = 59049 ∧ 255 * 255 = 65025 ∧ 512 * 512 = 262144 := by decide

/-- RAM of the table. `SlotAllocation` holds a `uint16_t` slot number, a
    one-byte type and a `uint16_t` address: 6 bytes with alignment 2. The
    array has 256 entries today (1536 bytes) and `LORAMESHER_MAX_SLOTS = 512`
    entries with PR 161 (3072 bytes). -/
theorem table_ram_bytes : kMaxSlots * 6 = 1536 ∧ 512 * 6 = 3072 := by decide

end LoRaMesher.SlotOpt
