/-
  LoRaMesher.Config.Cost
  What a configuration gives: throughput, capacity at a sink, end-to-end
  delay, radio time per role, duty cycle, join time and failure detection
  time. Everything is a function of a `Config` and of the network
  (`n` nodes with the manager, `depth` hops to the farthest node, `nb`
  neighbours a node hears).

  Model limits, repeated in the report: no loss, no retransmission, empty
  queues, one packet per TX data slot
  (`TrySendGuardedMessage`, lora_mesh_protocol.cpp:1425), a relay sends a
  received packet in the first data slot it owns after the reception
  (the assumption of `LoRaMesher.SlotOpt.Delay`), control indices follow the
  hop order (a parent has a lower index than its children).
-/
import LoRaMesher.Config.Plan
import LoRaMesher.SlotOpt.Delay

namespace LoRaMesher.Config

/-! ## Throughput -/

/-- Data slots the node with control index `i` owns: slot `k` of the data
    band belongs to index `k / default_data_slots`
    (slot_scheduler.cpp:231-234), and the band is cut at `max_data_slots`. -/
def ownSlots (c : SlotConfig) (control i : Nat) : Nat :=
  min c.dataSlots (dataBand c control - i * c.dataSlots)

/-- Application bytes one node can originate per superframe when every one
    of its data slots carries its own largest packet. -/
def Config.bytesPerSf (k : Config) (reliable : Bool := false) : Nat :=
  k.slots.dataSlots * payloadMax k.pkt reliable

/-- Bytes per day one node can originate. -/
def Config.bytesPerDay (k : Config) (n depth : Nat) (reliable : Bool := false) : Nat :=
  k.bytesPerSf reliable * 86400000 / k.sfMs n depth

/-- The same in thousandths of a byte per second. -/
def Config.milliBytesPerSec (k : Config) (n depth : Nat) : Nat :=
  k.bytesPerSf * 1000000 / k.sfMs n depth

/-- CAPACITY AT A SINK. Every packet for the manager is transmitted last by
    one of its `relays` direct neighbours, and each of them has
    `default_data_slots` packets per superframe. Bytes per day that can
    reach the sink, all sources together. -/
def Config.sinkBytesPerDay (k : Config) (n depth relays : Nat) : Nat :=
  relays * k.bytesPerSf * 86400000 / k.sfMs n depth

/-- Fair share of that capacity for each of the `n - 1` sources. A source
    cannot use more than its own slots either. -/
def Config.fairBytesPerDay (k : Config) (n depth relays : Nat) : Nat :=
  min (k.bytesPerDay n depth) (k.sinkBytesPerDay n depth relays / (n - 1))

/-- The bound behind `sinkBytesPerDay`: whatever the relays do, they deliver
    at most `relays * d` packets per superframe. -/
theorem sink_capacity_bound (d : Nat) (sent : List Nat) (h : ∀ x ∈ sent, x ≤ d) :
    sent.sum ≤ sent.length * d := by
  induction sent with
  | nil => simp
  | cons a t ih =>
    have h1 := h a List.mem_cons_self
    have h2 := ih (fun x hx => h x (List.mem_cons_of_mem _ hx))
    simp only [List.sum_cons, List.length_cons, Nat.succ_mul]; omega

/-- A relay that carries the traffic of `subtree` sources (itself included),
    each producing `a` packets every `b` superframes, keeps a bounded queue
    only when `subtree * a <= d * b`. -/
def relaySustains (d subtree a b : Nat) : Bool := decide (subtree * a ≤ d * b)

/-- Data slots per node needed for `bytes` every `periodMs` when a
    superframe lasts `sfMs` and a packet carries `payload` bytes: the
    packets per period, spread over the superframes of a period, rounded up.
    The spreading factor enters only through `payload` and `sfMs`. -/
def neededSlots (bytes payload periodMs sfMs : Nat) : Nat :=
  ceilDiv (ceilDiv bytes payload * sfMs) periodMs

