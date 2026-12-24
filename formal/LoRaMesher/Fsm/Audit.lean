/-
  LoRaMesher.Fsm.Audit
  Axiom audit of the main theorems of the component. Each must depend on
  `propext`, `Classical.choice`, `Quot.sound` at most.
-/
import LoRaMesher.Fsm.Network
import LoRaMesher.Fsm.Join

open LoRaMesher.Fsm

#print axioms priority_networkManager
#print axioms priority_auto
#print axioms defect_nm_role_loses_to_auto
#print axioms defect_nm_role_overlap
#print axioms fixed_nm_role_beats_auto
#print axioms yieldsTo_asymm
#print axioms yieldsTo_trans
#print axioms defect_election_tie_distinct_nodes
#print axioms defect_election_tie_general
#print axioms fixed_election_total
#print axioms yieldsToFixed_trans
#print axioms step_transition
#print axioms defect_spec_transitions_not_in_spec
#print axioms defect_spec_transitions_never_taken
#print axioms defect_spec_transition_witnesses
#print axioms no_direct_member_to_manager
#print axioms joinResponse_ignored_unless_joining
#print axioms joinResponse_other_destination
#print axioms joinResponse_duplicate_ignored
#print axioms nmClaim_ignored
#print axioms syncBeacon_foreign_ignored
#print axioms beacon_only_from_manager_or_member
#print axioms member_enters_fault_recovery
#print axioms fault_recovery_without_election_leaves
#print axioms fault_recovery_with_election_leaves
#print axioms discovery_ends
#print axioms progress
#print axioms defect_node_only_creates_network
#print axioms fixed_node_only_never_manager
#print axioms defect_configured_manager_yields_to_auto
#print axioms fixed_configured_manager_keeps_network
#print axioms defect_manager_accepts_request_for_other_manager
#print axioms defect_join_response_from_other_network
#print axioms defect_yielded_manager_answers_join
#print axioms fixed_manager_answers_own_requests_only
#print axioms fixed_join_completes_consistently
#print axioms closed_invariant
#print axioms defect_election_tie_two_managers
#print axioms defect_election_tie_member_becomes_second_manager
#print axioms defect_two_managers_is_stable
#print axioms defect_tied_managers_claim_storm
#print axioms fixed_election_tie_one_manager
#print axioms firmware_distinct_priorities_one_manager
#print axioms fixed_exactly_one_yields
#print axioms loser_surrenders
#print axioms Join.accepted_within_budget
#print axioms Join.defect_join_retry_rejected_slots
#print axioms Join.defect_join_retry_rejected_capacity
#print axioms Join.defect_join_retry_shrinks_allocation
#print axioms Join.defect_pending_join_counted_twice
#print axioms Join.fixed_join_retry_same_verdict
#print axioms Join.fixed_join_triggers
#print axioms Join.gain_rejoin_rounds
