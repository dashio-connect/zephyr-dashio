# zephyr-dashio

A [Zephyr](https://zephyrproject.org) module that connects your device to the **Dash** IoT app, over Bluetooth LE, your local network (TCP), the Dash server (MQTT over WiFi, or an LTE modem) or a serial line. You declare controls in C (knobs, sliders, buttons, dials, text boxes, charts, tables, time graphs...), give them values, and handle what the app sends back. The app shows them in a layout you design in the app itself. There's no app or web code to write.

- Bluetooth LE, TCP, MQTT and serial, separately or together, with optional BLE session security. The Dash server over WiFi, or a SIMCom SIM7672 or Quectel EG800G LTE modem.
- Provisioning from the app: the device name, WiFi and Dash server login, and your own settings in the app's provisioning menu.
- History for time graphs, event logs and maps, kept in flash and uploaded to the Dash server.
- Firmware updates from the Dash app over any connection (Bluetooth LE, TCP or the Dash server), or fetched from the Dash server, with MCUboot.
- Events for your application (connections, network, clock, reboot), on zbus.
- No heap: static pools sized in Kconfig. On an ESP32 with PSRAM, large buffers go in PSRAM.

It's the Zephyr counterpart of [python-dashio](https://github.com/dashio-connect/python-dashio) and the Arduino DashIO libraries, and speaks the same protocol.

![A knob turned in the Dash app: the message goes through the library to the application's handler, and the dial update goes back out over BLE and through the Dash server](docs/images/how-it-works.gif)

## The Dash app

|                                                                                          Apple                                                                                           |                                                                                                    Android                                                                                                     |
| :--------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------: | :------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------: |
| [<img src=https://raw.githubusercontent.com/dashio-connect/python-dashio/master/Documents/download-on-the-app-store.svg width=200>](https://apps.apple.com/us/app/dash-iot/id1574116689) | [<img src=https://raw.githubusercontent.com/dashio-connect/python-dashio/master/Documents/Google_Play_Store_badge_EN.svg width=223>](https://play.google.com/store/apps/details?id=com.dashio.dashiodashboard) |

BLE and TCP are free. To reach your device from anywhere (MQTT), create an account on [www.dashio.io](https://dashio.io/account-create/). More at [dashio.io](https://dashio.io), and on [Discord](https://discord.gg/fqvhNV3GQB).

## Requirements

- Zephyr `main`, or nRF Connect SDK v3.4 (Zephyr 4.4). Tested on the ESP32-S3 and nRF5340/nRF52840.
- `gperf` on the build machine (`brew install gperf`, `apt install gperf`).
- For MQTT: network access (WiFi or Ethernet), or an LTE modem. For firmware updates: MCUboot's flash partitions. For the storage manager: a `dsm_data_partition`.

Add the module to your `west.yml`:

```yaml
manifest:
  projects:
    - name: zephyr-dashio
      url: https://github.com/dashio-connect/zephyr-dashio
      revision: main
      path: modules/lib/dashio
```

then `west update`. The LTE modem drivers aren't open source: they're a separate module,
zephyr-dashio-modem, available from DashIO for devices that use its modems. Add it to the manifest
too to build with LTE. `main` is the latest. To stay on a release, use its tag instead, e.g. `revision: v0.42.4`: [CHANGELOG.md](CHANGELOG.md) lists what each one changed.

## Quick start

A knob that moves a dial, over BLE. This is [samples/ble_controls](samples/ble_controls).

`prj.conf`:

```KConfig
CONFIG_DASHIO=y
CONFIG_DASHIO_BLE=y
CONFIG_LOG=y
```

`src/main.c`:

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
	dashio_init("BLECtrl", "BLE Controls"); /* Device type, and its name until the app renames it */

	dashio_init_knob("KNB", 0);
	dashio_init_dial("DIAL", 0);
	return 0;
}
```

And a layout, `config_1.c64`, next to `prj.conf`, which tells the app where to show the knob and the dial. The sample's `layout.py` makes one; see [Layouts](docs/layouts.md).

Build and flash, then add the device in the Dash app: it advertises over Bluetooth as `DashIO_BLECtrl`.

<img src="docs/images/ble_controls.png" width="250" alt="The ble_controls sample in the Dash app: a knob, a dial showing the knob's value, and a Zero button">

## How you develop with it

1. **Prototype** the device on your computer with python-dashio: the same controls and IDs, running over TCP. Nothing to flash yet.
2. **Design the layout** in the Dash app against the prototype, and export it. Or generate it in Python.
3. **Write the firmware**: create the controls with the same types and IDs, give them values, and define their handlers.
4. **Add the layout** as `config_1.c64` (and `config_2`, `config_3` for larger screens), build and flash.
5. **Change the layout** later and reflash: the app fetches the new one (with two or three layouts, once the app reads WHO's list of layout hashes: [dash#54](https://github.com/dashio-connect/dash/issues/54)).

[docs/layouts.md](docs/layouts.md) covers each step.

## Documentation

|                                            |                                                                            |
| ------------------------------------------ | -------------------------------------------------------------------------- |
| [Getting started](docs/getting-started.md) | From an empty application to a phone controlling your board                |
| [Layouts](docs/layouts.md)                 | Designing, generating and adding layouts; Menus and the provisioning menu  |
| [Controls](docs/controls.md)               | Every control: its functions, and what its handler receives                |
| [Application API](docs/api.md)             | Starting, handlers, events, turning connections on and off, reset          |
| [Configuration](docs/configuration.md)     | Kconfig by feature, and what each feature costs in RAM                     |
| [Storing history](docs/storage.md)         | Time graph and event log history on the Dash server                        |
| [Security](docs/security.md)               | S1 and S2 session security over BLE and TCP                                |
| [NFC](docs/nfc.md)                         | A phone held to the device opens it in the app, with a key for the handshake |
| [Certificates](docs/certificates.md)       | Logging in to the Dash server with the device's own certificate            |
| [Installations](docs/installations.md)     | A device filling a role in a business's installation                        |
| [Tasks](docs/tasks.md)                     | Logic the Dash app sends the device, run on a control's messages or a schedule |
| [Firmware updates](docs/ota.md)            | Updating a device's firmware from the Dash app, and making the update file |
| [The device's screen](docs/display.md)     | The layout on the device's own screen, drawn as the Dash app draws it (work in progress) |
| [Samples](samples)                         | Small applications that build, to start from                               |

### For Claude Code users

[skills/zephyr-dashio](skills/zephyr-dashio) is a Claude Code skill that teaches Claude how to use this library: copy or link it into your application's `.claude/skills/` directory.

## Working on the library

Contributions are welcome: [CONTRIBUTING.md](CONTRIBUTING.md) says how to report a bug and send a change (commits are signed off, as in Zephyr). [CLAUDE.md](CLAUDE.md) describes the code and how to build and test it. Report security problems privately, as [SECURITY.md](SECURITY.md) describes. Everyone taking part follows the [code of conduct](CODE_OF_CONDUCT.md).

## License

Apache-2.0
