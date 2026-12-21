#!/usr/bin/env python3
"""Generate the protocol test app's layouts with python-dashio (pip install dashio).

One control of each common type, a Menu and a ButtonGroup, with the IDs src/main.c and
pytest/test_protocol.py use. config_1.c64 is the app's layout; config_3.c64, the same controls on a
view titled for tablets, is built in only by the layouts scenario (CONFIG_DASHIO_CFG_FILE_COLUMN_3),
for WHO's list of layout hashes. Raise LAYOUT_REVISION when they change.
"""
import dashio

LAYOUT_REVISION = 1
DEVICE_SETUP = "NAME"


def make_controls(title="Protocol test"):
    view = dashio.DeviceView("main", title)
    knob = dashio.Knob("KNB", "Knob", control_position=dashio.ControlPosition(0.0, 0.0, 0.5, 0.2))
    slider = dashio.Slider("SLDR", "Slider", bar_max=100.0, red_value=100,
                           control_position=dashio.ControlPosition(0.5, 0.0, 0.5, 0.2))
    dial = dashio.Dial("DIAL", "Dial", control_position=dashio.ControlPosition(0.0, 0.2, 0.5, 0.2))
    button = dashio.Button("BTN", "Button", text="Button",
                           control_position=dashio.ControlPosition(0.5, 0.2, 0.5, 0.2))
    text = dashio.TextBox("TXT", "Text", control_position=dashio.ControlPosition(0.0, 0.4, 1.0, 0.1))
    selector = dashio.Selector("SLCT", "Selector", selection=["Red", "Green", "Blue"],
                               control_position=dashio.ControlPosition(0.0, 0.5, 1.0, 0.1))

    # A Menu with a control that's only in it (menu-only: left out of STATUS)
    menu = dashio.Menu("MENU1", "Menu", text="Settings",
                       control_position=dashio.ControlPosition(0.0, 0.6, 1.0, 0.1))
    menu_slider = dashio.Slider("MSLDR", "Menu slider", bar_max=100.0, red_value=100)
    menu.add_control(menu_slider)

    group = dashio.ButtonGroup("BTGP", "Buttons", text="Group",
                               control_position=dashio.ControlPosition(0.0, 0.7, 1.0, 0.1))
    group_buttons = [dashio.Button(f"GB{i}", f"Group {i}", text=f"{i}") for i in (1, 2)]
    for group_button in group_buttons:
        group.add_button(group_button)

    for control in (knob, slider, dial, button, text, selector, menu, group):
        view.add_control(control)
    return [view, knob, slider, dial, button, text, selector, menu, menu_slider, group,
            *group_buttons]


if __name__ == "__main__":
    for columns, title in ((1, "Protocol test"), (3, "Protocol test (tablet)")):
        cfg = dashio.decode_cfg64(dashio.generate_cfg64(*make_controls(title), cfg_rev=LAYOUT_REVISION))
        cfg["CFG"]["deviceSetup"] = DEVICE_SETUP
        with open(f"config_{columns}.c64", "w", encoding="utf-8") as f:
            f.write('"' + dashio.encode_cfg64(cfg) + '"\n')
        print(f"Wrote config_{columns}.c64, cfgRev", LAYOUT_REVISION)