/-- `neededSlots` is exactly the smallest sufficient count: `d` slots per
    superframe carry the packets of every period if and only if
    `d >= neededSlots`. -/
theorem neededSlots_spec (bytes payload periodMs sfMs d : Nat) (hp : 0 < periodMs) :
    ceilDiv bytes payload * sfMs ≤ d * periodMs ↔ neededSlots bytes payload periodMs sfMs ≤ d := by
  unfold neededSlots
  constructor
  · exact ceilDiv_le_of _ _ _ hp
  · intro h
    exact Nat.le_trans (ceilDiv_mul_ge _ _ hp) (Nat.mul_le_mul_right _ h)

/-! ## End-to-end delay, in slots, for the present order of the data band

  `base` is the position of the first data slot (`sync + control`), `d` the
  data slots per node, `S` the slots of the superframe. A packet becomes
  ready at the start of slot `p`. The delay runs until the end of the slot
  in which the last transmitter sends it. -/

/-- Toward the manager: `h` transmitters with decreasing indices, the first
    `iF`, the last `iL`. Each hop after the first waits for the next
    superframe (`SlotOpt.asc_decreasing_exact`). -/
def upDelay (S base d iF iL h p : Nat) : Nat :=
  if h ≤ 1 then
    if p < base + iF * d + d then max p (base + iF * d) + 1 - p
    else S + base + iF * d + 1 - p
  else if p < base + iF * d + d then (h - 1) * S + base + iL * d + 1 - p
  else h * S + base + iL * d + 1 - p

/-- Away from the manager: `h` transmitters with increasing indices. The
    whole path is crossed in one data band (`SlotOpt.asc_increasing_same`). -/
def downDelay (S base d iF iL h p : Nat) : Nat :=
  if h ≤ 1 then
    if p < base + iF * d + d then max p (base + iF * d) + 1 - p
    else S + base + iF * d + 1 - p
  else if p < base + iF * d + d then base + iL * d + 1 - p
  else S + base + iL * d + 1 - p

/-- The same delays computed by the forwarding model of the slot study. -/
def travelDelay (B : SlotOpt.Band) (path : List Nat) (p : Nat) : Nat :=
  let t := SlotOpt.travel (fun _ => SlotOpt.txAsc B) B.S path (0, p)
  t.1 * B.S + t.2 - p

/-- Line whose node at hop `j` has control index `j`: transmitters toward
    the manager from hop `h`, and from the manager to hop `h`. -/
