# The device's own screen

A device with a screen can show its layout on it, drawn the way the Dash app draws it, with LVGL (`CONFIG_DASHIO_DISPLAY`). This is work in progress: it runs on `native_sim`, and hasn't yet been run on a board.

## How it works

- The screen is a connection, like BLE or serial (`DASHIO_DISPLAY_CONN`). It gets every control's state, as the other connections do, and draws it.
- When someone uses a control on the screen, it sends the message the app would send. Your handler gets it as it would from the app, so a device needs no screen-specific code: it replies with the new state, and the screen and every app see it.
- The layout is built in at build time: the same `config_N.c64` the app gets (see [layouts.md](layouts.md)), or a layout of its own.
- The screen keeps each control's last values, so a view shows them as soon as it's drawn.

## Adding a screen

The board needs a display chosen in its devicetree (`zephyr,display`). Then:

```KConfig
CONFIG_DASHIO_DISPLAY=y           # selects LVGL and DISPLAY
CONFIG_LV_Z_MEM_POOL_SIZE=32768   # LVGL's pool: see below
CONFIG_LV_FONT_MONTSERRAT_14=y    # and the other sizes the layout needs
CONFIG_INPUT=y                    # for touch or keys
```

Fonts are chosen by size as the app sizes its text, from the Montserrat sizes the application enables. Enable the sizes your screen needs: text is drawn in the largest enabled size that isn't larger than the app's, or the smallest enabled if none is that small.

### Touch and keys

Input is LVGL's, from the devicetree:

- **Touch** (`zephyr,lvgl-pointer-input`): a tap on the header shows the next view. Using a control on the screen works as it does in the app: press a Button, turn a Knob, drag a Slider, open a Menu, ButtonGroup or Selector's list, or type into a TextBox.
- **Keys or an encoder** (`zephyr,lvgl-keypad-input`, `zephyr,lvgl-encoder-input`): previous and next move between the header and the controls, left and right (or the encoder) set a Knob or Slider 5% a step, and enter presses.

`samples/display/boards/native_sim.overlay` sets up both.

## Which layout it shows

