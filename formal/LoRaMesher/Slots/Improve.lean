/-
  LoRaMesher.Slots.Improve
  Two facts about the slot order that the model exposes, behind the
  improvement ideas of the report (section 6). They are properties of the
  firmware as shipped, not defects.
-/
import LoRaMesher.Slots.Properties

namespace LoRaMesher.Slots

/-- The data band is ordered by control index: every data slot of a lower
    index comes before every data slot of a higher index. A packet therefore
    crosses a hop inside one superframe only when the receiver's index is
    higher than the sender's. -/
theorem gain_data_band_order (ctxA ctxB : Ctx) (nodesA nodesB : List NodeView) (plan : Plan)
    (hopA hopB : UInt8) (hdef : ctxA.defData = ctxB.defData)
    (hidx : ctxA.myIdx.toNat < ctxB.myIdx.toNat) (p q : Nat)
    (hA : (slotAt ctxA nodesA plan hopA p).type = .tx)
    (hB : (slotAt ctxB nodesB plan hopB q).type = .tx) : p < q := by
  rw [dataTx_iff] at hA hB
  obtain ⟨a1, a2, a3⟩ := hA
  obtain ⟨b1, b2, b3⟩ := hB
  have hn3 := (layout_sum plan).2.2.2.1
  have hD := plan.totalData.toNat_lt
  rcases Nat.lt_or_ge p q with h | h
  · exact h
  · exfalso
    have ea := dataControlIndex_toNat ctxA (p - ((layout plan).n1 + (layout plan).n2)) (by omega)
    have eb := dataControlIndex_toNat ctxB (q - ((layout plan).n1 + (layout plan).n2)) (by omega)
    rw [a3] at ea; rw [b3, ← hdef] at eb
    have : (q - ((layout plan).n1 + (layout plan).n2)) / ctxA.defData.toNat
        ≤ (p - ((layout plan).n1 + (layout plan).n2)) / ctxA.defData.toNat :=
      Nat.div_le_div_right (by omega)
    omega

/-- The last sync beacon slot (layer `depth`) is listened to only by a node
    at hop distance `depth + 1`. In a network whose depth is `depth` no member
    is that far, so no member has SYNC_BEACON_RX there: the deepest nodes
    forward the beacon to nobody. -/
theorem gain_last_sync_slot_unheard (ctx : Ctx) (nodes : List NodeView) (plan : Plan)
    (hop : UInt8) (layer : Nat) (h0 : 0 < layer) (h : layer < (layout plan).n1)
    (hdeep : hop.toNat ≤ layer) :
    (slotAt ctx nodes plan hop layer).type ≠ .syncBeaconRx := by
  intro e
  have := ((sync_layer ctx nodes plan hop layer h0 h).2).mp e
  omega

end LoRaMesher.Slots
