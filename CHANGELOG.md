# Changelog

Releases are tagged `vX.Y.Z` on `main`; `VERSION` holds the version, and applications can read it from `dashio_version.h`. Until 1.0 the API may still change between minor versions: breaking changes are listed under each release.

## Unreleased

## 0.72.2 (2027-01-02)

Fixed:

- Firmware updates from the Dash server: when the server refuses one or it fails on the way, the `ERR` goes to every connection, as the progress does. It went only through the Dash server, so an app connected over BLE or TCP said there was no response from the device.

## 0.72.1 (2027-01-02)

Fixed:

- Firmware updates from the Dash server over LTE with a SIM7672: whole images never arrived with the default options. The modem ends the connection when a message of more than 5120 bytes comes, and a 3904-byte chunk makes one, each time it's asked for. The device now asks for 3456 bytes at most. Patches weren't affected.
- Firmware updates from the Dash server over LTE: if the connection drops twice in a row while a chunk is awaited, the device asks for smaller chunks, down to 512 bytes, in case the modem can't take them.
- A Dash login with no password, and no certificate in its place, is reported in the log ("No Dash password saved"), and the device doesn't try to connect with it.

## 0.72.0 (2027-01-02)

Added:

- `CONFIG_DASHIO_OTA_DELTA`: for an update from the Dash server, the device takes a patch of a few percent of the image's size, when the server has one for the firmware it runs, and the whole image if the patch can't be used. On an ESP32-S3 over WiFi the download took 22 s, not 3 minutes. Off by default. See docs/ota.md, "Patches".

Fixed:

- Firmware updates from the Dash server: cancelling one also forgets the version the app had chosen.

## 0.71.0 (2027-01-02)

Changed:

- Firmware updates from the Dash server over WiFi or Ethernet take about half the time: 3 minutes for a megabyte on an ESP32-S3, not 6. With `CONFIG_DASHIO_MQTT` and `CONFIG_DASHIO_DATA_OTA`, the defaults of `CONFIG_NET_BUF_RX_COUNT` (60) and `CONFIG_NET_TCP_MAX_RECV_WINDOW_SIZE` (5840) let a whole chunk arrive at once, for 3.7 KB more RAM. An application that sets fewer buffers keeps its own.

## 0.70.0 (2027-01-02)

Changed:

- Firmware updates from the Dash server: the device says how large a chunk it takes on its connection, and the server cuts the file to fit. An older server sends the chunks the file was uploaded in, as before. `CONFIG_DASHIO_MODEM_RX_DATA_SIZE` can now be smaller than `CONFIG_DASHIO_OTA_CHUNK_SIZE`.
- Firmware updates from the Dash server carry on after the connection drops. The device asks again when no chunk comes, and as soon as it's reconnected, and takes the rest of the file; before, the update ended after 10 s. Meanwhile it tries to reconnect every half minute or less. It gives up 5 minutes after the last chunk or reconnection, so `DASHIO_APP_EVT_OTA_ENDED` with `-ETIMEDOUT` comes later. While the chunks have stopped, sends aren't held back. A restart still loses the download.
- Firmware updates: the device waits longer for a large chunk, 10 s and a second more for each KB, not 10 s for any.
- WiFi power save is off by default, which uses more power. With some access points an ESP32 in power save misses the beacons, and everything sent to it arrived up to 10 s late, or the connection dropped. `CONFIG_DASHIO_WIFI_POWER_SAVE` leaves the driver's setting, for a device on a battery.

Fixed:

- Firmware updates over LTE: the device asks for chunks of 3904 bytes, not 4096, with the default options. With its topic and header, a 4096-byte chunk didn't fit the EG800G driver's buffer, which dropped it.
- WiFi: a connection attempt ends after 15 s. The limit was given in the wrong unit, which made it 83 minutes.
- WiFi: after a dropped connection on an ESP32, the driver and the library both reconnected, and the library's attempt, 5 s later, could drop the connection the driver had made. Only the library does now.

## 0.69.0 (2027-01-01)

Changed:

- **Breaking:** WHO ends in a JSON object, `{"lh":"<layout hash>","ds":"<device setup>","sec":"S1","fw":"1.2.0+3"}`, in place of the layout ID, the security level, `TSK` and `BUS`. **It needs Dash app releases that read it:** older ones show the device without its settings, and can't connect to it over BLE or TCP with security on. `fw` is the version in the application's `VERSION` file. See docs/layouts.md, "What the app offers".
- **Breaking:** the device tells the app its connections, and the settings the app may change, from Kconfig (`ds`). A layout's `deviceSetup` isn't used any more, and the build warns about one left in. One layout now serves builds with different connections.
- **Breaking:** store and forward is turned on by the new `CONFIG_DASHIO_SAF`, not by `SAF` in a layout's `deviceSetup`. The build warns when a layout has it and the option is off. `CONFIG_DASHIO_SAF_END_TIMEOUT` needs the option.
- **Breaking:** `CONFIG_DASHIO_LAYOUT_HASH` is gone: WHO always identifies the layouts by their hashes, never by `cfgRev`. Remove it from your configuration.
- samples/mqtt_history and samples/display have one layout for all their builds.

Added:

- `CONFIG_DASHIO_SETUP_PRODUCT_TYPE`: the product type the Dash app has menus of its own for. Empty (Open) for most devices.

## 0.68.0 (2027-01-01)

Changed:

- **Breaking:** with `CONFIG_DASHIO_DATA_OTA`, the build stops when `CONFIG_DASHIO_OTA_MODEL_ID` or `CONFIG_DASHIO_OTA_MANUFACTURER_ID` is empty, or has a comma or a slash. The model ID was empty unless set, and two products that left it so could be told apart only by their device type. A device in the field that runs firmware without a model ID refuses an update that names one (`scripts/dashio_ota_image.py` never made a file without one).

## 0.67.4 (2027-01-01)

Fixed:

- Firmware updates from the Dash server: an update the Dash app starts finishes. The app names the version but not its size, so the progress stayed at 0%, and after the last chunk the device asked for one more and dropped the update (ERR 10). The device now asks the server for the size first, and refuses (ERR 12) if the server offers another version.
- Firmware updates from the Dash server: the server's own `ERR` (13, no such chunk; 206, no file for this device) reaches the apps as it is. It was sent on as ERR 10.

## 0.67.3 (2027-01-01)

Changed:

- Firmware updates: the device answers the Dash server's REQUEST `INFO` (`appID` `dash-server`) on the announce topic, which the server reads. An app's is still answered where it came from.
- Firmware updates from the Dash server: `ERR` and the final `STATUS SUCCESS` also go on the announce topic, so the server knows how an update ended. Each chunk's progress goes to the apps only.
- Firmware updates: the final `STATUS` is `SUCCESS`, as the protocol has it, not `Success`. The Dash apps take either.

Fixed:

- Firmware updates from the Dash server: the apps see the progress and the final `STATUS`. They were sent to no connection.

## 0.67.2 (2027-01-01)

Changed:

- Firmware updates: a DATA OTA REQUEST `INFO` is answered without a `devType`, which the Dash server leaves out when it asks a device what it runs. It got ERR 10, which also ended an update under way.

Fixed:

- Firmware updates: a REQUEST `DASH` that names the version is refused (ERR 11) when its `devType`, or a `manuID` or `modelID` it gives, isn't this device's. Only the version was checked, so a request sent to the wrong device would have installed another product's firmware. The other ways to start an update already checked all three.

## 0.67.1 (2026-12-31)

Fixed:

- The library builds on Zephyr main again, where `rtc_time_to_tm()` changed: with a hardware RTC (`CONFIG_DASHIO_RTC`), `dashio_clock.c` didn't compile.

## 0.67.0 (2026-12-29)

Changed:

- **Breaking:** Tasks: a `CLK` trigger no longer takes `at`, a daily time in UTC. A time of day is one of the clock's alerts, which are in local time with weekdays (`TMR SET ... AT`, or `dashio_tasks_clock_set_alert()` for a firmware default). A trigger with `at` is refused (ERR 506). `every` stays (Closes #44).

## 0.66.0 (2026-12-29)

Added:

