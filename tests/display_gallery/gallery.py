#!/usr/bin/env python3
"""The display gallery: every control the device's screen draws, in each of its styles, with fixed
values, to compare the screen (CONFIG_DASHIO_DISPLAY) with the Dash app.

  python3 gallery.py           writes config_1.c64, the layout, for a native_sim build of it
  python3 gallery.py --serve   runs the same controls on this computer over TCP, with the same
                               values, for the Dash app to show; screenshot each view
  python3 gallery.py --c       writes src/values.inc, the calls that show the same values on the
                               screen (the native_sim build of this directory)

Needs python-dashio (pip install dashio, or PYTHONPATH=<python-dashio>). Each view is about one
control type; the views differ in style (BORDERS or BASIC), colours and transparency too. VALUES
is every value the gallery shows, so the screen's build can show the same ones.
"""
import base64
import datetime
import json
import math
import sys
import time
import zlib

import dashio
from dashio import (ButtonState, ButtonStyle, Color, DialNumberPosition, DialStyle,
                    DirectionStyle, Icon, KnobStyle, LabelStyle, Precision, SliderBarStyle,
                    TextAlignment, TitlePosition)
from dashio.iotcontrol.enums import (BarMode, ButtonGroupStyle, ChartLineType,
                                     ChartXAxisLabelsStyle, DeviceViewStyle, DialMode, Keyboard,
                                     MenuStyle, TextFormat, TimeGraphLineType)
from dashio.iotcontrol import mini_device_view
from dashio.iotcontrol.control import PRECISION_SIGNIFICANT_DIGITS, format_value
from dashio.iotcontrol.time_graph import DataPoint

LAYOUT_REVISION = 2
DEVICE_SETUP = ""


def cell(col, row, cols, rows, width=1, height=1):
    """A control's place: col and row of a cols x rows grid on the view, width and height cells"""
    return dashio.ControlPosition(col / cols, row / rows, width / cols, height / rows)


def view(view_id, title, **kwargs):
    """A view, dark by default, with borders"""
    args = {"style": DeviceViewStyle.BORDERS, "color": Color.BLACK,
            "control_color": Color.WHITE_SMOKE, "control_border_color": Color.DIM_GRAY,
            "control_background_color": Color.BLACK, "control_title_box_color": Color.BLACK,
            "control_title_font_size": 16, "control_max_font_size": 32}
    args.update(kwargs)
    return dashio.DeviceView(view_id, title, **args)


def dial(control_id, title, style, number_position, show_min_max, at, **kwargs):
    return dashio.Dial(control_id, title, style=style, number_position=number_position,
                       show_min_max=show_min_max, dial_fill_color=Color.ORANGE,
                       pointer_color=Color.DODGER_BLUE, control_position=at, **kwargs)


