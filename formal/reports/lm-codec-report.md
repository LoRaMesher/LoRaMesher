# LoRaMesher model: message formats and codecs

Audited C++ commit: 6f8ef0a (upstream main).
Lean files: `LoRaMesher/Codec/` (Bytes, Base, Data, Control, Dispatch, Spec, Defects,
Improvements, Audit). Build: `lake build LoRaMesher`. No `sorry`, no `native_decide`, no new
axioms, no warnings. `LoRaMesher/Codec/Audit.lean` checks at every build that every
declaration of the eight modules depends only on `propext`, `Classical.choice` and
`Quot.sound`.

Summary of the result. The byte-level codec is sound: for every byte string the parsers
either reject or return a message inside its bounds, they never read past the buffer, and
every valid message round trips. Two real defects sit one step after the parser, where a
value that the sending side would never build is accepted from the radio or from the
application and then used without a check. One more defect is minor. The specification
disagrees with the code in five places.

## 1. What was modelled

Bytes are `List UInt8`. A reader state is the unread suffix of the buffer. The C++ check
`offset + n > size` becomes `rest.length < n`. Integer fields keep their C++ widths
(`UInt8`, `UInt16`, `UInt32`), with the same narrowing casts where the C++ has them.

| C++ (file, function) | Lean definition |
|---|---|
| `utils/byte_operations.h` `WriteUint8/16/32` | `w8`, `w16`, `w32` (Bytes.lean) |
| `utils/byte_operations.h` `ReadUint8/16/32`, `ReadBytes(AsSpan)`, `CheckAvailable` | `r8`, `r16`, `r32`, `rBytes` |
| `message_type.hpp` enum, `IsValidType` | `MsgType.*`, `isValidType` (Base.lean) |
| `base_header.cpp` `Serialize`, `Deserialize` | `BaseHeader.write`, `BaseHeader.read` |
| `base_message.cpp` `Create`, `ValidateInputs`, `Serialize`, `CreateFromSerialized` | `BaseMessage.create`, `.Valid`, `.serialize`, `.parse` |
| `radiolib_radio.cpp:521-600` `HandleInterrupt` (the receive entry point) | `receive` |
| `data_header.cpp`, `data_message.cpp` `Create`, `ToBaseMessage`, `Serialize`, `CreateFromBaseMessage` | `DataMsg.create`, `.toBase`, `.serialize`, `.fromBase` (Data.lean) |
| `broadcast_message.cpp` same four | `BroadcastMsg.*` |
| `group_message.cpp` same four, `IsGroupAddress` | `GroupMsg.*`, `isGroupAddress` |
| `ack_payload.hpp` `Serialize`, `Deserialize` | `AckPayload.write`, `.read` |
| `routing_table_entry.hpp` `Serialize`, `Deserialize` | `RoutingEntry.write`, `.read` (Control.lean) |
| `routing_table_header.cpp`, `routing_table_message.cpp` `ToBaseMessage`, `Serialize`, `CreateFromBaseMessage` | `RoutingMsg.toBase`, `.serialize`, `.fromBase`, `readEntries`, `writeEntries` |
| `join_request_header.cpp`, `join_request_message.cpp` | `JoinRequestMsg.*` |
| `join_response_header.cpp`, `join_response_message.cpp` | `JoinResponseMsg.*` (`toBase` goes through serialize and re-parse, as the C++ does) |
| `sync_beacon_header.cpp`, `sync_beacon_message.cpp` `CreateOriginal`, `Serialize`, `ToBaseMessage`, `CreateFromBaseMessage` | `SyncBeaconMsg.*` |
| `nm_claim_header.hpp`, `nm_claim_message.hpp` | `NMClaimMsg.*` |
| `slot_request_message.cpp` | `SlotRequestMsg.*` |
| `network_service.cpp:1173-1232` `ProcessReceivedMessage` plus the first call of each handler | `decode` (Dispatch.lean) |
| `network_service.cpp:3098-3105` `IsPlausibleSyncBeacon`, `1543-1680` `PerformTimingSynchronization` (the decisions that depend on the frame) | `isPlausibleSyncBeacon`, `nmCurrentSlot`, `processSyncBeaconTiming` (Defects.lean) |
| `network_service.cpp:2630-2669` `SendBroadcast` (size part), `lora_mesh_protocol.cpp:1392-1448` `CanFitInSlot`, `TrySendGuardedMessage`, `slot_tx_budget.hpp` `FitsInSlot` | `sendBroadcast`, `canFitInSlot`, `trySendGuarded`, `runTxSlots` |

