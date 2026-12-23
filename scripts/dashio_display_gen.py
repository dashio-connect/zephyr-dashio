#!/usr/bin/env python3
"""Generate the screen's layout tables (CONFIG_DASHIO_DISPLAY) from a DashIO layout.

Run at build time by zephyr/CMakeLists.txt. Writes a C file defining dashio_display_layout, of the
structures in src/dash_display/dashio_display_layout.h, so the device draws its layout without
decoding JSON.

- Which layout: config_display.c64, if the application has one (a layout for the screen alone,
  which the Dash app never sees); otherwise the config_N.c64 the Dash app would get with the
  screen's number of columns (CONFIG_DASHIO_DISPLAY_COLUMNS): the largest N not above it, else the
  smallest, as python-dashio chooses (Device._select_layout_column()).
- The views are the layout's DeviceViews, in its order. A control placed in a view is in it; one in
  a Menu or ButtonGroup is in its container's view, with the container noted. Controls in the
  provisioning menu (PROV) are left out: the Dash app shows them in a menu of its own.
- A control's x and width are in the view's columns (0 to its numColumns), as the Dash app measures
  them; y and height are fractions of its height. The tables hold all four as parts of the view.
- In a view, the controls are sorted top to bottom, then left to right, so moving the focus from
  control to control follows reading order; a container's controls come after the view's.
- Each control type the screen draws is built only when its option is on (--controls,
  CONFIG_DASHIO_DISPLAY_<type>): a layout with a control of a type left out fails the build,
  naming the controls and the options they need.
- Colours are resolved from the Dash app's palette (dashio_colors.py) to 0xRRGGBB. A layout gives
  one by its index or, in older layouts, by its name.
- Icons: each one the layout's Buttons, Menus and ButtonGroups use is drawn from the app's SVG
  (dashio_svg.py) at each size the screen draws it, which dashio_display_geom.py works out from
  the screen's size (--screen); with --all-icons, every icon at those sizes, for icons a device
  names in its messages. A Menu's or ButtonGroup's own controls are drawn in its pop-up, a row
  each or a ButtonGroup's grid cells, whose sizes follow from the screen's too. Without
  --screen, icons are made at PANEL_ICON_SIZE and scaled.
"""

import argparse
import re
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import dashio_display_geom  # noqa: E402
import dashio_icons  # noqa: E402
import dashio_svg  # noqa: E402
from dashio_colors import COLORS  # noqa: E402
from dashio_config_parser import decode_dashio_config  # noqa: E402

PROVISIONING = "PROV"
CONTAINERS = ("MENU", "BTGP")
COLOR_NONE = "DASHIO_DISPLAY_COLOR_NONE"
NO_CONTAINER = "DASHIO_DISPLAY_NO_CONTAINER"
RATIO_ONE = 10000
TAPPABLE = ("BTTN",) + CONTAINERS
# The control types the Dash apps show on a mini device view (MDVW); they leave out the others
MINI_TYPES = ("TEXT", "LBL", "DIAL", "SLDR", "BTTN", "DIR", "TBL")
MINI_GRID = 20  # A mini device view's grid, as the apps make it
# The app's time scales, in enum dashio_display_time_scale's order
TIME_SCALES = ["5 minutes", "15 minutes", "30 minutes", "1 hour", "3 hours", "6 hours", "12 hours",
               "1 day", "2 days", "3 days", "1 week", "2 weeks", "1 month", "3 months", "6 months",
               "1 year"]
PANEL_ICON_SIZE = 48  # Pixels: icons when the screen's size isn't known, scaled to fit
TITLE_POS = {"none": "NONE", "top": "TOP", "topleft": "TOP_LEFT", "bottom": "BOTTOM"}
ALIGN = {"left": "LEFT", "center": "CENTER", "right": "RIGHT"}
DIAL_STYLE = {"pie": "PIE", "pieinv": "PIE_INVERTED", "bar": "BAR"}
NUMBER_POS = {"off": "OFF", "left": "LEFT", "right": "RIGHT", "center": "CENTER"}
TEXT_FORMAT = {k: k.upper() for k in ("none", "num", "datetime", "dtlong", "intvl", "log", "subs")}
KEYBOARD = {"none": "NONE", "all": "ALL", "num": "NUM", "int": "INT", "hex": "HEX", "date": "DATE",
            "time": "TIME", "datetime": "DATETIME", "intvl": "INTVL"}
LABEL_STYLE = {"basic": "BASIC", "border": "BORDER", "group": "GROUP", "fill": "FILL"}
DIRECTION_STYLE = {"nsew": "NSEW", "deg": "DEG", "degps": "DEGPS"}
COLOR_NAMES = {name.replace(" ", "").lower(): i for i, (name, _, _, _) in enumerate(COLORS)}


