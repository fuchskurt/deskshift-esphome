# DeskShift for ESPHome

An [ESPHome](https://esphome.io) component that controls a desk with the DeskShift firmware and shows it in Home Assistant. It does not work with
the original firmware of the desk.

## Hardware

| Desk          | ESP32                         |
| ------------- | ----------------------------- |
| PB6, TX       | `rx_pin`, for example `GPIO16` |
| PB7, RX       | `tx_pin`, for example `GPIO17` |
| GND           | GND                           |

The port has 500000 baud. PB6 is open drain: check that the resistor on the board pulls it to 3.3 V, because the ESP32 does not withstand 5 V.

## Usage

Copy `standing-desk.yaml`, which loads the rest from this repository, adjust the pins, the block `esp32:` and the network blocks, and write `secrets.yaml`
next to it:

```yaml
wifi_ssid: "your-network"
wifi_password: "your-password"
standing_desk_enc_key: "base64-api-key"
standing_desk_ota_password: "your-ota-pass"
```

```sh
esphome run standing-desk.yaml
```

To use a local copy of this folder instead, replace the package:

```yaml
packages:
  standing_desk: !include standing-desk-controller.yaml
```

## Find the reference

After the first installation, and after the faults that spoil the position, the desk does not know its height: "Desk Needs Reference" is on, and
the height has no value. Clear the space below the desk and press **Find Reference**. The desk lifts 1 cm, sinks to its lower end and lifts to the
lowest height. **Desk Stop** ends the search at any time.

Without a reference, **Desk Up** and **Desk Nudge Up** still lift the desk, at most 6 cm for each press, for example off an object below it. All other
movements need the reference.

## Behaviour

- A movement goes on while the ESP32 renews it, every 0.1 s. If it fails or its cable is pulled, the desk begins to stop after half a second and stands at most 0.6 s later.
- A movement also stops when the last connection with Home Assistant that it began with is lost, because nobody can stop it from there any more. That
  includes a search for the reference and a movement by a local button. `stop_on_disconnect: false` turns this off. A Home Assistant that dies without
  closing its connection is noticed only after some minutes, and an open `esphome logs` counts
  as a connection, too, so a [push button](#stop-button) is the reliable stop.
- **Desk Stop** stops quickly and is repeated until the desk confirms it. A lock, **Acknowledge Fault** and the loss of
  Home Assistant stop it as quickly. A movement that is replaced or not renewed slows down softly, and an obstacle or a fault turns the motors off at once.
- **Desk Nudge Up** and **Desk Nudge Down** add up: five presses are 5 cm. During a movement to a height or a preset they change its target. To end a
  movement, use **Desk Stop**.
- **Set Desk M1** to **M4** store the height of the resting desk. Right after a stop they wait until it rests, and during a movement they are refused.
- A movement that could not begin within 0.5 s is dropped, also when the desk was away. Settings are only taken while it is connected.
- A fault keeps the desk at rest until **Acknowledge Fault**. The trigger `on_fault` has its name in `fault`.
- "Desk Overloaded" is on when the supply was too weak or the load too high for the speed, so that the desk got slower. It goes off with the next movement.
- "Desk Problem" (a fault), "Desk Needs Reference", "Desk Needs Rest" and "Desk Overloaded" are of the class `problem`, so Home Assistant shows them with
  the maintenance of the room.
- "Desk Last Movement" tells why a movement ended or did not start. The event "Desk Movement Result" has the same texts and is new each time, also for a
  second refusal with the same reason. It also tells rejected requests, such as an empty preset, and those without an answer.
- While the motors are hot or the supply was weak, the desk does not lift. "Desk Can Lift In" tells the seconds until then. It is unknown while the
  controller is too warm, and can be 30 s old while the desk sleeps. **Desk Up** right after a way down gives back at most 6 cm of it and ends as "Stopped: motors
  need a rest" or "Stopped: supply too low".
- "Desk Last Fault" keeps the last fault with its height, the currents of both motors and the supply after it is acknowledged. The values are not the peaks.
- When the desk is away, its height, measurements and problems are unknown. A cover has no unknown state and keeps its position: "Desk Connected" tells it.

## Heights

"Lowest Height" and "Highest Height" limit all movements but the search for the reference. The desk stores them, and accepts only values within its travel. A movement to a height
beyond them goes to the limit.

"Desk Measured Height" is the height for automations and statistics. "Desk Height" is the control, and shows the same value. Both change at most twice a second
during a movement.

## Speed

"Highest Speed" goes from 17 % to 100 % (6.4 mm/s to 38 mm/s) in steps of 1 % and also changes a running movement. The whole way takes 100 s at the lowest
speed, and the motors may work 120 s in 20 minutes.

"Highest Speed Down" makes the desk slower on its way down. If it is higher than "Highest Speed", it has no effect.

## Cover

The cover "Desk" has the same movements for voice control and dashboards: 0 % is "Lowest Height", 100 % is
"Highest Height". When these change, a stored percentage means another height. A desk beyond them shows 0 % or 100 %.

## Firmware of the desk

The ESP32 contains the firmware of the desk, `components/standing_desk/firmware.update`. "Desk Firmware Update" offers it when its version differs from that in the desk:

1. Install the new version of this component on the ESP32 as usual.
2. Press **Install** at "Desk Firmware Update" while the desk rests. It takes some seconds. Position, presets and settings stay.

The motors stay off during the installation. If the supply is lost, the ESP32 begins again when the desk is back, at most three times by itself and then
with **Install**. An installation counts as done only when the loader or the new firmware confirms it. Otherwise "Desk Last Movement" tells "Update failed", and the log has the reason.

| Desk                                  | Steps                                                                                   |
| ------------------------------------- | --------------------------------------------------------------------------------------- |
| Does not answer at all                | Wait a minute, press **Install** and switch the desk off and on within 30 s             |
| Answers, but does not restart         | Press **Install**. When the log asks for it, switch the desk off and on within 30 s. A firmware that resets by itself needs no switching |
| Moves, or refuses the restart as not at rest | The installation is refused. Stop the desk, or switch it off for a minute and take the first row |

The ESP32 has to stay on while the desk is off, for example by USB.

The desk needs the loader of DeskShift, which a [probe](https://github.com/fuchskurt/DeskShift/blob/HEAD/docs/flashing.md) writes once. Without it the update fails, and the old firmware goes on.
Only a probe replaces the loader. If the log tells that the loader has another version of its messages, install the version of this component that belongs to it.

Another file, for example one of your own build, replaces the one of this component:

```yaml
update:
  - platform: standing_desk
    name: "Desk Firmware Update"
    file: firmware.update  # next to the YAML file
```

Home Assistant offers only a newer version. **Reinstall Desk Firmware** installs the one in the ESP32 in any case, also an older one or the same one again. In an automation,
`update.perform` with `force_update: true` does it.

## Debug

"Debug Fast Measurements" sends the measurements ten times a second for 10 minutes, to record a movement. Home Assistant adds it disabled: enable it on the
page of the device, below the diagnostic entities.

## Stop button

A push button between a free pin and GND stops the desk without Wi-Fi and Home Assistant. Add it to `standing-desk.yaml`:

```yaml
binary_sensor:
  - platform: gpio
    name: "Desk Stop Button"
    pin:
      number: GPIO18
      mode: INPUT_PULLUP
      inverted: true
    on_press:
      - lambda: id(desk_ctrl)->stop();
```

## Component

```yaml
standing_desk:
  id: desk_ctrl
  uart_id: uart_bus
  stream_interval: 1s       # measurements, 50ms to 60s
  stop_on_disconnect: true  # the default
  height_number: desk_height
  height_sensor: desk_measured_height
  metrics:
    current_1: desk_current_1
  on_fault:
    - logger.log:
        format: "Desk: %s"
        args: [fault.c_str()]
  on_outcome:               # the end of a movement, or a request that failed
    - logger.log:
        format: "Desk: %s, refused: %d"
        args: [outcome.c_str(), is_refused]
```

All keys but `uart_id` are optional. `standing-desk-controller.yaml` uses all but `stop_on_disconnect` and `on_fault` and has all metrics. For lambdas:

| Method                                                     | Effect                                             |
| ---------------------------------------------------------- | -------------------------------------------------- |
| `set_height(cm)`, `move_by(cm)`, `move_up()`, `move_down()` | Movement to a height, by a way or to an end        |
| `set_position(0..1)`                                       | Movement to a place between both limits            |
| `recall_preset(1..4)`, `home()`                            | Movement to a preset, search for the reference     |
| `stop()`, `acknowledge()`                                  | Stop, clear the fault                              |
| `save_preset(n)`, `save_preset(n, cm)`, `clear_preset(n)`  | Presets                                            |
| `set_lowest(cm)`, `set_highest(cm)`, `clear_range()`       | Heights between which the desk moves               |
| `set_locked(bool)`, `set_sensitivity(Sensitivity::HIGH)`, `set_speed(17..100)` | Lock, obstacle detection, highest speed     |
| `set_descent(17..100)`                                     | Highest speed downwards                            |
| `restart_desk()`                                           | Restart, only at rest                              |
| `forget_lessons()`                                         | Clears what the desk has learned from its ways, for example after a change of the tabletop |
| `reset_desk()`                                             | Clears position, settings, presets, counts and lessons, only at rest |
| `set_stream_interval(ms)`, `set_fast_measurements(bool)`   | Interval of the measurements, or 0.1 s             |
| `is_connected()`, `is_active()`, `is_raising()`, `is_lowering()` | State. `is_active()` includes the search for the reference |
| `is_moving()`                                              | Whether the ESP32 renews a movement                |
| `get_height()`, `get_lowest()`, `get_highest()`, `get_position()` | Height and limits in cm, place between them from 0 to 1. NAN if unknown |

`ForgetTime` has no method, because it takes the protection of the motors from heat away.

The [protocol](https://github.com/fuchskurt/DeskShift/blob/HEAD/docs/protocol.md) has all messages.

## Test

`components/standing_desk/installer.h` runs on a PC against a model of the loader:

```sh
g++ -std=c++17 -Wall -Wextra -O0 -Icomponents/standing_desk tests/installer_test.cpp -o installer_test
./installer_test components/standing_desk/firmware.update
```

Run it with `-O0` and with `-Os`. It prints `ok`.

## License

[Apache License 2.0](LICENSE)
