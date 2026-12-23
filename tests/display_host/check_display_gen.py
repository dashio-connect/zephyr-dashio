#!/usr/bin/env python3
"""Check scripts/dashio_display_gen.py: which layout it chooses, where it places controls, and that
its tables compile, for a layout made here and for every sample's layouts."""
import base64
import json
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "scripts"))
import dashio_display_gen as gen  # noqa: E402

GPERF = REPO / "src" / "dashio_controls.gperf"
TYPES = gen.known_types(GPERF)


def fail(text):
    print("FAIL " + text)
    sys.exit(1)


def compile_c(text, name, flags=()):
    with tempfile.TemporaryDirectory() as tmp:
        c = Path(tmp) / "layout.c"
        c.write_text(text + "\nint main(void) { return dashio_display_layout.num_views == 0; }\n")
        result = subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", f"-I{REPO}/include",
                                 f"-I{REPO}/src/dash_display", *flags, "-o", str(Path(tmp) / "a.out"), str(c)],
                                capture_output=True, text=True)
        if result.returncode != 0:
            fail(f"{name} doesn't compile:\n{result.stderr}")


def cfg64(layout):
    deflate = zlib.compressobj(wbits=-15)
    return base64.b64encode(deflate.compress(json.dumps(layout).encode()) + deflate.flush()).decode()


# Which layout
paths = ["a/config_1.c64", "a/config_3.c64"]
for columns, want in ((1, "config_1"), (2, "config_1"), (3, "config_3")):
    if not gen.choose_layout(paths, columns).endswith(want + ".c64"):
        fail(f"{columns} columns chose {gen.choose_layout(paths, columns)}")
if not gen.choose_layout(["a/config_2.c64"], 1).endswith("config_2.c64"):
    fail("the smallest when none fits")
if not gen.choose_layout(paths + ["a/config_display.c64"], 1).endswith("config_display.c64"):
    fail("config_display.c64 first")
if gen.choose_layout([], 1) is not None:
    fail("no layouts")
print("ok   choosing the layout")

# Placing controls
layout = {
    "CFG": {"deviceSetup": "BLE", "cfgRev": 1},
    "DVVW": [{"controlID": "v1", "title": "One", "color": "Royal blue", "ctrlColor": "44"},
             {"controlID": "v2", "title": "Two", "ctrlColor": "#12aBcD"}],
    "DIAL": [{"controlID": "LOW", "parentID": "v1", "xPositionRatio": 0.5, "yPositionRatio": 0.5,
              "widthRatio": 0.5, "heightRatio": 0.5, "dialFillColor": "4", "style": "pieinv",
              "units": "°C \"q\" ?? \\"},
             {"controlID": "HIGH", "parentID": "v1", "xPositionRatio": 0.5, "yPositionRatio": 0.0},
             {"controlID": "LEFT", "parentID": "v1", "xPositionRatio": 0.0, "yPositionRatio": 0.0}],
    "MENU": [{"controlID": "M", "parentID": "v2", "text": "Menu"},
             {"controlID": "SETUP", "parentID": "PROV"}],
    "SLDR": [{"controlID": "IN_M", "parentID": "M"}],
    "TEXT": [{"controlID": "IN_PROV", "parentID": "SETUP"},
             {"controlID": "LOST", "parentID": "nowhere", "textAlign": "middle"}],
    "SLCTR": [{"controlID": "S", "parentID": "v2", "selection": ["a", "b"]},
              {"controlID": "E", "parentID": "v2", "selection": []}],
    "WHAT": [{"controlID": "W", "parentID": "v2"}],
    "LBL": [{"controlID": "L", "parentID": "v2", "color": "999"}],
}
text, warnings = gen.generate(layout, "test.c64", TYPES)
compile_c(text, "the test layout")
order = [line.split('"')[1] for line in text.splitlines() if line.strip().startswith("{.id = ") and "id_hash" not in line
         and "selection" not in line]
controls = order[:order.index("v1")]
# v1 by position; v2's have none, so they keep the layout's order; a Menu's controls come last
if controls[:3] != ["LEFT", "HIGH", "LOW"] or set(controls[3:7]) != {"M", "S", "E", "L"} or \
        controls[7:] != ["IN_M"]:
    fail(f"control order {controls}")
for want in ("0xF5F5F5", "0x12ABCD", ".color = 0x4169E1", "DASHIO_DISPLAY_DIAL_PIE_INVERTED", f".container = {controls.index('M')}",
             ".first_control = 0, .num_controls = 3".replace(", ", ",\n\t "),
             ".first_control = 3,\n\t .num_controls = 5", r'"\302\260C \"q\" \077\077 \\"'):
    if want not in text:
        fail(f"{want!r} not in the tables:\n{text}")
