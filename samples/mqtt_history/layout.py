#!/usr/bin/env python3
"""Generate config_1.c64, this sample's layout, with python-dashio (pip install dashio).

The controls have the same types and IDs as src/main.c. Raise LAYOUT_REVISION when the layout
changes, so the Dash app fetches the new one.
"""
import dashio

LAYOUT_REVISION = 1
# The connections, and the settings the Dash app may change: matches prj.conf (docs/layouts.md)
DEVICE_SETUP = "BLE,MQTT,NAME,WIFI,DASH"


def make_controls():
    view = dashio.DeviceView("main", "Temperature")
    dial = dashio.Dial("TEMP", "Now", dial_min=0.0, dial_max=40.0, units="°C",
                       control_position=dashio.ControlPosition(0.15, 0.02, 0.7, 0.3))
    graph = dashio.TimeGraph("TG1", "History", control_position=dashio.ControlPosition(0.0, 0.35, 1.0, 0.6))
    for control in (dial, graph):
        view.add_control(control)
    return view, dial, graph


if __name__ == "__main__":
    cfg = dashio.decode_cfg64(dashio.generate_cfg64(*make_controls(), cfg_rev=LAYOUT_REVISION))
    cfg["CFG"]["deviceSetup"] = DEVICE_SETUP
    with open("config_1.c64", "w", encoding="utf-8") as f:
        f.write('"' + dashio.encode_cfg64(cfg) + '"\n')
    print("Wrote config_1.c64, cfgRev", LAYOUT_REVISION)
