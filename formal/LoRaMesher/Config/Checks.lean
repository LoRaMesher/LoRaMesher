/-
  LoRaMesher.Config.Checks
  Kernel-checked facts: the model against `main`, the configurations to
  avoid and the findings about the configuration code. The grid checks are
  in `GridChecks.lean` and `Pareto.lean`. Every theorem here is `decide +kernel`: an evaluation
  of the model by the Lean kernel, no axiom added.
-/
import LoRaMesher.Config.Recipes

namespace LoRaMesher.Config

/-! ## The model against `main` -/

/-- With the layout `main` hard-codes (ceiling 255, 20-byte beacon) the
    model gives the superframes of `Election/Numbers.lean`: 198, 255, 255
    slots for 10 nodes and 243, 255, 255 for 50 nodes at SF7, SF9, SF12. -/
theorem main_matches_numbers :
    ∀ sf ∈ [7, 9, 12], ∀ nd ∈ [(10, 2), (50, 3)],
      ((mk sf 125 2).planMain nd.1 nd.2).total = Election.superframeSlots sf nd.1 nd.2 ∧
      ((mk sf 125 2).planMain nd.1 nd.2).total * (mk sf 125 2).slotMs
        = Election.superframeMs sf nd.1 nd.2 := by
  decide +kernel

/-- Superframe slots of the defaults (2 data slots, 1 %), 10 nodes at depth
    3 and 50 nodes at depth 3, SF7 to SF12 at 125 kHz, on the pull request
    (ceiling 512) and on `main` (ceiling 255). -/
theorem default_superframes :
    ([7, 8, 9, 10, 11, 12].map fun sf =>
      [(mk sf 125 2).sfSlots 10 3, (mk sf 125 2).sfSlots 50 3,
       ((mk sf 125 2).planMain 10 3).total, ((mk sf 125 2).planMain 50 3).total])
    = [[198, 243, 198, 243], [220, 268, 220, 255], [266, 356, 255, 255],
       [351, 512, 255, 255], [386, 512, 255, 255], [405, 512, 255, 255]] := by
  decide +kernel

/-! ## Configurations to avoid -/

/-- AVOID 1. On `main` (ceiling 255 slots) the defaults at SF9 to SF12 with
    10 nodes cannot meet 1 %: the superframe is 255 slots and the planned
    time on air is more than 1 % of it. Values: planned ms, superframe ms. -/
theorem avoid_main_sf9_to_sf12 :
    ([9, 10, 11, 12].map fun sf =>
      let k := mk sf 125 2
      [k.txMs 10 kSyncBeaconBytesMain, (k.planMain 10 3).total * k.slotMs])
    = [[1989, 191250], [2629, 191250], [5587, 369750], [10355, 663000]] ∧
    1989 * 100 > 191250 ∧ 2629 * 100 > 191250 ∧ 5587 * 100 > 369750 ∧
    10355 * 100 > 663000 := by
  decide +kernel

/-- The same on `main` with the routing frame a node really sends (at most
    `sliceCap` entries): a node that fills both data slots in every
    superframe is still above 1 % at SF9 to SF12. -/
theorem avoid_main_real_duty :
    ∀ sf ∈ [9, 10, 11, 12],
      let k := mk sf 125 2
      (toa k.radio kSyncBeaconBytesMain + toa k.radio (routingBytes (min 9 (sliceCap k)))
        + 2 * toa k.radio k.pkt) * 100 > (k.planMain 10 3).total * k.slotMs := by
  decide +kernel

/-- AVOID 2. On the pull request the defaults with 50 nodes at SF10, SF11
    and SF12 hit the 512-slot ceiling and the planned duty is above the
    target (10153, 11276, 11594 ppm). The duty of a node that fills its
    slots stays below 1 % (5567, 6091, 6425 ppm) because the routing frame
    it really sends is much shorter than the planned one. -/
theorem avoid_sf10_to_sf12_50_nodes :
    ([10, 11, 12].map fun sf =>
      let k := mk sf 125 2
      (k.sfSlots 50 3, k.targetMet 50 3, k.dutyPpm 50 3, k.realDutyPpm 50 3 2))
    = [(512, false, 10153, 5567), (512, false, 11276, 6091), (512, false, 11594, 6425)] := by
  decide +kernel

/-- AVOID 3. `max_packet_size` below 23 bytes: no routing entry fits in a
    control frame, so no route is ever announced. 23 bytes leave 13 bytes of
    payload. `Validate` accepts every value. -/
theorem avoid_packet_below_23 :
    (∀ pkt ∈ List.range 23, sliceCap { maxPacket := pkt } = 0) ∧
    sliceCap { maxPacket := 23 } = 1 ∧ payloadMax 23 = 13 ∧ payloadMax 10 = 0 := by
  decide +kernel

