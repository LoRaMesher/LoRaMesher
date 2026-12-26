/-
  LoRaMesher.Persist.Resume
  The deep sleep resume snapshot (`ResumeSnapshot`) and its binary codec.

  C++ mirrored: `src/types/storage/resume_snapshot.hpp`,
  `src/types/storage/resume_snapshot_codec.hpp/.cpp`.

  Modelling notes.
  * `float last_rssi`, `last_snr` are stored as their 32 bit patterns, which
    is what the codec writes (`FloatBits`, `resume_snapshot_codec.cpp:55-65`).
  * Signed fields (`int32_t` ppm, `int16_t` schedule offset) are stored as the
    unsigned bit pattern the codec writes with `static_cast`.
  * `LinkQualityStats::ewma_alpha` is not part of the blob. The restore path
    sets it again from the configuration
    (`distance_vector_routing_table.cpp:249`), so it is left out of the model.
  * The `std::set` duplicate checks of `IsValid` are written as "all elements
    pass the test" and "no two elements are equal". The C++ loops return false
    at the first failure of either test, which gives the same boolean.
-/
import LoRaMesher.Persist.Snapshot

namespace LoRaMesher.Persist

/-! ## Types -/

-- mirrors: src/types/storage/resume_snapshot_codec.cpp::FloatBits
-- mirrors: src/types/storage/resume_snapshot_codec.cpp::FloatFromBits
/-- `storage::ResumeTiming` (`resume_snapshot.hpp:28-53`). -/
structure Timing where
  tickAtSave : UInt32
  persistentUs : UInt64
  wakeDeadline : UInt32
  superframeStart : UInt32
  superframesCompleted : UInt32
  slotDurationMs : UInt32
  totalSlots : UInt16
deriving DecidableEq, Repr

/-- `power::SleepClockCalibration` (`sleep_clock_calibration.hpp:40-128`):
`ppm` holds the bits of the `int32_t`. -/
structure SleepClock where
  ppm : UInt32
  samples : UInt8
deriving DecidableEq, Repr

-- mirrors: src/types/storage/resume_snapshot_codec.cpp::ReadSleepClock
/-- The `int32_t` with these bits lies in `[-kMaxPpm, kMaxPpm]`, `kMaxPpm = 50000`
(`resume_snapshot_codec.cpp:256-259`). `0xFFFF3CB0` is `2^32 - 50000`. -/
def ppmOk (bits : UInt32) : Bool := decide (bits ≤ 50000) || decide (0xFFFF3CB0 ≤ bits)

/-- `storage::MemberState` (`resume_snapshot.hpp:61-92`). -/
structure MemberState where
  networkManager : UInt16
  slotsPerSuperframe : UInt8
  beaconNodeCount : UInt8
  controlSlotIndex : UInt8
  allocatedDataSlots : UInt8
  tableVersion : UInt8
  lastSyncTimeMs : UInt32
  lastSyncBeaconMs : UInt32
  lastRouteCleanupMs : UInt32
  lightSleepClock : SleepClock
  deepSleepClock : SleepClock
  scheduleOffsetMs : UInt16
deriving DecidableEq, Repr

/-- `SlotAllocation` (`slot_allocation.hpp`): number, type (the enum value),
target. -/
structure Slot where
  slotNumber : UInt16
  type : UInt8
  target : UInt16
deriving DecidableEq, Repr

/-- `storage::SlotSchedule` (`resume_snapshot.hpp:98-104`). -/
structure Schedule where
  slots : List Slot
  controlSlots : UInt8
  discoverySlots : UInt16
  rebuildPending : Bool
deriving DecidableEq, Repr

/-- The persisted part of `NetworkNodeRoute::LinkQualityStats`
(`network_node_route.hpp:34-71`) with the state of its `SlidingWindowPDR<16>`. -/
structure LinkStats where
  messagesExpected : UInt32
  messagesReceived : UInt32
  lastMessageTime : UInt32
  remoteLinkQuality : UInt8
  remoteAbsentStreak : UInt8
  localBroadcasts : UInt8
  consecutiveMissed : UInt8
  ewmaQuality : UInt8
  recoveryCounter : UInt8
  inactiveProbeCount : UInt8
  rssiBits : UInt32
  snrBits : UInt32
  window : UInt32
  position : UInt8
  totalExpected : UInt8
deriving DecidableEq, Repr

