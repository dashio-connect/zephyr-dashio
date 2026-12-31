# Copyright (c) 2026 DashIO Connect Ltd
# SPDX-License-Identifier: Apache-2.0
"""The Dash protocol over the serial connection, against the protocol test app (src/main.c).

Under Twister's pytest harness `dut` is the app's console; on native_sim the protocol is on a second
pty, whose path the console prints at start ("uart_1 connected to pseudotty: ..."). Against a
board, set DASHIO_PORT to its protocol port and run pytest on this file directly.
"""
import base64
import json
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
    """A control's value from a reply, as a number."""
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


def fnv1a(text: str) -> str:
    """The 64-bit FNV-1a hash, as 16 hex digits, as the device and the Dash app compute it."""
    h = 0xCBF29CE484222325
    for b in text.encode():
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


def layout_c64(columns: int = 1):
    """A layout file (config_<columns>.c64), as the C64 text the device keeps."""
    source = open(os.path.join(os.path.dirname(__file__), "..", f"config_{columns}.c64")).read()
    return "".join(re.findall(r'"([^"]*)"', source))


def download_layout(dash, columns: int) -> str:
    """DATA CFG GET, chunk by chunk: the layout the device gives an app with that many columns."""
    chunks = []
    chunk_count = 1
    while len(chunks) < chunk_count:
        request = json.dumps({"chunkNum": len(chunks) + 1, "assetID": str(columns)})
        reply = find(dash.ask("DATA", "CFG", "GET", request), "DATA", "CFG", "GET")
        assert reply, f"no DATA CFG GET reply for chunk {len(chunks) + 1}"
        info, chunk = json.loads(reply[5]), reply[6]
        assert info["chunkNum"] == len(chunks) + 1
        assert info["hash"] == fnv1a(chunk)
        chunk_count = info["numChunks"]
        chunks.append(chunk)
    return "".join(chunks)


# The items in WHO's device setup ("ds"), by bit (src/dashio_device_setup.c)
SETUP_BITS = {
    0: "BLE", 1: "TCP", 2: "MQTT", 3: "WIFI", 4: "NAME", 5: "DASH", 6: "RST", 7: "FRST", 8: "CLK", 9: "OTA",
    10: "BBE", 11: "PLMN", 12: "APN", 13: "CONI", 14: "GNSS", 15: "FLMD", 16: "UPD", 17: "CRT", 18: "INS",
    19: "SAF", 20: "TSK", 21: "BUS",
}


def test_who(dash):
    """WHO's JSON. "lh": the 64-bit FNV-1a of the one layout's C64. With layouts for several column
    counts (the layouts scenario), three of them: for 1, 2 and 3 columns, the hash of the layout an
    app with that many downloads (dash#54). "ds": what the build has. "fw": this app's VERSION. No
    "sec": the serial connection has no handshake."""
    reply = find(dash.ask("WHO"), "WHO")
    assert reply[:5] == ["", dash.device_id, "WHO", "ProtoTest", "Protocol test"]
    assert len(reply) == 6, "the JSON is WHO's last field"
    who = json.loads(reply[5])
    assert set(who) == {"lh", "ds", "fw"}
    assert who["fw"] == "1.2.3+4"

    assert who["ds"].isdigit(), "no product type is set"
    setup = {name for bit, name in SETUP_BITS.items() if int(who["ds"]) >> bit & 1}
    if "MQTT" in setup:  # The certificates scenario (cert.conf)
        assert {"NAME", "CLK", "UPD", "TSK", "CRT", "SAF"} <= setup
        assert not setup & {"BLE", "TCP", "OTA", "BUS"}
    else:
        # OTA only in the firmware updates scenario (ota.conf): elsewhere the device refuses DATA OTA
        no_ota = find(ota_ask(dash, "REQUEST", {"action": "INFO"}), "DATA", "OTA", "ERR", "20")
        assert setup == {"NAME", "CLK", "UPD", "TSK"} | (set() if no_ota else {"OTA"})

    downloads = [download_layout(dash, columns) for columns in (1, 2, 3)]
    if len(set(downloads)) == 1:
        assert downloads[0] == layout_c64()
        assert who["lh"] == fnv1a(layout_c64())
    else:
        # config_1 and config_3: two columns get the nearest, config_1
        assert downloads == [layout_c64(1), layout_c64(1), layout_c64(3)]
        assert who["lh"] == ",".join(fnv1a(c64) for c64 in downloads)


def test_connect(dash):
    assert find(dash.ask("CONNECT"), "CONNECT")


def test_status_sends_name_then_view_states(dash):
    replies = dash.ask("STATUS")
    assert replies[0][2:] == ["NAME", "Protocol test"]
    pkg = "\t".join(find(replies, "PKG"))
    for state in ('KNOB\\tKNB\\t', 'SLDR\\tSLDR\\t', '"DIAL\\tDIAL\\t12.5"', 'BTTN\\tBTN\\t',
                  'TEXT\\tTXT\\t', 'SLCTR\\tSLCT\\t'):
        assert state in pkg, f"{state} not in {pkg}"
    # Menu-only controls go with their Menu or ButtonGroup, not STATUS
    for menu_only in ("MSLDR", "GB1", "GB2"):
        assert f"\\t{menu_only}\\t" not in pkg