def make_views():
    """The views and their controls: [(view, [control, ...]), ...], with the menus' contents"""
    views = []

    # Pie and Pie Inverted dials, each place for the number, with and without min and max
    v = view("dv_pie", "Pie dials")
    views.append((v, [
        dial("D_PIE_L", "Pie left", DialStyle.PIE, DialNumberPosition.LEFT, False, cell(0, 0, 2, 3)),
        dial("D_PIE_R", "Pie right", DialStyle.PIE, DialNumberPosition.RIGHT, True, cell(1, 0, 2, 3),
             units="°C", precision=Precision.ONE),
        dial("D_PIE_C", "Pie center", DialStyle.PIE, DialNumberPosition.CENTER, False, cell(0, 1, 2, 3),
             units="%"),
        dial("D_PIE_O", "Pie off", DialStyle.PIE, DialNumberPosition.OFF, True, cell(1, 1, 2, 3)),
        dial("D_INV_L", "Inverted left", DialStyle.PIEINV, DialNumberPosition.LEFT, False,
             cell(0, 2, 2, 3)),
        dial("D_INV_R", "Inverted right", DialStyle.PIEINV, DialNumberPosition.RIGHT, True,
             cell(1, 2, 2, 3), precision=Precision.TWO),
    ]))

    # More Pie Inverted, and the Bar dials
    v = view("dv_bar", "Bar dials")
    views.append((v, [
        dial("D_INV_C", "Inverted center", DialStyle.PIEINV, DialNumberPosition.CENTER, True,
             cell(0, 0, 2, 3)),
        dial("D_INV_O", "Inverted off", DialStyle.PIEINV, DialNumberPosition.OFF, False,
             cell(1, 0, 2, 3)),
        dial("D_BAR_L", "Bar left", DialStyle.BAR, DialNumberPosition.LEFT, True, cell(0, 1, 2, 3),
             units="%"),
        dial("D_BAR_R", "Bar right", DialStyle.BAR, DialNumberPosition.RIGHT, False, cell(1, 1, 2, 3)),
        dial("D_BAR_C", "Bar center", DialStyle.BAR, DialNumberPosition.CENTER, True, cell(0, 2, 2, 3),
             units="kW", precision=Precision.ONE),
        dial("D_BAR_O", "Bar off", DialStyle.BAR, DialNumberPosition.OFF, False, cell(1, 2, 2, 3)),
    ]))

    # Knobs: the dial following the knob or its own value, Normal and Pan; a background colour
    # with the controls' fill half transparent
    v = view("dv_knob", "Knobs", color=Color.NAVY_BLUE, control_background_color=Color.BLACK,
             control_background_transparency=50, control_border_color=Color.SILVER)
    views.append((v, [
        dashio.Knob("K_FOLLOW", "Follows", dial_mode=DialMode.FOLLOW, control_position=cell(0, 0, 2, 2)),
        dashio.Knob("K_MSG", "Dial its own", dial_mode=DialMode.MSG, dial_color=Color.LIME_GREEN,
                    knob_color=Color.GOLD, control_position=cell(1, 0, 2, 2)),
        dashio.Knob("K_PAN", "Pan", knob_style=KnobStyle.PAN, dial_min=-100, dial_max=100,
                    red_value=80, control_position=cell(0, 1, 2, 2)),
        dashio.Knob("K_MINMAX", "Min and max", show_min_max=True, control_position=cell(1, 1, 2, 2)),
    ]))

    # Sliders: segmented and solid, one bar and two, a bar alone (disabled, as on a mini view),
    # upright and across. No borders on this view
    v = view("dv_sldr", "Sliders", style=DeviceViewStyle.BASIC)
    views.append((v, [
        dashio.Slider("S_SEG", "Seg", bar_style=SliderBarStyle.SEG, bar_max=100, red_value=75,
                      control_position=cell(0, 0, 4, 5, 1, 3)),
        dashio.Slider("S_SOLID", "Solid", bar_style=SliderBarStyle.SOLID, bar_max=100, red_value=75,
                      bar_color=Color.LIME_GREEN, control_position=cell(1, 0, 4, 5, 1, 3)),
        dashio.Slider("S_TWO", "Two bars", bar_style=SliderBarStyle.SEG, bar_max=100, red_value=75,
                      bar_mode=BarMode.MSG, control_position=cell(2, 0, 4, 5, 1, 3)),
        dashio.Slider("S_BAR", "Bar only", bar_style=SliderBarStyle.SOLID, bar_max=100, red_value=75,
                      slider_enabled=False, show_min_max=True, bar_color=Color.ORANGE,
                      bar_mode=BarMode.MSG,
                      control_position=cell(3, 0, 4, 5, 1, 3)),
        dashio.Slider("S_H_SEG", "Across, seg", bar_style=SliderBarStyle.SEG, bar_max=100,
                      red_value=75, control_position=cell(0, 3, 1, 5)),
        dashio.Slider("S_HSOLID", "Across, solid, min and max", bar_style=SliderBarStyle.SOLID,
                      bar_max=100, red_value=75, show_min_max=True, bar_color=Color.LIME_GREEN,
                      control_position=cell(0, 4, 1, 5)),
    ]))

    # Buttons: basic and highlight, on and off, text, icon, both; narrow and wide. A Menu and a
    # ButtonGroup, as they show on the view
    v = view("dv_bttn", "Buttons")
    menu = dashio.Menu("M_BASIC", "Menu", text="Settings", style=MenuStyle.BASIC, icon_name=Icon.COG,
                       control_position=cell(0, 4, 2, 5))
    group = dashio.ButtonGroup("G_HIGH", "Group", text="", style=ButtonGroupStyle.HIGHLIGHT,
                               icon=Icon.MENU, control_position=cell(1, 4, 2, 5))
    in_menu = [dashio.Slider("M_LEVEL", "Level", bar_max=100)]
    in_group = [dashio.Button("G_ONE", "One", text="One"), dashio.Button("G_TWO", "Two", text="Two")]
    for control in in_menu:
        menu.add_control(control)
    for control in in_group:
        group.add_button(control)
    views.append((v, [
        dashio.Button("B_TXT_ON", "Basic on", text="Heat", on_color=Color.RED,
                      off_color=Color.DIM_GRAY, control_position=cell(0, 0, 3, 5)),
        dashio.Button("B_TXTOFF", "Basic off", text="Heat", on_color=Color.RED,
                      off_color=Color.DIM_GRAY, control_position=cell(1, 0, 3, 5)),
        dashio.Button("B_HI_ON", "Highlight on", text="Fan", style=ButtonStyle.HIGHLIGHT,
                      on_color=Color.DODGER_BLUE, off_color=Color.DIM_GRAY,
                      control_position=cell(2, 0, 3, 5)),
        dashio.Button("B_HI_OFF", "Highlight off", text="Fan", style=ButtonStyle.HIGHLIGHT,
                      on_color=Color.DODGER_BLUE, off_color=Color.DIM_GRAY,
                      control_position=cell(0, 1, 3, 5)),
        dashio.Button("B_ICONON", "Icon on", icon_name=Icon.LIGHT_BULB, on_color=Color.GOLD,
                      off_color=Color.DIM_GRAY, control_position=cell(1, 1, 3, 5)),
        dashio.Button("B_HIICON", "Highlight icon", icon_name=Icon.FAN, style=ButtonStyle.HIGHLIGHT,
                      on_color=Color.GOLD, off_color=Color.DIM_GRAY, control_position=cell(2, 1, 3, 5)),
        dashio.Button("B_WIDEON", "Wide, icon and text, on", icon_name=Icon.LIGHT_BULB,
                      text="Lights", on_color=Color.GOLD, off_color=Color.DIM_GRAY,
                      control_position=cell(0, 2, 1, 5)),
        dashio.Button("B_WIDEHI", "Wide, highlight, off", icon_name=Icon.PADLOCK, text="Locked",
                      style=ButtonStyle.HIGHLIGHT, on_color=Color.LIME_GREEN, off_color=Color.RED,
                      control_position=cell(0, 3, 1, 5)),
        menu,
        group,
    ], in_menu + in_group))

    # Text boxes, a selector and the label styles; the light theme's colours
    v = view("dv_text", "Text and labels", color=Color.GAINSBORO, control_color=Color.DARK_GRAY,
             control_border_color=Color.GRAY, control_background_color=Color.WHITE,
             control_title_box_color=Color.MAROON)
    views.append((v, [
        dashio.TextBox("T_LEFT", "Left", text_align=TextAlignment.LEFT, keyboard_type=Keyboard.NONE,
                       control_position=cell(0, 0, 2, 6, 2, 1)),
        dashio.TextBox("T_CAPT", "Centre, with a caption", text_align=TextAlignment.CENTER,
                       keyboard_type=Keyboard.NONE, control_position=cell(0, 1, 2, 6, 2, 1)),
        dashio.TextBox("T_NUM", "Right, a number with units", text_align=TextAlignment.RIGHT,
                       text_format=TextFormat.NUM, units="kW", precision=Precision.TWO,
                       keyboard_type=Keyboard.NUM, control_position=cell(0, 2, 2, 6, 2, 1)),
        dashio.Selector("SEL", "Selector", selection=["Auto", "Manual", "Off"],
                        control_position=cell(0, 3, 2, 6, 2, 1)),
        dashio.Label("L_BASIC", "Basic", style=LabelStyle.BASIC, color=Color.MAROON,
                     control_position=cell(0, 4, 2, 6)),
        dashio.Label("L_BORDER", "Border", style=LabelStyle.BORDER, color=Color.MAROON,
                     control_position=cell(1, 4, 2, 6)),
        dashio.Label("L_GROUP", "Group border", style=LabelStyle.GROUP, color=Color.TEAL,
                     control_position=cell(0, 5, 2, 6)),
        dashio.Label("L_FILL", "Group fill", style=LabelStyle.FILL, color=Color.TEAL,
                     control_position=cell(1, 5, 2, 6)),
    ]))

    # Directions, and each title position; title boxes half transparent, a larger title font
    v = view("dv_dirn", "Directions and titles", color=Color.DARK_SLATE_GRAY,
             control_title_box_color=Color.TEAL, control_title_box_transparency=50,
             control_border_color=Color.WHITE_SMOKE, control_title_font_size=20)
    views.append((v, [
        dashio.Direction("DIR_NSEW", "NSEW", style=DirectionStyle.NSEW,
                         control_position=cell(0, 0, 3, 4, 1, 2)),
        dashio.Direction("DIR_DEG", "Degrees", style=DirectionStyle.DEG, pointer_color=Color.ORANGE,
                         control_position=cell(1, 0, 3, 4, 1, 2)),
        dashio.Direction("DIR_DPS", "With text", style=DirectionStyle.DEGPS, units="kn",
                         control_position=cell(2, 0, 3, 4, 1, 2)),
        dashio.TextBox("T_NONE", "No title", title_position=TitlePosition.NONE,
                       keyboard_type=Keyboard.NONE, text_align=TextAlignment.CENTER,
                       control_position=cell(0, 2, 2, 4)),
        dashio.TextBox("T_TOP", "Top", title_position=TitlePosition.TOP,
                       keyboard_type=Keyboard.NONE, text_align=TextAlignment.CENTER,
                       control_position=cell(1, 2, 2, 4)),
        dashio.TextBox("T_TOPL", "Top left", title_position=TitlePosition.TOPLEFT,
                       keyboard_type=Keyboard.NONE, text_align=TextAlignment.CENTER,
                       control_position=cell(0, 3, 2, 4)),
        dashio.TextBox("T_BOTTOM", "Bottom", title_position=TitlePosition.BOTTOM,
                       keyboard_type=Keyboard.NONE, text_align=TextAlignment.CENTER,
                       control_position=cell(1, 3, 2, 4)),
    ]))

    # Charts: lines on both axes over bars, with every label; segmented and peak bars, the x labels
    # between the grid lines and no y labels
    v = view("dv_chrt", "Charts", color=Color.MIDNIGHT_BLUE)
    views.append((v, [
        dashio.Chart("C_LINES", "Lines", x_axis_label="Hour", x_axis_min=0, x_axis_max=22,
                     x_axis_num_bars=6, y_axis_label="Temperature", y_axis_min=0,
                     y_axis_max=40, y_axis_label_rt="Humidity", y_axis_min_rt=0,
                     y_axis_max_rt=100, control_position=cell(0, 0, 1, 2)),
        dashio.Chart("C_BARS", "Bars", x_axis_label="Zone", x_axis_min=1, x_axis_max=6,
                     x_axis_num_bars=7, x_axis_labels_style=ChartXAxisLabelsStyle.BETWEEN,
                     y_axis_min=0, y_axis_max=10, control_position=cell(0, 1, 1, 2)),
    ]))

    # Time graphs at the app's 30 minutes: lines on both axes over steps, a break; booleans and a
    # line with no numbers
    v = view("dv_tgrph", "Time graphs", color=Color.DARK_SLATE_GRAY)
    views.append((v, [
        dashio.TimeGraph("TG_LINES", "Weather", y_axis_label="Temperature", y_axis_min=0,
                         y_axis_max=40, y_axis_label_rt="Humidity", y_axis_min_rt=0,
                         y_axis_max_rt=100, control_position=cell(0, 0, 1, 2)),
        dashio.TimeGraph("TG_BOOL", "Pump", y_axis_label="", y_axis_min=0, y_axis_max=1,
                         y_axis_num_bars=3, control_position=cell(0, 1, 1, 2)),
    ]))

    # Event logs: the newest of three events, its title at the bottom; one with none, its title at
    # the top; a light view
    v = view("dv_log", "Event logs", color=Color.LIGHT_GRAY, control_color=Color.BLACK,
             control_background_color=Color.WHITE, control_title_box_color=Color.WHITE,
             control_border_color=Color.GRAY)
    views.append((v, [
        dashio.EventLog("L_ALARMS", "Alarms", control_position=cell(0, 0, 1, 3, 1, 2)),
        dashio.EventLog("L_NONE", "Nothing yet", title_position=TitlePosition.TOP,
                        control_position=cell(0, 2, 1, 3)),
    ]))

    # Colour pickers: a wheel wider than high (its slider at the side) and one higher than wide
    # (its slider under it); the spectrum, as the app's PickerStyle SPEC (python-dashio writes
    # SPECTRUM, which the app draws as a wheel)
    v = view("dv_clr", "Colour pickers", color=Color.DIM_GRAY, control_color=Color.WHITE,
             control_background_color=Color.BLACK)
    spectrum = dashio.ColorPicker("CP_SPEC", "Spectrum", control_position=cell(1, 1, 2, 3, 1, 2))
    spectrum._configs[0].cfg["pickerStyle"] = "SPEC"  # pylint: disable=protected-access
    views.append((v, [
        dashio.ColorPicker("CP_WIDE", "Wheel", control_position=cell(0, 0, 1, 3)),
        dashio.ColorPicker("CP_TALL", "Wheel, upright", title_position=TitlePosition.TOP,
                           control_position=cell(0, 1, 2, 3, 1, 2)),
        spectrum,
    ]))

    # Tables: two columns with headings, the units after the values, a missing row, text and
    # numbers with the precision off; four columns at three figures, the units by the labels,
    # more rows than fit
    v = view("dv_tbl", "Tables", color=Color.MIDNIGHT_BLUE, control_color=Color.WHITE,
             control_background_color=Color.NAVY_BLUE, control_title_box_color=Color.NAVY_BLUE)
    views.append((v, [
        dashio.Table("TB_SENS", "Sensors", columns=2, column_headings=["Sensor", "Reading"],
                     font_size=16, control_position=cell(0, 0, 1, 2)),
        dashio.Table("TB_ZONES", "Zones", columns=4, precision=Precision.THREE,
                     column_headings=["Zone", "Min", "Now", "Max"], font_size=14,
                     label_width_percent=40, title_position=TitlePosition.TOP,
                     control_position=cell(0, 1, 1, 2)),
    ]))
    return views