| The application has | The screen shows |
|---|---|
| `config_display.c64` | That layout, for the screen alone |
| Only `config_N.c64` files | The one the app would get with `CONFIG_DASHIO_DISPLAY_COLUMNS` columns (default 1, a phone's layout, for a portrait screen): the largest N not above it, otherwise the smallest |

The screen shows one DeviceView at a time, and tapping the header shows the next. With `CONFIG_DASHIO_DISPLAY_VIEW_SECONDS` set, the views also take turns by themselves while nobody is touching the screen.

### A landscape screen: views side by side

The app's layouts are portrait: the app doesn't turn to landscape. Stretched across a landscape screen, a view would be squashed, so a screen wider than it is tall shows views side by side instead, each in a column of its own. Each column draws its view as a portrait screen of that size would. As many go across as fit with each column no wider than it is tall: two on an 800×480 screen. `CONFIG_DASHIO_DISPLAY_VIEWS_ACROSS` sets the number instead (1 to 4).

The header has each view's title over its column. Tapping it shows the next views, as many as are on the screen; when the layout has no more views than that, all of them are always shown.

### Mounting: turned, and pixels that aren't square

A screen can be mounted either way up. `CONFIG_DASHIO_DISPLAY_ROTATION` (0, 90, 180 or 270) says how far it's turned clockwise from how its display draws, and the picture and touch are turned to match: a landscape panel turned 90 or 270 degrees is a portrait screen, which shows one view at a time. It's set with `display_set_orientation()` before LVGL starts, so the display's driver must support it; if it doesn't, the screen stays as it is and logs an error.

Some panels' pixels aren't square. The app stretches its grid to fill the screen, so a stretched rectangle looks as it would in the app, but a stretched circle is an oval. `CONFIG_DASHIO_DISPLAY_PIXEL_ASPECT` is a pixel's width over its height as the display draws (before the rotation), in thousandths: the picture's width in mm over its columns, divided by its height in mm over its rows, times 1000. Waveshare's ESP32-S3-Touch-LCD-7 is 155 × 86 mm for 800 × 480: 1081. Other than 1000, the controls with circles (Knob, Dial, Direction, Colour picker) are drawn larger one way and scaled back by LVGL, text and icons with them. LVGL draws each through a layer of up to the draw buffer's size at 4 bytes a pixel (about 170 KB on 800×480), from its pool: the build fails unless `CONFIG_LV_Z_MEM_POOL_SIZE` has twice that, so put the pool in PSRAM ([below](#lvgls-pool)).

### A small screen: the mini device view

The app has a **mini device view** (python-dashio's `MiniDeviceView`, MDVW in the layout): a square of a few display-only controls, under a title bar with the device's name. With `CONFIG_DASHIO_DISPLAY_MINI`, the screen shows that view instead of the DeviceViews, filling the screen under the title bar.

- It's display only: touches and keys do nothing, a Slider shows its bar alone, and a Button shows its state.
- It holds the types the app allows there: TextBox, Label, Dial, Slider, Button, Direction and Table. Any other type is warned about and left out.
- The layout must have a mini device view, or the build fails. If it has more than one, the first is shown.
- Only the control types it uses need to be built (see below).

Without `CONFIG_DASHIO_DISPLAY_MINI`, a mini device view's controls are left out.

## The controls it draws

Each type is drawn as the app draws it, in every style the app has. Each type has an option of its own, and all are on by default. Turn off the types your layout doesn't use to save flash. If a layout has a control whose type is turned off, the build fails, naming the control and the option it needs.

| Option | Draws |
|---|---|
| `CONFIG_DASHIO_DISPLAY_DIAL` | Dial |
| `_KNOB` | Knob |
| `_SLIDER` | Slider, in a view and in a Menu |
| `_BUTTON` | Button, with the app's icons |
| `_MENU` | Menu: tapped, opens its controls in a pop-up. Those controls need their own options |
| `_BUTTON_GROUP` | ButtonGroup: tapped, opens its Buttons in a pop-up. Selects `_BUTTON` |
| `_TEXT_BOX` | TextBox, with each of the app's formats; one with a keyboard opens LVGL's keyboard |
| `_SELECTOR` | Selector: tapped, opens its list |
| `_LABEL` | Label |
| `_DIRECTION` | Direction |
| `_CHART` | Chart: lines and bars on its axes, and its key |
| `_TIME_GRAPH` | Time Graph, with the app's zoom and scrolling |
| `_EVENT_LOG` | Event Log: its newest event; tapped, every event kept |
| `_TABLE` | Table |
| `_COLOR_PICKER` | Colour picker: the wheel or spectrum, sending the colour picked |

The screen doesn't draw a Map or an AV display: one in the layout shows as its frame and title, empty.

**Icons:** the build rasterises each icon the layout's Buttons, Menus and ButtonGroups use, from the app's own icons, at the size the screen draws it. A device can name another icon in its messages; to show any icon, turn on `CONFIG_DASHIO_DISPLAY_ICONS_ALL`. This builds every icon at each size, about 60 icons per size.

**History:** a Time Graph and an Event Log show only what the device sends while the screen runs; they don't show the Dash server's history. A Time Graph needs the clock set ([api.md](api.md#the-clock)).

## Options

| Option | Default | |
|---|---|---|
| `CONFIG_DASHIO_DISPLAY_COLUMNS` | 1 | The layout to show, as above |
| `CONFIG_DASHIO_DISPLAY_VIEWS_ACROSS` | 0 (as many as fit) | Views side by side, on a landscape screen |
| `CONFIG_DASHIO_DISPLAY_ROTATION` | 0 | How the screen is mounted, in degrees clockwise ([above](#mounting-turned-and-pixels-that-arent-square)) |
| `CONFIG_DASHIO_DISPLAY_PIXEL_ASPECT` | 1000 | A pixel's width over its height, in thousandths, for a screen whose pixels aren't square |
| `CONFIG_DASHIO_DISPLAY_MINI` | n | Show the mini device view |
| `CONFIG_DASHIO_DISPLAY_VIEW_SECONDS` | 0 (never) | Seconds each view is shown before the next, while the screen is untouched |
| `CONFIG_DASHIO_DISPLAY_OFF_SECONDS` | 0 (never) | Seconds untouched before the screen goes off (`display_blanking_on()`). A touch wakes it, and only wakes it; whether the backlight goes off is up to the display driver |
| `CONFIG_DASHIO_DISPLAY_UTC_OFFSET` | 0 | The screen's time zone, in minutes ahead of UTC, for times in TextBoxes, Event Logs and Time Graphs. Daylight saving isn't followed |
| `CONFIG_DASHIO_DISPLAY_MSG_SIZE` | `CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH` | The longest message the screen takes; longer ones aren't shown |
| `CONFIG_DASHIO_DISPLAY_STACK_SIZE` | 8192 | The display thread, which decodes messages and draws. `samples/display` takes 5.7 KB of it on an ESP32-S3 |
| `CONFIG_DASHIO_DISPLAY_LOG_LEVEL` | 0 | 0 off to 4 debug |

## RAM

A device with a screen is expected to have external RAM (PSRAM), so the defaults favour drawing what the app draws over saving memory. Most of the cost is in what the screen keeps:

| What | Option (default) | Cost |
|---|---|---|
| Each control's last values | `CONFIG_DASHIO_DISPLAY_STATE_SIZE` (128) | Twice this for each control in the layout. A TextBox, Selector or Direction whose message is longer than this is cleared |
| The controls in a view | `CONFIG_DASHIO_DISPLAY_VIEW_CONTROLS` (32) | About 32 bytes each; a view with more shows the first this many |
| Each Log TextBox | `CONFIG_DASHIO_DISPLAY_TEXT_LOG_SIZE` (1024) | This many bytes of its last lines |
| Each Chart | `_CHART_LINES` (8), `_CHART_POINTS` (200) | About 4 bytes a point |
| Each Time Graph | `_TIME_GRAPH_LINES` (8), `_TIME_GRAPH_POINTS` (1024) | 16 bytes a point: 128 KB for each Time Graph with the defaults. When a line is full, its oldest quarter goes |
| Each Event Log | `_EVENT_LOG_EVENTS` (32), `_EVENT_LOG_TEXT` (256) | Events × (text + 16 bytes). When it's full, the oldest event goes |
| Each Table | `_TABLE_ROWS` (40, as the app), `_TABLE_ROW_TEXT` (128) | Rows × (text + 1 byte) |
| LVGL's pool | `CONFIG_LV_Z_MEM_POOL_SIZE` | The objects of the view on the screen and its pop-ups: measured as above |
| A Colour picker's wheel | `CONFIG_LV_Z_MEM_POOL_SIZE` | 4 bytes a pixel of the wheel, from LVGL's pool. If that runs short, it's drawn at half size or less |

**In PSRAM.** On an ESP32 with PSRAM turned on (`CONFIG_SOC_FAMILY_ESPRESSIF_SPIRAM`, or `CONFIG_ESP_SPIRAM` in older trees), everything in the table above except LVGL's pool goes in PSRAM by default (`CONFIG_DASHIO_DISPLAY_STORE_PSRAM`): the kept values and every Chart's, Time Graph's, Event Log's, Table's and Log TextBox's store. The gallery's layout, with two Time Graphs, needs 133 KB of internal RAM this way; with the stores in internal RAM, it doesn't fit in an ESP32-S3's. LVGL's pool is set separately, below. On other SoCs the stores are in internal RAM.

### LVGL's pool

LVGL takes its objects from a pool of its own, `CONFIG_LV_Z_MEM_POOL_SIZE` (Zephyr's default is only 2 KB). Only the view on the screen and its open pop-ups have objects, so the pool needs to hold the largest view, with the pop-ups over it. **If the pool runs out, LVGL crashes**: it doesn't check its own allocations unless `CONFIG_ASSERT` is on.

The screen measures the pool. Once each view and pop-up is drawn, it logs how much of the pool is in use and the most used so far:

```
<inf> dashio_display: Settings: LVGL's pool has 19200 bytes in use; the most so far, 20944 of 32768
```

The first time the most used passes 75% of the pool, it warns, naming what was on the screen. To size the pool, go through every view and open every Menu, ButtonGroup, Selector list, TextBox input and Event Log, then set the pool to about one and a half times the most used. One view can need much more than another: the gallery's views use 12 to 22 KB each, but its Colour pickers' wheels take 166 KB. The measurement needs `CONFIG_SYS_HEAP_RUNTIME_STATS`, which `CONFIG_DASHIO_DISPLAY` turns on by default.

**In PSRAM.** Zephyr can put the pool in external RAM, where it can be several MB:

- On the ESP32-S3, turn on PSRAM and put the pool in its own section, which the ESP32-S3's linker script places in PSRAM:

  ```KConfig
  CONFIG_SOC_FAMILY_ESPRESSIF_SPIRAM=y       # CONFIG_ESP_SPIRAM in older trees
  CONFIG_LV_Z_MEMORY_POOL_CUSTOM_SECTION=y
  CONFIG_LV_Z_MEM_POOL_SIZE=1048576
  ```

  The board's devicetree must give the PSRAM's size (`&psram0 { size = <DT_SIZE_M(8)>; };`).

- On other SoCs with external RAM in the devicetree (a `zephyr,memory-region` node), use `CONFIG_LV_Z_MEMORY_POOL_ZEPHYR_REGION` and name the region in `CONFIG_LV_Z_MEMORY_POOL_ZEPHYR_REGION_NAME`.

LVGL's draw buffers (`CONFIG_LV_Z_VDB_SIZE`) can go in PSRAM in the same way (`CONFIG_LV_Z_VDB_CUSTOM_SECTION`), but they are what the display driver sends, and not every driver can send from PSRAM. They haven't been tried there yet.

## Trying it

`samples/display` shows a layout on `native_sim`, in a window or saved as screenshots, with touch, keys and a tap-through test (`taps.conf`). Its README has the steps. `tests/display_gallery` has a layout with every control type in every style, and the mini device view, for comparing the screen with the app side by side.
