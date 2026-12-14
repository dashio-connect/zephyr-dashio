#!/usr/bin/env python3
"""Check the screen's message decoder against a reference decoder written here, on plain messages,
framing and PKG messages made by python-dashio's make_packages()."""
import importlib.util
import json
import re
import subprocess
import sys
from pathlib import Path

harness, package_py = sys.argv[1:3]
spec = importlib.util.spec_from_file_location("package", package_py)
package = importlib.util.module_from_spec(spec)
spec.loader.exec_module(package)

gperf = (Path(__file__).resolve().parents[2] / "src" / "dashio_controls.gperf").read_text()
KNOWN = set(re.findall(r"^([A-Z0-9_]+),", gperf.split("%%")[1], re.M))
MAX_FIELDS = 16


def ref_msg(device_id, text):
    """One message's line for the harness's output, or None if the decoder drops it"""
    tokens = text.split("\t", MAX_FIELDS)  # The rest stays in the last field
    if not tokens[0]:
        return None
    kind = "k" if tokens[0] in KNOWN else "?"
    return "|".join([device_id, tokens[0], kind] + tokens[1:])


def reference(data: bytes):
    out = []
    for raw in data.split(b"\n"):
        if raw.endswith(b"\r"):
            raw = raw[:-1]
        if not raw or b"\0" in raw:
            continue
        line = raw.decode()
        if line.startswith("\t"):
            line = line[1:]
        if "\t" not in line:
            continue
        device_id, rest = line.split("\t", 1)
        tokens = rest.split("\t", MAX_FIELDS)
        if not tokens[0]:
            continue
        if tokens[0] == "PKG":
            if len(tokens) != 3 or tokens[1] != "JAOS":
                continue
            for item in json.loads(tokens[2]):
                msg = ref_msg(device_id, item)
                if msg is not None:
                    out.append(msg)
            continue
        out.append(ref_msg(device_id, rest))
    return out + [f"count {len(out)}"]


def run(data: bytes):
    result = subprocess.run([harness], input=data, capture_output=True, check=True)
    lines = result.stdout.decode(errors="surrogateescape").split("\n")[:-1]  # Not splitlines(): \f is in a field
    return lines[:-1] + [lines[-1]]  # count last, as reference() puts it


def check(name, data, expected=None):
    got = run(data)
    want = expected if expected is not None else reference(data)
    if got != want:
        print(f"FAIL {name}\n  input {data!r}\n  got   {got}\n  want  {want}")
        sys.exit(1)
    print(f"ok   {name}")


DEV = "dev1"
STATES = (
    f"\t{DEV}\tDIAL\tTEMP\t21.5\n"
    f"\t{DEV}\tBTTN\tHEATER\tON\tTemperature\tHot \"now\"\n"
    f"\t{DEV}\tTEXT\tSTATUS\tback\\slash / ok\n"
    f"\t{DEV}\tTEXT\tUNI\t20 °C — ✓ 🌱\n"
    f"\t{DEV}\tSLCTR\tMODE\t1\tAuto\tManual\n"
    f"\t{DEV}\tNAME\tGreenhouse\n"
)

# Plain messages and framing
check("plain", STATES.encode())
check("no final newline", f"\t{DEV}\tDIAL\tTEMP\t3".encode())
check("CRLF", f"\t{DEV}\tDIAL\tTEMP\t3\r\n\t{DEV}\tKNOB\tK\t4\r\n".encode())
check("no leading tab", f"{DEV}\tDIAL\tTEMP\t3\n".encode())
check("blank lines", f"\n\n\t{DEV}\tDIAL\tTEMP\t3\n\n".encode())
check("unknown type", f"\t{DEV}\tFOO\tX\t1\n".encode())
check("empty fields", f"\t{DEV}\tTEXT\tT\t\t\n".encode())
check("no type", f"\t{DEV}\n\t{DEV}\t\tX\n".encode(), ["count 0"])
check("more fields than the most, the rest in the last", ("\t" + DEV + "\tTEXT" + "\tx" * (MAX_FIELDS + 1) + "\n"
                          + "\t" + DEV + "\tTEXT" + "\tx" * MAX_FIELDS + "\n").encode())