for want in ("LOST: parent 'nowhere'", "WHAT W: the library doesn't know", "LBL L: colour '999'"):
    if not any(want in w for w in warnings):
        fail(f"no warning {want!r}: {warnings}")
if any("IN_PROV" in w or "SETUP" in w for w in warnings):
    fail(f"warned about the provisioning menu: {warnings}")
print("ok   placing controls, colours, strings and warnings")

# x and width in the view's columns, y and height in fractions of it
text, _ = gen.generate({"DVVW": [{"controlID": "v3", "numColumns": 3}],
                        "DIAL": [{"controlID": "WIDE", "parentID": "v3", "xPositionRatio": 1.5,
                                  "yPositionRatio": 0.25, "widthRatio": 1.5, "heightRatio": 0.5}]},
                       "columns.c64", TYPES)
if ".x = 5000,\n\t .y = 2500,\n\t .width = 5000,\n\t .height = 5000" not in text:
    fail(f"three columns' x and width:\n{text}")
print("ok   x and width in columns")

# A control of a type the build leaves out (CONFIG_DASHIO_DISPLAY_<type>) is refused, each named
# with its option; one in the provisioning menu isn't drawn, so isn't
try:
    gen.generate(layout, "test.c64", TYPES, drawn={"DIAL", "MENU", "LBL"})
    fail("a layout with controls the build leaves out was taken")
except gen.LayoutError as e:
    for want in ("SLDR IN_M: needs CONFIG_DASHIO_DISPLAY_SLIDER",
                 "SLCTR S: needs CONFIG_DASHIO_DISPLAY_SELECTOR",
                 "SLCTR E: needs CONFIG_DASHIO_DISPLAY_SELECTOR"):
        if want not in str(e):
            fail(f"{want!r} not in {e}")
    if "IN_PROV" in str(e) or "WHAT" in str(e):
        fail(f"refused a control the screen doesn't draw: {e}")
gen.generate(layout, "test.c64", TYPES, drawn={"DIAL", "MENU", "LBL", "SLDR", "SLCTR"})
print("ok   control types left out")

# A Table's settings, its column headings, and its row headings as its rows' labels (after its
# values' fields), set at start: its rows are a store, which may be in PSRAM with no initial value
text, _ = gen.generate({"DVVW": [{"controlID": "v4"}],
                        "TBL": [{"controlID": "T", "parentID": "v4", "columns": 3,
                                 "labelWidthPcnt": 90, "precision": 2,
                                 "colHeadings": ["Name", "Min", "Max"],
                                 "rowHeadings": ["Row A", "Row B", "Row C"]},
                                {"controlID": "T2", "parentID": "v4"}]},
                       "table.c64", TYPES)
for want in (".num_headings = 3", ".columns = 3", ".label_pcnt = 70", ".precision = 2",
             '"Name", "Min", "Max"',
             '{"\\011\\011Row A", "\\011\\011Row B", "\\011\\011Row C"}',
             ".num_row_headings = 3", ".row_headings = NULL", ".num_row_headings = 0",
             "table_0[DASHIO_DISPLAY_TABLE_ROWS] DASHIO_DISPLAY_STORE;",
             ".headings = NULL", ".font_size = 12", ".label_pcnt = 50", ".columns = 2"):
    if want not in text:
        fail(f"{want!r} not in the Table's tables:\n{text}")
compile_c(text, "a Table")
compile_c(text, "a Table keeping 2 rows", ["-DCONFIG_DASHIO_DISPLAY_TABLE_ROWS=2",
                                           "-DCONFIG_DASHIO_DISPLAY_TABLE_ROW_TEXT=64"])
print("ok   a Table's headings and row headings")

# A Colour picker's style: the app's SPEC is the spectrum, anything else its wheel (python-dashio's
# SPECTRUM with a warning)
text, warnings = gen.generate({"DVVW": [{"controlID": "v5"}],
                               "CLR": [{"controlID": "SPEC", "parentID": "v5", "pickerStyle": "SPEC",
                                        "sendOnlyOnRelease": True},
                                       {"controlID": "PYSPEC", "parentID": "v5",
                                        "pickerStyle": "SPECTRUM"},
                                       {"controlID": "WHEEL", "parentID": "v5", "pickerStyle": "WHEEL"}]},
                              "color.c64", TYPES)
pickers = [line for line in text.splitlines() if ".color_picker" in line]
if pickers != ["\t .params.color_picker = {.spectrum = true, .send_on_release = true}},",
               "\t .params.color_picker = {.spectrum = false, .send_on_release = false}},",
               "\t .params.color_picker = {.spectrum = false, .send_on_release = false}},"]:
    fail(f"the Colour pickers' params: {pickers}")
if not any("PYSPEC: picker style 'SPECTRUM'" in w for w in warnings) or len(warnings) != 1:
    fail(f"the Colour pickers' warnings: {warnings}")
