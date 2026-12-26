# Log line format

This page is the contract between the library's log output and the tools that
read it: `log_analyzer.html`, `tools/lm_trace.py` and
`experiments/parse_logs.py`. The lines listed here keep their text. A field is
only ever added at the end of a line, so a pattern written for an earlier
version keeps matching.

`test/test_utils/packet_log_test.cpp` pins the packet lines character by
character. Change that test, this page and the tools together.

## What a line looks like

```
[INFO] [0x1001] PKT_TX dst=0x1000 src=0x1001 type=0x42 size=12 via=- seq=- slot=14 sf=1 t=1007331 res=ok
```

| Part | Meaning |
|---|---|
| `[INFO]` | Level: `DEBUG`, `INFO`, `WARNING` or `ERROR` |
| `[0x1001]` | Address of the node whose task wrote the line. Missing on lines written before the node has an address |
| rest | The message |

The library writes no timestamp. The capture side adds one in front, and the
tools accept these forms:

| Form | Written by |
|---|---|
| `[1007331 ms] [INFO] [0x1001] ...` | Native tests (`FileLogHandler`) |
| `11:10:33.936 > [INFO] [0x1001] ...` | `pio device monitor` with the `time` filter |
| `[2026-03-23 14:30:05.123] [INFO] [0x1001] ...` | Capture scripts |
| `2026-03-13 05-14-25.659266 [INFO] [0x1001] ...` | Capture scripts |

Colour codes around a line are ignored by the tools.

## Levels

| `LORAMESHER_LOG_LEVEL` | Lines in the capture | Enough for |
|---|---|---|
| `2` (default) | Warnings and errors only | Nothing below works |
| `1` (the examples) | Packet lines, slot transitions, state changes, data delivery lines | Timeline, messages, statistics, delivery, slot analysis, `lm_trace.py` |
| `0` | Also `RTENTRY`, `Source`, `LinkStats`, `SlotTable` | Network and topology views, link quality charts |

## Packet lines (INFO)

One line for every frame the protocol hands to the radio and one for every
frame it takes from the radio.

```
PKT_TX dst=0x1002 src=0x1000 type=0x11 size=13 via=0x1001 seq=229 slot=6 sf=4 t=1033050 res=ok
PKT_RX src=0x1000 dst=0x1002 type=0x11 size=13 rssi=-100.0 snr=0.0 via=0x1001 seq=229 slot=6 sf=4 t=1033097 res=ok
```

| Field | Format | Meaning |
|---|---|---|
| `dst` | `0x%04X` | Destination address in the frame header |
| `src` | `0x%04X` | Source address in the frame header: the node that created the frame, also when another node forwards it. The node that transmits or receives is the `[0x....]` tag of the line |
| `type` | `0x%02X` | Message type (table below) |
| `size` | decimal | Frame size on air, bytes |
| `rssi` | one decimal | `PKT_RX` only, dBm |
| `snr` | one decimal | `PKT_RX` only, dB |
| `via` | `0x%04X` or `-` | Next hop. `-` for frame types without one |
| `seq` | decimal or `-` | Sequence number of the source, 0 to 255. `-` for frame types without one |
| `slot` | decimal | Slot of this node's schedule the frame was sent or received in |
| `sf` | decimal | This node's own count of superframes. It is not a network-wide number |
| `t` | decimal | This node's clock, ms. `PKT_TX`: when the frame was handed to the radio. `PKT_RX`: when the radio finished receiving it |
| `res` | `ok` or `err<N>` | `PKT_TX`: result of the radio call. `PKT_RX`: result of processing the frame. `N` is a `LoraMesherErrorCode` value |

Field order is fixed. `PKT_TX` starts with `dst`, `PKT_RX` starts with `src`,
as they always did.

`via` and `seq` are present for `DATA`, `DATA_BROADCAST`, `DATA_RELIABLE`,
`DATA_GROUP` and `ACK`.

`PKT_TX` is written after the radio call returns, so the line adds no delay
before the transmission. `PKT_RX` is written by the protocol task after it
processed the frame. A frame the radio task could not queue has an `ERROR`
line and no `PKT_RX`.

One pattern reads both lines:

```
PKT_(TX|RX) (?:dst|src)=0x([0-9A-F]{4}) (?:src|dst)=0x([0-9A-F]{4}) type=0x([0-9A-F]{2}) size=(\d+)(?: rssi=(-?\d+\.\d) snr=(-?\d+\.\d))? via=(-|0x[0-9A-F]{4}) seq=(-|\d+) slot=(\d+) sf=(\d+) t=(\d+) res=(ok|err\d+)
```

Captures made before `via` was added end at `size=` (`PKT_TX`) or `snr=`
(`PKT_RX`). The tools read both.

### Message types

| `type` | Name | | `type` | Name |
|---|---|---|---|---|
| `0x11` | DATA | | `0x42` | JOIN_REQUEST |
| `0x12` | DATA_BROADCAST | | `0x43` | JOIN_RESPONSE |
| `0x13` | DATA_RELIABLE | | `0x44` | SLOT_REQUEST |
| `0x14` | DATA_GROUP | | `0x45` | SLOT_ALLOCATION |
| `0x21` | ACK | | `0x41` | SYNC_BEACON |
| `0x32` | ROUTE_TABLE | | `0x47` | NM_CLAIM |

Release 2.0.0 sent the sync beacon with type `0x46`. The tools read both.

In a network with a key the type byte of a frame on air has two more bits set, `0x80` and `0x08`. A `PKT_TX` or `PKT_RX` line of such a frame has that type and the size on air, with the tag. Its addresses, `via` and `seq` are the ones of the frame before it was encrypted. A frame a node could not open has a `PKT_RX_REFUSED` line with `type`, `size`, `rssi`, `snr` and `reason`, and no addresses.

## Other lines the tools read

| Line | Level | Read for |
|---|---|---|
| `Slot 3 transition: type=TX start=1001500` with ` (new superframe)` on slot 0 | INFO | Timeline rows, superframe boundaries, slot analysis |
| `Network service state changed to 4`, `Protocol state changed to 4` | INFO | State changes |
| `*** RECEIVED MESSAGE: type 0x46 from 0x1000 to 0xFFFF (my state: 1, timestamp: 1000107) ***` | INFO | Reception, captures without `PKT_RX` |
| `*** PROCESSING JOIN_REQUEST from 0x1001 (state: 4, network_manager: 0x1000) ***` | INFO | Join analysis |
| `Sending DATA to 0x1002 via 0x1001 (ttl=10, seq=229), payload_size=3` | INFO | Delivery view: sent |
| `Forwarding DATA: src=0x1000, dest=0x1002, seq=229, ttl=10` | INFO | Delivery view: forwarded |
| `DATA reached final destination: src=0x1000, dest=0x1002, seq=229, payload_size=3` | INFO | Delivery view: delivered |
| `DATA TTL expired: src=..., dest=..., seq=..., dropping` | WARNING | Delivery view: dropped |
| `No route to dest=0x.... for forwarding: src=0x...., seq=...` | ERROR | Delivery view: dropped |
| `Dropping duplicate DATA from 0x.... seq=...` | DEBUG | Delivery view: duplicate |
| `RTENTRY dest=0x1000 via=0x1000 hops=1 quality=64 active=1 nm=0` with ` cap=0x.. slots=..` when enabled | DEBUG | Network and topology views |
| `Source 0x1000: remote_quality=0 ewma=121 link_quality=64 expected=1 received=1` | DEBUG | Link quality charts |
| `LinkStats 0x1000: quality 64 -> 54 (ewma=54 remote=0 exp=5 recv=2 missed=4)` | DEBUG | Link quality charts |
| `SlotTable[16] NM=1000 hop=0:` and its rows | DEBUG | Slot table |

### Slot table

Every row is a log line of its own, with the level and the node tag:

```
[DEBUG] [0x1000] SlotTable[16] NM=1000 hop=0:
[DEBUG] [0x1000] 00|ST CT TX TX .. .. .. .. .. .. .. .. .. .. DR DR
[DEBUG] [0x1000]   TX:#2-3(self)
```

Captures made before this have the rows as bare lines without level or node
tag. The tools take a bare line as the continuation of the line above it.

## Reading a capture

```
python tools/lm_trace.py capture-node1.log capture-node2.log capture-node3.log
```

prints who sent each frame, who heard it and where a data frame stopped. See
`tools/README.md`.
