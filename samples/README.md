# Samples

| Sample | Shows | Needs |
|---|---|---|
| [ble_controls](ble_controls) | The smallest application: a knob, a dial and a button over Bluetooth LE | BLE |
| [menus](menus) | Menus, a ButtonGroup and the provisioning menu (the device's settings in the Dash app) | BLE |
| [mqtt_history](mqtt_history) | The Dash server over WiFi and MQTT, set up from the app over BLE; a time graph, the clock, the library's events, and storing history | WiFi and BLE |
| [onewire](onewire) | A Dash Device Mini with the 1-Wire sensor board: its temperature sensors on a stored time graph, with read counts and an event log, for testing the board over days | The Mini with the `dash_onewire` shield |
| [greenhouse](greenhouse) | A complete application: a greenhouse controller with a control loop, alarms, an event log, saved settings, layouts for phones and tablets, and a real sensor and relays from the devicetree (or a simulator) | WiFi and BLE |

Each has a `layout.py`, which makes its layout (`config_1.c64`, and for greenhouse `config_2.c64` and `config_3.c64`) with [python-dashio](https://github.com/dashio-connect/python-dashio), and runs the same controls on your computer with `--serve`. Each layout has a mini device view, the card the Dash apps show on their Cards screen ([docs/layouts.md](../docs/layouts.md#the-mini-device-view-a-card)). Build a sample from the top of your west workspace:

```sh
west build -b <board> modules/lib/dashio/samples/<sample>
west flash
```
