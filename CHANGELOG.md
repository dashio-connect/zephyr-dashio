# Changelog

Releases are tagged `vX.Y.Z` on `main`; `VERSION` holds the version, and applications can read it from `dashio_version.h`. Until 1.0 the API may still change between minor versions: breaking changes are listed under each release.

## 0.9.0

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
- LTE: when the Dash server can't be reached, the modem is reset at the 6th failed attempt, then retried every 1 to 5 min, with further resets 15 min to 3 h apart. A refused login backs off to an hour without resets. (The EG800G's radio cycle is gone.)

Fixed recently:
- A crash in the storage manager's upload when the Dash server answered `sendAll` for an event log with no history.
- LTE: an MQTT retry that met a busy AT channel waited its whole delay again, so a long delay could miss every time.
- SIM7672: a factory-fresh module was never given the APN, and the network refused it.
- LTE: the modem's debug log printed the Dash password in the MQTT login.

**Breaking, for code written against the earlier library:** handlers are defined with `DASHIO_HANDLER_DEFINE()` / `DASHIO_DEFAULT_HANDLER_DEFINE()` (`dashio_register_handler()` is gone); `dashio_init()`'s device name is now a default that isn't saved at first boot.
