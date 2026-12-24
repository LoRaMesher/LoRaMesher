/-
  LoRaMesher.Election.Audit
  Axioms of the main results of the election study. Each line must list at
  most `propext`, `Classical.choice`, `Quot.sound`.
-/
import LoRaMesher.Election.Design

open LoRaMesher.Election

#print axioms toa_values
#print axioms slotMs_values
#print axioms slotMs_matches_timing
#print axioms nmTxMs_values
#print axioms superframeSlots_values
#print axioms superframeMs_values
#print axioms backoff_auto_bounds
#print axioms listenWindow_superframes
#print axioms defect_hidden_claimants_two_managers
#print axioms defect_hidden_claimants_member_flips
#print axioms defect_hidden_claimants_node_only_relay
#print axioms line_strong_relay_one_manager
#print axioms defect_one_way_link_two_managers
#print axioms pair_two_way_one_manager
#print axioms today_winners_not_neighbours
#print axioms today_single_hop_at_most_one
#print axioms today_strongest_wins
#print axioms defect_winners_multi_hop
#print axioms defect_multihop_listen_window_too_short
#print axioms defect_multihop_unanswered_claim_creates_network
#print axioms today_manager_latest_values
#print axioms today_manager_earliest_values
#print axioms today_all_back_values
#print axioms View.better_total
#print axioms flood_reaches
#print axioms flood_one_manager
#print axioms old_manager_returns_yields
#print axioms limit_best_view_of_dead_manager
#print axioms limit_manager_neighbours_hear_only_it
#print axioms succession_keeps_slots
#print axioms inv_all
#print axioms succession_one_manager
#print axioms setting_consistent
#print axioms thrOfIndex_gap
#print axioms limit_gap_too_small_two_managers
#print axioms limit_gap_two_tight
#print axioms same_hop_claims_close
#print axioms ranked_succession
#print axioms newerTerm_matches
#print axioms betterWire_matches
#print axioms limit_term_wraps
#print axioms candD_manager_values
#print axioms candD_all_values
#print axioms candD_fallback_values
#print axioms candA_values
#print axioms candB_values
#print axioms gain_all_back
#print axioms term_byte_airtime
