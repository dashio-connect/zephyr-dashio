# zephyr-dashio application API

How application code uses the library: starting it, controls, handling what the Dash app sends, and following connections and other events. The public header is `include/dashio.h`. Each control's functions are in [controls.md](controls.md), enabling features with Kconfig in [configuration.md](configuration.md), and BLE and TCP security in [security.md](security.md).

## Starting

```c
#include <dashio.h>

int main(void)
{
	if (!dashio_init("WeatherStn", "Garden Station")) {
		/* Something didn't start; the log says what. The rest is still running. */
	}
	/* Then create the controls; their handlers are defined with DASHIO_HANDLER_DEFINE() */
}
```

`dashio_init(device_type, device_name)`:

- `device_type` names the kind of device, the same for every unit of a product (up to 47 characters).
- `device_name` is this unit's default name. Once the Dash app renames it (`CONFIG_DASHIO_APP_SET_NAME`), the saved name is used instead, until the app sends `?` as the name, which goes back to the default. A `%s` in it is replaced by the device ID, so every unit gets a name of its own: `dashio_init("WeatherStn", "Station %s")` names one `Station 0a1b2c3d66c4`. `dashio_device_name()` gives the current name. A name from the app that's empty or longer than 47 bytes is refused, and the app is sent the current one. The saved name belongs to the product: when firmware with another `device_type` starts, the saved name is forgotten and the default used (logged once). WiFi, the Dash login, BLE keys and the provisioning settings are kept. A device updated from a release before 0.20.0, which didn't store its type, keeps its name.
- It reads the hardware device ID, starts BLE, serial, networking, TCP and the storage manager as configured, and starts the connection manager thread. MQTT connects once the network is up. It returns false if anything failed to start, but carries on with the rest; only a missing device ID stops it.
- It loads the device's settings with Zephyr's settings subsystem (`settings_load()`), so `dashio_init()` must come before anything that reads them.
- It takes a while, and part of that time it keeps the CPU busy. Measured on an ESP32-S3 gateway with WiFi, LTE, TCP, BLE and certificates, it returned after 1.7 s and was busy for about 0.1 s of that: reading settings and protected storage (WiFi and Dash credentials, the certificate), and starting the Bluetooth controller. The rest is sleeping, mostly the LTE modem's power-on sequence (about 1.2 s for the EG800G, 1.5 s for the SIM7672). While it's busy, threads of lower priority don't run, and `main` runs at priority 0. So call it before starting time-critical threads, or give those threads a higher priority (or make them cooperative). Settings reads are much slower without NVS's lookup cache (`CONFIG_NVS_LOOKUP_CACHE`, on by default with the library): every read scans the whole store.

### The library's version

`dashio_version.h` has the library's version, from its `VERSION` file: `DASHIO_VERSION_STRING` (`"0.13.0"`), and `DASHIO_VERSION_NUMBER` to compare (`#if DASHIO_VERSION_NUMBER >= 0x000d00`). `dashio_init()` logs it (`CONFIG_DASHIO_LOG_LEVEL` 3). [CHANGELOG.md](../CHANGELOG.md) lists what each release changed.

### Your own settings

An application can keep its own settings beside the library's, with a static handler under a name of its own. `dashio_init()` loads them with the library's, so they're valid once it returns, and a factory reset erases them with everything else:

```c
#include <zephyr/settings/settings.h>

static float target = 20.0f; /* The default, until a saved value is loaded */

static int app_settings_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg)
{
	if (settings_name_steq(name, "target", NULL) && len == sizeof(target)) {
		return MIN(read_cb(cb_arg, &target, sizeof(target)), 0);
	}
	return -ENOENT;
}
SETTINGS_STATIC_HANDLER_DEFINE(app, "app", NULL, app_settings_set, NULL, NULL);

/* To save a change */
settings_save_one("app/target", &target, sizeof(target));
```

Don't call `settings_load()` yourself. Each save writes flash, so for a value the app changes in steps (a knob or slider being dragged), save once it stops changing, e.g. a few seconds after the last change: [samples/greenhouse](../samples/greenhouse) does.

## Controls

Each control has a `dashio_init_<control>()` and a `dashio_send_<control>()` function, for example `dashio_init_slider("SLDR", 0)` and `dashio_send_slider("SLDR", value)`. Control IDs are up to 8 characters (`DASHIO_CONTROL_ID_LEN`), and must match the IDs in the layout (`config_N.c64`). A send with a longer ID fails with `-EINVAL` and logs the ID, and a layout with one fails the build: the app couldn't match the messages to its control.

