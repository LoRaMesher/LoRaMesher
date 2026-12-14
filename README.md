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

> **Upgrading?** 2.0.0 changes the wire format (flash every node together) and 1.0.0 was a full rewrite of 0.0.x — see [MIGRATION.md](MIGRATION.md) for both upgrade paths. Per-version changes live in [CHANGELOG.md](CHANGELOG.md); the wire protocol is documented in [PROTOCOL_SPEC.md](PROTOCOL_SPEC.md).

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
  - [Restarts: OTA Updates and Deep Sleep](#restarts-ota-updates-and-deep-sleep)
  - [Diagnostics & Advanced](#diagnostics--advanced)
  - [Deployment Tips](#deployment-tips)
- [Configuration](#configuration)
- [Testing & Analysis](#testing--analysis)
  - [PlatformIO (recommended)](#platformio-recommended)
  - [CMake](#cmake)
  - [ASAN / UBSAN](#addresssanitizer--undefinedbehaviorsanitizer)
  - [TSAN](#threadsanitizer)
  - [Coverage](#profiling--code-coverage-llvm)
  - [XRay Profiling](#function-profiling-llvm-xray)
  - [Static Analysis](#static-analysis-clang-tidy)
  - [Network Stress Test](#network-stress-test)
- [Contributing](#contributing)
- [Protocol Design](#protocol-design)
- [Citation](#citation)
- [License](#license)

---

## Features

- **Mesh routing** — distance-vector protocol with automatic route discovery and maintenance
- **TDMA superframe** — deterministic slot scheduling; nodes sleep when not transmitting
- **Auto join / network formation** — nodes discover nearby networks or create a new one
- **Network manager election** — distributed NM election with configurable priority (see the [`AUTO` role warning](#use-one-network_manager-and-node_only-everywhere-else) before relying on it)
- **Warm restart** — keep the network id, member slots and sequence numbers across OTA reboots and deep sleep (`SaveState()`)
- **Runtime role changes** — promote a node to `NETWORK_MANAGER` or demote it back to `NODE_ONLY` at runtime via `SetNodeRole()`
- **Capability-aware discovery** — find the closest gateway or any node matching a capability bitmap (`GetClosestGateway`, `GetClosestNodeByCapability`)
- **Multi-module support** — SX1262, SX1268, SX1276, SX1278, SX1280 via RadioLib
- **Desktop simulation** — full native test environment with hardware mocks, no hardware required
- **Broadcast messaging** — TTL-based flooding with per-node de-duplication
- **Memory-safe** — tested under ASAN, UBSAN, and TSAN; no heap allocations per packet on ESP32
- **LLVM coverage** — instrumented test environment with `llvm-cov` HTML/text reports

---

## Quick Start

### PlatformIO (recommended)

1. Install [Visual Studio Code](https://code.visualstudio.com/) and the [PlatformIO extension](https://platformio.org/install/ide?install=vscode).
2. Clone this repository.
3. Open PlatformIO Home → **Projects** → **Add Existing** → pick the example below that matches your use case.
4. Build with PlatformIO (⌘/Ctrl+Alt+B). The examples pin `platform = espressif32@8.0.0` and are tested with RadioLib 7.8.1.
5. Upload to your LoRa board (tested on TTGO T-Beam v1.1).

| Example | Use when |
|---|---|
| `examples/simple_example` | First time with the library — minimal Builder + callback flow |
| `examples/queued_receive_example` | RX should be handled in a separate FreeRTOS task instead of inside the callback |
| `examples/battery_optimized_example` | Battery-powered nodes that sleep between TDMA slots |
| `examples/reliable_example` | Messages must be acknowledged — `SendReliable()` with delivery outcomes |
| `examples/group_example` | One message to many nodes — `JoinGroup()` / `SendGroup()` with member acknowledgements |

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

Result r = mesher->Start();
if (!r) {
    // r.GetErrorMessage() describes the failure
}
```

`Start()` is `[[nodiscard]] Result`; always check it. `Stop()` parks the library's tasks, puts the radio to sleep and discards the network state, queued messages and pending reliable deliveries. Calling `Start()` again restarts the node, which then rediscovers and rejoins a network from scratch — unless `SaveState()` stored a snapshot before `Stop()`, which `Start()` restores (see [Restarts](#restarts-ota-updates-and-deep-sleep)). Both calls are idempotent.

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
    // waiting for a beacon after a deep-sleep resume, or (kQueueFull) the
    // queue already holds what the node's data slots carry in a superframe.
}
if (Result r = mesher->IsReadyToSend(dst); !r) {
    // Same checks plus self-send rejection and route lookup.
}
```

A non-Success result for the destination overload does not preclude `Send()` from succeeding — direct delivery to a one-hop neighbor is attempted as a best-effort fallback.

**Runtime role changes**

```cpp
Result r = mesher->SetNodeRole(NodeRole::NETWORK_MANAGER);  // queued, applied at safe point
NodeRole current = mesher->GetNodeRole();
```

Transitions:
- `NODE_ONLY`/`AUTO` → `NETWORK_MANAGER` before joining: node creates a network immediately.
- `NODE_ONLY`/`AUTO` → `NETWORK_MANAGER` while joined: broadcasts NM_CLAIM; an incumbent NM with a worse election priority surrenders and its members re-elect the claimant (same-network election).
- `NETWORK_MANAGER` → `NODE_ONLY`/`AUTO` while NM: surrenders and triggers a re-election (~5 superframes of disruption).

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

---

### Deployment Tips

#### Use one `NETWORK_MANAGER` and `NODE_ONLY` everywhere else

> **Warning — do not deploy `NodeRole::AUTO` until network merge is implemented.** With `AUTO`, losing the Network Manager starts an election, and an election (or two nodes that both time out discovery) can split the mesh into separate networks. Cross-network merge is disabled (`kNetworkMergeEnabled = false`, see `PROTOCOL_SPEC.md` §10.6.9 and `docs/todo_network_merge.md`), so those networks never merge again. `AUTO` stays the default only for compatibility, and `Start()` logs a warning when it is in effect.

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
```

Avoid configuring two NMs in the same area — their networks stay separate for the same reason.

**Approximate time from boot to a fully joined node** (at SF7 / BW 125 kHz with the default 10-slot, 10 s discovery-phase superframes):

| Setup | NM up | Peer joined |
|---|---|---|
| One node `NETWORK_MANAGER`, peers `NODE_ONLY` (recommended) | **0 s** (network exists at boot) | 1–3 superframes after first beacon ≈ **10–30 s** |
| All nodes `AUTO` (default, not recommended) | ~30 s (discovery timeout + jitter) | NM time + 1–3 superframes ≈ **40–60 s** |

Once the network is operational, the NM scales slot duration to actual time-on-air — expect ~200 ms slots at SF7/BW125 and ~550 ms slots at SF10/BW125 (the formula is `ceil_50(ToA(max_packet_size) + guard + 50 ms margin)`). See [PROTOCOL_SPEC.md](PROTOCOL_SPEC.md) §5 and §6 for the full timing rules.

---

## Configuration

Add these defines before including `loramesher.h` (or in `platformio.ini` as `build_flags`):

```cpp
// Log level: 0=DEBUG  1=INFO  2=WARNING  3=ERROR  4=NO_LOG (default)
#define LORAMESHER_LOG_LEVEL 1

// Enable extra internal debug logs (task monitoring, state transitions)
// #define DEBUG

// Disable ANSI color codes in log output (useful when saving to flash)
// #define LOGGER_DISABLE_COLORS

// Adjust the log message buffer size (default: 128)
#define LOGGER_BUFFER_SIZE 256
```

### Spreading factor and `max_packet_size`

LoRaMesher selects a default `max_packet_size` from the active spreading factor and bandwidth so that time-on-air — and therefore TDMA slot duration — stays within practical bounds at high SF. At BW 125 kHz:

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
```

If you don't call `setMaxPacketSize()`, the SF-derived default is applied at protocol configuration time.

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

#### Fast simulation profile

`pio test -e test_native_sim` builds the tests optimised and without sanitizers, on a
deterministic simulation RTOS (`-DLORAMESHER_RTOS_SIM`, `src/os/rtos_sim.hpp`): every task is a
fiber, all fibers run one at a time on one thread, and virtual time jumps from event to event.
Two runs with the same seed give the same result. Suites that use the threaded mock's internals
(`test/test_os`) need `test_native`. Tests that need tasks to be threads skip themselves in this
profile with a reason (`RTOSCoverageTest`, `SuperframeServiceRaceConditionTest.ConcurrentAccess`).
Tests in real-time mode still run, but only virtual-time runs are deterministic.

Logging is set at run time, without rebuilding (desktop builds only):

| Variable | Effect |
|---|---|
| `LORAMESHER_LOG` | Minimum level: `debug`, `info`, `warning`, `error` or `none`. Default in `test_native_sim`: `error`; in other desktop builds: `debug` (set by `LORAMESHER_RUNTIME_LOG_DEFAULT`, 0 = debug … 4 = none) |
| `LORAMESHER_LOG_FILE` | Write all log output to this single file instead of the console. The mesh test fixtures then skip their per-test log files and mark each test start in this file. Without it, they write `<LORAMESHER_TEST_LOG_DIR>/<Suite>_<Test>.log` |

```bash
LORAMESHER_LOG=debug LORAMESHER_LOG_FILE=/tmp/sim.log ./program --gtest_filter='*10n_uniform*'
```

Levels removed at compile time with `LORAMESHER_LOG_LEVEL` cannot be turned back on.

#### Fast build loop: `scripts/sim.sh`

PlatformIO builds every suite as a separate project, so each suite recompiles `src/`.
`scripts/sim.sh` builds the same simulation profile with CMake (Linux or WSL): the library once,
one executable per test directory, with Ninja, ccache and mold (or lld) when they are installed.
An edit in one source file then rebuilds in seconds.

```bash
bash scripts/sim.sh all                     # build every suite, run them in parallel, print a summary
bash scripts/sim.sh test test_routing --gtest_filter='GroupAckTests.*'   # build one suite and run it
bash scripts/sim.sh build test_node_reboot  # build only
bash scripts/sim.sh list                    # suite names
bash scripts/sim.sh configure               # after adding or removing a source file
```

A suite is a directory below `test/` or any unique ending of it (`test_routing`,
`services/test_routing`). The build goes to `~/.cache/loramesher-sim/<repo>-<hash>`
(`LORAMESHER_SIM_BUILD_DIR` overrides it); `all` writes each suite's output to `results/` there
and the per-test logs to `test_logs/<suite>/`. `LORAMESHER_LOG`, `LORAMESHER_LOG_FILE` and
`LORAMESHER_TEST_SEED` pass through to the tests. The configure step works offline when RadioLib
is in `.pio/libdeps/` (after any PlatformIO build) and GoogleTest is installed as the system
package `googletest` (`/usr/src/googletest`); otherwise CMake downloads them. The build uses
the system GoogleTest (1.14 on Ubuntu 24.04), PlatformIO uses 1.17. Compiler warnings do not
stop this build (`-DLORAMESHER_WERROR=OFF`).

Measured on WSL2 (12 threads, repo on `/mnt/d`), all 28 suites:

| Step | Time |
|---|---|
| Clean build, empty ccache | 183 s |
| Clean build, warm ccache | 10 s |
| Rebuild with no change | 0.7 s |
| Rebuild after changing one `src/` file (`network_service.cpp`) | 7.8 s |
| Same change, build one suite and run a test filter | 7.2 s |
| Rebuild after changing one mesh test file (`basic_routing_test.cpp`), one suite | 12 s |
| Rebuild after changing a header that every file includes (`os/rtos_sim.hpp`) | 124 s |
| Run every suite (`all`, in parallel) | 7.4 s |

For comparison, `pio test -e test_native_sim -f <suite> --without-testing` takes 30–43 s for one
suite even when nothing changed, with ccache and `PLATFORMIO_BUILD_DIR` on the Linux file system.

CI runs this profile on every push and pull request (`.github/workflows/sim.yml`): it installs
clang, CMake, Ninja, ccache, mold and `googletest`, restores the ccache directory (keyed on the
clang version and the CMake files), builds every suite with `scripts/sim.sh build` and runs them
with `scripts/sim.sh all`. The job fails when a suite fails, crashes, runs no test or is missing
from the summary. It then runs the 10-node stress test twice
(`scripts/sim.sh test test_network_stress`) and fails if the `##METRICS##` lines differ. On
failure, `results/`, `test_logs/` and the two stress runs are uploaded as the `sim-results`
artifact.

#### Simulated radio channel

`VirtualNetwork` (`test/utils/network_testing_impl.hpp`) carries frames between the mock radios.
Its channel model (`sim::ChannelModel`, `test/utils/sim_channel.hpp`) has two modes:

- **Legacy** (default, used by every existing test): binary links set with `SetLinkStatus()`,
  fixed RSSI -65 dBm and SNR 8 dB, any overlap of two arrivals at a receiver loses both.
- **Physical** (`SetChannelModel(sim::ChannelModel::Physical())` before creating nodes): received
  power = TX power - path loss, set per pair (`SetPathLoss()`), loaded from a CSV matrix
  (`LoadPathLossCsv()`, lines `src,dst,path_loss_db`) or derived from node positions
  (`SetNodePosition()`) with a log-distance model and seeded log-normal shadowing. Noise floor
  -174 + 10 log10(BW) + NF (6 dB); a frame alone needs SNR ≥ -7.5 dB at SF7 down to -20 dB at
  SF12. A frame occupies [start, start + time on air] (exact, in µs) and is resolved at its end:
  the receiver must listen from the preamble start to the frame end and must not transmit
  meanwhile. Overlapping frames add their power, also below sensitivity: with the same SF the
  wanted frame survives if it is 6 dB (configurable) above their sum and the receiver locked on
  it (it started first, or it is stronger and started at most 3 preamble symbols later); with
  another SF it survives an interferer up to 8 dB (SF7) … 23 dB (SF12) stronger; another
  frequency channel does not interfere. The radios receive the real RSSI and SNR.

Both modes keep, per node and exactly in virtual time, the time in TX, RX, idle and sleep, the
energy (SX1262 currents at 3.3 V by default; `sim::EnergyModel`), the airtime with its maximum
over any sliding hour and over fixed hours and the duty-cycle violations (1 % budget), and the
frames and bytes sent and received per message type (`GetRadioStats()`), plus the lost frames
by cause (`GetLossCounters()`). The tests are in `test/utils/test_sim_channel`.

#### Scenario runs: `lmsim`

The same build makes `lmsim`, which runs one JSON scenario (topology, protocol settings,
traffic per class, node resets and link changes) in virtual time and prints one JSON line with
delivery ratio and latency per class, convergence and recovery times, queue depth, collisions
and per-node airtime. `tools/lmsim/optimize.py` searches protocol settings with Optuna against
those metrics. See [tools/lmsim/README.md](tools/lmsim/README.md).

```bash
bash scripts/sim.sh run tools/lmsim/scenarios/grid25.json --seed 3 --csv /tmp/grid25.csv
```

### CMake

```bash
mkdir build && cd build
cmake .. -DBUILD_DESKTOP=ON
cmake --build . --target loramesher_lib   # library only
cmake --build . --target build_all_tests  # build tests
cmake --build . --target run_all_tests    # build + run
ctest                                     # alternative runner
```

`-DLORAMESHER_SIM=ON` selects the simulation profile (same settings as `test_native_sim`, see
`scripts/sim.sh`); `-DLORAMESHER_WERROR=OFF` keeps warnings from failing the build.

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

### Network Stress Test

`test/protocols/lora_mesh/services/test_network_stress/` runs a simulated multi-hop mesh under mixed traffic and reports delivery, latency, queue depth and TDMA schedule alignment.

**Topology:** clusters of 5 nodes (one head + 4 leaves in a star) whose heads form a backbone line; the Network Manager is the centre head. **Traffic:** non-reliable leaf→head telemetry, reliable unicast across the backbone, and reliable group sends from the Network Manager.

| Cell | Nodes | Worst-case hops | Asserts | Approx. run time |
|------|-------|-----------------|---------|------------------|
| `10n_uniform` | 10 | 3 | Pass/fail on 1-hop delivery, relay queue, TDMA alignment | ~1 min |
| `25n_uniform` | 25 | 6 | TDMA alignment only (other metrics reported); **opt-in** | ~5–10 min |
| `10n_physical` | 10 | 5 | TDMA alignment only; same roles and traffic on the physical channel, nodes on a line 2.2 km apart (decodable up to two positions away) | ~2 s (`scripts/sim.sh`) |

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

- **Scorecard:** delivery ratio per traffic class, reliable RTT and one-way latency, relay TX-queue depth (max / mean of the final quarter; queue capacity is 10), link collision rate, TDMA misalignments (a count, 0 when every neighbour listens in every slot a node transmits), superframe length and convergence time, and a `HEALTHY` / `COLLAPSED` verdict. Below it, from the radio accounting of the measured window: the most airtime of a node in any hour and the duty-cycle violations, the energy per node (min / median / max, mAh per day), the data and control frames and bytes sent, and the frames delivered and lost by cause.
- `##METRICS## {...}`: the same values as one JSON line, for scripting (`airtime_max_hour_ms` lists every node).
- `##DATA## N<i> | ...`: each node's data band after settling — `T` = own TX slot, `R<j>` = listening to node `j`.
- `##ALLOC## N<i> ...`: per-node TX / RX / sleep slot counts and frame length.
- `##MISALIGNED## slot <s>: ...`: a slot where a node transmits but a neighbour is not listening to it.

**Tips:** always redirect to a file and search it with `grep -a` (the log contains colour codes); do not edit sources while a build is running; allow a long timeout for the 25-node cell. The fixture writes per-test logs to `test_logs/` in the current directory — on WSL, run the binary from a Linux directory (not `/mnt/<drive>`), since slow log writes there make the tests stall.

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

### Conventions

- **C++20** standard required
- **4 spaces** indentation, no tabs
- **PascalCase** for classes and functions, **UPPER_CASE** for constants and enums
- **Trailing underscore** for private members (`config_`)
- **Doxygen comments** for public APIs
- Keep comments generic — describe *what* the code does, not *why* a specific change was made

---

## Protocol Design

LoRaMesher is a distance-vector mesh protocol layered over a TDMA superframe. Each node holds a slot allocation table and only transmits during its assigned slots; outside of those, it either listens for control traffic or sleeps. A single elected *Network Manager* distributes routing updates and slot allocations; election, joining, and recovery from manager loss are all driven by the protocol's six-state machine (Initialization → Discovery → Joining → Normal Operation → Network Manager → Fault Recovery).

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