/-- `LinkStats{}`: everything zero except `ewma_quality = kProvisionalQuality = 64`. -/
def LinkStats.initial : LinkStats := ⟨0, 0, 0, 0, 0, 0, 0, 64, 0, 0, 0, 0, 0, 0, 0⟩

/-- `SlidingWindowPDR<16>::SetState` accepts the state
(`sliding_window_pdr.hpp:97-108`). -/
def windowOk (s : LinkStats) : Bool :=
  decide (s.position < 16) && decide (s.totalExpected ≤ 16) && (s.window &&& 0xFFFF0000) == 0

/-- `NetworkNodeRoute` (`network_node_route.hpp:400-415`) with its
`RoutingTableEntry` flattened. -/
structure Route where
  destination : UInt16
  nextHop : UInt16
  hopCount : UInt8
  linkQuality : UInt8
  allocatedDataSlots : UInt8
  capabilities : UInt8
  advControlSlot : UInt8
  receptionQuality : UInt8
  advNextHop : UInt16
  controlSlot : UInt8
  isManager : Bool
  isActive : Bool
  lastSeen : UInt32
  lastUpdated : UInt32
  stats : LinkStats
  srttMs : UInt32
  rttvarMs : UInt32
deriving DecidableEq, Repr

/-- `storage::SequenceStream`. -/
structure SeqStream where
  destination : UInt16
  next : UInt8
deriving DecidableEq, Repr

/-- `storage::DeliveryStream`. -/
structure DeliveryStream where
  source : UInt16
  group : Bool
  highest : UInt8
  bitmap : UInt32
  lastSendTs : UInt32
deriving DecidableEq, Repr

/-- `storage::SeenMessage`. -/
structure SeenMessage where
  source : UInt16
  sequence : UInt8
deriving DecidableEq, Repr

/-- `storage::PendingReliable` (`resume_snapshot.hpp:154-190`). -/
structure Pending where
  destination : UInt16
  sequence : UInt8
  payload : Bytes
  retriesLeft : UInt8
  maxRetries : UInt8
  consecutiveRequeues : UInt8
  maxConsecutiveRequeues : UInt8
  timeoutMs : UInt32
  currentTimeoutMs : UInt32
  maxTimeoutMs : UInt32
  requeueDelayMs : UInt32
  nextDeadlineMs : UInt32
  exponentialBackoff : Bool
  requeue : Bool
  requeueIsRetry : Bool
  windowDeadlineMs : UInt32
  responders : List UInt16
deriving DecidableEq, Repr

/-- `storage::ResumeSnapshot` (`resume_snapshot.hpp:198-216`). -/
structure ResumeSnapshot where
  network : NetworkSnapshot
  timing : Timing
  member : MemberState
  schedule : Schedule
  routes : List Route
  seqStreams : List SeqStream
  groupNext : Option UInt8
  deliveryStreams : List DeliveryStream
  seen : List SeenMessage
  pending : List Pending
deriving DecidableEq, Repr

/-! ## Content rules -/

/-- No two elements are equal (what the `std::set::insert(...).second` tests
establish over a whole loop). -/
def allDistinct {α : Type} [DecidableEq α] : List α → Bool
  | [] => true
  | a :: t => !t.contains a && allDistinct t

/-- `HasLinkHistory` (`resume_snapshot_codec.cpp:96-99`): the 33 encoded bytes
differ from those of `LinkStats{}`. The encoding is injective on the fields
kept here (`wStats_injective` below), so this is `stats ≠ LinkStats{}`. -/
def hasHistory (s : LinkStats) : Bool := decide (s ≠ LinkStats.initial)

/-- `HasPathRtt` (`resume_snapshot_codec.cpp:101-103`). -/
def hasRtt (srttMs rttvarMs : UInt32) : Bool := srttMs != 0 || rttvarMs != 0

/-- `IsKnownSlotType` (`resume_snapshot_codec.cpp:46-51`): TX = 1 to
SYNC_BEACON_RX = 9. -/
def isKnownSlotType (t : UInt8) : Bool := decide (1 ≤ t) && decide (t ≤ 9)

