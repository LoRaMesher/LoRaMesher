# LoRaMesher Preset Example

Configures a mesh node from a network preset: you say what the network is for and the preset sets the spreading factor, the bandwidth, the packet size and the superframe layout.

## What This Example Does

1. Takes the configuration of `NETWORK_PRESET` for the radio of the board
2. Checks it with `Validate()` and prints what it gives a network of 10 nodes
3. Sets the role of the node and starts the mesh
4. Sends a small reading to the Network Manager every 15 minutes

## Choosing a Preset

Change `NETWORK_PRESET` in `src/main.cpp`. All nodes of a network must use the same preset and the same spreading factor.

| Preset | Meant for | Superframe | Messages per node and hour | Radio on | Max nodes |
|---|---|---|---|---|---|
| `BALANCED` | Mains relays with battery leaves | 62.8 s | 172 of 75 bytes | 12.7 % | 33 |
| `BATTERY_SENSOR` | A few small readings per hour on battery | 72.0 s | 50 of 44 bytes | 9.0 % | 50 |
| `LOW_LATENCY` | Commands and alarms in a small network | 27.0 s | 133 of 44 bytes | 24.1 % | 16 |
| `HIGH_THROUGHPUT` | Images and files | 253.0 s | 85 of 232 bytes | 7.7 % | 12 |
| `LONG_RANGE` | Few nodes far apart (SF12) | 462.0 s | 8 of 20 bytes | 10.6 % | 15 |
| `LARGE_NETWORK` | Up to 50 nodes on mains or large batteries | 76.8 s | 141 of 96 bytes | 12.5 % | 50 |

Figures for 10 nodes, 3 hops deep. A message can wait up to one superframe at every hop. See the main README, section "Network presets", for the full table.

`NETWORK_SPREADING_FACTOR` selects another spreading factor (7 to 12). When the preset cannot keep a 1 % duty cycle at that spreading factor, the example prints the reason and does not start.

## Frequency and Power

`LORA_FREQUENCY` defaults to `kPresetFrequencyMhz` (869.9 MHz), the centre frequency in the European 863 to 870 MHz band that the presets were chosen for, and `LORA_POWER` to 6 dBm. Set the frequency and the power your region allows. Between 863 and 870 MHz `Validate()` refuses a channel that leaves its sub-band and a power or duty cycle above that of the sub-band. Other frequencies are not checked, and the rules that apply where the network runs are your responsibility.

## Hardware

The pins are those of a TTGO T-Beam v1.x. See the simple example for other boards. Set `kIsNetworkManager` to `true` on the one board that manages the network and to `false` on all the others.

## Building

```bash
pio run -e ttgo-t-beam -t upload
pio device monitor
```
