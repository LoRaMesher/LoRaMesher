/-
  LoRaMesher.Security.Audit
  Axiom audit of the frame protection study, run at every build: every
  declaration of the listed modules depends only on `propext`,
  `Classical.choice` and `Quot.sound`. A `sorry` or a `native_decide`
  anywhere in them makes the build fail. Same method as
  `LoRaMesher/Sleep/Audit.lean`.
-/
import Lean
import LoRaMesher.Security.Aad
import LoRaMesher.Security.Counter
import LoRaMesher.Security.SlotClock
import LoRaMesher.Security.NetTime
import LoRaMesher.Security.Nonce
import LoRaMesher.Security.Join
import LoRaMesher.Security.Mixed
import LoRaMesher.Security.Cost
import LoRaMesher.Security.FailCount
import LoRaMesher.Security.Seal
import LoRaMesher.Security.Keystream
import LoRaMesher.Security.Rules
import LoRaMesher.Security.Compose

open Lean Elab Command

namespace LoRaMesher.Security

elab "#assert_security_axioms " mods:ident* : command => do
  let env ← getEnv
  let allowed := [``propext, ``Classical.choice, ``Quot.sound]
  let modNames := mods.map (·.getId)
  let names := env.constants.map₁.fold (fun acc n _ => acc.push n) (#[] : Array Name)
  let mut count : Nat := 0
  for n in names do
    let some idx := env.getModuleIdxFor? n | continue
    let some modName := env.header.moduleNames[idx.toNat]? | continue
    unless modNames.contains modName do continue
    let axs ← liftCoreM <| collectAxioms n
    for a in axs do
      unless allowed.contains a do
        throwError "{n} depends on axiom {a}"
    count := count + 1
  if count < 100 then throwError "only {toString count} declarations checked"
  logInfo m!"security study: {count} declarations checked, no axiom beyond the three allowed"

#assert_security_axioms LoRaMesher.Security.Aad LoRaMesher.Security.Counter
  LoRaMesher.Security.SlotClock LoRaMesher.Security.NetTime LoRaMesher.Security.Nonce
  LoRaMesher.Security.Join LoRaMesher.Security.Mixed LoRaMesher.Security.Cost
  LoRaMesher.Security.FailCount LoRaMesher.Security.Seal LoRaMesher.Security.Keystream
  LoRaMesher.Security.Rules LoRaMesher.Security.Compose

#print axioms safe_domain_separation
#print axioms safe_siv_same_iv_same_frame
#print axioms Counter.safe_counter_unique
#print axioms Counter.safe_counter_no_double_accept
#print axioms SlotClock.safe_slot_unique
#print axioms SlotClock.safe_slot_unique_any_clock
#print axioms SlotClock.safe_slot_stream_accepted
#print axioms NetTime.safe_manager_time_unique
#print axioms NetTime.safe_leaf_resync
#print axioms Join.safe_join_answer_fresh
#print axioms SlotClock.safe_slot_unique_checked
#print axioms SlotClock.safe_two_marks_seal_unique
#print axioms SlotClock.safe_two_marks_no_double_accept
#print axioms NetTime.safe_term_space_never_wraps
#print axioms NetTime.safe_one_beacon_changes_nothing
#print axioms NetTime.safe_jump_bounded
#print axioms FailCount.safe_failcount_loss_bounded
#print axioms Join.safe_challenge_never_repeats
#print axioms Cost.cost_beacon_airtime
-- Encryption stage (Seal.lean, Keystream.lean)
#print axioms Seal.safe_open_seal
#print axioms Seal.safe_open_only_sealed
#print axioms Seal.safe_tag_input_injective
#print axioms Seal.safe_changed_frame_refused
#print axioms Seal.safe_same_tag_other_bytes_refused
#print axioms Seal.safe_keystream_separation
#print axioms Seal.safe_keystream_shared_only_same_frame
#print axioms Seal.risk_equal_tags_share_keystream
#print axioms Seal.risk_keystream_from_context_two_senders
#print axioms Seal.risk_keystream_from_context_repeated_time
#print axioms Seal.risk_seed_without_size
#print axioms Seal.risk_seed_without_type
#print axioms Seal.safe_counter_blocks_distinct
#print axioms Seal.safe_counter_blocks_disjoint_across_frames
#print axioms Seal.safe_counter_never_wraps
#print axioms Seal.safe_beacon_open_only_sealed
#print axioms Seal.safe_beacon_wrong_field_refused
#print axioms Seal.safe_final_answer_bound_to_challenge
-- Rules of reviews 3 to 5 (Rules.lean)
#print axioms Rules.safe_beacon_tag_is_8_bytes
#print axioms Rules.safe_timing_proof_never_late
#print axioms Rules.safe_lateness_bound_guard_plus_two_drift
#print axioms Rules.safe_chain_of_proofs_bounded
#print axioms Rules.safe_sponsor_entry_survives
#print axioms Rules.safe_four_dead_networks_cannot_hold_five_rounds
#print axioms Rules.safe_manager_time_never_wraps
#print axioms Rules.safe_member_clock_stays_in_term
#print axioms Rules.safe_forward_one_mark_per_owner
#print axioms Rules.risk_two_marks_three_owners_forward_twice
-- Composition (Compose.lean)
#print axioms Compose.safe_network_unique
#print axioms Compose.safe_network_no_stamp_ahead
#print axioms Compose.safe_final_answer_accepted_once
#print axioms Compose.risk_two_lineages_same_numbers

end LoRaMesher.Security
