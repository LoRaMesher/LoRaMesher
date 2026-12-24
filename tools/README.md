# Tools

## lm_trace.py

Per-packet timeline from the log captures of one or several nodes. It reads
the `PKT_TX` and `PKT_RX` lines (see [docs/LOG_FORMAT.md](../docs/LOG_FORMAT.md)),
so the firmware needs `-DLORAMESHER_LOG_LEVEL=1` or `0`. Python 3.8 or later,
standard library only.

```
python tools/lm_trace.py node-1000.log node-1001.log node-1002.log
```

It prints three blocks:

- **Timeline**: one row per transmission: time, slot, sender, frame type,
  source, destination, next hop, sequence, size, and the nodes that logged
  its reception with their RSSI. A frame whose next hop did not log it is
  marked `LOST`.
- **Data flows**: each data frame followed by (source, destination,
  sequence) from hop to hop, with `DELIVERED`, `LOST 0xA -> 0xB` or
  `STOPPED at 0xB`, the latency and the retransmissions.
- **Links**: frames sent and heard per pair of nodes, with the mean RSSI.

Options:

| Option | Use |
|---|---|
| `--flows-only` | Leave the timeline out |
| `--clock host` | Time axis from the timestamps the capture put on the lines. Default when every line has one |
| `--clock node` | Time axis from the `t=` field. The clocks of the nodes are aligned through the frames they share, so captures without timestamps, or taken on several computers, still line up |
| `--window MS` | How long after a `PKT_TX` a `PKT_RX` of the same frame counts as its reception (default 3000) |
| `--jsonl FILE` | Write one JSON object per transmission, for a notebook or another script |

One file with all nodes (native tests) and one file per node (serial
captures) both work. The node of a line is its `[0x....]` tag. A capture
without tags takes it from a file name that ends in `-ADDR.log`.

Captures made before the lines carried `via=`, `seq=` and `t=` give the
timeline and the link table. Data flows need the sequence number.

Test: `python -m unittest discover -s tools -p "test_*.py"`
