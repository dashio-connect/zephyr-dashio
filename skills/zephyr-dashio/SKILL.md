---
name: zephyr-dashio
description: Write Zephyr firmware that uses the zephyr-dashio library to connect a device to the Dash IoT app over BLE, TCP, MQTT or a serial line. Use when adding DashIO controls (knobs, sliders, buttons, dials, text boxes, time graphs, charts, tables, event logs, maps, audio visual displays, alarms), handlers, layouts (config_N.c64), Menus or the provisioning menu, WiFi/MQTT provisioning, the storage manager, or DashIO Kconfig options to a Zephyr application, or when debugging why the Dash app doesn't show or control a device.
---

# Using zephyr-dashio

zephyr-dashio is a Zephyr module (usually at `modules/lib/dashio` in the west workspace; `west list zephyr-dashio` finds it). The app creates controls in C, gives them values and handles what the Dash app sends. A separate **layout** file tells the app where to show them. Its full documentation is in the module's `docs/` directory, and working examples are in `samples/`. Read the relevant doc before writing unfamiliar code:

| Doc | For |
|---|---|
| `docs/getting-started.md` | A new application, step by step; troubleshooting table |
| `docs/controls.md` | Every control's functions and handler values |
| `docs/api.md` | `dashio_init()`, handlers, events (zbus), connections on/off, reset |
| `docs/layouts.md` | Making `config_N.c64` with python-dashio; `deviceSetup`; Menus and PROV |
| `docs/configuration.md` | Kconfig by feature, sizing, RAM costs |
| `docs/storage.md` | Time graph and event log history on the Dash server |
| `docs/security.md` | BLE and TCP security S1/S2 |
| `docs/certificates.md` | The device's own certificate for the Dash server (`CONFIG_DASHIO_CERT`) |
| `docs/tasks.md` | Logic the Dash app sends the device (`CONFIG_DASHIO_TASKS`); `DASHIO_TASK_CALL_DEFINE()` gives tasks a firmware function |

The public header is `include/dashio.h`, the ground truth for signatures.

## The shape of an application

```c
#include <zephyr/kernel.h>
#include <dashio.h>

static void knob_handler(const dashio_rx_msg_t *msg)
{
	float value = msg->control_data.rx_float_value;

	dashio_send_knob("KNB", value); /* Echo the new state back */
	dashio_send_dial("DIAL", value);
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_KNOB, "KNB", knob_handler);

int main(void)
{
	dashio_init("MyDevice", "My Device"); /* Device type (same for every unit), and name */

	dashio_init_knob("KNB", 0);           /* Every control gets an initial state */
	dashio_init_dial("DIAL", 0);
	return 0;
}
```

`prj.conf` needs at least `CONFIG_DASHIO=y` and `CONFIG_DASHIO_BLE=y`. `config_1.c64` goes next to `prj.conf`.

## Rules that matter

