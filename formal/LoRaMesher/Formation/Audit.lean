/-
  LoRaMesher.Formation.Audit
  Axioms of the results of the formation study. Each line must list at most
  `propext`, `Classical.choice`, `Quot.sound`.
-/
import LoRaMesher.Formation.Design

open LoRaMesher.Formation

#print axioms discoveryTimeout_bounds
#print axioms jitter_first_draw
#print axioms jitter_gap
#print axioms jitter_adjacent
#print axioms defect_low_addresses_same_timeout
#print axioms jitter_rejected_address
#print axioms beaconHeardMs_values
#print axioms loneSuperframe_values
#print axioms maxSuperframe_values
#print axioms defect_window_shorter_than_superframe
#print axioms race_outcome
#print axioms race_outcome_consistent
#print axioms race_first_creates
#print axioms race_no_late_manager
#print axioms race_one_manager_iff
#print axioms risk_race_two_managers
#print axioms risk_pair_two_networks
#print axioms defect_cold_start_adjacent_addresses
#print axioms defect_cold_start_address_gap_sf7
#print axioms defect_cold_start_address_gap_sf12
#print axioms today_pair_one_network
#print axioms risk_offset_cancels_jitter
#print axioms late_node_iff
#print axioms risk_late_node_misses
#print axioms late_node_hears
#print axioms defect_late_node_second_network
#print axioms missPermille_values
#print axioms defect_two_cold_start_managers_stay
#print axioms today_discovery_ignores_claim
#print axioms todayJoined_values
#print axioms hail_unheard_creates
#print axioms hail_lowest_creates
#print axioms hail_defers
#print axioms hail_one_manager
#print axioms pair_defers
#print axioms risk_pair_same_positions
#print axioms pair_two_managers_iff
#print axioms limit_one_way_link
#print axioms example_one_manager
#print axioms posMs_values
#print axioms hailPhase_values
#print axioms hail_airtime
#print axioms populated_never_yields
#print axioms lonely_exactly_one_yields
#print axioms lonely_yields_to_populated
#print axioms lonely_auto_yields_to_configured
#print axioms lonely_configured_keeps
#print axioms lonely_at_most_one_survivor
#print axioms lonely_best_survives
#print axioms lonelyListen_values
#print axioms lonely_listen_covers
#print axioms fixed_late_node_hears
#print axioms designJoined_values
#print axioms manager_time_compared
#print axioms designRepaired_values
#print axioms candA_values
#print axioms candD_values
#print axioms shortSuperframe_values
