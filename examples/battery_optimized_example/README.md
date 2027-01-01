# Battery-Optimized LoRaMesher Example

This example extends the simple example with **power management** for TTGO T-Beam boards. It demonstrates how to use LoraMesher's sleep/wake callbacks to minimize power consumption.

# ⚠️ WARNING ⚠️

``` 
⚠️ As said by XPowerLib: Please do not run the example without knowing the external load voltage of the PMU, it may burn your external load, please check the voltage setting before running the example, if there is any loss, please bear it by yourself ⚠️
``` 

## What This Example Adds

Compared to `simple_example`, this example includes:

- **Automatic PMU detection** - Supports both AXP192 (T-Beam v1.0/v1.1) and AXP2101 (T-Beam v1.2+)
- **Sleep callbacks** - Disable peripherals before sleep
- **Wake callbacks** - Restore peripherals after wake
- **Battery monitoring** - Enable voltage measurement via PMU

## T-Beam Power Architecture

```
                    ┌─────────────┐
                    │   Battery   │
                    └──────┬──────┘
                           │
                    ┌──────▼──────┐
                    │  PMU Chip   │
                    │ AXP192/2101 │
                    └──────┬──────┘
                           │
         ┌─────────────────┼─────────────────┐
         │                 │                 │
    ┌────▼────┐      ┌─────▼─────┐     ┌─────▼─────┐
    │  ESP32  │      │   LoRa    │     │    GPS    │
    │ (DCDC1) │      │(LDO2/ALDO2)│    │(LDO3/ALDO3)│
    └─────────┘      └───────────┘     └───────────┘
```

### Power Channel Mapping

| Function | AXP192 (v1.0/v1.1) | AXP2101 (v1.2+) |
|----------|-------------------|-----------------|
| ESP32    | DCDC3 (protected) | DCDC1 (protected) |
| LoRa     | LDO2 @ 3.3V      | ALDO2 @ 3.3V    |
| GPS      | LDO3 @ 3.3V      | ALDO3 @ 3.3V    |
| OLED     | DCDC1 @ 3.3V     | —               |

## Sleep/Wake Callbacks

LoraMesher calls your callbacks once per run of sleep slots: the MCU then
light-sleeps through the whole run and wakes shortly before the next active
slot (`ctx.sleep_duration_ms` says for how long):

```cpp
SleepResult OnSleep(const SleepContext& ctx) {
    if (!InitDevices::prepareSleep(ctx.sleep_duration_ms)) {
        Serial.println("Error: Failed to prepare sleep");
        return power::SleepResult{false};  // veto: peripheral state unknown
    }
    // After returning true, the protocol puts the radio and MCU to sleep
    // until shortly before the next active slot, when OnWakeUp is called.
    return power::SleepResult{true};
}

void OnWakeUp(PowerState previous_state) {
    InitDevices::wakeUp();  // Undo prepareSleep()
}
```

Keep the LoRa power rail on during sleep: the protocol already puts the radio
into its own sleep mode, and a radio whose rail was cut loses its configuration.
`prepareSleep()` only cuts the GPS rail for sleeps of 10 s or more.

Register callbacks when building LoraMesher:

```cpp
mesher = LoraMesher::Builder()
             .withPrepareSleepCallback(OnSleep)
             .withWakeUpCallback(OnWakeUp)
             // ... other config
             .Build();
if (!mesher) return;  // a setting was refused, see the log
```

## Periodic Tasks and Light Sleep

The FreeRTOS tick count stands still while the MCU light-sleeps, and the
library does not advance it after the wake-up. Every tick-based wait counts
awake time only: `delay()`, `vTaskDelay()`, the timeouts of `xQueueReceive()`
and `ulTaskNotifyTake()`, and FreeRTOS software timers. A node that sleeps
85 % of the superframe finishes a `delay(300000)` after about 33 minutes.

`millis()` and `esp_timer_get_time()` keep counting through the sleep. Take the
deadline from one of them and wait for it in short steps, as `loop()` does:

