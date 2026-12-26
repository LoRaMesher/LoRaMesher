/-
  LoRaMesher.Persist.ResumeProofs
  Properties of the resume snapshot codec: round trip, size, content rules of
  decoded blobs.
-/
import LoRaMesher.Persist.Resume

namespace LoRaMesher.Persist

/-! ## Read after write, record by record -/

theorem pTiming_wTiming (t : Timing) (rest : Bytes) :
    pTiming (wTiming t ++ rest) = some (t, rest) := by
  simp [pTiming, wTiming, List.append_assoc]

theorem pClock_wClock (c : SleepClock) (rest : Bytes) :
    pClock (wClock c ++ rest) = some (c, rest) := by
  simp [pClock, wClock, List.append_assoc]

theorem pMember_wMember (m : MemberState) (rest : Bytes)
    (h1 : ppmOk m.lightSleepClock.ppm = true) (h2 : ppmOk m.deepSleepClock.ppm = true) :
    pMember (wMember m ++ rest) = some (m, rest) := by
  simp [pMember, wMember, List.append_assoc, pClock_wClock, h1, h2]

theorem pGroup_wGroup (g : Option UInt8) (rest : Bytes) :
    pGroup (wGroup g ++ rest) = some (g, rest) := by
  cases g <;> simp [pGroup, wGroup, List.append_assoc] <;> decide

theorem pSlot_wSlot (s : Slot) (rest : Bytes) : pSlot (wSlot s ++ rest) = some (s, rest) := by
  simp [pSlot, wSlot, List.append_assoc]

theorem pSeq_wSeq (s : SeqStream) (rest : Bytes) : pSeq (wSeq s ++ rest) = some (s, rest) := by
  simp [pSeq, wSeq, List.append_assoc]

theorem pSeen_wSeen (s : SeenMessage) (rest : Bytes) :
    pSeen (wSeen s ++ rest) = some (s, rest) := by
  simp [pSeen, wSeen, List.append_assoc]

theorem pDelivery_wDelivery (d : DeliveryStream) (rest : Bytes) :
    pDelivery (wDelivery d ++ rest) = some (d, rest) := by
  obtain ⟨a, g, h, b, t⟩ := d
  cases g <;> simp [pDelivery, wDelivery, List.append_assoc] <;> decide

theorem pStats_wStats (s : LinkStats) (rest : Bytes) (h : windowOk s = true) :
    pStats (wStats s ++ rest) = some (s, rest) := by
  simp [pStats, wStats, List.append_assoc, h]

theorem flags4 (a b c d : Bool) :
    (((bit a 1 ||| bit b 2 ||| bit c 4 ||| bit d 8) &&& 0xF0) == 0) = true ∧
    (((bit a 1 ||| bit b 2 ||| bit c 4 ||| bit d 8) &&& 1) != 0) = a ∧
    (((bit a 1 ||| bit b 2 ||| bit c 4 ||| bit d 8) &&& 2) != 0) = b ∧
    (((bit a 1 ||| bit b 2 ||| bit c 4 ||| bit d 8) &&& 4) != 0) = c ∧
    (((bit a 1 ||| bit b 2 ||| bit c 4 ||| bit d 8) &&& 8) != 0) = d := by
  cases a <;> cases b <;> cases c <;> cases d <;> decide

theorem flags3 (a b c : Bool) :
    (((bit a 1 ||| bit b 2 ||| bit c 4) &&& 0xF8) == 0) = true ∧
    (((bit a 1 ||| bit b 2 ||| bit c 4) &&& 1) != 0) = a ∧
    (((bit a 1 ||| bit b 2 ||| bit c 4) &&& 2) != 0) = b ∧
    (((bit a 1 ||| bit b 2 ||| bit c 4) &&& 4) != 0) = c := by
  cases a <;> cases b <;> cases c <;> decide

theorem flags1 (a : Bool) :
    (((bit a 1) &&& 0xFE) == 0) = true ∧ (((bit a 1) &&& 1) != 0) = a := by
  cases a <;> decide