- **IDs and types must match the layout exactly.** A control is `(type, ID)`; IDs are case sensitive, up to 8 characters: a longer one in a layout fails the build, and a send with one returns `-EINVAL`. `dashio_send_knob("KNB", ...)` is the Knob `KNB` in `config_1.c64`. If a control does nothing in the app, check this first.
- `dashio_init()` takes up to a couple of seconds (an LTE modem's power-on, mostly sleeping) and keeps the CPU busy for about 0.1 s (settings, the Bluetooth controller). Call it before starting time-critical threads, or give those a higher priority than `main`. Keep `CONFIG_NVS_LOOKUP_CACHE` on (the library's default): without it every settings read scans the whole store, and startup is busy for over a second.
- **`dashio_init_*()` every control at startup.** The library keeps each control's state and replies to the app's STATUS with them all; a control without a state shows nothing. `dashio_send_*()` sets the state and sends it to every connection.
- **Echo changes back from handlers** with `dashio_send_*()`, so every connected app shows the new state.
- **Handlers run on the library's connection manager thread.** Don't block or sleep in them; hand long work to a work queue or thread. `msg` and its strings (`msg->control_data.text`, `msg->control_id`) are only valid during the call: copy them.
- Handler values: `rx_float_value` for Knob and Slider; `rx_int_value` for Selector (position from 0, check its range); `text` for TextBox and ColorPicker (`#rrggbb`); a Button has none. `msg->control_id` says which control, so one handler can serve several (a `DASHIO_HANDLER_DEFINE()` for each ID, an ID of `NULL` for every control of a type, or `DASHIO_DEFAULT_HANDLER_DEFINE()`). Handlers are defined at file scope, not registered at runtime.
- Two-part controls have separate states under one ID: Knob (`dashio_send_knob` + `dashio_send_knob_dial`), Slider (`dashio_send_slider` + `dashio_send_single_bar`), TextBox (`dashio_send_text_box` + `dashio_send_text_box_caption`). Values go to 5 significant digits (6 in tables), as python-dashio sends them: `7`, `42.5`, `0.75`. State slots are sized at build time from the controls in the layouts, so sending to a control that isn't in a layout fails (`-ENOMEM`, "No room for X's state") unless `CONFIG_DASHIO_EXTRA_STATES` / `_EXTRA_LONG_STATES` add room.
- `dashio_send_*()` with an unchanged state sends nothing (`CONFIG_DASHIO_SKIP_UNCHANGED_STATES`), so sending everything from a timer is cheap. After the app changes a control, the next send always goes, so a handler can refuse a change by sending the old value.
- Text box functions take `char *`, not `const char *`: pass a buffer.
- **Text sent to the app must be ASCII.** The Dash apps currently drop non-ASCII bytes (`21.5°C` shows as `21.5C`). This applies to text boxes, captions, titles, Direction text, event logs, alarms and tables. The library passes UTF-8 through unchanged, so write `deg C`, not `°C`.
- Sends return a negative error rather than blocking for long (they wait up to 500 ms for a buffer). Don't call them in a tight loop.
- Through the Dash server (MQTT or LTE), control updates are only sent while a Dash app is watching (its CONNECT within `CONFIG_DASHIO_MQTT_APP_TIMEOUT`, 120 s); time graphs, event logs, map points, alarms and replies always go, and with `SAF` in `deviceSetup` the states the server keeps. `dashio_server_app_active()` and the `DASHIO_APP_EVT_SERVER_APP_ACTIVE`/`_INACTIVE` events tell the application, e.g. to skip slow readings nobody sees. So a device that "stops publishing" with the app closed is working as designed.
- Firmware updates from the app: `CONFIG_DASHIO_DATA_OTA`, MCUboot (`--sysbuild`, your own signing key), `CONFIG_DASHIO_OTA_MANUFACTURER_ID`/`_MODEL_ID`, `OTA` in `deviceSetup`, and a newer `VERSION` for each release. `scripts/dashio_ota_image.py <build dir>` makes the file the app sends (`application_<version>,<manufacturer>,<model>.bin`). While one downloads, broadcasts are held back (`dashio_ota_in_progress()`, a state send returns `-EBUSY`). See `docs/ota.md`.
- Time graph points (`dashio_send_time_graph_line()` etc.) are only sent once the clock is set: the Dash server sets it on connecting, the Dash app can set it, a board RTC keeps it (`CONFIG_DASHIO_RTC`), or set it with `dashio_clock_set()`; `dashio_clock_valid()` says whether it's set, and `DASHIO_APP_EVT_CLOCK_SET` when it is.
- `dashio_init()`'s name is the default: the app can rename the device (`CONFIG_DASHIO_APP_SET_NAME`), and a name of `?` goes back to the default. `%s` in it becomes the device ID (`"Station %s"`), so units are told apart. Read the current name with `dashio_device_name(buf, sizeof(buf))`, e.g. on `DASHIO_APP_EVT_DEVICE_NAME_SET`. The saved name is forgotten when firmware with a different `device_type` starts; other settings are kept.
- Tables and charts are structures the app declares (`static dashio_table_control_t t;`), set up with `dashio_table_*()` / `dashio_chart_*()`, and sent with `dashio_send_table()` / `dashio_send_chart()`. They need `CONFIG_DASHIO_TABLE` / `CONFIG_DASHIO_CHART`. With `SAF` in `deviceSetup`, the Dash server keeps tables row by row, so `dashio_send_table()` always reaches it.
- Debug output to the phone: with `CONFIG_DASHIO_DEBUG_LOG`, `dashio_send_debug_log(color, fmt, ...)` sends a line to `DASH_DBG`, a TextBox the Dash app gives every device (not in the layout): device menu (top right), Developer (bottom right), View Log. Sent live, not kept; a no-op without the option. Not from ISRs or zbus listeners (it can wait for a buffer).
- Event log entries, map points and audio visual URLs: `dashio_send_event_log(id, color, lines, count)`, `dashio_send_map_waypoint(id, track, lat, lon)`, `dashio_init/send_audio_visual(id, url)`. Only the URL is a state sent with STATUS; log entries and map points are only seen live. For history, `dashio_storage_enable(DASHIO_CONTROL_TIME_GRAPH|_LOG|_MAP, id)` asks the Dash server to keep the live values (STE on each MQTT connect), or the storage manager stores time graphs, logs and map waypoints on the device and uploads them (`dashio_store_*()`).

