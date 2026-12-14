# Copyright (c) 2026 DashIO Connect Ltd
#
# SPDX-License-Identifier: Apache-2.0

"""Turn an icon's SVG into an 8-bit alpha image, at build time, in plain Python.

It reads what the Dash app's icons use: path (every command, arcs included), rect, circle,
ellipse, line, polyline and polygon, in groups, with transforms, the style attribute and
presentation attributes, fill-rule, and strokes (width, caps, joins). Not gradients, clipping,
masks, text or images.

The app (SVGKit) recolours an icon by setting every shape's fill and stroke to the colour, so it
fills every shape, even one marked fill="none", strokes a shape only if it has a stroke, and
ignores opacity. app=True (the default) draws it that way; app=False as the SVG says, to check
against another renderer.

Shapes are filled by scanlines: 16 samples down each pixel, and exact coverage across it.
"""

import math
import re
import xml.etree.ElementTree as ET

SUBSAMPLES = 16  # Scanlines a pixel
TOLERANCE = 0.05  # Pixels: how far a curve's straight lines stray from it
MITER_LIMIT = 4.0
SAME = 1e-3  # Pixels: points closer are one, or a stroke's join takes a direction from noise

_SKIP = {"defs", "metadata", "namedview", "title", "desc", "clipPath", "mask", "linearGradient",
         "radialGradient", "pattern", "symbol", "style", "text", "image", "use"}
_INHERITED = ("fill", "fill-rule", "stroke", "stroke-width", "stroke-linecap", "stroke-linejoin",
              "stroke-miterlimit", "visibility")


# Affine transforms: (a, b, c, d, e, f), x' = a x + c y + e, y' = b x + d y + f

def _mul(m, n):
    a, b, c, d, e, f = m
    a2, b2, c2, d2, e2, f2 = n
    return (a * a2 + c * b2, b * a2 + d * b2, a * c2 + c * d2, b * c2 + d * d2,
            a * e2 + c * f2 + e, b * e2 + d * f2 + f)


def _apply(m, x, y):
    return (m[0] * x + m[2] * y + m[4], m[1] * x + m[3] * y + m[5])


IDENTITY = (1.0, 0.0, 0.0, 1.0, 0.0, 0.0)
_NUMBER = r"[-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?"


def parse_transform(text):
    m = IDENTITY
    for name, args in re.findall(r"([a-zA-Z]+)\s*\(([^)]*)\)", text or ""):
        v = [float(x) for x in re.findall(_NUMBER, args)]
        if name == "matrix" and len(v) == 6:
            t = tuple(v)
        elif name == "translate":
            t = (1, 0, 0, 1, v[0], v[1] if len(v) > 1 else 0)
        elif name == "scale":
            t = (v[0], 0, 0, v[1] if len(v) > 1 else v[0], 0, 0)
        elif name == "rotate":
            r = math.radians(v[0])
            t = (math.cos(r), math.sin(r), -math.sin(r), math.cos(r), 0, 0)
            if len(v) == 3:
                t = _mul(_mul((1, 0, 0, 1, v[1], v[2]), t), (1, 0, 0, 1, -v[1], -v[2]))
        elif name == "skewX":
            t = (1, 0, math.tan(math.radians(v[0])), 1, 0, 0)
        elif name == "skewY":
            t = (1, math.tan(math.radians(v[0])), 0, 1, 0, 0)
        else:
            raise ValueError(f"transform {name}")
        m = _mul(m, t)
    return m


def _style(el, parent):
    """The element's properties: its parent's inherited ones, then its attributes, then style"""
    s = {k: v for k, v in parent.items() if k in _INHERITED}
    for k in _INHERITED + ("display",):
        if el.get(k) is not None:
            s[k] = el.get(k).strip()
    for item in (el.get("style") or "").split(";"):
        if ":" in item:
            k, v = item.split(":", 1)
            s[k.strip()] = v.strip()
    return s


def _length(text, default=0.0):
    m = re.match(_NUMBER, (text or "").strip())
    return float(m.group(0)) if m else default


# Paths, as subpaths of points in pixels: (points, closed)