theorem pRoute_wRoute (r : Route) (rest : Bytes) (hw : windowOk r.stats = true) :
    pRoute (wRoute r ++ rest) = some (r, rest) := by
  obtain ⟨dest, nh, hops, lq, slots, caps, acs, rq, anh, cs, mgr, act, seen, upd, stats, srtt,
    rttvar⟩ := r
  have F := flags4 mgr act (hasHistory stats) (hasRtt srtt rttvar)
  simp only at hw
  cases hH : hasHistory stats <;> cases hR : hasRtt srtt rttvar <;> rw [hH, hR] at F <;>
    obtain ⟨f0, f1, f2, f3, f4⟩ := F <;>
    simp only [pRoute, wRoute, routeFlags, hH, hR, List.append_assoc, P.bind_apply, u16_wU16,
      u8_wU8, u32_wU32, f0, f1, f2, f3, f4, P.guard_true, P.pure_apply, pStats_wStats _ _ hw,
      List.nil_append, Bool.false_eq_true, ↓reduceIte]
  · have hs : stats = LinkStats.initial := by simpa [hasHistory] using hH
    have hr : srtt = 0 ∧ rttvar = 0 := by simpa [hasRtt] using hR
    simp [hs, hr.1, hr.2]
  · have hs : stats = LinkStats.initial := by simpa [hasHistory] using hH
    simp [hs]
  · have hr : srtt = 0 ∧ rttvar = 0 := by simpa [hasRtt] using hR
    simp [hr.1, hr.2]

theorem pU16_wU16_list (l : List UInt16) (rest : Bytes) :
    rList u16 l.length (wList wU16 l ++ rest) = some (l, rest) :=
  rList_wList wU16 u16 l (fun a _ rest => u16_wU16 a rest) rest

