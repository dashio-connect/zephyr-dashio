# Copyright (c) 2026 DashIO Connect Ltd
#
# SPDX-License-Identifier: Apache-2.0

"""Feed the rx harness DashIO message streams and check the messages it hands to the DCM.

Usage: check_rx.py <harness> <dashio_controls.h> <dashio_controls.gperf>

Framing follows python-dashio's Device._on_message(): messages end at "\\n", the leading "\\t" and a
"\\r" before the "\\n" are optional, and blank lines are skipped. A bad message is dropped up to its
"\\n", and the next one is still received.
"""

import calendar
import re
import subprocess
import sys

harness, controls_h, controls_gperf = sys.argv[1:4]

# Control names ("KNOB") to their dashio_controls_t values
enum_body = open(controls_h).read().split("typedef enum {")[1].split("}")[0]
symbols = re.findall(r"^\s*(DASHIO_\w+)", enum_body, re.M)
ENUM = {symbol: value for value, symbol in enumerate(symbols)}
gperf = open(controls_gperf).read().split("%%")[1]
CTRL = {name: ENUM[symbol] for name, symbol in re.findall(r"^(\w+),\s*(\w+)", gperf, re.M)}


def fnv1a(text):
    """The library's fnv1a_hash(): 64-bit FNV-1a"""
    h = 0xCBF29CE484222325
    for b in text.encode():
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def msg(ctrl, cid=None, dev="DEV1", **fields):
    line = f"type={CTRL[ctrl]} dev={fnv1a(dev) if dev else 0:016x} id={fnv1a(cid) if cid else 0:016x}"
    line += f" cid={cid}" if cid else ""
    return line + "".join(f" {k}={v}" for k, v in fields.items())


def epoch(iso):
    return calendar.timegm((int(iso[0:4]), int(iso[5:7]), int(iso[8:10]), int(iso[11:13]), int(iso[14:16]), int(iso[17:19])))


STATUS = "\tDEV1\tSTATUS\n"
T = "2026-10-15T12:00:00"
LONG_OK = "a" * (1024 - len("DEV1\tTEXT\tT1\t\n"))  # Fills the 1024-byte buffer exactly

