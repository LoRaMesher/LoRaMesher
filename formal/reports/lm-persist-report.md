# LoRaMesher model: persistence, warm restart, sleep resume, addresses and configuration

Component folder: `LoRaMesher/Persist/` (namespace `LoRaMesher.Persist`), 12 files, about 3000 lines.
C++ source read: this repository at commit 6f8ef0a. Nothing was changed there.
Build: `lake build LoRaMesher` completes with no error and no warning. No `sorry`, no `native_decide`, no new axiom.
`Audit.lean` runs at every build and fails the build if any declaration of the component depends on an axiom other than `propext`, `Classical.choice`, `Quot.sound`.

Short verdict. The two codecs are sound: the proofs found no way to make them accept a bad blob or to lose a field. The restore arithmetic is sound inside the ranges the content rules allow. Five findings remain. None corrupts state. The most serious one lets a single malformed frame keep a sleeping member out of deep sleep.

## 1. What was modelled

| C++ | Lean | File |
|---|---|---|
| `FieldWriter`, `FieldReader` (little endian fields, sticky failure) | `wU8` `wU16` `wU32` `wU64` `wList`, parser `P`, `u8` `u16` `u32` `u64` `bytesN` `rList` | `Bytes.lean` |
| `SnapshotCodec::Crc32` (snapshot_codec.cpp) | `crc32` | `Bytes.lean` |
| `SnapshotCodec::IsValid`, local `IsUnicast` | `isValid`, `resLoop`, `isUnicastCodec` | `Snapshot.lean` |
| `SnapshotCodec::Encode`, `Decode`, `EncodedSize` | `encode`, `decode`, `encodedSize` | `Snapshot.lean` |
| `IsUnicastAddress`, `IsGroupAddress` (base_header.hpp:47) | `isUnicastAddress`, `isGroupAddress` | `Snapshot.lean` |
| `NetworkService::CaptureSnapshot` (network_service.cpp:711-750) | `capture`, `addMember` | `Capture.lean` |
| `ResumeSnapshot` and its parts (resume_snapshot.hpp) | `ResumeSnapshot`, `Timing`, `SleepClock`, `MemberState`, `Schedule`, `Route`, `LinkStats`, `SeqStream`, `DeliveryStream`, `SeenMessage`, `Pending` | `Resume.lean` |
| `ResumeSnapshotCodec::IsValid` (resume_snapshot_codec.cpp:391-472), `IsValidPendingReliable` | `isValidResume`, `isValidPending`, `ppmOk`, `windowOk` | `Resume.lean` |
| `ResumeSnapshotCodec::Encode`, `Decode`, `HasMagic` | `encodeResume`, `decodeResume`, `hasResumeMagic` | `Resume.lean` |
| `MessageCache::RecordIfNew` (message_cache.hpp), broadcast branch of `ProcessBroadcastMessage` (network_service.cpp:2589-2613) | `cacheRecord`, `onBroadcast` | `Defects.lean` |
| `RtcStateStore::Load` (rtc_state_store.cpp:34-62), store part of `LoRaMeshProtocol::RestoreState` (lora_mesh_protocol.cpp:826-836) | `rtcLoad`, `restoreStore` | `Defects.lean` |
| `SleepClockCalibration::ClockRate`, `RoundedDivide`, `ToRealMs` (sleep_clock_calibration.hpp) | `clockRate`, `roundedDivide`, `toRealMs` | `Restore.lean` |
| `LoRaMeshProtocol::ResumeAfterDeepSleep` (lora_mesh_protocol.cpp:872-896) | `resumeClock` | `Restore.lean` |
| `SuperframeService::ResumeAt` (superframe_service.cpp:119-150), `utils::TimeReached` | `resumeAt`, `timeReached` | `Restore.lean` |
| Warm restart sequence rule in `NetworkService::ApplySnapshot` (network_service.cpp:758-761) | `warmRestartSeq`, `warmSeqAfter` | `Restore.lean` |
| `AddressGenerator::GenerateFromHardwareId`, `GenerateFallback`, `IsValidAddress`, `FoldToUnicastRange`, `CalculateCRC16`, `CalculateFNV1a` (address_generator.cpp) | `generate`, `generateFallback`, `fallbackLoop`, `isValidAddress`, `foldToUnicast`, `adjust`, `crc16`, `fnv1a` | `Address.lean` |
| `LoRaMeshProtocolConfig::Validate`, `ValidateDeepSleepPolicy` (protocol_configuration.hpp:663-715) | `accepted`, `deepSleepAccepted` | `Config.lean` |
| `DeepSleepPolicy::SleepClockAllowanceMs`, `WakeMarginMs` (power_types.hpp:88-113), sleep length test of `TryDeepSleep` (lora_mesh_protocol.cpp:1817-1824) | `sleepClockAllowanceMs`, `wakeMarginMs`, `deepSleepLength` | `Config.lean` |
| `RadioConfig::GetMaxPacketSizeForSf` (radio_configuration.cpp) | `maxPacketSizeForSf` | `Config.lean` |
| Data band size of `SlotScheduler::ComputeBandSizes` (slot_scheduler.cpp:115-119) | `dataBandSlots` | `Config.lean` |

