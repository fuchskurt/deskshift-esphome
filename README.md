# standing-desk-esphome

An [ESPHome](https://esphome.io) external component that controls a motorised
standing desk over the UART of its control box and exposes it to Home
Assistant: height, memory presets M1-M4, nudge/stop and movement status.

## Hardware

Connect an ESP32 to the desk controller's serial port (9600 8N1):

| Desk controller | ESP side                         |
| --------------- | -------------------------------- |
| TX              | ESP RX (`rx_pin`, e.g. `GPIO16`) |
| RX              | ESP TX (`tx_pin`, e.g. `GPIO17`) |
| GND             | GND                              |

Check the logic level of your controller before wiring; the ESP32 is not 5 V
tolerant.

## Usage

Copy `standing-desk.yaml` into your ESPHome config, adjust the substitutions,
the `esp32:` block and the network blocks, then flash:

```bash
esphome run standing-desk.yaml
```

It pulls in `standing-desk-controller.yaml` (entities and logic) and the
`standing_desk` component from this repo as a remote package.

`secrets.yaml` needs these keys:

```yaml
wifi_ssid: "your-network"
wifi_password: "your-password"
standing_desk_enc_key: "base64-api-key"
standing_desk_ota_password: "your-ota-pass"
```

### Substitutions

| Name                                  | Default                | Purpose                                     |
| ------------------------------------- | ---------------------- | ------------------------------------------- |
| `name`, `friendly_name`               | -                      | device name                                 |
| `tx_pin`, `rx_pin`                    | -                      | UART pins                                   |
| `desk_min_height`, `desk_max_height`  | `62`, `126`            | range of the height controls in cm          |
| `repo_url`, `repo_ref`                | this repo, `main`      | source of the `standing_desk` component     |

## Entities

| Entity                     | Type        | Notes                                                       |
| -------------------------- | ----------- | ----------------------------------------------------------- |
| Desk Height                | number      | current height; setting it moves the desk                   |
| Desk Status                | text_sensor | Initialising / Idle / Raising / Lowering                    |
| Desk M1-M4                 | button      | move to preset                                              |
| Desk M1-M4 Height          | sensor      | stored preset heights                                       |
| Desk Nudge Up / Down, Stop | button      |                                                             |
| Set Desk M1-M4             | button      | store the current height as preset (config)                 |
| Min Height / Max Height    | number      | limits of Desk Height, read from the desk at boot (config)  |
| ESP32 Restart              | button      | diagnostic                                                  |

## Component configuration

```yaml
standing_desk:
  uart_id: uart_bus
  height_number: number_deskHeight     # required
  status_sensor: sensor_desk_status
  min_height_number: number_deskMinHeight
  max_height_number: number_deskMaxHeight
  offset_up_number: ...                # mm added when moving up
  offset_down_number: ...              # mm subtracted when moving down
  m1_sensor: sensor_deskm1             # m1_sensor ... m4_sensor
```

All keys except `height_number` are optional. The offsets compensate desks
that consistently stop short of the requested height.

The controller is woken with a stop command before any other command if it has
been silent for 4 s, since a sleeping controller ignores the first command it
receives.

## Protocol

Both directions use the same frame layout:

```
F1 F1 CMD LEN <payload> CHECKSUM 7E   ESP -> desk
F2 F2 CMD LEN <payload> CHECKSUM 7E   desk -> ESP
```

`CHECKSUM` is the low byte of `CMD + LEN + payload`. Heights are big-endian
millimetres.

| Direction   | CMD                    | Meaning                                  |
| ----------- | ---------------------- | ---------------------------------------- |
| ESP -> desk | `01` / `02`            | nudge up / down                          |
| ESP -> desk | `03` `04` `25` `26`    | save preset M1-M4                        |
| ESP -> desk | `05` `06` `27` `28`    | recall preset M1-M4                      |
| ESP -> desk | `07`                   | request height and presets               |
| ESP -> desk | `0C`                   | request physical limits                  |
| ESP -> desk | `1B`                   | move to height (2-byte payload)          |
| ESP -> desk | `2B`                   | stop / wake up                           |
| desk -> ESP | `01`                   | current height                           |
| desk -> ESP | `07`                   | physical limits: max, min                |
| desk -> ESP | `25`-`28`              | preset height M1-M4                      |

## License

[Apache License 2.0](LICENSE).