Receive path found in the code: the radio task calls `BaseMessage::CreateFromSerialized`
on the raw frame (length is a `uint8_t`, the buffer is 256 bytes), then the protocol
dispatches on the type byte and each handler calls `<Type>::CreateFromBaseMessage`. The
per-type `CreateFromSerialized` functions are not on this path. Only tests call them.

Left out:
- The per-type `CreateFromSerialized` functions (test-only). Note for whoever uses them:
  `DataMessage::CreateFromSerialized` takes the payload from the buffer length and ignores
  the size byte, so it can disagree with the radio path on frames with trailing bytes.
  `NMClaimHeader::Deserialize` does not check the type byte.
- `SlotAllocationMessage`: no handler parses it (the handler body is commented out) and
  nothing sends it. Its `Serialize()` returns 4 bytes with no header, unlike every other type.
- `ping_pong` messages (a separate protocol, outside `messages/loramesher/`).
- The 5-byte reliable prefix (reliability agent) and the snapshot codecs (persistence agent).
- Copy and move constructors, the pre-send callback.

## 2. Properties proven

All for arbitrary input unless a hypothesis is listed. "Valid" means what the sending-side
`Create` function accepts.

| Theorem | Statement | Hypotheses |
|---|---|---|
| `r16_w16`, `r32_w32`, `r16_some`, `r32_some`, `r8_some`, `rBytes_some` | read after write returns the value, and a successful read consumed exactly the little-endian encoding of its result | none |
| `BaseMessage.parse_serialize` | `parse (serialize m ++ rest) = some m` | `m.Valid` |
| `BaseMessage.parse_sound` | for every byte string, `parse` rejects, or returns a valid message whose serialization is a prefix of the input | none |
| `BaseMessage.parse_short` | a frame under 6 bytes is rejected | none |
| `BaseMessage.serialize_length` | length is 6 plus payload | none |
| `BaseMessage.serialize_inj` | two valid messages with the same bytes are equal | both valid |
| `BaseMessage.parse_payload_le` | from a frame of at most 255 bytes the payload is at most 249 | none |
| `defined_types_valid`, `defined_types_nodup`, `valid_type_count` | the 16 defined types pass `IsValidType`, are distinct, and `IsValidType` accepts 60 byte values | none |
| `<T>.fromBase_toBase` for the 9 types | `fromBase (toBase m) = some m` | `Valid` for Data, Routing, JoinResponse. None for the others |
| `<T>.fromBase_sound` for the 9 types | whatever is accepted, the fields read are exactly the leading payload bytes, in order | none |
| `DataMsg/BroadcastMsg/JoinRequestMsg/JoinResponseMsg.fromBase_valid`, `GroupMsg.fromBase_parsed` | sizes of a parsed message are in range | base message valid (always true after `receive`) |
| `RoutingMsg.fromBase_sound` | at most 24 entries, all inside the payload, `count * 10` never wraps, trailing bytes ignored | none |
| `<T>.serialize_eq` | the two C++ serialization paths (`Serialize()` and `ToBaseMessage().Serialize()`) give the same bytes | `Valid` where sizes matter |
| `<T>.serialize_length`, `layout_*` (Spec.lean, 12 theorems) | every field offset and width equals PROTOCOL_SPEC.md sections 3.2 and 7.3 | `Valid` for Data, Routing, JoinResponse |
| `sync_beacon_delay_offset` | payload bytes 8..11 are the propagation delay (the offset the pre-send callback patches) | none |
| `decode_toBase`, `wire_roundtrip` | bytes of any valid message of any type, received and dispatched, give the message back | `m.Valid` |
| `wire_inj` | across all types, two valid messages with the same frame are equal. No type parses as another | both valid |
| `decode_safe` | for EVERY byte string, the receive path rejects or returns a typed message with all sizes in range | none |
| `data_payload_le_of_radio` | user payload of a received data message is at most 245 bytes | frame at most 255 bytes |
| `control_frames_fit`, `RoutingMsg.frame_le` | sync beacon 20, NM claim 10, slot request 7, routing table at most 253 bytes | routing message valid |
| `base_frame_fits_iff`, `data_frame_fits_iff`, `broadcast_frame_fits_iff`, `group_frame_fits_iff` | a frame fits 255 bytes exactly when the payload is at most 249 / 245 / 245 / 244 | none or valid |

