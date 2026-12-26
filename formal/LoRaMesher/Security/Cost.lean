/-
  LoRaMesher.Security.Cost
  DESIGN STUDY. Bytes, airtime and saved state of three designs of frame
  protection, computed with the firmware's own airtime function
  (`Timing.calculateTimeOnAirMs` through `Config.toa`: 125 kHz, coding rate
  4/5, preamble 8, CRC on, explicit header, the defaults of
  `radio_configuration.hpp`).

  Plain frame sizes on `release/3.0.0`, read in the message headers:
  SYNC_BEACON 6 + 15 = 21, JOIN_REQUEST 6 + 6 = 12, JOIN_RESPONSE 6 + 9 = 15,
  NM_CLAIM 6 + 4 = 10, ROUTE_TABLE 6 + 7 + 10 n, DATA 6 + 4 + n, ACK 16.

  Designs:
  * `draft`: the draft specification 3.2 (pull requests 151, 152). Three
    counter spaces in clear, per-frame trailers of 7, 8, 10 and 12 bytes.
  * `counter`: one frame counter per sender in clear (4 bytes), 4-byte tag,
    transmitter address (2 bytes) in frames whose source is not the
    transmitter.
  * `slot`: the slot-clock design. 4-byte tag, nothing else in ordinary
    frames. The beacon carries the network time (4 bytes). The first-hop
    JOIN_REQUEST carries a 4-byte challenge.
-/
import LoRaMesher.Config.Radio
import LoRaMesher.Slots.Subslot

namespace LoRaMesher.Security.Cost

open LoRaMesher.Config

inductive Design | draft | counter | slot
  deriving DecidableEq, Repr

inductive Frame
  | beacon | joinRequest | joinResponse | nmClaim | routeTable (entries : Nat)
  | data (payload : Nat) | dataForwarded (payload : Nat) | ack
  deriving DecidableEq, Repr

/-- Bytes on air without protection. -/
def plainBytes : Frame → Nat
  | .beacon => 21
  | .joinRequest => 12
  | .joinResponse => 15
  | .nmClaim => 10
  | .routeTable n => 13 + 10 * n
  | .data n => 10 + n
  | .dataForwarded n => 10 + n
  | .ack => 16

/-- Bytes added by each design. -/
def addedBytes : Design → Frame → Nat
  | .draft, .beacon => 7            -- ctr 3 + mic 4 (the draft also drops 1 delay byte)
  | .draft, .joinRequest => 14      -- nonce 4 + tx 2 + ctr 4 + mic 4
  | .draft, .joinResponse => 10     -- tx 2 + ctr 4 + mic 4
  | .draft, .nmClaim => 8
  | .draft, .routeTable _ => 8
  | .draft, .data _ => 12           -- ctr 4 + tag 4 + hmic 4
  | .draft, .dataForwarded _ => 12
  | .draft, .ack => 12
  | .counter, .beacon => 8
  | .counter, .joinRequest => 14    -- challenge 4 + tx 2 + ctr 4 + tag 4
  | .counter, .joinResponse => 10
  | .counter, .nmClaim => 8
  | .counter, .routeTable _ => 8
  | .counter, .data _ => 8
  | .counter, .dataForwarded _ => 10
  | .counter, .ack => 8
  | .slot, .beacon => 8             -- network time 4 + tag 4
  | .slot, .joinRequest => 8        -- challenge 4 + tag 4
  | .slot, _ => 4

def bytes (d : Design) (f : Frame) : Nat := plainBytes f + addedBytes d f

/-- Added airtime in ms at a spreading factor. -/
def addedMs (sf : Nat) (d : Design) (f : Frame) : Nat :=
  toa { sf := sf } (bytes d f) - toa { sf := sf } (plainBytes f)

/-- COMPUTED. The sync beacon: 21 bytes plain, 28 in the draft, 29 in the
    counter and slot designs. Airtime in ms at SF7, SF9, SF12. All three
    designs land in the same airtime step at each spreading factor. -/
theorem cost_beacon_airtime :
    (toa { sf := 7 } 21, toa { sf := 9 } 21, toa { sf := 12 } 21) = (57, 185, 1483) ∧
    (toa { sf := 7 } 28, toa { sf := 9 } 28, toa { sf := 12 } 28) = (67, 226, 1647) ∧
    (toa { sf := 7 } 29, toa { sf := 9 } 29, toa { sf := 12 } 29) = (67, 226, 1647) := by
  decide +kernel

/-- COMPUTED. A DATA frame with 20 bytes of payload: 30 bytes plain, 42 in
    the draft, 38 with a counter, 34 with the slot clock. Airtime at SF7,
    SF9, SF12. -/
theorem cost_data20_airtime :
    (toa { sf := 7 } 30, toa { sf := 9 } 30, toa { sf := 12 } 30) = (72, 226, 1647) ∧
    (toa { sf := 7 } 42, toa { sf := 9 } 42, toa { sf := 12 } 42) = (87, 288, 2138) ∧
    (toa { sf := 7 } 38, toa { sf := 9 } 38, toa { sf := 12 } 38) = (82, 267, 1974) ∧
    (toa { sf := 7 } 34, toa { sf := 9 } 34, toa { sf := 12 } 34) = (77, 247, 1810) := by
  decide +kernel

