# Ways to analyse logs from several devices

Short design note. Ranked by effort, cheapest first. Item 1 exists as a
prototype, the others are proposals.

## What makes it hard today

- A device prints text with no time of its own. The time axis is whatever
  the capture adds, so captures from two computers do not line up.
- Before `via=`, `seq=`, `slot=` and `t=` were on the packet lines, a
  reception could only be paired with a transmission by type, size and
  nearness in time.
- The route and link lines are DEBUG. At INFO the topology views are empty.
- `log_analyzer.html` answers "what did each node do over time". It does not
  answer "what happened to this packet".

## 1. Per-packet timeline script (done: `tools/lm_trace.py`)

Effort: built, one Python file, no dependency.

Gives: who sent each frame, who heard it, with which RSSI, in which slot.
Each data frame followed hop by hop with the place where it was lost. A link
table. It aligns node clocks by itself from the `t=` field, so it works on
captures without timestamps.

Limits: text output. A node that was not captured shows as receptions without
a transmission.

Next small steps: read `Slot N transition` lines to flag a frame sent outside
its slot, read `RTENTRY` to say which route was in force when a frame was
lost, and an HTML output of the same tables.

## 2. Capture helper for several serial ports

Effort: half a day. A Python script with `pyserial`.

```
python tools/lm_capture.py COM5 COM7 COM9 --out captures/2027-01-10
```

Opens every port, puts one host timestamp on each line, writes one file per
port named after the node address it sees in the first tagged line
(`node-1001.log`), and one merged file. Stops on Ctrl+C and prints the
command line for `lm_trace.py`.

Gives: one command in place of several monitor windows, file names the tools
understand, one clock for all nodes when they hang on the same computer.

Needs a decision: `pyserial` is the first Python dependency in the
repository.

## 3. Slot waterfall per node

Effort: one day, in `lm_trace.py` (text) or as a tab in `log_analyzer.html`.

One row per node, one column per slot of a superframe, taken from
`Slot N transition`, `SlotTable` and the packet lines:

```
sf 17    0    1    2    3    4   ...   14   15
0x1000  ST   CT   TX*  TX    .          DR   DR
0x1001  SR   CR   RX*  RX    .          DR   DR
0x1002  SR   CR   RX   RX    .          DR   DR
```

`*` marks a slot in which the node really sent or received a frame.

Gives: at a glance whether two nodes hold the same slot for sending, whether
a node listens when its neighbour sends, and how much of the schedule
carries traffic. The timeline of `log_analyzer.html` shows this over time,
the waterfall shows it per superframe and lines the nodes up by slot number
in place of by clock.

## 4. Event stream in JSON lines behind a build flag

Effort: two to three days. Touches the library.

`-DLORAMESHER_LOG_EVENTS=1` makes the library write one JSON object per
event on the same serial port, in place of the text line:

```
{"e":"tx","n":"1000","t":1033050,"ty":17,"s":"1000","d":"1002","v":"1001","q":229,"b":13,"sl":2,"sf":18,"r":0}
```

Gives: no patterns to maintain, every tool reads the same stream, new fields
do not break readers.

Cost: a line as long as the text form (about 105 characters for a packet),
so the same time on the serial port. A person reading the monitor sees JSON.
The text lines already carry the same fields in a fixed order, so the gain
over item 1 is small until there are more event kinds than packets.

## 5. Binary event stream

Effort: one to two weeks. Touches the library and needs a decoder.

Fixed 16 to 24 byte records with a sync byte and a checksum, written to a
second UART or to flash, decoded on the host into the JSON lines of item 4.

Gives: a packet event costs about 0.2 ms of UART time at 921600 baud where a
text line costs about 1 ms at the same speed and about 10 ms at 115200. That
makes it possible to log every slot transition and every packet in a
WARNING build without moving the protocol timing. Events can be kept in RAM
and read after an experiment.

Cost: nothing is readable without the decoder, the record layout becomes a
second contract next to docs/LOG_FORMAT.md, and a second UART is not free on
every board.

## Recommendation

Use item 1 now. Build item 2 next, since the capture step is where the time
goes with more than three devices. Add item 3 when a slot conflict has to be
found. Leave items 4 and 5 until text logging is shown to disturb timing in
a measurement.