Hypotheses that are findings: `JoinRequestMsg.Valid` and `JoinResponseMsg.Valid` (extra info
at most 249 and 246 bytes) are needed for the round trip and the C++ `Create` functions do
not check them (see fragile 1 and 2). `SyncBeaconMsg.Valid` is NOT guaranteed by the parser
(defect 1). `GroupMsg.Valid` is NOT guaranteed by the parser (defect 3).

## 3. Defects, most severe first

### Defect 1. A sync beacon with `slot_duration_ms = 0` makes the receiver divide by zero

- Kind: bug. Undefined behaviour reachable from one radio frame.
- C++ location: `src/protocols/lora_mesh/services/network_service.cpp:1642`
  (`nm_superframe_elapsed / slot_duration`), missing check in `IsPlausibleSyncBeacon`
  (same file, 3098-3105) and in `SyncBeaconMessage::CreateFromBaseMessage`
  (`src/types/messages/loramesher/sync_beacon_message.cpp:87-120`).
- Call path: `RadioLibRadio::HandleInterrupt` (radiolib_radio.cpp:565) builds the
  `BaseMessage`. `NetworkService::ProcessReceivedMessage` (1201) calls `ProcessSyncBeacon`.
  `CreateFromBaseMessage` (3146) accepts any field values. `IsPlausibleSyncBeacon` (3158)
  looks only at `max_hops` and `total_slots`. `PerformTimingSynchronization` is then called
  (directly in DISCOVERY, after the slot table update in the other states). Inside it,
  `config_unchanged` (1594-1596) is false because the node's own slot duration is never 0,
  so there is no early return. `UpdateSuperframeConfig(total_slots, 0, false)` (1629)
  succeeds and ignores the zero. Line 1642 divides by the `uint16_t` from the frame.
- Concrete trigger (20 bytes: src 0x0002, network_id 0, total_slots 20, slot_duration 0,
  manager 0x0002, max_hops 1, node_count 1). Network id 0 passes the foreign-network guard
  (3177-3190) in every state:

  ```c
  const uint8_t frame[20] = {0xFF,0xFF, 0x02,0x00, 0x46, 0x0E,
                             0x00,0x00, 0x14, 0x00,0x00, 0x02,0x00, 0x00,
                             0x00,0x00,0x00,0x00, 0x01, 0x01};
  ```
- Consequence: integer division by zero. On the Xtensa targets (ESP32, ESP32-S3) this is
  an `IntegerDivideByZero` exception and a reboot. On the host build it is a SIGFPE. On
  RISC-V targets the quotient is 0xFFFFFFFF and the node synchronizes to slot 0xFFFF. Every
  node in radio range that is not the network manager is affected. A rebooted node starts
  in DISCOVERY and is hit again by the next such frame.
- Likelihood: needs a malformed frame. No correct node sends one (`CreateOriginal` and
  `SetSyncInfo` refuse a zero duration). A third party with a LoRa radio on the same
  settings, or a buggy node, is enough. There is no authentication.