@pytest.mark.parametrize("control, control_id, value", [
    ("KNOB", "KNB", "42.5"),
    ("SLDR", "SLDR", "17"),
    ("SLDR", "MSLDR", "88.25"),
    ("KNOB", "KNB", "7"),
    ("KNOB", "KNB", "0.75"),
    ("SLDR", "SLDR", "-0.5"),
    ("KNOB", "KNB", "123456"),
])
def test_value_round_trip(dash, control, control_id, value):
    # Sent as python-dashio's format_value() sends it: 5 significant digits, no padding
    reply = find(dash.ask(control, control_id, value), control, control_id)
    assert reply and reply[4] == f"{float(value):.5g}"


def test_text_round_trip(dash):
    reply = find(dash.ask("TEXT", "TXT", "Over serial"), "TEXT", "TXT")
    assert reply and reply[4] == "Over serial"


def test_selector_round_trip(dash):
    assert find(dash.ask("SLCTR", "SLCT", "2"), "SLCTR", "SLCT", "2")


def status_states(dash):
    """The states in STATUS's PKG, each as its fields without the device ID."""
    pkg = find(dash.ask("STATUS"), "PKG", "JAOS")
    assert pkg, "no PKG in the STATUS reply"
    return [state.split("\t") for state in json.loads(pkg[4])]


@pytest.mark.parametrize("position", ["1", "0", "2"])
def test_selector_position_keeps_its_options(dash, position):
    # The app selecting one gets the position alone back, as python-dashio sends it...
    reply = find(dash.ask("SLCTR", "SLCT", position), "SLCTR", "SLCT")
    assert reply and reply[4:] == [position]
    # ...but STATUS, as an app connecting later sees it, still has the options
    assert ["SLCTR", "SLCT", position, "Red", "Green", "Blue"] in status_states(dash)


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


def test_layout_download_in_chunks(dash):
    """DATA CFG GET: each chunk of the stored layout, with its hash; together, the layout."""
    assert download_layout(dash, 1) == layout_c64()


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


# DATA ERR 20 (DATA_NOT_SUPPORTED): a REQUEST or UPDATE the firmware doesn't support is
# answered, so the app doesn't wait for it. Nothing else is: ERR, STATUS, the server's SDU.

@pytest.mark.parametrize("kind, payload", [
    ("REQUEST", '{"action":"INFO"}'),
    ("UPDATE", '{"chunkNum":1}'),
])
def test_data_unknown_identifier_not_supported(dash, kind, payload):
    replies = dash.ask("DATA", "XYZ", kind, payload)
    assert replies == [["", dash.device_id, "DATA", "XYZ", "ERR", "20"]]


@pytest.mark.parametrize("fields", [
    ("XYZ", "ERR", "20"),
    ("XYZ", "STATUS", "SUCCESS"),
    ("XYZ", "ACK"),
    ("SDU", "REQUEST", '{"sessionID":1}'),
])
def test_data_not_supported_not_answered(dash, fields):
    assert dash.ask("DATA", *fields, timeout=1.0) == []


@pytest.mark.parametrize("identifier", ["CRT", "INS"])
def test_data_built_without_it_not_supported(dash, identifier):
    """CRT and INS answer INFO, or say this build doesn't have them"""
    replies = ask_paced(dash, "DATA", identifier, "REQUEST", '{"action":"INFO"}')
    assert (find(replies, "DATA", identifier, "REQUEST") or
            find(replies, "DATA", identifier, "ERR", "20")), replies


@pytest.mark.parametrize("identifier, payload", [
    ("TSK", '{"action":"NOSUCH"}'),
    ("OTA", '{"action":"NOSUCH","devType":"x"}'),  # Or not built: ERR 20 all the same
])
def test_data_unknown_action_not_supported(dash, identifier, payload):
    replies = ask_paced(dash, "DATA", identifier, "REQUEST", payload)
    assert find(replies, "DATA", identifier, "ERR", "20"), replies


# Certificates (CONFIG_DASHIO_CERT: the cert scenario). The test is the CA: it signs the device's
# request and sends the certificate back, as the Dash app does with the server's signature.

def ask_paced(dash, *fields, timeout=2.0):
    """A long message, paced like a 115200-baud UART: the serial connection's ring is 256 bytes."""
    data = ("\t" + "\t".join((dash.device_id, *fields)) + "\n").encode()
    for i in range(0, len(data), 64):
        dash.send_raw(data[i:i + 64])
        time.sleep(0.006)
    return dash.replies(timeout)


def crt_ask(dash, *fields, timeout=2.0):
    return ask_paced(dash, "DATA", "CRT", *fields, timeout=timeout)


def crt_reply(replies, kind):
    """A CRT reply: ["", <id>, "DATA", "CRT", <kind>, <payload 2>, <payload 3>]"""
    reply = find(replies, "DATA", "CRT", kind)
    assert reply, f"no CRT {kind} in {replies}"
    return reply


def crt_info(dash):
    import json
    return json.loads(crt_reply(crt_ask(dash, "REQUEST", '{"action":"INFO"}'), "REQUEST")[5])


@pytest.fixture(scope="module")
def ca():
    """A CA key and certificate, and a function that signs a request's key as a certificate"""
    x509 = pytest.importorskip("cryptography.x509")
    from cryptography.hazmat.primitives import hashes
    from cryptography.hazmat.primitives.asymmetric import ec
    from cryptography.x509.oid import NameOID
    import datetime

    key = ec.generate_private_key(ec.SECP256R1())
    name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "Test Device CA")])
    now = datetime.datetime.now(datetime.timezone.utc).replace(microsecond=0)
    cert = (x509.CertificateBuilder().subject_name(name).issuer_name(name)
            .public_key(key.public_key()).serial_number(1)
            .not_valid_before(now).not_valid_after(now + datetime.timedelta(days=3650))
            .sign(key, hashes.SHA256()))

    def sign(public_key, cn, serial):
        return (x509.CertificateBuilder()
                .subject_name(x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, cn)]))
                .issuer_name(name).public_key(public_key).serial_number(serial)
                .not_valid_before(now).not_valid_after(now + datetime.timedelta(days=5 * 365))
                .sign(key, hashes.SHA256()))

    return cert, sign