All integers have the C++ width and wrap the same way. The random numbers of the address fallback are a parameter of the model.

Left out:

- The float fields of the radio and protocol configuration (frequency, bandwidth, duty cycle, sleep fraction). Lean cannot compute with floats inside a proof. Findings about them come from reading the code and are listed in section 5.
- `NvsStateStore` and `MemoryStateStore`. They are plain blob stores. Only the size limit and the reset-reason rule of `RtcStateStore` are modelled.
- The rest of `ApplySnapshot` and `ApplyResumeSnapshot` (they copy fields into services that other components model). I read them to check that every rejecting test comes before the first change of state.
- The delivery windows, the routing table and the reliable messaging logic themselves. Only their saved form is modelled.

## 2. Properties proven

File paths are relative to `LoRaMesher/Persist/`.

### Warm restart snapshot (`Snapshot.lean`, `Capture.lean`)

| Theorem | Statement | Hypotheses |
|---|---|---|
| `crc32_check_value` | The CRC of "123456789" is 0xCBF43926, the standard check value | none |
| `encode_length` | An encoded snapshot has exactly `21 + 3 * reservations` bytes | encode succeeds |
| `encode_fits_rtc` | Every encoded snapshot has at most 783 bytes, so it fits the 4096 byte store | encode succeeds |
| `decode_encode` | Decoding an encoded snapshot gives back the same snapshot | encode succeeds |
| `decode_isValid` | Whatever bytes are given, a successful decode returns a snapshot that passes the content rules | none (arbitrary bytes) |
| `decode_length`, `decode_count` | An accepted blob has exactly `21 + 3 * count` bytes and the count is byte 16 | decode succeeds |
| `truncated_rejected`, `extended_rejected` | Removing the last byte or adding one byte makes an accepted blob rejected | decode succeeds |
| `capture_valid`, `capture_encodes` | The snapshot built by `CaptureSnapshot` always passes the content rules and always encodes, for every slot table | node address is unicast, superframe duration is not 0 |

### Resume snapshot (`Resume.lean`, `ResumeProofs.lean`, `ResumeFacts.lean`)

| Theorem | Statement | Hypotheses |
|---|---|---|
| `decodeResume_encodeResume` | Decoding an encoded resume snapshot gives back the same snapshot, every field and every list | encode succeeds |
| `decodeResume_isValid` | Whatever bytes are given, a successful decode returns a snapshot that passes all content rules | none (arbitrary bytes) |
| `encodeResume_isSome` | A snapshot that passes the content rules always encodes | content rules hold |
| `encodeResume_length` | The blob length equals the declared size formula | encode succeeds |
| `resumeEncodedSize_le` | Size is at most `105 + 63 * routes + pending + 5 * slots + 3 * seq + 12 * delivery + 3 * seen` | content rules hold |
| `valid_member_no_reservations` | A valid resume snapshot is a member's and carries no reservations | content rules hold |
| `valid_superframe` | Slot count and slot length are not 0, and their product equals the saved superframe length and is below 2^32 | content rules hold |
| `valid_table_sizes` | Every table respects its limit (255 routes, 254 sequence streams, 32 delivery streams, 32 seen messages, 256 slots, 8 pending) | content rules hold |
| `magics_distinct` (`Defects.lean`) | The two blob kinds have different magic numbers | none |

