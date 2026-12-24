/-
  LoRaMesher.Slots.Config
  Configuration bounds: which configurations `LoRaMeshProtocolConfig::Validate`
  (src/types/configurations/protocol_configuration.hpp:663-694, commit 6f8ef0a)
  accepts, and whether the slot table fits for all of them.

  `Validate` checks the node address, the hello interval, the route timeout,
  `1 <= max_hops <= 16` and the guard times. It places no condition on
  `max_network_nodes`, `max_data_slots`, `default_data_slots` or the subslot
  configurations, so every value of those is an accepted configuration.
-/
import LoRaMesher.Slots.Agreement

namespace LoRaMesher.Slots

/-- `LoRaMeshProtocolConfig::kMaxHopsLimit` (protocol_configuration.hpp:198). -/
def kMaxHopsLimit : Nat := 16

/-- A manager with the given limits and a member at control index `top`. -/
def bigNm (maxNodes maxData defData : UInt8) : Ctx where
  nodeAddress := 1
  networkManager := 1
  inNmState := true
  networkCreator := true
  depth := 1
  slotsPerSuperframe := 0
  beaconNodeCount := 1
  myIdx := 0
  reservedMax := 0
  maxNodes := maxNodes
  maxData := maxData
  defData := defData
  churn := 2

/-- An accepted configuration whose network does not fit the superframe:
    `max_network_nodes = 120`, `max_data_slots = 240`, 2 data slots per node.
    With 100 members in a 1-hop network the manager needs 309 active slots
    (2 sync, 101 control, 202 data, 4 discovery). The table is capped at 255
    slots, so the data band is cut at 152 slots (the members with indices 76
    to 100 have no data slot) and no discovery slot is left: no node can join
    any more and an NM_CLAIM cannot be heard. -/
theorem defect_accepted_config_overflows_superframe :
    let nm := bigNm 120 240 2
    let plan := computeBandSizes nm [⟨0x64, 100, true, 0⟩] noFloat
    plan.totalActive = 309 ∧ plan.slotCount = 255 ∧
    (layout plan).n3 = 152 ∧ (layout plan).dr = 0 ∧ (layout plan).sl = 0 := by
  decide

-- mirrors: src/types/configurations/protocol_configuration.hpp::LoRaMeshProtocolConfig::Validate
/-- Proposed validation rule, on configuration values only: the worst-case
    active band (depth at `max_hops`, every control index in use) plus the
    churn margin fits in 255 slots. -/
def configFits (maxHops maxNodes maxData defData churn : UInt8) : Prop :=
  3 * (maxHops.toNat + 1) + maxNodes.toNat
    + min (maxNodes.toNat * defData.toNat) maxData.toNat + churn.toNat ≤ 255

/-- The default configuration passes the rule, also at `max_hops = 16`. -/
theorem default_config_fits : configFits 5 50 100 2 2 ∧ configFits 16 50 100 2 2 := by
  unfold configFits; decide

/-- Fixed: under the proposed rule the manager's superframe always holds the
    whole active band, so nothing is cut and the discovery tail is complete.
    `maxHops` is the configured hop limit, which bounds the network depth. -/
theorem fixed_validated_config_fits (ctx : Ctx) (nodes : List NodeView) (fl : FloatInputs)
    (maxHops : UInt8) (hcreator : ctx.networkCreator = true)
    (hdepth : ctx.depth.toNat ≤ maxHops.toNat)
    (hfit : configFits maxHops ctx.maxNodes ctx.maxData ctx.defData ctx.churn) :
    let plan := computeBandSizes ctx nodes fl
    plan.totalActive.toNat ≤ plan.slotCount.toNat ∧
    (layout plan).n3 = plan.totalData.toNat ∧
    (layout plan).dr = plan.discovery.toNat := by
  have hb := bands_exact ctx nodes fl
  have hc := control_le_maxNodes ctx nodes
  have hs := slotCount_creator ctx nodes fl hcreator
  simp only at hb hs ⊢
  obtain ⟨h0, h1, h2, h3, h4⟩ := hb
  have hmono : (controlSlots ctx nodes).toNat * ctx.defData.toNat
      ≤ ctx.maxNodes.toNat * ctx.defData.toNat := Nat.mul_le_mul_right _ hc
  unfold configFits at hfit
  rw [h0] at h3
  have hact : (computeBandSizes ctx nodes fl).totalActive.toNat + ctx.churn.toNat ≤ 255 := by
    rw [h4, h1, h2, h3, h0]; omega
  have hle : (computeBandSizes ctx nodes fl).totalActive.toNat
      ≤ (computeBandSizes ctx nodes fl).slotCount.toNat := by omega
  have hfits := layout_fits (computeBandSizes ctx nodes fl) (by omega)
  exact ⟨hle, hfits.2.2.1, hfits.2.2.2⟩

/-! ### Degenerate values the validator accepts -/

/-- `default_data_slots = 0` is accepted and yields no data band at all: no
    node can ever send application data. The division by zero at
    slot_scheduler.cpp:302 is not reached, because the data loop runs zero
    times. -/
theorem zero_data_slots_no_data_band (ctx : Ctx) (nodes : List NodeView) (fl : FloatInputs)
    (h : ctx.defData = 0) : (computeBandSizes ctx nodes fl).totalData = 0 := by
  apply UInt8.toNat_inj.mp
  have := (bands_exact ctx nodes fl).2.2.2.1
  rw [this, h]; simp

/-- `max_network_nodes = 0` is accepted and yields no control band: not even
    the manager has a control slot. -/
theorem zero_max_nodes_no_control_band (ctx : Ctx) (nodes : List NodeView)
    (h : ctx.maxNodes = 0) : controlSlots ctx nodes = 0 := by
  apply UInt8.toNat_inj.mp
  have := control_le_maxNodes ctx nodes
  rw [h] at this; simpa using this

end LoRaMesher.Slots