@pytest.fixture(scope="module")
def certs(dash):
    if not find(crt_ask(dash, "REQUEST", '{"action":"INFO"}'), "DATA", "CRT", "REQUEST"):
        pytest.skip("built without CONFIG_DASHIO_CERT")


def der_b64(cert):
    import base64
    from cryptography.hazmat.primitives.serialization import Encoding
    return base64.b64encode(cert.public_bytes(Encoding.DER)).decode()


def request_key(dash, new_key=False):
    """REQUEST CSR: the request, checked, and its public key"""
    import base64
    from cryptography import x509
    from cryptography.x509.oid import NameOID

    reply = crt_reply(crt_ask(dash, "REQUEST",
                              '{"action":"CSR","newKey":%s}' % ("true" if new_key else "false"),
                              timeout=5), "REQUEST")
    assert reply[5] == '{"action":"CSR","keyType":"EC-P256"}'
    csr = x509.load_der_x509_csr(base64.b64decode(reply[6]))
    assert csr.is_signature_valid
    assert csr.subject.get_attributes_for_oid(NameOID.COMMON_NAME)[0].value == \
        "d-" + dash.device_id
    return csr.public_key()


def test_crt_info(dash, certs):
    info = crt_info(dash)
    assert info["action"] == "INFO"
    assert info["state"] in ("PASSWORD", "PENDING", "CERT")
    assert info["keyTypes"] == ["EC-P256"]


def test_crt_request_and_update(dash, certs, ca):
    import secrets
    ca_cert, sign = ca
    was = crt_info(dash)["state"]
    serial = secrets.randbits(63)
    cert = sign(request_key(dash, new_key=True), "d-" + dash.device_id, serial)

    replies = crt_ask(dash, "UPDATE", '{"caCert":"%s"}' % der_b64(ca_cert), der_b64(cert))
    assert crt_reply(replies, "STATUS")[5] == "SUCCESS"
    info = crt_info(dash)
    assert info["state"] == ("PENDING" if was == "PASSWORD" else was)
    assert info["keyType"] == "EC-P256"
    assert info["serial"] == format(serial, "x")
    assert info["notAfter"] == int(cert.not_valid_after_utc.timestamp())
    assert info["lastError"] == 0


def test_crt_same_key_without_new_key(dash, certs):
    assert request_key(dash) == request_key(dash)


@pytest.mark.parametrize("cn", ["d-000000000000", "{id}", "d-{id}x"])
def test_crt_update_for_another_device(dash, certs, ca, cn):
    _, sign = ca
    cert = sign(request_key(dash), cn.format(id=dash.device_id), 2)
    assert crt_reply(crt_ask(dash, "UPDATE", "{}", der_b64(cert)), "ERR")[5] == "403"
    assert crt_info(dash)["lastError"] == 403


def test_crt_update_for_another_key(dash, certs, ca):
    from cryptography.hazmat.primitives.asymmetric import ec
    _, sign = ca
    other = ec.generate_private_key(ec.SECP256R1()).public_key()
    cert = sign(other, "d-" + dash.device_id, 3)
    assert crt_reply(crt_ask(dash, "UPDATE", "{}", der_b64(cert)), "ERR")[5] == "403"


@pytest.mark.parametrize("payload", ["not*base64", "MIIB", ""])
def test_crt_update_that_isnt_a_certificate(dash, certs, payload):
    assert crt_reply(crt_ask(dash, "UPDATE", "{}", payload), "ERR")[5] == "403"


def test_crt_unsupported_key_type(dash, certs):
    reply = crt_ask(dash, "REQUEST", '{"action":"CSR","keyType":"RSA-2048"}')
    assert crt_reply(reply, "ERR")[5] == "400"


def test_crt_unknown_action_not_supported(dash, certs):
    reply = crt_ask(dash, "REQUEST", '{"action":"NOSUCH"}')
    assert crt_reply(reply, "ERR")[5] == "20"


def test_crt_server_messages_only_from_the_server(dash, certs, ca):
    """SVR_CRT and ERR come from the Dash server; over serial they're ignored"""
    _, sign = ca
    before = crt_info(dash)
    cert = sign(request_key(dash), "d-" + dash.device_id, 4)
    assert crt_ask(dash, "SVR_CRT", "{}", der_b64(cert)) == []
    assert crt_ask(dash, "ERR", "410") == []
    assert crt_info(dash)["serial"] == before["serial"]


# Installations (CONFIG_DASHIO_INSTALLATION: the cert scenario). The device has no Dash server here,
# so the test app's CERTSTATE text control puts it in CERT, which an installation needs.

PREFIX = "inst-3f9a01c2b7de"


def ins_ask(dash, *fields, timeout=2.0):
    data = ("\t" + "\t".join((dash.device_id, "DATA", "INS", *fields)) + "\n").encode()
    for i in range(0, len(data), 64):
        dash.send_raw(data[i:i + 64])
        time.sleep(0.006)
    return dash.replies(timeout)


def ins_reply(replies, kind):
    """An INS reply: ["", <id>, "DATA", "INS", <kind>, <payload 2>]"""
    reply = find(replies, "DATA", "INS", kind)
    assert reply, f"no INS {kind} in {replies}"
    return reply