-- mirrors: src/types/storage/resume_snapshot_codec.cpp::IsValidPendingReliable
/-- `IsValidPendingReliable` (`resume_snapshot_codec.cpp:343-363`). -/
def isValidPending (p : Pending) (node : UInt16) : Bool :=
  if p.payload.length > 246 then false
  else if !isGroupAddress p.destination then
    isUnicastAddress p.destination && p.destination != node && p.windowDeadlineMs == 0 &&
      p.responders.isEmpty
  else if p.responders.length > 254 then false
  else p.responders.all isUnicastAddress && allDistinct p.responders

/-- Stream id of an open message in `IsValid`: group messages share stream 0. -/
def pendingId (p : Pending) : UInt16 × UInt8 :=
  (if isGroupAddress p.destination then 0 else p.destination, p.sequence)

-- mirrors: src/types/storage/resume_snapshot_codec.cpp::ResumeSnapshotCodec::IsValid
/-- `ResumeSnapshotCodec::IsValid` (`resume_snapshot_codec.cpp:391-472`). -/
def isValidResume (s : ResumeSnapshot) : Bool :=
  isValid s.network && !s.network.wasManager &&
  isUnicastAddress s.member.networkManager && s.member.networkManager != s.network.nodeAddress &&
  s.timing.totalSlots != 0 && s.timing.slotDurationMs != 0 &&
  decide (s.timing.totalSlots.toNat * s.timing.slotDurationMs.toNat =
    s.network.superframeMs.toNat) &&
  decide (s.schedule.slots.length ≤ 256) && s.schedule.slots.all (fun x => isKnownSlotType x.type) &&
  decide (s.routes.length ≤ 255) && s.routes.all (fun r => isUnicastAddress r.destination) &&
  allDistinct (s.routes.map (·.destination)) &&
  decide (s.seqStreams.length ≤ 254) &&
  s.seqStreams.all (fun x => isUnicastAddress x.destination) &&
  allDistinct (s.seqStreams.map (·.destination)) &&
  decide (s.deliveryStreams.length ≤ 32) &&
  s.deliveryStreams.all (fun x => isUnicastAddress x.source && (x.bitmap &&& 1) != 0) &&
  allDistinct (s.deliveryStreams.map (fun x => (x.source, x.group))) &&
  decide (s.seen.length ≤ 32) && s.seen.all (fun m => isUnicastAddress m.source) &&
  decide (s.pending.length ≤ 8) &&
  s.pending.all (fun p => isValidPending p s.network.nodeAddress) &&
  allDistinct (s.pending.map pendingId)

/-! ## Writers -/

/-- A flag bit. -/
def bit (b : Bool) (mask : UInt8) : UInt8 := if b then mask else 0

def wTiming (t : Timing) : Bytes :=
  wU32 t.tickAtSave ++ wU64 t.persistentUs ++ wU32 t.wakeDeadline ++ wU32 t.superframeStart ++
  wU32 t.superframesCompleted ++ wU32 t.slotDurationMs ++ wU16 t.totalSlots

-- mirrors: src/types/storage/resume_snapshot_codec.cpp::WriteSleepClock
/-- `WriteSleepClock` (`resume_snapshot_codec.cpp:247-251`). -/
def wClock (c : SleepClock) : Bytes := wU32 c.ppm ++ wU8 c.samples

def wMember (m : MemberState) : Bytes :=
  wU16 m.networkManager ++ wU8 m.slotsPerSuperframe ++ wU8 m.beaconNodeCount ++
  wU8 m.controlSlotIndex ++ wU8 m.allocatedDataSlots ++ wU8 m.tableVersion ++
  wU32 m.lastSyncTimeMs ++ wU32 m.lastSyncBeaconMs ++ wU32 m.lastRouteCleanupMs ++
  wClock m.lightSleepClock ++ wClock m.deepSleepClock ++ wU16 m.scheduleOffsetMs

def wGroup (g : Option UInt8) : Bytes :=
  wU8 (if g.isSome then 1 else 0) ++ wU8 (g.getD 0)

def wSlot (s : Slot) : Bytes := wU16 s.slotNumber ++ wU8 s.type ++ wU16 s.target

-- mirrors: src/types/storage/resume_snapshot_codec.cpp::WriteLinkStats
/-- `WriteLinkStats` (`resume_snapshot_codec.cpp:67-84`), 33 bytes. -/
def wStats (s : LinkStats) : Bytes :=
  wU32 s.messagesExpected ++ wU32 s.messagesReceived ++ wU32 s.lastMessageTime ++
  wU8 s.remoteLinkQuality ++ wU8 s.remoteAbsentStreak ++ wU8 s.localBroadcasts ++
  wU8 s.consecutiveMissed ++ wU8 s.ewmaQuality ++ wU8 s.recoveryCounter ++
  wU8 s.inactiveProbeCount ++ wU32 s.rssiBits ++ wU32 s.snrBits ++ wU32 s.window ++
  wU8 s.position ++ wU8 s.totalExpected

