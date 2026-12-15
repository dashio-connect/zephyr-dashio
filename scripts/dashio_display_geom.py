# Copyright (c) 2026 DashIO Connect Ltd
#
# SPDX-License-Identifier: Apache-2.0

"""The screen's geometry, worked out as src/dash_display works it out when drawing, so the build
makes each icon at the size the screen draws it.

Keep in step with the C: show_control() and show_control_at() in dashio_display_view.c (where a
control's area is) and tappable_draw() in dashio_display_widgets.c (how big a Button's, Menu's or
ButtonGroup's icon is). The C works in float, so this rounds to single precision where it does.
An icon the screen draws at a size the build didn't make is scaled from the nearest.
"""

import struct

HEADER_HEIGHT = 24  # dashio_display_view.c
VIEW_PAD = 2
VIEW_POINTS = 390.0
MINI_POINTS = 360.0  # A mini device view: a square this many points across, title included
MINI_TITLE = 44.0  # ...its title bar
CONTROL_SPACE = 6.0
BORDER_WIDTH = 2.0
TITLE_EXTRA = 4.2
RATIO_ONE = 10000

BORDER_PT = 2.0  # dashio_display_widgets.c
TAP_HL_RATIO = 0.8
TAP_HL_RATIO_W = 0.9
TAP_ICON_SPACE = 0.8
TAP_ICON_ALONE = 0.9
TAP_ICON_WIDE = 0.8
TAP_MIN_FONT = 8.0

POP_SIDE = 16.0  # dashio_display_view.c: a Menu's or ButtonGroup's pop-up
POP_MAX_W = 500.0
POP_BORDER = 2.0
POP_CELL = 80.0
ROW_HALF = 4.0  # dashio_display_rows.c
ROW_STD = 8.0
ROW_TEXT = 17.0 * 1.2  # ROW_FONT * ROW_LINE, in float
ROW_ICON = 28.0
TG_BUTTON = 26.0  # dashio_display_time_graph.c: a Time Graph's toolbar icons
DIR_SPACE = 0.92  # dashio_display_widgets.c: a Direction
DIR_POINTER = 9.0
DIR_POINTER_GAP = 1.1


def f32(x):
    """x rounded to single precision, as a C float holds it"""
    return struct.unpack("f", struct.pack("f", x))[0]


def mul(a, b):
    return f32(f32(a) * f32(b))


def add(a, b):
    return f32(f32(a) + f32(b))


def sub(a, b):
    return f32(f32(a) - f32(b))


def div(a, b):
    return f32(f32(a) / f32(b))


def px(pt, points):
    """(int32_t)(points * pt + 0.5f)"""
    return int(add(mul(points, pt), 0.5))


class Screen:
    """A width by height screen, upright as LVGL draws it"""

    def __init__(self, width, height, mini=False):
        self.width = width
        if mini:
            # The mini device view filling the screen: its title bar, then its controls
            title = int(add(mul(float(height), div(MINI_TITLE, MINI_POINTS)), 0.5))
            self.view_w = width
            self.view_h = height - title
            self.pt = div(float(min(width, height)), MINI_POINTS)
        else:
            self.view_w = width - 2 * VIEW_PAD  # The view area's content
            self.view_h = height - HEADER_HEIGHT - 2 * VIEW_PAD
            self.pt = div(float(self.view_w), VIEW_POINTS)

    def area(self, x, y, w, h, title_font, has_title):
        """A control's area (width, height) and its title box's height, from its place in the
        view in RATIO_ONE parts"""
        fw = max(w * self.view_w // RATIO_ONE, 8)
        fh = max(h * self.view_h // RATIO_ONE, 8)
        inset = px(self.pt, f32(CONTROL_SPACE / 2 + BORDER_WIDTH))
        th = px(self.pt, add(float(title_font), TITLE_EXTRA)) if has_title else 0
        return max(fw - 2 * inset, 4), max(fh - 2 * inset - th, 4), th

    def tap_icon_size(self, area_w, area_h, th, title_font, highlight, text, offset):
        """The size a Button's, Menu's or ButtonGroup's icon is drawn at, in pixels: offset is
        whether the text moves aside for it (any icon but Dot)"""
        pt = self.pt
        max_w, max_h = float(area_w), float(area_h)
        bw_pt = mul(BORDER_PT, pt)
        two_bw = mul(2.0, bw_pt)
        frame_w = add(max_w, two_bw)
        frame_h = add(add(max_h, two_bw), float(th))
        narrow = frame_w < mul(2.0, frame_h)
        ratio = TAP_HL_RATIO if highlight else 1.0
        ratio_w = TAP_HL_RATIO_W if highlight else 1.0
        square = mul(min(max_w, max_h), TAP_ICON_SPACE)
        if narrow:
            label_h = 0.0
            if text.strip(" ") and offset:
                label_h = max(min(mul(float(title_font), pt), div(max_h, 5.0)),
                              mul(TAP_MIN_FONT, pt))
            size = mul(square, ratio)
            size = mul(size, TAP_ICON_ALONE) if label_h == 0 else sub(size, label_h)
        else:
            size = mul(mul(square, ratio_w), TAP_ICON_WIDE)
        return int(add(size, 0.5)) if size > 0 else 0

    def row_icon_size(self):
        """A pop-up row's icon, in pixels"""
        return px(self.pt, ROW_ICON)

    def cell_icon_size(self, text):
        """A ButtonGroup's grid cell's icon, in pixels: with text, its label is below it"""
        pt = self.pt
        w = min(self.width - px(pt, POP_SIDE), px(pt, POP_MAX_W)) - 2 * max(px(pt, POP_BORDER), 1)
        cell = w // max(w // px(pt, POP_CELL), 1)
        half = px(pt, ROW_HALF)
        size = cell - 3 * half - px(pt, ROW_STD)
        if text:
            size -= px(pt, f32(ROW_TEXT)) + half
        return max(size, 0)

    def time_graph_icon_size(self):
        """A Time Graph's toolbar icon, in pixels"""
        return px(self.pt, TG_BUTTON)

    def direction_icon_sizes(self, area_w, area_h, th):
        """A Direction's pointer and Port/Starboard bow, in pixels, as dashio_display_widgets.c's
        rose_of() and dir_draw() work them out"""
        size = min(mul(float(area_w), DIR_SPACE),
                   sub(mul(float(area_h + th), DIR_SPACE), float(th)))
        across = add(add(DIR_POINTER, DIR_POINTER_GAP), 1.0)
        r = div(div(mul(size, DIR_POINTER), across), 2.0)
        pointer = div(mul(r, 2.0), DIR_POINTER)
        return int(add(pointer, 0.5)), int(add(r, 0.5))
