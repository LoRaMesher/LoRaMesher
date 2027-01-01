# Routing log lines

Four INFO lines let a log capture answer three questions without the frame
bytes: what did each routing frame carry, what did the receiver do with each
entry, and what was a node's routing table at a given time.

| Line | Written when | By |
|---|---|---|
| `RT_TX` | a routing frame was handed to the radio | the sender |
| `RT_RX` | a routing frame was received and processed | the receiver |
| `RT_TABLE` | the routes of the table changed, and every 5 minutes | every node that transmits |
| `NM_COUNTS` | the counts announced in the sync beacon changed | the network manager |

The lines are built from decoded fields, never from frame bytes, so they read
the same whatever the encoding of the frame on the air. They carry routing
fields only: no key, no payload.

Each line is one event, starts with a fixed word and has its fields in a fixed
order as `name=value` separated by one space. Addresses are 4 hexadecimal
digits in upper case without `0x`. Capabilities are 2 hexadecimal digits.
Every other number is decimal. A control slot index that is not assigned is
`-`. New fields, if any are added later, go before `e=`, and a new item of an
entry goes at its end, so a tool that reads the fields it knows keeps working.

These lines can be longer than the 127 characters of other log lines. The
longest possible line is an `RT_RX` with 16 entries, 649 characters without
the `[INFO] [0x....] ` prefix. The buffer holds 720.