theorem pPending_wPending (p : Pending) (node : UInt16) (rest : Bytes)
    (hv : isValidPending p node = true) : pPending (wPending p ++ rest) = some (p, rest) := by
  obtain ⟨f0, f1, f2, f3⟩ := flags3 p.exponentialBackoff p.requeue p.requeueIsRetry
  obtain ⟨dest, seq, payload, rl, mr, cr, mcr, t, ct, mt, rd, nd, eb, rq, rr, wd, rs⟩ := p
  simp only [isValidPending] at hv
  split at hv
  · cases hv
  · rename_i hlen
    have hpl : (UInt8.ofNat payload.length).toNat = payload.length := by
      simp only [UInt8.toNat_ofNat']; omega
    simp only [pPending, wPending, pendingFlags, List.append_assoc, P.bind_apply, u16_wU16,
      u8_wU8, u32_wU32, hpl, bytesN_append, f0, f1, f2, f3, P.guard_true] at *
    split at hv
    · rename_i hg
      simp only [Bool.not_eq_true'] at hg
      simp only [Bool.and_eq_true, bne_iff_ne, beq_iff_eq, List.isEmpty_iff] at hv
      obtain ⟨⟨⟨_, _⟩, hwd⟩, hrs⟩ := hv
      simp [hg, hwd, hrs]
    · rename_i hg
      simp only [Bool.not_eq_true', Bool.not_eq_false] at hg
      split at hv
      · cases hv
      · rename_i hrl
        have hrl' : (UInt8.ofNat rs.length).toNat = rs.length := by
          simp only [UInt8.toNat_ofNat']; omega
        simp [hg, List.append_assoc, hrl', pU16_wU16_list]

/-! ## Round trip of the whole snapshot -/

/-- Invariants of the C++ objects inside a snapshot that the encoder does not
check and the decoder does. `SleepClockCalibration` clamps its error to
`±kMaxPpm` in its constructor and in `AddSample`
(`sleep_clock_calibration.hpp:57-58, 103-104`). A `SlidingWindowPDR<16>` only
holds states its own `SetState` accepts. -/
structure WellFormed (s : ResumeSnapshot) : Prop where
  light : ppmOk s.member.lightSleepClock.ppm = true
  deep : ppmOk s.member.deepSleepClock.ppm = true
  windows : ∀ r ∈ s.routes, windowOk r.stats = true

theorem pResume_payload (s : ResumeSnapshot) (nb rest : Bytes)
    (hv : isValidResume s = true) (hw : WellFormed s)
    (hnb : encode s.network = some nb) (hl : nb.length ≤ 255) :
    pResume (resumePayload s nb ++ rest) = some (s, rest) := by
  have hdec := decode_encode s.network nb hnb
  obtain ⟨hlight, hdeep, hwin⟩ := hw
  obtain ⟨network, timing, member, ⟨slots, cslots, dslots, rp⟩, routes, seqs, group, dels, seen,
    pend⟩ := s
  simp only [isValidResume, Bool.and_eq_true, decide_eq_true_eq, List.all_eq_true] at hv
  obtain ⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨⟨_, _⟩, _⟩, _⟩, _⟩, _⟩, _⟩, hsl⟩, _⟩, hrl⟩, _⟩, _⟩, hql⟩, _⟩, _⟩, hdl⟩, _⟩,
    _⟩, hml⟩, _⟩, hpl⟩, hpv⟩, _⟩ := hv
  simp only at hlight hdeep hwin hdec hnb
  have c0 : (UInt8.ofNat nb.length).toNat = nb.length := by
    simp only [UInt8.toNat_ofNat']; omega
  have c1 : (UInt16.ofNat slots.length).toNat = slots.length := by
    simp only [UInt16.toNat_ofNat']; omega
  have c2 : (UInt8.ofNat routes.length).toNat = routes.length := by
    simp only [UInt8.toNat_ofNat']; omega
  have c3 : (UInt8.ofNat seqs.length).toNat = seqs.length := by
    simp only [UInt8.toNat_ofNat']; omega
  have c4 : (UInt8.ofNat dels.length).toNat = dels.length := by
    simp only [UInt8.toNat_ofNat']; omega
  have c5 : (UInt8.ofNat seen.length).toNat = seen.length := by
    simp only [UInt8.toNat_ofNat']; omega
  have c6 : (UInt8.ofNat pend.length).toNat = pend.length := by
    simp only [UInt8.toNat_ofNat']; omega
  have l1 := rList_wList wSlot pSlot slots (fun a _ rest => pSlot_wSlot a rest)
  have l2 := rList_wList wRoute pRoute routes (fun a ha rest => pRoute_wRoute a rest (hwin a ha))
  have l3 := rList_wList wSeq pSeq seqs (fun a _ rest => pSeq_wSeq a rest)
  have l4 := rList_wList wDelivery pDelivery dels (fun a _ rest => pDelivery_wDelivery a rest)
  have l5 := rList_wList wSeen pSeen seen (fun a _ rest => pSeen_wSeen a rest)
  have l6 := rList_wList wPending pPending pend
    (fun a ha rest => pPending_wPending a network.nodeAddress rest (hpv a ha))
  obtain ⟨g0, g1⟩ := flags1 rp
  simp only [pResume, resumePayload, wBody, List.append_assoc, P.bind_apply, u32_wU32, u8_wU8,
    u16_wU16, c0, c1, c2, c3, c4, c5, c6, bytesN_append, hdec, pTiming_wTiming,
    pMember_wMember _ _ hlight hdeep, pGroup_wGroup, l1, l2, l3, l4, l5, l6, g0, g1,
    P.guard_true, P.pure_apply, beq_self_eq_true, Bool.and_self, hsl, hpl, decide_true]

/-- Round trip of the resume snapshot: what the encoder accepts, the decoder
gives back unchanged. -/
theorem decodeResume_encodeResume (s : ResumeSnapshot) (b : Bytes) (hw : WellFormed s)
    (h : encodeResume s = some b) : decodeResume b = some s := by
  unfold encodeResume at h
  split at h
  · cases h
  · rename_i hv
    have hv : isValidResume s = true := by simpa using hv
    split at h
    · cases h
    · rename_i nb hnb
      split at h
      · cases h
      · rename_i hl
        injection h with h; subst h
        have hp := pResume_payload s nb [] hv hw hnb (by omega)
        rw [List.append_nil] at hp
        have hlen : (resumePayload s nb ++ wU32 (crc32 (resumePayload s nb))).length - 4 =
            (resumePayload s nb).length := by simp
        have hmin : ¬ ((resumePayload s nb ++ wU32 (crc32 (resumePayload s nb))).length < 10) := by
          simp [resumePayload]; omega
        have hu : u32 (wU32 (crc32 (resumePayload s nb))) = some (crc32 (resumePayload s nb), []) := by
          have := u32_wU32 (crc32 (resumePayload s nb)) []; simpa using this
        unfold decodeResume
        simp only [hmin, hlen, List.drop_left, List.take_left, hu, hp, hv, bne_self_eq_false,
          Bool.false_eq_true, ↓reduceIte, List.isEmpty_nil, Bool.not_true]

/-- Arbitrary bytes: whatever the decoder accepts satisfies the content
rules, so the restore path may rely on them. -/
theorem decodeResume_isValid (b : Bytes) (s : ResumeSnapshot) (h : decodeResume b = some s) :
    isValidResume s = true := by
  unfold decodeResume at h
  split at h
  · cases h
  · split at h
    · cases h
    · split at h
      · cases h
      · split at h
        · cases h
        · split at h
          · cases h
          · split at h
            · injection h with h; subst h; assumption
            · cases h

end LoRaMesher.Persist