# (stream, the lines the harness should print for it)
CASES = [
    ("\tWHO\n", [msg("WHO", dev=None)]),
    ("\tDEV1\tCONNECT\n", [msg("CONNECT", nonce="(null)", pub="(null)")]),
    (STATUS, [msg("STATUS")]),
    ("\tDEV1\tKNOB\tKB1\t12.5\n", [msg("KNOB", "KB1", float="12.5")]),
    ("\tDEV1\tSLDR\tSL1\t-3\n", [msg("SLDR", "SL1", float="-3")]),
    ("\tDEV1\tSLCTR\tSEL\t2\n", [msg("SLCTR", "SEL", int=2)]),
    ("\tDEV1\tTEXT\tTX1\thello world\n", [msg("TEXT", "TX1", text="hello world")]),
    ("\tDEV1\tTEXT\tTX1\t\n", [msg("TEXT", "TX1", text="")]),  # Cleared text
    ("\tDEV1\tCLR\tC1\t#ff0000\n", [msg("CLR", "C1", text="#ff0000")]),
    ("\tDEV1\tNAME\tMy Device\n", [msg("NAME", text="My Device")]),
    ("\tDEV1\tBTTN\tB1\n", [msg("BTTN", "B1", text="(null)")]),  # A press
    # Another device's command (tasks between devices) gives the state
    ("\tDEV1\tBTTN\tB1\tON\n", [msg("BTTN", "B1", text="ON")]),
    ("\tDEV1\tBTTN\tB1\tOFF\n", [msg("BTTN", "B1", text="OFF")]),
    ("\tDEV1\tMENU\tM1\n", [msg("MENU", "M1")]),
    ("\tDEV1\tBTGP\tG1\n", [msg("BTGP", "G1")]),
    # Provisioning menu opened: its "control ID" is PROV
    ("\tDEV1\tPROV\n", [msg("PROV", "PROV", setting="(null)", value="(null)", value2="(null)")]),
    # Settings from the menu, as the Dash app sends them
    ("\tDEV1\tPROV\tBBE\tON\n", [msg("PROV", "PROV", setting="BBE", value="ON", value2="(null)")]),
    ("\tDEV1\tPROV\tAPN\tinternet\n", [msg("PROV", "PROV", setting="APN", value="internet", value2="(null)")]),
    ("\tDEV1\tPROV\tPLMN\t\n", [msg("PROV", "PROV", setting="PLMN", value="", value2="(null)")]),  # Cleared
    ("\tDEV1\tPROV\tGNSS\tONE\t30\n", [msg("PROV", "PROV", setting="GNSS", value="ONE", value2="30")]),
    # Store and forward: the Dash server's end of the held commands, with or without a count
    ("\tDEV1\tSAF\tEND\n", [msg("SAF", "END")]),
    ("\tDEV1\tSAF\tEND\t2\n", [msg("SAF", "END")]),
    ("\tDEV1\tRST\n", [msg("RST")]),
    ("\tDEV1\tRST\tFRST\n", [msg("FRST")]),  # A factory reset, as the Dash app asks for it
    ("\tDEV1\tC64\tR1\t8\n", [msg("C64", req="R1", width=8)]),
    ("\tDEV1\tCFG\tR1\n", [msg("CFG", req="R1", width=0)]),
    (f"\tDEV1\tTGRPH\tTG1\tR1\t{T}Z\n", [msg("TGRPH", "TG1", req="R1", time=epoch(T))]),
    (f"\tDEV1\tLOG\tLG1\tR1\t{T}.250Z\n", [msg("LOG", "LG1", req="R1", time=epoch(T))]),
    ("\tDEV1\tTGRPH\tTG1\tR1\t2026-10-15\n", [msg("TGRPH", "TG1", req="R1", time=-1)]),
    ("\tDEV1\tCLK\t1760529600\n", [msg("CLK", req="(null)", time=1760529600)]),
    ("\tDEV1\tCLK\tR2\t1760529600\n", [msg("CLK", req="R2", time=1760529600)]),
    ("\tDEV1\tWIFI\tNZ\tssid\tpass\n", [msg("WIFI", country="NZ", cred="ssid", **{"pass": "pass"})]),
    ("\tDEV1\tDASHIO\tuser\tpw\n", [msg("DASHIO", country="(null)", cred="user", **{"pass": "pw"})]),
    ("\tDEV1\tDATA\tOTA\tCANCEL\n", [msg("DATA", data=CTRL["OTA"], msg=CTRL["CANCEL"], json="(null)")]),
    ("\tDEV1\tDATA\tSDU\tACK\n", [msg("DATA", data=CTRL["SDU"], msg=CTRL["ACK"], json="(null)")]),
    ('\tDEV1\tDATA\tSDU\tREQUEST\t{"a":1}\n', [msg("DATA", data=CTRL["SDU"], msg=CTRL["REQUEST"], json='{"a":1}')]),
    ("\tDEV1\tDATA\tOTA\tUPDATE\t{}\tAAAA\n", ["ota AAAA", msg("DATA", data=CTRL["OTA"], msg=CTRL["UPDATE"], json="{}")]),
    # Only an OTA chunk is decoded: other data is ignored, not kept for the next message
    ("\tDEV1\tDATA\tSDU\tREQUEST\t{}\tAAAA\n", [msg("DATA", data=CTRL["SDU"], msg=CTRL["REQUEST"], json="{}")]),
    (f"\tDEV1\tTEXT\tT1\t{LONG_OK}\n", [msg("TEXT", "T1", text=LONG_OK)]),
    ("\tDEV1\tTEXT\tT1" + "\tx" * 9 + "\n", [msg("TEXT", "T1", text="x")]),  # 12 tokens, the most
    # BLE security
    ("\tDEV1\tCONNECT\tQEFCQ0RFRkdISUpLTE1OTw==\tB6N8vBQgk8i3VdwbEOhstCY3StFqqFPtC9/AsrhtHHw=\n",
     [msg("CONNECT", nonce="QEFCQ0RFRkdISUpLTE1OTw==", pub="B6N8vBQgk8i3VdwbEOhstCY3StFqqFPtC9/AsrhtHHw=")]),
    ("\tDEV1\tSEC\tTAG\tD7F64eNhS6fbpipod9Ku0UtkQ6NRHHRSpoyL8uvteG4=\n",
     [msg("SEC", kind="TAG", value="D7F64eNhS6fbpipod9Ku0UtkQ6NRHHRSpoyL8uvteG4=")]),
    ("\tDEV1\tENC\t0\tWZt/TqRSzY/PQp8Qt1Yn5g==\tdMQILxpYQyRoUqYHOvh56S+BmXMGJw==\n",
     [msg("ENC", counter=0, tag="WZt/TqRSzY/PQp8Qt1Yn5g==", cipher="dMQILxpYQyRoUqYHOvh56S+BmXMGJw==")]),
    ("\tDEV1\tENC\t3\tWZt/TqRSzY/PQp8Qt1Yn5g==\t\n", [msg("ENC", counter=3, tag="WZt/TqRSzY/PQp8Qt1Yn5g==", cipher="")]),
    # The secure bus: the subcommand is the control ID, then up to three arguments
    ("\tDEV1\tBUS\n", [msg("BUS", argc=0)]),
    ("\tDEV1\tBUS\tDEVICES\n", [msg("BUS", "DEVICES", argc=0)]),
    ("\tDEV1\tBUS\tADMIT\tA1B2C3D4E5F6\tpass word\n",
     [msg("BUS", "ADMIT", argc=2) + " arg=A1B2C3D4E5F6 arg=pass word"]),
    ("\tDEV1\tBUS\tX\t1\t2\t3\n", [msg("BUS", "X", argc=3) + " arg=1 arg=2 arg=3"]),
    # The clock: the subcommand is the control ID, then up to four arguments; TZ's may be empty
    ("\tDEV1\tTMR\n", [msg("TMR", argc=0)]),
    ("\tDEV1\tTMR\tSET\tWAKE\tAT\t06:30\t01234\n",
     [msg("TMR", "SET", argc=4) + " arg=WAKE arg=AT arg=06:30 arg=01234"]),
    ("\tDEV1\tTMR\tSTART\tOFF\n", [msg("TMR", "START", argc=1) + " arg=OFF"]),
    ("\tDEV1\tTMR\tTZ\tNZST-12NZDT,M9.5.0,M4.1.0/3\n",
     [msg("TMR", "TZ", argc=1) + " arg=NZST-12NZDT,M9.5.0,M4.1.0/3"]),
    ("\tDEV1\tTMR\tTZ\t\n", [msg("TMR", "TZ", argc=1) + " arg="]),
    # Framing
    ("\tDEV1\tSTATUS\r\n", [msg("STATUS")]),
    ("DEV1\tSTATUS\n", [msg("STATUS")]),
    ("\n\n\t\n\r\n", []),
    ("\tDEV1\tSTATUS", []),  # Incomplete
    ("\tWHO\n\tDEV1\tCONNECT\n" + STATUS, [msg("WHO", dev=None), msg("CONNECT", nonce="(null)", pub="(null)"), msg("STATUS")]),
]