- Signs of intent: none. The commit that added `IsPlausibleSyncBeacon` (fba3ffb) shows the
  intent to discard inconsistent beacons as a whole. The test
  `ImplausibleSyncBeaconIsIgnoredWhole` covers `max_hops` and `total_slots` only.
- Lean (`LoRaMesher/Codec/Defects.lean`): `defect_sync_beacon_zero_slot_duration` (the frame
  above, for every node state with a non-zero own slot duration),
  `defect_sync_beacon_zero_slot_duration_general`,
  `defect_sync_beacon_parser_accepts_zero_slot_duration`. Fixed side:
  `fixed_sync_beacon_zero_slot_duration` (no byte string at all reaches the division with a
  zero divisor), `fixed_sync_beacon_trigger_discarded`, `fixed_sync_beacon_keeps_valid` (no
  valid beacon is newly rejected).
- Suggested fix: in `IsPlausibleSyncBeacon` add
  `if (beacon.GetSlotDuration() == 0) { return false; }`. Optionally also guard line 1642.
- GoogleTest sketch (fixture `NetworkServiceCoverageTest`, crashes today):

  ```cpp
  TEST_F(NetworkServiceCoverageTest, SyncBeaconWithZeroSlotDurationIsDiscarded) {
      service_->StartDiscovery(5000);
      const uint8_t frame[20] = {0xFF,0xFF, 0x02,0x00, 0x46, 0x0E,
                                 0x00,0x00, 0x14, 0x00,0x00, 0x02,0x00, 0x00,
                                 0x00,0x00,0x00,0x00, 0x01, 0x01};
      auto msg = BaseMessage::CreateFromSerialized(frame);
      ASSERT_TRUE(msg.has_value());
      service_->ProcessReceivedMessage(*msg, 100);   // SIGFPE today
      EXPECT_NE(service_->GetNetworkManagerAddress(), 0x0002);  // discarded whole
  }
  ```

### Defect 2. `SendBroadcast` has no MTU check: an accepted broadcast can stay in the TX queue for ever, or be lost

- Kind: bug, in normal operation through the public API.
- C++ location: `NetworkService::SendBroadcast`, network_service.cpp:2630-2669 (missing
  check). Compare `SendData`, 2443-2456, whose comment says why the check exists: "a larger
  packet could never be transmitted and would otherwise be re-queued every superframe
  forever". `SendGroup` and the reliable sends have the check too
  (reliable_messaging.cpp:171-176, 471, 531). Second location:
  `LoRaMeshProtocol::TrySendGuardedMessage`, lora_mesh_protocol.cpp:1432,
  `static_cast<uint8_t>(message->GetTotalSize())`.
- Call path: `LoraMesher::SendBroadcast` (loramesher.cpp:190), `LoRaMeshProtocol::SendBroadcast`
  (lora_mesh_protocol.cpp:584), `NetworkService::SendBroadcast`. The only bound is the 251
  bytes of `BroadcastMessage::Create`. The message is queued and success is returned. In
  each TX slot `TrySendGuardedMessage` takes the head of the queue. If `CanFitInSlot` says
  no, the message is pushed back at the end (message_queue_service.cpp:50). Nothing expires
  it.
- Concrete trigger A (stuck for ever): SF12, BW 125 kHz, so `max_packet_size` is 51 and
  the slot is about 2600 ms. `SendBroadcast` with 46 or more bytes (frame of 56 bytes,
  about 2630 ms on air). `SendData` refuses the same payload (its limit is 41). The slot
  check fails in every superframe. The message stays, and each time it reaches the head of
  the queue one TX slot of the node is wasted. Several such calls fill the queue, after
  which every send fails with "queue full".
- Concrete trigger B (silently lost): any SF, `SendBroadcast` with 246 to 251 bytes. The
  frame is 256 to 261 bytes. The size cast to `uint8_t` becomes 0 to 5, the airtime check
  passes for that tiny size, and the radio refuses the frame (over 255 bytes). The API had
  returned success.
