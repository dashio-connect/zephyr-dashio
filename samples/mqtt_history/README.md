# MQTT with history

A temperature (simulated) on a dial and a time graph, which you can see from anywhere through the Dash server. The device gets its WiFi and Dash server login from the Dash app over Bluetooth, so nothing is built in. With `storage.conf`, the readings are also kept in flash and uploaded to the Dash server, so the time graph shows their history, even for times the app wasn't looking.

| File | |
|---|---|
| `src/main.c` | Reads the temperature every 30 s, sends it, and stores it; logs the library's events |
| `config_1.c64`, `layout.py` | The layout, and the python-dashio script that makes it |
| `prj.conf` | BLE, WiFi, MQTT, settings from the app, and BLE security for the credentials |
| `storage.conf` | Adds the storage manager |

## Build and run

It needs a board with WiFi and Bluetooth LE, e.g. an ESP32-S3:

```sh
west build -b esp32s3_devkitc/esp32s3/procpu modules/lib/dashio/samples/mqtt_history
west flash
```

Then, in the Dash app:

1. Add the device over Bluetooth. It advertises as `DashIO_TempLog`, and is named `Temperature`.
2. In its settings, enter your WiFi network, then your Dash server login (create an account at [dash.dashio.io](https://dashio.io/account-create/)).
3. The device joins WiFi, connects to the Dash server, and the server sets its clock. From then on you can see it from anywhere.

On an ESP32 with PSRAM, add `CONFIG_ESP_SPIRAM=y` (and your module's PSRAM settings): the library then keeps its large buffers, and the TLS heap, in PSRAM.

## Storing history

```sh
west build -b <board> modules/lib/dashio/samples/mqtt_history -- -DEXTRA_CONF_FILE=storage.conf
```

The storage manager keeps readings in a flash partition labelled `dsm_data_partition` in the board's devicetree, which most boards don't have. Add one in an overlay, from free space or by shrinking `storage_partition`. Each reading takes roughly 64 bytes, so 700 KB holds about 4 days of readings every 30 s. Values the Dash server already has are kept by the server, so the partition only needs to cover the time the device might be offline. Readings are only stored once the Dash server has set the clock. See [docs/storage.md](../../docs/storage.md).
