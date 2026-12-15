"""Numbers as the Dash app shows them (KBGraphs' FormatNumber: NumberFormatter with
maximumSignificantDigits, half to even; scientific from 10000 up and below 0.001). The first ones
are from the app's screenshots of tests/display_gallery."""
import random
import subprocess
import sys

harness = sys.argv[1]
CASES = [
    # value, precision (0 is off: 8 figures), what the app shows
    ("21.5", 1, "20"),
    ("81.25", 2, "81"),
    ("12.5", 1, "10"),
    ("42", 0, "42"),
    ("88", 0, "88"),
    ("42.5", 2, "42"),
    ("0.75", 0, "0.75"),
    ("-3.14159", 3, "-3.14"),
    ("99.96", 3, "100"),
    ("9.96", 2, "10"),
    ("0.125", 2, "0.12"),
    ("0.135", 2, "0.14"),
    ("9999.5", 0, "9999.5"),
    ("10000", 0, "1e+4"),
    ("123456", 0, "1.23456e+5"),
    ("123456", 3, "1.23e+5"),
    ("-250000", 2, "-2.5e+5"),
    ("0.001", 0, "0.001"),
    ("0.0005", 0, "5e-4"),
    ("0.00012345", 2, "1.2e-4"),
    ("0", 2, "0"),
    ("-0.4", 1, "-0.4"),
    ("1e-20", 0, "0"),
]
# A Table's numbers with its precision off: Swift's Double description, the shortest digits that
# read back the same, as Python's repr() but scientific above 2^53 rather than from 1e16
CASES += [
    ("12", "plain", "12.0"),
    ("0.1", "plain", "0.1"),
    ("21.5", "plain", "21.5"),
    ("-3.25", "plain", "-3.25"),
    ("100", "plain", "100.0"),
    ("1234567", "plain", "1234567.0"),
    ("0.0001", "plain", "0.0001"),
    ("0.00015", "plain", "0.00015"),
    ("1e-05", "plain", "1e-05"),
    ("1.5e-07", "plain", "1.5e-07"),
    ("0.30000000000000004", "plain", "0.30000000000000004"),
    ("9007199254740992", "plain", "9007199254740992.0"),
    ("9.5e15", "plain", "9.5e+15"),
    ("1e16", "plain", "1e+16"),
    ("1e100", "plain", "1e+100"),
    ("0", "plain", "0.0"),
    ("-0", "plain", "-0.0"),
]
rand = random.Random(44)
for _ in range(2000):
    # Up to 15 figures, where only one number of the fewest digits reads back the same
    value = float(f"{rand.choice([rand.uniform(-1e6, 1e6), rand.uniform(-1, 1), 10 ** rand.uniform(-12, 15)]):.{rand.randint(1, 15)}g}")
    CASES.append((repr(value), "plain", repr(value)))
args = [a for value, precision, _ in CASES for a in (value, str(precision))]
got = subprocess.run([harness, *args], capture_output=True, text=True, check=True).stdout.split("\n")
failed = 0
for (value, precision, expected), text in zip(CASES, got):
    if text != expected:
        print(f"FAIL {value} at {precision}: {text!r}, the app shows {expected!r}")
        failed += 1
print(f"numbers: {len(CASES) - failed} of {len(CASES)} as the app shows them")
sys.exit(1 if failed else 0)