```cpp
constexpr uint32_t kWaitStepMs = 100;
uint32_t next_send_ms = 0;  // millis() of the next send

void loop() {
    if (static_cast<int32_t>(millis() - next_send_ms) < 0) {
        delay(kWaitStepMs);  // stretched by at most one sleep
        return;
    }
    sendTestMessage();
    next_send_ms = millis() + 300000;
}
```

A step that is running when the MCU goes to sleep ends up to 100 ms after the
wake-up, so the message is queued at the first wake-up after the deadline. A
one-shot `esp_timer` is the other option. Its callback runs at the first
wake-up after it expires, because the timer does not wake the MCU.


The example keeps the mesh state in flash (`NvsStateStore`). Before a planned
restart, such as an OTA update, it calls `SaveState()`; after the restart the
node resumes in the same network: a network manager keeps its network id and
its members' slots, and every node continues its message sequence numbers.
Send `r` on the serial monitor to try it.

```cpp
mesher = LoraMesher::Builder()
             .withStateStore(std::make_shared<storage::NvsStateStore>())
             // ... other config
             .Build();
if (!mesher) return;  // a setting was refused, see the log

mesher->SaveState();  // right before the reset
esp_restart();
```

## Deep Sleep (`ENABLE_DEEP_SLEEP`)

Build with `-DENABLE_DEEP_SLEEP=1` to let members deep-sleep through SLEEP runs
of 30 s or more. They keep the mesh state in RTC memory (`RtcStateStore`) and,
when the timer wakes them, `setup()` runs again and `Start()` resumes the
membership without rejoining. The network manager keeps the flash store and
never deep-sleeps.

```cpp
builder.withStateStore(std::make_shared<storage::RtcStateStore>())
    .withDeepSleep();  // power::DeepSleepPolicy defaults
```

`OnSleep` is asked for `PowerState::DEEP_SLEEP` first; returning `false` makes
the node light-sleep instead. Long SLEEP runs need a low duty cycle (the
default target is 1%).

A member is awake only a few seconds per superframe, and a message still
queued when its long SLEEP run starts keeps it from deep-sleeping. `loop()`
therefore checks `IsReadyToSend()` every 500 ms while the node is joining or
waiting for the beacon after a resume, and sends once as soon as it is ready:
the message goes out in the node's data slots before the SLEEP run.
`IsReadyToSend()` also fails with `kQueueFull` once the queue holds what the
node's data slots carry in a superframe.

## Battery Monitoring

Access battery information through the PMU (defined in `initDevices.cpp`):

```cpp
extern XPowersLibInterface* PMU;

// Battery voltage in millivolts
uint16_t voltage = PMU->getBattVoltage();

// Charging status
bool charging = PMU->isCharging();

// Battery percentage (if supported)
uint8_t percent = PMU->getBatteryPercent();
```

## Files

| File | Description |
|------|-------------|
| `main.cpp` | LoraMesher setup with power callbacks |
| `initDevices.h` | PMU interface declaration |
| `initDevices.cpp` | PMU detection and power channel configuration |

## Building

Set `kIsNetworkManager` to `true` on the one board that manages the network and to `false` on all the others.

```bash
pio run -e ttgo-t-beam
pio run -e ttgo-t-beam -t upload
pio device monitor
```

## Expected Output

```
PMU: AXP2101 initialized
Routes: 2
  0x1A2B via 0x1A2B (1 hops)
  0x3C4D via 0x1A2B (2 hops)
Network: nodes=2, manager=0x3ADF, sync=yes
Sent to 0x1A2B
```

## Power Consumption Tips

1. **Reduce TX power** - Use minimum power needed for your range
2. **Increase hello interval** - Longer intervals reduce radio activity
3. **Disable GPS** - If not needed, call `PMU->disablePowerOutput(XPOWERS_LDO3)` or `ALDO3`
4. **MCU light sleep** - The protocol automatically puts the MCU into light sleep during SLEEP slots (ESP32 only). Use `OnSleep` to power down peripherals before sleep, and pace periodic work with `millis()` (see [Periodic Tasks and Light Sleep](#periodic-tasks-and-light-sleep)).