# The control types the screen draws, each built when its option is on (--controls), the
# Kconfig option's name after CONFIG_DASHIO_DISPLAY_
DRAWN = {"DIAL": "DIAL", "KNOB": "KNOB", "SLDR": "SLIDER", "BTTN": "BUTTON", "MENU": "MENU",
         "BTGP": "BUTTON_GROUP", "TEXT": "TEXT_BOX", "SLCTR": "SELECTOR", "LBL": "LABEL",
         "DIR": "DIRECTION", "CHRT": "CHART",
         "TGRPH": "TIME_GRAPH", "LOG": "EVENT_LOG", "TBL": "TABLE",
         "CLR": "COLOR_PICKER"}


class LayoutError(Exception):
    """The layout has controls the build leaves out"""


class Gen:
    """Collects warnings while writing C values"""

    def __init__(self, source):
        self.source = source
        self.warnings = []

    def warn(self, text):
        if f"{self.source}: {text}" not in self.warnings:
            self.warnings.append(f"{self.source}: {text}")

    def color(self, value, where):
        """A palette index ("44"), a colour's name ("Blue", as the app keys them) or "#rrggbb", as
        0xRRGGBB; none for "" or nothing"""
        if value is None or value == "":
            return COLOR_NONE
        text = str(value).strip()
        if re.fullmatch(r"#[0-9a-fA-F]{6}", text):
            return f"0x{text[1:].upper()}"
        index = int(text) if text.isdigit() else COLOR_NAMES.get(text.replace(" ", "").lower())
        if index is not None and index < len(COLORS):
            _, red, green, blue = COLORS[index]
            return f"0x{red:02X}{green:02X}{blue:02X}"
        self.warn(f"{where}: colour {value!r} isn't one of the Dash app's; the default is used")
        return COLOR_NONE

    def enum(self, table, prefix, value, default, where):
        key = str(value or default).replace(" ", "").lower()
        if key not in table:
            self.warn(f"{where}: {value!r} unknown; {default!r} is used")
            key = default
        return f"DASHIO_DISPLAY_{prefix}_{table[key]}"


def c_string(text):
    """A C string literal, with anything but printable ASCII escaped (UTF-8 bytes in octal)"""
    out = []
    for byte in str(text if text is not None else "").encode():
        char = chr(byte)
        if char in '"\\':
            out.append("\\" + char)
        elif 0x20 <= byte < 0x7F and char != "?":  # '?': no trigraphs
            out.append(char)
        else:
            out.append(f"\\{byte:03o}")
    return '"' + "".join(out) + '"'


def c_float(value):
    try:
        number = float(value)
    except (TypeError, ValueError):
        number = 0.0
    return repr(struct.unpack("f", struct.pack("f", number))[0]) + "f"


def c_bool(value):
    return "true" if value else "false"


def ratio(value, columns=1):
    """A layout's position or size, in RATIO_ONE parts of the view. The Dash app measures x and
    width in columns, 0 to the view's numColumns, and y and height as fractions of its height."""
    try:
        return max(0, min(RATIO_ONE, round(float(value) / columns * RATIO_ONE)))
    except (TypeError, ValueError, ZeroDivisionError):
        return 0


def view_columns(view):
    try:
        return max(1, int(view.get("numColumns", 1) or 1))
    except (TypeError, ValueError):
        return 1


