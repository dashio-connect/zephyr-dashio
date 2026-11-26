# Greenhouse

A greenhouse controller: it switches a heater, fan and grow lights from the temperature and humidity, and you monitor and adjust it from the Dash app, over Bluetooth or from anywhere through the Dash server. It's a complete application rather than a demonstration of one feature, and the Zephyr counterpart of python-dashio's `Examples/greenhouse`.

Without a sensor the greenhouse is simulated, so it runs on any board with WiFi and Bluetooth LE. With `hardware.overlay`, edited for your wiring, it reads a real sensor and switches real relays.

| File | |
|---|---|
| `src/main.c` | The controller: the control loop, alarms, event log, time graph, and the Dash app's messages |
| `src/io.c` | The sensor and relays from the devicetree, or the simulator |
| `src/simulator.c` | A greenhouse that warms, cools and dries in response to its outputs |
| `src/settings.c` | The settings, kept in flash; the lights times as the app sends them |
| `src/system_table.c` | The Device view's table: uptime, firmware, IP address, WiFi signal |
| `config_1.c64`, `config_2.c64`, `config_3.c64`, `layout.py` | The layouts for phones, fold-out phones and tablets, and the python-dashio script that makes them |
| `prj.conf` | BLE, WiFi, MQTT, settings from the app, BLE security, tables, the three layouts, and `CONFIG_DASHIO_DEBUG_LOG`: each sensor reading is in the app's debug log (the device's menu, Developer, View Log) |
| `storage.conf` | Adds the storage manager |
| `hardware.overlay` | A BME280 sensor and three relays |

## Build and run

```sh
west build -b esp32s3_devkitc/esp32s3/procpu modules/lib/dashio/samples/greenhouse
west flash
```

Then, in the Dash app:

1. Add the device over Bluetooth. It advertises as `DashIO_Greenhouse`.
2. In its settings, enter your WiFi network, then your Dash server login (create an account at [www.dashio.io](https://dashio.io/account-create/)).
3. The device joins WiFi, connects to the Dash server, and the server sets its clock. From then on you can reach it from anywhere, and the lights follow their schedule.

| Climate | Controls and the Device view | History |
|:---:|:---:|:---:|
| <img src="../../docs/images/greenhouse-climate.png" width="250" alt="Temperature and humidity dials, the target temperature knob with the temperature on its dial, and the status Auto: Heating"> | <img src="../../docs/images/greenhouse-controls.png" width="250" alt="The mode selector, the heater, fan and lights buttons, and the device table: uptime, firmware, sensor, IP address, WiFi signal and Dash server"> | <img src="../../docs/images/greenhouse-history.png" width="250" alt="The climate time graph over the last hour, temperature and target on the left axis and humidity on the right, and the event log's latest entry"> |

On an ESP32 with PSRAM, add `CONFIG_SOC_FAMILY_ESPRESSIF_SPIRAM=y` (and your module's PSRAM settings): the library then keeps its large buffers, and the TLS heap, in PSRAM. Without it the build uses about 89% of the ESP32-S3's internal RAM, and 94% with `storage.conf`.

## What it does

- **Auto mode:**
  - The heater holds the target temperature, turning on 0.5°C below it and off 0.5°C above it.
  - The fan vents the greenhouse when it's 3°C over the target or the humidity is over its maximum. The heater stays off while it does.
  - The lights follow their on and off times, once the Dash server has set the clock.
- **Manual mode:** the Heater, Fan and Lights buttons switch the outputs. In Auto mode a tap is refused: the button goes back, and the event log says why.
- **Alarms** for frost risk (below 4°C), overheating (above 35°C), very high humidity (above 95%) and a failed sensor. Each is sent once when it starts, and logged when it clears. Alarms reach the phone through the Dash server, even with the app closed.
- **A failed sensor** shows the dials as not available, and in Auto mode turns the heater and fan off.
- **Event log:** every change, whether automatic or from the app.
- **Climate graph:** temperature and target on the left axis, humidity on the right, a point a minute. The Dash server keeps the history.
- **Settings** (target, mode, maximum humidity, lights times) are saved in flash, so they survive a restart. The maximum humidity and lights times are in the app's provisioning menu (the device's settings), in a *Greenhouse Settings* menu. The maximum humidity slider's bar shows the current humidity against it.
- **Device view:** uptime, firmware version, the sensor, IP address, WiFi signal and the Dash server connection, every 30 s.

## What it shows

- **One thread owns the greenhouse.** The handlers for the app's messages, the library's events and the timers only post a command to the controller's message queue (`k_msgq`). The controller is the only code that touches the greenhouse's state, so there are no locks, and the handlers return straight away: they run on the library's connection manager thread, where a slow handler holds up every connection.
- **Saving settings without wearing the flash:** a change restarts a 5 s timer, and the settings are saved when it expires. Turning the target knob saves once, not for every step.
- **Settings of your own** beside the library's: `SETTINGS_STATIC_HANDLER_DEFINE` under `greenhouse/`. `dashio_init()` loads every setting, the library's and yours, and a factory reset from the app erases both.
- **Hardware from the devicetree:** the `ambient-temp0` alias for the sensor and the `heater`, `fan` and `grow-light` aliases for the relays, read with Zephyr's sensor and GPIO APIs. Each is optional.
- **Times from the app:** the lights times are Date/Time text boxes. The app sends a time with the phone's UTC offset, e.g. `16:30:00+1300`. The device keeps the offset and runs the schedule from the Dash server's UTC clock in that time zone. After a daylight saving change, set a time again to update the offset.
- **Layouts for each screen size:** `layout.py` writes `config_1.c64` (phones: four views), `config_2.c64` (fold-out phones) and `config_3.c64` (tablets), with the same controls placed differently. `prj.conf` turns on the second and third with `CONFIG_DASHIO_CFG_FILE_COLUMN_2` and `_3`. The library makes room for each control's state once, however many layouts it's in.
- **Fewer messages:** the controller sends every control on each 5 s tick, and the library only sends the ones that changed. Over MQTT, updates only go while an app is watching; time graph points, event log entries and alarms always go.
- **Events:** a zbus listener on `dashio_app_event_chan` logs the Dash server connection and renames. The event log's first entry, "Started", waits for the Dash server to set the clock: an entry sent before the server is connected reaches nobody, and has no time ([api.md](../../docs/api.md#controls)).
- **Tables**, alarms, event logs, a Knob with its dial, a Slider with its bar, and the provisioning menu.

## A real greenhouse

`hardware.overlay` adds a BME280 on I2C as `ambient-temp0`, and three relays on GPIOs as `heater`, `fan` and `grow-light`. Change the pins and the sensor for your board, then:

```sh
west build -b <board> modules/lib/dashio/samples/greenhouse -- -DEXTRA_DTC_OVERLAY_FILE=hardware.overlay
```

Any sensor with a Zephyr driver that gives `SENSOR_CHAN_AMBIENT_TEMP` and `SENSOR_CHAN_HUMIDITY` works: e.g. an SHT3x (`sensirion,sht3xd`) or a DHT22 (`aosong,dht`). Its driver is turned on by its devicetree node. Outputs you leave out are only logged.

## Storing history

```sh
west build -b <board> modules/lib/dashio/samples/greenhouse -- -DEXTRA_CONF_FILE=storage.conf
```

Without the storage manager the Dash server keeps what the device sends while it's connected (`dashio_storage_enable()`). With it, the climate graph and event log are also kept in flash and uploaded when the device reconnects, so the history has no gaps while it was offline. It needs a flash partition labelled `dsm_data_partition` in the board's devicetree, as `esp32s3_dash_device_mini` has: see [mqtt_history](../mqtt_history/README.md#storing-history) and [docs/storage.md](../../docs/storage.md). `storage.conf` sizes the storage manager for this sample's one graph of three lines.

## Changing the layout

Edit `layout.py`, raise `LAYOUT_REVISION`, and run it (`pip install dashio`) to write the three layouts. `python3 layout.py --serve` shows the phone layout from your computer over TCP, to try it in the Dash app before flashing anything.