- The same holds for forwarded frames: `ForwardBroadcastMessage` (2671-2690) and the DATA
  forward (2404-2417) queue whatever was received. A node that hears a broadcast longer
  than its MTU (sent by a misconfigured or hostile node) keeps it in its TX queue for ever.
- Likelihood: happens in normal operation as soon as an application broadcasts a payload
  larger than `max_packet_size - 10`. The specification itself says "User payload: up to
  251 bytes" for broadcasts.
- Signs of intent: none. The test `SendDataRejectsPayloadAboveMtu` exists for `SendData`.
  There is no such test for `SendBroadcast`.
- Lean (`LoRaMesher/Codec/Defects.lean`): `defect_broadcast_accepts_over_mtu`,
  `defect_broadcast_oversize_never_leaves_queue` (for any airtime table and any sequence of
  TX slots), `defect_broadcast_sf12_example`, `defect_broadcast_frame_size_wraps`. Fixed
  side: `fixed_broadcast_within_mtu`, `fixed_broadcast_is_sent`.
- Suggested fix: in `SendBroadcast`, before `Create`:
  `if (data.size() + BaseHeader::Size() + BroadcastMessage::kBroadcastFieldsSize > config_.max_packet_size) return Result(kInvalidParameter, ...)`.
  In the forward paths, drop a frame whose total size exceeds `max_packet_size`. In
  `TrySendGuardedMessage`, drop (do not re-queue) a message whose total size exceeds 255
  or whose airtime alone exceeds the slot.
- GoogleTest sketch (copy of `SendDataRejectsPayloadAboveMtu`, fails today):

  ```cpp
  TEST_F(NetworkServiceCoverageTest, SendBroadcastRejectsPayloadAboveMtu) {
      using SlotType = types::protocols::lora_mesh::SlotAllocation::SlotType;
      auto svc = std::make_unique<NetworkService>(kNodeAddress, message_queue_,
                                                  superframe_, nullptr);
      INetworkService::NetworkConfig cfg;
      cfg.node_address = kNodeAddress;
      cfg.max_hops = 5;
      cfg.max_packet_size = 51;
      cfg.default_data_slots = 2;
      cfg.max_network_nodes = 20;
      ASSERT_TRUE(svc->Configure(cfg));
      svc->SetState(INetworkService::ProtocolState::NORMAL_OPERATION);
      std::vector<uint8_t> too_big(51 - 10 + 1, 0xAB);
      Result r = svc->SendBroadcast(too_big);
      EXPECT_FALSE(r.IsSuccess());                              // succeeds today
      EXPECT_EQ(message_queue_->GetQueueSize(SlotType::TX), 0u); // 1 today
  }
  ```

### Defect 3 (low). A DATA_GROUP frame with a non-group destination is accepted and flooded

- Kind: bug (missing validation), wrong value only.
- C++ location: `GroupMessage::CreateFromBaseMessage`, group_message.cpp:45-79. `Create`
  (24-43) checks `IsGroupAddress`, the parser does not.
- Trigger (11 bytes, destination 0x0005):
  `const uint8_t frame[11] = {0x05,0x00, 0x02,0x00, 0x14, 0x05, 0xFF,0xFF, 0x0A, 0x00, 0x07};`
- Consequence: `ProcessGroupMessage` (reliable_messaging.cpp:209-272) finds no member
  (`JoinGroup` admits only group addresses) and relays the frame while the TTL lasts.
  Wasted airtime, bounded by the TTL and the duplicate cache. No memory error, no wrong
  delivery.
- Likelihood: needs a malformed frame.
- Lean: `defect_group_parser_accepts_non_group_address`, `fixed_group_parser_address`,
  `fixed_group_parser_roundtrip`, `fixed_group_parser_rejects_trigger`.
- Suggested fix: `if (!IsGroupAddress(message.GetDestination())) return std::nullopt;` in
  `CreateFromBaseMessage`.
