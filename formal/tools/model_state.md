## Which firmware the model describes

Read this section before any number below.

- The mirrors (every definition with a `-- mirrors:` line) were written against the firmware
  of 22 December 2026, commit `6f8ef0a`. The firmware has moved since. The script checks that
  every tag still names a function that exists. It does not check that the function still
  does what the mirror says.
- The folder `LoRaMesher/Security` is a hand model of the design of the mode with a network
  key. It has no `-- mirrors:` line, so the component "Security" counts 0 mirrored functions.
  It was written against the wire version 1 beacon of 33 bytes.
- Every result is **proved on the model**. No theorem says that the firmware is verified,
  correct or secure. A result reaches the firmware only as far as the model matches the code,
  and nothing checks that match by machine.

### Per area: what the model has and what it does not

"Lines changed" counts the lines added and removed, between `6f8ef0a` and the 3.0.0 wire
format branch of 26 December 2026, in the C++ files that have at least one mirror.

| Area | Proved on the model | Not in the model | Lines changed in the mirrored files |
|---|---|---|---|
| Routing | Distance vector update, link quality, table slicing, route timeout of the earlier routing frame | Today's routing frame: the sequence of a destination, the refresh entries of 4 bytes, the feasibility rule that uses the sequence | +1201 -520 in 2 of 3 files |
| Wire formats | Round trips and parsers of the wire version 1 frames, sync beacon fields of 14 bytes | The wire version 2 beacon bytes (`superframe_counter`, `manager_priority`, `nm_term`), the routing entry of 11 bytes, the refusal of another wire version | +1092 -267 in 17 of 27 files |
| Slots and superframe | Slot table, one transmitter per slot, join admission, subslots, guard time, time on air | The position groups of the sync beacon, the open superframe of a manager without members, the listening of a member after missed sync beacons, the listen windows inside a slot | +563 -274 in 6 of 7 files |
| Protocol core (state machine, join, election) | Exits of the state machine, direct join, election timers of the earlier firmware, two networks that meet (study) | The partition heal order (two halves of one network fall back to one manager), the manager term in the beacon, the duty hold (a node that waits for duty cycle budget), the sponsored join under loss, the turns of the timing renewal requests | +3733 -505 in 2 of 2 files |
| Reliability and queues | Delivery windows, retry, duplicate cache, forwarding decision | The message pool, the transmit path driven by interrupts | +294 -95 in 5 of 6 files |
| Persistence, power, address | Snapshot codec, warm restart, deep sleep resume, address generator | The security record of a node with a key (boot number, term) | +115 -23 in 2 of 6 files |
| Configuration | Validation of slot settings, cost study of the settings | The network presets, the settings of the mode with a network key, the task watchdog settings, the listen window switch | +506 -218 in 2 of 2 files |
| Security (frames with a network key) | See the next table | AES and CMAC themselves, unforgeability, secrecy, every probability, the wire version 2 beacon of 36 bytes, two or more managers in one execution | new since `6f8ef0a`, no mirror |
| Tasks, radio driver, operating system layer | Nothing. Out of scope | All of it. The model has no tasks, no locks and no interrupts | not counted |

### Security: what each part of the model stands for

None of these is a mirror. "Hand model" means a person wrote the Lean definition from the
design text and the C++, with abstract functions in place of AES and CMAC.

| C++ | Lean | Kind | Proved on the model | Not covered |
|---|---|---|---|---|
| `security/frame_tag.cpp`: `FrameTagger::Seal`, `Crypt`, `Verify`, `KeystreamSeed`, `ClassifyFrame` | `Security/Seal.lean`, `Security/Keystream.lean` | Hand model | Seal then open gives the frame back. An accepted frame is the exact sealing of something. Keystreams of two frames differ under the named "no collision" hypotheses | Strength of the primitives. A frame with new tag bytes. No test vector was run against the model |
| `security/kdf.cpp`: `DeriveKey` | `Seal.labelTag`, `labelSeed`, `labelEnc` | Constants | The three labels differ | Independence or secrecy of the keys |
| `security/security_engine.cpp`: `SecurityEngine::OpenBeacon` | `Seal.openBeacon`, `Rules.lean` | Hand model, wire version 1, 33 bytes | A wrong network id, manager or network time in the decrypted bytes is refused. The tag has 8 bytes | The 36 byte beacon of wire version 2, the check cap, the configuration hash |
| `security/security_engine.cpp`: `SecurityEngine::OpenFinalJoinResponse` | `Seal.openFinal`, `Compose.jstep` | Hand model | Accepted at most once per challenge, bound to its challenge and slot | The timing proof inside it, the counters |
| `security/timing_proof.hpp` | `Rules.provenSlotStart`, `answerDelay` | Hand model on unbounded integers | The proven slot start is never late. An answer delayed in the air cannot move the joiner | 32 bit ticks and their wrap |
| `security/timing_bound.hpp`: `TimingInBudget`, `TimingBooked` | `Rules.inBudget`, `booked` | Hand model | The bound of guard time plus two times the drift | The `spent` flag, renewal |
| `security/join_challenge.cpp`: `SponsorTable` | `Rules.remember`, `find`, `admits` | Hand model | An entry survives any `cap - 1` requests of other joiners | Which expired entry is dropped differs from the C++ |
| `network_service.cpp`: `PauseNetwork`, `IsJoinHeldOff` | `Rules.pauseNet`, `heldOff` | Hand model, bounded | Four dead networks cannot hold a joiner for five rounds | Rounds of unequal length |
| `security/tag_context.hpp`: `MakeNetTime` and the term and superframe fields | `Rules.mkTime`, `termOf`, `sfOf` | Arithmetic | Field split, order, no wrap inside a term | |
| `security/security_engine.cpp`: `ForwardMarkOf`, marks of `SealBeacon` | `Rules.forward` | Hand model | One mark per owner forwards a beacon once | With two marks and three managers a beacon is forwarded twice (counterexample on the model) |
| `security/time_gate.cpp` with manager and member | `Security/Compose.lean`, `SlotClock.lean`, `NetTime.lean` | Composition of the models above | One manager and any number of members: no stamp sealed twice, no frame accepted twice, no network time followed twice since the last cold boot | Two or more managers. Needs the hypotheses "durable flash write" and "no forged beacon" |

The "no collision" hypotheses are stated per pair of frames. The figures 2^-32 and 2^-64 that
the design text gives for them are not Lean results.
