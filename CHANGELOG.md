# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### BREAKING
- **The sync beacon is 3 bytes longer and has wire version 2.** After
  `node_count` it carries `superframe_counter`, `manager_priority` and
  `nm_term`. It is 24 bytes (was 21), and 36 bytes with a network key (was
  33). A node refuses a beacon of another wire version and reports the
  network with reason `kWireVersion`, so every node of a network needs
  this firmware. In authenticated mode the three bytes are encrypted and
  covered by the tag like the fields before them. With a network key the
  packet size is at least 36 bytes. At SF9 with a 115-byte packet a sync
  slot keeps 2 of 5 subslots for the 24-byte beacon (3 for the 21-byte
  one). The airtime at SF10 and SF12 is the same as before without a key.

- **The routing table frame has a new layout.** A full entry is 11 bytes
  (was 10): its last byte is the sequence of the destination, the
  `table_version` that node last sent. After the full entries a frame
  carries refresh entries of 4 bytes (destination, sequence, hop count)
  for destinations whose other fields the receiver already holds. The
  header keeps its 13 bytes. A frame holds at most 22 full entries (was
  24), and `max_packet_size` is at least 24 bytes (was 23). At SF10 with
  51 byte packets a frame carries 3 full entries, or 1 full and 6 refresh
  entries, or 9 refresh entries (was 3 entries). A route is refreshed
  only by news: an entry whose sequence moved, with one repeat allowed.
  An inactive route comes back only on a newer sequence. Routes around a
  node that left stop feeding each other and time out together.
  `IRoutingTable::ProcessRoutingTableMessage()` takes the refresh
  entries and the sender's sequence, and `GetNextBroadcastFrame()` builds
  the mix of a frame.

### Added
- Two halves of one network heal. A network that splits elects a second
  manager in the half that lost the first one. When the halves hear each
  other again every node orders the two managers by what their sync
  beacons carry: nobody moves when the two halves do not fit in
  `max_network_nodes`, a manager alone yields to one with members, then
  the lower election priority stays, then the lower address. The manager
  that yields joins the other, and so does each of its members when it
  hears a beacon of the manager that stays. Before, the address alone
  ordered two managers, a manager of the `NETWORK_MANAGER` role could
  yield to one of the `AUTO` role, and a member followed whichever beacon
  it heard last. Networks with different ids are still not merged.
  To hear the other half a manager listens in the whole sync band, and a
  node that hears a routing table of a sender under another manager
  listens in its sleep slots for one superframe, at most once in 16
  (`GetOpenSuperframes()`). A manager without members does that every 16
  superframes on its own.
- Authenticated mode. A network key turns it on
  (`Builder::withNetworkKey()` or `LoRaMeshProtocolConfig::setNetworkKey()`),
  there is no second switch, and a node without a key behaves as before.
  Every frame carries a 4-byte AES-CMAC tag made with a 16-byte network key
  and bound to the network, the manager, the superframe and the slot. The
  sync beacon carries a network time and an 8-byte tag and grows from 24 to
  36 bytes. The largest
  payload is 4 bytes smaller (`GetMaxDataPayloadSize()`). New:
  `SetSecurityEventCallback()`, `GetSecurityStats()`, `GetSecurityMode()`,
  `withSecurityStore()`, `withSecurityRecordRecovery()`. Its limits are
  listed in the README.
- Encryption in authenticated mode. With a network key every frame is
  encrypted: sync beacons, data of every kind, routing, join, slot, claim
  and acknowledgement frames. The type byte, the size byte and the tag stay
  readable, and in a sync beacon the byte with the wire version and the
  layout flags. Destination, source and everything else are encrypted with
  AES-128 in counter mode. The keystream is made from the tag and from the
  network, superframe and slot of the frame, under keys derived from the
  network key with their own labels. No byte is added to a frame and there
  is no setting. Every node with the key decrypts every frame, so the log
  lines of a node keep the real addresses. An application that needs data
  hidden between two nodes of a network encrypts its own payload.
- `GetSecurityStats().join_other_answers`: join answers that did not verify
  with the challenge of the node, which are answers to other nodes or
  forged ones.
- Log line `PKT_RX_REFUSED type=… size=… rssi=… snr=… reason=…` for a frame
  that a node with a key did not open. The reason is a word: `plain`,
  `malformed`, `not_for_node`, `check_cap`, `gate` or `bad_tag`.
- Security event `kJoinAnswersNotVerified`: 64 join answers did not verify
  while one challenge of the node was open.
- Timing proof of the mode: the join answer on its last hop carries 6 more
  bytes (25 bytes on the air) that say where in its slot the sponsor heard
  the join request and how long ago. The joining node computes the
  sponsor's schedule from them on its own clock, so recorded beacons and a
  late answer do not move it.
- Replay limit of the mode: a recorded frame is accepted at most
  `guard time + 2 × drift` late, with drift 40 ppm of the time since the
  node last proved its timing. A member renews that proof with one join
  request and one answer after three quarters of 12,500 slot times and stays
  in the network meanwhile. A beacon that would put the superframe later
  than the limit is refused, and one that puts it earlier is always
  followed. After two refused beacons in a row the node joins again
  (`kBeaconsTooLate`). A member joins again after a change of manager.
- `Validate()` refuses a network key on a node that sleeps unless its sleep
  clock is good enough for the timing renewal: at most 41 ppm with the
  default largest superframe (a 32 kHz crystal).
- `Validate()` refuses a network key together with a guard time below
  50 ms. The first beacon after a join looks late by about twice the
  latency of a frame between the task and the radio and is followed only
  within one guard time. The radio gives a lower bound of that latency
  for its modulation (11 ms at SF10 and 125 kHz, where boards showed
  17 ms) and the protocol takes it off the tick of every received frame.
  `LORAMESHER_TX_START_LATENCY_COMP_MS` and
  `LORAMESHER_RX_REPORT_LATENCY_COMP_MS` set fixed numbers for a board
  that was measured.
- Members whose timing renewal falls due in the same superframe no longer
  repeat an unanswered request in the same slot every time: each waits
  four to seven superframes, a number of its own each time.
- The mode is new. It has run in host tests and for three hours on 16
  boards with one radio and one modulation (SX1276, SF10, 125 kHz). It is
  not yet recommended for field use.
- A node in the mode that gets to its data or control slot later than the
  guard time plus 100 ms keeps the frame for its next slot
  (`tx_late_start`), because a receiver would refuse it.
- A node that looks for a network and gets no answer from one network
  while it hears another asks the other next. Up to 4 networks are paused
  in this way.
- With a network key the packet size is at least 36 bytes, the sync beacon
  of the mode. `LONG_RANGE` uses 36 bytes at SF10, SF11 and SF12 (34, 31 and 30
  without a key) and its slot is longer for it.
