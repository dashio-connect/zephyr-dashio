# Configuration

The library is configured with Kconfig, in your application's `prj.conf`. Everything is off by default except BLE. This page lists the options by feature, then what each feature costs in RAM, and how to cut it.

## Features

| Feature | Kconfig | Notes |
|---|---|---|
| The library | `CONFIG_DASHIO` | Selects settings, NVS, zbus, net_buf, hwinfo, the JSON library and float printf |
| Bluetooth LE | `CONFIG_DASHIO_BLE` | On by default. `CONFIG_DASHIO_BLE_MAX_CLIENTS` phones at once (2) |
| BLE and TCP security | `CONFIG_DASHIO_BLE_SECURITY`, `CONFIG_DASHIO_TCP_SECURITY`, `CONFIG_DASHIO_SECURITY_S2` | [security.md](security.md) |
| NFC tag | `CONFIG_DASHIO_NFC`, `_URL`, `_TAP_KEY`, `_TAP_KEY_TIMEOUT` | nRF Connect SDK and a Nordic SoC with NFC: a phone held to the device reads a URL with its ID and a tap key for the security handshake. [nfc.md](nfc.md) |
| WiFi | `CONFIG_DASHIO_WIFI` | Selects networking. Reconnects by itself |
| WiFi power save | `CONFIG_DASHIO_WIFI_POWER_SAVE` | Off by default, so the radio stays on. On saves power, but with some access points an ESP32 then gets its messages up to 10 s late: try it with the ones it will use |
| Ethernet | `CONFIG_DASHIO_ETHERNET` | Selects networking |
| TCP (the local network) | `CONFIG_DASHIO_TCP` | Port `CONFIG_DASHIO_TCP_PORT` (5650), announced with mDNS as `<device ID>.local` (`CONFIG_DASHIO_TCP_MDNS_DEVICE_ID`, on), listening while the network is up, on IPv6 as well as IPv4 when the stack has IPv6. `CONFIG_DASHIO_TCP_MAX_CLIENTS` (2); a client silent for `CONFIG_DASHIO_TCP_KEEPALIVE_S` (60) is probed, and dropped if it's gone |
| Serial (a wired host) | `CONFIG_DASHIO_SERIAL` | The Dash protocol on the UART the devicetree's `dashio-serial` alias names, e.g. `aliases { dashio-serial = &uart1; };`, for a PC, gateway or PLC wired to the device, and for tests. Use a UART of its own, not the console: on a USB-only board, a second CDC ACM port, with the application registering every port (Zephyr's `CONFIG_CDC_ACM_SERIAL_INITIALIZE_AT_BOOT` registers only the first; `tests/protocol/src/usb.c` shows how). `CONFIG_DASHIO_SERIAL_RX_BUF_SIZE` (256) and `_TX_BUF_SIZE` (512); a message waits up to 500 ms for room, then is dropped whole |
| MQTT (the Dash server) | `CONFIG_DASHIO_MQTT` | TLS to the Dash server over WiFi or Ethernet. Reconnects by itself |
| Certificates | `CONFIG_DASHIO_CERT`, `_AUTO_ISSUE`, `_RENEW_DAYS`, `_KEEP_PASSWORD` | Log in to the Dash server with the device's own key and certificate instead of the owner's password, over WiFi/Ethernet or LTE. About 8 KB of RAM. [certificates.md](certificates.md) |
| Installations | `CONFIG_DASHIO_INSTALLATION` (y with certificates) | Fill a role in a business's installation: topics under its account, a role report on each connection. [installations.md](installations.md) |
| GNSS (with LTE) | `CONFIG_DASHIO_GNSS_MODE_*`, `_INTERVAL`, `_MAP_ID`, `_TRACK_ID` | The modem's GNSS: its mode unless the app sets it, and a Map for each fix ([api.md](api.md#gnss)) |
| LTE (the Dash server) | `CONFIG_DASHIO_LTE`, `CONFIG_DASHIO_MODEM_SIM7672` / `_EG800G` / `_AUTODETECT` | The Dash server through an LTE modem, which runs MQTT and TLS itself, so no IP stack or TLS on the device. The modem choice decides which drivers are built (`_AUTODETECT`: both, chosen by the board's module ID pins); a fitted modem that isn't the one chosen stays off. Needs the zephyr-dashio-modem module (the drivers) in the west manifest, and in the devicetree the modem's UART (the `dashio,modem-uart` chosen node, else the `uart0` node label; an nRF54 needs the chosen node) and an `lte_io` GPIO expander (see `samples/mqtt_history`) |
| LTE publish limit | `CONFIG_DASHIO_EG800G_MAX_PUBLISH_LEN` (1500), `CONFIG_DASHIO_SIM7672_MAX_PUBLISH_LEN` (4095) | The most one MQTT publish through the modem carries. Longer messages are refused (`-EMSGSIZE`), queued ones go in groups of whole messages up to it, and stored-history uploads are no larger. The EG800G's 1500 is Quectel's figure; one module took about 2000 |
| LTE APN and network | `CONFIG_DASHIO_LTE_APN`, `CONFIG_DASHIO_LTE_PLMN` | The SIM's APN and the network to register on (e.g. `"00101"`), unless the app sets them (`CONFIG_DASHIO_APP_SET_LTE`). Empty: the network's default APN, and the modem chooses the network. A roaming IoT SIM may need both: other operators' cells can refuse it |
| WiFi and LTE together | `CONFIG_DASHIO_MQTT` and `CONFIG_DASHIO_LTE`, `CONFIG_DASHIO_DASH_SERVER_DEFAULT_WIFI` / `_LTE` | One Dash server connection at a time: the default is on at startup; switch with `dashio_mqtt_enable()` and `dashio_lte_enable()` ([api.md](api.md#turning-connections-on-and-off)). See `samples/mqtt_history/wifi_lte.conf` |
| Settings from the app | `CONFIG_DASHIO_APP_SET_NAME`, `_APP_SET_WIFI`, `_APP_SET_DASH_LOGIN` | The device name, WiFi network and Dash server login. Credentials are kept in secure storage (`CONFIG_DASHIO_SECURE_STORAGE`) |
| More settings from the app | `CONFIG_DASHIO_APP_SET_BLE_BUTTON`, `_APP_SET_LTE`, `_APP_SET_GNSS`, `_APP_SET_FLIGHT_MODE` | BLE Button Enable, LTE PLMN and APN, GNSS, flight mode: stored for your application ([api.md](api.md#settings-in-the-provisioning-menu)) |
| Flight mode turns the radios off | `CONFIG_DASHIO_FLIGHT_MODE_RADIOS_OFF` | WiFi, MQTT or LTE, TCP and BLE off in flight mode, until the `ble-sw` button or `dashio_set_flight_mode(false)` ends it |
| A built-in Dash login | `CONFIG_DASHIO_DASH_USERNAME`, `CONFIG_DASHIO_DASH_PASSWORD` | Instead of setting it from the app |
| Reset from the app | `CONFIG_DASHIO_APP_RESET`, `CONFIG_DASHIO_APP_FACTORY_RESET` | [api.md](api.md#reset-and-factory-reset) |
| A hardware RTC | `CONFIG_DASHIO_RTC` | On when the board's devicetree has an `rtc` alias to an RTC device: the clock is set from it at startup, and it from the clock ([api.md](api.md#the-clock)) |
| Storing history | `CONFIG_DASHIO_STORAGE_MANAGER` | Needs MQTT or LTE and a `dsm_data_partition`. [storage.md](storage.md) |
| Firmware updates | `CONFIG_DASHIO_DATA_OTA` | From the Dash app, with MCUboot: build with `--sysbuild`. `CONFIG_DASHIO_OTA_MANUFACTURER_ID` and `_MODEL_ID` name the device the firmware is for. See [ota.md](ota.md) |
| Tables, charts | `CONFIG_DASHIO_TABLE`, `CONFIG_DASHIO_CHART` | [controls.md](controls.md#tables) |
| Tasks | `CONFIG_DASHIO_TASKS` | Logic the Dash app sends the device, run on a control's messages or a schedule. About 23 KB of RAM with the defaults (less with PSRAM). [tasks.md](tasks.md), which has its sizes |
| Status LEDs | `CONFIG_DASHIO_BLE_LED`, `_TCP_LED`, `_MQTT_LED` | On by default when the board's devicetree has the `ble-led`, `tcp-led` or `mqtt-led` alias: lit while connected, flicking with traffic |
| BLE button | `CONFIG_DASHIO_BUTTON`, `CONFIG_DASHIO_BLE_BUTTON_DEFAULT_ON`, `CONFIG_DASHIO_BLE_BUTTON_TIMEOUT`, `CONFIG_DASHIO_BUTTON_FACTORY_RESET` | On by default when the board's devicetree has a `ble-sw` alias to a `gpio-keys` button: with BLE Button Enable on, BLE runs only after a press; a 10 s hold factory resets. `_DEFAULT_ON` starts BLE Button Enable on, and without `CONFIG_DASHIO_APP_SET_BLE_BUTTON` keeps it on ([api.md](api.md#settings-in-the-provisioning-menu)) |
| The device's screen | `CONFIG_DASHIO_DISPLAY`, `_MINI`, `_<control type>` | The layout on a screen of the device's own, with LVGL; needs `zephyr,display` chosen. Its RAM is mostly what it keeps of each control: [display.md](display.md#ram) |
| Store and forward | `CONFIG_DASHIO_SAF` | For a device that only connects now and then: the Dash server keeps the app's commands and the device's last states. Needs MQTT or LTE. [api.md](api.md#store-and-forward) |
| Layouts | `CONFIG_DASHIO_CFG_FILE_COLUMN_1` (on), `_2`, `_3` | [layouts.md](layouts.md) |
| Product type | `CONFIG_DASHIO_SETUP_PRODUCT_TYPE` (empty) | [layouts.md](layouts.md#what-the-app-offers) |

The device tells the app which of these are on: see [layouts.md](layouts.md#what-the-app-offers).

### Logging

The library logs nothing by default. Each part has a level, from 0 (off) to 4 (debug): `CONFIG_DASHIO_LOG_LEVEL` (the core), `_BLE_LOG_LEVEL`, `_NETWORK_LOG_LEVEL`, `_TCP_LOG_LEVEL`, `_SERIAL_LOG_LEVEL`, `_MQTT_LOG_LEVEL`, `_MODEM_LOG_LEVEL` (LTE), `_DATA_LOG_LEVEL` (OTA and layouts) and `_RX_MSG_PARSER_LOG_LEVEL`. Level 2 shows warnings, which is a good setting to ship with; 3 shows connections and what the device is doing.

The application's own lines can also go to the Dash app's debug log, with `CONFIG_DASHIO_DEBUG_LOG` and `dashio_send_debug_log()`: see [api.md](api.md#the-dash-apps-debug-log). `CONFIG_DASHIO_DEBUG_EVENTS` sends the library's events there too.

## Sizing

| Kconfig | Default | What it sizes |
|---|---|---|
| `CONFIG_DASHIO_EXTRA_STATES`, `CONFIG_DASHIO_EXTRA_LONG_STATES` | 0, 0 | Control states kept for controls that aren't in a layout. The library makes room for exactly the controls in the `config_N.c64` layouts; a send to any other fails with `-ENOMEM` and an error logged. Long ones are Selectors, TextBoxes and AudioVisuals |
| `CONFIG_DASHIO_MAX_STATE_LENGTH` | `CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH` | The room for each Selector's list, TextBox's text and AudioVisual's URL |
| `CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH` | 1024 | The longest message sent |
| `CONFIG_DASHIO_TX_POOL_SIZE`, `CONFIG_DASHIO_TX_BUF_COUNT` | 8192, 16 | Messages waiting to be sent. When it's full, a send waits up to 500 ms, then fails |
| `CONFIG_DASHIO_RX_BUF_COUNT` | 2 | Messages being received at once, 1 KB each (more with OTA; 2.3 KB with certificates) |
| `CONFIG_DASHIO_RX_STRINGS_SIZE` | 256 (320 with BLE security, 640 with `CONFIG_DASHIO_OTA_DELTA`, 1088 with the storage manager) | Text in each received message waiting for the connection manager. The storage manager needs room for the Dash server's SDU REQUEST, which lists every stored line (up to 1024 bytes); 8 messages can wait, so 1088 costs about 8.5 KB (in PSRAM on an ESP32 with it) |
| `CONFIG_DASHIO_DCM_STACK_SIZE` | 3072 (4096 with BLE security) | The connection manager thread, which runs your handlers |
| `CONFIG_DASHIO_BLE_STACK_SIZE`, `CONFIG_DASHIO_MQTT_RX_STACK_SIZE`, `_MQTT_TX_STACK_SIZE`, `_TCP_*_STACK_SIZE`, `_DSM_STACK_SIZE` | Measured, with a margin | The other threads |
| `CONFIG_DASHIO_MQTT_MBEDTLS_HEAP_SIZE` | 32768 | The TLS heap for the Dash server connection. Verifying the server's certificate peaks at about 26.7 KB: smaller, MQTT doesn't connect (the build warns). Don't set `CONFIG_MBEDTLS_HEAP_SIZE` below it |
| `CONFIG_DASHIO_MQTT_APP_TIMEOUT` | 120 | Seconds after the Dash app's last CONNECT through the Dash server that control updates are still sent to the server; 0 always sends them ([api.md](api.md#updates-to-the-dash-server-only-while-an-app-is-watching)) |
| `CONFIG_DASHIO_ALARM_QUEUE_LEN`, `CONFIG_DASHIO_ALARM_TEXT_LEN` | 4, 96 | Alarms held until the Dash server is connected (`CONFIG_DASHIO_CONNECT_ON_ALARM`, on by default: the device connects for them; [api.md](api.md#controls)) |
| `CONFIG_DASHIO_SAF_END_TIMEOUT` | 5 | Seconds after connecting to the Dash server to wait for its `SAF END`, with `CONFIG_DASHIO_SAF` ([api.md](api.md#store-and-forward)) |
| `CONFIG_DASHIO_OTA_CHUNK_SIZE` | 4096 | The largest firmware update chunk |
| `CONFIG_DASHIO_MODEM_RX_DATA_SIZE` | 4096 | With LTE: the largest data the modem receives in one message. Firmware update chunks over LTE are at most 192 bytes less than this, and at most 3456 with the SIM7672. Each driver keeps receive buffers of 4/3 of it (in PSRAM on an ESP32 with it, `CONFIG_DASHIO_MODEM_BUFFERS_IN_PSRAM`) |
| `CONFIG_DASHIO_SKIP_UNCHANGED_STATES` | y | Not a size: a `dashio_send_*()` that doesn't change the control's state sends nothing (see [api.md](api.md#controls)) |

**Handlers run on the connection manager thread**, so if yours use a lot of stack (large local buffers, `printf` of floats), raise `CONFIG_DASHIO_DCM_STACK_SIZE`.

## What it costs

Measured by building `samples/ble_controls` with each feature added, on Zephyr `main` (ESP32-S3) and nRF Connect SDK v3.4.1 (nRF52840), with the default sizes. "Total" is the change in the whole image's RAM, including the Zephyr subsystems the feature brings in. "Library" is the library's own share.

**ESP32-S3**, internal RAM (`dram0_0_seg`), without PSRAM:

| Build | Total | Change | Library |
|---|---|---|---|
| BLE | 191 KB | | 37 KB |
| BLE + BLE security (S1) | 194 KB | +3 KB | +2.5 KB |
| BLE + WiFi + TCP | 319 KB | +128 KB | +8.5 KB |
| BLE + WiFi + MQTT, settings from the app | 341 KB | +150 KB | +12 KB |
| ... + BLE security S1 and S2 | 344 KB | +3 KB | +2.7 KB |
| ... + TCP | 356 KB | +15 KB | +8 KB |
| ... + storage manager | 372 KB | +31 KB | +31 KB |
| Tables and charts | | +0 | +0, plus each table or chart you declare |

These were measured when the control states were a fixed 13 KB. They're now sized from the layout, which took 13.4 KB off `samples/ble_controls` (4 small states), so every row above is about 13 KB lower.

The step to WiFi and MQTT is mostly not the library: it's the WiFi driver, the network stack, the system heap the ESP32's WiFi and Bluetooth drivers need, and the TLS heap (24 KB when this was measured, 32 KB now). On the nRF52840, BLE alone is 77 KB of RAM and 176 KB of flash; BLE security adds 6 KB of RAM and 27 KB of flash.

**With PSRAM** (`CONFIG_SOC_FAMILY_ESPRESSIF_SPIRAM=y`), `CONFIG_DASHIO_BUFFERS_IN_PSRAM` is on by default and moves the library's buffers, the storage manager's registry and the TLS heap out of internal RAM: BLE + WiFi + MQTT drops from 341 KB to 292 KB, and with the storage manager from 372 KB to 298 KB. Thread stacks and kernel objects stay in internal RAM.

**LTE**, `samples/mqtt_history` with the storage manager on the modbus_gateway_din (ESP32-S3, with PSRAM): WiFi + MQTT 305 KB, LTE instead 210 KB, both (`wifi_lte.conf`) 337 KB, so LTE adds about 31 KB of internal RAM to a WiFi build: the modem thread's stack (8 KB), the UART buffers and the tx thread. The modem's message buffers go in PSRAM. Without PSRAM, both together don't fit the ESP32-S3's internal RAM.

**TCP security** (`CONFIG_DASHIO_TCP_SECURITY`), measured on an ESP32-S3 app with PSRAM, BLE security, MQTT and OTA: +2.5 KB of code, +4 KB of internal RAM (the TCP threads' larger stacks and a session per client), +35 KB of PSRAM. The PSRAM is buffers sized for the longest message, which with OTA is a chunk: a third more for each receive buffer, a third receive buffer, and a buffer each to decrypt and encrypt in. Without PSRAM it's all internal RAM; a smaller `CONFIG_DASHIO_OTA_CHUNK_SIZE` saves most of it ([security.md](security.md#cost)).

### Where the library's RAM goes

In the BLE build, the library's 24 KB or so is:

| | Size | Kconfig |
|---|---|---|
| Control states | 0.5 KB | From the layout: 100 bytes for each control's state (two for a Knob, Slider or TextBox), and `CONFIG_DASHIO_MAX_STATE_LENGTH` for each Selector, TextBox and AudioVisual |
| Messages waiting to be sent | 8 KB | `CONFIG_DASHIO_TX_POOL_SIZE` |
| Connection manager stack, and its queue of received messages | 5.5 KB | `CONFIG_DASHIO_DCM_STACK_SIZE`, `CONFIG_DASHIO_RX_STRINGS_SIZE` |
| Messages being received | 2 KB | `CONFIG_DASHIO_RX_BUF_COUNT` |
| BLE thread stack | 2 KB | `CONFIG_DASHIO_BLE_STACK_SIZE` |
| Layout and data transfer buffers | 2.5 KB | `CONFIG_DASHIO_TX_CHUNK_SIZE`, the rest fixed |

Outside the library, it turns on NVS's lookup cache (`CONFIG_NVS_LOOKUP_CACHE`, 512 bytes for Zephyr's 128 entries, `CONFIG_NVS_LOOKUP_CACHE_SIZE`). Without it every settings read, the library's and protected storage's, scans the whole settings store: on a gateway with certificates, `dashio_init()` kept the CPU busy for 1.2 s instead of 0.1 s.

With MQTT, its two thread stacks (8 KB) and buffers (2 KB) are added. The storage manager's line registry is 17 KB with the default 6 time graphs of 6 lines. It also needs 6 KB more for the queue of received messages, to hold the Dash server's SDU REQUEST (`CONFIG_DASHIO_RX_STRINGS_SIZE`, 1088; the table above was measured before that).

### Cutting RAM

- Leave out what you don't use: TCP alongside MQTT, the storage manager, BLE security.
- On an ESP32 with PSRAM, turn on `CONFIG_SOC_FAMILY_ESPRESSIF_SPIRAM`.
- With firmware updates, lower `CONFIG_DASHIO_OTA_CHUNK_SIZE`: each KB less saves 3.7 KB, and updates take longer.
- Size the storage manager's registry to your time graphs: `CONFIG_DASHIO_DSM_MAX_TIME_GRAPHS` and `CONFIG_DASHIO_DSM_MAX_LINES_PER_TIME_GRAPH`.
- Lower `CONFIG_DASHIO_TX_POOL_SIZE` if you send few messages at once (keep it above `CONFIG_DASHIO_TX_CHUNK_SIZE` + 256, and above 4352 with the storage manager; the build checks).
- Lower `CONFIG_DASHIO_MAX_STATE_LENGTH` if your Selectors' lists, TextBoxes' text and AudioVisuals' URLs are short: each one keeps that much.
- Measure the stacks before cutting them: `CONFIG_THREAD_ANALYZER` reports each thread's use. The defaults were measured on an ESP32-S3, with a margin.
