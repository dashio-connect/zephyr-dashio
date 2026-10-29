# BLE controls

A knob, a dial and a button in the Dash app, over Bluetooth LE. Turning the knob moves the dial; the button sets both back to zero.

<img src="../../docs/images/ble_controls.png" width="250" alt="A knob, a dial showing 42, and a Zero button">

| File | |
|---|---|
| `src/main.c` | The firmware: the controls, their values and handlers |
| `config_1.c64` | The layout: where the app shows the controls |
| `layout.py` | Makes `config_1.c64` with python-dashio, and can run the same controls on your computer |
| `prj.conf` | `CONFIG_DASHIO` and `CONFIG_DASHIO_BLE`, and `CONFIG_DASHIO_APP_SET_NAME` so you can rename it in the app, and `CONFIG_DASHIO_DEBUG_LOG`: the knob and button write to the app's debug log (the device's menu, Developer, View Log) |
| `boards/` | The LED that shows BLE connections (`ble-led`) on the nRF5340 DK and the nRF52840 Dongle |

## Build and run

```sh
west build -b <board> modules/lib/dashio/samples/ble_controls
west flash
```

It needs a board with Bluetooth LE and a settings partition (`storage_partition`), e.g. `nrf52840dk/nrf52840`, `nrf5340dk/nrf5340/cpuapp` or an ESP32-S3. In the Dash app, add a device: it advertises over Bluetooth as `DashIO_BLECtrl` (`DashIO_` and the device type), and is named `BLE Controls`.

On the nRF5340, the network core runs the Bluetooth controller, a separate image that nRF Connect SDK builds alongside. Ask for it when building; `sysbuild/ipc_radio.conf` configures it for the library (longer packets, two phones):

```sh
west build -b nrf5340dk/nrf5340/cpuapp modules/lib/dashio/samples/ble_controls -- \
  -DSB_CONFIG_NETCORE_IPC_RADIO=y -DSB_CONFIG_NETCORE_IPC_RADIO_BT_HCI_IPC=y
```

## Change the layout

```sh
pip install dashio
python layout.py --serve    # The same controls on this computer, over TCP: try them in the app
python layout.py            # Write config_1.c64
```

Edit `make_controls()` in `layout.py`, raise `LAYOUT_REVISION`, write the layout and rebuild. Or arrange the controls in the Dash app while `--serve` runs, export the layout, and save it as `config_1.c64`. See [docs/layouts.md](../../docs/layouts.md).
