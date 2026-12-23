# Formal model of LoRaMesher (Lean 4)

A model of the LoRaMesher firmware written in [Lean 4](https://lean-lang.org), one folder per
component. Each definition mirrors a C++ function and names it (file and lines at the audited
commit, `6f8ef0a`). Integer widths, wraparound, casts and comparisons are kept exactly as in
the C++, because that is where most defects hide. Each property of a component is a theorem
checked by the Lean kernel.

| Folder | Component | C++ mirrored |
|---|---|---|
| `LoRaMesher/Routing` | distance-vector routing, link quality, table slicing | `distance_vector_routing_table.cpp`, `network_node_route.cpp` |
| `LoRaMesher/Slots` | slot table, join admission, subslots | `slot_scheduler.cpp`, `subslot_scheduler.cpp`, parts of `network_service.cpp` |
| `LoRaMesher/Timing` | superframe clock, synchronisation, guard time, time on air | `superframe_service.cpp`, `superframe.cpp`, `lora_airtime.hpp` |
| `LoRaMesher/Reliab` | reliable delivery, duplicate cache, queues, forwarding | `reliable_messaging.cpp`, `delivery_windows.cpp`, `message_cache.hpp` |
| `LoRaMesher/Codec` | wire formats and parsers | `types/messages/**`, `byte_operations.h` |
| `LoRaMesher/Fsm` | state machine, join, network manager election | `lora_mesh_protocol.cpp`, parts of `network_service.cpp` |
| `LoRaMesher/Persist` | snapshots, warm restart, deep sleep resume, addresses, configuration | `types/storage/**`, `address_generator.cpp` |

`LoRaSpec/Airtime.lean` is the exact Semtech time on air formula that the timing model
compares the firmware against.

## Reading a result

- `defect_<name>`: a theorem that shows, on a concrete input, that the modelled firmware
  breaks a property. It is the formal statement of a bug report.
- `fixed_<name>`: the property that must hold once the firmware is fixed, proven for a
  corrected variant of the same function. It is the test the fix has to pass.
- `fragile_<name>`: an input that breaks a property but that no caller produces today.
- `gain_<name>`: a proven gain of a proposed improvement.
- every other theorem is a property proven for the firmware as it is.

The reports in `reports/` list, per component, what was modelled, what is proven, the
defects with their call paths, the candidates that were refuted, and the limits.

## Build

Lean 4.36 (installed by [elan](https://github.com/leanprover/elan) from `lean-toolchain`),
core library only.

```
cd formal
lake build
```

The build prints no warning. No `sorry`, no `native_decide`, no added axiom: each component
has an `Audit.lean` that fails the build when a declaration depends on anything other than
`propext`, `Classical.choice` and `Quot.sound`. `LoRaMesher/Timing/Airtime.lean` takes a few
minutes (the kernel checks 18,432 radio settings).

## Limits

A proof here is a statement about the model. The model was written by reading the C++, so a
property of the firmware follows only as far as the model is faithful. A defect from this
model is filed as an issue only after a GoogleTest reproduces it on the real code. The reports
also list candidates that were not checked that way, and they say so. The model
has no concurrency (tasks, mutexes), no radio physics beyond time on air, and floats only in
the time on air check. Network-level theorems cover small networks. The reports say, for
each component, what was left out.