# Bad messages: each is dropped, and the STATUS after it is still received
BAD = [
    "\tDEV1\tTEXT\tT1" + "\tx" * 10 + "\n",  # 13 tokens
    f"\tDEV1\tTEXT\tT1\t{LONG_OK}a\n",  # One byte too long
    "\tDEV1\tTEXT\tT1\t" + "a" * 3000 + "\n",
    "\tDEV1\tFOO\tX\n",
    "garbage\n",
    "\tDEV1\tBTTN\tB1\tMAYBE\n",
    "\tDEV1\tKNOB\tKB1\tabc\n",
    "\tDEV1\tKNOB\tKB1\t\n",
    "\tDEV1\tSLCTR\tSEL\t1x\n",
    "\tDEV1\n",
    "\tDEV1\tTGRPH\n",
    "\tDEV1\tTGRPH\tTG1\n",
    "\tDEV1\tWIFI\tNZ\tssid\n",
    "\tDEV1\tCLK\tsoon\n",
    "\tDEV1\tDATA\tSDU\n",
    "\tDEV1\tSEC\tTAG\n",
    "\tDEV1\tENC\t0\tWZt/TqRSzY/PQp8Qt1Yn5g==\n",
    "\tDEV1\tBUS\tX\t1\t2\t3\t4\n",  # Four arguments
    "\tDEV1\tTMR\tSET\tA\tINT\t5\tONCE\tX\n",  # Five arguments
]
CASES += [(bad + STATUS, [msg("STATUS")]) for bad in BAD]
WHOLE = [(stream, lines) for stream, lines in CASES if stream.endswith("\n")]  # All in one stream
CASES.append(("".join(stream for stream, _ in WHOLE), [line for _, lines in WHOLE for line in lines]))


def run(stream, arg):
    return subprocess.run([harness, arg], input=stream.encode(), capture_output=True, check=False)


failures = 0
for stream, lines in CASES:
    expected = "".join(line + "\n" for line in lines)
    expected += f"handed {sum(1 for line in lines if line.startswith('type='))}\n"
    for arg in ("0", "1", "2", "3", "7", "64"):
        result = run(stream, arg)
        if result.returncode != 0 or result.stdout.decode() != expected:
            failures += 1
            print(f"FAIL chunks of {arg}: {stream[:60]!r}")
            print("  expected:", expected[:300])
            print("  got:     ", result.stdout.decode()[:300], result.stderr.decode()[-2000:])
            break
    else:
        result = run(stream, "splits")
        if result.returncode != 0:
            failures += 1
            print(f"FAIL splits: {stream[:60]!r}\n{result.stdout.decode()[:500]}{result.stderr.decode()[-2000:]}")

# Two connections sharing one buffer
expected = "\n".join([msg("STATUS", dev="A"), msg("CONNECT", dev="B", nonce="(null)", pub="(null)"), "handed 2, buffer in use 0", ""])
result = run("", "pool")
if result.stdout.decode() != expected:
    failures += 1
    print(f"FAIL pool:\n  expected: {expected}\n  got:      {result.stdout.decode()}{result.stderr.decode()[-2000:]}")

print(f"{len(CASES) + 1 - failures}/{len(CASES) + 1} rx cases pass")
sys.exit(1 if failures else 0)
