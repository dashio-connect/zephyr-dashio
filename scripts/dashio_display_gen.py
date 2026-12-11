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
- In a view, the controls are sorted top to bottom, then left to right, so moving the focus from
  control to control follows reading order; a container's controls come after the view's.
- Colours are resolved from the Dash app's palette (dashio_colors.py) to 0xRRGGBB. A layout gives
  one by its index or, in older layouts, by its name.
"""

import argparse
import re
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from dashio_colors import COLORS  # noqa: E402
from dashio_config_parser import decode_dashio_config  # noqa: E402

PROVISIONING = "PROV"
CONTAINERS = ("MENU", "BTGP")
COLOR_NONE = "DASHIO_DISPLAY_COLOR_NONE"
NO_CONTAINER = "DASHIO_DISPLAY_NO_CONTAINER"
RATIO_ONE = 10000
TITLE_POS = {"none": "NONE", "top": "TOP", "topleft": "TOP_LEFT", "bottom": "BOTTOM"}
ALIGN = {"left": "LEFT", "center": "CENTER", "right": "RIGHT"}
DIAL_STYLE = {"pie": "PIE", "pieinv": "PIE_INVERTED", "bar": "BAR"}
NUMBER_POS = {"off": "OFF", "left": "LEFT", "right": "RIGHT", "center": "CENTER"}
COLOR_NAMES = {name.replace(" ", "").lower(): i for i, (name, _, _, _) in enumerate(COLORS)}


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


def ratio(value):
    try:
        return max(0, min(RATIO_ONE, round(float(value) * RATIO_ONE)))
    except (TypeError, ValueError):
        return 0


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


def known_types(gperf_path):
    """Control names the receive parser knows -> DASHIO_CONTROL_* names"""
    body = Path(gperf_path).read_text().split("%%")[1]
    return dict(re.findall(r"^([A-Z0-9_]+),\s*(DASHIO_CONTROL_\w+)", body, re.M))


def params(gen, control_type, entry, where):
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
        return ".text = {" + ", ".join([
            f".text = {c_string(e('text', ''))}", f".units = {c_string(e('units', ''))}",
            f".format = {c_string(e('format', 'NONE'))}",
            f".keyboard = {c_string(e('kbdType', 'NONE'))}",
            f".align = {gen.enum(ALIGN, 'ALIGN', e('textAlign'), 'left', where)}",
            f".precision = {precision(e('precision'))}",
            f".caption_sent = {c_bool(str(e('captionMode', '')).upper() == 'SENT')}"]) + "}"
    if control_type == "LBL":
        return ".label = {" + ", ".join([
            f".color = {gen.color(e('color'), where)}",
            f".style = {c_string(e('style', 'BASIC'))}"]) + "}"
    if control_type in CONTAINERS:
        return ".container = {" + ", ".join([
            f".icon = {c_string(e('iconName', ''))}", f".text = {c_string(e('text', ''))}",
            f".highlight = {c_bool(str(e('style', '')).lower() == 'highlight')}"]) + "}"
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


def generate(layout, source, types):
    gen = Gen(source)
    views = [v for v in layout.get("DVVW", []) if isinstance(v, dict) and v.get("controlID")]
    view_index = {v["controlID"]: i for i, v in enumerate(views)}

    entries = []  # (control type, entry)
    for control_type, items in layout.items():
        if control_type in ("CFG", "DVVW") or not isinstance(items, list):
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
        if view is None:
            if entry.get("parentID") != PROVISIONING and entry.get("parentID") not in prov_menus:
                gen.warn(f"{control_type} {entry['controlID']}: parent {entry.get('parentID')!r} "
                         f"isn't a view or a container in one; not shown")
            continue
        if control_type not in types:
            gen.warn(f"{control_type} {entry['controlID']}: the library doesn't know the type; not shown")
            continue
        order = (1 if container else 0, container or "",
                 float(entry.get("yPositionRatio", 0) or 0), float(entry.get("xPositionRatio", 0) or 0))
        placed[view].append((order, control_type, entry, container))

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
    out += ["", "static const struct dashio_display_control controls[] = {"]
    for i, (control_type, entry, view, container) in enumerate(controls):
        where = f"{control_type} {entry['controlID']}"
        fields = [
            f".id = {c_string(entry['controlID'])}",
            f".id_hash = 0x{fnv1a(entry['controlID']):016X}ULL",
            f".type = {types[control_type]}",
            f".title = {c_string(entry.get('title', ''))}",
            f".x = {ratio(entry.get('xPositionRatio'))}", f".y = {ratio(entry.get('yPositionRatio'))}",
            f".width = {ratio(entry.get('widthRatio'))}", f".height = {ratio(entry.get('heightRatio'))}",
            f".title_pos = {gen.enum(TITLE_POS, 'TITLE', entry.get('titlePosition'), 'bottom', where)}",
            f".view = {view}",
            f".container = {index_of[container] if container else NO_CONTAINER}",
        ]
        if control_type == "SLCTR":
            count = len(entry.get("selection", []) or [])
            fields.append(f".params.selector = {{.items = selection_{i}, .num_items = {min(count, 255)}}}")
        else:
            p = params(gen, control_type, entry, where)
            if p:
                fields.append(f".params{p}")
        out.append("\t{" + ",\n\t ".join(fields) + "},")
    if not controls:
        out.append("\t{0}, /* None: an empty array isn't C */")
    out += ["};", "", "static const struct dashio_display_view views[] = {"]
    for i, view in enumerate(views):
        v = view.get
        where = f"DVVW {view['controlID']}"
        count = (first[i + 1] if i + 1 < len(views) else len(controls)) - first[i]
        fields = [
            f".id = {c_string(view['controlID'])}", f".title = {c_string(v('title', ''))}",
            f".icon = {c_string(v('iconName', ''))}",
            f".color = {gen.color(v('color'), where)}",
            f".ctrl_color = {gen.color(v('ctrlColor'), where)}",
            f".ctrl_border_color = {gen.color(v('ctrlBorderColor'), where)}",
            f".ctrl_bkgnd_color = {gen.color(v('ctrlBkgndColor'), where)}",
            f".ctrl_title_box_color = {gen.color(v('ctrlTitleBoxColor'), where)}",
            f".ctrl_bkgnd_transparency = {int(v('ctrlBkgndTransparency', 0) or 0)}",
            f".ctrl_title_box_transparency = {int(v('ctrlTitleBoxTransparency', 0) or 0)}",
            f".ctrl_title_font_size = {int(v('ctrlTitleFontSize', 16) or 16)}",
            f".ctrl_max_font_size = {int(v('ctrlMaxFontSize', 20) or 20)}",
            f".num_columns = {int(v('numColumns', 1) or 1)}",
            f".grid_columns = {int(v('gridColumns', 22) or 22)}",
            f".grid_rows = {int(v('gridRows', 32) or 32)}",
            f".borders = {c_bool(str(v('style', '')).upper() == 'BORDERS')}",
            f".first_control = {first[i]}", f".num_controls = {count}",
        ]
        out.append("\t{" + ",\n\t ".join(fields) + "},")
    if not views:
        out.append("\t{0}, /* None: an empty array isn't C */")
    out += ["};", "", "const uint32_t dashio_display_palette[] = {"]
    out += [f"\t0x{r:02X}{g:02X}{b:02X}, /* {i} {name} */" for i, (name, r, g, b) in enumerate(COLORS)]
    out += ["};", f"const uint8_t dashio_display_palette_size = {len(COLORS)};", "",
            "/* Each control's last messages, so a view shows its values as soon as it's drawn */",
            f"static char states[{max(len(controls), 1)} * DASHIO_DISPLAY_STATE_SLOTS]"
            "[DASHIO_DISPLAY_STATE_SIZE];", "",
            "const struct dashio_display_layout dashio_display_layout = {",
            f"\t.source = {c_string(source)},",
            "\t.views = views,",
            "\t.controls = controls,",
            "\t.states = states,",
            f"\t.num_views = {len(views)},",
            f"\t.num_controls = {len(controls)},",
            "};", ""]
    if not views:
        gen.warn("no DeviceViews: the screen has nothing to show")
    return "\n".join(out), gen.warnings


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("output", help="C file to write")
    parser.add_argument("layouts", nargs="*", help="config_N.c64 and config_display.c64 files")
    parser.add_argument("--columns", type=int, default=1, help="CONFIG_DASHIO_DISPLAY_COLUMNS")
    parser.add_argument("--gperf", required=True, help="src/dashio_controls.gperf, for the control types")
    args = parser.parse_args()

    path = choose_layout(args.layouts, args.columns)
    if path is None:
        layout, source = {}, "no layout"
    else:
        layout, source = decode_dashio_config(path), Path(path).name
        if layout is None:
            sys.exit(f"dashio_display_gen: can't decode {path}")
    text, warnings = generate(layout, source, known_types(args.gperf))
    for warning in warnings:
        print("dashio_display_gen: warning: " + warning, file=sys.stderr)
    Path(args.output).write_text(text)


if __name__ == "__main__":
    main()
