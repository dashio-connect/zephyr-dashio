#!/usr/bin/env python3
"""Generate this sample's layouts, config_1.c64, config_2.c64 and config_3.c64, with python-dashio
(pip install dashio): one for phones, one for fold-out phones and one for tablets.

The controls have the same types and IDs as src/main.c. Run it again after changing a layout, with
LAYOUT_REVISION raised, so the Dash app fetches the new one. Run with --serve to show the phone
layout from this computer over TCP, to try it in the Dash app before flashing anything (the controls
do nothing: python-dashio's Examples/greenhouse runs the whole controller in Python).
"""
import sys
import time

import dashio

LAYOUT_REVISION = 5
# The connections, and the settings the Dash app may change: matches prj.conf (docs/layouts.md)
DEVICE_SETUP = "BLE,MQTT,NAME,WIFI,DASH,CLK"
MODES = ["Auto", "Manual"]

# A layout for each number of columns the Dash app reports: 1 for phones, 2 for fold-out phones and 3
# for tablets. Each is (views, positions):
#   views: DeviceView ID -> (title, number of columns the view is wide)
#   positions: control ID -> (DeviceView ID, (x, y, width, height)), as ratios of the view's size
LAYOUTS = {
    1: (
        {"clim": ("Climate", 1), "ctrl": ("Controls", 1), "hist": ("History", 1), "dev": ("Device", 1)},
        {
            "TEMP": ("clim", (0.0, 0.0, 0.5, 0.3)),
            "HUMID": ("clim", (0.5, 0.0, 0.5, 0.3)),
            "TARGET": ("clim", (0.2, 0.32, 0.6, 0.4)),
            "STATUS": ("clim", (0.0, 0.75, 1.0, 0.1)),
            "MODE": ("ctrl", (0.0, 0.0, 1.0, 0.12)),
            "HEATER": ("ctrl", (0.0, 0.15, 0.33, 0.2)),
            "FAN": ("ctrl", (0.335, 0.15, 0.33, 0.2)),
            "LIGHTS": ("ctrl", (0.67, 0.15, 0.33, 0.2)),
            "CLIMATE": ("hist", (0.0, 0.0, 1.0, 0.55)),
            "EVENTS": ("hist", (0.0, 0.57, 1.0, 0.43)),
            "SYSTEM": ("dev", (0.0, 0.0, 1.0, 0.5)),
        },
    ),
    # Climate and controls on the left, history on the right; the device on a view of its own
    2: (
        {"main": ("Greenhouse", 2), "dev": ("Device", 1)},
        {
            "TEMP": ("main", (0.0, 0.0, 0.24, 0.22)),
            "HUMID": ("main", (0.25, 0.0, 0.24, 0.22)),
            "TARGET": ("main", (0.05, 0.24, 0.39, 0.3)),
            "STATUS": ("main", (0.0, 0.56, 0.49, 0.07)),
            "MODE": ("main", (0.0, 0.65, 0.49, 0.1)),
            "HEATER": ("main", (0.0, 0.77, 0.16, 0.15)),
            "FAN": ("main", (0.165, 0.77, 0.16, 0.15)),
            "LIGHTS": ("main", (0.33, 0.77, 0.16, 0.15)),
            "CLIMATE": ("main", (0.51, 0.0, 0.49, 0.6)),
            "EVENTS": ("main", (0.51, 0.62, 0.49, 0.38)),
            "SYSTEM": ("dev", (0.0, 0.0, 1.0, 0.5)),
        },
    ),
    # Climate, then controls and events, then history; the device on a view of its own
    3: (
        {"main": ("Greenhouse", 3), "dev": ("Device", 1)},
        {
            "TEMP": ("main", (0.0, 0.0, 0.16, 0.25)),
            "HUMID": ("main", (0.17, 0.0, 0.16, 0.25)),
            "TARGET": ("main", (0.0, 0.27, 0.33, 0.33)),
            "STATUS": ("main", (0.0, 0.62, 0.33, 0.08)),
            "MODE": ("main", (0.35, 0.0, 0.3, 0.1)),
            "HEATER": ("main", (0.35, 0.12, 0.095, 0.15)),
            "FAN": ("main", (0.4525, 0.12, 0.095, 0.15)),
            "LIGHTS": ("main", (0.555, 0.12, 0.095, 0.15)),
            "EVENTS": ("main", (0.35, 0.3, 0.3, 0.7)),
            "CLIMATE": ("main", (0.67, 0.0, 0.33, 1.0)),
            "SYSTEM": ("dev", (0.0, 0.0, 1.0, 0.5)),
        },
    ),
}

# The mini device view: the card the Dash apps show on their Cards screen, with the device's name as
# its title. It's the same in every layout. Its controls are also on a DeviceView, so the device sends
# each value once and the app shows it in both places; the buttons show as indicators.
# Control ID -> (x, y, width, height), as ratios of the square under the title
MINI = {
    "TEMP": (0.0, 0.0, 0.5, 0.45),
    "HUMID": (0.5, 0.0, 0.5, 0.45),
    "STATUS": (0.0, 0.47, 1.0, 0.2),
    "HEATER": (0.0, 0.7, 0.32, 0.3),
    "FAN": (0.34, 0.7, 0.32, 0.3),
    "LIGHTS": (0.68, 0.7, 0.32, 0.3),
}


