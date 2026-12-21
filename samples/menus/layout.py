#!/usr/bin/env python3
"""Generate config_1.c64, this sample's layout, with python-dashio (pip install dashio).

The controls have the same types and IDs as src/main.c. Run it again after changing the layout,
with LAYOUT_REVISION raised, so the Dash app fetches the new one. Run with --serve to run the same
controls on this computer over TCP, to try the layout in the Dash app before flashing anything.
"""
import sys
import time

import dashio

LAYOUT_REVISION = 5
DEVICE_SETUP = "BLE,NAME"  # What the firmware offers the Dash app: see docs/layouts.md
MODES = ("ON", "OFF", "AUTO")
COLOURS = ["Warm", "Neutral", "Cool"]


def make_controls():
    view = dashio.DeviceView("main", "Lamp")
    state = dashio.TextBox("STATE", "Lamp", keyboard_type=dashio.Keyboard.NONE,
                           text_align=dashio.TextAlignment.CENTER,
                           control_position=dashio.ControlPosition(0.05, 0.05, 0.9, 0.2))

    # A Menu: a button on the view that opens a list of controls
    light = dashio.Menu("LIGHT", "Light", text="Level and colour",
                        control_position=dashio.ControlPosition(0.05, 0.3, 0.9, 0.2))
    level = dashio.Slider("LEVEL", "Level", bar_max=100.0, red_value=100)
    colour = dashio.Selector("COLOUR", "Colour", selection=COLOURS)
    light.add_control(level)
    light.add_control(colour)

    # A ButtonGroup: a button on the view that opens a set of buttons
    modes = dashio.ButtonGroup("MODES", "Mode", text="On, off or auto",
                               control_position=dashio.ControlPosition(0.05, 0.55, 0.9, 0.2))
    buttons = [dashio.Button(mode, mode.title(), text=mode.title()) for mode in MODES]
    for button in buttons:
        modes.add_button(button)

    # A Menu in the Dash app's provisioning menu (the device's settings), not on a view. It still
    # needs a position, or the app doesn't show it
    setup = dashio.Menu("PSETUP", "Lamp setup", text="Room and maximum level",
                        control_position=dashio.ControlPosition(0.0, 0.0, 1.0, 0.2))
    setup.parent_id = "PROV"
    room = dashio.TextBox("ROOM", "Room")
    max_level = dashio.Slider("MAXLVL", "Maximum level", bar_max=100.0, red_value=100)
    setup.add_control(room)
    setup.add_control(max_level)

    for control in (state, light, modes):
        view.add_control(control)

    # The mini device view: the card the Dash apps show on their Cards screen, with the device's name
    # as its title. Its controls are also on a DeviceView, so the device sends each value once and the
    # app shows it in both places. Positions are ratios of the square under the title, 0 to 1.
    # The Level and the mode buttons are otherwise only in a Menu and a ButtonGroup: on the card the
    # Level is a bar and the buttons are indicators, and the device sends their states with STATUS
    mini = dashio.MiniDeviceView("MDV1", icon=dashio.Icon.LIGHT_BULB)
    mini.add_control(state, dashio.ControlPosition(0.0, 0.0, 1.0, 0.3))
    mini.add_control(level, dashio.ControlPosition(0.0, 0.33, 1.0, 0.27))
    for i, button in enumerate(buttons):
        mini.add_control(button, dashio.ControlPosition(i * 0.34, 0.65, 0.32, 0.35))
    return [view, state, light, level, colour, modes, *buttons, setup, room, max_level, mini]


def write_layout():
    cfg = dashio.decode_cfg64(dashio.generate_cfg64(*make_controls(), cfg_rev=LAYOUT_REVISION))
    cfg["CFG"]["deviceSetup"] = DEVICE_SETUP
    with open("config_1.c64", "w", encoding="utf-8") as f:
        f.write('"' + dashio.encode_cfg64(cfg) + '"\n')
    print("Wrote config_1.c64, cfgRev", LAYOUT_REVISION)


def serve():
    controls = make_controls()
    device = dashio.Device("Lamp", "proto1", "Prototype")
    dashio.TCPConnection().add_device(device)
    for control in controls:
        device.add_control(control)
    print("Serving over TCP: add it in the Dash app, Ctrl-C to stop")
    while True:
        time.sleep(1)


if __name__ == "__main__":
    serve() if "--serve" in sys.argv else write_layout()
