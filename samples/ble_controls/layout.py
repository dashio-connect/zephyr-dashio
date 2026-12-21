#!/usr/bin/env python3
"""Generate config_1.c64, this sample's layout, with python-dashio (pip install dashio).

The controls have the same types and IDs as src/main.c. Run it again after changing the layout,
with LAYOUT_REVISION raised, so the Dash app fetches the new one. Run with --serve to run the same
controls on this computer over TCP, to try the layout in the Dash app before flashing anything.
"""
import sys
import time

import dashio

LAYOUT_REVISION = 4
DEVICE_SETUP = "BLE,NAME"  # What the firmware offers the Dash app: see docs/layouts.md


def make_controls():
    view = dashio.DeviceView("main", "Controls")
    knob = dashio.Knob("KNB", "Knob", control_position=dashio.ControlPosition(0.1, 0.05, 0.8, 0.35))
    dial = dashio.Dial("DIAL", "Dial", control_position=dashio.ControlPosition(0.1, 0.42, 0.8, 0.3))
    button = dashio.Button(
        "RESET", "Zero", icon_name=dashio.Icon.ATTENTION_1,
        control_position=dashio.ControlPosition(0.3, 0.78, 0.4, 0.15),
    )
    for control in (knob, dial, button):
        view.add_control(control)
    # The mini device view: the card the Dash apps show on their Cards screen, with the device's name
    # as its title. Its controls are also on a DeviceView, so the device sends each value once and the
    # app shows it in both places. Positions are ratios of the square under the title, 0 to 1.
    mini = dashio.MiniDeviceView("MDV1", icon=dashio.Icon.DIRECTION)
    mini.add_control(dial, dashio.ControlPosition(0.1, 0.05, 0.8, 0.9))
    return view, knob, dial, button, mini


def write_layout():
    cfg = dashio.decode_cfg64(dashio.generate_cfg64(*make_controls(), cfg_rev=LAYOUT_REVISION))
    cfg["CFG"]["deviceSetup"] = DEVICE_SETUP
    with open("config_1.c64", "w", encoding="utf-8") as f:
        f.write('"' + dashio.encode_cfg64(cfg) + '"\n')
    print("Wrote config_1.c64, cfgRev", LAYOUT_REVISION)


def serve():
    view, knob, dial, button, mini = make_controls()
    device = dashio.Device("BLECtrl", "proto1", "Prototype")
    dashio.TCPConnection().add_device(device)
    for control in (view, knob, dial, button, mini):
        device.add_control(control)

    def knob_moved(msg):
        knob.knob_dial_value = dial.dial_value = float(msg[3])

    def zero(msg):
        knob.knob_dial_value = dial.dial_value = 0.0

    knob.add_receive_message_callback(knob_moved)
    button.add_receive_message_callback(zero)
    print("Serving over TCP: add it in the Dash app, Ctrl-C to stop")
    while True:
        time.sleep(1)


if __name__ == "__main__":
    serve() if "--serve" in sys.argv else write_layout()