/-- AVOID 4. A duty target the ceiling cannot reach. `setTargetDutyCycle(0.001)`
    at the defaults: the superframe stops at 512 slots and the planned duty
    is 3863 ppm, not 1000. To sleep more than that the slot must be
    shortened (smaller `max_packet_size`), nothing else helps. -/
theorem avoid_unreachable_target :
    ((mk 7 125 2 1000).sfSlots 10 3, (mk 7 125 2 1000).targetMet 10 3,
     (mk 7 125 2 1000).dutyPpm 10 3) = (512, false, 3863) := by
  decide +kernel

/-- AVOID 5. Three or four data slots per node with the default
    `max_data_slots = 100` in a large network: the data band is cut and the
    highest control indices own no data slot. With 3 slots index 33 owns
    one and index 34 none. With 4 slots index 25 owns none. -/
theorem avoid_data_cap_starves_nodes :
    [ownSlots { dataSlots := 3 } 50 32, ownSlots { dataSlots := 3 } 50 33,
     ownSlots { dataSlots := 3 } 50 34, ownSlots { dataSlots := 4 } 50 24,
     ownSlots { dataSlots := 4 } 50 25] = [3, 1, 0, 4, 0] := by
  decide

/-- AVOID 6. `min_sleep_fraction = 0.9` pins the superframe at the ceiling
    as soon as the active band passes 51 slots: 420 slots for 10 nodes, 512
    for 25 nodes (87 active slots would need 870). -/
theorem avoid_sleep_fraction_09 :
    (({ slots := { sleepNum := 9 } } : Config).sfSlots 10 3,
     ({ slots := { sleepNum := 9 } } : Config).sfSlots 25 3,
     (({ slots := { sleepNum := 9 } } : Config).plan 25 3).active) = (420, 512, 87) := by
  decide +kernel

/-- AVOID 7. Small packets shrink the routing slice. At SF7 a
    `max_packet_size` of 40 carries 1 routing entry per control frame, 64
    carries 2, 100 carries 5, 242 carries 19. At SF10 to SF12 (125 kHz) the
    51-byte cap carries 3. A table of `n - 1` routes then needs
    `ceil((n - 1) / slice)` superframes to be announced once. -/
theorem avoid_small_slice :
    ([40, 64, 100, 242].map fun pkt => sliceCap { maxPacket := pkt }) = [1, 2, 5, 19] ∧
    ([7, 8, 9, 10, 11, 12].map fun sf => sliceCap (mk sf 125 2)) = [19, 21, 9, 3, 3, 3] := by
  decide +kernel

/-! ## Findings about the configuration code -/

/-- FINDING. The superframe is sized with a routing frame of
    `min(13 + 10 (n - 1), 255)` bytes (network_service.cpp:1744-1755), but a
    node sends at most `sliceCap` entries. At SF10, SF11, SF12 with 10 nodes
    the planned frame (103 bytes: 1026, 2216, 4104 ms) is longer than the
    whole slot (750, 1450, 2600 ms). Planned ms against real ms, and the
    superframe in slots against the one the real time on air would give. -/
theorem finding_planned_routing_frame_too_long :
    ([10, 11, 12].map fun sf =>
      let k := mk sf 125 2
      [toa k.radio (routingBytes 9), k.slotMs, k.txMs 10, k.txRealMs 10 2, k.sfSlots 10 3,
       (computePlan true k.slots 10 3 (k.txRealMs 10 2) k.slotMs).total])
    = [[1026, 750, 2629, 2138, 351, 286], [2216, 1450, 5587, 4522, 386, 312],
       [4104, 2600, 10519, 8553, 405, 329]] := by
  decide +kernel

/-- FINDING. `Sanitized` and `Validate` accept zero data slots per node and
    zero discovery slots per hop. The first leaves no node able to send, the
    second leaves no slot to join in. -/
theorem finding_zero_slots_accepted :
    ({ dataSlots := 0 } : SlotConfig).sanitized.dataSlots = 0 ∧
    ({ slots := { dataSlots := 0 } } : Config).bytesPerSf = 0 ∧
    ({ discPerHop := 0 } : SlotConfig).sanitized.discPerHop = 0 ∧
    (({ slots := { discPerHop := 0 } } : Config).plan 10 3).discovery = 0 := by
  decide +kernel

/-- FINDING. The defaults pass through `Sanitized` unchanged. -/
theorem sanitized_default : ({} : SlotConfig).sanitized = {} := by decide

end LoRaMesher.Config