-- mirrors: src/types/storage/resume_snapshot_codec.cpp::WriteRoute
/-- Flags byte of a route (`resume_snapshot_codec.cpp:179-183`). -/
def routeFlags (r : Route) : UInt8 :=
  bit r.isManager 1 ||| bit r.isActive 2 ||| bit (hasHistory r.stats) 4 ||| bit (hasRtt r.srttMs r.rttvarMs) 8

-- mirrors: src/types/storage/resume_snapshot_codec.cpp::WriteRoute
/-- `WriteRoute` (`resume_snapshot_codec.cpp:175-205`). -/
def wRoute (r : Route) : Bytes :=
  wU16 r.destination ++ wU16 r.nextHop ++ wU8 r.hopCount ++ wU8 r.linkQuality ++
  wU8 r.allocatedDataSlots ++ wU8 r.capabilities ++ wU8 r.advControlSlot ++
  wU8 r.receptionQuality ++ wU16 r.advNextHop ++ wU8 r.controlSlot ++ wU8 (routeFlags r) ++
  wU32 r.lastSeen ++ wU32 r.lastUpdated ++
  (if hasHistory r.stats then wStats r.stats else []) ++
  (if hasRtt r.srttMs r.rttvarMs then wU32 r.srttMs ++ wU32 r.rttvarMs else [])

def wSeq (s : SeqStream) : Bytes := wU16 s.destination ++ wU8 s.next

def wDelivery (d : DeliveryStream) : Bytes :=
  wU16 d.source ++ wU8 (if d.group then 1 else 0) ++ wU8 d.highest ++ wU32 d.bitmap ++
  wU32 d.lastSendTs

def wSeen (m : SeenMessage) : Bytes := wU16 m.source ++ wU8 m.sequence

def pendingFlags (p : Pending) : UInt8 :=
  bit p.exponentialBackoff 1 ||| bit p.requeue 2 ||| bit p.requeueIsRetry 4

-- mirrors: src/types/storage/resume_snapshot_codec.cpp::WritePendingReliable
/-- `WritePendingReliable` (`resume_snapshot_codec.cpp:273-303`). -/
def wPending (p : Pending) : Bytes :=
  wU16 p.destination ++ wU8 p.sequence ++ wU8 (pendingFlags p) ++ wU8 p.retriesLeft ++
  wU8 p.maxRetries ++ wU8 p.consecutiveRequeues ++ wU8 p.maxConsecutiveRequeues ++
  wU32 p.timeoutMs ++ wU32 p.currentTimeoutMs ++ wU32 p.maxTimeoutMs ++
  wU32 p.requeueDelayMs ++ wU32 p.nextDeadlineMs ++ wU8 (UInt8.ofNat p.payload.length) ++
  p.payload ++
  (if isGroupAddress p.destination then
    wU32 p.windowDeadlineMs ++ wU8 (UInt8.ofNat p.responders.length) ++ wList wU16 p.responders
   else [])

/-- `ResumeSnapshotCodec::kMagic`, "LMR1". -/
def kResumeMagic : UInt32 := 0x31524D4C
/-- `ResumeSnapshotCodec::kFormatVersion`. -/
def kResumeVersion : UInt8 := 4

-- mirrors: src/types/storage/resume_snapshot_codec.cpp::ResumeSnapshotCodec::Encode
/-- Everything after the embedded warm restart blob and before the CRC
(`resume_snapshot_codec.cpp:491-555`). -/
def wBody (s : ResumeSnapshot) : Bytes :=
  wTiming s.timing ++ wMember s.member ++ wGroup s.groupNext ++
  wU16 (UInt16.ofNat s.schedule.slots.length) ++ wList wSlot s.schedule.slots ++
  wU8 s.schedule.controlSlots ++ wU16 s.schedule.discoverySlots ++
  wU8 (bit s.schedule.rebuildPending 1) ++
  wU8 (UInt8.ofNat s.routes.length) ++ wList wRoute s.routes ++
  wU8 (UInt8.ofNat s.seqStreams.length) ++ wList wSeq s.seqStreams ++
  wU8 (UInt8.ofNat s.deliveryStreams.length) ++ wList wDelivery s.deliveryStreams ++
  wU8 (UInt8.ofNat s.seen.length) ++ wList wSeen s.seen ++
  wU8 (UInt8.ofNat s.pending.length) ++ wList wPending s.pending