### Restore arithmetic (`Restore.lean`)

| Theorem | Statement | Hypotheses |
|---|---|---|
| `clockRate_range` | The clock rate divisor is between 950000 and 1050000, never 0 | ppm inside the range the content rules allow |
| `toRealMs_exact` | `ToRealMs` equals the mathematical rounded quotient, no 64-bit wrap | ppm in range, sleep below 2^44 ms (557 years) |
| `toRealMs_zero_ppm` | With no calibration the time is unchanged | sleep below 2^44 ms |
| `resumeClock_clock_restarted` | A persistent clock that reads less than at save time never resumes | none |
| `resumeClock_bound` | Whenever the node resumes, the corrected sleep is at most the planned sleep plus one superframe. A sleep longer than 49.7 days cannot look short, because the test is done in 64 bits | resume accepted |
| `resumeClock_tick_exact` | The new clock is the saved clock plus the time slept, modulo 2^32 like the clock itself | resume accepted |
| `resumeAt_phase` | After `ResumeAt` the new superframe start is the old one moved by whole superframes, the present is inside that superframe, and the slot index is the slot the present falls in and is below the slot count. Holds for any sleep length, whole number of superframes or not | superframe fits 32 bits (given by `valid_superframe`), `ResumeAt` accepts |
| `resumeAt_accepts` | `ResumeAt` accepts when the present is less than 2^31 ms after the saved start | slot count and slot length not 0 |
| `warm_restart_seq_fresh` | After a warm restart the first 192 sequence numbers differ from every number a neighbour can still hold in its 32-entry duplicate cache | at most 32 numbers used between `SaveState()` and the reset |
| `warm_restart_seq_margin` | The margin is exactly 32: with 33 numbers used after the save, the first new number can collide | none |

What is persisted. Warm restart: address, role, network id, depth, superframe length, reservations (manager only) and the last sequence number, restored as `last + 32`. Reliable sequence streams and delivery windows are not in it and start fresh. Resume: all of the above for a member, plus timing, both clock calibrations, the slot table, routes with link statistics, the exact sequence number, the duplicate cache, reliable sequence streams, delivery windows and open reliable messages. Cold start: random first sequence number.

### Addresses (`Address.lean`)

| Theorem | Statement | Hypotheses |
|---|---|---|
| `foldToUnicast_unicast` | Folding always gives an address in 0x0001..0x7FFF | none |
| `generate_unicast` | Every generated address is unicast: never 0, never broadcast, never a group address. For every hardware id, mask and random draw | `restrict_to_unicast_range` is set (the default, used by both callers) |
| `generate_deterministic` | The address depends only on bytes 4 and 5 of the hardware id, not on random draws | default config, id of at least 6 bytes |
| `fold_collision`, `fold_four_to_one`, `legacy_collision_example` | Two ids whose last two bytes differ only in the top bit get the same address. 0x0000, 0x0001, 0x8000, 0x8001 all give 0x0001 | none |

### Configuration (`Config.lean`)

| Theorem | Statement | Hypotheses |
|---|---|---|
| `wakeMargin_exact` | The wake margin never saturates: it is exactly boot time + wake guard + rounded-up clock allowance | config accepted, deep sleep enabled |
| `deepSleepLength_sound` | A deep sleep that starts lasts at least `min_sleep_ms`, and the subtraction does not wrap | `TryDeepSleep` decides to sleep |
| `maxPacketSizeForSf_range` | The packet size cap is between 51 and 255 for every spreading factor and bandwidth | none |
| `zero_data_slots_empty_band` | With `default_data_slots = 0` or `max_data_slots = 0` the data band is empty for every network size | none |

## 3. Defects, most severe first

### D1. One frame with a non-unicast source address keeps a member out of deep sleep