# What each control shows: {control ID: {attribute: value}}, set in this order. Some dials and
# bars are past their red value (75 unless given), so the red parts show. Text is white unless
# given a colour, so the light view's is black
VALUES = {
    "D_PIE_L": {"dial_value": 42},
    "D_PIE_R": {"dial_value": 21.5},
    "D_PIE_C": {"dial_value": 88},
    "D_PIE_O": {"dial_value": 60},
    "D_INV_L": {"dial_value": 30},
    "D_INV_R": {"dial_value": 81.25},
    "D_INV_C": {"dial_value": 55},
    "D_INV_O": {"dial_value": 90},
    "D_BAR_L": {"dial_value": 64},
    "D_BAR_R": {"dial_value": 85},
    "D_BAR_C": {"dial_value": 12.5},
    "D_BAR_O": {"dial_value": 100},
    "K_FOLLOW": {"knob_value": 40},
    "K_MSG": {"knob_value": 30, "knob_dial_value": 80},
    "K_PAN": {"knob_value": -25},
    "K_MINMAX": {"knob_value": 90},
    "S_SEG": {"slider_value": 60},
    "S_SOLID": {"slider_value": 85},
    "S_TWO": {"slider_value": 50, "bar1_value": 40, "bar2_value": 80},
    "S_BAR": {"bar1_value": 65},
    "S_H_SEG": {"slider_value": 30},
    "S_HSOLID": {"slider_value": 80},
    "M_LEVEL": {"slider_value": 50},
    "B_TXT_ON": {"btn_state": ButtonState.ON},
    "B_TXTOFF": {"btn_state": ButtonState.OFF},
    "B_HI_ON": {"btn_state": ButtonState.ON},
    "B_HI_OFF": {"btn_state": ButtonState.OFF},
    "B_ICONON": {"btn_state": ButtonState.ON},
    "B_HIICON": {"btn_state": ButtonState.OFF},
    "B_WIDEON": {"btn_state": ButtonState.ON},
    "B_WIDEHI": {"btn_state": ButtonState.OFF},
    "G_ONE": {"btn_state": ButtonState.ON},
    "G_TWO": {"btn_state": ButtonState.OFF},
    "T_LEFT": {"color": Color.BLACK, "text": "Left aligned"},
    "T_CAPT": {"color": Color.BLACK, "caption_color": Color.MAROON, "text": "Running",
               "caption": "for 3 hours"},
    "T_NUM": {"color": Color.BLACK, "text": "42.5"},
    "SEL": {"position": 1},
    "DIR_NSEW": {"direction_value": 45},
    "DIR_DEG": {"direction_value": 200},
    "DIR_DPS": {"direction_value": 300, "direction_text": "12"},
    "T_NONE": {"text": "None"},
    "T_TOP": {"text": "Top"},
    "T_TOPL": {"text": "Top left"},
    "T_BOTTOM": {"text": "Bottom"},
    "CP_WIDE": {"color_value": "#3a7bd5"},
    "CP_TALL": {"color_value": "#e0702a"},
    "CP_SPEC": {"color_value": "#2ab07f"},
}


