<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/logo-dark.png">
    <source media="(prefers-color-scheme: light)" srcset="docs/assets/logo-light.png">
    <img src="docs/assets/logo-light.png" alt="LoRaMesher logo" width="180" />
  </picture>
</p>

<h1 align="center">LoRaMesher</h1>

[![CI](https://github.com/LoRaMesher/LoRaMesher/actions/workflows/test.yml/badge.svg)](https://github.com/LoRaMesher/LoRaMesher/actions/workflows/test.yml)
[![Format](https://github.com/LoRaMesher/LoRaMesher/actions/workflows/format-check.yml/badge.svg)](https://github.com/LoRaMesher/LoRaMesher/actions/workflows/format-check.yml)
[![Coverage](https://img.shields.io/endpoint?url=https://gist.githubusercontent.com/jaimi5/b11f5ac09eb514904c15bbc9db6004b7/raw/loramesher_coverage.json)](https://github.com/LoRaMesher/LoRaMesher/actions/workflows/test.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-blue.svg)](https://en.cppreference.com/w/cpp/20)
[![ESP32](https://img.shields.io/badge/Platform-ESP32-green.svg)](https://www.espressif.com/en/products/socs/esp32)
[![Native](https://img.shields.io/badge/Platform-Native%20(Linux%2FmacOS)-blue.svg)](#testing--analysis)
[![RadioLib](https://img.shields.io/badge/RadioLib-7.x-orange.svg)](https://github.com/jgromes/RadioLib)
[![Discord](https://img.shields.io/badge/Discord-Join-5865F2?logo=discord&logoColor=white)](https://discord.gg/c45FbC6qg8)

A C++20 mesh networking library for LoRa nodes, built on a TDMA-based distance-vector routing protocol. Uses [RadioLib](https://github.com/jgromes/RadioLib) for radio communication and FreeRTOS for task scheduling.

You can join LoRaMesher's and LoRaChat's developers and users on **[Discord](https://discord.gg/c45FbC6qg8)**.

> **Upgrading?** A whole network upgrades together. A 2.x node cannot read the frames of 3.0.0 and a 3.0.0 node refuses the beacon of 2.x, so flash every node in one window. A network with a key and a node without that key do not read each other either. 2.0.0 changed the wire format too, and 1.0.0 was a full rewrite of 0.0.x. See [MIGRATION.md](MIGRATION.md) for the upgrade paths. Per-version changes live in [CHANGELOG.md](CHANGELOG.md); the wire protocol is documented in [PROTOCOL_SPEC.md](PROTOCOL_SPEC.md).

---

## Table of Contents

- [Features](#features)
- [Quick Start](#quick-start)
- [API Usage](#api-usage)
  - [Initialization](#initialization)
  - [Receiving Packets](#receiving-packets)
  - [Sending Packets](#sending-packets)
  - [Reliable and Group Messaging](#reliable-and-group-messaging)
  - [Timing-Aware Sending (TDMA)](#timing-aware-sending-tdma)
  - [Silent Windows (Second Radio)](#silent-windows-second-radio)
  - [Restarts: OTA Updates and Deep Sleep](#restarts-ota-updates-and-deep-sleep)
  - [Listen Windows (Radio Energy)](#listen-windows-radio-energy)
  - [Diagnostics & Advanced](#diagnostics--advanced)
  - [Deployment Tips](#deployment-tips)
- [Configuration](#configuration)
  - [Building without C++ exceptions](#building-without-c-exceptions)
  - [Network presets](#network-presets)
- [Testing & Analysis](#testing--analysis)
  - [PlatformIO (recommended)](#platformio-recommended)
  - [CMake](#cmake)
  - [ASAN / UBSAN](#addresssanitizer--undefinedbehaviorsanitizer)
  - [TSAN](#threadsanitizer)
  - [Coverage](#profiling--code-coverage-llvm)
  - [XRay Profiling](#function-profiling-llvm-xray)
  - [Static Analysis](#static-analysis-clang-tidy)
  - [CI Gates](#ci-gates)
  - [Network Stress Test](#network-stress-test)
- [Contributing](#contributing)
- [Protocol Design](#protocol-design)
- [Citation](#citation)
- [License](#license)

---

## Features

- **Mesh routing** — distance-vector protocol with automatic route discovery and maintenance
- **TDMA superframe** — deterministic slot scheduling; nodes sleep when not transmitting
- **Short listen windows**: a node listens to the start of a slot and sleeps its radio when no frame arrives (on by default, see [Listen Windows](#listen-windows-radio-energy))
- **Auto join / network formation** — nodes discover nearby networks or create a new one
- **Network manager election** — distributed NM election with configurable priority (see the [`AUTO` role warning](#use-one-network_manager-and-node_only-everywhere-else) before relying on it)
- **Warm restart** — keep the network id, member slots and sequence numbers across OTA reboots and deep sleep (`SaveState()`)
- **Runtime role changes** — promote a node to `NETWORK_MANAGER` or demote it back to `NODE_ONLY` at runtime via `SetNodeRole()`
- **Capability-aware discovery** — find the closest gateway or any node matching a capability bitmap (`GetClosestGateway`, `GetClosestNodeByCapability`)
- **Multi-module support** — SX1262, SX1268, SX1276, SX1278, SX1280 via RadioLib
- **Desktop simulation** — full native test environment with hardware mocks, no hardware required
- **Broadcast messaging** — TTL-based flooding with per-node de-duplication
- **Authenticated mode** (on when you set a network key) — a 4-byte authentication tag on every frame and every frame encrypted, made with a network key. Every node with the key reads everything: see [its limits](#authenticated-mode)
- **Memory-safe** — tested under ASAN, UBSAN, and TSAN; no heap allocations per packet on ESP32
- **LLVM coverage** — instrumented test environment with `llvm-cov` HTML/text reports

---

## Quick Start

### PlatformIO (recommended)

1. Install [Visual Studio Code](https://code.visualstudio.com/) and the [PlatformIO extension](https://platformio.org/install/ide?install=vscode).
2. Clone this repository.
3. Open PlatformIO Home → **Projects** → **Add Existing** → pick the example below that matches your use case.
4. Build with PlatformIO (⌘/Ctrl+Alt+B). The examples pin `platform = espressif32@8.0.0` and are tested with RadioLib 7.8.1.
   The library is also compiled with `platform = espressif32@6.5.0` (GCC 8.4, Arduino core 2.0.14): `examples/simple_example` builds there for `ttgo-lora32-v1`. Other platform versions are not built.
5. Upload to your LoRa board (tested on TTGO T-Beam v1.1).

| Example | Use when |
|---|---|
| `examples/simple_example` | First time with the library — minimal Builder + callback flow |
| `examples/queued_receive_example` | RX should be handled in a separate FreeRTOS task instead of inside the callback |
| `examples/battery_optimized_example` | Battery-powered nodes that sleep between TDMA slots |
| `examples/reliable_example` | Messages must be acknowledged — `SendReliable()` with delivery outcomes |
| `examples/group_example` | One message to many nodes — `JoinGroup()` / `SendGroup()` with member acknowledgements |
| `examples/gateway_uplink` | A gateway with a second radio — forwards mesh data in the node's silent windows (`GetNextSilentWindow()`), second link stubbed |
| `examples/preset_example` | The radio settings and the superframe should come from a network preset: you say what the network is for |
| `examples/network_key_example` | Frames should carry a tag and be encrypted with a network key: `withNetworkKey()`, new and not yet recommended for field use |
| `examples/SimpleMesh` | You use the Arduino IDE: the simple example as one sketch |

### Arduino IDE

LoRaMesher is an **ESP32-only** library and requires a **C++20** toolchain.

1. Install the **ESP32 Arduino core 3.x or newer** via Boards Manager. Core 3.x
   compiles at C++20 by default; **core 2.x compiles at C++11 and will not
   build this library** (the Arduino IDE has no per-library way to raise the C++
   standard).
2. Install the library: either download this repository as a ZIP and use
   **Sketch → Include Library → Add .ZIP Library…**, or (once it is listed)
   install **LoRaMesher** from **Tools → Manage Libraries…**.
3. Install the **RadioLib** dependency from **Tools → Manage Libraries…**.
4. Open **File → Examples → LoRaMesher → SimpleMesh**, select your ESP32 board,
   and upload.

---

## API Usage

### Initialization

LoRaMesher is configured via three config objects assembled with a fluent `Builder`:

```cpp
#include "loramesher.hpp"
using namespace loramesher;

// 1. Hardware pins (TTGO T-Beam v1.x — see presets below for other boards)
PinConfig pins(/*cs=*/18, /*rst=*/23, /*dio0=*/26, /*dio1=*/33);

// 2. Radio parameters: type, frequency (MHz), SF, BW (kHz), CR, power (dBm),
//    sync word, CRC, preamble length
RadioConfig radio(RadioType::kSx1276, 869.9F, /*sf=*/7, /*bw=*/125.0,
                  /*cr=*/7, /*power=*/6, /*sync=*/20, /*crc=*/true,
                  /*preamble=*/8);

// 3. Mesh protocol — defaults are sensible; override per-field if needed
LoRaMeshProtocolConfig protocol;

// 4. Build and start
std::unique_ptr<LoraMesher> mesher = LoraMesher::Builder()
    .withPinConfig(pins)
    .withRadioConfig(radio)
    .withLoRaMeshProtocol(protocol)
    .Build();
if (!mesher) {
    // Invalid configuration: the log names each value out of range,
    // and Builder::Validate() returns the same text as a Result
    return;
}

Result r = mesher->Start();
if (!r) {
    // r.GetErrorMessage() describes the failure
}
```

`Build()` returns `nullptr` for an invalid configuration and `Start()` is `[[nodiscard]] Result`; always check both. The library does not throw. `Stop()` parks the library's tasks, puts the radio to sleep and discards the network state, queued messages and pending reliable deliveries. Calling `Start()` again restarts the node, which then rediscovers and rejoins a network from scratch — unless `SaveState()` stored a snapshot before `Stop()`, which `Start()` restores (see [Restarts](#restarts-ota-updates-and-deep-sleep)). Both calls are idempotent.

**Common board presets:**

| Board | `PinConfig` | Radio | Notes |
|---|---|---|---|
| TTGO T-Beam v1.x | `(18, 23, 26, 33)` | `kSx1276` | |
| TTGO LoRa32 v1 | `(18, 14, 26, 33)` | `kSx1278` | |
| LILYGO T3 S3 v1.x | `(7, 8, 9, 33)` | `kSx1278` | |
| Heltec WiFi LoRa | `(18, 14, 26, 35)` | `kSx1276` | |
| Heltec WiFi LoRa V3 | `(8, 12, 14, 13, 9, 11, 10)` | `kSx1262` | Add `radio.setTcxoVoltage(1.8F);` |

> *Be aware of the radio frequency regulations in your region.*

---

### Receiving Packets

Register a callback that fires when data arrives:

```cpp
void OnDataReceived(AddressType source, const std::vector<uint8_t>& data) {
    // source = sender address
    // data   = raw payload bytes
}

mesher->SetDataCallback(OnDataReceived);
```

> ⚠ The callback runs in the protocol context. Keep the body small or hand the payload off to your own task — long-running work here will stall protocol processing.

For a ready-made pattern that pushes incoming payloads onto a queue and drains them from a dedicated FreeRTOS task, see `examples/queued_receive_example/`.

To also get the destination (this node, a group or broadcast), the sender's sequence number and the hops travelled, register `SetDataCallbackEx()`. It reports the same messages as one `ReceivedData`; when both callbacks are set, both fire:

```cpp
mesher->SetDataCallbackEx([](const ReceivedData& message) {
    // message.source, message.dest, message.seq, message.hops
    // message.payload is valid only during the callback
});
```

---

### Sending Packets

```cpp
std::vector<uint8_t> payload = {0x01, 0x02, 0x03};

// Unicast — routed via the mesh routing table
Result r = mesher->Send(destinationAddress, payload);
if (!r) { /* r.GetErrorMessage() */ }

// Broadcast — reaches all nodes via TTL-based flooding
Result rb = mesher->SendBroadcast(payload);
if (!rb) { /* ... */ }
```

Both `Send` and `SendBroadcast` are `[[nodiscard]]` — always check the returned `Result`. Common failure modes (node not yet synchronized, no TX slot allocated, unknown destination) come back as distinct error codes; use [`IsReadyToSend()`](#diagnostics--advanced) to probe before sending.

`Send` to a destination the routing table has no route to returns `kNoRoute` and transmits nothing. This is the case for a node that has not been announced yet (right after it or this node joined), for a node that left, and for an address outside the network. Check `IsReadyToSend(destination)` or retry after the next routing update. `SendReliable` to such a destination returns a `MessageId` with `source == 0`.

---

### Reliable and Group Messaging

`SendReliable()` asks the destination to acknowledge the message and retransmits until it does or the retries run out. `SendGroup()` floods one message to every member of a group (`0x8000`–`0xFFFE`), optionally collecting the members' acknowledgements. Both return a `MessageId` (`id.source == 0` means the send was rejected), and `SetDeliveryCallback()` later reports what happened to it:

```cpp
mesher->SetDeliveryCallback([](const LoraMesher::DeliveryResult& result) {
    // Delivered:         result.by acknowledged, result.rtt_ms round trip
    //                    (once per member for an acknowledged group send)
    // Failed:            no acknowledgement after all retries
    // GroupWindowClosed: group window ended, result.ack_count members answered
});

LoraMesher::MessageId id = mesher->SendReliable(dst, payload, ReliableOptions{});

mesher->JoinGroup(0x8001);
GroupSendOptions group_options;
group_options.request_acks = true;
LoraMesher::MessageId gid = mesher->SendGroup(0x8001, payload, group_options);
```

Acknowledgements for a group send are collected for `GroupSendOptions::window_ms`. Left at `0`, the window is derived from the network: `(max_retries + 2 × network depth + 1)` superframes.

A reliable message reaches the application once, however many attempts arrive. Every reliable message carries a stream epoch of its sender, so the messages a node sends after a restart are not taken for retransmissions of its previous run. A node that restarts with `SaveState()` always takes a new epoch. A node that restarts without stored state draws one and repeats the previous one about once in 256 restarts. The largest reliable payload is 239 bytes (238 for an acknowledged group message), less when `max_packet_size` is lower.

The three callbacks report different things:

| Callback | Reports |
|---|---|
| `SetDataCallback(source, data)` | Messages received by this node |
| `SetDataCallbackEx(const ReceivedData&)` | The same messages, with destination, sequence number and hops |
| `SetDeliveryCallback(const DeliveryResult&)` | What happened to this node's `SendReliable()` / acknowledged `SendGroup()` |

**Traffic budget.** Each node sends at most `GetDataSlotsPerSuperframe()` packets per superframe, and those slots also carry the messages it forwards and the ACKs it returns. A reliable message over `h` hops costs about `2h` transmissions; a group message costs about one transmission per node, plus the members' ACKs. Signs of overload are a `MessageId` with `source == 0`, `kQueueFull`, and `Failed` outcomes. Do not send at a fixed rate: send the next message after the previous outcome arrives and `GetTxQueueSize()` is 0, as the examples do.

See `examples/reliable_example` and `examples/group_example`.

---

### Timing-Aware Sending (TDMA)

LoRaMesher is TDMA-based — each node has assigned TX slots within each superframe. Sending just before your slot avoids waiting an extra superframe:

```cpp
// Wait until just before the next TX slot (default 200 ms guard time)
uint32_t wait_ms = mesher->GetTimeUntilNextDataSlot();
vTaskDelay(pdMS_TO_TICKS(wait_ms));
Result r = mesher->Send(dst, payload);
if (!r) { /* r.GetErrorMessage() */ }
```

Custom guard time:

```cpp
uint32_t wait_ms = mesher->GetTimeUntilNextDataSlot(/*guard_time_ms=*/100);
```

Multiple TX slots per superframe:

```cpp
uint8_t slots = mesher->GetDataSlotsPerSuperframe();
for (uint8_t i = 0; i < slots; i++) {
    vTaskDelay(pdMS_TO_TICKS(mesher->GetTimeUntilNextDataSlot()));
    Result r = mesher->Send(dst, payloads[i]);
    if (!r) { /* handle error */ }
}
```

Both functions return `0` when the node has not yet joined a network — pair them with `IsReadyToSend()` (see [Diagnostics & Advanced](#diagnostics--advanced)) for a robust send loop.

> **Light sleep:** the FreeRTOS tick count stops while the MCU light-sleeps, so `vTaskDelay()` and
> `delay()` end late. Time your waits with `millis()` or `esp_timer_get_time()` instead (see
> `examples/battery_optimized_example`).

---

### Silent Windows (Second Radio)

A node that carries a second radio (a satellite or cellular modem, another LoRa link) can use it
while the mesh schedule leaves the node silent. `GetNextSilentWindow()` reports the next run of
SLEEP slots of this node: the node neither transmits nor listens on the mesh in it.

```cpp
// Next window that holds a 900 ms transmission, 100 ms clear at each end
auto window = mesher->GetNextSilentWindow(/*airtime_ms=*/900, /*guard_ms=*/100);
if (window && window->time_until_start_ms == 0 &&
    mesher->IsSilentWindowValid(*window)) {
    second_radio.Send(frame);  // must be over within window->duration_ms
}
```

| Field of `SilentWindow` | Meaning |
|---|---|
| `time_until_start_ms` | Time until the window starts; `0` means it is open now |
| `duration_ms` | Length of the window, guards removed |
| `start_slack_ms` | A transmission of `airtime_ms` may start this long after the start and still ends inside the window |
| `start_ms` | Start on the library clock (`GetRTOS().getTickCount()`, not `millis()`) |
| `network_wide` | `true` inside the sleep band, where no node of the network has an active slot |
| `generation` | `GetSilentWindowGeneration()` at the time of the call |

- **Two kinds of window.** The sleep band of the superframe is SLEEP for every node; pass
  `network_wide_only = true` to get only that one (for a second link on the same band as the
  mesh). Without it the answer also uses SLEEP slots that only this node has, such as the data
  slots of nodes it does not hear, in which other nodes may transmit.
- **Validity.** The slot table is rebuilt when nodes join or leave. `IsSilentWindowValid(window)`
  returns `false` once the SLEEP slots changed, the schedule moved by more than the guard, the
  node lost synchronization, or the window ended. `GetSilentWindowGeneration()` is the counter
  behind it. Check right before using a window, or simply ask again.
- **Returns no window** while the node is not a synchronized member of a network, and when no
  run of SLEEP slots holds `airtime_ms` plus the guards.

What is **not** provided: no driver for a satellite modem or any other second radio, no change to
the mesh schedule (no slot is reserved, moved or extended for the second link), and no supervision
of the second radio. The application owns it and must be finished when the window ends: at its
next active slot the node uses the mesh whatever the second radio is doing. The sleep band is
silent only for nodes that follow this network's schedule. With `withPrepareSleepCallback()` the
MCU light-sleeps through SLEEP slots, so veto that sleep while the second radio is in use.

See `examples/gateway_uplink` for a gateway that queues mesh data and forwards it in silent
windows, with the second link behind a three-method interface and a stub that prints the frames.

---

### Restarts: OTA Updates and Deep Sleep

A reset normally makes a node start from scratch: a rebooted network manager forms a new network,
and every node restarts its message sequence numbers, so neighbours drop its first messages as
duplicates. With a state store the node saves a small snapshot (at most a few hundred bytes) right
before the reset and resumes in the same network afterwards:

```cpp
#include "loramesher.hpp"

auto mesher = LoraMesher::Builder()
    .withPinConfig(pins)
    .withRadioConfig(radio)
    .withLoRaMeshProtocol(protocol)
    // RtcStateStore survives deep sleep and esp_restart(); NvsStateStore
    // (flash) also survives a firmware update and power loss
    .withStateStore(std::make_shared<storage::NvsStateStore>())
    .Build();
if (!mesher) return;  // a setting was refused, see the log
mesher->Start();  // restores and erases the snapshot, if any

// Before an OTA reboot or deep sleep:
mesher->SaveState();  // before Stop(), which clears the state
esp_restart();        // or esp_deep_sleep_start()
```

| Store | Survives | Notes |
|---|---|---|
| `RtcStateStore` | deep sleep, `esp_restart()` | No flash wear; a new firmware image may move it, so use NVS for OTA |
| `NvsStateStore` | OTA update, any reset, power loss | One flash write per save; save before planned resets only |
| `MemoryStateStore` | protocol restart in the same process | Native builds and tests |

What a restart restores:

- **Network manager**: listens 1.5 superframes for its network (and joins a successor if one was
  elected meanwhile), then resumes the network under the same id. Members keep their control
  slots; slots of members that never come back are released after `node_timeout_ms`.
- **Every node**: continues its message sequence numbers, so nothing is dropped as a duplicate.
- **Members**: rejoin automatically; after a reset of the whole network they wait longer before
  forming a network of their own.

Members wait at least two superframes after losing the manager's beacons before electing a
successor, so a short reboot of the manager does not hand its role to another node. Routes,
timing and slot tables are learned again after every restart. See `PROTOCOL_SPEC.md` §6.5.

#### Deep sleep without rejoining

Members can deep-sleep through the long SLEEP run of each superframe and resume their place in the
mesh when they wake, without discovery or joining. The node saves its routes, link statistics,
slot table and message sequences (a few hundred bytes) in RTC memory before every sleep, and wakes
early enough to boot before its next active slot:

```cpp
auto mesher = LoraMesher::Builder()
    .withPinConfig(pins)
    .withRadioConfig(radio)
    .withLoRaMeshProtocol(protocol)
    .withStateStore(std::make_shared<storage::RtcStateStore>())
    .withDeepSleep()  // or withDeepSleep(policy) to tune it
    .Build();
if (!mesher) return;  // a setting was refused, see the log
mesher->Start();  // after a deep sleep: resumes the membership
```

| `power::DeepSleepPolicy` field | Default | Meaning |
|---|---|---|
| `min_sleep_ms` | 30000 | Shortest deep sleep; shorter SLEEP runs light-sleep |
| `boot_time_ms` | 1200 | Time from the wake-up to `Start()` resuming the protocol (T-Beam: about 850 ms, 900 ms at DEBUG) |
| `clock_drift_ppm` | 10000 | Worst-case error of the RTC sleep clock before it is calibrated (light sleep uses it too) |
| `calibrated_drift_ppm` | 3000 | Worst-case error once the node has calibrated its sleep clock |

- Only members deep-sleep, and only with an empty TX queue. The network manager stays awake or
  light-sleeps.
- The prepare-sleep callback is asked for `PowerState::DEEP_SLEEP` first; a veto lets the node
  light-sleep instead. A deep sleep ends in a reboot (`setup()` runs again), never in the wake-up
  callback.
- Deep sleep needs `RtcStateStore`: it is written before every sleep, so with `NvsStateStore`
  (flash) the node logs a warning and only light-sleeps.
- The saved state has to fit the store (4096 bytes for `RtcStateStore`). Its largest size is
  `747 + 5 × superframe slots + 67 × nodes` bytes: 33 nodes at 223 slots, 11 nodes at 512 slots.
  At start the node logs a warning when `max_network_nodes` and `max_superframe_slots` allow a
  state that does not fit, and `LoRaMeshProtocol::CheckResumeStateCapacity(config)` returns the
  same answer to your code. A node whose state does not fit stays awake and loses nothing. Set
  `max_network_nodes` and `max_superframe_slots` to what your network needs to get the guarantee.
- The node deep-sleeps through the SLEEP run that leads to its next beacon (usually the long run
  before the discovery band at the end of the superframe), so it is awake for the discovery band.
  After waking it listens, without transmitting, until a beacon confirms its schedule;
  `IsReadyToSend()` fails meanwhile, so check it before queueing messages.
- A message queued after the node's data slots of a superframe keeps it from deep-sleeping
  (it light-sleeps until the message is sent). Send right after the node becomes ready, as
  `examples/battery_optimized_example` does; `IsReadyToSend()` returns `kQueueFull` once the queue
  holds what the node's data slots carry in a superframe.
- Light and deep sleep run on the RTC clock, at different rates: the node learns the error of each
  from the beacons and corrects both kinds of sleep.
- Nodes stay awake (the radio still sleeps) until they have joined and heard three beacons in a
  row, while they relay a join, and, for the manager, until it answers a join.
- Set `boot_time_ms` to cover everything from the wake-up to `Start()`, your application's set-up
  included; a node that starts late misses its first slots, and the messages sent to it in them.
  One that wakes more than a superframe late rejoins through a warm restart.
- Deep sleep pays off only for long SLEEP runs (low duty cycles); a single light sleep per run
  already saves most of the energy. See `PROTOCOL_SPEC.md` §5.8.4 and
  `examples/battery_optimized_example` (`ENABLE_DEEP_SLEEP`).

### Listen Windows (Radio Energy)

A node knows when the sender of a slot starts: one guard time after the slot start, or at a subslot start. It keeps its radio in receive mode only around those offsets. The window closes once the radio has had time to report the header of the latest frame a sender may start. When no frame has started by then the radio sleeps for the rest of the slot. When one has, the radio stays on until the frame is read. This is on by default:

```cpp
// On by default. Off: the node listens to whole slots.
config.protocol.setShortListenWindow(false);
```

| SF (125 kHz, 50 ms guard) | Window of an empty slot | Slot of a 51 byte packet |
|---|---|---|
| 7  | about 180 ms | 250 ms |
| 10 | about 340 ms | 900 ms |
| 12 | about 890 ms | 3300 ms |

- Works on SX1262, SX1268, SX1276 and SX1278. A radio that cannot report an arriving frame listens to whole slots, with no setting to change.
- A node listens to whole slots while its timing is not confirmed: until its first sync beacon after joining, after a missed sync beacon, and after a deep-sleep resume until the next beacon.
- With MCU light sleep (a prepare-sleep callback) the windows grow by the allowance of the sleep clock since the last beacon. A node whose light-sleep clock is not calibrated yet, and a network manager, listen to whole slots from a light sleep until the next beacon (for the manager, the next superframe).
- A network manager listens to the whole sync slots of its members, where a beacon of another manager of its network would arrive. A node also listens to whole slots in an open superframe, at most one superframe in 16.
- A frame that the node would start later than its receivers wait for (more than one guard time and 100 ms into the slot) stays queued for the node's next slot. This is the start limit of authenticated mode, and with listen windows it also holds without a network key. The log line starts with `TX skip`.
- Works with a network key. The windows of sync and discovery slots follow the longer frames of authenticated mode. A node whose schedule was moved by beacons since its timing proof widens its windows by that amount, and listens to whole slots when the amount passes the guard time. A frame that starts after the window is not heard, so `rx_late_start` counts fewer frames than with whole slots.
- Use the same setting on all nodes of a network. A node with the option off still hears everything, and a frame it starts late can be missed by the others.
- Seen on boards: 16 SX1276 boards at SF10 ran 4 hours with listen windows and 3 hours with whole slots on the same day, with the same delivery (99.5 %) and no fallback to whole slots. The largest transmit start was 72 ms into the slot against a limit of 150 ms, so a sender in the last third of its range was not seen on boards. Energy figures for listen windows are calculated, not measured.
- The saving grows with the spreading factor, since the window is a smaller part of a longer slot. By calculation, not yet measured on a board, the radio of a leaf node at SF10 with all slots in use draws 6.3 mA on average with windows and 9.8 mA without, 35 % less. The MCU is not part of this: it sleeps in SLEEP slots as before.

See `PROTOCOL_SPEC.md` §5.8.5 for the window formulas.

### Diagnostics & Advanced

The methods below are public on `LoraMesher` and useful once the basic flow is working.

**Node identity**

```cpp
AddressType me = mesher->GetNodeAddress();

// Available before Build() — useful for role-based wiring driven by address
AddressType derived = LoraMesher::GenerateAddressFromHardware();
```

**Routing table & network status**

```cpp
std::vector<RouteEntry> routes = mesher->GetRoutingTable();
NetworkStatus status = mesher->GetNetworkStatus();
// status fields: current_state, network_manager, current_slot,
//                connected_nodes, is_synchronized, time_since_last_sync_ms
```

`RouteEntry` fields: `destination`, `next_hop`, `hop_count`, `link_quality`, `last_seen_ms`, `is_valid`, `capabilities`, `is_network_manager`, `last_rssi`, `last_snr`.

**Send readiness**

```cpp
if (Result r = mesher->IsReadyToSend(); !r) {
    // Not synchronized, no TX slot allocated, wrong protocol state,
    // waiting for a beacon after a deep-sleep resume, in the first
    // superframe after joining, or (kQueueFull) the queue already holds
    // what the node's data slots carry in a superframe.
}
if (Result r = mesher->IsReadyToSend(dst); !r) {
    // Same checks plus self-send rejection and route lookup (kNoRoute).
}
```

A node that has just joined owns data slots that its neighbours start listening to one superframe later, at their next sync beacon. `IsReadyToSend()` of the new node is not ready for that superframe. A message sent anyway in that superframe is likely lost, so wait for `IsReadyToSend` or use `SendReliable`.

When the destination overload reports `kNoRoute`, `Send()` to that destination returns the same error and transmits nothing.

**A network that does not admit the node**

A node that is rejected (the network is full, or the node is beyond `max_hops`) or never answered waits 2 and then 4 superframes between its join rounds and gives the network up after the third. From then on `mesher->IsJoinSuspended()` returns true. A `NODE_ONLY` node keeps listening and asks again about every 256 superframes. An `AUTO` node creates a network of its own with a new network id, which clears the flag.

**Runtime role changes**

```cpp
Result r = mesher->SetNodeRole(NodeRole::NETWORK_MANAGER);  // queued, applied at safe point
NodeRole current = mesher->GetNodeRole();
```

Transitions:
- `NODE_ONLY`/`AUTO` → `NETWORK_MANAGER` before joining: node creates a network immediately.
- `NODE_ONLY`/`AUTO` → `NETWORK_MANAGER` while joined: broadcasts NM_CLAIM; an incumbent NM with a worse election priority surrenders and its members re-elect the claimant (same-network election).
- `NETWORK_MANAGER` → `NODE_ONLY`/`AUTO` while NM: surrenders and triggers a re-election (~5 superframes of disruption).
- `AUTO`/`NETWORK_MANAGER` → `NODE_ONLY` during an election (backoff running or claim sent): the election is cancelled and the node goes back to discovery.

Avoid switching nodes to `AUTO` at runtime; see the warning in [Deployment Tips](#use-one-network_manager-and-node_only-everywhere-else).

**Capability-based discovery**

```cpp
mesher->SetNodeCapabilities(NodeCapabilities::GATEWAY);

auto gw   = mesher->GetClosestGateway();                          // std::optional<RouteEntry>
auto sens = mesher->GetClosestNodeByCapability(NodeCapabilities::SENSOR);
```

**Queue introspection**

```cpp
size_t pending_tx = mesher->GetTxQueueSize();
size_t pending_rx = mesher->GetRxQueueSize();
```

**Duty cycle ledger**

Every node adds up the time on air of all the frames it sends (its own and the ones it forwards) over a sliding window and compares the sum with a limit. The defaults are one hour and 1 %, which is 36 s of airtime per hour.

```cpp
DutyCycleStatus duty = mesher->GetDutyCycleStatus();
// duty.airtime_ms  time on air inside the window
// duty.budget_ms   what the limit allows in one window (36000 by default)
// duty.duty_cycle  airtime / window (0.01 is 1 %)
// duty.usage       airtime / budget (1.0 means the limit is reached)
// duty.held_frames join frames that waited for a later slot because of the limit
// duty.holding     true while join frames wait

uint32_t used_ms = mesher->GetAirtimeUsedMs();

// Time until a frame of 60 bytes on the air fits the limit:
// 0 = now, UINT32_MAX = the frame alone exceeds the budget
uint32_t wait_ms = mesher->GetTimeUntilFrameAllowed(60);
```

Another limit or window is set on the builder, for example 10 % for a network in the 869.40 to 869.65 MHz sub-band:

```cpp
auto mesher = LoraMesher::Builder()
    .withLoRaMeshProtocol(mesh_config)
    .withDutyCycleLimit(0.10f)            // window stays one hour
    .Build();
if (!mesher) return;  // a setting was refused, see the log
```

What it does and does not do:
- It **holds back join frames** when the limit is reached. A frame of a discovery slot (join request, join answer, election claim) that does not fit the budget waits in its queue and is tried again in the next discovery slot. `duty.held_frames` counts them and `duty.holding` is true while they wait. One `DUTY hold start` and one `DUTY hold end` line are logged at INFO.
- It **never holds** a sync beacon, a routing frame or a data frame. If those alone are past the limit the node keeps sending, join frames included, and logs one `DUTY over limit` warning per window. Staying inside the limit with them is up to the configuration (`target_duty_cycle`) and to how much the application sends.
- The guarantee is the figure per node over the configured window, by counting. A reading over a shorter window is not covered: a node can send a whole window's budget in a burst.
- The airtime is computed from the radio configuration and the frame length, not read from the radio.
- The account is kept in RAM and starts empty after a reset or a wake-up from deep sleep, so a node that deep-sleeps under-reports.
- It keeps one account for the node and does not know about sub-bands.
- The old edge of the window moves in steps of one sixtieth of the window (one minute by default), so the value can include up to that much extra history. It is never below the airtime of the window.

See `PROTOCOL_SPEC.md` §9.5.

**Message pool (no heap use while the node runs)**

The node allocates the storage for every received, queued and forwarded frame once, at `Start()`, and takes nothing from the heap for frames while it runs. This message pool is on by default.

```cpp
LoRaMeshProtocolConfig mesh_config;
// Optional: back to one heap allocation per frame, as before the pool.
// This path is kept for one release and is planned to be removed.
// mesh_config.setMessagePoolEnabled(false);
// Optional: number of message blocks. 0 (default) sizes the pool so that
// the receive queue and the transmit queues can all be full at once (56).
// mesh_config.setMessagePoolBlocks(32);

// Later, from the application:
MessagePoolStats pool = mesher->GetLoRaMeshProtocol()->GetMessagePoolStats();
// pool.messages.capacity         blocks in the pool
// pool.messages.in_use           blocks in use now
// pool.messages.high_water_mark  most blocks in use at once since start
// pool.messages.exhausted_count  frames refused because no block was free
// pool.long_messages.*            the same for the two full-size blocks that
//                                take frames above the node's packet limit
// pool.events.*                  the same for radio events
// pool.storage_bytes             bytes the pool took from the heap at start
```

What it does and does not do:
- The frames on the air are the same with and without the pool.
- A block holds one frame of the largest packet the node allows: `max_packet_size`, after the cap of the spreading factor. On ESP32 that is about 16.2 KB for the default 56 blocks at SF7 and SF8 (242 byte packets), 9.1 KB at SF9 (115 bytes) and 5.6 KB at SF10 to SF12 or with `setMaxPacketSize(51)`. The `Message pool: ...` line at INFO level gives the size at start.
- A frame longer than the node's own packet limit (received from a node that allows more, for example) does not fit a message block. It takes one of two full-size blocks, which are part of the sizes above. When both are in use such a frame is dropped and counted in `long_messages.exhausted_count`. Nodes of one network should use the same `max_packet_size`.
- When no block is free the frame is dropped and counted in `exhausted_count`. `Send()` then returns `kMemoryError`. The node never waits for a block and never takes one from the heap in its place.
- A `high_water_mark` well under `capacity` after a long run means `setMessagePoolBlocks()` can be lowered.
- The node also reserves its working memory at `Start()`: the copies of the routing table it works on, the routing slice it sends and the list of join requests. In host tests with the pool the library then takes nothing from the heap while a network forms, while a node joins, while a node leaves and under traffic.
- With a network key the node copies each frame into a heap buffer to encrypt it and to decrypt it. The frame itself still comes from the pool. The host tests that count allocations run without a key.
- Still on the heap after `Start()`: what a call of the application asks for (`GetRoutingTable()` and the other getters that return a copy, a new callback), a change of configuration, `Stop()` and a new `Start()`, and the application's own code.

**Interrupt-driven transmit**

The protocol task hands a frame to the radio and goes on. The radio's interrupt at the end of the frame returns the radio to receive or sleep. Before, the task waited inside the radio call until the frame had left: 453 ms for a 20-byte frame at SF10, for example.

This is the default when the radio can do it. The four supported radio modules can (SX1276, SX1278, SX1262, SX1268: the interrupt line that reports a received frame also reports a sent one). A radio that cannot, such as a custom `IRadio` without `StartSend()`, keeps the blocking transmit without any setting.

```cpp
LoRaMeshProtocolConfig mesh_config;
// Optional: force one mode whatever the radio reports
// mesh_config.setInterruptDrivenTransmit(false);  // always wait in the radio call
// mesh_config.setInterruptDrivenTransmit(true);   // always interrupt driven
// mesh_config.setTransmitModeAuto();              // the default

// Later, from the application:
bool interrupt_driven = mesher->GetLoRaMeshProtocol()->IsTransmitInterruptDriven();
auto tx = mesher->GetLoRaMeshProtocol()->GetInterruptTransmitStats();
// tx.started    frames handed to the radio
// tx.completed  frames the radio reported as sent
// tx.timed_out  frames ended by the timeout: no interrupt came
// tx.deferred   transmit turns passed because a frame was still in the air
```

What it does and does not do:
- The frames on the air are the same bytes. In the host tests they also leave at the same times.
- The frame starts one guard time after the slot start, counted from the slot start. The blocking transmit waits one guard time counted from the moment the slot handler reaches the wait, so its start is later by the time the handler took.
- If the radio raises no interrupt within the time on air plus 100 ms, the transmission is ended, counted in `timed_out`, and the radio goes back to receive or sleep.
- A frame is never cut short. Receive or sleep asked for while a frame is in the air is applied when it has left, and a frame whose turn comes meanwhile stays queued for the node's next slot (in a slot with subslots, only when the frame in the air ends at the subslot start or later). The MCU does not enter light or deep sleep while a frame is in the air.
- The `PKT_TX` log line has the same text. It is written right after the frame starts (the blocking transmit writes it just before).
- The frame is not loaded into the radio ahead of the slot. See `PROTOCOL_SPEC.md` §5.7.9.
- Not measured on hardware yet.

**Task health and the task watchdog**

The library runs three long-lived tasks: the protocol task, the superframe task and the radio event task. They are all the tasks it creates. Interrupt-driven transmit has no task of its own: the radio event task handles the end of a frame and wakes at the deadline of a frame in the air. In a network with a key the protocol task seals and checks every frame. Each task counts the passes of its own loop. The counters are always on and can be read at any time:

```cpp
TaskHealth health = mesher->GetTaskHealth();
// health.protocol_task_loops, superframe_task_loops, radio_task_loops
// health.watchdog_required_timeout_ms: the timeout this configuration needs
// health.superframes_since_last_slot: 0 while the slot schedule runs
```

A counter that stands still between two readings means that task no longer runs its loop. The protocol task passes at least every 100 ms and the superframe task at least once per slot, and never less than once every 5 s, while the protocol runs. The radio event task passes once per radio interrupt, so on a quiet channel its counter can stand still. No counter advances while the protocol is stopped or paused, or while the MCU sleeps.

A task can keep looping while the protocol makes no progress. The case seen on hardware is a slot schedule whose next slot start lies weeks ahead of the clock: the superframe task wakes every 5 s, finds no slot to start and waits again, and the node still reports that it is joined. The loop counters advance and the task watchdog is fed, so neither shows it. `time_since_last_slot_ms` and `superframes_since_last_slot` do: they give the time since the schedule last started a slot, which stays below one slot on a running node.

```cpp
TaskHealth health = mesher->GetTaskHealth();
if (health.superframes_since_last_slot >= 3) {
    // No slot for three superframes: the schedule stopped. The library
    // takes no action. Restarting the protocol or the node is the
    // application's decision.
}
```

The figure is 0 while the protocol is stopped. It is read from the 32-bit millisecond clock, so it wraps with that clock after 49.7 days. A light sleep longer than a superframe shows in it until the first slot after the wake up, so read it while the node is awake.

The automatic restart is a separate switch. The tasks can be put under the ESP-IDF task watchdog, which restarts the node when one of them stops looping. The switch is off by default. **Switch it on for a device nobody can restart by hand.** Leave it off on a device on the desk or under a debugger, where a restart hides the fault you want to see, and in an application whose callbacks can take longer than about a second. The short form takes the timeout the SDK was built with:

```cpp
auto mesher = LoraMesher::Builder()
    .withRadioConfig(radio)
    .withPinConfig(pins)
    .withLoRaMeshProtocol(mesh_config)
    .withTaskWatchdog()                    // 5 s in the Arduino core
    .Build();
```

`Start()` compares that timeout with the one the radio settings and the slot duration need. When it is enough the tasks subscribe. When it is not, `Start()` fails and its message names the needed value and the two calls to add. The second form is for an application that sets the watchdog's timeout itself:

```cpp
#include <esp_task_wdt.h>

// The watchdog's timeout belongs to the application: set it, then state it
esp_task_wdt_config_t wdt = {};            // Arduino core 3.x (ESP-IDF 5)
wdt.timeout_ms = 10000;
wdt.idle_core_mask = 1U << 0;              // as the Arduino core sets it
wdt.trigger_panic = true;
esp_task_wdt_reconfigure(&wdt);
// esp_task_wdt_init(10, true);            // Arduino core 2.x (ESP-IDF 4.4)

auto mesher = LoraMesher::Builder()
    .withRadioConfig(radio)
    .withPinConfig(pins)
    .withLoRaMeshProtocol(mesh_config)
    .withTaskWatchdog(10000)               // the timeout set above, in ms
    .Build();
```

What it does:
- Each task subscribes to the task watchdog and feeds it once per pass of its own loop, never from a timer. A task that stops looping (blocked on a lock, stuck in a callback) is reported by ESP-IDF when the timeout expires.
- With the switch on, the radio event task wakes at least once per second also when no interrupt arrives.
- A task leaves the watchdog before a block that is legitimately long and subscribes again afterwards: the protocol task and the superframe task while the protocol is paused or stopped, the radio event task while the radio sleeps (it is suspended then), and all three while the MCU is in light sleep or goes to deep sleep. The radio event task is therefore supervised only while the node listens. With listen windows that is the window of a listening slot: for the rest of the slot the radio sleeps and its task is out of the watchdog.
- Frames on the air and the behaviour of the protocol are the same with the switch on or off.

The timeout:
- The library never changes the watchdog's timeout or its other settings, because the application and other components share that watchdog. `withTaskWatchdog(timeout_ms)` states the timeout the application configured. `withTaskWatchdog()` without a value takes the one the SDK was built with (5 s in the Arduino core).
- The value without an argument is `CONFIG_ESP_TASK_WDT_TIMEOUT_S` from the SDK's `sdkconfig.h`, read when the library is compiled. ESP-IDF has no call that returns the timeout the watchdog runs with, so the library cannot read it back. The two differ when the application, or another library, called `esp_task_wdt_reconfigure()` or `esp_task_wdt_init()` at run time, and when the watchdog was never started (`CONFIG_ESP_TASK_WDT_INIT` off in an ESP-IDF project). In those cases pass the real value. A watchdog that runs with a shorter timeout than the one the library assumes can restart a healthy node.
- On a build with no such value (the host build, or an SDK with the task watchdog off) `withTaskWatchdog()` without a value makes `Start()` fail with a message that says the timeout is not known.
- The timeout must cover the longest time a healthy task stays away from the top of its loop: `max(slot duration, 1 s) + 2 × time on air of the largest frame + 1 s`. A transmission blocks the sending task for the whole time on air. `Start()` fails with a message that names the value when the stated timeout is shorter, and `GetTaskHealth().watchdog_required_timeout_ms` reports it with the switch on or off.
- You do not compute the value. The node derives it from its slot duration and radio settings, `GetTaskHealth().watchdog_required_timeout_ms` reports it, and the message of a failed `Start()` names it. The length of the superframe does not enter: a task waits one slot at most, however many slots the superframe has, and an open superframe (a node that listens in its sleep slots) has the same slots.
- Two examples from the host simulation: SF7 at 125 kHz with 500 ms slots needs 2760 ms, so the 5 s of the Arduino core are enough. SF12 at 125 kHz (51-byte frames, 2600 ms slots) needs 8532 ms, so the 5 s are too short and the timeout has to be raised.
- The network presets at the spreading factor each is designed for, from the host simulation with no network key:

  | Preset | Slot | Needed timeout | 5 s of the Arduino core |
  |---|---|---|---|
  | `BALANCED` | 250 ms | 2298 ms | enough |
  | `BATTERY_SENSOR` | 250 ms | 2206 ms | enough |
  | `LOW_LATENCY` | 250 ms | 2206 ms | enough |
  | `HIGH_THROUGHPUT` | 500 ms | 2760 ms | enough |
  | `LARGE_NETWORK` | 300 ms | 2360 ms | enough |
  | `LONG_RANGE` | 1750 ms | 6044 ms | too short, raise it |

  A network key makes the frames of `LONG_RANGE` longer, and its needed timeout with them. Read the value from `GetTaskHealth()` on your configuration.
- A node that joins a network whose slots are longer than its timeout covers takes its tasks out of the watchdog, logs a warning and reports `watchdog_active == false`. It does not restart a healthy node.
- Callbacks (data, route update, prepare sleep, wake up) run on the library's tasks. With the switch on, a callback that does not return within about a second can trip the watchdog. Hand long work to an application task.

What the application configures:
- Arduino: the SDK is precompiled with the task watchdog on, 5 s, panic on trip, and the idle task of core 0 watched. Call `esp_task_wdt_reconfigure()` (core 3.x) or `esp_task_wdt_init()` (core 2.x) in `setup()` for another timeout. A `-DCONFIG_ESP_TASK_WDT_TIMEOUT_S=...` build flag does not change the precompiled SDK.
- ESP-IDF: `CONFIG_ESP_TASK_WDT_EN=y`, `CONFIG_ESP_TASK_WDT_INIT=y`, `CONFIG_ESP_TASK_WDT_TIMEOUT_S` at or above the required value, and `CONFIG_ESP_TASK_WDT_PANIC=y` if a trip should restart the node. Without the panic option ESP-IDF only prints the tasks that did not feed.

What happens on a trip:
- ESP-IDF prints `Task watchdog got triggered` with the names of the tasks that did not feed (`LoRaMeshMain`, `SuperframeUpdate`, or the radio type for the radio event task), then panics and restarts when the panic option is on. The application can define `esp_task_wdt_isr_user_handler()` to run code in the interrupt before the panic.
- After the restart `esp_reset_reason()` is `ESP_RST_TASK_WDT`. A node with an `RtcStateStore` starts cold: that store only returns its content after a deep sleep or a software restart. A node with an `NvsStateStore` applies the snapshot of its last `SaveState()`, if one is still stored, and otherwise starts cold. A node without a store starts cold. A cold start means discovery and a new join.

A node with a network key after a watchdog restart:
- The restart is a reset of the processor. The node loses everything it kept in RAM: its network time, its timing and its slots. The 20-byte security record in flash stays.
- It starts in discovery and joins again. Before that join it writes the record with a new boot number, and its join request carries a challenge made from that number, so no challenge of the life before the restart is used again. It takes its timing from the join answer, which is the only way a keyed node gets one, and it seals nothing until then.
- Frames are stamped with the network time and not with a counter the node keeps. The node has no network time after the restart until it follows a beacon again.
- A keyed manager that restarts starts its network with a new term, which it writes to the record first.
- Host tests cover a keyed member that restarts and joins again (`AuthenticatedModeNetworkTests.MemberRestartJoinsAgain`) and the keyed cases of `test_node_reboot`. A restart caused by a real watchdog on a board has not been run.

The simple example shows the setup: build it with `-DLORAMESHER_EXAMPLE_TASK_WATCHDOG`. The switch has been run in the host simulation only, not yet on a board.

---

### Deployment Tips

#### Use one `NETWORK_MANAGER` and `NODE_ONLY` everywhere else

> **Warning: do not deploy `NodeRole::AUTO`.** With `AUTO`, losing the Network Manager starts an election, and an election (or two nodes that both time out discovery) can split the mesh into separate networks. Two networks in range stay separate (see `PROTOCOL_SPEC.md` §6.1.3 for how to join them). `AUTO` stays the default only for compatibility, and `Start()` logs a warning when it is in effect.

Configure exactly one node as `NETWORK_MANAGER` and every other node as `NODE_ONLY`. The NM creates the network at boot and emits `SYNC_BEACON` immediately, so peers join in seconds instead of waiting ~30 s (`DEFAULT_DISCOVERY_TIMEOUT_MS`, with up to ±5 s of jitter) of discovery. A `NODE_ONLY` node never creates a network: if the NM is lost, it keeps rediscovering until the NM is back.

```cpp
LoRaMeshProtocolConfig protocol;
protocol.setNodeRole(is_manager ? NodeRole::NETWORK_MANAGER   // one node
                                : NodeRole::NODE_ONLY);       // all others

auto mesher = LoraMesher::Builder()
    .withPinConfig(pins)
    .withRadioConfig(radio)
    .withLoRaMeshProtocol(protocol)
    .Build();
if (!mesher) return;  // a setting was refused, see the log
```

Avoid configuring two NMs in the same area — their networks stay separate for the same reason.

#### Network depth

A network is at most `max_hops` hops deep, 5 by default and 15 at most. The Network Manager refuses the join of a node that is further away, so that node does not become a member. For a deeper network call `protocol.setMaxHops(n)` with the same value on every node. Each extra hop adds slots to every superframe and lengthens the timeouts that scale with the depth.

**Approximate time from boot to a fully joined node** (at SF7 / BW 125 kHz with the default 10-slot, 10 s discovery-phase superframes):

| Setup | NM up | Peer joined |
|---|---|---|
| One node `NETWORK_MANAGER`, peers `NODE_ONLY` (recommended) | **0 s** (network exists at boot) | 1–3 superframes after first beacon ≈ **10–30 s** |
| All nodes `AUTO` (default, not recommended) | ~30 s (discovery timeout + jitter) | NM time + 1–3 superframes ≈ **40–60 s** |

Once the network is operational, the NM scales slot duration to actual time-on-air — expect ~200 ms slots at SF7/BW125 and ~550 ms slots at SF10/BW125 (the formula is `ceil_50(ToA(max_packet_size) + guard + 50 ms margin)`). See [PROTOCOL_SPEC.md](PROTOCOL_SPEC.md) §5 and §6 for the full timing rules.

---

## Configuration

Set these as `build_flags` in `platformio.ini`. The library's own source files read them, so a `#define` in the sketch does not reach them:

```ini
build_flags =
    ; Log level: 0=DEBUG  1=INFO  2=WARNING (default)  3=ERROR  4=NO_LOG
    -DLORAMESHER_LOG_LEVEL=1
    ; Stack high-water-mark line of each library task, at any log level
    ; -DLORAMESHER_LOG_STACK_MONITOR=1
    ; Leave out the routing log lines (RT_TX, RT_RX, RT_TABLE, NM_COUNTS)
    ; -DLORAMESHER_LOG_ROUTING=0
    ; Enable extra internal debug logs (task monitoring, state transitions)
    ; -DDEBUG
    ; Disable ANSI color codes in log output (useful when saving to flash)
    ; -DLOGGER_DISABLE_COLORS
```

In the Arduino IDE with the ESP32 core, put the same flags in a `build_opt.h` file next to the sketch.

### Logging

The library logs WARNING and ERROR lines by default. Lines below `LORAMESHER_LOG_LEVEL` are not compiled in, so the default build carries no INFO or DEBUG text and spends no time on it. The examples set `-DLORAMESHER_LOG_LEVEL=1` in their `platformio.ini` to show INFO lines such as `PKT_RX` and `PKT_TX`. Use level 0 when you capture logs for analysis: the route (`RTENTRY`) and slot table (`SlotTable`) dumps are DEBUG lines.

**Packet lines of a node with a network key.** The frames of such a node are encrypted on the air, so its `PKT_TX` and `PKT_RX` lines are written by the protocol from the decrypted fields. They have the same form as without a key and differ in three ways:

- The type is the type byte on the air, with bits 7 and 3 set: `type=0x99` for `DATA` (0x11), `type=0xC9` for the sync beacon (0x41).
- `PKT_RX` is written only for a frame the node opened, when the protocol handles it. A frame that is dropped earlier, for example because the receive queue was full, has no line. A tool that counts `PKT_RX` lines per node counts fewer frames than without a key.
- A frame the node did not open has the line `PKT_RX_REFUSED type=0x.. size=.. rssi=.. snr=.. reason=..`. Its addresses are not known, because they are encrypted. A plain frame heard by a node with a key has both its `PKT_RX` line from the radio and a `PKT_RX_REFUSED` line.

| `reason` | Meaning |
|---|---|
| `plain` | A frame without a tag |
| `malformed` | A wrong length, an unknown type, or the layout of other firmware |
| `not_for_node` | The last hop of a join answer that this node did not ask for, or that does not verify with its challenge. The honest answer to another node shows this way, and so does a forged one. |
| `check_cap` | The slot had used its tag checks |
| `gate` | Refused by time, slot, lock or mark before the tag check, or a frame that verified and whose content the mode refuses (another configuration, a timing proof that does not hold) |
| `bad_tag` | The tag did not verify |

| Flag | Default | Effect |
|---|---|---|
| `LORAMESHER_LOG_LEVEL` | `2` (WARNING) | Lowest level compiled in: 0 DEBUG, 1 INFO, 2 WARNING, 3 ERROR, 4 none |
| `LORAMESHER_LOG_STACK_MONITOR` | `1` at level 0 or 1, else `0` | `1` keeps the periodic `STACK[task] total=.. free=..` line at any log level, `0` removes it |
| `LORAMESHER_LOG_ROUTING` | `1` at level 0 or 1, else `0` | `0` leaves out the routing log lines `RT_TX`, `RT_RX`, `RT_TABLE` and `NM_COUNTS` |

`LORAMESHER_LOG_STACK_MONITOR=1` is the switch for field diagnosis of stack use in a WARNING build: the line reports the stack high-water mark of each library task on ESP32 and is written at INFO level.

At INFO level a node also writes what its routing frames carry and what its routing table holds: `RT_TX` lists every entry of a routing frame sent, `RT_RX` lists the entries of a frame received that changed the table or were refused, with what the node did with each one (every entry at DEBUG), `RT_TABLE` is the routing table, written when its routes change and every 5 minutes, and `NM_COUNTS` is written by the manager when the slot counts it announces change. A full entry ends with the sequence of its destination, and a refresh entry (destination, hop count, sequence) starts with `~`. These lines are on by default at INFO, can be longer than other log lines, and are turned off for a node with `config.setRoutingLog(false)`. Their format and cost are in [docs/ROUTING_LOG.md](docs/ROUTING_LOG.md).

```
[INFO] [0x1000] RT_TX n=1 p=1/1 nr=1 to=FFFF nm=1000 v=3 ci=0 caps=00 ds=2 e=1001:1:1001:64:0:1:00:7,~1002:2:4
[INFO] [0x1002] RT_RX n=2 p=1/1 nr=0 from=1001 nm=1000 v=2 ci=1 caps=00 ds=2 rq=0 res=ok e=1000:1:1000:189:189:0:00:U:3
[INFO] [0x1001] RT_TABLE n=2 p=1/1 why=change e=1000:1:1000:A:189:0:00:0,1002:1:1002:A:128:2:00:2
```

The library sends each log line to the serial port with one write. An application that prints from its own tasks keeps its lines whole the same way: one `Serial.printf("...\n")` or one `Serial.write()` per line with the line end inside it, or a call to `LOG_INFO()`. A line built from several `Serial.print()` calls can be cut by a line of another task.

At run time `loramesher::LOG.SetLogLevel(loramesher::LogLevel::kError)` raises the level further. It cannot bring back lines that were not compiled in. A line below the run-time level returns before its text is formatted.

A log line holds up to 127 characters. Every `LOG_*` call is checked by the compiler as a `printf` format, so a mismatch between a format and its arguments is a build warning.

Every frame sent and every frame received has one INFO line, `PKT_TX` or `PKT_RX`, with the frame type, source, destination, next hop, sequence number, size, slot, superframe, node clock, RSSI and SNR on reception, the result, the offset in the slot and a frame identifier that is the same on the sender and on every node that heard the frame:

```
[INFO] [0x1000] PKT_TX dst=0x1002 src=0x1000 type=0x11 size=13 via=0x1001 seq=247 slot=6 sf=4 t=1033050 res=ok off=50 fid=F488
[INFO] [0x1001] PKT_RX src=0x1000 dst=0x1002 type=0x11 size=13 rssi=-100.0 snr=0.0 via=0x1001 seq=247 slot=6 sf=4 t=1033097 res=ok off=98 fid=F488
```

The format of these and of the other lines the analysis tools read is fixed in [docs/LOG_FORMAT.md](docs/LOG_FORMAT.md). `python tools/lm_trace.py node1.log node2.log` turns the captures of several nodes into one per-packet timeline (see [tools/README.md](tools/README.md)), and `log_analyzer.html` shows them over time.

### Building without C++ exceptions

The library contains no `throw`, `try` or `catch` of its own, with one guarded exception: the logger shields itself from a log handler of the application that throws, and that block is compiled only when exceptions are enabled. Every error is a return value: a `Result`, an empty `std::optional` or a null pointer. So the library compiles with `-fno-exceptions`, which is the default of ESP-IDF (`CONFIG_COMPILER_CXX_EXCEPTIONS` off), and with `-fno-rtti`, which the Arduino core for ESP32 already uses.

On ESP32 with PlatformIO the library compiles its own sources with `-fno-exceptions`. Nothing has to be set. Your sketch and the other libraries keep the flags of the project, so your own code can still use exceptions. The flag removes the unwind tables of the library code, about 40 kB of flash with `espressif32@8.0.0` and about 79 kB with `espressif32@6.5.0` in the simple example. To compile the library with exceptions, add this to the project:

```ini
build_flags = -DLORAMESHER_KEEP_EXCEPTIONS
```

Arduino and PlatformIO enable exceptions for the rest of the project by default. To turn them off there too:

```ini
build_flags = -fno-exceptions
```

The Arduino framework still passes `-fexceptions` before it, and the compiler follows the flag that comes last.

The repository builds all three ways: `pio run -e esp32` compiles the library as a project gets it, `pio run -e esp32_exceptions` with exceptions in the library, `pio run -e esp32_no_exceptions` compiles the library, `examples/simple_example` and the Arduino core without exceptions, and `LM_ENV=test_native_no_exceptions scripts/lmtest.sh full` runs the host suites built without them (the library, the test doubles, the tests and GoogleTest).

What does not change with the flag: the protocol, the frames and the public API. What you must know:

- The standard library can still fail where the library uses it, mainly when memory runs out. With the message pool, which is on by default, the frames come from storage taken at `Start()`. The library still allocates after `Start()` in a few places: one buffer per frame in a network with a key, the copies that getters return, and a few `std::function` closures. With the pool turned off it allocates for every frame. With exceptions disabled a failed allocation ends in `abort()` and a restart. With exceptions enabled it is a `std::bad_alloc` that nothing in the library catches, which ends the same way. Keep free heap for the configured network size, and see [Restarts](#restarts-ota-updates-and-deep-sleep) for what a node keeps across a restart.
- A callback of the application that throws must catch its own exceptions. An exception that leaves a callback ends the program, because the library code it would pass through has no unwind tables. This includes a log handler: the logger catches what a handler throws only in a build with `LORAMESHER_KEEP_EXCEPTIONS`.

### Network presets

A preset configures a network by what it is for. It sets the spreading factor, the bandwidth, the largest packet and the superframe layout, so a sketch only gives the pins and the radio of the board:

```cpp
// Radio type of the board, at the frequency and power the presets were chosen for
RadioConfig board(RadioType::kSx1276, kPresetFrequencyMhz);
board.setPower(kPresetPowerDbm);

NetworkPresetConfig config =
    NetworkPresetConfig::Create(NetworkPreset::BATTERY_SENSOR, board);
if (!config.IsValid()) {
    // config.Validate() says what to change
}
config.protocol.setNodeRole(NodeRole::NODE_ONLY);  // per-node values go here

auto mesher = LoraMesher::Builder()
    .withPinConfig(pins)
    .withRadioConfig(config.radio)
    .withLoRaMeshProtocol(config.protocol)
    .Build();
if (!mesher) return;  // a setting was refused, see the log
```

All nodes of a network must use the same preset and the same spreading factor. `config.radio` and `config.protocol` are ordinary configurations, so any value can still be changed before `Build()`.

| Preset | Meant for | Wrong for | Radio | Packet, data slots | Superframe | Delay per hop | Messages per node and hour | Radio on | Max nodes |
|---|---|---|---|---|---|---|---|---|---|
| `BALANCED` | Mains relays with battery leaves | Relays on small batteries, payloads above 75 bytes | SF7, 125 kHz | 85 bytes, 3 slots | 62.8 s (251 slots of 250 ms) | up to 63 s | 172 of 75 bytes | 12.7 % | 33 |
| `BATTERY_SENSOR` | A few small readings per hour on battery | Commands in seconds, payloads above 44 bytes | SF7, 125 kHz | 54 bytes, 1 slot | 72.0 s (288 slots of 250 ms) | up to 72 s | 50 of 44 bytes | 9.0 % | 50 |
| `LOW_LATENCY` | Commands and alarms in a small network | Battery leaves, answers within seconds | SF7, 125 kHz | 54 bytes, 1 slot | 27.0 s (108 slots of 250 ms) | up to 27 s | 133 of 44 bytes | 24.1 % | 16 |
| `HIGH_THROUGHPUT` | Images and files: camera traps, data loggers | Commands, more than 12 nodes, any spreading factor above 7 | SF7, 125 kHz | 242 bytes, 6 slots | 253.0 s (506 slots of 500 ms) | up to 4.2 min | 85 of 232 bytes (475 kB per day) | 7.7 % | 12 |
| `LONG_RANGE` | Few nodes far apart | Anything that must arrive within minutes, payloads above 20 bytes | SF12, 125 kHz | 30 bytes, 1 slot | 462.0 s (264 slots of 1750 ms) | up to 7.7 min | 8 of 20 bytes | 10.6 % | 15 |
| `LARGE_NETWORK` | Up to 50 nodes on mains or large batteries | Small batteries (radio on 26 % at 50 nodes) | SF7, 125 kHz | 106 bytes, 3 slots | 76.8 s (256 slots of 300 ms) | up to 77 s | 141 of 96 bytes | 12.5 % | 50 |

The figures are for 10 nodes, 3 hops deep, coding rate 4/5, and come from the code that sizes the superframe. A message waits for the next data slot of its sender, so every hop towards the Network Manager can cost up to one superframe. "Radio on" is the share of slots in which an idle leaf that hears 2 neighbours is not asleep. Every preset plans the Network Manager for a 1 % TX duty cycle: it reaches 0.99 % or 1.00 % in all presets except `BATTERY_SENSOR` (0.37 %). The plan counts one sync beacon, the largest routing table frame the manager can send and one largest packet in each of its data slots per superframe. It does not count the answers to nodes that join or renew their timing proof, which are sent only while a node asks. `config.Estimate(node_count, network_depth)` returns the same figures for your own network size, spreading factor and coding rate. The routing table frame is as large as the packet allows from a few nodes on, so the superframe of most presets is the same from 5 nodes up to the maximum. `LARGE_NETWORK` grows to 95.7 s at 50 nodes and `HIGH_THROUGHPUT` to 256.0 s at 12.

**Packet size.** A slot is as long as the largest packet, so the largest packet decides how long every node listens. That is why most presets use a small packet. A payload above the "of N bytes" of the table is refused by `Send()`: choose the preset by the largest message of the application, or raise `config.protocol.setMaxPacketSize()` and check `Estimate()` again.

**Spreading factor.** A second argument of `Create(preset, spreading_factor)`, or a third of `Create(preset, radio, spreading_factor)`, selects another spreading factor (7 to 12). `LONG_RANGE` shortens its packet with every step: 39 bytes at SF9, 34 at SF10, 31 at SF11 and 30 at SF12. `HIGH_THROUGHPUT` cannot keep the 1 % duty cycle at any spreading factor above 7 and is refused there. The other presets are valid at every spreading factor with their maximum node count. 

**With a network key.** The sync beacon is 36 bytes, every frame has a 4-byte tag, and the plan keeps a share of the duty cycle for the answers to members that renew their timing proof: one 25-byte answer per member every 9,375 slot times, or every 6,250 slot times in a superframe of at most 195 slots, counted as if the manager answered all of them. For 10 nodes, 3 hops deep:

| Preset with a key | Superframe (slots) | Superframe (s) | Share kept for renewal answers | Manager TX duty cycle |
|--------|------|------|------|------|
| `BALANCED` | 264 (251 without a key) | 66.0 | 0.024 % | 1.00 % |
| `BATTERY_SENSOR` | 288 (288) | 72.0 | 0.024 % | 0.42 % |
| `LOW_LATENCY` | 118 (108) | 29.5 | 0.036 % | 1.00 % |
| `HIGH_THROUGHPUT` | 512 (506), 9 nodes at most | 256.0 | 0.012 % | 1.01 % with 10 nodes |
| `LONG_RANGE` | 295 (264), slot 2,100 ms | 619.5 | 0.068 % | 1.00 % |
| `LARGE_NETWORK` | 267 (256) | 80.1 | 0.020 % | 1.00 % |

The share grows with the node count and with the time on air, so with a key some presets take fewer nodes than their maximum. `Validate()` names the largest node count that works, to set with `config.protocol.setMaxNetworkNodes()`: `HIGH_THROUGHPUT` 9 at SF7 (12 without a key), `BALANCED` 27 at SF11 and 19 at SF12 (33), `LARGE_NETWORK` 40 at SF10, 27 at SF11 and 19 at SF12 (50). The other combinations keep their maximum.

**Frequency and power.** The values were chosen for a 125 kHz channel centred at 869.9 MHz (`kPresetFrequencyMhz`), in the 869.7 to 870.0 MHz sub-band of the European 863 to 870 MHz band, with a 1 % duty cycle and 14 dBm (`kPresetPowerDbm`). `Create(preset)` sets both. `Create(preset, radio)` keeps the frequency and the power of the radio you pass. Between 863 and 870 MHz `Validate()` refuses a channel that does not lie inside one sub-band, a target duty cycle above that of the sub-band and a configured power above that of the sub-band. `RadioConfig` starts at 17 dBm, which `Validate()` refuses at 869.9 MHz. The power is compared as configured, without antenna gain. Other frequencies are not checked. None of this is a statement of legal compliance: the rules that apply where the network runs are your responsibility.

**Variants.** Two changes that the presets leave to you because they need another frequency:

| Change | Settings | Result with 5 nodes, 2 hops deep |
|---|---|---|
| Faster `LOW_LATENCY` on a 500 kHz channel (about 6 dB less range) | `radio.setBandwidth(500)`, `radio.setFrequency(866.5)`, `protocol.setMaxPacketSize(124)` | Superframe 9.4 s (47 slots of 200 ms), payload 114 bytes, radio on 40 % |
| Faster `LOW_LATENCY` in the 10 % sub-band | `radio.setFrequency(869.525)`, `protocol.setTargetDutyCycle(0.1)`, `min_sleep_fraction = 0` | Superframe 5.75 s (23 slots of 250 ms), payload 44 bytes, radio on 83 % |

See `examples/preset_example`.

### Networks a node does not join

The sync beacon carries a wire version, layout flags and a hash of the slot configuration that all nodes must share. A node checks them before it transmits anything, and reports a network it does not join:

```cpp
mesher->SetIncompatibleNetworkCallback(
    [](const wire::IncompatibleNetwork& network) {
        // network.reason: kLegacyFormat, kSize, kWireVersion,
        //                 kLayoutFlags or kConfigHash
        // network.network_id, network.network_manager, network.seen, network.expected
    });
```

- A node whose `default_data_slots`, `max_data_slots`, `max_network_nodes`, `discovery_slots_per_hop` or `min_superframe_slots` differ from the manager's refuses the network with reason `kConfigHash`.
- A network of release 2.0.0 is reported with reason `kLegacyFormat`. Nodes of 2.0.0 and 3.0.0 do not join each other.
- Each network is reported once. Every refused beacon is counted (`GetIncompatibleBeaconCount()`).
- The data band order is no reason to refuse: the manager announces its `data_band_order` and every member uses the announced order, whatever it is configured with (`GetDataBandOrderInUse()`).
- `max_hops` is limited to 15.
- The hash catches configuration mistakes. It is not a protection against a sender that wants to deceive.

The layout is in [PROTOCOL_SPEC.md](PROTOCOL_SPEC.md), Section 3.2.4.

### Authenticated mode

**Authenticated mode.** LoRaMesher adds an authentication tag to every frame (4 bytes, and 8 bytes on the sync beacon) and encrypts every frame when you give it a 16-byte network key, the same on every node. Nodes without the key cannot join, cannot inject frames that are accepted and cannot read what the network sends: payloads, addresses, routes and the fields of beacons and join frames are encrypted. A node that heard the beacon of the current superframe refuses a recorded frame in every later slot. The key is the only switch: a node with a key runs in the mode, a node without one runs as before. The encryption has no switch of its own and adds no byte to a frame.

**What is encrypted.** Everything in every frame type but four things: the type byte, the size byte, the tag, and in a sync beacon the byte with the wire version and the layout flags. A node needs the first three before it can use the key, and the fourth to refuse another layout. Every node that holds the key decrypts every frame, so the logs of a node (`PKT_TX`, `PKT_RX`, routes, joins) read as they do without a key, with the real addresses. A frame that a node does not open is logged as `PKT_RX_REFUSED` with its type, its size and the reason (see [Logging](#logging)).

**The two limits of the encryption.** It is one key for the whole network. Every node with the key, and anyone who extracts the key from one board, reads every frame, and a relay decrypts what it forwards. An application that needs its data hidden from other nodes of the network has to encrypt its payload itself. And a listener still sees the type and the length of every frame and when it is sent.

> **Status: new, not yet recommended for field use.** The mode has run in host tests and for three hours on 16 boards with one radio and one modulation (SX1276, SF10, 125 kHz). The latency of a real radio between the task and the air enters its timing, and other radios and modulations have not been measured yet. Try it on your bench, keep the guard time at the default of 50 ms or above (a lower one is refused with a key), and watch the counters named below. The list of board measurements that are still open is in the pull request that added the mode.

```cpp
const security::Key128 network_key = {/* 16 bytes, the same on every node */};

auto mesher = LoraMesher::Builder()
                  .withRadioConfig(radio_config)
                  .withLoRaMeshProtocol(mesh_config)
                  .withNetworkKey(network_key)   // turns the mode on
                  .Build();
if (!mesher) {
    // A setting was refused, for example a key with no store or a guard
    // time below the minimum of the mode. The log line names it.
    return;
}

mesher->SetSecurityEventCallback(
    [](security::SecurityEvent event, uint32_t value) {
        // kAuthFailuresNotice, kAuthFailuresWarning, kKeyChangeRecommended,
        // kTermSpaceExhausted, kTermsConsumedFast, kPlainNetworkOnChannel,
        // kProtectedNetworkOnChannel, kTimeJumpNeedsRejoin,
        // kSnapshotSecurityMismatch, kSecurityRecordReplaced,
        // kTimingBudgetRenewal, kBeaconsTooLate, kJoinChallengesExhausted,
        // kJoinAnswersNotVerified
        //
        // Runs in the protocol task while a frame is handled: set a flag
        // or post to a queue here and do the work in your own task.
    });

security::SecurityStats stats = mesher->GetSecurityStats();
size_t max_payload = mesher->GetMaxDataPayloadSize();   // 4 bytes less than with the mode off
```

See `examples/network_key_example` for a complete node with a key.

**Options.** The mode has one switch and four options. Each is there for a reason:

| Option | Why it exists |
|--------|---------------|
| `withNetworkKey()` | The switch. With a key the mode is on, without one it is off. |
| `withSecurityStore()` | The mode keeps a 20-byte record in flash. On ESP32 the library uses NVS by itself. Another platform has to bring its own store. |
| `withSecurityRecordRecovery()` | A damaged record stops the node by default, because the terms it used are not known. Only the owner of the device can decide that it may go on as a member. |
| `SetSecurityEventCallback()` | Reports what the application should act on: many failed checks, a key that should be changed, a plain network on the channel. Set it before `Start()` and keep the callback short. |
| `LORAMESHER_ENABLE_AUTHENTICATED_MODE=0` | Leaves the code of the mode out of the build. It saves about 37 kB of flash on a product that will never use a key. |

**If the mode cannot start.** A node that was given a key never runs without tags. When the mode cannot start (no store on a platform other than ESP32, a record that cannot be decoded, a failed write of the record), `Start()` returns the error and the node sends nothing. `Build()` returns `nullptr` and logs the reason when the configuration of the mode is not valid. It does not throw for it.

**Building without the mode.** The code of the mode is part of every build. A node without a key makes no tag and checks none. It only looks at one bit of the frame type to drop tagged frames. To leave it out, set `LORAMESHER_ENABLE_AUTHENTICATED_MODE=0` for the whole build:

- PlatformIO: add the flag to `platformio.ini`.

  ```ini
  build_flags =
      -DLORAMESHER_ENABLE_AUTHENTICATED_MODE=0
  ```

- Arduino IDE (ESP32 core): create a file named `build_opt.h` next to your sketch with this one line.

  ```
  -DLORAMESHER_ENABLE_AUTHENTICATED_MODE=0
  ```

- ESP-IDF or CMake: add `LORAMESHER_ENABLE_AUTHENTICATED_MODE=0` to the compile definitions of the project.

In a build with the flag at 0, `withNetworkKey()` and `setNetworkKey()` do not compile, and the error names the flag. So a node never runs without tags in place of the mode you asked for. `security::MemorySecurityStore` and `security::NvsSecurityStore` exist only in a build with the mode. A node built without the mode drops tagged frames at the radio.

**Decoding a captured frame with the key.** A capture tool is not part of the library. Someone with the key can write one from Section 3.4.2.1 of [PROTOCOL_SPEC.md](PROTOCOL_SPEC.md):

1. Derive `K_tag`, `K_seed` and `K_enc` from the network key: AES-CMAC of the key over the 4 letters `LMT1`, `LMV1` and `LME1`, each followed by a zero byte.
2. Take the tag from the end of the frame: 8 bytes when the type byte is 0xC9 (sync beacon), 4 bytes otherwise.
3. Build the 13-byte context. For a sync beacon it is the byte 0x02 and 12 zero bytes. For every other frame it is the domain (0x01, or 0x03 for a join answer of 25 bytes), the network id, the manager address, the network time and the slot number, all little-endian, and two zero bytes.
4. `seed = AES-CMAC(K_seed, context ‖ type byte ‖ size byte ‖ tag)`, with byte 15 set to 0.
5. Decrypt with AES-128 in counter mode under `K_enc`, with the seed as the first counter block: first bytes 0 to 3 of the frame, then the bytes from offset 6 (offset 7 in a sync beacon) up to the tag.
6. Check the tag: the first 4 (or 8) bytes of `AES-CMAC(K_tag, full context ‖ decrypted frame without its tag)`. For a sync beacon the full context has the network id, the manager and the network time that step 5 gave. For a join answer of 25 bytes the 4 bytes of the challenge of the request follow the frame in the CMAC.

A sync beacon decodes with the key alone and gives the network id, the manager and the network time. The slot number of another frame is the time since the start of that beacon divided by the slot duration. A wrong guess shows as a tag that does not match.

**What this mode does not do.**

- It does not hide data from the nodes of the network. Every node with the key reads every frame. Encrypt in your application if the content is private between two nodes.
- It does not hide that there is traffic, or its shape. A listener without the key sees the type of every frame, its length, when it is sent and how strong the signal is. It cannot read addresses or the network id. From what it sees it can work out:
  - the slot pattern, the superframe length and about how many nodes send,
  - which transmitter is which: a node has the same data slot and control slot in every superframe, so a place in the superframe names a node although its address is hidden,
  - how many routes a node has, from the length of its routing frames, and so how the network grows and shrinks,
  - when a node joins or renews its timing, and over how many hops: join frames have their own types, and the answer is 19 bytes on each relay hop and 25 bytes on the last one,
  - that the manager was lost, when a manager claim is on the air,
  - which traffic is unicast, broadcast, reliable or group traffic, and which frames are acknowledgements,
  - the route of a frame of an unusual length, by following that length from slot to slot,
  - the wire version and the layout flags of the network, the data band order among them, from the one clear byte of a sync beacon.

  An application that needs to hide the size of its data pads its payload to a fixed length.
- Every sync beacon sent under one key, in every network that uses that key, takes its keystream from its 8-byte tag alone. Two beacons with the same tag share a keystream, and a listener then learns the XOR of the two beacons. One network of 50 nodes sends about 23 million beacons a year, and the chance of one such pair is about 1.5 in 100,000 per year. It reaches even odds at about 5.1 billion beacons under one key, which 200 such networks send in about a year. Use one key per network, not one key per product.
- Two frames sent in the same slot of the same superframe with the same type and length can get the same keystream when their 4-byte tags are equal, a chance of 1 in 4.3 billion per such pair. A listener then learns the XOR of the two frames, and nothing about the key.
- The serial log of a node shows the decrypted addresses and fields. Whoever reads the log of a board reads what the air hides.
- Every node that holds the key can forge any frame of any other node, including beacons, election claims and the timing it reports in a join answer. A node with the key that misbehaves is not detected. One key protects the whole network. Whoever extracts it from one device has it for all.
- One device cannot be removed. To exclude a device, install a new key on all the others. There is no key change over the air.
- The tag has 4 bytes on every frame but the sync beacon. One forged frame is accepted with a chance of 1 in 4.3 billion per attempt and is good for one slot. A node checks at most 2 tags per data slot, so an attacker who transmits without pause gets 691,200 tries per day on one node with 250 ms slots. That is a chance of 1.6 in 10,000 per day and about 5.7 % per year (2.9 % with 500 ms slots, 1.5 % with 1 s slots). Such an attack fills the channel. Each node counts failed checks and reports at 1,024, at 65,536 and at 1,048,576. At the last report you should change the key. A node only counts what it hears itself.
- The tag of the sync beacon has 8 bytes, because a forged beacon would work on every node and at any time. The chance per attempt is 1 in 18 billion billion. At 691,200 tries per day that is about 1 in 73 billion per year.
- One beacon with a valid tag and a network time far ahead empties the network: the members leave to join again and the manager yields. It can be sent again for as long as the key is in use. Such a beacon can come from a node that holds the key, from another network that uses the same key and happens to have the same 16-bit network id, or from recordings of a manager whose flash was erased. Use one key per network and change the key after an erase.
- Jamming and traffic analysis (when a transmitter sends and how much) are outside the protection.
- A recorded or forged join answer for a node that waits for one is not told from the answer to another node, whose address is encrypted. It is ignored and counted in `join_other_answers`, not in `rx_auth_failed`, so the events for many failed checks do not see it. After 64 such answers under one open challenge the node raises `kJoinAnswersNotVerified` once. That is normal while many nodes join at the same time and a sign of forged answers otherwise.
- A relay that repeats a frame inside its own slot is not prevented. In a data slot the repeat must start within twice the guard time plus 100 ms plus B after the slot start (256 ms with the default guard time). A node can take such a frame as heard directly and learn a neighbour that it does not have. A node that gets to its own slot later than the guard time plus 100 ms sends nothing in that slot and keeps the frame for its next one (`tx_late_start`).
- A recorded frame is accepted only in the slot of its stamp as the receiver counts it, so the replay limit is how late the receiver's schedule can be made. That limit is **B = guard time + 2 × drift**. A node measures its timing when it joins: the join answer says where in its slot the sponsor heard the request and how long ago, and a recorded frame cannot fake that. Drift is 40 ppm of the time since that measurement. With the default guard time of 50 ms B is 56 ms after a join, and the node measures again before B passes the guard time plus one slot. Inside that limit, whoever keeps the true beacons away from a node can feed it recorded ones a little later each time.
- In a network of several hops each node measures against its neighbour towards the manager, so in the worst case the limit grows with the hop count. This is tested for one hop and argued for more.
- The latency of a frame between the tick its sender takes and the tick of the receive event enters the timing measurement. On 16 SX1276 boards at SF10 and 125 kHz it was 17 ms more than the time on air. With nothing taken off, a join puts a node earlier than its sponsor by that latency and the next beacon looks late by about twice that. The beacon is followed only within one guard time, so a link with more than 25 ms of latency at the default guard time would join again after each join. `Validate()` refuses a network key with a guard time below 50 ms for this reason. The radio gives a lower bound of its latency for its modulation (5 ms plus most of one symbol: 5 ms at SF7, 11 ms at SF10, 32 ms at SF12, all at 125 kHz), and the protocol takes it off every receive tick. The bound stays below the measured value on purpose: a frame that is taken for faster than it was makes a join answer look as if it arrived before it was sent, and such an answer is refused (`timing_proof_refused`). Only the one modulation has been measured. Each join and each renewal logs `Timing proof: schedule was N ms late`, and N is twice the latency that was left. A build that measured its board can set fixed numbers with `LORAMESHER_TX_START_LATENCY_COMP_MS` and `LORAMESHER_RX_REPORT_LATENCY_COMP_MS`. Check `late_beacon_rejoins` and `timing_proof_refused` on your hardware.
- A node that powers up waits two superframes after joining before it exchanges data.
- The key lives in the flash of the device. Protecting the flash is the job of the platform (flash encryption, secure boot).

**Mixed networks.** A node with a key and a node without one ignore each other: neither joins the other's network and neither accepts a frame of the other. A node with a key that hears only a plain network creates its own network next to it. Each side reports the other once (`kPlainNetworkOnChannel`, `kProtectedNetworkOnChannel`). To move a network to the mode, install the key on every node.

Firmware built before the encryption was added (frames with a tag and readable content) does not work with this firmware, also with the same key. Each refuses the frames of the other by their type byte and counts them in `rx_malformed`, and the two form separate networks. Flash all nodes of a network in one window.

Things to know before you turn it on:

- Install the same key on every node of a network. The key is the switch: a node with a key runs in the mode, a node without one runs with the mode off. There is no second setting.
- Use each key once. A node that gets an earlier key again has no record of the terms it used under that key, so frames that were recorded under it can carry valid times again. A node that has used up its join challenges (`kJoinChallengesExhausted`, more than 8 million starts away) stays out under a new key as well, until its store is erased.
- **Erasing the flash counts as a reason for a new key.** A node whose NVS was erased (NVS erase, full flash erase, a replaced board with the same settings) starts like a new node. Its join challenges start at a random number and a network it creates starts at a random term, so a recording of its first life is not simply valid again. The terms it used before are lost all the same, and old beacons of a manager can then be ahead in time. Install a new key on all nodes after an erase.
- The mode uses the sync beacon with 4 more bytes of network time and an 8-byte tag: 36 bytes on the air where the plain beacon has 24. At 125 kHz that is 77.1 ms at SF7 (61.7 ms plain) and 493.6 ms at SF10 (370.7 ms plain). Of 5 subslots the sync slot keeps 3 at SF7 and 2 at SF9, where the plain beacon keeps 4 and 2.
- The mode keeps a 20-byte record in flash: on ESP32 in NVS, namespace `loramesher`, key `sec_record`. A manager writes it when it starts a network and once per 4,096 superframes. A member writes it before its first join after a boot or a resume. Every node writes it once per 1,024 failed checks. The node does these writes in a sleep slot ahead of the need where it can, so that a flash write does not sit in a slot in which it sends or listens. The first join after a boot, a new network and a won election still write at once. On other platforms pass your own store with `withSecurityStore()`. A layout without sleep slots never writes the count of failed checks, so a restart loses what was counted since the start.
- If the stored record cannot be decoded, the node does not start and `Start()` returns `kSecurityRecordCorrupt`. Nothing is written. With `withSecurityRecordRecovery()` the node replaces the record by one that has no term left and reports `kSecurityRecordReplaced`. It then works as a member and does not become network manager, because the terms it used before are not known. Its join challenges start from a random number. A new network key gives it a fresh record and the manager role back.
- After two missed beacons a member is silent until it hears a beacon again. A change of network manager takes one superframe more per hop than with the mode off, and every member then joins the new manager again, because only a join answer measures the timing of another manager.
- The manager's data band order and superframe layout win, as with the mode off. A member that misses beacons around a change of the superframe length may join again.
- Two managers of one network settle by network time first: the one that is behind yields after two beacons of the other. At the same network time the higher address yields, as with the mode off. A beacon that is more than one superframe behind the manager's own time, such as a recorded one, makes no manager yield.
- The slot must hold the 36-byte sync beacon of the mode. A smaller `max_packet_size` is raised to 36 by the library, which says so in the log. `Estimate()` of a preset counts the tag: the largest payload is 4 bytes smaller, and a reliable message carries 6 bytes less than that. One preset changes by itself: `LONG_RANGE` has a 34-byte packet at SF10, a 31-byte packet at SF11 and a 30-byte packet at SF12. With a key the library uses 36 bytes there, which makes the slot longer by the airtime of those bytes. `Estimate()` shows the size and the slot in use.
- The check of the state store at `Configure` counts the 39 bytes that the mode adds to a resume snapshot.
- **Timing renewal.** A node measures its timing when it joins, and its clock drifts from then on. Between half and three quarters of 12,500 slot times (26 to 39 minutes with 250 ms slots, 1.6 to 2.3 hours with 900 ms slots) a member sends one join request with a new challenge and gets one answer of 25 bytes from a node nearer to the manager. Members that joined together use up their budgets together. So from half of the time on each member sends its first request in the superframe that is its turn: one superframe in every 16, chosen by its control slot index, so up to 16 members never share one. Turns are used when the budget is long enough for a full round of them between the two marks, which is about 64 superframes or more per budget. A member with a shorter budget (a sleep clock) and a member that deep-sleeps ask at three quarters of the time, at once, and can still meet there. A member that got no answer asks again in its own turn, 16 superframes later (above 16 nodes the round is the node count rounded up to a multiple of 16, and every member has a superframe of it to itself), so a repeated request does not meet the first request of a member whose turn comes later. From three quarters of the time on, and without turns, it asks again after four to seven superframes, a number of its own each time. It stays in the network meanwhile and keeps its slots and routes. The member asks the node whose beacon it follows, and only a node nearer to the manager answers. In the host test a relay renewed several times under traffic and no message was lost, and a member that deep-sleeps every superframe renewed as well. `GetSecurityStats().timing_renewals_asked` counts the requests and `timing_renewals` the answers that were taken. If no answer comes before the limit, the node reports `kTimingBudgetRenewal` and joins again (`timing_rejoins`).
- **Late beacons.** A beacon that would put the schedule later than the limit is refused (`beacon_late`). Copies of one beacon count once. After late beacons of two superframes in a row the node reports `kBeaconsTooLate` and joins again (`late_beacon_rejoins`). It claims no network meanwhile. The two need not be heard a superframe apart: a member that missed two beacons and then hears recordings of both joins again too.
- **On your first boards, watch these counters** of `GetSecurityStats()`: `late_beacon_rejoins`, `timing_renewals_asked` against `timing_renewals`, `timing_proof_refused`, `rx_auth_failed`, `rx_check_cap`, `rx_late_start`, `tx_late_start`, `join_no_challenge`, `join_other_answers`, `rx_malformed`, `timing_drift_us` and `seal_task_stack_free` (the lowest free stack of the protocol task).
- **Sleep needs a good clock.** A sleeping node's clock drifts much faster. `Validate()` refuses a network key together with deep sleep or a prepare-sleep callback unless the sleep clock of the deep sleep policy (`clock_drift_ppm` and `calibrated_drift_ppm`) is at most 41 ppm with the default largest superframe of 512 slots. A 32 kHz crystal meets that. The internal RC oscillator does not: it would have to renew every 3 superframes. A sleep clock that is worse than the figure you declare makes the node join again after its sleeps.
- Deep sleep without rejoining works with such a clock. A snapshot saved with the mode off is not resumed with the mode on, and the other way round: the node joins again. If a snapshot that the node did not sleep with cannot be erased from the state store, the node stays silent and tries the erase again at every superframe.
- A member that deep-sleeps does not sponsor new nodes and answers no timing renewal. Between a resume and the next beacon it accepts only beacons, and the discovery slots lie in that gap. A node joins and renews through the manager or through a member that stays awake, so a node whose only neighbours towards the manager deep-sleep cannot use the mode.
- A join answer on its last hop is 25 bytes in this mode (15 without a key), and a join request 20 bytes (16).

The frame format and the rules are in [PROTOCOL_SPEC.md](PROTOCOL_SPEC.md), Section 3.4.

### Spreading factor and `max_packet_size`

LoRaMesher selects a default `max_packet_size` from the active spreading factor and bandwidth so that time-on-air — and therefore TDMA slot duration — stays within practical bounds at high SF.

| SF | Default `max_packet_size` |
|----|---------------------------|
| SF7 / SF8 | 242 bytes |
| SF9 | 115 bytes |
| SF10 / SF11 / SF12 | 51 bytes |

The table is scaled up by ×2 at BW 250 kHz and ×4 at BW 500 kHz, clamped to the 255-byte PHY ceiling. See `RadioConfig::GetMaxPacketSizeForSf(sf, bw_khz)` for the authoritative helper.

You can override the default explicitly — your value is preserved, and a warning is logged only if it exceeds the SF-safe cap:

```cpp
RadioConfig radio;
radio.setSpreadingFactor(10);
radio.setBandwidth(125.0f);

LoRaMeshProtocolConfig protocol;
protocol.setMaxPacketSize(200);  // keep 200 B at SF10 — logs a warning

auto mesher = LoraMesher::Builder()
    .withRadioConfig(radio)
    .withLoRaMeshProtocol(protocol)
    .Build();
if (!mesher) return;  // a setting was refused, see the log
```

If you don't call `setMaxPacketSize()`, the SF-derived default is applied at protocol configuration time.

`max_packet_size` counts the whole frame. `Send` and `SendBroadcast` carry at most `max_packet_size - 10` bytes of payload (232 at SF7/BW125, 41 at SF10 to SF12/BW125) and return `kInvalidParameter` for a larger one.

---

## Testing & Analysis

### PlatformIO (recommended)

All tests run on the host — no hardware required.

```bash
# Run all tests (ASAN + UBSAN enabled)
pio test -e test_native -v

# Filter to a specific suite
pio test -e test_native -v -f "protocols/lora_mesh/services/test_routing"

# List available test names
pio test -e test_native --list-tests
```

> Run as a background task — integration tests take several minutes.

For daily work there is a runner with three tiers. It builds each suite once and runs
the test programs side by side:

```bash
scripts/lmtest.sh smoke   # 3 suites, before a commit
scripts/lmtest.sh fast    # every suite except the 5 heavy ones, before a push
scripts/lmtest.sh full    # every suite (GitHub runs this on every push)
```

It ends with exit code 0 only when every case passed. A test program that you run
directly does the same. `CONTRIBUTOR_GUIDE.md` section 4.2.1 says what each tier leaves
out.

To check that the library also compiles and links for ESP32, without hardware:

```bash
pio run -e esp32
```

This builds the library sources together with `examples/simple_example`, so it also keeps
that example compiling against the current sources.

#### Faster local runs (optional)

The commands above work unchanged. Most of the time goes into building, not running: each of
the 27 suites is a separate binary, and on WSL with the repo on `/mnt/<drive>` every suite
recompiles all of `src/` (~100 s per suite, while most suites run in seconds). Optional
settings that cut this down (measured on WSL2, repo on `/mnt/d`):

| Setting | Effect |
|---|---|
| `ccache` on `PATH` (`sudo apt install ccache`) | Used automatically by `scripts/extra_script.py`; ~99% of the recompiles become cache hits: ~100 s → ~47 s per suite |
| `export PLATFORMIO_BUILD_DIR=$HOME/.cache/loramesher-pio` | Build output on the Linux filesystem, where objects are reused between suites: 39–48 s per suite with ccache |
| `export LORAMESHER_TEST_LOG_DIR=/tmp/loramesher-test-logs` | Per-test log files (`<Suite>_<Test>.log`, default `./test_logs`) go to a fast location |

**Windows:** if the repo lives on a Windows drive, running PlatformIO natively on Windows (with
an MSYS2 `clang64` toolchain on `PATH`) avoids the WSL file-system penalty. `test_native`
(ASAN/UBSAN) and `test_native_profile` both build and pass there; `test_integration` took 28 s
for build + run versus ~121 s from WSL on `/mnt/d`. When switching between WSL and Windows, give
each its own `PLATFORMIO_BUILD_DIR` and `PLATFORMIO_LIBDEPS_DIR`. `test_native_tsan` and
`test_native_xray` are Linux-only; CI runs on Linux.

Failing integration tests print `Reproduce with LORAMESHER_TEST_SEED=N`; set that variable to
replay the same deterministic run.

### CMake

```bash
mkdir build && cd build
cmake .. -DBUILD_DESKTOP=ON
cmake --build . --target loramesher_lib   # library only
cmake --build . --target build_all_tests  # build tests
cmake --build . --target run_all_tests    # build + run
ctest                                     # alternative runner
```

---

### AddressSanitizer + UndefinedBehaviorSanitizer

The `test_native` environment enables ASAN and UBSAN automatically.

```bash
pio test -e test_native -v
```

What to look for:
- `ERROR: AddressSanitizer:` — heap/stack corruption, use-after-free
- `runtime error:` — undefined behavior (signed overflow, null deref, etc.)
- `ERROR: LeakSanitizer:` — unexpected memory leaks (intentional ones are suppressed)

---

### ThreadSanitizer

TSAN is mutually exclusive with ASAN; use the dedicated environment:

```bash
pio test -e test_native_tsan -v
```

What to look for: `WARNING: ThreadSanitizer: data race`

---

### Profiling / Code Coverage (LLVM)

The `test_native_profile` environment compiles with `-fprofile-instr-generate -fcoverage-mapping`. A convenience script is provided:

```bash
bash scripts/run_coverage.sh
# Opens coverage/index.html when done
```

Or run steps manually:

#### 1. Run instrumented tests

```bash
LLVM_PROFILE_FILE="$(pwd)/.pio/coverage/%e-%p.profraw" \
    pio test -e test_native_profile -v
```

#### 2. Merge raw profiles

```bash
llvm-profdata-18 merge -sparse .pio/coverage/*.profraw \
    -o .pio/coverage/loramesher.profdata
```

#### 3. Text summary

```bash
llvm-cov-18 report .pio/build/test_native_profile/program \
    -instr-profile=.pio/coverage/loramesher.profdata \
    --ignore-filename-regex='(test/|googletest|\.pio)'
```

#### 4. HTML report

```bash
llvm-cov-18 show .pio/build/test_native_profile/program \
    -instr-profile=.pio/coverage/loramesher.profdata \
    -format=html -output-dir=coverage/ \
    --ignore-filename-regex='(test/|googletest|\.pio)'
# Open coverage/index.html
```

> Coverage % is also visible in the **GitHub Actions run summary** for every CI push.

---

### Function Profiling (LLVM XRay)

The `test_native_xray` environment compiles with LLVM XRay instrumentation to produce per-function timing reports (call counts, median/min/max latency).

#### 1. Run instrumented tests

```bash
XRAY_OPTIONS="patch_premain=true xray_mode=xray-basic verbosity=1" \
    pio test -e test_native_xray -v -f "protocols/lora_mesh/services/test_routing_unit"
```

#### 2. Analyze results

```bash
# Top 20 slowest functions by median time
llvm-xray-18 account xray-log.* -sort=med -sortorder=dsc -top=20 \
    -instr_map=.pio/build/test_native_xray/program

# Top 20 by total cumulative time
llvm-xray-18 account xray-log.* -sort=sum -sortorder=dsc -top=20 \
    -instr_map=.pio/build/test_native_xray/program

# Library functions only (exclude tests, STL, googletest)
llvm-xray-18 account xray-log.* -sort=med -sortorder=dsc --format=csv \
    -instr_map=.pio/build/test_native_xray/program \
    | sed -n '1p; /"loramesher::/p' | grep -v 'loramesher::test::' | head -20
```

> XRay log files (`xray-log.*`) are written to the project root by default.
> If too many arguments is shown, multiple `xray-log.*` are in the project root.

---

### Static Analysis (clang-tidy)

```bash
mkdir -p build && cd build
cmake .. -DBUILD_DESKTOP=ON -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cd ..

run-clang-tidy -p build/ src/          # all sources
clang-tidy -p build/ src/protocols/lora_mesh/services/network_service.cpp  # single file
```

Checks enabled: `clang-analyzer-*`, `bugprone-*`, `cppcoreguidelines-owning-memory`, `concurrency-mt-unsafe`, and others (see `.clang-tidy`).

---

### CI Gates

The workflow `.github/workflows/hardening.yml` runs three jobs on every pull request. Each one is a script you can run locally after `pio pkg install -e test_native_profile`, which downloads RadioLib and GoogleTest:

| Job | Command | Fails the pull request |
|-----|---------|------------------------|
| Warnings as errors | `bash scripts/check_warnings.sh` | yes: g++ compiles `src/` with `-Werror` for the warning classes that have no finding (`-Wall -Wextra -Wpedantic -Wshadow -Wformat=2 -Wnull-dereference -Wcast-align -Wduplicated-cond -Wlogical-op`) |
| clang-tidy | `bash scripts/run_clang_tidy.sh --report-only` | no: the narrow check list of `scripts/clang-tidy-ci.yaml` is reported in the job summary |
| Robustness replay | `bash test/fuzz/build.sh /tmp/lm-fuzz && bash test/fuzz/replay.sh /tmp/lm-fuzz` | yes, when a stored input outside `test/fuzz/known-failing.txt` makes a harness stop |

The robustness harnesses and the rules for the stored inputs are described in [test/fuzz/README.md](test/fuzz/README.md).

---

### Network Stress Test

`test/protocols/lora_mesh/services/test_network_stress/` runs a simulated multi-hop mesh under mixed traffic and reports delivery, latency, queue depth and TDMA schedule alignment.

**Topology:** clusters of 5 nodes (one head + 4 leaves in a star) whose heads form a backbone line; the Network Manager is the centre head. **Traffic:** non-reliable leaf→head telemetry, reliable unicast across the backbone, and reliable group sends from the Network Manager.

| Cell | Nodes | Worst-case hops | Asserts | Approx. run time |
|------|-------|-----------------|---------|------------------|
| `10n_uniform` | 10 | 3 | Pass/fail on 1-hop delivery, relay queue, TDMA alignment | ~1 min |
| `25n_uniform` | 25 | 6 | TDMA alignment only (other metrics reported); **opt-in** | ~5–10 min |

Build the suite once, then run a single cell directly (the full suite runs every cell):

```bash
# Build only (library + suite)
pio test -e test_native -f "protocols/lora_mesh/services/test_network_stress" --without-testing

# Run one cell, writing the (multi-MB, verbose) output to a file
.pio/build/test_native/program --gtest_filter='*10n_uniform' > stress.log 2>&1

# The 25-node cell is skipped unless explicitly enabled (it is not run in CI)
LORAMESHER_STRESS_FULL=1 .pio/build/test_native/program --gtest_filter='*25n_uniform' > stress25.log 2>&1

# Extract the results
grep -aE "STRESS SCORECARD|^(reliable|non-reliable|group|relay|collision|TDMA|superframe|VERDICT)|##METRICS##|##MISALIGNED##|  OK |FAILED" stress.log
```

**Reading the output:**

- **Scorecard:** delivery ratio per traffic class, reliable RTT and one-way latency, relay TX-queue depth (max / mean of the final quarter; queue capacity is 10), link collision rate, TDMA misalignments (a count, 0 when every neighbour listens in every slot a node transmits), superframe length and convergence time, and a `HEALTHY` / `COLLAPSED` verdict.
- `##METRICS## {...}`: the same values as one JSON line, for scripting.
- `##DATA## N<i> | ...`: each node's data band after settling — `T` = own TX slot, `R<j>` = listening to node `j`.
- `##ALLOC## N<i> ...`: per-node TX / RX / sleep slot counts and frame length.
- `##MISALIGNED## slot <s>: ...`: a slot where a node transmits but a neighbour is not listening to it.

**Tips:** always redirect to a file and search it with `grep -a` (the log contains colour codes); do not edit sources while a build is running; allow a long timeout for the 25-node cell. The fixture writes per-test logs to `test_logs/` in the current directory — on WSL, run the binary from a Linux directory (not `/mnt/<drive>`), since slow log writes there make the tests stall.

---

### Data Band Order Measurement (experimental switch)

One optional behaviour is off by default and can be measured with `test/protocols/lora_mesh/services/test_data_band_order/`:

| Switch | Setter on `LoRaMeshProtocolConfig` | Scope |
|--------|------------------------------------|-------|
| Interleaved order of the data band | `setDataBandOrder(DataBandOrder::INTERLEAVED)` | Network-wide: set it on the manager, the members follow the order its beacon announces |

See `PROTOCOL_SPEC.md` §5.1 for what it does. The suite runs every scenario (lines of 3 to 8 nodes, a tree, two rings, every start slot of the superframe, control indices out of hop order, a join under traffic, missed beacons, an incomplete routing table, a route change, 10 % and 30 % frame loss) once per order and per seed, and asserts correctness only.

```bash
pio test -e test_native_profile -f "protocols/lora_mesh/services/test_data_band_order" --without-testing

# One combination and seed (names: off, interleaved; seeds 42, 7, 2024).
# Without LORAMESHER_BAND_BENCH_FULL=1 only the 3-node line with seed 42 runs (as in CI).
LORAMESHER_BAND_BENCH_FULL=1 .pio/build/test_native_profile/program --gtest_filter='Variants/DataBandBench.*/interleaved_s42' > bench.log 2>&1

grep -aE "^\[(SAMPLE|NET|JOIN|LOSS|LATE|OVERLAP)\]" bench.log
```

- `[SAMPLE]`: one message: flow, payload size class, hops, whether it was delivered and its delay in ms (with the slot duration and the superframe length to convert).
- `[NET]`: one line per network: members, managers, control indices, data frames sent, data slots with two transmitters in range of one receiver (`data_overlaps`) and disagreements between slot tables.

---

## Contributing

### One-Time Setup

Enable the shared pre-commit hook (runs `clang-format-19` on staged files):

```bash
git config core.hooksPath .githooks
```

This catches formatting issues locally before they reach CI. Install `clang-format-19` to match the CI version:

```bash
# Ubuntu/Debian
sudo apt-get install clang-format-19
```

### Code Style

The project uses the [Google C++ Style Guide](https://google.github.io/styleguide/cppguide.html) with customizations defined in `.clang-format`.

Format all modified files:

```bash
# Format specific files
clang-format-19 -i src/path/to/file.cpp

# Format all source files
find src -name '*.cpp' -o -name '*.hpp' | xargs clang-format-19 -i
```

For deeper static analysis, run `clang-tidy` (see [Static Analysis](#static-analysis-clang-tidy) above).

### Testing Before Pushing

Run the full tests before pushing, they take several minutes but should pass before opening a PR:

```bash
pio test -e test_native -v"
```

### Reporting a Security Problem

Do not open a public issue. [SECURITY.md](SECURITY.md) explains how to report it in private.

### Conventions

- **C++20** standard required
- **4 spaces** indentation, no tabs
- **PascalCase** for classes and functions, **UPPER_CASE** for constants and enums
- **Trailing underscore** for private members (`config_`)
- **Doxygen comments** for public APIs
- Keep comments generic — describe *what* the code does, not *why* a specific change was made

---

## Protocol Design

LoRaMesher is a distance-vector mesh protocol layered over a TDMA superframe. Each node holds a slot allocation table and only transmits during its assigned slots; outside of those, it either listens for control traffic or sleeps. A single elected *Network Manager* distributes routing updates and slot allocations; election, joining, and recovery from manager loss are all driven by the protocol's seven-state machine (Initialization, Discovery, Joining, Normal Operation, Network Manager, Fault Recovery, NM Election; see [PROTOCOL_SPEC.md](PROTOCOL_SPEC.md) section 2).

For the full specification — state-machine transitions, message wire formats, routing algorithm, synchronization timing, discovery/joining flow, error handling, and performance characteristics — see [**PROTOCOL_SPEC.md**](PROTOCOL_SPEC.md). Sequence and superframe diagrams live under [`docs/`](docs/).

---

## Citation

If you use LoRaMesher in academic work, please cite one or both of:

```bibtex
@ARTICLE{9930341,
  author={Solé, Joan Miquel and Centelles, Roger Pueyo and Freitag, Felix and Meseguer, Roc},
  journal={IEEE Access},
  title={Implementation of a LoRa Mesh Library},
  year={2022},
  volume={10},
  pages={113158-113171},
  doi={10.1109/ACCESS.2022.3217215}
}
```

```bibtex
@article{SOLE2026108404,
  title   = {Large and reliable data transfer service for LoRa mesh network applications},
  author  = {Solé, J. Miquel and Pueyo Centelles, R. and Freitag, F. and Meseguer, R. and Baig, R.},
  journal = {Computer Communications},
  volume  = {248},
  year    = {2026},
  doi     = {10.1016/j.comcom.2025.108404}
}
```

- [IEEE Access (2022) — Implementation of a LoRa Mesh Library](https://ieeexplore.ieee.org/document/9930341)
- [Computer Communications (2026) — Large and reliable data transfer service for LoRa mesh network applications](https://doi.org/10.1016/j.comcom.2025.108404)

---

## License

MIT — see [LICENSE](LICENSE).
