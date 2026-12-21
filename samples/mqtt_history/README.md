# MQTT with history: a temperature logger

A temperature logger (the sensor is simulated): a dial and a time graph, which you can see from anywhere through the Dash server, and an alarm when it's too hot. The device gets its WiFi and Dash server login from the Dash app over Bluetooth, so nothing is built in.

With `storage.conf` it's a logger that connects now and then. The readings are kept in flash, and every 10 minutes the logger connects to the Dash server, which takes the readings stored since the last time, then disconnects. The time graph shows their history, even for times the app wasn't looking. Settings changed in the app while the logger is offline wait on the Dash server until it next connects ([store and forward](#store-and-forward)).

| File | |
|---|---|
| `src/main.c` | Reads the temperature, sends it and stores it; the alarm; connects to the Dash server on its schedule; the settings from the app, saved in flash |
| `config_1.c64`, `layout.py` | The layout, and the python-dashio script that makes it and the other builds' |
| `layouts/` | The other builds' layouts: the same controls, offering the app those builds' connections and settings |
| `Kconfig` | Chooses the build's layout directory (`CONFIG_DASHIO_LAYOUT_DIR`) from its connections |
| `prj.conf` | BLE, WiFi, MQTT, settings from the app, BLE security for the credentials, Bluetooth only after a press of the board's BLE button, and `CONFIG_DASHIO_DEBUG_LOG` with `_DEBUG_EVENTS`: each reading and each of the library's events is in the app's debug log (the device's menu, Developer, View Log) |
| `storage.conf` | Adds the storage manager: the logger connects now and then |
| `lte.conf` | The Dash server over an LTE modem instead of WiFi |
| `wifi_lte.conf` | The Dash server over WiFi or an LTE modem, one at a time |
| `tcp.conf` | Adds TCP, so the Dash app on the same network connects directly |
| `boards/teensy41.*` | A Teensy 4.1: the Dash server over Ethernet, TCP for the app, the console on USB, and flash partitions |
| `boards/rpi_pico2_rp2350a_m33_0_w.*` | A Raspberry Pi Pico 2 W: WiFi without Bluetooth, TCP for the app, the console and shell on USB, and flash partitions |

## Build and run

It needs a board with WiFi and Bluetooth LE, e.g. an ESP32-S3:

```sh
west build -b esp32s3_devkitc/esp32s3/procpu modules/lib/dashio/samples/mqtt_history
west flash
```

Then, in the Dash app:

1. Add the device over Bluetooth. It advertises as `DashIO_TempLog`, and is named `Temperature`. On a board with a BLE button (a `ble-sw` alias in its devicetree, e.g. `modbus_gateway_din`), Bluetooth is off until you press it, then on for 30 s, and for as long as a phone stays connected (`CONFIG_DASHIO_BLE_BUTTON_DEFAULT_ON`). Holding the button for 10 s does a factory reset. Boards without one keep Bluetooth on.
2. In its settings, enter your WiFi network, then your Dash server login (create an account at [www.dashio.io](https://dashio.io/account-create/)).
3. The device joins WiFi, connects to the Dash server, and the server sets its clock. From then on you can see it from anywhere.

## The logger's settings

| Control | | |
|---|---|---|
| Now (`TEMP`) | Dial | The latest reading |
| Alarm above (`ALARM`) | Knob | The level for a "Too hot" alarm, sent through the Dash server as a notification. It's sent again once the temperature has been 1 °C below the level. An alarm while the logger is off the server makes it connect at once to send it |
| Log every (`LOGRATE`) | Selector | 10 s to 15 min, 30 s to start with |
| Connect every (`UPLOAD`) | Selector | With `storage.conf`: Always (stays connected), 5 min to 6 hours, 10 min to start with. Without the storage manager the logger has nowhere to keep readings, so it stays connected |
| History (`TG1`) | Time graph | The readings, from the Dash server |

The settings are kept in flash (`templog/settings`), so they survive a restart; a factory reset returns them to the defaults.

## Connecting now and then

With `storage.conf`, `main.c` turns the Dash server connection on (`dashio_mqtt_enable()`, or `dashio_lte_enable()` in the LTE builds) at startup and every "Connect every". On connecting, the device says ONLINE and WHO, sends its controls' states, and the server sets the clock; the storage manager then uploads the readings stored since the last connection. `DASHIO_APP_EVT_STORE_UPLOAD_ENDED` says when that's done, and `DASHIO_APP_EVT_SAF_ENDED` when the settings changed while it was offline have arrived ([store and forward](#store-and-forward)); after both, `main.c` turns the connection off again, saying OFFLINE first. A connection that hasn't finished in 5 minutes (no network, a wrong login) is given up until the next time. [docs/storage.md](../../docs/storage.md#a-connection-thats-only-on-now-and-then) has the pattern.

A connection lasts a few seconds, so a Dash app open on the logger sees it come online and go again. To look at it live, set Connect every to Always, or connect over Bluetooth. Fetch a new layout over Bluetooth too: one asked for through the server may not arrive before the logger has gone.

## Store and forward

The layouts offer `SAF` in their `deviceSetup`, so the Dash app can change the logger's settings while it's offline (turn on "Dash Store & Forward" in the device's settings, and the account's "Message Store & Forward" switch for the device). The Dash server keeps the change until the logger next connects, and sends it straight after the logger's WHO, then `SAF END`; the handler takes it as it would a change from the app, and the logger's reply updates the server's copy. Meanwhile the app shows the change as pending, and the logger's last reported value: the Alarm above knob's dial (Dial Mode "Store & Forward", set in `layout.py`) is the logger's level, the knob the one you set. The server also keeps the controls' last states, so the app shows them while the logger is offline. See [docs/api.md](../../docs/api.md#store-and-forward).

| The device's settings (step 2) | The logger: its settings and history |
|:---:|:---:|
| <img src="../../docs/images/wifi-login.png" width="250" alt="The provisioning screen: device name, WiFi network and password, and Dash username"> | <img src="../../docs/images/timegraph-history.png" width="250" alt="The logger in the Dash app: a temperature dial, the Alarm above knob, the Log every and Connect every selectors, and a time graph of the last hour's readings"> |

On an ESP32 with PSRAM, add `CONFIG_SOC_FAMILY_ESPRESSIF_SPIRAM=y` (and your module's PSRAM settings): the library then keeps its large buffers, and the TLS heap, in PSRAM.

## Over LTE

With `lte.conf`, the device reaches the Dash server through an LTE modem (SIMCom SIM7672 or Quectel EG800G) instead of WiFi, on a board with the modem's UART named by the `dashio,modem-uart` chosen node (or, without one, labelled `uart0`) and its power and ID lines on an `lte_io` GPIO expander, e.g. `modbus_gateway_din`. On an nRF54 use the chosen node, e.g. `chosen { dashio,modem-uart = &uart21; };`: the SoC's checks refuse a `uart0` label, since it has no UART0. The modem drivers are the zephyr-dashio-modem module, from DashIO, which the west manifest needs as well as zephyr-dashio (see the [README](../../README.md#requirements)):

```sh
west build --sysbuild -b modbus_gateway_din/esp32s3/procpu modules/lib/dashio/samples/mqtt_history -- \
  -DSB_CONFIG_BOOTLOADER_MCUBOOT=y -DEXTRA_CONF_FILE=lte.conf
west flash
```

(The board builds MCUboot without its GPIO expander's driver, which needs threads MCUboot doesn't have. With an older dashio-boards, add `-Dmcuboot_CONFIG_GPIO_PI4IOE5V6408=n`.) `lte.conf` chooses the SIM7672: change it for the EG800G, or to `CONFIG_DASHIO_MODEM_AUTODETECT` for either on a board with module ID pins. A modem that isn't the one chosen stays off, and the sample logs `LTE can't run: -19`. Set the Dash login from the app over Bluetooth as above. The modem takes a minute or so to register, then connects to the Dash server itself. The app can set the LTE APN and network (PLMN); by default the modem chooses. For that, `lte.conf` turns on `CONFIG_DASHIO_APP_SET_LTE`, and the sample's `Kconfig` chooses `layouts/lte`, whose layout offers `PLMN,APN` instead of `WIFI` in its `deviceSetup`.

With `wifi_lte.conf` instead, the build has both: WiFi is on at startup, and the application switches with `dashio_mqtt_enable(false)` then `dashio_lte_enable(true)` (only one Dash server connection is on at a time). Both together need PSRAM on the ESP32-S3: add `CONFIG_SOC_FAMILY_ESPRESSIF_SPIRAM=y`. Its layout, in `layouts/wifi_lte`, offers the WiFi and LTE settings.

Add `tcp.conf` to a WiFi build (`-DEXTRA_CONF_FILE=tcp.conf`, or `"wifi_lte.conf;tcp.conf"`) for TCP as well: the Dash app finds the device on the local network and connects to it directly. The layout then offers `TCP` too (`layouts/wifi_tcp`, `layouts/wifi_lte_tcp`), so the app makes the TCP connection itself. Each build's layout directory comes from the sample's `Kconfig`, so the layout always matches the connections built in; `layout.py` makes them all.

## Over Ethernet (Teensy 4.1)

On a Teensy 4.1 with its Ethernet kit, the build reaches the Dash server over Ethernet. The board has no radio, so the files in `boards/` turn BLE and WiFi off and TCP on: the Dash app finds the device on the local network, and you enter the Dash login there. They also put the console on the Teensy's USB port and add the flash partitions for settings and history (below the top 256 KB of flash, which the Teensy keeps for itself).

```sh
west build -b teensy41 modules/lib/dashio/samples/mqtt_history
teensy_loader_cli --mcu=TEENSY41 -w build/zephyr/zephyr.hex
```

Press the Teensy's program button when the loader waits for it. Its layout, in `layouts/ethernet`, offers `TCP` instead of `BLE` and `WIFI`.

## Over WiFi without Bluetooth (Raspberry Pi Pico 2 W)

A Raspberry Pi Pico 2 W has WiFi, but Zephyr has no Bluetooth for it: its CYW43439 needs a UART for Bluetooth that the board doesn't wire up. So the files in `boards/` turn BLE off and TCP on, and the Dash app finds the device on the local network. They also put the console and the shell on the Pico's USB port, and add the flash partitions for settings and history. They choose Zephyr's native AIROC driver (`CONFIG_WIFI_AIROC_NATIVE`), which turns the chip's power save off. The default driver leaves it on, and then other hosts on the network can't find the device, so neither can the app. Set `CONFIG_WIFI_AIROC_NATIVE_COUNTRY` to the country the device is used in.

```sh
west build -b rpi_pico2/rp2350a/m33_0/w modules/lib/dashio/samples/mqtt_history -- -DEXTRA_CONF_FILE=storage.conf
picotool load -x build/zephyr/zephyr.uf2
```

Hold the Pico's BOOTSEL button as you plug it in, for `picotool` (or copy `zephyr.uf2` to the `RP2350` drive it shows). With no Bluetooth, the first WiFi connection comes from the shell on the USB console:

```
wifi connect -s <ssid> -k 1 -p <password>
```

Then the app finds the device over TCP: enter the WiFi and Dash logins there, which the device stores and uses from then on. Its layout, in `layouts/wifi_tcp_no_ble`, offers `TCP` and `WIFI` without `BLE`.

## Storing history

```sh
west build -b <board> modules/lib/dashio/samples/mqtt_history -- -DEXTRA_CONF_FILE=storage.conf
```

The storage manager keeps readings in a flash partition labelled `dsm_data_partition` in the board's devicetree, which most boards don't have. Add one in an overlay, from free space or by shrinking `storage_partition`. Each reading takes 20 bytes, so 700 KB holds about 12 days of readings every 30 s. Values the Dash server already has are kept by the server, so the partition only needs to cover the time the device might be offline. Readings are only stored once the Dash server has set the clock. See [docs/storage.md](../../docs/storage.md).