- Kind: bug (missing input check). No state is corrupted.
- Where: the receive path never checks the source address. `BaseMessage::ValidateInputs` (base_message.cpp:143-160) carries a TODO for it. `ProcessBroadcastMessage` records `(source, seq)` in the duplicate cache (network_service.cpp:2609). The resume encoder then requires every cached source to be unicast (resume_snapshot_codec.cpp:452-455, also 443 for delivery streams and 421 for routes) and returns nothing. `TryDeepSleep` logs "No deep sleep: the state cannot be encoded" (lora_mesh_protocol.cpp:1854-1857) and gives up.
- Trigger: a member with a valid state receives one broadcast whose source is 0x0000, 0xFFFF or in 0x8000..0xFFFE. Example in the model: source 0x8001, sequence 7.
- Consequence: the member cannot deep sleep until 32 newer entries have pushed that one out of the cache. The cache has no time expiry, so in a quiet network this lasts long. The same holds for a reliable DATA frame, which opens a delivery window (delivery_windows.cpp:14-22) that leaves only when 32 other senders replace it. The node falls back to light sleep, so the cost is battery life, not correctness.
- Likelihood: low in a network of honest LoRaMesher 2.0 nodes, because the address validator and the fold make such a source impossible. It needs a frame from foreign firmware, a node with a hand-written header, or an attacker. For an attacker it is one frame per 32 legitimate broadcasts, which is cheap.
- Intent check: the test `InvalidContentIsNotEncoded` confirms that the encoder is meant to refuse. Nothing shows that accepting such frames at reception is intended.
- Lean: `defect_foreign_source_blocks_deep_sleep`, `defect_foreign_source_example`, `foreign_entry_persists`, `fixed_foreign_source_blocks_deep_sleep`, and the three lemmas `encodeResume_none_of_foreign_seen`, `_delivery`, `_route`, all in `LoRaMesher/Persist/Defects.lean`.
- Suggested fix: drop a received frame whose source is not unicast, at the point of the TODO in `BaseMessage::ValidateInputs` or at the top of `NetworkService::ProcessReceivedMessage`. The fixed theorem shows that the cache then keeps the property the encoder asks for.
- GoogleTest sketch (fails today):

```cpp
TEST_F(DeepSleepTest, BroadcastFromGroupRangeSourceDoesNotBlockDeepSleep) {
    // A member that is synchronised and ready to deep sleep.
    auto& member = StartJoinedMemberWithDeepSleep();
    // One broadcast DATA frame whose header says source = 0x8001.
    InjectFrame(member, MakeBroadcastData(/*source=*/0x8001, /*seq=*/7));
    RunUntilNextInactiveRun(member);
    EXPECT_TRUE(member.EnteredDeepSleep());   // today: "the state cannot be encoded"
}
```

### D2. The documented deep sleep capacity (50 or 60 neighbours in 4 KB) does not hold with a real slot table

- Kind: specification mismatch and test gap.
- Where: PROTOCOL_SPEC 5.8.4 says 50 direct neighbours with their statistics fit the 4 KB store. rtc_state_store.hpp:33-35 says about 60. The test `FiftyNeighboursFitInRtcMemoryBudget` (resume_snapshot_codec_test.cpp:284) checks it with the 3-slot table of `MakeSnapshot()`.
- Trigger: the population of that test with the slot table a 50-node network really has. 50 control slots, 100 data slots, 1 sync slot and 2 discovery slots are 153 slots. The blob is then 4250 bytes. Each slot costs 5 bytes, each neighbour with link history 55 (63 with a round trip estimate).
- Consequence: `RtcStateStore::Save` refuses the blob and the member never deep sleeps in such a network. It is logged and safe, but the feature silently does not work at the documented size. With no reliable messaging state the limit proven in the model is 40 neighbours at 255 slots.
- Likelihood: certain at 50 neighbours with reliable traffic to all of them. Small networks are not affected.
- Lean: `defect_rtc_budget_fifty_neighbours` (a valid snapshot of 4250 bytes), `fixed_rtc_budget` (a budget that does hold), in `LoRaMesher/Persist/Defects.lean`.
- Suggested fix: correct the two documents, or shrink the blob. Idea 2 in section 6 removes 2 bytes per slot, which brings this very snapshot down to 3944 bytes.
- GoogleTest sketch (fails today):

```cpp
TEST(ResumeSnapshotCodecTest, FiftyNeighboursFitWithTheirRealSlotTable) {
    ResumeSnapshot snapshot = FiftyNeighbourSnapshot();   // as the existing test
    snapshot.schedule.slots.clear();
    for (uint16_t i = 0; i < 153; ++i)                    // 50 control, 100 data, 3 others
        snapshot.schedule.slots.push_back(SlotAllocation(i, SlotAllocation::SlotType::SLEEP, 0));
    snapshot.timing.total_slots = 153;
    snapshot.network.superframe_duration_ms = 153 * snapshot.timing.slot_duration_ms;
    const auto blob = ResumeSnapshotCodec::Encode(snapshot);
    ASSERT_TRUE(blob.has_value());
    EXPECT_LE(blob->size(), storage::RtcStateStore::kCapacity);   // today: 4250
}
```