check("NUL in a line", f"\t{DEV}\tDIAL\tA\t1\0\n\t{DEV}\tDIAL\tB\t2\n".encode(),
      [f"{DEV}|DIAL|k|B|2", "count 1"])

# PKG messages from python-dashio
check("pkg", package.make_packages(DEV, STATES).encode())
check("pkg, several", package.make_packages(DEV, STATES * 40, limit=200).encode())
check("pkg among plain", (f"\t{DEV}\tDIAL\tA\t1\n" + package.make_packages(DEV, STATES)
                          + f"\t{DEV}\tDIAL\tB\t2\n").encode())
check("pkg, ASCII escapes",
      f"\t{DEV}\tPKG\tJAOS\t{json.dumps(['TEXT' + chr(9) + 'U' + chr(9) + '°C 🌱 é'])}\n".encode())
check("pkg, all escapes",
      (f"\t{DEV}\tPKG\tJAOS\t" + r'["TEXT\tT\t\"q\" \\ \/ \b\f\n\r A"]' + "\n").encode(),
      [f"{DEV}|TEXT|k|T|\"q\" \\ / \b\f\\n\\r A", "count 1"])
check("pkg, empty", f"\t{DEV}\tPKG\tJAOS\t[]\n".encode(), ["count 0"])
check("pkg, spaces", f'\t{DEV}\tPKG\tJAOS\t [ "DIAL\\tA\\t1" , "DIAL\\tB\\t2" ] \n'.encode())
bad = [
    r'["DIAL\tA\t1","DIAL\tB\x"]',      # bad escape: that string only
    r'["DIAL\tA\t1","\u00"]',           # short \u
    r'["DIAL\tA\t1","\ud83c"]',         # lone high surrogate
    r'["DIAL\tA\t1","\udc00x"]',        # lone low surrogate
    r'["DIAL\tA\t1","\u0000"]',         # NUL
]
for i, payload in enumerate(bad):
    check(f"pkg, bad string {i}", f"\t{DEV}\tPKG\tJAOS\t{payload}\n".encode(),
          [f"{DEV}|DIAL|k|A|1", "count 1"])
check("pkg, unterminated", f'\t{DEV}\tPKG\tJAOS\t["DIAL\\tA\\t1","DIAL\\tB\n'.encode(),
      [f"{DEV}|DIAL|k|A|1", "count 1"])
check("pkg, trailing backslash", f'\t{DEV}\tPKG\tJAOS\t["DIAL\\tA\\t1\\'.encode(), ["count 0"])
check("pkg, not JAOS", f'\t{DEV}\tPKG\tXYZ\t["DIAL\\tA\\t1"]\n'.encode(), ["count 0"])
check("pkg, no array", f'\t{DEV}\tPKG\tJAOS\t"DIAL\\tA\\t1"\n'.encode(), ["count 0"])
check("pkg, missing comma", f'\t{DEV}\tPKG\tJAOS\t["DIAL\\tA\\t1" "DIAL\\tB\\t2"]\n'.encode(),
      [f"{DEV}|DIAL|k|A|1", "count 1"])

# Every cut of a message stream, mid-character too: no sanitizer errors (a failing harness raises),
# and at each newline the messages so far
stream = (STATES + package.make_packages(DEV, STATES)).encode()
for cut in range(len(stream) + 1):
    got = run(stream[:cut])
    if stream[:cut].endswith(b"\n") and got != reference(stream[:cut]):
        print(f"FAIL cut at {cut}: {got}")
        sys.exit(1)
print(f"ok   {len(stream) + 1} cuts of a stream")
print("All passed")