class _Path:
    def __init__(self, m, tol):
        self.m = m
        self.tol = tol
        self.subpaths = []
        self.points = None

    def move(self, x, y):
        self._end()
        self.points = [_apply(self.m, x, y)]

    def line(self, x, y):
        self.points.append(_apply(self.m, x, y))

    def curve(self, ctrl):
        """A Bézier curve from the current point through ctrl (user units)"""
        p = [self.points[-1]] + [_apply(self.m, x, y) for x, y in ctrl]
        x0, y0 = p[0]
        x1, y1 = p[-1]
        cl = math.hypot(x1 - x0, y1 - y0)
        dist = 0.0
        for x, y in p[1:-1]:
            if cl > 1e-9:
                d = abs((x1 - x0) * (y0 - y) - (x0 - x) * (y1 - y0)) / cl
            else:
                d = math.hypot(x - x0, y - y0)
            dist = max(dist, d)
        n = max(1, min(256, math.ceil(math.sqrt(dist / self.tol))))
        for i in range(1, n + 1):
            t = i / n
            if len(p) == 3:
                u = 1 - t
                pt = tuple(u * u * a + 2 * u * t * b + t * t * c for a, b, c in zip(*p))
            else:
                u = 1 - t
                pt = tuple(u ** 3 * a + 3 * u * u * t * b + 3 * u * t * t * c + t ** 3 * d
                           for a, b, c, d in zip(*p))
            self.points.append(pt)

    def arc_points(self, pts):
        self.points.extend(_apply(self.m, x, y) for x, y in pts)

    def close(self):
        if self.points:
            self.subpaths.append((self.points, True))
        self.points = None

    def _end(self):
        if self.points:
            self.subpaths.append((self.points, False))
        self.points = None

    def done(self):
        self._end()
        return self.subpaths


def _arc(x0, y0, rx, ry, phi, large, sweep, x, y, scale, tol):
    """Points along an SVG arc, after (x0, y0), ending at (x, y): the SVG spec's F.6.5"""
    if rx == 0 or ry == 0 or (x0 == x and y0 == y):
        return [(x, y)]
    rx, ry = abs(rx), abs(ry)
    cp, sp = math.cos(math.radians(phi)), math.sin(math.radians(phi))
    dx, dy = (x0 - x) / 2, (y0 - y) / 2
    x1 = cp * dx + sp * dy
    y1 = -sp * dx + cp * dy
    lam = (x1 * x1) / (rx * rx) + (y1 * y1) / (ry * ry)
    if lam > 1:
        rx, ry = rx * math.sqrt(lam), ry * math.sqrt(lam)
    num = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1
    den = rx * rx * y1 * y1 + ry * ry * x1 * x1
    co = math.sqrt(max(0.0, num / den)) if den else 0.0
    if large == sweep:
        co = -co
    cx1, cy1 = co * rx * y1 / ry, -co * ry * x1 / rx
    cx = cp * cx1 - sp * cy1 + (x0 + x) / 2
    cy = sp * cx1 + cp * cy1 + (y0 + y) / 2

    def angle(ux, uy, vx, vy):
        a = math.atan2(ux * vy - uy * vx, ux * vx + uy * vy)
        return a

    t1 = angle(1, 0, (x1 - cx1) / rx, (y1 - cy1) / ry)
    dt = angle((x1 - cx1) / rx, (y1 - cy1) / ry, (-x1 - cx1) / rx, (-y1 - cy1) / ry)
    if not sweep and dt > 0:
        dt -= 2 * math.pi
    elif sweep and dt < 0:
        dt += 2 * math.pi
    r = max(rx, ry) * scale
    step = 2 * math.acos(max(-1.0, 1 - tol / r)) if r > tol else math.pi / 2
    n = max(2, math.ceil(abs(dt) / max(step, 1e-3)))
    pts = []
    for i in range(1, n + 1):
        t = t1 + dt * i / n
        ex, ey = rx * math.cos(t), ry * math.sin(t)
        pts.append((cp * ex - sp * ey + cx, sp * ex + cp * ey + cy))
    pts[-1] = (x, y)
    return pts


