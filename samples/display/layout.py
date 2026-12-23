#!/usr/bin/env python3
"""Generate config_1.c64, this sample's layout, with python-dashio (pip install dashio).

The same layout is drawn on the device's screen (CONFIG_DASHIO_DISPLAY) and in the Dash app. The
controls have the same types and IDs as src/main.c. Run it again after changing the layout, with
LAYOUT_REVISION raised.
"""
from pathlib import Path

import dashio

LAYOUT_REVISION = 3
# What each build offers the Dash app (docs/layouts.md): the sample's Kconfig chooses the directory.
# With app.conf, BLE connects the app, to compare its views with the screen's.
DEVICE_SETUPS = {
    ".": "NAME",
    "layouts/ble": "BLE,NAME",
}


def pos(x, y, width, height):
    return dashio.ControlPosition(x, y, width, height)


def make_controls():
    climate = dashio.DeviceView("dv_clim", "Climate", style=dashio.DeviceViewStyle.BORDERS,
                                control_color=dashio.Color.WHITE_SMOKE,
                                control_border_color=dashio.Color.DIM_GRAY)
    controls = dashio.DeviceView("dv_ctrl", "Controls", style=dashio.DeviceViewStyle.BORDERS,
                                 control_color=dashio.Color.WHITE_SMOKE,
                                 control_border_color=dashio.Color.DIM_GRAY)
    climate_controls = [
        dashio.Dial("TEMP", "Temperature", dial_min=0, dial_max=40, red_value=30, units="°C",
                    precision=dashio.Precision.ONE, style=dashio.DialStyle.PIE, dial_fill_color=dashio.Color.ORANGE,
                    control_position=pos(0.0, 0.0, 0.5, 0.36)),
        dashio.Dial("HUMID", "Humidity", dial_min=0, dial_max=100, red_value=85, units="%",
                    precision=dashio.Precision.OFF, style=dashio.DialStyle.BAR, dial_fill_color=dashio.Color.DODGER_BLUE,
                    control_position=pos(0.5, 0.0, 0.5, 0.36)),
        dashio.Knob("TARGET", "Target", dial_min=5, dial_max=35, red_value=30,
                    dial_mode=dashio.DialMode.FOLLOW, control_position=pos(0.2, 0.38, 0.6, 0.38)),
        dashio.TextBox("STATUS", "Status", text_align=dashio.TextAlignment.CENTER,
                       control_position=pos(0.0, 0.8, 1.0, 0.18)),
    ]
    menu = dashio.Menu("SETTINGS", "Settings", text="More", control_position=pos(0.0, 0.82, 1.0, 0.16))
    control_controls = [
        dashio.Selector("MODE", "Mode", selection=["Auto", "Manual", "Off"],
                        control_position=pos(0.0, 0.0, 1.0, 0.18)),
        dashio.Button("HEATER", "Heater", text="Heat", on_color=dashio.Color.RED,
                      off_color=dashio.Color.DIM_GRAY, control_position=pos(0.0, 0.2, 0.33, 0.2)),
        dashio.Button("FAN", "Fan", text="Fan", on_color=dashio.Color.DODGER_BLUE,
                      off_color=dashio.Color.DIM_GRAY, control_position=pos(0.335, 0.2, 0.33, 0.2)),
        dashio.Button("LIGHTS", "Lights", text="Light", on_color=dashio.Color.GOLD,
                      off_color=dashio.Color.DIM_GRAY, control_position=pos(0.67, 0.2, 0.33, 0.2)),
        dashio.Slider("LEVEL", "Level", bar_min=0, bar_max=100, red_value=90,
                      bar_color=dashio.Color.LIME_GREEN, control_position=pos(0.0, 0.42, 1.0, 0.18)),
        dashio.Label("NOTE", "Shown on the device and in the app", control_position=pos(0.0, 0.62, 1.0, 0.16)),
        menu,
    ]
    # The knob sets the fan speed; the bars are the two fans' speeds, as measured
    in_menu = dashio.Slider("FANSPD", "Fan speed", bar_min=0, bar_max=100,
                            bar_mode=dashio.BarMode.MSG, bar_color=dashio.Color.DODGER_BLUE)
    for control in climate_controls:
        climate.add_control(control)
    for control in control_controls:
        controls.add_control(control)
    menu.add_control(in_menu)

    # The mini device view: the card the Dash apps show on their Cards screen, and what a small screen
    # shows with CONFIG_DASHIO_DISPLAY_MINI. Its controls are also on the DeviceViews, so the device
    # sends each value once and both show it; the buttons show as indicators. Positions are ratios of
    # the square under the title, 0 to 1
    by_id = {control.control_id: control for control in climate_controls + control_controls}
    mini = dashio.MiniDeviceView("MDV1", style=dashio.DeviceViewStyle.BORDERS, icon=dashio.Icon.HOUSE,
                                 control_color=dashio.Color.WHITE_SMOKE,
                                 control_border_color=dashio.Color.DIM_GRAY)
    for control_id, position in {
        "TEMP": (0.0, 0.0, 0.5, 0.45),
        "HUMID": (0.5, 0.0, 0.5, 0.45),
        "STATUS": (0.0, 0.47, 1.0, 0.2),
        "HEATER": (0.0, 0.7, 0.32, 0.3),
        "FAN": (0.34, 0.7, 0.32, 0.3),
        "LIGHTS": (0.68, 0.7, 0.32, 0.3),
    }.items():
        mini.add_control(by_id[control_id], pos(*position))
    return [climate, controls] + climate_controls + control_controls + [in_menu, mini]


def write_layout():
    for directory, device_setup in DEVICE_SETUPS.items():
        cfg = dashio.decode_cfg64(dashio.generate_cfg64(*make_controls(), cfg_rev=LAYOUT_REVISION))
        cfg["CFG"]["deviceSetup"] = device_setup
        path = Path(directory) / "config_1.c64"
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text('"' + dashio.encode_cfg64(cfg) + '"\n', encoding="utf-8")
        print(f"Wrote {path}, cfgRev", LAYOUT_REVISION, device_setup)


if __name__ == "__main__":
    write_layout()
