/-
  LoRaMesher.Reliab.Forward
  The forwarding decision of DATA, DATA_RELIABLE (and ACK) packets,
  `NetworkService::ProcessDataMessage` and `ForwardDataMessage`
  (src/protocols/lora_mesh/services/network_service.cpp:2270-2426), and the
  flood decision of DATA_BROADCAST and DATA_GROUP.
-/
import LoRaMesher.Reliab.Cache

namespace LoRaMesher.Reliab

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ProcessDataMessage
-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ForwardDataMessage
-- mirrors: src/types/messages/loramesher/broadcast_message.cpp::BroadcastMessage::CreateForwarded
-- mirrors: src/types/messages/loramesher/data_message.cpp::DataMessage::CreateForwarded
-- mirrors: src/types/messages/loramesher/group_message.cpp::GroupMessage::CreateForwarded
/-- TTL of the forwarded copy, `DataMessage::CreateForwarded`
    (src/types/messages/loramesher/data_message.cpp:47-58), the same test as
    `GroupMessage::CreateForwarded` (group_message.cpp:81-90). -/
def forwardedTtl (ttl : UInt8) : Option UInt8 :=
  if ttl ≤ 1 then none else some (ttl - 1)

/-- The TTL strictly decreases and never wraps from 0 to 255: the forwarded
    copy carries exactly one less, and at least 1. -/
theorem forwardedTtl_some (ttl t' : UInt8) (h : forwardedTtl ttl = some t') :
    t'.toNat + 1 = ttl.toNat ∧ 1 ≤ t'.toNat := by
  unfold forwardedTtl at h
  split at h
  · cases h
  · rename_i hle
    have hgt : 1 < ttl.toNat := by
      cases Nat.lt_or_ge 1 ttl.toNat with
      | inl h => exact h
      | inr h => exact absurd (UInt8.le_iff_toNat_le.mpr (by simpa using h)) hle
    cases h
    have := ttl.toNat_lt
    simp only [UInt8.toNat_sub]; simp; omega

theorem forwardedTtl_zero : forwardedTtl 0 = none := by decide
theorem forwardedTtl_one : forwardedTtl 1 = none := by decide

/-- TTL after `k` forwards in a row, `none` once a node refuses. -/
def forwardN (ttl : UInt8) : Nat → Option UInt8
  | 0 => some ttl
  | k + 1 => match forwardedTtl ttl with
      | none => none
      | some t' => forwardN t' k

/-- A PACKET IS NOT FORWARDED FOREVER. A packet sent with TTL `t` is forwarded
    fewer than `t` times, whatever the routing tables say (routing loop
    included). The firmware sends with `t = min(2 * max_hops, 255)` or 10. -/
theorem forward_bounded (k : Nat) (ttl t' : UInt8) (h : forwardN ttl k = some t') :
    t'.toNat + k = ttl.toNat ∧ (k = 0 ∨ k < ttl.toNat) := by
  induction k generalizing ttl with
  | zero => simp only [forwardN, Option.some.injEq] at h; subst h; simp
  | succ k ih =>
    simp only [forwardN] at h
    split at h
    · cases h
    · rename_i t1 h1
      have h2 := forwardedTtl_some ttl t1 h1
      have h3 := ih t1 h
      omega

/-- What `ProcessDataMessage` does with a DATA or DATA_RELIABLE packet. -/
inductive Action where
  | ignoreOwn          -- own packet heard back
  | ignoreNotNextHop   -- overheard, this node is not the next hop
  | atDestination      -- final destination: de-duplicate, deliver, never forward
  | dropDuplicate      -- relay: (source, seq) already forwarded
  | dropTtl            -- relay: TTL expired, recorded as seen
  | dropNoRoute        -- relay: no route, or the next hop is the original sender
  | forward (nextHop : Addr) (ttl : UInt8)  -- relay: queued, then recorded as seen
  deriving DecidableEq, Repr

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::FindNextHop
-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ProcessDataMessage
-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ForwardDataMessage
/-- `ProcessDataMessage` (network_service.cpp:2296-2380) with
    `ForwardDataMessage` (2382-2426). `cached` is `message_cache_.Contains(
    source, seq)`, `route` is `FindNextHop(destination)` (0 when none). -/
def dataAction (self source dest nextHop : Addr) (ttl : UInt8) (cached : Bool) (route : Addr) :
    Action :=
  if source = self then Action.ignoreOwn
  else if nextHop ≠ self then Action.ignoreNotNextHop
  else if dest = self then Action.atDestination
  else if cached then Action.dropDuplicate
  else if ttl ≤ 1 then Action.dropTtl
  else if route = 0 then Action.dropNoRoute
  else if route = source then Action.dropNoRoute
  else Action.forward route (ttl - 1)

