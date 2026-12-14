# lmsim: protocol scenarios in virtual time

`lmsim` runs one mesh scenario with the real LoRaMesher protocol on the deterministic fiber
RTOS of the simulation profile (`LORAMESHER_RTOS_SIM`, `src/os/rtos_sim.hpp`) and prints one
JSON result line. It is meant for comparing protocol configurations against measurable
requirements: delivery and latency per traffic class, airtime per node, recovery after a
reset, amplification, airtime per message and control traffic. `optimize.py` searches
configurations with Optuna on top of it.

Linux or WSL only, like `scripts/sim.sh`.

## Build and run

```bash
bash scripts/sim.sh build lmsim                              # or: sim.sh build (all suites + lmsim)
bash scripts/sim.sh run tools/lmsim/scenarios/line10.json    # builds if needed, then runs
bash scripts/sim.sh run tools/lmsim/scenarios/grid25.json --seed 7 --csv /tmp/grid25.csv
bash tools/lmsim/check_determinism.sh tools/lmsim/scenarios/*.json
```

Options:

| Option | Effect |
|---|---|
| `--seed N` | Replace the scenario seed |
| `--set path=value` | Replace any scenario value; the value is JSON, otherwise a string. Repeatable. Example: `--set protocol.default_data_slots=3 --set traffic.telemetry.period_s=300` |
| `--csv FILE` | Per-node table |
| `--out FILE` | Also write the result line to a file |
| `--print-scenario` | Print the scenario after the `--set` overrides and exit |

Exit status: 0 finished, 1 the simulation failed (details on stderr), 2 invalid arguments or
scenario. The protocol log is discarded unless `LORAMESHER_LOG_FILE` is set
(`LORAMESHER_LOG` sets the level, as for the tests). The wall time goes to stderr, never into
the result line, so that equal runs give byte-identical lines.

`lmsim` is a GoogleTest program with a single test: it reuses the multi-node fixture
(`test/protocols/lora_mesh/services/test_routing/routing_test_fixture.hpp`, which builds on
`test/utils/network_testing_impl.hpp`) for node creation, the virtual network, virtual time and
node power cycling, and `Percentile()`/`Ratio()` from the stress suite's `stress_metrics.hpp`.
The test-only code is included, not copied. The application payload header (14 bytes: class,
sender, destination, sequence, send time) mirrors `StressPayload` but carries the lmsim
traffic classes.

## Run phases

1. **Formation.** All nodes boot at t = 0 (or spread over `boot_spread_s`). Every `poll_ms`
   lmsim checks the network: `formation_ms` is the first instant with one network manager and
   every other node in normal operation; `convergence_ms` is the first instant where, in
   addition, the sink has an active route to every node and every node to the sink.
2. **Measured window** of `duration_s`, starting at convergence (or at `converge_timeout_s`
   if the network never converges, then `converged` is false, or at the fixed
   `measure_start_s`). Traffic is generated and events are applied only in this window.
   Event times are relative to its start.
3. **Drain** of `drain_s`: no new messages; deliveries still count. Link counters, airtime
   and duty cycles cover the window plus the drain (`measured_s`).

Everything sent before the window is reported only as `tx.formation_frames` and
`tx.formation_airtime_ms`.

## Scenario file

```json
{
  "name": "grid25",
  "seed": 1,
  "nodes": 25,
  "topology": {"type": "grid", "cols": 5},
  "sink": 12,
  "manager": 12,
  "protocol": {"max_hops": 8, "default_data_slots": 2},
  "radio": {"sf": 7, "bw_khz": 125, "cr": 5},
  "traffic": {
    "telemetry": {"period_s": 900, "jitter_s": 90, "size": 20},
    "alarm": {"period_s": 3600, "jitter_s": 300, "size": 16, "reliable": true, "retries": 3},
    "downlink": {"period_s": 3600, "jitter_s": 300, "size": 16}
  },
  "events": [
    {"type": "reset", "node": 6, "at_s": 1800, "down_s": 10},
    {"type": "link_down", "a": 11, "b": 12, "at_s": 2400, "until_s": 3000}
  ],
  "duration_s": 3600,
  "drain_s": 600
}
```

Unknown keys are errors, so a misspelt parameter never runs silently with its default.