# Each Chart's lines: {control ID: [(line ID, name, type, colour, right axis, values), ...]}
CHARTS = {
    "C_LINES": [
        ("RAIN", "Rain", ChartLineType.BAR, Color.TEAL, False,
         [2, 5, 0, 0, 8, 12, 6, 3, 0, 1, 4, 2]),
        ("TEMP", "Temp", ChartLineType.LINE, Color.ORANGE_RED, False,
         [12, 11.5, 13, 16, 21, 26, 30, 32, 29, 24, 18, 14]),
        ("HUM", "Humidity", ChartLineType.LINE, Color.DODGER_BLUE, True,
         [90, 92, 88, 75, 60, 48, 40, 38, 45, 60, 75, 85]),
    ],
    "C_BARS": [
        ("LEVEL", "Level", ChartLineType.SEGBAR, Color.LIME, False, [3, 7.5, 9, 5, 1.5, 6]),
        ("PEAK", "Peak", ChartLineType.PEAKBAR, Color.ORANGE, False, [4, 8.5, 10, 6.5, 2, 9]),
    ],
}


def _temperature(i):
    return "B" if i == 12 else round(20 + 8 * math.sin(i / 5), 1)


# Each Time Graph's lines: {control ID: [(line ID, name, type, colour, right axis, seconds apart,
# values, the last now), ...]}; "B" is a break
TIME_GRAPHS = {
    "TG_LINES": [
        ("RAIN", "Rain", TimeGraphLineType.BAR, Color.TEAL, False, 300, [0, 2, 5, 3, 0, 8, 4]),
        ("TEMP", "Temp", TimeGraphLineType.LINE, Color.ORANGE_RED, False, 60,
         [_temperature(i) for i in range(31)]),
        ("HUM", "Humidity", TimeGraphLineType.LINE, Color.DODGER_BLUE, True, 60,
         [round(60 - 25 * math.sin(i / 6), 1) for i in range(31)]),
    ],
    "TG_BOOL": [
        ("PUMP", "Pump on", TimeGraphLineType.BOOL, Color.LIME, False, 150,
         [True, True, False, False, False, True, False, True, True, True, False, False, True]),
        ("LEVEL", "Level", TimeGraphLineType.LINE, Color.WHITE, False, 120,
         [round(0.2 + 0.6 * (i % 6) / 5, 2) for i in range(16)]),
    ],
}


