# Protocols compiled from Lean

This directory runs protocol step functions that are written and proved in Lean
(project `mesh-conditions-lean`) on the simulation harness: the fiber RTOS,
`VirtualNetwork` and the physical channel. Four protocols are linked:

- **C1** (`MeshProto.Export.*`), flooding with a priori isolation. Each node transmits only
  in the slots of its polynomial permission pattern. Duplicates are suppressed by
  `(source, seq)`, each frame carries its exact age, and each node forwards a message once
  within the deadline. A node listens in every slot it does not transmit in.
- **C2** (`MeshProto.C2.*`), C1's data plane with a control plane. Frames carry the sender's
  ID and its block index, so a receiver learns a neighbour's phase from any frame it
  decodes. A node sends beacons, listens only in discovery windows and in the permission
  slots of the neighbours it knows, sleeps otherwise, and holds its own messages for the
  discovery time `T_disc = Td + Tb + L` before flooding them.
- **LSP** (`MeshProto.LSP.*`), learned short schedules with alarm priority. In learn mode a
  node beacons in the slots of a long CRT pattern and learns its neighbours and the nodes two
  hops away; it freezes the first residue modulo `S` not used by a known node of smaller ID
  and, from local slot `Tsw` on, transmits only in that residue: the first live alarm before
  any telemetry message, each message once. The class is LSP's convention: a message handed
  to `act` at an even local slot is an alarm, at an odd one telemetry, and the class travels
  in the parity of the sequence number (`LspHandOverSlot` gives the hand-over slot).
- **LSC** (`MeshProto.LSC.*`), LSP whose nodes learn three decode hops instead of two and
  colour at distance three, so that a hidden interferer within two decode hops of a receiver
  gets a slot class different from every sender to that receiver. A frame lists up to `c1`
  neighbour entries and, for each, up to `c1` of its two-hop entries marked with `S + residue`.
  The data plane and the class convention are LSP's.

It is opt-in and is not part of `scripts/sim.sh all` or the PlatformIO tests:

```bash
# in the Lean project (any platform): emits the C to .lake/build/ir
lake build MeshProto.Export MeshProto.C2.Abi MeshProto.LSP.Abi MeshProto.LSC.Abi
# here, in Linux/WSL, with a Linux toolchain of the same Lean version on PATH
LORAMESHER_LEAN_PROJECT_DIR=/path/to/lean/project bash scripts/lean_proto.sh
```

`scripts/lean_proto.sh` configures a separate build directory. It runs `sim.sh configure`
with `-DLORAMESHER_LEAN_PROTOCOLS=ON -DLORAMESHER_LEAN_PROJECT_DIR=...`, and adds
`-DLORAMESHER_LEAN_PREFIX=...` when `LORAMESHER_LEAN_PREFIX` is set; otherwise the prefix
comes from `lean --print-prefix`. It then builds `lean_proto_tests` and runs it, passing
GoogleTest arguments through.

