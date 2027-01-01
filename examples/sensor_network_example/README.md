# LoRaMesher Sensor Network Example

A small complete application, to read after [`simple_example`](../simple_example). Every sensor board sends its temperature and battery to one board, the network manager, every 5 minutes. The manager prints the last reading of each board.

## Use it

1. Set the pins, the radio chip and the frequency at the top of `src/main.cpp`, as in [`simple_example`](../simple_example/README.md#1-set-up-your-board).
2. Upload with `kIsNetworkManager = true` to the board that collects the readings.
3. Change it to `false` and upload to all the others.
4. Put your own sensor in `ReadSensor()`. It returns invented values.

The manager prints:

```
2 boards have reported
  0x4B10  21.5 C  3910 mV  1 hops  42 s ago
  0x82DF  24.8 C  4020 mV  2 hops  118 s ago
```

## When to ask for an acknowledgement

| Message | Call | Why |
|---|---|---|
| Ordinary reading | `Send()` | If one is lost, the next one replaces it |
| Alarm | `SendReliable()` | It matters and it is rare |

An acknowledgement is one more message, and it travels all the way back. When every board asks for one, the manager has to answer all of them in its own turns.

## How often can I send?

Boards take turns. One full round of turns is a superframe, and each board can send 2 messages in it. Those 2 turns carry its own messages, the ones it passes on for others and the acknowledgements.

**The length of a superframe** depends on the largest message you allow. At SF7, 125 kHz and the default duty cycle limit of 1 %:

| `setMaxPacketSize()` | Data per message | 10 boards | 50 boards |
|---|---|---|---|
| 32 (this example) | 22 bytes | 27 s | 45 s |
| 100 | 90 bytes | 58 s | 68 s |
| not set | 232 bytes | 101 s | 119 s |

A higher spreading factor is slower. With 32 bytes and 10 boards, SF9 takes 91 s and SF10 takes 173 s.

**The shortest interval we recommend** between two readings of one board, with the settings of this example:

| Boards | `Send()` | `SendReliable()` for every reading |
|---|---|---|
| 5 | 2 min | 4 min |
| 10 | 5 min | 8 min |
| 20 | 9 min | 17 min |
| 50 | 37 min | 75 min |

These are for the hardest layout, where one board passes on the messages of all the others. They use half of its turns and leave the other half for repeats. When every board hears the manager directly, `Send()` can go at 1 minute with up to 50 boards.

**To work it out for your network** of `N` boards with a superframe of `S` seconds:

- `Send()`: `(N - 1) x S`
- `SendReliable()`: `(2 x N - 3) x S`

If you send more than the turns allow, messages wait in the queue, arrive late and are then lost. The example sends nothing new while `GetTxQueueSize()` is above 0.