### D3. A blob that `Load()` refuses stays in RTC memory and is used at a later software reset

- Kind: fragile assumption. The class comment promises the opposite.
- Where: `RestoreState` calls `store->Clear()` only after a successful `Load()` (lora_mesh_protocol.cpp:831-836). `RtcStateStore::Load` returns nothing after a reset that is not deep sleep or software (rtc_state_store.cpp:34-37, 53-59) and leaves the buffer as it is. The comment in rtc_state_store.hpp:22-25 says "memory left over from an unrelated reset is never used".
- Trigger: `SaveState()` (or a deep sleep attempt), then a watchdog, panic or reset-pin restart. The node starts cold and the blob stays. Later the application calls `esp_restart()` without a new `SaveState()`. `Load()` now returns the old blob.
- Consequence: the node warm-restarts from a state of an earlier life: old network id, old role, old reservations if it was manager, and a sequence number of `old + 32` that has no relation to the numbers it used since. A neighbour may drop its first broadcasts as duplicates. An old resume blob is refused by the sleep-length test and also ends in this warm restart.
- Likelihood: low. It needs two resets in that order and an application that restarts without saving. It also rests on RTC no-init memory keeping its content through watchdog and pin resets, which is the documented ESP32 behaviour but was not tested here.
- Lean: `defect_stale_blob_after_refused_load`, `fixed_stale_blob_after_refused_load` in `LoRaMesher/Persist/Defects.lean`.
- Suggested fix: in `RestoreState`, call `store->Clear()` also when `Load()` returns nothing. For the NVS store, which keeps a blob for any length of time, consider an age or boot counter in the snapshot.
- GoogleTest sketch (fails today, with a test store that copies the reset-reason rule):

```cpp
TEST_F(NodeRebootTest, BlobRefusedAtOneStartIsNotUsedAtTheNext) {
    auto store = std::make_shared<ResetReasonStore>();   // Load() only after SW or deep sleep
    StartManager(store);  ASSERT_TRUE(protocol().SaveState());
    store->SetResetReason(ResetReason::kWatchdog);
    Restart(store);       EXPECT_EQ(start_mode(), StartMode::kCold);
    store->SetResetReason(ResetReason::kSoftware);
    Restart(store);       EXPECT_EQ(start_mode(), StartMode::kCold);   // today: warm, old state
}
```

### D4. `Validate()` does not look at five fields and accepts values that give a network that cannot carry data

- Kind: fragile assumption (validator gap).
- Where: `LoRaMeshProtocolConfig::Validate` (protocol_configuration.hpp:663-715) never reads `default_data_slots`, `max_data_slots`, `max_network_nodes`, `max_packet_size` or `joining_timeout_ms`.
- Trigger: `default_data_slots = 0` (or `max_data_slots = 0`) with everything else default.
- Consequence: the configuration is accepted and the data band of every superframe is empty (slot_scheduler.cpp:115-119), so no node ever gets a TX data slot and no application data moves. No crash: the division by `default_data_slots` at slot_scheduler.cpp:302 is not reached because its loop runs over the empty band.
- Related, found by reading: `hello_interval_ms`, `route_timeout_ms` and `joining_timeout_ms` are validated or stored but never used. `CreateServiceConfig` (lora_mesh_protocol.cpp:1889-1915) uses fixed values, so setting them has no effect.
- Likelihood: low. It needs a wrong configuration, but the validator exists to catch exactly that.
- Lean: `defect_validator_accepts_degenerate`, `zero_data_slots_empty_band`, `fixed_validator_accepts_degenerate` in `LoRaMesher/Persist/Config.lean`.
- Suggested fix: reject `default_data_slots == 0`, `max_data_slots == 0`, `max_network_nodes < 2` and a `max_packet_size` below the largest control message.
- GoogleTest sketch (fails today):

