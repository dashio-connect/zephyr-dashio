# Copyright (c) 2026 DashIO Connect Ltd
#
# SPDX-License-Identifier: Apache-2.0

"""The Dash app's icons: their names, as a layout or a Button's message gives them, and their
SVG files in icons/. The app matches a name without spaces or case, or by its index here."""

from pathlib import Path

ICON_DIR = Path(__file__).parent / "icons"

# In the app's order: an index counts from the first
ICONS = [
    ('Dot', 'dot_44.svg'),
    ('Switch', None),  # Drawn as a switch, not an icon
    ('Up', 'up_44.svg'),
    ('Down', 'down_44.svg'),
    ('Left', 'left_44.svg'),
    ('Right', 'right_44.svg'),
    ('Up Left', 'up_left_44.svg'),
    ('Down Left', 'down_left_44.svg'),
    ('Down Right', 'down_right_44.svg'),
    ('Up Right', 'up_right_44.svg'),
    ('Left Double', 'left_dbl_44.svg'),
    ('Right Double', 'right_dbl_44.svg'),
    ('Beginning', 'beginning_44.svg'),
    ('End', 'end_44.svg'),
    ('Pause', 'pause_44.svg'),
    ('Stop', 'stop_44.svg'),
    ('Play', 'play_44.svg'),
    ('Tick', 'tick_circle_44.svg'),
    ('Cross', 'cross_circle_44.svg'),
    ('Cog', 'cog_44.svg'),
    ('Light Bulb', 'light_bulb_44.svg'),
    ('Spotlight', 'spotlight_44.svg'),
    ('On Off', 'on_off_44.svg'),
    ('Refresh', 'refresh_44.svg'),
    ('Trash', 'trash_44.svg'),
    ('Music', 'music_44.svg'),
    ('Sound', 'speaker_44.svg'),
    ('Sound Off', 'speaker_off_44.svg'),
    ('Bell', 'big_bell_44.svg'),
    ('Bell Off', 'bell_off_44.svg'),
    ('Attention 1', 'attention1_44.svg'),
    ('Attention 2', 'attention2_44.svg'),
    ('Circle', 'circle_44.svg'),
    ('Square', 'square_44.svg'),
    ('Triangle', 'triangle_44.svg'),
    ('Mail', 'mail_44.svg'),
    ('Boat', 'boat_44.svg'),
    ('Sailboat', 'sailboat_44.svg'),
    ('Car', 'car_44.svg'),
    ('Brightness', 'brightness_44.svg'),
    ('Temperature', 'temperature_44.svg'),
    ('Cloud', 'cloud_44.svg'),
    ('Weather', 'weather_44.svg'),
    ('Lightning', 'lightning_44.svg'),
    ('Door Open', 'door_open_44.svg'),
    ('Door Closed', 'door_closed_44.svg'),
    ('Bedroom', 'bedroom_44.svg'),
    ('Garage', 'garage_44.svg'),
    ('House', 'house_44.svg'),
    ('LED', 'led_44.svg'),
    ('Padlock', 'padlock_44.svg'),
    ('Propeller 1', 'propeller1_44.svg'),
    ('Propeller 2', 'propeller2_44.svg'),
    ('Fan', 'fan_44.svg'),
    ('Menu', 'menu_44.svg'),
    ('Group', 'group_44.svg'),
    ('Event Log', 'log_44.svg'),
    ('Zoom In', 'magnifying_glass_plus_44.svg'),
    ('Zoom Out', 'magnifying_glass_minus_44.svg'),
    ('Right Double 2', 'right_dbl2_44.svg'),
    ('Location', 'location_44.svg'),
    ('Direction', 'direction_44.svg'),
]

# Not one of the app's icons a control can name: drawn by a Direction (Port/Starboard), after them
APP_ICONS = len(ICONS)
ICONS.append(('Yacht bow', 'yacht_bow.svg'))

NONE = "None"


def _key(name):
    return name.replace(" ", "").upper()


def find(name):
    """The (name, svg path) of an icon name or index, None for none or an unknown name, and
    (name, None) for Switch"""
    if name is None or _key(name) in ("", _key(NONE)):
        return None
    for icon, svg in ICONS[:APP_ICONS]:
        if _key(icon) == _key(name):
            return icon, (ICON_DIR / svg if svg else None)
    if name.isdigit() and int(name) < APP_ICONS:
        icon, svg = ICONS[int(name)]
        return icon, (ICON_DIR / svg if svg else None)
    return None
