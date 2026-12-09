# 1-Wire temperatures

The 1-Wire sensor board's temperature sensors on the Dash server, for running the board for days and seeing how it does. It runs on a Dash Device Mini with the 1-Wire sensor board (the `dash_onewire` shield in dashio-boards): two DS2482-100 1-Wire masters, `w1-0` on J1 and `w1-1` on J3.

Every 30 s the device searches both buses, then reads each DS1820, DS18S20 and DS18B20 found so far, by its ROM. The table shows every reading. Each sensor has a line on a time graph, with one reading every storage interval: sent live, and kept in flash and uploaded to the Dash server, so the history has no gaps while the WiFi or the server is down. A table counts each sensor's good and bad reads and each bus's searches, and an event log records when each run of failures began and ended.

Apart from the WiFi network and the Dash login, the app sets one thing: **Store every** (1, 5, 10, 15, 30 or 60 min, 1 min to start with), under the time graph. It's saved in flash (`onewire/store`). A new interval puts the next reading on the graph, then one every interval from there.

| File | |
|---|---|
| `src/main.c` | Searches the buses, reads the sensors (with the strong pull-up for parasite power), sends and stores the readings, keeps the counts, saves the slots and the storage interval in flash |
| `config_1.c64`, `layout.py` | The layout, and the python-dashio script that makes it |
| `Kconfig` | `CONFIG_APP_READ_INTERVAL`: the seconds between readings, 30 to start with |
| `prj.conf` | BLE, WiFi, MQTT, the WiFi and Dash login from the app, the debug log, the storage manager, the table, the 1-Wire drivers, PSRAM |

## Build and run

From the top of your west workspace:

```sh
west build --sysbuild -b esp32s3_dash_device_mini/esp32s3/procpu modules/lib/dashio/samples/onewire
west flash
```

`CMakeLists.txt` adds the `dash_onewire` shield. Then, in the Dash app:

1. Press the Mini's BLE button: Bluetooth is off until you do (`CONFIG_DASHIO_BLE_BUTTON_DEFAULT_ON`). Add the device over Bluetooth. It advertises as `DashIO_OneWire` and is named `1-Wire Sensors`.
2. In its settings, enter your WiFi network, then your Dash server login.
3. The device joins WiFi and connects to the Dash server, which sets its clock. Readings are stored from then on.

## The sensors' slots

A sensor takes the first free slot, T1 to T8, when it's first found, and keeps it. The slots are saved in flash (`onewire/slots`), so each sensor keeps its own line and history across restarts, and a sensor moved to the other bus keeps its slot too. A slot's line is named after its sensor's bus and ROM (`w1-1 28acb26a10000032`), as on the console. The Dash server takes the names when the device starts, so a sensor found since then shows its slot's name (`T3`) there until the next restart. A ninth sensor gets no slot, and the console says so. A factory reset (hold the BLE button for 10 s) frees the slots.

Each reading reads a sensor by its ROM, whether or not that bus's search found it. A search failing and a read failing are counted separately.

## What it shows

| Control | | |
|---|---|---|
| Temperatures (`TG1`) | Time graph | A line for each slot, a reading every storage interval |
| Store every (`STORE`) | Selector | How often a reading goes on the time graph |
| Reads (`SENSORS`) | Table | Uptime. For each bus: the devices the last search found, good and failed searches, and `ok` or its last error. For each sensor: the latest reading, good and bad reads, and `VDD`, `parasite` or its last error |
| Events (`EVENTS`) | Event log | A new sensor; the first failure of a run, and the reading after it; a change between VDD and parasite power; a change in the number of devices a search finds; the Dash server back after a disconnection, and how long it was away |

The errors are negative errno values:

| Error | |
|---|---|
| -19 (`ENODEV`) | No presence pulse: nothing answered the reset, or the Match ROM |
| -74 (`EBADMSG`) | The scratchpad's CRC was wrong |
| -11 (`EAGAIN`) | The power-on value (85 °C): the sensor reset during the conversion. A floating VDD does this. A real 85 °C reads the same |
| -5 (`EIO`) | The DS2482 didn't answer on I2C |
| On a bus, any other | The DS2482 didn't start: the driver's error |

The console has each reading, and each failure with its error. So does the app's debug log (the device's menu, Developer, View Log), with the library's events: connections, the clock, uploads. Like the time graph's live points, it only goes to connections there are at the time.

## Notes

- A parasite-powered sensor converts with the DS2482's strong pull-up (SPU), so the sensors are read here, not with Zephyr's `ds18b20` driver, which doesn't use it. After each conversion the code writes SPU 0 itself: Zephyr's DS2484 driver keeps its own copy of SPU and writes it back before the next Match ROM, and that reset then misses the presence pulse.
- A DS2482 that fails to start at boot is tried again at each reading, after freeing the I2C bus (`i2c_recover_bus()`, in case a chip holds SDA low), with `device_init()`; the event log has the failure and the start. One failed after the flash tool reset the ESP32, and stayed down until the next reset before this. Restarting a device that failed needs Zephyr `main`.
- The sensors on a bus convert together (Skip ROM, Convert T), and both buses at once, so a reading takes about 1 s however many sensors there are, and their values are from the same moment. A bus with any other kind of 1-Wire device converts one sensor at a time (750 ms each), as Skip ROM would send them the command too. If any sensor on a bus is parasite powered (Read Power Supply after Skip ROM), the strong pull-up carries them all. On the bench, two parasite DS18B20s held DQ at 3.28 V (3.34 V idle), about 35 mV a sensor; they need 3.0 V, so up to about ten on a bus with short leads. Sensors on the 5 V supply don't load it.
- The storage manager needs about 22 KB of RAM, so `prj.conf` turns on the Mini's PSRAM.