`RT_RX` lists every entry of the frame only when the node logs at DEBUG. At
INFO it lists the entries that changed the table or were refused, see
[which entries an RT_RX lists](#which-entries-an-rt_rx-lists).

## Examples

Real lines of a three node chain (`0x1000` is the manager, `0x1002` reaches it
through `0x1001`), with the packet lines of the same frames next to them. The
`[N ms]` at the start is added by the test harness. On a device a line starts
at `[INFO]`.

```
[1018550 ms] [INFO] [0x1000] PKT_TX dst=0xFFFF src=0x1000 type=0x32 size=33
[1018550 ms] [INFO] [0x1000] RT_TX n=2 p=1/1 nr=0 to=FFFF nm=1000 v=3 ci=0 caps=00 ds=2 e=1001:1:1001:64:0:1:00:7,1002:2:1001:64:0:2:00:4
[1018622 ms] [INFO] [0x1001] PKT_RX src=0x1000 dst=0xFFFF type=0x32 size=33 rssi=-100.0 snr=0.0
[1018622 ms] [INFO] [0x1001] RT_RX n=2 p=1/1 nr=0 from=1000 nm=1000 v=3 ci=0 caps=00 ds=2 rq=0 res=ok e=-
[1019049 ms] [INFO] [0x1001] RT_TABLE n=2 p=1/1 why=change e=1000:1:1000:A:189:0:00:0,1002:1:1002:A:128:2:00:2
[1017050 ms] [INFO] [0x1000] NM_COUNTS slots=18>26 ctrl=2>3 depth=1>2 slot_ms=500>500 why=ctrl_up+depth_up
```

Read as: `0x1000` sent a routing frame with two entries. `0x1001` received it
(`n=2`) and nothing in it changed its table or was refused, so the list is
`e=-`. The same reception on a node that logs at DEBUG shows why:

```
[1018622 ms] [INFO] [0x1001] RT_RX n=2 p=1/1 nr=0 from=1000 nm=1000 v=3 ci=0 caps=00 ds=2 rq=0 res=ok e=1001:1:1001:64:0:1:00:S:7,1002:2:1001:64:0:2:00:H:4
```

The first entry is `0x1001` itself (`S`), and the second is a destination
that `0x1000` reaches through `0x1001` (`H`). A reception that changes the
table lists the entry at INFO too:

```
[1019121 ms] [INFO] [0x1002] RT_RX n=2 p=1/1 nr=0 from=1001 nm=1000 v=2 ci=1 caps=00 ds=2 rq=0 res=ok e=1000:1:1000:189:189:0:00:U:3
```

## RT_TX and RT_RX

```
RT_TX n=<entries> p=<part>/<parts> nr=<refresh entries> to=<dst> nm=<manager> v=<version> ci=<index> caps=<caps> ds=<slots> e=<entry>,<entry>,...
RT_RX n=<entries> p=<part>/<parts> nr=<refresh entries> from=<src> nm=<manager> v=<version> ci=<index> caps=<caps> ds=<slots> rq=<quality> res=<result> e=<entry>,<entry>,...
```

| Field | Meaning |
|---|---|
| `n` | Number of full entries in the frame, also when `e=` lists fewer |
| `nr` | Number of refresh entries in the frame, also when `e=` lists fewer |
| `p` | Line number and number of lines for this frame. A line holds up to 16 listed entries, so `p=1/1` unless more are listed |
| `to` | Destination of the frame, `FFFF` for a broadcast |
| `from` | Sender of the frame |
| `nm` | Network manager the sender follows, `0000` when it has none |
| `v` | Table version of the sender, 0 to 255, one more in every frame it builds. It is the sequence other nodes pass on for the sender |
| `ci` | Control slot index of the sender |
| `caps` | Capabilities of the sender |
| `ds` | Data slots of the sender |
| `rq` | `RT_RX` only: how well the sender says it hears this node, 0 to 255. 0 when the frame has no entry for this node |
| `res` | `RT_RX` only: what was done with the frame, see below |
| `e` | The listed entries, or `-` when there are none. `RT_TX` lists every entry of the frame. `RT_RX` lists what the log level selects, see below |

A full entry is `dest:hops:next:q:rq:ci:caps:sq`, and in `RT_RX` a verdict
letter comes before the sequence: `dest:hops:next:q:rq:ci:caps:V:sq`.

A refresh entry starts with `~` and is `~dest:hops:sq`, in `RT_RX`
`~dest:hops:sq:V`. It stands for the full entry the sender sent before, with
a new hop count and sequence. The refresh entries of a frame are listed
after its full entries, in the same `e=` list and with the same 16 items per
line.

| Item | Meaning |
|---|---|
| `dest` | Destination |
| `hops` | Hop count from the sender to the destination |
| `next` | Next hop the sender uses for the destination |
| `q` | Link quality of the route, 0 to 255 |
| `rq` | How well the sender hears the destination directly, 0 to 255, 0 when it is not a direct neighbour |
| `ci` | Control slot index of the destination |
| `caps` | Capabilities of the destination |
| `V` | `RT_RX` only: what the receiver did with the entry |
| `sq` | Sequence of the destination: the table version that node last sent, as the sender of this frame holds it, 0 to 255 |

`res` values:

| `res` | Meaning | Verdicts |
|---|---|---|
| `ok` | The entries were evaluated one by one | one letter each |
| `nosrc` | The sender is not an active direct neighbour of the receiver, so none of its routes is usable | all `-` |
| `foreign` | The sender follows another network manager | all `-` |
| `bad` | The frame could not be decoded | no entries |

Verdict letters:

| Letter | Meaning | Table changed | Listed at |
|---|---|---|---|
| `A` | New destination, stored | yes | INFO |
| `U` | The stored route took what the entry offers: next hop, hop count, quality, data slots or capabilities | yes | INFO |
| `W` | The offer is not taken yet. Either the stored route is inactive and needs more frames before it is used again, or the node has no route to this destination and the offer is longer than the shortest path it held, so it waits 1.5 route timeouts first | no | INFO |
| `X` | The route would be longer than the hop limit | no | INFO |
| `Z` | Destination 0 or hop count 255 | no | INFO |
| `T` | New destination and no room in the table | no | INFO |
| `F` | Same route as stored, offered by its next hop with a sequence that is news, or the same sequence for the first time again. Its age was reset | no | DEBUG |
| `K` | The stored route is at least as good. The entry was not used. Also a refresh entry for a route whose next hop is not the sender, and a move to a path with older news that did not happen | no | DEBUG |
| `S` | The destination is the receiver itself | no | DEBUG |
| `H` | The sender reaches the destination through the receiver (split horizon) | no | DEBUG |
| `-` | Not evaluated, see `res` | no | DEBUG |

A node that lost its 1-hop route to 1003 and is offered a 3-hop path writes `W` for that entry until the wait is over:

```
[1250300 ms] [INFO] [0x1001] RT_RX n=2 p=1/1 nr=0 from=1002 nm=1000 v=7 ci=2 caps=00 ds=2 rq=180 res=ok e=1003:2:1004:120:0:3:00:W:12
```

An entry "offered but not taken" is one with `K`, `W`, `H`, `X`, `Z` or `T`,
or any entry of a frame with `res=nosrc` or `res=foreign`.

### Which entries an RT_RX lists

One `RT_RX` line is written for every routing frame received, at both
levels, with all the frame fields and `n`, the number of entries of the
frame. The level only selects the entries in `e=`:

- At INFO (`LORAMESHER_LOG_LEVEL=1`, or a run-time level of INFO): the
  entries with `A`, `U`, `W`, `X`, `Z` or `T`. These are the ones that
  changed the table or that the node refused for a reason that is not the
  normal state of a settled network. A frame with none of them has `e=-`.
  So has a frame with `res=nosrc`, `res=foreign` or `res=bad`: its `res`
  says what happened to all of its entries.
- At DEBUG (`LORAMESHER_LOG_LEVEL=0` and a run-time level of DEBUG): every
  entry, which adds `F`, `K`, `S`, `H` and `-`. These repeat in every frame
  of a settled network.

The line is an INFO line in both cases and its fields do not change. A tool
that needs every entry of a frame reads the `RT_TX` of the sender, which
always lists them all. When `e=` holds fewer entries than `n`, the others
had one of the DEBUG verdicts.

## RT_TABLE

```
RT_TABLE n=<rows> p=<part>/<parts> why=<change|timer> e=<row>,<row>,...
```

A row is `dest:hops:next:S:q:ci:caps:age`.

| Item | Meaning |
|---|---|
| `dest` | Destination |
| `hops` | Hop count |
| `next` | Next hop |
| `S` | `A` active, `I` inactive |
| `q` | Link quality of the route, 0 to 255 |
| `ci` | Control slot index of the destination |
| `caps` | Capabilities of the destination |
| `age` | Seconds since the destination was last confirmed, at most 99999 |

`n` is the number of rows of the whole table. A line holds up to 16 rows. A
longer table continues in the next lines, `p=2/3`, `p=3/3`, each with the same
`n` and `why`.

`why=change`: a destination was added or removed, or the next hop, hop count
or active state of a route changed since the last dump. `why=timer`: none of
that changed for `routing_log_table_interval_ms` (default 300000, 5 minutes).
A change of link quality alone does not cause a dump.

The dump is written right after the node handed a frame of its own to the
radio, so a change shows at the node's next transmission, at most one
superframe later for a node that sends its routing frame every superframe. A
node that does not transmit (still looking for a network) writes no
`RT_TABLE`. What changed between two dumps is their difference. The `RT_RX`
lines between them say which entry caused it.

## NM_COUNTS

```
NM_COUNTS slots=<old>><new> ctrl=<old>><new> depth=<old>><new> slot_ms=<old>><new> why=<reasons>
```

| Field | Meaning |
|---|---|
| `slots` | Slots per superframe announced in the sync beacon |
| `ctrl` | Number of control slots (node count) announced |
| `depth` | Network depth announced (`max_hops` of the beacon) |
| `slot_ms` | Slot duration announced |
| `why` | Which values moved, joined by `+`: `ctrl_up`, `ctrl_down`, `depth_up`, `depth_down`, `slot_ms`, or `slots` when only the slot count moved. `first` for the first beacon of this manager, whose old values are `-` |

Written by the manager only, once per change, after the first beacon with the
new counts was handed to the radio. The line says which counts moved, not the
event behind it (a join, a node that left). The lines around it do.

## Switches

| Switch | Default | Effect |
|---|---|---|
| `-DLORAMESHER_LOG_ROUTING=0` (build flag) | `1` at log level 0 or 1 | `0` compiles the four lines out |
| `LoRaMeshProtocolConfig::setRoutingLog(false)` | on | Turns the four lines off for a node at run time |
| `LoRaMeshProtocolConfig::setRoutingLogTableIntervalMs(ms)` | 300000 | Longest time between two `RT_TABLE` dumps, 0 for changes only |

The lines are INFO lines. A build with the default log level (WARNING) does
not contain them, and `LOG.SetLogLevel()` above INFO hides them at run time.

## Reading the lines with a tool

One regular expression per line, then one per entry:

```
RT_(TX|RX) n=(\d+) p=(\d+)/(\d+) nr=(\d+) (to|from)=([0-9A-F]{4}) nm=([0-9A-F]{4}) v=(\d+) ci=(\d+|-) caps=([0-9A-F]{2}) ds=(\d+)(?: rq=(\d+) res=(\w+))? e=(\S+)
([0-9A-F]{4}):(\d+):([0-9A-F]{4}):(\d+):(\d+):(\d+|-):([0-9A-F]{2})(?::([A-Z-]))?:(\d+)
~([0-9A-F]{4}):(\d+):(\d+)(?::([A-Z-]))?

RT_TABLE n=(\d+) p=(\d+)/(\d+) why=(change|timer) e=(\S+)
([0-9A-F]{4}):(\d+):([0-9A-F]{4}):([AI]):(\d+):(\d+|-):([0-9A-F]{2}):(\d+)

NM_COUNTS slots=(\d+|-)>(\d+) ctrl=(\d+|-)>(\d+) depth=(\d+|-)>(\d+) slot_ms=(\d+|-)>(\d+) why=(\S+)
```

The node that wrote a line is the `[0x....]` tag in front of it, as for every
other line. Lines of one frame or one table with `p=1/k` to `p=k/k` follow
each other and are joined by appending their `e=` lists.

`log_analyzer.html` already takes the time and the node of each line. To use
these lines it needs three additions to its line parser:

- `RT_TABLE`: replace the routes of that node at that time with the rows.
  This gives the Network and Topology views at INFO level, where today they
  need the DEBUG line `RTENTRY`.
- `RT_TX` and `RT_RX`: the `nr=` field follows `p=`, a full entry has the
  sequence as its last item (after the verdict in `RT_RX`), and an item that
  starts with `~` is a refresh entry (`~dest:hops:sq`, with `:V` in `RT_RX`).
  A parser that splits an entry at `:` and reads the items it knows keeps
  working for full entries and must skip or handle the `~` items.
- `RT_TX` and `RT_RX`: attach the entries to the routing frame of the same
  node and time that `PKT_TX` or `PKT_RX` already shows, so the tooltip of a
  routing frame lists its entries and verdicts.
- `NM_COUNTS`: a marker on the manager's timeline row.

With `grep`: `grep ' RT_RX ' capture.log | grep -v ' e=-'` lists the frames
that changed a table or had an entry refused, and
`grep '\[0x1002\] RT_TABLE' capture.log` is the history of one node's table.

## Cost

At the default log level the lines are not compiled in. What stays is the
bookkeeping around them (the verdict of each entry, the counts the manager
announced last, the two settings): 1.3 kB of flash on an ESP32 and about
300 bytes of RAM per node for the copy of the routing frame sent last.

At INFO the lines add 5.0 kB of flash on an ESP32 (570883 to 575887 bytes
for `examples/simple_example`).

With the lines compiled in and switched off at run time, each place costs one
test of the switch.

With the lines on:

- No heap allocation. The lines are built in a 720 byte buffer on the stack
  of the protocol task with integer formatting only. On an ESP32 the
  deepest path, a table dump after a transmission, uses 1.3 kB of that
  stack, and a received frame uses 0.8 kB. The level does not change this:
  the buffer is the same whether `RT_RX` lists every entry or a few. On the
  host build the protocol task is 0.6 kB deeper when it writes a routing
  line than when it writes a packet line, and 0.3 kB less deep than at the
  deepest other line it writes.
- The entries of a routing frame are copied (11 bytes each, 4 for a refresh entry) when the frame is
  built. `RT_TX`, `RT_TABLE` and `NM_COUNTS` are written after the radio call
  returned, so they do not delay the start of a transmission. `RT_RX` is
  written after the frame was processed. The line
  `Received routing table update from 0x....` is a DEBUG line, since `RT_RX`
  carries what it said.
- Writing to a serial port is what takes time: a line of 450 characters takes
  39 ms at 115200 baud and 5 ms at 921600 baud.
- Size of the lines, with the `[INFO] [0x....] ` prefix and the line end:
  about 77 characters plus 25 per entry for `RT_TX`, 92 plus 27 per entry for
  `RT_RX`, 51 plus 27 per row for `RT_TABLE`.
- Example: 16 nodes that all hear each other, every routing frame with all 15
  entries, a superframe of 38.7 s (93 per hour), a settled network. At INFO
  a node writes one `RT_TX` (452 bytes) and 15 `RT_RX` with `e=-` (95 bytes
  each) per superframe, 1.9 kB, which is about 175 kB per hour and 0.16 s of
  serial time per superframe at 115200 baud. A node that hears 4 neighbours
  writes about 77 kB per hour. The periodic `RT_TABLE` adds 5.5 kB per hour.
- The same node at DEBUG lists every entry: 15 `RT_RX` of 497 bytes each,
  7.9 kB per superframe, about 735 kB per hour and 0.7 s of serial time per
  superframe.
