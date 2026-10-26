"""
How zephyr-dashio works: a Manim animation of a knob turned in the Dash app, from the app through
the library to your handler, and the reply back out to every connected app.

Render (see README.md in this directory):

    manim -qh how_it_works.py HowItWorks
"""

import numpy as np
from manim import (
    DOWN,
    LEFT,
    RIGHT,
    UP,
    DEGREES,
    PI,
    AnimationGroup,
    Arc,
    Circle,
    Create,
    DashedVMobject,
    Dot,
    FadeIn,
    FadeOut,
    Indicate,
    Line,
    MoveAlongPath,
    RoundedRectangle,
    Scene,
    Text,
    Transform,
    ValueTracker,
    VGroup,
    VMobject,
    always_redraw,
    config,
    linear,
)

BG = "#0f172a"
FG = "#e2e8f0"
MUTED = "#64748b"
PANEL = "#1e293b"
LIB = "#60a5fa"
APP = "#4ade80"
MSG = "#fbbf24"
EVT = "#f472b6"
SANS = "Helvetica Neue"
MONO = "Menlo"

config.background_color = BG

# Layout of the frame (x from -7.1 to 7.1, y from -4 to 4)
P1 = np.array([-6.05, 1.25, 0])  # Dash app nearby, over BLE
P2 = np.array([-6.05, -2.35, 0])  # Dash app anywhere, through the Dash server
CLOUD = np.array([-4.3, -2.35, 0])
TRANSPORT_X = -2.35
TRANSPORT_Y = {"BLE": 1.0, "TCP": 0.0, "MQTT": -1.0}
RX_Y, TX_Y = 2.0, -2.0
COL = [0.25, 2.75, 5.5]  # parser / DCM / app; zbus / net_buf / app


def pt(x, y):
    return np.array([x, y, 0.0])


def polyline(*points, color=MUTED, opacity=0.6, width=2):
    line = VMobject(stroke_color=color, stroke_width=width, stroke_opacity=opacity)
    line.set_points_as_corners([pt(*p) if len(p) == 2 else p for p in points])
    return line


def label(text, size=20, color=FG, mono=False):
    return Text(text, font=MONO if mono else SANS, font_size=size, color=color, line_spacing=0.7)


def box(text, center, width, height=0.75, color=LIB, size=18, mono=False):
    rect = RoundedRectangle(
        corner_radius=0.12,
        width=width,
        height=height,
        stroke_color=color,
        stroke_width=2,
        fill_color=color,
        fill_opacity=0.12,
    ).move_to(center)
    txt = label(text, size, mono=mono)
    if txt.width > width - 0.2:
        txt.scale_to_fit_width(width - 0.2)
    return VGroup(rect, txt.move_to(rect))


def phone(center, width, height, title, caption):
    body = RoundedRectangle(
        corner_radius=0.22,
        width=width,
        height=height,
        stroke_color=FG,
        stroke_width=2.5,
        fill_color="#111827",
        fill_opacity=1,
    ).move_to(center)
    notch = RoundedRectangle(
        corner_radius=0.03, width=width * 0.3, height=0.06, stroke_width=0, fill_color=MUTED,
        fill_opacity=1,
    ).move_to(body.get_top() + DOWN * 0.13)
    head = label(title, 13, MUTED).move_to(body.get_top() + DOWN * 0.38)
    cap = label(caption, 15, MUTED).next_to(body, UP, buff=0.1)
    return VGroup(body, notch, head, cap)


def knob(tracker, center, r):
    base = Circle(radius=r, stroke_color=MUTED, stroke_width=2, fill_color=PANEL, fill_opacity=1)
    base.move_to(center)
    track = Arc(radius=r * 1.3, start_angle=225 * DEGREES, angle=-270 * DEGREES,
                stroke_color=MUTED, stroke_width=3, arc_center=center)

    def value_arc():
        v = max(tracker.get_value(), 0.2)
        return Arc(radius=r * 1.3, start_angle=225 * DEGREES, angle=-2.7 * v * DEGREES,
                   stroke_color=MSG, stroke_width=4, arc_center=center)

    def pointer():
        a = (225 - 2.7 * tracker.get_value()) * DEGREES
        return Line(center, center + r * 0.8 * np.array([np.cos(a), np.sin(a), 0]),
                    stroke_color=FG, stroke_width=3)

    def value():
        return label(f"{tracker.get_value():.0f}", 13).move_to(center + DOWN * (r * 1.3 + 0.12))

    return VGroup(track, always_redraw(value_arc), base, always_redraw(pointer),
                  always_redraw(value))