- GoogleTest sketch:

  ```cpp
  TEST(GroupMessageTest, CreateFromBaseMessageRejectsNonGroupDestination) {
      const uint8_t payload[5] = {0xFF, 0xFF, 0x0A, 0x00, 0x07};
      BaseMessage base(0x0005, 0x0002, MessageType::DATA_GROUP, payload);
      EXPECT_FALSE(GroupMessage::CreateFromBaseMessage(base).has_value());  // has value today
  }
  ```

### Fragile assumptions (no caller in the firmware triggers them today)

1. `JoinRequestMessage::Create` (join_request_message.cpp:19-30) does not bound
   `additional_info`. With 250 bytes the size byte wraps to 0, and `ToBaseMessage`
   (140-164) would write 256 bytes into a 255-byte stack buffer (out-of-bounds write).
   Every firmware call passes an empty vector (network_service.cpp:1826, 3673). A library
   user calling the public `Create` can trigger it. Lean: `fragile_join_request_size_wraps`.
   Fix: return `std::nullopt` when `additional_info.size() > 255 - 6`.
2. `JoinResponseMessage::Create` (join_response_message.cpp:19-31), same pattern with
   `superframe_info`. With 250 bytes the size byte is 3 and `ToBaseMessage` silently
   returns a 3-byte payload. Over 256 bytes it overruns the 271-byte buffer. Every firmware
   call passes an empty vector (2229, 3760, 3841). Lean: `fragile_join_response_size_wraps`.
3. `SyncBeaconService::SendSyncBeacon` (sync_beacon_service.cpp:74) narrows the `uint32_t`
   slot duration to `uint16_t` with no check. 70000 ms would be announced as 4464 ms, and
   65536 ms as 0, in which case the manager sends no beacon. The slot duration exceeds
   65.5 s only with a bandwidth of a few kHz at SF12. Lean: `beacon_slot_duration_exact`
   (the needed hypothesis), `fragile_beacon_slot_duration_truncates`.

### Spec mismatches (PROTOCOL_SPEC.md against the code), all in `LoRaMesher/Codec/Spec.lean`

1. Section 3.2.4 shows the SYNC_BEACON header with `payload_size = 0; // No payload data`.
   The code writes 14, and must: a beacon with 0 there is rejected by the receive path.
   Lean: `spec_sync_beacon_payload_size`, `spec_sync_beacon_size_zero_rejected`.
2. Section 3.2.6 says "User payload: up to 251 bytes" for DATA and DATA_BROADCAST (also the
   summary near the end: "Maximum Data Payload: 251 bytes"), 250 for DATA_GROUP, 246 for
   DATA_RELIABLE. Sections 3.3 and 7.4 say the whole frame is at most 255 bytes, which gives
   245, 244 and 240. `DataMessage::Create` follows the first number, `SendData` the second.
   Lean: `spec_data_max_payload_exceeds_frame`, `data_frame_fits_iff`,
   `broadcast_frame_fits_iff`, `group_frame_fits_iff`. This mismatch is the root of defect 2.
3. Sections 3.1.1 and 3.1.2 speak of 256 possible types and "room for 240+ additional
   message types". `IsValidType` accepts 60 values (4 categories, 15 subtypes), 16 are
   defined. Lean: `spec_type_space`.
4. Section 3.3 lists a length prefix for the payload and "Checksum Calculation: Simple XOR
   checksum of all bytes". The code has neither, and the note in 7.3 says so itself. Lean:
   `spec_no_checksum`.
5. Section 3.2.4: "superframe_duration_ms = total_slots * slot_duration_ms".
   `SyncBeaconHeader::GetSuperframeDuration` (sync_beacon_header.hpp:79-81) returns the
   product as `uint16_t`: 100 slots of 1000 ms give 34464. The value is only logged
   (network_service.cpp:1577-1583). Lean: `spec_superframe_duration_wraps`.

Field offsets and widths: no mismatch. All twelve `layout_*` theorems hold.

## 4. Candidates refuted

- Out-of-bounds read in any parser: refuted. Every read goes through `CheckAvailable`, and
  every `CreateFromBaseMessage` checks the minimum size first (`parse_sound`, `decode_safe`).