| Key | Default | Meaning |
|---|---|---|
| `name` | `"scenario"` | Copied into the result |
| `seed` | 1 | Seeds the protocol's per-node random streams, the network's loss decisions, the random topology, the boot spread and the traffic phases |
| `nodes` | required | Node count, 1 to 200. Node *i* has address `base_address + i` |
| `topology.type` | `line` | `line`, `grid`, `random` or `links` |
| `topology.cols` | square | `grid`: columns; nodes fill rows of this width |
| `topology.diagonal` | false | `grid`: also link diagonal neighbours |
| `topology.radius`, `topology.area` | -, 1.0 | `random`: nodes uniform in an `area` x `area` square, linked within `radius`. The placement is redrawn (up to 200 times) until the graph is connected; `graph_connected` reports the outcome |
| `topology.links` | - | `links`: list of `[a, b]` or `[a, b, loss]` |
| `topology.loss` | 0 | Loss probability on every generated link, each direction |
| `sink` | 0 | Destination of uplink traffic, source of downlink traffic |
| `manager` | `sink` | Node with role `NETWORK_MANAGER`, all others `NODE_ONLY`; -1 gives every node role `AUTO` |
| `base_address` | 4096 (0x1000) | Address of node 0 |
| `protocol.*` | library defaults | `LoRaMeshProtocolConfig` settings, see below |
| `radio.*` | library defaults | `sf` (6-12), `bw_khz`, `cr` (5-8 for 4/5-4/8), `preamble` |
| `traffic.<class>` | absent = off | `period_s` (per source, or per destination for downlink), `jitter_s` (uniform +/- on every interval, below `period_s`), `size` (payload bytes, at least the 14-byte header), `reliable` (default false, true for `alarm`), `retries` (3), `nodes` (sources or destinations, default all but the sink), `enabled` (true) |
| `events[]` | none | `{"type": "reset", "node", "at_s", "down_s"}` powers a node off (protocol destroyed, radio detached) and rebuilds and starts it `down_s` later with no saved state. `{"type": "link_down" \| "link_up", "a", "b", "at_s", "until_s"}` changes a link, reverting at `until_s` when given |
| `duration_s` | 600 | Measured window |
| `drain_s` | 60 | Collection time after the window |
| `converge_timeout_s` | 1800 | Start the window anyway after this time |
| `measure_start_s` | convergence | Fixed start of the window |
| `poll_ms` | 100 | Resolution of formation, convergence and recovery times |
| `sample_s` | 10 | Queue sampling and airtime bucket period |
| `boot_spread_s` | 0 | Nodes boot at uniform random times in [0, x] |

Traffic classes: `telemetry` (uplink, periodic), `alarm` (uplink, reliable by default) and
`downlink` (sink to nodes). Each source starts at a random phase within its period.

`protocol` keys (the same ranges as the library's setters; the whole configuration must pass
`LoRaMeshProtocolConfig::Validate()`): `max_hops`, `default_data_slots`, `max_data_slots`,
`guard_time_ms`, `wake_up_guard_ms`, `target_duty_cycle`, `min_sleep_fraction`,
`churn_margin_slots`, `link_quality_ewma_alpha`, `consecutive_missed_for_inactivation`,
`min_consecutive_for_reactivation`, `max_packet_size`, `max_network_nodes`,
`sync_beacon_subslots` and `discovery_subslots` (`{"num_subslots", "guard_time_ms"}`), and
`hello_interval_ms`, `route_timeout_ms`, `joining_timeout_ms` (accepted and validated, but the
protocol does not read them today). The test fixture sets `target_duty_cycle` to 1.0 before
the overrides, so slot inflation for a duty-cycle target only happens when a scenario asks
for it.

## Result line

One JSON object; key order is fixed and numbers are integers or 6 significant digits, null
when undefined (for example a percentile without samples).

| Field | Requirement | Meaning |
|---|---|---|
| `converged`, `formation_ms`, `convergence_ms` | | See run phases (ms since boot) |
| `superframe_ms`, `slot_ms` | | Read from the sink when the window starts |
| `classes.<class>.generated / delivered / pdr` | U2 | Messages generated while the source was up; distinct deliveries at the destination; ratio |
| `classes.<class>.latency_ms.{p50,p95,p99,max,mean}` | U2 | One-way latency of first deliveries |
| `classes.<class>.rtt_ms`, `acked`, `failed` | U2 | Reliable classes: outcome at the sender |
| `classes.<class>.rejected`, `source_down`, `duplicates` | | Refused by the sender's stack (counted as generated); skipped because the source was off; repeated deliveries |
| `recovery[]` | U5 | Per reset: `reset_at_ms` (window time), `rejoin_ms` (boot to normal operation or manager), `route_ms` (boot to routes node to sink and back, judged after rejoining), `first_delivery_ms` (boot to the first delivery of a message sent after the boot from or to the node; any message when the sink was reset) |
| `tx.frames_by_category`, `tx.airtime_ms_by_category`, `tx.frames_by_type` | | Frames handed to the radio, by the type byte: `data` (0x1x), `ack` (0x2x: ACK, PING, PONG), `routing` (0x3x), `system` (0x4x: sync beacon, join, slots, election) |
| `tx.airtime_ms_node_max`, `tx.duty_cycle_node_max`, `tx.duty_cycle_1h_node_max` | U1 | Busiest node's airtime, as a share of `measured_s`, and its highest share in any window of up to one hour (resolution `sample_s`) |
| `tx.data_frames_per_message` | U6 | Data frames (first transmissions, forwards, retransmissions) per generated message |
| `tx.airtime_ms_per_delivered`, `tx.frames_per_delivered` | E2 | All airtime (data, acks and upkeep) per delivered message |
| `tx.control_frames`, `tx.control_airtime_ms`, `tx.control_*_per_node_hour` | E4 | Routing and system frames (not data, not acks). Run with no traffic and no events for the stable-network figure |
| `link.received / dropped / collisions / collision_rate` | | Virtual network counters, summed over receivers |
| `queue.node_max`, `queue.network_mean`, `queue.network_final_quarter_mean` | | TX queue depth sampled every `sample_s`; the last is the mean of the network total over the last quarter of samples (a high value means queues never drain) |
| `per_node.*` | U1 | Arrays indexed by node: frames, data and control frames, airtime, duty cycles, queue maximum |
| `channel`, `energy` | U4 | `null` today, see below |
| `reliable_pending_at_end` | | Reliable messages still unresolved at the end |

