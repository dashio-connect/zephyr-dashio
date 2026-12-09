# Storing history

A time graph in the Dash app shows the history of its lines, not only the points sent while the app was open. The history comes from the Dash server. With the **storage manager**, the device keeps its time graph values, event log entries and map waypoints in flash and uploads them to the Dash server, so the history has no gaps, even across times when the device was offline.

It needs a Dash server connection (`CONFIG_DASHIO_MQTT` or `CONFIG_DASHIO_LTE`) and a flash partition for the data.

<img src="images/timegraph-history.png" width="250" alt="The mqtt_history sample in the Dash app: a temperature dial, the Alarm above knob, the Log every and Connect every selectors, and a time graph of the last hour's readings">

## Without the storage manager

The Dash server can also keep a control's history from the live values the device sends while it's connected: a time graph's points, an event log's entries or a map's waypoints. Ask it to with `dashio_storage_enable()`, once at startup:

```c
dashio_storage_enable(DASHIO_CONTROL_TIME_GRAPH, "TG1");
dashio_storage_enable(DASHIO_CONTROL_LOG, "LOG1");
dashio_storage_enable(DASHIO_CONTROL_MAP, "MAP1");
```

The device sends the server an `STE` message for each one every time it connects to the server. There are gaps in the history while the device is offline; the storage manager fills them. Up to `CONFIG_DASHIO_SERVER_STORE_COUNT` (16) controls, the storage manager's included.

## Enabling it

```KConfig
CONFIG_DASHIO_STORAGE_MANAGER=y
```

The board's devicetree must have a partition labelled `dsm_data_partition`. Most boards don't, so add one in an overlay, from free flash or by shrinking another partition. For example, 700 KB on an ESP32-S3 with 4 MB of flash, on Zephyr `main`:

```dts
&flash0 {
	partitions {
		dsm_data_partition: partition@309000 {
			compatible = "zephyr,mapped-partition";
			label = "DSM_DATA";
			reg = <0x00309000 0x000AF000>;
		};
	};
};
```

(On nRF Connect SDK v3.4 the partitions are still `fixed-partitions`, without the per-partition `compatible`.) The data is a log: when it's full, the oldest 4 KB of it makes way for new values. A time graph value takes 20 bytes of flash (an event log entry more, with its text), so 700 KB holds about 35,000 values: for one line stored every 30 s, about 12 days. Once uploaded, the history is kept by the Dash server, so the partition only needs to cover the time the device might be offline.

## Using it

Register what's stored at startup, after `dashio_init()`, then store each value as you send it:

```c
dashio_init("TempLog", "Temperature");
dashio_store_add_time_graph_line("TG1", "TEMP", "Temperature", "LINE", "red", 'L');
dashio_store_add_log("LOG1");

/* Each reading */
dashio_send_time_graph_line("TG1", "TEMP", "Temperature", DASHIO_COLOR_RED, 'L', t); /* Live */
dashio_store_time_graph_float("TG1", "TEMP", t);                                    /* History */

/* An event */
char *lines[] = {"Pump started", "Tank at 40%"};

dashio_store_event_log("LOG1", "green", lines, ARRAY_SIZE(lines));
```

| Function | |
|---|---|
| `dashio_store_add_time_graph_line(control_id, line_id, name, type, color, axis)` | Registers a time graph line. `type` is the line type as text (`"LINE"`, `"BAR"`, `"BOOL"`...), `color` a colour name (`"red"`) or `""`, `axis` `'L'` or `'R'` |
| `dashio_store_add_log(control_id)` | Registers an event log |
| `dashio_store_add_map_track(control_id, track_id, name, color)` | Registers a map track |
| `dashio_store_add_map_position(control_id, track_id, name, color)` | Registers a map track for which the server keeps only the latest position: a "where it is now" marker rather than a track log |
| `dashio_store_time_graph_float(control_id, line_id, value)` | Stores a value, stamped with the current time |
| `dashio_store_time_graph_bool(control_id, line_id, value)` | Stores a value for a `BOOL` line |
| `dashio_store_time_graph_array(control_id, line_id, values)` | Stores several values at once, as text, e.g. `"[1,2,3]"` |
| `dashio_store_event_log(control_id, color, lines, num_lines)` | Stores an event log entry of up to `CONFIG_DASHIO_DSM_MAX_LOG_LINES` lines of text (3 by default) |
| `dashio_store_map_point(control_id, track_id, latitude, longitude)` | Stores a waypoint, in degrees |
| `dashio_store_clear_time_graph_line(control_id, line_id)`, `dashio_store_clear_map_track(control_id, track_id)`, `dashio_store_clear_event_log(control_id)` | Clears the history the server holds for it, at the next upload; values stored after the call are kept (see below) |

