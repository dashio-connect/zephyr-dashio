# Display gallery

Every control the device's screen (`CONFIG_DASHIO_DISPLAY`, #44) draws, in each of its styles, with
fixed values, so the screen can be compared with the Dash app control by control.

| View | What's on it |
|---|---|
| Pie dials | Pie and Pie Inverted, the number left, right, centre and off, with and without min and max |
| Bar dials | The rest of Pie Inverted, and the Bar dials the same way |
| Knobs | The dial following the knob or set on its own, Normal and Pan, min and max; a coloured view, the controls' fill half transparent |
| Sliders | Segmented and solid, two bars, a bar alone (disabled), upright and across; no borders (`BASIC`) |
| Buttons | Basic and highlight, on and off, text, icon and both, narrow and wide; a Menu and a ButtonGroup |
| Text and labels | Text boxes (aligned left, centre with a caption, right with units), a Selector, the four label styles; the app's light theme |
| Directions and titles | NSEW, degrees, degrees with text; each title position; a larger title font, title boxes half transparent |
| Charts | Lines on both axes over bars, with every axis title; segmented and peak bars, the x numbers between the grid lines, no y numbers |
| Time graphs | At 30 minutes: lines on both axes over steps (BAR), a break in one; booleans and a line with no y numbers |
| Event logs | The newest of three events, a long line wrapped; a log with no events, its title at the top; a light view |
| Colour pickers | A wheel wider than high (its slider at the side) and one higher than wide (its slider under it); the spectrum |
| Tables | Two columns with headings, the units after the values, a missing row, text and numbers with the precision off; four columns at three figures, the units by the labels, more rows than fit |

Some values are past the control's red value, so the red parts show. `VALUES` in `gallery.py` lists
them all, `CHARTS` the Charts' lines, `TIME_GRAPHS` the Time Graphs', `EVENT_LOGS` the Event Logs'
events and `TABLES` the Tables' rows. On the screen the clock starts at 2026-12-15 12:00 UTC, so the Time Graphs' points and the
Event Logs' events (sent to the screen as the device would send them from its store) are the same
each run.

## In the Dash app

Run the gallery as a device on this computer, over TCP, with python-dashio (Python 3.11 or later).
Its mini device view, with a Table on it, needs python-dashio's `master` from 2026-12-15 or later,
newer than the 3.18.0 release:

```sh
PYTHONPATH=<python-dashio checkout> python3 gallery.py --serve
```

Find "Display gallery" in the Dash app on the same network, and screenshot each view, with the phone
upright and the view one column wide.

## On the screen

`python3 gallery.py` writes `config_1.c64`, the same layout, for a `native_sim` build of the screen.

The layout has a mini device view too, for a small screen. To see it, build with
`-DEXTRA_CONF_FILE=<gallery>/mini.conf` and `-DEXTRA_DTC_OVERLAY_FILE=<gallery>/mini.overlay` (320×240) or
`mini_oled.overlay` (128×64): the screen then shows that view alone, filling it under a title bar
with the device's name, and saves one screenshot.