| File | Content |
|---|---|
| `lean_runtime.hpp/.cpp`, `lean_bytes.hpp` | Lean runtime initialisation (both modules) and the word format. Values cross as `ByteArray`s of little-endian u64 words |
| `lean_c1.hpp/.cpp` | the calls `lean_c1_init/act/recv`; `C1State` keeps the serialised state of one node |
| `lean_c2.hpp/.cpp` | the calls `lean_c2_init/act/recv`; `C2State` keeps the serialised state of one node and reads its neighbour table |
| `lean_lsp.hpp/.cpp` | the calls `lean_lsp_init/act/recv`; `LspState` keeps the serialised state of one node and reads its tables and frozen residue; the class convention (`LspHandOverSlot`) and the frame-field check of the proved instance (`LspHeaderConforms`) |
| `lean_lsc.hpp/.cpp` | the calls `lean_lsc_init/act/recv`; `LscState` keeps the serialised state of one node (LSP's word layout, read with LSP's readers) and reads its neighbour, two-hop and three-hop entries and its frozen residue; `LscHeaderConforms` |
| `slot_node.hpp` | `SlotNode<Protocol>`, a fiber-RTOS task per node. At each slot start it runs `recv` for the previous slot, delivers the returned handle and runs `act`. It puts the radio in RX or to sleep, or transmits `guard_ms` into the slot (idle before and after the frame). It records the action of every slot and, for C2, every neighbour it learns |
| `c1_node.hpp/.cpp` | `C1Node`. Frame: `dst(2) src(2) type 0x1C seq(2) age(3) payload` |
| `c2_node.hpp/.cpp` | `C2Node`. Data frame: `dst(2) src(2) type 0x1D seq(2) age(3) sender(2) phase(1) payload`; beacon: `0xFFFF sender(2) type 0x2B phase(1)` |
| `lsp_node.hpp/.cpp` | `LspNode`. Data frame: `dst(2) src(2) type 0x1E seq(1) age(2) sender(2) phase(2) n (id res)*n payload`; beacon: `0xFFFF sender(2) type 0x2C phase(2) n (id res)*n` |
| `lsc_node.hpp` | `LscNode`. LSP's frame layout (`EncodeLsFrame`/`DecodeLsFrame` of `lsp_node.cpp`) with the type bytes `0x1F` (data) and `0x2D` (beacon); up to 20 entries, 61 bytes |
| `c1_scenario.hpp/.cpp` | C1 line networks and their report (the C1 tests) |
| `network_scenario.hpp/.cpp` | `RunNetwork<Protocol>`: lines and grids on the physical channel; per node the RX/TX/sleep slots, the most RX and TX slots in any window, the channel accounting (state times, energy, airtime, duty cycle) and the neighbours learned; per message the hops and the delivery |
| `sim_designs.hpp/.cpp` | the measured scenarios `line10` and `grid25` (constants mirror `MeshProto/C2/SimBounds.lean`) |
| `sim_scenarios_main.cpp` | `lean_proto_scenarios <scenario> <c1/c2> <seed> <out.json>`: runs a scenario twice, checks that both runs are identical and writes JSON |
| `compare_bounds.py` | sets the runs next to the Lean bounds and writes `{rows, meta}` JSON files |
| `lsp_designs.hpp/.cpp` | the LSP scenarios `line10`, `grid25` (inside LSP's hypotheses) and `grid25h` (hidden terminals); constants mirror `MeshProto/LSP/SimBounds.lean` |
| `sim_lsp_main.cpp`, `compare_lsp.py` | `lean_proto_lsp <scenario> <seed> <out.json>` and its comparison with the Lean bounds: agreement, per-hop and end-to-end latency, delivery, airtime, energy; violations reported separately inside and outside the hypotheses |
| `lsc_designs.hpp/.cpp` | the LSC scenarios `line10`, `grid25`, `grid25h` (hidden terminals, inside LSC's class) and `grid25h_fast` (the same grid with a learn pattern for 4 interferers, outside it); constants mirror `MeshProto/LSC/SimBounds.lean` |
| `sim_lsc_main.cpp`, `compare_lsc.py` | `lean_proto_lsc <scenario> <seed> <out.json>` and its comparison with the Lean bounds and with the class `Class3` checked on the channel |
| `json_writer.hpp` | the JSON writer of both scenario programs |
| `c1_test.cpp` | C1: conformance to the Lean vectors, a replay of the Lean reference run, a 10-node line with random boots, and determinism |
| `lsp_test.cpp` | LSP: conformance to the Lean vectors, the class convention, the frame codec, a replay of the Lean reference run (transmissions with their entries, learned neighbours, freezes, deliveries, listening slots), determinism, the scenario designs and their loads |
| `lsc_test.cpp` | LSC: conformance to the Lean vectors, three-hop learning and the class convention of the state wrapper, the frame codec and the slot length, a replay of the Lean reference run on a line with hidden interferers (transmissions with their entries, learned neighbours, freezes, deliveries, listening slots), determinism, the scenario designs and their loads |
| `c2_test.cpp` | C2: conformance to the Lean vectors, the state wrapper, the frame codec, a replay of the Lean reference run (transmissions, learned neighbours, deliveries, listening slots), determinism; the generic runner on the C1 reference run; the scenario designs |
| `c1_vectors.txt`, `c2_vectors.txt`, `lsp_vectors.txt`, `lsc_vectors.txt` | written by `lake env lean --run MeshProto/Export/VecMain.lean`, `MeshProto/C2/VecMain.lean`, `MeshProto/LSP/VecMain.lean` and `MeshProto/LSC/VecMain.lean` |

## Measured scenarios and proven bounds

```bash
# in the Lean project: hypotheses and bounds of the scenarios
lake env lean --run MeshProto/C2/SimBounds.lean bounds.json
# here: 2 scenarios x 2 protocols x seeds, in parallel, then the comparison
LORAMESHER_LEAN_PROJECT_DIR=/path/to/lean/project \
    bash scripts/lean_sim_c1c2.sh bounds.json <out-dir> [seed ...]
```

Both scenarios use 80 ms slots, SF7, telemetry from every node to the sink (node 0) in two
rounds, and three alarms from the nodes farthest from the sink. Boots are uniform in
`[0, 2L)`. The Lean evaluator checks `polyOk`, `C1.okK`, `C2.okK`, `Tb > 0` and the deadline
conditions of `C1.universal` and `C2.universal`. The comparison flags every message whose
latency exceeds its proven bound, and every node whose listening, energy, airtime or
amplification exceeds its bound. Such a row in `violations.json` is a modelling mismatch
between Lean and the simulator.

LSP:

```bash
# in the Lean project: hypotheses and bounds of the LSP scenarios
lake env lean --run MeshProto/LSP/SimBounds.lean lsp_bounds.json
# here: 3 scenarios x seeds, in parallel, then the comparison
LORAMESHER_LEAN_PROJECT_DIR=/path/to/lean/project \
    bash scripts/lean_sim_lsp.sh lsp_bounds.json <out-dir> [seed ...]
```

The LSP scenarios use 80 ms slots, SF7, the 10 % band, alarms (60 s) and telemetry (10 min)
to a central sink, after the agreement slot `T1 + Tsw`. `compare_lsp.py` checks every
hypothesis of `LSP.universal` on each scenario (Lean's parameter checks, symmetric links,
no hidden interferer at the capture threshold of the channel, the network loads of the
traffic, the class convention) and reports violations of proven bounds separately for the
scenarios inside and outside the hypotheses.

LSC:

```bash
# in the Lean project: hypotheses and bounds of the LSC scenarios
lake env lean --run MeshProto/LSC/SimBounds.lean lsc_bounds.json
# here: 4 scenarios x seeds, in parallel, then the comparison (grid25h: about 5.6 h of
# simulated time per run, most of it learn mode)
LORAMESHER_LEAN_PROJECT_DIR=/path/to/lean/project \
    bash scripts/lean_sim_lsc.sh lsc_bounds.json <out-dir> [seed ...]
```

The LSC scenarios use 125 ms slots (LSC's frames list up to 20 entries: 61 bytes,
112.9 ms at SF7), `S = 21`, `c1 = 4`, SF7, the 10 % band, the alarm and telemetry traffic of
the LSP runs with the largest `Λa` the latency condition allows, and the bursts 5400 slots
apart. `compare_lsc.py` checks every hypothesis of `LSC.universal` on each scenario: Lean's
parameter checks and LSC's class `Class3` on the channel (symmetric links, at most `ΔI`
interferers per receiver with the hidden ones, every interferer within two decode hops of
its receiver, a pairwise interference model at the capture threshold, three-hop balls
smaller than `S`), the loads and the class convention. It reports violations of proven
bounds separately for the scenarios inside and outside the class. `grid25h` is inside
(`ΔI = 12`, learn period 1640); `grid25h_fast` is the same grid with the `ΔI = 4` pattern
(period 406), outside.

Linking: `CMakeLists.txt` compiles the generated C of `MeshProto.Export.Abi`,
`MeshProto.C2.Abi`, `MeshProto.LSP.Abi` and `MeshProto.LSC.Abi` and of every project module
they import (read
from the `import` lines; about 110 modules, most of them proofs with nearly empty C), and
links `libleanshared.so` of the toolchain, with an rpath.
That library hides its own libc++, so it coexists with libstdc++. The module initialisers
`initialize_MeshSpec_MeshProto_Export_Abi`, `initialize_MeshSpec_MeshProto_C2_Abi`,
`initialize_MeshSpec_MeshProto_LSP_Abi` and `initialize_MeshSpec_MeshProto_LSC_Abi` are set by
`LORAMESHER_LEAN_C1_MODULE_INIT`, `LORAMESHER_LEAN_C2_MODULE_INIT`,
`LORAMESHER_LEAN_LSP_MODULE_INIT` and `LORAMESHER_LEAN_LSC_MODULE_INIT`.
