# MQTT with history

A temperature (simulated) on a dial and a time graph, which you can see from anywhere through the Dash server. The device gets its WiFi and Dash server login from the Dash app over Bluetooth, so nothing is built in. With `storage.conf`, the readings are also kept in flash and uploaded to the Dash server, so the time graph shows their history, even for times the app wasn't looking.

| File | |
|---|---|
| `src/main.c` | Reads the temperature every 30 s, sends it, and stores it; logs the library's events |
| `config_1.c64`, `layout.py` | The layout, and the python-dashio script that makes it and the other builds' |
| `layouts/` | The LTE and Ethernet builds' layouts: the same controls, offering the app those builds' settings |
| `prj.conf` | BLE, WiFi, MQTT, settings from the app, BLE security for the credentials, and `CONFIG_DASHIO_DEBUG_LOG`: each reading is in the app's debug log (the device's menu, Developer, View Log) |
| `storage.conf` | Adds the storage manager |
| `lte.conf` | The Dash server over an LTE modem instead of WiFi |
| `wifi_lte.conf` | The Dash server over WiFi or an LTE modem, one at a time |
| `boards/teensy41.*` | A Teensy 4.1: the Dash server over Ethernet, TCP for the app, the console on USB, and flash partitions |

## Build and run

It needs a board with WiFi and Bluetooth LE, e.g. an ESP32-S3:

```sh
west build -b esp32s3_devkitc/esp32s3/procpu modules/lib/dashio/samples/mqtt_history
west flash
```

Then, in the Dash app:

1. Add the device over Bluetooth. It advertises as `DashIO_TempLog`, and is named `Temperature`.
2. In its settings, enter your WiFi network, then your Dash server login (create an account at [www.dashio.io](https://dashio.io/account-create/)).
3. The device joins WiFi, connects to the Dash server, and the server sets its clock. From then on you can see it from anywhere.

| The device's settings (step 2) | The temperature and its history |
|:---:|:---:|
| <img src="../../docs/images/wifi-login.png" width="250" alt="The provisioning screen: device name, WiFi network and password, and Dash username"> | <img src="../../docs/images/timegraph-history.png" width="250" alt="A temperature dial, and a time graph with the last half hour of readings"> |

On an ESP32 with PSRAM, add `CONFIG_ESP_SPIRAM=y` (and your module's PSRAM settings): the library then keeps its large buffers, and the TLS heap, in PSRAM.

## Over LTE

With `lte.conf`, the device reaches the Dash server through an LTE modem (SIMCom SIM7672 or Quectel EG800G) instead of WiFi, on a board with the modem on `uart0` and its power and ID lines on an `lte_io` GPIO expander, e.g. `modbus_gateway_din`:

```sh
west build --sysbuild -b modbus_gateway_din/esp32s3/procpu modules/lib/dashio/samples/mqtt_history -- \
  -DSB_CONFIG_BOOTLOADER_MCUBOOT=y -Dmcuboot_CONFIG_GPIO_PI4IOE5V6408=n -DEXTRA_CONF_FILE=lte.conf
west flash
```

(MCUboot can't use that board's GPIO expander driver, hence `CONFIG_GPIO_PI4IOE5V6408=n` for it.) `lte.conf` chooses the SIM7672: change it for the EG800G, or to `CONFIG_DASHIO_MODEM_AUTODETECT` for either on a board with module ID pins. A modem that isn't the one chosen stays off, and the sample logs `LTE can't run: -19`. Set the Dash login from the app over Bluetooth as above. The modem takes a minute or so to register, then connects to the Dash server itself. The app can set the LTE APN and network (PLMN); by default the modem chooses. For that, `lte.conf` turns on `CONFIG_DASHIO_APP_SET_LTE` and sets `CONFIG_DASHIO_LAYOUT_DIR` to `layouts/lte`, whose layout offers `PLMN,APN` instead of `WIFI` in its `deviceSetup`.

With `wifi_lte.conf` instead, the build has both: WiFi is on at startup, and the application switches with `dashio_mqtt_enable(false)` then `dashio_lte_enable(true)` (only one Dash server connection is on at a time). Both together need PSRAM on the ESP32-S3: add `CONFIG_ESP_SPIRAM=y`. Its layout, in `layouts/wifi_lte`, offers the WiFi and LTE settings.

## Over Ethernet (Teensy 4.1)

On a Teensy 4.1 with its Ethernet kit, the build reaches the Dash server over Ethernet. The board has no radio, so the files in `boards/` turn BLE and WiFi off and TCP on: the Dash app finds the device on the local network, and you enter the Dash login there. They also put the console on the Teensy's USB port and add the flash partitions for settings and history (below the top 256 KB of flash, which the Teensy keeps for itself).

```sh
west build -b teensy41 modules/lib/dashio/samples/mqtt_history
teensy_loader_cli --mcu=TEENSY41 -w build/zephyr/zephyr.hex
```

Press the Teensy's program button when the loader waits for it. Its layout, in `layouts/ethernet`, offers `TCP` instead of `BLE` and `WIFI`. Without a network, TCP logs `Failed to bind` every 5 s.

## Storing history

```sh
west build -b <board> modules/lib/dashio/samples/mqtt_history -- -DEXTRA_CONF_FILE=storage.conf
```

The storage manager keeps readings in a flash partition labelled `dsm_data_partition` in the board's devicetree, which most boards don't have. Add one in an overlay, from free space or by shrinking `storage_partition`. Each reading takes roughly 64 bytes, so 700 KB holds about 4 days of readings every 30 s. Values the Dash server already has are kept by the server, so the partition only needs to cover the time the device might be offline. Readings are only stored once the Dash server has set the clock. See [docs/storage.md](../../docs/storage.md).
