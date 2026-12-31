# Layouts

A **layout** tells the Dash app how to show your device: its DeviceViews (screens), where each control goes, and how each looks. Your code creates the controls and their values (see [api.md](api.md)); the layout arranges them. Without a layout the app has nothing to show.

## How layouts work

- A layout is JSON, compressed and base64 encoded into a string called **CFG64**.
- The Dash app reports its screen size in **columns**: 1 for phones, 2 for fold out phones, 3 for tablets. A device can have one layout for each.
- The app is sent the layout for its column count. If there isn't one, it gets the largest layout with fewer columns, or failing that the smallest. A device with only a 1 column layout shows it everywhere, which is fine for most products.
- The device names its layout in WHO by a hash, and the app downloads the layout again only when that changes, so there's nothing to raise when you change a layout. With layouts for two or three column counts WHO has three hashes: for 1, 2 and 3 columns, the hash of the layout an app with that many gets (its own, else the nearest), and the app compares the one for its column count.
- WHO also tells the app what the device can do and which settings the app may change, from Kconfig: see [what the app offers](#what-the-app-offers). This is in a JSON object at the end of WHO, which needs a Dash app release that reads it: an older one shows the device without its settings, and can't connect over BLE or TCP with security on.
- Layouts are built into the firmware. The device can't receive a layout from the app, so changing one means rebuilding and reflashing.

## Adding layouts to an application

Put each layout in your application directory (next to `prj.conf`) as `config_1.c64`, `config_2.c64` and `config_3.c64`, and turn on the ones you have:

```KConfig
CONFIG_DASHIO_CFG_FILE_COLUMN_1=y   # config_1.c64, on by default
CONFIG_DASHIO_CFG_FILE_COLUMN_2=y   # config_2.c64
CONFIG_DASHIO_CFG_FILE_COLUMN_3=y   # config_3.c64
```

Each file holds the CFG64 string as a C string literal, the form python-dashio's `c64_encode -f C` writes:

```c
"5VnbbqNIEP0VxLM3C9g4yb4ZYztRsPECuUhRNMJ2224F0xbgibOj+fftai5uoPFFM6ORdhUpwkVfqs6p"
"qq5qvsnmvSP/Jb1+kxOcBIg+yj3JxBGaJ5iE0pyESUQCuSXJWyrDMRXSMRr9vQtxEsP4cAOv4+QznW4O"
...
```

At build time the library works out which controls are in Menus, ButtonGroups and the provisioning menu (see below). A layout's revision (`cfgRev`) isn't used, nor are the old `CONFIG_DASHIO_CFG_COLUMN_N_LAYOUT_REVISION` options.

## Making a layout

### 1. Prototype with python-dashio on your computer

The quickest way to design a layout is to run a stand-in for your device on your computer with [python-dashio](https://github.com/dashio-connect/python-dashio), arrange its controls in the Dash app, and export the result. You can try ideas in seconds without flashing anything, and the layout you export works unchanged on the Zephyr device, as long as the controls have the same types and IDs.

```sh
pip install dashio
```

```python
# prototype.py: the same controls, with the same IDs, as the Zephyr app
import time
import dashio

device = dashio.Device("ESPDev", "proto1", "Prototype")
dashio.TCPConnection().add_device(device)   # The Dash app finds it on the local network

view = dashio.DeviceView("main", "Main")
knob = dashio.Knob("KNB", "Knob", control_position=dashio.ControlPosition(0.2, 0.1, 0.6, 0.3))
dial = dashio.Dial("DIAL1", "Dial", control_position=dashio.ControlPosition(0.2, 0.5, 0.6, 0.3))
for control in (view, knob, dial):
    device.add_control(control)
view.add_control(knob)
view.add_control(dial)

knob.add_receive_message_callback(lambda msg: setattr(dial, "dial_value", float(msg[3])))

while True:
    time.sleep(1)
```

Then:

1. Run it, and add the device in the Dash app (it appears over TCP on your local network).
2. Arrange and style the controls in the app.
3. Export the layout from the app. You get the CFG64 string.
4. Save it as `config_1.c64` in your Zephyr application, as a C string (`c64_encode -f C`, below, or quote it by hand), and rebuild.

The prototype can also connect through the Dash server (`dashio.DashConnection`). Python-dashio's BLE connection only works on Linux.

### 2. Generate the layout in Python

To keep layouts in version control as code, build them with python-dashio's `generate_cfg64()` from controls with positions, and write the files directly:

```python
import dashio

view = dashio.DeviceView("main", "Main")
knob = dashio.Knob("KNB", "Knob", control_position=dashio.ControlPosition(0.2, 0.1, 0.6, 0.3))
view.add_control(knob)

cfg64 = dashio.generate_cfg64(view, knob, cfg_rev=2)
with open("config_1.c64", "w") as f:
    f.write('"' + cfg64 + '"\n')
```

**Give each control its position when you create it**, with `control_position=`. Setting `control.control_position` afterwards is ignored: the control keeps the default position, and the app draws such controls on top of each other.

Make a layout for each column count by creating the controls again with that layout's positions and the same IDs. [samples/greenhouse](../samples/greenhouse/layout.py) does this from a table of positions for each column count. See python-dashio's [layout documentation](https://github.com/dashio-connect/python-dashio/blob/master/Documents/Documentation.md#layouts).

### 3. Inspect and edit with the command line utilities

python-dashio installs:

| Command | What it does |
|---|---|
| `c64_decode -p config_1.c64` | Decode a layout to JSON and print it (without `-p` it writes `config_1.json`) |
| `c64_encode layout.json -f C -o config_1.c64` | Encode JSON back into a layout, as a C string |

A layout exported from the app can be decoded, edited (to rename a control, say), and encoded again.

## What a layout must agree on with your firmware

**Control types and IDs.** The app sends a control's messages using the type and ID in the layout, and your handlers are defined by type and ID, so they must match exactly (`"KNB"` is not `"Knb"`). Control IDs are at most 8 characters, as python-dashio allows: a layout with a longer one fails the build (`dashio_layout_gen: ... control IDs must be at most 8 characters`).

## What the app offers

The device tells the app its connections and the settings the app may change, in WHO. They follow Kconfig, so they always match the firmware, and a firmware update that adds one shows in the app at the next connection:

| Item | Means | Kconfig |
|---|---|---|
| `BLE`, `TCP`, `MQTT` | The device's connections (`MQTT`: the Dash server, over WiFi or LTE) | `CONFIG_DASHIO_BLE`, `CONFIG_DASHIO_TCP`, `CONFIG_DASHIO_MQTT` or `CONFIG_DASHIO_LTE` |
| `NAME` | The app can rename the device | `CONFIG_DASHIO_APP_SET_NAME` |
| `WIFI` | The app can set the WiFi credentials | `CONFIG_DASHIO_APP_SET_WIFI` |
| `DASH` | The app can set the Dash server login | `CONFIG_DASHIO_APP_SET_DASH_LOGIN` |
| `BBE` | BLE Button Enable: BLE only runs after the board's BLE button is pressed | `CONFIG_DASHIO_APP_SET_BLE_BUTTON` |
| `PLMN`, `APN` | The LTE network (PLMN) and access point name | `CONFIG_DASHIO_APP_SET_LTE` |
| `GNSS` | GNSS mode (off, one shot, continuous) and interval | `CONFIG_DASHIO_APP_SET_GNSS` |
| `FLMD` | Flight mode | `CONFIG_DASHIO_APP_SET_FLIGHT_MODE` |
| `RST` | The app can restart the device | `CONFIG_DASHIO_APP_RESET` |
| `FRST` | The app can factory reset it | `CONFIG_DASHIO_APP_FACTORY_RESET` |
| `OTA` | Firmware updates ([ota.md](ota.md)) | `CONFIG_DASHIO_DATA_OTA` |
| `SAF` | Store and forward ([api.md](api.md#store-and-forward)) | `CONFIG_DASHIO_SAF` |
| `CRT`, `INS` | Certificates, installations ([installations.md](installations.md)) | `CONFIG_DASHIO_CERT`, `CONFIG_DASHIO_INSTALLATION` |
| `TSK` | Tasks ([tasks.md](tasks.md)) | `CONFIG_DASHIO_TASKS` |
| `BUS` | A secure bus's setup ([api.md](api.md)) | A `DASHIO_BUS_HANDLER_DEFINE()` in the build |
| `CLK`, `UPD` | The app can set the clock; the layout comes in parts | Always |

`CONFIG_DASHIO_SETUP_PRODUCT_TYPE` adds a product type the app has menus of its own for. Leave it empty for any other device.

WHO is `\t<id>\tWHO\t<type>\t<name>\t{"lh":"<layout hash>","ds":"<product type><items>","sec":"S1","fw":"1.2.0+3"}\n`. `ds` has the items as the bits of a decimal number (`src/dashio_device_setup.c`), `sec` is the security level on BLE and TCP with security, and `fw` is the version in the application's `VERSION` file. `lh`, `sec` and `fw` are left out when there's none.

**A layout from an earlier release** lists these in its `CFG.deviceSetup`, which isn't used any more. The build warns about one left in (`dashio_layout_gen: warning: ...`). If it listed `SAF`, turn on `CONFIG_DASHIO_SAF`.

The settings appear in the device's provisioning menu in the app. Here a device offers flight mode, its name, the Dash login, restart, the clock, firmware updates and factory reset, and has three Menus of its own below them (see [the provisioning menu](#menus-buttongroups-and-the-provisioning-menu)):

<img src="images/prov-options.png" width="250" alt="The provisioning menu with Flight Mode, Device Name, Dash Username, Restart Device, Set Time to Now, Request Firmware Update and Factory Reset, then Installation, Advanced and Temperature Alarm menus">

## Menus, ButtonGroups and the provisioning menu

**Menus and ButtonGroups** hold controls in the layout (each child's `parentID` is the Menu or ButtonGroup). When the app opens one, it asks the device for its controls' values, and the library replies with them. Controls that are only ever inside Menus or ButtonGroups are left out of the device's status reply, as the app only needs them when one is opened.

**The provisioning menu** is the device's settings screen in the Dash app. It holds Menus whose `parentID` is `PROV`, and the settings controls go inside those Menus. When the app opens it, the device replies with the values of all those controls. In python-dashio, create the Menu with `menu.parent_id = "PROV"`, and give it a `control_position` as for a Menu on a view.

The Dash app for iOS up to 1.4.8 only shows the provisioning menu when the device also offers one of the device's own settings, such as `NAME`, `WIFI` or `DASH`. With `BLE` alone, the menu never appears and the device never receives `PROV`. [samples/menus](../samples/menus) turns on `CONFIG_DASHIO_APP_SET_NAME` for this reason.

From [samples/menus](../samples/menus):

<img src="images/menus-view.png" width="160" alt="A view with a text box and two buttons: Light and Mode"> <img src="images/menus-open.png" width="160" alt="The Light menu open, with a Colour selector and a Level slider"> <img src="images/menus-open-2.png" width="160" alt="The Mode button group open, with Auto, Off and On buttons"> <img src="images/prov-menu.png" width="160" alt="The provisioning menu with Device Name, and Lamp setup open with a Maximum level slider and a Room text box">

Left to right: the view; a Menu (Light); a ButtonGroup (Mode); a Menu in the provisioning menu (Lamp setup).

For both, give each control a value with `dashio_init_*()` and handle changes as usual; the library works out the rest from the layout at build time. Only controls with a value are sent: tables, charts and time graphs inside a Menu aren't.

## The mini device view: a card

The Dash apps show each device as a **card** on their Cards screen: a small square with the device's name as its title, so many devices can be seen at a glance. Tapping a card opens the device's first DeviceView. The card is the layout's mini device view (python-dashio's `MiniDeviceView`, from 3.18.0, with Tables from 3.18.1; `MDVW` in the layout). A device without one has no card.

- It's display only, and holds TextBoxes, Labels, Dials, Sliders (shown as a bar), Buttons (shown as indicators), Directions and Tables. Knobs, Selectors, graphs and event logs can't go on it.
- Its controls are usually also on a DeviceView. Add each one to its DeviceView first, then to the mini device view: python-dashio gives it a second layout entry with the same control ID, so the device sends its value once and the app shows it in both places.
- A control otherwise only inside a Menu or ButtonGroup can go on the card too. The library then includes its value in the status reply, so the card has it.
- Positions are ratios of the square under the title, 0 to 1. Put the same mini device view in every layout: it doesn't depend on the app's column count.
- A device with its own small screen can show it there too ([display.md](display.md#a-small-screen-the-mini-device-view)).

```python
mini = dashio.MiniDeviceView("MDV1", icon=dashio.Icon.TEMPERATURE)
mini.add_control(dial, dashio.ControlPosition(0.1, 0.05, 0.8, 0.9))  # dial is also on a DeviceView
```

Every sample has one: [greenhouse](../samples/greenhouse) puts its dials, status and outputs on it, and [onewire](../samples/onewire) its table.

## Checklist

- [ ] The layout files are in the application directory (or `CONFIG_DASHIO_LAYOUT_DIR`), and `CONFIG_DASHIO_CFG_FILE_COLUMN_N` is on for each.
- [ ] Every control in the layout has the same type and ID in the firmware.
- [ ] The settings the app should offer are on in Kconfig, with one such as `CONFIG_DASHIO_APP_SET_NAME` if you use the provisioning menu.
- [ ] After changing BLE security or the layout a lot, delete the device in the app and add it again if it doesn't pick up the change.