# Each Event Log's events: {control ID: [(minutes ago, colour, lines), ...]}, oldest first
EVENT_LOGS = {
    "L_ALARMS": [
        (95, Color.YELLOW, ["Door open", "Back door", "Open for 5 minutes"]),
        (40, Color.LIME, ["Door closed", "Back door"]),
        (3, Color.RED, ["High temperature", "Greenhouse: 41.5 °C",
                        "Above the 35 °C limit for 10 minutes; the vents are open and the "
                        "fans are on"]),
    ],
}


# Each Table's rows: {control ID: [(label, [values], units) or None for none, ...]}, from row 0
TABLES = {
    "TB_SENS": [
        ("Temperature", [21.5], "°C"),
        ("Humidity", [64], "%"),
        None,
        ("Pressure", [1013.25], "hPa"),
        ("Pump", ["Running"], None),
        ("Battery", [12], "V"),
    ],
    "TB_ZONES": [(f"Zone {z}", [16 + z / 4, 19.125 + z / 3, 23.5 + z / 7], "°C")
                 for z in range(1, 21)],
}


# The mini device view: controls from the device views, sharing their IDs, so their values show
# in both places. {control ID: its place, in ratios of the square under the title}
MINI = {
    "D_PIE_L": (0.0, 0.0, 0.5, 0.4),
    "B_TXT_ON": (0.5, 0.0, 0.5, 0.2),
    "T_TOPL": (0.5, 0.2, 0.5, 0.2),
    "S_SOLID": (0.0, 0.4, 1.0, 0.15),
    "DIR_DEG": (0.0, 0.55, 0.3, 0.45),
    "L_FILL": (0.3, 0.55, 0.2, 0.45),
    "TB_SENS": (0.5, 0.55, 0.5, 0.45),
}


