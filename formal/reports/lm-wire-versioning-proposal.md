# Wire versioning for LoRaMesher, and the cost of a bigger sync beacon

Date: 2026-12-23. Design proposal. No C++ was changed.

Sources read: the branch of PR 161 (`feat/slot-config`), `main` at 6f8ef0a, the Lean model in this folder, and the security specification of branch `docs/security-spec` ([SECURITY_SPEC.md](https://github.com/LoRaMesher/LoRaMesher/blob/docs/security-spec/docs/security/SECURITY_SPEC.md)). File paths in code format are paths on the PR 161 branch.

Numbers: "computed" means computed with the Semtech formula in [beacon_cost.py](beacon_cost.py). "Lean" means taken from the Lean model. "Estimated" means my estimate.

## 1. Summary

1. A 2.0.0 node cannot share a network with any later beacon format. It has no version field and it misreads a longer beacon. The break at PR 161 is unavoidable. Versioning protects the changes that come after it.
2. Recommended: option B. A 3-bit `wire_version`, 5 critical `layout_flags` and an 8-bit `config_hash` in the sync beacon, plus the rule "one type code, one layout, for ever". A node that meets a version, flag or hash it does not speak stays silent, does not join and reports a clear error.
3. The new beacon gets a new type code (0x41, unused today). 2.0.0 nodes then drop it as unknown. New nodes recognise the old 0x46 beacon and report "legacy network on this channel". The break becomes clean in both directions at zero bytes.
4. The beacon stays at 21 bytes, the size of PR 161. The two new bytes are paid by a 3-byte `propagation_delay_ms` and by packing `hop_count` and `max_hops` in one byte. Airtime, subslots and manager duty cycle are the same as PR 161 at SF7, SF9, SF10 and SF12.
5. True coexistence of two schedule formats in one network (option C) is possible later on the same fields. It needs firmware that carries two generations. Leave it out now. The election `term` byte is left out too: it would be byte 22 and costs one airtime step at SF9.

## 2. How other protocols do it

| Protocol | What it does | Source |
|---|---|---|
| LoRaWAN | Two `Major` bits in the first byte of every frame (MHDR). Only value 00 ("LoRaWAN R1") exists. The minor version is negotiated once after join: the device sends `RekeyInd` with its minor version, the server answers `RekeyConf` with the version it will use. One bit of the Join-accept (`OptNeg`) says whether the server speaks 1.0 or 1.1. The device then falls back to 1.0 behaviour. Rule for reserved bits: "RFU bits SHALL be set to zero by the transmitter of the message and SHALL be ignored by the receiver". | Confirmed in the 1.1 specification, lines 332, 1178, 1585: https://lora-alliance.org/wp-content/uploads/2020/11/lorawantm_specification_-v1.1.pdf |
| Meshtastic | The 16-byte radio header has no version field. It carries a one-byte channel hash that tells the receiver which key to try. The payload is an encrypted protobuf, and protobuf lets old nodes skip unknown fields. | Confirmed: https://meshtastic.org/docs/overview/mesh-algo/ |
| Meshtastic, incompatible change | The move from 1.2 to 2.0 was a flag day. Old and new nodes could not talk and every node had to be reflashed. | From memory. I could not confirm it (the release post returned 404). |
| IEEE 802.15.4 | A 2-bit Frame Version in the frame control field of every frame. TSCH networks use value 0b10. A receiver drops a frame version it does not support. | Value 0b10 confirmed in RFC 8180 section 4.5.1: https://www.rfc-editor.org/rfc/rfc8180.html. The drop rule is from memory. |
| 6TiSCH minimal (TDMA mesh) | The Enhanced Beacon announces the schedule itself in information elements: ASN and join metric, timeslot template id, channel hopping, slotframe size and links. Joining nodes learn the schedule from the beacon. A joined node ignores later beacons that try to change these parameters. Information elements are type-length-value, so unknown ones can be skipped. | Confirmed, RFC 8180 sections 4, 4.1, 4.5.2, 6.1: https://www.rfc-editor.org/rfc/rfc8180.html |
| RPL | The root announces a Mode of Operation. A node that cannot honour it may join only as a leaf: it never routes. Unknown options are skipped ("MUST silently ignore the unrecognized option and continue"). The configuration option is passed down unchanged ("Nodes other than the DODAG root MUST NOT modify this information"). Reserved fields: zero on send, ignored on receive. | Confirmed, RFC 6550 sections 6.1, 6.3.1, 6.7.1, 6.7.6: https://www.rfc-editor.org/rfc/rfc6550.html |
| OLSR | A node that does not know a message type still forwards it with the default forwarding algorithm. New message types can be added and old nodes keep relaying them. | Confirmed, RFC 3626 sections 3.4 and 3.4.2: https://www.rfc-editor.org/rfc/rfc3626.html |
| Zigbee | The beacon payload carries a protocol id, a stack profile and a protocol version. A device joins only a network whose profile it supports. | From memory. I could not confirm it. |
| Thread | The beacon carries a protocol id and version. Each node sends its version in a Version TLV during attach. Network-wide parameter changes are sent as a pending dataset with a delay timer, so all nodes switch at the same moment. | From memory. I could not confirm it. |
| Bluetooth Mesh | The network PDU has no version field. One bit (IVI) and a 7-bit key hint (NID) select the key and IV index. During an IV update or key refresh, nodes accept the old and the new value for a while. Optional features and supported models are discovered by reading the Composition Data of a node. | From memory. I could not confirm it. |
| WirelessHART | The network manager computes all superframes and links and writes them to each device. Advertisement frames carry the slot number and join links. | From memory. I could not confirm it. |

### The recurring patterns and their price on LoRa

Airtime figures are computed, 125 kHz, CR 4/5, relative to the 21-byte beacon of PR 161.

| Pattern | Bytes | Airtime | What it buys |
|---|---|---|---|
| Reserved bits, "zero on send, ignore on receive" | 0 | 0 | Room for options that old nodes may safely ignore. Useless for anything that changes the schedule. |
| Small major version, "drop if unknown" | 2 or 3 bits. 1 byte if no spare bits exist. | In every frame: 1 byte on each frame. In the beacon only: see section 7. | A node never misreads a frame of another generation. This is the property 2.0.0 lacks. |
| Minor version or capability flags told at join | 1 byte in a rare frame, or spare bits in a frame that is sent anyway | About 0 | The manager knows what every member can do. Needed for a rolling upgrade. |
| Type-length-value extensions | 2 bytes of overhead per extension | At SF9 the beacon has 0 free bytes, so every extension costs 20.5 ms | Old nodes skip new fields. Old relays must still copy them. |
| Schedule announced in the beacon (6TiSCH) | Several bytes | One or two airtime steps | Members cannot be configured wrongly. |
| Configuration hash in the beacon | 1 byte for 8 bits | See section 7 | Detects a wrong configuration before the node transmits. |
| A separate network per generation (network id, key, LoRa sync word, frequency) | 0 | 0 | Two generations live side by side as two networks. They do not exchange data. |
| Flag day | 0 | 0 | Nothing on the wire. Costs a site visit or an OTA of every node, and downtime. |

Two lessons apply to LoRaMesher. First, protocols with a computed schedule (6TiSCH, WirelessHART) never mix two schedule formats. One node announces the schedule and the others follow or stay out. Second, the cheap and safe properties are "detect and refuse" and "ignore optional things". True mixing is always limited to things that old nodes can skip.

## 3. What happens today between a 2.0.0 node and a PR 161 node

Frames are little-endian. The base header is 6 bytes: destination 2, source 2, type 1, payload_size 1.

### 3.1 A 2.0.0 node receives the 21-byte beacon: it misreads it

1. [base_message.cpp line 101 to 121](../../src/types/messages/base_message.cpp), `BaseMessage::CreateFromSerialized`: reads the header and then `payload_size` bytes (15). No length is rejected.
2. [network_service.cpp line 1201](../../src/protocols/lora_mesh/services/network_service.cpp): type 0x46 goes to `ProcessSyncBeacon`.
3. [sync_beacon_message.cpp line 91](../../src/types/messages/loramesher/sync_beacon_message.cpp): the check is `payload.size() < 14`. 15 passes.
4. Line 100 of the same file reads `total_slots` as one byte. Every later field is read one byte too early. The last byte is ignored.
5. [network_service.cpp line 3098 to 3105](../../src/protocols/lora_mesh/services/network_service.cpp), `IsPlausibleSyncBeacon`: the value it takes for `max_hops` is the top byte of the delay, which is 0. The check passes for every real beacon.

Worked example. A new manager 0x1234 sends: network 0xBEEF, 198 slots, slot 500 ms, hop 0, delay 50 ms, max_hops 2, node_count 10. Payload bytes: `EF BE C6 00 F4 01 34 12 00 32 00 00 00 02 0A`.

| Field | Sent | Read by 2.0.0 |
|---|---|---|
| network_id | 0xBEEF | 0xBEEF |
| total_slots | 198 | 198 (low byte only. 300 slots would read as 44) |
| slot_duration_ms | 500 | 62464 |
| network_manager | 0x1234 | 0x3401 |
| hop_count | 0 | 18 |
| propagation_delay_ms | 50 | 12800 |
| max_hops | 2 | 0 |
| node_count | 10 | 2 |

What the 2.0.0 node then does:
- It adopts the wrong slot duration and slot count ([network_service.cpp line 1630](../../src/protocols/lora_mesh/services/network_service.cpp)) and a wrong time base (line 1562).
- In DISCOVERY it picks the sender as sponsor (line 3339) and starts joining manager 0x3401 (line 3355). The source address comes from the base header, so the sponsor is real.
- JOIN_REQUEST did not change in PR 161. The sponsor forwards it to the real manager (line 1880). I expect the manager to accept it, because nothing in the request tells the versions apart. I did not run this.
- Result: a member with a wrong schedule that transmits at wrong times inside the new network. No crash, no error to the application.

The CHANGELOG of PR 161 already says "A node on 2.0.0 does not reject the new beacon, it misreads it" (`CHANGELOG.md`). The trace confirms it and shows that the node can also get into the network.

### 3.2 A PR 161 node receives the 20-byte beacon: clean drop

1. `src/types/messages/loramesher/sync_beacon_message.cpp` line 93: the check is `payload.size() < 15`. 14 fails. The function returns nothing and logs "Payload too small for sync beacon fields: 14 < 15".
2. `src/protocols/lora_mesh/services/network_service.cpp` line 3146: `ProcessSyncBeacon` returns `kSerializationError`. No state changes.
3. The node never sees the old network. After the discovery timeout it creates its own network on the same channel. Two unsynchronised TDMA networks then collide. The application gets no hint why.

### 3.3 Other frames

ROUTE_TABLE, JOIN_REQUEST, JOIN_RESPONSE, NM_CLAIM and the data frames have the same layout in 2.0.0 and in PR 161. Both sides parse each other's frames of these types. A mixed election is therefore possible: a 2.0.0 node can win with its NM_CLAIM and then send beacons that the new nodes drop. I did not trace every path of this case.

### 3.4 What the code already has

- Unknown type inside a known category: dropped with a warning (`src/protocols/lora_mesh/services/network_service.cpp` line 1223).
- Unknown category or subtype 0: the frame fails in `BaseHeader::Deserialize` (`src/types/messages/base_header.cpp` line 78, `src/types/messages/message_type.hpp` line 143).
- Type byte: categories 1 to 4 are used, so bit 7 is free today. The security branch takes bit 7 ("secured") and bit 3 (key epoch parity) and limits subtypes to 1 to 7. After that no bit of the type byte is free. Free type codes remain: 14 in categories 1 to 5, plus categories 0, 6 and 7.
- Versioning that exists: the resume snapshot has a magic and a format version, and a wrong version is discarded (`src/types/storage/resume_snapshot_codec.hpp` line 79, version 5 in PR 161, 4 on `main`). The wire has nothing like it.
- A capability byte per node already travels in every ROUTE_TABLE (`source_capabilities` in `src/types/messages/loramesher/routing_table_header.hpp`, flags in `src/types/node_capabilities.hpp`). Only bit 0 (GATEWAY) is used.
- JOIN_REQUEST accepts trailing bytes ("additional info") that no code reads (`src/types/messages/loramesher/join_request_message.cpp` line 116). JOIN_RESPONSE has a free status code 0x05.
- A relay rebuilds the beacon from the fields it parsed (`src/types/messages/loramesher/sync_beacon_header.cpp` line 79). Bytes it does not know are lost at the first relay.

## 4. Two kinds of compatibility

**Detect and refuse.** A node sees a format it does not speak. It never misreads it, it does not transmit into that network, and it tells the application why. This costs a few bits in the beacon. All nodes of one network still run the same format.

**Two formats in one network.** Old and new nodes exchange data in the same superframe. In a TDMA network every node must compute the same slot table. So this works only for changes that leave the slot table alone, or with firmware that carries both generations and a manager that says which one is in force.

| Can be mixed in one network | Can never be mixed, needs a network-wide generation |
|---|---|
| New message types that only the two end nodes must understand | Anything in the slot table computation: band sizes, band order, which node owns which slot |
| New capability bits per node | The meaning, width or unit of `total_slots`, `slot_duration_ms`, `propagation_delay_ms`, `node_count`, `max_hops` |
| Optional trailing fields on single-hop frames (ROUTE_TABLE) | The base header and the security envelope |
| Application payload formats | Election rules. Two rule sets can produce two managers |
| Local behaviour: sleep policy, retransmission timers, subslot choice of the sender | Routing metric rules, when a mix can create loops |

A relay is the weak point of mixing. A relay that does not know a frame type drops it today. So a new type that must cross relays needs all relays to know it. The manager can check this from the capability bytes before the feature is switched on.

## 5. Options

Common to all three options, at zero bytes:
- **One type code, one layout, for ever.** A layout that changes in an incompatible way gets a new type code. Old nodes drop the new code. The old code is retired and never reused.
- **Exact size for fixed frames.** A beacon whose `payload_size` differs from the expected value is dropped. The lax check "at least 14 bytes" is what lets 2.0.0 misread.
- **The new beacon uses type code 0x41.** 0x41 is `SYNC`, defined and never sent or handled. A 2.0.0 node drops it as unknown. Code 0x46 stays the frozen 2.0.0 beacon. A new node reads only `network_id` and `network_manager` from it, never the timing, and reports a legacy network.

| | A. Type codes only | B. Versioned beacon (recommended) | C. Two generations in one network |
|---|---|---|---|
| Where the bits live | Nowhere. The type code is the version. | Beacon payload byte 0: `wire_version` 3 bits, `layout_flags` 5 bits. Byte 1: `config_hash`. Capability byte of ROUTE_TABLE, bits 4 to 2: highest version the node supports. | As B, plus `term` in the beacon and a switch rule. |
| Receive rule for an unknown version | Unknown type code: drop and count. | Beacon with another `wire_version`, an unknown flag bit, or another hash: do not synchronise, do not join, do not transmit, report `kIncompatibleNetwork` with the reason and the values. | A node speaks a range of versions. Inside the range it follows the beacon. Outside it behaves as in B. |
| Forward rule for a relay | A relay forwards only types it knows. | The same. A relay copies `ver_flags` and `config_hash` unchanged. It never forwards a beacon it refused. | The same. A new frame type is enabled only when all relays advertise it. |
| Mixed network of old and new nodes | Does not exist. Each generation forms its own network. The node cannot tell the application why it is alone. | Does not exist either. The node knows why and says so. It stays silent while it hears the other generation, so the two do not collide. | Exists for the versions the newest firmware still carries. |
| Can a 2.0.0 node coexist | No | No | No. 2.0.0 has no range and no version field. |
| How the manager decides the format | Fixed by the firmware build | Fixed by firmware and configuration. A manager announces its own version, flags and hash. | The manager keeps the version of the network it took over. It raises it when every routing entry advertises the higher version. It never raises it during an election. |
| Upgrade order | All nodes in one go | Members first, manager last. Upgraded members wait in silence. The network is down for them until the manager is flashed. | Members first, manager last, without downtime. |
| Manager election between versions | A 2.0.0 node and a new node can both claim (section 3.3). | All members of a network have the same version, because others never joined. A waiting node ignores NM_CLAIM of a network whose beacon it refused. | Any member can serve the version in force, because the version only rises when all support it. |
| Secured frames | No interaction | The three fields sit in the encrypted, authenticated beacon payload. A node with the right key and the wrong version decrypts, reads the version and refuses. A change of the security envelope itself gets a new type code. | As B |
| Beacon size | 21 (PR 161 as it is) | 21 with the compaction of section 6 | 22 with `term` |
| Airtime against PR 161 (computed) | 0 | 0 at SF7, SF9, SF10, SF12 | SF9 plus 20.5 ms. SF7, SF10, SF12 plus 0. |
| Slot duration | Unchanged in all options. It depends on `max_packet_size` only (`src/protocols/lora_mesh/services/network_service.cpp` line 1757). | | |
| Subslots in a sync slot, SF9, 750 ms slot | 3 | 3 | 2 |
| Manager duty cycle | As PR 161 | As PR 161 | SF9: superframe 2 slots longer, duty stays at 1 % |
| Code and test effort (estimated) | 1 day | 2 to 3 days | 2 to 3 weeks, and every release tests a version matrix |

Why a version in every frame is not on the list. After the security layer no bit of the type byte is free. A version in every frame would cost one byte on every frame. With option B a node acts on a network only after it accepted that network's beacon, so the beacon version covers the other frames. A later incompatible change of another frame gets a new type code.

## 6. Recommendation: option B

### 6.1 Beacon layout, 21 bytes

| Offset | Size | Field | Notes |
|---|---|---|---|
| 0 | 2 | destination | 0xFFFF |
| 2 | 2 | source | transmitter |
| 4 | 1 | type | 0x41 (new code). 0x46 is retired. |
| 5 | 1 | payload_size | 15. Any other value is dropped. |
| 6 | 1 | `ver_flags` | bits 7 to 5: `wire_version`, 1 for this format. bits 4 to 0: `layout_flags`. |
| 7 | 1 | `config_hash` | 8 bits. 0 means "not checked". |
| 8 | 2 | network_id | |
| 10 | 2 | total_slots | 16 bits as in PR 161 |
| 12 | 2 | slot_duration_ms | |
| 14 | 2 | network_manager | |
| 16 | 1 | `hops` | bits 7 to 4: hop_count. bits 3 to 0: max_hops. Both 0 to 15. |
| 17 | 3 | propagation_delay_ms | 24 bits. The delay is the time since superframe start and the sync band comes first: at most 16 slots of 65.5 s, far below 2^24 ms. |
| 20 | 1 | node_count | |

Total: 6 + 15 = 21 bytes. The pre-send patch of the delay moves to payload offset 11 and writes 3 bytes (`src/protocols/lora_mesh/services/sync_beacon_service.cpp` line 33).

`layout_flags`: bit 0 is `DATA_BAND_ORDER` (0 is the order of today, 1 is the alternative order). Bits 1 to 4 are reserved. All five bits are critical: the manager announces them, members adopt them, and a node that sees a set bit it does not implement refuses the network. This is the opposite of the usual "ignore on receive" rule, on purpose. Every bit here changes the slot table.

`wire_version`: 0 is never sent (it stands for 2.0.0). 1 is this format. It rises when the beacon layout, the slot table algorithm or the election rules change. Value 7 is reserved as an escape.

`config_hash`: CRC-8 over a fixed byte string of the parameters that every node must share and that the beacon does not announce: `default_data_slots`, `max_data_slots`, `max_network_nodes`, `discovery_slots_per_hop`, `min_superframe_slots`. Candidates to confirm: `guard_time_ms` and the two subslot counts. Left out: duty cycle, sleep fraction, churn margin and `max_superframe_slots` (only the manager uses them and the result is announced), `max_packet_size` (the slot duration is announced), radio settings (nodes with other settings do not hear each other). 8 bits are enough because the hash catches mistakes and has no attacker to resist: two different configurations collide with chance 1 in 255. On mismatch the node behaves as for a wrong version and reports both hashes.

The limit `kMaxHopsLimit` goes from 16 to 15 (`src/types/configurations/protocol_configuration.hpp` line 199).

### 6.2 Rules

1. A node synchronises to a beacon only if type, size, `wire_version`, `layout_flags` and `config_hash` all pass. Otherwise it changes no state.
2. A refused beacon raises one application event per network: reason (legacy, version, flag, hash), the values seen and the values expected.
3. While refused beacons keep arriving, a node in DISCOVERY does not create its own network. A node configured as manager is the exception. This keeps a half-upgraded site from running two colliding networks.
4. A node ignores NM_CLAIM, ROUTE_TABLE and join frames of a network whose beacon it refused.
5. Each node advertises the highest `wire_version` it supports in bits 4 to 2 of its capability byte. Nothing acts on it yet. It makes option C possible later without touching the wire again.
6. Unused bits are sent as zero. Outside `layout_flags` they are ignored on receive.

### 6.3 What goes into the same breaking change as PR 161

| Candidate | Decision | Reason |
|---|---|---|
| New type code for the beacon | Include now | Zero bytes. It is the only way to stop 2.0.0 nodes from misreading. |
| Exact `payload_size` check | Include now | Zero bytes. Closes the misread path for good. |
| `wire_version`, 3 bits | Include now | The point of the exercise. |
| `layout_flags`, 5 bits | Include now, bit 0 defined, 4 reserved | The data band order needs one. Announce and adopt removes a whole class of configuration mistakes. |
| `config_hash`, 8 bits | Include now | PR 161 adds more parameters that "all nodes must share". The hash turns a silent collision into an error message. |
| 3-byte delay, packed hops | Include now | They pay for the two new bytes. Without them the beacon is 23 bytes and SF7 and SF9 lose one airtime step. |
| Highest supported version in the capability byte | Reserve now | Zero bytes. Needed only for option C. |
| Election `term` | Leave out | Byte 22 costs 20.5 ms and one subslot at SF9. The election redesign is not decided. With a version field it can arrive later as `wire_version` 2, cleanly. |
| Reserved bytes | Leave out | At SF9 there is no free byte. Reserve bits, as above. |
| Layout parameters in clear (6TiSCH style) | Leave out | Several bytes. The hash gives the safety at one byte. |
| TLV tail | Leave out | Relays rebuild the beacon and would drop it. The secured beacon needs an exact length. |
| Version byte in JOIN_REQUEST or NM_CLAIM | Leave out | The beacon gate and rule 4 cover it. NM_CLAIM plus one byte costs 164 ms at SF12. |

### 6.4 Interaction with the security layer

The secured beacon is the plain beacon plus a 3-byte counter and a 4-byte MIC. The security specification removes one delay byte on the wire and pins the result at 26 bytes (S5.1, S10.4, with "payload_size is not 13 is dropped").

| Beacon | Plain | Secured |
|---|---|---|
| 2.0.0 | 20 | 26 |
| PR 161 as it is | 21 | 27 |
| Recommended layout | 21 | 28 (the delay is already 3 bytes) |
| Recommended plus `term` | 22 | 29 |

Finding: PR 161 alone already moves the secured beacon from 26 to 27 bytes. In the setting of the security specification (SF9, CR 4/7, 950 ms slot) that drops the sync slot from 3 subslots to 2 (computed: 26 bytes is 255 ms, 27 to 30 bytes is 284 ms). The specification must be re-budgeted for PR 161 in any case. 27, 28, 29 and 30 bytes share one airtime at SF9 and SF12. At SF7 and SF10 the band is 27 to 29. So the recommended layout costs nothing on top of PR 161 in secured mode at these four spreading factors. At SF11 28 bytes is one step above 27 (905 ms against 823 ms, computed).

Changes needed in the security specification: class B applies to type 0x41, the wire payload_size is 15, the delay-shortening step disappears, the pinned size becomes 28, test vector V1 changes. The epoch parity bit and the "secured" bit are untouched.

## 7. The cost of a bigger sync beacon

Radio settings of the firmware defaults (`src/types/configurations/radio_configuration.hpp` line 45 to 49): 125 kHz, coding rate 4/5, preamble 8 symbols, CRC on, explicit header (the RadioLib default, the firmware never sets implicit mode), low data rate optimisation on from SF11 (`src/utils/lora_airtime.hpp`). All values computed with the formula of [Airtime.lean](../LoRaSpec/Airtime.lean).

Cross-check against Lean ([Numbers.lean](../LoRaMesher/Election/Numbers.lean), [Design.lean](../LoRaMesher/Election/Design.lean)): 20 bytes gives 57, 185 and 1319 ms at SF7, SF9, SF12. 21 bytes gives the same at SF7 and SF9 and 164 ms more at SF12 (`term_byte_airtime`). Slot durations 500, 750, 2600 ms. Manager TX 989 ms (SF7, 10 nodes) and 15270 ms (SF12, 50 nodes). The script reproduces all of them. It also reproduces 226, 255, 284 and 828 ms of the security specification at CR 4/7.

### 7.1 Payload symbols and airtime

| Bytes | SF7 symbols | SF7 ms | SF9 symbols | SF9 ms | SF10 symbols | SF10 ms | SF12 symbols | SF12 ms |
|---|---|---|---|---|---|---|---|---|
| 20 | 43 | 57 | 33 | 185 | 33 | 371 | 28 | 1319 |
| 21 | 43 | 57 | 33 | 185 | 33 | 371 | 33 | 1483 |
| 22 | 43 | 57 | 38 | 206 | 33 | 371 | 33 | 1483 |
| 23 | 48 | 62 | 38 | 206 | 33 | 371 | 33 | 1483 |
| 24 | 48 | 62 | 38 | 206 | 33 | 371 | 33 | 1483 |
| 26 | 48 | 62 | 38 | 206 | 38 | 412 | 38 | 1647 |
| 28 | 53 | 67 | 43 | 226 | 38 | 412 | 38 | 1647 |
| 32 | 58 | 72 | 48 | 247 | 43 | 453 | 43 | 1810 |

### 7.2 Step points

Airtime grows in steps of 5 symbols (one coded block at CR 4/5).

| SF | One step | Sizes that share one airtime | Free bytes after 21 | Free bytes after 20 |
|---|---|---|---|---|
| SF7 | 5.1 ms | 16 to 19, 20 to 22, 23 to 26, 27 to 29, 30 to 33 | 1 | 2 |
| SF9 | 20.5 ms | 18 to 21, 22 to 26, 27 to 30, 31 to 35 | 0 | 1 |
| SF10 | 41.0 ms | 15 to 19, 20 to 24, 25 to 29, 30 to 34 | 3 | 4 |
| SF12 | 163.8 ms | 16 to 20, 21 to 25, 26 to 30, 31 to 35 | 4 | 0 |

For the record: SF8 bands are 19 to 22 and 23 to 26. SF11 bands are 19 to 22 and 23 to 27.

Reading: PR 161 already took the last free byte at SF9 and paid the step at SF12. Byte 22 costs a step at SF9. Byte 23 costs a step at SF7. Byte 25 costs a step at SF10. Byte 26 costs a second step at SF12. The Lean theorem `term_byte_airtime` is about byte 21. Once PR 161 uses that byte, the term byte would be byte 22 and is no longer free at SF9.

### 7.3 Slot duration, subslots and forwarding depth

- Slot duration does not depend on the beacon. It is the airtime of `max_packet_size` plus 100 ms, rounded up to 50 ms: 500, 750, 750, 2600 ms at SF7, SF9, SF10, SF12 (computed, the first, second and fourth match Lean).
- Forwarding depth does not change. Each hop layer has its own sync slot and every size in the table fits one slot.
- What changes is the number of subslots in a sync slot, which is how forwarders of the same hop layer avoid each other (`src/protocols/lora_mesh/services/subslot_scheduler.cpp`, 5 configured, guard 50 ms).

| Setting | 20 and 21 bytes | 22 to 26 bytes | 27 to 30 bytes |
|---|---|---|---|
| SF7, slot 500 ms | 5 kept, the fifth fails the fit check. 4 with the pending fix. | same | same up to 29 bytes. 3 with the fix at 30. |
| SF9, slot 750 ms | 3 | 3 kept, the third fails the fit check (530 + 206 + 20 = 756 ms). 2 with the pending fix. | 2 |
| SF10, slot 750 ms | 1 | 1 | 1 |
| SF12, slot 2600 ms | 1 | 1 | 1 |
| SF9, CR 4/7, slot 950 ms (security specification) | 3 | 3 | 3 kept, the third fails. 2 with the fix. |

"Fails the fit check" means `CanFitInSlot` refuses the delayed start and the frame goes out at slot start, on top of subslot 0. "Pending fix" is branch `fix/subslot-tx-window`. Side finding: at SF7 the fifth subslot fails this check already today with the 20-byte beacon (426 + 57 + 20 = 503 ms in a 500 ms slot).

With two forwarders in one hop layer, going from 3 subslots to 2 raises the chance that they pick the same subslot in a given superframe from 1 in 3 to 1 in 2 (estimated, uniform choice).

### 7.4 Manager TX time and duty cycle

The manager sends one beacon, one routing frame and 2 data slots per superframe (`src/protocols/lora_mesh/services/network_service.cpp` line 1744). `ComputeSlotPlan` sizes the superframe so that this TX time is 1 % of it (`src/protocols/lora_mesh/services/slot_plan.cpp`). So a longer beacon does not raise the duty cycle. It lengthens the superframe by 100 times the extra airtime, until the 512-slot cap. At the cap the duty cycle rises. Computed with exact arithmetic (float rounding of the firmware ignored), default configuration, 10 nodes at depth 2 and 50 nodes at depth 3.

| SF, nodes | Beacon bytes | Manager TX ms | Superframe slots | Superframe s | Duty cycle |
|---|---|---|---|---|---|
| SF7, 10 | 20 to 22 | 989 | 198 | 99.0 | 1.00 % |
| SF7, 10 | 23 to 26 | 994 | 199 | 99.5 | 1.00 % |
| SF7, 10 | 28 / 32 | 999 / 1004 | 200 / 201 | 100.0 / 100.5 | 1.00 % |
| SF7, 50 | 20 to 22 | 1215 | 243 | 121.5 | 1.00 % |
| SF7, 50 | 23 to 26 | 1220 | 244 | 122.0 | 1.00 % |
| SF9, 10 | 20, 21 | 1989 | 266 | 199.5 | 1.00 % |
| SF9, 10 | 22 to 26 | 2010 | 268 | 201.0 | 1.00 % |
| SF9, 10 | 28 / 32 | 2030 / 2051 | 271 / 274 | 203.2 / 205.5 | 1.00 % |
| SF9, 50 | 20, 21 | 2665 | 356 | 267.0 | 1.00 % |
| SF9, 50 | 22 to 26 | 2686 | 359 | 269.2 | 1.00 % |
| SF10, 10 | 20 to 24 | 2629 | 351 | 263.2 | 1.00 % |
| SF10, 10 | 26, 28 | 2670 | 356 | 267.0 | 1.00 % |
| SF10, 50 | 20 to 24 | 3899 | 512 (wants 520) | 384.0 | 1.015 % |
| SF10, 50 | 26, 28 / 32 | 3940 / 3981 | 512 | 384.0 | 1.026 % / 1.037 % |
| SF12, 10 | 20 | 10355 | 399 | 1037.4 | 1.00 % |
| SF12, 10 | 21 to 24 | 10519 | 405 | 1053.0 | 1.00 % |
| SF12, 10 | 26, 28 / 32 | 10683 / 10846 | 411 / 418 | 1068.6 / 1086.8 | 1.00 % |
| SF12, 50 | 20 | 15270 | 512 (wants 588) | 1331.2 | 1.147 % |
| SF12, 50 | 21 to 24 | 15434 | 512 | 1331.2 | 1.159 % |
| SF12, 50 | 26, 28 / 32 | 15598 / 15761 | 512 | 1331.2 | 1.172 % / 1.184 % |

Note: at SF10 and SF12 with 50 nodes the manager is above 1 % already with the 20-byte beacon, because the cap of 512 slots is reached.

### 7.5 Members and relays

- A relay sends the beacon once per superframe. Its extra TX time is the airtime difference of table 7.1.
- A member receives one beacon per superframe. The extra RX time is at most the same difference. If the radio stays in receive for the whole sync slot, the cost is zero. I did not trace which of the two the firmware does.
- Estimated energy, SX1276 in receive at about 11 mA and 3.3 V: one step at SF9 is 0.7 mJ per superframe of about 200 s, an average of about 4 µW. One step at SF12 is 6 mJ per superframe of about 1050 s, an average of about 6 µW. A sleep current of 10 µA is 33 µW. The beacon size is no energy concern for members. The real costs are the subslot count at SF9 and the superframe length.
- The recommended 21-byte layout changes nothing in this section against PR 161.

## 8. Upgrade procedure for a deployed network

From 2.0.0 to the versioned release. This is a flag day for each node, because 2.0.0 cannot coexist.

1. Before flashing, note the configuration of the network. All nodes must get the same shared parameters. The hash will check it from now on.
2. Flash the members first, one at a time. An upgraded member hears the old 0x46 beacons, reports "legacy network", stays silent and waits. It is offline until step 3.
3. Flash the manager last. It finds no compatible network, creates one with `wire_version` 1, and the waiting members join.
4. If the manager is flashed first, the old members lose their beacons, elect a 2.0.0 manager among themselves and run an old network next to the new one on the same channel. Both lose frames to collisions until the last old node is flashed.
5. If the migration takes days, give the new generation another frequency or LoRa sync word for that time. The two networks then do not disturb each other.
6. Resume snapshots of 2.0.0 are discarded (format version), so every node cold-joins once.

Later upgrades between versioned releases follow the same order under option B. The difference is that both directions are clean: nobody misreads, and every node reports what it sees. Under option C the order is the same and step 2 has no downtime.

## 9. Open questions for the maintainers

1. Type code: is 0x41 acceptable for the new beacon, with 0x46 retired? The alternative keeps 0x46 and accepts that 2.0.0 nodes misread the new network and may get into it.
2. `max_hops` limited to 15 (today 16) so that both hop fields fit one byte. Acceptable?
3. `total_slots` stays 16 bits. With `LORAMESHER_MAX_SLOTS` at 512 ten bits are in use. Should the top bits be declared reserved now?
4. `config_hash`: which parameters does it cover? Section 6.1 lists my proposal. `guard_time_ms` and the subslot counts need your judgement.
5. `term`: left out, or included now as byte 22 with the SF9 step (20.5 ms and 3 to 2 subslots in unsecured networks, nothing extra in secured ones)? The Lean proof of the term byte assumed byte 21.
6. The security specification pins the secured beacon at 26 bytes. PR 161 breaks that pin on its own. Who re-budgets S5.1 and S10.4, and is 2 subslots in the sync slot acceptable at SF9 with CR 4/7?
7. Rule 3 of section 6.2 (do not create a network while refused beacons arrive). Good default, or should a foreign old network never block a new one?
8. Is option C (rolling upgrade without downtime) a real need for your deployments, or is "members first, manager last, with a clear error" enough?
9. A member whose `min_superframe_slots` is above the announced size seems to plan a longer superframe than the manager (`src/protocols/lora_mesh/services/slot_plan.cpp` line 54 and 97). I did not trace it to the end. The hash would catch it. Should members simply use the announced size?

## 10. Code places a later implementation would touch

Sizes are estimates.

| Place | Change | Lines |
|---|---|---|
| `src/types/messages/message_type.hpp` | 0x41 becomes the beacon, 0x46 becomes the legacy beacon | 15 |
| New wire_version.hpp (`src/types/messages/`) in the messages folder | version constant, flag bits, CRC-8, refusal reasons | 80 |
| `src/types/messages/loramesher/sync_beacon_header.hpp` and `src/types/messages/loramesher/sync_beacon_header.cpp` | new fields, packed hops, 3-byte delay, offset constant, relay copies the new fields | 90 |
| `src/types/messages/loramesher/sync_beacon_message.hpp` and `src/types/messages/loramesher/sync_beacon_message.cpp` | exact size check, getters, legacy identify-only parser | 70 |
| `src/protocols/lora_mesh/services/sync_beacon_service.cpp` | pre-send patch writes 3 bytes at the new offset | 10 |
| `src/protocols/lora_mesh/services/network_service.cpp` | `IsPlausibleSyncBeacon` returns a reason, refuse path and event in `ProcessSyncBeacon`, legacy case in the dispatch, wait rule before `CreateNetwork`, ignore frames of refused networks | 130 |
| `src/types/configurations/slot_config.hpp` and `src/types/configurations/protocol_configuration.hpp` | `ConfigHash()`, layout flag setting, `kMaxHopsLimit` 15 | 50 |
| `src/types/node_capabilities.hpp` | three bits for the highest supported version | 10 |
| Error codes and the application event | `kIncompatibleNetwork` with reason and values | 30 |
| `src/types/storage/resume_snapshot_codec.cpp` | store version, flags and hash, format version 6 | 30 |
| Tests under `test` | beacon codec, refusal reasons, legacy beacon, mixed versions, wait rule | 300 |
| `PROTOCOL_SPEC.md`, `CHANGELOG.md`, `MIGRATION.md` | section 3.2.4, a new section with the versioning rules, the upgrade procedure | 150 |
| Security specification (branch `docs/security-spec`) | S3.3, S5.1, S10.4, S10.6, vector V1 | 60 |
| Lean model, [Numbers.lean](../LoRaMesher/Election/Numbers.lean) | `syncBeaconBytes`, and the statement of `term_byte_airtime` | 20 |

Total: about 500 lines of C++, 300 lines of tests and the documents. Two to three days of work, estimated.
