# zephyr-dashio

A native Zephyr module for the DashIO protocol (Dash IoT app ↔ device over BLE, TCP and MQTT).
User-facing docs are in [README.md](README.md). This file is for working on the library: what
it's aiming for, where things are, and how to build and test it.

## Reference implementations

The protocol behaviour comes from these mature libraries. Check them before inventing anything:

- [python-dashio](https://github.com/dashio-connect/python-dashio): the reference for protocol
  semantics. For example, PKG is in `dashio/package.py`, and STATUS and MENU/BTGP replies are in
  `dashio/device.py` (`_make_status`, `_get_child_states`, `_menu_only_controls`).

## Design principles

- **Track Zephyr main.** The library must build on Zephyr `main` and on the latest nRF Connect
  SDK release, which is a little behind it. When an API is renamed, prefer the spelling both trees
  accept.
- **Use Zephyr's own facilities rather than hand-rolled code.** Before writing infrastructure, look
  for a Zephyr subsystem that does it: net_buf, zbus, k_mem_slab, settings, the JSON library,
  sys/base64, timeutil, SMF, K_THREAD_DEFINE, Kconfig and BUILD_ASSERT. Less library code is
  the goal.
- **Avoid dynamic allocation.** Prefer static pools (`K_MEM_SLAB_DEFINE`, `NET_BUF_POOL_*`) sized
  from Kconfig, and fail cleanly with `-ENOMEM` when they run out.
- Crypto and TLS: both targets use Mbed TLS 4 / TF-PSA-Crypto. Select the TLS version and
  `MBEDTLS_CIPHERSUITE_*` symbols, not individual Mbed TLS internals.
- Coding style: Zephyr's, enforced by `.clang-format` (tabs, 100 columns). See
  [CONTRIBUTING.md](CONTRIBUTING.md).

## Code map

| Area | Files |
| --- | --- |
| Public API (`dashio_init_*` / `dashio_send_*`) | `include/dashio.h` |
| Internal types and helpers | `include/dashio_internals.h` |
| Tx: message pool, control state, zbus publish | `src/dashio_tx_msg_manager.c` |
| Message formatters (`make_*_msg`) | `src/dashio_msg_formatters.c` |
| What the device can do, as WHO's `ds` bits, each from its Kconfig option (a new feature the app must know of takes the next bit, agreed in the protocol spec first) | `src/dashio_device_setup.c` |
| Rx: tokenising and parsing | `src/dashio_rx_msg_parser.c`, `src/dashio_controls.gperf` |
| DCM: init, the work queue every received message and library event runs on, dispatch | `src/dashio_connection_manager.c` |
| Dash server: which of MQTT/LTE is enabled (one at a time), starting them, the app's login, ONLINE/WHO/STE/CLK on connect, whether an app is watching | `src/dashio_server.c` |
| Transports (zbus subscribers) | `src/ble/`, `src/tcp/`, `src/serial/` (`dashio-serial` alias), `src/mqtt/` (`dashio_mqtt_conn.h`), `src/lte/` (`DASHIO_LTE_CONN`, `dashio_lte_conn.h`) |
| Writing a connection: the tx queue, the parser, and the external connection (`DASHIO_EXT_CONN`, `CONFIG_DASHIO_EXT_CONN`, `DASHIO_EXT_CONN_DEFINE()`), one from another module, using only this header; see docs/api.md. `BUS` messages for the secure bus's handler (`DASHIO_BUS_HANDLER_DEFINE()`, taken only from `ENC` or the Dash server) and `dashio_send_to()` | `include/dashio_conn.h`, `src/dashio_bus.c`, `tests/ext_conn` (its loopback, `src/loop_conn.c`) |
| LTE modem drivers (SIM7672, EG800G): not in this repo. They're a separate module, zephyr-dashio-modem (`CONFIG_DASHIO_MODEM`, which `CONFIG_DASHIO_LTE` selects), available from DashIO. The LTE connection talks to them only through `dashio_modem.h` (`dashio_modem_config_t`, the callbacks, and `dashio_modem_received()`, which it defines) | `src/lte/dashio_lte_conn.c` |
| Data/OTA, tables, charts | `src/data_control/`, `src/table_control/`, `src/chart_control/` |
| Storage manager (history for the Dash server, `dashio_store_*`) | `src/dsm/` (`dashio_dsm_port.c` is the glue; `dashio_dsm_log.c` the log on FCB), `include/dashio_sdu.h` |
| Events for the application (zbus `dashio_app_event_chan`), see `docs/api.md` | `src/dashio_app_events.c`, `dashio_app_event()` calls where things happen |
| Status LEDs (`ble-led`, `tcp-led`, `mqtt-led` aliases) | `src/dashio_led.c` |
| The device's own screen (`CONFIG_DASHIO_DISPLAY`, in progress): a connection (`DASHIO_DISPLAY_CONN`) that decodes the device's messages, the layout's tables written at build time, and the views drawn with LVGL (a widget per control type, `DASHIO_DISPLAY_WIDGET_DEFINE`) | `src/dash_display/` (a file per control type in a view, built when its `CONFIG_DASHIO_DISPLAY_<type>` is on and refused by the generator when it's off: `_dial.c`, `_knob.c`, `_slider.c`, `_button.c`, `_container.c` (Menu, ButtonGroup), `_tap.c` (drawing those three), `_textbox.c`, `_selector.c`, `_label.c`, `_direction.c`, `_chart.c`, `_time_graph.c` (those two in `_graph.c`, KBGraphs' GraphFrame), `_event_log.c` (its Events pop-up in `_view.c`), `_table.c`, `_color.c` (Colour picker), sharing `_shared.h`; `_rows.c` a Menu's or ButtonGroup's rows in its pop-up, `_view.c` views and pop-ups (and the mini device view, `CONFIG_DASHIO_DISPLAY_MINI`, with its title bar), `_icon.c`, `_number.c` numbers as the app shows them, `_text.c` a TextBox's formats and the times a Time Graph and an Event Log show, LVGL-free and host-tested), `include/dashio_display_conn.h`, `scripts/dashio_display_gen.py`, `scripts/dashio_display_geom.py` (the C's sizes, for the icons'), `scripts/dashio_icons.py` + `scripts/icons/` (the app's SVGs), `scripts/dashio_svg.py` (their rasteriser), `scripts/dashio_colors.py` (the app's palette) |
| Certificates for the Dash server (`CONFIG_DASHIO_CERT`): key, request, check and state; CRT messages | `src/cert/dashio_cert.c`, `src/cert/dashio_crt_msg.c`, `include/dashio_cert.h`, `include/dashio_server_ca.h` |
| Installations (`CONFIG_DASHIO_INSTALLATION`): prefix, role, moves, SVR_ROLE; INS messages | `src/installation/dashio_installation.c`, `src/installation/dashio_ins_msg.c`, `include/dashio_installation.h` |
| Tasks (`CONFIG_DASHIO_TASKS`): the engine (JSON to nodes, runs; no kernel calls, host-tested); triggers, CLK, outputs, DATA TSK (with RUNS and TRACE, the record of what happened, kept by the engine) and `dashio_tasks_load()` (both on the DCM's queue), settings; tasks between devices (`CONFIG_DASHIO_TASK_REMOTE`: remote triggers' slots, `send`, hop counts; the connection's side in `dashio_conn.h`); the clock (`CONFIG_DASHIO_TASK_CLOCK`: its entries, POSIX time zones and when alerts are due, no kernel calls, host-tested; the work item, `TMR` messages, the firmware's `dashio_tasks_clock_*()` calls, settings and the `tmr` output, on the DCM's queue) | `src/tasks/dashio_task_engine.c`, `src/tasks/dashio_tasks.c`, `include/dashio_tasks.h` (`DASHIO_TASK_CALL_DEFINE`), `src/tasks/dashio_task_clock.c`, `src/tasks/dashio_tasks_clock.c` |
| Security S1/S2 over BLE and TCP (`CONFIG_DASHIO_BLE_SECURITY`, `CONFIG_DASHIO_TCP_SECURITY`, `CONFIG_DASHIO_SECURITY_S2`), see `docs/security.md` | `src/security/dashio_security.c` (protocol, both sides, base64 and bytes; `include/dashio_security.h` is public, for a secure connection in another module), `dashio_secure_link.c` (what BLE and TCP share: WHO's level, the handshake's steps, S2 with the server), `dashio_sec_join.c` (a join from another device: S2 keys and the caller's passwords, never S1's), `dashio_sec_keys.c` (S2 keys); `src/ble/dashio_ble_secure_link.c` (BLE in the DCM); TCP's handshake, decryption and encryption in `src/tcp/dashio_tcp_conn.c` |
| NFC tag (`CONFIG_DASHIO_NFC`, NCS only): the URL with the device ID and a tap key, a new key after each read; the tap keys are the S1 handshake's alternative passwords in `dashio_secure_link.c`, see `docs/nfc.md` | `src/nfc/dashio_nfc.c`, `include/dashio_nfc.h` |
| Kconfig / CMake | `zephyr/Kconfig`, `zephyr/CMakeLists.txt` |
| cfg64 layout decoder; Menu/ButtonGroup table generator (build time) | `scripts/dashio_config_parser.py`, `scripts/dashio_layout_gen.py` |
| Firmware updates: the messages and the download; patches (`CONFIG_DASHIO_OTA_DELTA`: the running image's hash, the patch applied and its result checked, starts counted in settings), with detools' C patcher, unmodified, its source and licences in its README | `src/data_control/ota/dashio_ota_flash_manager.c`, `dashio_ota_delta.c` + `include/dashio_ota_delta.h`, `src/data_control/ota/detools/` |
| OTA: the app's update file from a build (`application_<ver>,<manufacturer>,<model>.bin`); user docs | `scripts/dashio_ota_image.py`, `docs/ota.md` |
| User docs (getting started, controls, API, layouts, configuration with RAM costs, storage, OTA, the device's screen in `display.md`) | `docs/` |
| The README's "how it works" GIF: a Manim scene (names must match the code), rendering steps in its README | `docs/animation/`, `docs/images/how-it-works.gif` |
| Samples, each with a python-dashio `layout.py` that writes its `config_N.c64` | `samples/ble_controls`, `samples/menus`, `samples/mqtt_history`, `samples/greenhouse`, `samples/onewire` (the Mini's 1-Wire board), `samples/display` (the layout on a screen; `native_sim` with screenshots, `taps.conf` taps through it) |
| Claude Code skill for library users | `skills/zephyr-dashio/SKILL.md` |

How a message is sent (`dashio_tx_msg_manager.c`):
- A sender allocates a `net_buf` from `dashio_tx_pool`, a variable-size pool set by
  `CONFIG_DASHIO_TX_BUF_COUNT` / `CONFIG_DASHIO_TX_POOL_SIZE`. It waits up to 500 ms when all
  buffers are in use, which gives backpressure when the connections are slow. The target mask and
  connection go in the buffer's user data (`struct dashio_tx_meta`).
- The sender formats into the buffer, publishes the pointer on `dashio_outbound_chan`, then drops
  its reference.
- Each transport defines its queue with `DASHIO_TX_QUEUE_DEFINE`, a zbus listener. The listener
  runs inside the publish call: if the transport has started (`dashio_tx_queue_start()`) and is
  targeted, it takes a reference and queues the pointer. The transport's tx thread sends it, then
  calls `net_buf_unref()`. The buffer is freed once the last transport is done with it.
- A control's current state is kept in a state slot (k_mem_slab buffers), under `pool_lock` from
  formatting until it's copied into a `net_buf`. STATUS replies send copies of the slots.

## Building and testing

Build the samples like any Zephyr application, e.g.
`west build --sysbuild -b <board> samples/mqtt_history`. The samples that use MCUboot need
`--sysbuild`. With LTE, the build needs the zephyr-dashio-modem module in the west manifest: without
it, Kconfig stops on any `CONFIG_DASHIO_MODEM_*` the configuration sets ("undefined symbol"), else
CMake with "CONFIG_DASHIO_LTE needs the zephyr-dashio-modem module".

- Host tests (need a C compiler and python3):
  - `tests/pkg_host/run.sh` builds the PKG packaging code with Zephyr's `json_escape()` and
    compares it with python-dashio.
  - `tests/security_host/run.sh` checks the security protocol against its spec's test vectors,
    from both sides, TCP's new handshake that keeps the keys in use, long messages, the byte forms,
    the S2 key store, and joining (S2 keys and the caller's passwords, never S1's), against
    Mbed TLS 3.6 (downloaded once; TF-PSA-Crypto doesn't build on the host from a west checkout).
  - `tests/tasks_host/run.sh` builds the task engine with Zephyr's `json.c` and the sanitizers:
    refusals and their ERR codes, each op, the spec's examples, the record of runs (RUNS, TRACE); and the clock: its entries, alerts
    across weekdays and both daylight saving changes, and POSIX time zones' offsets against the
    host's libc every 15 minutes for two years (glibc and macOS agree; macOS's can't take negative
    rule times, so that zone is checked alone). `ZEPHYR_BASE` picks the tree (passes against both).
  - `tests/rx_host/run.sh` (also needs gperf) builds the receive parser, `dashio_rx_feed()`, with the
    address sanitizer, and feeds it message streams whole, in chunks and split at every position:
    each control's fields, framing, bad messages and resync, and the shared buffer pool, each
    buffer all zero when it's freed (a message may hold a password).
  - `tests/display_host/run.sh` (also needs gperf) checks the screen's decoder of the device's
    messages, with the sanitizers: framing, bad messages, and PKG messages from python-dashio's
    `make_packages()`, cut at every byte; the screen's layout generator, whose tables must
    compile for every sample's layouts and refuse control types left out; numbers, TextBox formats
    and icons as the app draws them.
  CI (`.github/workflows/host-tests.yml`) runs all five on each pull request and push to `main`,
  against Zephyr main and python-dashio's default branch, and fails a pull request with a commit
  that isn't signed off.
- `tests/protocol` (Twister, pytest harness, `native_sim/native/64`, on Linux): the
  protocol test app talks over the serial connection on a second pty; `test_protocol.py` checks
  WHO (its JSON, against the build's options and `VERSION`), CONNECT, STATUS/PKG, each control's
  round trip, MENU/BTGP, NAME, split and batched
  messages, bad ones, DATA TSK (with RUNS and TRACE), and the clock's `TMR` messages (an alert after setting the time
  with `CLK`). Four scenarios: the second with `CONFIG_ASAN`; the third (`cert.conf`:
  MQTT, certificates, ASAN) adds the CRT messages, with pytest as the CA (`cryptography`); the
  fourth (`ota.conf`, ASAN) DATA OTA's requests, which update is refused, and a first chunk into
  the flash simulator, never a whole update. Run
  from a Zephyr workspace: `west twister -T <zephyr-dashio>/tests/protocol -p native_sim/native/64
  -x=ZEPHYR_EXTRA_MODULES=<zephyr-dashio> --outdir <out> --inline-logs`. Values are compared as
  python-dashio's `format_value()` sends them (`%.5g`: `7`, `0.75`, `1.2346e+05`).
  On a board, without Twister: `DASHIO_PORT=<protocol port> pytest tests/protocol/pytest`. On a
  Teensy 4.1, `boards/teensy41.*` put the console and the protocol on two USB CDC ACM ports
  (`src/usb.c` registers both).
- `tests/cert` (Twister ztest, `native_sim/native/64`): the certificate module alone, against real PSA
  storage and Mbed TLS, the test as its own CA. Its README has the openssl check of a request.
- `tests/ext_conn` (Twister ztest, `native_sim/native/64`, plain and ASAN): a loopback connection
  in the test's own source, using only `dashio_conn.h` with the test's Kconfig selecting
  `CONFIG_DASHIO_EXT_CONN`, as another module's would. `dashio_init()` starts it, WHO's reply and a
  broadcast reach it, and a control's message reaches its handler from `DASHIO_EXT_CONN`. Then
  tasks between devices over it: a switch's and a relay's tasks uploaded by DATA TSK, `send`'s
  command, `dashio_remote_state()`, another device's command, and their hop counts. Then
  `dashio_tasks_load()`: a refusal keeping the tasks, GET reading them back, a load from a
  control's handler. Then `BUS` messages: handled from a decrypted message and the Dash server,
  dropped in plain text and from the bus; `dashio_send_to()` reaching that connection only. Then a join's handshake between two sessions in bytes (`dashio_security.h`,
  the test's Kconfig selecting `CONFIG_DASHIO_SECURITY`), with TF-PSA-Crypto. Then the clock: its source, and entries set by `dashio_tasks_clock_*()` as `TMR` lists them. Tests run in name order (`test_01_...`), and the uploads are paced: the
  device asks for the next chunk just before it frees the last one's buffer.
- `tests/dsm` (Twister ztest, `native_sim/native/64`, plain, ASAN, and `large`: a 1.5 MB
  partition in sectors of two pages): the storage manager's SDU
  upload, the test as the Dash server (REQUEST, ACK, NACK), under a 1500-byte
  `CONFIG_DASHIO_DSM_SDU_PACKET_SIZE`: seven lines with 200-character names, a retry, a cleared
  line. Each UPDATE's size, hash, JSON, `idx` and controlInfo are checked. A second suite checks
  the log alone: a restart, another registry, a full log, NVS leftovers, a torn record, sector
  skipping. The whole library is
  built (MQTT, never connected); the overlay puts `dsm_data_partition` in place of the scratch
  partition. About 20 s a run, most of it waiting out each session's last 5 s.
- `tests/ota` (Twister ztest, `native_sim/native/64`, plain and ASAN): firmware updates from the Dash
  server, the test as the server: which topic or connection each answer goes to (INFO, ERR, progress,
  SUCCESS), refusals, bad chunks, and a 300-byte update to its last chunk. `boot_request_upgrade()` is
  wrapped, so nothing restarts. Chunks are paced, as in `tests/ext_conn`. Two more scenarios with
  `CONFIG_DASHIO_OTA_DELTA` add patches: applied, resumed, refused, damaged, gone. The patch is real
  detools output, `src/delta_patch.h`, made by `make_patch.py` (needs `pip install detools`) from two
  images that `src/main.c` makes the same way.
- No board-in-the-loop tests yet. Runtime behaviour is checked by flashing.
Any warning from the library is new: the samples build without warnings on the ESP32-S3 and NCS.
NCS builds with `-fshort-enums`, so its enums are unsigned and `x >= 0` on one warns.

## Releases

The version is in `VERSION` (Zephyr's format); `zephyr/CMakeLists.txt` makes `dashio_version.h`
from it (`DASHIO_VERSION_STRING`, `DASHIO_VERSION_NUMBER`), and `dashio_init()` logs it, so a
device's console says which release it runs.

Every merge to `main` is a release:
- While working, add each user-visible change to `## Unreleased` at the top of `CHANGELOG.md`
  (breaking changes listed), naming the ticket it completes.
- A commit that completes a ticket says `Closes #N`, so GitHub closes it on the merge.
- Every commit is signed off (`git commit -s`, the DCO in CONTRIBUTING.md).
- At the merge, choose the number: below 1.0, a minor version (0.10.0) for a new or changed API,
  Kconfig option or event, or anything breaking; a patch (0.9.1) for fixes only. Rename
  `Unreleased` to `<version> (<date>)`, raise `VERSION`, add a new empty `Unreleased`, merge, then
  tag `vX.Y.Z` on `main` (`git tag -a`) and push the tag. Then make the GitHub Release, with the
  version's CHANGELOG section as its notes: `gh release create vX.Y.Z --verify-tag --title
  "zephyr-dashio X.Y.Z" --notes-file <section>`.

Released versions: `git tag`.

## Agent skills

### Issue tracker

Issues live in GitHub Issues on dashio-connect/zephyr-dashio (`gh` CLI). See `docs/agents/issue-tracker.md`.

### Triage labels

The default five: `needs-triage`, `needs-info`, `ready-for-agent`, `ready-for-human`, `wontfix`. See `docs/agents/triage-labels.md`.

### Domain docs

Single-context: `GLOSSARY.md` and `docs/adr/` at the repo root. See `docs/agents/domain.md`.