def make_controls():
    """Every control: views, then each view's controls, then what's in its menus; then the mini
    device view, which the screen shows with CONFIG_DASHIO_DISPLAY_MINI (mini.conf)"""
    controls = []
    for v, on_view, *inside in make_views():
        for control in on_view:
            v.add_control(control)
        controls += [v, *on_view, *(inside[0] if inside else [])]
    by_id = {c.control_id: c for c in controls}
    mini = dashio.MiniDeviceView("MDV1", style=DeviceViewStyle.BORDERS, icon=Icon.SQUARE,
                                 color=Color.MIDNIGHT_BLUE, control_color=Color.WHITE,
                                 control_border_color=Color.LIGHT_SKY_BLUE,
                                 control_background_color=Color.BLACK,
                                 control_title_box_color=Color.BLACK, control_title_font_size=14)
    # The app shows a Table on a mini device view (dash#207); python-dashio doesn't take one yet
    if "TBL" not in mini_device_view.MINI_DEVICE_VIEW_CONTROL_TYPES:
        mini_device_view.MINI_DEVICE_VIEW_CONTROL_TYPES += ("TBL",)
    for control_id, place in MINI.items():
        mini.add_control(by_id[control_id], dashio.ControlPosition(*place))
    return controls + [mini]


def set_values(controls):
    by_id = {c.control_id: c for c in controls}
    for control_id, values in VALUES.items():
        for name, value in values.items():
            setattr(by_id[control_id], name, value)
    for control_id, lines in CHARTS.items():
        for line_id, name, line_type, color, right, values in lines:
            line = dashio.ChartLine(name, line_type, color, right)
            line.data = values
            by_id[control_id].add_line(line_id, line)
        by_id[control_id].send_chart()
    now = datetime.datetime.now(datetime.timezone.utc).replace(microsecond=0)
    for control_id, events in EVENT_LOGS.items():
        for minutes, color, lines in events:
            event = dashio.EventData("\n".join(lines), color)
            event.timestamp = now - datetime.timedelta(minutes=minutes)
            by_id[control_id].add_event_data(event)
    for control_id, rows in TABLES.items():
        for row in rows:
            by_id[control_id].add_table_row(dashio.TableRow(*row) if row else None)
    for control_id, lines in TIME_GRAPHS.items():
        for line_id, name, line_type, color, right, step, values in lines:
            line = dashio.TimeGraphLine(name, line_type, color, max_data_points=len(values),
                                        right_axis=right)
            for i, value in enumerate(values):
                point = DataPoint(value)
                point.timestamp = now - datetime.timedelta(seconds=(len(values) - 1 - i) * step)
                line.data.append(point)
            by_id[control_id].add_line(line_id, line)


