# Copyright (c) 2026 DashIO Connect Ltd
# SPDX-License-Identifier: Apache-2.0
"""The Dash protocol over the serial connection, against the protocol test app (src/main.c).

Under Twister's pytest harness `dut` is the app's console; on native_sim the protocol is on a second
pty, whose path the console prints at start ("uart_1 connected to pseudotty: ..."). Against a
board, set DASHIO_PORT to its protocol port and run pytest on this file directly.
"""
import os
import re
import time

import pytest
import serial

QUIET = 0.3  # A reply has ended when nothing more arrives for this long


class DashLink:
    """The device's serial connection: send a message, collect the messages it sends back."""

    def __init__(self, port: serial.Serial):
        self.port = port
        self.device_id = None

    def send_raw(self, data: bytes):
        self.port.write(data)

    def replies(self, timeout: float = 2.0) -> list[list[str]]:
        """Messages received until the device goes quiet, each split into its fields."""
        data = b""
        end = time.time() + timeout
        last = time.time()
        while time.time() < end:
            chunk = self.port.read(4096)
            if chunk:
                data += chunk
                last = time.time()
            elif data and time.time() - last > QUIET:
                break
        return [line.split("\t") for line in data.decode().split("\n") if line]

    def ask(self, *fields: str, timeout: float = 2.0) -> list[list[str]]:
        """Send \t<device ID>\t<fields...>\n and return the replies."""
        self.send_raw(("\t" + "\t".join((self.device_id, *fields)) + "\n").encode())
        return self.replies(timeout)


def find(replies, *fields):
    """The first reply whose fields after the device ID start with these."""
    for reply in replies:
        if reply[2:2 + len(fields)] == list(fields):
            return reply
    return None


def value_of(replies, control, control_id):
    """A control's value from a reply, as a number (the library pads it: " 7.00")."""
    reply = find(replies, control, control_id)
    assert reply, f"no {control} {control_id} in {replies}"
    return float(reply[4])


def protocol_port(request) -> str:
    """DASHIO_PORT, or the pty native_sim's console names (through Twister's dut)."""
    if os.environ.get("DASHIO_PORT"):
        return os.environ["DASHIO_PORT"]
    dut = request.getfixturevalue("dut")
    lines = dut.readlines_until(regex="Protocol test app ready", timeout=20)
    return next(m.group(1) for line in lines
                if (m := re.search(r"uart_1 connected to pseudotty: (\S+)", line)))


@pytest.fixture(scope="module")
def dash(request) -> DashLink:
    link = DashLink(serial.Serial(protocol_port(request), timeout=0.05))
    link.send_raw(b"\tWHO\n")
    who = link.replies()
    assert who and who[0][2] == "WHO", f"no WHO reply: {who}"
    link.device_id = who[0][1]
    return link


def test_who(dash):
    reply = find(dash.ask("WHO"), "WHO")
    assert reply == ["", dash.device_id, "WHO", "ProtoTest", "Protocol test", "1"]


def test_connect(dash):
    assert find(dash.ask("CONNECT"), "CONNECT")


def test_status_sends_name_then_view_states(dash):
    replies = dash.ask("STATUS")
    assert replies[0][2:] == ["NAME", "Protocol test"]
    pkg = "\t".join(find(replies, "PKG"))
    for state in ('KNOB\\tKNB\\t', 'SLDR\\tSLDR\\t', 'DIAL\\tDIAL\\t12.50', 'BTTN\\tBTN\\t',
                  'TEXT\\tTXT\\t', 'SLCTR\\tSLCT\\t'):
        assert state in pkg, f"{state} not in {pkg}"
    # Menu-only controls go with their Menu or ButtonGroup, not STATUS
    for menu_only in ("MSLDR", "GB1", "GB2"):
        assert f"\\t{menu_only}\\t" not in pkg


@pytest.mark.parametrize("control, control_id, value", [
    ("KNOB", "KNB", 42.5),
    ("SLDR", "SLDR", 17),
    ("SLDR", "MSLDR", 88.25),
    ("KNOB", "KNB", 7),
])
def test_value_round_trip(dash, control, control_id, value):
    assert value_of(dash.ask(control, control_id, str(value)), control, control_id) == value


def test_text_round_trip(dash):
    reply = find(dash.ask("TEXT", "TXT", "Over serial"), "TEXT", "TXT")
    assert reply and reply[4] == "Over serial"


def test_selector_round_trip(dash):
    assert find(dash.ask("SLCTR", "SLCT", "2"), "SLCTR", "SLCT", "2")


def test_button_toggles(dash):
    first = find(dash.ask("BTTN", "BTN"), "BTTN", "BTN")
    second = find(dash.ask("BTTN", "BTN"), "BTTN", "BTN")
    assert first and second and {first[4], second[4]} == {"ON", "OFF"}


def test_menu_sends_its_controls(dash):
    pkg = "\t".join(find(dash.ask("MENU", "MENU1"), "PKG"))
    assert "SLDR\\tMSLDR\\t" in pkg


def test_button_group_sends_its_buttons(dash):
    find(dash.ask("BTTN", "GB2"), "BTTN", "GB2", "ON")
    pkg = "\t".join(find(dash.ask("BTGP", "BTGP"), "PKG"))
    assert "BTTN\\tGB1\\tOFF" in pkg and "BTTN\\tGB2\\tON" in pkg


def test_name_set_and_restored(dash):
    assert find(dash.ask("NAME", "Bench rig"), "NAME", "Bench rig")
    assert find(dash.ask("WHO"), "WHO")[4] == "Bench rig"
    dash.ask("NAME", "?")  # The default name again
    assert find(dash.ask("WHO"), "WHO")[4] == "Protocol test"


def test_message_split_across_writes(dash):
    message = f"\t{dash.device_id}\tKNOB\tKNB\t7\n".encode()
    for i in range(len(message)):
        dash.send_raw(message[i:i + 1])
        time.sleep(0.005)
    assert value_of(dash.replies(), "KNOB", "KNB") == 7


def test_several_messages_in_one_write(dash):
    dash.send_raw(f"\t{dash.device_id}\tKNOB\tKNB\t1\n\t{dash.device_id}\tSLDR\tSLDR\t2\n".encode())
    replies = dash.replies()
    assert value_of(replies, "KNOB", "KNB") == 1 and value_of(replies, "SLDR", "SLDR") == 2


@pytest.mark.parametrize("bad", [
    "\t{id}\tKNOB\n",                 # Too few fields
    "\t{id}\tNOSUCHCONTROL\tX\t1\n",  # Unknown control
    "\t{id}\tKNOB\tKNB\tnot-a-number\n",
    "garbage without tabs\n",
])
def test_bad_message_is_dropped_and_the_next_one_works(dash, bad):
    dash.send_raw(bad.format(id=dash.device_id).encode())
    assert find(dash.ask("WHO"), "WHO")