def upPath (h : Nat) : List Nat := (List.range' 1 h).reverse
def downPath (h : Nat) : List Nat := List.range h

/-- CHECK of the closed forms against `SlotOpt.travel`, every start slot of
    the superframe, 1 to 5 hops, on a 6-node band with 1, 2 and 3 slots per
    node. -/
theorem delay_closed_form_checked :
    ∀ d ∈ [1, 2, 3], ∀ h ∈ [1, 2, 3, 4, 5], ∀ p ∈ List.range 40,
      upDelay 40 9 d h 1 h p = travelDelay ⟨40, 9, 6, d⟩ (upPath h) p ∧
      downDelay 40 9 d 0 (h - 1) h p = travelDelay ⟨40, 9, 6, d⟩ (downPath h) p := by
  decide +kernel

/-- Best, worst and sum over every start slot. The mean is `sum / S`. -/
structure DelayStat where
  best : Nat
  worst : Nat
  sum : Nat
  deriving DecidableEq, Repr

def statOf (S : Nat) (f : Nat → Nat) : DelayStat :=
  (List.range S).foldl
    (fun s p => { best := min s.best (f p), worst := max s.worst (f p), sum := s.sum + f p })
    { best := f 0, worst := f 0, sum := 0 }

/-- Uplink over `h` hops on the line (`h` at most the depth). -/
def Config.upStat (k : Config) (n depth h : Nat) : DelayStat :=
  let p := k.plan n depth
  statOf p.total (upDelay p.total (p.sync + p.control) k.slots.dataSlots h 1 h)

/-- Downlink over `h` hops on the line. -/
def Config.downStat (k : Config) (n depth h : Nat) : DelayStat :=
  let p := k.plan n depth
  statOf p.total (downDelay p.total (p.sync + p.control) k.slots.dataSlots 0 (h - 1) h)

/-- `[best, mean, worst]` in ms. -/
def DelayStat.ms (s : DelayStat) (S slotMs : Nat) : List Nat :=
  [s.best * slotMs, s.sum * slotMs / S, s.worst * slotMs]

def Config.upMs (k : Config) (n depth h : Nat) : List Nat :=
  (k.upStat n depth h).ms (k.sfSlots n depth) k.slotMs
def Config.downMs (k : Config) (n depth h : Nat) : List Nat :=
  (k.downStat n depth h).ms (k.sfSlots n depth) k.slotMs

/-- Every uplink over `h >= 2` hops takes more than `h - 1` superframes
    minus the data band, whatever the start slot. -/
theorem upDelay_ge (S base d iF iL h p : Nat) (h2 : 2 ≤ h) (hp : p < S) :
    (h - 1) * S + base + iL * d + 1 ≤ upDelay S base d iF iL h p + (base + iF * d + d) := by
  unfold upDelay
  have e : h * S = (h - 1) * S + S := by
    obtain ⟨m, rfl⟩ : ∃ m, h = m + 1 := ⟨h - 1, by omega⟩
    simp [Nat.succ_mul]
  split
  · omega
  · split <;> omega

/-- The worst uplink is at least `h - 1` superframes. -/
theorem upDelay_worst_ge (S base d iF iL h : Nat) (h2 : 2 ≤ h) :
    (h - 1) * S ≤ upDelay S base d iF iL h 0 := by
  unfold upDelay
  split
  · omega
  · split <;> rename_i hc
    · omega
    · have : (h - 1) * S ≤ h * S := Nat.mul_le_mul_right _ (by omega)
      omega

/-! ## Radio time per superframe, in slots and ms, with the present rules

  Read in the firmware (pull request 161): the radio stays in receive for
  the whole of every RX slot (lora_mesh_protocol.cpp:1278-1291, 1662-1666).
  A member listens in sync slot 0 and in the sync slot of its parent layer
  (slot_scheduler.cpp:195-212), in every control slot but its own
  (214-225), in the data slots of the nodes it hears (231-245) and in every
  discovery slot (257-260). It transmits a beacon in its own sync slot, a
  routing frame in its control slot, and data in its data slots. -/

/-- Slots in which a member at hop `hop` listens. `nb` neighbours heard. -/
def listenSlots (p : Plan) (d hop nb : Nat) (manager : Bool) : Nat :=
  (if manager then 0 else if hop ≤ 1 then 1 else 2) + (p.control - 1) + nb * d + p.discovery

/-- Slots in which it may transmit: beacon (the manager in slot 0, a member
    in the slot of its own layer when that layer exists), control, data. -/
def txSlots (p : Plan) (d hop : Nat) (manager : Bool) : Nat :=
  (if manager ∨ hop < p.sync then 1 else 0) + 1 + d

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ComputeBroadcastSliceCapacity (design study)
/-- network_service.cpp:1328-1353, `ComputeBroadcastSliceCapacity`: routing
    entries per control frame. At most 24, at most what `max_packet_size`
    holds, reduced until `100 + guard + ToA + 20 <= slot`. -/
def sliceCap (k : Config) : Nat :=
  if k.pkt ≤ 13 then 0
  else go (min ((k.pkt - 13) / 10) 24) (min ((k.pkt - 13) / 10) 24)
where
  go : Nat → Nat → Nat
    | 0, cap => cap
    | fuel + 1, cap =>
      if cap > 1 ∧ ¬ (100 + k.guard + toa k.radio (routingBytes cap) + 20 ≤ k.slotMs)
      then go fuel (cap - 1) else cap

/-- Largest time on air one node really spends per superframe: its beacon,
    one routing slice and one largest packet in each data slot it uses. -/
def Config.txRealMs (k : Config) (n used : Nat) : Nat :=
  toa k.radio kSyncBeaconBytes + toa k.radio (routingBytes (min (n - 1) (sliceCap k)))
    + used * toa k.radio k.pkt

/-- Radio time of one node per superframe: `[rx, tx, sleep]` in ms.
    `used` data slots carry a packet of `bytes` on air. An unused TX slot
    is counted as sleep (see the report: the firmware leaves the radio in
    the state of the previous slot). In its sync TX slot a member listens
    outside its own transmission. -/
def Config.radioMs (k : Config) (n depth hop nb used bytes : Nat) (manager : Bool) : List Nat :=
  let p := k.plan n depth
  let sf := p.total * k.slotMs
  let beaconTx := manager ∨ hop < p.sync
  let tx := (if beaconTx then toa k.radio kSyncBeaconBytes else 0)
    + toa k.radio (routingBytes (min (n - 1) (sliceCap k))) + used * toa k.radio bytes
  let rx := listenSlots p k.slots.dataSlots hop nb manager * k.slotMs
    + (if beaconTx ∧ ¬ manager then k.slotMs - toa k.radio kSyncBeaconBytes else 0)
  [rx, tx, sf - rx - tx]

/-- The same as parts per thousand of the superframe. -/
def Config.radioPm (k : Config) (n depth hop nb used bytes : Nat) (manager : Bool) : List Nat :=
  (k.radioMs n depth hop nb used bytes manager).map (· * 1000 / k.sfMs n depth)

/-! ## Duty cycle -/

/-- Planned TX duty of the manager in parts per million: the time on air
    `CalculateNMTxTimeMs` assumes over the superframe. -/
def Config.dutyPpm (k : Config) (n depth : Nat) : Nat := k.txMs n * 1000000 / k.sfMs n depth

/-- Duty of a node that really fills `used` data slots, parts per million. -/
def Config.realDutyPpm (k : Config) (n depth used : Nat) : Nat :=
  k.txRealMs n used * 1000000 / k.sfMs n depth

/-- The planned time on air stays within `num / den` of the superframe. -/
def Config.dutyWithin (k : Config) (n depth num den : Nat) : Bool :=
  decide (k.txMs n * den ≤ num * k.sfMs n depth)

/-- The configured target is met. -/
def Config.targetMet (k : Config) (n depth : Nat) : Bool :=
  k.dutyWithin n depth k.slots.dutyNum k.slots.dutyDen

/-! ## Join and failure detection, in superframes (estimates read in the code) -/

/-- A direct join: hear a beacon (up to one superframe), request and answer
    in the discovery tail of that superframe, slots owned from the next
    beacon (network_service.cpp:1127-1143, 2008, 3380, 3476). Between one
    and two superframes. -/
def joinSuperframes : Nat × Nat := (1, 2)

/-- routing table: a neighbour is inactive after
    `consecutive_missed_for_inactivation` superframes without its routing
    frame (default 10, range 4..30, protocol_configuration.hpp:516-519). -/
def Config.neighbourDeadMs (k : Config) (n depth : Nat) (missed : Nat := 10) : Nat :=
  missed * k.sfMs n depth

/-- network_service.hpp:50, `kMaxNoReceivedSyncBeacons = 5`: fault recovery
    at the fifth superframe start without a beacon. -/
def Config.managerLostMs (k : Config) (n depth : Nat) : Nat := 5 * k.sfMs n depth

/-- Election listen window before a node may claim the network
    (`Election.listenWindowMs`), after the manager was declared lost. -/
def Config.electionMs (k : Config) (n depth hops : Nat) : Nat :=
  k.managerLostMs n depth + Election.listenWindowMs (k.sfMs n depth) hops

end LoRaMesher.Config