compile_c(text, "Colour pickers")
print("ok   a Colour picker's style")

# A mini device view (CONFIG_DASHIO_DISPLAY_MINI): its controls alone, of the app's types, a Slider
# bar only, sharing IDs with the device views' controls; without it, the device views alone
mini_layout = {
    "DVVW": [{"controlID": "v6", "title": "Main"}],
    "MDVW": [{"controlID": "MDV1", "color": "16", "ctrlBorderColor": "90"},
             {"controlID": "MDV2"}],
    "DIAL": [{"controlID": "TEMP", "parentID": "v6"}, {"controlID": "TEMP", "parentID": "MDV1"}],
    "SLDR": [{"controlID": "LEVEL", "parentID": "MDV1", "sliderEnabled": True}],
    "TBL": [{"controlID": "TANKS", "parentID": "MDV1"}],
    "TGRPH": [{"controlID": "HIST", "parentID": "v6"}],
    "CHRT": [{"controlID": "BARS", "parentID": "MDV1"}],
}
text, warnings = gen.generate(mini_layout, "mini.c64", TYPES, mini=True, drawn={"DIAL", "SLDR", "TBL"})
ids = [line.split('"')[1] for line in text.splitlines() if line.strip().startswith("{.id = ")]
for want in ('.id = "MDV1"', ".mini = true", ".num_views = 1", ".enabled = false",
             ".grid_columns = 20"):
    if want not in text:
        fail(f"{want!r} not in the mini device view's tables:\n{text}")
if "v6" in ids or "HIST" in ids or "BARS" in ids or ids.count("TEMP") != 1 or "LEVEL" not in ids or \
        "TANKS" not in ids:
    fail(f"the mini device view's controls: {ids}")
if len(warnings) != 2 or not any("2 mini device views; the first, MDV1" in w for w in warnings) or \
        not any("CHRT BARS: the app doesn't show a CHRT on a mini device view" in w for w in warnings):
    fail(f"the mini device view's warnings: {warnings}")
compile_c(text, "a mini device view")
text, warnings = gen.generate(mini_layout, "mini.c64", TYPES)
if ".mini = false" not in text or "MDV1" in text or "BARS" in text or "TANKS" in text or warnings:
    fail(f"the device views with a mini device view in the layout: {warnings}\n{text}")
try:
    gen.generate({"DVVW": [{"controlID": "v7"}]}, "none.c64", TYPES, mini=True)
    fail("CONFIG_DASHIO_DISPLAY_MINI took a layout with no mini device view")
except gen.LayoutError as e:
    if "no mini device view" not in str(e):
        fail(f"the error for no mini device view: {e}")
print("ok   a mini device view")

text, warnings = gen.generate({}, "empty", TYPES)
compile_c(text, "no layout")
print("ok   no layout")

# The screen the icons are sized for, as dashio_display_view.c lays it out
import dashio_display_geom as geom  # noqa: E402

screen = geom.Screen(800, 480)
screen.place_views(3)
if (screen.view_w, screen.view_h) != (396, 452):
    fail(f"800x480 landscape: a column of {screen.view_w}x{screen.view_h}, not two of 396x452")
screen.place_views(1)
if screen.view_w != 796:
    fail(f"800x480 with one view: {screen.view_w} wide, not 796")
screen = geom.Screen(800, 480, rotation=90, pixel_aspect=1081)
screen.place_views(3)
if (screen.width, screen.view_w, screen.view_h) != (480, 476, 772):
    fail(f"800x480 turned 90: {screen.width} wide, a view of {screen.view_w}x{screen.view_h}")
if screen.round_area(400, 300, 20) != (400, 300 * 1000 // 925, 20):
    fail(f"800x480 turned 90, pixel aspect 1081: a round area of {screen.round_area(400, 300, 20)}")
screen = geom.Screen(800, 480, pixel_aspect=1081, views_across=1)
screen.place_views(3)
if screen.view_w != 796 or screen.round_area(400, 300, 20) != (432, 300, 20):
    fail(f"800x480, one across, pixel aspect 1081: {screen.view_w}, {screen.round_area(400, 300, 20)}")
print("ok   the screen's columns, turned, and round areas")

# Every sample's and test's layouts
for layout_dir in sorted(p.parent for p in REPO.glob("*/*/config_1.c64")):
    paths = [str(p) for p in layout_dir.glob("config_*.c64")]
    for columns in (1, 2, 3):
        path = gen.choose_layout(paths, columns)
        text, warnings = gen.generate(gen.decode_dashio_config(path), Path(path).name, TYPES)
        if warnings:
            fail(f"{path}: {warnings}")
        compile_c(text, path)
    print(f"ok   {layout_dir.relative_to(REPO)}")
print("All passed")