def write_layout():
    # Not dashio.decode_cfg64(): it inflates with a 512-byte window, too small for this layout
    cfg64 = dashio.generate_cfg64(*make_controls(), cfg_rev=LAYOUT_REVISION)
    cfg = json.loads(zlib.decompress(base64.b64decode(cfg64), wbits=-15))
    cfg["CFG"]["deviceSetup"] = DEVICE_SETUP
    with open("config_1.c64", "w", encoding="utf-8") as f:
        f.write('"' + dashio.encode_cfg64(cfg) + '"\n')
    print("Wrote config_1.c64, cfgRev", LAYOUT_REVISION)


def c_calls(control_id, values):
    """The library's calls that show values, for the screen's build"""
    def num(v):
        return f"{float(v)}f"

    def text(v):
        return '"' + v.replace('"', '\\"') + '"'

    calls = []
    v = dict(values)
    if "dial_value" in v:
        calls.append(f'dashio_init_dial("{control_id}", {num(v["dial_value"])});')
    if "knob_value" in v:
        calls.append(f'dashio_init_knob("{control_id}", {num(v["knob_value"])});')
    if "knob_dial_value" in v:
        calls.append(f'dashio_init_knob_dial("{control_id}", {num(v["knob_dial_value"])});')
    if "slider_value" in v:
        calls.append(f'dashio_init_slider("{control_id}", {num(v["slider_value"])});')
    if "bar2_value" in v:
        calls.append(f'dashio_init_double_bar("{control_id}", {num(v["bar1_value"])}, '
                     f'{num(v["bar2_value"])});')
    elif "bar1_value" in v:
        calls.append(f'dashio_init_single_bar("{control_id}", {num(v["bar1_value"])});')
    if "btn_state" in v:
        calls.append(f'dashio_init_button("{control_id}", DASHIO_BUTTON_{v["btn_state"].name});')
    if "text" in v:
        color = v.get("color", Color.WHITE).value
        calls.append(f'dashio_init_text_box("{control_id}", {text(v["text"])}, '
                     f'(dashio_color_t){color});')
    if "caption" in v:
        color = v.get("caption_color", Color.WHITE).value
        calls.append(f'dashio_init_text_box_caption("{control_id}", {text(v["caption"])}, '
                     f'(dashio_color_t){color});')
    if "color_value" in v:
        rgb = [int(v["color_value"][i:i + 2], 16) for i in (1, 3, 5)]
        calls.append(f'dashio_init_color_picker("{control_id}", {rgb[0]}, {rgb[1]}, {rgb[2]});')
    if "position" in v:
        calls.append(f'dashio_init_selector_position("{control_id}", {v["position"]});')
    if "direction_text" in v:
        calls.append(f'dashio_init_direction_text("{control_id}", {num(v["direction_value"])}, '
                     f'{text(v["direction_text"])});')
    elif "direction_value" in v:
        calls.append(f'dashio_init_direction("{control_id}", {num(v["direction_value"])});')
    return calls


