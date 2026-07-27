# esphome-argo-wrem3

ESPHome external component that turns an ESP32/ESP8266 with an IR emitter and
receiver into a full **Home Assistant climate entity** for **Argo air
conditioners using the WREM-3 remote** (e.g. **Argo Ulisse 13 DCI ECO**).

Built and tested on the [Seeed Studio XIAO IR Mate](https://wiki.seeedstudio.com/XIAO_IR_Mate_Smart_IR_Remote/)
(XIAO ESP32-C3), but any board with an IR LED and a 38 kHz IR receiver works.

The WREM-3 protocol implementation comes from the excellent
[crankyoldgit/IRremoteESP8266](https://github.com/crankyoldgit/IRremoteESP8266)
library (`IRArgoAC_WREM3`), used purely as a byte-level frame encoder/decoder.
The IR pulses themselves are sent and received through ESPHome's native
`remote_transmitter` / `remote_receiver`, which drive the **ESP32 RMT
peripheral** — the 38 kHz timing is generated in hardware and stays accurate
regardless of WiFi/API interrupt load (software bit-banging is unreliable on
single-core chips like the ESP32-C3).

## Features

- **Climate entity**: power, mode (cool / fan-only / heat_cool, optionally
  heat and dry), target temperature (10–32 °C), fan speed (auto / low /
  medium / high). The unit's "Auto" mode is exposed as `heat_cool` — HA's
  thermostat card hides the target-temperature dial for `auto` (it treats
  that as schedule-driven), while `heat_cool` keeps it adjustable.
- **Presets**: `boost` (Turbo) and `eco` (ECO mode)
- **iFeel**: periodically reports a Home Assistant temperature sensor to the
  A/C, so the unit regulates on the actual room temperature
- **State sync (RX)**: decodes commands from the original WREM-3 remote and
  updates the entity state in Home Assistant accordingly
- **Confirmation repeat**: re-sends the latest state once, a configurable
  delay after the last command (default 3 s) — compensates for occasionally
  missed IR commands; a `resend_state()` action for buttons/automations
  re-sends the current state on demand
- **Burst-safe transmission**: frames never overlap on the air — own
  transmissions keep a minimum spacing of 300 ms. Scripts and scenes that
  fire several climate calls within milliseconds are coalesced: calls
  arriving inside the gap are deferred into a single follow-up frame that
  carries the final combined state
- **Config frames**: send WREM-3 remote parameters from a lambda, e.g. the
  ECO-mode power input limit (P12)

## Usage

```yaml
external_components:
  - source: github://Bastelix-Lab/esphome-argo-wrem3
    components: [argo_wrem3]

remote_transmitter:
  id: ir_tx
  pin: GPIO3            # IR LED
  carrier_duty_percent: 50%

remote_receiver:
  id: ir_rx
  pin:
    number: GPIO4       # IR receiver
    inverted: true
    mode: input_pullup

sensor:
  - platform: homeassistant
    id: room_temp
    entity_id: sensor.your_room_temperature

climate:
  - platform: argo_wrem3
    id: argo_ac
    name: "Argo Ulisse 13"
    transmitter_id: ir_tx
    receiver_id: ir_rx   # optional, enables state sync
    sensor: room_temp    # optional, current temperature + iFeel source
    ifeel: true
    ifeel_interval: 150s
```

See [`example/xiao-ir-mate-argo.yaml`](example/xiao-ir-mate-argo.yaml) for a
complete configuration for the XIAO IR Mate.

### Configuration variables

| Option | Required | Default | Description |
|---|---|---|---|
| `transmitter_id` | no* | auto | ID of the `remote_transmitter` to send through (*required if more than one exists) |
| `receiver_id` | no | — | ID of a `remote_receiver`; enables state sync from the original remote |
| `sensor` | no | — | ESPHome sensor used as current temperature and iFeel source |
| `ifeel` | no | `false` | Enable periodic iFeel room-temperature reports |
| `ifeel_interval` | no | `150s` | Interval between iFeel reports |
| `resend_delay` | no | `3s` | Confirmation repeat: re-send the latest state once, this long after the last command from HA. Every new command replaces a pending repeat (only the newest state is repeated); using the original remote cancels it. `0s` disables the feature |
| `supports_heat` | no | `false` | Expose the heat mode (only for Argo models that support it) |
| `supports_dry` | no | `false` | Expose the dry mode (only for Argo models that support it) |

### Re-sending the current state

`resend_state()` transmits the current entity state (incl. "off") as a fresh
frame — useful in automations (`button.press`) to force the unit into a known
state, or manually from the device page:

```yaml
button:
  - platform: template
    name: "Argo Resend State"
    on_press:
      - lambda: id(argo_ac).resend_state();
```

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
- With a receiver configured, the device also hears its **own transmissions**.
  These echoes are detected (byte-identical to one of the recently sent frames,
  within 1.5 s of sending) and logged as `Received own AC_CONTROL echo` on
  DEBUG level — which conveniently confirms that both TX and RX work.
- Requires the Arduino framework — ESPHome 2026.x defaults to ESP-IDF, so the
  `esp32:` block must contain `framework: type: arduino` (run
  "Clean Build Files" once after changing it).
- Compatible with current ESPHome (verified on **2026.7.0** and **2026.6.5**)
  as well as older releases (verified on **2025.7.5**) — a version guard picks
  the right climate-traits API automatically. Pulls in IRremoteESP8266 v2.9.0,
  the first release that builds on the ESP32 Arduino core 3.x.

## License

[MIT](LICENSE) — © 2026 Bastelix-Lab.
IRremoteESP8266 is licensed under LGPL-2.1 and is pulled in as a library
dependency at build time.