- A node that was given a network key never runs without tags: when the
  mode cannot start, `Start()` returns the error. `Builder::Build()` logs
  the reason and returns `nullptr` for a configuration of the mode that is
  not valid. This holds for every protocol setting: a value out of range
  (a duty cycle limit of 0, for one) no longer throws
  `std::invalid_argument` from the builder or from
  `Config::setProtocolConfig()`. `Build()` logs what `Validate()` says and
  returns `nullptr`. Pin and radio settings throw as before.
- The security record of the mode is written in sleep slots ahead of its
  use where possible. A store without a record starts at a random boot
  number, and a network that such a node creates at a random term.
- `GetSecurityStats()` has counters for a first run on hardware, among them
  `late_beacon_rejoins`, `timing_renewals_asked`, `rx_late_start`,
  `tx_late_start`,
  `deferred_writes`, `timing_drift_us` and `seal_task_stack_free`.
- The code of authenticated mode is part of every build.
  `LORAMESHER_ENABLE_AUTHENTICATED_MODE=0` leaves it out and saves about
  37 kB of flash. In such a build `withNetworkKey()` and `setNetworkKey()`
  do not compile, and the error names the flag.
- Resume snapshots of a node in authenticated mode use format version 9
  and are 39 bytes longer. Snapshots of a node with the mode off use
  version 8. Both hold the sequence of every route (one byte more per
  route), so a node that sleeps every superframe keeps passing on the
  news it heard. A node reads no snapshot of an earlier version.
- `NetworkService::GetControlSlotRejoins()`: times a member joined again
  because the announced control band ended before its control slot.

### Fixed
- **Routes to a node could form a ring.** A node chose between a direct
  link and a longer path by a cost of hop count over link quality, and an
  inactive route came back on the word of any neighbour. Around a node that
  only one other node hears, over a poor link, the neighbours advertised
  back the route they had learned from that one node, it took their path
  as the better one, and frames for the far node went round the ring. The
  hop count of the route moved between 1 and 5, and with it the depth of
  the network and the superframe length. A node now takes a route from a
  routing table message only if it is feasible (PROTOCOL_SPEC Section 4.2):
  not longer than the shortest path the node has held, or measured by the
  advertising neighbour itself, or longer, after the node has had no route
  for 1.5 route timeouts. A node without a route that refuses an offered
  one logs `No route to 0x....: N hops offered by 0x...., N held, waited N
  of N s`, at most once a minute.
- A member could stay joined without a slot to send in. The manager sized
  the control band by the highest control slot index in its routing table.
  When the routing entry of the member with the highest index timed out,
  the band lost that slot, and the member kept its index and stayed silent.
  The manager now holds the control slot index of a node whose routing entry
  timed out for one more node timeout. The band keeps the slot, so a member
  that is still there sends in it and is learned again, and no other node
  gets the index meanwhile. The slot is freed at the end of the hold,
  at the next superframe start.
- A member whose control slot index is at or above the control slot count of
  three sync beacons in a row gives the index back and joins again. It got
  no slot and did nothing about it.
- Routes timed out too early in a network with gateways whose routing table
  does not fit one frame. Entries of nodes with a capability are sent in
  every routing table frame, and the other entries rotate through the places
  that are left. Route aging and the one-way link check counted a rotation
  as if every place rotated. At SF10 (3 entries per frame) with 15
  destinations the rotation was counted as 5 frames and really took 7 with
  one gateway, 13 with two and 12 with three, so with two or three gateways
  a route was repeated about once per route timeout and one lost frame made
  it time out. The rotation is now counted as the frames are laid out. With
  three gateways among 16 nodes at SF10 the route timeout is 23 minutes
  (was 9.7) and a node is removed after 25 minutes (was 11.7).
- A node could hold a route to the Network Manager through a neighbour that
  had lost its own route, for as long as it heard a sync beacon from anyone.
  Every forwarded sync beacon refreshed the route, whichever neighbour sent
  it, so the route never timed out, the node never took the route another
  neighbour offered, and the neighbour behind it was left without any route
  to the manager. A forwarded beacon now refreshes the route only when the
  next hop of that route sent it, from no farther away than the route says.
  A beacon heard straight from the manager no longer refreshes a route that
  goes through another node. In a ring of six that loses the link next to
  the manager, the node behind the cut link now gets its route the long way
  round after 23 to 27 superframes. Before it had none after 150.
- A member without an active route to the Network Manager counted itself in
  the wrong sync band layer. It took the hop count of its inactive route, or
  1 when it had no entry of the manager, so it listened for the sync beacon
  in the wrong slot and forwarded it in the slot of another layer. A member
  that had just joined through a sponsor two hops out forwarded with the
  first layer until it learned a route. A member that lost its route and
  now hears the beacon from farther out heard it only through the widened
  listening after two missed beacons. Such a member now takes the hop count
  of the sync beacon it follows plus one.
- **A member that joined and missed the next sync beacon stays in the
  network.** Its own join can lengthen the superframe, and it learns the new
  length only from a beacon. With the old length its sync slots drift away
  from the beacon, so it went to fault recovery after five superframes and
  joined again. It now listens in every slot it would sleep in from the
  first missed beacon until a beacon arrives. Any other member does the same
  after three missed beacons (`kListenEverywhereThreshold`), two superframes
  before fault recovery. A member that widened its listening rebuilds its
  slot table at the next beacon, so it sleeps again in its unused slots
  (the sync slots it listened in stayed awake until another rebuild).

### Changed
- **The plan of the manager's time on air uses the routing frame a node really builds.** The superframe is sized so that the Network Manager stays within `target_duty_cycle`. The plan booked 10 bytes per other node for the routing table frame, up to 255 bytes, whatever `max_packet_size` was. It now takes the size from `LargestRoutingFrameSize()`: an 11 byte entry per other node and no more than `RoutingFrameEntryBytes()`, the function the sender uses to build the frame. A test builds the frames of networks of 2 to 50 nodes for every preset, with and without a network key, and checks that no frame is larger than the planned one and that the planned time covers the beacon, the frame and the data slots. Superframes of presets with small packets get shorter (10 nodes, 3 hops): `BALANCED` 68.5 s to 62.75 s, `LOW_LATENCY` 34.0 s to 27.0 s, `LONG_RANGE` 724.5 s to 462.0 s, `LARGE_NETWORK` 77.4 s to 76.8 s. `HIGH_THROUGHPUT`, whose 242 byte packet holds an entry for every node, grows from 251.0 s to 253.0 s, and with a network key takes 10 nodes where it took 11. `BALANCED` and `LARGE_NETWORK` are valid at SF10, SF11 and SF12 with their maximum node count, and `BATTERY_SENSOR` at SF12 with a network key takes 50 nodes. A shorter superframe with the same awake slots raises the share of awake slots of an idle leaf: `BALANCED` 11.7 % to 12.7 %, `LOW_LATENCY` 19.1 % to 24.1 %, `LONG_RANGE` 6.8 % to 10.6 %. `min_superframe_slots` brings the longer superframe back. All nodes of a network must run the same release: the superframe length is part of the plan every node computes.
- Routing table entries of nodes with a capability (gateways) take at most
  half of a routing table frame, and at least one place. Before they took
  every place but one, so with two gateways at SF10 (3 entries per frame)
  the rest of the table rotated through a single place. With 15
  destinations at SF10 a table is now advertised in 7 frames with two
  gateways (was 13) and in 6 with three or four (was 12 and 11). Route
  aging follows: with three gateways among 16 nodes at SF10 the route
  timeout is 11.6 minutes (was 23) and a node is removed after 13.6
  minutes (was 25). The price: with more gateways than places, the entry of
  a gateway is repeated every second, third or fourth frame, so the flag of
  a new gateway travels one hop in up to that many superframes. One frame
  per hop was the rule before, two with three or four gateways at SF10.