def write_c():
    lines = ["/* Written by gallery.py --c from its VALUES: the values each control shows */", ""]
    for control_id, values in VALUES.items():
        lines += c_calls(control_id, values)
    for n, (control_id, chart_lines) in enumerate(CHARTS.items()):
        chart = f"chart_{n}"
        lines += [f"static dashio_chart_control_t {chart};",
                  f'dashio_chart_init(&{chart}, "{control_id}");']
        for line_id, name, line_type, color, right, values in chart_lines:
            side = "R" if right else "L"
            data = ", ".join(f"{float(v)}f" for v in values)
            lines += [f'dashio_chart_add_line(&{chart}, "{line_id}", "{name}", '
                      f"DASHIO_CHART_LINE_TYPE_{line_type.name}, "
                      f"(dashio_color_t){color.value}, '{side}');",
                      f'dashio_chart_add_data(&{chart}, "{line_id}", '
                      f"(const float[]){{{data}}}, {len(values)});"]
        lines.append(f"dashio_send_chart(&{chart});")
    for control_id, tg_lines in TIME_GRAPHS.items():
        for line_id, name, line_type, color, right, step, values in tg_lines:
            texts = ", ".join('"' + ("T" if v is True else "F" if v is False else str(v)) + '"'
                              for v in values)
            lines += [f'time_graph("{control_id}", "{line_id}", "{name}", "{line_type.value}", '
                      f"(dashio_color_t){color.value}, '{'R' if right else 'L'}', {step}, "
                      f"(const char *const[]){{{texts}}}, {len(values)});"]
    for control_id, events in EVENT_LOGS.items():
        for minutes, color, event_lines in events:
            texts = ", ".join('"' + line.replace('"', '\\"') + '"' for line in event_lines)
            lines += [f'event_log("{control_id}", {minutes}, (dashio_color_t){color.value}, '
                      f"(const char *const[]){{{texts}}}, {len(event_lines)});"]
    for control_id, rows in TABLES.items():
        for n, row in enumerate(rows):
            # The fields as python-dashio's Table sends them
            fields = []
            if row:
                label, values, units = row
                fields = [format_value(v, PRECISION_SIGNIFICANT_DIGITS) for v in values] + [label]
                fields += [units] if units is not None else []
            texts = ", ".join('"' + f.replace('"', '\\"') + '"' for f in fields) or "NULL"
            lines += [f'table_row("{control_id}", {n}, (const char *const[]){{{texts}}}, '
                      f"{len(fields)});"]
    with open("src/values.inc", "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    print("Wrote src/values.inc")


def serve():
    controls = make_controls()
    device = dashio.Device("DisplayGallery", "gallery1", "Display gallery")
    dashio.TCPConnection().add_device(device)
    for control in controls:
        device.add_control(control)
    set_values(controls)
    print("Serving the gallery over TCP: add it in the Dash app, Ctrl-C to stop")
    while True:
        time.sleep(1)


if __name__ == "__main__":
    if "--serve" in sys.argv:
        serve()
    elif "--c" in sys.argv:
        write_c()
    else:
        write_layout()