- `dashio_init_*()` sets the control's state without sending it. The library keeps each control's latest state, and sends them all when a Dash app asks for the device's status, so the app always shows current values.
- `dashio_send_*()` sets the state and sends it to every connection. If the state is the one last sent, it sends nothing: every connected app already shows it. So it's fine to send every control from a timer, and only the changes go out. The exception is a control the app has just changed: its next send always goes, so a handler can put the app's control back (e.g. refuse a slider move by sending the old value). `CONFIG_DASHIO_SKIP_UNCHANGED_STATES=n` sends every time.
- The comparison is of the message, and values are sent to 5 significant digits (`21.575`, `0.75`; [controls.md](controls.md#display-controls)), so a change in the sixth digit sends nothing. A noisy reading that changes within those 5 digits is sent every time: round it to the precision worth showing before sending it.
- The library makes room for the states of the controls in the layouts, and no others. To send to a control that isn't in a layout, add room with `CONFIG_DASHIO_EXTRA_STATES` (or `_EXTRA_LONG_STATES` for a Selector, TextBox or AudioVisual).
- Both return 0, or a negative error. A send waits up to 500 ms for a buffer when the connections are slow, then fails with an error rather than blocking.

States are kept, but **time graph points, event log entries and map waypoints are only sent**: they go to the connections there are at the time, and one sent while nothing is connected is lost. That includes anything sent at startup, before a phone connects and before MQTT is up, and anything sent while MQTT is down. They also need the clock: until the Dash server sets it, a time graph point isn't sent and an event log entry has no time. To keep them:

- Send the first ones on `DASHIO_APP_EVT_CLOCK_SET` (see [the clock](#the-clock)), rather than at startup.
- Store them with the storage manager, which uploads what the server missed when MQTT reconnects ([storage.md](storage.md)). It also needs the clock set before it stores anything.

**Alarms are held** (`CONFIG_DASHIO_CONNECT_ON_ALARM`, on by default). `dashio_send_alarm()` sends an alarm at once while the Dash server is connected. Otherwise it keeps it (up to `CONFIG_DASHIO_ALARM_QUEUE_LEN`, 4; then the oldest is dropped, with a warning) and brings the connection up:

- If the application has turned the server connection off (`dashio_mqtt_enable(false)` or `dashio_lte_enable(false)`), the library turns the transport it last had on back on, and off again once the alarms are sent. If the application turns a transport on or off meanwhile, it takes over: the library leaves the connection as the application set it.
- If the connection is on but waiting to reconnect, it tries again at once.
- In flight mode, the alarms wait until flight mode ends.

Held alarms go each time the connection comes up, after the device's ONLINE and WHO; that also holds an alarm sent on `DASHIO_APP_EVT_MQTT_CONNECTED` for the moment it takes the library to send those. A connection the library brings up for an alarm ends as soon as the alarm is sent, so the storage manager's upload doesn't run then. A title or text longer than `CONFIG_DASHIO_ALARM_TEXT_LEN` (96) is cut when it's held. With the option off, an alarm sent while nothing is connected is lost, as before.

### Menus, ButtonGroups and the provisioning menu

Controls inside a Menu or ButtonGroup in the layout are handled for you: when the app opens the Menu or ButtonGroup, the device replies with their states in a PKG message. Controls that are only ever inside them are left out of the device's status reply. Which controls are in which container is worked out at build time from the layouts (`config_N.c64`). Only controls with a state are sent; tables, charts and time graphs aren't.

The Dash app's **provisioning menu** (the device's settings screen) holds Menus whose parent is `PROV`, and the settings controls go inside those Menus. In python-dashio, that's a `Menu` with `parent_id = "PROV"`. When the app opens the provisioning menu it sends `PROV`, and the device replies with the states of every control in those Menus. Give each of them a state with `dashio_init_*()` and handle changes as for any control. The app only shows the provisioning menu when the layout offers one of the device's own settings, such as `NAME` (see [layouts.md](layouts.md#menus-buttongroups-and-the-provisioning-menu)).

### Settings in the provisioning menu

The app also has built-in settings in its provisioning menu, beyond the name and logins. Each is offered by the layout's `deviceSetup` and turned on in Kconfig:

| Setting | deviceSetup | Kconfig | Read it with |
|---|---|---|---|
| BLE Button Enable | `BBE` | `CONFIG_DASHIO_APP_SET_BLE_BUTTON` | `dashio_prov_ble_button()` |
| LTE PLMN and APN | `PLMN`, `APN` | `CONFIG_DASHIO_APP_SET_LTE` | `dashio_prov_lte(plmn, size, apn, size)` |
| GNSS mode and interval | `GNSS` | `CONFIG_DASHIO_APP_SET_GNSS` | `dashio_prov_gnss(&mode, &interval_s)` |
| Flight mode | `FLMD` | `CONFIG_DASHIO_APP_SET_FLIGHT_MODE` | `dashio_flight_mode()` |

The device saves each one (factory reset erases them), shows the saved values when the menu opens, and publishes `DASHIO_APP_EVT_PROV_SET` when the app changes one, with the `enum dashio_prov_setting` in `value`. The library acts on BLE Button Enable when the board's devicetree has a `ble-sw` button (a `gpio-keys` node, `CONFIG_DASHIO_BUTTON`): while it's on, BLE is off until the button is pressed, then on for `CONFIG_DASHIO_BLE_BUTTON_TIMEOUT` seconds (30), and for that long after the last phone disconnects; a press while it's on turns it off. Turned on from the app over BLE, it takes effect once the phone disconnects. Without the button it's only stored. `CONFIG_DASHIO_BLE_BUTTON_DEFAULT_ON` starts it on, from the first boot; without `CONFIG_DASHIO_APP_SET_BLE_BUTTON` the app can't change it, so BLE always waits for the button.

With `CONFIG_DASHIO_FLIGHT_MODE_RADIOS_OFF`, the library acts on flight mode too: on, it turns the Dash server connection (MQTT or LTE), TCP and BLE off, then WiFi 2 seconds later (so MQTT can say OFFLINE first); off, it turns them back on, the Dash server over whichever of MQTT and LTE was on (BLE only once the button is pressed, with BLE Button Enable on). It applies at boot too, before anything connects. Set from the app, it waits a second so the reply reaches the phone. **The device can then no longer be reached, so it needs a way out:** a press of the board's `ble-sw` button ends flight mode, and `dashio_set_flight_mode(false)` does for your own mechanism, e.g. a switch or magnet sensor. It saves the setting in the caller's thread, so call it from `main` or a thread of your own with a few KB of stack, not the system work queue. Without the option, flight mode is only stored.

With `CONFIG_DASHIO_LTE`, the library acts on the LTE and GNSS settings too: a new PLMN or APN restarts the modem with it (an empty one leaves `CONFIG_DASHIO_LTE_PLMN` / `_APN` in use), and the GNSS setting starts, stops or changes the modem's GNSS straight away. Without LTE they're only stored, for your application.

### GNSS

With `CONFIG_DASHIO_LTE`, the modem's GNSS (the SIM7672's own, or an LC76G with the EG800G) runs in the mode the app sets (`CONFIG_DASHIO_APP_SET_GNSS`), or else the Kconfig default (`CONFIG_DASHIO_GNSS_MODE_OFF`, `_ONE_SHOT` or `_CONTINUOUS`, every `CONFIG_DASHIO_GNSS_INTERVAL` seconds). Each fix publishes `DASHIO_APP_EVT_GNSS_FIX`; read it with `dashio_gnss_last_fix(&fix)` (latitude and longitude in degrees, negative south and west, altitude, speed, course, HDOP). With `CONFIG_DASHIO_GNSS_MAP_ID` set, each fix is also sent to that Map as a waypoint on the `CONFIG_DASHIO_GNSS_TRACK_ID` track (`Position`), and with the storage manager, stored for the track's history. The fix's `utc` is its time from the GNSS (UTC seconds, 0 if it gave no date), as at `uptime_ms`, so it can check or set the clock without the network ([the clock](#the-clock)).

Those modes run the GNSS while LTE does. A device that wants its position now and then, e.g. a counter checking each week that it hasn't been moved, can take one fix without LTE instead: with the mode off, `dashio_gnss_fix_request(timeout_s)` turns the GNSS on and keeps the best fix it gives, until one has an HDOP of at most `CONFIG_DASHIO_GNSS_FIX_HDOP` (in tenths: 20 is 2.0) or until `timeout_s`. The GNSS then goes off, and that fix is the last fix: `DASHIO_APP_EVT_GNSS_FIX`, the Map and the store, as above. With no fix at all, `DASHIO_APP_EVT_GNSS_FIX_FAILED`. An EG800G's LC76G has its own supply, so it runs with the modem off; a SIM7672's GNSS needs the modem, so the request needs LTE on there (`-EAGAIN` otherwise). Starting the GNSS takes a few seconds, so call it from a thread of your own. An LC76G starts cold each time: about 40 s to a fix with a clear sky, longer under trees or indoors.

## Handling messages from the Dash app

```c
static void slider_handler(const dashio_rx_msg_t *msg)
{
	float value = msg->control_data.rx_float_value;

	dashio_send_slider("SLDR", value); /* Echo it, so every app shows it */
}

DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_SLIDER, "SLDR", slider_handler);
```

- `DASHIO_HANDLER_DEFINE(type, id, handler)` goes at file scope, after the handler: there's nothing to register at startup, and no limit on how many. One handler can serve several controls, with a `DASHIO_HANDLER_DEFINE` for each.
- An ID of `NULL` handles every control of that type that has no handler of its own.
- `DASHIO_DEFAULT_HANDLER_DEFINE(handler)` handles messages to controls that have no handler of their own, e.g. to handle many similar controls in one place by `msg->control_type` and `msg->control_id`. The device's own messages (WHO, STATUS, CFG and so on) are answered by the library and don't reach it.
- To know when the provisioning menu is opened, define a handler for `DASHIO_CONTROL_PROVISIONING`, `"PROV"`. It's called after the device has replied. A Menu or ButtonGroup handler is likewise called after the reply.
- `msg->control_type` and `msg->control_id` (the ID string, e.g. `"SLDR"`) say which control, and `msg->control_id_hash` is its hash; `msg->dashio_from_connection` says where the message came from. The value is in `msg->control_data`: `rx_float_value` for a Knob or Slider, `rx_int_value` for a Selector, `text` for a TextBox or ColorPicker. A Button has no value.
- **Handlers run on the connection manager thread.** Sending from a handler is fine. Don't block in one: messages from every connection wait while it runs. Hand longer work to a work queue or a thread of your own (below).
- `msg` and the strings it points to are only valid during the call. Copy what you need.

### Handing messages to your own thread

An application with a control loop, or state that its handlers and its own code both change, can give it all to one thread. The handlers, event listeners and timers only post to that thread's message queue. Only the thread touches the state, so nothing needs a lock, and the handlers return straight away:

```c
struct command {
	enum { CMD_TICK, CMD_TARGET } type;
	float value;
};
K_MSGQ_DEFINE(commands, sizeof(struct command), 8, 4);

static void target_handler(const dashio_rx_msg_t *msg)
{
	struct command cmd = {.type = CMD_TARGET, .value = msg->control_data.rx_float_value};

	(void)k_msgq_put(&commands, &cmd, K_NO_WAIT); /* Never wait on the connection manager */
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_KNOB, "TARGET", target_handler);

static void tick(struct k_timer *timer)
{
	struct command cmd = {.type = CMD_TICK};

	(void)k_msgq_put(&commands, &cmd, K_NO_WAIT);
}
K_TIMER_DEFINE(tick_timer, tick, NULL);

int main(void)
{
	struct command cmd;

	dashio_init("Heater", "Heater");
	k_timer_start(&tick_timer, K_NO_WAIT, K_SECONDS(5));
	while (k_msgq_get(&commands, &cmd, K_FOREVER) == 0) {
		switch (cmd.type) {
		case CMD_TICK:   /* Read the sensor, update the outputs, send */ break;
		case CMD_TARGET: /* Take the new target, send it back */ break;
		}
	}
	return 0;
}
```

Copy text (`msg->control_data.text`) into the command, as it's only valid during the handler. [samples/greenhouse](../samples/greenhouse) is a complete application built this way.

## The Dash app's debug log

The Dash app gives every device a TextBox, `DASH_DBG`, as a log for its developer: in the app, open the device's menu (the button at the top right), then **Developer** (bottom right), then **View Log**. It needn't be in the layout. With `CONFIG_DASHIO_DEBUG_LOG`, `dashio_send_debug_log()` sends it a line, with printf formatting:

```c
dashio_send_debug_log(DASHIO_COLOR_WHITE, "Knob turned to %.1f", (double)value);
dashio_send_debug_log(DASHIO_COLOR_RED, "Sensor read failed: %d", err);
```

- It's a way to see what a device is doing from the phone, without a serial cable: in the field, over the Dash server, or on a board whose console you can't reach.
- Lines go to the connections there are at the time, like a control's state (through the Dash server only while an app watches), but aren't kept: one sent while nothing is connected is lost, and an app that connects later doesn't get earlier lines. Each is sent, even when it's the same as the last.
- Tabs and newlines become spaces, and a line longer than fits in `CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH` is cut short.
- Like a send, it can wait up to 500 ms for a buffer, so don't call it from an interrupt or a zbus listener.
- Without `CONFIG_DASHIO_DEBUG_LOG` it does nothing, so the calls can stay in a release build. The samples turn it on.
- `CONFIG_DASHIO_DEBUG_EVENTS` also sends each of the library's [events](#events) to it: the event's name, its value if it has one, and the connection, e.g. `LTE disconnected -100 (LTE)` or `Server login refused 4 (MQTT)`, errors in red. A quick way to see from the phone why a device in the field isn't connecting.

## Reset and factory reset

- With `CONFIG_DASHIO_APP_RESET`, the Dash app can restart the device (`RST`). The device replies `RST`, publishes `DASHIO_APP_EVT_REBOOTING` (`DASHIO_REBOOT_APP_REQUEST`) and restarts.
- With `CONFIG_DASHIO_APP_FACTORY_RESET`, the Dash app can factory reset it (`RST FRST`). The device replies `RST FRST`, then calls `dashio_factory_reset()`.
- `dashio_factory_reset()` erases everything the device has stored and reboots: the settings partition (the device name, layouts, WiFi and Dash credentials, S2 keys, Bluetooth bonds) and the storage manager's data. `DASHIO_APP_EVT_REBOOTING` (`DASHIO_REBOOT_FACTORY_RESET`) is published first. An application can call it too, e.g. on a long button press.
- With `CONFIG_DASHIO_BUTTON_FACTORY_RESET` (on by default when the board has a `ble-sw` button), holding that button for 10 seconds factory resets the device.
- `CONFIG_DASHIO_APP_RESET` and `CONFIG_DASHIO_APP_FACTORY_RESET` are off by default. Over TCP anyone on the local network can ask, unless `CONFIG_DASHIO_TCP_SECURITY`; over BLE only an authenticated connection can (`CONFIG_DASHIO_BLE_SECURITY`).

## Network and the Dash server

With `CONFIG_DASHIO_NETWORKING`, the library follows the network with Zephyr's connection manager (`CONFIG_NET_CONNECTION_MANAGER`, selected for you), so it works the same over WiFi, Ethernet or anything else Zephyr supports.

- **WiFi** (`CONFIG_DASHIO_WIFI`): at startup the device connects with the credentials the Dash app stored. If the connection fails or drops, it tries again after 5 s, doubling up to 5 minutes.
- **MQTT** (`CONFIG_DASHIO_MQTT`): once the network is up, the device connects to the Dash server, looking up its address each time. If that fails, or the connection drops, it tries again after 1 s, doubling up to 5 minutes; once connected, a later drop is retried straight away. When the network goes down it stops trying, and starts again when the network is back.
- **LTE** (`CONFIG_DASHIO_LTE`): the modem (SIMCom SIM7672 or Quectel EG800G) runs its own network and MQTT, so it needs no IP stack on the device. At startup the device checks the fitted modem against the build: the module ID pins on the board's `lte_io` expander (001 a SIM7672, 010 an EG800G, 000 a board without them, which takes the Kconfig choice), then the model the modem reports (AT+CGMM). A mismatch leaves LTE off with `DASHIO_APP_EVT_LTE_ERROR`. The modem registers (about 30 to 70 s), then connects to the Dash server, and recovers by itself from a lost network or connection.

When the Dash app sets new WiFi credentials, the device connects with them (unless WiFi is off). When it sets a new Dash login, the device disconnects from the server and reconnects with it. That call waits for the current connection attempt to finish, which may take a few seconds.

### Turning connections on and off

Everything enabled in Kconfig starts on, except that only one Dash server connection does (below). An application can turn each connection off and on again, for example to save power, or to keep a device off the network until it's set up:

| Function | Off | On |
|---|---|---|
| `dashio_ble_enable(bool)` | Stops advertising and disconnects every phone. The Bluetooth stack stays enabled | Advertises again |
| `dashio_tcp_enable(bool)` | Closes the listening socket and every client, within a second | Listens again |
| `dashio_serial_enable(bool)` | Ignores what the host sends and sends it nothing | Takes it up again |
| `dashio_mqtt_enable(bool)` | Sends the messages already queued, says OFFLINE and disconnects from the Dash server, within a second or so, and stays off. Messages meant for the server after that are dropped | Connects again once the network is up |
| `dashio_lte_enable(bool)` | Sends the messages already queued, says OFFLINE, disconnects from the Dash server and powers the modem down | Powers the modem up, registers and connects |
| `dashio_wifi_enable(bool)` | Disconnects from WiFi and stops reconnecting | Connects with the stored credentials, and reconnects if it drops |

Each returns 0, or `-ENOTSUP` if that connection isn't in the build. They can be called from any thread, including handlers and event listeners.

With both `CONFIG_DASHIO_MQTT` and `CONFIG_DASHIO_LTE`, only one Dash server connection is on at a time, as both log in with the same device ID: `CONFIG_DASHIO_DASH_SERVER_DEFAULT` chooses the one on at startup (WiFi unless set to LTE), and turning one on while the other is on returns `-EBUSY`, so turn the other off first. Turned off, a connection takes a few seconds to say OFFLINE and disconnect (the modem longer, as it powers down): until then turning the other on still returns `-EBUSY`, so retry, or wait for its `_DISCONNECTED` event. Messages for the server go over whichever is on.

If the mobile network refuses the SIM, the subscription, the APN or the network (PLMN) for good, the modem powers down (`DASHIO_APP_EVT_LTE_POWERED_DOWN` with `-EACCES`) and waits about a day before trying again, as trying more often can't help and may get the SIM barred. A new APN or PLMN from the Dash app ends the wait, and so does `dashio_lte_retry_now()`, e.g. from an installer's "connect now" button once the SIM is sorted: it starts the modem at once if LTE is on.

#### Connecting now and then: power save

A device on batteries usually turns LTE on now and then: `dashio_lte_enable(true)`, then `dashio_lte_enable(false)` on `DASHIO_APP_EVT_SAF_ENDED`. Each time the modem powers down and, at the next connection, attaches to the network again. With an EG800G it can sleep in between instead, still registered, and connect without the attach. Tell the library the longest LTE stays off, before `dashio_init()` or straight after it (the modem asks a few seconds into its start-up), as `samples/mqtt_history` does with its upload interval:

```c
dashio_lte_set_off_time(15 * 60 + 3 * 60); /* Every 15 min, up to 3 min late */
```

The modem then asks the network for power save (PSM, `AT+CPSMS`) with a periodic TAU of that plus 2 minutes, and reads back what the network granted (`AT+QPSMS?`) each time it connects. `dashio_lte_enable(false)` still says OFFLINE and disconnects; then, if the network granted a TAU at least that long, the modem goes to sleep in PSM in place of powering down, and the library sends `DASHIO_APP_EVT_LTE_PSM` (with the TAU) in place of `DASHIO_APP_EVT_LTE_POWERED_DOWN`. `dashio_lte_enable(true)` wakes it (a short PWRKEY pulse, about a second) and it connects as soon as it's set up again. A wake that gets no answer in 5 seconds power cycles the modem, which then starts as usual.

It powers down as before when:

- the off time is 0 (the default), or isn't under `CONFIG_DASHIO_EG800G_PSM_MAX_OFF_S` (an hour: for longer, powering down probably uses less);
- the network didn't grant PSM, or granted a shorter TAU (some networks grant a fixed TAU whatever is asked: on one that grants 50 minutes, off times up to 48 minutes work);
- MQTT didn't connect this time;
- flight mode, or new settings (a login, APN or network), which power off a modem that's asleep too.

A later `dashio_lte_set_off_time()` is sent once the modem is registered, and used from the next TAU; until the new grant has been read, the modem powers down. A SIM7672 always powers down. Without `CONFIG_DASHIO_EG800G_PSM` (on by default) the modem is asked for no PSM at every start, as it keeps the setting from earlier firmware.

While the modem is asleep, turning WiFi MQTT on works as usual; the modem stays asleep and registered, waking briefly for each TAU. Set the off time to 0 first if it should power down.

To ask about the current state:

- `dashio_network_up()`: the device has a usable IP connection.
- `dashio_wifi_configured()`: WiFi credentials are stored (set from the Dash app), e.g. to show that the device needs setting up. `dashio_wifi_rssi(&dbm)`: the WiFi signal strength; `-ENOTCONN` while not connected.
- `dashio_connected(DASHIO_BLE_PERIPHERAL_CONN)`: a phone is connected over BLE. `DASHIO_TCP_CONN`: an app is connected over TCP. `DASHIO_SERIAL_CONN`: the serial connection is on (a UART can't tell whether a host is there, so it counts as connected). `DASHIO_MQTT_CONN`: the device is connected to the Dash server over WiFi; `DASHIO_LTE_CONN`: over LTE. `DASHIO_EXT_CONN`: as a module's connection says (**A connection in another module**).
- `dashio_server_app_active()`: a Dash app is watching the device through the Dash server (see below).

### Updates to the Dash server only while an app is watching

A Dash app open on the device sends CONNECT through the Dash server about once a minute. A CONNECT or WHO from the server (over MQTT or LTE) marks an app as watching for `CONFIG_DASHIO_MQTT_APP_TIMEOUT` seconds (default 120). While none is, control updates sent to all connections (`dashio_send_dial()` and the like, tables, charts, the device name) aren't sent to the server, which saves data and load on the server. The app asks for the controls' states with STATUS when it opens, so it sees the latest values. Still sent at any time: replies to the app's requests, time graph points, event log entries, map points, alarms and the storage manager's messages (for a line, log or track the storage manager stores, live values wait for its upload: see [storage.md](storage.md#how-it-works)). After the server connection comes back, no app counts as watching until the next CONNECT. Set the timeout to 0 to always send updates. BLE and TCP aren't affected. With store and forward (below), the states the server keeps always go to it.

### Store and forward

A layout that offers `SAF` in its `deviceSetup` lets the Dash app control the device while it's offline and see its last known state. The Dash server keeps the app's commands until the device connects, and the device's last state of each Audio Visual, Button, Text Box, Dial, Colour, Knob, Selector, Slider and Direction control. On each connection to the server the device asks for store and forward (`\t<id>\tSTE\tSAF\n`, after WHO), and the server remembers it: the first connection after that comes too late for its own WHO, so it ends with the timeout below, and every later one gets the held commands. Once the account's "Message Store & Forward" switch for the device has been used in the app, the switch decides instead: off, the server ignores the device's request.

- When the device connects to the server and sends WHO, the server sends it the stored commands, as ordinary control messages to the application's handlers. Reply with the new state as usual (`dashio_send_knob()` and the like), so the store and the app learn it.
- The server ends them with `SAF END`, also when it holds none. `DASHIO_APP_EVT_SAF_ENDED` then says every held command has been to its handler, so a device that only connects now and then knows when it can disconnect: wait for it as well as `DASHIO_APP_EVT_STORE_UPLOAD_ENDED` ([storage.md](storage.md#a-connection-thats-only-on-now-and-then)). The server deletes the commands as it sends them, so a device that disconnects sooner loses them. Without `SAF END` (the first connection, store and forward switched off for the device in the app, or an older server), the event comes after `CONFIG_DASHIO_SAF_END_TIMEOUT` seconds (5).
- The states of those control types always go to the server, whether or not an app is watching. On each connection to the server the device also sends all of them, so the store catches up with changes made while it was off the server.
- Over BLE or TCP, the Dash app forwards stored commands itself and passes the device's states on to the store. The device does nothing more.
- The app stores commands only from Knobs, Sliders, Selectors and Text Boxes. A button press while the device is offline isn't stored: it's lost. Controls in the provisioning menu are only changed over BLE or TCP.
- Tables are kept row by row (rows 0 to 39). `dashio_send_table()` sends every row to the server whether or not an app is watching, and each connection to the server sends them all after the states. Cleared cells (`dashio_table_clear_row_data()`, `dashio_table_clear_all_data()`) reach the server as empty rows when the table is next sent. Charts and the other controls aren't kept.
- The server keeps a copy of the layout, so a phone that hasn't seen the device yet gets it while the device is offline. When its copy is missing or out of date (it compares the layout field of WHO), it asks with a `CFG` from `DASH` before `SAF END`, and the library replies with the 1 column layout on the announce topic, before the event. Turning the connection off after the event still sends that reply first. A layout longer than the connection takes (over an LTE modem, its publish limit: `CONFIG_DASHIO_EG800G_MAX_PUBLISH_LEN`, 1500 bytes) goes in pieces the server acknowledges one by one (`DATA CFG SVR_UPD`), and `DASHIO_APP_EVT_SAF_ENDED` waits until the last is acknowledged, or the upload is given up (a piece refused or unanswered four times; the server asks again at the next connection). Devices of one type with the same layout hash share one copy across accounts; with several layouts WHO lists a hash for each column count, and the server, which keeps the 1 column layout, doesn't read the list yet. When it asks, the device sends its 1 column layout (or the nearest) named by that layout's own hash.

The build reads `deviceSetup` from the layouts (`dashio_layout_gen.py`), and warns if `SAF` is offered without a Dash server connection.

## The clock

The device keeps UTC in Zephyr's system clock (`SYS_CLOCK_REALTIME`). Time graph points, the time on event log entries, and the storage manager need it set. It's set:

- **by the Dash server**, each time the device connects to it (over MQTT or LTE): the device asks for the time (`CLK`);
- **by the Dash app**, when the layout's `deviceSetup` offers `CLK`: the app sends `CLK` with the time (Unix seconds), and the device replies `CLK` to acknowledge it;
- **at startup from the board's RTC**, with `CONFIG_DASHIO_RTC` (on when the devicetree has an `rtc` alias to an RTC device). Kept running on a battery, it has the time after a restart, before the device reaches the server. Each time the clock is set, the RTC is set too;
- **by your application**, with `dashio_clock_set(utc)`, e.g. from GNSS or an RTC the library doesn't know. It sets the RTC too. `dashio_clock_set_from(&ts, source)` does the same to a fraction of a second, and says where the time came from: from GNSS, `DASHIO_CLOCK_SOURCE_GNSS`.

Each publishes `DASHIO_APP_EVT_CLOCK_SET`. `dashio_clock_valid()` says whether it has the time, e.g. before running a schedule.

`dashio_clock_source()` says where the time last came from, from the worst to the best: none, another device (`DASHIO_CLOCK_SOURCE_DEVICE`), the RTC, your application without saying (`dashio_clock_set()`), the Dash app, the Dash server, GNSS. A connection that shares the time between devices, such as a bus, ranks it by its source. It sets the clock from another device with `DASHIO_CLOCK_SOURCE_DEVICE`, which ranks lowest: it serves that only when no device has the time first-hand, so the time stays when its source restarts without it.

## Tasks

With `CONFIG_DASHIO_TASKS`, the user's tasks from the app run on the device ([tasks.md](tasks.md)).
From `dashio_tasks.h`: `DASHIO_TASK_CALL_DEFINE()` gives tasks a function of yours,
`dashio_task_count()` says how many are loaded, and `dashio_tasks_load()` replaces them with your
firmware's, as an upload from the app does ([tasks.md](tasks.md#tasks-from-your-firmware)).

## Events

The library publishes events on the zbus channel `dashio_app_event_chan`. Each is a `struct dashio_app_event_msg`:

| Field | |
|---|---|
| `event` | What happened: an `enum dashio_app_event` |
| `conn` | The connection it concerns, e.g. which BLE client; `DASHIO_ALL_CONN` if none |
| `value` | Depends on the event; 0 if it has none |

| Event | When | `conn` / `value` |
|---|---|---|
| `DASHIO_APP_EVT_BLE_CONNECTED` / `_DISCONNECTED` | A phone connects or disconnects over BLE | The BLE connection |
| `DASHIO_APP_EVT_BLE_AUTHENTICATED` | It completes the BLE security handshake (`CONFIG_DASHIO_BLE_SECURITY`) | The BLE connection |
| `DASHIO_APP_EVT_TCP_CONNECTED` / `_DISCONNECTED` | An app connects or disconnects over TCP | The TCP connection |
| `DASHIO_APP_EVT_TCP_AUTHENTICATED` | It completes the TCP security handshake (`CONFIG_DASHIO_TCP_SECURITY`) | The TCP connection |
| `DASHIO_APP_EVT_NETWORK_UP` / `_DOWN` | The device gains or loses a usable IP connection, on any interface (Zephyr's connection manager, `NET_EVENT_L4_CONNECTED`/`DISCONNECTED`) | |
| `DASHIO_APP_EVT_WIFI_CONNECT_FAILED` | A WiFi connection attempt failed. Each attempt; the device retries 5 s later, doubling to every 5 min, or after a wrong password to every hour (only new credentials can fix it, and they're tried at once). A wrong password or a misspelt network name from the Dash app shows here | `value`: Zephyr's `enum wifi_conn_status`: `WIFI_STATUS_CONN_WRONG_PASSWORD`, `_AP_NOT_FOUND`, `_TIMEOUT`, `_FAIL` (as the WiFi driver reports it), or a negative error when the WiFi stack refused the request before trying, e.g. a password shorter than 8 characters |
| `DASHIO_APP_EVT_MQTT_CONNECTED` / `_DISCONNECTED` | The connection to the Dash server over WiFi comes up or goes down. The library reconnects by itself | |
| `DASHIO_APP_EVT_LTE_CONNECTED` / `_DISCONNECTED` | The connection to the Dash server over LTE comes up or goes down. The modem reconnects by itself | `_DISCONNECTED`'s `value`: 0 when the modem powered down (`LTE_POWERED_DOWN` says why) or went to sleep (`LTE_PSM`), `-ENETDOWN` when the mobile network went, `-ECONNRESET` when the link to the server did |
| `DASHIO_APP_EVT_LTE_REGISTERED` / `_REGISTRATION_LOST` | The modem registers on the mobile network, or loses it (not when it powers down: `LTE_POWERED_DOWN`) | `value`: the signal strength (RSSI) in dBm when registering, 0 if not known yet |
| `DASHIO_APP_EVT_LTE_POWERED_DOWN` | The modem powered down: LTE turned off, new settings (it starts again with them), or the network refused the SIM, subscription, APN or network (PLMN) for good. After that it stays off for about a day, or until the app sets a new APN or PLMN, or `dashio_lte_retry_now()` | `value`: 0, `-EACCES` for that refusal, or another negative error |
| `DASHIO_APP_EVT_LTE_ERROR` | LTE can't run, and stays off: no modem the firmware can drive, a module ID that isn't the modem chosen in Kconfig, or a modem whose model (AT+CGMM) isn't its driver's | `value`: `-ENODEV` |
| `DASHIO_APP_EVT_SERVER_APP_ACTIVE` / `_INACTIVE` | A Dash app starts watching through the Dash server, or none has for `CONFIG_DASHIO_MQTT_APP_TIMEOUT` seconds or the server connection dropped. Not sent with the timeout 0 | `conn`: the server's transport |
| `DASHIO_APP_EVT_LTE_PSM` | LTE turned off has left the EG800G asleep in PSM, still registered, in place of powering it down ([power save](#connecting-now-and-then-power-save)). Turning LTE on wakes it | `value`: the TAU the network granted, in seconds |
| `DASHIO_APP_EVT_LTE_SIGNAL_POOR` | Before each connection to the Dash server the modem checks the signal (RSRP at least -130 dBm, SINR at least -13 dB, re-checked 3 times 3 s apart). When every check is poor, it doesn't connect for 2 min, doubling to 30 min, and stays registered. A device that connects now and then can stop LTE on this instead | `value`: seconds until it checks again |
| `DASHIO_APP_EVT_SERVER_LOGIN_REFUSED` | The Dash server refused the device's login, over WiFi or LTE, for a reason only new settings fix: usually a wrong Dash username or password. Each time; the retries back off (to 5 min over WiFi, an hour over LTE) until new credentials come | `conn`: the server's transport; `value`: the MQTT CONNACK return code (4 bad username or password, 5 not authorised, 1 or 2), 0 when the modem doesn't give one, or 420 when the server refused the device's certificate ([certificates.md](certificates.md)) |
| `DASHIO_APP_EVT_SAF_ENDED` | Store and forward: the Dash app's commands the Dash server held for the device have been through the application's handlers ([store and forward](#store-and-forward)). One follows each connection to the server, only with `SAF` in a layout's `deviceSetup` | `conn`: the server's transport; `value`: 0 (the server's `SAF END` came), `-ETIMEDOUT` (none within `CONFIG_DASHIO_SAF_END_TIMEOUT` seconds of connecting: store and forward is off for the device, or the server is older) or `-ENOTCONN` (the connection dropped first). After `SAF END`, it waits for a layout the server asked for |
| `DASHIO_APP_EVT_CLOCK_SET` | The clock is set: by the Dash server each time the device connects to it, by the Dash app, by `dashio_clock_set()`, or at startup from the board's RTC ([the clock](#the-clock)) | `conn`: where the time came from, `DASHIO_ALL_CONN` for the RTC or the application; `value`: UTC seconds |
| `DASHIO_APP_EVT_DEVICE_NAME_SET` | The Dash app renamed the device, or set it back to the default (`?`) | `conn`: where it came from. Read the name with `dashio_device_name()` |
| `DASHIO_APP_EVT_GNSS_FIX` | A GNSS fix from the LTE modem: read it with `dashio_gnss_last_fix()` | |
| `DASHIO_APP_EVT_GNSS_FIX_FAILED` | A fix from `dashio_gnss_fix_request()` didn't come before its timeout ([GNSS](#gnss)). The GNSS is off again, and the last fix unchanged | `value`: `-ETIMEDOUT` |
| `DASHIO_APP_EVT_PROV_SET` | The Dash app changed a setting in its provisioning menu (BLE Button Enable, LTE, GNSS, flight mode) | `conn`: where it came from; `value`: `enum dashio_prov_setting` |
| `DASHIO_APP_EVT_WIFI_LOGIN_SET` / `_DASH_LOGIN_SET` | The Dash app set the WiFi or Dash server credentials | The connection they came from. `_DASH_LOGIN_SET`'s `value`: 1 for a different account (with S2, its keys were cleared), 0 for the same one |
| `DASHIO_APP_EVT_BLE_KEY_CONFIRMED` | The Dash server confirmed a new S2 key, for BLE and TCP | |
| `DASHIO_APP_EVT_OTA_STARTED` | A firmware update started downloading | The connection it came from |
| `DASHIO_APP_EVT_OTA_CONFIRMED` | A new firmware was confirmed, so MCUboot keeps it: at `dashio_init()`, after `CONFIG_DASHIO_OTA_CONFIRM_DELAY`, or by `dashio_ota_confirm()` ([ota.md](ota.md#keeping-the-new-firmware)) | |
| `DASHIO_APP_EVT_OTA_ENDED` | It stopped without installing: no chunk for 10 s, the app cancelled it, or it failed. While one downloads (`dashio_ota_in_progress()`), nothing is sent to all connections, as writing flash is slow: pause your own work too | `value`: `-ETIMEDOUT`, `-ECANCELED` or `-EIO` |
| `DASHIO_APP_EVT_STORE_UPLOAD_ENDED` | The storage manager's upload to the Dash server ended ([storage.md](storage.md#a-connection-thats-only-on-now-and-then)): everything the server asked for was sent and acknowledged, there was nothing to send, or it gave up. One follows each connection to the Dash server, also when nothing is stored, the server doesn't answer, or the connection drops; another follows each upload while it stays connected (`CONFIG_DASHIO_DSM_UPLOAD_INTERVAL`). `dashio_store_uploading()` is already false | `conn`: the server's transport; `value`: 0, or `-ETIMEDOUT` (no clock or no reply to the request from the server within 30 s, or no ACK after a retry), `-ENOTCONN` (the connection dropped before the upload started), `-EIO` (NACK after a retry), `-EINVAL` (a request it couldn't read), `-EMSGSIZE` (the control info doesn't fit a message) or `-EPROTO` (a NACK with no upload running) |
| `DASHIO_APP_EVT_STORE_DATA_LOST` | The storage manager's flash was full, and values the Dash server hadn't got yet were overwritten: the history has a gap. Once, until an upload completes | `value`: the first lost value's time, UTC seconds |
| `DASHIO_APP_EVT_STORE_CLOCK_BEHIND` | Stored values are being refused because the clock is earlier than the newest one stored, e.g. set wrong or reset. They're refused until the clock passes it. Once, until a value is stored | `value`: the newest stored value's time, UTC seconds |
| `DASHIO_APP_EVT_REBOOTING` | The device is about to reboot | `value`: `DASHIO_REBOOT_APP_REQUEST`, `DASHIO_REBOOT_OTA` or `DASHIO_REBOOT_FACTORY_RESET` |
| `DASHIO_APP_EVT_CERT_INSTALLED` | A certificate for the Dash server was checked and installed (`CONFIG_DASHIO_CERT`): from the Dash app, or signed by the server | `conn`: where it came from; `value`: the state now, `enum dashio_cert_state` (`DASHIO_CERT_STATE_PENDING` for a first certificate) |
| `DASHIO_APP_EVT_CERT_REFUSED` | The Dash server wouldn't sign the device's certificate request | `conn`: the server's transport; `value`: 410 (not the owner's device, or a bad request), 411 (a renewal before the certificate's last year), 412 (a request within a minute of the last) or 413 (the server couldn't sign it) |
| `DASHIO_APP_EVT_INSTALLATION_SET` | The device joined an installation from the Dash app, was moved by the Dash server, went back from an account the server refused, or left with a new Dash login (`CONFIG_DASHIO_INSTALLATION`, [installations.md](installations.md)). It reconnects under the new account | `conn`: where it came from; `value`: `enum dashio_ins_change` |
| `DASHIO_APP_EVT_INSTALLATION_STATUS` | The Dash server answered the device's role report | `conn`: the server's transport; `value`: `enum dashio_ins_status` (`DASHIO_INS_STATUS_ASSIGNED`, `_TAKEN`, `_NO_ROLE`, `_NOT_INSTALLATION`) |
| `DASHIO_APP_EVT_NFC_READ` | A phone read the device's NFC tag (`CONFIG_DASHIO_NFC`, [nfc.md](nfc.md)): one is being held to the device | |
| `DASHIO_APP_EVT_TASKS_LOADED` | The device's tasks were loaded, at start or from the app (`CONFIG_DASHIO_TASKS`): a connection to other devices asks for its remote triggers' states again (**Other devices' messages**) | |
| `DASHIO_APP_EVT_SCREEN_OFF` / `_ON` | The device's screen went off, untouched for `CONFIG_DASHIO_DISPLAY_OFF_SECONDS`, or a touch woke it ([display.md](display.md)), e.g. to dim other lights or slow the application's updates | `conn`: the display |

To follow them, add an observer to the channel. A listener is the simplest:

```c
#include <dashio.h>
#include <zephyr/zbus/zbus.h>

static void dashio_events(const struct zbus_channel *chan)
{
	const struct dashio_app_event_msg *evt = zbus_chan_const_msg(chan);

	switch (evt->event) {
	case DASHIO_APP_EVT_MQTT_CONNECTED:
	case DASHIO_APP_EVT_LTE_CONNECTED:
		/* e.g. send what was stored while offline */
		break;
	case DASHIO_APP_EVT_REBOOTING:
		/* save state */
		break;
	default:
		break;
	}
}
ZBUS_LISTENER_DEFINE(dashio_events_listener, dashio_events);
ZBUS_CHAN_ADD_OBS(dashio_app_event_chan, dashio_events_listener, 0);
```

**A listener runs in the thread that publishes the event,** which may be the Bluetooth stack's, the connection manager's or a network thread. It must be quick and must not block or sleep. For anything more, use a `ZBUS_MSG_SUBSCRIBER` and read the events in a thread of your own:

```c
ZBUS_MSG_SUBSCRIBER_DEFINE(dashio_events_sub);
ZBUS_CHAN_ADD_OBS(dashio_app_event_chan, dashio_events_sub, 0);

static void events_thread(void)
{
	const struct zbus_channel *chan;
	struct dashio_app_event_msg evt;

	while (zbus_sub_wait_msg(&dashio_events_sub, &chan, &evt, K_FOREVER) == 0) {
		/* handle evt */
	}
}
K_THREAD_DEFINE(events_tid, 1024, events_thread, NULL, NULL, NULL, 7, 0, 0);
```

Any number of observers can follow the channel. A message subscriber needs `CONFIG_ZBUS_MSG_SUBSCRIBER`. An event that can't be published within 100 ms (an observer's queue is full) is dropped, with a warning logged.

## A connection in another module

A Zephyr module can add a connection of its own, such as a bus the library doesn't know about. It gets the same messages as the library's own connections, and what it receives goes to the same handlers and tasks. There can be one in a build: the external connection, `DASHIO_EXT_CONN`.

- The module's Kconfig selects `CONFIG_DASHIO_EXT_CONN`.
- One of its files defines the connection with `DASHIO_EXT_CONN_DEFINE()`. A missing definition is an undefined symbol when the build links, and a second one is a duplicate.
- It uses only `dashio_conn.h`, the library's header for writing a connection. That header stays the same from release to release. `dashio_internals.h` doesn't.

```c
#include <dashio_conn.h>

DASHIO_TX_QUEUE_DEFINE(my_tx_queue, DASHIO_EXT_CONN_BIT);
static dashio_rx_message_t my_parser;

/* Each message the library sends: a whole DashIO message, "\t<device ID>\t<control>\t...\n" */
static void my_tx_thread(void *p1, void *p2, void *p3)
{
	dashio_tx_queue_start(&my_tx_queue);
	while (1) {
		struct net_buf *buf = dashio_tx_queue_get(&my_tx_queue, K_FOREVER);

		if (buf != NULL) {
			my_bus_send(buf->data, buf->len);
			net_buf_unref(buf);
		}
	}
}
K_THREAD_STACK_DEFINE(my_tx_stack, 2048);
static struct k_thread my_tx_thread_data;

/* Called once by dashio_init(), after the library's own connections */
static bool my_init(void)
{
	dashio_rx_message_init(&my_parser);
	dashio_conn_ext_init(&my_parser.dashio_connection);
	k_thread_create(&my_tx_thread_data, my_tx_stack, K_THREAD_STACK_SIZEOF(my_tx_stack),
			my_tx_thread, NULL, NULL, NULL, K_PRIO_PREEMPT(5), 0, K_NO_WAIT);
	return true;
}

DASHIO_EXT_CONN_DEFINE("my bus", my_init, NULL);

/* From one thread, the bus's receive thread: bytes of DashIO messages, whole or in pieces */
void my_bus_received(const char *data, size_t len)
{
	dashio_rx_feed(&my_parser, data, len);
}
```

- **Sending:** the connection gets every message the device broadcasts (its controls' states, and the rest), and the replies to messages it passed in. It takes a reference to each in its queue, and must `net_buf_unref()` each one once it's sent. The tx pool's buffers are shared, so a connection that holds on to them stops every connection.
- **Receiving:** it's a local connection, like serial: the device treats what it passes in as it would messages from an app connected directly. It replies to WHO and STATUS, and accepts settings such as NAME. The module decides which messages it passes in. A bus between devices might pass only control messages. A message must carry the device's ID, `dashio_device_id()`, except WHO. A message for another device is dropped.
- **Connected:** `dashio_connected(DASHIO_EXT_CONN)` calls the connection's `connected` function, or is always true when that's `NULL`, as for a bus that can't tell.
- **Debug events** name the connection by the name given to `DASHIO_EXT_CONN_DEFINE()`.

`tests/ext_conn` has a loopback connection written this way.

### Other devices' messages

A connection that carries other Dash devices' messages, such as a bus between devices, passes them
in for tasks between devices ([tasks.md](tasks.md#tasks-between-devices),
`CONFIG_DASHIO_TASK_REMOTE`). Each message has a hop count, which the connection carries with it.

- **Commands for this device** from another device's task: `dashio_rx_feed_remote(&parser, data,
  len, hops)`, in place of `dashio_rx_feed()`. They reach the handlers and tasks as the app's do,
  and `dashio_rx_msg_t` says `remote` and `hops`. Anything but a control's command (BTTN, SLDR,
  KNOB, TEXT, SLCTR, CLR) is dropped: another device can't ask for STATUS or set NAME.
- **Other devices' states**: `dashio_remote_state(message, len, hops)`, from any thread, with the
  message as that device sent it (`\t<its ID>\t<type>\t<control ID>\t<fields>\n`). It returns
  `-ENOENT` when no task wants it, so the connection can pass in every state it sees.
- **What the tasks want**: `dashio_remote_wanted(out, max)` lists the remote triggers (device ID,
  control type and ID), for a connection that asks other devices for their states, at start and on
  `DASHIO_APP_EVT_TASKS_LOADED`.
- **Sending**: each buffer's `struct dashio_tx_meta` has `hops`, the message's hop count (0 for
  what the firmware sends, more for what a task's output sends), and `command`. A command is a
  task's `send` for another device, `\t<its ID>\t<type>\t<control ID>[\t<value>]\n` as the app
  would send it, and goes only to the external connection. Everything else the device sends is its
  own.

### Security between devices

A secure connection, such as a bus whose devices share a key, runs S1/S2's handshake with other
devices to let one in, and sends secrets over its session ([security.md](security.md)). Its
Kconfig selects `CONFIG_DASHIO_SECURITY`, and it uses `dashio_security.h`, which is kept stable
across releases like `dashio_conn.h`. Everything is in bytes, as a bus carries it; the Dash app's
base64 forms are the same protocol.

- **The initiator** (the side the Dash app has with a device, here a device already in, admitting
  another): `dash_sec_initiator_start()` gives nonce I and public key I to send.
  `dash_sec_initiator_finish()` takes the reply's nonce R and public key R and the password, and
  gives the key confirmation tag to send. The session can encrypt at once, and is authenticated
  when the other side's first message decrypts.
- **The responder** (the device being let in): `dashio_sec_join_respond()` takes nonce I and
  public key I and gives nonce R and public key R; `dashio_sec_join_verify()` checks the tag. The
  passwords are the device's S2 keys (current, previous and pending, as over BLE) and the ones
  the connection gives (an install code, an NFC tap's key), **never S1's built-in key**: it's
  public, so anyone could join with it. `-ENOENT` when there's none. `dashio_sec_s2_active()`
  says whether the device has an S2 key, so the connection can say which password it takes.
  `dash_sec_responder_connect_bin()` and `dash_sec_verify_tag_alt()` do the same with passwords
  of the connection's choosing.
- **Encrypting bytes**: `dash_sec_encrypt_bytes()` and `dash_sec_decrypt_bytes()`, S1/S2's `ENC`
  on a byte string, with the additional data the connection gives (`dash_sec_aad()` makes
  `ENC`'s, `\t<device ID>\tENC\t\n`): AES-256-GCM, the nonce four zero bytes and the 64-bit
  big-endian counter, a 16-byte tag, each side with its own key. A counter below the next one
  expected is a replay (`-EALREADY`); one that doesn't verify is `-EBADMSG`, and gives back
  nothing of the plaintext.

The session is the caller's (`struct dash_sec_session`), and the calls lock, so threads can share
one. `dash_sec_reset()` wipes it.

### BUS messages

The Dash app sets up a secure bus with `BUS` messages to a device, over its usual connections:
make the first key, list the bus's devices, admit a device with its password, leave. What each one
does is the connection's: it registers the handler, and the library takes the messages, checks
where they came from, and passes them on.

```c
static dashio_connection_t admit_from; /* Where the app's ADMIT came from */

static void my_bus(const dashio_rx_msg_t *msg)
{
	char reply[64];

	if (msg->control_id == NULL) { /* A bare BUS: the device's state */
		int len = snprintf(reply, sizeof(reply), "\t%s\tBUS\tNONE\t0\n",
				   dashio_device_id());

		dashio_send_to(&msg->dashio_from_connection, reply, len);
	} else if (strcmp(msg->control_id, "ADMIT") == 0 && msg->control_data.bus.argc == 2) {
		admit_from = msg->dashio_from_connection; /* The result comes after the handshake */
		/* ... args[0] is the device ID, args[1] its password ... */
	}
}
DASHIO_BUS_HANDLER_DEFINE(my_bus, my_bus);
```

- **The message:** `\t<id>\tBUS[\t<subcommand>[\t<argument>...]]\n`. The subcommand is
  `msg->control_id` (`NULL` for a bare `BUS`), and up to three arguments are in
  `msg->control_data.bus` (`args`, `argc`). A message with more is dropped as malformed. A new
  subcommand needs no change in the library.
- **Only from a secure source:** a `BUS` message carries join passwords and changes who can command
  the device, so the handler gets it only when it came in an `ENC` message (BLE or TCP with
  security; `msg->encrypted`) or from the Dash server (MQTT, LTE). In plain text (BLE, even
  authenticated, or TCP without security, serial) or from the external connection itself, it's
  logged and dropped.
- **Replies:** `dashio_send_to(conn, message, len)` sends a message to that connection only, never
  as a broadcast, so a device list or a join's result goes only to the app that asked. Keep
  `msg->dashio_from_connection` for a reply that comes later, but forget it when that connection
  goes (`DASHIO_APP_EVT_BLE_DISCONNECTED` or `DASHIO_APP_EVT_TCP_DISCONNECTED` naming it, on
  `dashio_app_event_chan`): a BLE handle and a TCP socket are reused, so a later reply could
  reach another app that has connected since. Over BLE, `BUS` replies are always
  encrypted (`ENC`), whatever `CONFIG_DASHIO_BLE_SECURITY_ENCRYPT_REPLIES` says; over TCP with
  security everything is.
- **WHO:** with a handler, the device's WHO ends with `BUS`, after the security level and `TSK`
  when there are those (`\t<id>\tWHO\t<type>\t<name>\t<layout ID>\tS1\tTSK\tBUS\n`), and the app
  offers to set up the bus.
- **Without a handler,** neither: the device doesn't answer `BUS`, and WHO has no `BUS`. At most
  one handler per build: the first is used.

`tests/ext_conn` has a handler that takes them, and shows plain ones dropped.