def _path_d(d, path, scale, tol):
    tokens = re.findall(r"[MmLlHhVvCcSsQqTtAaZz]|" + _NUMBER, d)
    i = 0
    cmd = None
    cx = cy = sx = sy = 0.0
    last_ctrl = None  # The last curve's second control point, for S and T
    last_kind = None

    def number():
        nonlocal i
        v = float(tokens[i])
        i += 1
        return v

    def flag():
        # Flags may run into the next number ("a1 1 0 01.5 2")
        nonlocal i
        t = tokens[i]
        if t[0] in "01" and len(t) > 1:
            tokens[i] = t[1:]
            return int(t[0])
        i += 1
        return int(float(t))

    while i < len(tokens):
        if tokens[i].isalpha():
            cmd = tokens[i]
            i += 1
            if cmd in "Zz":
                path.close()
                cx, cy = sx, sy  # A command after starts here
                last_kind = None
                continue
        if cmd is None:
            raise ValueError("path data starts without a command")
        rel = cmd.islower()
        c = cmd.upper()
        if c != "M" and path.points is None:
            path.move(cx, cy)
        ox, oy = (cx, cy) if rel else (0.0, 0.0)
        if c == "M":
            cx, cy = ox + number(), oy + number()
            sx, sy = cx, cy
            path.move(cx, cy)
            cmd = "l" if rel else "L"
            last_kind = None
        elif c == "L":
            cx, cy = ox + number(), oy + number()
            path.line(cx, cy)
            last_kind = None
        elif c == "H":
            cx = ox + number()
            path.line(cx, cy)
            last_kind = None
        elif c == "V":
            cy = oy + number()
            path.line(cx, cy)
            last_kind = None
        elif c in "CS":
            if c == "C":
                c1 = (ox + number(), oy + number())
            else:
                c1 = ((2 * cx - last_ctrl[0], 2 * cy - last_ctrl[1]) if last_kind == "C"
                      else (cx, cy))
            c2 = (ox + number(), oy + number())
            cx, cy = ox + number(), oy + number()
            path.curve([c1, c2, (cx, cy)])
            last_ctrl, last_kind = c2, "C"
        elif c in "QT":
            if c == "Q":
                c1 = (ox + number(), oy + number())
            else:
                c1 = ((2 * cx - last_ctrl[0], 2 * cy - last_ctrl[1]) if last_kind == "Q"
                      else (cx, cy))
            cx, cy = ox + number(), oy + number()
            path.curve([c1, (cx, cy)])
            last_ctrl, last_kind = c1, "Q"
        elif c == "A":
            rx, ry, phi = number(), number(), number()
            large, sweep = flag(), flag()
            x, y = ox + number(), oy + number()
            path.arc_points(_arc(cx, cy, rx, ry, phi, large, sweep, x, y, scale, tol))
            cx, cy = x, y
            last_kind = None
        else:
            raise ValueError(f"path command {cmd}")
    return path


def _ellipse(path, cx, cy, rx, ry):
    path.move(cx + rx, cy)
    path.arc_points(_arc(cx + rx, cy, rx, ry, 0, 0, 1, cx - rx, cy, 1, 0.01) +
                    _arc(cx - rx, cy, rx, ry, 0, 0, 1, cx + rx, cy, 1, 0.01))
    path.close()


def _shape(el, tag, m, tol):
    """An element's subpaths, in pixels"""
    scale = math.sqrt(abs(m[0] * m[3] - m[1] * m[2]))
    path = _Path(m, tol)
    g = lambda k: _length(el.get(k))  # noqa: E731
    if tag == "path":
        _path_d(el.get("d") or "", path, scale, tol)
    elif tag == "rect":
        x, y, w, h = g("x"), g("y"), g("width"), g("height")
        rx, ry = el.get("rx"), el.get("ry")
        rx = _length(rx if rx is not None else ry)
        ry = _length(ry if ry is not None else el.get("rx"))
        rx, ry = min(rx, w / 2), min(ry, h / 2)
        if w <= 0 or h <= 0:
            return []
        if rx > 0 and ry > 0:
            d = (f"M{x + rx},{y}H{x + w - rx}A{rx},{ry} 0 0 1 {x + w},{y + ry}V{y + h - ry}"
                 f"A{rx},{ry} 0 0 1 {x + w - rx},{y + h}H{x + rx}A{rx},{ry} 0 0 1 {x},{y + h - ry}"
                 f"V{y + ry}A{rx},{ry} 0 0 1 {x + rx},{y}Z")
            _path_d(d, path, scale, tol)
        else:
            _path_d(f"M{x},{y}H{x + w}V{y + h}H{x}Z", path, scale, tol)
    elif tag == "circle":
        _ellipse(path, g("cx"), g("cy"), g("r"), g("r"))
    elif tag == "ellipse":
        _ellipse(path, g("cx"), g("cy"), g("rx"), g("ry"))
    elif tag == "line":
        path.move(g("x1"), g("y1"))
        path.line(g("x2"), g("y2"))
    elif tag in ("polyline", "polygon"):
        v = [float(n) for n in re.findall(_NUMBER, el.get("points") or "")]
        if len(v) >= 2:
            path.move(v[0], v[1])
            for k in range(2, len(v) - 1, 2):
                path.line(v[k], v[k + 1])
            if tag == "polygon":
                path.close()
    else:
        return []
    return path.done()


