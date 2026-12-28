# Migration Guide

- [2.0.0 → 3.0.0](#200--300)
- [1.x → 2.0.0](#1x--200)
- [0.0.x → 1.0.0](#00x--100)

For protocol-level details (state machine, message formats, TDMA superframe,
routing), see [PROTOCOL_SPEC.md](PROTOCOL_SPEC.md). For the full release
summary, see [CHANGELOG.md](CHANGELOG.md).

## 2.0.0 → 3.0.0

> **Network upgrade is all-or-nothing.** The sync beacon has a new type
> (`0x41`, was `0x46`) and a new layout of 24 bytes with a wire version, layout
> flags, a hash of the slot configuration, a superframe counter and the
> priority and term of the manager. A 2.0.0 node does not handle the
> new type, so it never sees a 3.0.0 network. A 3.0.0 node refuses the old
> beacon and reports the network with reason `kLegacyFormat`. 2.0.0 and 3.0.0
> nodes cannot share a network. Flash every node in one window.
>
> The same holds for the network key. A node with a key and a node without
> one do not read each other's frames, and neither do two nodes with
> different keys. Give the key to every node of a network in the same window.

- `max_hops` is at most 15 (was 16). `Validate()` refuses 16.
- Every node of a network must use the same `default_data_slots`,
  `max_data_slots`, `max_network_nodes`, `discovery_slots_per_hop` and
  `min_superframe_slots`. A node with another value refuses the network and
  reports it through `SetIncompatibleNetworkCallback()` with reason
  `kConfigHash`. Set the callback while you update a network: it names the
  network a node does not join and why.
- The data band order (`setDataBandOrder()`) is taken from the manager. A
  member needs no setting.
- Application code that uses `LoraMesher` and `LoRaMeshProtocolConfig` keeps
  compiling. Code that fills `INetworkService::NetworkConfig` directly sets
  the slot limits through its `slots` member (`cfg.slots.max_network_nodes`).
- `max_network_nodes` counts the Network Manager, so a manager admits
  `max_network_nodes - 1` members. Raise the value by one to keep the number
  of members a 2.0.0 manager accepted.
- `SendBroadcast` returns `kInvalidParameter` for a payload whose frame would
  exceed `max_packet_size`. The largest payload is 245 bytes.
- A resume snapshot saved by 2.0.0 is discarded, and the node rejoins after
  the update. A warm-restart snapshot saved by 2.0.0 is discarded too, and
  the node starts cold.
- Reliable messages carry one more byte (`stream_epoch`, 6-byte prefix). The
  largest `SendReliable()` payload is 239 bytes (was 240) and the largest
  acknowledged `SendGroup()` payload 238 bytes (was 239). A longer payload
  returns an invalid message id, as before.
- The ping pong protocol is removed. Replace `withPingPongProtocol()` with
  `withLoRaMeshProtocol()`, and exchange application data with `Send()` and
  `SetDataCallback()`. A builder without a protocol step, and a default
  `ProtocolConfig`, now use the LoRaMesh protocol with its default
  configuration. `MessageType::PING` and `MessageType::PONG` no longer exist,
  and their values 0x23 and 0x24 stay reserved. The full list of removed names
  is in [CHANGELOG.md](CHANGELOG.md).
- The library logs WARNING and ERROR lines by default (it logged DEBUG and
  up). Add `-DLORAMESHER_LOG_LEVEL=1` (INFO) or `=0` (DEBUG) to `build_flags`
  to get the earlier output. See the README section "Logging".
- `Send()` to a destination without a route returns `kNoRoute` and sends
  nothing. It used to return success. Code that sends right after joining
  has to handle the error: wait until `IsReadyToSend(destination)` succeeds,
  or retry. `SendReliable()` to such a destination returns a `MessageId` with
  `source == 0`. Group and broadcast sends need no route and are unchanged.
- `IsReadyToSend()` of a node that has just joined is not ready until its
  second sync beacon as a member, about one superframe. Code that polls it
  needs no change. Code that sends without asking loses that message as
  before.
- A node that a network does not admit gives it up after three join rounds.
  `IsJoinSuspended()` then returns true. A `NODE_ONLY` node asks again about
  every 256 superframes. An `AUTO` node creates its own network with a new
  network id.
- A member enters `FAULT_RECOVERY` after five missed sync beacons (was
  four), so a lost manager is noticed one superframe later.
- The default of `max_hops` is 5 everywhere. A node more than `max_hops`
  hops from the manager is not admitted. Raise the value on every node of
  the network for a deeper network.
- An application `IStateStore` can override `Capacity()` to report its size.
  With deep sleep enabled, `Configure` then warns when the configured limits
  allow a saved state that does not fit. The default reports no limit.
- The library no longer throws. `Builder::Build()` returns `nullptr` for an
  invalid configuration (it threw `std::invalid_argument`), so test the
  pointer: `if (!mesher) { /* the log names the reason */ }`.
  `Builder::Validate()` returns the reason as a `Result` without building.
  Remove `try` and `catch` blocks around configuration setters: a setter
  stores the value, and `IsValid()`, `Validate()` or `Build()` report a value
  out of range. A setter used to keep the old value when it refused the new
  one, so code that probed a value with a setter now has to call `IsValid()`
  after it. `ProtocolConfig::getLoRaMeshConfig()` no longer throws
  `std::bad_cast`, use `tryGetLoRaMeshConfig()` to test the type. On ESP32
  the library sources are compiled with `-fno-exceptions`, so an exception
  that leaves one of your callbacks ends the program. Catch it inside the
  callback, or add `-DLORAMESHER_KEEP_EXCEPTIONS` to `build_flags`. See the
  README section "Building without C++ exceptions".
- Listen windows are on by default. A node keeps its radio in receive mode
  at the start of a slot and sleeps the radio when no frame arrives, and a
  frame it would start more than one guard time and 100 ms into its slot
  stays queued for its next slot (`TX skip` in the log). Use one setting on
  all nodes of a network. `config.protocol.setShortListenWindow(false)`
  brings back whole slots. See the README section "Listen Windows".
- Every node counts its time on air against a limit, 1 % of one hour by
  default. Join frames wait in their queue while the node is at the limit.
  Sync beacons, routing frames and data are never held. Set the limit of
  your sub-band with `Builder::withDutyCycleLimit()`.
- The upgrade window also covers the reliable prefix: a 2.0.0 node misreads
  a 3.0.0 reliable message, as it misreads the beacon.

### Authenticated mode

Authenticated mode is new and changes nothing for a node without a network
key. It has run in host tests and on 16 boards with one radio and one
modulation, and is not yet recommended for field use. To try it:

- Call `withNetworkKey()` with the same 16-byte key on every node of the
  network, and flash them in one window. A node with a key and a node
  without one ignore each other, so a network cannot be moved node by node.
- On a platform other than ESP32, pass a store for the 20-byte record of the
  mode with `withSecurityStore()`.
- The largest payload is 4 bytes smaller. Read it with
  `GetMaxDataPayloadSize()`. The sync beacon is 36 bytes (24 without a
  key), and a `max_packet_size` below 36 is raised to 36.
- Check the result of `Build()` and of `Start()`. With a key, a
  configuration that is not valid gives `nullptr` from `Build()`, and a
  mode that cannot start gives an error from `Start()`. The node does not
  fall back to frames without tags. A protocol setting out of range no
  longer throws `std::invalid_argument` from the builder, with or without
  a key: `Build()` logs the reason and returns `nullptr`. Code that caught
  the exception has to test the pointer.
- Do not erase the NVS of a node and keep its key. The record of the terms
  and join challenges it used is lost with the erase. Install a new key on
  all nodes after an erase, and use one key per network.
- A node that sleeps needs a sleep clock of at most 41 ppm (a 32 kHz
  crystal) with the default largest superframe. `Validate()` says so
  otherwise.
- Keep the guard time at the default of 50 ms or above. `Validate()`
  refuses a network key with a shorter one, because the timing of the mode
  has to absorb the latency of the radio.
- Every member joins again after a change of network manager, and a member
  whose beacons arrive later than its timing limit twice in a row joins
  again too. Watch `GetSecurityStats().late_beacon_rejoins` and
  `timing_rejoins` during your first runs on hardware.
- The code of the mode adds about 37 kB of flash to every build. A product
  that will never use a key can leave it out with
  `-DLORAMESHER_ENABLE_AUTHENTICATED_MODE=0`.
- With a key every frame is encrypted as well as tagged. There is no
  setting for it and no extra byte on the air. A build of this branch from
  before the encryption (frames with a tag and readable content, type
  bytes 0x91, 0xC1 and so on) and a build with it (0x99, 0xC9) do not work
  together, also with the same key: each refuses the frames of the other
  by their type byte and counts them in `rx_malformed`, no node of one
  sees the beacons of the other, and they form two networks on one
  channel. Flash every node of a network in one window. The key and the
  stored record stay as they are.
- A tool that reads frames off the air sees only the type byte, the size
  byte and the tag. The README says how to decode a frame with the key.
  `PKT_TX` and `PKT_RX` lines in the log of a node keep the real
  addresses. Their type byte has bits 7 and 3 set (0x99 for `DATA`). A
  frame that is refused before it is decrypted is logged as
  `PKT_RX_REFUSED` with its type, its size and a word for the reason. A
  node with a key writes `PKT_RX` only for frames it opened, so a tool
  that counts these lines counts fewer frames than without a key.
- A join answer that does not verify with the challenge of the node that
  waits for one is counted in `join_other_answers` and no longer in
  `rx_auth_failed`, because its destination is encrypted.
- The mode does not hide data from a node that holds the key, does not
  stop such a node, and does not help against jamming or traffic analysis.
  An application that needs data hidden between two nodes encrypts its own
  payload. The README lists the limits.

See [CHANGELOG.md](CHANGELOG.md) for the full list of changes.

## 1.x → 2.0.0

The application API of 1.x keeps compiling against 2.0.0 (see
[`GetSlotTable()`](#getslottable) for the one call whose result must be stored
differently); the changes that need attention are on the air, in the
configuration and addressing, and in the lower-level `LoRaMeshProtocol` API.

> **Network upgrade is all-or-nothing.** 2.0.0 changes the wire format:
> `ROUTE_TABLE` headers carry the sender's control-slot index (header fields
> grow from 6 to 7 bytes), TDMA data slots are assigned by control-slot index,
> `JOIN_REQUEST` and `NM_CLAIM` no longer carry a battery level, and the new
> `DATA_RELIABLE`, `DATA_GROUP` and `ACK` messages exist. 1.x and 2.x nodes
> cannot share a network — flash every node in one window.

### Configuration

| Setting | 1.x | 2.0.0 |
|---|---|---|
| `default_data_slots` | default 1 | default 2; **must be identical on every node** (the data band is laid out from it) |
| `max_data_slots` | — | new: total data-slot budget of the superframe (default 100); `setMaxDataSlots()` or the last `LoRaMeshProtocolConfig` constructor argument |
| `max_packet_size` | as configured | capped to the physical limit of the spreading factor |
| `SubslotConfig::strategy` | `HOP_BASED` available (struct default) | `HOP_BASED` removed; use `ADDRESS_HASH` (struct and sync-beacon default) or `ADDRESS_MODULO` |

If you set `default_data_slots` explicitly, set the same value on every node.

### Addressing

- A configured node address must be unicast: `0x0001`–`0x7FFF`, or `0` to
  auto-assign. `0x8000`–`0xFFFE` are group addresses and `0xFFFF` is
  broadcast; configuring one of them now fails validation.
- Addresses generated from the hardware ID are folded into the unicast range.
  A device whose 1.x address was `0x8000` or above gets that address with the
  top bit cleared — update any pre-designated Network Manager address or
  stored peer address that was derived on such a device.
- `SendReliable()` accepts unicast destinations only; use
  `SendGroup(..., GroupSendOptions)` with `request_acks` for groups.

### Radio

- Update RadioLib to 7.7.1 or newer.
- `RadioConfig::CreateDefaultSx1268()` now uses 433 MHz (the SX1268 covers
  410–810 MHz); 1.x used 869.9 MHz, which the chip cannot tune to.
- `RadioType::kSx1268` was inserted before `kMockRadio`. Code that stores or
  compares `RadioType` numerically must be updated.

### `GetSlotTable()`

`LoraMesher::GetSlotTable()` returns a `std::vector<SlotAllocation>` snapshot
instead of a `std::span` into the live table. Store the result by value:

```cpp
auto table = mesher->GetSlotTable();        // OK: owns the snapshot
// std::span<const SlotAllocation> t = mesher->GetSlotTable();  // dangles
```

### Network Manager merge

1.x merged two independently formed networks when they came into range. From
2.0.0 on two networks stay separate: a node that already belongs to a network
ignores another network's beacons. 3.0.0 removes the unused merge code.
Configure one node as `NETWORK_MANAGER` and every other node as `NODE_ONLY`
(see *Deployment Tips* in the README) so a deployment forms a single network.
`PROTOCOL_SPEC.md` §6.1.3 says how to make one network out of two.

Do not use `NodeRole::AUTO`. It remains the default for compatibility, but
losing the Network Manager can split an `AUTO` mesh into networks that stay
separate. `Start()` logs a warning when the role is `AUTO`.

### Restarting with `Stop()` / `Start()`

`Stop()` followed by `Start()` restarts the node; you no longer need to build
a new `LoraMesher` instance. `Stop()` discards the network state, queued
messages and pending reliable deliveries, so the restarted node rejoins a
network from scratch unless `SaveState()` stored a snapshot before `Stop()`;
`Start()` restores it. `Start()` now returns the protocol's error when the
protocol fails to start, instead of reporting success.

### `LoRaMeshProtocol` API

Only relevant if you use the protocol object directly instead of `LoraMesher`.

- `GetNetworkNodes()` returns a snapshot copy of the routing table;
  `GetNetworkNodesCopy()` is removed — call `GetNetworkNodes()` instead.
- Route-update callbacks (`SetRouteUpdateCallback`) run while the routing table
  is locked: they must not call back into the routing table or the network
  service.
- `GetSlotTable()` returns a `std::vector` snapshot (see above).
- A custom `IRoutingTable` must implement `SetMaxHops(uint8_t)`.
- `JoinRequestMessage::Create()` and `NMClaimMessage::Create()` no longer take
  a battery level.
- The unimplemented interfaces `IJoinService`, `INetworkDiscoveryService` and
  `ISlotManagementService` are removed.
- `RTOS::CreateTask()` takes the stack size in bytes on every FreeRTOS port.

### New in 2.0.0

- Reliable unicast: `SendReliable(dst, data, ReliableOptions)` returns a
  `MessageId`; `SetDeliveryCallback(...)` reports delivered (with round-trip
  time) or failed.
- Group multicast: `JoinGroup` / `LeaveGroup` and
  `SendGroup(group, data, GroupSendOptions)`, optionally acknowledged, with
  per-responder outcomes and `max_retries` re-floods.
- `SetDataCallbackEx(const ReceivedData&)` reports the same messages as
  `SetDataCallback`, with the destination (this node, a group or broadcast),
  the sender's sequence number and the hops travelled. A `MessageId`
  identifies a sent message by source, sequence and destination.
- `examples/reliable_example` and `examples/group_example` show the reliable
  and group APIs.

## 0.0.x → 1.0.0

LoRaMesher 1.0.0 is a complete rewrite. The public API, configuration model,
and wire protocol have all changed — your `0.0.x` sketch will not compile
against 1.0.0, and a `0.0.x` node cannot talk to a 1.0.0 node on the air. This
guide walks through what to update in user code.

> **Network upgrade is all-or-nothing.** Wire formats are incompatible. Plan
> to flash every node in a deployment in one window — mixed-version networks
> will not form.

### At a glance

| Concern | 0.0.x (`v0.0.11-legacy`) | 1.0.0 |
|---|---|---|
| Header | `#include "LoraMesher.h"` | `#include "loramesher.hpp"` (namespace `loramesher`) |
| Instance | `LoraMesher& r = LoraMesher::getInstance();` | `auto m = LoraMesher::Builder()...Build();` (`std::unique_ptr`) |
| Init | `r.begin(cfg); r.start();` | `Result r = m->Start();` |
| Send | `r.createPacketAndSend<T>(dst, ptr, n)` (void) | `Result r = m->Send(dst, std::vector<uint8_t>);` |
| Broadcast | `r.createPacketAndSend(BROADCAST_ADDR, ...)` | `Result r = m->SendBroadcast(payload);` |
| Receive | Task handle + `ulTaskNotifyTake` + queue poll | `m->SetDataCallback(cb);` |
| Cleanup | `r.deletePacket(pkt);` (mandatory) | automatic |
| Config | `LoraMesher::LoraMesherConfig` flat struct | `PinConfig` + `RadioConfig` + `LoRaMeshProtocolConfig` |
| Module enum | `LoraMesher::LoraModules::SX1276_MOD` | `RadioType::kSx1276` |
| Lifecycle | `standby()` / `start()` cycle | `Stop()` then rebuild |
| Errors | silent `void` returns | `[[nodiscard]] Result` |
| Payload type | `AppPacket<UserStruct>` (templated) | `std::vector<uint8_t>` (serialize yourself) |

### 1. Initialization

The singleton is gone, configuration is now three composed objects, and
`begin()` + `start()` collapse into a single `Builder().Build()` + `Start()`.

**Before (0.0.11):**
```cpp
#include "LoraMesher.h"

LoraMesher& radio = LoraMesher::getInstance();

void setupLoraMesher() {
    LoraMesher::LoraMesherConfig config = LoraMesher::LoraMesherConfig();
    config.loraCs  = 18;
    config.loraRst = 23;
    config.loraIrq = 26;
    config.loraIo1 = 33;
    config.module  = LoraMesher::LoraModules::SX1276_MOD;

    radio.begin(config);
    radio.setReceiveAppDataTaskHandle(receiveLoRaMessage_Handle);
    radio.start();
}
```

**After (1.0.0):**
```cpp
#include "loramesher.hpp"
using namespace loramesher;

std::unique_ptr<LoraMesher> mesher;

void setupLoraMesher() {
    PinConfig pins(/*cs=*/18, /*rst=*/23, /*dio0=*/26, /*dio1=*/33);
    RadioConfig radio(RadioType::kSx1276, /*freq_mhz=*/869.9F,
                      /*sf=*/7, /*bw_khz=*/125.0, /*cr=*/7,
                      /*power_dbm=*/6, /*sync=*/20, /*crc=*/true,
                      /*preamble=*/8);
    LoRaMeshProtocolConfig protocol;  // defaults are sensible

    mesher = LoraMesher::Builder()
        .withPinConfig(pins)
        .withRadioConfig(radio)
        .withLoRaMeshProtocol(protocol)
        .Build();
    if (!mesher) {
        Serial.printf("LoraMesher was not built: configuration refused\n");
        return;
    }

    if (Result r = mesher->Start(); !r) {
        Serial.printf("Start failed: %s\n", r.GetErrorMessage().c_str());
    }
}
```

Notes:
- `mesher` is a `std::unique_ptr<LoraMesher>` — share it via reference, not by
  value, and tear it down explicitly if you need to reconfigure.
- `Stop()` halts tasks; there is no `standby()` / resume. Rebuild the instance
  to restart.
- Board pinouts are documented in `README.md` under *Common board presets*.

### 2. Sending

`createPacketAndSend<T>(dst, ptr, n)` is replaced by `Send(dst, vector)` for
unicast and `SendBroadcast(vector)` for broadcast. Both return `Result` and
are `[[nodiscard]]` — the compiler will warn if you ignore the return value.

**Before:**
```cpp
struct dataPacket { uint32_t counter = 0; };
dataPacket* helloPacket = new dataPacket;

void loop() {
    helloPacket->counter = dataCounter++;
    radio.createPacketAndSend(BROADCAST_ADDR, helloPacket, 1);
    vTaskDelay(20000 / portTICK_PERIOD_MS);
}
```

**After:**
```cpp
struct DataPacket { uint32_t counter = 0; };

void loop() {
    DataPacket pkt{ .counter = dataCounter++ };
    std::vector<uint8_t> payload(reinterpret_cast<uint8_t*>(&pkt),
                                 reinterpret_cast<uint8_t*>(&pkt) + sizeof(pkt));

    if (Result r = mesher->SendBroadcast(payload); !r) {
        Serial.printf("Send failed: %s\n", r.GetErrorMessage().c_str());
    }
    vTaskDelay(20000 / portTICK_PERIOD_MS);
}
```

The payload is now a flat byte buffer — serialize your structs yourself
(plain `memcpy` for POD, or a real serializer for anything with pointers or
non-trivial alignment). The 0.0.x `AppPacket<T>` template is gone.

For deterministic timing, query the next slot:
```cpp
uint32_t wait_ms = mesher->GetTimeUntilNextDataSlot();
vTaskDelay(pdMS_TO_TICKS(wait_ms));
auto r = mesher->Send(dst, payload);
```

### 3. Receiving

The task-handle + `ulTaskNotifyTake` + queue-poll + `deletePacket` pattern is
replaced by a single callback registration.

**Before:**
```cpp
TaskHandle_t receiveLoRaMessage_Handle = NULL;

void processReceivedPackets(void*) {
    for (;;) {
        ulTaskNotifyTake(pdPASS, portMAX_DELAY);
        while (radio.getReceivedQueueSize() > 0) {
            AppPacket<dataPacket>* packet =
                radio.getNextAppPacket<dataPacket>();
            // ... use packet->payload, packet->src, packet->getPayloadLength()
            radio.deletePacket(packet);   // mandatory
        }
    }
}

xTaskCreate(processReceivedPackets, "RX", 4096, nullptr, 2,
            &receiveLoRaMessage_Handle);
radio.setReceiveAppDataTaskHandle(receiveLoRaMessage_Handle);
```

**After:**
```cpp
void OnDataReceived(AddressType source, const std::vector<uint8_t>& data) {
    // source = sender address, data = raw payload bytes
}

mesher->SetDataCallback(OnDataReceived);
```

> ⚠ The callback runs in the protocol context. Keep it short — for any
> non-trivial work, push the payload onto your own queue and drain it from a
> dedicated task. See `examples/queued_receive_example/` for a ready-made
> pattern.

You no longer need to call `deletePacket(...)` — payload lifetime is owned
by the library and the buffer is valid for the duration of the callback.

### 4. Configuration mapping

| 0.0.x field | 1.0.0 location |
|---|---|
| `config.loraCs` | `PinConfig(cs, …)` |
| `config.loraRst` | `PinConfig(_, rst, …)` |
| `config.loraIrq` | `PinConfig(_, _, dio0, …)` |
| `config.loraIo1` | `PinConfig(_, _, _, dio1)` |
| `config.module` | `RadioConfig(RadioType::kSx127x / kSx126x / …)` |
| `config.freq` | `RadioConfig(_, freq_mhz, …)` |
| `config.sf` | `RadioConfig(_, _, sf, …)` |
| `config.bw` | `RadioConfig(_, _, _, bw_khz, …)` |
| `config.cr` | `RadioConfig(_, _, _, _, cr, …)` |
| `config.power` | `RadioConfig(_, _, _, _, _, power_dbm, …)` |
| `config.syncWord` | `RadioConfig(_, _, _, _, _, _, sync, …)` |
| `config.preambleLength` | `RadioConfig(_, _, _, _, _, _, _, _, preamble)` |

Anything mesh-protocol related (timeouts, role, slot counts) lives on
`LoRaMeshProtocolConfig`. Defaults match the documented behavior; override
per-field as needed.

### 5. Removed APIs

| Removed (0.0.x) | Replacement (1.0.0) |
|---|---|
| `LoraMesher::getInstance()` | `LoraMesher::Builder()...Build()` → `std::unique_ptr<LoraMesher>` |
| `begin(LoraMesherConfig)` + `start()` | `Build()` (consumes configs) + `Start()` |
| `setReceiveAppDataTaskHandle(handle)` | `SetDataCallback(cb)` |
| `getReceivedQueueSize()` | none — payloads delivered via callback |
| `getNextAppPacket<T>()` | callback parameter `const std::vector<uint8_t>& data` |
| `deletePacket(packet)` | none — automatic |
| `createPacketAndSend<T>(dst, ptr, n)` | `Send(dst, vector)` / `SendBroadcast(vector)` |
| `standby()` / resume cycle | `Stop()` + rebuild instance |
| `LoraMesher::LoraMesherConfig` | `PinConfig` + `RadioConfig` + `LoRaMeshProtocolConfig` |
| `LoraMesher::LoraModules` enum | `RadioType` enum (`kSx1276`, `kSx1262`, …) |
| `AppPacket<T>` templated user packet | flat `std::vector<uint8_t>`; serialize on top |
| `BROADCAST_ADDR` macro | `SendBroadcast(...)` (no destination needed) |

### 6. New capabilities worth adopting

These have no 0.0.x equivalent — once your sketch compiles, look at the
[`README.md` API Usage](README.md#api-usage) section for full details:

- **Send-readiness probe** — `IsReadyToSend()` and `IsReadyToSend(dst)` return
  a `Result` describing whether the node is synchronized, has a TX slot, and
  knows a route to `dst`. Use it in your send loop instead of guessing.
- **TDMA timing** — `GetTimeUntilNextDataSlot()` and
  `GetDataSlotsPerSuperframe()` let you sleep until your slot opens.
- **Capability discovery** — `SetNodeCapabilities()` and
  `GetClosestGateway()` / `GetClosestNodeByCapability()` for role-aware
  routing (e.g. closest gateway for uplink).
- **Network introspection** — `GetRoutingTable()` and `GetNetworkStatus()`
  expose the routing state for diagnostics and dashboards.
- **Runtime role changes** — `SetNodeRole(NodeRole::NETWORK_MANAGER)` to
  promote/demote a node without rebooting. Pre-designating one NM at boot
  cuts time-to-network from ~30 s to immediate; see the *Deployment Tips*
  section in `README.md`.

### 7. Protocol incompatibility

The 1.0.0 wire format introduces TDMA superframes, sponsor-based join, NM
election with merge handling, and link-quality-weighted routing. **A 0.0.x
node will not see, route, or respond to any 1.0.0 traffic, and vice versa.**
Plan deployments accordingly:

- Flash every node in a network during one upgrade window.
- Field-test on a small lab network before rolling out.
- See [PROTOCOL_SPEC.md](PROTOCOL_SPEC.md) for the wire format, state
  machine, and timing rules.

### Reference: complete before/after

A complete 0.0.x → 1.0.0 conversion of the canonical "broadcast a counter"
example is the difference between `examples/Counter/` on the
`v0.0.11-legacy` tag and `examples/simple_example/` on `main` — diff them
side-by-side if you want a single reference point.