- `entry_count * 10` overflow in the routing table: refuted. The count is checked against
  24 before the multiplication, which is done in `size_t`. 7 + 240 = 247 fits the size byte
  (`RoutingMsg.payload_length`, `RoutingMsg.fromBase_sound`).
- Subtraction underflow `payload_size - DataFieldsSize()`: refuted. It exists only in
  `DataHeader::Deserialize` (data_header.cpp:75-78), guarded by a comparison, and that
  function is not on the receive path.
- Payload length 0: handled. A 6-byte frame parses to an empty payload and every typed
  parser then rejects it on its minimum size.
- Message type outside the enum: refuted as a defect. 44 undefined values pass
  `IsValidType` but the dispatch `switch` has a `default:` that rejects them.
- JOIN_RESPONSE status outside the enum cast without validation: refuted. The enum has a
  fixed `uint8_t` underlying type, so the cast is defined, and the handler treats every
  unknown value as a rejection (network_service.cpp:2079-2160).
- `total_slots` narrowed from `uint16_t` to `uint8_t` in `SendSyncBeacon`: refuted. The slot
  planner caps the superframe at 255 slots (slot_scheduler.cpp:172-181).
- `total_slots = 0` in a received beacon: tolerated on purpose. `IsPlausibleSyncBeacon`
  accepts it explicitly, the handler skips the update, `UpdateSuperframeConfig` refuses it.
- A valid message of one type parsing as another type: refuted (`wire_inj`).
- DATA frames over 255 bytes from `SendData`: refuted, `SendData` checks `max_packet_size`.
- A DATA_BROADCAST whose wire destination is not 0xFFFF is accepted and treated as a
  broadcast (`BroadcastMsg.fromBase_sound` says the destination is unconstrained). Not
  reported as a defect: the type byte alone defines a broadcast and the forwarded copy is
  rewritten with 0xFFFF.

## 5. Limits of the model

- The model is of the source text at commit 6f8ef0a, not of the compiled binary. Memory
  layout, the fixed 255-byte array inside `BaseMessage`, stack buffers and exceptions thrown
  by `ByteSerializer` are represented by size bounds (`Valid`), not by memory.
- The reader state is the unread suffix, not a cursor and a buffer. "Never reads past the
  end" is therefore true by construction of `r8`, `r16`, `r32`, `rBytes`, which mirror
  `CheckAvailable`. A C++ read that bypassed `CheckAvailable` would not be caught. I looked
  for one in the files listed above and found two direct indexings, both guarded:
  `payload[0]` in `SlotRequestMessage` (after a size check) and the `std::copy` calls in the
  test-only `CreateFromSerialized` functions.
- Defect 1 models only the decisions that depend on the frame. The node state conditions
  (not manager, not too soon after the previous beacon, network id guard, slot table update
  succeeding outside DISCOVERY) are described in the docstring of `processSyncBeaconTiming`
  and were read in the C++, not proven. The behaviour of a division by zero per target comes
  from the platforms, not from the model.
- Defect 2 takes the airtime table as a parameter. The general theorem holds for any table.
  The SF12 numbers in `defect_broadcast_sf12_example` were computed by hand from the Semtech
  formula. That RadioLib refuses frames over 255 bytes is an assumption about the library.
- Concurrency (radio task against protocol task) is not modelled.
- No C++ was built or run. The GoogleTest sketches were written against the existing
  fixtures but not compiled.

## 6. Improvement ideas

Three ideas, all in `LoRaMesher/Codec/Improvements.lean`. Each one changes the wire format,
so every node of a network must change together (a protocol version step). The byte savings
are proven. The airtime figures are hand calculations from the Semtech formula and are not
proven: one byte is `8 / (4 * (SF - 2 * LDRO))` coding blocks of `CR + 4` symbols on average,
that is about 1.4 ms per byte at SF7 / 125 kHz and about 33 ms per byte at SF12 / 125 kHz
with CR 4/5. Airtime moves in steps of one block, so a single frame saves either nothing or
one whole block (5 symbols: 5 ms at SF7, 164 ms at SF12).