def fnv1a(text):
    """fnv1a_hash() in src/dashio_utils.c"""
    value = 0xCBF29CE484222325
    for byte in text.encode():
        value = ((value ^ byte) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return value


def precision(value):
    try:
        return max(0, min(6, int(value)))
    except (TypeError, ValueError):
        return 2


def int_in(value, low, high, default):
    """value as an int from low to high, else default"""
    try:
        return max(low, min(high, int(value)))
    except (TypeError, ValueError):
        return default


def table_columns(entry):
    """A Table's columns, its label's and its values'"""
    return int_in(entry.get("columns"), 1, 10, 2)


def table_headings(entry, key):
    """A Table's column or row headings, at most 32 characters each, as the rows keep them"""
    headings = entry.get(key) or []
    return [str(h)[:32] for h in headings] if isinstance(headings, list) else []


def known_types(gperf_path):
    """Control names the receive parser knows -> DASHIO_CONTROL_* names"""
    body = Path(gperf_path).read_text().split("%%")[1]
    return dict(re.findall(r"^([A-Z0-9_]+),\s*(DASHIO_CONTROL_\w+)", body, re.M))


def params(gen, control_type, entry, where, index):
    """The control's params, as a C designated initializer, or None for a type with none"""
    e = entry.get
    if control_type == "DIAL":
        return ".dial = {" + ", ".join([
            f".min = {c_float(e('min', 0))}", f".max = {c_float(e('max', 100))}",
            f".red_value = {c_float(e('redValue', 70))}",
            f".fill_color = {gen.color(e('dialFillColor'), where)}",
            f".pointer_color = {gen.color(e('pointerColor'), where)}",
            f".units = {c_string(e('units', ''))}",
            f".style = {gen.enum(DIAL_STYLE, 'DIAL', e('style'), 'bar', where)}",
            f".number_pos = {gen.enum(NUMBER_POS, 'NUMBER', e('numberPosition'), 'left', where)}",
            f".precision = {precision(e('precision'))}",
            f".show_min_max = {c_bool(e('showMinMax'))}"]) + "}"
    if control_type == "BTTN":
        return ".button = {" + ", ".join([
            f".icon = {c_string(e('iconName', ''))}", f".text = {c_string(e('text', ''))}",
            f".on_color = {gen.color(e('onColor'), where)}",
            f".off_color = {gen.color(e('offColor'), where)}",
            f".highlight = {c_bool(str(e('style', '')).lower() == 'highlight')}",
            f".enabled = {c_bool(e('buttonEnabled', True))}"]) + "}"
    if control_type == "SLDR":
        return ".slider = {" + ", ".join([
            f".min = {c_float(e('min', 0))}", f".max = {c_float(e('max', 100))}",
            f".red_value = {c_float(e('redValue', 70))}",
            f".bar_color = {gen.color(e('barColor'), where)}",
            f".knob_color = {gen.color(e('knobColor'), where)}",
            f".bar_follows = {c_bool(str(e('barMode', '')).upper() == 'FOLLOW')}",
            f".segmented = {c_bool(str(e('barStyle', '')).lower() == 'seg')}",
            f".show_min_max = {c_bool(e('showMinMax'))}",
            f".send_on_release = {c_bool(e('sendOnlyOnRelease'))}",
            f".enabled = {c_bool(e('sliderEnabled', True))}"]) + "}"
    if control_type == "KNOB":
        return ".knob = {" + ", ".join([
            f".min = {c_float(e('min', 0))}", f".max = {c_float(e('max', 100))}",
            f".red_value = {c_float(e('redValue', 70))}",
            f".dial_color = {gen.color(e('dialColor'), where)}",
            f".knob_color = {gen.color(e('knobColor'), where)}",
            f".pan = {c_bool(str(e('style', '')).upper() == 'PAN')}",
            f".dial_follows = {c_bool(str(e('dialMode', '')).upper() == 'FOLLOW')}",
            f".show_min_max = {c_bool(e('showMinMax'))}",
            f".send_on_release = {c_bool(e('sendOnlyOnRelease'))}"]) + "}"
    if control_type == "TEXT":
        fmt = gen.enum(TEXT_FORMAT, "FORMAT", e("format"), "none", where)
        replace = e("replace") if isinstance(e("replace"), dict) else {}
        return ".text = {" + ", ".join([
            f".units = {c_string(e('units', ''))}",
            f".replace = {'replace_' + str(index) if replace else 'NULL'}",
            f".log = {'log_' + str(index) if fmt.endswith('_LOG') else 'NULL'}",
            f".num_replace = {min(len(replace), 255)}",
            f".format = {fmt}",
            f".keyboard = {gen.enum(KEYBOARD, 'KBD', e('kbdType'), 'none', where)}",
            f".align = {gen.enum(ALIGN, 'ALIGN', e('textAlign'), 'left', where)}",
            f".precision = {precision(e('precision'))}",
            f".caption_sent = {c_bool(str(e('captionMode', '')).upper() == 'SENT')}"]) + "}"
    if control_type == "LBL":
        return ".label = {" + ", ".join([
            f".color = {gen.color(e('color'), where)}",
            f".style = {gen.enum(LABEL_STYLE, 'LABEL', e('style'), 'basic', where)}"]) + "}"
    if control_type == "DIR":
        try:
            cal = int(round(float(e("calAngle", 0) or 0)))
        except (TypeError, ValueError):
            cal = 0
        return ".direction = {" + ", ".join([
            f".pointer_color = {gen.color(e('pointerColor'), where)}",
            f".units = {c_string(e('units', ''))}",
            f".cal_angle = {max(-360, min(360, cal))}",
            f".style = {gen.enum(DIRECTION_STYLE, 'DIRECTION', e('style'), 'nsew', where)}",
            f".precision = {precision(e('precision'))}"]) + "}"
    if control_type == "CHRT":
        def bars(key):
            try:
                return max(2, min(10, int(e(key, 5))))
            except (TypeError, ValueError):
                return 5
        return ".chart = {" + ", ".join([
            f".x_label = {c_string(e('xAxisLabel', ''))}",
            f".y_label = {c_string(e('yAxisLabel', ''))}",
            f".y_label_rt = {c_string(e('yAxisLabelRt', ''))}",
            f".x_min = {c_float(e('xAxisMin', 0))}", f".x_max = {c_float(e('xAxisMax', 1000))}",
            f".y_min = {c_float(e('yAxisMin', 0))}", f".y_max = {c_float(e('yAxisMax', 1000))}",
            f".y_min_rt = {c_float(e('yAxisMinRt', 0))}",
            f".y_max_rt = {c_float(e('yAxisMaxRt', 1000))}",
            f".lines = chart_{index}",
            f".x_bars = {bars('xAxisNumBars')}", f".y_bars = {bars('yAxisNumBars')}",
            f".x_between = {c_bool(str(e('xAxisLabelsStyle', '')).lower().startswith('between'))}",
            f".key_left = {c_bool(str(e('positionOfKey', '')).lower() == 'top left')}"]) + "}"
    if control_type == "LOG":
        return f".event_log = &event_log_{index}"
    if control_type == "CLR":
        # The app's style is SPEC; anything else (python-dashio's SPECTRUM too) is its wheel
        style = str(e("pickerStyle", "") or "").upper()
        if style not in ("WHEEL", "SPEC", ""):
            gen.warn(f"{where}: picker style {style!r} isn't the app's SPEC; drawn as a wheel, "
                     "as the app draws it")
        return ".color_picker = {" + ", ".join([
            f".spectrum = {c_bool(style == 'SPEC')}",
            f".send_on_release = {c_bool(e('sendOnlyOnRelease', False))}"]) + "}"
    if control_type == "TBL":
        headings = table_headings(entry, "colHeadings")
        rows = table_headings(entry, "rowHeadings")[:40]
        return ".table = {" + ", ".join([
            f".headings = {'headings_' + str(index) if headings else 'NULL'}",
            f".rows = table_{index}", f".num_headings = {len(headings)}",
            f".row_headings = {'row_headings_' + str(index) if rows else 'NULL'}",
            f".num_row_headings = {len(rows)}",
            f".columns = {table_columns(entry)}",
            f".font_size = {int_in(e('fontSize'), 8, 30, 12)}",
            f".label_pcnt = {int_in(e('labelWidthPcnt'), 30, 70, 50)}",
            f".precision = {precision(e('precision'))}"]) + "}"
    if control_type == "TGRPH":
        try:
            y_bars = max(2, min(10, int(e("yAxisNumBars", 5))))
        except (TypeError, ValueError):
            y_bars = 5
        scale = str(e("timeScale", "") or "").strip().lower()
        if scale not in TIME_SCALES:
            if scale:
                gen.warn(f"{where}: time scale {scale!r} isn't one of the app's; 30 minutes")
            scale = "30 minutes"
        return ".time_graph = {" + ", ".join([
            f".y_label = {c_string(e('yAxisLabel', ''))}",
            f".y_label_rt = {c_string(e('yAxisLabelRt', ''))}",
            f".y_min = {c_float(e('yAxisMin', 0))}", f".y_max = {c_float(e('yAxisMax', 1000))}",
            f".y_min_rt = {c_float(e('yAxisMinRt', 0))}",
            f".y_max_rt = {c_float(e('yAxisMaxRt', 1000))}",
            f".lines = &time_graph_{index}", f".y_bars = {y_bars}",
            f".scale = {TIME_SCALES.index(scale)}",
            f".key_left = {c_bool(str(e('positionOfKey', '')).lower() == 'top left')}"]) + "}"
    if control_type in CONTAINERS:
        return ".container = {" + ", ".join([
            f".icon = {c_string(e('iconName', ''))}", f".text = {c_string(e('text', ''))}",
            f".highlight = {c_bool(str(e('style', '')).lower() == 'highlight')}",
            f".grid = {c_bool(control_type == 'BTGP' and e('gridView', True))}"]) + "}"
    return None  # SLCTR's items are written separately


def choose_layout(paths, columns):
    """The layout for the screen: config_display.c64, else config_N.c64 for columns"""
    for path in paths:
        if Path(path).name == "config_display.c64":
            return path
    by_column = {int(m.group(1)): path for path in paths
                 if (m := re.fullmatch(r"config_(\d)\.c64", Path(path).name))}
    if not by_column:
        return None
    fitting = [column for column in by_column if column <= columns]
    return by_column[max(fitting) if fitting else min(by_column)]


def generate(layout, source, types, screen=None, all_icons=False, drawn=None, mini=False):
    """The C file's text and its warnings. drawn: the control types built (DRAWN's keys), all of
    them if None; a control of another of DRAWN's types raises LayoutError. mini: the layout's
    (first) mini device view alone, in place of its device views; LayoutError if it has none"""
    gen = Gen(source)
    left_out = []
    device_views = [v for v in layout.get("DVVW", []) if isinstance(v, dict) and v.get("controlID")]
    minis = [v for v in layout.get("MDVW", []) if isinstance(v, dict) and v.get("controlID")]
    if mini:
        if not minis:
            raise LayoutError(f"{source}: CONFIG_DASHIO_DISPLAY_MINI is on, but the layout has no "
                              "mini device view (MDVW)")
        if len(minis) > 1:
            gen.warn(f"MDVW: {len(minis)} mini device views; the first, {minis[0]['controlID']}, "
                     "is shown")
        views = minis[:1]
    else:
        views = device_views
    if screen is not None:
        screen.place_views(len(views))
    view_index = {v["controlID"]: i for i, v in enumerate(views)}
    # The other kind's views: their controls aren't shown, and that's no surprise
    elsewhere = {v["controlID"] for v in (device_views if mini else minis)}

    entries = []  # (control type, entry)
    for control_type, items in layout.items():
        if control_type in ("CFG", "DVVW", "MDVW") or not isinstance(items, list):
            continue
        entries += [(control_type, e) for e in items if isinstance(e, dict) and e.get("controlID")]
    containers = {e["controlID"]: (t, e) for t, e in entries if t in CONTAINERS}
    prov_menus = {e["controlID"] for t, e in entries if t == "MENU" and e.get("parentID") == PROVISIONING}

    def view_of(entry):
        parent = entry.get("parentID", "")
        if parent in view_index:
            return view_index[parent], None
        if parent in containers and parent not in prov_menus:
            return view_of(containers[parent][1])[0], parent
        return None, None

    placed = {i: [] for i in range(len(views))}  # view -> [(sort key, control type, entry, container)]
    for control_type, entry in entries:
        view, container = view_of(entry)
        if view is None and (entry.get("parentID") in elsewhere or
                             containers.get(entry.get("parentID"), (0, {}))[1].get("parentID")
                             in elsewhere):
            continue
        if view is not None and mini and control_type not in MINI_TYPES:
            gen.warn(f"{control_type} {entry['controlID']}: the app doesn't show a {control_type} on "
                     "a mini device view; not shown")
            continue
        if view is None:
            if entry.get("parentID") != PROVISIONING and entry.get("parentID") not in prov_menus:
                gen.warn(f"{control_type} {entry['controlID']}: parent {entry.get('parentID')!r} "
                         f"isn't a view or a container in one; not shown")
            continue
        if control_type not in types:
            gen.warn(f"{control_type} {entry['controlID']}: the library doesn't know the type; not shown")
            continue
        if drawn is not None and control_type in DRAWN and control_type not in drawn:
            left_out.append(f"{control_type} {entry['controlID']}: "
                            f"needs CONFIG_DASHIO_DISPLAY_{DRAWN[control_type]}")
            continue
        # Labels first, as the app sends them to the back: drawn under the controls they group
        order = (1 if container else 0, container or "", 0 if control_type == "LBL" else 1,
                 float(entry.get("yPositionRatio", 0) or 0), float(entry.get("xPositionRatio", 0) or 0))
        placed[view].append((order, control_type, entry, container))

    if left_out:
        raise LayoutError(f"{source}: the screen leaves out controls the layout has:\n  " +
                          "\n  ".join(left_out))
    controls = []  # (control type, entry, view, container ID)
    first = []
    for view in range(len(views)):
        first.append(len(controls))
        controls += [(t, e, view, c) for _, t, e, c in sorted(placed[view], key=lambda p: p[0])]
    index_of = {e["controlID"]: i for i, (t, e, _, _) in enumerate(controls) if t in CONTAINERS}

    out = [f"/* Generated by scripts/dashio_display_gen.py from {source}. Do not edit. */", "",
           "#include <stddef.h>", '#include "dashio_display_layout.h"', ""]
    for i, (control_type, entry, _, _) in enumerate(controls):
        if control_type == "SLCTR":
            items = [c_string(s) for s in entry.get("selection", []) or []]
            out.append(f"static const char *const selection_{i}[] = {{{', '.join(items) or 'NULL'}}};")
        if control_type == "TEXT":
            replace = entry.get("replace")
            if isinstance(replace, dict) and replace:
                pairs = [c_string(str(x)) for k, v in replace.items() for x in (k, v)]
                out.append(f"static const char *const replace_{i}[] = {{{', '.join(pairs)}}};")
            if str(entry.get("format", "")).upper() == "LOG":
                out.append(f"static char log_{i}[DASHIO_DISPLAY_TEXT_LOG_SIZE] DASHIO_DISPLAY_STORE;")
        if control_type == "CHRT":
            out.append(f"static struct dashio_display_chart_line chart_{i}[DASHIO_DISPLAY_CHART_LINES] "
                       "DASHIO_DISPLAY_STORE;")
        if control_type == "TGRPH":
            out.append(f"static struct dashio_display_time_lines time_graph_{i} DASHIO_DISPLAY_STORE;")
        if control_type == "LOG":
            out.append(f"static struct dashio_display_events event_log_{i} DASHIO_DISPLAY_STORE;")
        if control_type == "TBL":
            headings = table_headings(entry, "colHeadings")
            if headings:
                out.append(f"static const char *const headings_{i}[] = "
                           f"{{{', '.join(c_string(h) for h in headings)}}};")
            # Its row headings, as rows with empty values: the rows' labels until the device
            # sends the rows (the rows themselves can't start with them: they may be in PSRAM)
            tabs = "\t" * (table_columns(entry) - 1)
            rows = table_headings(entry, "rowHeadings")[:40]
            if rows:
                out.append(f"static const char *const row_headings_{i}[] = "
                           f"{{{', '.join(c_string(tabs + h) for h in rows)}}};")
            out.append(f"static struct dashio_display_table_row "
                       f"table_{i}[DASHIO_DISPLAY_TABLE_ROWS] DASHIO_DISPLAY_STORE;")
    out += ["", "static const struct dashio_display_control controls[] = {"]
    for i, (control_type, entry, view, container) in enumerate(controls):
        where = f"{control_type} {entry['controlID']}"
        fields = [
            f".id = {c_string(entry['controlID'])}",
            f".id_hash = 0x{fnv1a(entry['controlID']):016X}ULL",
            f".type = {types[control_type]}",
            f".title = {c_string(entry.get('title', ''))}",
            f".x = {ratio(entry.get('xPositionRatio'), view_columns(views[view]))}",
            f".y = {ratio(entry.get('yPositionRatio'))}",
            f".width = {ratio(entry.get('widthRatio'), view_columns(views[view]))}",
            f".height = {ratio(entry.get('heightRatio'))}",
            f".title_pos = {gen.enum(TITLE_POS, 'TITLE', entry.get('titlePosition'), 'bottom', where)}",
            f".view = {view}",
            f".container = {index_of[container] if container else NO_CONTAINER}",
        ]
        if control_type == "SLCTR":
            count = len(entry.get("selection", []) or [])
            fields.append(f".params.selector = {{.items = selection_{i}, .num_items = {min(count, 255)}}}")
        else:
            p = params(gen, control_type, entry, where, i)
            if p and mini and control_type == "SLDR":
                p = p.replace(".enabled = true", ".enabled = false")  # Its bar only, as the app
            if p:
                fields.append(f".params{p}")
        out.append("\t{" + ",\n\t ".join(fields) + "},")
    if not controls:
        out.append("\t{0}, /* None: an empty array isn't C */")
    out += ["};", "", "static const struct dashio_display_view views[] = {"]
    for i, view in enumerate(views):
        v = view.get
        where = f"{'MDVW' if mini else 'DVVW'} {view['controlID']}"
        grid = MINI_GRID if mini else None
        count = (first[i + 1] if i + 1 < len(views) else len(controls)) - first[i]
        fields = [
            f".id = {c_string(view['controlID'])}", f".title = {c_string(v('title', ''))}",
            f".icon = {c_string(v('iconName', ''))}",
            f".color = {gen.color(v('color'), where)}",
            f".ctrl_color = {gen.color(v('ctrlColor'), where)}",
            f".ctrl_border_color = {gen.color(v('ctrlBorderColor'), where)}",
            f".ctrl_bkgnd_color = {gen.color(v('ctrlBkgndColor'), where)}",
            f".ctrl_title_box_color = {gen.color(v('ctrlTitleBoxColor'), where)}",
            f".ctrl_tap_color = {gen.color(v('ctrlUItapColor'), where)}",
            f".ctrl_bkgnd_transparency = {int(v('ctrlBkgndTransparency', 0) or 0)}",
            f".ctrl_title_box_transparency = {int(v('ctrlTitleBoxTransparency', 0) or 0)}",
            f".ctrl_title_font_size = {int(v('ctrlTitleFontSize', 16) or 16)}",
            f".ctrl_max_font_size = {int(v('ctrlMaxFontSize', 20) or 20)}",
            f".num_columns = {int(v('numColumns', 1) or 1)}",
            f".grid_columns = {int(v('gridColumns', grid or 22) or grid or 22)}",
            f".grid_rows = {int(v('gridRows', grid or 32) or grid or 32)}",
            f".borders = {c_bool(str(v('style', '')).upper() == 'BORDERS')}",
            f".first_control = {first[i]}", f".num_controls = {count}",
        ]
        out.append("\t{" + ",\n\t ".join(fields) + "},")
    if not views:
        out.append("\t{0}, /* None: an empty array isn't C */")
    out += ["};", ""]
    out += icons_c(icon_sizes(gen, controls, views, screen, all_icons))
    out += ["const uint32_t dashio_display_palette[] = {"]
    out += [f"\t0x{r:02X}{g:02X}{b:02X}, /* {i} {name} */" for i, (name, r, g, b) in enumerate(COLORS)]
    out += ["};", f"const uint8_t dashio_display_palette_size = {len(COLORS)};", "",
            "/* Their names as a message may give them: upper case, without spaces */",
            "const char *const dashio_display_palette_names[] = {"]
    out += [f"\t{c_string(name.replace(' ', '').upper())}," for name, _, _, _ in COLORS]
    out += ["};", "",
            "/* Each control's last messages, so a view shows its values as soon as it's drawn */",
            f"static char states[{max(len(controls), 1)} * DASHIO_DISPLAY_STATE_SLOTS]"
            "[DASHIO_DISPLAY_STATE_SIZE] DASHIO_DISPLAY_STORE;", "",
            "const struct dashio_display_layout dashio_display_layout = {",
            f"\t.source = {c_string(source)},",
            "\t.views = views,",
            "\t.controls = controls,",
            "\t.states = states,",
            f"\t.num_views = {len(views)},",
            f"\t.num_controls = {len(controls)},",
            f"\t.mini = {c_bool(mini)},",
            "};", ""]
    if not views:
        gen.warn("no DeviceViews: the screen has nothing to show")
    return "\n".join(out), gen.warnings


def control_area(screen, entry, view):
    """A control's area on the screen: (width, height, title box's height)"""
    title_font = int(view.get("ctrlTitleFontSize", 16) or 16)
    has_title = (str(entry.get("titlePosition", "bottom")).replace(" ", "").lower() != "none"
                 and entry.get("title", "") != "")
    columns = view_columns(view)
    return screen.area(ratio(entry.get("xPositionRatio"), columns), ratio(entry.get("yPositionRatio")),
                       ratio(entry.get("widthRatio"), columns), ratio(entry.get("heightRatio")),
                       title_font, has_title)


def icon_sizes(gen, controls, views, screen, all_icons):
    """{icon index: set of sizes} for the tappable controls' icons"""
    sizes = {}
    every = set()  # All tappable controls' sizes, for --all-icons
    boxes = {e["controlID"]: (t, e) for t, e, _, _ in controls if t in CONTAINERS}
    for control_type, entry, view, container in controls:
        if control_type == "DIR":
            # Its pointer, and a Port/Starboard one's bow
            pointer, bow = PANEL_ICON_SIZE, PANEL_ICON_SIZE
            if screen is not None and not container:
                pointer, bow = screen.direction_icon_sizes(
                    *screen.round_area(*control_area(screen, entry, views[view])))
            sizes.setdefault(icon_index("Direction"), set()).add(max(pointer, 1))
            if str(entry.get("style", "")).lower() == "degps":
                sizes.setdefault(icon_index("Yacht bow"), set()).add(max(bow, 1))
            continue
        if control_type == "TGRPH":
            # Its toolbar: menu, zoom out and in, now
            size = PANEL_ICON_SIZE if screen is None else screen.time_graph_icon_size()
            for icon in ("Menu", "Zoom Out", "Zoom In", "Right Double 2"):
                sizes.setdefault(icon_index(icon), set()).add(size)
            continue
        if control_type not in TAPPABLE:
            continue
        where = f"{control_type} {entry['controlID']}"
        name = entry.get("iconName", "") or ""
        found = dashio_icons.find(name)
        if found is None and dashio_icons._key(name) not in ("", dashio_icons._key("None")):
            gen.warn(f"{where}: icon {name!r} isn't one of the Dash app's; none is shown")
        v = views[view].get
        title_font = int(v("ctrlTitleFontSize", 16) or 16)
        highlight = str(entry.get("style", "")).lower() == "highlight"
        text = entry.get("text", "") or ""
        if screen is None:
            here = {PANEL_ICON_SIZE}
        elif container:
            # In a pop-up: a row's icon, or a grid cell's, with text and without
            holder = boxes[container]
            if holder[0] == "BTGP" and holder[1].get("gridView", True):
                here = {screen.cell_icon_size(t) for t in ("", "x")}
            else:
                here = {screen.row_icon_size()}
            here.discard(0)
        else:
            area = control_area(screen, entry, views[view])
            if control_type == "BTTN":
                # A Button's text and icon may change: with text and without, and an icon that
                # moves the text aside or doesn't (Dot)
                cases = [(t, o) for t in ("", "x") for o in (True, False)]
            else:
                cases = [(text, found is None or found[0] != "Dot")]
            here = {screen.tap_icon_size(*area, title_font, highlight, t, o) for t, o in cases}
            here.discard(0)
        every |= here
        if found and found[1] is not None:
            sizes.setdefault(icon_index(found[0]), set()).update(here)
    if all_icons:
        for i, (_, svg) in enumerate(dashio_icons.ICONS):
            if svg is not None:
                sizes.setdefault(i, set()).update(every or {PANEL_ICON_SIZE})
    return sizes


def icon_index(name):
    return [n for n, _ in dashio_icons.ICONS].index(name)


def icons_c(sizes):
    """The icon tables, as C"""
    out = ["/* The Dash app's icons (scripts/icons), as alpha images */",
           "const char *const dashio_display_icon_names[] = {"]
    out += [f"\t{c_string(name)}," for name, _ in dashio_icons.ICONS]
    out += ["};", f"const uint8_t dashio_display_num_icon_names = {len(dashio_icons.ICONS)};", ""]
    table = []
    for index in sorted(sizes):
        name, svg = dashio_icons.ICONS[index]
        for size in sorted(sizes[index]):
            alpha = dashio_svg.rasterise(dashio_icons.ICON_DIR / svg, size)
            label = f"icon_{index}_{size}"
            out.append(f"/* {name}, {size} x {size} */")
            out.append(f"static const uint8_t {label}[] = {{")
            for row in range(0, len(alpha), 16):
                out.append("\t" + ", ".join(f"0x{b:02X}" for b in alpha[row:row + 16]) + ",")
            out.append("};")
            table.append(f"\t{{.alpha = {label}, .size = {size}, .name = {index}}}, /* {name} */")
    out += ["", "const struct dashio_display_icon dashio_display_icons[] = {"]
    out += table or ["\t{0}, /* None: an empty array isn't C */"]
    out += ["};", f"const uint16_t dashio_display_num_icons = {len(table)};", ""]
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("output", help="C file to write")
    parser.add_argument("layouts", nargs="*", help="config_N.c64 and config_display.c64 files")
    parser.add_argument("--columns", type=int, default=1, help="CONFIG_DASHIO_DISPLAY_COLUMNS")
    parser.add_argument("--gperf", required=True, help="src/dashio_controls.gperf, for the control types")
    parser.add_argument("--screen", help="The display's size, WIDTHxHEIGHT pixels, for the icons' sizes")
    parser.add_argument("--rotation", type=int, default=0, help="CONFIG_DASHIO_DISPLAY_ROTATION")
    parser.add_argument("--pixel-aspect", type=int, default=1000,
                        help="CONFIG_DASHIO_DISPLAY_PIXEL_ASPECT")
    parser.add_argument("--views-across", type=int, default=0,
                        help="CONFIG_DASHIO_DISPLAY_VIEWS_ACROSS")
    parser.add_argument("--controls",
                        help="The control types built, comma separated (CONFIG_DASHIO_DISPLAY_<type>); "
                        "all if not given")
    parser.add_argument("--mini", action="store_true",
                        help="The layout's mini device view alone (CONFIG_DASHIO_DISPLAY_MINI)")
    parser.add_argument("--all-icons", action="store_true",
                        help="Every icon, not only the layout's (CONFIG_DASHIO_DISPLAY_ICONS_ALL)")
    args = parser.parse_args()
    screen = None
    if args.screen:
        width, height = (int(n) for n in args.screen.lower().split("x"))
        screen = dashio_display_geom.Screen(width, height, args.mini, args.rotation,
                                            args.pixel_aspect, args.views_across)

    path = choose_layout(args.layouts, args.columns)
    if path is None:
        layout, source = {}, "no layout"
    else:
        layout, source = decode_dashio_config(path), Path(path).name
        if layout is None:
            sys.exit(f"dashio_display_gen: can't decode {path}")
    drawn = None if args.controls is None else {t for t in args.controls.split(",") if t}
    try:
        text, warnings = generate(layout, source, known_types(args.gperf), screen, args.all_icons,
                                  drawn, args.mini)
    except LayoutError as e:
        sys.exit(f"dashio_display_gen: error: {e}")
    for warning in warnings:
        print("dashio_display_gen: warning: " + warning, file=sys.stderr)
    Path(args.output).write_text(text)


if __name__ == "__main__":
    main()
