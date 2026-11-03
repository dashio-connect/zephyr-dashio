#!/usr/bin/env python3
"""Generate this sample's layouts with python-dashio (pip install dashio).

The controls have the same types and IDs as src/main.c. Raise LAYOUT_REVISION when the layout
changes, so the Dash app fetches the new one. Each build offers the app different settings, so each
has its own config_1.c64 with the same controls: the WiFi build's here, the others in the directory
their conf file sets in CONFIG_DASHIO_LAYOUT_DIR.
"""
from pathlib import Path

import dashio

LAYOUT_REVISION = 1
# Each build's layout directory, and the connections and settings the Dash app may change: these
# match prj.conf, lte.conf, wifi_lte.conf and boards/teensy41.conf (docs/layouts.md)
DEVICE_SETUPS = {
    ".": "BLE,MQTT,NAME,WIFI,DASH",
    "layouts/lte": "BLE,MQTT,NAME,DASH,PLMN,APN",
    "layouts/wifi_lte": "BLE,MQTT,NAME,WIFI,DASH,PLMN,APN",
    "layouts/ethernet": "TCP,MQTT,NAME,DASH",
}


def make_controls():
    view = dashio.DeviceView("main", "Temperature")
    dial = dashio.Dial("TEMP", "Now", dial_min=0.0, dial_max=40.0, units="°C",
                       control_position=dashio.ControlPosition(0.15, 0.02, 0.7, 0.3))
    graph = dashio.TimeGraph("TG1", "History", control_position=dashio.ControlPosition(0.0, 0.35, 1.0, 0.6))
    for control in (dial, graph):
        view.add_control(control)
    return view, dial, graph


if __name__ == "__main__":
    for directory, device_setup in DEVICE_SETUPS.items():
        cfg = dashio.decode_cfg64(dashio.generate_cfg64(*make_controls(), cfg_rev=LAYOUT_REVISION))
        cfg["CFG"]["deviceSetup"] = device_setup
        path = Path(directory) / "config_1.c64"
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text('"' + dashio.encode_cfg64(cfg) + '"\n', encoding="utf-8")
        print(f"Wrote {path}, cfgRev", LAYOUT_REVISION, device_setup)