1. Drop the constant `next_hop` of DATA_BROADCAST.
   - Change: `BroadcastMessage::ToBaseMessage`, `Serialize` and `CreateFromBaseMessage`
     stop writing and reading the two bytes `0xFFFF` (broadcast_message.cpp:109, 145, 173).
     `kBroadcastFieldsSize` becomes 2.
   - Gain: 2 bytes per broadcast frame and per relay of it, proven in
     `gain_broadcast_next_hop` (the compact form still round trips). About 66 ms of airtime
     per transmission on average at SF12, and 2 more payload bytes under the same MTU (43
     in place of 41 at SF12).
   - Cost: broadcasts no longer share the 4-byte extension layout of DATA. Any code that
     reads a TTL at a fixed payload offset for all data types must be checked.
   - How the model led here: the soundness theorem `BroadcastMsg.fromBase_sound` could only
     be stated with "there exists some next hop". The parsed message does not depend on
     those two bytes at all, and the sender always writes the same constant. A field that
     the round-trip proof never needs is a field that carries no information.
2. The same two bytes in DATA_GROUP.
   - Change: same edit in group_message.cpp (lines 62, 98, 124). `kGroupFieldsSize`
     becomes 3.
   - Gain: 2 bytes per group frame and per relay, proven in `gain_group_next_hop`. With
     acknowledged group sends every re-flood saves them again.
   - Cost: as for idea 1.
   - How the model led here: `GroupMsg.fromBase_sound` has the same "there exists some next
     hop" shape as the broadcast theorem, for the same reason.
3. Remove the payload size byte of the base header.
   - Change: `BaseHeader` becomes 5 bytes. `BaseMessage::CreateFromSerialized` takes the
     payload as everything after the header (the radio already reports the frame length,
     radiolib_radio.cpp:530).
   - Gain: 1 byte in every frame of every type, proven in `gain_payload_size_byte`, which
     also proves that the byte of a sent frame always equals the frame length minus 6. A
     sync beacon goes from 20 to 19 bytes, and one more routing entry fits when the MTU
     leaves 9 spare bytes.
   - Cost: this is the largest change (every header offset moves). The size byte is today
     the only cross-check between the frame and its content: a frame cut short by a driver
     error is rejected thanks to it, and bytes after the declared payload are ignored. Both
     behaviours go away. I would do ideas 1 and 2 first and treat this one as optional.
   - How the model led here: `BaseMessage.parse_sound` says a parsed frame is the
     serialization of the result plus ignored trailing bytes, and the round-trip proof
     needed the fact that the size byte equals the payload length. For frames the firmware
     itself sends there are no trailing bytes, so the byte repeats a number the LoRa header
     already carries.

Not proposed: narrowing `propagation_delay_ms` (4 bytes) or `slot_duration_ms`. The codec
model says nothing about the range of values these carry, so it does not support a claim
that they are wider than needed.

## 7. Verification against the firmware

After this report was written, its findings were checked on the C++ of the repository
`LoRaMesher/LoRaMesher`. A finding counts as confirmed once a GoogleTest fails on the real code
for the reason the report gives. The text above is kept as it was written. This section says
what the check confirmed and where the model or the report was inaccurate.

| Finding | Result on the C++ | Issue | Pull request |
|---|---|---|---|
| Defect 1, a sync beacon with slot duration 0 divides by zero | confirmed, fixed | #162 | #164 |
| Defect 2, a broadcast above `max_packet_size` blocks the queue | confirmed, fixed | #179 | #180 |
| Defect 3 (a group frame with a non-group destination), the fragile assumptions and the spec mismatches | not checked yet | | |

Where the report was inaccurate:

- Defect 2. The problem on the code is wider than the 256-byte case modelled here (trigger B).
- Defect 1. Where the trigger relies on network id 0 being accepted, the statement is slightly
  too strong. Network id 0 does not pass in every receiver state.
