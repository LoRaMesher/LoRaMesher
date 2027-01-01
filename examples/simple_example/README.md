# LoRaMesher Simple Example

The smallest LoRaMesher node, for your first time with the library. Every board joins one mesh network, says "Hello" to the others every minute and prints the messages it receives.

You need two or more ESP32 boards with a LoRa radio.

## 1. Set up your board

Connect the antenna before you power a board. Then check three things at the top of `src/main.cpp`.

**The network manager.** One board creates the network and the others join it. Set `kIsNetworkManager` to `true` on one board and to `false` on all the others.

**Pins and radio.** The example has the values of a TTGO T-Beam v1.x:

| Board | `kPins` | `kRadioChip` |
|---|---|---|
| TTGO T-Beam v1.x | `(18, 23, 26, 33)` | `kSx1276` |
| TTGO LoRa32 v1 | `(18, 14, 26, 33)` | `kSx1278` |
| LILYGO T3 S3 v1.x | `(7, 8, 9, 33)` | `kSx1278` |
| Heltec WiFi LoRa | `(18, 14, 26, 35)` | `kSx1276` |
| Heltec WiFi LoRa V3 | `(8, 12, 14, 13, 9, 11, 10)` | `kSx1262` |

The Heltec V3 also needs `radio.setTcxoVoltage(1.8F);` after `radio.setPower(kPowerDbm);`. The LILYGO T3 S3 and the Heltec V3 have an ESP32-S3: put your board in `board` in `platformio.ini`, for example `heltec_wifi_lora_32_V3`.

**Frequency.** `kFrequencyMhz` must be allowed in your region and the same on every board. 869.9 is for Europe. In the United States and Australia use 915.0.

## 2. Upload

With the PlatformIO extension of VS Code, open this folder, choose your board in the status bar and press Upload. Or from a terminal:

```bash
pio run -e ttgo-t-beam --target upload
pio device monitor
```

Upload to the manager first, then change `kIsNetworkManager` to `false` and upload to the other boards.

## 3. What you see

On a board that joins:

```
This board is 0x82DF
Not sent: ...
Sent Hello
Message from 0x3ADF: Hello
```

"Not sent" is normal until the board has joined the network.

## If it does not work

- **`LoRaMesher did not start`**: the pins or the radio chip are not those of your board.
- **Always `Not sent`**: check that one board, and only one, is the network manager, that it is on, and that every board has the same frequency.
- **To see what the library does**: remove the semicolon before `build_flags` in `platformio.ini`.

## How often can I send?

Boards take turns. With the settings of this example, each board gets 2 turns about every 27 seconds. A message to everyone is repeated once by every board, so with 4 boards each one sends 4 times per round of "Hello". One round a minute suits up to 3 boards. With more, raise `kSendIntervalMs` by about 20 seconds for each extra board.

A message holds up to 22 bytes here. `setMaxPacketSize()` allows longer ones, and then the turns come less often. The [sensor network example](../sensor_network_example/README.md#how-often-can-i-send) has the numbers.

## Next steps

Send to one board instead of all:

```cpp
Result sent = mesher->Send(0x3ADF, message);
```

See which boards this one can reach:

```cpp
for (const auto& route : mesher->GetRoutingTable()) {
    Serial.printf("0x%04X, %u hops\n", route.destination, route.hop_count);
}
```

The [sensor network example](../sensor_network_example) is the next one to read: a small complete application. The [other examples](../../README.md#quick-start) show acknowledged messages, groups, battery nodes, gateways and encryption.
