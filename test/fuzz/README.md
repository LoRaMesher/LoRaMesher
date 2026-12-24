# Robustness harnesses

libFuzzer harnesses for the code that reads bytes from outside the node: the
frame deserialisers, the receive path of the mesh protocol and the persisted
state. They run on the native build with clang, AddressSanitizer and
UndefinedBehaviorSanitizer. No board is needed.

This folder is not a PlatformIO test suite. `pio test` does not build it.

## What is here

| Path | Content |
|---|---|
| `fuzz_codec.cpp` | one harness per deserialiser, selected with `-DCODEC=<type>` |
| `fuzz_rx.cpp` | the receive path with the mock RTOS in virtual time: `fuzz_rx_seq`, `fuzz_rx_single` (`-DSINGLE_FRAME`) and `fuzz_restore` (`-DRESTORE`) |
| `gen_seeds.cpp` | writes seed inputs with the library's own serialisers |
| `frames.dict` | libFuzzer dictionary with message type codes and common field values |
| `build.sh` | builds the library and the 17 harnesses |
| `replay.sh` | runs every stored input once |
| `corpus/<harness>.tar.gz` | minimised corpus of each harness. Every input runs clean |
| `saved-inputs/<harness>/` | single inputs kept as regression tests |
| `known-failing.txt` | the saved inputs that still make a harness stop |

## Harnesses

| Binary | Input | Property |
|---|---|---|
| `fuzz_codec_<type>` (14) | raw bytes | the deserialiser returns an object or an error, no sanitizer report, and an accepted input serialises and parses again |
| `fuzz_rx_single` | byte 0 = protocol state, rest = one frame | no sanitizer report, the invariants below hold, every queued frame serialises to at most 255 bytes |
| `fuzz_rx_seq` | byte 0 = state, then records `[op][len][bytes]`: frame, clock advance, clock jump, superframe start, state timeout, application send | same |
| `fuzz_restore` | byte 0 = flags, rest = persisted blob (snapshot or resume) | the blob is refused or applied, then three superframes run with the same invariants |

Codec types: `base data_msg broadcast group join_request join_response
nm_claim routing_table slot_request slot_allocation sync_beacon ack snapshot
resume`.

Protocol states of the receive harnesses (byte 0 modulo 6): discovery,
joining, member, manager, fault recovery with an election pending, election.
Bit 7 selects `max_network_nodes` 4 or 20.

Invariants checked after every step (`Victim::CheckInvariants` in
`fuzz_rx.cpp`):

- I1 the slot table holds at most `kMaxSuperframeSlots` entries
- I2 every slot number is below the superframe length, the numbers increase
  and every type is defined
- I3 the routing table holds at most `max_network_nodes` entries
- I4 every transmit queue is within its maximum
- I5 the protocol state is a defined enumerator
- I6 the node's control slot index is 0xFF or below `max_network_nodes`
- I7 at most 8 pending reliable messages
- I8 the slot duration is not 0

A violated invariant prints `INVARIANT VIOLATED ...` and aborts.

## Build and replay

```bash
pio pkg install -e test_native_profile      # downloads RadioLib and GoogleTest
bash test/fuzz/build.sh /tmp/lm-fuzz        # library and harnesses
bash test/fuzz/replay.sh /tmp/lm-fuzz       # every stored input, once
```

`build.sh` needs clang with the libFuzzer and sanitizer runtimes (on Ubuntu:
`clang-18` and `libclang-rt-18-dev`). `CXX` selects the compiler and `JOBS`
the number of parallel compiles. Remove the output folder after a header
changed: the script does not track header dependencies.

`replay.sh` exits with 1 when an input outside `known-failing.txt` fails. The
CI job "Robustness replay" runs these two scripts on every pull request. It
does no fuzzing.

To run one input by hand: `/tmp/lm-fuzz/bin/<harness> <file>`.

## Known-failing inputs

`known-failing.txt` lists the saved inputs that the library does not handle
yet, one per line with the reason. It lists none when every saved input
passes. The replay runs them and reports each as "still fails" or
"NOW PASSES". They never change the result of the job.

When a change makes one of them pass:

1. Remove its line from `known-failing.txt`.
2. Leave the file in `saved-inputs/`. From then on it must pass.

When a new input is found:

1. Put it in `saved-inputs/<harness>/`, with the name libFuzzer gave it.
2. If the correction is not part of the same pull request, add a line to
   `known-failing.txt`.

## Fuzzing on your own machine

```bash
/tmp/lm-fuzz/bin/gen_seeds /tmp/lm-seeds
mkdir -p /tmp/lm-corpus && tar -xzf test/fuzz/corpus/fuzz_rx_seq.tar.gz -C /tmp/lm-corpus
/tmp/lm-fuzz/bin/fuzz_rx_seq /tmp/lm-corpus /tmp/lm-seeds/seq \
    -dict=test/fuzz/frames.dict -max_total_time=600 -timeout=10
```

The codec harnesses and `fuzz_rx_single` take the seeds of
`/tmp/lm-seeds/frames` (`fuzz_rx_single` reads the first byte of a seed as
the state byte). The harnesses set the log level to error.
`LM_FUZZ_LOG=debug` formats every log line, which is slower and also
exercises the format strings. `LM_FUZZ_SKIP="I2 I6"` keeps a run going past
the named invariants.

To store a grown corpus, minimise it first:
`<harness> -merge=1 <new-empty-dir> <corpus-dir>`, then pack the new folder
as `corpus/<harness>.tar.gz`.
