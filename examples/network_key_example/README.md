# LoRaMesher Network Key Example

A mesh node that runs with a network key: the authenticated mode of LoRaMesher.

> **Status: new in 3.0.0, not yet recommended for field use.** Try it on your bench. The main README, section "Authenticated mode", has the limits of the mode and what has been measured on boards.

## What the Mode Protects

With a 16-byte network key, the same on every node, every frame carries an authentication tag and is encrypted. A node without the key cannot join, cannot inject frames that are accepted and cannot read what the network sends.

It is one key for the whole network. Every node with the key, and anyone who extracts it from one board, reads every frame. A listener still sees the type and the length of every frame and when it is sent.

## What This Example Does

1. Takes the key from `kNetworkKey`, a placeholder array in `src/main.cpp`
2. Turns the mode on with one call, `withNetworkKey(kNetworkKey)`
3. Checks `Build()` and `Start()`: a node that was given a key never runs without it
4. Sends "Hello" to another node every 10 seconds and prints what it receives
5. Prints the counters of accepted frames and of frames with a bad tag

## The Key

```cpp
const security::Key128 kNetworkKey = {'P', 'L', 'A', 'C', 'E', 'H', 'O', 'L',
                                      'D', 'E', 'R', '_', 'K', 'E', 'Y', '!'};
```

The key in the example is a placeholder that everyone can read. For your network:

- Make 16 random bytes and put the same 16 bytes on every node.
- Load them from your own storage, for example NVS written when the board is provisioned.
- Never commit the key to a repository.

## A Node With the Wrong Key

A node whose key differs from the key of the network does not join. It stays unsynchronized and receives no data. Its output shows it:

```
Synchronized: no, nodes: 0, accepted: 0, bad tag: 7
[INFO] [0x82DF] PKT_RX_REFUSED type=0x.. size=36 rssi=.. snr=.. reason=bad_tag
```

`bad tag` grows with every beacon the node hears, and each one gives a `PKT_RX_REFUSED` line. A node without any key next to this network shows no `bad tag` count: it drops the tagged frames at the radio and counts them in `rx_protected_dropped`.

A Network Manager with the wrong key starts a network of its own that the other nodes do not join.

## Hardware

The pins are those of a TTGO T-Beam v1.x. See the simple example for other boards. Set `NODE_MANAGER_ADDRESS` to the address of the node that manages the network.

## Building

```bash
pio run -e ttgo-t-beam -t upload
pio device monitor
```

## Further Reading

- [Authenticated mode in the main README](../../README.md#authenticated-mode): options, counters, events and limits
- [LoRaMesher Protocol Specification](../../docs/PROTOCOL_SPEC.md)