## Layouts

- Layouts are made with python-dashio (`pip install dashio`), not by hand. Write a `layout.py` like the samples' (`samples/*/layout.py`): it builds the controls with the same IDs, calls `dashio.generate_cfg64(...)`, sets `cfg["CFG"]["deviceSetup"]` and writes `config_1.c64` as a quoted C string. `python layout.py --serve` runs the same controls over TCP so the user can arrange them in the Dash app and export the layout.
- With one layout, WHO carries its hash (`CONFIG_DASHIO_LAYOUT_HASH`), so the app sees a change by itself. **With two or three layouts, raise `cfgRev` (LAYOUT_REVISION in the samples) whenever one changes**, or the app keeps the old one.
- `deviceSetup` must match Kconfig: `BLE`/`TCP`/`MQTT` for the connections, `NAME` (`CONFIG_DASHIO_APP_SET_NAME`), `WIFI` (`_APP_SET_WIFI`), `DASH` (`_APP_SET_DASH_LOGIN`), `BBE` (`_APP_SET_BLE_BUTTON`), `PLMN`/`APN` (`_APP_SET_LTE`), `GNSS` (`_APP_SET_GNSS`), `FLMD` (`_APP_SET_FLIGHT_MODE`), `RST`, `FRST`, `OTA`; `SAF` (store and forward) needs only a Dash server connection: the library then always sends the states the server keeps (AVD, BTTN, TEXT, DIAL, CLR, KNOB, SLCTR, SLDR, DIR) to it, all of them on each connect, and the server's stored commands arrive at the app's handlers after WHO, followed by `DASHIO_APP_EVT_SAF_ENDED` (0, or -ETIMEDOUT after `CONFIG_DASHIO_SAF_END_TIMEOUT` without the server's `SAF END`): a device that connects now and then waits for it, and `STORE_UPLOAD_ENDED`, before disconnecting. The BBE/LTE/GNSS/FLMD settings are stored and reported (`dashio_prov_*()`, `dashio_flight_mode()`, `DASHIO_APP_EVT_PROV_SET`) for the application to act on, except BBE when the board has a `ble-sw` button (`CONFIG_DASHIO_BUTTON`): then BLE runs only for 30 s after a press, and a 10 s hold factory resets. `CONFIG_DASHIO_BLE_BUTTON_DEFAULT_ON` starts BBE on from the first boot (and keeps it on without `_APP_SET_BLE_BUTTON`). With `CONFIG_DASHIO_FLIGHT_MODE_RADIOS_OFF`, flight mode turns WiFi/MQTT/TCP/BLE off (also at boot) until a `ble-sw` press or `dashio_set_flight_mode(false)`; without the button the application must provide that way out. Without `WIFI`/`DASH` the app won't offer those settings.
- A device that connects over LTE now and then (`dashio_lte_enable(true)`, then `(false)` after `SAF_ENDED`) should call `dashio_lte_set_off_time(<longest off time, s>)` before or straight after `dashio_init()`: an EG800G then sleeps in PSM between connections, still registered, when the network grants it (`DASHIO_APP_EVT_LTE_PSM` in place of `_LTE_POWERED_DOWN`), and reconnects without an attach. Only under an hour (`CONFIG_DASHIO_EG800G_PSM_MAX_OFF_S`).
- `config_2.c64` / `config_3.c64` (wider screens) need `CONFIG_DASHIO_CFG_FILE_COLUMN_2/3=y`.
- Menus and ButtonGroups: in python-dashio, `menu.add_control(c)` (TextBox, Button, Slider, Selector only), `button_group.add_button(b)`. The provisioning menu (device settings in the app) holds Menus with `menu.parent_id = "PROV"` and a `control_position`. The app only shows it when `deviceSetup` also offers `NAME`, `WIFI` or `DASH`: with `BLE` alone it never appears and PROV is never sent. The library replies with their children's states itself, worked out from the layout at build time; the app just `dashio_init_*()`s them and handles changes. See `samples/menus`.

## Common configurations

```KConfig
# BLE only
CONFIG_DASHIO=y
CONFIG_DASHIO_BLE=y

# Reach it from anywhere: WiFi + the Dash server, provisioned from the app over BLE
CONFIG_DASHIO_WIFI=y
CONFIG_DASHIO_MQTT=y
CONFIG_DASHIO_APP_SET_WIFI=y
CONFIG_DASHIO_APP_SET_DASH_LOGIN=y
CONFIG_DASHIO_APP_SET_NAME=y
CONFIG_DASHIO_BLE_SECURITY=y          # Encrypts the credentials over BLE
CONFIG_DASHIO_CERT=y                  # Then the device's own certificate, not the password

# Or the Dash server through an LTE modem: the modem runs MQTT and TLS; it needs its UART (the
# dashio,modem-uart chosen node, else uart0) and an lte_io expander in the devicetree (see
# samples/mqtt_history/lte.conf), and the zephyr-dashio-modem module in west.yml (the drivers).
# With WiFi + MQTT too, one is on at a time (CONFIG_DASHIO_DASH_SERVER_DEFAULT_WIFI/_LTE; dashio_mqtt_enable(), dashio_lte_enable()).
# CONFIG_DASHIO_LTE=y
# CONFIG_DASHIO_MODEM_SIM7672=y       # or _EG800G, or _AUTODETECT for either (module ID pins)
# CONFIG_DASHIO_APP_SET_LTE=y         # PLMN and APN from the app

# History on the Dash server (needs MQTT or LTE, and a dsm_data_partition in the devicetree)
CONFIG_DASHIO_STORAGE_MANAGER=y

# Local network
CONFIG_DASHIO_TCP=y
```

WiFi + MQTT costs about 150 KB of RAM on an ESP32-S3 (mostly the WiFi driver, network stack and TLS); on an ESP32 with PSRAM, add `CONFIG_SOC_FAMILY_ESPRESSIF_SPIRAM=y` so the library's buffers move there. See `docs/configuration.md` before cutting sizes. Logging is off by default: `CONFIG_DASHIO_LOG_LEVEL=3`, `CONFIG_DASHIO_BLE_LOG_LEVEL=3`, `CONFIG_DASHIO_MQTT_LOG_LEVEL=3`, `CONFIG_DASHIO_NETWORK_LOG_LEVEL=3` to see what it does.

## Events

The library publishes `struct dashio_app_event_msg` on the zbus channel `dashio_app_event_chan`: BLE/TCP connect and disconnect, network up/down, MQTT connected/disconnected, a Dash app watching over MQTT or not, clock set, settings changed from the app, OTA, rebooting. Observe it with a `ZBUS_LISTENER_DEFINE` (quick, non-blocking work only: it runs in the publisher's thread) or a `ZBUS_MSG_SUBSCRIBER_DEFINE` with a thread of its own. Details in `docs/api.md`.

## When something doesn't work

Check, in order: the layout file is present (and, without `CONFIG_DASHIO_LAYOUT_HASH`, `cfgRev` was raised); types and IDs match; every control has an initial state; `deviceSetup` matches Kconfig; the log with the levels above. The troubleshooting table in `docs/getting-started.md` covers more.