# Strokes, as polygons filled nonzero, each turned the same way so overlaps add up

def _positive(poly):
    area = sum(poly[k][0] * poly[k - 1][1] - poly[k - 1][0] * poly[k][1]
               for k in range(len(poly)))
    return poly if area >= 0 else poly[::-1]


def _circle(x, y, r, tol):
    n = max(8, math.ceil(math.pi / math.acos(max(-1.0, 1 - tol / r)))) if r > tol else 8
    return _positive([(x + r * math.cos(2 * math.pi * k / n), y + r * math.sin(2 * math.pi * k / n))
                      for k in range(n)])


def _stroke(subpaths, hw, cap, join, miter_limit, tol):
    polys = []
    for points, closed in subpaths:
        pts = [p for k, p in enumerate(points)
               if k == 0 or math.hypot(p[0] - points[k - 1][0], p[1] - points[k - 1][1]) > SAME]
        if closed and len(pts) > 1 and math.hypot(pts[0][0] - pts[-1][0],
                                                   pts[0][1] - pts[-1][1]) <= SAME:
            pts.pop()
        if len(pts) == 1:
            if cap == "round":
                polys.append(_circle(pts[0][0], pts[0][1], hw, tol))
            elif cap == "square":
                x, y = pts[0]
                polys.append(_positive([(x - hw, y - hw), (x + hw, y - hw), (x + hw, y + hw),
                                        (x - hw, y + hw)]))
            continue
        segs = list(zip(pts, pts[1:] + ([pts[0]] if closed else [])))
        dirs = []
        for (x0, y0), (x1, y1) in segs:
            ln = math.hypot(x1 - x0, y1 - y0)
            dirs.append(((x1 - x0) / ln, (y1 - y0) / ln))
        for k, ((x0, y0), (x1, y1)) in enumerate(segs):
            ux, uy = dirs[k]
            if not closed and cap == "square":
                if k == 0:
                    x0, y0 = x0 - ux * hw, y0 - uy * hw
                if k == len(segs) - 1:
                    x1, y1 = x1 + ux * hw, y1 + uy * hw
            nx, ny = -uy * hw, ux * hw
            polys.append(_positive([(x0 + nx, y0 + ny), (x1 + nx, y1 + ny),
                                    (x1 - nx, y1 - ny), (x0 - nx, y0 - ny)]))
        # Joins, at each point two segments meet
        for k in range(len(segs) if closed else len(segs) - 1):
            a, b = dirs[k], dirs[(k + 1) % len(segs)]
            vx, vy = segs[k][1]
            cross = a[0] * b[1] - a[1] * b[0]
            if abs(cross) < 1e-9 and a[0] * b[0] + a[1] * b[1] > 0:
                continue
            if join == "round":
                polys.append(_circle(vx, vy, hw, tol))
                continue
            s = -1 if cross > 0 else 1  # The outer side
            n1 = (-a[1] * hw * s, a[0] * hw * s)
            n2 = (-b[1] * hw * s, b[0] * hw * s)
            p1 = (vx + n1[0], vy + n1[1])
            p2 = (vx + n2[0], vy + n2[1])
            cos_t = max(-1.0, min(1.0, -(a[0] * b[0] + a[1] * b[1])))
            half = math.acos(cos_t) / 2  # Half the angle between the segments
            if join == "miter" and half > 1e-6 and 1 / math.sin(half) <= miter_limit:
                mx, my = n1[0] + n2[0], n1[1] + n2[1]
                ml = math.hypot(mx, my)
                length = hw / math.sin(half)
                tip = (vx + mx / ml * length, vy + my / ml * length)
                polys.append(_positive([(vx, vy), p1, tip, p2]))
            else:
                polys.append(_positive([(vx, vy), p1, p2]))
        if not closed and cap == "round":
            polys.append(_circle(pts[0][0], pts[0][1], hw, tol))
            polys.append(_circle(pts[-1][0], pts[-1][1], hw, tol))
    return polys


# Scanlines

