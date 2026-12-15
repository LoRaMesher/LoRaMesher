# Protocols compiled from Lean

This directory runs protocol step functions that are written and proved in Lean
(project `mesh-conditions-lean`) on the simulation harness: the fiber RTOS,
`VirtualNetwork` and the physical channel. Two protocols are linked:

- **C1** (`MeshProto.Export.*`), flooding with a priori isolation. Each node transmits only
  in the slots of its polynomial permission pattern. Duplicates are suppressed by
  `(source, seq)`, each frame carries its exact age, and each node forwards a message once
  within the deadline. A node listens in every slot it does not transmit in.
- **C2** (`MeshProto.C2.*`), C1's data plane with a control plane. Frames carry the sender's
  ID and its block index, so a receiver learns a neighbour's phase from any frame it
  decodes. A node sends beacons, listens only in discovery windows and in the permission
  slots of the neighbours it knows, sleeps otherwise, and holds its own messages for the
  discovery time `T_disc = Td + Tb + L` before flooding them.

It is opt-in and is not part of `scripts/sim.sh all` or the PlatformIO tests:

```bash
# in the Lean project (any platform): emits the C to .lake/build/ir
lake build MeshProto.Export MeshProto.C2.Abi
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
| `slot_node.hpp` | `SlotNode<Protocol>`, a fiber-RTOS task per node. At each slot start it runs `recv` for the previous slot, delivers the returned handle and runs `act`. It puts the radio in RX or to sleep, or transmits `guard_ms` into the slot (idle before and after the frame). It records the action of every slot and, for C2, every neighbour it learns |
| `c1_node.hpp/.cpp` | `C1Node`. Frame: `dst(2) src(2) type 0x1C seq(2) age(3) payload` |
| `c2_node.hpp/.cpp` | `C2Node`. Data frame: `dst(2) src(2) type 0x1D seq(2) age(3) sender(2) phase(1) payload`; beacon: `0xFFFF sender(2) type 0x2B phase(1)` |
| `c1_scenario.hpp/.cpp` | C1 line networks and their report (the C1 tests) |
| `network_scenario.hpp/.cpp` | `RunNetwork<Protocol>`: lines and grids on the physical channel; per node the RX/TX/sleep slots, the most RX and TX slots in any window, the channel accounting (state times, energy, airtime, duty cycle) and the neighbours learned; per message the hops and the delivery |
| `sim_designs.hpp/.cpp` | the measured scenarios `line10` and `grid25` (constants mirror `MeshProto/C2/SimBounds.lean`) |
| `sim_scenarios_main.cpp` | `lean_proto_scenarios <scenario> <c1/c2> <seed> <out.json>`: runs a scenario twice, checks that both runs are identical and writes JSON |
| `compare_bounds.py` | sets the runs next to the Lean bounds and writes `{rows, meta}` JSON files |
| `c1_test.cpp` | C1: conformance to the Lean vectors, a replay of the Lean reference run, a 10-node line with random boots, and determinism |
| `c2_test.cpp` | C2: conformance to the Lean vectors, the state wrapper, the frame codec, a replay of the Lean reference run (transmissions, learned neighbours, deliveries, listening slots), determinism; the generic runner on the C1 reference run; the scenario designs |
| `c1_vectors.txt`, `c2_vectors.txt` | written by `lake env lean --run MeshProto/Export/VecMain.lean` and `MeshProto/C2/VecMain.lean` |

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

Linking: `CMakeLists.txt` compiles the generated C of `MeshProto.Patterns.{Prime,
PolyRoots, PolyOps, Generic, Poly}`, `MeshProto.Export.{C1, Abi}` and
`MeshProto.C2.{Algo, Abi}`, and links `libleanshared.so` of the toolchain, with an rpath.
That library hides its own libc++, so it coexists with libstdc++. The module initialisers
`initialize_MeshSpec_MeshProto_Export_Abi` and `initialize_MeshSpec_MeshProto_C2_Abi` are set
by `LORAMESHER_LEAN_C1_MODULE_INIT` and `LORAMESHER_LEAN_C2_MODULE_INIT`.