/-- The bytes the CRC covers, given the embedded blob `nb`. -/
def resumePayload (s : ResumeSnapshot) (nb : Bytes) : Bytes :=
  wU32 kResumeMagic ++ wU8 kResumeVersion ++ wU8 (UInt8.ofNat nb.length) ++ nb ++ wBody s

-- mirrors: src/types/storage/resume_snapshot_codec.cpp::ResumeSnapshotCodec::Encode
/-- `ResumeSnapshotCodec::Encode` (`resume_snapshot_codec.cpp:474-561`). -/
def encodeResume (s : ResumeSnapshot) : Option Bytes :=
  if !isValidResume s then none else
  match encode s.network with
  | none => none
  | some nb =>
    if nb.length > 255 then none
    else some (resumePayload s nb ++ wU32 (crc32 (resumePayload s nb)))

/-! ## Readers -/

def pTiming : P Timing := do
  let a ← u32
  let b ← u64
  let c ← u32
  let d ← u32
  let e ← u32
  let f ← u32
  let g ← u16
  pure ⟨a, b, c, d, e, f, g⟩

def pClock : P SleepClock := do
  let a ← u32
  let b ← u8
  pure ⟨a, b⟩

/-- Member reads (`resume_snapshot_codec.cpp:599-616`). A clock error out of
range rejects the blob (`ReadSleepClock`, lines 253-261). -/
def pMember : P MemberState := do
  let a ← u16
  let b ← u8
  let c ← u8
  let d ← u8
  let e ← u8
  let f ← u8
  let g ← u32
  let h ← u32
  let i ← u32
  let j ← pClock
  let k ← pClock
  let l ← u16
  P.guard (ppmOk j.ppm && ppmOk k.ppm)
  pure ⟨a, b, c, d, e, f, g, h, i, j, k, l⟩

/-- Group stream reads (`resume_snapshot_codec.cpp:618-625`). -/
def pGroup : P (Option UInt8) := do
  let started ← u8
  let next ← u8
  P.guard (!(decide (started > 1) || (started == 0 && next != 0)))
  pure (if started != 0 then some next else none)

def pSlot : P Slot := do
  let a ← u16
  let b ← u8
  let c ← u16
  pure ⟨a, b, c⟩

-- mirrors: src/types/storage/resume_snapshot_codec.cpp::ReadLinkStats
/-- `ReadLinkStats` (`resume_snapshot_codec.cpp:140-162`): `SetState` must
accept the window. -/
def pStats : P LinkStats := do
  let a ← u32
  let b ← u32
  let c ← u32
  let d ← u8
  let e ← u8
  let f ← u8
  let g ← u8
  let h ← u8
  let i ← u8
  let j ← u8
  let k ← u32
  let l ← u32
  let m ← u32
  let n ← u8
  let o ← u8
  let s : LinkStats := ⟨a, b, c, d, e, f, g, h, i, j, k, l, m, n, o⟩
  P.guard (windowOk s)
  pure s

-- mirrors: src/types/storage/resume_snapshot_codec.cpp::ReadRoute
/-- `ReadRoute` (`resume_snapshot_codec.cpp:207-245`). -/
def pRoute : P Route := do
  let dest ← u16
  let nh ← u16
  let hops ← u8
  let lq ← u8
  let slots ← u8
  let caps ← u8
  let acs ← u8
  let rq ← u8
  let anh ← u16
  let cs ← u8
  let flags ← u8
  let seen ← u32
  let upd ← u32
  P.guard ((flags &&& 0xF0) == 0)
  let stats ← if (flags &&& 4) != 0 then (do
      let s ← pStats
      P.guard (hasHistory s)
      pure s) else pure LinkStats.initial
  let rtt ← if (flags &&& 8) != 0 then (do
      let a ← u32
      let b ← u32
      P.guard (hasRtt a b)
      pure (a, b)) else pure (0, 0)
  pure ⟨dest, nh, hops, lq, slots, caps, acs, rq, anh, cs, (flags &&& 1) != 0,
    (flags &&& 2) != 0, seen, upd, stats, rtt.1, rtt.2⟩