- Tasks: seeing what happened. The device keeps a record in RAM of its tasks' recent runs (when, which task, its trigger, and what each output did) and each task's last run node by node, which the app reads with DATA TSK REQUEST `RUNS` and `TRACE`. A restart or new tasks clear it. INFO gives `maxRuns` and `maxTraceText`. `CONFIG_DASHIO_TASK_RUNS` (16; 0 leaves it out) and `CONFIG_DASHIO_TASK_TRACE_TEXT` (16) size it, about 2.6 KB with the defaults. See docs/tasks.md, "Seeing what happened" (Closes #42).

## 0.65.0 (2026-12-29)

Added:

- Tasks: the `time` node in local time. With `"local": true`, its `day_s` and `weekday` are in the clock's time zone (`TMR TZ`, or `dashio_tasks_clock_set_zone()`), daylight saving followed; UTC when no zone is set. A device without the clock refuses it (ERR 500). See docs/tasks.md, "The clock" (Closes #40).

## 0.64.0 (2026-12-29)

Added:

- Tasks: the clock's entries from the firmware. `dashio_tasks_clock_set_alert()`, `_set_interval()`, `_delete()`, `_start()`, `_stop()`, `_set_zone()` and `_count()` in `dashio_tasks.h` set the entries and the time zone the app's `TMR` messages do, from any thread, and the app lists them with its own. See docs/tasks.md, "From the firmware" (Closes #38).

Changed:

- Tasks: a clock entry's ID can't have a control character, which would break the `TMR` message's fields.

## 0.63.1 (2026-12-29)

Fixed:

- docs/api.md and `dashio.h`: a connection that shares the time between devices also serves time it took from another device (`DASHIO_CLOCK_SOURCE_DEVICE`), at the lowest rank, when no device has the time first-hand. They said it never did.

## 0.63.0 (2026-12-29)

Added:

- The clock's source: `dashio_clock_source()` says where the time last came from (another device, the RTC, the application, the Dash app, the Dash server, GNSS), and `dashio_clock_set_from()` sets the clock to a fraction of a second with its source. A connection that shares the time between devices serves it only when it came first-hand. See docs/api.md, "The clock" (Closes #35).

## 0.62.0 (2026-12-29)

Added:

- Tasks: the clock (`CONFIG_DASHIO_TASK_CLOCK`, on with tasks). One clock on each device, with entries the app's task editor sets with `TMR` messages, kept in settings: alerts at a time of day on chosen weekdays, in the clock's POSIX time zone (daylight saving followed by the device), and intervals, repeating or once. A task with the trigger `{"type": "CLK"}` (no ID) runs when an entry is due, with the entry's ID and kind as its fields. The `tmr` output starts and stops intervals, so a task can turn a light off two minutes after the last press. INFO lists `CLOCK` in `types`, `tmr` in `ops`, and `maxClock`; ERR 509 is a bad `tmr`. `CONFIG_DASHIO_TASK_CLOCK_ENTRIES` (8) sets the number of entries. See docs/tasks.md, "The clock" (Closes #33).

Changed:

- INFO's `types` has `CLOCK` when the clock is on, so a device with tasks between devices gives `["REMOTE","CLOCK"]`.
- A received message may have four strings besides its control ID (`TMR SET`'s), up from three.

## 0.61.1 (2026-12-29)

Fixed:

- A received message's text stayed in memory after it was handled: in the parser's buffer, and in the copy waiting for the connection manager, both freed without being cleared. Those held WIFI's and DASHIO's passwords and BUS ADMIT's join password. Both are now cleared before they're freed. `tests/rx_host` checks the parser's buffer is all zero each time it's freed.
- A button's `ON` or `OFF` from another device (a task's `send`) reached the connection manager pointing into the parser's buffer, which it hadn't copied, so the next message received could change it before the button's handler and task read it. It's now copied with the message's other strings. Clearing the parser's buffer showed it: `tests/ext_conn`'s command from another device failed.
- docs/api.md: a connection kept for a later `BUS` reply must be forgotten when it disconnects, as BLE handles and TCP sockets are reused.

## 0.61.0 (2026-12-28)

Added:

- With a `BUS` handler (`DASHIO_BUS_HANDLER_DEFINE()`), WHO ends with `BUS`, after the security level and `TSK` when there are those, so the Dash app offers to set up the device's secure bus.

Fixed:

- `BUS` replies over BLE went out in plain text unless `CONFIG_DASHIO_BLE_SECURITY_ENCRYPT_REPLIES` was set, though 0.60.0 said they were encrypted. They're now always encrypted on an authenticated BLE connection, whatever that option says.

## 0.60.0 (2026-12-28)

Added:

- `BUS` messages, for the Dash app setting up a secure bus through a connection in another module (`dashio_conn.h`, docs/api.md): `DASHIO_BUS_HANDLER_DEFINE()` registers the handler, which runs on the DCM's queue with the subcommand as the message's `control_id` and up to three arguments in `control_data.bus`. It gets only `BUS` from an `ENC` message (BLE or TCP with security) or the Dash server: one in plain text, or from the external connection, is dropped. `dashio_send_to()` sends a reply to that connection only. Over BLE, `BUS` replies are encrypted. Without a handler the device doesn't answer `BUS` (#22).
- `dashio_rx_msg_t` has `encrypted`: the message came in an `ENC` message (#22).

## 0.59.0 (2026-12-28)

Added:

- With `CONFIG_DASHIO_TASKS`, WHO ends with `TSK`, after the security level if there is one, so the Dash app offers its task editor for the device without `TSK` in the layout's `deviceSetup`.

## 0.58.0 (2026-12-28)

Added:

- Security between devices, for a secure connection in another module (`dashio_security.h`, now public and kept stable, docs/api.md): the initiator's side of S1/S2's handshake (`dash_sec_initiator_start()`, `dash_sec_initiator_finish()`), the responder's in bytes (`dash_sec_responder_connect_bin()`, `dash_sec_verify_tag_alt()`), joining with the device's S2 keys and the connection's passwords but never S1's built-in key (`dashio_sec_join_respond()`, `dashio_sec_join_verify()`, `dashio_sec_s2_active()`), and `ENC` on bytes with the caller's additional data (`dash_sec_encrypt_bytes()`, `dash_sec_decrypt_bytes()`, `dash_sec_aad()`). The module's Kconfig selects `CONFIG_DASHIO_SECURITY` (#21).

## 0.57.1 (2026-12-28)

Fixed:

- Tasks: UTF-8 written as it is in a task's text (`"°C"`) was encoded again, so it was stored garbled (`Â°C`), and a long enough text of such characters was written past the end of the task set's text. It's now copied as it is, and the length check holds. A `\u` surrogate pair (an emoji) is now decoded, not stored as `??` (dashio-connect/dash#251).

## 0.57.0 (2026-12-28)

Added:

- `dashio_tasks_load()` (`dashio_tasks.h`): the firmware replaces the device's tasks, as an upload from the app does, for a device shipped with tasks or a connection that can't carry `DATA TSK`. All or none, checked, stored, read back by the app, replaced by a later upload; the ERR code of a refusal. docs/tasks.md shows loading defaults only when the device has none (#25).

## 0.56.0 (2026-12-28)

Added:

- Tasks between devices (`CONFIG_DASHIO_TASK_REMOTE`, on by default with the external connection): a remote trigger (`dev` in the trigger) runs a task on another device's state, a `ctrl` node with `dev` reads that state, and the new `send` output commands another device's control. A command from another device runs the control's handler and `from` `"app"` task, with `source` `"remote"`. Hop counts stop tasks looping between devices: a run's outputs carry its trigger's plus one, and 4 runs nothing. New ERR codes 507 (a `ctrl` the device can't read) and 508 (a bad `send`). INFO lists `types` (`REMOTE` when on). docs/tasks.md describes it (#23).
- For the connection that carries other devices' messages (`dashio_conn.h`): `dashio_rx_feed_remote()` for their commands, `dashio_remote_state()` for their states, `dashio_remote_wanted()` for the remote triggers, and `hops` and `command` in `struct dashio_tx_meta`. The new event `DASHIO_APP_EVT_TASKS_LOADED` says when to ask for their states again. docs/api.md describes it, and `tests/ext_conn` tests it (#23).
- `dashio_rx_msg_t` has `remote` and `hops`, and a BTTN message's `control_data.text` is `ON` or `OFF` when it has a value (another device's command), `NULL` for a press (#23).

Changed:

- A BTTN message with a value other than `ON` or `OFF` is dropped as malformed (#23).

## 0.55.0 (2026-12-27)

Added:

- `dashio_gnss_fix_request(timeout_s)` takes one GNSS fix, with LTE on or off: the GNSS runs until a fix with an HDOP of at most `CONFIG_DASHIO_GNSS_FIX_HDOP` (tenths, default 20) or the timeout, then goes off, and the best fix is the last fix (`DASHIO_APP_EVT_GNSS_FIX`, the Map and the store). With none, the new `DASHIO_APP_EVT_GNSS_FIX_FAILED`. An EG800G's LC76G runs with the modem off; a SIM7672's needs LTE on. Needs zephyr-dashio-modem with `dashio_modem_gnss_standalone()`.
- `struct dashio_gnss_fix` has `utc`, the fix's time from the GNSS in UTC seconds (0 if it gave no date), to check or set the clock without the network.

Changed:

- A fix that arrives once the GNSS mode is off, from a GNSS being stopped, is dropped instead of published.

## 0.54.0 (2026-12-27)

Added:

- A connection from another Zephyr module, the external connection `DASHIO_EXT_CONN`. The module selects `CONFIG_DASHIO_EXT_CONN` and defines it with `DASHIO_EXT_CONN_DEFINE()`. It gets the device's messages and passes in what it receives, as the library's own connections do. The new public header `dashio_conn.h` has what a connection uses: the tx queue (`DASHIO_TX_QUEUE_DEFINE()`), the parser (`dashio_rx_feed()`), `dashio_conn_ext_init()` and `dashio_device_id()`. docs/api.md describes it, and `tests/ext_conn` tests it (#19).

Changed:

- The tx queue and parser declarations moved from `dashio_internals.h` to `dashio_conn.h`, which `dashio_internals.h` includes, so code that used them still builds (#19).

## 0.53.1 (2026-12-26)

Fixed:

- The LTE connection's log, and `samples/mqtt_history`'s, say "RSSI unknown" when the modem hasn't given the signal strength by registration, not "RSSI 0 dBm" (#18).

## 0.53.0 (2026-12-23)

Added:

- `DASHIO_APP_EVT_SCREEN_OFF` and `DASHIO_APP_EVT_SCREEN_ON` on `dashio_app_event_chan`, when the device's screen goes off untouched for `CONFIG_DASHIO_DISPLAY_OFF_SECONDS` and when a touch wakes it; `conn` is the display (#16).
- `samples/display` turns Waveshare's ESP32-S3-Touch-LCD-7's screen off after a minute untouched (`CONFIG_DASHIO_DISPLAY_OFF_SECONDS`); a touch wakes it. Its backlight goes off with the board definition's `backlight-gpios`, which isn't in Zephyr yet (#16).

## 0.52.0 (2026-12-23)

Added:

- `samples/display` connects to the Dash app over BLE with `-DEXTRA_CONF_FILE=app.conf`, to compare the app's views with the screen's; a control changed on either shows on both. With BLE on, the sample uses `layouts/ble`, whose layout offers BLE. On Waveshare's ESP32-S3-Touch-LCD-7, LVGL's pool is in PSRAM again, so BLE fits in internal RAM (#15).

## 0.51.0 (2026-12-23)

Changed:

- With `CONFIG_DASHIO_DISPLAY_PIXEL_ASPECT` other than 1000, the Knob, Dial, Direction and Colour picker draw their circles as ellipses that are round on the screen, instead of being drawn larger one way and scaled back by LVGL. Dragging a Knob was slow and hard to set precisely: on Waveshare's ESP32-S3-Touch-LCD-7, turned 270, a frame took 107 to 152 ms, and now about 50. LVGL no longer needs a larger pool for it, and the build no longer checks it; `samples/display` no longer puts LVGL's pool in PSRAM for that board (#14).

## 0.50.1 (2026-12-23)

Fixed:

- The screen's icons are made at the size it draws them on a turned screen (`CONFIG_DASHIO_DISPLAY_ROTATION` 90 or 270), with views side by side, and for a Direction where `CONFIG_DASHIO_DISPLAY_PIXEL_ASPECT` isn't 1000. Before, the build sized them for the display's unturned width and height, for one view across the whole screen, and for a Direction's area before it's widened, so they were scaled when drawn: turned 270 on Waveshare's ESP32-S3-Touch-LCD-7, `samples/display`'s Menu icon was made at 7 pixels (#13).
- `CONFIG_DASHIO_DISPLAY_PIXEL_ASPECT` builds with LVGL's C-library heap (`CONFIG_LV_Z_MEM_POOL_HEAP_LIB_C`). Before, its check of LVGL's pool size didn't compile there (#13).

## 0.50.0 (2026-12-23)

Added:

- The screen can be mounted turned: `CONFIG_DASHIO_DISPLAY_ROTATION` (0, 90, 180 or 270 degrees clockwise) turns the picture and touch to match, with `display_set_orientation()` before LVGL starts. A landscape panel turned 90 or 270 is a portrait screen, one view at a time (#12).
- `CONFIG_DASHIO_DISPLAY_PIXEL_ASPECT`, a pixel's width over its height in thousandths, for a panel whose pixels aren't square. The Knob, Dial, Direction and Colour picker are then drawn larger one way and scaled back by LVGL, so their circles are round instead of oval. LVGL needs a larger pool for it, which the build checks. `samples/display` sets it for Waveshare's ESP32-S3-Touch-LCD-7 (1081), with LVGL's pool in PSRAM (#12).

## 0.49.0 (2026-12-23)

Added:

- A landscape screen shows the layout's views side by side, each in a column drawn as a portrait screen of that size would draw it, as many as fit with each no wider than it is tall (two on 800×480). Before, one view was stretched across the screen, squashed. `CONFIG_DASHIO_DISPLAY_VIEWS_ACROSS` sets how many instead (#11).

Fixed:

- The screen's thread (`CONFIG_DASHIO_DISPLAY_STACK_SIZE`) has 8 KB of stack by default, up from 4 KB. On an ESP32-S3, `samples/display`'s views take 5.7 KB, and the overflow overwrote the stack below it: on a Waveshare ESP32-S3-Touch-LCD-7 the device crashed once a control was used (#10).

## 0.48.1 (2026-12-23)

Fixed:

- A selector kept its options after `dashio_send_selector_position()` (or `dashio_init_selector_position()`, or a task setting it). Before, the position-only message replaced the selector's state, so STATUS sent it without its options and an app that connected later showed none. Only the position is still sent, as python-dashio sends it. `tests/protocol` checks STATUS after the app selects each option.

## 0.48.0 (2026-12-22)

Added:

- The LTE modem's UART can be named by the board's `dashio,modem-uart` chosen node, e.g. `chosen { dashio,modem-uart = &uart21; };`. Without one, `CONFIG_DASHIO_LTE` uses the `uart0` node label as before. An nRF54 needs the chosen node: Zephyr's SoC checks refuse a `uart0` label there, since it has no UART0. Needs zephyr-dashio-modem with the same change.

## 0.47.0 (2026-12-21)

Changed:

- WHO's layout field for layouts for several column counts (`CONFIG_DASHIO_LAYOUT_HASH`, on by default): three hashes, comma separated, in place of the layouts' revisions. For 1, 2 and 3 columns in turn, each is the hash of the layout an app with that many columns gets, its own or the nearest, e.g. `#<config_1>,#<config_1>,#<config_3>`. The app compares the one for its column count with the layout it downloaded, so a changed layout is noticed without raising `cfgRev`, as with one layout. Today's apps read neither the list nor the revisions it replaces (dashio-connect/dash#54). A layout uploaded to the Dash server (`DATA CFG SVR_UPD`) is named by its own hash. `DASHIO_MAX_LAYOUT_ID_LEN` is 54.

## 0.46.2 (2026-12-21)

Changed:

- Every sample's layout has a mini device view, the card the Dash apps show on their Cards screen: ble_controls and mqtt_history their dial, menus the lamp's state, level and modes, greenhouse and display their climate, status and outputs (the same card in each of greenhouse's three layouts), onewire its sensors table. Each layout's `cfgRev` is raised. `docs/layouts.md` has a section on it.

## 0.46.1 (2026-12-21)

Fixed:

- The storage manager asked the Dash server what it has (`SDU REQUEST`) each time the server's connection set the clock, so a second time on a connection (the Dash app's `CLK` through the server, with `CLK` in the layout) sent another request during an upload. It now asks only for the clock it waits for on connecting.

## 0.46.0 (2026-12-18)

Added:

- An NFC tag (`CONFIG_DASHIO_NFC`, nRF Connect SDK and a Nordic SoC with NFC): a phone held to the device reads `https://dash.dashio.io/nfc?id=<device ID>&k=<tap key>` (`CONFIG_DASHIO_NFC_URL`). The tap key (`CONFIG_DASHIO_NFC_TAP_KEY`, with BLE or TCP security) is accepted in the handshake at S1, alongside the built-in key, once a phone has read it, until `CONFIG_DASHIO_NFC_TAP_KEY_TIMEOUT` (120) seconds pass without a handshake using it; a new one goes on the tag after each read. Three are accepted at once, and a new read replaces an unused one before one in use. An app that uses it knows it reached the device it was held to. `DASHIO_APP_EVT_NFC_READ` follows each read. See `docs/nfc.md`; `samples/ble_controls/nfc.conf` has it (#7).

Changed:

- `dash_sec_verify_tag_b64_alt()` (an internal function) says which alternative password matched (#7).
- `CONFIG_DASHIO_APP_SET_DASH_LOGIN` needs a Dash server connection (`CONFIG_DASHIO_MQTT` or `CONFIG_DASHIO_LTE`). Without one it didn't build (#8).

Fixed:

- `CONFIG_DASHIO_SECURE_STORAGE` on nRF Connect SDK: it selected `CONFIG_PSA_PROTECTED_STORAGE`, which is NCS's trusted storage there and needs `CONFIG_TRUSTED_STORAGE`, so WiFi or Dash logins from the app didn't build. It no longer does: Zephyr's secure storage provides the PSA Protected Storage API, on NCS too (#8).

## 0.45.0 (2026-12-17)

Added:

- `CONFIG_DASHIO_TCP_MDNS_DEVICE_ID` (on by default): with TCP, the device's hostname and its `_DashIO._tcp` service instance are its device ID, so mDNS finds it as `<device ID>.local`. Every device used to advertise `CONFIG_NET_HOSTNAME`, `zephyr`, so with two on a network the name resolved to both, and an app could reach the wrong one (dashio-connect/dash#226). Turn it off to keep `CONFIG_NET_HOSTNAME`. It selects `CONFIG_NET_HOSTNAME_DYNAMIC`, and is off with `CONFIG_NET_HOSTNAME_UNIQUE`.

Fixed:

- A `-Wmaybe-uninitialized` warning in `dashio_secure_link.c` with BLE or TCP security, since 0.44.0.

## 0.44.1 (2026-12-17)

Fixed:

- The TCP server listens on IPv6 as well as IPv4 whenever the network stack has IPv6 (`CONFIG_NET_IPV6`), not only with `CONFIG_DASHIO_IPV6`. mDNS advertises the device's IPv6 address too, and an app that tried it was refused (dashio-connect/dash#225). TCP selects `CONFIG_NET_IPV4_MAPPING_TO_IPV6`, without which Zephyr keeps the socket IPv6-only: with `CONFIG_DASHIO_IPV6`, IPv4 clients were refused.

## 0.44.0 (2026-12-17)

Added:

- TCP security (`CONFIG_DASHIO_TCP_SECURITY`): the BLE security handshake on TCP, then every message encrypted, both ways (dashio-connect/dash#224). `WHO` reports `S1` or `S2` on TCP. A client gets nothing but `WHO` and the handshake's replies until it has authenticated; after that everything the device sends it is `ENC`, and its plain messages other than `WHO`, `CONNECT` and `SEC` are dropped. A new handshake keeps the keys in use until its tag verifies. There's no 200-byte limit on TCP. It needs a Dash app that encrypts everything on TCP. `DASHIO_APP_EVT_TCP_AUTHENTICATED` follows the handshake. See `docs/security.md`.

Changed:

- S2 keys are for TCP as well as BLE, and work without BLE security.
- The security code moved to `src/security/`, and `docs/ble_security.md` is now `docs/security.md`. Its log level is `CONFIG_DASHIO_SECURITY_LOG_LEVEL`.

Breaking:

- `CONFIG_DASHIO_BLE_SECURITY_S2` is now `CONFIG_DASHIO_SECURITY_S2`, and `CONFIG_DASHIO_BLE_SECURITY_KEY_ROTATION_DAYS` is `CONFIG_DASHIO_SECURITY_KEY_ROTATION_DAYS`.
- The headers `dashio_ble_security.h` and `dashio_ble_keys.h` are now `dashio_security.h` and `dashio_sec_keys.h` (`dash_sec_keys_clear()` is in the latter).
- `DASHIO_APP_EVT_TCP_AUTHENTICATED` is new in `enum dashio_app_event`, after `DASHIO_APP_EVT_TCP_DISCONNECTED`, so the events after it have new numbers: compare events by name.

## 0.43.0 (2026-12-16)

Added:

- `samples/mqtt_history` runs on a Raspberry Pi Pico 2 W (`rpi_pico2/rp2350a/m33_0/w`): WiFi without Bluetooth, TCP for the app, the console and shell on USB, and flash partitions. Its layout, `layouts/wifi_tcp_no_ble`, offers `TCP` and `WIFI` without `BLE`. The board files choose Zephyr's native AIROC driver (`CONFIG_WIFI_AIROC_NATIVE`), as the default one leaves the chip in power save, where the app can't find the device.

Fixed:

- `dashio_wifi_start()` reads the stored WiFi login and joins on the library's work queue, not on the thread that calls it. From `dashio_init()` on `main`, the two overflowed a 2 KB stack: on a Pico 2 W, which has no stack protection, into the idle thread's, a fault at every boot once a WiFi login was stored. So does `dashio_wifi_enable(true)`, which can now be called from any thread, as `docs/api.md` says. A failed join is still reported with `DASHIO_APP_EVT_WIFI_CONNECT_FAILED`.
- `samples/mqtt_history` builds without a warning on the Teensy 4.1: the USB CDC ACM class's own logs are off, as Zephyr turns them off anyway with the console on USB.

## 0.42.4 (2026-12-16)

Changed:

- The README and getting-started guide give `v0.42.4` as the example release tag to pin in `west.yml` (it was `v0.13.0`).

## 0.42.3 (2026-12-15)

Changed:

- For contributors: `CONTRIBUTING.md` covers reporting bugs and sending changes, with a DCO sign-off on every commit; `SECURITY.md` (private reports on GitHub), `CODE_OF_CONDUCT.md` (Contributor Covenant 2.1), issue forms and a pull request checklist. CI runs the host tests on every pull request and push to `main`, and checks each pull request's commits are signed off.

Fixed:

- The tasks and display host tests build with GCC on Linux (`-lm`, and no unsigned `< 0` in the layout check).

## 0.42.2 (2026-12-15)

Changed:

- The CHANGELOG, docs and code comments no longer refer to issue numbers from before the repository was public, or to the protocol specifications, which aren't public; they point to this repository's own docs instead.

## 0.42.1 (2026-12-15)

Changed:

- The CHANGELOG, docs and code comments no longer link to the Dash server's issues, which aren't public.

## 0.42.0 (2026-12-15)

The first public release.

Breaking:

- The battery-backed RTC is the `dashio-rtc` devicetree alias, or else `rtc`; the other alias that was looked for first is gone. The storage manager's partition must be labelled `dsm_data_partition`: the fallback label is gone.

## 0.41.0 (2026-12-15)

Changed:

- The LTE modem drivers are a Zephyr module of their own, zephyr-dashio-modem, available from DashIO (`CONFIG_DASHIO_MODEM`, selected by `CONFIG_DASHIO_LTE`). Their Kconfig options keep their names. New: `CONFIG_DASHIO_MODEM_RX_DATA_SIZE` (default 4096) sizes the modem's receive buffers in place of `CONFIG_DASHIO_OTA_CHUNK_SIZE`, and must be at least it with OTA (the build checks); `CONFIG_DASHIO_MODEM_BUFFERS_IN_PSRAM` puts them in PSRAM. `CONFIG_DASHIO_OTA_CHUNK_SIZE` now exists only with `CONFIG_DASHIO_DATA_OTA`.

Breaking:

- An application with LTE must add zephyr-dashio-modem to its west manifest (see the README). Without it the build stops: Kconfig reports the `CONFIG_DASHIO_MODEM_*` options it sets as undefined, or, with none set, CMake names the module.
- An application with LTE and a larger `CONFIG_DASHIO_OTA_CHUNK_SIZE` must raise `CONFIG_DASHIO_MODEM_RX_DATA_SIZE` to match; the build says so.
- `dashio_modem.h` no longer includes `dashio.h`.

## 0.40.0 (2026-12-15)

Changed:

- `CONFIG_DASHIO_DISPLAY_STORE_PSRAM` (on by default on an ESP32 with PSRAM) puts what the screen keeps in PSRAM: each control's last values, and every Chart's, Time Graph's, Event Log's, Table's and Log TextBox's store. A Time Graph keeps 128 KB with the defaults, so two no longer fit in an ESP32-S3's internal RAM without it.
- A Table cleared by the device shows its layout's row headings again, as it does before its rows come; they were lost.

## 0.39.0 (2026-12-15)

Changed:

- The screen logs how much of LVGL's pool (`CONFIG_LV_Z_MEM_POOL_SIZE`) each view and pop-up uses once it's drawn, and warns the first time the most used passes 75%: LVGL crashes when its pool runs out. `CONFIG_DASHIO_DISPLAY` implies `CONFIG_SYS_HEAP_RUNTIME_STATS` for it. `docs/display.md` says how to size the pool and put it in PSRAM.

## 0.38.2 (2026-12-15)

Changed:

- `tests/display_gallery` puts its Table on the mini device view with python-dashio's own `MiniDeviceView`, which takes one on `master` (newer than its 3.18.0 release); it no longer adds the type itself. The library is unchanged.

## 0.38.1 (2026-12-15)

Changed:

- The screen's mini device view (`CONFIG_DASHIO_DISPLAY_MINI`) shows a Table, as the Dash app now does.

## 0.38.0 (2026-12-15)

Changed:

- `CONFIG_DASHIO_DISPLAY` (work in progress) draws the controls as the Dash app does, custom drawn with LVGL:
  - Dial, Knob and Slider, each style.
  - Button, Menu and ButtonGroup with the app's icons. The icons are rasterised at build time from the app's SVGs, at each size the screen draws them (worked out from the `zephyr,display` node's width and height). `CONFIG_DASHIO_DISPLAY_ICONS_ALL` adds every icon, for icons a device names in its messages.
  - A Menu or ButtonGroup opens as the app's pop-up: a shaded screen, a window with its title and a Close button. A Menu has a row for each of its Buttons (a pill, or a switch), Sliders, Selectors (whose list opens over it) and TextBoxes. A ButtonGroup shows its buttons in a grid of cells (or rows when `gridView` is off). Both are sorted by control ID, as the app sorts them.
  - TextBox: its text across the box, aligned as set, with its units (NUM) and caption; each format the app has (number, date and time, interval, log, substitutions). A box with a keyboard opens an input pop-up with LVGL's keyboard (`imply LV_USE_KEYBOARD`, `LV_USE_TEXTAREA`); what it sends shows greyed until the device replies. `CONFIG_DASHIO_DISPLAY_TEXT_LOG_SIZE` is a log box's lines, `CONFIG_DASHIO_DISPLAY_UTC_OFFSET` the screen's time zone for dates (fixed, no daylight saving).
  - Selector: the chosen item, in the view's tap colour; a tap opens its list in a pop-up (it used to step to the next item), the keys starting at the chosen item.
  - Label: each style (basic, border, group border, group fill), drawn behind the view's other controls.
  - Direction: each style (NSEW, degrees, port and starboard with the yacht's bow), its pointer and text; with no value, the pointer and text greyed where they were, as the app shows them.
  - Chart: its lines (line, bar, segmented bar and peak bar) on the left or right axis, the grid over them, each axis's numbers and title when it has one, and the key of the lines' names (a tap hides it). `CONFIG_DASHIO_DISPLAY_CHART_LINES` (default 8) and `_CHART_POINTS` (default 200) are the most lines a Chart keeps and points a line keeps.
  - Time Graph: its lines, bars (steps filled to 0) and booleans over the last stretch of time at the layout's time scale (`timeScale`, 30 minutes if it has none), its axes and key, and the app's toolbar: zoom out, zoom in and back to now (its menu shows or hides the key, as a tap on the graph does). A drag scrolls back in time, the numbers then counting from the start, whose time shows under them. It shows the points the device sends while the screen runs, which need the clock set. `CONFIG_DASHIO_DISPLAY_TIME_GRAPH_LINES` (default 8) and `_TIME_GRAPH_POINTS` (default 1024, 16 bytes each) are the lines a Time Graph keeps and points a line keeps; the oldest quarter goes when a line is full. `CONFIG_DASHIO_DISPLAY_UTC_OFFSET` is the time zone of that start time too.
  - Event Log: its newest event filling the control in the event's colour (its time, the device's name and its lines), or No Events. A tap opens the app's Events pop-up: each event kept as a card in its colour, the newest at the bottom. It shows the events the device sends while the screen runs. `CONFIG_DASHIO_DISPLAY_EVENT_LOG_EVENTS` (default 32) and `_EVENT_LOG_TEXT` (default 256 bytes) are the events a log keeps and the text kept of each.
  - Table: its column headings, then its rows under them, scrolled when there are more than fit. Each row shows its label (with its units in brackets when there are more than two columns) and its values (with the units after the value when there are two), a number to the table's precision or, with it off, as the app shows it ("12.0"). A row not sent is a gap half a row high, and the layout's row headings are the labels until the rows come. `CONFIG_DASHIO_DISPLAY_TABLE_ROWS` (default 40, the app's) and `_TABLE_ROW_TEXT` (default 128 bytes) are the rows a Table keeps and the text kept of each.
  - Colour picker: the control filled with its colour, and on it the app's wheel (hue around, saturation out from the middle) with its brightness slider beside it or under it, or its spectrum (`pickerStyle` SPEC). A touch picks a colour, shown in a circle, and sends it (`#rrggbb`) as the finger moves or, with `sendOnlyOnRelease`, when it's let go; keys turn the hue and brightness. The wheel and spectrum are images from LVGL's memory (`CONFIG_LV_Z_MEM_POOL_SIZE`), drawn smaller when it runs short.
  - The view's tap colour (`ctrlUItapColor`) for what can be tapped, as in the app.
  - Fonts are picked by size as the app sizes its own, not by line height, which made them a step too large; any Montserrat size the application enables is used.
- `CONFIG_DASHIO_DISPLAY_MINI` shows the layout's mini device view (MDVW), for a small screen, as the app shows it: the device's name in a title bar, the view's controls filling the screen under it, display only (nothing sends, a Slider shows its bar only). It draws the types the app puts on a mini view (TextBox, Label, Dial, Slider, Button and Direction) and warns of any other, and a layout without an MDVW fails the build. Without it, a mini view's controls are left out quietly, where they were warned of.
- `CONFIG_DASHIO_DISPLAY_STATE_SIZE` defaults to 128.
- The screen's decoder keeps a message with more fields than it splits (16): the last field holds the rest, tabs and all, where the message was dropped before.
- `CONFIG_DASHIO_DISPLAY_DIAL`, `_KNOB`, `_SLIDER`, `_BUTTON`, `_MENU`, `_BUTTON_GROUP`, `_TEXT_BOX`, `_SELECTOR`, `_LABEL`, `_DIRECTION`, `_CHART`, `_TIME_GRAPH`, `_EVENT_LOG`, `_TABLE` and `_COLOR_PICKER` (all on by default) choose the control types the screen is built to draw, each in a file of its own. A layout with a control whose type is left out fails the build, naming each such control and the option it needs. A ButtonGroup selects Button. `CONFIG_DASHIO_DISPLAY_TEXT_LOG_SIZE` depends on `_TEXT_BOX`, `_UTC_OFFSET` on `_TEXT_BOX`, `_TIME_GRAPH` or `_EVENT_LOG`, and `_ICONS_ALL` on `_BUTTON` or `_MENU`. The keyboard's `imply LV_USE_KEYBOARD` and `LV_USE_TEXTAREA` moved from `CONFIG_DASHIO_DISPLAY` to `_TEXT_BOX`.
- The layout generator reads a control's x and width in the view's columns (`numColumns`), as the app does.
- A colour in a message to the screen (an Event Log's, a Chart line's...) may be `#RRGGBB` or a palette name, as the app reads it, as well as a palette index.
- `docs/display.md`: the device's screen, its options, the controls it draws and its RAM.
- `samples/display`: `CONFIG_SCREENSHOT_COUNT` (default 10) is how many screenshots it saves.

## 0.37.0 (2026-12-11)

Added:

- `CONFIG_DASHIO_DISPLAY` (work in progress): the device's own screen, as a connection like BLE or serial, `DASHIO_DISPLAY_CONN`. It gets the controls' states as every connection does, the ones `dashio_init_*()` keeps too, and decodes them (PKG included). Its layout is built in: `config_display.c64` if the application has one, else the `config_N.c64` for `CONFIG_DASHIO_DISPLAY_COLUMNS` (default 1), written into tables at build time with the Dash app's colours. It draws one view at a time with LVGL, each control in a frame with its title: Dial, Knob, Slider (its bar, or two bars, from BAR), Button (NA and anything else not ON or OFF dimmed, as the app shows it), TextBox (its caption from TXTC under the text), Selector, and Menu and ButtonGroup as buttons; the others as their frame and title. Touched, it sends the device what the Dash app would: a Button's press, a Knob's or Slider's value when let go, a Selector's next item; a Menu or ButtonGroup opens its controls in a panel, and the header turns to the next view. Keys and encoders (`zephyr,lvgl-keypad-input`, `zephyr,lvgl-encoder-input`) move between the header and the controls, and set a Knob or Slider 5% a step. `CONFIG_DASHIO_DISPLAY_OFF_SECONDS` turns the screen off once untouched for as long; a tap or key only wakes it. Each control's last values are kept (`CONFIG_DASHIO_DISPLAY_STATE_SIZE`), so a view shows them as soon as it's drawn. `CONFIG_DASHIO_DISPLAY_VIEW_SECONDS` turns the views over while nobody is touching the screen. It needs a display (`zephyr,display` chosen) and selects LVGL. `samples/display` shows it on `native_sim`, with touch and five keys; `taps.conf` taps and keys through it, saving the screen at each step.

Changed:

- `dashio_connection_type` has `DASHIO_DISPLAY_CONN` before `DASHIO_ALL_CONN`, so `DASHIO_ALL_CONN`'s value is one higher. Code that uses the names is unaffected.

## 0.36.2 (2026-12-09)

Changed:

- `samples/onewire` has a "Store every" selector in the app: 1, 5, 10, 15, 30 or 60 min (1 min to start with), saved in flash. One reading each interval goes on the time graph, live and stored for the Dash server, in place of every reading (every 30 s); the table still shows every reading. The layout's revision is 2.

## 0.36.1 (2026-12-09)

Changed:

- `samples/onewire` converts all the sensors on a bus at once (Skip ROM, Convert T), both buses together, then reads each by its ROM: a reading takes about 1 s instead of 750 ms a sensor, and the sensors' values are from the same moment. A bus with another kind of 1-Wire device still converts one sensor at a time. The strong pull-up carries the whole bus when any sensor on it is parasite powered.

## 0.36.0 (2026-12-09)

Added:

- A sample, `samples/onewire`: the Dash Device Mini with the 1-Wire sensor board (the `dash_onewire` shield). Every 30 s it searches both buses and reads each DS1820/DS18S20/DS18B20 found. Each sensor has a stored time graph line, there's a table of good and bad reads per sensor and bus, and an event log of failures. It has no settings in the app yet; it's for running the board for days.

## 0.35.2 (2026-12-09)

Fixed:

- Since 0.29.0, `dashio_send_time_graph_line()`, `_bar()` and `_bool()` sent each point without its value (`…LEFT\t2026-12-09T08:05:22Z,`): the format string had a `%s` too few. The Dash app drew nothing for it, and the Dash server stored nothing from it, so a time graph's history only had what the storage manager uploaded. The message formatters are now checked by the compiler (`__printf_like`).

## 0.35.1 (2026-12-09)

Fixed:

- 0.35.0's notes on `CONFIG_DASHIO_DSM_UPLOAD_INTERVAL` said the Dash server keeps a stored control's history from the uploads only. It keeps the live values too (`STE`); the upload while connected fills in any it didn't get. Corrected in docs/storage.md, the Kconfig help and the code.

## 0.35.0 (2026-12-09)

Added:

- The storage manager uploads again while the device stays connected to the Dash server: every `CONFIG_DASHIO_DSM_UPLOAD_INTERVAL` seconds (300; 0 for only on connecting) when something new was stored. The Dash server keeps a stored line's, log's or track's history from the uploads, not from the live values, so a device that stayed connected had no history after its connection's first upload. `DASHIO_APP_EVT_STORE_UPLOAD_ENDED` now also follows each of these uploads. See [docs/storage.md](docs/storage.md#how-it-works).

## 0.34.1 (2026-12-09)

Fixed:

- With the storage manager, nothing reached the Dash server's history when the server's SDU REQUEST was over 320 bytes, e.g. eight stored lines and an event log. The connection manager dropped the request ("Received message's strings too long for 320 bytes"), so the upload timed out (-116) and a stored line's live points stayed held back from the server. `CONFIG_DASHIO_RX_STRINGS_SIZE` now defaults to 1088 with the storage manager, enough for the 1024-byte request it accepts, and a build check keeps it there.

## 0.34.0 (2026-12-09)

Added:

- Power save for a device that connects over LTE now and then. Given the longest LTE stays off between connections (`dashio_lte_set_off_time()`), an EG800G asks the network for PSM, and `dashio_lte_enable(false)` leaves it asleep and still registered, in place of powering it down, when the network's grant covers the off time; `dashio_lte_enable(true)` wakes it, and it connects without attaching again. A new event, `DASHIO_APP_EVT_LTE_PSM`, says it's asleep. `CONFIG_DASHIO_EG800G_PSM` (on) and `CONFIG_DASHIO_EG800G_PSM_MAX_OFF_S` (an hour). See [docs/api.md](docs/api.md#connecting-now-and-then-power-save).

Changed:

- `dashio_set_flight_mode()` says to call it from a thread with a few KB of stack, not the system work queue: it saves the setting in the caller's thread.
- At every start the EG800G sets its sleep depth to 1 (`AT+QCFG="sleep/depth",1`) and asks for no PSM (`AT+CPSMS=0`) unless an off time asks for it, as the module keeps both from earlier firmware.

## 0.33.1 (2026-12-08)

Fixed:

- The storage manager's log opens on a partition over 1 MB, such as one from NCS's Partition Manager on external flash: it's divided into at most 256 sectors of several erase pages each, instead of failing with more than 256 sectors. A sector left by an earlier release has only its first page erased when the log opens; the rest is erased when the log reaches it.

## 0.33.0 (2026-12-07)

Changed:

- The storage manager keeps its values in a log on Zephyr's flash circular buffer (FCB), in a few bytes each, instead of CBOR entries in an NVS ring. A time graph value takes 20 bytes of flash instead of about 64, so a partition holds three times as many, and opening it after a restart no longer reads every entry. Each upload's acknowledgements are kept in the log, and an upload skips whole sectors the server already has. zcbor is no longer used.

Breaking:

- The first start after updating erases the values stored by an earlier release: values the Dash server hadn't got by then are lost, once.
- Registering a different set of stored lines, tracks or logs (or the same in another order) erases the stored values: register the same ones, in the same order, in each firmware.
- The storage manager needs a flash driver with a page layout (`CONFIG_FLASH_HAS_PAGE_LAYOUT`); it selects `CONFIG_FLASH_PAGE_LAYOUT` and `CONFIG_FCB`. `CONFIG_DASHIO_DSM_MAX_ENTRY_DATA` now sizes the binary value, not its CBOR.
- `NVS_DSM_PARTITION_ID` is renamed `DSM_PARTITION_ID`.

## 0.32.0 (2026-12-07)

Fixed:

- Storage uploads over LTE could mark data as uploaded that the server never got. On a slow link the 10 s ACK timer ran out while the UPDATE was still in the modem's queue, so it was sent twice, and the server's ACK for the second copy was taken as the next UPDATE's. The ACK timer now starts when the modem reports the UPDATE published (the broker's PUBACK), an ACK or NACK before then is ignored, and an UPDATE not published within 90 s ends the upload, with the data kept for the next one.
- LTE: a power down published OFFLINE ahead of alarms and storage UPDATEs still queued, which then went out after it, or not at all. OFFLINE now goes last.

Added:

- Storage uploads: the server's ACK and NACK may carry the UPDATE's hash (`\t<id>\tDATA\tSDU\tACK\t<hash>\n`). One for another UPDATE is ignored; a bare ACK from a server that doesn't send it is accepted as before.

Changed:

- The storage manager's `send_callback_t` returns whether the transport reports the publish (`dsm_sdu_published()`), and `ddm_data_sdu_ack_handler()` and `_nack_handler()` take the hash (NULL for none). The modem gains `dashio_modem_set_announce_published_cb()`.

## 0.31.0 (2026-12-07)

Added:

- LTE: the modem checks the signal before each connection to the Dash server. It reads the serving cell (the EG800G's `QENG="servingcell"`, the SIM7672's `CPSI?`) and connects only with RSRP at least -130 dBm and SINR at least -13 dB. A poor reading is checked 3 more times, 3 s apart. If every check is poor, it doesn't connect for 2 min, doubling to 30 min, and stays registered. STATUS shows "LTE signal poor (RSRP … dBm, SINR … dB)" until a check passes. The EG800G's SINR of exactly -20, which it also gives with no measurement, isn't held against the signal.
- `DASHIO_APP_EVT_LTE_SIGNAL_POOR`: poor signal is holding the connection back; value: seconds until the next check. A device that connects now and then can stop LTE on it instead of waiting.

Breaking:

- `enum dashio_app_event` gains `DASHIO_APP_EVT_LTE_SIGNAL_POOR` after `DASHIO_APP_EVT_LTE_ERROR`, so the events after it are numbered one higher.

## 0.30.0 (2026-12-07)

Added:

- A DATA REQUEST or UPDATE that this firmware doesn't support is answered with `\t<id>\tDATA\t<identifier>\tERR\t20\n` (`DATA_NOT_SUPPORTED`), so the Dash app says so rather than waiting until it times out. The reply is sent for an identifier the device doesn't know or wasn't built with (e.g. INS without `CONFIG_DASHIO_INSTALLATION`), and for an unknown REQUEST action in CRT, INS, TSK or OTA. It isn't sent in answer to an ERR, a STATUS, the Dash server's messages or SDU. `dashio_data_msg_t` gains `data_type_str`, the identifier as received.

Changed:

- An unknown TSK or OTA REQUEST action was answered with ERR 17 (`DATA_REQUEST_ERROR`). It's now answered with ERR 20, and an OTA update already under way isn't stopped.

## 0.29.1 (2026-12-04)

Fixed:

- TCP: the socket service thread, which sends the mDNS responder's replies, overflowed its stack on the ESP32-S3 (1904 bytes used of Zephyr's 1536) and wrote over the stack below it. The device locked up some time later, in a context switch or with the kernel's data overwritten: on the modbus gateway, within a minute or two of TCP traffic. With `CONFIG_DASHIO_TCP` the library now defaults `CONFIG_NET_SOCKETS_SERVICE_STACK_SIZE` to 2560 (+1 KB RAM).

## 0.29.0 (2026-12-04)

A tidy of the whole library: shared helpers in place of copied code, unused code removed, internals made private. Message bytes, settings and stored data are unchanged.

Fixed:

- OTA from the Dash server (`SVR_UPD`): the device took the expected chunk number from each chunk before checking it, so it never checked that chunks arrived in order. A good chunk also didn't reset the retry count. A chunk without a hash crashed the device (NULL dereference); it now counts as a bad chunk.
- Tables: `dashio_table_add_data_int()` and `_float()` accepted a row index one past the last, and `_int()` a column one past the table's, so they wrote past the table. `dashio_table_clear_row_data()` took any row index. `dashio_table_init()` now limits the data columns to `CONFIG_DASHIO_MAX_NUMBER_TABLE_ROW_ITEMS`; with more, each row's message read past the row.
- A Button with an unknown icon was sent as `(null)`; the send now fails with `-EINVAL`, as with an unknown text.
- A layout download (`DATA CFG GET`) whose reply failed to encode wasn't logged.
- LTE: the GNSS fix's time was converted with `mktime()` (local time); it uses `timeutil_timegm()` (UTC).

Changed:

- Table setters return `-EINVAL` (the docs said -1) and refuse NULLs. `dashio_chart_clear_line_data()` returns `-EINVAL` for an unknown line, not a positive `ENODATA`. `dashio_table_clear_all_data()` empties every row's cells and keeps the rows, labels and units (as it always did; the docs said otherwise).
- TCP sends each message whole, and carries on after a partial send; before, it was split into chunks for no reason.
- RAM: about 1.5 KB less on the modbus gateway with WiFi + LTE (92.85% to 91.29% DRAM). The modem UART's unused line mode, the EG800G's 4 KB will buffer and the INS and CRT messages' own buffers are gone.

**Breaking** (internal declarations that were in the public headers; no sample or known application used them):

- Removed: `include/rtc_utils.h`, `include/ble_power.h` and `include/dashio_chart.h`; the OTA flash and MCUboot helpers (`ota_flash_*`, `ota_mcuboot_*`, `ota_check_and_confirm_boot()`; `dashio_ota_init()` confirms the boot); `dashio_conn_is_tcp/_mqtt/_serial/_all()`, the `dashio_conn_get_*()` getters, `dashio_conn_copy()` (assign the struct), `dashio_conn_type_to_str()` and the `DASHIO_OK`/`DASHIO_INVALID_*` macros; `dashio_save/load_username/password()`; `dashio_wifi_connect()` and `dashio_ethernet_init()`; `dsm_get_stats()`, `dsm_clear_flash()` and `dashio_gnss_to_json()`.
- The `dashio_conn_*_init()` functions return void. The `dsm_*` calls no longer take the device ID. The storage manager's types are private to it.
- The EG800G's built-in APN switch (always off) is gone: set the APN instead.

## 0.28.0 (2026-12-03)

- A layout longer than the Dash server's connection takes (an LTE modem's publish limit: 1500 bytes on the EG800G) goes to the server in pieces it acknowledges (`DATA CFG SVR_UPD`), instead of being refused. Before, a store and forward device over an EG800G with a layout over about 1.4 KB never got it to the server, so phones couldn't load it while the device was offline. `DASHIO_APP_EVT_SAF_ENDED` now waits for that upload, so a device that disconnects on it doesn't cut the layout off. Shorter layouts, and every layout over WiFi, go whole as before.

## 0.27.3 (2026-12-03)

- `samples/mqtt_history`: built with TCP (the new `tcp.conf`), its layout offers TCP, so the Dash app makes the TCP connection itself; before, it had to be added by hand. The sample's `Kconfig` now chooses the layout directory from the build's connections, and `lte.conf`, `wifi_lte.conf` and the Teensy's conf no longer set it.

## 0.27.2 (2026-12-03)

- TCP listens only while the network is up (conn_mgr's `NETWORK_UP`/`NETWORK_DOWN`), and closes its server socket and clients when it goes down. Before, with no network interface, it tried to bind every 5 s and logged `Failed to bind IPv4 server socket to port 5650: 125` each time; an interface that comes up late is now picked up the same way.

## 0.27.1 (2026-12-03)

- Store and forward: with `SAF` in a layout, tables go to the Dash server, which keeps each row for the Dash app to show while the device is offline. `dashio_send_table()` sends to the server whether or not an app is watching, and each connection to the server sends every table's rows after the control states. Before, the server got a table only while an app was watching, so its copy could be out of date.

## 0.27.0 (2026-12-03)

- OTA: an update bigger than the device's update slot is refused at the start with Data Updater error 205 (`OTA_IMAGE_TOO_BIG`, `DASHIO_OTA_IMAGE_TOO_BIG`), which the Dash apps show as "OTA Image Too Large". Before, the transfer began and failed part way. A request without a `size` isn't checked.

## 0.26.3 (2026-12-02)

- LTE: no AT command goes before the previous one's `OK`. The EG800G's handlers for the `CGATT?`, `CGACT?`, `CEREG?` and `QENG` replies sent the next command as soon as the reply line arrived. The `OK` that followed was then taken as the next command's, so an `ERROR` would have been blamed on the wrong command. The SIM7672 did the same after `CGDCONT?`. And when `CGACT?` reported no active context, its `CGACT=1,1` never went out, because the channel was still waiting for the query's `OK`. Each now goes on after its own `OK`. A registration or `ME PDN ACT` report that arrives while another command is waiting no longer takes the channel over from it: its next step waits until the channel is free. Checked on the EG800G gateway: five boots, each connected over LTE with every command answered in order.

## 0.26.2 (2026-12-02)

- Certificates: with `CONFIG_DASHIO_CERT_AUTO_ISSUE`, a device on its password asks for its certificate (`SVR_CSR`) once the Dash server has answered its clock request on the connection (30 s at most), not as it connects. Sent with the `WHO`, the request could reach the server before the `WHO` had put the device on the account. It was then refused (410, `DASHIO_APP_EVT_CERT_REFUSED`) and not asked again until the next connection, so a device that stayed connected stayed on its password. Seen after a new Dash login for another account. A first refusal on a connection is also asked once more 10 s later.
- Installations: a new Dash login clears the installation status (`REQUEST INFO`'s `status`) even when the device wasn't in an installation. A `MOVE_FAILED` from a refused move, and its pending ERR 423, outlived the login.

## 0.26.1 (2026-12-01)

- Store and forward: a layout that offers `SAF` now asks the Dash server for it on each connection (`\t<id>\tSTE\tSAF\n`, with the other STEs), as the earlier embedded libraries do. Before, nothing asked, so a device worked only if the app's "Message Store & Forward" switch had been turned on for it. Without that, the server held none of the app's commands for the device and sent no `SAF END`, and `DASHIO_APP_EVT_SAF_ENDED` came after the 5 s timeout on every connection. The server remembers the request, so the first connection still times out once. The app's switch, once used, overrides the device.

## 0.26.0 (2026-12-01)

- TCP: a client that leaves without closing its connection (out of WiFi range, the app killed) is found and its slot freed, after `CONFIG_DASHIO_TCP_KEEPALIVE_S` (60) of silence and 3 unanswered keepalive probes 10 s apart. `CONFIG_DASHIO_TCP` selects `NET_TCP_KEEPALIVE`. Before, keepalive was asked for but not built, so such a client held its slot until the device restarted; with both slots (`CONFIG_DASHIO_TCP_MAX_CLIENTS`, 2) held, every new client was accepted and closed at once.
- With BLE security, `WHO` reports the security level (`S1`, `S2`) over BLE only. It went on every connection, and the Dash app starts the security handshake on a TCP connection that reports one, which the device only does over BLE: the app found the device over TCP but never downloaded its layout.
- Alarms are no longer lost while the Dash server isn't connected (`CONFIG_DASHIO_CONNECT_ON_ALARM`, on by default). `dashio_send_alarm()` holds the alarm (`CONFIG_DASHIO_ALARM_QUEUE_LEN`, 4) and the device connects for it: the server transport it last had on is turned on (and off again once the alarms are sent) if the application had turned it off, a reconnect's wait is cut short, and in flight mode it waits for flight mode to end. Held alarms go after ONLINE and WHO. Before, an alarm sent while offline was dropped with no error, which lost a task's alarms on an intermittently connected device; and an alarm sent on `MQTT_CONNECTED`, before the library's ONLINE and WHO, could be lost too (seen with `samples/mqtt_history` on a reconnect).

## 0.25.0 (2026-12-01)

- Tasks (`CONFIG_DASHIO_TASKS`, off by default): the Dash app sends the device small pieces of logic (`DATA TSK`), each triggered by one control's messages (the device's state, the app's message, or both) or by a `CLK` schedule. A task's nodes only take inputs from earlier ones, so it can't loop: inputs, constants, other controls' states, the time, arithmetic, comparisons with a reset (hysteresis), logic, edges, median, the Modbus maps' adaptive gate, rate limits and text, and outputs that send alarms, event log entries, time graph points and other controls' read-backs, or call the firmware's functions. New: `include/dashio_tasks.h`, with `DASHIO_TASK_CALL_DEFINE()` to give tasks a function by name, and `docs/tasks.md`. The tasks are kept in settings and replaced as a set, so a failed update leaves the old ones running. With the defaults they cost about 23 KB of RAM and 26 KB of flash (nRF5340); received messages grow to carry a task's JSON (`CONFIG_DASHIO_TASK_JSON_SIZE`). Sending to another device isn't in this version.

## 0.24.1 (2026-11-27)

- `CONFIG_DASHIO_BUFFERS_IN_PSRAM` follows `CONFIG_SOC_FAMILY_ESPRESSIF_SPIRAM`, the name Zephyr main now uses for ESP32 PSRAM. Before, it depended on `CONFIG_ESP_SPIRAM`, which main deprecates, so an app that set the new name lost the library's PSRAM buffers without a warning. Apps that set `CONFIG_ESP_SPIRAM=y` still get them (it turns the new symbol on), with Zephyr's deprecation warning; the docs and samples use the new name.

## 0.24.0 (2026-11-25)

- LTE: each modem has a publish limit, `CONFIG_DASHIO_EG800G_MAX_PUBLISH_LEN` (1500, Quectel's figure) and `CONFIG_DASHIO_SIM7672_MAX_PUBLISH_LEN` (4095). Before, the EG800G published its whole queue, up to 4 KB, in one `AT+QMTPUBEX`, and stored-history uploads sent 4 KB packets, which the module doesn't take: the packet never arrived, so a device with a large backlog never uploaded it. Now:
  - stored-history uploads over LTE are no larger than the limit, whatever `CONFIG_DASHIO_DSM_SDU_PACKET_SIZE` says (WiFi and BLE keep 4096);
  - queued messages are published in groups of whole messages up to the limit, and one message longer than it is refused with `-EMSGSIZE` as it's queued. A queued payload is no longer published twice when the AT channel was busy at its first try;
  - an EG800G payload the module answers with `ERROR` three times is dropped. Before, it was resent every second, and after 10 errors the module was reset, indefinitely;
  - payloads are logged from their first 60 characters: Zephyr's deferred logging drops a message over its buffer, so logging a whole 4 KB payload lost the line.
- The modem's firmware revision is logged at startup (`Modem firmware EG800QEULCR01A11M04`), from `AT+GMR` on the EG800G and `AT+CGMR` on the SIM7672, beside the model.
- A layout longer than the limit (the C64 reply to the server's `CFG DASH`) is refused with `-EMSGSIZE`. The LTE sample's layouts fit (`mqtt_history`, 936 bytes); the greenhouse's (about 1.6 KB, a WiFi sample) would not over an EG800G.

## 0.23.1 (2026-11-25)

- `modbus_gateway_din` (dashio-boards `0c621c9`): LTE builds with the EG800G link again. The board's GNSS power domain broke them: the library selects `PM_DEVICE`, and with it Zephyr's default power-domain support referred to a domain driver that wasn't built. The board now turns power-domain support on only with `CONFIG_PM_DEVICE_RUNTIME`, so without it the hog keeps the GNSS off at boot. Don't add `CONFIG_POWER_DOMAIN=y` to get past the error: without runtime PM it powers the GNSS on at boot.
- LTE with certificates: in CERT, a certificate the modem can't be given (e.g. a key that can't be exported) no longer falls back to the password login. As over WiFi, a device with a certificate logs in only with it: an installation's device must never log in under the owner's topics, and the password has usually been erased. The modem doesn't connect, logs why, and backs off as for a refused login (up to an hour, without module resets). PENDING still falls back to the password for an hour, as before.
- A new certificate or login asked for while the modem is backing off (disconnected) is tried at once, not after the rest of the backoff. Before, a reopen while disconnected was dropped.

## 0.23.0 (2026-11-25)

- A control ID longer than 8 characters (`DASHIO_CONTROL_ID_LEN`) is refused with `-EINVAL` and an error naming it, and a layout with one fails the build (`dashio_layout_gen.py`), as python-dashio refuses it. Before, the ID was cut to 8 characters, so the app never matched the messages to its control and the update was silently lost. Other fields were cut too and now go whole, or the send fails with `-ENOMEM`: the NAME reply cut the device name to 24 characters (WHO sends up to 47), time graph line IDs to 8 and line names to 48, and a CFG reply's app ID to 25.
- Numbers go as python-dashio's `format_value()` sends them, to 5 significant digits (6 in tables): `7`, `42.5`, `0.75`, `123456` is `1.2346e+05`. Before, they were padded and had two decimal places (` 7.00`, `42.50`), and anything below 1 was sent with an exponent (`7.50e-01`). **Behavior change:** a value with more than 5 significant digits is rounded to 5 (12345.67 goes as `12346`). Values below 1e-11 go as `0` (it was 1e-10).
- Formatters whose message didn't fit the buffer returned the length it would have had, not `-ENOMEM`, for dials, knobs, sliders, bars, selectors, time graph deletes and DATA messages. The fields' old limits kept these from overflowing; they all check now.
- Removed unused internal formatters (LOG, MAP and TGRPH history headers and time graph request messages).

## 0.22.1 (2026-11-24)

- `modbus_gateway_din` (dashio-boards `55ff6c3`) builds MCUboot without its GPIO expander's driver, so a `--sysbuild` with MCUboot links without `-Dmcuboot_CONFIG_GPIO_PI4IOE5V6408=n` or an app-level `sysbuild/mcuboot.conf`. The `mqtt_history` README no longer passes it.
- The same board sets the LC76G GNSS's UART buffers (512 / 128 bytes) itself, so a GNSS application without LTE starts the GNSS. The library keeps its defaults for other boards with an EG800G.

## 0.22.0 (2026-11-24)

- Uploads of stored values (DATA SDU UPDATE) list only their own lines, tracks and logs in `controlInfo`, as the Data Updater spec says, not every stored control. Before, every UPDATE repeated every control's entry, so a packet with many lines had little room for values, and the full info with names and colours could fill the packet by itself, which ended the upload with `-EMSGSIZE` at every connection. A control's entry now goes in with its first value in each UPDATE, and its full info (when the server asks for it) only until an UPDATE carrying it is acknowledged, after a retry too. Only the Kconfig limits now refuse a control.
- `CONFIG_DASHIO_DSM_SDU_PACKET_SIZE` (default 4096, as before) sets the largest UPDATE, e.g. 1500 for a Quectel EG800 modem's publish limit. Smaller means more round trips, nothing else.
- `tests/dsm` (Twister, `native_sim`): uploads under a 1500-byte limit, with seven lines' full info, a NACK and a cleared line, checking each UPDATE's size, hash and JSON.

## 0.21.0 (2026-11-24)

- `dashio_init()` keeps the CPU busy for a tenth of the time it did: on an ESP32-S3 gateway with WiFi, LTE, TCP, BLE and certificates, 0.1 s instead of 1.2 s, and it returns after 1.7 s instead of 2.5 s. Threads of lower priority than the caller no longer starve at boot. With NVS, each `settings_load_one()` read every stored name again, and so did each `psa_ps_get()` of the WiFi and Dash credentials. Now:
  - the library turns on NVS's lookup cache (`CONFIG_NVS_LOOKUP_CACHE`, 512 bytes of RAM), which makes every settings read several times faster, Bluetooth's and protected storage's included;
  - the layouts' sizes and hashes, the device name and type, and the provisioning settings are picked up by settings handlers during the one `settings_load()`, instead of being read again one by one.
- `docs/api.md` says how long `dashio_init()` takes, how much of it is busy, and how to keep time-critical threads running.

## 0.20.0 (2026-11-24)

- The device's name is forgotten when firmware with another device type starts. A name set from the app used to outlive a change of product, so new firmware showed the old product's name until the app sent `?`. The type is stored in settings (`dashio_cfg/device_type`) when it changes. A device with no type stored, such as one updated from an earlier release, keeps its name. Other settings (WiFi, the Dash login, BLE keys, provisioning) are kept.
- No error is logged at boot for a device with no name set from the app.
- The library builds without warnings, except the OTA manager's deprecated MCUboot macros. Removed: the unused BLE pairing callbacks, which were never registered (BLE security is S1/S2). Fixed: `-Wtype-limits` with a layout that has no Menus or ButtonGroups, and in the colour and chart line type names on NCS; unused table parameters.
- Docs: text sent to the Dash app should be ASCII, as the apps currently drop non-ASCII characters such as `°` (`docs/controls.md`).

## 0.19.0 (2026-11-17)

- Certificates: on a board with an LTE modem (the devicetree's `lte_io`), the key is exportable even in a build without LTE (`CONFIG_DASHIO_CERT_KEY_EXPORTABLE`), so a firmware update from WiFi to LTE logs in with the same certificate. Before, a key made by a WiFi build couldn't be exported, and an LTE build couldn't use it. Such a key now gives a log line saying the device needs a Dash login from the app, instead of `Can't export the key: -0x3f00`.

## 0.18.0 (2026-11-17)

- Installations: a device on certificates can fill a role in a business's installation, an account of its own (`inst-` and 12 hex digits). `CONFIG_DASHIO_INSTALLATION`, on with `CONFIG_DASHIO_CERT`; `docs/installations.md`. The Dash app writes the installation on site (`INS UPDATE`, answered with 420 outside CERT, 421 for a bad value, 422 if it can't be stored) and reads it back (`INS REQUEST INFO`); the Dash server moves a device to another (`SVR_MOVE`). A certificate session's topics and will then go under the installation's account, and after each `WHO` the device reports its role (`SVR_ROLE`), again after 60 s without an answer, doubling to an hour. Until the server answers under the new account the device keeps the last one the server confirmed (through further moves meanwhile), and goes back to it, with ERR 423, if the broker refuses the new account's control topic: for an UPDATE as well as a move, which the spec only has for moves. The server sends a device home with `SVR_MOVE` and no account (unassigned, or the installation retired): it clears its installation once it hears from the server under its owner's username. `NOT_INSTALLATION` during a move goes back as a refusal does, and so does silence: nothing from the server within 60 s of connecting under the new account, which is how a SIM7672 move is caught, as the module reports a refused subscription as accepted. Refused with nowhere to go back to, the device stays, backing off to an hour, with `MOVE_FAILED`. A new Dash login from the app leaves the installation. `dashio_installation_get()`, `dashio_installation_metadata()`, events `DASHIO_APP_EVT_INSTALLATION_SET` and `_STATUS`. Over WiFi/Ethernet MQTT and both LTE modems.
- A refused subscription to the control topic (SUBACK 0x80) ends the MQTT session and backs off, instead of staying connected without receiving anything. On LTE the modem's session is closed first (`CMQTTDISC`, `QMTCLOSE`): before, the reconnect found it still open. The EG800G took a refused subscription (`+QMTSUB: 0,<id>,0,128`) as accepted. The modems count a refused subscription as a failed connection (their failure count was cleared on connecting, so the backoff never grew), and with no prefix to go back to back off to an hour without module resets.
- The EG800G uses MQTT 3.1.1, as the SIM7672 and WiFi do: it was on the module's default, 3.1, whose SUBACK can't refuse a subscription, so the broker answered a denied one as granted.
- Fixed: a request to reopen the LTE modem's MQTT session (a new certificate, a new installation) was lost if it came while an AT command was waiting for its reply, e.g. the registration poll every 10 s. It now waits for the channel.
- Fixed: with `CONFIG_DASHIO_APP_SET_WIFI` or `_APP_SET_DASH_LOGIN`, every library file included Zephyr's `psa/protected_storage.h`, whose stubs give unused-parameter warnings, which fail a build with `-Werror -Wextra` (as Twister builds).

## 0.17.3 (2026-11-16)

- Fixed: an LTE modem's `+CME ERROR` was logged with the wrong text for every code the library names (`SIM busy`, `PLMN not allowed`, ...): whatever was left in the buffer, often part of an earlier reply. It now logs the code and its name, e.g. `CME error: 14, SIM busy`.

## 0.17.2 (2026-11-16)

- Fixed: on the ESP32-S3, an LTE modem's replies could arrive a line late, so its AT commands timed out and the modem was power-reset over and over without ever connecting. A modem left running while the ESP32 resets (after a firmware update, say) echoes the ROM's boot text into the modem UART's 128-byte receive FIFO before the library starts, and after that overflow the FIFO held back its last bytes until more arrived. The library now empties the FIFO when it starts the UART and before each modem start. Once it happened, it kept happening on every later reset until the gateway was unplugged.
- Fixed: the LTE modem's model check took an unsolicited line arriving during `AT+CGMM` (the EG800G's `+QIND: SMS DONE`) for the model, and turned LTE off until the next restart with `DASHIO_APP_EVT_LTE_ERROR` -ENODEV.
- Fixed: the modem drivers took `+CPIN: READY`, which the modem also sends unprompted at start-up, as the end of the command in progress, and started the next one before its reply. Every later reply was then matched to the command after its own, until a command timed out and the modem was reset.

## 0.17.1 (2026-11-10)

- Turning the Dash server connection off (`dashio_mqtt_enable(false)`, `dashio_lte_enable(false)`) sends the messages already queued for it before OFFLINE and the disconnect. Before, a device that disconnected on `DASHIO_APP_EVT_SAF_ENDED` could lose its reply to the server's `CFG` request for the layout (a few KB, queued just before), and over LTE anything not yet handed to the modem; MQTT waits up to 5 s for them.

## 0.17.0 (2026-11-10)

- WHO names the layout by its hash: with one layout, the layout field is `#` and the 64-bit FNV-1a of the C64 as 16 hex digits, in place of its cfgRev, so the Dash app sees a changed layout without the revision being raised. `CONFIG_DASHIO_LAYOUT_HASH`, on by default. With two or three layouts WHO still sends their revisions, as the app compares the hash with the layout for its own number of columns. Breaking for Dash app releases before November 2026: they take a hash as no layout, and older Android ones leave the device out of BLE and TCP scans; turn the option off for them.
- A `CFG` request from the Dash server (ID `DASH`) is answered with the layout itself on the announce topic, so the server can keep a copy for phones to fetch while a store and forward device is offline.
- Fixed: `fnv1a_hash()` took strings of 16 bytes or fewer last byte first, so it wasn't FNV-1a for them: a layout download or firmware update whose last chunk was 1 to 16 bytes long got a hash the app or the device refused.

## 0.16.1 (2026-11-09)

- The Dash Device boards in dashio-boards are renamed: `esp32s3_dash_device_base` is now `esp32s3_dash_device_mini`, and `_can` is `_mini_can`, with new `_mini_lora` and `_mini_rs485` boards and a `dio_sensor` shield. `modbus_gateway_din` has revisions `@1` and `@2` (the default). The greenhouse sample builds for `esp32s3_dash_device_mini`. Breaking for builds that name the old boards.

## 0.16.0 (2026-11-06)

- Store and forward: on each connection to the Dash server, the states it keeps go in PKG messages, as a STATUS reply's do, instead of as plain messages one after another. The server now stores the reports in a PKG.
- `DASHIO_APP_EVT_SAF_ENDED`: with `SAF` in a layout, the Dash server ends the commands it held for the device with `SAF END`, and the event says they've all been to the application's handlers, so a device that only connects now and then knows when it can disconnect without losing them. One per connection to the server: `value` 0, `-ETIMEDOUT` when no `SAF END` comes within `CONFIG_DASHIO_SAF_END_TIMEOUT` seconds (5) of connecting, or `-ENOTCONN`. `samples/mqtt_history` disconnects once both it and `STORE_UPLOAD_ENDED` have come.

## 0.15.0 (2026-11-05)

- Certificates (`CONFIG_DASHIO_CERT`, off by default): the device logs in to the Dash server with its own ECC P-256 key and a certificate DashIO signed for it, on port 8885, instead of its owner's password. It asks the server for its first certificate over the password login (`CONFIG_DASHIO_CERT_AUTO_ISSUE`), and erases the stored password once the certificate login works. The CRT messages for the Dash app (REQUEST INFO and CSR, UPDATE) are answered too. New events `DASHIO_APP_EVT_CERT_INSTALLED` and `_CERT_REFUSED`; `DASHIO_APP_EVT_SERVER_LOGIN_REFUSED` gives 420 for a refused certificate. The certificate is renewed in its last year (`CONFIG_DASHIO_CERT_RENEW_DAYS`), keeping the old one until the new one has logged in. Over WiFi/Ethernet, and over LTE (SIM7672, EG800G), where the modem is given the key, certificate and CA for its own TLS; see `docs/certificates.md`.
- LTE: the modem's AT log no longer hides a whole MQTT connect line, only the password.
- With TCP and MQTT both on, the library raises Zephyr's `CONFIG_NET_MAX_CONTEXTS` from 6 to 10. TCP's listener and clients, MQTT, DNS and the mDNS responder needed about 6, so a TCP client connected while MQTT reconnected left it without a socket (`-ENOENT`), and with two clients it couldn't reconnect at all.
- EG800G: after a query's result line (`+QURCCFG:`, `+CGDCONT:`), the driver now waits for its `OK` before the next command. The EG800Q sends the `OK` afterwards, and moving on at the result line left every later command one reply behind.

## 0.14.0 (2026-11-04)

- The storage manager's upload follows the Data Updater spec's current SDU format. A map point's values are sent as strings, without the `"time"` field the server ignores. A map's tracks are listed under the map in the upload's request. New: `dashio_store_add_map_position()`, a map track for which the server keeps only the latest position (`"action":"replace"`), and `dashio_store_clear_time_graph_line()`, `dashio_store_clear_map_track()` and `dashio_store_clear_event_log()`, which have the server delete what it holds for a line, track or log at the next upload (`"action":"delete"`), stored in order with the values. See `docs/storage.md`.
- Fixed: a stored map with more than one track compared each value against every track's latest time on the server, not its own track's, so values could be left out. An upload that found nothing newer than the server's left those entries unacknowledged, so every later upload scanned them again, and the ring counted them as unsent when it overwrote them (`STORE_DATA_LOST`). They count as uploaded now.
- Firmware updates: a request the device turned down (another device type, manufacturer or model, or a version that isn't newer) still left it taking chunks, and chunks were written with no request at all; only MCUboot's signature check stood in the way. The update slot is opened, and chunks taken, only once the request has passed its checks (or the Dash server's SVR_INFO has, for an update from the server); other chunks are refused (`DATA_NOT_RECEIVING`). `DASHIO_APP_EVT_OTA_STARTED` likewise comes only for an accepted update.
- With the storage manager, the Dash server's history could lose stored values for good: a time graph point, event log entry or map waypoint sent live after connecting, but before the upload, made the server count the stored values older than it as received, so the upload skipped them. Seen on `samples/mqtt_history`, whose reading every minute met a connection now and then: 9 values lost. A stored line's, log's or track's live values now go to the server only once an upload on that connection has completed (BLE and TCP get them at once), and in the upload before that. See `docs/storage.md`.

## 0.13.0 (2026-11-04)

- Store and forward works on the device. With `SAF` in a layout's `deviceSetup`, the states the Dash server keeps (Audio Visual, Button, Text Box, Dial, Colour, Knob, Selector, Slider, Direction) always go to the server, not only while an app watches, and all of them go on each connection to it, so the app sees the device's latest state while it's offline. Before, the store only had what was sent while an app watched. The build warns if `SAF` is offered without a Dash server connection. See `docs/api.md`.
- `CONFIG_DASHIO_BLE_BUTTON_DEFAULT_ON`: BLE Button Enable starts on, from the first boot, so with the board's `ble-sw` button BLE only runs after a press. Without `CONFIG_DASHIO_APP_SET_BLE_BUTTON` the app can't turn it off.
- `samples/mqtt_history` is a temperature logger that connects now and then: with `storage.conf` it connects to the Dash server every 10 minutes ("Connect every" in the app), lets the server take the stored readings, and disconnects; it offers `SAF`, so its settings (Log every, Connect every, Alarm above) can be changed while it's offline; it sends a "Too hot" alarm, connecting at once if it must; Bluetooth only after a press of the BLE button; the library's events in the app's debug log. Its layouts are cfgRev 4.

## 0.12.0 (2026-11-04)

- The serial connection, `CONFIG_DASHIO_SERIAL`: the Dash protocol on the UART the devicetree's `dashio-serial` alias names, for a PC, gateway or PLC wired to the device. A local connection like TCP: broadcasts, STATUS, Menu and provisioning replies, and the device's settings. `dashio_serial_enable()`, and `dashio_connected(DASHIO_SERIAL_CONN)`.
- `tests/protocol`: the protocol checked over the serial connection with pytest, under Twister on `native_sim` (with and without the address sanitizer): WHO, CONNECT, STATUS, each control's round trip, Menus and ButtonGroups, NAME, messages split across writes or several in one, and bad messages.
- Breaking, for code that relied on it: `dashio.h` no longer includes `<zephyr/posix/sys/time.h>` (it only needs `time_t`), so it builds with a C library without POSIX, e.g. `native_sim`'s host one. Include it yourself if you use POSIX time functions.
- The samples' `sample.yaml` lists are YAML lists, which Twister on Zephyr main requires.

## 0.11.3 (2026-11-04)

- With TCP, `CONFIG_ZVFS_POLL_MAX` defaults to 8. Zephyr's socket service polls the mDNS responder's and the DNS resolver's sockets together, and with its default of 3 the mDNS responder didn't start (the device wasn't announced as `_DashIO._tcp`) and DNS lookups failed, so MQTT couldn't reach the Dash server. Found on `native_sim`.
- MQTT logs the resolver's `errno` when the Dash server's name can't be looked up.

## 0.11.2 (2026-11-04)

- The main thread's stack defaults to 2 KB with the library. Mbed TLS's boot-time init, secure storage and `dashio_init()` use 1.4 KB of it; on a board with Zephyr's 1 KB default (found on a Teensy 4.1) it overflowed before `main()` and the board reset in a loop. An application's or board's own setting still wins.
- TCP and MQTT select `CONFIG_EVENTS`, which they use. Builds without WiFi (e.g. Ethernet) failed to link; WiFi turned it on by chance.
- `samples/mqtt_history` builds for a Teensy 4.1 (`teensy41`): the Dash server over Ethernet, TCP for the app, the console on USB.

## 0.11.1 (2026-11-03)

- The library's own work (LTE's registration check, GNSS fixes and restarts, the `ble-sw` button, flight mode, OTA's confirm and finish) runs on the library's work queue instead of Zephyr's system work queue, whose stack is 1 KB on the ESP32. Events published from that work run the application's listeners on the same stack, so a listener doing much could overflow it, as the WiFi retry did (fixed in 0.9.0).

## 0.11.0 (2026-11-03)

- WiFi: after a wrong password, retries back off to an hour rather than 5 min; new credentials from the app are still tried at once.
- `dashio_lte_retry_now()`: end the hold after the network refused the SIM, subscription, APN or PLMN, and start the modem now.

## 0.10.0 (2026-11-03)

- `DASHIO_APP_EVT_STORE_UPLOAD_ENDED` follows every connection to the Dash server: also when the server never sets the clock (`-ETIMEDOUT`) or the connection drops before the upload starts (`-ENOTCONN`). Before, a server that didn't answer CLK gave no event.
- `dashio_store_uploading()`: whether the upload is under way.
- `docs/storage.md`: a connection that's only on now and then, turned off when the upload ends.

## 0.9.0 (2026-11-03)

The first versioned release of the native Zephyr module. Since the old `v0.85` tag, the library has been reworked into Zephyr's own facilities (net_buf, zbus, k_mem_slab, settings, work queues, iterable sections) with no heap use in its own code.

**Connections:** BLE (with S1/S2 security), TCP, MQTT to the Dash server over WiFi, and LTE through SIM7672 or EG800G modems as a connection of its own (one Dash server connection at a time). Turn each on and off at run time; network up/down through Zephyr's connection manager.

**Features:** controls with layout-sized state slots, STATUS in PKG messages, Menus, ButtonGroups and the provisioning menu (generated from the layouts at build time), the storage manager (time graphs, event logs and map tracks kept in flash and uploaded to the Dash server), OTA through MCUboot, the clock (Dash server, app, RTC), GNSS, flight mode, the BLE button, events on zbus, the Dash app's debug log (`DASH_DBG`).

Recent additions:

- `dashio_device_name()`; a NAME of `?` restores the default name, whose `%s` becomes the device ID.
- `dashio_send_debug_log()` (`CONFIG_DASHIO_DEBUG_LOG`).
- `CONFIG_DASHIO_LAYOUT_DIR`: a layouts directory per build.
- `CONFIG_DASHIO_DSM_MAX_EVENT_LOGS` and `CONFIG_DASHIO_DSM_MAX_LOG_LINES`.
- `CONFIG_DASHIO_EG800G_LTE_BAND_MASK`.
- S2 BLE keys are cleared when the Dash account changes.
- `CONFIG_DASHIO_OTA_CONFIRM_DELAY` / `_CONFIRM_BY_APP`, `dashio_ota_pending()`, `dashio_ota_confirm()`.
- `dashio_version.h`.
- `CONFIG_DASHIO_DEBUG_EVENTS`: the library's events, as lines in the Dash app's debug log (`DASH_DBG`).
- `DASHIO_APP_EVT_WIFI_CONNECT_FAILED` (why: wrong password, network not found...), `dashio_wifi_configured()`, `dashio_wifi_rssi()`.
- `DASHIO_APP_EVT_SERVER_LOGIN_REFUSED` (WiFi and LTE). `LTE_DISCONNECTED` says why (`-ENETDOWN`, `-ECONNRESET`), and `LTE_POWERED_DOWN` gives `-EACCES` after the network refused the SIM, subscription, APN or PLMN.
- Storage manager events: `DASHIO_APP_EVT_STORE_UPLOAD_ENDED` (an upload to the Dash server ended, also when the server doesn't answer; it replaces `dsm_register_finished_handler()`), `_STORE_DATA_LOST` (unsent values overwritten) and `_STORE_CLOCK_BEHIND` (values refused, the clock is before the newest stored).
- LTE: when the Dash server can't be reached, the modem is reset at the 6th failed attempt, then retried every 1 to 5 min, with further resets 15 min to 3 h apart. A refused login backs off to an hour without resets. (The EG800G's radio cycle is gone.)

Fixed recently:

- WiFi: a retry after a failed connection (e.g. a wrong password) read the stored login on the system work queue, whose 1 KB stack the secure storage decryption overflowed into `main`'s: the device hung. Retries run on the library's own work queue now.
- WiFi: a new login from the app waited out the old login's retry delay (up to 5 min) before its retries; it starts the backoff again.
- EG800G: a dropped MQTT connection wasn't reported, so after the reconnect the device didn't send ONLINE, WHO, STE or CLK, and the storage manager didn't upload. The LTE connection also checks each second for a drop the driver didn't report.
- A crash in the storage manager's upload when the Dash server answered `sendAll` for an event log with no history.
- LTE: an MQTT retry that met a busy AT channel waited its whole delay again, so a long delay could miss every time.
- SIM7672: a factory-fresh module was never given the APN, and the network refused it.
- LTE: the modem's debug log printed the Dash password in the MQTT login.

**Breaking, for code written against the earlier library:** handlers are defined with `DASHIO_HANDLER_DEFINE()` / `DASHIO_DEFAULT_HANDLER_DEFINE()` (`dashio_register_handler()` is gone); `dashio_init()`'s device name is now a default that isn't saved at first boot.