`tx.airtime_source` is `frame_length_estimate`: airtime is computed per frame from its length
and the node's radio settings with the same time-on-air formula the virtual network uses. The
CSV (`--csv`) has one row per node with the frame categories, airtime, duty cycles, queue
statistics, generated and delivered messages per class, link counters and formation cost.

## Determinism and cost

Two runs of the same scenario, seed and binary print the same line;
`check_determinism.sh` runs each scenario twice in parallel and compares the lines. Example
runtimes (one core each, WSL on the development machine): `line10` about 3 to 5 s, `grid25`
about 7 to 12 s, each for roughly 80 minutes of virtual time.

## Optimisation: `optimize.py`

```bash
python3 -m venv ~/.venvs/lmsim && ~/.venvs/lmsim/bin/pip install -r tools/lmsim/requirements.txt
~/.venvs/lmsim/bin/python tools/lmsim/optimize.py tools/lmsim/scenarios/line10.json \
    --space tools/lmsim/spaces/loramesh_basic.json --seeds 1 2 3 --trials 40 --jobs 12 \
    --out /tmp/line10_trials.jsonl
```

- **Search space** (`--space`): a JSON object whose keys are `--set` paths, so any scenario
  value can be searched (protocol, radio, even traffic):
  `{"protocol.guard_time_ms": {"type": "int", "low": 20, "high": 100, "step": 10},
  "protocol.target_duty_cycle": {"type": "categorical", "choices": [0.1, 1.0]},
  "radio.sf": {"type": "int", "low": 7, "high": 9}}`. Types: `int`, `float` (`low`, `high`,
  optional `step`, `log`) and `categorical` (`choices`).
- **Objectives** (`--objective PATH:min|max`, repeatable): default
  `tx.airtime_ms_node_max:min` (energy proxy until energy is reported) and
  `tx.control_airtime_ms_per_node_hour:min` (E4). Values are averaged over scenarios and seeds
  (`--objective-reduce mean|max|min`).
- **Hard constraints** (`--constraint 'PATH>=X'` or `'PATH<=X'`, repeatable): default
  `classes.alarm.pdr>=0.99`, `classes.telemetry.pdr>=0.95`, `tx.duty_cycle_1h_node_max<=0.01`.
  A constraint holds only if it holds for every scenario and seed (worst case). A failed run
  violates every constraint; a metric that is null in every run (a class without traffic) is
  ignored.
- PATH is a dotted path into the result line. A list on the path is reduced to its largest
  value, so `recovery.first_delivery_ms<=300000` bounds the slowest recovery.
- Every trial runs all scenarios and seeds in parallel; `--jobs` caps the number of lmsim
  processes. Samplers: `nsga2` (default) or `tpe`, seeded with `--sampler-seed`.
  `--storage sqlite:///file.db` keeps the study for later runs; `--out` writes every trial
  with its parameters, objectives, violations and full results as JSON lines.
- At the end it prints the Pareto front of feasible trials.

`LMSIM=/path/to/lmsim` skips the build and uses that binary; `--no-build` skips the build
but still asks `sim.sh` for the path.

## When the physical channel model lands

The channel and energy fields are placeholders. To connect them:

1. **Airtime (U1, E2).** Replace the frame-length estimate in `ScenarioRunner::HarvestFrames()`
   (`runner.cpp`) with the network's per-node transmitted airtime, set `tx.airtime_source`
   accordingly, and keep the per-sample buckets so the one-hour duty cycle stays available.
2. **Energy (U4).** Fill `energy` with per-node energy (TX, RX, idle, sleep) from the radio
   state accounting, and add it to `per_node` and the CSV; then make the default energy
   objective in `optimize.py` point at it instead of `tx.airtime_ms_node_max`.
3. **Channel (`channel`).** Report capture events, inter-SF interference losses and
   collisions by cause next to the existing `link` counters, which then cover only what they
   do today.
4. **Control overhead (E4).** If the network model classifies frames itself, use its
   classification instead of the type byte in `CategoryOf()`.
5. **Scenario.** Geometry is already kept for `grid` and `random` (`Scenario::positions`);
   pass positions, transmit power and spreading factor per node to the channel model and add
   the corresponding `radio`/`topology` keys.
