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

## Behaviour

- A movement goes on while the ESP32 renews it, every 0.1 s. If it fails or its cable is pulled, the desk begins to stop after half a second and stands at most 0.6 s later.
- **Desk Stop** is repeated until the desk confirms it.
- A movement that could not begin within 0.5 s is dropped, also when the desk was away. Settings are only taken while it is connected.
- A fault keeps the desk at rest until **Acknowledge Fault**. The trigger `on_fault` has its name in `fault`.
- "Desk Overloaded" is on when the supply was too weak or the load too high for the speed, so that the desk got slower. It goes off with the next movement.
- "Desk Problem" (a fault), "Desk Needs Reference", "Desk Needs Rest" and "Desk Overloaded" are of the class `problem`, so Home Assistant shows them with
  the maintenance of the room.
- "Desk Last Movement" tells why a movement ended or did not start.

## Heights

"Lowest Height" and "Highest Height" limit all movements but the search for the reference. The desk stores them, and accepts only values within its travel. A movement to a height
beyond them goes to the limit.

## Speed

"Highest Speed" goes from 17 % to 100 % (6.4 mm/s to 38 mm/s) in steps of 1 % and also changes a running movement. The whole way takes 100 s at the lowest
speed, and the motors may work 120 s in 20 minutes.

"Highest Speed Down" makes the desk slower on its way down. If it is higher than "Highest Speed", it has no effect.

## Cover

The cover "Desk" has the same movements for voice control and dashboards: 0 % is the lowest height, 100 % the highest.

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
  height_number: desk_height
  metrics:
    current_1: desk_current_1
  on_fault:
    - logger.log:
        format: "Desk: %s"
        args: [fault.c_str()]
```

All keys but `uart_id` are optional. `standing-desk-controller.yaml` uses each of them and has all metrics. For lambdas:

| Method                                                     | Effect                                             |
| ---------------------------------------------------------- | -------------------------------------------------- |
| `set_height(cm)`, `move_by(cm)`, `move_up()`, `move_down()` | Movement to a height, by a way or to an end        |
| `recall_preset(1..4)`, `home()`                            | Movement to a preset, search for the reference     |
| `stop()`, `acknowledge()`                                  | Stop, clear the fault                              |
| `save_preset(n)`, `save_preset(n, cm)`, `clear_preset(n)`  | Presets                                            |
| `set_lowest(cm)`, `set_highest(cm)`, `clear_range()`       | Heights between which the desk moves               |
| `set_locked(bool)`, `set_sensitivity(Sensitivity::HIGH)`, `set_speed(17..100)` | Lock, obstacle detection, highest speed     |
| `set_descent(17..100)`                                     | Highest speed downwards                            |
| `restart_desk()`                                           | Restart, only at rest                              |
| `set_stream_interval(ms)`                                  | Interval of the measurements                       |
| `is_connected()`, `is_moving()`, `is_raising()`, `is_lowering()`, `get_height()` | State                        |

The [protocol](https://github.com/fuchskurt/DeskShift/blob/HEAD/docs/protocol.md) has all messages.

## License

[Apache License 2.0](LICENSE)
