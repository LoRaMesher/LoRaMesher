/-
  LoRaMesher.Merge.Audit
  Axioms of the results of the merge study. Each line must list at most
  `propext`, `Classical.choice`, `Quot.sound`.
-/
import LoRaMesher.Merge.Today
import LoRaMesher.Merge.Overhear
import LoRaMesher.Merge.Follow
import LoRaMesher.Merge.Switch

open LoRaMesher.Merge

#print axioms today_member_drops_foreign_beacon
#print axioms today_manager_logs_foreign_beacon
#print axioms today_manager_blind_to_same_id
#print axioms today_orphan_adopts_any_network
#print axioms today_member_adopts_same_id_other_manager
#print axioms today_zero_id_passes
#print axioms defect_foreign_claim_dissolves_manager
#print axioms fixed_foreign_claim_ignored
#print axioms defect_foreign_routing_frame_inflates_control_band
#print axioms defect_foreign_routing_frames_block_joins
#print axioms fixed_foreign_routing_frame_dropped
#print axioms fixed_own_routing_frame_unchanged
#print axioms fixed_control_band_unchanged
#print axioms today_foreign_broadcast_crosses
#print axioms listenSlots_values
#print axioms lone_manager_listens_values
#print axioms goodPhases_values
#print axioms longestDeafRun_values
#print axioms drift_cross_values
#print axioms unequal_wait_values
#print axioms equal_superframes_never
#print axioms superframe_sizes_values
#print axioms superframe_ms_values
#print axioms daily_scan_values
#print axioms sweep_slot_values
#print axioms stray_beacon_values
#print axioms stray_beacon_bound_values
#print axioms beacon_jam_superframes_values
#print axioms discovery_window_share_values
#print axioms merge_frame_airtime_values
#print axioms Key.better_irrefl
#print axioms Key.better_asymm
#print axioms Key.better_trans
#print axioms Key.better_total
#print axioms keys_differ_of_managers
#print axioms exactly_one_yields
#print axioms never_yields_to_self
#print axioms winner_comm
#print axioms winner_not_beaten
#print axioms winner_assoc
#print axioms static_better_iff_rank
#print axioms merged_beats_both_old_keys
#print axioms merged_never_yields_to_old_frames
#print axioms static_three_order_independent
#print axioms static_merge_comm
#print axioms merge_keeps_nodes
#print axioms risk_size_order_dependent_survivor
#print axioms risk_snapshot_both_yield
#print axioms risk_snapshot_neither_yields
#print axioms static_ignores_size
#print axioms limit_static_small_beats_large
#print axioms Key.betterThread_asymm
#print axioms Key.betterThread_total
#print axioms thread_order_differs
#print axioms singleton_yields_in_both
#print axioms runEv_le
#print axioms runPh_mono
#print axioms runEv_ge
#print axioms follow_reaches
#print axioms follow_one_network
#print axioms merged_is_stable
#print axioms stale_worse_frame_ignored
#print axioms fixed_join_before_leave
#print axioms risk_stale_frame_splits
#print axioms risk_one_way_border_no_merge
#print axioms one_way_border_hearing_side_learns
#print axioms rejoinSuperframes_values
#print axioms rejoin_admits_all
#print axioms inv_init
#print axioms inv_step
#print axioms inv_reachable
#print axioms no_mutual_commit
#print axioms commit_chain_later
#print axioms no_commit_cycle3
#print axioms last_committed_target_stays
#print axioms commit_has_grant
#print axioms stale_grant_unusable
#print axioms ctr_mono
#print axioms committed_is_final
#print axioms happy_path_three_steps
#print axioms crossed_requests_block
#print axioms merged_indices_distinct
#print axioms merged_indices_in_range
#print axioms data_slot_one_owner
#print axioms capacity_fits_values
#print axioms risk_capacity_1_plus_50
#print axioms risk_sparse_indices_overflow
#print axioms risk_reservation_expired_duplicate_index
#print axioms reservation_covers_landing
#print axioms all_switch_together
#print axioms batch_merge_terminates
#print axioms same_schedule_disjoint
#print axioms switch_no_double_tx
#print axioms risk_straggler_overlaps
#print axioms phase_room_values
#print axioms clock_room_values
