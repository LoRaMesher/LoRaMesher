# LoRaMesher Gateway Uplink Example

A gateway node that forwards the data it receives from the mesh to a second
link, and uses that link only while the mesh schedule leaves the node silent.

## What This Example Does

1. One node (the one whose address is `GATEWAY_ADDRESS`) is the **gateway**
   and the Network Manager. It announces the `GATEWAY` capability.
2. Every other node is a **sensor**: it looks up the closest gateway with
   `GetClosestGateway()` and sends it a small reading every 30 seconds.
3. The gateway stores each received message in a fixed queue of 16 records.
4. For the oldest record it asks the library for the next silent window that
   is long enough for the second link:

   ```cpp
   const uint32_t busy_ms = uplink.BusyTimeMs(record.length);
   const auto window = mesher->GetNextSilentWindow(busy_ms, kUplinkGuardMs);
   ```

5. When the window is open (`time_until_start_ms == 0`) and still valid
   (`IsSilentWindowValid(*window)`), the record goes out on the second link.
   Otherwise the gateway waits a short time and asks again.

The second link in this example is `PrintingUplinkLink`, a stub that prints
each frame on the serial port. The example builds and runs with LoRa boards
only.

## What a Silent Window Is

The mesh runs on a repeating superframe of time slots. Each node has slots in
which it transmits, slots in which it listens, and SLEEP slots in which it
does neither. A silent window is a run of consecutive SLEEP slots of this
node, with a guard removed at each end.

`GetNextSilentWindow(airtime_ms, guard_ms, network_wide_only)` returns:

| Field | Meaning |
|-------|---------|
| `time_until_start_ms` | Time until the window starts. 0 means it is open now |
| `duration_ms` | Length of the window |
| `start_slack_ms` | A transmission of `airtime_ms` may start this long after the start of the window and still ends inside it |
| `start_ms` | Start on the library clock (`GetRTOS().getTickCount()`), which is not `millis()` |
| `first_slot`, `slot_count` | The SLEEP slots the window is taken from |
| `network_wide` | true if the window lies in the sleep band, where no node of the network has an active slot |
| `generation` | Value of `GetSilentWindowGeneration()` when the window was read |

Two kinds of window exist:

- **The sleep band.** Every superframe ends its active part with a band of
  SLEEP slots that is the same for every node of the network. In it no node
  that follows the schedule transmits. Ask for it with
  `network_wide_only = true`. Use it when the second link shares the band of
  the mesh.
- **SLEEP slots of this node only.** A node also sleeps in data slots of
  nodes it does not hear. Other nodes may transmit there. These windows are
  enough when the second link only has to stay clear of this node's own
  transmissions and receptions.

## When a Window Stops Being Valid

The slot table is rebuilt when nodes join or leave, and the node may
resynchronize. A window read earlier can then point at slots that are no
longer SLEEP. The library offers two checks:

- `IsSilentWindowValid(window)` returns false once the SLEEP slots changed,
  the superframe changed length, the schedule moved by more than the guard,
  the node stopped being a synchronized member, or the window ended.
- `GetSilentWindowGeneration()` is a counter that grows whenever the SLEEP
  slots of the node change. Compare it with `window.generation`.

The example asks for the window again in every pass of `loop()` and checks
it right before sending, so it never acts on an old one.

## What Is Provided and What Is Not

Provided by the library:

- The accessor: when this node's next silent window starts, how long it is,
  and whether an earlier answer still holds.

Not provided:

- **No satellite modem driver**, and no driver for any other second link.
  `uplink_link.hpp` is an interface of three methods for you to implement.
- **No change to the mesh schedule.** The library does not reserve, extend or
  move a slot for the second link. If the schedule has no run of SLEEP slots
  long enough, `GetNextSilentWindow()` returns no window.
- **No supervision of the second radio.** The application owns it and must
  be finished when the window ends. The library does not wait: at the next
  active slot the node transmits or listens on the mesh whatever the second
  link is doing.
- **No protection from other networks.** The sleep band is silent for the
  nodes that follow this network's schedule. A node that has not joined yet,
  or another network on the same channel, can still transmit.
- **No delivery guarantee on the second link.** Retries, acknowledgements
  and storage across a restart belong to the application. The queue of this
  example lives in RAM and drops the oldest record when it is full.

## Things to Decide for a Real Second Link

- `BusyTimeMs()` must cover everything `Send()` does: modem wake-up, the
  transmission and any acknowledgement it waits for. A value that is too
  small lets the second link run into the next mesh slot.
- The guard (`kUplinkGuardMs`, 100 ms here) covers the clock offset between
  nodes and the time your code needs to react. Raise it for a slow modem
  interface.
- A long frame needs a long window. The length of the sleep band follows
  from the network settings (`SlotConfig`: target duty cycle, minimum sleep
  fraction, slot duration), which the Network Manager applies. With few
  SLEEP slots a long frame never fits: split it or change those settings.
- If you use `withPrepareSleepCallback()` the MCU light-sleeps through runs
  of SLEEP slots. Return `SleepResult{false}` from that callback while the
  second link is in use.

## Hardware Requirements

Two or more boards supported by the simple example. Update the pin
definitions in `src/main.cpp` for your board, and set `GATEWAY_ADDRESS` to
the address of the board that is the gateway (each board logs its address
at start).

## Building and Uploading

```bash
pio run -e ttgo-lora32-v1
pio run -e ttgo-lora32-v1 -t upload
pio device monitor -b 115200
```

## Expected Output

On a sensor node:

```
Reading 1 sent to gateway 0x3adf
```

On the gateway:

```
Uplink: printing stub, no second radio
Uplink: 6 bytes: 5c 2b 1 0 0 0
```

The first two bytes are the source address, the rest is the payload.
