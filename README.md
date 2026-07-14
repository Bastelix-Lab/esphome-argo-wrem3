# esphome-argo-wrem3

ESPHome external component that turns an ESP32/ESP8266 with an IR emitter and
receiver into a full **Home Assistant climate entity** for **Argo air
conditioners using the WREM-3 remote** (e.g. **Argo Ulisse 13 DCI ECO**).

Built and tested on the [Seeed Studio XIAO IR Mate](https://wiki.seeedstudio.com/XIAO_IR_Mate_Smart_IR_Remote/)
(XIAO ESP32-C3), but any board with an IR LED and a 38 kHz IR receiver works.

The IR protocol implementation comes from the excellent
[crankyoldgit/IRremoteESP8266](https://github.com/crankyoldgit/IRremoteESP8266)
library (`IRArgoAC_WREM3`); this component wraps it as a native ESPHome
climate platform.

## Features

- **Climate entity**: power, mode (cool / dry / fan-only / auto, optionally
  heat), target temperature (10–32 °C), fan speed (auto / low / medium / high)
- **Presets**: `boost` (Turbo) and `eco` (ECO mode)
- **iFeel**: periodically reports a Home Assistant temperature sensor to the
  A/C, so the unit regulates on the actual room temperature
- **State sync (RX)**: decodes commands from the original WREM-3 remote and
  updates the entity state in Home Assistant accordingly
- **Config frames**: send WREM-3 remote parameters from a lambda, e.g. the
  ECO-mode power input limit (P12)

## Usage

```yaml
external_components:
  - source: github://Bastelix-Lab/esphome-argo-wrem3
    components: [argo_wrem3]

sensor:
  - platform: homeassistant
    id: room_temp
    entity_id: sensor.your_room_temperature

climate:
  - platform: argo_wrem3
    id: argo_ac
    name: "Argo Ulisse 13"
    transmitter_pin: 3   # IR LED
    receiver_pin: 4      # IR receiver (optional, enables state sync)
    sensor: room_temp    # optional, current temperature + iFeel source
    ifeel: true
    ifeel_interval: 150s
```

See [`example/xiao-ir-mate-argo.yaml`](example/xiao-ir-mate-argo.yaml) for a
complete configuration for the XIAO IR Mate.

### Configuration variables

| Option | Required | Default | Description |
|---|---|---|---|
| `transmitter_pin` | yes | — | GPIO of the IR LED |
| `receiver_pin` | no | — | GPIO of the IR receiver; enables state sync from the original remote |
| `sensor` | no | — | ESPHome sensor used as current temperature and iFeel source |
| `ifeel` | no | `false` | Enable periodic iFeel room-temperature reports |
| `ifeel_interval` | no | `150s` | Interval between iFeel reports |
| `supports_heat` | no | `false` | Expose the heat mode (only for Argo models that support it) |

### Sending config parameters (e.g. P12)

WREM-3 remotes can set device parameters via config frames. Known parameters:
P05 (temperature scale), P06 (transmission channel), P12 (ECO-mode power
input limit, 30–99 %). Example — a one-shot button that limits ECO-mode power
to 30 %:

```yaml
button:
  - platform: template
    name: "Argo ECO Power Limit 30% (P12)"
    on_press:
      - lambda: id(argo_ac).send_config(12, 30);
```

## Notes & limitations

- IR is one-way: the A/C never reports back. State sync only works when the
  original remote is used **within line of sight of the IR receiver**.
  Changes made directly on the unit are not picked up.
- The component drives the IR pins directly via IRremoteESP8266 — do **not**
  configure `remote_transmitter` / `remote_receiver` on the same pins.
- Requires the Arduino framework (`esp32: framework: type: arduino`).
- Compatible with current ESPHome (verified on **2026.6.5**) as well as older
  releases — a version guard picks the right climate-traits API automatically.
  Pulls in IRremoteESP8266 v2.9.0, the first release that builds on the
  ESP32 Arduino core 3.x.

## License

[MIT](LICENSE) — © 2026 Bastelix-Lab.
IRremoteESP8266 is licensed under LGPL-2.1 and is pulled in as a library
dependency at build time.