- A node no longer moves from a path to a longer one of better link
  quality unless the neighbour that offers it reaches the destination
  directly. A node whose only way round a lost link is longer takes it 1.5
  route timeouts after its route expired (it took it at once).
- When the Network Manager a node follows changes, the multi-hop routes
  whose next hop is the old manager become inactive at once (they stayed
  until the route timeout). The node takes another path to these
  destinations without the wait for a longer path.
- An inactive route is no longer re-activated by a longer path advertised
  by another neighbour, and the longer path of its own next hop no longer
  replaces it. The hop count of a route to a node that left no longer
  climbs to `max_hops` before the route is removed.
- A routing table frame carries more entries at the fast spreading factors.
  The frame was sized for a node that reaches its control slot 100 ms late
  and then waits the guard time, which at SF7 left room for 2 entries in a
  250 ms slot. The budget is now 60 ms (`kTxStartLatencyBudgetMs`). Entries
  per frame: `BALANCED` 5 (was 2), `BATTERY_SENSOR` and `LOW_LATENCY` 4
  (was 2), `LARGE_NETWORK` 8 (was 5), `HIGH_THROUGHPUT` 22 (was 19). With
  16 nodes the routes of `BALANCED` are repeated every 3 superframes (was
  8) and time out after 11.6 minutes (was 30.8). Nothing changes where the
  largest packet already limits the frame: `LONG_RANGE`, and SF10 to SF12
  with 51 byte packets (3 entries). A node that reaches its control slot
  later than the budget sends that frame in the next superframe, as before:
  the check before each transmission is unchanged, so no frame ends later
  in its slot than it could before.
- `NetworkPresetConfig::Validate()` uses the same 60 ms when it checks that
  a routing table frame with one entry fits the slot, so it accepts some
  short slots it refused.

## [3.0.0] - 2026-12-24

### BREAKING
- **The sync beacon has a new type and a new layout.** It is type `0x41`
  (was `0x46`), 21 bytes (was 20), and starts with a 3-bit wire version, 5
  layout flags and an 8-bit hash of the shared slot configuration.
  `total_slots` is a 16-bit field, the hop count and `max_hops` share one
  byte and the propagation delay has 3 bytes. Nodes on 2.0.0 and nodes on
  3.0.0 cannot share a network. A 2.0.0 node does not handle type `0x41` and
  never sees a 3.0.0 network. A 3.0.0 node that hears a `0x46` beacon changes
  no state, counts it and reports the network once through
  `SetIncompatibleNetworkCallback()` with reason `kLegacyFormat`. Update all
  nodes of a network together.
- **`max_hops` is at most 15 (was 16).** The beacon carries it in 4 bits.
  `Validate()` refuses 16.
- **Nodes with another slot configuration do not join.** A node whose
  `default_data_slots`, `max_data_slots`, `max_network_nodes`,
  `discovery_slots_per_hop` or `min_superframe_slots` differ from the
  manager's refuses the network before it transmits anything and reports it
  with reason `kConfigHash`. In 2.0.0 such a node joined and the network
  failed later.