def ins_info(dash):
    import json
    return json.loads(ins_reply(ins_ask(dash, "REQUEST", '{"action":"INFO"}'), "REQUEST")[5])


@pytest.fixture(scope="module")
def installations(dash, certs):
    if not find(ins_ask(dash, "REQUEST", '{"action":"INFO"}'), "DATA", "INS", "REQUEST"):
        pytest.skip("built without CONFIG_DASHIO_INSTALLATION")


def test_ins_info_outside_an_installation(dash, installations):
    info = ins_info(dash)
    assert info["action"] == "INFO"
    assert info["role"] == ""
    assert info["status"] == ""
    assert "movingFrom" not in info and "lat" not in info


@pytest.mark.parametrize("payload", [
    '{"prefix":"inst-3F9A01C2B7DE","role":"pump-1"}',     # Uppercase
    '{"prefix":"inst-3f9a01c2b7d","role":"pump-1"}',      # 11 digits
    '{"prefix":"inst-3f9a01c2b7dex","role":"pump-1"}',
    '{"prefix":"craig","role":"pump-1"}',
    '{"prefix":"inst-3f9a01c2b7dg","role":"pump-1"}',     # Not hex
    '{"prefix":"inst-3f9a01c2b7de","role":""}',
    '{"prefix":"inst-3f9a01c2b7de"}',
    '{"prefix":"inst-3f9a01c2b7de","role":"pump 1"}',
    '{"prefix":"inst-3f9a01c2b7de","role":"' + "r" * 33 + '"}',
    '{"prefix":"inst-3f9a01c2b7de","role":"pump-1","lat":-36.8}',            # lat without lon
    '{"prefix":"inst-3f9a01c2b7de","role":"pump-1","lat":91,"lon":174.7}',
    '{"prefix":"inst-3f9a01c2b7de","role":"pump-1","lat":-36.8,"lon":181}',
    '{"prefix":"inst-3f9a01c2b7de","role":"pump-1","metadata":[1,2]}',
    '{"prefix":"inst-3f9a01c2b7de","role":"pump-1","metadata":{"n":"' + "x" * 520 + '"}}',
    'not json',
])
def test_ins_update_bad_value(dash, installations, payload):
    assert ins_reply(ins_ask(dash, "UPDATE", payload), "ERR")[5] == "421"


def test_ins_update_needs_cert(dash, installations):
    """Before CERT (the CRT tests leave the device in PENDING)"""
    reply = ins_ask(dash, "UPDATE", '{"prefix":"%s","role":"pump-1"}' % PREFIX)
    assert ins_reply(reply, "ERR")[5] == "420"
    assert ins_info(dash)["role"] == ""


def test_ins_update(dash, installations):
    dash.ask("TEXT", "CERTSTATE", "go", timeout=0.5)
    before = ins_info(dash)["prefix"]
    payload = ('{"prefix":"%s","role":"pump-1","lat":-36.8485,"lon":174.7633,'
               '"metadata":{"site":"North \\"A\\"","depth":[1,{"m":2}]}}' % PREFIX)
    assert ins_reply(ins_ask(dash, "UPDATE", payload), "STATUS")[5] == "SUCCESS"
    info = ins_info(dash)
    assert info["prefix"] == PREFIX
    assert info["role"] == "pump-1"
    assert info["lat"] == pytest.approx(-36.8485)
    assert info["lon"] == pytest.approx(174.7633)
    assert info["status"] == ""
    assert info["movingFrom"] == before  # Until the server answers under the new prefix


def test_ins_update_during_a_move(dash, installations):
    """While a move is unconfirmed, another keeps the confirmed prefix to go back to"""
    before = ins_info(dash)["movingFrom"]
    other = '{"prefix":"inst-a07c55e10b42","role":"pump-2"}'
    assert ins_reply(ins_ask(dash, "UPDATE", other), "STATUS")[5] == "SUCCESS"
    info = ins_info(dash)
    assert info["prefix"] == "inst-a07c55e10b42" and info["movingFrom"] == before
    back = '{"prefix":"%s","role":"pump-1"}' % PREFIX
    assert ins_reply(ins_ask(dash, "UPDATE", back), "STATUS")[5] == "SUCCESS"
    assert ins_info(dash)["movingFrom"] == before


def test_ins_update_same_installation(dash, installations):
    """A new role in the same installation, which the server hasn't confirmed yet: still a move"""
    before = ins_info(dash)["movingFrom"]
    payload = '{"prefix":"%s","role":"level"}' % PREFIX
    assert ins_reply(ins_ask(dash, "UPDATE", payload), "STATUS")[5] == "SUCCESS"
    info = ins_info(dash)
    assert info["prefix"] == PREFIX and info["role"] == "level"
    assert info["movingFrom"] == before and "lat" not in info


def test_ins_unknown_action_not_supported(dash, installations):
    assert ins_reply(ins_ask(dash, "REQUEST", '{"action":"NOSUCH"}'), "ERR")[5] == "20"


def test_ins_server_messages_only_from_the_server(dash, installations):
    """SVR_ROLE and SVR_MOVE come from the Dash server; over serial they're ignored"""
    assert ins_ask(dash, "SVR_ROLE", '{"status":"ASSIGNED","role":"level"}') == []
    assert ins_ask(dash, "SVR_MOVE",
                   '{"prefix":"inst-a07c55e10b42","role":"pump-2","moveID":"m-1"}') == []
    info = ins_info(dash)
    assert info["prefix"] == PREFIX and info["status"] == ""


