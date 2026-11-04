#!/usr/bin/env python3
"""Generate config_1.c64, the protocol test app's layout, with python-dashio (pip install dashio).

One control of each common type, a Menu and a ButtonGroup, with the IDs src/main.c and
pytest/test_protocol.py use. Raise LAYOUT_REVISION when it changes.
"""
import dashio

LAYOUT_REVISION = 1
DEVICE_SETUP = "NAME"


def make_controls():
    view = dashio.DeviceView("main", "Protocol test")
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
    cfg = dashio.decode_cfg64(dashio.generate_cfg64(*make_controls(), cfg_rev=LAYOUT_REVISION))
    cfg["CFG"]["deviceSetup"] = DEVICE_SETUP
    with open("config_1.c64", "w", encoding="utf-8") as f:
        f.write('"' + dashio.encode_cfg64(cfg) + '"\n')
    print("Wrote config_1.c64, cfgRev", LAYOUT_REVISION)