With LTE and `CONFIG_DASHIO_GNSS_MAP_ID`, the library registers the GNSS track and stores each fix itself.

The `dashio_store_*()` functions return false if the value wasn't stored, most often because the clock isn't set yet. Entries are queued for the storage manager's thread, which writes them to flash; a call waits up to 2 s if the queue is full.

Register everything before storing anything, and keep the same lines, tracks and logs in the same order from one firmware to the next. The values in flash belong to what was registered when they were stored: when the storage manager finds a different set registered (another line, one fewer, or the same in another order), it erases the stored values, so those the server hadn't got are lost.

## How it works

1. When the device connects to the Dash server, it tells the Dash server which time graphs, event logs and maps it stores (`STE`), and asks it for the time (`CLK`).
2. The server's reply sets the device's clock (`DASHIO_APP_EVT_CLOCK_SET`). **Values are only stored once the clock is set**, since each one is stamped with the time. After a restart, nothing is stored until something sets it again: the Dash server when the device reconnects, the Dash app, your application (`dashio_clock_set()`), or at startup a battery-backed RTC (`CONFIG_DASHIO_RTC`). See [api.md](api.md#the-clock).
3. The device then asks the server what it already has, and uploads the rest (`DATA SDU` messages). Each upload ends with `DASHIO_APP_EVT_STORE_UPLOAD_ENDED` ([api.md](api.md#events)), `value` 0 when it succeeded or had nothing to send; `dashio_store_uploading()` says whether it's still going.
4. While the device stays connected, it uploads again every `CONFIG_DASHIO_DSM_UPLOAD_INTERVAL` seconds (5 minutes) when something new was stored: the server keeps a stored line's, log's or track's history from the uploads, not from the live values. So the history in the app is up to this far behind; set it shorter for a device that's always connected, or 0 to upload only on connecting.
5. The Dash app gets the history from the server.

If the connection drops, values are still stored, and the device uploads what the server is missing when it reconnects.

Sending each value live as well (`dashio_send_time_graph_line()` and the like, as above) shows it in apps connected at the time. The server answers the upload's request with the newest value it has of each line, so a live value that reached it before the upload would hide the stored values older than it, for good. So from connecting to the server until an upload has completed, a stored line's, log's or track's live values go to BLE and TCP but not to the server, which gets them in the upload. If the upload fails, they're held from the server until an upload on a later connection completes.

Two events say when values don't make it: `DASHIO_APP_EVT_STORE_DATA_LOST` when the flash filled up and values the server hadn't got were overwritten, and `DASHIO_APP_EVT_STORE_CLOCK_BEHIND` when values are refused because the clock is earlier than the newest one stored.

### In flash

The values are a log on Zephyr's flash circular buffer (FCB): each one a record of its line, track or log, its time and its value in a few bytes, appended in time order. Each upload's acknowledgements are records too, so after a restart the next upload starts where the last one got to, and skips whole sectors of values the server already has. Opening the log after a restart reads a little of the flash, not all of it. A power cut while a value is being written loses that value only.

Releases before 0.33.0 kept the values in an NVS ring instead. The first start after updating erases them: values the server hadn't got by then are lost, once.

### Starting a line again

`dashio_store_clear_time_graph_line()`, `dashio_store_clear_map_track()` and `dashio_store_clear_event_log()` clear the history the Dash server holds for a registered line, track or log: use them when the old history no longer belongs with the new, e.g. when a line is reused for another sensor. The clear is stored in order with the values, so it survives a restart and waits for the next upload, which has the server delete what it holds (a line's or track's name and colour stay) and then store the values stored after the call. Values stored before it go too. It doesn't need the clock.

## A connection that's only on now and then

A device on a battery may turn its connection to the Dash server on only now and then, e.g. LTE once an hour, store values meanwhile, and turn it off again once the server has them. The upload's end says when:

- Every connection to the Dash server gives a `DASHIO_APP_EVT_STORE_UPLOAD_ENDED` for its first upload: when the server has everything, when there was nothing to send, or when it gave up (the server didn't answer within 30 s, or the connection dropped). So waiting for it never waits for ever.
- `dashio_store_uploading()` is true from connecting until then.
- A connection that stays on longer than `CONFIG_DASHIO_DSM_UPLOAD_INTERVAL` uploads again, with another event; turning it off after the first is fine.
- Give the connection a limit of your own too, for when it never connects: no network, or the modem can't register.
- With store and forward (`SAF` in a layout), wait for `DASHIO_APP_EVT_SAF_ENDED` too, so the Dash app's held commands aren't lost ([api.md](api.md#store-and-forward)). It also comes once per connection.

```c
#define UPLOAD_EVERY K_HOURS(1)
#define CONNECT_LIMIT K_MINUTES(5)  /* If it never connects */

static K_SEM_DEFINE(upload_ended, 0, 1);

static void events(const struct zbus_channel *chan)
{
	const struct dashio_app_event_msg *evt = zbus_chan_const_msg(chan);

	if (evt->event == DASHIO_APP_EVT_STORE_UPLOAD_ENDED) {
		k_sem_give(&upload_ended);
	}
}
ZBUS_LISTENER_DEFINE(upload_listener, events);
ZBUS_CHAN_ADD_OBS(dashio_app_event_chan, upload_listener, 0);

/* In your own thread, e.g. main() after dashio_init() */
for (;;) {
	k_sem_reset(&upload_ended);
	(void)dashio_lte_enable(true);
	(void)k_sem_take(&upload_ended, CONNECT_LIMIT);
	(void)dashio_lte_enable(false);  /* Says OFFLINE and powers the modem down */
	k_sleep(UPLOAD_EVERY);
}
```

Build with `CONFIG_DASHIO_DASH_SERVER_DEFAULT_LTE`, or turn the default connection off first. `value` is 0 when the server has everything; on an error the values stay stored, and the next connection uploads them. While a Dash app watches through the server you may want to leave the connection on (`dashio_server_app_active()`).

## Sizing and cost

| Kconfig | Default | |
|---|---|---|
| `CONFIG_DASHIO_DSM_MAX_TIME_GRAPHS` | 6 | Time graphs with stored lines |
| `CONFIG_DASHIO_DSM_MAX_LINES_PER_TIME_GRAPH` | 6 | Stored lines in each |
| `CONFIG_DASHIO_DSM_MAX_EVENT_LOGS` | 1 | Stored event logs, up to 4 (48 bytes of RAM each) |
| `CONFIG_DASHIO_DSM_MAX_LOG_LINES` | 3 | Lines in a stored event log entry, up to 10, of up to 63 characters. More lines raise the default entry size below |
| `CONFIG_DASHIO_DSM_MAX_ENTRY_DATA` | 256 | The largest stored value, in bytes: an array takes 1 more than its text, an event log entry 2 plus its colour plus 1 more than each line. The save queue holds 10 |
| `CONFIG_DASHIO_DSM_UPLOAD_INTERVAL` | 300 | While connected, upload what was stored since the last upload this often, in seconds; 0 only on connecting |
| `CONFIG_DASHIO_DSM_STACK_SIZE` | 2560 | The storage manager's thread |
| `CONFIG_DASHIO_DSM_SDU_PACKET_SIZE` | 4096 | The largest upload message, from 1024. Over LTE, uploads are also no larger than the modem's publish limit (`CONFIG_DASHIO_EG800G_MAX_PUBLISH_LEN`, 1500; `_SIM7672_`, 4095), so there's no need to set it for the modem. Two buffers of this size |

One event log can be stored by default: a second `dashio_store_add_log()` fails until `CONFIG_DASHIO_DSM_MAX_EVENT_LOGS` is raised. The RAM the storage manager uses is mostly the line registry, which grows with the two time graph maximums: lower them to what your application needs. The log's table of the partition's sectors takes 8 bytes for each 4 KB of it, up to 2 KB: a partition over 1 MB is divided into 256 sectors of several pages each (up to 16 MB). See [configuration.md](configuration.md) for measured costs. On an ESP32 with PSRAM, the registry and buffers go in PSRAM (`CONFIG_DASHIO_BUFFERS_IN_PSRAM`).

`dashio_factory_reset()` erases the stored data along with the settings.

[samples/mqtt_history](../samples/mqtt_history) stores a temperature with `storage.conf`, and connects every 10 minutes to upload it, as above.