/-- COMPUTED. Added airtime in ms at SF12 for the small control frames:
    NM_CLAIM, JOIN_REQUEST (first hop), JOIN_RESPONSE, ACK. -/
theorem cost_control_added_sf12 :
    [addedMs 12 .draft .nmClaim, addedMs 12 .counter .nmClaim, addedMs 12 .slot .nmClaim]
      = [328, 328, 164] ∧
    [addedMs 12 .draft .joinRequest, addedMs 12 .counter .joinRequest,
      addedMs 12 .slot .joinRequest] = [492, 492, 164] ∧
    [addedMs 12 .draft .joinResponse, addedMs 12 .counter .joinResponse,
      addedMs 12 .slot .joinResponse] = [328, 328, 164] ∧
    [addedMs 12 .draft .ack, addedMs 12 .counter .ack, addedMs 12 .slot .ack]
      = [328, 164, 0] := by
  decide +kernel

/-- Largest application payload of a DATA frame at a packet cap. -/
def maxDataPayload (d : Design) (cap : Nat) : Nat := cap - 10 - addedBytes d (.data 0)

/-- COMPUTED. Largest DATA payload at the SF10 to SF12 cap of 51 bytes:
    41 plain, 29 draft, 33 counter, 37 slot. At the SF9 cap of 115:
    105, 93, 97, 101. -/
theorem cost_max_payload :
    (51 - 10, maxDataPayload .draft 51, maxDataPayload .counter 51, maxDataPayload .slot 51)
      = (41, 29, 33, 37) ∧
    (115 - 10, maxDataPayload .draft 115, maxDataPayload .counter 115,
      maxDataPayload .slot 115) = (105, 93, 97, 101) := by
  decide

/-! ## Join: frames and bytes -/

/-- Frames of one join through `h` relays between joiner and manager: the
    request and the response each cross `h + 1` hops. Protection adds no
    frame in any of the three designs. -/
def joinFrames (h : Nat) : Nat := 2 * (h + 1)

/-- Bytes on air of one join through `h` relays. In the draft and in the
    slot design only the first-hop request carries the challenge. -/
def joinBytes (d : Design) (h : Nat) : Nat :=
  match d with
  | .draft => 26 + h * 22 + (h + 1) * 25
  | .counter => 26 + h * 22 + (h + 1) * 25
  | .slot => 20 + h * 16 + (h + 1) * 19

/-- COMPUTED. A join through one relay: 4 frames in every design. Bytes on
    air: 54 plain, 98 in the draft and the counter design, 74 with the slot
    clock. -/
theorem cost_join_one_relay :
    joinFrames 1 = 4 ∧ 2 * 12 + 2 * 15 = 54 ∧
    joinBytes .draft 1 = 98 ∧ joinBytes .counter 1 = 98 ∧ joinBytes .slot 1 = 74 := by
  decide

/-! ## Saved state -/

/-- Bytes of security state in the RTC resume snapshot for `n` peers.
    Draft: S7.7, `36 + 18 n + 7 m` with one end-to-end peer. Counter: own
    counter and limit (8) and 6 bytes per peer (address, last counter).
    Slot (round 2): seal mark (6), receive mark (6), last verified beacon
    time (4), join floor (4), term owner (2), last forwarded beacon time
    (4), failed tag checks (4), flags (1). No per-peer state. -/
def snapshotBytes : Design → Nat → Nat
  | .draft, n => 36 + 18 * n + 7
  | .counter, n => 8 + 6 * n
  | .slot, _ => 31

/-- COMPUTED. Snapshot bytes at 35 and at 50 peers. Issue 197: the snapshot
    already needs 4370 bytes of the 4096-byte RTC store at 50 neighbours
    before any security state. -/
theorem cost_snapshot_bytes :
    (snapshotBytes .draft 35, snapshotBytes .counter 35, snapshotBytes .slot 35)
      = (673, 218, 31) ∧
    (snapshotBytes .draft 50, snapshotBytes .counter 50, snapshotBytes .slot 50)
      = (943, 308, 31) := by decide

/-- Superframes per day at a superframe of `ms` milliseconds. -/
def superframesPerDay (ms : Nat) : Nat := 86400000 / ms

/-- Durable writes per day of a design with reserve-ahead blocks of `block`
    values, for a node that seals `perSf` frames per superframe. -/
def counterWritesPerDay (ms perSf block : Nat) : Nat :=
  (superframesPerDay ms * perSf + block - 1) / block

/-- COMPUTED. At a 77 s superframe (1122 superframes a day) a node that
    seals 3 frames per superframe writes 14 records a day with blocks of
    256 and 53 with blocks of 64. The slot design writes nothing per frame:
    one write each time the node becomes manager
    (`NetTime.cost_manager_flash_writes`), and one per 4096 superframes of
    a manager: every 3 days at 77 s (87 hours), every 5 hours at 5 s. -/
