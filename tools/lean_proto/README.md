# Protocols compiled from Lean

This directory runs protocol step functions that are written and proved in Lean
(project `mesh-conditions-lean`, modules `MeshProto.Export.*`) on the simulation
harness: the fiber RTOS, `VirtualNetwork` and the physical channel. The first protocol is
**C1**, flooding with a priori isolation. Each node transmits only in the slots of its
polynomial permission pattern. Duplicates are suppressed by `(source, seq)`, each frame
carries its exact age, and each node forwards a message once within the deadline.

It is opt-in and is not part of `scripts/sim.sh all` or the PlatformIO tests:

```bash
# in the Lean project (any platform): emits the C to .lake/build/ir
lake build MeshProto.Export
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
| `lean_c1.hpp/.cpp` | Lean runtime initialisation and the calls `lean_c1_init/act/recv`. Values cross as `ByteArray`s of little-endian u64 words; `C1State` keeps the serialised state of one node |
| `c1_node.hpp/.cpp` | `C1Node`, a fiber-RTOS task per node. At each slot start it runs `recv` for the previous slot, delivers the returned handle and runs `act`. It transmits `guard_ms` into the slot. Frame: `dst(2) src(2) type 0x1C seq(2) age(2) payload` |
| `c1_scenario.hpp/.cpp` | line networks on the physical channel, and a report: delivery, latency and per-node accounting |
| `c1_test.cpp` | conformance to the Lean vectors, a replay of the Lean reference run, a 10-node line with random boots, and determinism |
| `c1_vectors.txt` | written by `lake env lean --run MeshProto/Export/VecMain.lean` |

Linking: `CMakeLists.txt` compiles the generated C of `MeshProto.Patterns.{Prime,
PolyRoots, PolyOps, Generic, Poly}` and `MeshProto.Export.{C1, Abi}` and links
`libleanshared.so` of the toolchain, with an rpath. That library hides its own libc++, so
it coexists with libstdc++. The module initialiser `initialize_MeshSpec_MeshProto_Export_Abi`
is set by `LORAMESHER_LEAN_C1_MODULE_INIT`.
