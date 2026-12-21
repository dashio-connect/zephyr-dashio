#!/usr/bin/env python3
"""Generate this sample's layout, config_1.c64, with python-dashio (pip install dashio).

The controls have the same types and IDs as src/main.c. The time graph's lines come from the
device, one for each sensor. Raise LAYOUT_REVISION when the layout changes, so the Dash app fetches
the new one.
"""
import dashio

LAYOUT_REVISION = 3
# The connections, and the settings the Dash app may change: matches prj.conf (docs/layouts.md)
DEVICE_SETUP = "BLE,MQTT,NAME,WIFI,DASH"
# "Store every": the same items as store_rates in src/main.c
STORE_RATES = ["1 min", "5 min", "10 min", "15 min", "30 min", "60 min"]


def make_controls():
    temps = dashio.DeviceView("dv_temps", "Temperatures")
    health = dashio.DeviceView("dv_reads", "Reads")
    graph = dashio.TimeGraph("TG1", "Temperatures", y_axis_label="°C", y_axis_min=0.0, y_axis_max=40.0,
                             control_position=dashio.ControlPosition(0.0, 0.0, 1.0, 0.86))
    store_rate = dashio.Selector("STORE", "Store every", selection=STORE_RATES,
                                 control_position=dashio.ControlPosition(0.0, 0.88, 1.0, 0.1))
    # Uptime, a row for each bus (devices found, good and failed searches) and one for each sensor
    # (the latest reading, good and bad reads, its power or last error)
    table = dashio.Table("SENSORS", "Reads", columns=5, label_width_percent=24,
                         column_headings=["", "Now", "Good", "Bad", "State"],
                         control_position=dashio.ControlPosition(0.0, 0.0, 1.0, 0.6))
    events = dashio.EventLog("EVENTS", "Events", control_position=dashio.ControlPosition(0.0, 0.62, 1.0, 0.38))
    temps.add_control(graph)
    temps.add_control(store_rate)
    health.add_control(table)
    health.add_control(events)
    # The mini device view: the card the Dash apps show on their Cards screen, with the device's name
    # as its title. Its table is also on the Reads view, so the device sends each value once and the
    # app shows it in both places. Positions are ratios of the square under the title, 0 to 1.
    mini = dashio.MiniDeviceView("MDV1", icon=dashio.Icon.TEMPERATURE)
    mini.add_control(table, dashio.ControlPosition(0.0, 0.0, 1.0, 1.0))
    return temps, health, graph, store_rate, table, events, mini


if __name__ == "__main__":
    cfg = dashio.decode_cfg64(dashio.generate_cfg64(*make_controls(), cfg_rev=LAYOUT_REVISION))
    cfg["CFG"]["deviceSetup"] = DEVICE_SETUP
    with open("config_1.c64", "w", encoding="utf-8") as f:
        f.write('"' + dashio.encode_cfg64(cfg) + '"\n')
    print("Wrote config_1.c64, cfgRev", LAYOUT_REVISION)