def dial(tracker, center, r):
    track = Arc(radius=r, start_angle=PI, angle=-PI, stroke_color=MUTED, stroke_width=5,
                arc_center=center)

    def fill():
        v = max(tracker.get_value(), 0.2)
        return Arc(radius=r, start_angle=PI, angle=-PI * v / 100, stroke_color=APP,
                   stroke_width=5, arc_center=center)

    def needle():
        a = PI - PI * tracker.get_value() / 100
        return Line(center, center + r * 0.85 * np.array([np.cos(a), np.sin(a), 0]),
                    stroke_color=FG, stroke_width=2.5)

    def value():
        return label(f"{tracker.get_value():.0f}", 13).move_to(center + DOWN * 0.15)

    return VGroup(track, always_redraw(fill), always_redraw(needle), always_redraw(value))


def cloud(center):
    puffs = VGroup(*[
        Circle(radius=r, stroke_width=0, fill_color=MUTED, fill_opacity=0.55).move_to(center + off)
        for r, off in [(0.2, pt(-0.22, -0.05)), (0.26, pt(0.02, 0.07)), (0.19, pt(0.25, -0.05))]
    ])
    return VGroup(puffs, label("Dash server", 13, MUTED).next_to(puffs, DOWN, buff=0.08))


class HowItWorks(Scene):
    def construct(self):
        self.caption = None
        self.intro()
        self.build()
        self.layout_and_connect()
        self.receive()
        self.send()
        self.events()
        self.outro()

    # Helpers

    def say(self, text, wait=0.0):
        new = label(text, 21).move_to(pt(0, -3.65))
        if new.width > 13.6:
            new.scale_to_fit_width(13.6)
        anims = [FadeIn(new, shift=UP * 0.1)]
        if self.caption is not None:
            anims.append(FadeOut(self.caption))
        self.play(*anims, run_time=0.5)
        self.caption = new
        if wait:
            self.wait(wait)

    def packets(self, routes, run_time=1.2, color=MSG):
        """Moves a labelled dot along each (text, points) route, all together."""
        movers, anims = [], []
        for text, points in routes:
            path = polyline(*points)
            dot = Dot(radius=0.08, color=color).move_to(path.get_start())
            tag = label(text, 13, color, mono=True)
            tag.add_updater(lambda m, d=dot: m.next_to(d, UP, buff=0.06))
            tag.next_to(dot, UP, buff=0.06)
            self.add(dot, tag)
            movers += [dot, tag]
            anims.append(MoveAlongPath(dot, path, rate_func=linear))
        self.play(AnimationGroup(*anims), run_time=run_time)
        for m in movers:
            m.clear_updaters()
        self.remove(*movers)

    # Routes, as lists of points

    @staticmethod
    def rx_route(name):
        y = TRANSPORT_Y[name] + 0.12
        return [(-1.7, y), (-1.3, y), (-1.3, RX_Y), (COL[0] - 1.0, RX_Y)]

    @staticmethod
    def tx_route(name):
        y = TRANSPORT_Y[name] - 0.12
        return [(COL[0] - 1.0, TX_Y), (-1.05, TX_Y), (-1.05, y), (-1.7, y)]

    @staticmethod
    def app_route(name, inbound):
        if name == "BLE":
            pts = [(P1[0] + 0.85, 1.0), (-3.0, 1.0)]
        else:
            pts = [(P2[0] + 0.75, P2[1]), (CLOUD[0] - 0.45, CLOUD[1]),
                   (CLOUD[0] + 0.45, CLOUD[1]), (-3.0, -1.0)]
        return pts if inbound else pts[::-1]

    # Sections

    def intro(self):
        title = label("zephyr-dashio", 64)
        sub = label("How a Zephyr device talks to the Dash app", 28, MUTED)
        VGroup(title, sub).arrange(DOWN, buff=0.35)
        self.play(FadeIn(title, shift=UP * 0.2), FadeIn(sub), run_time=1.0)
        self.wait(1.5)
        self.play(FadeOut(title), FadeOut(sub), run_time=0.6)

    def build(self):
        # The apps
        self.k1, self.d1, self.d2 = ValueTracker(0), ValueTracker(0), ValueTracker(0)
        p1 = phone(P1, 1.7, 3.1, "BLE Controls", "Dash app, nearby")
        p2 = phone(P2, 1.5, 1.7, "BLE Controls", "Dash app, anywhere")
        self.p1_controls = VGroup(knob(self.k1, P1 + UP * 0.45, 0.33),
                                  dial(self.d1, P1 + DOWN * 0.85, 0.45))
        self.p2_controls = dial(self.d2, P2 + DOWN * 0.3, 0.38)
        server = cloud(CLOUD)

        # The device
        device = RoundedRectangle(corner_radius=0.2, width=10.35, height=6.5, stroke_color=FG,
                                  stroke_width=2, fill_color=PANEL, fill_opacity=0.35)
        device.move_to(pt(1.775, 0))
        device_title = label("Your board, running Zephyr", 20, FG).next_to(device, UP, buff=0.1)
        device_title.align_to(device, LEFT)
        lib = DashedVMobject(RoundedRectangle(corner_radius=0.15, width=7.3, height=5.85,
                                              stroke_color=LIB, stroke_width=1.5),
                             num_dashes=70).move_to(pt(0.4, -0.18))
        lib_title = label("zephyr-dashio", 17, LIB).move_to(pt(-2.15, 2.95))
        app = DashedVMobject(RoundedRectangle(corner_radius=0.15, width=2.6, height=5.85,
                                              stroke_color=APP, stroke_width=1.5),
                             num_dashes=40).move_to(pt(5.5, -0.18))
        app_title = label("your application", 17, APP).move_to(pt(5.5, 2.95))

        self.transports = {
            name: box(name, pt(TRANSPORT_X, y), 1.3, 0.55, color=LIB, size=18)
            for name, y in TRANSPORT_Y.items()
        }
        links = VGroup(
            polyline(*self.app_route("BLE", True), opacity=0.8),
            polyline(*self.app_route("MQTT", True), opacity=0.8),
        )

        self.play(FadeIn(device), FadeIn(device_title), run_time=0.6)
        self.play(FadeIn(p1), FadeIn(p2), FadeIn(server), run_time=0.6)
        self.play(*[FadeIn(t) for t in self.transports.values()], Create(links), run_time=0.8)
        self.say("The Dash app reaches the device over Bluetooth LE, TCP, or the Dash server "
                 "(MQTT over WiFi, or LTE).", wait=1.5)
        tcp = self.transports["TCP"]
        off = box("TCP off", tcp.get_center(), 1.3, 0.55, color=MUTED, size=18)
        self.play(Transform(tcp, off), run_time=0.6)
        self.play(tcp.animate.set_opacity(0.4), run_time=0.3)
        self.say("Transports are chosen in Kconfig and turned on and off at run time. "
                 "Here TCP is off.", wait=1.8)

        self.rx = box("dashio_rx_feed()\nparser", pt(COL[0], RX_Y), 2.0, mono=False)
        self.dcm = box("DCM work\nqueue", pt(COL[1], RX_Y), 1.9)
        self.handler = box("knob_handler()", pt(COL[2], RX_Y), 2.3, color=APP, mono=True)
        self.zbus = box("zbus\noutbound_chan", pt(COL[0], TX_Y), 2.0)
        self.netbuf = box("net_buf\ntx pool", pt(COL[1], TX_Y), 1.9)
        self.sender = box("dashio_send_dial()", pt(COL[2], TX_Y), 2.3, color=APP, mono=True)
        wires = VGroup(
            *[polyline(*self.rx_route(n), opacity=0.45) for n in ("BLE", "TCP", "MQTT")],
            *[polyline(*self.tx_route(n), opacity=0.45) for n in ("BLE", "TCP", "MQTT")],
            polyline((COL[0] + 1.0, RX_Y), (COL[1] - 0.95, RX_Y)),
            polyline((COL[1] + 0.95, RX_Y), (COL[2] - 1.15, RX_Y)),
            polyline((COL[2] - 1.15, TX_Y), (COL[1] + 0.95, TX_Y)),
            polyline((COL[1] - 0.95, TX_Y), (COL[0] + 1.0, TX_Y)),
        )
        self.play(Create(lib), FadeIn(lib_title), Create(app), FadeIn(app_title), run_time=0.8)
        self.play(*[FadeIn(b) for b in (self.rx, self.dcm, self.zbus, self.netbuf)],
                  FadeIn(wires), run_time=0.8)
        self.play(FadeIn(self.handler), FadeIn(self.sender), run_time=0.6)
        self.say("The library receives and sends. Your application declares controls and "
                 "handles their messages.", wait=2.0)

    def layout_and_connect(self):
        script = box("Dash app editor\nor layout.py", pt(0.3, 0), 1.7, 0.75, color=MUTED)
        c64 = box("config_1.c64", pt(2.7, 0), 1.7, 0.55, color=MUTED, mono=True)
        arrow = polyline((1.2, 0), (1.8, 0), color=FG, opacity=0.8)
        self.say("Design the layout in the Dash app and export it, or generate it with "
                 "python-dashio. Its config_1.c64 is built into the firmware.")
        self.play(FadeIn(script), run_time=0.5)
        self.play(Create(arrow), FadeIn(c64, shift=RIGHT * 0.2), run_time=0.7)
        self.wait(0.8)
        self.layout = box("layout", pt(COL[0], 0.15), 1.1, 0.42, color=LIB, size=14)
        self.play(FadeOut(script), FadeOut(arrow), Transform(c64, self.layout), run_time=0.8)

        self.say("On connecting, the app asks WHO, then the layout (CFG) if it hasn't got "
                 "this revision, then STATUS.")
        ble_in = self.app_route("BLE", True) + self.rx_route("BLE")[:] + [(COL[1] - 0.95, RX_Y)]
        down = [(COL[1], RX_Y - 0.38), (COL[1], TX_Y + 0.38)]
        out = [(COL[1] - 0.95, TX_Y)] + self.tx_route("BLE") + self.app_route("BLE", False)
        for ask, reply, then in (("WHO", "WHO, rev 2", None),
                                 ("CFG", "CFG: layout", "layout"),
                                 ("STATUS", "NAME, PKG", None)):
            self.packets([(ask, ble_in)], run_time=1.0)
            if then:
                self.play(Indicate(c64, color=MSG), run_time=0.5)
            self.packets([(reply, down)], run_time=0.4)
            self.packets([(reply, out)], run_time=1.0)
            if then:
                self.play(FadeIn(self.p1_controls), FadeIn(self.p2_controls), run_time=0.6)
        self.wait(0.6)

    def receive(self):
        self.say("Turn the knob, and the app sends the new value.")
        self.play(self.k1.animate.set_value(42), run_time=1.2)
        self.packets([("KNOB KNB 42", self.app_route("BLE", True) + self.rx_route("BLE"))],
                     run_time=1.6)

        self.say("dashio_rx_feed() frames and parses it, whichever transport it came by.")
        tokens = VGroup(*[box(t, pt(0, 0), w, 0.36, color=MSG, size=13, mono=True)
                          for t, w in (("KNOB", 0.7), ("KNB", 0.6), ("42", 0.45))])
        tokens.arrange(RIGHT, buff=0.08).move_to(pt(COL[0], RX_Y - 0.72))
        self.play(Indicate(self.rx, color=MSG), FadeIn(tokens, shift=DOWN * 0.1), run_time=0.8)
        self.wait(0.8)

        self.say("The connection manager's work queue finds the handler you defined for the "
                 "knob, and calls it.")
        self.packets([("KNB 42", [(COL[0] + 1.0, RX_Y), (COL[1] - 0.95, RX_Y)])], run_time=0.6)
        self.play(Indicate(self.dcm, color=MSG), FadeOut(tokens), run_time=0.6)
        self.packets([("KNB 42", [(COL[1] + 0.95, RX_Y), (COL[2] - 1.15, RX_Y)])], run_time=0.6)
        define = label('DASHIO_HANDLER_DEFINE(\n  KNOB, "KNB", knob_handler)', 11, APP, mono=True)
        define.scale_to_fit_width(2.3).move_to(pt(COL[2], RX_Y - 0.62))
        value = label("rx_float_value = 42", 13, APP, mono=True).move_to(pt(COL[2], RX_Y - 1.1))
        self.play(FadeIn(define), run_time=0.5)
        self.play(Indicate(self.handler, color=APP), FadeIn(value), run_time=0.8)
        self.wait(1.2)
        self.play(FadeOut(value), FadeOut(define), run_time=0.3)

    def send(self):
        self.say("Your handler calls dashio_send_dial(). If the dial changed, it goes in a "
                 "net_buf from a static pool.")
        self.packets([("DIAL 42", [(COL[2], RX_Y - 0.38), (COL[2], TX_Y + 0.38)])],
                     run_time=0.8, color=APP)
        self.packets([("DIAL 42", [(COL[2] - 1.15, TX_Y), (COL[1] + 0.95, TX_Y)])],
                     run_time=0.6, color=APP)
        ref = label("ref 1", 15, MSG, mono=True).move_to(pt(COL[1], TX_Y - 0.6))
        self.play(Indicate(self.netbuf, color=MSG), FadeIn(ref), run_time=0.7)
        self.wait(0.6)

        def set_ref(text):
            new = label(text, 15, MSG, mono=True).move_to(ref)
            return Transform(ref, new)

        self.say("It's published on zbus. Each transport that's on takes a reference: "
                 "TCP is off, so it doesn't.")
        self.packets([("DIAL 42", [(COL[1] - 0.95, TX_Y), (COL[0] + 1.0, TX_Y)])], run_time=0.6)
        self.play(Indicate(self.transports["BLE"], color=MSG),
                  Indicate(self.transports["MQTT"], color=MSG), set_ref("ref 3"), run_time=0.8)
        self.play(set_ref("ref 2"), run_time=0.5)
        self.wait(0.8)

        self.say("Each sends it from its own thread, and the buffer is freed after the "
                 "last one.")
        self.packets([("DIAL 42", self.tx_route("BLE")), ("DIAL 42", self.tx_route("MQTT"))],
                     run_time=0.9)
        self.packets([("DIAL 42", self.app_route("BLE", False))], run_time=0.8)
        self.play(self.d1.animate.set_value(42), set_ref("ref 1"), run_time=0.7)
        self.packets([("DIAL 42", self.app_route("MQTT", False))], run_time=1.0)
        self.play(self.d2.animate.set_value(42), set_ref("ref 0: freed"), run_time=0.7)
        self.wait(1.0)
        self.play(FadeOut(ref), run_time=0.4)

    def events(self):
        chan = box("zbus\napp_event_chan", pt(COL[1], 0.15), 1.9, color=EVT)
        listener = box("your listener", pt(COL[2], 0.15), 2.3, color=APP)
        wire = polyline((COL[1] + 0.95, 0.15), (COL[2] - 1.15, 0.15), opacity=0.45)
        self.say("Connections, the network, the clock and resets are events on zbus, for your "
                 "application.")
        self.play(FadeIn(chan), FadeIn(listener), FadeIn(wire), run_time=0.6)
        src = [(-1.7, -1.0), (-1.2, -1.0), (-1.2, -0.45), (COL[1], -0.45), (COL[1], -0.23)]
        for name in ("MQTT_CONNECTED", "CLOCK_SET"):
            self.packets([(name, src)], run_time=1.0, color=EVT)
            self.packets([(name, [(COL[1] + 0.95, 0.15), (COL[2] - 1.15, 0.15)])],
                         run_time=0.6, color=EVT)
            self.play(Indicate(listener, color=EVT), run_time=0.4)
        self.wait(0.6)

    def outro(self):
        self.say("No heap: every pool is static, and sized in Kconfig.", wait=2.0)
        self.play(*[FadeOut(m) for m in self.mobjects], run_time=0.8)
        end = VGroup(label("zephyr-dashio", 48),
                     label("github.com/dashio-connect/zephyr-dashio", 24, MUTED, mono=True))
        end.arrange(DOWN, buff=0.3)
        self.play(FadeIn(end), run_time=0.8)
        self.wait(2.0)