def pSeq : P SeqStream := do
  let a ← u16
  let b ← u8
  pure ⟨a, b⟩

/-- Delivery stream reads (`resume_snapshot_codec.cpp:669-681`). -/
def pDelivery : P DeliveryStream := do
  let a ← u16
  let g ← u8
  let h ← u8
  let b ← u32
  let t ← u32
  P.guard (!decide (g > 1))
  pure ⟨a, g != 0, h, b, t⟩

def pSeen : P SeenMessage := do
  let a ← u16
  let b ← u8
  pure ⟨a, b⟩

-- mirrors: src/types/storage/resume_snapshot_codec.cpp::ReadPendingReliable
/-- `ReadPendingReliable` (`resume_snapshot_codec.cpp:305-340`). -/
def pPending : P Pending := do
  let dest ← u16
  let seq ← u8
  let flags ← u8
  let rl ← u8
  let mr ← u8
  let cr ← u8
  let mcr ← u8
  let t ← u32
  let ct ← u32
  let mt ← u32
  let rd ← u32
  let nd ← u32
  let plen ← u8
  let payload ← bytesN plen.toNat
  P.guard ((flags &&& 0xF8) == 0)
  let win ← if isGroupAddress dest then (do
      let wd ← u32
      let n ← u8
      let rs ← rList u16 n.toNat
      pure (wd, rs)) else pure (0, [])
  pure ⟨dest, seq, payload, rl, mr, cr, mcr, t, ct, mt, rd, nd, (flags &&& 1) != 0,
    (flags &&& 2) != 0, (flags &&& 4) != 0, win.1, win.2⟩

-- mirrors: src/types/storage/resume_snapshot_codec.cpp::ResumeSnapshotCodec::Decode
/-- The reads of `ResumeSnapshotCodec::Decode` after the CRC check
(`resume_snapshot_codec.cpp:576-703`). -/
def pResume : P ResumeSnapshot := do
  let magic ← u32
  let version ← u8
  P.guard (magic == kResumeMagic && version == kResumeVersion)
  let nsize ← u8
  let nb ← bytesN nsize.toNat
  match decode nb with
  | none => P.fail
  | some network =>
    let timing ← pTiming
    let member ← pMember
    let group ← pGroup
    let slotCount ← u16
    P.guard (decide (slotCount.toNat ≤ 256))
    let slots ← rList pSlot slotCount.toNat
    let cslots ← u8
    let dslots ← u16
    let sflags ← u8
    P.guard ((sflags &&& 0xFE) == 0)
    let rc ← u8
    let routes ← rList pRoute rc.toNat
    let sc ← u8
    let seqs ← rList pSeq sc.toNat
    let dc ← u8
    let dels ← rList pDelivery dc.toNat
    let mc ← u8
    let seen ← rList pSeen mc.toNat
    let pc ← u8
    P.guard (decide (pc.toNat ≤ 8))
    let pend ← rList pPending pc.toNat
    pure ⟨network, timing, member, ⟨slots, cslots, dslots, (sflags &&& 1) != 0⟩, routes, seqs,
      group, dels, seen, pend⟩

-- mirrors: src/types/storage/resume_snapshot_codec.cpp::ResumeSnapshotCodec::Decode
/-- `ResumeSnapshotCodec::Decode` (`resume_snapshot_codec.cpp:563-710`): CRC
over everything but the last four bytes, then the reads, then "no byte left"
(`AtEnd`) and the content rules. -/
def decodeResume (data : Bytes) : Option ResumeSnapshot :=
  if data.length < 10 then none else
  match u32 (data.drop (data.length - 4)) with
  | none => none
  | some (crc, _) =>
    if crc != crc32 (data.take (data.length - 4)) then none else
    match pResume (data.take (data.length - 4)) with
    | none => none
    | some (s, rest) =>
      if !rest.isEmpty then none
      else if isValidResume s then some s else none

/-- `ResumeSnapshotCodec::HasMagic` (`resume_snapshot_codec.cpp:383-389`). -/
def hasResumeMagic (data : Bytes) : Bool :=
  match u32 data with
  | some (m, _) => m == kResumeMagic
  | none => false

end LoRaMesher.Persist