def test_ins_new_dash_login_leaves_the_installation(dash, installations):
    dash.ask("DASHIO", "owner", "a-password", timeout=1.0)
    info = ins_info(dash)
    assert info["prefix"] == "owner"
    assert info["role"] == ""
    assert info["status"] == ""
    reply = ins_ask(dash, "UPDATE", '{"prefix":"%s","role":"pump-1"}' % PREFIX)
    assert ins_reply(reply, "ERR")[5] == "420"  # Back to PASSWORD


# ---------------- Firmware updates (DATA OTA) ----------------

OTA_IDS = {"devType": "ProtoTest", "manuID": "Test-Maker", "modelID": "Test-Model"}  # ota.conf


def ota_ask(dash, kind, info, *payload):
    return ask_paced(dash, "DATA", "OTA", kind, json.dumps(info), *payload)


@pytest.fixture
def ota(dash):
    """The device's INFO, asked as the Dash server does: with no devType. Skips without OTA."""
    replies = ota_ask(dash, "REQUEST", {"action": "INFO", "appID": "dash-server"})
    if find(replies, "DATA", "OTA", "ERR", "20"):
        pytest.skip("the build has no OTA (ota.conf)")
    reply = find(replies, "DATA", "OTA", "REQUEST")
    assert reply, f"no INFO in {replies}"
    yield json.loads(reply[5])
    ask_paced(dash, "DATA", "OTA", "CANCEL", timeout=0.5)


def test_ota_info_for_the_server(ota):
    assert (ota["appID"], ota["action"]) == ("dash-server", "INFO")
    assert (ota["fwVersion"], ota["manuID"], ota["modelID"]) == ("1.2.3+4", "Test-Maker", "Test-Model")


@pytest.mark.parametrize("change, error", [
    ({"devType": "Another"}, "11"),
    ({"manuID": "Another"}, "11"),
    ({"modelID": "Another"}, "11"),
    ({"devType": None}, "10"),
    ({"fwVersion": "1.2.3+4"}, "12"),  # The one it runs
    ({"fwVersion": "1.2.3+3"}, "12"),
])
@pytest.mark.parametrize("action", ["DASH", "UPD"])
def test_ota_refused(dash, ota, action, change, error):
    """An update that names a version: only for this type, manufacturer and model, and only newer"""
    request = {"action": action, "fwVersion": "2.0.0", "size": 2000, **OTA_IDS, **change}
    request = {key: value for key, value in request.items() if value is not None}
    replies = ota_ask(dash, "REQUEST", request)
    assert find(replies, "DATA", "OTA", "ERR", error), replies


@pytest.mark.parametrize("left_out", [(), ("manuID", "modelID")])
def test_ota_from_the_server_accepted(dash, ota, left_out):
    """For this device and newer: the update starts, at 0%, and waits for the server's first chunk.
    The app may leave the manufacturer and model out."""
    request = {"action": "DASH", "fwVersion": "2.0.0", "size": 2000, **OTA_IDS}
    replies = ota_ask(dash, "REQUEST", {k: v for k, v in request.items() if k not in left_out})
    assert find(replies, "DATA", "OTA", "STATUS", "0.0"), replies


