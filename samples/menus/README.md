# Menus

A lamp, to show the controls that hold other controls:

- A **Menu** (`LIGHT`): a button on the view that opens a list, here the lamp's level (a Slider) and colour (a Selector).
- A **ButtonGroup** (`MODES`): a button on the view that opens a set of buttons, here On, Off and Auto. One handler serves all three, using `msg->control_id`.
- The **provisioning menu**: the device's settings screen in the Dash app. It holds Menus whose parent is `PROV`, here `PSETUP` with the room's name (a TextBox) and a maximum level (a Slider).

<img src="../../docs/images/menus-view.png" width="160" alt="A view with a text box and two buttons: Light and Mode"> <img src="../../docs/images/menus-open.png" width="160" alt="The Light menu open, with a Colour selector and a Level slider"> <img src="../../docs/images/menus-open-2.png" width="160" alt="The Mode button group open, with Auto, Off and On buttons"> <img src="../../docs/images/prov-menu.png" width="160" alt="The provisioning menu with Device Name, and Lamp setup open with a Maximum level slider and a Room text box">

Left to right: the view; Light (a Menu); Mode (a ButtonGroup); Lamp setup, in the provisioning menu.

When the app opens a Menu, a ButtonGroup or the provisioning menu, the library replies with the states of the controls inside it, so the application only keeps them up to date with `dashio_init_*()` and `dashio_send_*()`, as for controls on the view. Controls that are only inside them are left out of the device's status reply. Which control is in which container comes from the layout, at build time.

| File | |
|---|---|
| `src/main.c` | The firmware: the controls' states and handlers |
| `config_1.c64` | The layout |
| `layout.py` | Makes `config_1.c64` with python-dashio, and can run the same controls on your computer |
| `prj.conf` | BLE, and `CONFIG_DASHIO_APP_SET_NAME` so the app can rename the device, and `CONFIG_DASHIO_DEBUG_LOG`: mode changes and the settings opening are in the app's debug log (the device's menu, Developer, View Log) |

## Build and run

```sh
west build -b <board> modules/lib/dashio/samples/menus
west flash
```

It needs a board with Bluetooth LE and a settings partition, e.g. `nrf52840dk/nrf52840`, `nrf5340dk/nrf5340/cpuapp` or an ESP32-S3. In the Dash app, add the device: it advertises over Bluetooth as `DashIO_Lamp`, and is named `Menu Lamp`. Tap Light or Mode on the view; the settings are in the device's menu, under Lamp setup.

On the nRF5340, the network core runs the Bluetooth controller, a separate image that nRF Connect SDK builds alongside. Ask for it when building; `sysbuild/ipc_radio.conf` configures it for the library (longer packets, two phones):

```sh
west build -b nrf5340dk/nrf5340/cpuapp modules/lib/dashio/samples/menus -- \
  -DSB_CONFIG_NETCORE_IPC_RADIO=y -DSB_CONFIG_NETCORE_IPC_RADIO_BT_HCI_IPC=y
```

## Change the layout

```sh
pip install dashio
python layout.py --serve    # The same controls on this computer, over TCP
python layout.py            # Write config_1.c64
```

In python-dashio, a Menu's controls are added with `menu.add_control()` (TextBox, Button, Slider or Selector only), a ButtonGroup's with `add_button()`, and a Menu goes in the provisioning menu with `menu.parent_id = "PROV"` and a `control_position`. The Dash app only shows the provisioning menu when the layout's `deviceSetup` offers one of the device's own settings, so this sample offers `NAME` (renaming the device) as well as `BLE`. Raise `LAYOUT_REVISION` when you change the layout. See [docs/layouts.md](../../docs/layouts.md).
