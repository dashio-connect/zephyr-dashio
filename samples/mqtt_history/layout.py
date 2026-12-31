#!/usr/bin/env python3
"""Generate config_1.c64, this sample's layout, with python-dashio (pip install dashio).

The controls have the same types and IDs as src/main.c, and the same selector items. Raise
LAYOUT_REVISION when the layout changes.
"""
from pathlib import Path

import dashio

LAYOUT_REVISION = 5
LOG_RATES = ["10 s", "30 s", "1 min", "5 min", "15 min"]
UPLOAD_RATES = ["Always", "5 min", "10 min", "15 min", "1 hour", "6 hours"]


def make_controls():
    view = dashio.DeviceView("main", "Temperature")
    dial = dashio.Dial("TEMP", "Now", dial_min=0.0, dial_max=40.0, units="°C",
                       control_position=dashio.ControlPosition(0.0, 0.02, 0.5, 0.28))
    alarm = dashio.Knob("ALARM", "Alarm above", dial_min=0.0, dial_max=40.0, red_value=30.0, show_min_max=True,
                        control_position=dashio.ControlPosition(0.5, 0.02, 0.5, 0.28))
    log_rate = dashio.Selector("LOGRATE", "Log every", selection=LOG_RATES,
                               control_position=dashio.ControlPosition(0.0, 0.32, 0.5, 0.1))
    upload_rate = dashio.Selector("UPLOAD", "Connect every", selection=UPLOAD_RATES,
                                  control_position=dashio.ControlPosition(0.5, 0.32, 0.5, 0.1))
    graph = dashio.TimeGraph("TG1", "History", control_position=dashio.ControlPosition(0.0, 0.45, 1.0, 0.53))
    controls = (dial, alarm, log_rate, upload_rate, graph)
    for control in controls:
        view.add_control(control)
    # The mini device view: the card the Dash apps show on their Cards screen, with the device's name
    # as its title. Its controls are also on a DeviceView, so the device sends each value once and the
    # app shows it in both places. Positions are ratios of the square under the title, 0 to 1.
    mini = dashio.MiniDeviceView("MDV1", icon=dashio.Icon.TEMPERATURE)
    mini.add_control(dial, dashio.ControlPosition(0.1, 0.05, 0.8, 0.9))
    return (view, *controls, mini)


if __name__ == "__main__":
    cfg = dashio.decode_cfg64(dashio.generate_cfg64(*make_controls(), cfg_rev=LAYOUT_REVISION))
    # The knob shows the alarm level set in the app, and its dial the logger's: they differ while a
    # change waits on the Dash server (python-dashio has no DialMode for it)
    for knob in cfg["KNOB"]:
        knob["dialMode"] = "SAF"
    Path("config_1.c64").write_text('"' + dashio.encode_cfg64(cfg) + '"\n', encoding="utf-8")
    print("Wrote config_1.c64, cfgRev", LAYOUT_REVISION)