```cpp
TEST(LoRaMeshProtocolConfigTest, ZeroDataSlotsIsRejected) {
    LoRaMeshProtocolConfig config;
    config.setDefaultDataSlots(0);
    EXPECT_FALSE(config.IsValid());
    EXPECT_FALSE(config.Validate().empty());   // today: empty string
}
```

### D5. The warm restart codec accepts group addresses where the specification says unicast

- Kind: specification mismatch, cosmetic.
- Where: the local helper `IsUnicast` in snapshot_codec.cpp is `!= 0 && != 0xFFFF`. PROTOCOL_SPEC 6.5.1 says a non-unicast address is rejected, and the rest of the firmware uses `IsUnicastAddress` (0x0001..0x7FFF). The resume codec uses the strict one.
- Trigger: a blob with node address 0x8000 and a reservation for 0x9000 and a correct CRC.
- Consequence: `Decode` accepts it. `ApplySnapshot` then compares the address with the node's own, which is always unicast, so the blob is still discarded as "another node". Only a reservation for a group address could pass, and only in a blob that the firmware itself never writes (`capture_valid`).
- Likelihood: very low, needs a forged or corrupted blob that keeps a valid CRC.
- Lean: `defect_snapshot_accepts_group_address`, `fixed_snapshot_accepts_group_address` in `LoRaMesher/Persist/Capture.lean`.
- Suggested fix: use `IsUnicastAddress` in `SnapshotCodec::IsValid`.
- GoogleTest sketch (fails today):

```cpp
TEST(SnapshotCodecTest, GroupRangeAddressIsRejected) {
    NetworkSnapshot snapshot = MakeManagerSnapshot();
    snapshot.reservations[0].address = 0x9000;
    EXPECT_FALSE(SnapshotCodec::IsValid(snapshot));   // today: true
}
```

## 4. Candidates refuted

| Candidate | Why it is not a defect |
|---|---|
| A control slot with index 255 gets written as the "no slot" marker 0xFF in `CaptureSnapshot` | `max_network_nodes` is 8 bits, so index 255 is never reached. `capture_valid` proves the result always encodes |
| `ToRealMs` overflows 64 bits | Needs a sleep above 2^44 ms, 557 years (`toRealMs_exact`) |
| The cast `(uint32_t)slept_ms` loses a long sleep | The length test is done before, in 64 bits (`resumeClock_bound`). The cast then matches the 32-bit clock (`resumeClock_tick_exact`) |
| A sleep longer than 49.7 days looks like a short one | Same: the persistent clock is 64-bit microseconds and the comparison is 64-bit |
| `ResumeAt` divides by zero or wraps when the superframe product overflows 32 bits | The content rules force the product to equal the saved 32-bit superframe length and to be non-zero (`valid_superframe`) |
| A sleep that is not a whole number of superframes shifts the slot grid | `resumeAt_phase`: the start moves by whole superframes only, the phase is kept exactly |
| `ApplyResumeSnapshot` applies half a snapshot and then fails | Every rejecting test (address, role, content rules, route count) comes before the first change. The only later failure needs `total_slots == 0`, which the content rules exclude |
| `ewma_alpha` of the link statistics is lost | It is not saved, and `DistanceVectorRoutingTable::AddNode` sets it again (line 249) |
| Division by `default_data_slots = 0` | Unreachable, see D4 |
| `num_subslots = 0` divides by zero | Guarded at subslot_scheduler.cpp:22 and 116 |
| Warm restart reuses a sequence number a neighbour still caches | Not for the first 192 numbers if at most 32 were used after the save (`warm_restart_seq_fresh`). The limit is tight and by design |
| A pending reliable message could be invalid and block the encoder like D1 | `SendReliable` rejects non-unicast and own destinations (reliable_messaging.cpp:453-461), so locally created entries are always valid |
| The address generator returns 0, broadcast or a group address | Proven impossible with the default setting (`generate_unicast`) |
| The wake margin saturates or the sleep length underflows | `wakeMargin_exact`, `deepSleepLength_sound` |
| `GetMaxPacketSizeForSf` returns 0 | Always 51..255 (`maxPacketSizeForSf_range`) |
| The two blob kinds can be confused | Different magic numbers (`magics_distinct`), and each decoder checks its own |

Observations that are not defects but worth knowing:

- `GenerateFallback` throws away a valid address found at the 10th attempt and uses 0x0001. Harmless: the first attempt is always valid when the range is restricted.
- The fallback address is random at every boot. A node with no hardware id that warm-restarts will see its own snapshot as "another node" and start cold.
- Address collisions are built in: 15 bits from two MAC bytes. The proofs state exactly which ids collide. The protocol has no collision detection in this component.

## 5. Limits of the model

- Floats are not modelled. Found by reading only: `RadioConfig::IsValid` returns false for a NaN frequency or bandwidth while `Validate()` returns no error text for the same value, and the setters accept NaN. TX power has no lower bound. Any positive bandwidth is accepted. These are not proven.
- The model covers what is written to and read from the blob and the arithmetic on restore. It does not cover what the services do with the restored values afterwards (other components).
- D1 models the broadcast branch and the encoder. The DATA and routing branches of the same problem are shown only at the encoder (`encodeResume_none_of_foreign_delivery`, `_route`) and traced in the C++ by reading.
- D2 uses a slot count of 153 for 50 nodes, derived by reading the scheduler (one control slot and two data slots per node, one sync, two discovery). The real table at default duty cycle is larger, which makes the result worse, not better. The exact slot count is not proven here.
- D3 assumes the documented ESP32 behaviour of RTC no-init memory and of `esp_reset_reason()`. No hardware was used.
- The CRC is modelled bit by bit and checked against the standard value. The proofs use only that decode recomputes what encode wrote. They say nothing about which corruptions a CRC-32 detects.
- The random source of the address fallback and of the first sequence number is a free parameter.
- No C++ was compiled or run. The GoogleTest sketches use helper names that may need adapting to the fixtures.

## 6. Improvement ideas

### Idea 1. Resume after a planned software reset, with no new search for the network

- Change: before a planned `esp_restart()` (OTA, configuration change), let a member save the resume snapshot that `TryDeepSleep` builds, with `wake_deadline = tick_at_save`, in place of the warm restart snapshot. `RestoreState` already handles it: it reads the persistent clock, continues the protocol clock and calls `ResumeAt`.
- Gain: `gain_resume_after_reset` (`LoRaMesher/Persist/Ideas.lean`). If the node is back within one superframe, its protocol clock is exactly `saved + r` for an absence of `r` ms, and `resumeAt_phase` puts it in the correct slot of the current superframe at once. Resynchronisation time goes from "listen until the next sync beacon, then validate" to 0 slots. Routes, link statistics, delivery windows and open reliable messages survive too, where a warm restart drops them.
- Cost and risk: it relies on `esp_rtc_get_time_us()` running through a software reset. A reboot longer than one superframe falls back to the warm restart, as today. The blob is larger (see D2).
- How the model led here: the resume proofs never use the fact that the node slept. They only use two readings of the persistent clock and the saved superframe start. So the same arithmetic is valid for any absence that the persistent clock survives. The theorem states that with a zero planned sleep the acceptance window is one superframe, which is longer than a reboot.

### Idea 2. Do not store the slot number of each slot

- Change: in `ResumeSnapshotCodec`, write 3 bytes per slot (type, target) and let the decoder number the slots by position. The scheduler always stores slot `i` at index `i` (slot_scheduler.cpp:258 and 478).
- Gain: `gain_slot_table_compact`: 2 bytes less per slot, exactly. `gain_slot_table_compact_roundtrip`: nothing is lost when the numbers are the positions. For the snapshot of D2 this is 306 bytes (4250 to 3944, inside the store). At 255 slots it is 510 bytes, room for 8 more neighbours with full statistics.
- Cost and risk: a new format version, so a blob of the old version is refused once after the update (cold start). The encoder should refuse a table whose numbers are not the positions.
- How the model led here: the size formula proven in `encodeResume_length` shows the slot table as the largest term after the routes. Looking for a field the decoder can rebuild, the slot number is the only one that is a pure function of the position. The round trip theorem confirms it.

### Not proposed

A further saving would be to skip the 33 statistics bytes for neighbours that are not on any used route. The model does not say which statistics the routing needs after resume, so this is not claimed.

## 7. Verification against the firmware

None of the findings of this report has been checked on the C++ yet. No failing test on the
real code exists for D1 to D5. Until one exists, each of them is a statement about the model.