- **The reliable prefix is 6 bytes (was 5).** DATA_RELIABLE and acknowledged
  DATA_GROUP payloads carry a `stream_epoch` byte after `msg_seq` (#237). A
  node with the 5-byte prefix does not reject the new one, it reads the
  timestamp and the payload one byte off. The largest reliable payload is
  239 bytes (was 240), and 238 bytes (was 239) for an acknowledged group
  message.
- Resume snapshots use format version 6 and warm-restart snapshots format
  version 2. Both keep the data band order a member followed. A snapshot saved by 2.0.0 is discarded: a member that slept
  rejoins, and a node that restarts starts cold.
- **The ping pong protocol is removed.** It was a point-to-point test
  protocol next to the mesh protocol. Removed names and what to use instead:
  - `LoraMesher::Builder::withPingPongProtocol()`: use
    `withLoRaMeshProtocol()`. A builder without a protocol step now builds a
    LoRaMesh node with the default configuration (it built a ping pong node).
  - `LoraMesher::GetPingPongProtocol()`: use `GetLoRaMeshProtocol()`.
  - `protocols::PingPongProtocol` and its header
    `protocols/ping_pong_protocol.hpp`: send application data with
    `LoraMesher::Send()` and receive it with `SetDataCallback()`.
  - `PingPongProtocolConfig`, `ProtocolConfig::setPingPongConfig()` and
    `ProtocolConfig::getPingPongConfig()`: use `LoRaMeshProtocolConfig`,
    `setLoRaMeshConfig()` and `getLoRaMeshConfig()`. A default
    `ProtocolConfig` now holds a default `LoRaMeshProtocolConfig`.
  - `protocols::ProtocolType::kPingPong`: use `kLoraMesh`. `kLoraMesh` and
    `kCustomProtocol` keep their values 1 and 2, and 0 is reserved.
    `LoraMesher::GetActiveProtocolType()` returns `kLoraMesh` before
    `Start()`.
  - `MessageType::PING` (0x23) and `MessageType::PONG` (0x24),
    `PingPongMessage`, `PingPongHeader` and `PingPongSubtype`: no
    replacement. The type values 0x23 and 0x24 are reserved and are not given
    to another message.
  - `config::TaskConfig::kPingPongProcessStackSize` and
    `kPingPongTimeoutStackSize`: no replacement.
- **The default log level is WARNING (was DEBUG).** A project that relied on
  INFO or DEBUG lines without setting a level now sees warnings and errors
  only. Add `-DLORAMESHER_LOG_LEVEL=1` (INFO) or `=0` (DEBUG) to `build_flags`
  to get them back. The examples set INFO in their `platformio.ini`. The
  periodic `STACK[...]` line has its own switch,
  `LORAMESHER_LOG_STACK_MONITOR`. `Logger::Debug`, `Info`, `Warning` and
  `Error` are variadic functions checked as `printf` formats (were
  templates), so a call whose arguments do not match its format no longer
  compiles with `-Werror=format`.
- **A send without a route is an error.** `Send()` to a destination the
  routing table has no route to returns `kNoRoute` and transmits nothing. It
  used to return success and send one frame with the destination as next hop,
  which reached nobody unless the destination happened to listen.
  `SendReliable()` to such a destination returns a `MessageId` with
  `source == 0`. It used to spend every retry and report `Failed` many
  superframes later. Code that sends right after joining, before the first
  routing update, now gets the error and has to retry: check
  `IsReadyToSend(destination)` first (#221).

These changes keep the frame formats and still need every node of a network
on the same version to work as described:
- Subslot layout (#169): the number of subslots of a sync beacon or discovery
  slot now follows the TX window, and a discovery slot is laid out for a
  JOIN_REQUEST whatever frame a node sends in it. All senders of a slot must
  divide it the same way. With the default radio settings a 2.0.0 node uses 5
  subslots for sync beacons and a 3.0.0 node uses 4, so their transmissions
  can overlap.
- Network Manager election (#166, #167): a 2.0.0 node with the
  `NETWORK_MANAGER` role still announces a priority of up to 127 and can lose
  to an `AUTO` node, and on an exact priority tie a 2.0.0 node never yields.
- Reception quality (#163): a 2.0.0 node still relays the reception quality
  measured by a neighbour, so a 3.0.0 node next to it can still take a
  one-way link for a two-way link.
- Route expiry (#181, #182): a 2.0.0 node keeps advertising a route to a node
  that left, and a 3.0.0 node whose next hop is that node keeps the route
  too.
- Neighbouring networks (#224, #226): a 2.0.0 manager still yields to an
  NM_CLAIM of another network, and a 2.0.0 node still takes the routing table
  of a node of another network and advertises those routes to its own
  network.
- Group frames (#243): a 2.0.0 node still relays a DATA_GROUP frame whose
  destination is not a group address.

Changes that need no matching update of the other nodes: #162, #171, #174,
#175, #177, #179, #188, #189, #193 to #196, #203 to #205, #211, #213, #216,
#228, #233, #235, #239 and #245 act on the node that runs them. For #171, a
node of another implementation that addressed the first hop of a sponsored
join request to the sponsor is answered only through the sponsor's forward.
For #216, give every node of a network the same route timeout.
Of the third round, #186, #197, #218, #219, #221, #230, #231, #232, #238 and
#242 act on the node that runs them. #237 is the reliable prefix change above.

### Changed
Behaviour changes a user can notice:
- **Configurations that are now rejected.** `LoRaMeshProtocolConfig::Validate()`
  returns an error for `default_data_slots = 0`, `max_network_nodes < 2`,
  `max_data_slots < default_data_slots`, a `max_packet_size` below 23 bytes,
  and slot parameters whose full network at the hop limit needs more slots
  than `max_superframe_slots`. These configurations used to be accepted and
  gave a network that carries nothing or that no node can join (#193). See
  `PROTOCOL_SPEC.md` §5.1.
- **The configured route timeout is used.** The value given to the
  `LoRaMeshProtocolConfig` constructor or to `setRouteTimeout()` now sets when
  a route goes inactive, and its node is removed 120 s later. It used to be
  checked and then ignored: every node ran with 180 s and 300 s. The default
  stays 180 s, so only code that sets another value sees a change (#216).
- **A new network sends its first sync beacon at once.** A node that creates
  a network after a discovery timeout sends the first beacon in slot 0 of its
  first superframe. It used to send it one superframe later, so neighbours
  now find the network sooner (#189).
- **The discovery timeout differs at every start.** The jitter added to it is
  drawn from the platform's random source at each discovery start. It used to
  be derived from the node address, so a node waited the same time at every
  start and addresses 1 to 8 got no jitter (#188).
- **A node that falls behind skips the slot.** When the protocol task serves a
  slot after it ended (after `Pause()` and `Resume()`, or after a callback
  that ran past a slot boundary), the node no longer transmits in the slot
  that is current by then. Its frames wait for its next slot (#211).
- **A member leaves after five missed beacons.** A member enters
  `FAULT_RECOVERY` when five superframes in a row have ended without a sync
  beacon, as documented. It used to count the superframe that had just
  started, so it left after four, one superframe early. The wider beacon
  listening starts after two missed beacons and no longer after one (#231).
- **`IsReadyToSend()` waits one superframe after a join.** The neighbours of
  a new member start listening to its data slots at the sync beacon after
  its first routing table message. Until then `IsReadyToSend()` of the new
  member returns `kInvalidState`. It used to report ready while a message
  sent in that superframe was lost. `Send()` and the schedule are unchanged
  (#230).
- **A node that is not admitted stops asking.** A node whose join is
  rejected or never answered used to start the next join round with the next
  beacon, without end, and a full network answered every request. It now
  waits 2 and then 4 superframes between rounds and gives the network up
  after the third. `IsJoinSuspended()` reports it. A `NODE_ONLY` node then
  asks once about every 256 superframes. An `AUTO` node creates a network of
  its own with a new network id. It used to reuse the id of the network that
  refused it (#218).
- **Frames with an invalid address are dropped.** A received frame whose
  source is not a unicast address (`0x0001`–`0x7FFF`) is discarded before any
  handler runs (#194), and a DATA_GROUP frame whose destination is not a
  group address is discarded and not relayed (#243).
- **Networks in range of each other stay apart.** A Network Manager ignores an
  NM_CLAIM that carries another network id, so an election next door no
  longer makes it give up its network (#224). A node that belongs to a
  network discards a ROUTE_TABLE whose sender follows another manager, so the
  nodes of the other network no longer appear in its routing table, its
  control band and its node count (#226).
- **A node switched to `NODE_ONLY` during an election stops running for
  manager.** It used to send its NM_CLAIM and create a network all the same
  (#239).
- `ReliableOptions::timeout_ms` and `GroupSendOptions::window_ms` are capped
  at `INT32_MAX` ms (about 24.8 days). A larger value used to make the send
  fail within a few timer runs (#235).
- The state store is erased at every start, also when `Load()` returns no
  snapshot. An `IStateStore` of the application therefore gets a `Clear()`
  call at each start (#196).
- `JoinRequestMessage::Create` and `JoinResponseMessage::Create` return
  `std::nullopt` for extra info above 249 and 246 bytes (#245).
- The default of `max_hops` is 5 everywhere. A member default of 10 that no
  constructor used is gone, and `LoRaMeshProtocolConfig::kDefaultMaxHops`
  names the value. The manager refuses a join that reached it over more hops
  than `max_hops`. Every node of a network needs the same value. See the
  README section "Network depth" and `PROTOCOL_SPEC.md` (#232).

Other changes:
- The sync beacon announces the superframe size in 16 bits: the beacon grows
  from 20 to 21 bytes and a superframe can hold up to 512 slots (was 255).
  A Network Manager whose duty cycle, sleep fraction or active bands need
  more than 255 slots now announces the longer superframe. A node discards a
  beacon that announces more slots than it can schedule.
- The slot table takes 3 kB of RAM (was 1.5 kB). The saved state of a member
  that deep-sleeps takes 5 bytes per slot, so a superframe near 512 slots may
  not fit an `RtcStateStore` (4096 bytes); the node then does not deep-sleep.
- `INetworkService::NetworkConfig` keeps the slot limits in its `slots` member
  (a `SlotConfig`): `default_data_slots`, `max_data_slots`,
  `max_network_nodes`, `churn_margin_slots`, `target_duty_cycle` and
  `min_sleep_fraction` moved there.
- `max_network_nodes` counts the Network Manager: a manager admits
  `max_network_nodes - 1` members (49 with the default of 50).
- `SendBroadcast` returns `kInvalidParameter` for a payload whose frame would
  exceed `max_packet_size`. It used to accept the payload and never send it.
- A route is kept alive only by its own next hop. A route to a node that left
  times out after `route_timeout_ms`, and a longer path through the same next
  hop is taken up only after that timeout. See `PROTOCOL_SPEC.md` §4.
- The examples print with `Serial.printf` and no longer include `<iostream>`.
  Together with the other changes of this release, `simple_example` for
  `ttgo-lora32-v1` uses 571,183 bytes of flash (was 794,200) and 24,368
  bytes of static RAM (was 31,504).
  The printed text is the same, and counts are always printed in decimal.
- The slot table dump (`SlotTable[...]`, DEBUG) is written as one log line
  per row (was one multi-line message).

### Added
- `SlotConfig` holds every parameter that shapes the superframe in one place.
  `LoRaMeshProtocolConfig::getSlotConfig()` / `setSlotConfig()` read and
  replace it as a whole; the existing setters keep working. New parameters:
  `discovery_slots_per_hop`, `min_superframe_slots` and
  `max_superframe_slots`. All nodes of a network must use the same values.
  See `PROTOCOL_SPEC.md` §5.1.
- Build flag `LORAMESHER_MAX_SLOTS` (default 512) sets the largest superframe
  a node can schedule.
- `Configure` warns when the state a deep-sleeping member saves can outgrow
  the state store. The largest size is `747 + 5 × superframe slots + 66 ×
  nodes` bytes, so the 4096 bytes of an `RtcStateStore` hold 33 nodes at 223
  slots and 11 nodes at 512 slots, fewer than documented before. The warning
  gives both sizes and the number of nodes that always fits.
  `LoRaMeshProtocol::CheckResumeStateCapacity()`,
  `ResumeSnapshotCodec::WorstCaseSize()` and `IStateStore::Capacity()` give
  the same figures to the application. The blob format is unchanged (#197).
- Duty cycle ledger. Every node adds up the time on air of the frames it
  sends over a sliding window (one hour by default) and compares it with a
  limit (1 % by default). `LoraMesher::GetDutyCycleStatus()`,
  `GetAirtimeUsedMs()` and `GetTimeUntilFrameAllowed()` read it, and
  `Builder::withDutyCycleLimit()` sets the limit and the window. The ledger
  reports only: no transmission is delayed or refused. It uses about 300 bytes
  of RAM and no heap. `airtime::CalculateTimeOnAirUs()` gives the time on air
  in microseconds. See `PROTOCOL_SPEC.md` §9.5.
- Silent window accessor: `LoraMesher::GetNextSilentWindow(airtime_ms,
  guard_ms, network_wide_only)` reports the next run of SLEEP slots of this
  node, the sleep band included, as a start time and a length.
  `IsSilentWindowValid()` and `GetSilentWindowGeneration()` tell whether an
  earlier answer still holds after a slot table rebuild. The mesh schedule
  and the frames on the air are unchanged. `examples/gateway_uplink` uses it
  to forward mesh data to a second link, which is a stub: the library has no
  driver for a second radio. See `PROTOCOL_SPEC.md` §5.10.5.
- `LoraMesher::IsJoinSuspended()` tells that the node gave up a network
  that did not admit it (#218).
- Network presets: `NetworkPresetConfig::Create(NetworkPreset, radio)` returns
  a radio and a protocol configuration for one kind of network (`BALANCED`,
  `BATTERY_SENSOR`, `LOW_LATENCY`, `HIGH_THROUGHPUT`, `LONG_RANGE`,
  `LARGE_NETWORK`). `Validate()` refuses a combination that cannot keep its
  duty cycle or that leaves its sub-band of the 863 to 870 MHz band, and
  `Estimate()` gives the superframe, delay, capacity and radio time for a
  network size. See `README.md` "Network presets" and
  `examples/preset_example`.
- Experimental, off by default: an interleaved order of the data band.
  `SlotConfig::data_band_order = DataBandOrder::INTERLEAVED` (or
  `setDataBandOrder()`) gives the data slots in the order `0 3 1 2 2 1 3 0`
  where the default gives `0 0 1 1 2 2 3 3` (4 nodes, 2 slots each), so a
  packet towards the manager crosses several hops in one superframe. In the
  simulator the uplink over 4 hops takes 27.7 slots on average (was 143.7)
  and the downlink 1 slot more. The manager announces its order in layout
  flag 0 of the sync beacon and every member lays its data band out in the
  announced order, whatever it is configured with. See `PROTOCOL_SPEC.md`
  §5.1.
- `SetIncompatibleNetworkCallback()` and `GetIncompatibleBeaconCount()`: a
  node reports once per network, and counts, the sync beacons it refuses
  because of their type, size, wire version, layout flags or configuration
  hash.
- `GetDataBandOrderInUse()`: the order of the data band a node lays its slot
  table out in.

### Fixed
- A reliable message whose 8-bit sequence came round is no longer
  acknowledged and then dropped as a duplicate. This happened to a group
  member after the sender had sent 225 to 256 acknowledged messages to other
  groups, and to any destination that missed that many reliable messages of
  one sender. The sender was told `Delivered` and the application got
  nothing. A receiver now starts a sender's stream afresh when the frame was
  sent more than twice the largest retransmission timeout after the newest
  frame it knows, and a node that has joined a group follows the sequences
  of every acknowledged group message it hears from that sender. No frame
  changes. With a timeout override or group window that spaces attempts
  further apart than that, a late attempt can be delivered twice (#186).
- Reliable messages of a sender that restarted are no longer acknowledged
  and dropped when their sequence falls in the window the destination
  remembers (#237). Every reliable message carries the stream epoch of its
  sender, and a destination that sees another epoch starts that sender's
  stream anew. A warm restart takes the stored epoch plus one. A cold start
  draws its epoch, so it still repeats the previous one about once in 256
  restarts. See `PROTOCOL_SPEC.md` 3.2.6.
- A broadcast, group or forwarded data message is no longer dropped as a
  duplicate when its sender's 8-bit sequence comes back to a number a
  neighbour cached long ago (#238). Each entry of the duplicate cache keeps
  the time it was recorded and counts for `initial TTL × queue depth ×
  superframe` only (100 superframes with the defaults), the longest time a
  copy can still arrive. A sender that uses 256 numbers faster than that is
  not covered. The cache takes 256 bytes (was 128) and a resume snapshot up
  to 128 bytes more. No frame changes. See `PROTOCOL_SPEC.md` 3.2.6.
- A sync beacon announcing a slot duration of 0 ms is discarded. It used to
  stop the node with a division by zero (#162).
- A node no longer advertises the reception quality measured by a neighbour,
  so the other end of a one-way link detects it (#163).
- Routes to a node that left the network expire. Mentions by other neighbours
  no longer keep them alive (#181), and routes to it that loop between the
  remaining nodes die out (#182).
- Two managers of one network: a Network Manager that hears a sync beacon of
  its own network naming another manager with a lower address stops its
  beacons and joins that manager. It used to ignore the beacon, and the
  network stayed split. Two managers that send their beacons at the same
  instant still do not find each other (#242).
- A node that lost its manager and hears a sync beacon before its election
  starts joins the manager named in that beacon. It used to cancel the
  election and restart discovery, which for a node with the
  `NETWORK_MANAGER` role meant creating a second network next to the one it
  had just heard (#242).
- Network Manager election: two claims with the same priority are ordered by
  address, so exactly one node yields (#166).
- Network Manager election: a node with the `NETWORK_MANAGER` role always
  outranks an `AUTO` node (#167).
- A manager answers only join requests addressed to it, a node that left the
  manager role no longer answers them, and a joiner accepts a join response
  only from the manager it is joining (#171).
- A manager no longer admits a node for which no control slot index is left
  (#174).
- A repeated join request, a re-join and a pending join are each counted once
  against the node and slot limits, so joins near the limits are no longer
  rejected by mistake (#175).
- A manager stores for a joining node the number of data slots its join
  response granted. When the request asked for more than was left, the
  manager kept the requested number and its slot table differed from the
  one of the member (#219).
- The subslot count follows the TX window, so a transmission ends before the
  guard of the next subslot. A message longer than the window uses only the
  subslots in which it still ends inside the slot (#169).
- The superframe schedule, beacon synchronisation, the sync beacon rate limit
  and the join timeout keep working when the 32-bit millisecond counter wraps
  after 49.7 days (#177).
- A queued frame that can never fit a slot of the network is dropped with a
  warning. It used to be queued again at every slot (#179).
- `pio run -e esp32` links: the environment builds the simple example with
  the library (#173).
- A node no longer warm-restarts from a snapshot of an earlier run. After a
  watchdog, panic or reset-pin restart `RtcStateStore::Load()` returns
  nothing and left the blob in RTC memory, and a later software reset loaded
  it (#196).
- A warm restart snapshot with a node address or a reservation in the group
  range is refused, and a manager leaves such an address out of the snapshot
  it saves (#195).
- A broadcast from a non-unicast source no longer blocks deep sleep. Its entry
  in the duplicate cache made the resume snapshot fail to encode until 32
  newer broadcasts had pushed it out (#194).
- When a direct neighbour times out, the routes through it go inactive in the
  same pass, also a route refreshed after the neighbour was last heard, such
  as the route to the manager (#203).
- A full routing table evicts the node seen longest ago also after the
  millisecond counter wraps, and never the neighbour whose routing table it
  is processing (#204).
- With room for a single entry per routing broadcast, routes that carry
  capabilities are broadcast again. They share one rotation with the other
  routes (#205).
- The protocol task handles every queued radio event on each turn. After one
  dropped notification every received frame used to be handled only when the
  next frame arrived (#213).
- A message put back because it did not fit the rest of the slot is kept when
  the queue filled up in the meantime. It used to be freed (#233).
- A sponsor listens to the data slots of the node it sponsored from the first
  superframe in which that node owns them. It used to sleep through them for
  one superframe (#228).
- A join message whose extra info does not fit the one-byte payload size is
  refused at creation. The size byte used to wrap and `ToBaseMessage()` wrote
  past its buffer or returned a cut payload (#245).
- A `NETWORK_MANAGER` role node no longer serves, as manager, the slot 0
  transition its discovery superframe had queued at `Start()`. Queued slot
  transitions of a superframe that was restarted are dropped (#189).

### Performance
- The handler of a slot transition reads the entry of the current slot from
  its position in the slot table. It used to walk the whole table at every
  slot.
- Processing a routing table message looks the sender up once (was three
  times) and writes `last_seen` once per entry.
- `NetworkNodeRoute` is 68 bytes (was 76): its members are ordered by
  alignment. This is 8 bytes less per known node in the routing table and in
  every copy of it. The wire format and the saved state do not change.
- The logger tests the run-time level before it formats a line or takes its
  lock, and its lock is a mutex with priority inheritance on ESP32. A line
  below the level costs a compare and a return.
- The `RTENTRY` line and the slot table dump are built in a stack buffer and
  only when DEBUG is on. They used to allocate at every level.

### Internal
- `DistanceVectorRoutingTable::ProcessRoutingTableMessage` and `UpdateRoute`
  are split into named steps that share one implementation of the route
  update rules. A replay test pins the state and the log of the routing table
  over three recorded streams of 6000 operations.
- A resume snapshot whose slot table is out of order is rejected. The
  firmware never writes one.
- The payload limits in `PROTOCOL_SPEC.md` are corrected to 245 bytes (DATA,
  DATA_BROADCAST) and 244 (DATA_GROUP).
- `PROTOCOL_SPEC.md` §2 describes the seven states and the transitions the
  code takes, the NM election included. It listed six states and three
  transitions that never happen.
- `PROTOCOL_SPEC.md` corrections: the air time table of §9.3 is recomputed
  from `airtime::CalculateTimeOnAirMs` and pinned by a test (the old values
  were about half the real ones), the frame has no checksum and no length
  prefix of its own, the sync beacon `payload_size` is the size of its
  fields.
- `MessageQueueService::RequeueMessage()` puts a message taken with
  `ExtractMessageOfType()` back whatever the queue size.
- Every `LOG_*` call is checked by the compiler as a `printf` format, and
  the native test environments and `pio run -e esp32` treat a mismatch as an
  error.
- Test programs end with a non-zero exit code when a case fails. They used
  to end with 0 whatever happened.
- `scripts/lmtest.sh` runs the suites in three tiers (smoke, fast, full),
  builds each suite once and runs the programs in parallel. `CLAUDE.md` and
  the contributor guide say which tier to run when.
- The mock RTOS hands every task thread its own task record. A task created
  right after another one ended could find the record of the ended task.
- The workflows build `examples/gateway_uplink` and `examples/preset_example`
  with the other examples.
- The library compiles with GCC 8.4, the compiler of PlatformIO platform
  `espressif32@6.5.0` (Arduino core 2.0.14). `SlotConfig::operator==`
  compares its members one by one, because that compiler has no defaulted
  comparison operators. `examples/simple_example` is built with that
  platform and with the pinned `espressif32@8.0.0`.

## [2.0.0] - 2026-12-10

The on-air protocol changes: every node of a network must run 2.x.
Upgrading from `1.x`? See [MIGRATION.md](MIGRATION.md).

### Added
- Reliable (acknowledged) unicast: `SendReliable(dst, data, ReliableOptions)`
  returns a `MessageId`, and `SetDeliveryCallback(...)` reports each message
  as delivered (with round-trip time) or failed. Retransmission timeouts adapt
  to the measured round-trip time per destination.
- Group multicast: `JoinGroup` / `LeaveGroup` / `IsMemberOfGroup` /
  `GetGroups` and `SendGroup(group, data, GroupSendOptions)`. An acknowledged
  group send reports every responder and closes with the responder count.
  `GroupSendOptions::max_retries` re-floods the message inside the ACK window.
  The window follows the network depth by default, and `window_ms` sets a
  fixed one.
- `SetDataCallbackEx(const ReceivedData&)` reports each received message
  with its destination, sender sequence number and hops travelled.
- `LoraMesher::GetSuperframeDuration()` and `LoraMesher::GetNetworkId()`.
- Warm restart across OTA reboots and deep sleep: `Builder::withStateStore()`
  and `LoraMesher::SaveState()` keep a small snapshot in an `IStateStore`
  (`RtcStateStore`, `NvsStateStore` or `MemoryStateStore`). A restarted
  manager resumes its network under the same id and hands members their old
  control slots. See `PROTOCOL_SPEC.md` §6.5.
- Member deep sleep without rejoining: with `Builder::withDeepSleep()` and an
  `RtcStateStore`, a member deep-sleeps through long SLEEP runs and resumes
  its membership after the reboot, without discovery or joining. A late
  wake-up falls back to a warm restart. Open reliable messages and group
  acknowledgement windows are saved and continue after the wake-up. Register
  the delivery callback before `Start()`. See `PROTOCOL_SPEC.md` §5.8.4.
- Sleep-clock calibration: members learn the error of their RTC sleep clock
  from the beacons and correct it, for light and deep sleep separately
  (`DeepSleepPolicy::clock_drift_ppm` / `calibrated_drift_ppm`).
- Routing-table broadcasts are sliced across superframes, so large tables fit
  in high-SF packets.
- `max_data_slots` configuration: the data-slot budget is separate from the
  node-count cap.
- SX1278 and SX1268 radios in the radio factory.
- `IRoutingTable::SetMaxHops()`: routes are accepted up to the configured
  `max_hops` (at most 16, was 10). Custom routing tables must implement it.
- `examples/reliable_example` and `examples/group_example`. The battery
  example has an `ENABLE_DEEP_SLEEP` option.

### Changed
- Requires RadioLib 7.7.1 or newer; all package manifests pin the same
  version.
- The examples and the `esp32` environment pin `platform = espressif32@8.0.0`
  (Arduino core 3.3.12). The README names the tested versions, and a monthly CI
  job builds the examples against the latest platform and RadioLib releases.
- Wire format: new message types `DATA_RELIABLE`, `DATA_GROUP` and `ACK`;
  see `PROTOCOL_SPEC.md` §3.2.6 and §7.2.
- TDMA data slots are assigned by control-slot index, and `ROUTE_TABLE`
  headers carry the sender's control-slot index (6 → 7 bytes).
- `battery_level` is removed from `JOIN_REQUEST` and `NM_CLAIM` (and from
  `JoinRequestMessage::Create()` / `NMClaimMessage::Create()`).
- `default_data_slots` defaults to 2 (was 1) and must be the same on every
  node; `max_data_slots` defaults to 100.
- `max_packet_size` is capped to the physical limit of the spreading factor,
  and subslots are sized from time-on-air.
- A node address must be unicast (`0x0001`–`0x7FFF`, or 0 to auto-assign).
  `LoRaMeshProtocolConfig::Validate()` rejects group and broadcast addresses,
  and addresses generated from the hardware ID have the top bit cleared.
- Sync-beacon subslots are assigned by address hash: `SubslotConfig` defaults
  to `ADDRESS_HASH` (was `ADDRESS_MODULO`), and
  `SubslotAssignment::HOP_BASED` is removed.
- `GetSlotTable()` returns a `std::vector<SlotAllocation>` snapshot instead of
  a `std::span` into the live table. `LoRaMeshProtocol::GetNetworkNodes()`
  returns a snapshot copy, and `GetNetworkNodesCopy()` is removed.
- `RadioType::kSx1268` is inserted before `kMockRadio`, shifting
  `kMockRadio`'s numeric value.
- `RTOS::CreateTask()` takes the stack size in bytes on every FreeRTOS port.
- The interfaces `IJoinService`, `INetworkDiscoveryService` and
  `ISlotManagementService` are removed (they had no implementation).
- Light sleep: the MCU sleeps once through each run of SLEEP slots and wakes
  `wake_up_guard_ms` before the next active slot. `PrepareSleepCallback` runs
  once per run, and `SleepContext::sleep_duration_ms` is the length of the
  whole sleep. The default wake-up guard is 20 ms (was 100 ms). Nodes do not
  sleep before they have joined and settled.
- Stopping the protocol abandons pending reliable messages and reports each
  one through the delivery callback.
- Route-update callbacks run while the routing table is locked and must not
  call back into the routing table or the network service.
- Route aging spans at least three routing-broadcast rotations.
- Joining: requests go in a random discovery slot and back off 0–3
  superframes when unanswered. The join timeout is 13 superframes (was 3).
- Cross-network Network Manager merge is disabled, so `NodeRole::AUTO` is not
  safe to deploy: losing the manager can split the mesh into networks that
  never merge again. Configure one `NETWORK_MANAGER` and `NODE_ONLY` on the
  other nodes. `AUTO` stays the default for compatibility and `Start()` logs a
  warning.

### Fixed
- `Stop()`/`Start()` restart the protocol (#112): a restart no longer crashes
  in `vTaskResume` or deadlocks, and both calls are idempotent.
  `LoraMesher::Start()` returns the protocol's error when it fails to start.
  The packet sequence counter survives a restart.
- The link-layer sequence counter starts at a random value on a cold start,
  so the first messages of a restarted node are no longer dropped as
  duplicates.
- ESP32 light sleep: protocol time comes from `esp_timer`, which keeps
  counting during light sleep, so slot timing no longer falls behind after
  every sleep. The first active slot after a sleep is handled late instead of
  skipped.
- `GetTimeUntilNextDataSlot()` returns the time until the TX data slot comes
  round again when that slot has already passed in the current superframe. It
  returned one full superframe.
- ESP32 task stacks: sizes were divided by 4 for an API that takes bytes, so
  tasks ran with a quarter of the configured stack. The protocol task now has
  6 KB and the radio event task 4 KB.
- Thread safety: send APIs are safe to call from the application thread, and
  the routing table, slot table and protocol state are synchronized with the
  protocol task.
- Network Manager election: two candidates no longer claim together and both
  become manager, a manager that resets is heard again before a successor is
  elected, and election timers stay correct across the 32-bit tick wrap.
- Network formation: nodes that start joining together no longer collide in
  lockstep, so dense networks form at SF10–SF12.
- Join responses carry the network id; they carried the manager's address.
- Routing: route flapping on marginal links is damped, gateways stay
  reachable for far nodes at SF12, and a node keeps listening in the data
  slots of any node it heard directly in the last 3 superframes.
- TDMA slots: corrupted slot values no longer collapse the network, the slot
  table is rebuilt when a control-slot index changes, and sync beacons with an
  impossible schedule are discarded.
- Radio: the receiver stays on for the whole listening slot, time-on-air is
  correct at high SF (LDRO), and the SX1268 defaults to 433 MHz.
- Builds on espressif32 8.x (Arduino core 3.x) no longer stop in
  `scripts/extra_script.py` or warn about the deprecated `rtc.h` header.
- `examples/battery_optimized_example`: sends are paced with a `millis()`
  deadline (a `delay()` stands still while the MCU light-sleeps), and the LoRa
  power rail stays on during sleep.

### Thanks
- @bhcuong2008 for the Stop/Start report and the first fix idea (#112), and
  the SX1278 report (#108).
- @mitra42 for the light sleep report (#153) and #123.
- @anishbhondwe for the SPI host fix (#120).
- @antony66 for #124 and @94xhn for #118.
- @felixfreitag for the Discord community.

## [1.0.0] - 2026-05-15

Complete rewrite of LoRaMesher. The public API, configuration model, and wire
protocol have all changed and are not compatible with the `0.0.x` line.

- Upgrading from `0.0.11-alpha`? See [MIGRATION.md](MIGRATION.md).
- Protocol-level details (state machine, message formats, TDMA superframe,
  routing, NM election) live in [PROTOCOL_SPEC.md](PROTOCOL_SPEC.md).

### Added
- Builder-based initialization: `LoraMesher::Builder()...Build()` returning a
  `std::unique_ptr<LoraMesher>` (no more singleton).
- Callback-based receive API: `SetDataCallback(...)` replaces the
  task-handle + queue-poll pattern.
- TDMA-aware send timing helpers: `GetTimeUntilNextDataSlot()`,
  `GetDataSlotsPerSuperframe()`, `IsReadyToSend()` / `IsReadyToSend(dst)`.
- Capability discovery: `SetNodeCapabilities()`, `GetNodeCapabilities()`,
  `GetClosestGateway()`, `GetClosestNodeByCapability()`.
- Routing and network introspection: `GetRoutingTable()`, `GetNetworkStatus()`,
  `GetTxQueueSize()`, `GetRxQueueSize()`.
- Composed configuration objects: `PinConfig`, `RadioConfig`,
  `LoRaMeshProtocolConfig` — sensible defaults, override per-field.
- Documented board presets in `README.md` (TTGO T-Beam, T3 S3, Heltec V1/V3).
- Native desktop test harness via PlatformIO `test_native`, GoogleTest, and
  hardware mocks; ASAN/UBSAN, TSAN, LLVM coverage, and XRay profiling
  environments.
- Runtime role changes via `SetNodeRole(...)` (NODE_ONLY / AUTO /
  NETWORK_MANAGER) with safe transitions.
- `[[nodiscard]] Result` return type for fallible operations.
- Hardware-derived address helper `LoraMesher::GenerateAddressFromHardware()`.

### Changed
- Public header: `#include "LoraMesher.h"` → `#include "loramesher.hpp"`,
  symbols live under `namespace loramesher`.
- Lifecycle: single-phase `Build()` + `Start()` (was two-phase
  `LoraMesherConfig` + `begin()` + `start()`).
- Send API now returns `Result` instead of `void`; failures are no longer
  silent. Method renamed: `createPacketAndSend(...)` → `Send(dst, vector)` and
  new `SendBroadcast(...)`.
- Default `max_packet_size` is auto-derived from the active spreading factor
  and bandwidth; an explicit `setMaxPacketSize()` is preserved with a warning
  if it exceeds the SF-safe cap.
- `LoraModules` enum → `RadioType` enum (`kSx1276`, `kSx1262`, `kSx1278`, …).
- Build system: PlatformIO + CMake desktop targets; Conventional Commits
  enforced in CI; coverage and format checks gate PRs.

### Removed
- Singleton accessor `LoraMesher::getInstance()`.
- Task-handle-based receive: `setReceiveAppDataTaskHandle(...)`,
  `ulTaskNotifyTake`, `getReceivedQueueSize()`, `getNextAppPacket<T>()`.
- Manual packet lifetime management: `deletePacket(packet)` (now automatic).
- `standby()` / resume cycle — use `Stop()` and rebuild a new instance.
- `LoraMesher::LoraMesherConfig` flat configuration struct.
- Templated `AppPacket<T>` user-payload type — payloads are
  `std::vector<uint8_t>`; serialize your own types on top.

### Protocol
The 1.0.0 wire protocol is incompatible with `0.0.x`. Key changes:
distance-vector routing with link-quality metrics, TDMA superframe with
slot allocation, sponsor-based join, distributed NM election with
network-merge handling, and capability advertisement. A whole network
must be upgraded together. See [PROTOCOL_SPEC.md](PROTOCOL_SPEC.md).

## [0.0.11-alpha] - 2025-11-01

Final release of the pre-rewrite line. Tagged as `v0.0.11-legacy` for
reference; no further updates planned. Users on `0.0.x` should follow
[MIGRATION.md](MIGRATION.md) to move to `1.0.0`.

[Unreleased]: https://github.com/LoRaMesher/LoRaMesher/compare/v3.0.0...HEAD
[3.0.0]: https://github.com/LoRaMesher/LoRaMesher/compare/v2.0.0...v3.0.0
[2.0.0]: https://github.com/LoRaMesher/LoRaMesher/compare/v1.0.0...v2.0.0
[1.0.0]: https://github.com/LoRaMesher/LoRaMesher/releases/tag/v1.0.0
[0.0.11-alpha]: https://github.com/LoRaMesher/LoRaMesher/releases/tag/v0.0.11-legacy