/-- A packet addressed to this node is never forwarded. -/
theorem destination_never_forwards (self source nextHop : Addr) (ttl : UInt8) (cached : Bool)
    (route : Addr) (nh : Addr) (t : UInt8) :
    dataAction self source self nextHop ttl cached route ≠ Action.forward nh t := by
  unfold dataAction
  split
  · simp
  · split
    · simp
    · simp

/-- Every forward: this node was the addressed next hop, the packet is not its
    own, the TTL was above 1 and goes down by exactly one, the packet was not
    in the duplicate cache, and it is not sent to its original sender. -/
theorem forward_conditions (self source dest nextHop : Addr) (ttl : UInt8) (cached : Bool)
    (route nh : Addr) (t : UInt8)
    (h : dataAction self source dest nextHop ttl cached route = Action.forward nh t) :
    source ≠ self ∧ nextHop = self ∧ dest ≠ self ∧ cached = false ∧
    forwardedTtl ttl = some t ∧ nh = route ∧ nh ≠ source ∧ nh ≠ 0 := by
  unfold dataAction at h
  split at h; · cases h
  split at h; · cases h
  split at h; · cases h
  split at h; · cases h
  split at h; · cases h
  split at h; · cases h
  split at h; · cases h
  rename_i h1 h2 h3 h4 h5 h6 h7
  cases h
  refine ⟨h1, by simpa using h2, h3, by simpa using h4, ?_, rfl, h7, h6⟩
  simp [forwardedTtl, h5]

/-- NO PING-PONG. After a relay has forwarded (source, seq) and recorded it
    (network_service.cpp:2376-2378), the same packet coming back from the node
    it was sent to is dropped, as long as fewer than 32 other packets were
    recorded in between. The header has no previous-hop field, so this cache
    test, with the TTL, is what cuts a loop between two relays. -/
theorem no_ping_pong (self source dest : Addr) (seq ttl : UInt8) (route : Addr) (c : Cache)
    (others : List Key) (hh : c.head < cacheCap) (hl : others.length ≤ 31)
    (hs : source ≠ self) (hd : dest ≠ self) :
    dataAction self source dest self ttl
      (((c.record (source, seq)).recordAll others).contains (source, seq)) route
      = Action.dropDuplicate := by
  rw [duplicate_detected_within_31 c (source, seq) others hh hl]
  simp [dataAction, hs, hd]

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::HopsFromTtl
/-- `NetworkService::HopsFromTtl` (network_service.cpp:2524-2534). -/
def hopsFromTtl (initial remaining : UInt8) : UInt8 :=
  if initial ≥ remaining then initial - remaining + 1 else 1

/-- The hop count reported to the application does not underflow: it is the
    number of forwards plus one when the packet started with this node's
    initial TTL. A packet that arrives with a TTL above it is reported as one
    hop. (255 forwards cannot happen, `forward_bounded`.) -/
theorem hopsFromTtl_eq (initial remaining : UInt8) (h : remaining.toNat ≤ initial.toNat)
    (hlt : initial.toNat - remaining.toNat < 255) :
    (hopsFromTtl initial remaining).toNat = initial.toNat - remaining.toNat + 1 := by
  have := initial.toNat_lt; have := remaining.toNat_lt
  unfold hopsFromTtl
  have : initial ≥ remaining := UInt8.le_iff_toNat_le.mpr h
  simp only [this, ↓reduceIte, UInt8.toNat_add, UInt8.toNat_sub]
  simp; omega

-- mirrors: src/protocols/lora_mesh/services/network_service.cpp::NetworkService::ProcessBroadcastMessage
-- mirrors: src/protocols/lora_mesh/services/reliable_messaging.cpp::ReliableMessaging::ProcessGroupMessage
/-- Flood decision of DATA_BROADCAST and DATA_GROUP
    (`ProcessBroadcastMessage`, network_service.cpp:2604-2627, and
    `ProcessGroupMessage`, reliable_messaging.cpp:225-271): `(processed,
    TTL of the relayed copy)`. -/
def floodAction (self source : Addr) (ttl : UInt8) (cached : Bool) : Bool × Option UInt8 :=
  if source = self then (false, none)
  else if cached then (false, none)
  else (true, forwardedTtl ttl)

/-- A node relays a flooded packet at most once while it is cached, and never
    with a TTL that did not decrease. -/
theorem flood_relays_once (self source : Addr) (ttl : UInt8) (t : UInt8) (cached : Bool)
    (h : (floodAction self source ttl cached).2 = some t) :
    cached = false ∧ source ≠ self ∧ t.toNat + 1 = ttl.toNat := by
  unfold floodAction at h
  split at h; · cases h
  split at h; · cases h
  rename_i h1 h2
  exact ⟨by simpa using h2, h1, (forwardedTtl_some ttl t h).1⟩

end LoRaMesher.Reliab
