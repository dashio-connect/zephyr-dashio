# Getting started

From an empty application to the Dash app controlling your board over Bluetooth LE, then reaching it from anywhere through the Dash server.

## What you need

- A board with Bluetooth LE and a settings partition (`storage_partition` in its devicetree), such as an nRF52840 DK, an nRF5340 DK or an ESP32-S3 DevKitC. For WiFi and the Dash server, an ESP32 or another board with networking.
- A Zephyr workspace on `main`, or nRF Connect SDK v3.4. On an ESP32, also run `west blobs fetch hal_espressif` for the radio drivers.
- `gperf` on your computer (`brew install gperf`, `apt install gperf`).
- The Dash app, on [iOS](https://apps.apple.com/us/app/dash-iot/id1574116689) or [Android](https://play.google.com/store/apps/details?id=com.dashio.dashiodashboard).
- Optional, for designing layouts: Python 3 and [python-dashio](https://github.com/dashio-connect/python-dashio) (`pip install dashio`).

## 1. Add the library to your workspace

In your manifest (`west.yml`):

```yaml
manifest:
  projects:
    - name: zephyr-dashio
      url: https://github.com/dashio-connect/zephyr-dashio
      revision: main
      path: modules/lib/dashio
```

`main` is the latest; a release tag such as `v0.42.4` stays put ([CHANGELOG.md](../CHANGELOG.md)).
An LTE modem also needs its drivers, the zephyr-dashio-modem module, which DashIO provides
separately (see the [README](../README.md#requirements)).

Then run `west update`. To check it works, build a sample:

```sh
west build -b nrf52840dk/nrf52840 modules/lib/dashio/samples/ble_controls
```

## 2. Create an application

```text
my_device/
├── CMakeLists.txt
├── prj.conf
├── config_1.c64
└── src/main.c
```

`CMakeLists.txt`:

```cmake
cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(my_device)

target_sources(app PRIVATE src/main.c)
```

`prj.conf`:

```KConfig
CONFIG_DASHIO=y
CONFIG_DASHIO_BLE=y
CONFIG_LOG=y
```

`src/main.c`, with a knob and a dial:

```c
#include <zephyr/kernel.h>
#include <dashio.h>

static void knob_handler(const dashio_rx_msg_t *msg)
{
	float value = msg->control_data.rx_float_value;

	dashio_send_knob("KNB", value); /* Echo it, so every connected app shows it */
	dashio_send_dial("DIAL", value);
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_KNOB, "KNB", knob_handler);

int main(void)
{
	dashio_init("MyDevice", "My Device"); /* Device type, and its name until the app renames it */

	dashio_init_knob("KNB", 0);
	dashio_init_dial("DIAL", 0);
	return 0;
}
```

`config_1.c64` is the **layout**: where the app shows the knob and the dial. For now, copy the one from `samples/ble_controls`, which has a Knob `KNB`, a Dial `DIAL` and a Button `RESET`. Step 5 covers making your own.

## 3. Build and flash

```sh
west build -b <board> my_device
west flash
```

On the nRF5340, Bluetooth runs on the network core, as a separate image built alongside: add `-- -DSB_CONFIG_NETCORE_IPC_RADIO=y -DSB_CONFIG_NETCORE_IPC_RADIO_BT_HCI_IPC=y` to `west build`, and copy `sysbuild/ipc_radio.conf` from `samples/ble_controls`, which lets its controller handle the library's longer packets and two phones.

On the console you'll see the device start. To see what the library is doing, add `CONFIG_DASHIO_LOG_LEVEL=3` (and `CONFIG_DASHIO_BLE_LOG_LEVEL=3`, `CONFIG_DASHIO_MQTT_LOG_LEVEL=3` and so on) to `prj.conf`.

## 4. Connect from the Dash app

In the Dash app, tap **+** to add a device and choose Bluetooth. Your board advertises as `DashIO_MyDevice` (`DashIO_` and the device type). Add it: the app downloads the layout and shows the knob and the dial. Turn the knob, and the dial follows.

| Adding a device over Bluetooth | The [ble_controls](../samples/ble_controls) sample |
|:---:|:---:|
| <img src="images/app-add-device.png" width="300" alt="The Dash app's BLE Devices list while scanning, showing BLE Controls - BLECtrl"> | <img src="images/ble_controls.png" width="250" alt="A knob, a dial showing 42, and a Zero button"> |

## 5. Design your own layout

The layout is a separate file because it's designed in the Dash app, not in C. The quickest way is to run a stand-in for your device on your computer with python-dashio, with the same controls and IDs as your firmware. Then arrange the controls in the app and export the layout. Each sample's `layout.py` does this:

```sh
cd modules/lib/dashio/samples/ble_controls
python layout.py --serve    # A stand-in on this computer, over TCP: add it in the Dash app
python layout.py            # Or write config_1.c64 straight from the Python
```

<img src="images/layout-edit.png" width="250" alt="The Dash app in edit mode, with a dial and a time graph, and Edit Device View and Add Control in the toolbar">

With one layout, the app sees when it changes: WHO carries a hash of it. **With two or three, raise their revision (`cfgRev`) every time you change one**, or the app keeps the one it has. [layouts.md](layouts.md) has the details: the prototype, generating layouts in Python, larger screens, and what the layout must agree on with your Kconfig.

## 6. Reach it from anywhere

To use the device away from Bluetooth range, connect it to the Dash server over WiFi and MQTT. Create an account at [www.dashio.io](https://dashio.io/account-create/), then add to `prj.conf`:

```KConfig
CONFIG_DASHIO_WIFI=y
CONFIG_DASHIO_MQTT=y
CONFIG_DASHIO_APP_SET_WIFI=y        # The app sets the WiFi network over BLE
CONFIG_DASHIO_APP_SET_DASH_LOGIN=y  # ...and the Dash server login
CONFIG_DASHIO_APP_SET_NAME=y        # ...and the device's name
CONFIG_DASHIO_BLE_SECURITY=y        # Encrypts those over BLE
```

The layout's `deviceSetup` must offer the same settings (`BLE,MQTT,NAME,WIFI,DASH`), or the app won't show them: see [layouts.md](layouts.md#what-a-layout-must-agree-on-with-your-firmware). Then, in the app, open the device's settings, enter the WiFi network and your Dash login. The device joins WiFi, connects to the Dash server, and stays connected, reconnecting by itself. [samples/mqtt_history](../samples/mqtt_history) does all of this, with a time graph.

<img src="images/wifi-login.png" width="250" alt="The device's provisioning screen in the Dash app: device name, WiFi network and password, and Dash username">

To reach the Dash server through an LTE modem instead of WiFi, see the `lte.conf` build in [samples/mqtt_history](../samples/mqtt_history/README.md#over-lte).

## Where next

- [controls.md](controls.md): every control, its functions, and what its handler receives.
- [api.md](api.md): handlers, the library's events (connections, network, clock), turning connections on and off, and reset.
- [configuration.md](configuration.md): Kconfig, and what each feature costs in RAM.
- [storage.md](storage.md): keeping time graph and event log history on the Dash server.
- [samples](../samples): Menus, the provisioning menu, MQTT and storage.

## When something's wrong

| Symptom | Likely cause |
|---|---|
| The app shows the device, but no controls | No layout: check that `config_1.c64` is next to `prj.conf` |
| The app shows an old layout | The app may be older than November 2026 (it doesn't read the hash), or, with several layouts, not read WHO's list of hashes yet. Without `CONFIG_DASHIO_LAYOUT_HASH`, `cfgRev` wasn't raised: raise it. Or delete the device in the app and add it again |
| A control does nothing | Its type or ID in the firmware differs from the layout's (IDs are case sensitive), or no handler is defined for it |
| A control shows no value until it's touched | It has no `dashio_init_*()` call, so the device has no state to report |
| The app doesn't offer WiFi or Dash login settings | The layout's `deviceSetup` doesn't list `WIFI` or `DASH` |
| No connection to the Dash server | Turn on `CONFIG_DASHIO_MQTT_LOG_LEVEL=3` and `CONFIG_DASHIO_NETWORK_LOG_LEVEL=3`; check the login in the app |
| The build runs out of RAM | See [configuration.md](configuration.md) for what each feature costs, and how to size it |