theorem cost_flash_writes_per_day :
    superframesPerDay 77000 = 1122 ∧
    counterWritesPerDay 77000 3 256 = 14 ∧ counterWritesPerDay 77000 3 64 = 53 ∧
    4096 * 77 / 3600 = 87 ∧ 4096 * 5 / 3600 = 5 := by decide

/-- COMPUTED. Alternative for the slot design that the survey proposes: a
    persisted superframe floor with reserve-ahead of `block` superframes. A
    node that boots cold must then wait until the network passes its floor:
    up to `block - 1` superframes of silence. With blocks of 64 at 77 s
    that is 80 minutes. The join floor of `SlotClock.lean` waits 2
    superframes and writes nothing. -/
theorem tradeoff_persisted_floor_silence :
    (64 - 1) * 77 / 60 = 80 ∧ 2 * 77 = 154 := by decide

/-! ## Round 2: subslots, term space, failed tag checks -/

open LoRaMesher.Slots in
/-- Subslots kept in a subslotted slot for a frame of `bytes`, with 5
    configured, guard 50 ms, the slot of the spreading factor's packet cap,
    and the search of `subslot_scheduler.cpp:60-75` on release/3.0.0
    (`Slots.searchSubslotsFixed`: a count is kept when the airtime fits the
    transmit window). -/
def subslotsKept (sf cap bytes : Nat) : Nat :=
  (searchSubslotsFixed (slotMs { sf := sf } cap 50).toUInt32 50
    (toa { sf := sf } bytes).toUInt32 5).toNat

/-- COMPUTED. Sync slot, subslots kept at SF7 / SF9 / SF12 (125 kHz, 4/5):
    plain beacon of 21 bytes 4 / 3 / 1, protected beacon of 29 bytes
    4 / 2 / 1, a beacon of 30 bytes 3 / 2 / 1. SF9 loses one sync subslot
    with any protected beacon. A 24-bit term (30 bytes) would lose one more
    at SF7, so the network time stays 4 bytes. -/
theorem cost_sync_subslots :
    (subslotsKept 7 242 21, subslotsKept 9 115 21, subslotsKept 12 51 21) = (4, 3, 1) ∧
    (subslotsKept 7 242 29, subslotsKept 9 115 29, subslotsKept 12 51 29) = (4, 2, 1) ∧
    (subslotsKept 7 242 30, subslotsKept 9 115 30, subslotsKept 12 51 30) = (3, 2, 1) := by
  decide +kernel

/-- COMPUTED. Discovery slot, laid out for the JOIN_REQUEST: 12 bytes plain
    5 / 3 / 2, 20 bytes with a 4-byte challenge and the tag 4 / 3 / 1,
    24 bytes with an 8-byte challenge 4 / 2 / 1. The protected layout loses
    one subslot at SF7 and at SF12. An 8-byte challenge would lose one more
    at SF9, so the challenge stays 4 bytes. -/
theorem cost_discovery_subslots :
    (subslotsKept 7 242 12, subslotsKept 9 115 12, subslotsKept 12 51 12) = (5, 3, 2) ∧
    (subslotsKept 7 242 20, subslotsKept 9 115 20, subslotsKept 12 51 20) = (4, 3, 1) ∧
    (subslotsKept 7 242 24, subslotsKept 9 115 24, subslotsKept 12 51 24) = (4, 2, 1) := by
  decide +kernel

/-- COMPUTED. Term space with 20 bits of term and 12 bits of superframe
    counter. One term per 4096 superframes: 0.4 terms a day at 77 s, so
    the counter alone needs 7000 years. An election at EVERY superframe of
    77 s, the worst flapping, uses 2^20 terms in 934 days. With 16 bits of
    term the same flapping lasts 58 days. -/
theorem cost_term_space :
    2 ^ 20 * 4096 * 77 / (86400 * 365) = 10486 ∧
    2 ^ 20 * 77 / 86400 = 934 ∧ 2 ^ 16 * 77 / 86400 = 58 := by decide

/-- COMPUTED. Failed tag checks. Airtime of the shortest protected frame
    (14 bytes): 46 ms at SF7, 1155 ms at SF12. Time an attacker needs for
    2^10, 2^16 and 2^20 attempts of continuous transmission, in minutes:
    SF7 0, 50, 803. SF12 19, 1261, 20185 (14 days). The chance that one of
    2^20 attempts passes a 32-bit tag is 2^-12 (SP 800-38B appendix A rule,
    as quoted in round2-literature.md). -/
theorem cost_failed_check_thresholds :
    (toa { sf := 7 } 14, toa { sf := 12 } 14) = (46, 1155) ∧
    (2 ^ 10 * 46 / 60000, 2 ^ 16 * 46 / 60000, 2 ^ 20 * 46 / 60000) = (0, 50, 803) ∧
    (2 ^ 10 * 1155 / 60000, 2 ^ 16 * 1155 / 60000, 2 ^ 20 * 1155 / 60000) = (19, 1261, 20185) ∧
    2 ^ 32 / 2 ^ 20 = 2 ^ 12 := by
  decide +kernel

end LoRaMesher.Security.Cost