def test_ota_info_during_an_update(dash, ota):
    """The server asking for INFO leaves an update from the app going"""
    request = {"action": "UPD", "fwVersion": "2.0.0", "size": 2000, **OTA_IDS}
    assert find(ota_ask(dash, "REQUEST", request), "DATA", "OTA", "REQUEST")
    assert find(ota_ask(dash, "REQUEST", {"action": "INFO"}), "DATA", "OTA", "REQUEST")
    chunk = bytes(range(256))
    # The hash is of the bytes, not the base64
    digest = 0xCBF29CE484222325
    for b in chunk:
        digest = ((digest ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    replies = ota_ask(dash, "UPDATE", {"chunkNum": 1, "hash": f"{digest:016x}"},
                      base64.b64encode(chunk).decode())
    reply = find(replies, "DATA", "OTA", "UPDATE")
    assert reply and json.loads(reply[5])["chunkNum"] == 2, replies


# ---------------- Tasks (DATA TSK) ----------------

def tsk_ask(dash, *fields, timeout=2.0):
    return ask_paced(dash, "DATA", "TSK", *fields, timeout=timeout)


def tsk_reply(replies, kind):
    reply = find(replies, "DATA", "TSK", kind)
    assert reply, f"no DATA TSK {kind} in {replies}"
    return reply


def tsk_upload(dash, *tasks, bad_hash_first=False):
    """REQUEST UPD and one UPDATE a task; the device's last reply (STATUS, or an ERR)"""
    reply = tsk_reply(tsk_ask(dash, "REQUEST", json.dumps({"action": "UPD", "numChunks": len(tasks)})),
                      "REQUEST" if tasks else "STATUS")
    if not tasks:
        return reply
    assert json.loads(reply[5]) == {"action": "UPD", "chunkSize": 1536}
    for n, task in enumerate(tasks, 1):
        text = json.dumps(task, separators=(",", ":"))
        info = {"chunkNum": n, "assetID": "TSK", "hash": fnv1a(text)}
        if bad_hash_first and n == 1:
            replies = tsk_ask(dash, "UPDATE", json.dumps({**info, "hash": "0" * 16}), text)
            assert json.loads(tsk_reply(replies, "UPDATE")[5]) == {"chunkNum": 1}  # Again
        replies = tsk_ask(dash, "UPDATE", json.dumps(info), text)
        if find(replies, "DATA", "TSK", "ERR"):
            return tsk_reply(replies, "ERR")
        if n < len(tasks):
            assert json.loads(tsk_reply(replies, "UPDATE")[5]) == {"chunkNum": n + 1}
    return tsk_reply(replies, "STATUS")


@pytest.fixture(scope="module")
def tasks(dash):
    yield
    tsk_upload(dash)  # Remove them


KNOB_OVER_50 = {  # KNB's value, from the device, on going over 50: the DIAL shows it
    "trigger": {"type": "KNOB", "id": "KNB"},
    "nodes": [{"op": "input"}, {"op": "gt", "in": [0], "p1": 50},
              {"op": "edge", "in": [1], "on": "rise"},
              {"op": "set", "in": [2, 0], "type": "DIAL", "id": "DIAL"}]}
BUTTON_PRESS = {  # BTN pressed in the app: call echo
    "trigger": {"type": "BTTN", "id": "BTN", "from": "app"},
    "nodes": [{"op": "const", "value": 1}, {"op": "source"},
              {"op": "call", "in": [0, 1], "name": "echo"}]}
DIAL_TO_TEXT = {  # The DIAL's state: the text box says so. A task's set mustn't run it.
    "trigger": {"type": "DIAL", "id": "DIAL"},
    "nodes": [{"op": "input"}, {"op": "format", "in": [0], "text": "dial {0}"},
              {"op": "set", "in": [1, 1], "type": "TEXT", "id": "TXT"}]}


def test_tsk_info(dash, tasks):
    info = json.loads(tsk_reply(tsk_ask(dash, "REQUEST", '{"action":"INFO"}'), "REQUEST")[5])
    assert info["action"] == "INFO" and info["chunkSize"] == 1536
    assert {"input", "median", "gate", "alarm", "call"} <= set(info["ops"])
    assert info["calls"] == ["echo"]
    assert info["types"] == ["CLOCK"] and "send" not in info["ops"]  # No tasks between devices
    assert info["maxClock"] == 8 and "tmr" in info["ops"]
    assert info["maxRuns"] == 16 and info["maxTraceText"] == 16


def tsk_request(dash, **fields):
    """A DATA TSK REQUEST's JSON reply, or its ERR's code as an int"""
    replies = tsk_ask(dash, "REQUEST", json.dumps(fields))
    err = find(replies, "DATA", "TSK", "ERR")
    return int(err[5]) if err else json.loads(tsk_reply(replies, "REQUEST")[5])


def test_tsk_runs_and_trace(dash, tasks):
    assert tsk_upload(dash, KNOB_OVER_50, BUTTON_PRESS)[5] == "SUCCESS"
    assert tsk_request(dash, action="RUNS")["runs"] == []  # New tasks: a new record
    assert tsk_request(dash, action="TRACE", task=1) == {"action": "TRACE", "task": 1, "values": []}
    dash.ask("BTTN", "BTN", timeout=0.5)
    runs = tsk_request(dash, action="RUNS")
    assert len(runs["runs"]) == 1, runs
    run = runs["runs"][0]
    assert {k: run[k] for k in ("task", "source", "msg", "hops", "out")} == {
        "task": 1, "source": "app", "msg": "BTTN", "hops": 0, "out": "1"}
    assert 0 <= runs["ms"] - run["ms"] < 2000
    trace = tsk_request(dash, action="TRACE", task=1)
    assert trace["values"] == [1, "app", None] and trace["ms"] == run["ms"]
    assert tsk_request(dash, action="TRACE", task=2) == 500  # No such task
    assert tsk_request(dash, action="TRACE") == 500
    dash.ask("TEXT", "TXT", "quiet")  # So the next echo is sent


def test_tsk_upload_and_get(dash, tasks):
    assert tsk_upload(dash, KNOB_OVER_50, BUTTON_PRESS, DIAL_TO_TEXT)[5] == "SUCCESS"
    got = tsk_reply(tsk_ask(dash, "GET", '{"chunkNum":2}'), "GET")
    meta = json.loads(got[5])
    assert meta["numChunks"] == 3 and meta["hash"] == fnv1a(got[6])
    assert json.loads(got[6]) == BUTTON_PRESS


def test_tsk_device_trigger_with_edge(dash, tasks):
    tsk_upload(dash, KNOB_OVER_50, BUTTON_PRESS, DIAL_TO_TEXT)
    dash.ask("KNOB", "KNB", "10")
    assert value_of(dash.ask("KNOB", "KNB", "60"), "DIAL", "DIAL") == 60
    assert not find(dash.ask("KNOB", "KNB", "70"), "DIAL", "DIAL")  # Still over: no edge
    dash.ask("KNOB", "KNB", "40")
    assert value_of(dash.ask("KNOB", "KNB", "80"), "DIAL", "DIAL") == 80


def test_tsk_set_runs_no_task(dash, tasks):
    tsk_upload(dash, KNOB_OVER_50, BUTTON_PRESS, DIAL_TO_TEXT)
    dash.ask("KNOB", "KNB", "10")
    replies = dash.ask("KNOB", "KNB", "61")
    assert value_of(replies, "DIAL", "DIAL") == 61
    assert not find(replies, "TEXT", "TXT"), "the DIAL's task ran from another task's set"


def test_tsk_app_button_press_calls(dash, tasks):
    tsk_upload(dash, KNOB_OVER_50, BUTTON_PRESS, DIAL_TO_TEXT)
    reply = find(dash.ask("BTTN", "BTN"), "TEXT", "TXT")
    assert reply and reply[4] == "echo 1 app"


def test_tsk_clk_every(dash, tasks):
    clk = {"trigger": {"type": "CLK", "id": "C1", "every": 1},
           "nodes": [{"op": "source"}, {"op": "call", "in": [0], "name": "echo"}]}
    assert tsk_upload(dash, clk)[5] == "SUCCESS"
    ticks = [r for r in dash.replies(timeout=3.5) if r[2:5] == ["TEXT", "TXT", "echo clk"]]
    assert len(ticks) >= 1  # Unchanged states aren't sent again: one, from the first tick
    tsk_upload(dash)
    dash.replies(timeout=1.5)
    dash.ask("TEXT", "TXT", "quiet")
    assert not [r for r in dash.replies(timeout=2.5) if r[2:4] == ["TEXT", "TXT"]]


@pytest.mark.parametrize("task, err", [
    ({"trigger": {"type": "KNOB", "id": "KNB"}, "nodes": [{"op": "abs", "in": [0]}]}, "502"),
    ({"trigger": {"type": "KNOB", "id": "KNB"}, "nodes": [{"op": "sqrt"}]}, "501"),
    ({"trigger": {"type": "TGRPH", "id": "T"}, "nodes": [{"op": "input"}]}, "506"),
    ({"trigger": {"type": "KNOB", "id": "KNB"},
      "nodes": [{"op": "input"}, {"op": "call", "in": [0], "name": "nope"}]}, "505"),
    ({"trigger": {"type": "KNOB"}, "nodes": [{"op": "input"}]}, "506"),
    ("not json", "500"),
])
def test_tsk_refused_keeps_the_old_tasks(dash, tasks, task, err):
    tsk_upload(dash, KNOB_OVER_50)
    reply = tsk_upload(dash, BUTTON_PRESS, task) if isinstance(task, dict) else None
    if reply is None:
        tsk_reply(tsk_ask(dash, "REQUEST", '{"action":"UPD","numChunks":1}'), "REQUEST")
        reply = tsk_reply(tsk_ask(dash, "UPDATE", json.dumps({"chunkNum": 1, "assetID": "TSK"}),
                                  task), "ERR")
    assert reply[4:] == ["ERR", err]
    got = tsk_reply(tsk_ask(dash, "GET", '{"chunkNum":1}'), "GET")
    assert json.loads(got[5])["numChunks"] == 1 and json.loads(got[6]) == KNOB_OVER_50


def test_tsk_duplicate_trigger(dash, tasks):
    assert tsk_upload(dash, KNOB_OVER_50, KNOB_OVER_50)[4:] == ["ERR", "504"]


def test_tsk_bad_hash_asks_again(dash, tasks):
    assert tsk_upload(dash, KNOB_OVER_50, bad_hash_first=True)[5] == "SUCCESS"


def test_tsk_update_out_of_order(dash, tasks):
    tsk_reply(tsk_ask(dash, "REQUEST", '{"action":"UPD","numChunks":2}'), "REQUEST")
    text = json.dumps(KNOB_OVER_50)
    reply = tsk_reply(tsk_ask(dash, "UPDATE", json.dumps({"chunkNum": 2}), text), "ERR")
    assert reply[5] == "14"


def test_tsk_remove_all(dash, tasks):
    tsk_upload(dash, KNOB_OVER_50)
    assert tsk_upload(dash)[5] == "SUCCESS"
    assert json.loads(tsk_reply(tsk_ask(dash, "GET", '{"chunkNum":1}'), "GET")[5])["numChunks"] == 0
    dash.ask("KNOB", "KNB", "10")
    assert not find(dash.ask("KNOB", "KNB", "90"), "DIAL", "DIAL")


# ---------------- The clock (TMR) ----------------

def tmr(dash, *fields, timeout=1.0):
    """A TMR message's replies: the fields of each after its TMR"""
    return [r[3:] for r in dash.ask("TMR", *fields, timeout=timeout) if r[2:3] == ["TMR"]]


@pytest.fixture
def clock(dash, tasks):
    yield
    for entry in tmr(dash):
        if entry[0] not in ("END", "TZ"):
            tmr(dash, "DEL", entry[0])
    tmr(dash, "TZ", "")
    tsk_upload(dash)


CLOCK_ECHO = {  # The clock's task: echo the entry that's due, and its kind
    "trigger": {"type": "CLK"},
    "nodes": [{"op": "input"}, {"op": "input", "field": 1}, {"op": "const", "value": 1},
              {"op": "call", "in": [2, 0, 1], "name": "echo"}]}
BUTTON_STARTS_OFF = {  # BTN pressed in the app: start OFF
    "trigger": {"type": "BTTN", "id": "BTN", "from": "app"},
    "nodes": [{"op": "const", "value": 1}, {"op": "tmr", "in": [0], "id": "OFF", "do": "start"}]}


def test_tmr_set_list_delete(dash, clock):
    assert tmr(dash) == [["END"]]
    assert tmr(dash, "SET", "WAKE", "AT", "06:30", "40123") == [["WAKE", "AT", "06:30", "01234"]]
    assert tmr(dash, "SET", "OFF", "INT", "120", "ONCE") == [["OFF", "INT", "120", "ONCE", "STOP", "0"]]
    beat = tmr(dash, "SET", "BEAT", "INT", "600", "REPEAT")
    assert beat[0][:4] == ["BEAT", "INT", "600", "REPEAT"] and beat[0][4] == "RUN"
    assert tmr(dash, "TZ", "NZST-12NZDT,M9.5.0,M4.1.0/3") == [["TZ", "NZST-12NZDT,M9.5.0,M4.1.0/3"]]
    listed = tmr(dash)
    assert [e[0] for e in listed] == ["BEAT", "OFF", "WAKE", "TZ", "END"]  # In order of ID
    assert tmr(dash, "SET", "WAKE", "AT", "07:15:30", "56") == [["WAKE", "AT", "07:15:30", "56"]]
    assert tmr(dash, "DEL", "BEAT") == [["DEL", "BEAT"]]
    assert [e[0] for e in tmr(dash)] == ["OFF", "WAKE", "TZ", "END"]


@pytest.mark.parametrize("fields, reason", [
    (("SET", "X", "AT", "6:30", "0"), "BAD"),
    (("SET", "X", "AT", "06:30", "7"), "BAD"),
    (("SET", "X", "INT", "0", "ONCE"), "BAD"),
    (("SET", "X", "INT", "86401", "ONCE"), "BAD"),
    (("SET", "X", "INT", "5", "TWICE"), "BAD"),
    (("SET", "END", "INT", "5", "ONCE"), "BAD"),
    (("SET", "TOOLONGID", "INT", "5", "ONCE"), "BAD"),
    (("SET", "X", "AT", "06:30"), "BAD"),
    (("TZ", "Pacific/Auckland"), "BAD"),
    (("DEL", "NONE"), "NOT_FOUND"),
    (("START", "NONE"), "NOT_FOUND"),
    (("NOSUCH",), "BAD"),
])
def test_tmr_refused(dash, clock, fields, reason):
    assert tmr(dash, *fields) == [["FAIL", reason]]


def test_tmr_full(dash, clock):
    for n in range(8):
        assert tmr(dash, "SET", f"E{n}", "INT", "60", "ONCE")[0][0] == f"E{n}"
    assert tmr(dash, "SET", "MORE", "INT", "60", "ONCE") == [["FAIL", "FULL"]]
    assert tmr(dash, "SET", "E0", "INT", "30", "ONCE")[0][:2] == ["E0", "INT"]  # A change fits


def test_tmr_once_runs_the_clock_task(dash, clock):
    assert tsk_upload(dash, CLOCK_ECHO)[5] == "SUCCESS"
    tmr(dash, "SET", "OFF", "INT", "1", "ONCE")
    assert not find(dash.replies(timeout=1.5), "TEXT", "TXT")  # A ONCE waits to be started
    started = tmr(dash, "START", "OFF")
    assert started[0][:5] == ["OFF", "INT", "1", "ONCE", "RUN"]
    reply = find(dash.replies(timeout=2.5), "TEXT", "TXT")
    assert reply and reply[4] == "echo 1 OFF INT"
    assert tmr(dash)[0] == ["OFF", "INT", "1", "ONCE", "STOP", "0"]  # Stopped after


def test_tmr_output_starts_an_interval(dash, clock):
    assert tsk_upload(dash, CLOCK_ECHO, BUTTON_STARTS_OFF)[5] == "SUCCESS"
    tmr(dash, "SET", "OFF", "INT", "1", "ONCE")
    dash.ask("TEXT", "TXT", "quiet")
    dash.ask("BTTN", "BTN", timeout=0.5)
    reply = find(dash.replies(timeout=2.5), "TEXT", "TXT")
    assert reply and reply[4] == "echo 1 OFF INT"


def test_tmr_alert_at_a_time(dash, clock):
    assert tsk_upload(dash, CLOCK_ECHO)[5] == "SUCCESS"
    dash.ask("TEXT", "TXT", "quiet")
    now = 1798479000 - 2  # Two seconds before Tuesday 2026-12-29 06:30 in New Zealand
    dash.ask("CLK", "r1", str(now))
    tmr(dash, "TZ", "NZST-12NZDT,M9.5.0,M4.1.0/3")
    tmr(dash, "SET", "WAKE", "AT", "06:30", "01234")
    reply = find(dash.replies(timeout=4.0), "TEXT", "TXT")
    assert reply and reply[4] == "echo 1 WAKE AT"


BUTTON_ECHOES_THE_TIME = {  # BTN pressed in the app: echo the time of day, local and UTC
    "trigger": {"type": "BTTN", "id": "BTN", "from": "app"},
    "nodes": [{"op": "time", "part": "day_s", "local": True},
              {"op": "time", "part": "weekday", "local": True},
              {"op": "time", "part": "day_s"}, {"op": "time", "part": "weekday"},
              {"op": "call", "in": [0, 1, 2, 3], "name": "echo"}]}


def test_time_node_local(dash, clock):
    assert tsk_upload(dash, BUTTON_ECHOES_THE_TIME)[5] == "SUCCESS"
    dash.ask("CLK", "r1", "1798480800")  # Mon 2026-12-28 18:00 UTC, Tue 07:00 in New Zealand
    tmr(dash, "TZ", "NZST-12NZDT,M9.5.0,M4.1.0/3")
    dash.ask("TEXT", "TXT", "quiet")
    reply = find(dash.ask("BTTN", "BTN", timeout=1.0), "TEXT", "TXT")
    # To the second it ran in: 07:00 is 25200 s past local midnight, 18:00 is 64800 past UTC's
    local_s, local_day, utc_s, utc_day = (float(f) for f in reply[4].split()[1:])
    assert 25200 <= local_s <= 25203 and local_day == 1, reply
    assert 64800 <= utc_s <= 64803 and utc_day == 0, reply