def make_controls(views, positions):
    """The views and controls, positioned for one layout"""
    device_views = {key: dashio.DeviceView(f"dv_{key}", title, num_columns=columns)
                    for key, (title, columns) in views.items()}
    controls = list(device_views.values())

    def place(control_class, control_id, *args, **kwargs):
        """Make a control in its place: python-dashio takes the position when a control is made"""
        view, position = positions[control_id]
        control = control_class(control_id, *args, control_position=dashio.ControlPosition(*position), **kwargs)
        device_views[view].add_control(control)
        controls.append(control)

    place(dashio.Dial, "TEMP", "Temperature", dial_min=0.0, dial_max=40.0, red_value=30.0, units="°C",
          precision=dashio.Precision.THREE)  # Significant digits: 20.3
    place(dashio.Dial, "HUMID", "Humidity", dial_min=0.0, dial_max=100.0, red_value=85.0, units="%",
          dial_fill_color=dashio.Color.DODGER_BLUE)
    # The knob sets the target; its dial shows the temperature
    place(dashio.Knob, "TARGET", "Target Temperature", dial_min=5.0, dial_max=35.0, red_value=30.0,
          show_min_max=True)
    place(dashio.TextBox, "STATUS", "Status", text_align=dashio.TextAlignment.CENTER,
          keyboard_type=dashio.Keyboard.NONE)
    place(dashio.Selector, "MODE", "Mode", selection=MODES)
    place(dashio.Button, "HEATER", "Heater", icon_name=dashio.Icon.TEMPERATURE, on_color=dashio.Color.RED,
          off_color=dashio.Color.DARK_GRAY)
    place(dashio.Button, "FAN", "Fan", icon_name=dashio.Icon.FAN, on_color=dashio.Color.DODGER_BLUE,
          off_color=dashio.Color.DARK_GRAY)
    place(dashio.Button, "LIGHTS", "Lights", icon_name=dashio.Icon.LIGHT_BULB, on_color=dashio.Color.GOLD,
          off_color=dashio.Color.DARK_GRAY)
    # Temperature and target on the left axis, humidity on the right: the lines come from the device
    place(dashio.TimeGraph, "CLIMATE", "Climate", y_axis_label="°C", y_axis_min=0.0, y_axis_max=40.0,
          y_axis_label_rt="%", y_axis_min_rt=0.0, y_axis_max_rt=100.0)
    place(dashio.EventLog, "EVENTS", "Events")
    place(dashio.Table, "SYSTEM", "Device", columns=2, label_width_percent=45)

    # Settings changed less often go in the Dash app's provisioning menu (the device's settings),
    # not on a view. The Menu still needs a position, or the app doesn't show it
    setup = dashio.Menu("SETUP", "Greenhouse Settings", text="Greenhouse Settings", icon_name=dashio.Icon.COG,
                        control_position=dashio.ControlPosition(0.0, 0.0, 1.0, 0.2))
    setup.parent_id = "PROV"
    controls.append(setup)
    # The slider's bar shows the humidity against the limit
    for control in (
        dashio.Slider("MAXHUM", "Max Humidity %", bar_min=40.0, bar_max=95.0, red_value=90.0, show_min_max=True),
        # Date/Time format: the app shows the time in the phone's time zone, and offers a time keyboard
        dashio.TextBox("LT_ON", "Lights On", text_format=dashio.TextFormat.DATETIME,
                       keyboard_type=dashio.Keyboard.TIME),
        dashio.TextBox("LT_OFF", "Lights Off", text_format=dashio.TextFormat.DATETIME,
                       keyboard_type=dashio.Keyboard.TIME),
    ):
        setup.add_control(control)
        controls.append(control)

    mini = dashio.MiniDeviceView("MDV1", icon=dashio.Icon.HOUSE)
    by_id = {control.control_id: control for control in controls}
    for control_id, position in MINI.items():
        mini.add_control(by_id[control_id], dashio.ControlPosition(*position))
    controls.append(mini)
    return controls


def write_layouts():
    for columns, layout in LAYOUTS.items():
        cfg = dashio.decode_cfg64(dashio.generate_cfg64(*make_controls(*layout), cfg_rev=LAYOUT_REVISION))
        cfg["CFG"]["deviceSetup"] = DEVICE_SETUP
        with open(f"config_{columns}.c64", "w", encoding="utf-8") as f:
            f.write('"' + dashio.encode_cfg64(cfg) + '"\n')
        print(f"Wrote config_{columns}.c64, cfgRev", LAYOUT_REVISION)


def serve():
    device = dashio.Device("Greenhouse", "proto1", "Prototype")
    dashio.TCPConnection().add_device(device)
    for control in make_controls(*LAYOUTS[1]):
        device.add_control(control)
    print("Serving over TCP: add it in the Dash app, Ctrl-C to stop")
    while True:
        time.sleep(1)


if __name__ == "__main__":
    serve() if "--serve" in sys.argv else write_layouts()