class _Layer:
    """Polygons filled by a rule, their edges sorted by where they start"""

    def __init__(self, polys, evenodd):
        self.evenodd = evenodd
        edges = []
        for poly in polys:
            for k in range(len(poly)):
                (x0, y0), (x1, y1) = poly[k - 1], poly[k]
                if y0 == y1:
                    continue
                w = 1 if y1 > y0 else -1
                if y0 > y1:
                    x0, y0, x1, y1 = x1, y1, x0, y0
                edges.append((y0, y1, x0, (x1 - x0) / (y1 - y0), w))
        edges.sort()
        self.edges = edges
        self.next = 0
        self.active = []

    def spans(self, y):
        while self.next < len(self.edges) and self.edges[self.next][0] <= y:
            self.active.append(self.edges[self.next])
            self.next += 1
        self.active = [e for e in self.active if e[1] > y]
        xs = sorted((x0 + (y - y0) * dx, w) for y0, y1, x0, dx, w in self.active if y0 <= y)
        out = []
        wind = 0
        for k, (x, w) in enumerate(xs):
            before = (wind & 1) if self.evenodd else wind != 0
            wind += w
            after = (wind & 1) if self.evenodd else wind != 0
            if not before and after:
                start = x
            elif before and not after:
                out.append((start, x))
        return out


def _union(spans):
    spans.sort()
    out = []
    for a, b in spans:
        if out and a <= out[-1][1]:
            out[-1] = (out[-1][0], max(out[-1][1], b))
        else:
            out.append((a, b))
    return out


def _fill(layers, width, height):
    cov = [0.0] * (width * height)
    w = 1.0 / SUBSAMPLES
    for sy in range(height * SUBSAMPLES):
        y = (sy + 0.5) / SUBSAMPLES
        spans = []
        for layer in layers:
            spans.extend(layer.spans(y))
        row = (sy // SUBSAMPLES) * width
        for a, b in _union(spans):
            a, b = max(a, 0.0), min(b, float(width))
            if b <= a:
                continue
            ia, ib = int(a), int(b)
            if ia == ib:
                cov[row + ia] += (b - a) * w
                continue
            cov[row + ia] += (ia + 1 - a) * w
            for x in range(ia + 1, ib):
                cov[row + x] += w
            if ib < width:
                cov[row + ib] += (b - ib) * w
    return bytes(min(255, int(c * 255 + 0.5)) for c in cov)


def rasterise(svg, size, app=True):
    """The SVG file's image, size pixels square, as bytes of alpha, a row at a time"""
    root = ET.parse(svg).getroot()
    vb = [float(v) for v in re.findall(_NUMBER, root.get("viewBox") or "")]
    if len(vb) == 4:
        vx, vy, vw, vh = vb
    else:
        vx, vy = 0.0, 0.0
        vw, vh = _length(root.get("width"), 44), _length(root.get("height"), 44)
    s = min(size / vw, size / vh)  # preserveAspectRatio xMidYMid meet
    m = (s, 0, 0, s, (size - vw * s) / 2 - vx * s, (size - vh * s) / 2 - vy * s)
    layers = []

    def walk(el, m, parent):
        tag = el.tag.split("}")[-1]
        if tag in _SKIP or not isinstance(el.tag, str):
            return
        st = _style(el, parent)
        if st.get("display") == "none" or st.get("visibility") in ("hidden", "collapse"):
            return
        m = _mul(m, parse_transform(el.get("transform")))
        if tag in ("svg", "g", "a", "switch"):
            for child in el:
                walk(child, m, st)
            return
        subpaths = _shape(el, tag, m, TOLERANCE)
        if not subpaths:
            return
        if app or st.get("fill", "black") != "none":
            closed = [(p, True) for p, _ in subpaths if len(p) > 2]
            layers.append(_Layer([p for p, _ in closed], st.get("fill-rule") == "evenodd"))
        stroke = st.get("stroke", "none")
        sw = _length(st.get("stroke-width"), 1.0)
        if stroke != "none" and sw > 0:
            # As SVGKit scales a stroke's width
            hw = math.hypot(m[0] * sw + m[2] * sw, m[1] * sw + m[3] * sw) / math.sqrt(2) / 2
            polys = _stroke(subpaths, hw, st.get("stroke-linecap", "butt"),
                            st.get("stroke-linejoin", "miter"),
                            _length(st.get("stroke-miterlimit"), MITER_LIMIT), TOLERANCE)
            layers.append(_Layer(polys, False))

    walk(root, m, {})
    return _fill(layers, size, size)
