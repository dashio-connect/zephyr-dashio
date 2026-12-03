# Controls

Every control the library supports: the functions that set its state, and what its handler receives when the Dash app changes it. The functions are declared in `include/dashio.h`. How the controls look (size, colours, ranges, titles) is set in the layout, not in C: see [layouts.md](layouts.md). python-dashio's [documentation](https://github.com/dashio-connect/python-dashio/blob/master/Documents/Documentation.md) has pictures of each control and describes its layout settings.

## How controls work

- A control is identified by its **ID**, up to 8 characters, the same in the layout and in C. A longer one fails the build if it's in the layout, and a send with it fails with `-EINVAL`. The type comes from the function you call: `dashio_send_knob("KNB", ...)` is the Knob `KNB` in the layout.
- `dashio_init_<control>()` sets the control's state without sending it. `dashio_send_<control>()` sets it and sends it to every connection (BLE, TCP and the Dash server), unless it's unchanged ([api.md](api.md#controls)). Both return 0 or a negative error.
- The library keeps every control's latest state and sends them all when an app connects and asks for the device's status, so call `dashio_init_*()` for every control at startup. A control without a state shows nothing until it's first sent.
- **`_na` variants** send "not available": the app shows the control greyed out, for example when a sensor has failed.
- Some controls in the layout have two parts with separate states, set by separate functions under the same ID: a Knob's knob and its dial (`dashio_send_knob()`, `dashio_send_knob_dial()`), a Slider's slider and its bar (`dashio_send_slider()`, `dashio_send_single_bar()`), a TextBox's text and its caption.
- When the app changes a control, the handler defined for its type and ID is called (see [api.md](api.md#handling-messages-from-the-dash-app)). **Send the new state back from the handler**, as the examples do: that tells the app the device took the change, and shows it in every other app connected to the device.
- **Keep text ASCII.** The Dash apps currently drop every non-ASCII byte from what a device sends, so `21.5°C` shows as `21.5C` and `µ` or an accented letter disappears (dashio-connect/dash#128). The library passes UTF-8 through unchanged, so nothing warns you. This applies to all text: text boxes and their captions, titles, Direction text, event log lines, alarms, and table and chart labels. Write `deg C` or `C` in place of `°C`.
- Controls inside Menus, ButtonGroups and the provisioning menu work the same way. The library sends their states when one is opened ([layouts.md](layouts.md#menus-buttongroups-and-the-provisioning-menu)).

## Summary

| Control (python-dashio class) | Set its state | Handler type | The app sends |
|---|---|---|---|
| Button (`Button`) | `dashio_send_button()`, `_icon()`, `_icon_text()` | `DASHIO_CONTROL_BUTTON` | A tap, no value |
| Knob (`Knob`) | `dashio_send_knob()`, `dashio_send_knob_dial()` | `DASHIO_CONTROL_KNOB` | `rx_float_value` |
| Slider (`Slider`) | `dashio_send_slider()`, `dashio_send_single_bar()` | `DASHIO_CONTROL_SLIDER` | `rx_float_value` |
| Selector (`Selector`) | `dashio_send_selector()`, `_position()` | `DASHIO_CONTROL_SELECTOR` | `rx_int_value`: the position, from 0 |
| TextBox (`TextBox`) | `dashio_send_text_box()`, `_caption()` | `DASHIO_CONTROL_TEXT` | `text` |
| ColorPicker (`ColorPicker`) | `dashio_send_color_picker()` | `DASHIO_CONTROL_COLOR` | `text`, e.g. `#ff8000` |
| Dial (`Dial`) | `dashio_send_dial()` | | |
| Direction (`Direction`) | `dashio_send_direction()`, `_text()` | | |
| Bar (`Slider` without a knob) | `dashio_send_single_bar()`, `dashio_send_double_bar()` | | |
| TimeGraph (`TimeGraph`) | `dashio_send_time_graph_line()`, `_bar()`, `_bool()`, `_delete()` | | |
| Chart (`Chart`) | `dashio_chart_*()`, `dashio_send_chart()` | | |
| Table (`Table`) | `dashio_table_*()`, `dashio_send_table()` | | |
| EventLog (`EventLog`) | `dashio_send_event_log()` | | |
| Map (`Map`) | `dashio_send_map_waypoint()` | | |
| AudioVisualDisplay (`AudioVisualDisplay`) | `dashio_send_audio_visual()` | | |
| Alarm (`Alarm`) | `dashio_send_alarm()` | | |
| Menu, ButtonGroup | Nothing: from the layout | `DASHIO_CONTROL_MENU`, `DASHIO_CONTROL_BUTTON_GROUP` | Opened |
| Label, DeviceView | Nothing: layout only | | |

Not supported yet: a Map's whole track at once.

## Input controls

### Button

<img src="images/control-button.png" width="180" alt="A Button showing a bell icon">

```c
dashio_init_button("PUMP", DASHIO_BUTTON_OFF);

static void pump_handler(const dashio_rx_msg_t *msg)
{
	pump_on = !pump_on;
	dashio_send_button("PUMP", pump_on ? DASHIO_BUTTON_ON : DASHIO_BUTTON_OFF);
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_BUTTON, "PUMP", pump_handler);
```

- States: `DASHIO_BUTTON_ON`, `DASHIO_BUTTON_OFF` and `DASHIO_BUTTON_FLASH`. The on and off colours are in the layout.
- `dashio_send_button_icon(id, state, icon)` also changes its icon (`DASHIO_ICON_*`, e.g. `DASHIO_ICON_PLAY`). `dashio_send_button_icon_text(id, state, icon, text)` also changes its text (up to 48 characters).
- A tap has no value. Whether a button toggles, or acts once, is up to your handler.

### Knob

<img src="images/control-knob.png" width="180" alt="A Knob at 6.5 of 10, with its dial filled to the same value in blue">

```c
dashio_init_knob("VOL", 20);       /* Where the knob points */
dashio_init_knob_dial("VOL", 20);  /* The dial around it, e.g. the value actually reached */

static void vol_handler(const dashio_rx_msg_t *msg)
{
	volume = msg->control_data.rx_float_value;
	dashio_send_knob("VOL", volume);
	dashio_send_knob_dial("VOL", volume);
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_KNOB, "VOL", vol_handler);
```

The range is in the layout. `dashio_send_knob_na()` and `dashio_send_knob_dial_na()` show it as not available.

### Slider

<img src="images/control-slider.png" height="300" alt="A vertical Slider with its knob at 6.5 of 10">

```c
dashio_init_slider("SPEED", 50);      /* The slider's knob */
dashio_init_single_bar("SPEED", 42);  /* Its bar, e.g. the measured speed */
```

The handler gets `rx_float_value`. Whether the app sends while the slider is dragged, or only on release, is in the layout (`send_only_on_release` in python-dashio).

### Selector

<img src="images/control-selector.png" width="300" alt="A Selector showing Medium">

```c
static const char *modes[] = {"Off", "Heat", "Cool"};

dashio_init_selector("MODE", 0, modes, ARRAY_SIZE(modes));

static void mode_handler(const dashio_rx_msg_t *msg)
{
	mode = msg->control_data.rx_int_value;
	dashio_send_selector_position("MODE", mode);
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_SELECTOR, "MODE", mode_handler);
```

- `dashio_send_selector()` sends the position and the list of options (up to 48 characters each). `dashio_send_selector_position()` sends only the position, after the list has been sent once.
- The handler gets the chosen position, from 0. Check it's in range before using it.

### TextBox

```c
static char label[32] = "Kitchen";

dashio_init_text_box("LABEL", label, DASHIO_COLOR_WHITE);

static void label_handler(const dashio_rx_msg_t *msg)
{
	snprintf(label, sizeof(label), "%s", msg->control_data.text);
	dashio_send_text_box("LABEL", label, DASHIO_COLOR_WHITE);
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_TEXT, "LABEL", label_handler);
```

- The colour is one of the named colours in `include/dashio_color.h` (`DASHIO_COLOR_*`).
- `dashio_send_text_box_caption()` sets the caption, shown with the text, as the layout's caption mode decides.
- A TextBox is editable in the app unless the layout sets its keyboard to none (`Keyboard.NONE`), which makes it a display. The keyboard type (text, numbers, date, time...) is in the layout. The handler always gets text: parse numbers yourself.
- `msg->control_data.text` is only valid during the handler: copy it.
- Send ASCII text: the apps drop non-ASCII characters, such as `°` ([How controls work](#how-controls-work)).
- **Date/Time text boxes** (python-dashio: `text_format=TextFormat.DATETIME`, with a `TIME` keyboard to enter a time): the app sends a time in ISO 8601 with the phone's UTC offset, e.g. `16:30:00+1300`, and shows what the device sends in the phone's time zone, so send times in the same form. The device's clock is UTC (the Dash server sets it), so to act on a local time, keep the offset from the app's text. [samples/greenhouse](../samples/greenhouse) does this for its lights times (`time_parse()` and `time_format()` in `src/settings.c`).

### ColorPicker

<img src="images/control-color-picker.png" width="300" alt="A ColorPicker: a colour wheel and a brightness slider, on a blue background showing the chosen colour">

`dashio_send_color_picker("LED", red, green, blue)` sets it from 0 to 255 components. The handler gets the colour as text, `#rrggbb`.

## Display controls

<img src="images/control-dial.png" width="180" alt="A Dial reading 6.5 m/s"> <img src="images/control-direction.png" width="180" alt="A Direction control, a compass-style pointer">

| Control | Functions |
|---|---|
| Dial | `dashio_send_dial(id, value)`, `dashio_send_dial_na(id)` |
| Direction | `dashio_send_direction(id, degrees)`, `dashio_send_direction_text(id, degrees, text)`, `dashio_send_direction_na(id)` |
| Bar | `dashio_send_single_bar(id, value)`, `dashio_send_double_bar(id, value1, value2)`, and `_na()` |

A Direction's text is shown with its pointer, e.g. `"NNE"` or `"12 kn"`, up to 48 characters (`DASHIO_DIRECTION_TEXT_LEN`); it goes with the value, so send both together.

Each has an `init` function too. Ranges, units, colours and styles are in the layout, and so is the precision a Dial or Table shows. It's the number of **significant digits**, not decimal places: 20.34 shows as 20 with `Precision.ONE` or `TWO`, and 20.3 with `THREE`. Without one (`Precision.OFF`) the app chooses.

Values are sent to 5 significant digits (tables to 6), as python-dashio sends them: `7`, `42.5`, `0.75`, and an exponent only for very large or small values (`1.2346e+05`).

## Time graphs

A time graph shows lines of values over time. Each line has an ID, a name, a colour and an axis (`'L'` or `'R'`), and is sent with each value:

```c
dashio_send_time_graph_line("TG1", "TEMP", "Temperature", DASHIO_COLOR_RED, 'L', 21.5f);
dashio_send_time_graph_bar("TG1", "RAIN", "Rain", DASHIO_COLOR_BLUE, 'R', 1.2f);
dashio_send_time_graph_bool("TG1", "PUMP", "Pump", DASHIO_COLOR_GREEN, 'R', true);
dashio_send_time_graph_delete("TG1", "RAIN", "Rain"); /* Removes the line */
```

<img src="images/timegraph-battery.png" width="340" alt="A Battery time graph over 48 hours: voltage lines on the left axis, current lines on the right axis, and charging shown as shaded bands"> <img src="images/timegraph-temperature.png" width="340" alt="A Temperature time graph showing four weeks of a PCB's temperature">

Left: lines on both axes, and bool lines (`dashio_send_time_graph_bool()`, here charging) as shaded bands. Right: four weeks of history from the Dash server.

- Each point is stamped with the device's clock, so **points are only sent once the clock is set**. Before that, only the line is sent. The Dash server sets the clock each time the device connects to it (`DASHIO_APP_EVT_CLOCK_SET`). The Dash app can set it too, a board's RTC keeps it across a restart, and you can set it with `dashio_clock_set()`, e.g. from GNSS: see [api.md](api.md#the-clock).
- Only connected apps see a live point. For the app to show the line's history, the Dash server must keep them (`dashio_storage_enable()`), or the device must store them and upload them (the storage manager): see [storage.md](storage.md).

## Event logs

An event log shows a list of timestamped entries, each with a colour and one or more lines of text:

<img src="images/control-event-log.png" width="300" alt="An Event Log entry: its time, the device's name, and the text Door opened">

```c
const char *lines[] = {"Pump started", "Tank at 35%"};

dashio_send_event_log("LOG1", DASHIO_COLOR_GREEN, lines, ARRAY_SIZE(lines));
```

- An entry has the device's time once the clock is set (see Time graphs), and is sent without one before that.
- Tabs and newlines in the lines are removed. An entry must fit in `CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH`.
- As with time graphs, only connected apps see a live entry, and one sent while nothing is connected (e.g. at startup) is lost: see [api.md](api.md#controls). For the app to show the log's history, store the entries: see [storage.md](storage.md).

## Maps

A map shows tracks of positions:

```c
dashio_send_map_waypoint("MAP1", "TRK1", -43.519748, 172.542164);
```

- Each call adds a point to the track, `""` for the map's default track. Latitude and longitude are in degrees, sent to 6 decimal places.
- Only connected apps see a live point. For the app to show a track's history, ask the Dash server to keep it with `dashio_storage_enable(DASHIO_CONTROL_MAP, "MAP1")`: see [storage.md](storage.md#without-the-storage-manager). Or store the waypoints on the device, so the history has no gaps while it's offline: `dashio_store_map_point()` with the storage manager.

## Audio visual displays

An audio visual display plays the image, video or sound at a URL:

```c
dashio_init_audio_visual("AVD1", "https://example.com/camera.jpg");
dashio_send_audio_visual("AVD1", "https://example.com/camera.jpg"); /* Change it */
```

The URL is the control's state, sent with the status like other controls.

## Charts

A chart shows lines of values against an x axis that isn't time. It needs `CONFIG_DASHIO_CHART`. The chart's data is kept in a structure you provide:

<img src="images/control-chart.png" width="340" alt="A Chart with a red line and blue bars">

```c
static dashio_chart_control_t chart;

dashio_chart_init(&chart, "CHT1");
dashio_chart_add_line(&chart, "L1", "Sales", DASHIO_CHART_LINE_TYPE_BAR, DASHIO_COLOR_BLUE, 'L');

static const float sales[] = {3.1f, 4.2f, 2.7f};

dashio_chart_add_data(&chart, "L1", sales, ARRAY_SIZE(sales));
dashio_send_chart(&chart); /* For apps already connected; it's also sent with the status */
```

- Line types: `DASHIO_CHART_LINE_TYPE_LINE`, `_BAR`, `_SEGBAR`, `_PEAKBAR`.
- `dashio_chart_clear_line_data()` empties a line.
- Sizes: `CONFIG_DASHIO_CHART_COUNT` charts, `CONFIG_DASHIO_MAX_NUMBER_CHART_LINES` lines each, `CONFIG_DASHIO_MAX_NUMBER_CHART_DATA_POINTS` points per line. Line names are up to 11 characters.

## Tables

A table shows rows of text. It needs `CONFIG_DASHIO_TABLE`:

<img src="images/control-table.png" width="340" alt="A Table with a label column and four data columns, and rows for Kitchen, Lounge and Garage">

```c
static dashio_table_control_t table;

dashio_table_init(&table, "TBL1", 2);                  /* 2 data columns */
int row = dashio_table_add_row(&table, "Tank", "L");   /* Label and units; returns the row */

dashio_table_add_data_float(&table, row, 0, 120.5f);
dashio_table_add_data(&table, row, 1, "Full");
dashio_send_table(&table); /* For apps already connected; it's also sent with the status */
```

- `dashio_table_add_data_int()` adds an integer. Cells hold up to 15 characters, and labels and units up to 11.
- `dashio_table_clear_row_data()` empties a row's cells. `dashio_table_clear_all_data()` empties every row's cells, keeping the rows and their labels (its second argument is unused).
- Sizes: `CONFIG_DASHIO_TABLE_COUNT` tables, `CONFIG_DASHIO_MAX_NUMBER_TABLE_ROWS` rows, `CONFIG_DASHIO_MAX_NUMBER_TABLE_ROW_ITEMS` columns.

## Alarms

```c
dashio_send_alarm("ALM1", "Tank low", "Below 10% at the north tank");
```

An alarm is a notification on the phone, sent through the Dash server, so it needs a Dash server connection (`CONFIG_DASHIO_MQTT` or `CONFIG_DASHIO_LTE`): one sent while the device isn't connected to the server is lost. The phone gets it even when the app isn't open. Alarms aren't part of the layout: the ID is yours to choose.

## Containers and views

<img src="images/control-menu.png" width="300" alt="A Menu on a view: a button with a menu icon and its text"> <img src="images/control-button-group.png" width="300" alt="A ButtonGroup on a view: a button with a menu icon and its text">

- **Menu** and **ButtonGroup**: their contents come from the layout. Their handlers (`DASHIO_CONTROL_MENU`, `DASHIO_CONTROL_BUTTON_GROUP`) are optional, and are called after the library has replied to the app opening one.
- **The provisioning menu**: define a handler for `DASHIO_CONTROL_PROVISIONING`, `"PROV"`, to know when the app opens it.
- **Label** and **DeviceView** are layout only.

See [layouts.md](layouts.md#menus-buttongroups-and-the-provisioning-menu) and [samples/menus](../samples/menus).
